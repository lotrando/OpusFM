// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "filepanel.hh"
#include "sizefmt.hh"
#include "thumbs.hh"
#include "dirsize.hh"
#include "debuglog.hh"

#include "avfs.hh"

#include <cstdlib>
#include <cmath>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "audiocd.hh"

#include <map>

namespace {

// Attributes requested from GIO for every entry. Keep this list tight: it is
// queried for every file in the directory.
constexpr const char *kAttributes =
    "standard::name,standard::display-name,standard::type,standard::size,"
    "standard::icon,standard::is-hidden,standard::is-symlink,standard::fast-content-type,"
    "time::modified,unix::mode,owner::user,owner::group,xattr::xdg.comment";   // the comment: user.xdg.comment

bool is_dir(GFileInfo *i) { return g_file_info_get_file_type(i) == G_FILE_TYPE_DIRECTORY; }
bool is_dotdot(GFileInfo *i) { return g_strcmp0(g_file_info_get_name(i), "..") == 0; }

GFileInfo *as_info(gconstpointer p) { return static_cast<GFileInfo *>(const_cast<void *>(p)); }

template <typename T> int cmp(T a, T b) { return a < b ? -1 : (a > b ? 1 : 0); }

// --- sorters -------------------------------------------------------------
// Directories-first is a separate, non-reversible sorter (see build_columns),
// so these only compare the column value itself.

std::string ext_of(GFileInfo *info);           // below, with the columns
int rule_of(GFileInfo *info);
const std::string &rule_name(int idx);

int cmp_name(gconstpointer a, gconstpointer b, gpointer) {
    return g_utf8_collate(g_file_info_get_display_name(as_info(a)),
                          g_file_info_get_display_name(as_info(b)));
}
int cmp_size(gconstpointer a, gconstpointer b, gpointer) {
    return cmp(g_file_info_get_size(as_info(a)), g_file_info_get_size(as_info(b)));
}
int cmp_mtime(gconstpointer a, gconstpointer b, gpointer) {
    return cmp(g_file_info_get_attribute_uint64(as_info(a), "time::modified"),
               g_file_info_get_attribute_uint64(as_info(b), "time::modified"));
}
int cmp_mode(gconstpointer a, gconstpointer b, gpointer) {
    return cmp(g_file_info_get_attribute_uint32(as_info(a), "unix::mode"),
               g_file_info_get_attribute_uint32(as_info(b), "unix::mode"));
}
int cmp_owner(gconstpointer a, gconstpointer b, gpointer) {
    return g_strcmp0(g_file_info_get_attribute_string(as_info(a), "owner::user"),
                     g_file_info_get_attribute_string(as_info(b), "owner::user"));
}
int cmp_group(gconstpointer a, gconstpointer b, gpointer) {
    return g_strcmp0(g_file_info_get_attribute_string(as_info(a), "owner::group"),
                     g_file_info_get_attribute_string(as_info(b), "owner::group"));
}
int cmp_comment(gconstpointer a, gconstpointer b, gpointer) {
    return g_strcmp0(g_file_info_get_attribute_string(as_info(a), "xattr::xdg.comment"),
                     g_file_info_get_attribute_string(as_info(b), "xattr::xdg.comment"));
}
// By type: the same extension / the same rule stay together, inside alphabetically by name.
// Names without an extension (or files without a rule) come last.
int cmp_ext(gconstpointer a, gconstpointer b, gpointer) {
    std::string ea = ext_of(as_info(a)), eb = ext_of(as_info(b));
    if (ea != eb) return ea.empty() ? 1 : eb.empty() ? -1 : g_utf8_collate(ea.c_str(), eb.c_str());
    return cmp_name(a, b, nullptr);
}
int cmp_type(gconstpointer a, gconstpointer b, gpointer) {
    const std::string &ta = rule_name(rule_of(as_info(a))), &tb = rule_name(rule_of(as_info(b)));
    if (ta != tb) return ta.empty() ? 1 : tb.empty() ? -1 : g_utf8_collate(ta.c_str(), tb.c_str());
    return cmp_name(a, b, nullptr);
}
// Git: by the status letter (changed ones together), inside by name; clean files last.
int cmp_git(gconstpointer a, gconstpointer b, gpointer) {
    const char *ga = g_file_info_get_attribute_string(as_info(a), "opusfm::git");
    const char *gb = g_file_info_get_attribute_string(as_info(b), "opusfm::git");
    std::string sa = ga ? ga : "", sb = gb ? gb : "";
    if (sa != sb) return sa.empty() ? 1 : sb.empty() ? -1 : sa.compare(sb);
    return cmp_name(a, b, nullptr);
}
int cmp_dirs_first(gconstpointer a, gconstpointer b, gpointer) {
    bool da = is_dir(as_info(a)), db = is_dir(as_info(b));
    return da == db ? 0 : (da ? -1 : 1);
}

// --- cell factories ------------------------------------------------------

// --- file type rules: colours of the whole row -----------------------------
// Every cell of a row gets the class "ft-N" (text colour) and its parent, the
// GtkColumnViewCell, "ftc-N" (background), N = index of the matching rule. The
// rules themselves live in one CSS provider (apply_file_rules). Rows are recycled
// by GTK, so the classes are removed again on every bind.

std::vector<ftypes::Rule> &g_file_rules() {
    static std::vector<ftypes::Rule> rules = ftypes::defaults();
    return rules;
}

const std::string &rule_name(int idx) {
    static const std::string none;
    return idx >= 0 && idx < static_cast<int>(g_file_rules().size()) ? g_file_rules()[idx].name : none;
}

int rule_of(GFileInfo *info) {
    if (is_dotdot(info)) return -1;
    // The result is cached on the GFileInfo together with the generation of the rules.
    if (GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(info), "ft-gen")) == ftypes::generation())
        return GPOINTER_TO_INT(g_object_get_data(G_OBJECT(info), "ft-idx")) - 1;
    int idx = ftypes::find_rule(g_file_rules(), ftypes::info_from(info));
    g_object_set_data(G_OBJECT(info), "ft-gen", GUINT_TO_POINTER(ftypes::generation()));
    g_object_set_data(G_OBJECT(info), "ft-idx", GINT_TO_POINTER(idx + 1));
    return idx;
}

void swap_class(GtkWidget *w, const char *key, const std::string &cls) {
    if (!w) return;
    if (auto *old = static_cast<const char *>(g_object_get_data(G_OBJECT(w), key))) gtk_widget_remove_css_class(w, old);
    if (cls.empty()) {
        g_object_set_data(G_OBJECT(w), key, nullptr);
    } else {
        gtk_widget_add_css_class(w, cls.c_str());
        g_object_set_data_full(G_OBJECT(w), key, g_strdup(cls.c_str()), g_free);
    }
}

void style_item(GtkListItem *li, GFileInfo *info) {
    GtkWidget *content = gtk_list_item_get_child(li);
    // The list item is kept on the cell and its content: FilePanel::row_at() finds the row under the pointer with it.
    g_object_set_data(G_OBJECT(content), "li", li);
    g_object_set_data(G_OBJECT(gtk_widget_get_parent(content)), "li", li);
    int idx = rule_of(info);
    swap_class(content, "ft-class", idx < 0 ? "" : "ft-" + std::to_string(idx));
    swap_class(gtk_widget_get_parent(content), "ftc-class", idx < 0 ? "" : "ftc-" + std::to_string(idx));
    // the ".." row: a light tint over the whole row (the cells are reused, so the class is switched both ways)
    swap_class(gtk_widget_get_parent(content), "dd-class", is_dotdot(info) ? "dotdot-cell" : "");
}

// --- the ".." column: a button split into one segment per row ---------------------

void up_setup(GtkSignalListItemFactory *, GtkListItem *li, gpointer self) {
    GtkWidget *lbl = gtk_label_new("..");
    gtk_widget_add_css_class(lbl, "up-cell");
    gtk_widget_set_overflow(lbl, GTK_OVERFLOW_HIDDEN);     // a narrow column clips the ".." instead of spilling into Name
    gtk_widget_set_hexpand(lbl, TRUE);
    gtk_widget_set_vexpand(lbl, TRUE);
    gtk_widget_set_cursor_from_name(lbl, "pointer");
    gtk_widget_set_tooltip_text(lbl, "Parent directory (..)\nRight click: previous directory");

    GtkGesture *left = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(left), GDK_BUTTON_PRIMARY);
    g_signal_connect(left, "pressed", G_CALLBACK(+[](GtkGestureClick *g, int, double, double, gpointer s) {
        gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
        auto *p = static_cast<FilePanel *>(s);
        p->go_up();
        p->grab_list_focus();
    }), self);
    gtk_widget_add_controller(lbl, GTK_EVENT_CONTROLLER(left));

    GtkGesture *right = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(right), GDK_BUTTON_SECONDARY);
    g_signal_connect(right, "pressed", G_CALLBACK(+[](GtkGestureClick *g, int, double, double, gpointer s) {
        gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
        auto *p = static_cast<FilePanel *>(s);
        p->go_back();
        p->grab_list_focus();
    }), self);
    gtk_widget_add_controller(lbl, GTK_EVENT_CONTROLLER(right));

    g_object_set_data(G_OBJECT(lbl), "li", li);
    gtk_list_item_set_child(li, lbl);
}

void up_bind(GtkSignalListItemFactory *, GtkListItem *li, gpointer) {
    GtkWidget *content = gtk_list_item_get_child(li);
    GtkWidget *cell = gtk_widget_get_parent(content);
    g_object_set_data(G_OBJECT(cell), "li", li);
    gtk_widget_add_css_class(cell, "up-cellbox");        // no padding: the segments touch each other
    gtk_widget_set_overflow(cell, GTK_OVERFLOW_HIDDEN);
}

enum Column { COL_SIZE, COL_MTIME, COL_MODE, COL_OWNER, COL_GROUP, COL_COMMENT, COL_EXT, COL_TYPE, COL_GIT };
int rule_of(GFileInfo *info);                 // index of the file type rule (below), -1 = none
const std::string &rule_name(int idx);

// The extension, lower case, without the dot ("" for folders and names without one; ".bashrc" has none;
// only digits, like "-2.0", is a version and no extension).
std::string ext_of(GFileInfo *info) {
    if (g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY) return "";
    const char *n = g_file_info_get_display_name(info);
    const char *dot = n ? strrchr(n, '.') : nullptr;
    if (!dot || dot == n || !dot[1]) return "";
    // Only digits after the last dot ("gtkrc-2.0", "zcompdump-5.9.2", "lib.so.6") is a version, not an extension.
    bool digits = true;
    for (const char *c = dot + 1; *c; ++c)
        if (!g_ascii_isdigit(*c)) { digits = false; break; }
    if (digits) return "";
    char *l = g_utf8_strdown(dot + 1, -1);
    std::string s = l;
    g_free(l);
    return s;
}

// The thumbnail of `path` into `img` when it is ready (the image may be reused for another row meanwhile: then not).
void set_thumbnail(GtkImage *img, const std::string &path, int size) {
    g_object_set_data_full(G_OBJECT(img), "thumb", g_strdup(path.c_str()), g_free);
    auto *weak = new GWeakRef;
    g_weak_ref_init(weak, img);
    thumbs::request(path, size, [weak, path](GdkTexture *tex) {
        if (auto *w = static_cast<GtkImage *>(g_weak_ref_get(weak))) {
            const char *want = static_cast<const char *>(g_object_get_data(G_OBJECT(w), "thumb"));
            if (tex && want && path == want) gtk_image_set_from_paintable(w, GDK_PAINTABLE(tex));
            g_object_unref(w);
        }
        g_weak_ref_clear(weak);
        delete weak;
    });
}

// ---- the grid of thumbnails (a lister in "grid" view) ----
struct GridDims { int pic, icon, chars; };
GridDims grid_dims() {                                  // from the size of the picture (Small 96, Medium 160, Large 240)
    int px = FilePanel::grid_px_;
    return {px, px * 2 / 3, std::clamp(4 + px / 15, 8, 26)};
}

void grid_setup(GtkSignalListItemFactory *, GtkListItem *li, gpointer) {
    const GridDims gd = grid_dims();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_add_css_class(box, "grid-item");
    GtkWidget *img = gtk_image_new();
    gtk_image_set_pixel_size(GTK_IMAGE(img), gd.pic);
    gtk_widget_set_size_request(img, gd.pic + 4, gd.pic + 4);   // the tile: as big as the picture in it
    GtkWidget *lbl = gtk_label_new(nullptr);
    gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_max_width_chars(GTK_LABEL(lbl), gd.chars);
    gtk_label_set_width_chars(GTK_LABEL(lbl), gd.chars);
    gtk_box_append(GTK_BOX(box), img);
    gtk_box_append(GTK_BOX(box), lbl);
    gtk_list_item_set_child(li, box);
}

void grid_bind(GtkSignalListItemFactory *, GtkListItem *li, gpointer panel) {
    auto *info = G_FILE_INFO(gtk_list_item_get_item(li));
    GtkWidget *box = gtk_list_item_get_child(li);
    GtkWidget *img = gtk_widget_get_first_child(box);
    GtkWidget *lbl = gtk_widget_get_last_child(box);
    g_object_set_data(G_OBJECT(img), "thumb", nullptr);
    const GridDims gd = grid_dims();
    gtk_image_set_pixel_size(GTK_IMAGE(img), thumbs::is_image(info) ? gd.pic : gd.icon);   // pictures fill the tile, icons nearly
    g_object_set_data(G_OBJECT(img), "grid-kind", GINT_TO_POINTER(is_dotdot(info) ? 2 : thumbs::is_image(info) ? 1 : 0));
    if (is_dotdot(info)) {                       // "..": a plain arrow (the theme's colour), not a big boxed icon
        gtk_image_set_from_icon_name(GTK_IMAGE(img), "go-up-symbolic");
        gtk_image_set_pixel_size(GTK_IMAGE(img), std::max(24, gd.icon * 2 / 5));
        gtk_widget_add_css_class(img, "dim-label");
    } else {
        gtk_widget_remove_css_class(img, "dim-label");
        if (GIcon *icon = g_file_info_get_icon(info)) gtk_image_set_from_gicon(GTK_IMAGE(img), icon);
    }
    if (panel && thumbs::is_image(info))
        if (GFile *dir = static_cast<FilePanel *>(panel)->current_dir()) {
            GFile *f = g_file_get_child(dir, g_file_info_get_name(info));
            if (char *path = g_file_get_path(f)) {
                set_thumbnail(GTK_IMAGE(img), path, gd.pic > 128 ? 256 : 128);   // "large" (256) above 128 px: sharp
                g_free(path);
            }
            g_object_unref(f);
        }
    gtk_label_set_text(GTK_LABEL(lbl), is_dotdot(info) ? ".." : g_file_info_get_display_name(info));
    gtk_widget_set_tooltip_text(box, g_file_info_get_display_name(info));
    style_item(li, info);
}

void name_setup(GtkSignalListItemFactory *, GtkListItem *li, gpointer) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *img = gtk_image_new();
    GtkWidget *lbl = gtk_label_new(nullptr);
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
    gtk_box_append(GTK_BOX(box), img);
    gtk_box_append(GTK_BOX(box), lbl);
    gtk_list_item_set_child(li, box);
}

void name_bind(GtkSignalListItemFactory *, GtkListItem *li, gpointer panel) {
    auto *info = G_FILE_INFO(gtk_list_item_get_item(li));
    GtkWidget *box = gtk_list_item_get_child(li);
    GtkWidget *img = gtk_widget_get_first_child(box);
    GtkWidget *lbl = gtk_widget_get_last_child(box);
    bool show = (is_dir(info) || is_dotdot(info)) ? FilePanel::show_dir_icons_ : FilePanel::show_file_icons_;
    gtk_widget_set_visible(img, show);
    if (show)
        if (GIcon *icon = g_file_info_get_icon(info))
            gtk_image_set_from_gicon(GTK_IMAGE(img), icon);
    // small thumbnails of pictures (setting): the icon first, the thumbnail when it is ready
    g_object_set_data(G_OBJECT(img), "thumb", nullptr);
    gtk_image_set_pixel_size(GTK_IMAGE(img), -1);
    if (show && FilePanel::row_thumbs_ && panel && thumbs::is_image(info)) {
        if (GFile *dir = static_cast<FilePanel *>(panel)->current_dir()) {
            GFile *f = g_file_get_child(dir, g_file_info_get_name(info));
            if (char *path = g_file_get_path(f)) {
                gtk_image_set_pixel_size(GTK_IMAGE(img), 16);   // as big as the icons: the rows keep their height
                set_thumbnail(GTK_IMAGE(img), path, 128);
                g_free(path);
            }
            g_object_unref(f);
        }
    }
    std::string name = g_file_info_get_display_name(info);
    if (panel && static_cast<FilePanel *>(panel)->hide_ext_in_name() && !is_dotdot(info)) {
        std::string ext = ext_of(info);                  // the Extension column shows it
        if (!ext.empty() && name.size() > ext.size() + 1) name.resize(name.size() - ext.size() - 1);
    }
    gtk_label_set_text(GTK_LABEL(lbl), name.c_str());
    style_item(li, info);
}

std::set<GObject *> g_size_labels;     // the Size cells that exist: a folder size that arrives later is written into them
std::set<GObject *> g_git_labels;      // the Git cells that exist

// The Git letter of a row into its cell, coloured by the letter.
void show_git(GtkLabel *lbl, GFileInfo *info) {
    const char *g = g_file_info_get_attribute_string(info, "opusfm::git");
    std::string code = g ? g : "";
    gtk_label_set_text(lbl, code.c_str());
    static const char *const classes[] = {"git-M", "git-A", "git-D", "git-R", "git-U", "git-N", "git-I"};
    for (const char *c : classes) gtk_widget_remove_css_class(GTK_WIDGET(lbl), c);
    const char *cls = code == "M" ? "git-M" : code == "A" ? "git-A" : code == "D" ? "git-D" : code == "R" ? "git-R"
                    : code == "U" ? "git-U" : code == "?" ? "git-N" : code == "!" ? "git-I" : nullptr;
    if (cls) gtk_widget_add_css_class(GTK_WIDGET(lbl), cls);
}

// A folder size (or "..." while it is being measured) for a row: kept in the row and shown in its Size cell.
void set_dir_size_text(GFileInfo *info, const std::string &text) {
    g_file_info_set_attribute_string(info, "opusfm::dirsize", text.c_str());
    for (GObject *o : g_size_labels)
        if (g_object_get_data(o, "info") == info) gtk_label_set_text(GTK_LABEL(o), text.c_str());
}

// Measured folder sizes, shared by all tabs and both panels. Valid while the folder's modification time is unchanged.
struct CachedSize { guint64 bytes; gint64 mtime; };
std::map<std::string, CachedSize> g_size_cache;

gint64 info_mtime(GFileInfo *info) {
    GDateTime *dt = g_file_info_get_modification_date_time(info);
    if (!dt) return 0;
    gint64 t = g_date_time_to_unix(dt);
    g_date_time_unref(dt);
    return t;
}

void label_setup(GtkSignalListItemFactory *, GtkListItem *li, gpointer data) {
    GtkWidget *lbl = gtk_label_new(nullptr);
    if (GPOINTER_TO_INT(data) == COL_SIZE) {
        g_size_labels.insert(G_OBJECT(lbl));
        g_object_weak_ref(G_OBJECT(lbl), +[](gpointer, GObject *o) { g_size_labels.erase(o); }, nullptr);
    }
    if (GPOINTER_TO_INT(data) == COL_GIT) {          // the status arrives after the list: written into the cells then
        g_git_labels.insert(G_OBJECT(lbl));
        g_object_weak_ref(G_OBJECT(lbl), +[](gpointer, GObject *o) { g_git_labels.erase(o); }, nullptr);
        gtk_widget_add_css_class(lbl, "git-cell");
    }
    gtk_label_set_xalign(GTK_LABEL(lbl), GPOINTER_TO_INT(data) == COL_SIZE ? 1.0f : 0.0f);
    if (GPOINTER_TO_INT(data) == COL_COMMENT || GPOINTER_TO_INT(data) == COL_TYPE) {   // words: the normal font, cut with "…"
        gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
    } else {
        gtk_widget_add_css_class(lbl, "monospace");
    }
    gtk_list_item_set_child(li, lbl);
}

void label_bind(GtkSignalListItemFactory *, GtkListItem *li, gpointer data) {
    auto *info = G_FILE_INFO(gtk_list_item_get_item(li));
    auto *lbl = GTK_LABEL(gtk_list_item_get_child(li));
    style_item(li, info);
    if (GPOINTER_TO_INT(data) == COL_SIZE) g_object_set_data(G_OBJECT(lbl), "info", info);

    if (is_dotdot(info)) {
        gtk_label_set_text(lbl, "");                     // the ".." row: no "<UP>" text, the whole row goes up
        return;
    }

    switch (GPOINTER_TO_INT(data)) {
    case COL_SIZE:
        if (is_dir(info)) {
            const char *ds = g_file_info_get_attribute_string(info, "opusfm::dirsize");
            gtk_label_set_text(lbl, ds && *ds ? ds : "<DIR>");
        } else {
            char *s = fmt_size(g_file_info_get_size(info));
            gtk_label_set_text(lbl, s);
            g_free(s);
        }
        break;
    case COL_MTIME: {
        GDateTime *utc = g_file_info_get_modification_date_time(info);   // GLib gives it in UTC
        GDateTime *dt = utc ? g_date_time_to_local(utc) : nullptr;
        if (utc) g_date_time_unref(utc);
        if (dt) {
            char *s = g_date_time_format(dt, "%Y-%m-%d %H:%M");
            gtk_label_set_text(lbl, s);
            g_free(s);
            g_date_time_unref(dt);
        } else {
            gtk_label_set_text(lbl, "");
        }
        break;
    }
    case COL_OWNER: {
        const char *s = g_file_info_get_attribute_string(info, "owner::user");
        gtk_label_set_text(lbl, s ? s : "");
        break;
    }
    case COL_COMMENT: {
        const char *s = g_file_info_get_attribute_string(info, "xattr::xdg.comment");
        gtk_label_set_text(lbl, s ? s : "");
        break;
    }
    case COL_EXT:
        gtk_label_set_text(lbl, ext_of(info).c_str());
        break;
    case COL_GIT:
        g_object_set_data(G_OBJECT(lbl), "info", info);
        show_git(lbl, info);
        break;
    case COL_TYPE:
        gtk_label_set_text(lbl, rule_name(rule_of(info)).c_str());
        break;
    case COL_GROUP: {
        const char *s = g_file_info_get_attribute_string(info, "owner::group");
        gtk_label_set_text(lbl, s ? s : "");
        break;
    }
    case COL_MODE: {
        guint32 m = g_file_info_get_attribute_uint32(info, "unix::mode");
        char buf[11];
        buf[0] = is_dir(info) ? 'd' : (g_file_info_get_file_type(info) == G_FILE_TYPE_SYMBOLIC_LINK ? 'l' : '-');
        const char *rwx = "rwxrwxrwx";
        for (int i = 0; i < 9; ++i) buf[1 + i] = (m & (1u << (8 - i))) ? rwx[i] : '-';
        buf[10] = '\0';
        gtk_label_set_text(lbl, buf);
        break;
    }
    }
}

} // namespace

std::string FilePanel::rule_colour(GFileInfo *info) {
    int idx = info ? rule_of(info) : -1;
    return idx >= 0 && idx < static_cast<int>(g_file_rules().size()) ? g_file_rules()[idx].fg : std::string();
}

// ---------------------------------------------------------------------------

// Order of the three rows: [path] [status] list [status] [path], by the two settings.
void FilePanel::relayout() {
    if (!path_row_ || !status_ || !list_row_ || !root_) return;
    GtkWidget *prev = nullptr;
    auto put = [&](GtkWidget *w) {
        gtk_box_reorder_child_after(GTK_BOX(root_), w, prev);
        prev = w;
    };
    if (!path_at_bottom_) put(path_row_);
    if (!status_at_bottom_) put(status_);
    put(list_row_);
    if (status_at_bottom_) put(status_);
    if (path_at_bottom_) put(path_row_);
    // Between two rows the box spacing is the gap (the same above and below); only as the last row of the panel
    // does the status line keep its own gap at the bottom.
    gtk_widget_set_margin_bottom(status_, gtk_widget_get_next_sibling(status_) ? 0 : 6);
}

void FilePanel::set_path_bottom(bool bottom) {
    path_at_bottom_ = bottom;
    for (FilePanel *p : all_panels_) p->relayout();
}

int FilePanel::nav_pos_from(const std::string &s) {
    if (s == "right") return 1;
    if (s == "around") return 2;
    if (s == "hidden") return 3;
    return 0;
}

void FilePanel::set_nav_pos(int side, int pos) {
    if (side < 0 || side > 1) return;
    nav_pos_[side] = pos < 0 || pos > 3 ? 0 : pos;
    for (FilePanel *p : all_panels_)
        if (p->side_ == side) p->place_nav();
}

void FilePanel::place_nav() {
    if (!path_row_ || !nav_back_ || !nav_fwd_ || !nav_hist_ || !path_entry_) return;
    int pos = nav_pos_[side_];
    gtk_widget_set_visible(nav_back_, pos != 3);
    gtk_widget_set_visible(nav_fwd_, pos != 3);
    gtk_widget_set_visible(nav_hist_, pos != 3);
    // the arrows hidden: ▾ at the end of the path itself
    gtk_entry_set_icon_from_icon_name(GTK_ENTRY(path_entry_), GTK_ENTRY_ICON_SECONDARY, pos == 3 ? "pan-down-symbolic" : nullptr);
    if (pos == 3) gtk_entry_set_icon_tooltip_text(GTK_ENTRY(path_entry_), GTK_ENTRY_ICON_SECONDARY, "Recent folders of this tab (the key under Esc: ~ or ;)");
    GtkBox *box = GTK_BOX(path_row_);
    if (pos == 1) {                                      // [path][▾][◀][▶]
        gtk_box_reorder_child_after(box, path_entry_, nullptr);
        gtk_box_reorder_child_after(box, nav_hist_, path_entry_);
        gtk_box_reorder_child_after(box, nav_back_, nav_hist_);
        gtk_box_reorder_child_after(box, nav_fwd_, nav_back_);
    } else if (pos == 2) {                               // [◀][path][▶][▾]
        gtk_box_reorder_child_after(box, nav_back_, nullptr);
        gtk_box_reorder_child_after(box, path_entry_, nav_back_);
        gtk_box_reorder_child_after(box, nav_fwd_, path_entry_);
        gtk_box_reorder_child_after(box, nav_hist_, nav_fwd_);
    } else {                                             // [◀][▶][▾][path] (also when hidden)
        gtk_box_reorder_child_after(box, nav_back_, nullptr);
        gtk_box_reorder_child_after(box, nav_fwd_, nav_back_);
        gtk_box_reorder_child_after(box, nav_hist_, nav_fwd_);
        gtk_box_reorder_child_after(box, path_entry_, nav_hist_);
    }
    if (grid_btn_ && gtk_widget_get_last_child(path_row_) != grid_btn_)   // the size of the thumbnails: always last
        gtk_box_reorder_child_after(box, grid_btn_, gtk_widget_get_last_child(path_row_));
}

void FilePanel::grid_size_menu() {
    GtkWidget *pop = gtk_popover_new();
    gtk_widget_set_parent(pop, grid_btn_);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    for (auto set : {gtk_widget_set_margin_top, gtk_widget_set_margin_bottom, gtk_widget_set_margin_start,
                     gtk_widget_set_margin_end})
        set(box, 6);
    GtkWidget *first = nullptr;
    static const char *const names[] = {"Small", "Medium", "Large"};
    for (int i = 0; i < 3; ++i) {
        GtkWidget *c = gtk_check_button_new_with_label(names[i]);
        if (first) gtk_check_button_set_group(GTK_CHECK_BUTTON(c), GTK_CHECK_BUTTON(first));
        else first = c;
        gtk_check_button_set_active(GTK_CHECK_BUTTON(c), grid_px_ == kGridPx[i]);   // a size between: none ticked
        g_object_set_data(G_OBJECT(c), "size", GINT_TO_POINTER(i));
        g_signal_connect(c, "toggled", G_CALLBACK(+[](GtkCheckButton *b, gpointer) {
            if (!gtk_check_button_get_active(b)) return;
            set_grid_size(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "size")));
            if (on_grid_size_) on_grid_size_(grid_px_);
        }), nullptr);
        gtk_box_append(GTK_BOX(box), c);
    }
    gtk_popover_set_child(GTK_POPOVER(pop), box);
    g_signal_connect(pop, "closed", G_CALLBACK(+[](GtkPopover *pp, gpointer) {
        g_idle_add_once([](gpointer w) {
            if (gtk_widget_get_parent(GTK_WIDGET(w))) gtk_widget_unparent(GTK_WIDGET(w));
            g_object_unref(w);
        }, g_object_ref(pp));
    }), nullptr);
    gtk_popover_popup(GTK_POPOVER(pop));
}

void FilePanel::set_status_bottom(bool bottom) {
    status_at_bottom_ = bottom;
    for (FilePanel *p : all_panels_) p->relayout();
}

// The key under Esc, left of 1 (` ~ on an English keyboard, ; on a Czech one): by its place, not by its character,
// so it works with every layout (GDK keycode = evdev 41 + 8).
constexpr guint kKeyUnderEsc = 49;

FilePanel::FilePanel(const std::string &start_path, Edge edge) {
    side_ = edge == Edge::Right ? 1 : 0;      // which lister: its own set of columns (see set_columns)
    root_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    g_object_add_weak_pointer(G_OBJECT(root_), reinterpret_cast<gpointer *>(&root_));   // null once destroyed
    gtk_widget_add_css_class(root_, "pane");

    // A click anywhere in the panel (empty space, status line, …) makes it the active one.
    GtkGesture *anyclick = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(anyclick), 0);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(anyclick), GTK_PHASE_CAPTURE);
    g_signal_connect(anyclick, "pressed", G_CALLBACK(+[](GtkGestureClick *g, int, double x, double y, gpointer self) {
        auto *p = static_cast<FilePanel *>(self);
        if (gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(g)) == GDK_BUTTON_PRIMARY)
            p->kb_marking_ = false;                      // a left click: GTK selects anew, the keyboard marks end
        GtkWidget *hit = gtk_widget_pick(p->root_, x, y, GTK_PICK_DEFAULT);
        if (hit && (hit == p->path_entry_ || gtk_widget_is_ancestor(hit, p->path_entry_))) return;   // typing in the path
        if (hit && p->chat_) {                           // a click into a text field of a tab (the Tox message):
            GtkWidget *e = hit;                          // it is focused by that click, nothing is selected for it
            while (e && !GTK_IS_EDITABLE(e)) e = gtk_widget_get_parent(e);
            if (e) return;
        }
        if (!p->list_has_focus()) p->grab_list_focus();
    }), this);
    gtk_widget_add_controller(root_, GTK_EVENT_CONTROLLER(anyclick));

    path_entry_ = gtk_entry_new();
    gtk_widget_add_css_class(path_entry_, "path-entry");
    gtk_widget_set_hexpand(path_entry_, TRUE);
    // ▾ the recent folders of this tab: next to ◀ ▶ (place_nav), or at the end of the path when the arrows are
    // hidden (a click into the text still edits the path)
    g_signal_connect(path_entry_, "icon-press", G_CALLBACK(+[](GtkEntry *, GtkEntryIconPosition pos, gpointer self) {
        if (pos == GTK_ENTRY_ICON_SECONDARY) static_cast<FilePanel *>(self)->show_recent();
    }), this);
    // ◀ ▶ in front of the path: back and forward through the folders of this tab (a wrong click undone)
    path_row_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_widget_add_css_class(path_row_, "path-row");            // its gap from the frame of the lister (main.cc)
    nav_back_ = gtk_button_new_from_icon_name("go-previous-symbolic");
    nav_fwd_ = gtk_button_new_from_icon_name("go-next-symbolic");
    nav_hist_ = gtk_button_new_from_icon_name("pan-down-symbolic");
    gtk_widget_set_tooltip_text(nav_hist_, "Recent folders of this tab (the key under Esc: ~ or ;)");
    g_signal_connect(nav_hist_, "clicked", G_CALLBACK(+[](GtkButton *, gpointer s) {
        static_cast<FilePanel *>(s)->show_recent();
    }), this);
    for (GtkWidget *b : {nav_back_, nav_fwd_, nav_hist_}) {
        gtk_widget_add_css_class(b, "flat");
        gtk_widget_add_css_class(b, "path-nav");
        gtk_widget_set_focusable(b, FALSE);
        gtk_widget_set_focus_on_click(b, FALSE);
        gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
        gtk_box_append(GTK_BOX(path_row_), b);
    }
    g_signal_connect(nav_back_, "clicked", G_CALLBACK(+[](GtkButton *, gpointer s) {
        auto *p = static_cast<FilePanel *>(s);
        p->go_back();
        p->grab_list_focus();
    }), this);
    g_signal_connect(nav_fwd_, "clicked", G_CALLBACK(+[](GtkButton *, gpointer s) {
        auto *p = static_cast<FilePanel *>(s);
        p->go_forward();
        p->grab_list_focus();
    }), this);
    gtk_box_append(GTK_BOX(path_row_), path_entry_);
    // the grid of thumbnails: their size right here (Small / Medium / Large; Ctrl + the wheel too)
    grid_btn_ = gtk_button_new_from_icon_name("opusfm-photo-symbolic");
    gtk_widget_add_css_class(grid_btn_, "flat");
    gtk_widget_add_css_class(grid_btn_, "path-nav");
    gtk_widget_set_focusable(grid_btn_, FALSE);
    gtk_widget_set_focus_on_click(grid_btn_, FALSE);
    gtk_widget_set_valign(grid_btn_, GTK_ALIGN_CENTER);
    gtk_widget_set_tooltip_text(grid_btn_, "Size of the thumbnails (Ctrl + mouse wheel in the grid: smoothly)");
    gtk_widget_set_visible(grid_btn_, FALSE);
    g_signal_connect(grid_btn_, "clicked", G_CALLBACK(+[](GtkButton *, gpointer s) {
        static_cast<FilePanel *>(s)->grid_size_menu();
    }), this);
    gtk_box_append(GTK_BOX(path_row_), grid_btn_);
    gtk_box_append(GTK_BOX(root_), path_row_);                   // the final order: relayout()
    place_nav();
    update_nav();
    g_signal_connect(path_entry_, "activate", G_CALLBACK(on_path_entered), this);

    // Status line above the list: folders and files, selection, free space, hidden entries.
    status_ = gtk_label_new("");
    gtk_widget_add_css_class(status_, "pane-status");
    gtk_label_set_xalign(GTK_LABEL(status_), 0.5f);      // centred over the whole width of the lister
    gtk_widget_set_hexpand(status_, TRUE);
    gtk_label_set_ellipsize(GTK_LABEL(status_), PANGO_ELLIPSIZE_END);
    gtk_label_set_width_chars(GTK_LABEL(status_), 1);
    gtk_widget_set_margin_start(status_, 6);
    gtk_widget_set_margin_end(status_, 6);
    gtk_widget_set_margin_bottom(status_, 6);            // the same gap below as at the sides
    gtk_box_append(GTK_BOX(root_), status_);

    // The column view is created first (without model) because its sorter is
    // needed to build the model chain.
    list_ = gtk_column_view_new(nullptr);
    gtk_column_view_set_show_column_separators(GTK_COLUMN_VIEW(list_), TRUE);
    build_columns();

    GtkWidget *sw = gtk_scrolled_window_new();
    list_sw_ = sw;
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), list_);
    gtk_widget_set_vexpand(sw, TRUE);
    gtk_widget_set_hexpand(sw, TRUE);
    GtkWidget *list_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    list_row_ = list_row;
    gtk_widget_set_vexpand(list_row, TRUE);
    gtk_widget_set_hexpand(list_row, TRUE);

    (void)edge;   // the ".." is the first column of the list now
    // The ".." as one strip along the left edge of the list (setting; see apply_up_mode).
    up_strip_ = gtk_label_new("..");
    gtk_widget_add_css_class(up_strip_, "up-strip");
    gtk_widget_set_overflow(up_strip_, GTK_OVERFLOW_HIDDEN);
    gtk_widget_set_vexpand(up_strip_, TRUE);
    gtk_widget_set_cursor_from_name(up_strip_, "pointer");
    gtk_widget_set_tooltip_text(up_strip_, "Parent directory (..)\nRight click: previous directory");
    gtk_widget_set_size_request(up_strip_, up_width_, -1);
    {
        GtkGesture *left = gtk_gesture_click_new();
        gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(left), GDK_BUTTON_PRIMARY);
        g_signal_connect(left, "pressed", G_CALLBACK(+[](GtkGestureClick *g, int, double, double, gpointer s) {
            gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
            auto *p = static_cast<FilePanel *>(s);
            p->go_up();
            p->grab_list_focus();
        }), this);
        gtk_widget_add_controller(up_strip_, GTK_EVENT_CONTROLLER(left));
        GtkGesture *right = gtk_gesture_click_new();
        gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(right), GDK_BUTTON_SECONDARY);
        g_signal_connect(right, "pressed", G_CALLBACK(+[](GtkGestureClick *g, int, double, double, gpointer s) {
            gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
            auto *p = static_cast<FilePanel *>(s);
            p->go_back();
            p->grab_list_focus();
        }), this);
        gtk_widget_add_controller(up_strip_, GTK_EVENT_CONTROLLER(right));
    }
    gtk_box_append(GTK_BOX(list_row), up_strip_);
    gtk_box_append(GTK_BOX(list_row), sw);
    all_panels_.insert(this);
    // At the quit the window (and the widgets of this panel) go before the panel itself: from then on nothing that
    // answers later (the free space asked in the background …) may touch them.
    g_signal_connect(root_, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer self) {
        all_panels_.erase(static_cast<FilePanel *>(self));
    }), this);
    apply_up_mode();
    gtk_box_append(GTK_BOX(root_), list_row);
    relayout();

    // Model chain:
    //   GtkDirectoryList -> GtkFilterListModel (hidden files)
    //                    -> GtkSortListModel (dirs first + clicked column)
    //                    -> GtkMultiSelection -> GtkColumnView
    dir_list_ = gtk_directory_list_new(kAttributes, nullptr);
    gtk_directory_list_set_monitored(dir_list_, TRUE);  // live updates

    filter_ = GTK_FILTER(gtk_custom_filter_new(filter_visible, this, nullptr));
    GtkFilterListModel *filtered = gtk_filter_list_model_new(G_LIST_MODEL(dir_list_), filter_);

    // Before the list is sorted anew (this handler runs before the sort model's): remember the cursor's entry.
    // The sorter is held and disconnected in ~FilePanel: after a tab is closed the column view (and its sorter) can
    // still change a moment later, and the handlers must not reach the deleted panel then.
    cv_sorter_ = GTK_SORTER(g_object_ref(gtk_column_view_get_sorter(GTK_COLUMN_VIEW(list_))));
    g_signal_connect(cv_sorter_, "changed",
        G_CALLBACK(+[](GtkSorter *, GtkSorterChange, gpointer self) {
            auto *p = static_cast<FilePanel *>(self);
            p->sort_keep_.clear();
            p->sort_y_ = -1;
            if (GFileInfo *info = p->info_at(p->cursor_)) {
                if (!is_dotdot(info)) { const char *n = g_file_info_get_name(info); p->sort_keep_ = n ? n : ""; }
                g_object_unref(info);
            }
            // where its row is on the screen: it stays there after the sort (the rows around it change)
            GtkAdjustment *a = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(p->list_));
            p->sort_rh_ = p->row_height();
            if (a && p->sort_rh_ > 0 && !p->grid_mode_)
                p->sort_y_ = p->cursor_ * p->sort_rh_ - gtk_adjustment_get_value(a);
        }), this);
    GtkMultiSorter *sorter = gtk_multi_sorter_new();
    gtk_multi_sorter_append(sorter, GTK_SORTER(gtk_custom_sorter_new(cmp_dirs_first, nullptr, nullptr)));
    gtk_multi_sorter_append(sorter, GTK_SORTER(g_object_ref(gtk_column_view_get_sorter(GTK_COLUMN_VIEW(list_)))));
    GtkSortListModel *sorted = gtk_sort_list_model_new(G_LIST_MODEL(filtered), GTK_SORTER(sorter));

    // Synthetic ".." row: a separate one-item store placed in front of the
    // sorted model, so it always stays on top regardless of sort order.
    dotdot_info_ = g_file_info_new();
    g_file_info_set_name(dotdot_info_, "..");
    g_file_info_set_display_name(dotdot_info_, "..");
    g_file_info_set_file_type(dotdot_info_, G_FILE_TYPE_DIRECTORY);
    GIcon *up_icon = g_themed_icon_new("go-up");
    g_file_info_set_icon(dotdot_info_, up_icon);
    g_object_unref(up_icon);
    dotdot_store_ = g_list_store_new(G_TYPE_FILE_INFO);

    GListStore *sources = g_list_store_new(G_TYPE_LIST_MODEL);
    g_list_store_append(sources, dotdot_store_);
    g_list_store_append(sources, sorted);
    g_object_unref(sorted);  // the store holds it now
    GtkFlattenListModel *flat = gtk_flatten_list_model_new(G_LIST_MODEL(sources));  // takes sources

    GtkMultiSelection *sel = gtk_multi_selection_new(G_LIST_MODEL(flat));
    selection_ = GTK_SELECTION_MODEL(sel);
    gtk_column_view_set_model(GTK_COLUMN_VIEW(list_), selection_);
    g_object_unref(sel);  // the column view keeps it alive

    // A click on a column header sorts (the list is sorted by now): the cursor stays on its entry and the list scrolls
    // to it; without a cursor entry the list goes to the top.
    g_signal_connect(cv_sorter_, "changed",
        G_CALLBACK(+[](GtkSorter *, GtkSorterChange, gpointer self) {
            auto *p = static_cast<FilePanel *>(self);
            if (p->sort_by_us_ == 0 && on_user_sort_) on_user_sort_(p);   // a click: the tabs opened later sort so too
            int pos = p->sort_keep_.empty() ? -1 : p->find_position(p->sort_keep_.c_str());
            p->sort_keep_.clear();
            if (pos >= 0) p->cursor_ = static_cast<guint>(pos);
            if (!gtk_widget_get_mapped(p->list_)) return;
            g_idle_add(+[](gpointer s) -> gboolean {
                auto *q = static_cast<FilePanel *>(s);
                if (closing_ || !all_panels_.count(q)) return G_SOURCE_REMOVE;
                bool keep = q->cursor_ > 0 && q->cursor_ < q->n_items();
                if (!keep) {
                    q->sort_y_ = -1;
                    gtk_column_view_scroll_to(GTK_COLUMN_VIEW(q->list_), 0, nullptr, GTK_LIST_SCROLL_NONE, nullptr);
                    return G_SOURCE_REMOVE;
                }
                q->scroll_view(q->cursor_, GTK_LIST_SCROLL_FOCUS);   // the row is built and focused (seen somewhere)
                if (q->sort_y_ < 0 || q->grid_mode_) return G_SOURCE_REMOVE;
                // Then, frame by frame once the list is laid out: where the focused row really is, the list moved by
                // the difference until it stands where it stood before the sort (the list view itself keeps its old
                // top row in place after a change, so a position set right away is taken back).
                q->sort_ticks_ = 0;
                gtk_widget_add_tick_callback(q->list_, [](GtkWidget *, GdkFrameClock *, gpointer d) -> gboolean {
                    auto *p = static_cast<FilePanel *>(d);
                    if (closing_ || !all_panels_.count(p) || ++p->sort_ticks_ > 12) { if (all_panels_.count(p)) p->sort_y_ = -1; return G_SOURCE_REMOVE; }
                    if (p->sort_ticks_ < 2) return G_SOURCE_CONTINUE;      // the first frame: not laid out yet
                    GtkRoot *root = gtk_widget_get_root(p->list_);
                    GtkWidget *f = root ? gtk_root_get_focus(root) : nullptr;
                    while (f && f != p->list_ && g_strcmp0(gtk_widget_get_css_name(f), "row") != 0) f = gtk_widget_get_parent(f);
                    GtkAdjustment *a = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(p->list_));
                    graphene_point_t in{0, 0}, out;
                    if (!f || f == p->list_ || !a || !gtk_widget_compute_point(f, p->list_, &in, &out)) return G_SOURCE_CONTINUE;
                    GtkWidget *header = gtk_widget_get_first_child(p->list_);
                    double head = header ? gtk_widget_get_height(header) : 0;
                    double delta = (out.y - head) - p->sort_y_;
                    double max = gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a);
                    double v = std::clamp(gtk_adjustment_get_value(a) + delta, 0.0, std::max(0.0, max));
                    if (std::fabs(v - gtk_adjustment_get_value(a)) < 1) {   // there (or as near as the list allows)
                        p->sort_y_ = -1;
                        return G_SOURCE_REMOVE;
                    }
                    gtk_adjustment_set_value(a, v);
                    return G_SOURCE_CONTINUE;
                }, q, nullptr);
                return G_SOURCE_REMOVE;
            }, self);
        }), this);
    g_signal_connect(list_, "activate", G_CALLBACK(on_activate_row), this);

    // The grid of thumbnails: the same model and selection as the list, shown instead of it (set_grid).
    {
        grid_ = gtk_grid_view_new(nullptr, nullptr);
        make_grid_factory();
        gtk_grid_view_set_model(GTK_GRID_VIEW(grid_), selection_);
        gtk_grid_view_set_max_columns(GTK_GRID_VIEW(grid_), 64);
        gtk_grid_view_set_enable_rubberband(GTK_GRID_VIEW(grid_), TRUE);
        g_signal_connect(grid_, "activate", G_CALLBACK(+[](GtkGridView *, guint pos, gpointer self) {
            static_cast<FilePanel *>(self)->activate_row(pos, true);
        }), this);
        grid_sw_ = gtk_scrolled_window_new();
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(grid_sw_), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(grid_sw_), grid_);
        gtk_widget_set_vexpand(grid_sw_, TRUE);
        gtk_widget_set_hexpand(grid_sw_, TRUE);
        gtk_widget_set_visible(grid_sw_, FALSE);
        gtk_box_append(GTK_BOX(list_row_), grid_sw_);
        {   // Ctrl + the wheel: bigger / smaller thumbnails (the wheel alone scrolls)
            GtkEventController *zs = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
            gtk_event_controller_set_propagation_phase(zs, GTK_PHASE_CAPTURE);
            g_signal_connect(zs, "scroll", G_CALLBACK(+[](GtkEventControllerScroll *c, double, double dy, gpointer) -> gboolean {
                GdkModifierType st = gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(c));
                if (!(st & GDK_CONTROL_MASK) || dy == 0) return FALSE;
                static gint64 last = 0;                  // a touchpad sends many small steps: one per 40 ms
                gint64 now = g_get_monotonic_time();
                if (now - last < 40000) return TRUE;
                last = now;
                int px = std::clamp(grid_px_ + (dy < 0 ? 16 : -16), 64, 320);   // smoothly, 16 px a step
                if (px != grid_px_) {
                    set_grid_px(px);
                    if (on_grid_size_) on_grid_size_(px);
                }
                return TRUE;
            }), nullptr);
            gtk_widget_add_controller(grid_sw_, zs);
        }
        GtkEventController *ta = gtk_event_controller_key_new();
        gtk_event_controller_set_propagation_phase(ta, GTK_PHASE_CAPTURE);
        g_signal_connect(ta, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint kv, guint code, GdkModifierType st, gpointer self) -> gboolean {
            if (code == kKeyUnderEsc && !(st & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SUPER_MASK | GDK_SHIFT_MASK))) {
                static_cast<FilePanel *>(self)->show_recent();
                return TRUE;
            }
            return static_cast<FilePanel *>(self)->type_ahead(kv, st);
        }), this);
        gtk_widget_add_controller(grid_, ta);
        static bool css = false;
        if (!css) {
            css = true;
            GtkCssProvider *cp = gtk_css_provider_new();
            gtk_css_provider_load_from_string(cp,
                ".grid-item { padding: 4px; }"
                "gridview > child { padding: 2px; margin: 2px; border-radius: 8px; }"
                ".git-cell { font-weight: 700; }"
                ".git-M { color: #f6d32d; } .git-A { color: #57e389; } .git-D { color: #f66151; }"
                ".git-R { color: #99c1f1; } .git-U { color: #dc8add; } .git-N { color: #8ff0a4; opacity: 0.8; }"
                ".git-I { opacity: 0.45; }");
            gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                                       GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
            g_object_unref(cp);
        }
    }
    apply_view();
    // Held like cv_sorter_: the models can still report changes after a closed tab's panel is deleted.
    models_held_[0] = G_OBJECT(g_object_ref(dir_list_));
    models_held_[1] = G_OBJECT(g_object_ref(selection_));
    g_signal_connect(dir_list_, "notify::loading", G_CALLBACK(on_loading_changed), this);
    g_signal_connect(dir_list_, "notify::error", G_CALLBACK(on_loading_changed), this);
    g_signal_connect(selection_, "items-changed", G_CALLBACK(on_model_changed), this);
    g_signal_connect(selection_, "selection-changed", G_CALLBACK(on_selection_changed), this);

    GtkEventController *fc = gtk_event_controller_focus_new();
    g_signal_connect(fc, "enter", G_CALLBACK(on_focus_enter), this);
    gtk_widget_add_controller(root_, fc);

    install_shortcuts();

    // Right mouse button selects: press and drag to paint rows, click toggles one row.
    GtkGesture *rsel = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(rsel), GDK_BUTTON_SECONDARY);
    // Capture phase: the list's own row gestures must not get the right button before us.
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(rsel), GTK_PHASE_CAPTURE);
    g_signal_connect(rsel, "pressed", G_CALLBACK(on_rsel_pressed), this);
    g_signal_connect(rsel, "end", G_CALLBACK(on_rsel_end), this);
    gtk_widget_add_controller(list_, GTK_EVENT_CONTROLLER(rsel));
    // The left button: the row clicked becomes the cursor row (cursor_), even where GTK does not make it a selection.
    GtkGesture *lcur = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(lcur), GDK_BUTTON_PRIMARY);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(lcur), GTK_PHASE_CAPTURE);
    g_signal_connect(lcur, "pressed", G_CALLBACK(+[](GtkGestureClick *, int, double x, double y, gpointer self) {
        auto *p = static_cast<FilePanel *>(self);
        int pos = p->row_at(x, y);
        if (pos < 0) return;
        p->cursor_ = static_cast<guint>(pos);
        // not claimed: the list handles the click as before
    }), this);
    gtk_widget_add_controller(list_, GTK_EVENT_CONTROLLER(lcur));
    GtkEventController *rmotion = gtk_event_controller_motion_new();
    gtk_event_controller_set_propagation_phase(rmotion, GTK_PHASE_CAPTURE);
    g_signal_connect(rmotion, "motion", G_CALLBACK(on_rsel_motion), this);
    gtk_widget_add_controller(list_, rmotion);
    // The middle button (a press of the wheel) on a folder: that folder in a new tab (main: or its tab, when open already)
    for (GtkWidget *w : {list_, grid_}) {
        GtkGesture *mid = gtk_gesture_click_new();
        gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(mid), GDK_BUTTON_MIDDLE);
        gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(mid), GTK_PHASE_CAPTURE);
        g_signal_connect(mid, "pressed", G_CALLBACK(+[](GtkGestureClick *g, int, double x, double y, gpointer self) {
            auto *p = static_cast<FilePanel *>(self);
            int pos = p->row_at(x, y);
            GFileInfo *info = pos >= 0 ? p->info_at(static_cast<guint>(pos)) : nullptr;
            if (!info) return;
            if (is_dir(info) && !is_dotdot(info) && p->cur_ && on_open_tab_) {
                gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
                GFile *f = g_file_get_child(p->cur_, g_file_info_get_name(info));
                on_open_tab_(p, f);
                g_object_unref(f);
            }
            g_object_unref(info);
        }), this);
        gtk_widget_add_controller(w, GTK_EVENT_CONTROLLER(mid));
    }
    // The same right-button selecting in the grid of thumbnails: click toggles a tile, dragging paints tiles.
    {
        GtkGesture *grs = gtk_gesture_click_new();
        gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(grs), GDK_BUTTON_SECONDARY);
        gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(grs), GTK_PHASE_CAPTURE);
        g_signal_connect(grs, "pressed", G_CALLBACK(on_rsel_pressed), this);
        g_signal_connect(grs, "end", G_CALLBACK(on_rsel_end), this);
        gtk_widget_add_controller(grid_, GTK_EVENT_CONTROLLER(grs));
        GtkEventController *gm = gtk_event_controller_motion_new();
        gtk_event_controller_set_propagation_phase(gm, GTK_PHASE_CAPTURE);
        g_signal_connect(gm, "motion", G_CALLBACK(on_rsel_motion), this);
        gtk_widget_add_controller(grid_, gm);
    }

    open_display_path(start_path);
}

// Start directory / restored directory (fall back to $HOME)
void FilePanel::open_display_path(const std::string &start_path) {
    if (start_path.rfind("tox://", 0) == 0) {            // a chat tab: the folder underneath is $HOME
        GFile *home = g_file_new_for_path(g_get_home_dir());
        set_directory(home);
        g_object_unref(home);
        open_chat(start_path.substr(6));
        return;
    }
    std::string start_real = avfs::from_display(start_path);
    if (start_real != start_path) avfs::ensure_mounted();
    GFile *start = g_file_new_for_path(start_real.c_str());
    if (g_file_query_file_type(start, G_FILE_QUERY_INFO_NONE, nullptr) != G_FILE_TYPE_DIRECTORY) {
        g_object_unref(start);
        start = g_file_new_for_path(g_get_home_dir());
    }
    set_directory(start);
    g_object_unref(start);
}

void FilePanel::apply_up_mode() {
    if (up_col_) gtk_column_view_column_set_visible(up_col_, up_mode_ == 0);
    // the narrow header (no side padding) belongs to the ".." column only, not to Name when ".." is off
    if (list_) {
        if (up_mode_ == 0) gtk_widget_add_css_class(list_, "up-col-on");
        else gtk_widget_remove_css_class(list_, "up-col-on");
    }
    if (up_strip_) gtk_widget_set_visible(up_strip_, up_mode_ == 1);
}

void FilePanel::set_icons(bool dirs, bool files) {
    if (dirs == show_dir_icons_ && files == show_file_icons_) return;
    show_dir_icons_ = dirs;
    show_file_icons_ = files;
    for (FilePanel *p : all_panels_) p->reload();
}

void FilePanel::set_up_width(int px) {
    up_width_ = std::clamp(px, 16, 160);
    for (FilePanel *p : all_panels_) {
        if (p->up_col_) gtk_column_view_column_set_fixed_width(p->up_col_, up_width_);
        if (p->up_strip_) gtk_widget_set_size_request(p->up_strip_, up_width_, -1);
    }
}

void FilePanel::set_up_mode(int mode) {
    up_mode_ = mode < 0 || mode > 2 ? 0 : mode;
    for (FilePanel *p : all_panels_) p->apply_up_mode();
}

FilePanel::~FilePanel() {
    // The weak pointer to root_ lives in this object: GTK finalizes the widgets of a closed tab only after the panel
    // is deleted and would then write NULL into freed memory (heap corruption: crashes after Ctrl+W, often in FreeType).
    if (root_) {
        g_signal_handlers_disconnect_by_data(root_, this);
        g_object_remove_weak_pointer(G_OBJECT(root_), reinterpret_cast<gpointer *>(&root_));
    }
    stop_measure();
    all_panels_.erase(this);
    if (restore_idle_) g_source_remove(restore_idle_);
    if (unsel_idle_) g_source_remove(unsel_idle_);
    if (git_timer_) g_source_remove(git_timer_);
    if (mon_timer_) g_source_remove(mon_timer_);
    if (mon_) { g_signal_handlers_disconnect_by_data(mon_, this); g_file_monitor_cancel(mon_); g_object_unref(mon_); }
    if (cv_sorter_) { g_signal_handlers_disconnect_by_data(cv_sorter_, this); g_clear_object(&cv_sorter_); }
    for (GObject *&o : models_held_)
        if (o) { g_signal_handlers_disconnect_by_data(o, this); g_clear_object(&o); }
    if (git_cancel_) { g_cancellable_cancel(git_cancel_); g_object_unref(git_cancel_); }
    g_clear_object(&cur_);
    g_clear_object(&dotdot_store_);
    g_clear_object(&dotdot_info_);
}

void FilePanel::build_columns() {
    auto *cv = GTK_COLUMN_VIEW(list_);

    auto add = [&](const char *title, GtkListItemFactory *factory, GCompareDataFunc cmpf,
                   bool expand, int width) {
        GtkColumnViewColumn *col = gtk_column_view_column_new(title, factory);
        GtkSorter *sorter = GTK_SORTER(gtk_custom_sorter_new(cmpf, nullptr, nullptr));
        gtk_column_view_column_set_sorter(col, sorter);
        g_object_unref(sorter);
        gtk_column_view_column_set_resizable(col, TRUE);
        gtk_column_view_column_set_expand(col, expand);
        ++cols_by_us_;
        if (width > 0) gtk_column_view_column_set_fixed_width(col, width);
        gtk_column_view_append_column(cv, col);
        --cols_by_us_;
        g_signal_connect(col, "notify::fixed-width", G_CALLBACK(on_col_width), this);   // a drag of the user
        g_object_unref(col);
        return col;  // still valid: the column view holds a reference
    };

    // First column: ".." (before the icons). No sorter, fixed width.
    GtkListItemFactory *uf = gtk_signal_list_item_factory_new();
    g_signal_connect(uf, "setup", G_CALLBACK(up_setup), this);
    g_signal_connect(uf, "bind", G_CALLBACK(up_bind), nullptr);
    GtkColumnViewColumn *up_col = gtk_column_view_column_new("", uf);   // no ".." in the header: the rows show it
    gtk_column_view_column_set_fixed_width(up_col, up_width_);
    gtk_column_view_column_set_resizable(up_col, FALSE);
    gtk_column_view_append_column(cv, up_col);
    up_col_ = up_col;                       // the column view keeps the reference
    g_object_unref(up_col);

    GtkListItemFactory *f = gtk_signal_list_item_factory_new();
    g_signal_connect(f, "setup", G_CALLBACK(name_setup), nullptr);
    g_signal_connect(f, "bind", G_CALLBACK(name_bind), this);
    GtkColumnViewColumn *name_col = add("Name", f, cmp_name, true, 0);
    name_col_ = name_col;

    constexpr int kCellPadding = 40;   // generous: theme padding of a cell + column separator
    col_min_[1] = text_width("1023,9 kB") + kCellPadding;
    col_min_[2] = text_width("0000-00-00 00:00") + kCellPadding;
    col_min_[3] = text_width("drwxr-xr-x") + kCellPadding;

    const struct { const char *title; Column id; GCompareDataFunc cmp; int width; } cols[] = {
        // Widths are measured from the real font (sample text + cell padding) instead of
        // guessed: fixed guesses clipped "Mode", and leaving it to GTK collapsed the columns.
        {"Size",     COL_SIZE,  cmp_size,  col_min_[1]},
        {"Modified", COL_MTIME, cmp_mtime, col_min_[2]},
        {"Mode",     COL_MODE,  cmp_mode,  col_min_[3]},
        {"Owner",    COL_OWNER, cmp_owner, text_width("wwwwwwwwww") + kCellPadding},   // after Mode: saved widths stay valid
        {"Group",    COL_GROUP, cmp_group, text_width("wwwwwwwwww") + kCellPadding},
        {"Comment",  COL_COMMENT, cmp_comment, text_width("wwwwwwwwwwwwwwwwwwww") + kCellPadding},   // after Group: saved widths stay valid
        {"Ext",      COL_EXT,   cmp_ext,   text_width("wwwww") + kCellPadding},        // click = sort by the extension
        {"Type",     COL_TYPE,  cmp_type,  text_width("wwwwwwwwww") + kCellPadding},   // click = sort by the file type rule
        {"Git",      COL_GIT,   cmp_git,   text_width("www") + kCellPadding},          // M changed, A added, ? new, ! ignored
    };
    for (const auto &c : cols) {
        GtkListItemFactory *lf = gtk_signal_list_item_factory_new();
        g_signal_connect(lf, "setup", G_CALLBACK(label_setup), GINT_TO_POINTER(c.id));
        g_signal_connect(lf, "bind", G_CALLBACK(label_bind), GINT_TO_POINTER(c.id));
        GtkColumnViewColumn *col = add(c.title, lf, c.cmp, false, c.width);
        col_[c.id] = col;
    }
    apply_columns();

    ++sort_by_us_;
    gtk_column_view_sort_by_column(cv, name_col, GTK_SORT_ASCENDING);
    --sort_by_us_;
}

int FilePanel::text_width(const char *sample) const {
    PangoLayout *l = gtk_widget_create_pango_layout(list_, sample);
    PangoFontDescription *fd = pango_font_description_copy(pango_context_get_font_description(pango_layout_get_context(l)));
    pango_font_description_set_family(fd, "monospace");
    pango_layout_set_font_description(l, fd);
    int w = 0, h = 0;
    pango_layout_get_pixel_size(l, &w, &h);
    pango_font_description_free(fd);
    g_object_unref(l);
    return w;
}

// "Show the keys pressed": a key of the lister was used (main shows the sign)
static void key_sign(const char *accel, const char *what) { if (FilePanel::on_key_used_) FilePanel::on_key_used_(accel, what); }

// Keys the list handles itself (Enter, ↑ ↓ PgUp PgDn Home End): only their sign
static void list_key_sign(guint kv, GdkModifierType st) {
    if (st & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SUPER_MASK | GDK_SHIFT_MASK)) return;
    static const std::pair<guint, const char *> keys[] = {
        {GDK_KEY_Return, "Return"}, {GDK_KEY_KP_Enter, "Return"}, {GDK_KEY_Up, "Up"}, {GDK_KEY_Down, "Down"},
        {GDK_KEY_Page_Up, "Page_Up"}, {GDK_KEY_Page_Down, "Page_Down"}, {GDK_KEY_Home, "Home"}, {GDK_KEY_End, "End"}};
    for (const auto &k : keys)
        if (kv == k.first) key_sign(k.second, kv == GDK_KEY_Return || kv == GDK_KEY_KP_Enter ? "Open" : "Move the cursor");
}

void FilePanel::install_shortcuts() {
    // "Show the keys pressed" (Settings): the sign of main for the keys of the lister too
    static auto key_used = [](const char *accel, const char *what) { if (on_key_used_) on_key_used_(accel, what); };
    GtkEventController *sc = gtk_shortcut_controller_new();
    gtk_shortcut_controller_set_scope(GTK_SHORTCUT_CONTROLLER(sc), GTK_SHORTCUT_SCOPE_LOCAL);

    auto add = [&](const char *accel, GtkShortcutFunc fn) {
        GtkShortcut *s = gtk_shortcut_new(gtk_shortcut_trigger_parse_string(accel),
                                          gtk_callback_action_new(fn, this, nullptr));
        gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(sc), s);
    };

    add("BackSpace", [](GtkWidget *, GVariant *, gpointer self) -> gboolean {
        if (static_cast<FilePanel *>(self)->is_chat()) return FALSE;   // typing in the chat
        key_used("BackSpace", "Parent folder"); static_cast<FilePanel *>(self)->go_up(); return TRUE; });
    add("<Alt>Left", [](GtkWidget *, GVariant *, gpointer self) -> gboolean {
        if (static_cast<FilePanel *>(self)->is_chat()) return FALSE;   // e.g. Back in the web tab
        key_used("<Alt>Left", "Back"); static_cast<FilePanel *>(self)->go_back(); return TRUE; });
    add("<Alt>Right", [](GtkWidget *, GVariant *, gpointer self) -> gboolean {
        if (static_cast<FilePanel *>(self)->is_chat()) return FALSE;
        key_used("<Alt>Right", "Forward"); static_cast<FilePanel *>(self)->go_forward(); return TRUE; });
    add("<Alt>Up", [](GtkWidget *, GVariant *, gpointer self) -> gboolean {
        if (static_cast<FilePanel *>(self)->is_chat()) return FALSE;   // typing in the chat
        key_used("<Alt>Up", "Parent folder"); static_cast<FilePanel *>(self)->go_up(); return TRUE; });
    add("<Control>h", [](GtkWidget *, GVariant *, gpointer self) -> gboolean {
        if (static_cast<FilePanel *>(self)->is_chat()) return FALSE;   // typing in the chat
        key_used("<Control>h", "Hidden files"); static_cast<FilePanel *>(self)->toggle_hidden(); return TRUE; });
    add("<Control>l", [](GtkWidget *, GVariant *, gpointer self) -> gboolean {
        if (static_cast<FilePanel *>(self)->is_chat()) return FALSE;
        key_used("<Control>l", "Edit the path"); gtk_widget_grab_focus(static_cast<FilePanel *>(self)->path_entry_); return TRUE; });

    gtk_widget_add_controller(root_, sc);

    // Cursor keys: Left = parent directory, Right = enter the directory (or archive) under the cursor.
    // Capture phase, because the list would otherwise use them to move between cells; only while the
    // list has the focus, so that the path entry keeps its text cursor keys.
    GtkEventController *nav = gtk_shortcut_controller_new();
    gtk_event_controller_set_propagation_phase(nav, GTK_PHASE_CAPTURE);
    gtk_shortcut_controller_set_scope(GTK_SHORTCUT_CONTROLLER(nav), GTK_SHORTCUT_SCOPE_LOCAL);
    auto add_nav = [&](const char *accel, GtkShortcutFunc fn) {
        GtkShortcut *s = gtk_shortcut_new(gtk_shortcut_trigger_parse_string(accel),
                                          gtk_callback_action_new(fn, this, nullptr));
        gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(nav), s);
    };
    add_nav("Left", [](GtkWidget *, GVariant *, gpointer self) -> gboolean {
        auto *p = static_cast<FilePanel *>(self);
        if (!p->list_has_focus() || p->grid_mode_) return FALSE;   // in the grid the arrows move between tiles
        key_sign("Left", "Parent folder (like Backspace)");
        p->go_up();
        return TRUE; });
    add_nav("Right", [](GtkWidget *, GVariant *, gpointer self) -> gboolean {
        auto *p = static_cast<FilePanel *>(self);
        if (!p->list_has_focus() || p->grid_mode_) return FALSE;
        GtkBitset *sel = gtk_selection_model_get_selection(p->selection_);
        if (!gtk_bitset_is_empty(sel)) p->cursor_ = gtk_bitset_get_minimum(sel);   // the row the arrows stopped at
        gtk_bitset_unref(sel);
        key_sign("Right", "Open (like Enter)");
        p->enter_cursor_dir();
        return TRUE; });
    gtk_widget_add_controller(root_, nav);

    GtkEventController *ta = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(ta, GTK_PHASE_CAPTURE);
    g_signal_connect(ta, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint kv, guint code, GdkModifierType st, gpointer self) -> gboolean {
        if (code == kKeyUnderEsc && !(st & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SUPER_MASK | GDK_SHIFT_MASK))) {
            key_used("Key under Esc", "Recent folders");
            static_cast<FilePanel *>(self)->show_recent();    // the key under Esc: the recent folders (▾)
            return TRUE;
        }
        list_key_sign(kv, st);                                // Enter, the arrows …: only the sign, the list does them
        return static_cast<FilePanel *>(self)->type_ahead(kv, st);
    }), this);
    gtk_widget_add_controller(list_, ta);
}

// Insert / Space (as in Total Commander): the entry under the cursor is selected or unselected; Insert then goes
// one row down, Space measures a folder. The other selected entries stay as they are.
void FilePanel::toggle_cursor_selection(bool next, bool measure) {
    guint n = n_items();
    if (n == 0) return;
    guint pos = std::min(cursor_, n - 1);
    GFileInfo *info = info_at(pos);
    bool dd = info && is_dotdot(info);
    bool dir = info && is_dir(info);
    std::string name = info ? g_file_info_get_name(info) : "";
    if (info) g_object_unref(info);
    if (!dd) {
        keysel_ = true;                                          // the cursor stays where it is (on_selection_changed)
        if (gtk_selection_model_is_selected(selection_, pos)) gtk_selection_model_unselect_item(selection_, pos);
        else gtk_selection_model_select_item(selection_, pos, FALSE);
        keysel_ = false;
        if (measure && dir && gtk_selection_model_is_selected(selection_, pos)) measure_dirs(name);
        GtkBitset *sel = gtk_selection_model_get_selection(selection_);
        kb_marking_ = !gtk_bitset_is_empty(sel);               // marking with the keyboard (until Esc / click / folder)
        gtk_bitset_unref(sel);
    }
    cursor_moved_ = true;
    set_cursor(next && pos + 1 < n ? pos + 1 : pos);
}

bool FilePanel::type_ahead(guint keyval, GdkModifierType state) {
    if (state & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SUPER_MASK | GDK_META_MASK)) return false;
    // Esc: the marks go (whatever made them)
    if (keyval == GDK_KEY_Escape) {
        kb_marking_ = false;
        GtkBitset *sel = gtk_selection_model_get_selection(selection_);
        bool any = !gtk_bitset_is_empty(sel);
        gtk_bitset_unref(sel);
        if (!any) return false;
        key_sign("Escape", "Clear the marks");
        gtk_selection_model_unselect_all(selection_);
        return true;
    }
    // marking with Insert / Space: the arrows move only the cursor (GTK would move the selection to the new row and
    // drop the marks made so far); Shift + arrows still extend a range as usual
    if (kb_marking_ && !grid_mode_ && !(state & GDK_SHIFT_MASK)) {
        switch (keyval) {
            case GDK_KEY_Down: case GDK_KEY_KP_Down: move_cursor_by(1); return true;
            case GDK_KEY_Up: case GDK_KEY_KP_Up: move_cursor_by(-1); return true;
            case GDK_KEY_Page_Down: case GDK_KEY_KP_Page_Down: move_cursor_by(kPage); return true;
            case GDK_KEY_Page_Up: case GDK_KEY_KP_Page_Up: move_cursor_by(-kPage); return true;
            case GDK_KEY_Home: case GDK_KEY_KP_Home: cursor_first(); return true;
            case GDK_KEY_End: case GDK_KEY_KP_End: cursor_last(); return true;
            default: break;
        }
    }
    gint64 now = g_get_monotonic_time();
    if (now - typed_at_ > 2000000) typed_.clear();             // a pause of 2 s: a new name (1 s was too short for
                                                                // slower typing: each letter started a new name)
    if (keyval == GDK_KEY_Insert || keyval == GDK_KEY_KP_Insert) {
        if (state & GDK_SHIFT_MASK) return false;
        key_sign("Insert", "Mark and go down");
        toggle_cursor_selection(true, false);
        return true;
    }
    if (keyval == GDK_KEY_space && typed_.empty() && !(state & GDK_SHIFT_MASK)) {   // not inside a typed name
        key_sign("space", "Mark (a folder: its size)");
        toggle_cursor_selection(false, true);
        return true;
    }
    gunichar ch = gdk_keyval_to_unicode(keyval);
    if (!ch || !g_unichar_isprint(ch)) return false;
    typed_at_ = now;
    char buf[8];
    buf[g_unichar_to_utf8(ch, buf)] = '\0';
    typed_ += buf;
    key_sign(("“" + typed_ + "”").c_str(), "Jump to a name");   // in quotes: shown as typed
    char *want = g_utf8_casefold(typed_.c_str(), -1);
    size_t wlen = strlen(want);
    guint n = n_items();
    bool found = false;
    for (guint i = 0; i < n && !found; ++i) {
        GFileInfo *info = info_at(i);
        if (!info) continue;
        if (!is_dotdot(info)) {
            char *nm = g_utf8_casefold(g_file_info_get_display_name(info), -1);
            if (strncmp(nm, want, wlen) == 0) { cursor_moved_ = true; set_cursor(i); cursor_to_top(); found = true; }
            g_free(nm);
        }
        g_object_unref(info);
    }
    g_free(want);
    return true;                                                // also when nothing matched: the key was meant for this
}

// --- navigation ------------------------------------------------------------

// ▾ of the address line: the folders this tab showed, newest first (the current one left out); 10 rows are seen, the
// rest scrolls; a click goes there, a click anywhere else closes it.
void FilePanel::show_recent() {
    std::string here;
    if (cur_)
        if (char *p = g_file_get_path(cur_)) { here = p; g_free(p); }
    GtkWidget *pop = gtk_popover_new();
    gtk_widget_set_parent(pop, path_entry_);
    gtk_popover_set_position(GTK_POPOVER(pop), path_at_bottom_ ? GTK_POS_TOP : GTK_POS_BOTTOM);
    gtk_popover_set_has_arrow(GTK_POPOVER(pop), FALSE);
    g_signal_connect(pop, "closed", G_CALLBACK(+[](GtkPopover *p, gpointer) {
        g_idle_add_once([](gpointer w) { gtk_widget_unparent(GTK_WIDGET(w)); g_object_unref(w); }, g_object_ref(p));
    }), nullptr);
    GtkWidget *list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(list), TRUE);
    int shown = 0;
    for (const auto &d : recent_) {
        if (d == here) continue;
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_box_append(GTK_BOX(row), gtk_image_new_from_icon_name("opusfm-folder-symbolic"));
        GtkWidget *l = gtk_label_new(avfs::to_display(d).c_str());
        gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_START);   // the end of a long path is what tells it
        gtk_widget_set_hexpand(l, TRUE);
        gtk_box_append(GTK_BOX(row), l);
        gtk_list_box_append(GTK_LIST_BOX(list), row);
        g_object_set_data_full(G_OBJECT(gtk_widget_get_parent(row)), "dir", g_strdup(d.c_str()), g_free);
        ++shown;
    }
    if (!shown) {
        GtkWidget *l = gtk_label_new("No other folders in this tab yet");
        gtk_widget_add_css_class(l, "dim-label");
        gtk_widget_set_margin_top(l, 6);
        gtk_widget_set_margin_bottom(l, 6);
        gtk_list_box_append(GTK_LIST_BOX(list), l);
    }
    g_object_set_data(G_OBJECT(list), "popover", pop);
    g_signal_connect(list, "row-activated", G_CALLBACK(+[](GtkListBox *l, GtkListBoxRow *row, gpointer self) {
        auto *p = static_cast<FilePanel *>(self);
        const char *d = static_cast<const char *>(g_object_get_data(G_OBJECT(row), "dir"));
        std::string dir = d ? d : "";
        gtk_popover_popdown(GTK_POPOVER(g_object_get_data(G_OBJECT(l), "popover")));
        if (dir.empty()) return;
        GFile *f = g_file_new_for_path(dir.c_str());
        p->set_directory(f);
        g_object_unref(f);
        p->grab_list_focus();
    }), this);
    GtkWidget *sw = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sw), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(sw), 10 * 34);   // 10 rows seen, the rest scrolls
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), list);
    gtk_widget_set_size_request(sw, std::max(gtk_widget_get_width(path_entry_) - 12, 300), -1);
    gtk_popover_set_child(GTK_POPOVER(pop), sw);
    gtk_popover_popup(GTK_POPOVER(pop));
}

void FilePanel::set_directory(GFile *dir) {
    pending_select_.clear();
    load(dir);
}

void FilePanel::follow_renamed(GFile *before, GFile *after) {
    std::vector<std::pair<FilePanel *, GFile *>> moves;
    for (FilePanel *p : all_panels_) {
        if (!p->cur_) continue;
        GFile *to = nullptr;
        if (g_file_equal(p->cur_, before)) to = G_FILE(g_object_ref(after));
        else if (char *rel = g_file_get_relative_path(before, p->cur_)) {   // deeper inside it
            to = g_file_resolve_relative_path(after, rel);
            g_free(rel);
        }
        if (to) moves.push_back({p, to});
    }
    for (auto &[p, to] : moves) {
        if (all_panels_.count(p)) p->set_directory(to);
        g_object_unref(to);
    }
}

void FilePanel::reveal(GFile *file) {
    GFile *parent = g_file_get_parent(file);
    if (!parent) return;
    char *name = g_file_get_basename(file);
    pending_select_ = name ? name : "";
    g_free(name);
    // A server (FTP, SFTP, SMB …) has no change monitor: the same folder is read again, or the new file is not seen.
    if (cur_ && g_file_equal(parent, cur_) && !g_file_is_native(parent)) gtk_directory_list_set_file(dir_list_, nullptr);
    load(parent);                                      // keeps pending_select_
    g_object_unref(parent);
}

void FilePanel::apply_columns() {
    for (int i = 0; i < kColumns; ++i)
        if (col_[i]) gtk_column_view_column_set_visible(col_[i], col_on(i));
    // the order: ".." and Name first, then as set (an existing column moved by insert_column)
    for (int k = 0; k < kColumns; ++k)
        if (GtkColumnViewColumn *c = col_[order_[k]]) gtk_column_view_insert_column(GTK_COLUMN_VIEW(list_), 2 + k, c);
}

void FilePanel::set_order(const int order[kColumns]) {
    bool seen[kColumns] = {};
    for (int k = 0; k < kColumns; ++k) {                       // only a real permutation is taken
        if (order[k] < 0 || order[k] >= kColumns || seen[order[k]]) return;
        seen[order[k]] = true;
    }
    for (int k = 0; k < kColumns; ++k) order_[k] = order[k];
    for (FilePanel *p : all_panels_) p->apply_columns();
}

void FilePanel::set_columns(int side, const bool on[kColumns]) {
    if (side < 0 || side > 1) return;
    bool ext_changed = show_col_[side][6] != on[6];
    for (int i = 0; i < kColumns; ++i) show_col_[side][i] = on[i];
    for (FilePanel *p : all_panels_)
        if (p->side_ == side && !p->own_cols_) {           // a tab with its own columns keeps them
            p->apply_columns();
            if (on[kGitColumn]) p->refresh_git();          // the Git column shown: its letters now
            if (ext_changed && name_noext_) p->reload();    // the names are shown again with / without ".ext"
        }
}

void FilePanel::columns_changed(bool ext_before, bool git_before) {
    apply_columns();
    if (col_on(kGitColumn) && !git_before) refresh_git();
    if (col_on(6) != ext_before && name_noext_) reload();
}

std::string FilePanel::own_columns() const {
    if (!own_cols_) return "";
    std::string s = "name";                                // never empty: "" means "as in Settings"
    for (int i = 0; i < kColumns; ++i)
        if (my_col_[i]) s += std::string(",") + column_key(i);
    return s;
}

void FilePanel::set_own_columns(const std::string &keys) {
    bool ext = col_on(6), git = col_on(kGitColumn);
    own_cols_ = !keys.empty();
    if (own_cols_) {
        std::string list = "," + keys + ",";
        for (int i = 0; i < kColumns; ++i) my_col_[i] = list.find("," + std::string(column_key(i)) + ",") != std::string::npos;
    }
    columns_changed(ext, git);
}

// A right click on the column titles: every column with a tick, for this tab only; "As in Settings" goes back.
void FilePanel::columns_menu(double x, double y) {
    GtkWidget *pop = gtk_popover_new();
    gtk_widget_set_parent(pop, list_);
    gtk_popover_set_has_arrow(GTK_POPOVER(pop), FALSE);
    GdkRectangle r = {static_cast<int>(x), static_cast<int>(y), 1, 1};
    gtk_popover_set_pointing_to(GTK_POPOVER(pop), &r);
    gtk_popover_set_position(GTK_POPOVER(pop), GTK_POS_BOTTOM);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    for (auto set : {gtk_widget_set_margin_top, gtk_widget_set_margin_bottom, gtk_widget_set_margin_start,
                     gtk_widget_set_margin_end})
        set(box, 6);
    GtkWidget *head = gtk_label_new(own_cols_ ? "Columns of this tab" : "Columns of this tab (now as in Settings)");
    gtk_widget_add_css_class(head, "dim-label");
    gtk_label_set_xalign(GTK_LABEL(head), 0.0f);
    gtk_box_append(GTK_BOX(box), head);
    for (int k = 0; k < kColumns; ++k) {
        int i = order_[k];                                 // in the order they stand in the list
        GtkWidget *c = gtk_check_button_new_with_label(column_title(i));
        gtk_check_button_set_active(GTK_CHECK_BUTTON(c), col_on(i));
        g_object_set_data(G_OBJECT(c), "col", GINT_TO_POINTER(i));
        g_signal_connect(c, "toggled", G_CALLBACK(+[](GtkCheckButton *b, gpointer self) {
            auto *p = static_cast<FilePanel *>(self);
            int i = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "col"));
            bool ext = p->col_on(6);
            bool git = p->col_on(kGitColumn);
            if (!p->own_cols_)                             // the first change: the tab takes Settings' columns
                for (int j = 0; j < kColumns; ++j) p->my_col_[j] = p->show_col_[p->side_][j];
            p->own_cols_ = true;
            p->my_col_[i] = gtk_check_button_get_active(b);
            p->columns_changed(ext, git);
        }), this);
        gtk_box_append(GTK_BOX(box), c);
    }
    gtk_box_append(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    GtkWidget *reset = gtk_button_new_with_label("As in Settings");
    gtk_widget_add_css_class(reset, "flat");
    gtk_widget_set_tooltip_text(reset, "This tab shows the columns of Settings → Listers → Columns again");
    g_object_set_data(G_OBJECT(reset), "pop", pop);
    g_signal_connect(reset, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer self) {
        static_cast<FilePanel *>(self)->set_own_columns("");
        gtk_popover_popdown(GTK_POPOVER(g_object_get_data(G_OBJECT(b), "pop")));
    }), this);
    gtk_box_append(GTK_BOX(box), reset);
    gtk_box_append(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    GtkWidget *save = gtk_button_new_with_label(auto_fit_ == 3 ? "Save these widths (saved: every folder opens so)"
                                                               : "Save these widths for every folder");
    gtk_widget_add_css_class(save, "flat");
    gtk_widget_set_tooltip_text(save, "Every folder, tab and window opens with these column widths "
                                      "(Settings → Listers → Columns: Saved widths); widths you drag later are saved too");
    g_object_set_data(G_OBJECT(save), "pop", pop);
    g_signal_connect(save, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer self) {
        auto *p = static_cast<FilePanel *>(self);
        auto_fit_ = 3;
        use_saved_widths(p->column_widths());
        if (on_saved_widths_) on_saved_widths_();
        gtk_popover_popdown(GTK_POPOVER(g_object_get_data(G_OBJECT(b), "pop")));
    }), this);
    gtk_box_append(GTK_BOX(box), save);
    gtk_popover_set_child(GTK_POPOVER(pop), box);
    g_signal_connect(pop, "closed", G_CALLBACK(+[](GtkPopover *pp, gpointer) {
        g_idle_add_once([](gpointer w) {
            if (gtk_widget_get_parent(GTK_WIDGET(w))) gtk_widget_unparent(GTK_WIDGET(w));
            g_object_unref(w);
        }, g_object_ref(pp));
    }), nullptr);
    gtk_popover_popup(GTK_POPOVER(pop));
}

// ---- the list / grid view and thumbnails ----

void FilePanel::apply_view() {
    bool want = grid_side_[side_];
    bool had_focus = list_has_focus();
    grid_mode_ = want;
    gtk_widget_set_visible(list_sw_, !want);
    gtk_widget_set_visible(grid_sw_, want);
    if (grid_btn_) gtk_widget_set_visible(grid_btn_, want);
    if (had_focus) grab_list_focus();
}

void FilePanel::set_grid(int side, bool on) {
    if (side < 0 || side > 1) return;
    grid_side_[side] = on;
    for (FilePanel *p : all_panels_)
        if (p->side_ == side) p->apply_view();
}

void FilePanel::make_grid_factory() {
    GtkListItemFactory *gf = gtk_signal_list_item_factory_new();
    g_signal_connect(gf, "setup", G_CALLBACK(grid_setup), nullptr);
    g_signal_connect(gf, "bind", G_CALLBACK(grid_bind), this);
    gtk_grid_view_set_factory(GTK_GRID_VIEW(grid_), gf);  // all tiles are made again with the new size
    g_object_unref(gf);
}

void FilePanel::set_grid_size(int size) { set_grid_px(kGridPx[std::clamp(size, 0, 2)]); }

void FilePanel::set_grid_px(int px) {
    px = std::clamp(px, 64, 320);
    if (grid_px_ == px) return;
    grid_px_ = px;
    int best = 0;                                          // the nearest preset (menus, the Apps tab)
    for (int i = 1; i < 3; ++i)
        if (std::abs(kGridPx[i] - px) < std::abs(kGridPx[best] - px)) best = i;
    grid_size_ = best;
    for (FilePanel *p : all_panels_) p->resize_tiles();     // at once, smoothly
    // a moment after the last change: the tiles made again (sharper thumbnails for the new size, new layout)
    static guint timer = 0;
    if (timer) g_source_remove(timer);
    timer = g_timeout_add_once(350, [](gpointer) {
        timer = 0;
        for (FilePanel *p : all_panels_) p->make_grid_factory();
    }, nullptr);
}

void FilePanel::resize_tiles() {
    if (!grid_ || !grid_mode_) return;
    const GridDims gd = grid_dims();
    std::vector<GtkWidget *> todo{grid_};
    while (!todo.empty()) {
        GtkWidget *w = todo.back();
        todo.pop_back();
        if (gtk_widget_has_css_class(w, "grid-item")) {
            GtkWidget *img = gtk_widget_get_first_child(w), *lbl = gtk_widget_get_last_child(w);
            int kind = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(img), "grid-kind"));
            gtk_image_set_pixel_size(GTK_IMAGE(img), kind == 1 ? gd.pic : kind == 2 ? std::max(24, gd.icon * 2 / 5) : gd.icon);
            gtk_widget_set_size_request(img, gd.pic + 4, gd.pic + 4);
            gtk_label_set_max_width_chars(GTK_LABEL(lbl), gd.chars);
            gtk_label_set_width_chars(GTK_LABEL(lbl), gd.chars);
            continue;
        }
        for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c)) todo.push_back(c);
    }
}

void FilePanel::set_row_thumbs(bool on) {
    if (row_thumbs_ == on) return;
    row_thumbs_ = on;
    for (FilePanel *p : all_panels_) p->reload();      // the rows are bound again
}

// ---- Git status (the Git column) ----

void FilePanel::schedule_git() {
    if (!col_on(kGitColumn) || chat_) return;
    if (git_timer_) g_source_remove(git_timer_);
    git_timer_ = g_timeout_add(1000, [](gpointer self) -> gboolean {
        auto *p = static_cast<FilePanel *>(self);
        p->git_timer_ = 0;
        p->refresh_git();
        return G_SOURCE_REMOVE;
    }, this);
}

namespace {
struct GitRun {
    FilePanel *panel;
    std::string dir;
    GCancellable *cancel;
};
}

void FilePanel::refresh_git() {
    if (!col_on(kGitColumn) || chat_ || !cur_) return;
    char *dir = g_file_get_path(cur_);
    if (!dir) return;
    if (git_cancel_) { g_cancellable_cancel(git_cancel_); g_object_unref(git_cancel_); }
    git_cancel_ = g_cancellable_new();
    // The prefix of this folder in the repository, then the status of what is under it (paths from the top of the repo).
    const char *script =
        "cd \"$1\" 2>/dev/null || exit 3; p=$(git rev-parse --show-prefix 2>/dev/null) || exit 3; "
        "printf '%s\\0' \"$p\"; exec git status --porcelain=v1 -z --branch --ignored=matching -- . 2>/dev/null";
    const char *argv[] = {"sh", "-c", script, "sh", dir, nullptr};
    GSubprocess *sp = g_subprocess_newv(argv, static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                        G_SUBPROCESS_FLAGS_STDERR_SILENCE), nullptr);
    if (!sp) { g_free(dir); return; }
    auto *run = new GitRun{this, dir, G_CANCELLABLE(g_object_ref(git_cancel_))};
    g_free(dir);
    g_subprocess_communicate_async(sp, nullptr, run->cancel, on_git_done, run);
    g_object_unref(sp);                                  // the async call keeps it
}

void FilePanel::on_git_done(GObject *src, GAsyncResult *res, gpointer data) {
    auto *run = static_cast<GitRun *>(data);
    GBytes *out = nullptr;
    bool ok = g_subprocess_communicate_finish(G_SUBPROCESS(src), res, &out, nullptr, nullptr);
    bool live = ok && !g_cancellable_is_cancelled(run->cancel) && !closing_ && all_panels_.count(run->panel);
    std::map<std::string, std::string> st;               // top-level name in this folder -> letter
    std::string branch;                                  // "## main...origin/main [ahead 2, behind 1]" -> "main ↑2 ↓1"
    if (live && g_subprocess_get_if_exited(G_SUBPROCESS(src)) && g_subprocess_get_exit_status(G_SUBPROCESS(src)) == 0 && out) {
        gsize len = 0;
        const char *d = static_cast<const char *>(g_bytes_get_data(out, &len));
        std::vector<std::string> parts;
        for (gsize i = 0, start = 0; i < len; ++i)
            if (d[i] == '\0') { parts.emplace_back(d + start, i - start); start = i + 1; }
        auto rank = [](char c) { return c == 'U' ? 6 : c == 'M' ? 5 : c == 'D' ? 5 : c == 'R' ? 4 : c == 'A' ? 4 : c == '?' ? 2 : c == '!' ? 1 : 0; };
        std::string prefix = parts.empty() ? "" : parts[0];
        for (size_t i = 1; i < parts.size(); ++i) {
            const std::string &e = parts[i];
            if (e.rfind("## ", 0) == 0) {                // the branch (--branch)
                std::string h = e.substr(3);
                size_t sp = h.find(' ');
                std::string tail = sp == std::string::npos ? "" : h.substr(sp);
                std::string name = h.substr(0, std::min(h.find("..."), sp));
                if (name.rfind("No commits yet on ", 0) == 0) name = name.substr(18);
                if (name.rfind("HEAD (no branch)", 0) == 0 || h.rfind("HEAD (no branch)", 0) == 0) name = "detached HEAD";
                branch = "\u2387 " + name;
                int ahead = 0;
                int behind = 0;
                if (size_t a = tail.find("ahead "); a != std::string::npos) ahead = std::atoi(tail.c_str() + a + 6);
                if (size_t b = tail.find("behind "); b != std::string::npos) behind = std::atoi(tail.c_str() + b + 7);
                if (ahead) branch += " \u2191" + std::to_string(ahead);
                if (behind) branch += " \u2193" + std::to_string(behind);
                continue;
            }
            if (e.size() < 4) continue;
            char x = e[0], y = e[1];
            std::string path = e.substr(3);
            if (x == 'R' || x == 'C') ++i;               // a rename: the old name follows; it is not shown
            if (path.rfind(prefix, 0) == 0) path = path.substr(prefix.size());
            while (!path.empty() && path.back() == '/') path.pop_back();
            if (path.empty()) continue;
            std::string name = path.substr(0, path.find('/'));
            char c = (x == '?' && y == '?') ? '?' : (x == '!' && y == '!') ? '!' : y != ' ' ? y : x;
            if (c == 'T') c = 'M';
            if (c == 'C') c = 'A';
            if (name != path && c == '!') continue;      // something ignored deep inside: the folder is not "ignored"
            std::string &have = st[name];
            if (have.empty() || rank(c) > rank(have[0])) have = std::string(1, c);
        }
    }
    if (out) g_bytes_unref(out);
    if (live) {
        FilePanel *p = run->panel;
        char *now = p->cur_ ? g_file_get_path(p->cur_) : nullptr;
        if (now && run->dir == now && p->git_branch_ != branch) {   // the branch into the status line
            p->git_branch_ = branch;
            p->update_status();
        }
        if (now && run->dir == now) {                    // still the same folder: the letters into the rows and cells
            guint n = p->n_items();
            std::set<GFileInfo *> rows;                  // the rows of this list (the model keeps them alive)
            for (guint i = 0; i < n; ++i)
                if (GFileInfo *info = p->info_at(i)) {
                    auto it = st.find(g_file_info_get_name(info));
                    g_file_info_set_attribute_string(info, "opusfm::git", it == st.end() ? "" : it->second.c_str());
                    rows.insert(info);
                    g_object_unref(info);
                }
            for (GObject *o : g_git_labels)              // only cells that show a row of this list
                if (auto *info = static_cast<GFileInfo *>(g_object_get_data(o, "info")))
                    if (rows.count(info)) show_git(GTK_LABEL(o), info);
        }
        g_free(now);
    }
    g_object_unref(run->cancel);
    delete run;
}

void FilePanel::set_name_noext(bool on) {
    if (name_noext_ == on) return;
    name_noext_ = on;
    for (FilePanel *p : all_panels_)
        if (p->col_on(6)) p->reload();
}

const char *FilePanel::column_key(int i) {
    static const char *const k[kColumns] = {"size", "mtime", "mode", "owner", "group", "comment", "ext", "type", "git"};
    return i >= 0 && i < kColumns ? k[i] : "";
}

const char *FilePanel::column_title(int i) {
    static const char *const t[kColumns] = {"Size", "Modified", "Mode", "Owner", "Group", "Comment", "Extension", "Type (file type rule)",
                                            "Git status"};
    return i >= 0 && i < kColumns ? t[i] : "";
}

void FilePanel::reload() {
    if (!cur_ || chat_) return;                          // a chat tab is not re-read (rules, columns … change)
    GFile *keep = G_FILE(g_object_ref(cur_));
    std::string at;                                    // the row under the cursor stays under it
    if (GFileInfo *info = info_at(cursor_)) {
        if (!is_dotdot(info)) { const char *n = g_file_info_get_name(info); at = n ? n : ""; }
        g_object_unref(info);
    }
    gtk_directory_list_set_file(dir_list_, nullptr);  // forces a fresh read
    set_directory(keep);
    pending_select_ = at;
    g_object_unref(keep);
}

void FilePanel::update_dotdot() {
    GFile *parent = cur_ ? g_file_get_parent(cur_) : nullptr;
    bool want = parent != nullptr;
    g_clear_object(&parent);
    if (want == has_dotdot_) return;
    has_dotdot_ = want;  // set first: the signals below read it
    if (want) g_list_store_append(dotdot_store_, dotdot_info_);
    else      g_list_store_remove_all(dotdot_store_);
}

void FilePanel::load(GFile *dir) {
    kb_marking_ = false;                                         // another folder: a new start
    typed_.clear();                                              // a name typed in the old folder is not looked for here
    if (chat_) close_chat();                             // going to a folder: the chat of this tab closes
    // The row widgets are replaced while loading, which can push keyboard focus
    // elsewhere (e.g. the path entry). Remember it and restore it afterwards.
    if (list_has_focus()) refocus_after_load_ = true;
    if (cur_ != dir) {
        stop_measure();
        if (cur_ && !going_back_ && !g_file_equal(cur_, dir)) {
            char *old = g_file_get_path(cur_);
            if (old) {
                back_stack_.push_back(old);
                if (back_stack_.size() > 200) back_stack_.erase(back_stack_.begin());
            }
            g_free(old);
            if (!going_forward_) fwd_stack_.clear();         // a new way: no "forward" any more
        }
        g_clear_object(&cur_);
        cur_ = G_FILE(g_object_ref(dir));
    }
    char *p = g_file_get_path(cur_);
    std::string path = p ? p : "";
    g_free(p);
    if (keep_cols_next_) {                               // restored widths: kept in the first folder that loads
        keep_cols_dir_ = path;
        keep_cols_next_ = false;
    } else if (path != keep_cols_dir_) {
        keep_cols_dir_.clear();                          // another folder: Settings → Columns again
    }
    if (!path.empty()) {                                 // ▾ in the address line: the recent folders of this tab
        recent_.erase(std::remove(recent_.begin(), recent_.end(), path), recent_.end());
        recent_.insert(recent_.begin(), path);
        if (recent_.size() > 200) recent_.resize(200);
    }
    in_archive_ = avfs::is_virtual_path(path);
    gtk_editable_set_text(GTK_EDITABLE(path_entry_), avfs::to_display(path).c_str());
    if (in_archive_) gtk_widget_add_css_class(path_entry_, "archive");
    else             gtk_widget_remove_css_class(path_entry_, "archive");

    update_dotdot();
    watch_dir();
    // The same folder again (GTK then does not read it again and sends no "loaded"): the status line is updated
    // at once instead of staying at "Loading…" until the next click.
    GFile *had = gtk_directory_list_get_file(dir_list_);
    if (had && g_file_equal(had, cur_)) {
        update_status();
    } else {
        gtk_label_set_text(GTK_LABEL(status_), "Loading…");
        gtk_directory_list_set_file(dir_list_, cur_);
        if (!gtk_directory_list_is_loading(dir_list_)) update_status();   // already read (nothing to wait for)
    }
    update_nav();
    if (on_dir_changed_) on_dir_changed_(this);
}

void FilePanel::go_up() {
    if (!cur_) return;

    if (in_archive_) {                       // AVFS: leaving an archive needs special care
        char *cp = g_file_get_path(cur_);
        std::string leave;
        std::string up = avfs::parent_of(cp ? cp : "", &leave);
        g_free(cp);
        GFile *target = g_file_new_for_path(avfs::from_display(up).c_str());
        pending_select_ = leave;
        load(target);
        g_object_unref(target);
        return;
    }

    GFile *parent = g_file_get_parent(cur_);
    if (!parent) return;
    char *name = g_file_get_basename(cur_);
    pending_select_ = name ? name : "";
    g_free(name);
    load(parent);
    g_object_unref(parent);
}

void FilePanel::toggle_hidden() { set_show_hidden(!show_hidden_); }

void FilePanel::set_show_hidden(bool on) {
    if (on == show_hidden_) return;
    show_hidden_ = on;
    gtk_filter_changed(filter_, GTK_FILTER_CHANGE_DIFFERENT);
}

std::string FilePanel::display_path() const {
    if (chat_) return "tox://" + chat_pk_;
    char *p = cur_ ? g_file_get_path(cur_) : nullptr;
    std::string s = avfs::to_display(p ? p : g_get_home_dir());
    g_free(p);
    return s;
}

// The widths set by the program, not dragged by the user, while one of these lives.
namespace {
struct ColsByUs {
    int &n;
    explicit ColsByUs(int &c) : n(c) { ++n; }
    ~ColsByUs() { --n; }
};
}

void FilePanel::on_col_width(GObject *, GParamSpec *, gpointer self) {
    auto *p = static_cast<FilePanel *>(self);
    if (p->cols_by_us_ == 0) {
        p->keep_columns_here();                          // dragged: these widths stay in this folder
        if (on_user_widths_) on_user_widths_(p);         // … and in the tabs opened later
        if (auto_fit_ == 3) {                            // saved widths: the drag is saved (once it settles)
            static guint timer = 0;
            static FilePanel *from = nullptr;
            from = p;
            if (timer) g_source_remove(timer);
            timer = g_timeout_add_once(400, [](gpointer) {
                timer = 0;
                if (!all_panels_.count(from) || auto_fit_ != 3) return;
                use_saved_widths(from->column_widths());
                if (on_saved_widths_) on_saved_widths_();
            }, nullptr);
        }
    }
}

void FilePanel::use_saved_widths(const std::vector<int> &w) {
    saved_widths_ = w;
    for (FilePanel *q : all_panels_)
        if (!q->grid_mode_ && !q->chat_ && q->column_widths() != w) q->set_column_widths(w);
}

void FilePanel::keep_columns_here() {
    char *path = cur_ ? g_file_get_path(cur_) : nullptr;
    if (path) {
        keep_cols_dir_ = path;
        keep_cols_next_ = false;
    } else {
        keep_cols_next_ = true;                          // a tab not loaded yet (restored in the background)
    }
    g_free(path);
}

bool FilePanel::keep_cols() const {
    if (keep_cols_dir_.empty() || !cur_) return false;
    char *path = g_file_get_path(cur_);
    bool same = path && keep_cols_dir_ == path;
    g_free(path);
    return same;
}

std::vector<int> FilePanel::column_widths() const {
    std::vector<int> w;
    for (int i = 0; i <= kColumns; ++i)                  // by the column, not by its place on screen
        w.push_back(canon(i) ? std::max(0, gtk_column_view_column_get_fixed_width(canon(i))) : 0);
    return w;
}

void FilePanel::set_column_widths(const std::vector<int> &w) {
    ColsByUs guard(cols_by_us_);
    for (size_t i = 0; i < w.size() && i <= static_cast<size_t>(kColumns); ++i)
        // never narrower than the measured minimum: old or odd saved values must not clip a column -
        // except the user's saved widths (Settings → Columns: My saved widths): those are set exactly as dragged
        if (!canon(static_cast<int>(i))) continue;
        else if (auto_fit_ == 3)                       // 0 = GTK's own width by the contents (its double click)
            gtk_column_view_column_set_fixed_width(canon(static_cast<int>(i)), w[i] > 0 ? std::max(w[i], 16) : -1);
        else                                           // 0 = GTK's own width by the contents
            gtk_column_view_column_set_fixed_width(canon(static_cast<int>(i)), w[i] > 0 ? std::max(w[i], i < 4 ? col_min_[i] : 0) : -1);
}

void FilePanel::stop_measure() {
    for (auto &j : measures_) {
        j.m->stop = true;
        for (GFileInfo *i : j.infos) g_object_unref(i);
    }
    measures_.clear();
    if (measure_timer_) { g_source_remove(measure_timer_); measure_timer_ = 0; }
}

// Dirsize: the folders (the selected ones when there are two or more selected, else all of them) get their size in the
// Size column, in place of <DIR>; the numbers grow while a big folder is walked. `only` (Space on one folder) is
// measured beside the ones still running (earlier Space presses go on); all / the selected ones start anew.
void FilePanel::measure_dirs(const std::string &only) {
    if (!only.empty()) {                                        // one folder (Space): beside the running ones
        measure_names({only});
        return;
    }
    stop_measure();
    std::set<std::string> want;
    std::vector<GFile *> sel = selected_files();
    if (sel.size() >= 2)
        for (GFile *f : sel) {
            char *b = g_file_get_basename(f);
            if (b) want.insert(b);
            g_free(b);
        }
    for (GFile *f : sel) g_object_unref(f);
    if (want.empty()) want.insert("");                          // "" = all the folders
    measure_names(want);
}

// `names` ("" alone = all the folders) are measured in one job, beside the jobs still running; a folder being
// measured already is not started again.
void FilePanel::measure_names(const std::set<std::string> &names_in) {
    char *p = cur_ ? g_file_get_path(cur_) : nullptr;
    if (!p) return;
    std::string dir = p;
    g_free(p);
    std::set<std::string> want;
    bool all = names_in.size() == 1 && names_in.begin()->empty();
    for (const auto &nm : names_in) {
        if (nm.empty()) continue;
        bool running = false;
        for (const auto &j : measures_)
            for (size_t k = 0; k < j.infos.size(); ++k)
                if (j.dir == dir && j.m->names[k] == nm && !j.m->done[k].load()) running = true;
        if (!running) want.insert(nm);
    }
    if (!all && want.empty()) return;

    MeasureJob job;
    job.dir = dir;
    std::vector<std::string> names;
    GListModel *m = G_LIST_MODEL(selection_);
    guint n = g_list_model_get_n_items(m);
    for (guint i = 0; i < n; ++i) {
        auto *info = G_FILE_INFO(g_list_model_get_item(m, i));     // a reference: kept in the job
        const char *name = g_file_info_get_name(info);
        if (!is_dotdot(info) && is_dir(info) && name && (want.empty() || want.count(name))) {
            names.push_back(name);
            job.infos.push_back(info);
            set_dir_size_text(info, "...");
        } else {
            g_object_unref(info);
        }
    }
    if (names.empty()) return;
    job.m = dirsize::start(dir, names);
    measures_.push_back(std::move(job));
    if (!measure_timer_)
        measure_timer_ = g_timeout_add(250, +[](gpointer s) -> gboolean {
            return static_cast<FilePanel *>(s)->measure_tick() ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
        }, this);
}

bool FilePanel::measure_tick() {
    for (auto &j : measures_) {
        dirsize::Measure &m = *j.m;
        for (size_t i = 0; i < j.infos.size(); ++i) {
            char *s = fmt_size(m.bytes[i].load());
            std::string text = s;
            g_free(s);
            if (!m.done[i].load()) text += " ...";              // still counting
            else if (const char *nm = g_file_info_get_name(j.infos[i]))
                g_size_cache[j.dir + "/" + nm] = {static_cast<guint64>(m.bytes[i].load()), info_mtime(j.infos[i])};
            set_dir_size_text(j.infos[i], text);
        }
    }
    // the finished ones go (the rows keep their sizes)
    for (auto it = measures_.begin(); it != measures_.end();) {
        if (it->m->unfinished.load() > 0) { ++it; continue; }
        for (GFileInfo *i : it->infos) g_object_unref(i);
        it = measures_.erase(it);
    }
    if (!measures_.empty()) return true;
    measure_timer_ = 0;
    return false;
}

// "Fit": each column gets the width of its longest text in the folder (+ padding); Modified and Mode have a fixed format.
// "Fit": every column exactly as wide as its contents, no air (GTK's own width by the contents, like its double click
// on a column's edge); Name takes what is left.
std::vector<int> FilePanel::fit_columns() {
    ColsByUs guard(cols_by_us_);
    for (int i = 0; i < 10; ++i)
        if (canon(i)) gtk_column_view_column_set_fixed_width(canon(i), -1);
    return column_widths();                          // all 0 = by the contents
}

void FilePanel::fit_widths(int *out, bool limit_name, int kPad) {
    const int kMin = kPad - 40;                      // col_min_ holds 40 px of padding
    PangoLayout *l = gtk_widget_create_pango_layout(list_, "");
    PangoFontDescription *mono = pango_font_description_copy(pango_context_get_font_description(pango_layout_get_context(l)));
    pango_font_description_set_family(mono, "monospace");
    PangoFontDescription *plain = pango_font_description_copy(pango_context_get_font_description(pango_layout_get_context(l)));
    auto measure = [&](const char *s, bool monospace) {
        pango_layout_set_font_description(l, monospace ? mono : plain);
        pango_layout_set_text(l, s, -1);
        int w = 0, h = 0;
        pango_layout_get_pixel_size(l, &w, &h);
        return w;
    };
    int name_w = 0, size_w = measure("<DIR>", true), owner_w = 0, group_w = 0, comment_w = 0, ext_w = 0, type_w = 0;
    GListModel *m = G_LIST_MODEL(selection_);
    guint n = g_list_model_get_n_items(m);
    for (guint i = 0; i < n; ++i) {
        auto *info = G_FILE_INFO(g_list_model_get_item(m, i));
        if (!is_dotdot(info)) {
            name_w = std::max(name_w, measure(g_file_info_get_display_name(info), false));
            if (!is_dir(info)) {
                char *s = fmt_size(g_file_info_get_size(info));
                size_w = std::max(size_w, measure(s, true));
                g_free(s);
            }
            if (const char *o = g_file_info_get_attribute_string(info, "owner::user")) owner_w = std::max(owner_w, measure(o, true));
            if (const char *g = g_file_info_get_attribute_string(info, "owner::group")) group_w = std::max(group_w, measure(g, true));
            if (const char *c = g_file_info_get_attribute_string(info, "xattr::xdg.comment")) comment_w = std::max(comment_w, measure(c, false));
            ext_w = std::max(ext_w, measure(ext_of(info).c_str(), true));
            type_w = std::max(type_w, measure(rule_name(rule_of(info)).c_str(), false));
        }
        g_object_unref(info);
    }
    pango_font_description_free(mono);
    pango_font_description_free(plain);
    g_object_unref(l);

    int icon = (show_dir_icons_ || show_file_icons_) ? 26 : 0;
    int w[10] = {name_w + icon + kPad, std::max(col_min_[1] + kMin, size_w + kPad), col_min_[2] + kMin, col_min_[3] + kMin,
                std::max(text_width("wwww") + kPad, owner_w + kPad), std::max(text_width("wwww") + kPad, group_w + kPad),
                std::min(std::max(text_width("wwwwww") + kPad, comment_w + kPad), 600),
                std::max(text_width("www") + kPad, ext_w + kPad), std::max(text_width("wwww") + kPad, type_w + kPad),
                text_width("www") + kPad};
    // All the shown columns stay in the lister: a long name gets only what the others leave (it ends in "…"),
    // never pushing Type, Git … out of sight. (Not yet laid out: no width known, nothing to limit.)
    if (int avail = gtk_widget_get_width(list_sw_); limit_name && avail > 0) {
        int others = 0;
        for (int i = 1; i < 10; ++i)
            if (canon(i) && gtk_column_view_column_get_visible(canon(i))) others += w[i];
        if (up_col_ && gtk_column_view_column_get_visible(up_col_)) others += std::max(0, gtk_column_view_column_get_fixed_width(up_col_));
        int room = avail - others - 24;                  // the scrollbar and the edges
        w[0] = std::min(w[0], std::max(room, text_width("wwwwwwwwwwww") + kPad));
    }
    for (int i = 0; i < 10; ++i) out[i] = w[i];
}

// "Reset": the columns spread over the whole width of the lister: first each exactly as wide as its contents (as Fit),
// then - once GTK has laid them out - the room left over shared among them by their widths.
std::vector<int> FilePanel::reset_columns() {
    std::vector<int> w = fit_columns();
    g_timeout_add_once(80, [](gpointer d) {
        auto *p = static_cast<FilePanel *>(d);
        if (all_panels_.count(p)) p->spread_columns();
    }, this);
    return w;
}

void FilePanel::spread_columns() {
    // the header holds a title per column (GTK 4.22: hidden ones too), in the columns' order: their widths now
    std::vector<GtkWidget *> titles;
    if (GtkWidget *header = gtk_widget_get_first_child(list_))
        for (GtkWidget *t = gtk_widget_get_first_child(header); t; t = gtk_widget_get_next_sibling(t)) titles.push_back(t);
    GListModel *cols = gtk_column_view_get_columns(GTK_COLUMN_VIEW(list_));
    guint n = g_list_model_get_n_items(cols);
    if (titles.size() != n) return;
    int w[10] = {}, sum = 0;
    for (guint k = 0; k < n; ++k) {
        auto *col = GTK_COLUMN_VIEW_COLUMN(g_list_model_get_item(cols, k));
        if (gtk_column_view_column_get_visible(col))
            for (int i = 0; i < 10; ++i)
                if (canon(i) == col) { w[i] = gtk_widget_get_width(titles[k]); sum += w[i]; }
        g_object_unref(col);
    }
    if (canon(0)) { sum -= w[0]; w[0] = 0; }          // Name (it expands) as wide as its longest name
    int name_w[10];
    fit_widths(name_w, true, 18);                    // a long name is cut so that the others stay in sight
    w[0] = name_w[0];
    sum += w[0];
    int avail = gtk_widget_get_width(list_sw_) - 24;
    if (up_col_ && gtk_column_view_column_get_visible(up_col_)) avail -= std::max(0, gtk_column_view_column_get_fixed_width(up_col_));
    if (sum <= 0 || avail <= sum) return;            // no room left over: they stay as Fit made them
    int extra = avail - sum;
    {
        ColsByUs guard(cols_by_us_);
        for (int i = 0; i < 10; ++i)
            if (canon(i) && w[i] > 0)
                gtk_column_view_column_set_fixed_width(canon(i), w[i] + static_cast<int>(static_cast<long>(extra) * w[i] / sum));
    }
    if (auto_fit_ == 3) {                            // "My saved widths": what Reset made is saved
        use_saved_widths(column_widths());
        if (on_saved_widths_) on_saved_widths_();
    }
}

gboolean FilePanel::filter_visible(gpointer item, gpointer self) {
    auto *p = static_cast<FilePanel *>(self);
    if (!p->refilter_hide_.empty() && p->refilter_hide_.count(item)) return FALSE;
    return p->show_hidden_ || !g_file_info_get_is_hidden(G_FILE_INFO(item));
}

void FilePanel::on_activate_row(GtkColumnView *, guint position, gpointer self) {
    static_cast<FilePanel *>(self)->activate_row(position, true);
}

void FilePanel::apply_file_rules(const std::vector<ftypes::Rule> &rules) {
    static GtkCssProvider *provider = nullptr;
    if (!provider) {
        provider = gtk_css_provider_new();
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(provider),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    }
    g_file_rules() = rules;
    ftypes::bump_generation();

    // Selected rows keep the theme's selection colours, so the rules only apply to the others.
    std::string css;
    for (size_t i = 0; i < rules.size(); ++i) {
        std::string n = std::to_string(i);
        if (!rules[i].fg.empty()) css += "row:not(:selected) .ft-" + n + ", gridview > child:not(:selected) .ft-" + n +
                                         " { color: " + rules[i].fg + "; }\n";
        if (!rules[i].bg.empty()) css += "row:not(:selected) cell.ftc-" + n + " { background: " + rules[i].bg + "; }\n";
    }
    gtk_css_provider_load_from_string(provider, css.c_str());
}

// Opens a file with the program the desktop prefers for it. Several routes, because which of them
// works depends on the session (portal, mimeapps, launch context): the first success wins, an
// empty result means "opened", otherwise the reasons of all failures.
static std::string launch_file(GFile *file) {
    std::string problems;
    char *uri = g_file_get_uri(file);
    GdkAppLaunchContext *ctx = gdk_display_get_app_launch_context(gdk_display_get_default());

    GError *err = nullptr;
    if (g_app_info_launch_default_for_uri(uri, G_APP_LAUNCH_CONTEXT(ctx), &err)) {
        g_free(uri); g_object_unref(ctx);
        return "";
    }
    if (err) { problems = err->message; g_clear_error(&err); }

    // the program registered for the content type
    GFileInfo *fi = g_file_query_info(file, G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE, G_FILE_QUERY_INFO_NONE, nullptr, nullptr);
    const char *type = fi ? g_file_info_get_content_type(fi) : nullptr;
    GAppInfo *app = type ? g_app_info_get_default_for_type(type, FALSE) : nullptr;
    if (app) {
        GList *files = g_list_append(nullptr, file);
        bool ok = g_app_info_launch(app, files, G_APP_LAUNCH_CONTEXT(ctx), &err);
        g_list_free(files);
        g_object_unref(app);
        if (fi) g_object_unref(fi);
        if (ok) { g_free(uri); g_object_unref(ctx); return ""; }
        if (err) { problems += "; "; problems += err->message; g_clear_error(&err); }
    } else {
        if (fi) g_object_unref(fi);
        problems += problems.empty() ? "no program is set for this file type" : "; no program is set for this file type";
    }
    g_object_unref(ctx);

    // last resort
    char *argv[] = {const_cast<char *>("xdg-open"), uri, nullptr};
    if (g_spawn_async(nullptr, argv, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, &err)) {
        g_free(uri);
        return "";
    }
    if (err) { problems += "; xdg-open: "; problems += err->message; g_clear_error(&err); }
    g_free(uri);
    return problems;
}

void FilePanel::activate_row(guint position, bool launch_files) {
    GFileInfo *info = info_at(position);
    dlog("activate_row pos=%u launch=%d info=%s", position, launch_files, info ? g_file_info_get_name(info) : "(null)");
    if (!info) return;
    cursor_ = position;

    if (is_dotdot(info)) {
        g_object_unref(info);
        go_up();
        return;
    }

    GFile *child = g_file_get_child(cur_, g_file_info_get_name(info));
    if (is_dir(info)) {
        // A link to a directory opens the real directory (its own path), not the path through the link.
        GFile *go = nullptr;
        if (g_file_info_get_is_symlink(info)) {
            if (char *lp = g_file_get_path(child)) {
                if (char *real = realpath(lp, nullptr)) {
                    go = g_file_new_for_path(real);
                    free(real);
                }
                g_free(lp);
            }
        }
        set_directory(go ? go : child);
        if (go) g_object_unref(go);
    } else {
        // A file type rule with its own command wins over everything below.
        char *own = g_file_get_path(child);
        bool handled = launch_files && own && open_handler_ && open_handler_(*this, own);
        dlog("file %s: rule handled=%d", own ? own : "?", handled);
        g_free(own);

        // Archives open as directories through AVFS. If AVFS cannot be mounted, say why
        // (shown in the status line) before falling back to the desktop's default program.
        std::string avfs_error;
        bool is_archive = !handled && avfs::is_archive_name(g_file_info_get_name(info));
        if (handled) {
            // done
        } else if (is_archive && avfs::ensure_mounted(&avfs_error)) {
            char *cp = g_file_get_path(child);
            GFile *inside = g_file_new_for_path(avfs::open_path(cp ? cp : "").c_str());
            g_free(cp);
            set_directory(inside);
            g_object_unref(inside);
        } else if (launch_files) {
            std::string why = launch_file(child);
            dlog("launch_file -> \"%s\"", why.c_str());
            if (!why.empty()) {
                gtk_label_set_text(GTK_LABEL(status_), ("Cannot open: " + why).c_str());
                std::fprintf(stderr, "opusfm: cannot open %s: %s\n", g_file_info_get_name(info), why.c_str());
            } else if (!avfs_error.empty()) {
                gtk_label_set_text(GTK_LABEL(status_), avfs_error.c_str());
            }
        }
    }
    g_object_unref(child);
    g_object_unref(info);
}

GFile *FilePanel::cursor_file() const {
    GFile *out = nullptr;
    if (chat_) return out;
    if (auto *info = info_at(cursor_)) {
        if (!is_dotdot(info)) out = g_file_get_child(cur_, g_file_info_get_name(info));
        g_object_unref(info);
    }
    return out;
}

void FilePanel::on_path_entered(GtkEntry *entry, gpointer self) {
    auto *p = static_cast<FilePanel *>(self);
    std::string text = gtk_editable_get_text(GTK_EDITABLE(entry));
    if (!text.empty() && text[0] == '~') text = std::string(g_get_home_dir()) + text.substr(1);

    if (text.find("://") != std::string::npos && uri_handler_ && uri_handler_(*p, text)) return;

    if (text.find('#') != std::string::npos) {
        std::string why;
        if (!avfs::ensure_mounted(&why)) {
            gtk_label_set_text(GTK_LABEL(p->status_), why.c_str());
            return;
        }
        text = avfs::from_display(text);
    }

    GFile *f = g_file_new_for_path(text.c_str());
    if (g_file_query_file_type(f, G_FILE_QUERY_INFO_NONE, nullptr) == G_FILE_TYPE_DIRECTORY) {
        p->pending_select_.clear();
        p->set_directory(f);
        p->grab_list_focus();
    } else {
        gtk_label_set_text(GTK_LABEL(p->status_), "Not a directory");
    }
    g_object_unref(f);
}

// --- loading / selection / status -----------------------------------------

void FilePanel::on_loading_changed(GObject *, GParamSpec *, gpointer self) {
    auto *p = static_cast<FilePanel *>(self);
    if (gtk_directory_list_is_loading(p->dir_list_)) {
        gtk_label_set_text(GTK_LABEL(p->status_), "Loading…");
        return;
    }
    p->after_loaded();
}

// An audio CD: the tracks get the names of their songs (found on the Internet, a moment later).
void FilePanel::name_cd_tracks() {
    char *cp = cur_ ? g_file_get_path(cur_) : nullptr;
    std::string dir = cp ? cp : "";
    g_free(cp);
    if (!audiocd::is_cd(dir)) return;
    audiocd::lookup(dir, [this, alive = std::weak_ptr<int>(alive_), dir] {
        if (alive.expired()) return;                     // the panel was closed meanwhile
        GtkDirectoryList *dl = dir_list_;
        char *now = closing_ || !cur_ ? nullptr : g_file_get_path(cur_);
        bool same = now && dir == now && !gtk_directory_list_is_loading(dl);
        g_free(now);
        guint n = same ? g_list_model_get_n_items(G_LIST_MODEL(dl)) : 0;
        bool changed = false;
        for (guint i = 0; i < n; ++i) {
            auto *info = G_FILE_INFO(g_list_model_get_item(G_LIST_MODEL(dl), i));
            std::string t = audiocd::track_name(dir + "/" + g_file_info_get_name(info));
            if (!t.empty() && t + ".wav" != g_file_info_get_display_name(info)) {
                g_file_info_set_display_name(info, (t + ".wav").c_str());
                refilter_hide_.insert(info);             // the row is made again (like a changed file)
                changed = true;
            }
            g_object_unref(info);
        }
        if (changed) {                                   // the rows are sorted and drawn again
            std::string at;                              // the cursor stays on its track
            if (GFileInfo *info = info_at(cursor_)) {
                if (const char *nm = g_file_info_get_name(info)) at = nm;
                g_object_unref(info);
            }
            gtk_filter_changed(filter_, GTK_FILTER_CHANGE_MORE_STRICT);
            refilter_hide_.clear();
            gtk_filter_changed(filter_, GTK_FILTER_CHANGE_LESS_STRICT);
            if (int pos = at.empty() ? -1 : find_position(at.c_str()); pos >= 0) cursor_ = static_cast<guint>(pos);
            if (!grid_mode_ && !chat_ && auto_fit_ == 1 && !keep_cols()) fit_columns();
            update_status();
        }
    });
}

void FilePanel::after_loaded() {
    free_stamp_ = 0;                  // ask for the free space again
    if (!col_on(kGitColumn)) git_branch_.clear();   // the branch comes with the Git column's status
    refresh_git();
    if (GError *err = const_cast<GError *>(gtk_directory_list_get_error(dir_list_))) {
        gtk_label_set_text(GTK_LABEL(status_), err->message);
        return;
    }
    if (refocus_after_load_) {
        refocus_after_load_ = false;
        gtk_widget_grab_focus(grid_mode_ ? grid_ : list_);   // the grid keeps the keyboard after "..", Enter …
    }

    cursor_moved_ = false;                               // a new folder: nothing chosen yet (selected_files)
    guint n = g_list_model_get_n_items(G_LIST_MODEL(selection_));
    if (n > 0) {
        // Default: first real entry (skip the ".." row), unless we know better.
        guint first = (has_dotdot_ && n > 1) ? 1 : 0;
        int pos = pending_select_.empty() ? -1 : find_position(pending_select_.c_str());
        if (pos >= 0) select_position(static_cast<guint>(pos));   // coming back: the folder we left stays marked
        else {                                                    // entering a folder: only the cursor, nothing selected
            cursor_ = first;
            scroll_view(first, GTK_LIST_SCROLL_FOCUS);
            // GTK itself selects the row that gets the focus. A moment later (the rows are built by then) the row
            // that was selected only by that is unselected again - but only if nothing else was selected meanwhile.
            if (unsel_idle_) g_source_remove(unsel_idle_);
            unsel_idle_ = g_idle_add_once([](gpointer d) {
                auto *pp = static_cast<FilePanel *>(d);
                pp->unsel_idle_ = 0;
                GtkBitset *sel = gtk_selection_model_get_selection(pp->selection_);
                bool only_first = gtk_bitset_get_size(sel) == 1 && gtk_bitset_contains(sel, pp->cursor_);
                gtk_bitset_unref(sel);
                if (only_first) {
                    gtk_selection_model_unselect_all(pp->selection_);
                    pp->cursor_moved_ = false;           // that selection was GTK's, not the user's
                }
            }, this);
        }
    }
    pending_select_.clear();
    name_cd_tracks();
    apply_size_cache();
    if (!grid_mode_ && !chat_ && !keep_cols()) {         // Settings → Listers → Columns (not over the user's widths)
        if (auto_fit_ == 1) fit_columns();               // everything of the new folder readable
        else if (auto_fit_ == 2) reset_columns();        // the default widths
    }
    if (!grid_mode_ && !chat_ && auto_fit_ == 3 && !saved_widths_.empty()) {
        set_column_widths(saved_widths_);
        std::string s;
        for (int x : column_widths()) s += std::to_string(x) + " ";
        dlog("columns: saved widths applied -> %s", s.c_str());
    }
    update_status();
}

// Folders measured earlier (in any tab) show their size again, unless the folder changed since.
void FilePanel::apply_size_cache() {
    if (g_size_cache.empty() || !cur_) return;
    char *p = g_file_get_path(cur_);
    if (!p) return;
    std::string dir = p;
    g_free(p);
    GListModel *m = G_LIST_MODEL(selection_);
    guint n = g_list_model_get_n_items(m);
    for (guint i = 0; i < n; ++i) {
        auto *info = G_FILE_INFO(g_list_model_get_item(m, i));
        const char *name = g_file_info_get_name(info);
        if (!is_dotdot(info) && is_dir(info) && name) {
            auto it = g_size_cache.find(dir + "/" + name);
            if (it != g_size_cache.end()) {
                if (it->second.mtime == info_mtime(info)) {
                    char *s = fmt_size(it->second.bytes);
                    set_dir_size_text(info, s);
                    g_free(s);
                } else {
                    g_size_cache.erase(it);
                }
            }
        }
        g_object_unref(info);
    }
}

std::vector<GFile *> FilePanel::selected_files(bool cursor_too) const {
    std::vector<GFile *> out;
    if (chat_) return out;                               // a chat tab has no files to give
    GListModel *m = G_LIST_MODEL(selection_);
    GtkBitset *sel = gtk_selection_model_get_selection(selection_);
    GtkBitsetIter it;
    guint pos;
    if (gtk_bitset_iter_init_first(&it, sel, &pos)) {
        do {
            auto *info = G_FILE_INFO(g_list_model_get_item(m, pos));
            if (info && !is_dotdot(info))
                out.push_back(g_file_get_child(cur_, g_file_info_get_name(info)));
            if (info) g_object_unref(info);
        } while (gtk_bitset_iter_next(&it, &pos));
    }
    gtk_bitset_unref(sel);

    // nothing selected -> the cursor entry, but only one the user has moved to (arrows, typing …): the cursor put on
    // the first entry by opening a folder is not seen, and F5 then must not copy what nobody chose
    if (out.empty() && cursor_moved_ && cursor_too) {
        if (auto *info = info_at(cursor_)) {
            if (!is_dotdot(info)) out.push_back(g_file_get_child(cur_, g_file_info_get_name(info)));
            g_object_unref(info);
        }
    }
    return out;
}

int FilePanel::find_position(const char *name) const {
    GListModel *m = G_LIST_MODEL(selection_);
    guint n = g_list_model_get_n_items(m);
    for (guint i = 0; i < n; ++i) {
        auto *info = G_FILE_INFO(g_list_model_get_item(m, i));
        bool hit = std::strcmp(g_file_info_get_name(info), name) == 0;
        g_object_unref(info);
        if (hit) return static_cast<int>(i);
    }
    return -1;
}

void FilePanel::select_position(guint pos) {
    cursor_ = pos;
    unsigned flags = GTK_LIST_SCROLL_FOCUS | (separate_cursor_ ? 0 : GTK_LIST_SCROLL_SELECT);
    scroll_view(pos, static_cast<GtkListScrollFlags>(flags));
}

// Scroll to / focus a row in what is shown: the list or the grid of thumbnails.
// Type-ahead: the row found goes to the top of the list (under the column titles), so what follows it is seen too.
// After the scroll that showed it (one layout later): the focused row's place, the list moved by that much.
void FilePanel::cursor_to_top() {
    g_idle_add_once([](gpointer self) {
        auto *p = static_cast<FilePanel *>(self);
        if (p->grid_mode_ || !p->list_ || !gtk_widget_get_root(p->list_)) return;
        GtkWidget *f = gtk_root_get_focus(gtk_widget_get_root(p->list_));
        while (f && f != p->list_ && g_strcmp0(gtk_widget_get_css_name(f), "row") != 0) f = gtk_widget_get_parent(f);
        if (!f || f == p->list_) return;
        GtkAdjustment *a = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(p->list_));
        GtkWidget *header = gtk_widget_get_first_child(p->list_);          // the column titles stay on top
        graphene_point_t in{0, 0}, out;
        if (!a || !gtk_widget_compute_point(f, p->list_, &in, &out)) return;
        double head = header ? gtk_widget_get_height(header) : 0;
        double v = gtk_adjustment_get_value(a) + (out.y - head);
        double max = gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a);
        gtk_adjustment_set_value(a, std::clamp(v, 0.0, std::max(0.0, max)));
    }, this);
}

void FilePanel::scroll_view(guint pos, GtkListScrollFlags flags) {
    if (grid_mode_) gtk_grid_view_scroll_to(GTK_GRID_VIEW(grid_), pos, flags, nullptr);
    else gtk_column_view_scroll_to(GTK_COLUMN_VIEW(list_), pos, nullptr, flags, nullptr);
}

void FilePanel::on_model_changed(GListModel *, guint, guint, guint, gpointer self) {
    auto *p = static_cast<FilePanel *>(self);
    if (gtk_directory_list_is_loading(p->dir_list_)) return;
    p->update_status();
    p->try_follow();                                     // a renamed entry has appeared under its new name
    p->schedule_git();                                   // a file changed: its Git status may have changed too

    // Rows are rebuilt when the directory changes (a file appears, ...), which drops
    // the focused row. Put the cursor back so it stays visible.
    if (separate_cursor_ && p->active_ && !p->restore_idle_) {
        p->restore_idle_ = g_idle_add_once([](gpointer d) {
            auto *pp = static_cast<FilePanel *>(d);
            pp->restore_idle_ = 0;
            if (pp->active_ && pp->n_items()) pp->set_cursor(pp->cursor_);
        }, p);
    }
}

// The height of one row of the list: a row widget of its list view (the rows are equally high).
double FilePanel::row_height() const {
    if (!list_) return 0;
    for (GtkWidget *c = gtk_widget_get_first_child(list_); c; c = gtk_widget_get_next_sibling(c)) {
        if (g_strcmp0(gtk_widget_get_css_name(c), "listview") != 0) continue;
        for (GtkWidget *r = gtk_widget_get_first_child(c); r; r = gtk_widget_get_next_sibling(r))
            if (g_strcmp0(gtk_widget_get_css_name(r), "row") == 0 && gtk_widget_get_visible(r)) {
                int h = gtk_widget_get_height(r);
                if (h > 0) return h;
            }
    }
    return 0;
}

// A local folder: files changed in it (written to the end, attributes) are read again a moment later.
void FilePanel::watch_dir() {
    if (mon_) { g_signal_handlers_disconnect_by_data(mon_, this); g_file_monitor_cancel(mon_); g_clear_object(&mon_); }
    if (mon_timer_) { g_source_remove(mon_timer_); mon_timer_ = 0; }
    mon_names_.clear();
    if (!cur_ || !g_file_is_native(cur_) || in_archive_) return;
    mon_ = g_file_monitor_directory(cur_, G_FILE_MONITOR_NONE, nullptr, nullptr);
    if (!mon_) return;
    g_signal_connect(mon_, "changed", G_CALLBACK(+[](GFileMonitor *, GFile *f, GFile *, GFileMonitorEvent ev, gpointer self) {
        // only a finished write (and changed permissions …): not every piece of a file being written, which would
        // read it and make its thumbnail again and again (a big video copied into the folder)
        if (ev != G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT && ev != G_FILE_MONITOR_EVENT_ATTRIBUTE_CHANGED) return;
        auto *p = static_cast<FilePanel *>(self);
        char *base = g_file_get_basename(f);
        if (base) p->mon_names_.insert(base);
        g_free(base);
        if (!p->mon_timer_)                               // a file written in many pieces: once, a moment later
            p->mon_timer_ = g_timeout_add_once(300, [](gpointer d) {
                auto *q = static_cast<FilePanel *>(d);
                q->mon_timer_ = 0;
                q->refresh_written();
            }, p);
    }), this);
}

// The files written meanwhile: their information (size, time …) read again and their rows shown anew.
void FilePanel::refresh_written() {
    std::set<std::string> names;
    names.swap(mon_names_);
    if (closing_ || !cur_ || gtk_directory_list_is_loading(dir_list_)) return;
    GListModel *m = G_LIST_MODEL(selection_);
    std::string at;                                       // the cursor's entry (rows may move: sorted by size …)
    if (GFileInfo *ci = info_at(cursor_)) {
        if (!is_dotdot(ci)) { const char *n = g_file_info_get_name(ci); at = n ? n : ""; }
        g_object_unref(ci);
    }
    std::set<std::string> selected;
    for (const std::string &name : names) {
        int pos = find_position(name.c_str());
        if (pos < 0) continue;                            // not shown (hidden, or gone again)
        GFile *f = g_file_get_child(cur_, name.c_str());
        GFileInfo *fresh = g_file_query_info(f, kAttributes, G_FILE_QUERY_INFO_NONE, nullptr, nullptr);
        g_object_unref(f);
        if (!fresh) continue;
        auto *info = G_FILE_INFO(g_list_model_get_item(m, static_cast<guint>(pos)));
        // attribute by attribute into the list's own object (it keeps what GTK and we added, e.g. standard::file)
        char **attrs = g_file_info_list_attributes(fresh, nullptr);
        for (char **a = attrs; a && *a; ++a) {
            GFileAttributeType type;
            gpointer value = nullptr;
            if (g_file_info_get_attribute_data(fresh, *a, &type, &value, nullptr))
                g_file_info_set_attribute(info, *a, type, value);
        }
        g_strfreev(attrs);
        g_object_unref(fresh);
        if (gtk_selection_model_is_selected(selection_, static_cast<guint>(pos))) selected.insert(name);
        refilter_hide_.insert(info);
        g_object_unref(info);                             // the directory list still holds it
    }
    if (refilter_hide_.empty()) return;
    // GTK reuses a row for the same object, so its cells would not be filled again: the changed entries leave the
    // list for a moment and come back (new rows, and in their sorted place, e.g. by size)
    gtk_filter_changed(filter_, GTK_FILTER_CHANGE_MORE_STRICT);
    refilter_hide_.clear();
    gtk_filter_changed(filter_, GTK_FILTER_CHANGE_LESS_STRICT);
    for (const std::string &name : selected)              // the selection as it was
        if (int pos = find_position(name.c_str()); pos >= 0) gtk_selection_model_select_item(selection_, static_cast<guint>(pos), FALSE);
    if (!at.empty())
        if (int pos = find_position(at.c_str()); pos >= 0) cursor_ = static_cast<guint>(pos);
    update_status();                                      // the sum of the sizes
}

void FilePanel::follow_name(const std::string &name) {
    if (name.empty()) return;
    follow_ = name;
    follow_until_ = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;   // the file monitor tells within a moment
    pending_select_ = name;                              // a folder read again (servers): after its load
    try_follow();                                        // already there (e.g. the monitor was quicker)
}

// The awaited entry is in the list: the cursor (and the selection) onto it, the list scrolled to it.
void FilePanel::try_follow() {
    if (follow_.empty()) return;
    if (g_get_monotonic_time() > follow_until_) { follow_.clear(); return; }
    int pos = find_position(follow_.c_str());
    if (pos < 0) return;
    follow_.clear();
    cursor_ = static_cast<guint>(pos);                   // the cursor restored after the change (on_model_changed) too
    g_idle_add_once([](gpointer s) {                     // not inside the model's change: the rows are rebuilt first
        auto *q = static_cast<FilePanel *>(s);
        if (closing_ || !all_panels_.count(q) || q->cursor_ >= q->n_items()) return;
        q->select_position(q->cursor_);
    }, this);
}

void FilePanel::on_selection_changed(GtkSelectionModel *m, guint position, guint n, gpointer self) {
    auto *p = static_cast<FilePanel *>(self);
    if (n == 1 && gtk_selection_model_is_selected(m, position)) p->cursor_ = position;   // a click
    if (n > 0 && gtk_selection_model_is_selected(m, position)) p->cursor_moved_ = true;   // the user chose a row
    if (!p->keysel_) {   // the arrows (list or grid) move the selection to one row: that row is the cursor (preview, F3 …)
        GtkBitset *sel = gtk_selection_model_get_selection(m);
        if (gtk_bitset_get_size(sel) == 1) p->cursor_ = gtk_bitset_get_minimum(sel);
        gtk_bitset_unref(sel);
    }
    p->update_status();
}

void FilePanel::show_width_share(int pct) {
    width_share_ = pct;
    if (chat_) {   // a module tab (Apps, GitHub, Torrents, Tox …): the share in its own status line (class pane-status)
        GtkWidget *st = nullptr;                         // the nearest one to the top of the tab (breadth first)
        std::vector<GtkWidget *> q{chat_};
        for (size_t i = 0; i < q.size() && !st; ++i)
            for (GtkWidget *c = gtk_widget_get_first_child(q[i]); c; c = gtk_widget_get_next_sibling(c)) {
                if (GTK_IS_LABEL(c) && gtk_widget_has_css_class(c, "pane-status") && gtk_widget_get_visible(c)) { st = c; break; }
                q.push_back(c);
            }
        if (!st) return;
        auto *saved = static_cast<const char *>(g_object_get_data(G_OBJECT(st), "opusfm-status-before-width"));
        if (pct >= 0) {
            if (!saved) g_object_set_data_full(G_OBJECT(st), "opusfm-status-before-width",
                                               g_strdup(gtk_label_get_text(GTK_LABEL(st))), g_free);
            gtk_label_set_text(GTK_LABEL(st), ("Width " + std::to_string(pct) + " %").c_str());
        } else if (saved) {                              // released: the module's own text again
            gtk_label_set_text(GTK_LABEL(st), saved);
            g_object_set_data(G_OBJECT(st), "opusfm-status-before-width", nullptr);
        }
        return;
    }
    update_status();
}

void FilePanel::update_status() {
    if (closing_) return;                                // the window is going: its labels and lists may be gone
    if (width_share_ >= 0) {                             // the divider is being dragged: this lister's share only
        std::string t = "Width " + std::to_string(width_share_) + " %";
        gtk_label_set_text(GTK_LABEL(status_), t.c_str());
        return;
    }
    GListModel *m = G_LIST_MODEL(selection_);
    guint n = g_list_model_get_n_items(m);
    guint first = (has_dotdot_ && n > 0) ? 1 : 0;       // the ".." row is not an entry

    guint dirs = 0, files = 0;
    guint64 total = 0;
    for (guint i = first; i < n; ++i) {
        auto *info = G_FILE_INFO(g_list_model_get_item(m, i));
        if (!info) continue;
        if (is_dir(info)) ++dirs;
        else { ++files; total += g_file_info_get_size(info); }
        g_object_unref(info);
    }

    GtkBitset *sel = gtk_selection_model_get_selection(selection_);
    guint64 nsel = gtk_bitset_get_size(sel);
    if (first && gtk_selection_model_is_selected(selection_, 0)) --nsel;
    guint64 bytes = 0, sel_dirs = 0;
    GtkBitsetIter it;
    guint pos;
    if (gtk_bitset_iter_init_first(&it, sel, &pos)) {
        do {
            auto *info = G_FILE_INFO(g_list_model_get_item(m, pos));
            if (info && !is_dir(info)) bytes += g_file_info_get_size(info);
            else if (info && !(first && pos == 0)) ++sel_dirs;
            if (info) g_object_unref(info);
        } while (gtk_bitset_iter_next(&it, &pos));
    }
    gtk_bitset_unref(sel);

    char *tsize = fmt_size(total);
    std::string text = std::to_string(dirs) + (dirs == 1 ? " folder, " : " folders, ") + std::to_string(files) +
                       (files == 1 ? " file" : " files") + " (" + tsize + ")";
    g_free(tsize);

    if (nsel > 0) {
        char *ssize = fmt_size(bytes);
        guint64 sel_files = nsel >= sel_dirs ? nsel - sel_dirs : 0;
        std::string parts;
        if (sel_dirs) parts = std::to_string(sel_dirs) + (sel_dirs == 1 ? " folder" : " folders");
        if (sel_files) parts += std::string(parts.empty() ? "" : ", ") + std::to_string(sel_files) +
                                (sel_files == 1 ? " file, " : " files, ") + ssize;
        text += "   |   " + std::to_string(nsel) + " selected (" + parts + ")";
        g_free(ssize);
    }

    // Free space of the disk (cached: asked again after a change of folder or after 5 s). Asked in the background:
    // a disk that does not answer (a USB stick that hangs, a dead FTP behind GVfs FUSE) would block the whole window
    // in the kernel, past any kill; now only that question waits, and no new one is sent while it does.
    if (cur_ && !in_archive_ && g_file_is_native(cur_)) {
        char *path = g_file_get_path(cur_);
        gint64 now = g_get_monotonic_time();
        if (path && !free_busy_ && (free_path_ != path || now - free_stamp_ > 5 * G_USEC_PER_SEC)) {
            free_path_ = path;
            free_stamp_ = now;
            free_busy_ = true;
            struct Ask { FilePanel *p; std::string path; };
            g_file_query_filesystem_info_async(cur_, G_FILE_ATTRIBUTE_FILESYSTEM_FREE "," G_FILE_ATTRIBUTE_FILESYSTEM_SIZE,
                G_PRIORITY_LOW, nullptr, [](GObject *src, GAsyncResult *res, gpointer data) {
                std::unique_ptr<Ask> a(static_cast<Ask *>(data));
                GFileInfo *fi = g_file_query_filesystem_info_finish(G_FILE(src), res, nullptr);
                if (closing_ || !all_panels_.count(a->p)) {   // the tab (or the whole window) has gone meanwhile
                    if (fi) g_object_unref(fi);
                    return;
                }
                FilePanel *p = a->p;
                p->free_busy_ = false;
                p->free_for_ = a->path;
                p->free_bytes_ = UINT64_MAX;
                if (fi) {
                    p->free_bytes_ = g_file_info_get_attribute_uint64(fi, G_FILE_ATTRIBUTE_FILESYSTEM_FREE);
                    p->total_bytes_ = g_file_info_get_attribute_uint64(fi, G_FILE_ATTRIBUTE_FILESYSTEM_SIZE);
                    g_object_unref(fi);
                }
                p->update_status();
            }, new Ask{this, path});
        }
        bool fresh = path && free_for_ == path;          // the numbers are of this folder (not of the one before)
        g_free(path);
        if (fresh && free_bytes_ != UINT64_MAX) {
            char *fsize = fmt_size(free_bytes_);
            text += std::string("   |   ") + fsize + " free";
            g_free(fsize);
            if (total_bytes_ > 0 && total_bytes_ >= free_bytes_) {
                char *tsz = fmt_size(total_bytes_);
                text += std::string(" of ") + tsz + " (" + std::to_string(100 - static_cast<int>(free_bytes_ * 100 / total_bytes_)) + " % used)";
                g_free(tsz);
            }
        }
    }

    if (!show_hidden_ && dir_list_) {
        guint all = g_list_model_get_n_items(G_LIST_MODEL(dir_list_));
        if (all > dirs + files) text += "   |   " + std::to_string(all - dirs - files) + " hidden";
    }

    if (!git_branch_.empty()) text += "   |   " + git_branch_;
    gtk_label_set_text(GTK_LABEL(status_), text.c_str());
}

// --- focus -----------------------------------------------------------------

void FilePanel::open_chat(const std::string &pk) {
    if (!chat_factory_) return;
    GtkWidget *w = chat_factory_(this, pk);
    if (!w) return;
    if (chat_) gtk_box_remove(GTK_BOX(root_), chat_);
    chat_ = w;
    chat_pk_ = pk;
    if (chat_title_.empty()) chat_title_ = "Tox";
    gtk_widget_set_vexpand(chat_, TRUE);
    gtk_box_append(GTK_BOX(root_), chat_);
    gtk_widget_set_visible(list_row_, FALSE);
    gtk_widget_set_visible(status_, FALSE);
    gtk_widget_set_visible(path_row_, FALSE);
    if (on_dir_changed_) on_dir_changed_(this);          // the tab title
    grab_list_focus();
}

void FilePanel::close_chat() {
    if (!chat_) return;
    gtk_box_remove(GTK_BOX(root_), chat_);               // the chat widget goes (its view unregisters itself)
    chat_ = nullptr;
    chat_pk_.clear();
    chat_title_.clear();
    gtk_widget_set_visible(list_row_, TRUE);
    gtk_widget_set_visible(status_, TRUE);
    gtk_widget_set_visible(path_row_, TRUE);
    if (on_dir_changed_) on_dir_changed_(this);
}

int FilePanel::path_row_height() {
    // a hidden widget measures 0: shown for the moment of measuring (no frame is drawn meanwhile)
    bool vis = gtk_widget_get_visible(path_row_);
    if (!vis) gtk_widget_set_visible(path_row_, TRUE);
    // the height of its contents (the tallest of the field and the buttons), without its own gaps from the frame and
    // the titles: a module head has the same gaps of its own (main.cc), so both stand exactly alike
    int h = 0;
    for (GtkWidget *c = gtk_widget_get_first_child(path_row_); c; c = gtk_widget_get_next_sibling(c)) {
        if (!gtk_widget_get_visible(c)) continue;
        int min = 0, nat = 0;
        gtk_widget_measure(c, GTK_ORIENTATION_VERTICAL, -1, &min, &nat, nullptr, nullptr);
        h = std::max(h, nat);
    }
    if (!vis) gtk_widget_set_visible(path_row_, FALSE);
    return h;
}

int FilePanel::header_row_height() {
    // the column titles (the first child of the column view): a hidden list still measures them, only the titles
    // themselves turned off give 0
    GtkWidget *h = list_ ? gtk_widget_get_first_child(list_) : nullptr;
    if (!h || !gtk_widget_get_visible(h)) return 0;
    int min = 0, nat = 0;
    gtk_widget_measure(h, GTK_ORIENTATION_VERTICAL, -1, &min, &nat, nullptr, nullptr);
    return nat;
}

void FilePanel::size_like_column_titles(GtkWidget *strip) {
    gtk_widget_add_css_class(strip, "column-strip");     // the colours of the column titles (main.cc, from the palette)
    g_signal_connect(strip, "map", G_CALLBACK(+[](GtkWidget *w, gpointer p) {
        int h = static_cast<FilePanel *>(p)->header_row_height();
        gtk_widget_set_size_request(w, -1, h > 0 ? h : -1);
    }), this);
}

void FilePanel::set_chat_title(const std::string &t) {
    chat_title_ = t;
    if (chat_ && on_dir_changed_) on_dir_changed_(this);
}

void FilePanel::grab_list_focus() {
    if (chat_) {                                         // the chat: its text field (or the list of contacts)
        auto *f = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(chat_), "focus"));
        if (f && !gtk_widget_get_root(f)) f = nullptr;   // a stale field not in the window any more
        if (!gtk_widget_get_root(f ? f : chat_)) return;
        // a text field gets the focus without selecting its text: a click into it would otherwise grab the whole
        // selection and drag it away
        if (f && GTK_IS_ENTRY(f)) gtk_entry_grab_focus_without_selecting(GTK_ENTRY(f));
        else gtk_widget_grab_focus(f ? f : chat_);
        return;
    }
    if (!gtk_widget_get_root(grid_mode_ ? grid_ : list_)) return;   // not in a window (yet)
    if (grid_mode_) {
        gtk_widget_grab_focus(grid_);
        if (n_items() > 0) set_cursor(cursor_);
        return;
    }
    gtk_widget_grab_focus(list_);
    if (separate_cursor_ && n_items() > 0) set_cursor(cursor_);   // focus the cursor row, not just the list
}

bool FilePanel::list_has_focus() const {
    GtkRoot *root = gtk_widget_get_root(root_);
    if (!root) return false;
    GtkWidget *f = gtk_window_get_focus(GTK_WINDOW(root));
    return f && (f == list_ || gtk_widget_is_ancestor(f, list_) || (grid_ && (f == grid_ || gtk_widget_is_ancestor(f, grid_))));
}

void FilePanel::set_active(bool active) {
    active_ = active;
    if (active) gtk_widget_add_css_class(root_, "active");
    else        gtk_widget_remove_css_class(root_, "active");
}

void FilePanel::on_focus_enter(GtkEventControllerFocus *, gpointer self) {
    auto *p = static_cast<FilePanel *>(self);
    if (p->on_focus_) p->on_focus_(p);
}

// ---------------------------------------------------------------------------
// keyboard control
// ---------------------------------------------------------------------------

guint FilePanel::n_items() const { return g_list_model_get_n_items(G_LIST_MODEL(selection_)); }

GFileInfo *FilePanel::info_at(guint pos) const {
    return G_FILE_INFO(g_list_model_get_item(G_LIST_MODEL(selection_), pos));
}

int FilePanel::page_size() const {
    int rows = gtk_widget_get_height(list_) / row_px_;   // ~ row height
    return std::max(1, rows - 1);
}

void FilePanel::set_cursor(guint pos) {
    guint n = n_items();
    if (n == 0) return;
    cursor_ = std::min(pos, n - 1);
    scroll_view(cursor_, GTK_LIST_SCROLL_FOCUS);
}

void FilePanel::move_cursor_by(int delta) {
    if (delta == kPage) delta = page_size();
    else if (delta == -kPage) delta = -page_size();
    long pos = static_cast<long>(cursor_) + delta;
    long last = static_cast<long>(n_items()) - 1;
    cursor_moved_ = true;
    set_cursor(static_cast<guint>(std::clamp(pos, 0L, std::max(0L, last))));
}

void FilePanel::cursor_first() { cursor_moved_ = true; set_cursor(0); }
void FilePanel::cursor_last() { cursor_moved_ = true; set_cursor(n_items() ? n_items() - 1 : 0); }

int FilePanel::row_at(double x, double y) const {
    GtkWidget *base = grid_mode_ ? grid_ : list_;       // the list, or the grid of thumbnails
    GtkWidget *w = gtk_widget_pick(base, x, y, GTK_PICK_DEFAULT);
    for (; w && w != base; w = gtk_widget_get_parent(w)) {
        if (auto *li = static_cast<GtkListItem *>(g_object_get_data(G_OBJECT(w), "li")))
            return static_cast<int>(gtk_list_item_get_position(li));
    }
    return -1;
}

void FilePanel::rsel_apply(int from, int to) {
    int n = static_cast<int>(n_items());
    if (n == 0) return;
    int a = std::clamp(std::min(from, to), 0, n - 1), b = std::clamp(std::max(from, to), 0, n - 1);
    if (rsel_select_) gtk_selection_model_select_range(selection_, a, b - a + 1, FALSE);
    else gtk_selection_model_unselect_range(selection_, a, b - a + 1);
    if (rsel_select_)                                            // the folders marked: measured at the end of the drag
        for (int i = a; i <= b; ++i)
            if (GFileInfo *info = info_at(static_cast<guint>(i))) {
                if (!is_dotdot(info) && is_dir(info))
                    if (const char *nm = g_file_info_get_name(info)) rsel_dirs_.insert(nm);
                g_object_unref(info);
            }
    if (has_dotdot_ && a == 0) gtk_selection_model_unselect_item(selection_, 0);   // ".." is never selected
}

void FilePanel::on_rsel_pressed(GtkGestureClick *g, int, double x, double y, gpointer self) {
    auto *p = static_cast<FilePanel *>(self);
    int pos = p->row_at(x, y);
    dlog("right press at %.0f,%.0f -> row %d", x, y, pos);
    if (pos < 0 && !p->grid_mode_) {                   // on the column titles: the columns of this tab
        for (GtkWidget *w = gtk_widget_pick(p->list_, x, y, GTK_PICK_DEFAULT); w && w != p->list_; w = gtk_widget_get_parent(w))
            if (g_strcmp0(gtk_widget_get_css_name(w), "header") == 0) {
                gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
                p->columns_menu(x, y);
                return;
            }
    }
    if (pos < 0) return;
    GFileInfo *info = p->info_at(static_cast<guint>(pos));
    if (!info) return;
    bool dd = is_dotdot(info);
    g_object_unref(info);
    if (dd) return;

    // The first row decides what the drag does: it paints selected, or - if that row was
    // selected already - it removes the selection.
    p->rsel_select_ = !gtk_selection_model_is_selected(p->selection_, static_cast<guint>(pos));
    p->rsel_active_ = true;
    p->rsel_last_ = pos;
    p->cursor_ = static_cast<guint>(pos);
    p->rsel_apply(pos, pos);
    gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
    p->grab_list_focus();
}

void FilePanel::on_rsel_motion(GtkEventControllerMotion *, double x, double y, gpointer self) {
    auto *p = static_cast<FilePanel *>(self);
    if (!p->rsel_active_) return;
    int pos = p->row_at(x, y);
    if (pos < 0 || pos == p->rsel_last_) return;
    if (p->grid_mode_) p->rsel_apply(pos, pos);   // the grid: only the tiles the pointer goes over
    else p->rsel_apply(p->rsel_last_, pos);       // also the rows that were skipped by a fast move
    p->rsel_last_ = pos;
    p->cursor_ = static_cast<guint>(pos);
}

void FilePanel::on_rsel_end(GtkGesture *, GdkEventSequence *, gpointer self) {
    auto *p = static_cast<FilePanel *>(self);
    p->rsel_active_ = false;
    if (!p->rsel_dirs_.empty()) {                       // the folders it marked get their sizes (like Space)
        std::set<std::string> dirs;
        dirs.swap(p->rsel_dirs_);
        p->measure_names(dirs);
    }
    GtkBitset *sel = gtk_selection_model_get_selection(p->selection_);
    p->kb_marking_ = !gtk_bitset_is_empty(sel);          // marked with the right button: the arrows keep the marks too
    gtk_bitset_unref(sel);
}

void FilePanel::select_entry(int move) {
    if (GFileInfo *info = info_at(cursor_)) {
        if (!is_dotdot(info)) {
            if (gtk_selection_model_is_selected(selection_, cursor_)) gtk_selection_model_unselect_item(selection_, cursor_);
            else gtk_selection_model_select_item(selection_, cursor_, FALSE);
        }
        g_object_unref(info);
    }
    if (move != 0) move_cursor_by(move);
}

void FilePanel::select_all() {
    dlog("select_all: %u rows, archive=%d", n_items(), in_archive_ ? 1 : 0);
    gtk_selection_model_select_all(selection_);
    if (has_dotdot_) gtk_selection_model_unselect_item(selection_, 0);
}

void FilePanel::select_none() {
    dlog("select_none: %u rows, archive=%d", n_items(), in_archive_ ? 1 : 0);
    gtk_selection_model_unselect_all(selection_);
}

std::vector<GFileInfo *> FilePanel::entries() const {
    std::vector<GFileInfo *> out;
    guint n = n_items();
    for (guint i = 0; i < n; ++i) {
        GFileInfo *info = info_at(i);
        if (!info) continue;
        if (is_dotdot(info)) g_object_unref(info);
        else out.push_back(info);
    }
    return out;
}

void FilePanel::select_names(const std::set<std::string> &names) {
    guint n = n_items();
    if (!n) return;
    GtkBitset *want = gtk_bitset_new_empty();
    for (guint i = 0; i < n; ++i) {
        GFileInfo *info = info_at(i);
        if (!info) continue;
        const char *nm = g_file_info_get_name(info);
        if (!is_dotdot(info) && nm && names.count(nm)) gtk_bitset_add(want, i);
        g_object_unref(info);
    }
    GtkBitset *mask = gtk_bitset_new_range(0, n);
    gtk_selection_model_set_selection(selection_, want, mask);
    gtk_bitset_unref(want);
    gtk_bitset_unref(mask);
}

bool FilePanel::is_loading() const { return dir_list_ && gtk_directory_list_is_loading(dir_list_); }

void FilePanel::invert_selection() {
    guint n = n_items();
    guint first = has_dotdot_ ? 1 : 0;
    if (n <= first) return;
    GtkBitset *all = gtk_bitset_new_range(first, n - first);
    GtkBitset *cur = gtk_selection_model_get_selection(selection_);
    gtk_bitset_subtract(all, cur);
    GtkBitset *mask = gtk_bitset_new_range(0, n);
    gtk_selection_model_set_selection(selection_, all, mask);
    gtk_bitset_unref(all);
    gtk_bitset_unref(cur);
    gtk_bitset_unref(mask);
}

void FilePanel::activate_cursor() { activate_row(cursor_, true); }
void FilePanel::enter_cursor_dir() { activate_row(cursor_, false); }

GFile *FilePanel::cursor_dir() const {
    GFileInfo *info = info_at(cursor_);
    if (!info) return nullptr;
    GFile *out = nullptr;
    if (!is_dotdot(info) && is_dir(info)) out = g_file_get_child(cur_, g_file_info_get_name(info));
    g_object_unref(info);
    return out;
}

void FilePanel::go_back() {
    if (back_stack_.empty()) return;
    std::string prev = back_stack_.back();
    back_stack_.pop_back();
    if (cur_) {                                          // ▶ comes back here
        char *here = g_file_get_path(cur_);
        if (here) fwd_stack_.push_back(here);
        g_free(here);
    }

    char *base = g_file_get_basename(cur_);
    pending_select_ = base ? base : "";
    g_free(base);

    GFile *f = g_file_new_for_path(prev.c_str());
    going_back_ = true;
    load(f);
    going_back_ = false;
    g_object_unref(f);
}

void FilePanel::go_forward() {
    if (fwd_stack_.empty()) return;
    std::string next = fwd_stack_.back();
    fwd_stack_.pop_back();
    GFile *f = g_file_new_for_path(next.c_str());
    going_forward_ = true;                               // load() keeps the rest of the forward way
    load(f);
    going_forward_ = false;
    g_object_unref(f);
}

void FilePanel::update_nav() {
    if (!nav_back_ || !nav_fwd_) return;
    gtk_widget_set_sensitive(nav_back_, !back_stack_.empty());
    gtk_widget_set_sensitive(nav_fwd_, !fwd_stack_.empty());
    // ▾ like the arrows: dim while the tab knows no other folder than this one (the first is always the current)
    const bool others = recent_.size() > 1;
    if (nav_hist_) gtk_widget_set_sensitive(nav_hist_, others);
    if (path_entry_ && gtk_entry_get_icon_name(GTK_ENTRY(path_entry_), GTK_ENTRY_ICON_SECONDARY))
        gtk_entry_set_icon_sensitive(GTK_ENTRY(path_entry_), GTK_ENTRY_ICON_SECONDARY, others);
    std::string tb = back_stack_.empty() ? "Back" : "Back to " + back_stack_.back() + "\n(Alt+Left; right click on .. too)";
    std::string tf = fwd_stack_.empty() ? "Forward" : "Forward to " + fwd_stack_.back() + "\n(Alt+Right)";
    gtk_widget_set_tooltip_text(nav_back_, tb.c_str());
    gtk_widget_set_tooltip_text(nav_fwd_, tf.c_str());
}

void FilePanel::focus_path_entry() { if (gtk_widget_get_root(path_entry_)) gtk_widget_grab_focus(path_entry_); }

std::string FilePanel::dir_name() const {
    if (chat_) return chat_title_;
    char *p = cur_ ? g_file_get_path(cur_) : nullptr;
    std::string shown = avfs::to_display(p ? p : "/");
    g_free(p);
    while (shown.size() > 1 && shown.back() == '/') shown.pop_back();
    if (shown == "/") return "/";
    size_t slash = shown.find_last_of('/');
    std::string name = slash == std::string::npos ? shown : shown.substr(slash + 1);
    return g_str_has_prefix(name.c_str(), "cdda:") ? "CD Audio" : name;
}

// The sorting of the tab, kept with it (a restart, Copy Lister): the title of the column and its direction.
std::string FilePanel::sort_spec() const {
    if (!list_) return "";
    auto *srt = GTK_COLUMN_VIEW_SORTER(gtk_column_view_get_sorter(GTK_COLUMN_VIEW(list_)));
    if (!srt) return "";
    GtkColumnViewColumn *col = gtk_column_view_sorter_get_primary_sort_column(srt);
    if (!col) return "";
    const char *title = gtk_column_view_column_get_title(col);
    bool desc = gtk_column_view_sorter_get_primary_sort_order(srt) == GTK_SORT_DESCENDING;
    if (!title || (col == name_col_ && !desc)) return "";            // the usual: by name, A→Z
    return std::string(title) + (desc ? ":d" : ":a");
}

void FilePanel::set_sort_spec(const std::string &spec) {
    if (!list_ || spec.empty()) return;
    size_t colon = spec.rfind(':');
    std::string title = spec.substr(0, colon);
    bool desc = colon != std::string::npos && spec.substr(colon + 1) == "d";
    for (int i = 0; i <= kColumns; ++i)
        if (GtkColumnViewColumn *c = canon(i))
            if (const char *t = gtk_column_view_column_get_title(c); t && title == t) {
                ++sort_by_us_;
                gtk_column_view_sort_by_column(GTK_COLUMN_VIEW(list_), c, desc ? GTK_SORT_DESCENDING : GTK_SORT_ASCENDING);
                --sort_by_us_;
                return;
            }
}
