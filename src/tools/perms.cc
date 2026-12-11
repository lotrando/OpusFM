// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "perms.hh"
#include "dlgframe.hh"

#include <grp.h>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>

#include "fileops.hh"

namespace perms {

namespace {

namespace fs = std::filesystem;

struct Dlg {
    GtkWidget *win = nullptr, *bit[3][3] = {}, *octal = nullptr, *owner = nullptr, *group = nullptr;
    GtkWidget *special[3] = {};                 // setuid, setgid, sticky
    GtkWidget *symbolic = nullptr;
    GtkWidget *apply_mode = nullptr, *apply_owner = nullptr, *recursive = nullptr, *info = nullptr;
    std::vector<std::string> paths;
    std::function<void()> done;
    bool updating = false;
};

std::string symbolic_text(mode_t m) {
    std::string s = "---------";
    const char *rwx = "rwxrwxrwx";
    for (int i = 0; i < 9; ++i) if (m & (1u << (8 - i))) s[i] = rwx[i];
    if (m & S_ISUID) s[2] = (m & S_IXUSR) ? 's' : 'S';
    if (m & S_ISGID) s[5] = (m & S_IXGRP) ? 's' : 'S';
    if (m & S_ISVTX) s[8] = (m & S_IXOTH) ? 't' : 'T';
    return s;
}

mode_t read_mode(Dlg *d) {
    mode_t m = 0;
    for (int who = 0; who < 3; ++who)
        for (int what = 0; what < 3; ++what)
            if (gtk_check_button_get_active(GTK_CHECK_BUTTON(d->bit[who][what])))
                m |= static_cast<mode_t>(1 << (2 - what)) << (3 * (2 - who));
    if (gtk_check_button_get_active(GTK_CHECK_BUTTON(d->special[0]))) m |= S_ISUID;
    if (gtk_check_button_get_active(GTK_CHECK_BUTTON(d->special[1]))) m |= S_ISGID;
    if (gtk_check_button_get_active(GTK_CHECK_BUTTON(d->special[2]))) m |= S_ISVTX;
    return m;
}

void show_mode(Dlg *d, mode_t m) {
    d->updating = true;
    for (int who = 0; who < 3; ++who)
        for (int what = 0; what < 3; ++what)
            gtk_check_button_set_active(GTK_CHECK_BUTTON(d->bit[who][what]),
                                        (m >> (3 * (2 - who))) & static_cast<mode_t>(1 << (2 - what)));
    gtk_check_button_set_active(GTK_CHECK_BUTTON(d->special[0]), m & S_ISUID);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(d->special[1]), m & S_ISGID);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(d->special[2]), m & S_ISVTX);
    char buf[8];
    std::snprintf(buf, sizeof buf, "%04o", static_cast<unsigned>(m & 07777));
    gtk_editable_set_text(GTK_EDITABLE(d->octal), buf);
    if (d->symbolic) gtk_label_set_text(GTK_LABEL(d->symbolic), symbolic_text(m).c_str());
    d->updating = false;
}

void on_bit_toggled(GtkCheckButton *, gpointer data) {
    auto *d = static_cast<Dlg *>(data);
    if (d->updating) return;
    mode_t m = read_mode(d);
    d->updating = true;
    char buf[8];
    std::snprintf(buf, sizeof buf, "%04o", static_cast<unsigned>(m & 07777));
    gtk_editable_set_text(GTK_EDITABLE(d->octal), buf);
    if (d->symbolic) gtk_label_set_text(GTK_LABEL(d->symbolic), symbolic_text(m).c_str());
    d->updating = false;
}

void on_octal_changed(GtkEditable *e, gpointer data) {
    auto *d = static_cast<Dlg *>(data);
    if (d->updating) return;
    const char *t = gtk_editable_get_text(e);
    char *end = nullptr;
    unsigned long v = std::strtoul(t, &end, 8);
    if (!*t || *end || v > 07777) return;
    d->updating = true;                                   // only the boxes: the text is being typed
    mode_t m = static_cast<mode_t>(v);
    for (int who = 0; who < 3; ++who)
        for (int what = 0; what < 3; ++what)
            gtk_check_button_set_active(GTK_CHECK_BUTTON(d->bit[who][what]),
                                        (m >> (3 * (2 - who))) & static_cast<mode_t>(1 << (2 - what)));
    gtk_check_button_set_active(GTK_CHECK_BUTTON(d->special[0]), m & S_ISUID);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(d->special[1]), m & S_ISGID);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(d->special[2]), m & S_ISVTX);
    if (d->symbolic) gtk_label_set_text(GTK_LABEL(d->symbolic), symbolic_text(m).c_str());
    d->updating = false;
}

void on_preset(GtkButton *b, gpointer data) {
    auto *d = static_cast<Dlg *>(data);
    show_mode(d, static_cast<mode_t>(GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(b), "mode"))));
}

void load_css() {
    static bool done = false;
    if (done) return;
    done = true;
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css,
        ".perm-card { background: alpha(currentColor, 0.06); border-radius: 10px; padding: 12px 14px; }\n"
        ".perm-title { font-weight: bold; font-size: 115%; }\n"
        ".perm-head { font-weight: bold; opacity: 0.7; }\n"
        ".perm-mono { font-family: monospace; font-size: 120%; letter-spacing: 1px; }\n"
        ".perm-preset { padding: 2px 10px; min-height: 0; }\n");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);
}

GtkWidget *check(const char *label) { return gtk_check_button_new_with_label(label); }

// A name or a number -> uid / gid; false if there is no such user / group.
bool resolve_user(const std::string &s, uid_t &out) {
    if (s.empty()) return false;
    if (struct passwd *pw = getpwnam(s.c_str())) { out = pw->pw_uid; return true; }
    char *end = nullptr;
    unsigned long v = std::strtoul(s.c_str(), &end, 10);
    if (*end) return false;
    out = static_cast<uid_t>(v);
    return true;
}
bool resolve_group(const std::string &s, gid_t &out) {
    if (s.empty()) return false;
    if (struct group *gr = getgrnam(s.c_str())) { out = gr->gr_gid; return true; }
    char *end = nullptr;
    unsigned long v = std::strtoul(s.c_str(), &end, 10);
    if (*end) return false;
    out = static_cast<gid_t>(v);
    return true;
}

struct Job {
    bool do_mode, do_owner;
    mode_t mode;
    uid_t uid;
    gid_t gid;
    bool set_uid, set_gid;                      // empty owner / group fields stay as they are
    int changed = 0, failed = 0;
    std::string first_error;
};

void apply_one(Job &j, const std::string &path) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) { ++j.failed; if (j.first_error.empty()) j.first_error = path + ": " + std::strerror(errno); return; }
    if (S_ISLNK(st.st_mode)) return;            // links are left alone (their targets are not touched)
    bool ok = true;
    int err = 0;
    if (j.do_owner && (j.set_uid || j.set_gid)) {
        if (lchown(path.c_str(), j.set_uid ? j.uid : static_cast<uid_t>(-1), j.set_gid ? j.gid : static_cast<gid_t>(-1)) != 0) { ok = false; err = errno; }
    }
    if (ok && j.do_mode && chmod(path.c_str(), j.mode) != 0) { ok = false; err = errno; }
    if (ok) ++j.changed;
    else { ++j.failed; if (j.first_error.empty()) j.first_error = path + ": " + std::strerror(err); }
}

void on_apply(GtkButton *, gpointer data) {
    auto *d = static_cast<Dlg *>(data);
    Job j{};
    j.do_mode = gtk_check_button_get_active(GTK_CHECK_BUTTON(d->apply_mode));
    j.do_owner = gtk_check_button_get_active(GTK_CHECK_BUTTON(d->apply_owner));
    j.mode = read_mode(d);
    if (j.do_owner) {
        std::string u = gtk_editable_get_text(GTK_EDITABLE(d->owner)), g = gtk_editable_get_text(GTK_EDITABLE(d->group));
        if (!u.empty()) {
            if (!resolve_user(u, j.uid)) { fileops::show_message(GTK_WINDOW(d->win), "Owner", "There is no user \"" + u + "\"."); return; }
            j.set_uid = true;
        }
        if (!g.empty()) {
            if (!resolve_group(g, j.gid)) { fileops::show_message(GTK_WINDOW(d->win), "Group", "There is no group \"" + g + "\"."); return; }
            j.set_gid = true;
        }
    }
    if (!j.do_mode && !j.do_owner) { gtk_window_destroy(GTK_WINDOW(d->win)); return; }
    bool rec = gtk_check_button_get_active(GTK_CHECK_BUTTON(d->recursive));
    for (const auto &p : d->paths) {
        apply_one(j, p);
        std::error_code ec;
        if (rec && fs::is_directory(fs::symlink_status(p, ec))) {
            for (auto it = fs::recursive_directory_iterator(p, fs::directory_options::skip_permission_denied, ec);
                 !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
                apply_one(j, it->path().string());
        }
    }
    auto done = d->done;
    GtkWindow *parent = gtk_window_get_transient_for(GTK_WINDOW(d->win));
    gtk_window_destroy(GTK_WINDOW(d->win));
    if (done) done();
    if (j.failed > 0)
        fileops::show_message(parent, "Changing permissions",
                              std::to_string(j.failed) + " item(s) could not be changed (" + std::to_string(j.changed) +
                                  " were).\nFirst error: " + j.first_error +
                                  (j.do_owner ? "\n\nChanging the owner needs root." : ""));
}

}  // namespace

void open(GtkWindow *parent, const std::vector<std::string> &paths, std::function<void()> done) {
    if (paths.empty()) return;
    load_css();
    auto *d = new Dlg;
    d->paths = paths;
    d->done = std::move(done);

    d->win = gtk_window_new();
    dlgframe::header(GTK_WINDOW(d->win), "Permissions and owner");
    gtk_window_set_transient_for(GTK_WINDOW(d->win), parent);
    gtk_window_set_modal(GTK_WINDOW(d->win), TRUE);
    gtk_window_set_resizable(GTK_WINDOW(d->win), FALSE);
    g_object_set_data_full(G_OBJECT(d->win), "dlg", d, [](gpointer p) { delete static_cast<Dlg *>(p); });

    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 6);
    gtk_widget_set_margin_start(box, 14);
    gtk_widget_set_margin_end(box, 14);

    // header: icon and name
    std::string what = std::to_string(paths.size()) + " items";
    if (paths.size() == 1) {
        gchar *b = g_path_get_basename(paths[0].c_str());
        what = b;
        g_free(b);
    }
    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    bool dir = paths.size() == 1 && g_file_test(paths[0].c_str(), G_FILE_TEST_IS_DIR);
    GtkWidget *icon = gtk_image_new_from_icon_name(paths.size() > 1 ? "edit-copy-symbolic" : (dir ? "folder-symbolic" : "text-x-generic-symbolic"));
    gtk_image_set_pixel_size(GTK_IMAGE(icon), 28);
    GtkWidget *title = gtk_label_new(what.c_str());
    gtk_widget_add_css_class(title, "perm-title");
    gtk_label_set_xalign(GTK_LABEL(title), 0);
    gtk_label_set_ellipsize(GTK_LABEL(title), PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_max_width_chars(GTK_LABEL(title), 40);
    gtk_box_append(GTK_BOX(head), icon);
    gtk_box_append(GTK_BOX(head), title);
    gtk_box_append(GTK_BOX(box), head);

    // ---- card 1: permissions
    GtkWidget *card1 = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_add_css_class(card1, "perm-card");
    d->apply_mode = check("Change the permissions");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(d->apply_mode), TRUE);
    gtk_box_append(GTK_BOX(card1), d->apply_mode);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 6);
    gtk_widget_set_halign(grid, GTK_ALIGN_CENTER);
    const char *whos[3] = {"Owner", "Group", "Others"}, *whats[3] = {"Read", "Write", "Execute"};
    for (int c = 0; c < 3; ++c) {
        GtkWidget *h = gtk_label_new(whats[c]);
        gtk_widget_add_css_class(h, "perm-head");
        gtk_widget_set_size_request(h, 80, -1);
        gtk_grid_attach(GTK_GRID(grid), h, c + 1, 0, 1, 1);
    }
    for (int r = 0; r < 3; ++r) {
        GtkWidget *l = gtk_label_new(whos[r]);
        gtk_label_set_xalign(GTK_LABEL(l), 0);
        gtk_widget_set_size_request(l, 70, -1);
        gtk_grid_attach(GTK_GRID(grid), l, 0, r + 1, 1, 1);
        for (int c = 0; c < 3; ++c) {
            d->bit[r][c] = gtk_check_button_new();
            gtk_widget_set_halign(d->bit[r][c], GTK_ALIGN_CENTER);
            g_signal_connect(d->bit[r][c], "toggled", G_CALLBACK(on_bit_toggled), d);
            gtk_grid_attach(GTK_GRID(grid), d->bit[r][c], c + 1, r + 1, 1, 1);
        }
    }
    gtk_box_append(GTK_BOX(card1), grid);

    GtkWidget *sp = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    gtk_widget_set_halign(sp, GTK_ALIGN_CENTER);
    const char *sn[3] = {"Set user ID", "Set group ID", "Sticky"};
    for (int i = 0; i < 3; ++i) {
        d->special[i] = check(sn[i]);
        g_signal_connect(d->special[i], "toggled", G_CALLBACK(on_bit_toggled), d);
        gtk_box_append(GTK_BOX(sp), d->special[i]);
    }
    gtk_box_append(GTK_BOX(card1), sp);

    GtkWidget *orow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_halign(orow, GTK_ALIGN_CENTER);
    d->octal = gtk_entry_new();
    gtk_editable_set_width_chars(GTK_EDITABLE(d->octal), 6);
    gtk_editable_set_alignment(GTK_EDITABLE(d->octal), 0.5f);
    g_signal_connect(d->octal, "changed", G_CALLBACK(on_octal_changed), d);
    d->symbolic = gtk_label_new("");
    gtk_widget_add_css_class(d->symbolic, "perm-mono");
    gtk_box_append(GTK_BOX(orow), d->octal);
    gtk_box_append(GTK_BOX(orow), d->symbolic);
    gtk_box_append(GTK_BOX(card1), orow);

    GtkWidget *presets = gtk_grid_new();                         // 8 presets: two rows of four
    gtk_grid_set_row_spacing(GTK_GRID(presets), 6);
    gtk_grid_set_column_spacing(GTK_GRID(presets), 6);
    gtk_grid_set_column_homogeneous(GTK_GRID(presets), TRUE);
    gtk_widget_set_halign(presets, GTK_ALIGN_CENTER);
    int pi = 0;
    struct Preset { const char *label; unsigned mode; const char *tip; };
    for (Preset p : {Preset{"600", 0600, "Private file"}, Preset{"644", 0644, "File: everyone reads"},
                     Preset{"664", 0664, "File: group writes"}, Preset{"666", 0666, "File: everyone writes"},
                     Preset{"700", 0700, "Private program / folder"}, Preset{"755", 0755, "Program / folder: everyone reads"},
                     Preset{"775", 0775, "Folder: group writes"},
                     Preset{"777", 0777, "Everyone reads, writes and runs (e.g. a web app's storage on a hosting)"}}) {
        GtkWidget *b = gtk_button_new_with_label(p.label);
        gtk_widget_add_css_class(b, "perm-preset");
        gtk_widget_set_tooltip_text(b, p.tip);
        g_object_set_data(G_OBJECT(b), "mode", GUINT_TO_POINTER(p.mode));
        g_signal_connect(b, "clicked", G_CALLBACK(on_preset), d);
        gtk_grid_attach(GTK_GRID(presets), b, pi % 4, pi / 4, 1, 1);
        ++pi;
    }
    gtk_box_append(GTK_BOX(card1), presets);
    gtk_box_append(GTK_BOX(box), card1);

    // ---- card 2: owner and group
    GtkWidget *card2 = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_add_css_class(card2, "perm-card");
    d->apply_owner = check("Change the owner / group (needs root)");
    gtk_box_append(GTK_BOX(card2), d->apply_owner);
    GtkWidget *ogrid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(ogrid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(ogrid), 12);
    d->owner = gtk_entry_new();
    d->group = gtk_entry_new();
    gtk_widget_set_hexpand(d->owner, TRUE);
    gtk_widget_set_hexpand(d->group, TRUE);
    gtk_entry_set_placeholder_text(GTK_ENTRY(d->owner), "(unchanged)");
    gtk_entry_set_placeholder_text(GTK_ENTRY(d->group), "(unchanged)");
    GtkWidget *lo = gtk_label_new("Owner"), *lg = gtk_label_new("Group");
    gtk_label_set_xalign(GTK_LABEL(lo), 0);
    gtk_label_set_xalign(GTK_LABEL(lg), 0);
    gtk_grid_attach(GTK_GRID(ogrid), lo, 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(ogrid), d->owner, 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(ogrid), lg, 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(ogrid), d->group, 1, 1, 1, 1);
    gtk_box_append(GTK_BOX(card2), ogrid);
    gtk_box_append(GTK_BOX(box), card2);

    d->recursive = check("Include everything inside folders (links are left alone)");
    gtk_box_append(GTK_BOX(box), d->recursive);

    // current values of the first item
    struct stat st;
    if (lstat(paths[0].c_str(), &st) == 0) {
        show_mode(d, st.st_mode & 07777);
        if (struct passwd *pw = getpwuid(st.st_uid)) gtk_editable_set_text(GTK_EDITABLE(d->owner), pw->pw_name);
        if (struct group *gr = getgrgid(st.st_gid)) gtk_editable_set_text(GTK_EDITABLE(d->group), gr->gr_name);
    }

    GtkWidget *btns = dlgframe::button_row();
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    GtkWidget *ok = gtk_button_new_with_label("Apply");
    gtk_widget_add_css_class(ok, "suggested-action");
    g_signal_connect_swapped(cancel, "clicked", G_CALLBACK(gtk_window_destroy), d->win);
    g_signal_connect(ok, "clicked", G_CALLBACK(on_apply), d);
    gtk_box_append(GTK_BOX(btns), cancel);
    gtk_box_append(GTK_BOX(btns), ok);
    gtk_box_append(GTK_BOX(outer), box);
    gtk_box_append(GTK_BOX(outer), btns);

    for (GtkWidget *e : {d->octal, d->owner, d->group}) gtk_entry_set_activates_default(GTK_ENTRY(e), TRUE);   // Enter = Apply
    gtk_window_set_child(GTK_WINDOW(d->win), outer);
    gtk_window_set_default_widget(GTK_WINDOW(d->win), ok);
    {   // Esc closes the window
        GtkEventController *k = gtk_event_controller_key_new();
        g_signal_connect(k, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint kv, guint, GdkModifierType, gpointer w) -> gboolean {
            if (kv != GDK_KEY_Escape) return FALSE;
            gtk_window_destroy(GTK_WINDOW(w));
            return TRUE;
        }), d->win);
        gtk_widget_add_controller(d->win, k);
    }
    gtk_window_present(GTK_WINDOW(d->win));
}

}  // namespace perms
