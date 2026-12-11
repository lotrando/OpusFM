// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// notes – see notes.hh.
#include "notes.hh"

#include "connections.hh"
#include "debuglog.hh"
#include "dlgframe.hh"
#include "fileops.hh"
#include "imageview.hh"
#include "report.hh"
#include "voice.hh"

#include <glib/gstdio.h>

#include <algorithm>
#include <cstring>
#include <ctime>
#include <memory>
#include <string>
#include <vector>

namespace notes {

namespace {

struct Note {
    std::string id, title, text;
    gint64 created = 0, modified = 0;              // seconds (wall clock)
    bool pinned = false, secret = false;
    bool loaded = true;                            // a secret note: its text read from the keyring yet
    std::vector<std::string> pictures;             // file names in the note's folder
    GtkWidget *row = nullptr;
};

struct Ui {
    GtkWidget *win = nullptr, *search = nullptr, *sort = nullptr, *list = nullptr, *count = nullptr;
    GtkWidget *stack = nullptr, *title = nullptr, *text = nullptr, *pin = nullptr, *lock = nullptr;
    GtkWidget *pics = nullptr, *status = nullptr, *dates = nullptr;
    std::vector<std::unique_ptr<Note>> notes;
    Note *cur = nullptr;
    bool filling = false;                          // the editor is being filled: no "changed"
    bool dirty = false;
    guint timer = 0;
};
Ui *g_ui = nullptr;
int g_sort = 0;                                    // 0 last changed, 1 created, 2 title (kept while OpusFM runs)

// ---- files

std::string notes_dir() {
    gchar *d = g_build_filename(g_get_user_config_dir(), "opusfm", "notes", nullptr);
    std::string s = d;
    g_free(d);
    g_mkdir_with_parents(s.c_str(), 0700);
    return s;
}
std::string note_file(const Note &n) { return notes_dir() + "/" + n.id + ".note"; }
std::string pics_dir(const Note &n) { return notes_dir() + "/" + n.id; }
std::string secret_name(const Note &n) { return "note " + n.id; }

bool load_note(const std::string &path, Note &n) {
    GKeyFile *kf = g_key_file_new();
    if (!g_key_file_load_from_file(kf, path.c_str(), G_KEY_FILE_NONE, nullptr)) {
        g_key_file_free(kf);
        return false;
    }
    auto str = [&](const char *k) {
        gchar *v = g_key_file_get_string(kf, "note", k, nullptr);
        std::string s = v ? v : "";
        g_free(v);
        return s;
    };
    n.title = str("title");
    n.text = str("text");
    n.created = g_key_file_get_int64(kf, "note", "created", nullptr);
    n.modified = g_key_file_get_int64(kf, "note", "modified", nullptr);
    n.pinned = g_key_file_get_boolean(kf, "note", "pinned", nullptr);
    n.secret = g_key_file_get_boolean(kf, "note", "secret", nullptr);
    n.loaded = !n.secret;
    gsize np = 0;
    if (gchar **p = g_key_file_get_string_list(kf, "note", "pictures", &np, nullptr)) {
        for (gsize i = 0; i < np; ++i) n.pictures.emplace_back(p[i]);
        g_strfreev(p);
    }
    g_key_file_free(kf);
    return true;
}

bool save_note(Note &n) {
    GKeyFile *kf = g_key_file_new();
    g_key_file_set_string(kf, "note", "title", n.title.c_str());
    g_key_file_set_int64(kf, "note", "created", n.created);
    g_key_file_set_int64(kf, "note", "modified", n.modified);
    g_key_file_set_boolean(kf, "note", "pinned", n.pinned);
    g_key_file_set_boolean(kf, "note", "secret", n.secret);
    if (n.secret) {
        if (n.loaded && !connections::secret_store(secret_name(n), n.text.empty() ? std::string(" ") : n.text)) {
            g_key_file_free(kf);
            return false;
        }
    } else {
        g_key_file_set_string(kf, "note", "text", n.text.c_str());
    }
    if (!n.pictures.empty()) {
        std::vector<const gchar *> v;
        for (const auto &p : n.pictures) v.push_back(p.c_str());
        g_key_file_set_string_list(kf, "note", "pictures", v.data(), v.size());
    }
    GError *e = nullptr;
    bool ok = g_key_file_save_to_file(kf, note_file(n).c_str(), &e);
    if (!ok) dlog("notes: cannot save %s: %s", note_file(n).c_str(), e ? e->message : "?");
    g_clear_error(&e);
    g_key_file_free(kf);
    g_chmod(note_file(n).c_str(), 0600);
    return ok;
}

// ---- texts

std::string when(gint64 t) {
    if (t <= 0) return "";
    GDateTime *dt = g_date_time_new_from_unix_local(t);
    gchar *s = g_date_time_format(dt, "%Y-%m-%d %H:%M");
    std::string r = s ? s : "";
    g_free(s);
    g_date_time_unref(dt);
    return r;
}

std::string first_line(const std::string &t) {
    size_t b = t.find_first_not_of(" \t\n");
    if (b == std::string::npos) return "";
    size_t e = t.find('\n', b);
    return t.substr(b, e == std::string::npos ? std::string::npos : e - b);
}

std::string shown_title(const Note &n) {
    if (!n.title.empty()) return n.title;
    if (!n.secret) {
        std::string f = first_line(n.text);
        if (!f.empty()) return f;
    }
    return "Untitled";
}

bool is_empty(const Note &n) { return n.title.empty() && n.text.empty() && n.pictures.empty(); }

void ensure_text(Note &n) {                          // a secret note: its text from the keyring (it may ask to unlock)
    if (n.loaded) return;
    n.text = connections::secret_lookup(secret_name(n));
    if (n.text == " ") n.text.clear();
    n.loaded = true;
}

// ---- the list

void fill_row(Note &n) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_add_css_class(box, "notes-row");
    GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *t = gtk_label_new(shown_title(n).c_str());
    gtk_widget_add_css_class(t, "notes-title");
    gtk_label_set_xalign(GTK_LABEL(t), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(t), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(t), 1);
    gtk_widget_set_hexpand(t, TRUE);
    gtk_box_append(GTK_BOX(top), t);
    std::string marks = std::string(n.pinned ? "📌" : "") + (n.secret ? "🔒" : "") + (n.pictures.empty() ? "" : "🖼");
    if (!marks.empty()) gtk_box_append(GTK_BOX(top), gtk_label_new(marks.c_str()));
    gtk_box_append(GTK_BOX(box), top);
    std::string sub = when(n.modified);
    std::string pv = n.secret ? std::string("secret") : first_line(n.text);
    if (!n.secret && n.title.empty()) {                 // the first line is the title then: the next one
        size_t nl = n.text.find('\n', n.text.find_first_not_of(" \t\n") == std::string::npos ? 0 : n.text.find_first_not_of(" \t\n"));
        pv = nl == std::string::npos ? "" : first_line(n.text.substr(nl + 1));
    }
    if (!pv.empty()) sub += "  ·  " + pv;
    GtkWidget *s = gtk_label_new(sub.c_str());
    gtk_widget_add_css_class(s, "dim-label");
    gtk_label_set_xalign(GTK_LABEL(s), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(s), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(s), 1);
    gtk_box_append(GTK_BOX(box), s);
    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(n.row), box);
}

Note *note_of(GtkListBoxRow *r) { return r ? static_cast<Note *>(g_object_get_data(G_OBJECT(r), "note")) : nullptr; }

int row_order(GtkListBoxRow *a, GtkListBoxRow *b, gpointer) {
    Note *x = note_of(a), *y = note_of(b);
    if (!x || !y) return 0;
    if (x->pinned != y->pinned) return x->pinned ? -1 : 1;   // pinned notes first
    if (g_sort == 2) return g_utf8_collate(shown_title(*x).c_str(), shown_title(*y).c_str());
    gint64 tx = g_sort == 1 ? x->created : x->modified, ty = g_sort == 1 ? y->created : y->modified;
    return tx > ty ? -1 : tx < ty ? 1 : 0;              // the newest first
}

bool contains_ci(const std::string &hay, const std::string &needle) {
    gchar *h = g_utf8_casefold(hay.c_str(), -1), *n = g_utf8_casefold(needle.c_str(), -1);
    bool r = std::strstr(h, n) != nullptr;
    g_free(h);
    g_free(n);
    return r;
}

gboolean row_visible(GtkListBoxRow *r, gpointer) {
    Note *n = note_of(r);
    if (!n || !g_ui) return TRUE;
    std::string q = gtk_editable_get_text(GTK_EDITABLE(g_ui->search));
    if (q.empty()) return TRUE;
    return contains_ci(n->title, q) || (!n->secret && contains_ci(n->text, q));   // a secret note: its title only
}

void update_count() {
    size_t n = g_ui->notes.size();
    gtk_label_set_text(GTK_LABEL(g_ui->count), (std::to_string(n) + (n == 1 ? " note" : " notes")).c_str());
}

// ---- the editor

void update_status(const std::string &extra = "") {
    Note *n = g_ui->cur;
    if (!n) return;
    GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(g_ui->text));
    int chars = gtk_text_buffer_get_char_count(b);
    int words = 0;
    bool in = false;
    for (unsigned char c : n->text) {
        bool sp = c == ' ' || c == '\n' || c == '\t';
        if (!sp && !in) ++words;
        in = !sp;
    }
    std::string s = std::to_string(words) + (words == 1 ? " word" : " words") + "  ·  " + std::to_string(chars) +
                    " characters";
    if (!extra.empty()) s = extra + "  ·  " + s;
    gtk_label_set_text(GTK_LABEL(g_ui->status), s.c_str());
    gtk_label_set_text(GTK_LABEL(g_ui->dates), ("Created " + when(n->created) + "  ·  changed " + when(n->modified)).c_str());
}

void flush() {                                      // the changes written now
    if (!g_ui || !g_ui->cur) return;
    if (g_ui->timer) { g_source_remove(g_ui->timer); g_ui->timer = 0; }
    if (!g_ui->dirty) return;
    g_ui->dirty = false;
    Note &n = *g_ui->cur;
    n.modified = g_get_real_time() / G_USEC_PER_SEC;
    bool ok = save_note(n);
    fill_row(n);
    gtk_list_box_invalidate_sort(GTK_LIST_BOX(g_ui->list));
    GDateTime *now = g_date_time_new_now_local();
    gchar *hm = g_date_time_format(now, "%H:%M:%S");
    update_status(ok ? std::string("Saved ") + hm : std::string("Not saved (the keyring?)"));
    g_free(hm);
    g_date_time_unref(now);
}

void changed() {
    if (!g_ui || g_ui->filling || !g_ui->cur) return;
    g_ui->dirty = true;
    if (g_ui->timer) g_source_remove(g_ui->timer);
    g_ui->timer = g_timeout_add_once(700, [](gpointer) {   // saved by itself, a moment after the last key
        if (g_ui) { g_ui->timer = 0; flush(); }
    }, nullptr);
}

void fill_pictures();

void remove_note(Note *n, bool files) {             // out of the list (and, files: from the disk and the keyring)
    if (files) {
        g_remove(note_file(*n).c_str());
        for (const auto &p : n->pictures) g_remove((pics_dir(*n) + "/" + p).c_str());
        g_rmdir(pics_dir(*n).c_str());
        if (n->secret) connections::secret_store(secret_name(*n), "");
    }
    if (n->row) gtk_list_box_remove(GTK_LIST_BOX(g_ui->list), n->row);
    auto &v = g_ui->notes;
    v.erase(std::remove_if(v.begin(), v.end(), [n](const std::unique_ptr<Note> &p) { return p.get() == n; }), v.end());
    update_count();
}

void show(Note *n) {                                // this note in the editor (the one before saved, or dropped if empty)
    if (g_ui->cur == n) return;
    flush();
    Note *old = g_ui->cur;
    g_ui->cur = nullptr;
    if (old && old != n && is_empty(*old)) remove_note(old, true);   // a new note left empty: not kept
    g_ui->cur = n;
    if (!n) {
        gtk_stack_set_visible_child_name(GTK_STACK(g_ui->stack), "empty");
        return;
    }
    ensure_text(*n);
    g_ui->filling = true;
    gtk_editable_set_text(GTK_EDITABLE(g_ui->title), n->title.c_str());
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(g_ui->text)), n->text.c_str(), -1);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(g_ui->pin), n->pinned);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(g_ui->lock), n->secret);
    g_ui->filling = false;
    fill_pictures();
    gtk_stack_set_visible_child_name(GTK_STACK(g_ui->stack), "note");
    if (n->row && gtk_list_box_get_selected_row(GTK_LIST_BOX(g_ui->list)) != GTK_LIST_BOX_ROW(n->row))
        gtk_list_box_select_row(GTK_LIST_BOX(g_ui->list), GTK_LIST_BOX_ROW(n->row));
    update_status();
}

Note *add_row(std::unique_ptr<Note> p) {
    Note *n = p.get();
    g_ui->notes.push_back(std::move(p));
    n->row = gtk_list_box_row_new();
    g_object_set_data(G_OBJECT(n->row), "note", n);
    fill_row(*n);
    gtk_list_box_append(GTK_LIST_BOX(g_ui->list), n->row);
    update_count();
    return n;
}

void new_note() {
    if (g_ui->cur && is_empty(*g_ui->cur)) {          // the empty one is still there: that one
        gtk_widget_grab_focus(g_ui->text);
        return;
    }
    auto p = std::make_unique<Note>();
    gint64 now = g_get_real_time();
    p->id = std::to_string(now);
    p->created = p->modified = now / G_USEC_PER_SEC;
    gtk_editable_set_text(GTK_EDITABLE(g_ui->search), "");   // the new note must be in sight
    Note *n = add_row(std::move(p));
    show(n);
    gtk_widget_grab_focus(g_ui->text);
}

void delete_current() {
    Note *n = g_ui->cur;
    if (!n) return;
    if (is_empty(*n)) {
        g_ui->cur = nullptr;
        remove_note(n, true);
        show(nullptr);
        return;
    }
    fileops::ask(GTK_WINDOW(g_ui->win), "Delete the note", "Delete the note \"" + shown_title(*n) + "\"?",
                 {"Cancel", "Delete"}, 0, 1, [n](int r) {
        if (r != 1 || !g_ui) return;
        if (g_ui->timer) { g_source_remove(g_ui->timer); g_ui->timer = 0; }
        g_ui->dirty = false;
        g_ui->cur = nullptr;
        remove_note(n, true);
        GtkListBoxRow *first = gtk_list_box_get_row_at_index(GTK_LIST_BOX(g_ui->list), 0);
        show(note_of(first));
    });
}

// ---- pictures

void add_picture_bytes(GBytes *png, const char *ext) {
    Note *n = g_ui->cur;
    if (!n || !png) return;
    g_mkdir_with_parents(pics_dir(*n).c_str(), 0700);
    std::string name = std::to_string(g_get_real_time()) + ext;
    gsize len = 0;
    const char *data = static_cast<const char *>(g_bytes_get_data(png, &len));
    if (!g_file_set_contents((pics_dir(*n) + "/" + name).c_str(), data, static_cast<gssize>(len), nullptr)) return;
    n->pictures.push_back(name);
    g_ui->dirty = true;
    flush();
    fill_pictures();
}

void fill_pictures() {
    GtkWidget *box = g_ui->pics;
    while (GtkWidget *c = gtk_widget_get_first_child(box)) gtk_box_remove(GTK_BOX(box), c);
    Note *n = g_ui->cur;
    gtk_widget_set_visible(gtk_widget_get_parent(gtk_widget_get_parent(box)), n && !n->pictures.empty());
    if (!n) return;
    for (const auto &p : n->pictures) {
        std::string path = pics_dir(*n) + "/" + p;
        GtkWidget *ov = gtk_overlay_new();
        GtkWidget *pic = gtk_picture_new_for_filename(path.c_str());
        gtk_picture_set_content_fit(GTK_PICTURE(pic), GTK_CONTENT_FIT_COVER);
        gtk_widget_set_size_request(pic, 140, 90);
        gtk_widget_add_css_class(pic, "notes-pic");
        gtk_widget_set_tooltip_text(pic, "Click: open the picture");
        gtk_overlay_set_child(GTK_OVERLAY(ov), pic);
        g_object_set_data_full(G_OBJECT(ov), "path", g_strdup(path.c_str()), g_free);
        g_object_set_data_full(G_OBJECT(ov), "name", g_strdup(p.c_str()), g_free);
        GtkGesture *click = gtk_gesture_click_new();
        g_signal_connect(click, "released", G_CALLBACK(+[](GtkGestureClick *g, int, double, double, gpointer) {
            GtkWidget *w = gtk_widget_get_parent(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g)));
            if (auto *path = static_cast<const char *>(g_object_get_data(G_OBJECT(w), "path")))
                imageview::open(GTK_WINDOW(g_ui->win), path);
        }), nullptr);
        gtk_widget_add_controller(pic, GTK_EVENT_CONTROLLER(click));
        GtkWidget *x = gtk_button_new_from_icon_name("opusfm-close-symbolic");
        gtk_widget_add_css_class(x, "circular");
        gtk_widget_add_css_class(x, "osd");
        gtk_widget_set_halign(x, GTK_ALIGN_END);
        gtk_widget_set_valign(x, GTK_ALIGN_START);
        gtk_widget_set_margin_top(x, 4);
        gtk_widget_set_margin_end(x, 4);
        gtk_widget_set_tooltip_text(x, "Remove the picture from the note");
        g_signal_connect(x, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer) {
            GtkWidget *ov = gtk_widget_get_parent(GTK_WIDGET(b));
            std::string name = static_cast<const char *>(g_object_get_data(G_OBJECT(ov), "name"));
            std::string path = static_cast<const char *>(g_object_get_data(G_OBJECT(ov), "path"));
            fileops::ask(GTK_WINDOW(g_ui->win), "Remove the picture", "Remove this picture from the note?",
                         {"Cancel", "Remove"}, 0, 1, [name, path](int r) {
                if (r != 1 || !g_ui || !g_ui->cur) return;
                auto &v = g_ui->cur->pictures;
                v.erase(std::remove(v.begin(), v.end(), name), v.end());
                g_remove(path.c_str());
                g_ui->dirty = true;
                flush();
                fill_pictures();
            });
        }), nullptr);
        gtk_overlay_add_overlay(GTK_OVERLAY(ov), x);
        gtk_box_append(GTK_BOX(box), ov);
    }
}

void pick_picture() {
    GtkFileDialog *fd = gtk_file_dialog_new();
    gtk_file_dialog_set_title(fd, "Add a picture to the note");
    GtkFileFilter *ff = gtk_file_filter_new();
    gtk_file_filter_set_name(ff, "Pictures");
    gtk_file_filter_add_pixbuf_formats(ff);
    GListStore *filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
    g_list_store_append(filters, ff);
    gtk_file_dialog_set_filters(fd, G_LIST_MODEL(filters));
    g_object_unref(filters);
    g_object_unref(ff);
    gtk_file_dialog_open(fd, GTK_WINDOW(g_ui->win), nullptr, [](GObject *src, GAsyncResult *res, gpointer) {
        GFile *f = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, nullptr);
        if (!f || !g_ui) { if (f) g_object_unref(f); return; }
        gchar *data = nullptr;
        gsize len = 0;
        char *path = g_file_get_path(f);
        if (path && g_file_get_contents(path, &data, &len, nullptr)) {
            const char *dot = std::strrchr(path, '.');
            std::string ext = dot && std::strlen(dot) <= 5 ? dot : ".png";
            GBytes *b = g_bytes_new_take(data, len);
            add_picture_bytes(b, ext.c_str());
            g_bytes_unref(b);
        }
        g_free(path);
        g_object_unref(f);
    }, nullptr);
    g_object_unref(fd);
}

// ---- other actions

void insert_date() {
    GDateTime *now = g_date_time_new_now_local();
    gchar *s = g_date_time_format(now, "%Y-%m-%d %H:%M");
    gtk_text_buffer_insert_at_cursor(gtk_text_view_get_buffer(GTK_TEXT_VIEW(g_ui->text)), s, -1);
    g_free(s);
    g_date_time_unref(now);
    gtk_widget_grab_focus(g_ui->text);
}

std::string whole_text(const Note &n) { return n.title.empty() ? n.text : n.title + "\n\n" + n.text; }

void copy_note() {
    if (!g_ui->cur) return;
    gdk_clipboard_set_text(gtk_widget_get_clipboard(g_ui->win), whole_text(*g_ui->cur).c_str());
    update_status("Copied to the clipboard");
}

void export_note() {
    if (!g_ui->cur) return;
    flush();
    GtkFileDialog *fd = gtk_file_dialog_new();
    gtk_file_dialog_set_title(fd, "Save the note as a text file");
    std::string name = shown_title(*g_ui->cur);
    for (char &c : name) if (c == '/' || c == '\\') c = '-';
    gtk_file_dialog_set_initial_name(fd, (name + ".txt").c_str());
    gtk_file_dialog_save(fd, GTK_WINDOW(g_ui->win), nullptr, [](GObject *src, GAsyncResult *res, gpointer) {
        GFile *f = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(src), res, nullptr);
        if (!f || !g_ui || !g_ui->cur) { if (f) g_object_unref(f); return; }
        char *path = g_file_get_path(f);
        std::string t = whole_text(*g_ui->cur) + "\n";
        bool ok = path && g_file_set_contents(path, t.c_str(), static_cast<gssize>(t.size()), nullptr);
        update_status(ok ? std::string("Saved as ") + path : std::string("Cannot save the file"));
        g_free(path);
        g_object_unref(f);
    }, nullptr);
    g_object_unref(fd);
}

void set_secret(bool on) {
    Note *n = g_ui->cur;
    if (!n || n->secret == on) return;
    ensure_text(*n);
    if (on) {
        n->secret = true;
        n->loaded = true;
        if (!save_note(*n)) {                        // no keyring: stays as it was
            n->secret = false;
            g_ui->filling = true;
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(g_ui->lock), FALSE);
            g_ui->filling = false;
            update_status("The keyring cannot keep it: the note stays as it was");
            return;
        }
    } else {
        n->secret = false;
        save_note(*n);
        connections::secret_store(secret_name(*n), "");   // out of the keyring
    }
    fill_row(*n);
    update_status(on ? "Secret: the text is in the keyring now" : "Not secret any more: the text is in its file");
}

GtkWidget *tool(const char *icon, const char *label, const char *tip) {
    GtkWidget *b = gtk_button_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    if (icon) gtk_box_append(GTK_BOX(box), gtk_image_new_from_icon_name(icon));
    if (label) gtk_box_append(GTK_BOX(box), gtk_label_new(label));
    gtk_button_set_child(GTK_BUTTON(b), box);
    gtk_widget_add_css_class(b, "flat");
    gtk_widget_set_focusable(b, FALSE);
    gtk_widget_set_tooltip_text(b, tip);
    return b;
}

void ensure_css() {
    static bool done = false;
    if (done) return;
    done = true;
    GtkCssProvider *cp = gtk_css_provider_new();
    gtk_css_provider_load_from_string(cp,
        ".notes-side { border-right: 1px solid alpha(currentColor, 0.15); }"
        ".notes-row { padding: 6px 10px; }"
        ".notes-title { font-weight: 700; }"
        ".notes-head { font-weight: 700; font-size: 140%; }"
        ".notes-head, .notes-head text { background: transparent; border: none; box-shadow: none; }"
        ".notes-field { border: 1px solid alpha(currentColor, 0.15); border-radius: 6px; background: alpha(currentColor, 0.05); }"
        ".notes-field textview, .notes-field textview text { background: transparent; }"
        ".notes-text { font-size: 110%; }"
        ".notes-pic { border-radius: 6px; }"
        ".notes-mic { min-width: 34px; min-height: 34px; padding: 0; border-radius: 999px; opacity: 0.75; }"
        ".notes-mic:hover { opacity: 1; background: alpha(currentColor, 0.1); }");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(cp);
}

}  // namespace

void open(GtkWindow *parent) {
    if (g_ui) { gtk_window_present(GTK_WINDOW(g_ui->win)); return; }
    ensure_css();
    g_ui = new Ui;
    Ui *u = g_ui;
    u->win = gtk_window_new();
    dlgframe::header(GTK_WINDOW(u->win), "Notes");
    gtk_window_set_transient_for(GTK_WINDOW(u->win), parent);
    int w = 1100;
    if (parent && gtk_widget_get_width(GTK_WIDGET(parent)) > 0) w = std::min(w, gtk_widget_get_width(GTK_WIDGET(parent)) - 80);
    gtk_window_set_default_size(GTK_WINDOW(u->win), std::max(w, 700), 720);

    GtkWidget *pan = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_paned_set_position(GTK_PANED(pan), 330);
    gtk_paned_set_shrink_start_child(GTK_PANED(pan), FALSE);
    gtk_paned_set_resize_start_child(GTK_PANED(pan), FALSE);

    // ---- left: search, sorting, the notes
    GtkWidget *side = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_add_css_class(side, "notes-side");
    for (auto set : {gtk_widget_set_margin_top, gtk_widget_set_margin_bottom, gtk_widget_set_margin_start})
        set(side, 12);
    gtk_widget_set_size_request(side, 260, -1);
    GtkWidget *srow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_margin_end(srow, 10);
    u->search = gtk_search_entry_new();
    gtk_widget_set_hexpand(u->search, TRUE);
    g_object_set(u->search, "placeholder-text", "Search (Ctrl+F)", nullptr);
    gtk_box_append(GTK_BOX(srow), u->search);
    GtkWidget *add = gtk_button_new_from_icon_name("opusfm-add-symbolic");
    gtk_widget_add_css_class(add, "suggested-action");
    gtk_widget_set_tooltip_text(add, "New note (Ctrl+N)");
    gtk_box_append(GTK_BOX(srow), add);
    gtk_box_append(GTK_BOX(side), srow);
    GtkWidget *orow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_margin_end(orow, 10);
    GtkWidget *ol = gtk_label_new("Sort");
    gtk_widget_add_css_class(ol, "dim-label");
    gtk_box_append(GTK_BOX(orow), ol);
    const char *sorts[] = {"Last changed", "Created", "Title", nullptr};
    u->sort = gtk_drop_down_new_from_strings(sorts);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(u->sort), static_cast<guint>(g_sort));
    gtk_widget_set_hexpand(u->sort, TRUE);
    gtk_box_append(GTK_BOX(orow), u->sort);
    gtk_box_append(GTK_BOX(side), orow);
    u->list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(u->list), GTK_SELECTION_BROWSE);
    gtk_list_box_set_sort_func(GTK_LIST_BOX(u->list), row_order, nullptr, nullptr);
    gtk_list_box_set_filter_func(GTK_LIST_BOX(u->list), row_visible, nullptr, nullptr);
    GtkWidget *lsw = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(lsw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(lsw), u->list);
    gtk_widget_set_vexpand(lsw, TRUE);
    gtk_box_append(GTK_BOX(side), lsw);
    u->count = gtk_label_new("");
    gtk_widget_add_css_class(u->count, "dim-label");
    gtk_label_set_xalign(GTK_LABEL(u->count), 0.0f);
    gtk_box_append(GTK_BOX(side), u->count);
    gtk_paned_set_start_child(GTK_PANED(pan), side);

    // ---- right: the note
    u->stack = gtk_stack_new();
    GtkWidget *empty = gtk_label_new("No note yet.\nClick + (or Ctrl+N) and write, or say it with the microphone.");
    gtk_label_set_justify(GTK_LABEL(empty), GTK_JUSTIFY_CENTER);
    gtk_widget_add_css_class(empty, "dim-label");
    gtk_stack_add_named(GTK_STACK(u->stack), empty, "empty");

    GtkWidget *ed = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    for (auto set : {gtk_widget_set_margin_top, gtk_widget_set_margin_bottom, gtk_widget_set_margin_start,
                     gtk_widget_set_margin_end})
        set(ed, 12);
    u->title = gtk_entry_new();
    gtk_widget_add_css_class(u->title, "notes-head");
    gtk_entry_set_placeholder_text(GTK_ENTRY(u->title), "Title (empty: the first line of the text)");
    gtk_box_append(GTK_BOX(ed), u->title);
    u->dates = gtk_label_new("");
    gtk_widget_add_css_class(u->dates, "dim-label");
    gtk_label_set_xalign(GTK_LABEL(u->dates), 0.0f);
    gtk_widget_set_margin_start(u->dates, 6);
    gtk_box_append(GTK_BOX(ed), u->dates);

    GtkWidget *tools = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    u->pin = gtk_toggle_button_new();
    gtk_button_set_child(GTK_BUTTON(u->pin), gtk_label_new("📌 Pin"));
    gtk_widget_add_css_class(u->pin, "flat");
    gtk_widget_set_focusable(u->pin, FALSE);
    gtk_widget_set_tooltip_text(u->pin, "Pinned notes stay at the top of the list");
    u->lock = gtk_toggle_button_new();
    gtk_button_set_child(GTK_BUTTON(u->lock), gtk_label_new("🔒 Secret"));
    gtk_widget_add_css_class(u->lock, "flat");
    gtk_widget_set_focusable(u->lock, FALSE);
    bool keyring = connections::has_keyring();
    gtk_widget_set_sensitive(u->lock, keyring);
    gtk_widget_set_tooltip_text(u->lock, keyring ? "Secret: the text is kept encrypted in the system keyring, not in a file"
                                                 : "This OpusFM was built without the keyring (USE flag libsecret)");
    GtkWidget *date = tool(nullptr, "Date", "Insert the date and time (Ctrl+D)");
    GtkWidget *shot = tool("opusfm-photo-symbolic", "OpusFM", "Add a picture of the OpusFM window to the note");
    GtkWidget *pic = tool("opusfm-attach-symbolic", "Picture…", "Add a picture from a file");
    GtkWidget *copy = tool("opusfm-copy-symbolic", nullptr, "Copy the note (title and text) to the clipboard");
    GtkWidget *exp = tool("opusfm-download-symbolic", nullptr, "Save the note as a text file…");
    GtkWidget *del = tool("opusfm-trash-symbolic", nullptr, "Delete the note");
    for (GtkWidget *b : {u->pin, u->lock, date, shot, pic}) gtk_box_append(GTK_BOX(tools), b);
    GtkWidget *gap = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_hexpand(gap, TRUE);
    gtk_box_append(GTK_BOX(tools), gap);
    for (GtkWidget *b : {copy, exp, del}) gtk_box_append(GTK_BOX(tools), b);
    gtk_box_append(GTK_BOX(ed), tools);

    u->text = gtk_text_view_new();
    gtk_widget_add_css_class(u->text, "notes-text");
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(u->text), GTK_WRAP_WORD_CHAR);
    for (auto set : {gtk_text_view_set_left_margin, gtk_text_view_set_right_margin, gtk_text_view_set_top_margin,
                     gtk_text_view_set_bottom_margin})
        set(GTK_TEXT_VIEW(u->text), 10);
    GtkWidget *tsw = gtk_scrolled_window_new();
    gtk_widget_add_css_class(tsw, "notes-field");
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(tsw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(tsw), u->text);
    GtkWidget *field = gtk_overlay_new();                 // the microphone in the corner of the field (as in the report)
    gtk_overlay_set_child(GTK_OVERLAY(field), tsw);
    gtk_widget_set_vexpand(field, TRUE);
    if (GtkWidget *mic = voice::mic_button(GTK_TEXT_VIEW(u->text))) {
        gtk_widget_add_css_class(mic, "flat");
        gtk_widget_add_css_class(mic, "notes-mic");
        gtk_widget_set_halign(mic, GTK_ALIGN_END);
        gtk_widget_set_valign(mic, GTK_ALIGN_END);
        gtk_widget_set_margin_end(mic, 8);
        gtk_widget_set_margin_bottom(mic, 8);
        gtk_overlay_add_overlay(GTK_OVERLAY(field), mic);
        gtk_text_view_set_right_margin(GTK_TEXT_VIEW(u->text), 50);
    }
    gtk_box_append(GTK_BOX(ed), field);

    u->pics = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);   // the pictures of the note, in a row under the text
    GtkWidget *psw = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(psw), GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(psw), u->pics);
    gtk_widget_set_visible(psw, FALSE);
    gtk_box_append(GTK_BOX(ed), psw);

    GtkWidget *bottom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    u->status = gtk_label_new("");
    gtk_widget_add_css_class(u->status, "dim-label");
    gtk_label_set_xalign(GTK_LABEL(u->status), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(u->status), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(u->status, TRUE);
    gtk_box_append(GTK_BOX(bottom), u->status);
    GtkWidget *close = gtk_button_new_with_label("Close");
    gtk_widget_set_tooltip_text(close, "Esc; every note is saved already");
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_window_close), u->win);
    gtk_box_append(GTK_BOX(bottom), close);
    gtk_stack_add_named(GTK_STACK(u->stack), ed, "note");
    GtkWidget *right = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_vexpand(u->stack, TRUE);
    gtk_box_append(GTK_BOX(right), u->stack);
    for (auto set : {gtk_widget_set_margin_bottom, gtk_widget_set_margin_start, gtk_widget_set_margin_end})
        set(bottom, 12);
    gtk_box_append(GTK_BOX(right), bottom);
    gtk_paned_set_end_child(GTK_PANED(pan), right);
    gtk_window_set_child(GTK_WINDOW(u->win), pan);

    // ---- the notes from the disk
    if (GDir *d = g_dir_open(notes_dir().c_str(), 0, nullptr)) {
        while (const char *name = g_dir_read_name(d)) {
            if (!g_str_has_suffix(name, ".note")) continue;
            auto n = std::make_unique<Note>();
            n->id = std::string(name, std::strlen(name) - 5);
            if (load_note(notes_dir() + "/" + name, *n)) add_row(std::move(n));
        }
        g_dir_close(d);
    }
    update_count();

    // ---- signals
    g_signal_connect(add, "clicked", G_CALLBACK(+[](GtkButton *, gpointer) { new_note(); }), nullptr);
    g_signal_connect(u->search, "search-changed", G_CALLBACK(+[](GtkSearchEntry *, gpointer) {
        gtk_list_box_invalidate_filter(GTK_LIST_BOX(g_ui->list));
    }), nullptr);
    g_signal_connect(u->sort, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer) {
        g_sort = static_cast<int>(gtk_drop_down_get_selected(GTK_DROP_DOWN(o)));
        gtk_list_box_invalidate_sort(GTK_LIST_BOX(g_ui->list));
    }), nullptr);
    g_signal_connect(u->list, "row-selected", G_CALLBACK(+[](GtkListBox *, GtkListBoxRow *r, gpointer) {
        if (r && g_ui) show(note_of(r));
    }), nullptr);
    g_signal_connect(u->title, "changed", G_CALLBACK(+[](GtkEditable *e, gpointer) {
        if (!g_ui || g_ui->filling || !g_ui->cur) return;
        g_ui->cur->title = gtk_editable_get_text(e);
        changed();
    }), nullptr);
    g_signal_connect(gtk_text_view_get_buffer(GTK_TEXT_VIEW(u->text)), "changed", G_CALLBACK(+[](GtkTextBuffer *b, gpointer) {
        if (!g_ui || g_ui->filling || !g_ui->cur) return;
        GtkTextIter s;
        GtkTextIter e;
        gtk_text_buffer_get_bounds(b, &s, &e);
        gchar *t = gtk_text_buffer_get_text(b, &s, &e, FALSE);
        g_ui->cur->text = t;
        g_free(t);
        changed();
        update_status();
    }), nullptr);
    g_signal_connect(u->pin, "toggled", G_CALLBACK(+[](GtkToggleButton *b, gpointer) {
        if (!g_ui || g_ui->filling || !g_ui->cur) return;
        g_ui->cur->pinned = gtk_toggle_button_get_active(b);
        save_note(*g_ui->cur);                          // not a change of the text: the date stays
        fill_row(*g_ui->cur);
        gtk_list_box_invalidate_sort(GTK_LIST_BOX(g_ui->list));
    }), nullptr);
    g_signal_connect(u->lock, "toggled", G_CALLBACK(+[](GtkToggleButton *b, gpointer) {
        if (!g_ui || g_ui->filling) return;
        set_secret(gtk_toggle_button_get_active(b));
    }), nullptr);
    g_signal_connect(date, "clicked", G_CALLBACK(+[](GtkButton *, gpointer) { insert_date(); }), nullptr);
    g_signal_connect(shot, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) {
        GBytes *png = report::window_picture(GTK_WINDOW(p));
        if (!png) { update_status("No picture: the OpusFM window is not shown"); return; }
        add_picture_bytes(png, ".png");
        g_bytes_unref(png);
    }), parent);
    g_signal_connect(pic, "clicked", G_CALLBACK(+[](GtkButton *, gpointer) { pick_picture(); }), nullptr);
    g_signal_connect(copy, "clicked", G_CALLBACK(+[](GtkButton *, gpointer) { copy_note(); }), nullptr);
    g_signal_connect(exp, "clicked", G_CALLBACK(+[](GtkButton *, gpointer) { export_note(); }), nullptr);
    g_signal_connect(del, "clicked", G_CALLBACK(+[](GtkButton *, gpointer) { delete_current(); }), nullptr);

    GtkEventController *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint kv, guint, GdkModifierType st,
                                                         gpointer) -> gboolean {
        if (!g_ui) return FALSE;
        bool ctrl = (st & GDK_CONTROL_MASK) != 0;
        if (ctrl && (kv == GDK_KEY_n || kv == GDK_KEY_N)) { new_note(); return TRUE; }
        if (ctrl && (kv == GDK_KEY_f || kv == GDK_KEY_F)) { gtk_widget_grab_focus(g_ui->search); return TRUE; }
        if (ctrl && (kv == GDK_KEY_s || kv == GDK_KEY_S)) { g_ui->dirty = true; flush(); return TRUE; }
        if (ctrl && (kv == GDK_KEY_d || kv == GDK_KEY_D)) { insert_date(); return TRUE; }
        if (kv == GDK_KEY_Escape) {
            GtkWidget *f = gtk_window_get_focus(GTK_WINDOW(g_ui->win));
            if (f && gtk_widget_is_ancestor(f, g_ui->search) && *gtk_editable_get_text(GTK_EDITABLE(g_ui->search))) {
                gtk_editable_set_text(GTK_EDITABLE(g_ui->search), "");
                return TRUE;
            }
            gtk_window_close(GTK_WINDOW(g_ui->win));
            return TRUE;
        }
        return FALSE;
    }), nullptr);
    gtk_widget_add_controller(u->win, keys);

    g_signal_connect(u->win, "close-request", G_CALLBACK(+[](GtkWindow *, gpointer) -> gboolean {
        flush();
        if (g_ui && g_ui->cur && is_empty(*g_ui->cur)) {   // a new note left empty: not kept
            Note *n = g_ui->cur;
            g_ui->cur = nullptr;
            remove_note(n, true);
        }
        return FALSE;
    }), nullptr);
    g_signal_connect(u->win, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer) {
        if (!g_ui) return;
        if (g_ui->timer) g_source_remove(g_ui->timer);
        delete g_ui;
        g_ui = nullptr;
    }), nullptr);

    // the first note of the list (the newest / pinned), or the empty page
    GtkListBoxRow *first = gtk_list_box_get_row_at_index(GTK_LIST_BOX(u->list), 0);
    gtk_window_present(GTK_WINDOW(u->win));
    if (first) {
        show(note_of(first));
        gtk_widget_grab_focus(u->text);
    } else {
        show(nullptr);
    }
}

}  // namespace notes
