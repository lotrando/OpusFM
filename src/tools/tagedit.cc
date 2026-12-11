// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "tagedit.hh"
#include "fileops.hh"

#ifndef HAVE_TAGLIB

namespace tagedit {
void open(GtkWindow *parent, const std::vector<std::string> &, std::function<void()>) {
    fileops::show_message(parent, "Cannot edit tags", "This OpusFM was built without TagLib (USE flag taglib).");
}
}  // namespace tagedit

#else

#include "dlgframe.hh"

#include <glib/gstdio.h>
#include <unistd.h>

#include <fileref.h>
#include <tpropertymap.h>
#include <tvariant.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <set>

namespace tagedit {

namespace {

enum Field { Track, Title, Artist, Album, AlbumArtist, Year, Genre, Disc, Comment, kFields };
struct FieldDef { const char *label, *key; bool each; int col_width; };   // each: its own in every file (not for many at once)
const FieldDef kDef[kFields] = {
    {"Track", "TRACKNUMBER", true, 60},   {"Title", "TITLE", true, 220},       {"Artist", "ARTIST", false, 150},
    {"Album", "ALBUM", false, 170},       {"Album artist", "ALBUMARTIST", false, 0}, {"Year", "DATE", false, 60},
    {"Genre", "GENRE", false, 110},       {"Disc", "DISCNUMBER", false, 0},    {"Comment", "COMMENT", false, 0},
};
const int kShown[] = {Title, Artist, Album, AlbumArtist, Year, Genre, Track, Disc, Comment};     // the form, from the top
const int kColumns[] = {-1, Track, Title, Artist, Album, Year, Genre};                           // the list; -1 = the file

const char *const kGenres[] = {
    "Alternative", "Ambient", "Audiobook", "Blues", "Classical", "Country", "Dance", "Death Metal", "Disco", "Drum & Bass",
    "Electronic", "Folk", "Funk", "Game", "Heavy Metal", "Hip-Hop", "House", "Instrumental", "Jazz", "Metal",
    "New Age", "Oldies", "Pop", "Punk", "R&B", "Rap", "Reggae", "Rock", "Soul", "Soundtrack", "Techno", "Thrash Metal", "Trance"};

struct Row {
    std::string path, name;
    std::string val[kFields], old[kFields];
    int cover = 0;                       // 0 as it is, 1 the new one, 2 removed
    std::string pic, mime;               // the new cover
    bool changed() const {
        for (int i = 0; i < kFields; ++i)
            if (val[i] != old[i]) return true;
        return cover != 0;
    }
};

struct Dlg;
struct Col { Dlg *d; int field; };

struct Dlg {
    std::shared_ptr<int> alive = std::make_shared<int>(0);
    GtkWidget *win = nullptr, *entry[kFields] = {}, *pic = nullptr, *pic_text = nullptr, *pic_del = nullptr, *status = nullptr;
    GtkWidget *save = nullptr, *content = nullptr;
    GtkSelectionModel *sel = nullptr;
    std::vector<Row> rows;
    std::vector<std::unique_ptr<Col>> cols;
    std::map<GtkWidget *, std::pair<guint, int>> cells;      // the labels of the list now on the screen: row, field
    bool loading = false, saving = false, closing = false;
    std::function<void()> done;
};

std::string lower_ext(const std::string &p) {
    size_t dot = p.rfind('.');
    std::string e = dot == std::string::npos ? "" : p.substr(dot + 1);
    for (char &c : e) c = g_ascii_tolower(c);
    return e;
}

bool is_music(const std::string &p) {
    static const std::set<std::string> k{"mp3", "flac", "m4a", "m4b", "mp4a", "aac", "ogg", "oga", "opus", "wav", "aif", "aiff",
                                         "wma", "ape", "wv", "mpc", "spx", "tta", "dsf"};
    return k.count(lower_ext(p)) > 0;
}

std::string utf8(const TagLib::String &s) {
    std::string r = s.to8Bit(true);
    gchar *v = g_utf8_make_valid(r.c_str(), -1);
    r = v;
    g_free(v);
    return r;
}

bool read_row(Row &r) {
    TagLib::FileRef f(r.path.c_str(), false);
    if (f.isNull()) return false;
    TagLib::PropertyMap pm = f.properties();
    for (int i = 0; i < kFields; ++i) {
        auto it = pm.find(kDef[i].key);
        if (it != pm.end() && !it->second.isEmpty()) r.old[i] = utf8(it->second.toString("; "));
        r.val[i] = r.old[i];
    }
    return true;
}

std::string read_cover(const std::string &path) {
    TagLib::FileRef f(path.c_str(), false);
    if (f.isNull()) return "";
    const auto pics = f.complexProperties("PICTURE");
    if (pics.isEmpty()) return "";
    const TagLib::ByteVector b = pics.front().value("data").value<TagLib::ByteVector>();
    return std::string(b.data(), b.size());
}

std::string write_row(const Row &r) {                    // "" = saved, else why not
    if (g_access(r.path.c_str(), W_OK) != 0) return "the file cannot be written";
    TagLib::FileRef f(r.path.c_str(), false);
    if (f.isNull()) return "the file cannot be read";
    TagLib::PropertyMap pm = f.properties();
    bool props = false;
    for (int i = 0; i < kFields; ++i) {
        if (r.val[i] == r.old[i]) continue;              // only what was changed: several artists etc. stay as they are
        props = true;
        pm.erase(kDef[i].key);
        if (!r.val[i].empty()) pm.insert(kDef[i].key, TagLib::StringList(TagLib::String(r.val[i], TagLib::String::UTF8)));
    }
    std::string why;
    if (props) {
        TagLib::PropertyMap rest = f.setProperties(pm);
        for (int i = 0; i < kFields; ++i)
            if (r.val[i] != r.old[i] && rest.contains(kDef[i].key)) why = std::string("this format has no ") + kDef[i].label;
    }
    if (r.cover) {
        TagLib::List<TagLib::VariantMap> l;
        if (r.cover == 1) {
            TagLib::VariantMap m;
            m.insert("data", TagLib::ByteVector(r.pic.data(), static_cast<unsigned int>(r.pic.size())));
            m.insert("pictureType", "Front Cover");
            m.insert("mimeType", TagLib::String(r.mime));
            l.append(m);
        }
        if (!f.setComplexProperties("PICTURE", l) && r.cover == 1) why = "this format cannot hold a cover";
    }
    if (!f.save()) return "the file cannot be saved";
    return why;
}

std::vector<guint> selected(Dlg *d) {
    std::vector<guint> v;
    GtkBitset *b = gtk_selection_model_get_selection(d->sel);
    GtkBitsetIter it;
    guint i = 0;
    for (gboolean ok = gtk_bitset_iter_init_first(&it, b, &i); ok; ok = gtk_bitset_iter_next(&it, &i))
        if (i < d->rows.size()) v.push_back(i);
    gtk_bitset_unref(b);
    return v;
}

void fill_cell(Dlg *d, GtkWidget *l, guint row, int field) {
    const Row &r = d->rows[row];
    gtk_label_set_text(GTK_LABEL(l), field < 0 ? r.name.c_str() : r.val[field].c_str());
    bool ch = field < 0 ? r.changed() : r.val[field] != r.old[field];
    if (ch) gtk_widget_add_css_class(l, "tag-changed");
    else gtk_widget_remove_css_class(l, "tag-changed");
}

void refresh(Dlg *d) {                                   // the list and the line at the bottom
    for (auto &c : d->cells) fill_cell(d, c.first, c.second.first, c.second.second);
    size_t n = 0;
    for (const Row &r : d->rows) n += r.changed();
    std::string s = std::to_string(d->rows.size()) + (d->rows.size() == 1 ? " file" : " files") + ", " +
                    std::to_string(selected(d).size()) + " selected";
    if (n) s += ", " + std::to_string(n) + " changed";
    gtk_label_set_text(GTK_LABEL(d->status), s.c_str());
    gtk_widget_set_sensitive(d->save, n > 0);
}

void show_cover(Dlg *d) {
    auto sel = selected(d);
    std::string data;
    if (!sel.empty()) {
        const Row &r = d->rows[sel.front()];
        data = r.cover == 1 ? r.pic : r.cover == 2 ? "" : read_cover(r.path);
    }
    GdkTexture *tex = nullptr;
    if (!data.empty()) {
        GBytes *b = g_bytes_new(data.data(), data.size());
        tex = gdk_texture_new_from_bytes(b, nullptr);
        g_bytes_unref(b);
    }
    gtk_picture_set_paintable(GTK_PICTURE(d->pic), tex ? GDK_PAINTABLE(tex) : nullptr);
    gtk_widget_set_visible(d->pic_text, tex == nullptr);
    if (tex) g_object_unref(tex);
}

void show_form(Dlg *d) {                                 // what the selected files have in common
    auto sel = selected(d);
    d->loading = true;
    for (int f = 0; f < kFields; ++f) {
        bool same = true;
        for (guint i : sel)
            if (d->rows[i].val[f] != d->rows[sel.front()].val[f]) same = false;
        gtk_editable_set_text(GTK_EDITABLE(d->entry[f]), same && !sel.empty() ? d->rows[sel.front()].val[f].c_str() : "");
        gtk_entry_set_placeholder_text(GTK_ENTRY(d->entry[f]), same ? "" : "(different)");
        bool on = !sel.empty() && (!kDef[f].each || sel.size() == 1);
        gtk_widget_set_sensitive(d->entry[f], on);
        gtk_widget_set_tooltip_text(d->entry[f], !on && sel.size() > 1 ? "Each file has its own: click one file in the list" : nullptr);
    }
    d->loading = false;
    show_cover(d);
    refresh(d);
}

void on_entry(GtkEditable *e, gpointer p) {
    auto *d = static_cast<Dlg *>(p);
    if (d->loading) return;
    int f = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(e), "field"));
    for (guint i : selected(d)) d->rows[i].val[f] = gtk_editable_get_text(e);
    refresh(d);
}

// "01 - Title", "01. Artist - Title", "Artist - Title", "07_Title" of the selected files -> track, (artist,) title
void from_names(GtkButton *, gpointer p) {
    auto *d = static_cast<Dlg *>(p);
    for (guint i : selected(d)) {
        Row &r = d->rows[i];
        std::string s = r.name.substr(0, r.name.rfind('.'));
        std::replace(s.begin(), s.end(), '_', ' ');
        size_t n = 0;
        while (n < s.size() && n < 4 && g_ascii_isdigit(s[n])) ++n;
        size_t rest = s.find_first_not_of(" .-)", n);
        bool sep = n > 0 && n < 4 && n < s.size() && std::strchr(" .-)", s[n]);
        if (sep && rest != std::string::npos) {          // "1979 - …" has 4 digits: not a track
            r.val[Track] = std::to_string(std::atoi(s.substr(0, n).c_str()));
            s = s.substr(rest);
        }
        if (size_t da = s.find(" - "); da != std::string::npos) {
            r.val[Artist] = s.substr(0, da);
            s = s.substr(da + 3);
        }
        gchar *t = g_strstrip(g_strdup(s.c_str()));
        if (*t) r.val[Title] = t;
        g_free(t);
    }
    show_form(d);
}

void number_tracks(GtkButton *, gpointer p) {
    auto *d = static_cast<Dlg *>(p);
    int n = 0;
    for (guint i : selected(d)) d->rows[i].val[Track] = std::to_string(++n);
    show_form(d);
}

void remove_cover(GtkButton *, gpointer p) {
    auto *d = static_cast<Dlg *>(p);
    for (guint i : selected(d)) d->rows[i].cover = 2;
    show_form(d);
}

void choose_cover(GtkButton *, gpointer p) {
    auto *d = static_cast<Dlg *>(p);
    GtkFileDialog *fd = gtk_file_dialog_new();
    gtk_file_dialog_set_title(fd, "Cover for the selected files");
    if (!d->rows.empty()) {
        gchar *dir = g_path_get_dirname(d->rows.front().path.c_str());
        GFile *f = g_file_new_for_path(dir);
        gtk_file_dialog_set_initial_folder(fd, f);
        g_object_unref(f);
        g_free(dir);
    }
    GtkFileFilter *ff = gtk_file_filter_new();
    gtk_file_filter_set_name(ff, "Pictures (JPG, PNG)");
    gtk_file_filter_add_mime_type(ff, "image/jpeg");
    gtk_file_filter_add_mime_type(ff, "image/png");
    gtk_file_dialog_set_default_filter(fd, ff);
    g_object_unref(ff);
    struct Ctx { Dlg *d; std::weak_ptr<int> alive; };
    gtk_file_dialog_open(fd, GTK_WINDOW(d->win), nullptr, [](GObject *src, GAsyncResult *res, gpointer data) {
        std::unique_ptr<Ctx> c(static_cast<Ctx *>(data));
        GFile *f = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, nullptr);
        if (!f) return;
        char *buf = nullptr;
        gsize len = 0;
        bool ok = !c->alive.expired() && g_file_load_contents(f, nullptr, &buf, &len, nullptr, nullptr);
        g_object_unref(f);
        if (!ok) return;
        std::string pic(buf, len), mime;
        g_free(buf);
        if (pic.compare(0, 3, "\xff\xd8\xff") == 0) mime = "image/jpeg";
        else if (pic.compare(0, 4, "\x89PNG") == 0) mime = "image/png";
        if (mime.empty()) {
            fileops::show_message(GTK_WINDOW(c->d->win), "Cannot use the picture", "The cover must be a JPG or PNG picture.");
            return;
        }
        for (guint i : selected(c->d)) {
            Row &r = c->d->rows[i];
            r.cover = 1;
            r.pic = pic;
            r.mime = mime;
        }
        show_form(c->d);
    }, new Ctx{d, d->alive});
    g_object_unref(fd);
}

struct SaveJob {
    std::vector<std::pair<size_t, Row>> rows;
    std::vector<std::string> why;
    Dlg *d;
    std::weak_ptr<int> alive;
    std::function<void()> done;
};

// Saved in a thread (a big FLAC may have to be written anew); the window closes when all went well.
void save(Dlg *d) {
    if (d->saving) return;
    auto *j = new SaveJob{{}, {}, d, d->alive, d->done};
    for (size_t i = 0; i < d->rows.size(); ++i)
        if (d->rows[i].changed()) j->rows.emplace_back(i, d->rows[i]);
    if (j->rows.empty()) { delete j; return; }
    d->saving = true;
    gtk_widget_set_sensitive(d->content, FALSE);
    gtk_label_set_text(GTK_LABEL(d->status), "Saving…");
    GTask *t = g_task_new(nullptr, nullptr, [](GObject *, GAsyncResult *res, gpointer) {
        auto *k = static_cast<SaveJob *>(g_task_get_task_data(G_TASK(res)));
        std::string bad;
        for (size_t i = 0; i < k->rows.size(); ++i)
            if (!k->why[i].empty()) bad += k->rows[i].second.name + ": " + k->why[i] + "\n";
        if (!k->alive.expired()) {
            Dlg *q = k->d;
            q->saving = false;
            if (bad.empty()) {
                q->closing = true;
                gtk_window_destroy(GTK_WINDOW(q->win));
            } else {
                for (size_t i = 0; i < k->rows.size(); ++i)
                    if (k->why[i].empty()) {             // this one is saved
                        Row &r = q->rows[k->rows[i].first];
                        for (int f = 0; f < kFields; ++f) r.old[f] = r.val[f];
                        r.cover = 0;
                    }
                gtk_widget_set_sensitive(q->content, TRUE);
                show_form(q);
                fileops::show_message(GTK_WINDOW(q->win), "Some files could not be saved", bad);
            }
        }
        if (k->done) k->done();
    }, nullptr);
    g_task_set_task_data(t, j, [](gpointer p) { delete static_cast<SaveJob *>(p); });
    g_task_run_in_thread(t, [](GTask *k, gpointer, gpointer p, GCancellable *) {
        auto *s = static_cast<SaveJob *>(p);
        for (auto &r : s->rows) s->why.push_back(write_row(r.second));
        g_task_return_boolean(k, TRUE);
    });
    g_object_unref(t);
}

gboolean on_close(GtkWindow *, gpointer p) {
    auto *d = static_cast<Dlg *>(p);
    if (d->closing) return FALSE;
    if (d->saving) return TRUE;
    size_t n = 0;
    for (const Row &r : d->rows) n += r.changed();
    if (!n) return FALSE;
    fileops::ask(GTK_WINDOW(d->win), "Edit Tags", "Save the changes of " + std::to_string(n) + (n == 1 ? " file?" : " files?"),
                 {"Cancel", "Don't save", "Save"}, 0, 2, [d, alive = std::weak_ptr<int>(d->alive)](int k) {
        if (alive.expired()) return;
        if (k == 2) save(d);
        else if (k == 1) {
            d->closing = true;
            gtk_window_close(GTK_WINDOW(d->win));
        }
    });
    return TRUE;
}

GtkWidget *list_of(Dlg *d) {
    GtkStringList *sl = gtk_string_list_new(nullptr);
    for (const Row &r : d->rows) gtk_string_list_append(sl, r.name.c_str());
    d->sel = GTK_SELECTION_MODEL(gtk_multi_selection_new(G_LIST_MODEL(sl)));
    GtkWidget *cv = gtk_column_view_new(d->sel);
    gtk_column_view_set_show_column_separators(GTK_COLUMN_VIEW(cv), TRUE);
    for (int f : kColumns) {
        d->cols.push_back(std::make_unique<Col>(Col{d, f}));
        Col *c = d->cols.back().get();
        GtkListItemFactory *fa = gtk_signal_list_item_factory_new();
        g_signal_connect(fa, "setup", G_CALLBACK(+[](GtkSignalListItemFactory *, GtkListItem *li, gpointer) {
            GtkWidget *l = gtk_label_new("");
            gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
            gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
            gtk_list_item_set_child(li, l);
        }), nullptr);
        g_signal_connect(fa, "bind", G_CALLBACK(+[](GtkSignalListItemFactory *, GtkListItem *li, gpointer p) {
            auto *k = static_cast<Col *>(p);
            GtkWidget *l = gtk_list_item_get_child(li);
            guint row = gtk_list_item_get_position(li);
            k->d->cells[l] = std::make_pair(row, k->field);
            fill_cell(k->d, l, row, k->field);
        }), c);
        g_signal_connect(fa, "unbind", G_CALLBACK(+[](GtkSignalListItemFactory *, GtkListItem *li, gpointer p) {
            static_cast<Col *>(p)->d->cells.erase(gtk_list_item_get_child(li));
        }), c);
        GtkColumnViewColumn *col = gtk_column_view_column_new(f < 0 ? "File" : kDef[f].label, fa);
        gtk_column_view_column_set_resizable(col, TRUE);
        gtk_column_view_column_set_fixed_width(col, f < 0 ? 230 : kDef[f].col_width);
        gtk_column_view_append_column(GTK_COLUMN_VIEW(cv), col);
        g_object_unref(col);
    }
    GtkWidget *sw = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), cv);
    gtk_widget_set_hexpand(sw, TRUE);
    gtk_widget_set_vexpand(sw, TRUE);
    GtkWidget *fr = gtk_frame_new(nullptr);
    gtk_frame_set_child(GTK_FRAME(fr), sw);
    return fr;
}

GtkWidget *button(const char *label, const char *tip, GCallback cb, Dlg *d) {
    GtkWidget *b = gtk_button_new_with_label(label);
    gtk_widget_set_tooltip_text(b, tip);
    g_signal_connect(b, "clicked", cb, d);
    return b;
}

GtkWidget *genre_button(Dlg *d) {                        // ▾: the usual genres to click
    GtkWidget *mb = gtk_menu_button_new();
    gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(mb), "pan-down-symbolic");
    gtk_widget_set_tooltip_text(mb, "The usual genres");
    GtkWidget *grid = gtk_grid_new();
    int n = 0;
    for (const char *g : kGenres) {
        GtkWidget *b = gtk_button_new_with_label(g);
        gtk_widget_add_css_class(b, "flat");
        g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton *bt, gpointer p) {
            gtk_editable_set_text(GTK_EDITABLE(static_cast<Dlg *>(p)->entry[Genre]), gtk_button_get_label(bt));
            if (GtkWidget *po = gtk_widget_get_ancestor(GTK_WIDGET(bt), GTK_TYPE_POPOVER)) gtk_popover_popdown(GTK_POPOVER(po));
        }), d);
        gtk_grid_attach(GTK_GRID(grid), b, n % 3, n / 3, 1, 1);
        ++n;
    }
    GtkWidget *pop = gtk_popover_new();
    gtk_popover_set_child(GTK_POPOVER(pop), grid);
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(mb), pop);
    return mb;
}

GtkWidget *form_of(Dlg *d) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_size_request(box, 340, -1);
    gtk_widget_set_hexpand(box, FALSE);                  // the list gets the rest
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    int row = 0;
    for (int f : kShown) {
        GtkWidget *l = gtk_label_new(kDef[f].label);
        gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
        GtkWidget *e = d->entry[f] = gtk_entry_new();
        gtk_widget_set_hexpand(e, TRUE);
        g_object_set_data(G_OBJECT(e), "field", GINT_TO_POINTER(f));
        g_signal_connect(e, "changed", G_CALLBACK(on_entry), d);
        gtk_grid_attach(GTK_GRID(grid), l, 0, row, 1, 1);
        if (f == Genre) {
            GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
            gtk_box_append(GTK_BOX(h), e);
            gtk_box_append(GTK_BOX(h), genre_button(d));
            gtk_grid_attach(GTK_GRID(grid), h, 1, row++, 1, 1);
        } else {
            gtk_grid_attach(GTK_GRID(grid), e, 1, row++, 1, 1);
        }
    }
    gtk_box_append(GTK_BOX(box), grid);

    GtkWidget *ov = gtk_overlay_new();
    d->pic = gtk_picture_new();
    gtk_picture_set_content_fit(GTK_PICTURE(d->pic), GTK_CONTENT_FIT_CONTAIN);
    gtk_picture_set_can_shrink(GTK_PICTURE(d->pic), TRUE);
    gtk_widget_set_size_request(d->pic, -1, 170);
    gtk_widget_set_vexpand(d->pic, TRUE);
    d->pic_text = gtk_label_new("No cover");
    gtk_widget_add_css_class(d->pic_text, "dim-label");
    gtk_overlay_set_child(GTK_OVERLAY(ov), d->pic);
    gtk_overlay_add_overlay(GTK_OVERLAY(ov), d->pic_text);
    GtkWidget *fr = gtk_frame_new(nullptr);
    gtk_frame_set_child(GTK_FRAME(fr), ov);
    gtk_box_append(GTK_BOX(box), fr);
    GtkWidget *pb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_set_homogeneous(GTK_BOX(pb), TRUE);
    gtk_box_append(GTK_BOX(pb), button("Cover…", "A picture into all the selected files", G_CALLBACK(choose_cover), d));
    d->pic_del = button("Remove cover", "The cover out of all the selected files", G_CALLBACK(remove_cover), d);
    gtk_box_append(GTK_BOX(pb), d->pic_del);
    gtk_box_append(GTK_BOX(box), pb);
    return box;
}

}  // namespace

void open(GtkWindow *parent, const std::vector<std::string> &paths, std::function<void()> done) {
    std::vector<std::string> files;
    for (const std::string &p : paths) {
        if (!g_file_test(p.c_str(), G_FILE_TEST_IS_DIR)) {
            if (is_music(p)) files.push_back(p);
            continue;
        }
        if (GDir *dir = g_dir_open(p.c_str(), 0, nullptr)) {
            while (const char *n = g_dir_read_name(dir))
                if (is_music(n)) files.push_back(p + "/" + n);
            g_dir_close(dir);
        }
    }
    auto key = [](const std::string &s) {
        gchar *k = g_utf8_collate_key_for_filename(s.c_str(), -1);
        std::string r = k;
        g_free(k);
        return r;
    };
    std::sort(files.begin(), files.end(), [&](const std::string &a, const std::string &b) { return key(a) < key(b); });

    auto *d = new Dlg;
    d->done = std::move(done);
    for (const std::string &f : files) {
        Row r;
        r.path = f;
        gchar *b = g_path_get_basename(f.c_str());
        gchar *n = g_filename_display_name(b);
        r.name = n;
        g_free(n);
        g_free(b);
        if (read_row(r)) d->rows.push_back(std::move(r));
    }
    if (d->rows.empty()) {
        delete d;
        fileops::show_message(parent, "No music selected", "Select music files (MP3, FLAC, M4A, OGG, Opus …) or a folder with them.");
        return;
    }

    static bool css = false;
    if (!css) {
        css = true;
        GtkCssProvider *cp = gtk_css_provider_new();
        gtk_css_provider_load_from_string(cp, "label.tag-changed { font-weight: bold; }");
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(cp);
    }
    d->win = gtk_window_new();
    dlgframe::header(GTK_WINDOW(d->win), "Edit Tags");
    gtk_window_set_transient_for(GTK_WINDOW(d->win), parent);
    gtk_window_set_default_size(GTK_WINDOW(d->win), 1400, 780);
    g_signal_connect(d->win, "close-request", G_CALLBACK(on_close), d);
    g_signal_connect(d->win, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer p) {
        g_idle_add_once([](gpointer q) { delete static_cast<Dlg *>(q); }, p);      // the list still unbinds its rows
        static_cast<Dlg *>(p)->alive.reset();
    }), d);

    d->content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *main = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    gtk_widget_set_margin_top(main, 14);
    gtk_widget_set_margin_bottom(main, 6);
    gtk_widget_set_margin_start(main, 14);
    gtk_widget_set_margin_end(main, 14);
    GtkWidget *form = form_of(d);
    gtk_box_append(GTK_BOX(main), form);
    gtk_box_append(GTK_BOX(main), list_of(d));
    gtk_box_append(GTK_BOX(d->content), main);

    d->status = gtk_label_new("");
    gtk_widget_add_css_class(d->status, "dim-label");
    gtk_widget_set_hexpand(d->status, TRUE);
    gtk_label_set_ellipsize(GTK_LABEL(d->status), PANGO_ELLIPSIZE_END);
    GtkWidget *bottom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_add_css_class(bottom, "dlg-buttons");
    gtk_box_append(GTK_BOX(bottom), button("Select All", "All the files of the list (Ctrl+A in the list)", G_CALLBACK(+[](GtkButton *, gpointer p) {
        gtk_selection_model_select_all(static_cast<Dlg *>(p)->sel);
    }), d));
    gtk_box_append(GTK_BOX(bottom), button("From File Names", "The track number, the title (and the artist) of the selected files "
                                           "from their names: \"01 - Title\", \"01 - Artist - Title\"", G_CALLBACK(from_names), d));
    gtk_box_append(GTK_BOX(bottom), button("Number Tracks", "1, 2, 3 … into the selected files, from the top", G_CALLBACK(number_tracks), d));
    gtk_box_append(GTK_BOX(bottom), d->status);
    gtk_box_append(GTK_BOX(bottom), button("Cancel", nullptr, G_CALLBACK(+[](GtkButton *, gpointer p) {
        gtk_window_close(GTK_WINDOW(static_cast<Dlg *>(p)->win));
    }), d));
    d->save = button("Save", nullptr, G_CALLBACK(+[](GtkButton *, gpointer p) { save(static_cast<Dlg *>(p)); }), d);
    gtk_widget_add_css_class(d->save, "suggested-action");
    gtk_box_append(GTK_BOX(bottom), d->save);
    gtk_box_append(GTK_BOX(d->content), bottom);
    gtk_window_set_child(GTK_WINDOW(d->win), d->content);

    gtk_selection_model_select_all(d->sel);
    g_signal_connect_swapped(d->sel, "selection-changed", G_CALLBACK(+[](gpointer p) {
        auto *q = static_cast<Dlg *>(p);
        if (q->alive) show_form(q);
    }), d);
    show_form(d);
    gtk_window_present(GTK_WINDOW(d->win));
    gtk_widget_grab_focus(d->entry[d->rows.size() > 1 ? Artist : Title]);
}

}  // namespace tagedit

#endif
