// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "dlgframe.hh"
#include "textedit.hh"
#include "askpass.hh"
#include "syntaxtheme.hh"
#include "fileops.hh"
#include "closebtn.hh"
#include "winsize.hh"

#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <deque>
#include <set>
#include <string>
#include <vector>

#ifdef HAVE_GTKSOURCEVIEW
#include <gtksourceview/gtksource.h>
#endif

namespace textedit {

namespace {

constexpr gsize kMaxEdit = 30u * 1024 * 1024;      // bigger files are only viewed (cut)
constexpr gsize kHexBytes = 256u * 1024;           // how much of a binary file is shown as hex

// A window of documents with a tab for each file: one for the editor (F4, Win::edit) and one for the viewer (F3).
struct Win {
    GtkWidget *win = nullptr, *nb = nullptr;
    bool edit = false, closing = false;
};
Win *g_editor = nullptr, *g_viewer = nullptr;  // the editor's / the viewer's window while it is open

struct Doc {
    GtkWidget *win = nullptr, *view = nullptr, *search = nullptr, *status = nullptr, *save_btn = nullptr;
    GtkWidget *page = nullptr, *tab_label = nullptr;   // the page in the window's notebook, the name on its tab
    Win *w = nullptr;
    GtkTextBuffer *buf = nullptr;
    std::string path, enc = "UTF-8", language, note;
    bool edit = false, binary = false;
    bool root = false;              // a file of root: read / saved through sudo -A (the OpusFM password window)
    bool saving = false;            // sudo is saving it now
};

Doc *current_doc(Win *w) {
    int i = gtk_notebook_get_current_page(GTK_NOTEBOOK(w->nb));
    GtkWidget *p = i >= 0 ? gtk_notebook_get_nth_page(GTK_NOTEBOOK(w->nb), i) : nullptr;
    return p ? static_cast<Doc *>(g_object_get_data(G_OBJECT(p), "doc")) : nullptr;
}

// The document of a page something waited with (it holds a reference): null when its tab or window is closed by now.
Doc *open_page_doc(GtkWidget *page) {
    return gtk_widget_get_root(page) ? static_cast<Doc *>(g_object_get_data(G_OBJECT(page), "doc")) : nullptr;
}

std::vector<Doc *> docs_of(Win *w) {
    std::vector<Doc *> out;
    for (int i = 0, n = gtk_notebook_get_n_pages(GTK_NOTEBOOK(w->nb)); i < n; ++i)
        if (auto *d = static_cast<Doc *>(g_object_get_data(G_OBJECT(gtk_notebook_get_nth_page(GTK_NOTEBOOK(w->nb), i)), "doc")))
            out.push_back(d);
    return out;
}

[[maybe_unused]] bool dark_theme() {
    GtkSettings *s = gtk_settings_get_default();
    gboolean prefer = FALSE;
    gchar *name = nullptr;
    g_object_get(s, "gtk-application-prefer-dark-theme", &prefer, "gtk-theme-name", &name, nullptr);
    bool dark = prefer;
    if (name) {
        gchar *low = g_ascii_strdown(name, -1);
        if (std::strstr(low, "dark")) dark = true;
        g_free(low);
    }
    g_free(name);
    return dark;
}

std::string hex_dump(const char *data, gsize len) {
    std::string out;
    char line[128];
    for (gsize i = 0; i < len; i += 16) {
        int n = std::snprintf(line, sizeof line, "%08lx  ", static_cast<unsigned long>(i));
        std::string text;
        for (gsize j = 0; j < 16; ++j) {
            if (i + j < len) {
                unsigned char c = static_cast<unsigned char>(data[i + j]);
                n += std::snprintf(line + n, sizeof line - n, "%02x ", c);
                text += (c >= 32 && c < 127) ? static_cast<char>(c) : '.';
            } else {
                n += std::snprintf(line + n, sizeof line - n, "   ");
            }
            if (j == 7) n += std::snprintf(line + n, sizeof line - n, " ");
        }
        out += line;
        out += " |" + text + "|\n";
    }
    return out;
}

// `sudo -A -- <args>` with the OpusFM password window (sudo remembers it for a while), in the background: the windows
// go on working while it asks. `in` goes to its stdin; `done` gets success, its stdout and the reason of a failure.
// One at a time: several files of root opened together ask for the password once, not each in its own window.
struct SudoJob {
    std::vector<std::string> args;
    GBytes *in = nullptr;
    std::function<void(bool ok, GBytes *out, const std::string &why)> done;
};
std::deque<SudoJob> g_sudo;                     // the first one runs, the others wait

void sudo_next();

void sudo_finished(bool ok, GBytes *out, const std::string &why) {
    SudoJob job = std::move(g_sudo.front());
    job.done(ok, out, why);
    if (job.in) g_bytes_unref(job.in);
    g_sudo.pop_front();                         // only now: what `done` adds waits behind it
    if (!g_sudo.empty()) sudo_next();
}

// The last line of what sudo (or cat, tee) wrote to stderr.
std::string last_line(GBytes *b) {
    if (!b || !g_bytes_get_size(b)) return "";
    std::string s(static_cast<const char *>(g_bytes_get_data(b, nullptr)), g_bytes_get_size(b));
    while (!s.empty() && (s.back() == '\n' || s.back() == ' ')) s.pop_back();
    auto nl = s.rfind('\n');
    return nl == std::string::npos ? s : s.substr(nl + 1);
}

// "sudo: 3 incorrect password attempts" (in any language: a number after "sudo: "). It also comes without any password
// window when the system has locked the account after such attempts (pam_faillock; a cancelled window counts too).
std::string explain(const std::string &why) {
    if (why.rfind("sudo: ", 0) != 0 || why.size() < 7 || !g_ascii_isdigit(why[6])) return why;
    return "password refused or cancelled 3 times, the system may have locked it for 10 minutes";
}

void sudo_next() {
    const SudoJob &job = g_sudo.front();
    GSubprocessLauncher *l = g_subprocess_launcher_new(static_cast<GSubprocessFlags>(
        (job.in ? G_SUBPROCESS_FLAGS_STDIN_PIPE : 0) | G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE));
    std::string ap = askpass::program();
    if (!ap.empty()) g_subprocess_launcher_setenv(l, "SUDO_ASKPASS", ap.c_str(), TRUE);
    std::vector<const char *> av = {"sudo", "-A", "--"};
    for (const std::string &a : job.args) av.push_back(a.c_str());
    av.push_back(nullptr);
    GError *e = nullptr;
    GSubprocess *p = g_subprocess_launcher_spawnv(l, av.data(), &e);
    g_object_unref(l);
    if (!p) {
        std::string why = e->message;
        g_error_free(e);
        sudo_finished(false, nullptr, why);
        return;
    }
    g_subprocess_communicate_async(p, job.in, nullptr, [](GObject *src, GAsyncResult *res, gpointer) {
        GSubprocess *sp = G_SUBPROCESS(src);
        GBytes *out = nullptr, *errs = nullptr;
        GError *err = nullptr;
        bool ok = g_subprocess_communicate_finish(sp, res, &out, &errs, &err) && g_subprocess_get_successful(sp);
        std::string why = ok ? "" : explain(last_line(errs));
        if (!ok && why.empty()) why = err ? err->message : "sudo failed";
        g_clear_error(&err);
        sudo_finished(ok, out, why);
        if (out) g_bytes_unref(out);
        if (errs) g_bytes_unref(errs);
        g_object_unref(sp);
    }, nullptr);
}

void run_sudo(std::vector<std::string> args, GBytes *in, std::function<void(bool, GBytes *, const std::string &)> done) {
    g_sudo.push_back({std::move(args), in ? g_bytes_ref(in) : nullptr, std::move(done)});
    if (g_sudo.size() == 1) sudo_next();
}

void update_title(Doc *d) {
    gchar *base = g_path_get_basename(d->path.c_str());
    bool mod = gtk_text_buffer_get_modified(d->buf);
    if (d->tab_label) {
        std::string t = std::string(mod ? "● " : "") + base;
        gtk_label_set_text(GTK_LABEL(d->tab_label), t.c_str());
        // as wide as the name (GTK would give a scrolling tab row only "…"), a long name cut at 30 characters
        int n = static_cast<int>(g_utf8_strlen(t.c_str(), -1));
        gtk_label_set_width_chars(GTK_LABEL(d->tab_label), n < 30 ? n : 30);
    }
    if (d->w && current_doc(d->w) == d) {           // the window shows the name of the tab in front
        std::string t = std::string(mod ? "* " : "") + base + (d->root ? " (root)" : "") +
                        (d->w->edit ? " - OpusFM editor" : " - OpusFM viewer");
        dlgframe::set_title(GTK_WINDOW(d->win), t.c_str());
    }
    g_free(base);
}

void update_status(Doc *d) {
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_mark(d->buf, &it, gtk_text_buffer_get_insert(d->buf));
    int line = gtk_text_iter_get_line(&it) + 1;
    int col = gtk_text_iter_get_line_offset(&it) + 1;
    std::string s = d->enc + "   |   " + std::to_string(gtk_text_buffer_get_line_count(d->buf)) + " lines   |   Ln " +
                    std::to_string(line) + ", Col " + std::to_string(col);
    if (!d->language.empty()) s += "   |   " + d->language;
    if (!d->note.empty()) s += "   |   " + d->note;
    gtk_label_set_text(GTK_LABEL(d->status), s.c_str());
}

// Puts the content of the file (`data`, freed here) into the buffer. False (and a message in *err): it cannot be shown.
bool load(Doc *d, gchar *data, gsize len, std::string *err) {
    // the editor on a file of root (/etc …): it is saved through sudo, the password window asks then
    // (a new file, not there yet: root's only when its folder is not writable)
    bool fresh = d->edit && !g_file_test(d->path.c_str(), G_FILE_TEST_EXISTS);
    gchar *dir = g_path_get_dirname(d->path.c_str());
    if (d->edit && access(fresh ? dir : d->path.c_str(), W_OK) != 0) d->root = true;
    g_free(dir);
    if (d->root) d->note = "root's file: Save asks for your password";
    else if (fresh) d->note = "new file: Save creates it";
    std::string text;
    bool truncated = false;
    if (len > kMaxEdit) {
        if (d->edit) {
            g_free(data);
            *err = "The file is too big for the editor (over 30 MB). Use the viewer.";
            return false;
        }
        len = kMaxEdit;
        truncated = true;
    }
    d->binary = len > 0 && std::memchr(data, 0, len < 8192 ? len : 8192) != nullptr;
    gchar *conv = nullptr;
    if (d->binary) {
        text = hex_dump(data, len < kHexBytes ? len : kHexBytes);
        d->note = len > kHexBytes ? "binary file (hex dump of the first 256 kB)" : "binary file (hex dump)";
        d->enc = "bytes";
    } else if (g_utf8_validate(data, static_cast<gssize>(len), nullptr)) {
        text.assign(data, len);
    } else {
        // Not UTF-8: Central European Windows text first, then ISO-8859-1 (which accepts every byte).
        for (const char *cs : {"CP1250", "ISO-8859-2", "ISO-8859-1"}) {
            conv = g_convert(data, static_cast<gssize>(len), "UTF-8", cs, nullptr, nullptr, nullptr);
            if (conv) { d->enc = cs; break; }
        }
        if (conv) text = conv;
        else text.assign(data, len);
    }
    if (truncated) d->note = "shown only the first 30 MB";
    d->edit = d->edit && !d->binary && !truncated;

    // Language: from the name and the content type, then from a "#!" line.
#ifdef HAVE_GTKSOURCEVIEW
    GtkSourceBuffer *sb = GTK_SOURCE_BUFFER(d->buf);
    if (!d->binary) {
        GtkSourceLanguageManager *lm = gtk_source_language_manager_get_default();
        gchar *base = g_path_get_basename(d->path.c_str());
        gboolean uncertain = FALSE;
        gchar *ct = g_content_type_guess(d->path.c_str(), reinterpret_cast<const guchar *>(data),
                                         len < 4096 ? len : 4096, &uncertain);
        GtkSourceLanguage *lang = gtk_source_language_manager_guess_language(lm, base, ct);
        if (!lang && text.compare(0, 2, "#!") == 0) {
            std::string first = text.substr(0, text.find('\n'));
            const char *id = nullptr;
            if (first.find("python") != std::string::npos) id = "python3";
            else if (first.find("perl") != std::string::npos) id = "perl";
            else if (first.find("ruby") != std::string::npos) id = "ruby";
            else if (first.find("node") != std::string::npos) id = "js";
            else if (first.find("sh") != std::string::npos) id = "sh";
            if (id) lang = gtk_source_language_manager_get_language(lm, id);
        }
        // JSON that the name calls something else (composer.lock is JSON, Cargo.lock is TOML): the content decides
        if (!lang || g_strcmp0(gtk_source_language_get_id(lang), "toml") == 0 || g_strcmp0(gtk_source_language_get_id(lang), "ini") == 0) {
            size_t i = text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;   // a BOM
            while (i < text.size() && g_ascii_isspace(text[i])) ++i;
            if (i < text.size() && text[i] == '{')
                if (GtkSourceLanguage *json = gtk_source_language_manager_get_language(lm, "json")) lang = json;
        }
        if (lang) {
            gtk_source_buffer_set_language(sb, lang);
            d->language = gtk_source_language_get_name(lang);
        }
        g_free(ct);
        g_free(base);
    }
    gtk_text_buffer_begin_irreversible_action(d->buf);
#endif
    gtk_text_buffer_set_text(d->buf, text.c_str(), static_cast<gint>(text.size()));
#ifdef HAVE_GTKSOURCEVIEW
    gtk_text_buffer_end_irreversible_action(d->buf);
#endif
    gtk_text_buffer_set_modified(d->buf, FALSE);
    GtkTextIter start;
    gtk_text_buffer_get_start_iter(d->buf, &start);
    gtk_text_buffer_place_cursor(d->buf, &start);
    g_free(conv);
    g_free(data);
    return true;
}

std::function<void(const std::string &)> g_saved_hook;

using Done = std::function<void(bool ok)>;

void saved(Doc *d, bool ok, const std::string &why) {
    if (ok) {
        gtk_text_buffer_set_modified(d->buf, FALSE);
        d->note = d->root ? "saved as root" : "saved";
        if (g_saved_hook) g_saved_hook(d->path);
    } else {
        d->note = "cannot save: " + why;
    }
    update_title(d);
    update_status(d);
}

// Through sudo, in the background; until it is done the text cannot be changed. `done` is not called when the tab
// was closed meanwhile.
void save_as_root(Doc *d, GBytes *bytes, Done done) {
    auto busy = [](Doc *doc, bool on) {
        doc->saving = on;
        gtk_text_view_set_editable(GTK_TEXT_VIEW(doc->view), !on);
        gtk_widget_set_sensitive(doc->save_btn, !on);
    };
    busy(d, true);
    d->note = "waiting for the password …";
    update_status(d);
    GtkWidget *page = GTK_WIDGET(g_object_ref(d->page));
    // tee writes into the same file: its owner and permissions stay as they are
    run_sudo({"tee", "--", d->path}, bytes, [page, busy, done](bool ok, GBytes *, const std::string &why) {
        if (Doc *doc = open_page_doc(page)) {
            busy(doc, false);
            saved(doc, ok, why);
            if (done) done(ok);
        }
        g_object_unref(page);
    });
}

// Saves the file; `done` (may be empty) gets the result: at once, for a file of root after the password.
void save(Doc *d, Done done = {}) {
    if (!d->edit || d->saving) return;
    GtkTextIter a, b;
    gtk_text_buffer_get_bounds(d->buf, &a, &b);
    gchar *text = gtk_text_buffer_get_text(d->buf, &a, &b, TRUE);
    gsize len = std::strlen(text);
    if (d->enc != "UTF-8") {
        gchar *conv = g_convert(text, -1, d->enc.c_str(), "UTF-8", nullptr, &len, nullptr);
        g_free(text);
        if (!conv) {
            d->note = "cannot convert the text back to " + d->enc;
            update_status(d);
            if (done) done(false);
            return;
        }
        text = conv;
    }
    GBytes *bytes = g_bytes_new_take(text, len);
    if (!d->root) {
        GError *e = nullptr;
        GFile *f = g_file_new_for_path(d->path.c_str());
        bool ok = g_file_replace_contents(f, text, len, nullptr, FALSE, G_FILE_CREATE_NONE, nullptr, nullptr, &e);
        g_object_unref(f);
        d->root = !ok && g_error_matches(e, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED);   // not allowed: as root
        std::string why = e ? e->message : "";
        g_clear_error(&e);
        if (!d->root) {
            g_bytes_unref(bytes);
            saved(d, ok, why);
            if (done) done(ok);                   // the last thing: it may close the tab (d is gone then)
            return;
        }
    }
    save_as_root(d, bytes, done);
    g_bytes_unref(bytes);
}

// The matches of the search, coloured in the text (the selection alone is hardly seen while the search field has the
// focus): every match a soft yellow, the current one orange. Tags above the syntax colours (the highest priority).
GtkTextTag *search_tag(GtkTextBuffer *buf, const char *name, const char *bg, const char *fg) {
    GtkTextTagTable *tt = gtk_text_buffer_get_tag_table(buf);
    GtkTextTag *t = gtk_text_tag_table_lookup(tt, name);
    if (!t) t = gtk_text_buffer_create_tag(buf, name, "background", bg, fg ? "foreground" : nullptr, fg, nullptr);
    gtk_text_tag_set_priority(t, gtk_text_tag_table_get_size(tt) - 1);
    return t;
}

void mark_matches(Doc *d, const char *q) {
    GtkTextIter a, b;
    gtk_text_buffer_get_bounds(d->buf, &a, &b);
    GtkTextTag *all = search_tag(d->buf, "opusfm-match", "rgba(246,211,45,0.35)", nullptr);
    GtkTextTag *cur = search_tag(d->buf, "opusfm-match-current", "#ffa348", "#000000");
    gtk_text_buffer_remove_tag(d->buf, all, &a, &b);
    gtk_text_buffer_remove_tag(d->buf, cur, &a, &b);
    if (!q || !*q) return;
    auto flags = static_cast<GtkTextSearchFlags>(GTK_TEXT_SEARCH_TEXT_ONLY | GTK_TEXT_SEARCH_CASE_INSENSITIVE);
    GtkTextIter s = a, ms, me;
    for (int n = 0; n < 10000 && gtk_text_iter_forward_search(&s, q, flags, &ms, &me, nullptr); ++n) {
        gtk_text_buffer_apply_tag(d->buf, all, &ms, &me);
        s = me;
    }
}

// Find the text of the search entry. incremental: restart from the start of the current match.
void find(Doc *d, bool forward, bool incremental) {
    const char *q = gtk_editable_get_text(GTK_EDITABLE(d->search));
    if (incremental) mark_matches(d, q);           // the query changed: colour all its matches (none: clear)
    if (!q || !*q) return;
    GtkTextIter s, e, ms, me;
    if (gtk_text_buffer_get_selection_bounds(d->buf, &s, &e)) {
        if (forward && !incremental) s = e;       // incremental: keep the start of the current match
    } else {
        gtk_text_buffer_get_iter_at_mark(d->buf, &s, gtk_text_buffer_get_insert(d->buf));
    }
    auto flags = static_cast<GtkTextSearchFlags>(GTK_TEXT_SEARCH_TEXT_ONLY | GTK_TEXT_SEARCH_CASE_INSENSITIVE);
    bool found = forward ? gtk_text_iter_forward_search(&s, q, flags, &ms, &me, nullptr)
                         : gtk_text_iter_backward_search(&s, q, flags, &ms, &me, nullptr);
    if (!found) {                                   // wrap around
        GtkTextIter edge;
        if (forward) gtk_text_buffer_get_start_iter(d->buf, &edge);
        else gtk_text_buffer_get_end_iter(d->buf, &edge);
        found = forward ? gtk_text_iter_forward_search(&edge, q, flags, &ms, &me, nullptr)
                        : gtk_text_iter_backward_search(&edge, q, flags, &ms, &me, nullptr);
    }
    if (found) {
        GtkTextTag *cur = search_tag(d->buf, "opusfm-match-current", "#ffa348", "#000000");
        GtkTextIter a, b;
        gtk_text_buffer_get_bounds(d->buf, &a, &b);
        gtk_text_buffer_remove_tag(d->buf, cur, &a, &b);
        gtk_text_buffer_apply_tag(d->buf, cur, &ms, &me);
        gtk_text_buffer_select_range(d->buf, &ms, &me);
        gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(d->view), &ms, 0.1, FALSE, 0.0, 0.0);
        d->note.clear();
    } else {
        d->note = "not found";
    }
    update_status(d);
}

void on_search_changed(GtkSearchEntry *, gpointer p) { find(static_cast<Doc *>(p), true, true); }
void on_search_activate(GtkWidget *, gpointer p) { find(static_cast<Doc *>(p), true, false); }
void on_next(GtkButton *, gpointer p) { find(static_cast<Doc *>(p), true, false); }
void on_prev(GtkButton *, gpointer p) { find(static_cast<Doc *>(p), false, false); }
void on_save(GtkButton *, gpointer p) { save(static_cast<Doc *>(p)); }
void on_modified(GtkTextBuffer *, gpointer p) { update_title(static_cast<Doc *>(p)); }
void on_cursor(GObject *, GParamSpec *, gpointer p) { update_status(static_cast<Doc *>(p)); }

bool g_wrap = false;                         // the last choice of the user (remembered in buttons.conf)
std::function<void(bool)> g_wrap_hook;

void on_wrap(GtkToggleButton *b, gpointer p) {
    Doc *d = static_cast<Doc *>(p);
    bool on = gtk_toggle_button_get_active(b);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(d->view), on ? GTK_WRAP_WORD_CHAR : GTK_WRAP_NONE);
    if (on != g_wrap) {
        g_wrap = on;
        if (g_wrap_hook) g_wrap_hook(on);
    }
}

void on_destroy(GtkWidget *page, gpointer p) {
    Doc *d = static_cast<Doc *>(p);
    g_signal_handlers_disconnect_by_data(d->buf, d);     // the buffer may still emit while it is torn down
    g_object_set_data(G_OBJECT(page), "doc", nullptr);  // a waiting idle (switch-page) finds nothing
    delete d;
}

// Takes the tab away (the last one: the window).
void remove_doc(Doc *d) {
    Win *w = d->w;
    if (gtk_notebook_get_n_pages(GTK_NOTEBOOK(w->nb)) <= 1) {
        w->closing = true;
        gtk_window_destroy(GTK_WINDOW(w->win));
        return;
    }
    gtk_notebook_remove_page(GTK_NOTEBOOK(w->nb), gtk_notebook_page_num(GTK_NOTEBOOK(w->nb), d->page));
    if (Doc *c = current_doc(w)) gtk_widget_grab_focus(c->view);
}

// Close / Esc / Ctrl+W / ✕ on the tab: unsaved changes are asked about first.
void close_doc(Doc *d) {
    if (!d->edit || !gtk_text_buffer_get_modified(d->buf)) { remove_doc(d); return; }
    gtk_notebook_set_current_page(GTK_NOTEBOOK(d->w->nb), gtk_notebook_page_num(GTK_NOTEBOOK(d->w->nb), d->page));
    gchar *base = g_path_get_basename(d->path.c_str());
    std::string q = std::string("Save changes to ") + base + "?";
    g_free(base);
    fileops::ask(GTK_WINDOW(d->win), "Save changes", q, {"Cancel", "Discard", "Save"}, 0, 2, [d](int r) {
        if (r == 1) remove_doc(d);
        if (r == 2) save(d, [d](bool ok) { if (ok) remove_doc(d); });
    });
}

// Saves the unsaved files of the editor's window one after another, then closes it. A file that could not be saved
// stops it: its tab comes in front, the reason is in its status.
void save_all_and_close(Win *w) {
    for (Doc *d : docs_of(w))
        if (d->edit && gtk_text_buffer_get_modified(d->buf)) {
            save(d, [w, d](bool ok) {
                if (ok) { save_all_and_close(w); return; }
                gtk_notebook_set_current_page(GTK_NOTEBOOK(w->nb), gtk_notebook_page_num(GTK_NOTEBOOK(w->nb), d->page));
            });
            return;
        }
    w->closing = true;
    gtk_window_destroy(GTK_WINDOW(w->win));
}

// The whole window (its ✕, the compositor): one question for all the unsaved files.
gboolean on_close(GtkWindow *, gpointer p) {
    Win *w = static_cast<Win *>(p);
    if (w->closing) return FALSE;
    std::vector<Doc *> mod;
    for (Doc *d : docs_of(w))
        if (d->edit && gtk_text_buffer_get_modified(d->buf)) mod.push_back(d);
    if (mod.empty()) return FALSE;
    std::string q;
    if (mod.size() == 1) {
        gchar *base = g_path_get_basename(mod[0]->path.c_str());
        q = std::string("Save changes to ") + base + "?";
        g_free(base);
    } else {
        q = "Save changes to " + std::to_string(mod.size()) + " files?\n";
        for (Doc *d : mod) {
            gchar *base = g_path_get_basename(d->path.c_str());
            q += std::string("\n") + base;
            g_free(base);
        }
    }
    fileops::ask(GTK_WINDOW(w->win), "Save changes", q, {"Cancel", "Discard", "Save"}, 0, 2, [w](int r) {
        if (r == 2) save_all_and_close(w);
        if (r != 1) return;
        w->closing = true;
        gtk_window_destroy(GTK_WINDOW(w->win));
    });
    return TRUE;                                    // stays open until answered
}

gboolean on_key(GtkEventControllerKey *, guint keyval, guint, GdkModifierType state, gpointer p) {
    Win *w = static_cast<Win *>(p);
    Doc *d = current_doc(w);
    if (!d) return FALSE;
    bool ctrl = (state & GDK_CONTROL_MASK) != 0, shift = (state & GDK_SHIFT_MASK) != 0;
    if (ctrl && (keyval == GDK_KEY_Tab || keyval == GDK_KEY_ISO_Left_Tab)) {   // the next / previous tab
        int n = gtk_notebook_get_n_pages(GTK_NOTEBOOK(w->nb));
        if (n > 1) {
            int i = gtk_notebook_get_current_page(GTK_NOTEBOOK(w->nb));
            gtk_notebook_set_current_page(GTK_NOTEBOOK(w->nb), (i + (shift || keyval == GDK_KEY_ISO_Left_Tab ? n - 1 : 1)) % n);
            if (Doc *c = current_doc(w)) gtk_widget_grab_focus(c->view);
        }
        return TRUE;
    }
    if (ctrl && (keyval == GDK_KEY_s || keyval == GDK_KEY_S)) { save(d); return TRUE; }
    if (ctrl && (keyval == GDK_KEY_f || keyval == GDK_KEY_F)) {
        gtk_widget_grab_focus(d->search);
        return TRUE;
    }
    if (ctrl && (keyval == GDK_KEY_w || keyval == GDK_KEY_W)) { close_doc(d); return TRUE; }
    if (keyval == GDK_KEY_F3) {
        find(d, !shift, false);
        return TRUE;
    }
    if (keyval == GDK_KEY_Escape) {
        GtkWidget *f = gtk_window_get_focus(GTK_WINDOW(w->win));
        if (f && (f == d->search || gtk_widget_is_ancestor(f, d->search))) {
            gtk_widget_grab_focus(d->view);
            return TRUE;
        }
        close_doc(d);
        return TRUE;
    }
    return FALSE;
}

Win *new_window(GtkWindow *parent, bool edit) {
    auto *w = new Win;
    w->edit = edit;
    w->win = gtk_window_new();
    if (parent) gtk_window_set_transient_for(GTK_WINDOW(w->win), parent);
    int ww = 0, wh = 0;
    winsize::get(edit ? winsize::Editor : winsize::Viewer, 1000, 720, &ww, &wh);
    gtk_window_set_default_size(GTK_WINDOW(w->win), ww, wh);
    // the title bar of all OpusFM windows (on Hyprland inside the window: no gap while it is dragged); the title is set
    // with the file
    dlgframe::header(GTK_WINDOW(w->win), "OpusFM");
    g_object_set_data(G_OBJECT(w->win), "dlgframe-no-esc", GINT_TO_POINTER(1));   // its keys as before: Esc is not "close" here
    static bool css = false;
    if (!css) {                                  // tabs easy to read and to hit
        css = true;
        GtkCssProvider *cp = gtk_css_provider_new();
        gtk_css_provider_load_from_string(cp,
            "notebook.doc-tabs > header > tabs > tab { padding: 4px 6px 4px 12px; min-height: 30px; }"
            "notebook.doc-tabs > header > tabs > tab label { font-weight: 500; }"
            "notebook.doc-tabs > header > tabs > tab:checked label { font-weight: 700; }"
            "notebook.doc-tabs > header > tabs > tab button { min-width: 22px; min-height: 22px; padding: 0; }");
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(cp);
    }
    w->nb = gtk_notebook_new();
    gtk_widget_add_css_class(w->nb, "doc-tabs");
    gtk_notebook_set_scrollable(GTK_NOTEBOOK(w->nb), TRUE);
    gtk_notebook_set_show_border(GTK_NOTEBOOK(w->nb), FALSE);
    gtk_window_set_child(GTK_WINDOW(w->win), w->nb);
    // another tab in front: the window's title and the cursor go with it
    g_signal_connect(w->nb, "switch-page", G_CALLBACK(+[](GtkNotebook *, GtkWidget *page, guint, gpointer) {
        if (auto *d = static_cast<Doc *>(g_object_get_data(G_OBJECT(page), "doc")))
            g_idle_add_once([](gpointer p) {
                auto *pg = static_cast<GtkWidget *>(p);
                if (Doc *dd = open_page_doc(pg)) update_title(dd);
                g_object_unref(pg);
            }, g_object_ref(d->page));
    }), nullptr);
    g_signal_connect(w->win, "close-request", G_CALLBACK(on_close), w);
    g_signal_connect(w->win, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer p) {
        auto *w = static_cast<Win *>(p);
        if (g_editor == w) g_editor = nullptr;
        if (g_viewer == w) g_viewer = nullptr;
        // the pages (and their documents) go with the window (GTK may have taken the notebook away already: it is
        // not touched here); while they go, nothing of them looks back at the Win (the buffers' signals are off)
        delete w;
    }), w);
    GtkEventController *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_key), w);
    gtk_widget_add_controller(w->win, keys);
    return w;
}

// The tab of a document: its name (● = unsaved), ✕; the full path as the tooltip; a middle click closes it.
GtkWidget *tab_of(Doc *d) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    d->tab_label = gtk_label_new("");
    gtk_label_set_ellipsize(GTK_LABEL(d->tab_label), PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_max_width_chars(GTK_LABEL(d->tab_label), 30);
    gtk_box_append(GTK_BOX(box), d->tab_label);
    GtkWidget *x = gtk_button_new_from_icon_name("opusfm-close-symbolic");
    gtk_widget_add_css_class(x, "flat");
    gtk_widget_add_css_class(x, "circular");
    gtk_widget_set_focusable(x, FALSE);
    gtk_widget_set_tooltip_text(x, "Close the tab (Ctrl+W)");
    g_signal_connect_swapped(x, "clicked", G_CALLBACK(+[](gpointer p) { close_doc(static_cast<Doc *>(p)); }), d);
    gtk_box_append(GTK_BOX(box), x);
    gtk_widget_set_tooltip_text(box, d->path.c_str());
    GtkGesture *mid = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(mid), GDK_BUTTON_MIDDLE);
    g_signal_connect(mid, "released", G_CALLBACK(+[](GtkGestureClick *, int, double, double, gpointer p) {
        close_doc(static_cast<Doc *>(p));
    }), d);
    gtk_widget_add_controller(box, GTK_EVENT_CONTROLLER(mid));
    return box;
}

// Opens the document with its content (`data`, freed here) in a tab of the editor / the viewer.
void open_doc(GtkWindow *parent, const std::string &path, bool edit, bool root, gchar *data, gsize len) {
    Win *&slot = edit ? g_editor : g_viewer;
    Doc *d = new Doc;
    d->path = path;
    d->edit = edit;
    d->root = root;

    GtkWidget *view;
#ifdef HAVE_GTKSOURCEVIEW
    GtkSourceBuffer *sb = gtk_source_buffer_new(nullptr);
    gtk_source_buffer_set_highlight_syntax(sb, TRUE);
    gtk_source_buffer_set_highlight_matching_brackets(sb, TRUE);
    // the syntax colours chosen in Settings (One Dark, terminal colours …), else Adwaita light / dark
    if (GtkSourceStyleScheme *scheme = syntaxtheme::scheme(dark_theme())) gtk_source_buffer_set_style_scheme(sb, scheme);
    view = gtk_source_view_new_with_buffer(sb);
    GtkSourceView *sv = GTK_SOURCE_VIEW(view);
    gtk_source_view_set_show_line_numbers(sv, TRUE);
    gtk_source_view_set_highlight_current_line(sv, TRUE);
    gtk_source_view_set_auto_indent(sv, TRUE);
    gtk_source_view_set_indent_on_tab(sv, TRUE);
    gtk_source_view_set_tab_width(sv, 4);
    gtk_source_view_set_smart_home_end(sv, GTK_SOURCE_SMART_HOME_END_BEFORE);
    d->buf = GTK_TEXT_BUFFER(sb);
#else
    view = gtk_text_view_new();
    d->buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
#endif
    d->view = view;
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(view), TRUE);
    gtk_widget_add_css_class(view, "opusfm-code");      // Settings → Fonts → Editor and viewer
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(view), 6);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(view), 6);

    std::string err;
    if (!load(d, data, len, &err)) {
        fileops::show_message(parent, "Cannot open", path + ": " + err);
        g_object_ref_sink(view);
        g_object_unref(view);
        delete d;
        return;
    }
    gtk_text_view_set_editable(GTK_TEXT_VIEW(view), d->edit);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(view), TRUE);

    // a tab in the one window of the editor / the viewer (opened now if there is none)
    if (!slot) slot = new_window(parent, edit);
    Win *w = slot;
    d->w = w;
    d->win = w->win;

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    for (auto set : {gtk_widget_set_margin_top, gtk_widget_set_margin_bottom,
                     gtk_widget_set_margin_start, gtk_widget_set_margin_end})
        set(bar, 5);
    if (d->edit) {
        d->save_btn = gtk_button_new_with_label("Save");
        gtk_widget_set_tooltip_text(d->save_btn, "Ctrl+S");
        g_signal_connect(d->save_btn, "clicked", G_CALLBACK(on_save), d);
        gtk_box_append(GTK_BOX(bar), d->save_btn);
    }
    d->search = gtk_search_entry_new();
    gtk_widget_set_hexpand(d->search, TRUE);
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(d->search), "Find (Ctrl+F, F3 next, Shift+F3 previous)");
    g_signal_connect(d->search, "search-changed", G_CALLBACK(on_search_changed), d);
    g_signal_connect(d->search, "activate", G_CALLBACK(on_search_activate), d);
    GtkWidget *prev = gtk_button_new_from_icon_name("go-up-symbolic");
    GtkWidget *next = gtk_button_new_from_icon_name("go-down-symbolic");
    g_signal_connect(prev, "clicked", G_CALLBACK(on_prev), d);
    g_signal_connect(next, "clicked", G_CALLBACK(on_next), d);
    GtkWidget *wrap = gtk_toggle_button_new_with_label("Wrap");   // a normal button, pressed (darker) = on
    gtk_widget_set_focusable(wrap, FALSE);
    gtk_widget_set_tooltip_text(wrap, "Word wrap on / off (remembered)");
    g_signal_connect(wrap, "toggled", G_CALLBACK(on_wrap), d);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(wrap), g_wrap);
    gtk_box_append(GTK_BOX(bar), d->search);
    gtk_box_append(GTK_BOX(bar), prev);
    gtk_box_append(GTK_BOX(bar), next);
    gtk_box_append(GTK_BOX(bar), wrap);
    // Close in the bar, next to Wrap (not in a row of its own at the bottom): more room for the text
    GtkWidget *close = gtk_button_new_with_label("Close");
    gtk_widget_set_tooltip_text(close, "Close this tab (Esc, Ctrl+W)");
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(+[](gpointer p) { close_doc(static_cast<Doc *>(p)); }), d);
    gtk_box_append(GTK_BOX(bar), close);

    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), view);

    d->status = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(d->status), 0.0f);
    gtk_widget_set_margin_start(d->status, 8);
    gtk_widget_set_margin_end(d->status, 8);
    gtk_widget_set_margin_top(d->status, 3);
    gtk_widget_set_margin_bottom(d->status, 3);

    gtk_box_append(GTK_BOX(vbox), bar);
    gtk_box_append(GTK_BOX(vbox), scroll);
    gtk_box_append(GTK_BOX(vbox), d->status);
    d->page = vbox;
    g_object_set_data(G_OBJECT(vbox), "doc", d);
    int idx = gtk_notebook_append_page(GTK_NOTEBOOK(w->nb), vbox, tab_of(d));
    gtk_notebook_set_tab_reorderable(GTK_NOTEBOOK(w->nb), vbox, TRUE);

    g_signal_connect(d->buf, "modified-changed", G_CALLBACK(on_modified), d);
    g_signal_connect(d->buf, "notify::cursor-position", G_CALLBACK(on_cursor), d);
    g_signal_connect(vbox, "destroy", G_CALLBACK(on_destroy), d);

    gtk_notebook_set_current_page(GTK_NOTEBOOK(w->nb), idx);
    update_title(d);
    update_status(d);
    gtk_window_present(GTK_WINDOW(w->win));
    gtk_widget_grab_focus(view);
}

}  // namespace

void set_wrap(bool on) { g_wrap = on; }
void on_wrap_change(std::function<void(bool)> hook) { g_wrap_hook = std::move(hook); }
void on_saved(std::function<void(const std::string &)> hook) { g_saved_hook = std::move(hook); }

bool highlighting_available() {
#ifdef HAVE_GTKSOURCEVIEW
    return true;
#else
    return false;
#endif
}

void open(GtkWindow *parent, const std::string &path, bool edit) {
    if (Win *w = edit ? g_editor : g_viewer)             // already in a tab: that tab in front
        for (Doc *o : docs_of(w))
            if (o->path == path) {
                gtk_notebook_set_current_page(GTK_NOTEBOOK(w->nb), gtk_notebook_page_num(GTK_NOTEBOOK(w->nb), o->page));
                gtk_window_present(GTK_WINDOW(w->win));
                gtk_widget_grab_focus(o->view);
                return;
            }
    gchar *data = nullptr;
    gsize len = 0;
    GError *e = nullptr;
    if (g_file_get_contents(path.c_str(), &data, &len, &e)) {
        open_doc(parent, path, edit, false, data, len);
        return;
    }
    std::string err = e->message;
    bool denied = g_error_matches(e, G_FILE_ERROR, G_FILE_ERROR_ACCES);
    // the editor on a file that is not there yet (opusfm --edit new.txt): an empty one, Save creates it (as nano, vim)
    if (edit && g_error_matches(e, G_FILE_ERROR, G_FILE_ERROR_NOENT)) {
        gchar *dir = g_path_get_dirname(path.c_str());
        bool folder = g_file_test(dir, G_FILE_TEST_IS_DIR);
        g_free(dir);
        if (folder) {
            g_error_free(e);
            open_doc(parent, path, edit, false, g_strdup(""), 0);
            return;
        }
    }
    g_error_free(e);
    if (!denied || !edit) {
        fileops::show_message(parent, "Cannot open", path + ": " + err);
        return;
    }
    // a file only root may read: read it as root (the password window asks); the window may be closed meanwhile
    static std::set<std::string> asking;
    if (!asking.insert(path).second) return;             // it is being asked for already
    auto *ref = new GWeakRef;
    g_weak_ref_init(ref, parent);
    bool had_parent = parent != nullptr;
    run_sudo({"cat", "--", path}, nullptr, [ref, had_parent, path, err](bool ok, GBytes *out, const std::string &why) {
        asking.erase(path);
        auto *win = static_cast<GtkWindow *>(g_weak_ref_get(ref));
        g_weak_ref_clear(ref);
        delete ref;
        if (had_parent && !win) return;
        if (ok) {
            gsize n = 0;
            const void *bytes = g_bytes_get_data(out, &n);
            auto *copy = static_cast<gchar *>(g_malloc(n + 1));      // with the closing zero, as g_file_get_contents
            if (n) std::memcpy(copy, bytes, n);
            copy[n] = 0;
            open_doc(win, path, true, true, copy, n);
        } else {
            fileops::show_message(win, "Cannot open", path + ": " + err + " – as root: " + why);
        }
        if (win) g_object_unref(win);
    });
}

bool waiting() { return !g_sudo.empty(); }

}  // namespace textedit
