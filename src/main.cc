// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// OpusFM – a modern GTK dual-panel file manager inspired by Directory Opus: tabs, a button bank with
// banks, keyboard control, edge strips, AVFS.

#include "audiocd.hh"
#include "avfs.hh"
#include "sizefmt.hh"
#include "textutil.hh"
#include "version.hh"
#include "checksum.hh"
#include "sshwin.hh"
#include "webshare.hh"
#include "writeimage.hh"
#include "toxpane.hh"
#include "torrentpane.hh"
#include "githubpane.hh"
#include "claudepane.hh"
#include "ollamapane.hh"
#include "report.hh"
#include "welcome.hh"
#include "cmdpalette.hh"
#include "colorpick.hh"
#include "calc.hh"
#include "gitops.hh"
#include "appspane.hh"
#include "syntaxtheme.hh"
#include "tagedit.hh"
#include "dircompare.hh"
#include "diffview.hh"
#include "tray.hh"
#include "taskbar.hh"
#include "notes.hh"
#include "palette.hh"
#include <sys/xattr.h>
#include <cerrno>
#include "mpris.hh"
#include "settingsui.hh"
#include "dlgframe.hh"
#include <glib/gstdio.h>

#include "buttonbar.hh"
#include "buttoncfg.hh"
#include "debuglog.hh"
#include "buttoned.hh"
#include "filetypes.hh"
#include "ftedit.hh"
#include "fileops.hh"
#include "filepanel.hh"
#include "lister.hh"
#include "state.hh"
#include "imageview.hh"
#include "speech.hh"
#include "listen.hh"
#include "mpvview.hh"
#include "playercolors.hh"
#include "batchrename.hh"
#include "perms.hh"
#include "findfiles.hh"
#include "ytview.hh"
#include "connections.hh"
#include "mdview.hh"
#include "webview.hh"
#include "undo.hh"
#include "preview.hh"
#include "termpane.hh"
#include "termwin.hh"
#include "textedit.hh"
#include "winsize.hh"
#include "shellcmd.hh"

#include <array>
#include <initializer_list>
#include <map>
#include <cstdio>
#include <sys/utsname.h>
#include <unistd.h>
#include <clocale>
#include <cstring>
#include <deque>
#include <algorithm>
#include <cmath>
#include <memory>
#include <set>
#include <sstream>
#include <string>

namespace {

struct State {
    std::array<std::unique_ptr<Lister>, 2> lister;
    std::array<std::string, 2> start;
    std::array<bool, 2> start_given{false, false};   // directory passed on the command line
    std::unique_ptr<ButtonBar> bar, path_bar, media_bar;
    GtkWidget *media_scroll = nullptr;     // the column of mounted media (hidden when nothing is mounted)
    int active = 0;

    GtkWidget *win = nullptr, *paned = nullptr, *settings = nullptr;
    GtkWidget *status_label = nullptr;     // bottom bar: clock, disk, RAM, bank
    GtkEventController *button_keys = nullptr;   // shortcuts of the buttons (rebuilt with the bar)
    std::set<std::string> user_keys;             // their accelerators: built-in keys step aside
    // button bar: `base_banks` is what the built-in set provides,
    // `buttons` the user's own changes on top of it (buttons.conf)
    std::vector<std::vector<ButtonSpec>> base_banks;
    std::vector<ButtonSpec> base_path;     // the column of path buttons (first column)
    std::vector<std::string> running;      // names of the commands started from buttons that are still running
    int bar_rows = 2, bar_cols = 6;        // size of the imported / built-in bar
    std::string terminal;
    bcfg::Config buttons;
    std::vector<ftypes::Rule> rules;       // file types: row colours and openers (filetypes.conf)
    ostate::Data saved;          // what state.conf held at startup (+ the "remember" switch)
    bool restored = false;
};
State g_state;
bool g_quitting = false;                 // Quit (not Close to tray): the window really closes
void quit_opusfm();
void update_tray_icon();

FilePanel &active_panel() { return g_state.lister[g_state.active]->current(); }
FilePanel &other_panel()  { return g_state.lister[1 - g_state.active]->current(); }

// The preview in a lister is a tab of the other lister (pk "@preview"); it follows the cursor of the lister
// whose current tab is not the preview.
constexpr const char *kPreviewPk = "@preview";
constexpr const char *kSettingsPk = "@settings";   // Settings in a tab of the lister (settings_tab)
void show_settings_page(const char *page, int width = 0, int height = 0);   // 0 = the size of Settings
GtkWidget *settings_tab(FilePanel *p);

double user_ratio();   // the ratio of the listers the user set (below)

void mark_active(Lister *which) {
    for (int i = 0; i < 2; ++i) {
        bool on = g_state.lister[i].get() == which;
        g_state.lister[i]->set_active(on);
        if (on) g_state.active = i;
    }
}

// Set while a button of the path column runs: its place opens in a tab of its own, or the tab that shows it already
// is selected (one tab per place). 1 = the folder itself, 2 = also a folder inside it (a disk, a connection).
int g_place_tab = 0;
struct PlaceTab {
    int old;
    explicit PlaceTab(int mode) : old(g_place_tab) { g_place_tab = g_state.buttons.place_tab == "0" ? 0 : mode; }
    ~PlaceTab() { g_place_tab = old; }
};

// `dir` in lister `i`: the tab that shows it, otherwise a new tab.
void open_place_tab(int i, GFile *dir, bool inside) {
    Lister &L = *g_state.lister[i];
    if (L.select_dir_tab(dir, inside)) {
        // a tab that was open before the medium was there (a CD, a USB stick, a server) shows an empty list: read it again
        FilePanel &p = L.current();
        if (!p.is_chat() && !p.is_loading()) {
            bool empty = true;
            for (GFileInfo *i : p.entries()) {
                empty = false;
                g_object_unref(i);
            }
            if (empty) p.reload();
        }
        L.grab_list_focus();
    }
    else L.new_tab(dir);
}

// What a module hands over (a torrent, a received file, a cloned repository, the folder of a terminal) is shown in
// lister `o` without taking the place of the folder shown there now: the tab that shows that folder already, else a
// new tab. A folder is opened (open_dir) or a file is selected in its folder.
void show_in_lister(Lister &o, const std::string &path, bool open_dir) {
    GFile *f = g_file_new_for_path(path.c_str());
    if (open_dir) {
        o.new_tab(f);
    } else if (GFile *dir = g_file_get_parent(f)) {
        o.new_tab(dir);
        o.current().reveal(f);
        g_object_unref(dir);
    }
    g_object_unref(f);
}

void goto_path(FilePanel &p, const char *path) {
    if (!path) path = g_get_home_dir();
    GFile *f = g_file_new_for_path(path);
    if (g_place_tab) {
        for (int i = 0; i < 2; ++i)
            if (g_state.lister[i] && &g_state.lister[i]->current() == &p) {
                // the root "/" counts only as itself, otherwise every folder would be "inside" it
                open_place_tab(i, f, g_place_tab == 2 && std::strcmp(path, "/") != 0);
                g_object_unref(f);
                return;
            }
    }
    // a folder already open in another tab of this lister: that tab is chosen, the folder is never open twice
    for (int i = 0; i < 2; ++i)
        if (g_state.lister[i] && &g_state.lister[i]->current() == &p && g_state.lister[i]->select_dir_tab(f, false)) {
            g_state.lister[i]->grab_list_focus();
            g_object_unref(f);
            return;
        }
    // a module (Tox, Torrents, Claude …) is never replaced by a folder: the folder opens in a new tab beside it
    // (Settings → General → Window: "replace" keeps the old way)
    if (p.is_chat() && g_state.buttons.module_path != "replace") {
        for (int i = 0; i < 2; ++i)
            if (g_state.lister[i] && &g_state.lister[i]->current() == &p) {
                g_state.lister[i]->new_tab(f);
                g_object_unref(f);
                return;
            }
    }
    p.set_directory(f);
    g_object_unref(f);
}

void refocus() { g_state.lister[g_state.active]->grab_list_focus(); }

// ---- file operations: `src` is where the selection is, `dst` the target panel
bool archive_blocks(FilePanel &p, const char *what) {
    if (!p.in_archive()) return false;
    fileops::show_message(p.window(), "Archive is read-only",
                          std::string("You can copy files out of an archive, but ") + what + " inside it is not supported.");
    return true;
}

// After an operation: a panel whose folder did not change is not touched at all; a changed local folder is updated
// by its file monitor (rows disappear / appear in place, the list does not jump); a folder without a working monitor
// (network, archive) is read again.
// After an operation in a folder: a folder without live updates is read again. Servers (gvfs) and folders on file
// systems the kernel does not report changes of (FUSE: gvfs's own /run/user/…/gvfs, AVFS archives, sshfs; network
// file systems) would show the old names until a reload.
bool unwatched_dir(GFile *d) {
    if (!g_file_is_native(d)) return true;
    GFileInfo *fi = g_file_query_filesystem_info(d, G_FILE_ATTRIBUTE_FILESYSTEM_TYPE, nullptr, nullptr);
    if (!fi) return false;
    std::string t = g_file_info_get_attribute_string(fi, G_FILE_ATTRIBUTE_FILESYSTEM_TYPE) ?: "";
    g_object_unref(fi);
    return t.rfind("fuse", 0) == 0 || t == "nfs" || t == "nfs4" || t == "cifs" || t == "smb3" || t == "smbfs" || t == "9p";
}

void touched(FilePanel *p) {
    GFile *d = p ? p->current_dir() : nullptr;
    if (d && unwatched_dir(d)) p->reload();
}

shellcmd::Env make_env();

void op_run(fileops::Kind kind, FilePanel &src, FilePanel &dst) {
    using fileops::Kind;
    // Tox chat tabs: Copy into a chat sends the files to the contact; nothing else goes in or out of a chat.
    // F8 / Delete in a GitHub or Torrents tab: deletes the repository / removes the torrent (each asks first)
    if (src.is_chat() && (kind == Kind::Delete || kind == Kind::Trash)) {
        if (githubpane::is_github(src.chat_pk())) {
            githubpane::delete_selected(&src);
            return;
        }
        if (torrentpane::is_torrents(src.chat_pk())) {
            torrentpane::remove_selected(&src);
            return;
        }
    }
    if (dst.is_chat() && githubpane::is_github(dst.chat_pk()) && (kind == Kind::Copy || kind == Kind::Move)) {
        fileops::show_message(src.window(), "GitHub", "Nothing can be copied into the GitHub tab: Enter clones a repository "
                                                      "into the folder of the other lister.");
        return;
    }
    // a terminal tab: Copy writes the full paths of the files on its command line (also from the terminal itself)
    if (kind == Kind::Copy && src.is_chat() && termpane::is_term(src.chat_pk()) && !dst.is_chat()) {
        op_run(kind, dst, src);
        return;
    }
    if (dst.is_chat() && kind == Kind::Copy && !src.is_chat()) {
        std::vector<std::string> paths;
        for (GFile *f : src.selected_files()) {
            if (char *p = g_file_get_path(f)) { paths.push_back(p); g_free(p); }
            g_object_unref(f);
        }
        if (paths.empty() && (appspane::is_apps(dst.chat_pk()) || torrentpane::is_torrents(dst.chat_pk()) ||
                              claudepane::is_claude(dst.chat_pk()) || ollamapane::is_ollama(dst.chat_pk()) ||
                              termpane::is_term(dst.chat_pk())))
            // the file under the cursor will do too
            if (GFile *f = src.cursor_file()) {
                if (char *p = g_file_get_path(f)) { paths.push_back(p); g_free(p); }
                g_object_unref(f);
            }
        if (paths.empty()) fileops::show_message(src.window(), "Nothing selected", "Select the files first.");
        else if (appspane::is_apps(dst.chat_pk())) appspane::open_files(&dst, paths, src.window());   // "open with"
        else if (torrentpane::is_torrents(dst.chat_pk())) torrentpane::add_files(&dst, paths, src.window());
        else if (claudepane::is_claude(dst.chat_pk())) claudepane::add_files(&dst, paths, src.window());
        else if (ollamapane::is_ollama(dst.chat_pk())) ollamapane::add_files(&dst, paths, src.window());
        else if (termpane::is_term(dst.chat_pk())) termpane::insert(&dst, paths);
        else toxpane::send_files(&dst, paths, src.window());
        refocus();
        return;
    }
    if (src.is_chat() || (dst.is_chat() && kind != Kind::Delete && kind != Kind::Trash)) {
        fileops::show_message(src.window(), "This tab",
                              "Only Copy (F5) works with this tab: it sends the selected files of the other lister\n"
                              "(to the contact of a chat, into the application under the cursor of the Apps tab,\n"
                              ".torrent files into the Torrents tab, or their paths into a terminal).");
        return;
    }
    if (kind != Kind::Copy && archive_blocks(src, kind == Kind::Move ? "moving" : "deleting")) return;
    if (kind != Kind::Delete && kind != Kind::Trash && archive_blocks(dst, "copying files into it")) return;
    // Copy Back / Move Back take the files of the other lister: only what is selected there (its cursor is not seen)
    auto files = src.selected_files(&src == &active_panel());
    if (files.empty()) {
        fileops::show_message(src.window(), "Nothing selected", "Select one or more entries first.");
        return;
    }
    if (char *sd = src.current_dir() ? g_file_get_path(src.current_dir()) : nullptr) {   // an audio CD: into FLAC, MP3 …
        std::string sdir = sd;
        g_free(sd);
        if (kind == Kind::Copy && audiocd::is_cd(sdir)) {
            char *dd = dst.current_dir() ? g_file_get_path(dst.current_dir()) : nullptr;
            std::string to = dd ? dd : "";
            g_free(dd);
            std::vector<std::string> tracks;
            for (GFile *f : files) {
                if (char *p = g_file_get_path(f)) { tracks.push_back(p); g_free(p); }
                g_object_unref(f);
            }
            if (to.empty() || audiocd::is_cd(to))
                fileops::show_message(src.window(), "Nothing to copy into", "Open a folder in the other lister first.");
            else
                audiocd::copy(make_env(), tracks, to, src.window());
            return;
        }
    }
    FilePanel *sp = &src, *dp = &dst;
    fileops::start(kind, std::move(files), dst.current_dir(), src.window(), [kind, sp, dp] {
        // Copy: only the target changed. Move: both. Delete / Trash: only the source (no target).
        if (kind == Kind::Copy || kind == Kind::Move) {
            if (dp != sp) dp->reload();
        }
        // Move / Delete / Trash: the source is read again (the folder monitor does not always tell, and the Git
        // letters change too); a panel of the other lister showing the same folder as well.
        if (kind != Kind::Copy) {
            sp->reload();
            GFile *sd = sp->current_dir();
            for (int i = 0; i < 2; ++i) {
                if (!g_state.lister[i]) continue;
                FilePanel &p = g_state.lister[i]->current();
                if (&p != sp && &p != dp && sd && p.current_dir() && g_file_equal(sd, p.current_dir())) p.reload();
            }
        }
        refocus();
    });
}

// Make symbolic link: for every selected entry a link with the same name in the directory of the other panel,
// pointing to the entry (absolute path). Asks first; existing names are not overwritten (listed afterwards).
// Compare: the folders of the two listers (by name, this level only). Selected afterwards: what is only on one side,
// and of the files on both sides the newer one; when only the size differs (the same time), both.
void update_status_bar();
void toggle_path_names();                // path buttons: folder names <-> labels
void open_module(const std::string &pk, const std::function<bool(const std::string &)> &same);   // one tab each
void show_key_sign(const std::string &keys, const std::string &what);   // Settings: show the keys pressed
void open_palette();                     // the command palette (Ctrl+Shift+P)
std::vector<ButtonSpec> media_specs();   // the buttons of the mounted media (the path column)
extern GtkWidget *g_win_overlay;          // the window's overlay (key_sign_overlay)

void compare_dirs() {
    FilePanel &L = g_state.lister[0]->current(), &R = g_state.lister[1]->current();
    if (L.is_chat() || R.is_chat()) {
        fileops::show_message(L.window(), "Compare", "Open a folder in both listers (not a chat).");
        return;
    }
    if (L.is_loading() || R.is_loading()) {
        fileops::show_message(L.window(), "Compare", "A folder is still being read. Try again in a moment.");
        return;
    }
    char *lp = L.current_dir() ? g_file_get_path(L.current_dir()) : nullptr;
    char *rp = R.current_dir() ? g_file_get_path(R.current_dir()) : nullptr;
    std::string left = lp ? lp : "", right = rp ? rp : "";
    g_free(lp);
    g_free(rp);
    if (left.empty() || right.empty() || left == right) {
        fileops::show_message(L.window(), "Compare", left == right && !left.empty() ? "Both listers show the same folder."
                                                                                    : "These folders cannot be compared.");
        return;
    }
    auto names = [](FilePanel &p) {                        // the entries shown at the top (hidden ones as the lister shows)
        std::vector<std::string> v;
        for (GFileInfo *i : p.entries()) {
            if (const char *n = g_file_info_get_name(i)) v.push_back(n);
            g_object_unref(i);
        }
        return v;
    };
    g_state.running.push_back("compare");             // the bottom bar shows "Running: compare" meanwhile
    update_status_bar();
    dircompare::run(left, right, names(L), names(R), [left, right](const dircompare::Result &r) {
        FilePanel &L2 = g_state.lister[0]->current(), &R2 = g_state.lister[1]->current();
        auto path_of = [](FilePanel &p) {
            char *c = p.current_dir() && !p.is_chat() ? g_file_get_path(p.current_dir()) : nullptr;
            std::string s = c ? c : "";
            g_free(c);
            return s;
        };
        auto &run = g_state.running;
        auto it = std::find(run.begin(), run.end(), std::string("compare"));
        if (it != run.end()) run.erase(it);
        update_status_bar();
        if (path_of(L2) != left || path_of(R2) != right) return;   // the user went elsewhere meanwhile
        L2.select_names(r.left);
        R2.select_names(r.right);
        if (r.left.empty() && r.right.empty()) {
            fileops::show_message(L2.window(), "Compare", "Both folders have the same files, the subfolders too (by name, time and size).\n"
                                  + std::to_string(r.folders) + " subfolder(s) compared.");
            return;
        }
        auto line = [](const char *side, int only, int newer) {
            return std::string(side) + ": " + std::to_string(only) + " only here, " + std::to_string(newer) + " newer";
        };
        std::string msg = line("Left", r.only_l, r.newer_l) + "\n" + line("Right", r.only_r, r.newer_r);
        if (r.size_only) msg += "\n" + std::to_string(r.size_only) + " with the same time but another size (selected on both sides)";
        msg += "\n(counted in all " + std::to_string(r.folders) + " subfolder(s) too)";
        msg += "\n\nSelected: what is new or newer on that side; a folder when something inside it is.\n"
               "Copy (F5) takes it over to the other side.";
        fileops::show_message(L2.window(), "Compare", msg);
    });
}

void op_symlink(FilePanel &src, FilePanel &dst) {
    if (archive_blocks(dst, "creating links")) return;
    auto files = src.selected_files();
    if (files.empty()) {
        fileops::show_message(src.window(), "Nothing selected", "Select one or more entries first.");
        return;
    }
    auto items = std::make_shared<std::vector<GFile *>>(std::move(files));
    GFile *dir = G_FILE(g_object_ref(dst.current_dir()));
    char *dpath = g_file_get_path(dir);
    std::string q = "Create " + std::to_string(items->size()) + (items->size() == 1 ? " link" : " links") +
                    " in " + (dpath ? dpath : "the other panel") + "?";
    g_free(dpath);
    FilePanel *sp = &src, *dp = &dst;
    fileops::ask(src.window(), "Make symbolic link", q, {"Cancel", "Create"}, 0, 1, [items, dir, sp, dp](int r) {
        std::string errors;
        if (r == 1) {
            for (GFile *f : *items) {
                char *target = g_file_get_path(f);
                char *name = g_file_get_basename(f);
                GFile *link = g_file_get_child(dir, name ? name : "link");
                GError *err = nullptr;
                if (!target) {
                    errors += std::string(name ? name : "?") + ": not a local file\n";
                } else if (g_file_query_file_type(link, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, nullptr) != G_FILE_TYPE_UNKNOWN) {
                    errors += std::string(name ? name : "?") + ": already exists\n";
                } else if (!g_file_make_symbolic_link(link, target, nullptr, &err)) {
                    errors += std::string(name ? name : "?") + ": " + (err ? err->message : "failed") + "\n";
                }
                if (err) g_error_free(err);
                g_object_unref(link);
                g_free(name);
                g_free(target);
            }
            dp->reload();                    // the links are in the target only
        }
        for (GFile *f : *items) g_object_unref(f);
        g_object_unref(dir);
        if (!errors.empty()) fileops::show_message(sp->window(), "Some links were not created", errors);
        else refocus();
    });
}

// Copy As: every selected entry is copied to the other panel under a name asked for (one question after another).
void copy_as_next(std::shared_ptr<std::vector<GFile *>> items, size_t idx, FilePanel *sp, FilePanel *dp, fileops::Kind kind,
                  std::shared_ptr<fileops::NameOps> ops) {
    if (idx >= items->size()) {
        for (GFile *f : *items) g_object_unref(f);
        return;
    }
    char *base = g_file_get_basename((*items)[idx]);
    std::string initial = base ? base : "";
    g_free(base);
    std::string prompt = std::string(kind == fileops::Kind::Move ? "Move as (" : "Copy as (") + std::to_string(idx + 1) + " of " + std::to_string(items->size()) + "):";
    fileops::prompt_text(sp->window(), kind == fileops::Kind::Move ? "Move as" : "Copy as", prompt.c_str(), initial.c_str(),
        [items, idx, sp, dp, kind, ops](const std::string &name) {
            fileops::copy_as((*items)[idx], name, dp->current_dir(), sp->window(), [items, idx, sp, dp, kind, ops] {
                if (dp != sp) dp->reload();
                else touched(dp);                    // the same folder (a duplicate): the monitor shows it
                if (kind == fileops::Kind::Move && dp != sp) touched(sp);
                refocus();
                copy_as_next(items, idx + 1, sp, dp, kind, ops);
            }, kind);
        }, false, "", ops);
}

void op_copy_as(FilePanel &src, FilePanel &dst, fileops::Kind kind = fileops::Kind::Copy) {
    if (archive_blocks(dst, "copying files into it")) return;
    if (kind == fileops::Kind::Move && archive_blocks(src, "moving")) return;
    auto files = src.selected_files();
    if (files.empty()) {
        fileops::show_message(src.window(), "Nothing selected", "Select one or more entries first.");
        return;
    }
    auto ops = files.size() > 1 ? std::make_shared<fileops::NameOps>() : nullptr;   // abc / ABC … stay on for the row
    copy_as_next(std::make_shared<std::vector<GFile *>>(std::move(files)), 0, &src, &dst, kind, ops);
}

// New file: asks for the name, creates it empty in the folder of the lister, puts the cursor on it; edit = then F4.
void op_new_file(FilePanel &p, bool edit) {
    if (p.is_chat() || !p.current_dir()) return;
    if (archive_blocks(p, "creating files")) return;
    GFile *dir = G_FILE(g_object_ref(p.current_dir()));
    FilePanel *pp = &p;
    fileops::prompt_text(p.window(), "New file", "Name of the new file:", "", [dir, pp, edit](const std::string &name) {
        if (!name.empty()) {
            GFile *f = g_file_get_child(dir, name.c_str());
            GError *err = nullptr;
            GFileOutputStream *os = g_file_create(f, G_FILE_CREATE_NONE, nullptr, &err);
            if (!os) {
                fileops::show_message(pp->window(), "New file", std::string("Cannot create ") + name + ": " +
                                                                 (err ? err->message : "?"));
            } else {
                g_output_stream_close(G_OUTPUT_STREAM(os), nullptr, nullptr);
                g_object_unref(os);
                gchar *u = g_file_get_uri(f);
                undo::push({undo::Type::NewFile, {{"", u}}});   // Ctrl+Z: to the trash while it is empty
                g_free(u);
                pp->reveal(f);                       // the cursor on the new file
                char *path = g_file_get_path(f);
                if (edit && path) textedit::open(pp->window(), path, true);
                g_free(path);
            }
            if (err) g_error_free(err);
            g_object_unref(f);
        }
        g_object_unref(dir);
    });
}

// Undo (Ctrl+Z): the last of the 3 remembered file operations back; both listers are read again.
void op_undo() {
    undo::run(active_panel().window(), [] {
        for (int i = 0; i < 2; ++i)
            if (g_state.lister[i]) touched(&g_state.lister[i]->current());
    });
}

void op_mkdir(FilePanel &p) {
    if (archive_blocks(p, "creating directories")) return;
    FilePanel *pp = &p;
    fileops::make_directory(p.current_dir(), p.window(), [pp] { touched(pp); refocus(); }); }   // servers: read again

void op_rename(FilePanel &p) {
    if (p.is_chat() && githubpane::is_github(p.chat_pk())) {     // F2 in the GitHub tab: the description
        githubpane::describe_selected(&p);
        return;
    }
    if (archive_blocks(p, "renaming")) return;
    auto files = p.selected_files();
    if (files.size() == 1)
        fileops::rename_file(files[0], p.window(), [pp = &p](const std::string &name) {
            touched(pp);                                 // servers: read again
            pp->follow_name(name);                       // the cursor onto the renamed entry, wherever it is sorted to
            refocus();
        });
    else if (files.size() > 1)                       // several: one after another (the batch rename: Shift+F6)
        fileops::rename_files(files, p.window(), [pp = &p](const std::string &name) {
            touched(pp);
            pp->follow_name(name);
            refocus();
        });
    else
        fileops::show_message(p.window(), "Rename", "Select an entry to rename.");
    for (GFile *f : files) g_object_unref(f);
}

void swap_directories() {
    GFile *a = G_FILE(g_object_ref(active_panel().current_dir()));
    GFile *b = G_FILE(g_object_ref(other_panel().current_dir()));
    active_panel().set_directory(b);
    other_panel().set_directory(a);
    g_object_unref(a);
    g_object_unref(b);
}

// A button whose left click acts on the active panel and right click on the
// other one.
ButtonSpec both(const char *label, const char *fg, const char *bg,
                std::function<void(FilePanel &)> fn) {
    ButtonSpec b;
    b.label = label;
    b.fg = fg;
    b.bg = bg;
    b.tooltip = "Left click: active panel   Right click: other panel";
    b.on_left  = [fn] { fn(active_panel()); };
    b.on_right = [fn] { fn(other_panel()); };
    return b;
}

// Like both(), but the function also gets the target panel:
// left click = active -> other, right click = other -> active.
ButtonSpec ops_btn(const char *label, const char *fg, const char *bg, const char *tip,
                   std::function<void(FilePanel &, FilePanel &)> fn) {
    ButtonSpec b;
    b.label = label;
    b.fg = fg;
    b.bg = bg;
    b.tooltip = std::string(tip) + "\nRight click: the other way round (other panel -> active)";
    b.on_left  = [fn] { fn(active_panel(), other_panel()); };
    b.on_right = [fn] { fn(other_panel(), active_panel()); };
    return b;
}

// First column of the built-in set: go to a place (left click: active panel, right click: the other one).
std::vector<ButtonSpec> default_path_buttons(int rows) {
    std::vector<ButtonSpec> v(rows);
    auto add = [&](int i, const char *label, std::function<std::string()> dir) {
        if (i >= rows) return;
        ButtonSpec b;
        b.label = label;
        b.tooltip = std::string(label) + "\nRight click: in the other panel";
        b.on_left = [dir] { goto_path(active_panel(), dir().c_str()); };
        b.on_right = [dir] { goto_path(other_panel(), dir().c_str()); };
        v[i] = b;
    };
    int i = 0;
    add(i++, "/", [] { return std::string("/"); });
    add(i++, "$HOME", [] { return std::string(g_get_home_dir()); });
    add(i++, "/tmp", [] { return std::string("/tmp"); });
    add(i++, "/media", [] { return std::string("/media"); });
    add(i++, "Docs", [] { const char *d = g_get_user_special_dir(G_USER_DIRECTORY_DOCUMENTS); return std::string(d ? d : g_get_home_dir()); });
    add(i++, "Downl.", [] { const char *d = g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD); return std::string(d ? d : g_get_home_dir()); });
    return v;
}

std::vector<std::vector<ButtonSpec>> build_buttons() {
    auto bank_switch = [](const char *label) {
        ButtonSpec b;
        b.label = label;
        b.fg = "#ffffff";
        b.bg = "#6a4c93";
        b.tooltip = "Switch button bank";
        b.on_left = b.on_right = [] { if (g_state.bar) g_state.bar->next_bank(); };
        return b;
    };

    using fileops::Kind;

    // Bank 1: file operations + basic navigation
    std::vector<ButtonSpec> b1(12);
    b1[0] = ops_btn("Copy F5",   "#ffffff", "#1c71d8", "Copy selection to the other panel",
                    [](FilePanel &s, FilePanel &d) { op_run(Kind::Copy, s, d); });
    b1[1] = ops_btn("Move F6",   "#ffffff", "#1a5fb4", "Move selection to the other panel",
                    [](FilePanel &s, FilePanel &d) { op_run(Kind::Move, s, d); });
    b1[2] = ops_btn("MkDir F7",  "#000000", "#f5c211", "Create a directory",
                    [](FilePanel &s, FilePanel &) { op_mkdir(s); });
    b1[3] = ops_btn("Rename F2", "#000000", "#f5c211", "Rename the selected entry",
                    [](FilePanel &s, FilePanel &) { op_rename(s); });
    b1[4] = ops_btn("Delete F8", "#ffffff", "#c01c28", "Delete permanently (asks first)",
                    [](FilePanel &s, FilePanel &d) { op_run(Kind::Delete, s, d); });
    b1[5] = ops_btn("Trash Del", "#ffffff", "#a51d2d", "Move to trash (asks first)",
                    [](FilePanel &s, FilePanel &d) { op_run(Kind::Trash, s, d); });

    b1[6]  = both("Up",     "#ffffff", "#26a269", [](FilePanel &p) { p.go_up(); });
    b1[7]  = both("Hidden", "",        "",        [](FilePanel &p) { p.toggle_hidden(); });
    b1[8]  = both("Reload", "",        "",        [](FilePanel &p) { p.reload(); });

    ButtonSpec mirror;
    mirror.label = "Mirror";
    mirror.tooltip = "Left: other panel shows this directory   Right: the opposite";
    mirror.fg = "#ffffff"; mirror.bg = "#c64600";
    mirror.on_left  = [] { other_panel().set_directory(active_panel().current_dir()); };
    mirror.on_right = [] { active_panel().set_directory(other_panel().current_dir()); };
    mirror.right_title = "Show the other panel's folder here";
    b1[9] = mirror;

    ButtonSpec swap;
    swap.label = "Swap";
    swap.tooltip = "Swap the directories of both panels";
    swap.fg = "#ffffff"; swap.bg = "#c64600";
    swap.on_left = swap.on_right = swap_directories;
    b1[10] = swap;
    b1[11] = bank_switch("Bank 2 ▸");

    // Bank 2: places
    std::vector<ButtonSpec> b2(12);
    b2[0] = both("Home", "#ffffff", "#26a269", [](FilePanel &p) { goto_path(p, g_get_home_dir()); });
    b2[1] = both("/",    "",        "",        [](FilePanel &p) { goto_path(p, "/"); });
    b2[2] = both("/tmp", "",        "",        [](FilePanel &p) { goto_path(p, "/tmp"); });
    struct { const char *label; GUserDirectory dir; const char *bg; } dirs[] = {
        {"Documents", G_USER_DIRECTORY_DOCUMENTS, "#1c71d8"},
        {"Downloads", G_USER_DIRECTORY_DOWNLOAD,  "#1a5fb4"},
        {"Desktop",   G_USER_DIRECTORY_DESKTOP,   "#26a269"},
        {"Pictures",  G_USER_DIRECTORY_PICTURES,  "#e5a50a"},
        {"Music",     G_USER_DIRECTORY_MUSIC,     "#9141ac"},
        {"Videos",    G_USER_DIRECTORY_VIDEOS,    "#c01c28"},
    };
    int i = 3;
    for (const auto &d : dirs) {
        GUserDirectory ud = d.dir;
        b2[i++] = both(d.label, "#ffffff", d.bg,
                       [ud](FilePanel &p) { goto_path(p, g_get_user_special_dir(ud)); });
    }
    b2[11] = bank_switch("◂ Bank 1");

    return {b1, b2};
}

// Config files used to end in .ini; they are .conf now. Rename the old ones once.
void migrate_ini_to_conf() {
    gchar *dir = g_build_filename(g_get_user_config_dir(), "opusfm", nullptr);
    for (const char *base : {"state", "buttons", "filetypes", "connections"}) {
        gchar *from_name = g_strconcat(base, ".ini", nullptr);
        gchar *to_name = g_strconcat(base, ".conf", nullptr);
        gchar *from = g_build_filename(dir, from_name, nullptr);
        gchar *to = g_build_filename(dir, to_name, nullptr);
        if (g_file_test(from, G_FILE_TEST_EXISTS) && !g_file_test(to, G_FILE_TEST_EXISTS)) g_rename(from, to);
        g_free(from_name);
        g_free(to_name);
        g_free(from);
        g_free(to);
    }
    g_free(dir);
}

// A root instance started from the user's OpusFM (OPUSFM_SEED_DIR) copies the user's settings
// on its very first start; afterwards it keeps its own copy in root's config directory.
// As root (started for the user: OPUSFM_SEED_DIR = the user's ~/.config/opusfm) GTK reads root's own settings,
// which usually do not exist: tiny default letters in the windows and dialogs, other icons and cursor. The user's
// ~/.config/gtk-4.0/settings.ini gives them, read at every start (a change of the user's reaches root too).
void use_user_gtk_settings() {
    const char *seed = g_getenv("OPUSFM_SEED_DIR");
    if (!seed || !*seed) return;
    gchar *cfg = g_path_get_dirname(seed);                     // the user's ~/.config
    gchar *ini = g_build_filename(cfg, "gtk-4.0", "settings.ini", nullptr);
    GKeyFile *kf = g_key_file_new();
    if (g_key_file_load_from_file(kf, ini, G_KEY_FILE_NONE, nullptr)) {
        GtkSettings *st = gtk_settings_get_default();
        for (const char *key : {"gtk-font-name", "gtk-icon-theme-name", "gtk-cursor-theme-name"}) {
            gchar *v = g_key_file_get_string(kf, "Settings", key, nullptr);
            if (v && *v && st) g_object_set(st, key, v, nullptr);
            g_free(v);
        }
        GError *e = nullptr;
        int size = g_key_file_get_integer(kf, "Settings", "gtk-cursor-theme-size", &e);
        if (!e && size > 0 && st) g_object_set(st, "gtk-cursor-theme-size", size, nullptr);
        if (e) g_error_free(e);
    }
    g_key_file_free(kf);
    g_free(ini);
    g_free(cfg);
}

void seed_config_from_user() {
    const char *seed = g_getenv("OPUSFM_SEED_DIR");
    if (!seed || !*seed) return;
    gchar *new_dir = g_build_filename(g_get_user_config_dir(), "opusfm", nullptr);
    gchar *mark = g_build_filename(new_dir, ".seeded", nullptr);
    // Same directory (HOME kept by sudo) or already taken over once: nothing to do.
    if (g_strcmp0(seed, new_dir) != 0 && !g_file_test(mark, G_FILE_TEST_EXISTS)) {
        g_mkdir_with_parents(new_dir, 0700);
        for (const char *base : {"state", "buttons", "paths", "filetypes"}) {
            gchar *name = g_strconcat(base, ".conf", nullptr);
            gchar *oldname = g_strconcat(base, ".ini", nullptr);
            gchar *from = g_build_filename(seed, name, nullptr);
            gchar *from_old = g_build_filename(seed, oldname, nullptr);
            gchar *to = g_build_filename(new_dir, name, nullptr);
            gchar *data = nullptr;
            gsize len = 0;
            if (g_file_get_contents(from, &data, &len, nullptr) || g_file_get_contents(from_old, &data, &len, nullptr))
                g_file_set_contents(to, data, static_cast<gssize>(len), nullptr);
            g_free(name);
            g_free(oldname);
            g_free(from_old);
            g_free(data);
            g_free(from);
            g_free(to);
        }
        g_file_set_contents(mark, "", 0, nullptr);
    }
    g_free(mark);
    g_free(new_dir);
}

// ---- remembered state (~/.config/opusfm/state.conf) ------------------------

ostate::Data collect_state() {
    ostate::Data d = g_state.saved;               // keeps the "remember" switch and fallbacks
    if (!d.remember || !g_state.win) return d;

    int w = 0, h = 0;
    gtk_window_get_default_size(GTK_WINDOW(g_state.win), &w, &h);   // size of the unmaximized window
    if (w > 0 && h > 0) { d.width = w; d.height = h; }
    d.maximized = gtk_window_is_maximized(GTK_WINDOW(g_state.win));

    // the ratio the user set (a drag of the divider), not where GTK pushed the divider for a moment (a wide tab
    // like Settings, a narrow window)
    d.ratio = user_ratio();

    d.active = g_state.active;
    d.bank = g_state.bar ? g_state.bar->current_bank() : 0;
    d.sort = Lister::default_sort_;
    for (int i = 0; i < 2; ++i) {
        ostate::Side &s = d.side[i];
        s = ostate::Side{};
        int k = 0, cur = g_state.lister[i]->current_index();
        for (const auto &t : g_state.lister[i]->tab_infos()) {
            if (t.path == std::string("tox://") + kSettingsPk) {   // the Settings tab is not kept for the next start
                if (k < cur) --cur;
                ++k;
                continue;
            }
            ++k;
            s.tabs.push_back(t.path);
            s.hidden.push_back(t.hidden ? 1 : 0);
            s.tab_columns.push_back(t.cols);
            s.tab_sort.push_back(t.sort);
        }
        s.current = std::clamp(cur, 0, std::max(0, static_cast<int>(s.tabs.size()) - 1));
        s.columns = g_state.lister[i]->column_widths();
    }
    return d;
}

bool save_state(std::string *error = nullptr) {
    ostate::Data d = collect_state();
    g_state.saved = d;
    return ostate::save(d, error);
}

// Dark mode (Settings → General → Window): on (the default) OpusFM is dark also on a light desktop (XFCE …):
// GTK's own Adwaita theme in its dark variant, whatever theme the desktop gives; off: the desktop's theme again.
void apply_dark_mode(bool dark) {
    GtkSettings *st = gtk_settings_get_default();
    if (!st) return;
    static bool saved = false;
    static gchar *theme0 = nullptr;
    static gboolean prefer0 = FALSE;
    static int scheme0 = 0;
    const bool has_scheme = g_object_class_find_property(G_OBJECT_GET_CLASS(st), "gtk-interface-color-scheme");
    if (!saved) {                                      // what the desktop gave, for turning it off again
        saved = true;
        g_object_get(st, "gtk-theme-name", &theme0, "gtk-application-prefer-dark-theme", &prefer0, nullptr);
        if (has_scheme) g_object_get(st, "gtk-interface-color-scheme", &scheme0, nullptr);
    }
    if (dark) {
        g_object_set(st, "gtk-theme-name", "Adwaita", "gtk-application-prefer-dark-theme", TRUE, nullptr);
        if (has_scheme) g_object_set(st, "gtk-interface-color-scheme", 2, nullptr);   // GTK_INTERFACE_COLOR_SCHEME_DARK
    } else {
        g_object_set(st, "gtk-theme-name", theme0, "gtk-application-prefer-dark-theme", prefer0, nullptr);
        if (has_scheme) g_object_set(st, "gtk-interface-color-scheme", scheme0, nullptr);
    }
}

// Where the docked player and the bar of a Tox call stand (Settings → Player), always both in one place: above the
// buttons (under the listers: call, player) or at the very bottom (under the bottom bar, one strip with it).
struct DockPlace { GtkWidget *bottom = nullptr; GtkWidget *vbox = nullptr, *above_after = nullptr, *strip = nullptr, *host = nullptr, *call = nullptr,
                   *tasks = nullptr; };
DockPlace g_dock_place;

// The gap over the buttons: 6 px with the 2 px of .button-area; under a docked player or minimised jobs the 3 px the buttons have between them.
void dock_gap() {
    DockPlace &d = g_dock_place;
    if (!d.bottom || !d.host) return;
    bool tasks = d.tasks && gtk_widget_get_visible(d.tasks), above = gtk_widget_get_parent(d.host) == d.vbox;
    gtk_widget_set_margin_top(d.bottom, above && (tasks || gtk_widget_get_visible(d.host)) ? 1 : 4);
    gtk_widget_set_margin_top(d.host, tasks ? 3 : 0);   // under the minimised jobs alike
}

void place_dock(bool above) {
    DockPlace &d = g_dock_place;
    if (!d.host || !d.vbox || !d.strip) return;
    GtkWidget *prev = d.above_after;
    for (GtkWidget *w : {d.tasks, d.call, d.host}) {    // minimised windows, the call, the player under them
        if (!w) continue;
        g_object_ref(w);
        if (GtkWidget *parent = gtk_widget_get_parent(w)) gtk_box_remove(GTK_BOX(parent), w);
        if (above) {
            gtk_box_insert_child_after(GTK_BOX(d.vbox), w, prev);
            prev = w;
        } else {
            gtk_box_append(GTK_BOX(d.strip), w);
        }
        g_object_unref(w);
    }
    dock_gap();
}

// The two listers keep their ratio whenever the window changes its width (maximized at the start, a second window
// tiled beside it and closed again …): GtkPaned alone keeps the divider in pixels, so after a narrow moment it
// stayed somewhere in the middle. A drag of the divider sets a new ratio.
struct PanedRatio { double ratio = 0.5; int last_w = 0; bool setting = false, dragging = false; };
PanedRatio g_pratio;
double user_ratio() { return std::clamp(g_pratio.ratio, 0.1, 0.9); }

void paned_width_changed(GtkDrawingArea *, int w, int, gpointer) {
    if (w <= 0 || !g_state.paned || w == g_pratio.last_w) return;
    g_pratio.last_w = w;
    g_pratio.setting = true;
    gtk_paned_set_position(GTK_PANED(g_state.paned), static_cast<int>(g_pratio.ratio * w));
    g_pratio.setting = false;
}

void ratio_osd_update();

void paned_moved(GObject *o, GParamSpec *, gpointer) {
    // only a drag of the divider by the user sets the ratio: while the window gets narrower GTK moves the divider
    // itself (the listers must fit), and that must not become the new ratio
    if (g_pratio.setting || !g_pratio.dragging) return;
    ratio_osd_update();                                      // the percentages follow the drag
    int w = gtk_widget_get_width(GTK_WIDGET(o));
    if (w <= 0) return;
    g_pratio.ratio = std::clamp(static_cast<double>(gtk_paned_get_position(GTK_PANED(o))) / w, 0.1, 0.9);
}

// A press on the divider (the paned's "separator"): from now until the release the moves are the user's. A legacy
// controller only watches the events: the paned's own drag takes the press, a gesture here would be cancelled.
// While the divider is dragged: each lister's share of the width in its status line ("Width 52 %"); the usual
// status again on release.
void ratio_osd_update() {
    if (!g_state.paned || !g_state.lister[0] || !g_state.lister[1]) return;
    int pos = gtk_paned_get_position(GTK_PANED(g_state.paned));
    int width = gtk_widget_get_width(g_state.paned);
    int left = width > 0 ? static_cast<int>(std::lround(100.0 * pos / width)) : 50;
    g_state.lister[0]->current().show_width_share(g_pratio.dragging ? left : -1);
    g_state.lister[1]->current().show_width_share(g_pratio.dragging ? 100 - left : -1);
}

gboolean paned_event(GtkEventControllerLegacy *c, GdkEvent *ev, gpointer) {
    GdkEventType t = gdk_event_get_event_type(ev);
    if (t == GDK_BUTTON_PRESS && gdk_button_event_get_button(ev) == GDK_BUTTON_PRIMARY) {
        GtkWidget *paned = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(c));
        double x = 0, y = 0;
        gdk_event_get_position(ev, &x, &y);                  // in the surface: to the paned's coordinates
        graphene_point_t in{static_cast<float>(x), static_cast<float>(y)}, out;
        GtkWidget *root = GTK_WIDGET(gtk_widget_get_native(paned));
        double sx = 0, sy = 0;
        gtk_native_get_surface_transform(GTK_NATIVE(root), &sx, &sy);
        in.x -= static_cast<float>(sx);
        in.y -= static_cast<float>(sy);
        GtkWidget *hit = nullptr;
        if (gtk_widget_compute_point(root, paned, &in, &out)) hit = gtk_widget_pick(paned, out.x, out.y, GTK_PICK_DEFAULT);
        g_pratio.dragging = hit && gtk_widget_get_css_name(hit) && std::strcmp(gtk_widget_get_css_name(hit), "separator") == 0;
        ratio_osd_update();
    } else if (t == GDK_BUTTON_RELEASE) {
        g_pratio.dragging = false;
        ratio_osd_update();
    }
    return FALSE;                                            // only watching
}

[[maybe_unused]] GtkWidget *info_label(const std::string &caption, const std::string &text) {
    GtkWidget *l = gtk_label_new(nullptr);
    char *c = g_markup_escape_text(caption.c_str(), -1);
    char *t = g_markup_escape_text(text.c_str(), -1);
    char *m = g_strdup_printf("<b>%s</b>\n%s", c, t);
    gtk_label_set_markup(GTK_LABEL(l), m);
    g_free(c); g_free(t); g_free(m);
    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(l), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_selectable(GTK_LABEL(l), TRUE);
    return l;
}

GtkWidget *build_buttons_page(std::function<void()> popout = {});
GtkWidget *build_filetypes_page();
// Close of the Buttons / File types page: their own window (Settings in a tab), else the Settings window.
void close_settings_page();
void make_owned();
int path_rows();
void update_status_bar();
void rebuild_bar();
void open_perms();
void open_dirsize();
void open_find();
void open_youtube();
int bar_banks();

GtkWidget *page_box() {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);     // rows are 34 px tall (see load_css)
    for (auto set : {gtk_widget_set_margin_top, gtk_widget_set_margin_bottom,
                     gtk_widget_set_margin_start, gtk_widget_set_margin_end})
        set(box, 16);
    gtk_widget_set_margin_top(box, 8);
    return box;
}

GtkWidget *check(const char *text, bool on, std::function<void(bool)> cb) {
    GtkWidget *c = gtk_check_button_new_with_label(text);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(c), on);
    auto *fn = new std::function<void(bool)>(std::move(cb));
    g_signal_connect_data(c, "toggled", G_CALLBACK(+[](GtkCheckButton *b, gpointer p) {
        (*static_cast<std::function<void(bool)> *>(p))(gtk_check_button_get_active(b));
    }), fn, +[](gpointer p, GClosure *) { delete static_cast<std::function<void(bool)> *>(p); }, GConnectFlags(0));
    return c;
}

void apply_ui_css();

// A Pango font description ("Noto Sans Bold 11") as CSS declarations; "" = nothing to set.
std::string font_css(const std::string &desc) {
    if (desc.empty()) return "";
    PangoFontDescription *fd = pango_font_description_from_string(desc.c_str());
    if (!fd) return "";
    PangoFontMask m = pango_font_description_get_set_fields(fd);
    std::string css;
    if ((m & PANGO_FONT_MASK_FAMILY) && pango_font_description_get_family(fd)) {
        std::string fam = pango_font_description_get_family(fd);
        size_t comma = fam.find(',');                      // a list of families: the first is enough for CSS quoting
        if (comma != std::string::npos) fam = fam.substr(0, comma);
        css += "font-family: \"" + fam + "\"; ";
    }
    if ((m & PANGO_FONT_MASK_SIZE) && pango_font_description_get_size(fd) > 0) {
        char buf[48];
        std::snprintf(buf, sizeof buf, "font-size: %gpt; ", pango_font_description_get_size(fd) / static_cast<double>(PANGO_SCALE));
        css += buf;
    }
    if (m & PANGO_FONT_MASK_WEIGHT) css += "font-weight: " + std::to_string(static_cast<int>(pango_font_description_get_weight(fd))) + "; ";
    if (m & PANGO_FONT_MASK_STYLE) {
        PangoStyle st = pango_font_description_get_style(fd);
        css += st == PANGO_STYLE_ITALIC ? "font-style: italic; " : st == PANGO_STYLE_OBLIQUE ? "font-style: oblique; " : "font-style: normal; ";
    }
    pango_font_description_free(fd);
    return css;
}

// One line of the General page: a font (lists, buttons, tabs, bottom bar).
struct UiFont { std::string *field; GtkWidget *button; bool updating; };
std::vector<UiFont *> g_font_rows;              // the font lines shown now (a button set or "All fonts" changes them)

// The font lines show the fonts of the configuration again (after a button set or "All fonts" changed them).
void refresh_font_rows() {
    for (UiFont *u : g_font_rows) {
        PangoFontDescription *fd = u->field->empty() ? nullptr : pango_font_description_from_string(u->field->c_str());
        if (!fd) fd = pango_font_description_copy(pango_context_get_font_description(gtk_widget_get_pango_context(u->button)));
        u->updating = true;
        gtk_font_dialog_button_set_font_desc(GTK_FONT_DIALOG_BUTTON(u->button), fd);
        u->updating = false;
        pango_font_description_free(fd);
    }
}

// "All fonts": one font for the lists, buttons, tabs and bottom bar at once; the editor's (monospace) one stays.
// Its button stands for them all: it shows the font of the buttons. The line is made like a font line (UiFont).
void set_all_fonts(const std::string &f) {
    auto &b = g_state.buttons;
    b.font_list = b.font_buttons = b.font_tabs = b.font_status = f;
    std::string err;
    bcfg::save(b, &err);
    apply_ui_css();
    refresh_font_rows();
}

GtkWidget *ui_font_row(const char *text, std::string *field);

GtkWidget *all_fonts_row() {
    GtkWidget *row = ui_font_row("All fonts at once", &g_state.buttons.font_buttons);
    // the line's own handlers set only the buttons' font; these (connected later, run after them) set the rest
    GtkWidget *btn = gtk_widget_get_next_sibling(gtk_widget_get_first_child(row));
    GtkWidget *reset = gtk_widget_get_next_sibling(btn);
    g_signal_connect(btn, "notify::font-desc", G_CALLBACK(+[](GObject *, GParamSpec *, gpointer) {
        for (UiFont *u : g_font_rows)
            if (u->updating) return;             // shown again by refresh_font_rows, not chosen
        set_all_fonts(g_state.buttons.font_buttons);
    }), nullptr);
    g_signal_connect(reset, "clicked", G_CALLBACK(+[](GtkButton *, gpointer) { set_all_fonts(""); }), nullptr);
    return row;
}

GtkWidget *ui_font_row(const char *text, std::string *field) {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *lbl = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_widget_set_size_request(lbl, 190, -1);
    GtkWidget *btn = gtk_font_dialog_button_new(gtk_font_dialog_new());
    GtkWidget *reset = gtk_button_new_with_label("Default");
    auto *u = new UiFont{field, btn, true};
    g_font_rows.push_back(u);
    PangoFontDescription *fd = field->empty() ? nullptr : pango_font_description_from_string(field->c_str());
    if (!fd) fd = pango_font_description_copy(pango_context_get_font_description(gtk_widget_get_pango_context(btn)));
    gtk_font_dialog_button_set_font_desc(GTK_FONT_DIALOG_BUTTON(btn), fd);
    pango_font_description_free(fd);
    u->updating = false;
    g_signal_connect_data(btn, "notify::font-desc", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer p) {
        auto *uf = static_cast<UiFont *>(p);
        if (uf->updating) return;
        PangoFontDescription *d = gtk_font_dialog_button_get_font_desc(GTK_FONT_DIALOG_BUTTON(o));
        if (!d) return;
        char *t = pango_font_description_to_string(d);
        *uf->field = t;
        g_free(t);
        std::string err;
        bcfg::save(g_state.buttons, &err);
        apply_ui_css();
    }), u, +[](gpointer, GClosure *) { /* freed with the reset button */ }, GConnectFlags(0));
    g_signal_connect_data(reset, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) {
        auto *uf = static_cast<UiFont *>(p);
        uf->field->clear();
        PangoFontDescription *d = pango_font_description_copy(pango_context_get_font_description(gtk_widget_get_pango_context(uf->button)));
        uf->updating = true;
        gtk_font_dialog_button_set_font_desc(GTK_FONT_DIALOG_BUTTON(uf->button), d);
        uf->updating = false;
        pango_font_description_free(d);
        std::string err;
        bcfg::save(g_state.buttons, &err);
        apply_ui_css();
    }), u, +[](gpointer p, GClosure *) {
        auto *uf = static_cast<UiFont *>(p);
        g_font_rows.erase(std::remove(g_font_rows.begin(), g_font_rows.end(), uf), g_font_rows.end());
        delete uf;
    }, GConnectFlags(0));
    gtk_box_append(GTK_BOX(row), lbl);
    gtk_box_append(GTK_BOX(row), btn);
    gtk_box_append(GTK_BOX(row), reset);
    return row;
}

// One line of the General page: a colour of the lists (selection, cursor, frame of the active panel).
struct UiColour { std::string *field; const char *def; GtkWidget *button; bool updating; };

GtkWidget *ui_colour_row(const char *text, std::string *field, const char *def) {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *lbl = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_widget_set_size_request(lbl, 190, -1);
    GtkWidget *btn = colorpick::button_new();
    GtkWidget *reset = gtk_button_new_with_label("Default");
    auto *u = new UiColour{field, def, btn, false};
    GdkRGBA c;
    if (field->empty() || !gdk_rgba_parse(&c, field->c_str())) gdk_rgba_parse(&c, def);
    colorpick::set_rgba(btn, &c);
    colorpick::on_changed(btn, [u](GtkWidget *b) {
        if (u->updating) return;
        *u->field = colorpick::css(b);
        std::string err;
        bcfg::save(g_state.buttons, &err);
        apply_ui_css();
    });
    g_signal_connect_data(reset, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) {
        auto *uc = static_cast<UiColour *>(p);
        uc->field->clear();
        GdkRGBA d;
        gdk_rgba_parse(&d, uc->def);
        uc->updating = true;
        colorpick::set_rgba(uc->button, &d);
        uc->updating = false;
        std::string err;
        bcfg::save(g_state.buttons, &err);
        apply_ui_css();
    }), u, +[](gpointer p, GClosure *) { delete static_cast<UiColour *>(p); }, GConnectFlags(0));
    gtk_box_append(GTK_BOX(row), lbl);
    gtk_box_append(GTK_BOX(row), btn);
    gtk_box_append(GTK_BOX(row), reset);
    return row;
}

// The ".." button of the lists: "rows" (a segment on every row), "strip" (one strip) or "off".
int up_mode_from(const std::string &s) { return s == "strip" ? 1 : (s == "off" ? 2 : 0); }

GtkWidget *up_mode_row() {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *lbl = gtk_label_new("Parent button (..)");
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_widget_set_size_request(lbl, 190, -1);
    const char *items[] = {"A segment on every row", "One strip along the list", "Off", nullptr};
    GtkWidget *dd = gtk_drop_down_new_from_strings(items);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(dd), up_mode_from(g_state.buttons.up_mode));
    g_signal_connect(dd, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer) {
        guint sel = gtk_drop_down_get_selected(GTK_DROP_DOWN(o));
        g_state.buttons.up_mode = sel == 1 ? "strip" : (sel == 2 ? "off" : "rows");
        FilePanel::set_up_mode(static_cast<int>(sel));
        std::string err;
        bcfg::save(g_state.buttons, &err);
    }), nullptr);
    gtk_box_append(GTK_BOX(row), lbl);
    gtk_box_append(GTK_BOX(row), dd);
    return row;
}

// Width of the path / disks column at the bottom left (Settings → General → Window).
GtkWidget *g_path_col = nullptr;
int bar_cols();
bool path_like_button() { return g_state.buttons.path_width == "buttons"; }
int g_path_auto_w = 0;                    // "Like a button": the width of one button of the bar (path_follow_buttons)
int path_col_width() {
    if (path_like_button()) return g_path_auto_w > 0 ? g_path_auto_w : 150;
    int w = g_state.buttons.path_width.empty() ? 210 : std::atoi(g_state.buttons.path_width.c_str());
    return w < 80 ? 80 : w > 600 ? 600 : w;
}

// Left or right of the buttons (Settings → General → Window).
GtkWidget *g_bottom_box = nullptr, *g_media_col = nullptr;
void apply_path_side() {
    if (!g_bottom_box || !g_path_col || !g_state.bar) return;
    if (g_state.buttons.path_side == "right")
        gtk_box_reorder_child_after(GTK_BOX(g_bottom_box), g_path_col, g_state.bar->widget());
    else
        gtk_box_reorder_child_after(GTK_BOX(g_bottom_box), g_path_col, g_media_col);   // first (after the hidden media column)
}

GtkWidget *path_side_row() {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(row), gtk_label_new("Path column"));
    const char *items[] = {"Left of the buttons", "Right of the buttons", nullptr};
    GtkWidget *dd = gtk_drop_down_new_from_strings(items);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(dd), g_state.buttons.path_side == "right" ? 1 : 0);
    g_signal_connect(dd, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer) {
        g_state.buttons.path_side = gtk_drop_down_get_selected(GTK_DROP_DOWN(o)) == 1 ? "right" : "left";
        apply_path_side();
        std::string err;
        bcfg::save(g_state.buttons, &err);
    }), nullptr);
    gtk_box_append(GTK_BOX(row), dd);
    return row;
}

// "Like a button": every frame (only while it differs) the column gets the width of one button of the bar, so it
// narrows and widens with the window like the buttons. The bar's own width is measured, so the paddings do not
// matter: path = (bar - gaps) / columns converges to the same width as a button in a step or two.
gboolean path_follow_buttons(GtkWidget *, GdkFrameClock *, gpointer) {
    if (!path_like_button() || !g_path_col || !g_state.bar) return G_SOURCE_CONTINUE;
    int cols = std::max(1, bar_cols());
    int bar_w = gtk_widget_get_width(g_state.bar->widget());
    if (bar_w <= 0) return G_SOURCE_CONTINUE;
    int want = std::max(60, (bar_w - 3 * (cols - 1)) / cols);   // 3 px: the gap of the button grid (buttonbar.cc)
    if (std::abs(want - g_path_auto_w) > 1) {
        g_path_auto_w = want;
        gtk_widget_set_size_request(g_path_col, want, -1);
    }
    return G_SOURCE_CONTINUE;
}

GtkWidget *path_width_row() {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *lbl = gtk_label_new("Path column width (px)");
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_widget_set_hexpand(lbl, TRUE);
    GtkWidget *sp = gtk_spin_button_new_with_range(80, 600, 5);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(sp), path_like_button() ? 210 : path_col_width());
    gtk_widget_set_sensitive(sp, !path_like_button());
    g_signal_connect(sp, "value-changed", G_CALLBACK(+[](GtkSpinButton *s, gpointer) {
        int v = gtk_spin_button_get_value_as_int(s);
        g_state.buttons.path_width = std::to_string(v);
        if (g_path_col) gtk_widget_set_size_request(g_path_col, path_col_width(), -1);
        std::string err;
        bcfg::save(g_state.buttons, &err);
    }), nullptr);
    // "Like a button": as wide as one button of the bar (small screens: the column does not take the buttons' room)
    GtkWidget *like = gtk_check_button_new_with_label("Like a button");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(like), path_like_button());
    gtk_widget_set_tooltip_text(like, "The column is as wide as one button and narrows / widens with the window");
    g_signal_connect(like, "toggled", G_CALLBACK(+[](GtkCheckButton *c, gpointer s) {
        bool on = gtk_check_button_get_active(c);
        GtkWidget *sp = GTK_WIDGET(s);
        g_state.buttons.path_width = on ? "buttons" : std::to_string(gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(sp)));
        gtk_widget_set_sensitive(sp, !on);
        g_path_auto_w = 0;
        if (g_path_col) gtk_widget_set_size_request(g_path_col, path_col_width(), -1);
        std::string err;
        bcfg::save(g_state.buttons, &err);
    }), sp);
    gtk_box_append(GTK_BOX(row), lbl);
    gtk_box_append(GTK_BOX(row), like);
    gtk_box_append(GTK_BOX(row), sp);
    return row;
}

// Settings → Window → Window sizes: one row "Editor  [W] × [H]" (px, 0 = the window's own default).
struct SizeRowData {
    std::string bcfg::Config::*member;
    winsize::Kind kind;
    GtkWidget *w;
    GtkWidget *h;
};

void size_row_changed(GtkSpinButton *, gpointer p) {
    auto *d = static_cast<SizeRowData *>(p);
    int w = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(d->w));
    int h = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(d->h));
    std::string v = std::to_string(w) + "x" + std::to_string(h);
    g_state.buttons.*(d->member) = v;
    winsize::set(d->kind, v);
    std::string err;
    bcfg::save(g_state.buttons, &err);
}

GtkWidget *size_row(const char *label, std::string bcfg::Config::*member, winsize::Kind kind) {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *lbl = gtk_label_new(label);
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_widget_set_size_request(lbl, 150, -1);
    int cw = 0;
    int ch = 0;
    std::sscanf((g_state.buttons.*member).c_str(), "%dx%d", &cw, &ch);
    auto *d = new SizeRowData{member, kind, gtk_spin_button_new_with_range(0, 7680, 10),
                              gtk_spin_button_new_with_range(0, 4320, 10)};
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(d->w), cw);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(d->h), ch);
    gtk_widget_set_tooltip_text(d->w, "Width in px (0 = default)");
    gtk_widget_set_tooltip_text(d->h, "Height in px (0 = default)");
    g_signal_connect(d->w, "value-changed", G_CALLBACK(size_row_changed), d);
    g_signal_connect(d->h, "value-changed", G_CALLBACK(size_row_changed), d);
    // The settings table takes the row apart (label + one more part) and drops the row box itself, so the two
    // spin buttons live in a box of their own, which also owns the data.
    GtkWidget *both = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    g_object_set_data_full(G_OBJECT(both), "size-row", d, [](gpointer q) { delete static_cast<SizeRowData *>(q); });
    gtk_box_append(GTK_BOX(both), d->w);
    gtk_box_append(GTK_BOX(both), gtk_label_new("×"));
    gtk_box_append(GTK_BOX(both), d->h);
    gtk_box_append(GTK_BOX(row), lbl);
    gtk_box_append(GTK_BOX(row), both);
    return row;
}

GtkWidget *up_width_row() {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *lbl = gtk_label_new("Parent button width (px)");
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_widget_set_size_request(lbl, 190, -1);
    int cur = g_state.buttons.up_width.empty() ? 36 : std::atoi(g_state.buttons.up_width.c_str());
    GtkWidget *sp = gtk_spin_button_new_with_range(16, 160, 2);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(sp), cur);
    g_signal_connect(sp, "value-changed", G_CALLBACK(+[](GtkSpinButton *s, gpointer) {
        int v = gtk_spin_button_get_value_as_int(s);
        g_state.buttons.up_width = std::to_string(v);
        FilePanel::set_up_width(v);
        std::string err;
        bcfg::save(g_state.buttons, &err);
    }), nullptr);
    gtk_box_append(GTK_BOX(row), lbl);
    gtk_box_append(GTK_BOX(row), sp);
    return row;
}

GtkWidget *path_pos_row() {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *lbl = gtk_label_new("Address line");
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_widget_set_size_request(lbl, 190, -1);
    const char *items[] = {"Below the list", "Above the list", nullptr};
    GtkWidget *dd = gtk_drop_down_new_from_strings(items);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(dd), g_state.buttons.path_pos == "top" ? 1 : 0);
    g_signal_connect(dd, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer) {
        guint sel = gtk_drop_down_get_selected(GTK_DROP_DOWN(o));
        g_state.buttons.path_pos = sel == 1 ? "top" : "bottom";
        FilePanel::set_path_bottom(sel != 1);
        std::string err;
        bcfg::save(g_state.buttons, &err);
        apply_ui_css();                                  // the gap of the path line goes to the frame's side
    }), nullptr);
    gtk_box_append(GTK_BOX(row), lbl);
    gtk_box_append(GTK_BOX(row), dd);
    return row;
}

// Settings → General → Lists: where ◀ ▶ (back / forward in the history of the tab) stand by the path, per lister.
const char *const kNavPosNames[] = {"left", "right", "around", "hidden"};   // buttons.conf values

GtkWidget *nav_pos_row(int side) {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *lbl = gtk_label_new(side == 0 ? "History arrows, left lister" : "History arrows, right lister");
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_widget_set_size_request(lbl, 190, -1);
    const char *items[] = {"Left of the path", "Right of the path", "Around the path", "Hidden", nullptr};
    GtkWidget *dd = gtk_drop_down_new_from_strings(items);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(dd), FilePanel::nav_pos_[side]);
    gtk_widget_set_tooltip_text(dd, "Back / forward through the folders of the tab (Alt+Left / Alt+Right work also when hidden)");
    g_signal_connect(dd, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer d) {
        int sd = GPOINTER_TO_INT(d);
        int sel = static_cast<int>(gtk_drop_down_get_selected(GTK_DROP_DOWN(o)));
        (sd == 0 ? g_state.buttons.nav_left : g_state.buttons.nav_right) = kNavPosNames[sel < 0 || sel > 3 ? 0 : sel];
        FilePanel::set_nav_pos(sd, sel);
        std::string err;
        bcfg::save(g_state.buttons, &err);
    }), GINT_TO_POINTER(side));
    gtk_box_append(GTK_BOX(row), lbl);
    gtk_box_append(GTK_BOX(row), dd);
    return row;
}

// Settings → Fonts: the colours of code (editor, viewer, preview): the schemes of GtkSourceView, One Dark of OpusFM,
// and "terminal colors" made from a palette file (Import …). A change shows in the next opened editor / preview.
void fill_syntax_dropdown(GtkWidget *dd) {
    auto *ids = new std::vector<std::string>{"auto"};
    GtkStringList *names = gtk_string_list_new(nullptr);
    gtk_string_list_append(names, "Automatic (Adwaita, light / dark)");
    guint sel = 0;
    for (const auto &[id, name] : syntaxtheme::schemes()) {
        if (id == g_state.buttons.syntax_scheme) sel = static_cast<guint>(ids->size());
        ids->push_back(id);
        gtk_string_list_append(names, name.c_str());
    }
    g_object_set_data_full(G_OBJECT(dd), "ids", ids, [](gpointer p) { delete static_cast<std::vector<std::string> *>(p); });
    g_object_set_data(G_OBJECT(dd), "filling", GINT_TO_POINTER(1));
    gtk_drop_down_set_model(GTK_DROP_DOWN(dd), G_LIST_MODEL(names));
    g_object_unref(names);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(dd), sel);
    g_object_set_data(G_OBJECT(dd), "filling", nullptr);
}

GtkWidget *syntax_row() {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(row), gtk_label_new("Syntax colors"));
    GtkWidget *dd = gtk_drop_down_new(nullptr, nullptr);
    fill_syntax_dropdown(dd);
    g_signal_connect(dd, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer) {
        if (g_object_get_data(o, "filling")) return;
        auto *ids = static_cast<std::vector<std::string> *>(g_object_get_data(o, "ids"));
        guint i = gtk_drop_down_get_selected(GTK_DROP_DOWN(o));
        if (!ids || i >= ids->size()) return;
        g_state.buttons.syntax_scheme = (*ids)[i];
        syntaxtheme::set_choice((*ids)[i] == "auto" ? "" : (*ids)[i]);
        std::string err;
        bcfg::save(g_state.buttons, &err);
    }), nullptr);
    gtk_box_append(GTK_BOX(row), dd);
    GtkWidget *imp = gtk_button_new_with_label("Import terminal colors…");
    gtk_widget_set_tooltip_text(imp, "A file with lines like  export color1=\"#f38ba8\"  (zsh / bash), or kitty / Xresources colors:\n"
                                     "foreground, background, cursor, color0 … color15 become the scheme \"OpusFM: terminal colors\"");
    g_signal_connect(imp, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer ddp) {
        GtkFileDialog *fd = gtk_file_dialog_new();
        gtk_file_dialog_set_title(fd, "Terminal colors");
        GtkRoot *root = gtk_widget_get_root(GTK_WIDGET(b));
        gtk_file_dialog_open(fd, GTK_IS_WINDOW(root) ? GTK_WINDOW(root) : nullptr, nullptr,
            +[](GObject *src, GAsyncResult *res, gpointer p) {
                auto *dd = static_cast<GtkWidget *>(p);
                GFile *f = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, nullptr);
                if (f) {
                    char *path = g_file_get_path(f);
                    std::string err;
                    GtkRoot *r = gtk_widget_get_root(dd);
                    GtkWindow *w = GTK_IS_WINDOW(r) ? GTK_WINDOW(r) : nullptr;
                    if (path && syntaxtheme::import_palette(path, err)) {
                        g_state.buttons.syntax_scheme = syntaxtheme::kTerminalId;
                        syntaxtheme::set_choice(syntaxtheme::kTerminalId);
                        std::string e2;
                        bcfg::save(g_state.buttons, &e2);
                        fill_syntax_dropdown(dd);
                        fileops::show_message(w, "Syntax colors", "The terminal colors are the scheme \"OpusFM: terminal colors\" now.\n"
                                              "The next opened editor or preview shows them.");
                    } else {
                        fileops::show_message(w, "Syntax colors", "Not imported: " + err);
                    }
                    g_free(path);
                    g_object_unref(f);
                }
                g_object_unref(dd);
            }, g_object_ref(ddp));
        g_object_unref(fd);
    }), dd);
    gtk_box_append(GTK_BOX(row), imp);
    return row;
}

// Start folder of the first tab of one lister: empty = the last saved one (the tabs as they were at the end).
GtkWidget *start_dir_row(int side) {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(row), gtk_label_new(side == 0 ? "Left lister starts in" : "Right lister starts in"));
    GtkWidget *e = gtk_entry_new();
    std::string &val = side == 0 ? g_state.buttons.start_left : g_state.buttons.start_right;
    gtk_editable_set_text(GTK_EDITABLE(e), val.c_str());
    gtk_entry_set_placeholder_text(GTK_ENTRY(e), "the last saved folder");
    gtk_widget_set_hexpand(e, TRUE);
    g_object_set_data(G_OBJECT(e), "side", GINT_TO_POINTER(side));
    g_signal_connect(e, "changed", G_CALLBACK(+[](GtkEditable *ed, gpointer) {
        int sd = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(ed), "side"));
        (sd == 0 ? g_state.buttons.start_left : g_state.buttons.start_right) = gtk_editable_get_text(ed);
        std::string err;
        bcfg::save(g_state.buttons, &err);
    }), nullptr);
    gtk_box_append(GTK_BOX(row), e);
    GtkWidget *btns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    GtkWidget *choose = gtk_button_new_with_label("Choose…");
    GtkWidget *last = gtk_button_new_with_label("Last saved");
    gtk_widget_set_tooltip_text(last, "The first tab opens where it was when OpusFM ended");
    g_signal_connect(last, "clicked", G_CALLBACK(+[](GtkButton *, gpointer ed) {
        gtk_editable_set_text(GTK_EDITABLE(ed), "");
    }), e);
    g_signal_connect(choose, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer ed) {
        GtkFileDialog *dlg = gtk_file_dialog_new();
        gtk_file_dialog_set_title(dlg, "Start folder");
        GtkRoot *root = gtk_widget_get_root(GTK_WIDGET(b));
        gtk_file_dialog_select_folder(dlg, GTK_IS_WINDOW(root) ? GTK_WINDOW(root) : nullptr, nullptr,
            +[](GObject *src, GAsyncResult *res, gpointer p) {
                GFile *f = gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(src), res, nullptr);
                auto *entry = static_cast<GtkWidget *>(p);
                if (f) {
                    if (char *path = g_file_get_path(f)) { gtk_editable_set_text(GTK_EDITABLE(entry), path); g_free(path); }
                    g_object_unref(f);
                }
                g_object_unref(entry);
            }, g_object_ref(ed));
        g_object_unref(dlg);
    }), e);
    gtk_box_append(GTK_BOX(btns), choose);
    gtk_box_append(GTK_BOX(btns), last);
    gtk_box_append(GTK_BOX(row), btns);
    return row;
}

GtkWidget *status_pos_row() {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *lbl = gtk_label_new("Status line");
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_widget_set_size_request(lbl, 190, -1);
    const char *items[] = {"Below the list", "Above the list", nullptr};
    GtkWidget *dd = gtk_drop_down_new_from_strings(items);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(dd), g_state.buttons.status_pos == "top" ? 1 : 0);
    g_signal_connect(dd, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer) {
        guint sel = gtk_drop_down_get_selected(GTK_DROP_DOWN(o));
        g_state.buttons.status_pos = sel == 1 ? "top" : "bottom";
        FilePanel::set_status_bottom(sel != 1);
        std::string err;
        bcfg::save(g_state.buttons, &err);
    }), nullptr);
    gtk_box_append(GTK_BOX(row), lbl);
    gtk_box_append(GTK_BOX(row), dd);
    return row;
}

// Settings → General → Lists: how close together the rows of the listers are
// buttons.conf [ui] row_spacing ("roomy" was dropped: too far apart to be of use; an old one reads as normal)
const char *const kRowSpacingIds[] = {"", "compact", "tight"};

GtkWidget *row_spacing_row() {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *lbl = gtk_label_new("Row spacing");
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_widget_set_size_request(lbl, 190, -1);
    const char *items[] = {"Normal", "Compact", "Very compact", nullptr};
    GtkWidget *dd = gtk_drop_down_new_from_strings(items);
    const std::string &rs = g_state.buttons.row_spacing;
    gtk_drop_down_set_selected(GTK_DROP_DOWN(dd), rs == "compact" ? 1 : rs == "tight" ? 2 : 0);
    gtk_widget_set_tooltip_text(dd, "Closer rows show more files at once");
    g_signal_connect(dd, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer) {
        guint sel = gtk_drop_down_get_selected(GTK_DROP_DOWN(o));
        g_state.buttons.row_spacing = sel < 3 ? kRowSpacingIds[sel] : "";
        std::string err;
        bcfg::save(g_state.buttons, &err);
        apply_ui_css();                              // at once, in every lister
    }), nullptr);
    gtk_box_append(GTK_BOX(row), lbl);
    gtk_box_append(GTK_BOX(row), dd);
    return row;
}

// Settings → Services → Torrents: how the progress shows (buttons.conf [torrent] compact: "" bar, "1" circle, "none")
const char *const kTorrentProgressIds[] = {"", "1", "none"};

GtkWidget *torrent_progress_row() {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *lbl = gtk_label_new("Progress");
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_widget_set_size_request(lbl, 190, -1);
    const char *items[] = {"Bar (two lines)", "Circle (one line)", "None (one line)", nullptr};
    GtkWidget *dd = gtk_drop_down_new_from_strings(items);
    const std::string &m = g_state.buttons.torrent_compact;
    gtk_drop_down_set_selected(GTK_DROP_DOWN(dd), m == "1" ? 1 : m == "none" ? 2 : 0);
    gtk_widget_set_tooltip_text(dd, "One line per torrent is as high as a row of the lister (Listers → Row spacing)");
    g_signal_connect(dd, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer) {
        guint sel = gtk_drop_down_get_selected(GTK_DROP_DOWN(o));
        g_state.buttons.torrent_compact = sel < 3 ? kTorrentProgressIds[sel] : "";
        std::string err;
        bcfg::save(g_state.buttons, &err);
        torrentpane::set_progress(g_state.buttons.torrent_compact);   // at once, in the open tabs
    }), nullptr);
    gtk_box_append(GTK_BOX(row), lbl);
    gtk_box_append(GTK_BOX(row), dd);
    return row;
}

// The keys of the music player (Settings → Player → Keys; buttons.conf [player_keys]). They work while OpusFM has
// the focus, in the main window and in the player's; the multimedia keys of the keyboard go through the system
// (MPRIS) and work always, these do not stand in their way.
struct PlayerKey { const char *title, *control, *def; };
const PlayerKey kPlayerKeys[6] = {
    // all with Ctrl. Ctrl+P is the Preview window while no music plays (these keys only work while it plays).
    {"Stop and close", "stop", "<Control>Escape"},
    {"Previous track", "prev", "<Control>Left"},
    {"Next track", "next", "<Control>Right"},
    {"Pause / play", "play_pause", "<Control>space"},
    {"Dock / undock", "dock", "<Control>u"},
    {"Track list", "list", "<Control>p"},
};

std::string player_key(int i) {
    const std::string &k = g_state.buttons.player_keys[i];
    return k.empty() ? kPlayerKeys[i].def : k == "-" ? "" : k;
}

// A key press that is one of the player's keys (and music plays): its control ("stop" …), else nullptr.
const char *player_key_action(guint keyval, GdkModifierType state) {
    GdkModifierType mods = static_cast<GdkModifierType>(state & gtk_accelerator_get_default_mod_mask());
    guint kv = gdk_keyval_to_lower(keyval);
    if (kv == GDK_KEY_ISO_Left_Tab) kv = GDK_KEY_Tab;
    for (int i = 0; i < 6; ++i) {
        std::string a = player_key(i);
        if (a.empty()) continue;
        guint pk = 0;
        GdkModifierType pm = static_cast<GdkModifierType>(0);
        if (!gtk_accelerator_parse(a.c_str(), &pk, &pm) || !pk) continue;
        if (gdk_keyval_to_lower(pk) == kv && pm == mods) return kPlayerKeys[i].control;
    }
    return nullptr;
}

// A key as written in buttons.conf ("<Control>f") the way people read it ("Ctrl+F"), always in English like the
// rest of OpusFM (GTK's own labels follow the system language: "Mezerník", "Šipka doleva" …).
std::string key_label(const std::string &accel) {
    guint k = 0;
    GdkModifierType m = static_cast<GdkModifierType>(0);
    if (accel.empty() || !gtk_accelerator_parse(accel.c_str(), &k, &m) || !k) return accel;
    std::string s;
    if (m & GDK_CONTROL_MASK) s += "Ctrl+";
    if (m & GDK_ALT_MASK) s += "Alt+";
    if (m & GDK_SUPER_MASK) s += "Super+";
    if (m & GDK_SHIFT_MASK) s += "Shift+";
    static const std::pair<guint, const char *> names[] = {
        {GDK_KEY_Escape, "Esc"}, {GDK_KEY_space, "Space"}, {GDK_KEY_Return, "Enter"}, {GDK_KEY_KP_Enter, "Enter"},
        {GDK_KEY_Left, "←"}, {GDK_KEY_Right, "→"}, {GDK_KEY_Up, "↑"}, {GDK_KEY_Down, "↓"},
        {GDK_KEY_Page_Up, "PgUp"}, {GDK_KEY_Page_Down, "PgDn"}, {GDK_KEY_Home, "Home"}, {GDK_KEY_End, "End"},
        {GDK_KEY_Delete, "Delete"}, {GDK_KEY_Insert, "Insert"}, {GDK_KEY_BackSpace, "Backspace"}, {GDK_KEY_Tab, "Tab"},
        {GDK_KEY_comma, ","}, {GDK_KEY_period, "."}, {GDK_KEY_question, "?"}, {GDK_KEY_slash, "/"},
        {GDK_KEY_minus, "−"}, {GDK_KEY_plus, "+"}, {GDK_KEY_equal, "="},
    };
    for (const auto &n : names)
        if (k == n.first) return s + n.second;
    guint32 ch = gdk_keyval_to_unicode(gdk_keyval_to_upper(k));
    if (ch && g_unichar_isgraph(ch)) {                       // letters and digits: as on the key, in capitals
        char buf[8];
        buf[g_unichar_to_utf8(ch, buf)] = '\0';
        return s + buf;
    }
    const char *nm = gdk_keyval_name(k);                     // F1 … F12 and the rest: their (English) names
    return s + (nm ? nm : accel.c_str());
}

// Settings → Player → Keys: one key of the player; the field takes the key pressed in it (like the shortcut of a
// button). Backspace: the default again; Delete: off.
std::string player_key_label(int i) {
    std::string a = player_key(i);
    if (a.empty()) return "(off)";
    guint k = 0;
    GdkModifierType m = static_cast<GdkModifierType>(0);
    if (!gtk_accelerator_parse(a.c_str(), &k, &m) || !k) return a;
    return key_label(a);
}

GtkWidget *player_key_row(int i) {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(row), gtk_label_new(kPlayerKeys[i].title));
    GtkWidget *e = gtk_entry_new();
    gtk_editable_set_editable(GTK_EDITABLE(e), FALSE);
    gtk_editable_set_text(GTK_EDITABLE(e), player_key_label(i).c_str());
    gtk_widget_set_tooltip_text(e, "Click here and press the key (Backspace = the default, Delete = off)");
    GtkEventController *kc = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(kc, GTK_PHASE_CAPTURE);
    g_signal_connect(kc, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *c, guint keyval, guint, GdkModifierType st,
                                                       gpointer p) -> gboolean {
        int idx = GPOINTER_TO_INT(p);
        GtkWidget *w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(c));
        switch (keyval) {
        case GDK_KEY_Shift_L: case GDK_KEY_Shift_R: case GDK_KEY_Control_L: case GDK_KEY_Control_R:
        case GDK_KEY_Alt_L: case GDK_KEY_Alt_R: case GDK_KEY_Super_L: case GDK_KEY_Super_R:
        case GDK_KEY_Meta_L: case GDK_KEY_Meta_R: case GDK_KEY_ISO_Level3_Shift:
            return TRUE;
        case GDK_KEY_Tab: case GDK_KEY_ISO_Left_Tab:
            return FALSE;                                   // moving on to the next field
        default: break;
        }
        GdkModifierType mods = static_cast<GdkModifierType>(st & gtk_accelerator_get_default_mod_mask());
        if (keyval == GDK_KEY_Escape && !mods) return FALSE;   // Esc closes the settings
        std::string &field = g_state.buttons.player_keys[idx];
        if (keyval == GDK_KEY_BackSpace && !mods) field.clear();
        else if (keyval == GDK_KEY_Delete && !mods) field = "-";
        else {
            gchar *name = gtk_accelerator_name(gdk_keyval_to_lower(keyval), mods);
            field = name ? name : "";
            g_free(name);
            if (field == kPlayerKeys[idx].def) field.clear();
        }
        std::string err;
        bcfg::save(g_state.buttons, &err);
        gtk_editable_set_text(GTK_EDITABLE(w), player_key_label(idx).c_str());
        return TRUE;
    }), GINT_TO_POINTER(i));
    gtk_widget_add_controller(e, kc);
    gtk_box_append(GTK_BOX(row), e);
    return row;
}

GtkWidget *hwdec_row() {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *lbl = gtk_label_new("Video decoding");
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_widget_set_size_request(lbl, 190, -1);
    const char *items[] = {"GPU (hardware)", "Processor (software)", nullptr};
    GtkWidget *dd = gtk_drop_down_new_from_strings(items);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(dd), g_state.buttons.mpv_hwdec == "no" ? 1 : 0);
    g_signal_connect(dd, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer) {
        guint sel = gtk_drop_down_get_selected(GTK_DROP_DOWN(o));
        g_state.buttons.mpv_hwdec = sel == 1 ? "no" : "auto-safe";
        mpvview::set_hwdec(g_state.buttons.mpv_hwdec);
        std::string err;
        bcfg::save(g_state.buttons, &err);
    }), nullptr);
    gtk_box_append(GTK_BOX(row), lbl);
    gtk_box_append(GTK_BOX(row), dd);
    return row;
}

GtkWidget *tip(GtkWidget *w, const char *help);   // the help of an option (below)

GtkWidget *tabs_rows() {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    auto label = [](const char *t) {
        GtkWidget *l = gtk_label_new(t);
        gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
        gtk_widget_set_size_request(l, 190, -1);
        return l;
    };
    // height
    GtkWidget *r1 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    const char *hs[] = {"Very compact", "Compact", "Normal", "Large", nullptr};
    GtkWidget *dd = gtk_drop_down_new_from_strings(hs);
    const std::string &th = g_state.buttons.tab_height;
    gtk_drop_down_set_selected(GTK_DROP_DOWN(dd), th == "large" ? 3 : th == "normal" ? 2 : th == "tight" ? 0 : 1);
    g_signal_connect(dd, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer) {
        guint s = gtk_drop_down_get_selected(GTK_DROP_DOWN(o));
        g_state.buttons.tab_height = s == 3 ? "large" : s == 2 ? "normal" : s == 0 ? "tight" : "compact";
        std::string err; bcfg::save(g_state.buttons, &err); apply_ui_css();
    }), nullptr);
    gtk_box_append(GTK_BOX(r1), label("Height of the tabs"));
    gtk_box_append(GTK_BOX(r1), dd);
    gtk_box_append(GTK_BOX(box), r1);
    // gap and radius
    struct Spin { const char *text; std::string *field; int def, hi; };
    static const Spin spins[2] = {{"Gap between tabs (px)", nullptr, 4, 16}, {"Rounded top corners (px)", nullptr, 8, 16}};
    for (int i = 0; i < 2; ++i) {
        GtkWidget *r = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        std::string *field = i == 0 ? &g_state.buttons.tab_gap : &g_state.buttons.tab_radius;
        int cur = field->empty() ? spins[i].def : std::atoi(field->c_str());
        GtkWidget *sp = gtk_spin_button_new_with_range(0, spins[i].hi, 1);
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(sp), cur);
        g_object_set_data(G_OBJECT(sp), "field", field);
        g_signal_connect(sp, "value-changed", G_CALLBACK(+[](GtkSpinButton *s, gpointer) {
            auto *f = static_cast<std::string *>(g_object_get_data(G_OBJECT(s), "field"));
            *f = std::to_string(gtk_spin_button_get_value_as_int(s));
            std::string err; bcfg::save(g_state.buttons, &err); apply_ui_css();
        }), nullptr);
        gtk_box_append(GTK_BOX(r), label(spins[i].text));
        gtk_box_append(GTK_BOX(r), sp);
        gtk_box_append(GTK_BOX(box), r);
    }
    gtk_box_append(GTK_BOX(box), tip(check("3D buttons", g_state.buttons.buttons_3d == "1", [](bool on) {
        g_state.buttons.buttons_3d = on ? "1" : "";
        std::string err; bcfg::save(g_state.buttons, &err); apply_ui_css();
    }), "The small buttons of the tabs (✕, +) and by the path (◀ ▶ ▾) raised like buttons; off: flat"));
    gtk_box_append(GTK_BOX(box), check("Tabs fill the whole width", g_state.buttons.tab_expand != "0", [](bool on) {
        g_state.buttons.tab_expand = on ? "1" : "0";
        std::string err; bcfg::save(g_state.buttons, &err); apply_ui_css();
    }));
    return box;
}

// General page layout: sections in framed cards. Inside a card every row is one line of a table with three
// columns: the label (right-aligned), the control (all controls of a card equally wide, exactly below each other)
// and an optional "Default" button. Check boxes and notes take the whole width below.
struct GenCard {
    GtkWidget *grid;
    int row;
    // shared by several cards of a page (Services): the labels and the fields line up from card to card
    GtkSizeGroup *labels = nullptr, *fields = nullptr;
    int field_w = 0;                                   // the width of every field (> 0 with `fields`)
};

bool gen_help_line(GtkWidget *grid, GtkWidget *option, int col, int span, int row, int indent);

void gen_add(GenCard &c, GtkWidget *w) {
    bool is_row = GTK_IS_BOX(w) && gtk_orientable_get_orientation(GTK_ORIENTABLE(w)) == GTK_ORIENTATION_HORIZONTAL &&
                  gtk_widget_get_first_child(w) && GTK_IS_LABEL(gtk_widget_get_first_child(w));
    if (!is_row) {
        // a description (a wrapped muted note) goes into the About card beside the card
        if (GTK_IS_LABEL(w) && gtk_widget_has_css_class(w, "gen-note") && gtk_label_get_wrap(GTK_LABEL(w)))
            if (auto *about = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(c.grid), "help-side"))) {
                void about_text(GtkWidget *, GtkWidget *);
                about_text(about, w);
                return;
            }
        // a note of the shared cards wraps at the width of the table (it does not stretch the card)
        if (c.labels && GTK_IS_LABEL(w) && gtk_label_get_wrap(GTK_LABEL(w))) {   // 30: see gen_help_line
            gtk_label_set_width_chars(GTK_LABEL(w), 30);
            gtk_label_set_max_width_chars(GTK_LABEL(w), 30);
        }
        gtk_grid_attach(GTK_GRID(c.grid), w, 0, c.row++, 3, 1);
        if (GTK_IS_CHECK_BUTTON(w) && gen_help_line(c.grid, w, 0, 3, c.row, 28)) c.row++;   // under the text of the check box
        return;
    }
    bool helped = gen_help_line(c.grid, w, 1, 2, c.row + 1, 0);   // under the control (the row itself is c.row)
    g_object_ref_sink(w);                               // the row box itself is not used: its parts go into the table
    std::vector<GtkWidget *> parts;
    for (GtkWidget *ch = gtk_widget_get_first_child(w); ch; ch = gtk_widget_get_next_sibling(ch)) parts.push_back(ch);
    for (GtkWidget *ch : parts) { g_object_ref(ch); gtk_box_remove(GTK_BOX(w), ch); }
    for (size_t i = 0; i < parts.size() && i < 3; ++i) {
        GtkWidget *ch = parts[i];
        if (i == 0) {
            gtk_widget_set_size_request(ch, -1, -1);
            gtk_label_set_xalign(GTK_LABEL(ch), 1.0f);
            gtk_widget_set_halign(ch, GTK_ALIGN_FILL);
            if (c.labels) gtk_size_group_add_widget(c.labels, ch);
        } else {
            gtk_widget_set_size_request(ch, -1, -1);
            gtk_widget_set_hexpand(ch, FALSE);
            gtk_widget_set_halign(ch, i == 1 ? GTK_ALIGN_FILL : GTK_ALIGN_START);
            if (i == 1 && c.fields) {                  // one width for the fields of all the cards
                gtk_widget_set_size_request(ch, c.field_w, -1);
                gtk_widget_set_halign(ch, GTK_ALIGN_START);   // exactly field_w, even where a long check box widens the column
                if (!GTK_IS_BOX(ch)) gtk_size_group_add_widget(c.fields, ch);
            }
        }
        gtk_widget_set_valign(ch, GTK_ALIGN_CENTER);
        gtk_grid_attach(GTK_GRID(c.grid), ch, static_cast<int>(i), c.row, 1, 1);
    }
    for (GtkWidget *ch : parts) g_object_unref(ch);
    g_object_unref(w);
    c.row += helped ? 2 : 1;
}

// A row without a label of its own: in the column of the fields (a check box, a state, buttons), so it stands
// under the fields and not at the edge of the card.
void gen_add_field(GenCard &c, GtkWidget *w) {
    if (c.labels) {                                    // the empty label keeps the column as wide as the others
        GtkWidget *empty = gtk_label_new("");
        gtk_size_group_add_widget(c.labels, empty);
        gtk_grid_attach(GTK_GRID(c.grid), empty, 0, c.row, 1, 1);
    }
    gtk_widget_set_halign(w, GTK_ALIGN_START);
    if (GTK_IS_LABEL(w)) {
        gtk_widget_set_halign(w, GTK_ALIGN_FILL);
        if (c.field_w > 0) {                           // a long text wraps at the fields' width
            gtk_widget_set_size_request(w, c.field_w, -1);
            gtk_label_set_wrap(GTK_LABEL(w), TRUE);
            gtk_label_set_width_chars(GTK_LABEL(w), 30);   // see gen_help_line
            gtk_label_set_max_width_chars(GTK_LABEL(w), 30);
        }
    }
    gtk_grid_attach(GTK_GRID(c.grid), w, 1, c.row++, 2, 1);
    if (g_object_get_data(G_OBJECT(w), "opt-help") && gen_help_line(c.grid, w, 1, 2, c.row, GTK_IS_CHECK_BUTTON(w) ? 28 : 0)) {
        if (c.labels) {
            GtkWidget *empty = gtk_label_new("");
            gtk_size_group_add_widget(c.labels, empty);
            gtk_grid_attach(GTK_GRID(c.grid), empty, 0, c.row, 1, 1);
        }
        c.row++;
    }
}

// The help of an option (Settings): the option has a short name; its help is a small muted line under it
// (gen_add / gen_add_field put it there) and a tooltip on the name and its control (a control's own tooltip
// stays). Both can be switched off: Settings → General → Behaviour (settings_desc, settings_tips).
bool settings_tips_on() { return g_state.buttons.settings_tips != "0"; }

GtkWidget *g_settings_tab = nullptr;   // Settings in a tab of the lister (Settings in a tab), while it is open
GtkWidget *g_page_win = nullptr;       // then: the window of the Buttons / File types page
GtkWidget *g_tab_buttons = nullptr;    // Settings in a tab: the box of its Buttons page (the editor or a launcher)
// The open Settings: the window, or the tab.
GtkWidget *settings_root() { return g_state.settings ? g_state.settings : g_settings_tab; }
bool settings_desc_on() { return g_state.buttons.settings_desc != "0"; }

void mark_tip(GtkWidget *w, const char *help) {
    g_object_set_data_full(G_OBJECT(w), "opt-help-tip", g_strdup(help), g_free);
    if (settings_tips_on()) gtk_widget_set_tooltip_text(w, help);
}

// The same help on several rows in a row: only a tooltip here, the line goes under the last of them.
GtkWidget *tooltip_only(GtkWidget *w) {
    g_object_set_data(G_OBJECT(w), "opt-help-noline", GINT_TO_POINTER(1));
    return w;
}

GtkWidget *tip(GtkWidget *w, const char *help) {
    g_object_set_data_full(G_OBJECT(w), "opt-help", g_strdup(help), g_free);
    if (GTK_IS_BOX(w)) {
        for (GtkWidget *ch = gtk_widget_get_first_child(w); ch; ch = gtk_widget_get_next_sibling(ch))
            if (ch == gtk_widget_get_first_child(w) || !gtk_widget_get_tooltip_text(ch)) mark_tip(ch, help);
    } else {
        mark_tip(w, help);
    }
    return w;
}

// The muted line under an option with help (tip), in the given columns of the card's table.
void about_help(GtkWidget *about, GtkWidget *option, const char *help);

// true = the help took the row `row` of the grid (false: none, or it went into the About card beside).
bool gen_help_line(GtkWidget *grid, GtkWidget *option, int col, int span, int row, int indent) {
    auto *help = static_cast<const char *>(g_object_get_data(G_OBJECT(option), "opt-help"));
    if (!help || g_object_get_data(G_OBJECT(option), "opt-help-noline")) return false;
    // a module of the Services page: the help is readable in the About card beside the module, not a small line
    if (auto *about = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(grid), "help-side"))) {
        about_help(about, option, help);
        return false;
    }
    GtkWidget *l = gtk_label_new(help);
    gtk_widget_add_css_class(l, "opt-help");
    if (GTK_IS_CHECK_BUTTON(option)) gtk_widget_add_css_class(l, "under-check");
    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(l), TRUE);
    // wraps at the width of the table and does not widen it; never narrower than 40 characters (GTK measured the
    // smallest height at the width of one character: absurdly tall, and it warned about it)
    gtk_label_set_width_chars(GTK_LABEL(l), 40);
    gtk_label_set_max_width_chars(GTK_LABEL(l), 40);
    gtk_widget_set_hexpand(l, FALSE);
    gtk_widget_set_margin_start(l, indent);
    gtk_widget_set_visible(l, settings_desc_on());
    // an empty fourth column takes the free width of the card: the line runs into it (it does not wrap at the
    // width of a narrow control), the controls keep their width
    if (!g_object_get_data(G_OBJECT(grid), "help-filler")) {
        GtkWidget *filler = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        gtk_widget_set_hexpand(filler, TRUE);
        gtk_grid_attach(GTK_GRID(grid), filler, 3, 0, 1, 1);
        g_object_set_data(G_OBJECT(grid), "help-filler", filler);
    }
    gtk_grid_attach(GTK_GRID(grid), l, col, row, 4 - col, 1);
    (void)span;
    return true;
}

// Settings → Behaviour switched the help: the open Settings window follows at once.
void apply_settings_help(GtkWidget *w) {
    for (GtkWidget *ch = gtk_widget_get_first_child(w); ch; ch = gtk_widget_get_next_sibling(ch)) {
        if (gtk_widget_has_css_class(ch, "opt-help")) gtk_widget_set_visible(ch, settings_desc_on());
        if (auto *t = static_cast<const char *>(g_object_get_data(G_OBJECT(ch), "opt-help-tip")))
            gtk_widget_set_tooltip_text(ch, settings_tips_on() ? t : nullptr);
        apply_settings_help(ch);
    }
}

GtkWidget *general_checks(std::initializer_list<GtkWidget *> items) {
    GtkWidget *g = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(g), 16);
    gtk_grid_set_row_spacing(GTK_GRID(g), 2);
    gtk_grid_set_column_homogeneous(GTK_GRID(g), TRUE);
    int i = 0;
    for (GtkWidget *w : items) { gtk_grid_attach(GTK_GRID(g), w, i % 2, i / 2, 1, 1); ++i; }
    return g;
}

// The columns of one lister from buttons.conf: "columns_left/right" or, in an older file, Size/Modified/Mode
// plus the old Owner / Group / Comment switches (they were the same for both listers).
// Settings → Listers → Columns "When another folder opens": buttons.conf [ui] fit_auto= + col_saved=.
// The columns' mode + the saved widths live in their own file (~/.config/opusfm/columns.conf): buttons.conf is
// written whole from memory, so an older OpusFM still running (it does not know col_saved) dropped them there.
static std::string columns_conf() {
    char *p = g_build_filename(g_get_user_config_dir(), "opusfm", "columns.conf", nullptr);
    std::string s = p;
    g_free(p);
    return s;
}

static std::vector<int> parse_widths(const char *s) {
    std::vector<int> w;
    gchar **parts = g_strsplit(s ? s : "", ",", -1);
    for (gchar **q = parts; q && *q; ++q) if (**q) w.push_back(atoi(*q));
    g_strfreev(parts);
    return w;
}

void apply_fit_auto(const bcfg::Config &c) {
    std::string mode = c.fit_auto;
    std::vector<int> w = parse_widths(c.col_saved.c_str());
    GKeyFile *kf = g_key_file_new();
    if (g_key_file_load_from_file(kf, columns_conf().c_str(), G_KEY_FILE_NONE, nullptr)) {   // wins over buttons.conf
        if (gchar *m = g_key_file_get_string(kf, "columns", "mode", nullptr)) { mode = m; g_free(m); }
        if (gchar *ws = g_key_file_get_string(kf, "columns", "widths", nullptr)) {
            if (auto v = parse_widths(ws); !v.empty()) w = v;
            g_free(ws);
        }
    }
    g_key_file_free(kf);
    FilePanel::auto_fit_ = mode == "0" ? 0 : mode == "reset" ? 2 : mode == "saved" ? 3 : 1;
    if (!w.empty()) FilePanel::saved_widths_ = w;
}

void save_fit_auto() {
    int m = FilePanel::auto_fit_;
    g_state.buttons.fit_auto = m == 1 ? "1" : m == 2 ? "reset" : m == 3 ? "saved" : "0";
    std::string w;
    for (int x : FilePanel::saved_widths_) w += (w.empty() ? "" : ",") + std::to_string(x);
    if (!w.empty()) g_state.buttons.col_saved = w;
    std::string err;
    bcfg::save(g_state.buttons, &err);
    GKeyFile *kf = g_key_file_new();
    g_key_file_set_comment(kf, nullptr, nullptr, " OpusFM: Settings → Listers → Columns \"When another folder opens\" "
                                                 "(1 fit, reset, saved, 0 keep) and the saved widths (Name, Size, … px; "
                                                 "0 = GTK's own width by the contents)", nullptr);
    g_key_file_set_string(kf, "columns", "mode", g_state.buttons.fit_auto.c_str());
    if (!w.empty()) g_key_file_set_string(kf, "columns", "widths", w.c_str());
    if (!g_key_file_save_to_file(kf, columns_conf().c_str(), nullptr)) dlog("columns: cannot write %s", columns_conf().c_str());
    g_key_file_free(kf);
}

void columns_of(int side, bool on[FilePanel::kColumns]) {
    const std::string &s = side == 0 ? g_state.buttons.columns_left : g_state.buttons.columns_right;
    if (s.empty()) {
        for (int i = 0; i < FilePanel::kColumns; ++i) on[i] = i < 3;
        on[3] = g_state.buttons.col_owner == "1";
        on[4] = g_state.buttons.col_group == "1";
        on[5] = g_state.buttons.col_comment == "1";
        return;
    }
    std::string list = "," + s + ",";
    for (int i = 0; i < FilePanel::kColumns; ++i)
        on[i] = list.find("," + std::string(FilePanel::column_key(i)) + ",") != std::string::npos;
}

void save_columns(int side, const bool on[FilePanel::kColumns]) {
    std::string s = "name";                                // never empty: "" would mean "an old file"
    for (int i = 0; i < FilePanel::kColumns; ++i)
        if (on[i]) s += std::string(",") + FilePanel::column_key(i);
    (side == 0 ? g_state.buttons.columns_left : g_state.buttons.columns_right) = s;
    std::string err;
    bcfg::save(g_state.buttons, &err);
}

// The order of the columns after Name (buttons.conf column_order); unknown or missing keys keep their default place.
void column_order(int order[FilePanel::kColumns]) {
    std::vector<int> o;
    const std::string &s = g_state.buttons.column_order;
    size_t at = 0;
    while (at <= s.size() && !s.empty()) {
        size_t e = s.find(',', at);
        std::string k = s.substr(at, e == std::string::npos ? std::string::npos : e - at);
        for (int i = 0; i < FilePanel::kColumns; ++i)
            if (k == FilePanel::column_key(i) && std::find(o.begin(), o.end(), i) == o.end()) o.push_back(i);
        if (e == std::string::npos) break;
        at = e + 1;
    }
    for (int i = 0; i < FilePanel::kColumns; ++i)          // a column the file does not name (e.g. a new one) goes last
        if (std::find(o.begin(), o.end(), i) == o.end()) o.push_back(i);
    for (int k = 0; k < FilePanel::kColumns; ++k) order[k] = o[k];
}

void save_order(const int order[FilePanel::kColumns]) {
    std::string s;
    for (int k = 0; k < FilePanel::kColumns; ++k) s += std::string(k ? "," : "") + FilePanel::column_key(order[k]);
    g_state.buttons.column_order = s;
    std::string err;
    bcfg::save(g_state.buttons, &err);
}

// Settings → General → Columns: a row per column in the order of the lists, a tick for the left and for the right
// lister, ▲ ▼ move the column (in both listers). The rows are built again after a move.
void fill_columns_table(GtkWidget *g) {
    while (GtkWidget *ch = gtk_widget_get_first_child(g)) gtk_grid_remove(GTK_GRID(g), ch);
    const char *heads[] = {"", "Left lister", "Right lister", "Order"};
    for (int c = 0; c < 4; ++c) {
        GtkWidget *h = gtk_label_new(heads[c]);
        gtk_widget_add_css_class(h, "dim-label");
        gtk_grid_attach(GTK_GRID(g), h, c, 0, c == 3 ? 2 : 1, 1);
    }
    GtkWidget *nm = gtk_label_new("Name (always first)");
    gtk_label_set_xalign(GTK_LABEL(nm), 1.0f);
    gtk_widget_add_css_class(nm, "dim-label");
    gtk_grid_attach(GTK_GRID(g), nm, 0, 1, 1, 1);
    bool now[2][FilePanel::kColumns];
    columns_of(0, now[0]);
    columns_of(1, now[1]);
    int order[FilePanel::kColumns];
    column_order(order);
    for (int k = 0; k < FilePanel::kColumns; ++k) {
        int i = order[k];
        GtkWidget *l = gtk_label_new(FilePanel::column_title(i));
        gtk_label_set_xalign(GTK_LABEL(l), 1.0f);
        gtk_grid_attach(GTK_GRID(g), l, 0, k + 2, 1, 1);
        for (int side = 0; side < 2; ++side) {
            GtkWidget *cb = gtk_check_button_new();
            gtk_widget_set_halign(cb, GTK_ALIGN_CENTER);
            gtk_check_button_set_active(GTK_CHECK_BUTTON(cb), now[side][i]);
            g_object_set_data(G_OBJECT(cb), "col", GINT_TO_POINTER(i));
            g_signal_connect(cb, "toggled", G_CALLBACK(+[](GtkCheckButton *b, gpointer side_p) {
                int side = GPOINTER_TO_INT(side_p);           // (one per line: a comma here would split the macro)
                int i = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "col"));
                bool on[FilePanel::kColumns];
                columns_of(side, on);
                on[i] = gtk_check_button_get_active(b);
                FilePanel::set_columns(side, on);
                save_columns(side, on);
            }), GINT_TO_POINTER(side));
            gtk_grid_attach(GTK_GRID(g), cb, side + 1, k + 2, 1, 1);
        }
        for (int dir = -1; dir <= 1; dir += 2) {
            GtkWidget *mv = gtk_button_new_with_label(dir < 0 ? "▲" : "▼");
            gtk_widget_add_css_class(mv, "flat");
            gtk_widget_set_tooltip_text(mv, dir < 0 ? "Move the column to the left" : "Move the column to the right");
            gtk_widget_set_sensitive(mv, dir < 0 ? k > 0 : k < FilePanel::kColumns - 1);
            g_object_set_data(G_OBJECT(mv), "pos", GINT_TO_POINTER(k));
            g_object_set_data(G_OBJECT(mv), "grid", g);
            g_signal_connect(mv, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer dir_p) {
                int k = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "pos"));
                int to = k + GPOINTER_TO_INT(dir_p);
                int o[FilePanel::kColumns];
                column_order(o);
                if (to < 0 || to >= FilePanel::kColumns) return;
                std::swap(o[k], o[to]);
                FilePanel::set_order(o);
                save_order(o);
                GtkWidget *grid = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(b), "grid"));
                g_idle_add(+[](gpointer gp) -> gboolean {      // not inside the click of a button that goes away
                    fill_columns_table(static_cast<GtkWidget *>(gp));
                    g_object_unref(gp);
                    return G_SOURCE_REMOVE;
                }, g_object_ref(grid));
            }), GINT_TO_POINTER(dir));
            gtk_grid_attach(GTK_GRID(g), mv, dir < 0 ? 3 : 4, k + 2, 1, 1);
        }
    }
    GtkWidget *note = gtk_label_new("A click on the header of Extension or Type sorts by the type of the files.");
    gtk_label_set_xalign(GTK_LABEL(note), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(note), TRUE);
    gtk_widget_add_css_class(note, "gen-note");
    gtk_widget_set_margin_top(note, 6);
    gtk_grid_attach(GTK_GRID(g), note, 0, FilePanel::kColumns + 2, 5, 1);
}

GtkWidget *columns_table() {
    GtkWidget *g = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(g), 24);
    gtk_grid_set_row_spacing(GTK_GRID(g), 2);
    fill_columns_table(g);
    return g;
}

GtkWidget *card_page(int n, GtkWidget **cols);
bool g_settings_narrow = false;     // Settings built for a tab of the lister: the cards in one column

// ---- magnet links of the system → OpusFM (Settings → Services → Torrents): ~/.config/mimeapps.list, the key of
// x-scheme-handler/magnet in [Default Applications] points to org.example.OpusFM.magnet.desktop (installed with
// OpusFM). Its old name opusfm-magnet.desktop (up to 0.8.275) is moved to the new one at the start.
constexpr const char *kMagnetDesktop = "org.example.OpusFM.magnet.desktop";
constexpr const char *kMagnetDesktopOld = "opusfm-magnet.desktop";

std::string mimeapps_file() {
    gchar *f = g_build_filename(g_get_user_config_dir(), "mimeapps.list", nullptr);
    std::string s = f;
    g_free(f);
    return s;
}

bool magnet_is_ours() {
    GKeyFile *kf = g_key_file_new();
    bool ours = false;
    if (g_key_file_load_from_file(kf, mimeapps_file().c_str(), G_KEY_FILE_KEEP_COMMENTS, nullptr)) {
        gchar *v = g_key_file_get_string(kf, "Default Applications", "x-scheme-handler/magnet", nullptr);
        ours = v && (std::strstr(v, kMagnetDesktop) == v || std::strstr(v, kMagnetDesktopOld) == v);
        g_free(v);
    }
    g_key_file_free(kf);
    return ours;
}

bool set_magnet_handler(bool on, std::string *err);

// The magnet links went to the old name of the desktop file: the same choice with the new name.
void move_old_magnet_handler() {
    GKeyFile *kf = g_key_file_new();
    bool old = false;
    if (g_key_file_load_from_file(kf, mimeapps_file().c_str(), G_KEY_FILE_NONE, nullptr)) {
        gchar *v = g_key_file_get_string(kf, "Default Applications", "x-scheme-handler/magnet", nullptr);
        old = v && std::strstr(v, kMagnetDesktopOld) == v;
        g_free(v);
    }
    g_key_file_free(kf);
    if (old) set_magnet_handler(true, nullptr);
}

// on: OpusFM opens magnet links; off: the entry goes away (what the system had before applies again).
bool set_magnet_handler(bool on, std::string *err) {
    GKeyFile *kf = g_key_file_new();
    std::string file = mimeapps_file();
    g_key_file_load_from_file(kf, file.c_str(), static_cast<GKeyFileFlags>(G_KEY_FILE_KEEP_COMMENTS |
                                                                        G_KEY_FILE_KEEP_TRANSLATIONS), nullptr);
    if (on) {
        g_key_file_set_string(kf, "Default Applications", "x-scheme-handler/magnet", (std::string(kMagnetDesktop) + ";").c_str());
        g_key_file_set_string(kf, "Default Applications", "application/x-bittorrent", (std::string(kMagnetDesktop) + ";").c_str());
    } else if (magnet_is_ours()) {
        g_key_file_remove_key(kf, "Default Applications", "x-scheme-handler/magnet", nullptr);
        g_key_file_remove_key(kf, "Default Applications", "application/x-bittorrent", nullptr);
    }
    GError *e = nullptr;
    bool ok = g_key_file_save_to_file(kf, file.c_str(), &e);
    if (!ok && err) *err = e ? e->message : "?";
    g_clear_error(&e);
    g_key_file_free(kf);
    return ok;
}

// ---- pictures, Markdown and text files of the system → the viewer of OpusFM (Settings → File types): what other
// programs open (Firefox, Tox …, the "Open with" window of the desktop portal) without asking. Two places: the key
// of each type in [Default Applications] of ~/.config/mimeapps.list (programs that open files themselves) and the
// portal's own memory of the choice (the table desktop-used-apps of the permission store: the portal looks only
// there for files, and asks until the same program was chosen 3 times). Only for this user, only when ticked.
constexpr const char *kViewerDesktop = "org.example.OpusFM.viewer.desktop";
constexpr const char *kViewerId = "org.example.OpusFM.viewer";   // the portal's name of it (without .desktop)

enum class ViewerGroup { Pictures, Markdown, Text };

const std::vector<const char *> &viewer_types(ViewerGroup g) {    // as in org.example.OpusFM.viewer.desktop
    static const std::vector<const char *> pictures = {
        "image/png", "image/jpeg", "image/gif", "image/webp", "image/bmp", "image/tiff", "image/svg+xml",
        "image/x-icon", "image/vnd.microsoft.icon", "image/avif", "image/heif", "image/jxl", "image/x-tga",
        "image/x-portable-anymap"};
    static const std::vector<const char *> markdown = {"text/markdown", "text/x-markdown"};
    static const std::vector<const char *> text = {
        "text/plain", "text/x-log", "text/csv", "text/x-readme", "application/json", "application/xml", "text/xml",
        "application/x-yaml", "application/toml", "text/x-python", "text/x-csrc", "text/x-chdr", "text/x-c++src",
        "text/x-c++hdr", "application/x-shellscript"};
    return g == ViewerGroup::Pictures ? pictures : g == ViewerGroup::Markdown ? markdown : text;
}

// Ticked = every type of the group goes to the viewer of OpusFM in mimeapps.list.
bool viewer_is_ours(ViewerGroup g) {
    GKeyFile *kf = g_key_file_new();
    bool ours = g_key_file_load_from_file(kf, mimeapps_file().c_str(), G_KEY_FILE_NONE, nullptr);
    for (const char *t : viewer_types(g)) {
        gchar *v = ours ? g_key_file_get_string(kf, "Default Applications", t, nullptr) : nullptr;
        ours = v && std::strstr(v, kViewerDesktop) == v;
        g_free(v);
        if (!ours) break;
    }
    g_key_file_free(kf);
    return ours;
}

// The portal's memory for `type` (programs outside a sandbox, app id ""): on = OpusFM, chosen "3 of 3 times";
// off = forgotten, but only when it is OpusFM (another program chosen there stays).
void viewer_portal_choice(const char *type, bool on) {
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
    if (!bus) return;
    const char *name = "org.freedesktop.impl.portal.PermissionStore", *path = "/org/freedesktop/impl/portal/PermissionStore";
    if (on) {
        const char *perms[] = {kViewerId, "3", "3", nullptr};
        GVariant *r = g_dbus_connection_call_sync(bus, name, path, name, "SetPermission",
                                                  g_variant_new("(sbss^as)", "desktop-used-apps", TRUE, type, "", perms),
                                                  nullptr, G_DBUS_CALL_FLAGS_NONE, 3000, nullptr, nullptr);
        if (r) g_variant_unref(r);
    } else {
        bool ours = false;
        if (GVariant *r = g_dbus_connection_call_sync(bus, name, path, name, "Lookup",
                                                      g_variant_new("(ss)", "desktop-used-apps", type),
                                                      G_VARIANT_TYPE("(a{sas}v)"), G_DBUS_CALL_FLAGS_NONE, 3000, nullptr, nullptr)) {
            GVariant *apps = g_variant_get_child_value(r, 0);
            const gchar **perms = nullptr;
            if (g_variant_lookup(apps, "", "^a&s", &perms)) {
                ours = perms && perms[0] && std::strcmp(perms[0], kViewerId) == 0;
                g_free(perms);
            }
            g_variant_unref(apps);
            g_variant_unref(r);
        }
        if (ours)
            if (GVariant *r = g_dbus_connection_call_sync(bus, name, path, name, "DeletePermission",
                                                          g_variant_new("(sss)", "desktop-used-apps", type, ""),
                                                          nullptr, G_DBUS_CALL_FLAGS_NONE, 3000, nullptr, nullptr))
                g_variant_unref(r);
    }
    g_object_unref(bus);
}

// on: other programs open the group's files in the viewer of OpusFM; off: our entries go away (what the system
// had before applies again; a type set to another program meanwhile is left alone).
bool set_viewer_handler(ViewerGroup g, bool on, std::string *err) {
    GKeyFile *kf = g_key_file_new();
    std::string file = mimeapps_file();
    g_key_file_load_from_file(kf, file.c_str(), static_cast<GKeyFileFlags>(G_KEY_FILE_KEEP_COMMENTS |
                                                                        G_KEY_FILE_KEEP_TRANSLATIONS), nullptr);
    for (const char *t : viewer_types(g)) {
        if (on) {
            g_key_file_set_string(kf, "Default Applications", t, (std::string(kViewerDesktop) + ";").c_str());
        } else {
            gchar *v = g_key_file_get_string(kf, "Default Applications", t, nullptr);
            if (v && std::strstr(v, kViewerDesktop) == v) g_key_file_remove_key(kf, "Default Applications", t, nullptr);
            g_free(v);
        }
        viewer_portal_choice(t, on);
    }
    GError *e = nullptr;
    bool ok = g_key_file_save_to_file(kf, file.c_str(), &e);
    if (!ok && err) *err = e ? e->message : "?";
    g_clear_error(&e);
    g_key_file_free(kf);
    return ok;
}

// The Transmission address and password for the torrents tab; the password comes from the keyring (read once,
// `reload` = again after Settings → Services saved it).
void torrent_server(bool reload) {
    static bool loaded = false;
    static std::string pass;
    if (!loaded || reload) {
        loaded = true;
        pass = connections::has_keyring() ? connections::secret_lookup("torrent") : g_state.buttons.torrent_pass;
    }
    torrentpane::set_server(g_state.buttons.torrent_url, g_state.buttons.torrent_user, pass);
}

// The local folder of the active lister and its selected files (Git functions); false = not a local folder.
bool git_target(std::string *dir, std::vector<std::string> *files) {
    FilePanel &p = active_panel();
    GFile *d = p.current_dir();
    char *path = d ? g_file_get_path(d) : nullptr;
    if (!path || p.is_chat()) {
        g_free(path);
        fileops::show_message(p.window(), "Git", "Git works in a local folder of a repository.");
        return false;
    }
    *dir = path;
    g_free(path);
    for (GFile *f : p.selected_files()) {
        if (char *fp = g_file_get_path(f)) {
            files->push_back(fp);
            g_free(fp);
        }
        g_object_unref(f);
    }
    return true;
}

void github_account(bool reload);

// git_publish: the folder of the active lister becomes a repository on GitHub of the same name: git init (when it is
// none yet), everything added, the first commit, the repository created (private / public asked), origin, push.
void git_publish() {
    std::string dir;
    std::vector<std::string> files;
    if (!git_target(&dir, &files)) return;
    if (!githubpane::available()) {
        fileops::show_message(active_panel().window(), "Publish", "This OpusFM was built without GitHub (USE flag \"github\").");
        return;
    }
    github_account(false);
    std::string name = dir.substr(dir.find_last_of('/') + 1);
    GtkWindow *w = active_panel().window();
    fileops::ask(w, "Publish on GitHub", "Put the folder \"" + name + "\" on GitHub as the repository \"" + name +
                 "\"?\nEverything in it is committed (a .gitignore keeps things out) and pushed.",
                 {"Cancel", "Private", "Public"}, 1, 0, [dir, name, w](int answer) {
        if (answer != 1 && answer != 2) return;
        bool priv = answer == 1;
        fileops::prompt_text(w, "Publish on GitHub", ("Description of " + name + " (may stay empty):").c_str(), "",
                             [dir, name, w, priv](const std::string &desc) {
        auto fail = [w](const std::string &step, const std::string &out) {
            fileops::show_message(w, "Publish: " + step + " failed", out.empty() ? "git ended with an error." : out);
        };
        auto again = [] {
            for (int i = 0; i < 2; ++i)
                if (g_state.lister[i]) g_state.lister[i]->current().reload();
        };
        bool has_git = g_file_test((dir + "/.git").c_str(), G_FILE_TEST_EXISTS);
        auto after_init = [dir, name, priv, desc, w, fail, again](int st0, const std::string &o0) {
            if (st0 != 0) { fail("git init", o0); return; }
            gitops::run(dir, {"add", "-A"}, [dir, name, priv, desc, w, fail, again](int st1, const std::string &o1) {
                if (st1 != 0) { fail("git add", o1); return; }
                gitops::run(dir, {"commit", "-m", "Initial commit"}, [dir, name, priv, desc, w, fail, again](int st2, const std::string &o2) {
                    if (st2 != 0 && o2.find("nothing to commit") == std::string::npos) {
                        fail("git commit", o2.find("tell me who you are") != std::string::npos
                                               ? o2 + "\nSet your name once: git config --global user.name \"…\" and "
                                                      "git config --global user.email \"…\""
                                               : o2);
                        return;
                    }
                    githubpane::create_repo(name, priv, desc, [dir, name, w, fail, again](bool ok, const std::string &ssh,
                                                                                       const std::string &https, const std::string &m) {
                        if (!ok) { fail("creating the repository on GitHub", m); return; }
                        std::string url = g_state.buttons.github_https == "1" ? https : ssh;
                        gitops::run(dir, {"remote", "add", "origin", url}, [dir, url, name, w, fail, again](int st3, const std::string &) {
                            auto push = [dir, name, w, fail, again](int st4, const std::string &o4) {
                                if (st4 != 0) { fail("git remote", o4); return; }
                                gitops::run(dir, {"push", "-u", "origin", "HEAD"}, [name, w, fail, again](int st5, const std::string &o5) {
                                    again();
                                    if (st5 != 0) { fail("git push", o5); return; }
                                    githubpane::refresh_all();          // the new repository in the GitHub tab
                                    fileops::show_message(w, "Publish", name + " is on GitHub now.", fileops::MsgKind::Success);
                                });
                            };
                            if (st3 == 0) push(0, "");
                            else gitops::run(dir, {"remote", "set-url", "origin", url}, push);   // origin was there
                        });
                    });
                });
            });
        };
        if (has_git) after_init(0, "");
        else gitops::run(dir, {"init", "-b", "main"}, after_init);
        }, true);
    });
}

// The GitHub account for the GitHub tab; the token comes from the keyring (read once, `reload` after Settings).
void github_account(bool reload) {
    static bool loaded = false;
    static std::string token;
    if (!loaded || reload) {
        loaded = true;
        token = connections::has_keyring() ? connections::secret_lookup("github") : g_state.buttons.github_token;
    }
    githubpane::set_account(g_state.buttons.github_user, token, g_state.buttons.github_https != "1");
}

// A card of the settings pages: a title and a table of rows (see gen_add).
// A column of settings cards shown: every card gets the width of the widest one (see gen_card).
void fit_cards(GtkWidget *column, gpointer) {
    std::vector<GtkWidget *> cards;
    int widest = 0;
    for (GtkWidget *r = gtk_widget_get_first_child(column); r; r = gtk_widget_get_next_sibling(r)) {
        GtkWidget *card = GTK_IS_BOX(r) ? gtk_widget_get_first_child(r) : nullptr;
        if (!card || !gtk_widget_has_css_class(card, "gen-card")) continue;
        gtk_widget_set_size_request(card, -1, -1);
        int mn = 0, nat = 0;
        gtk_widget_measure(card, GTK_ORIENTATION_HORIZONTAL, -1, &mn, &nat, nullptr, nullptr);
        widest = std::max(widest, nat);
        cards.push_back(card);
    }
    for (GtkWidget *card : cards) gtk_widget_set_size_request(card, widest, -1);
}

GtkWidget *info_card(const char *title, std::initializer_list<GtkWidget *> labels);

// A card of the settings: a row in `col` with the card and, beside it, its About card (the descriptions of the
// card and the help of its options, shown once there is something in it). The cards of a column are equally wide,
// so the About cards line up.
GenCard gen_card(GtkWidget *col, const char *title) {
    // a row per card: the card, its About card beside it. Not a GtkGrid: it measures the height of wrapped text
    // inconsistently (GTK warns "natural size must be >= min size"). A size group is not enough either (a box
    // shares out a row by the height of its text), so when the column is shown every card gets the width of the
    // widest one as its fixed width: the About cards take the rest and line up at any width of the window.
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_box_append(GTK_BOX(col), row);
    if (!g_object_get_data(G_OBJECT(col), "cards-fit")) {
        g_object_set_data(G_OBJECT(col), "cards-fit", GINT_TO_POINTER(1));
        g_signal_connect(col, "map", G_CALLBACK(fit_cards), nullptr);
    }
    GtkWidget *c = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_hexpand(c, FALSE);
    gtk_widget_add_css_class(c, "gen-card");
    GtkWidget *h = gtk_label_new(title);
    gtk_label_set_xalign(GTK_LABEL(h), 0.0f);
    gtk_widget_add_css_class(h, "gen-card-title");
    gtk_box_append(GTK_BOX(c), h);
    GtkWidget *g = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(g), 10);
    gtk_grid_set_row_spacing(GTK_GRID(g), 6);
    gtk_widget_set_halign(g, GTK_ALIGN_START);       // the controls from the left edge, never spread out
    gtk_box_append(GTK_BOX(c), g);
    gtk_box_append(GTK_BOX(row), c);
    GtkWidget *about = info_card("About", {});
    gtk_widget_set_visible(about, FALSE);             // until a description or a help comes
    auto *same_about = static_cast<GtkSizeGroup *>(g_object_get_data(G_OBJECT(col), "about-width"));
    if (!same_about) {                                // the About cards too: one minimum and natural width
        same_about = gtk_size_group_new(GTK_SIZE_GROUP_HORIZONTAL);
        g_object_set_data_full(G_OBJECT(col), "about-width", same_about, g_object_unref);
    }
    gtk_size_group_add_widget(same_about, about);
    gtk_box_append(GTK_BOX(row), about);
    g_object_set_data(G_OBJECT(g), "help-side", about);
    return GenCard{g, 0};
}

struct TorrentUi { GtkWidget *url = nullptr, *user = nullptr, *pass = nullptr, *status = nullptr; };
TorrentUi g_tui;

GtkWidget *entry_row(const char *label, GtkWidget *entry) {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(row), gtk_label_new(label));
    gtk_widget_set_hexpand(entry, TRUE);
    gtk_widget_set_size_request(entry, 320, -1);
    gtk_box_append(GTK_BOX(row), entry);
    return row;
}

void torrent_save(GtkButton *btn, gpointer forget) {
    g_state.buttons.torrent_url = gtk_editable_get_text(GTK_EDITABLE(g_tui.url));
    g_state.buttons.torrent_user = gtk_editable_get_text(GTK_EDITABLE(g_tui.user));
    std::string pw = gtk_editable_get_text(GTK_EDITABLE(g_tui.pass));
    std::string said = "Saved.";
    if (forget || !pw.empty()) {                      // empty field = the saved password stays
        if (forget) pw.clear();
        if (connections::has_keyring()) {
            if (!connections::secret_store("torrent", pw)) said = "Saved, but the keyring did not take the password.";
        } else {
            g_state.buttons.torrent_pass = pw;        // no keyring: in buttons.conf
        }
        if (forget) said = "The password is forgotten.";
    }
    std::string err;
    if (!bcfg::save(g_state.buttons, &err)) said = "Cannot save: " + err;
    torrent_server(true);
    gtk_editable_set_text(GTK_EDITABLE(g_tui.pass), "");
    gtk_label_set_text(GTK_LABEL(g_tui.status), said.c_str());
    if (said.rfind("Cannot", 0) != 0) settingsui::flash_saved(GTK_WIDGET(btn));
}

// ---- Settings → Services → Claude ----
struct ClaudeUi { GtkWidget *path = nullptr, *email = nullptr, *status = nullptr, *found = nullptr, *voice = nullptr,
                  *usage = nullptr; };
ClaudeUi g_clui;

// Settings → Services → Speech: after each sentence (with its pause) or at the end
void voice_mode_apply(const bcfg::Config &c) {
    double pause = c.voice_pause.empty() ? 0.8 : g_ascii_strtod(c.voice_pause.c_str(), nullptr);
    listen::set_mode(c.voice_mode != "end", pause > 0 ? pause : 0.8);
}

void claude_apply() {
    claudepane::set_config(g_state.buttons.claude_path, g_state.buttons.claude_model, g_state.buttons.claude_perm,
                           g_state.buttons.claude_effort);
    claudepane::set_voice(g_state.buttons.claude_voice_model, g_state.buttons.claude_voice_lang);
    claudepane::set_voice_enabled(g_state.buttons.voice_off != "1");
    voice_mode_apply(g_state.buttons);
}

// Who is logged in (claude auth status), shown in the settings.
void claude_show_status() {
    if (!g_clui.status) return;
    std::string prog = claudepane::program();
    if (g_clui.found)
        gtk_label_set_text(GTK_LABEL(g_clui.found), prog.empty() ? "Program: not found (install Claude Code)"
                                                                 : ("Program: " + prog).c_str());
    gtk_label_set_text(GTK_LABEL(g_clui.status), "Asking Claude who is logged in…");
    claudepane::auth_status([](const claudepane::Auth &a) {
        if (!g_clui.status) return;                       // the settings were closed meanwhile
        std::string t;
        if (!a.err.empty()) t = "Cannot ask: " + a.err;
        else if (!a.logged_in) t = "Not logged in.";
        else {
            t = "Logged in: " + (a.email.empty() ? std::string("(no e-mail)") : a.email);
            if (!a.org.empty()) t += "  ·  " + a.org;
            if (!a.method.empty()) t += "\n" + a.method;
            if (!a.expires.empty()) t += "  ·  the login is valid until " + a.expires.substr(0, 10);
        }
        gtk_label_set_text(GTK_LABEL(g_clui.status), t.c_str());
    });
}

void claude_save_fields() {
    g_state.buttons.claude_path = gtk_editable_get_text(GTK_EDITABLE(g_clui.path));
    g_state.buttons.claude_email = gtk_editable_get_text(GTK_EDITABLE(g_clui.email));
    if (g_clui.voice) g_state.buttons.claude_voice_model = gtk_editable_get_text(GTK_EDITABLE(g_clui.voice));
    std::string err;
    bcfg::save(g_state.buttons, &err);
    claude_apply();
}

// Log in / out: claude does it in a terminal (the browser opens for the login; the e-mail is filled in there).
void claude_auth(GtkButton *b, gpointer logout) {
    claude_save_fields();
    std::string prog = claudepane::program();
    if (prog.empty()) {
        gtk_label_set_text(GTK_LABEL(g_clui.status), "The program claude was not found.");
        return;
    }
    std::vector<std::string> argv = {prog, "auth", logout ? "logout" : "login"};
    if (!logout && !g_state.buttons.claude_email.empty()) {
        argv.push_back("--email");
        argv.push_back(g_state.buttons.claude_email);
    }
    termwin::open(GTK_WINDOW(gtk_widget_get_root(GTK_WIDGET(b))), g_get_home_dir(), argv,
                  logout ? "Claude: log out" : "Claude: log in", true);
    gtk_label_set_text(GTK_LABEL(g_clui.status), logout ? "Logging out in the terminal… then press Check."
                                                        : "Finish the login in the browser, then press Check.");
}

struct GithubUi { GtkWidget *user = nullptr, *token = nullptr, *status = nullptr; };
GithubUi g_ghui;

void github_save(GtkButton *btn, gpointer forget) {
    g_state.buttons.github_user = gtk_editable_get_text(GTK_EDITABLE(g_ghui.user));
    std::string tok = gtk_editable_get_text(GTK_EDITABLE(g_ghui.token));
    std::string said = "Saved.";
    if (forget || !tok.empty()) {
        if (forget) tok.clear();
        if (connections::has_keyring()) {
            if (!connections::secret_store("github", tok)) said = "Saved, but the keyring did not take the token.";
        } else {
            g_state.buttons.github_token = tok;
        }
        if (forget) said = "The token is forgotten.";
    }
    std::string err;
    if (!bcfg::save(g_state.buttons, &err)) said = "Cannot save: " + err;
    github_account(true);
    gtk_editable_set_text(GTK_EDITABLE(g_ghui.token), "");
    gtk_label_set_text(GTK_LABEL(g_ghui.status), said.c_str());
    if (said.rfind("Cannot", 0) != 0) settingsui::flash_saved(GTK_WIDGET(btn));
}


// The text labels of the cards beside a module: the same font as the rest of the page, wrapped.
void side_label(GtkWidget *l) {
    gtk_widget_remove_css_class(l, "gen-note");
    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    gtk_label_set_yalign(GTK_LABEL(l), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(l), PANGO_WRAP_WORD_CHAR);   // long paths break too
    // small natural width: the card beside keeps its full width (all cards of a page equally wide, the About
    // cards line up); the About card takes the rest of the row and its text wraps at that width
    gtk_label_set_width_chars(GTK_LABEL(l), 24);
    gtk_label_set_max_width_chars(GTK_LABEL(l), 24);
}

// A card with a title for the side of a module row; `labels` go into it.
GtkWidget *info_card(const char *title, std::initializer_list<GtkWidget *> labels) {
    GtkWidget *c = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_add_css_class(c, "gen-card");
    gtk_widget_set_hexpand(c, TRUE);
    GtkWidget *h = gtk_label_new(title);
    gtk_label_set_xalign(GTK_LABEL(h), 0.0f);
    gtk_widget_add_css_class(h, "gen-card-title");
    gtk_box_append(GTK_BOX(c), h);
    g_object_set_data(G_OBJECT(c), "about-last", h);
    for (GtkWidget *l : labels) {
        side_label(l);
        gtk_box_append(GTK_BOX(c), l);
    }
    return c;
}

// The About card beside the module card `c` (in `parent`): the help of the module's options goes into it
// (gen_help_line), its description on top (about_text).
GtkWidget *about_card(GenCard &c) {
    return static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(c.grid), "help-side"));
}

// The description of the module: above the help of the options.
void about_text(GtkWidget *about, GtkWidget *l) {
    side_label(l);
    gtk_widget_set_visible(about, TRUE);
    auto *last = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(about), "about-last"));
    gtk_box_insert_child_after(GTK_BOX(about), l, last);
    g_object_set_data(G_OBJECT(about), "about-last", l);
}

// The help of an option: its name in bold, the help under it.
void about_help(GtkWidget *about, GtkWidget *option, const char *help) {
    if (!settings_desc_on()) return;                  // Settings → Behaviour: no descriptions (the tooltip stays)
    gtk_widget_set_visible(about, TRUE);
    std::string name;
    if (GTK_IS_CHECK_BUTTON(option)) {
        if (const char *t = gtk_check_button_get_label(GTK_CHECK_BUTTON(option))) name = t;
    } else if (GtkWidget *first = GTK_IS_BOX(option) ? gtk_widget_get_first_child(option) : nullptr; first && GTK_IS_LABEL(first)) {
        name = gtk_label_get_text(GTK_LABEL(first));
    }
    gchar *n = g_markup_escape_text(name.c_str(), -1), *h = g_markup_escape_text(help, -1);
    std::string mk = name.empty() ? std::string(h) : std::string("<b>") + n + "</b>\n" + h;
    g_free(n);
    g_free(h);
    GtkWidget *l = gtk_label_new(nullptr);
    gtk_label_set_markup(GTK_LABEL(l), mk.c_str());
    side_label(l);
    gtk_widget_set_margin_top(l, 4);
    gtk_box_append(GTK_BOX(about), l);
}

// Settings → Services → Speech: dictation on / off, its model and language, the download of a model and what is
// missing. The microphones (Claude tab, notes, the report, Tox) come only when all is there.
struct SpeechUi { GtkWidget *state = nullptr, *bar = nullptr, *progress = nullptr, *get = nullptr, *pick = nullptr; };
SpeechUi g_spui;

void speech_show() {
    if (!g_spui.state) return;
    std::string model = claudepane::voice_model();
    std::string t;
    t += speech::whisper_found() ? "✓ whisper-cli (whisper.cpp) is installed\n"
                                 : "✗ whisper-cli is missing: install app-accessibility/whisper-cpp (USE flag \"whisper\" of OpusFM)\n";
    t += speech::recorder_found() ? "✓ a recorder (pw-record / parecord) is there\n"
                                  : "✗ no recorder: install PipeWire (pw-record) or PulseAudio (parecord)\n";
    t += model.empty() ? "✗ no speech model: download one below\n" : "✓ model: " + model + "\n";
    t += speech::installed(speech::vad_model()) ? "✓ voice activity model (for Audio to Text / SRT)"
                                                : "✗ the voice activity model (Audio to Text / SRT buttons) comes with a download";
    bool ready = speech::whisper_found() && speech::recorder_found() && !model.empty();
    if (g_state.buttons.voice_off == "1") t += "\n\nDictation is off: no microphones.";
    else t += ready ? "\n\nThe microphones are shown (in windows and tabs opened from now on)."
                    : "\n\nThe microphones stay hidden until everything above has a ✓.";
    gtk_label_set_text(GTK_LABEL(g_spui.state), t.c_str());
    bool run = speech::running();
    if (g_spui.get) gtk_button_set_label(GTK_BUTTON(g_spui.get), run ? "Stop" : "Download");
    if (g_spui.pick) gtk_widget_set_sensitive(g_spui.pick, !run);
    if (g_spui.bar) {
        gtk_widget_set_visible(g_spui.bar, run);
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(g_spui.bar), speech::progress_fraction());
    }
    if (g_spui.progress) gtk_label_set_text(GTK_LABEL(g_spui.progress), speech::progress_text().c_str());
}

void build_speech_card(GenCard sp) {
    GtkWidget *on = gtk_check_button_new_with_label("Dictation with the microphone");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(on), g_state.buttons.voice_off != "1");
    g_signal_connect(on, "toggled", G_CALLBACK(+[](GtkCheckButton *b, gpointer) {
        g_state.buttons.voice_off = gtk_check_button_get_active(b) ? "" : "1";
        std::string err;
        bcfg::save(g_state.buttons, &err);
        claude_apply();
        speech_show();
    }), nullptr);
    gen_add(sp, tip(on, "Microphones in the Claude tab, the notes, the error report and the Tox chat: what you say "
                        "is written down by whisper.cpp on this computer (nothing goes to the internet)"));

    g_clui.voice = gtk_entry_new();
    std::string found = claudepane::voice_model();
    gtk_entry_set_placeholder_text(GTK_ENTRY(g_clui.voice), found.empty() ? "empty = the best one in ~/.local/share/whisper"
                                                                          : ("empty = " + found).c_str());
    gtk_editable_set_text(GTK_EDITABLE(g_clui.voice), g_state.buttons.claude_voice_model.c_str());
    g_signal_connect(g_clui.voice, "activate", G_CALLBACK(+[](GtkEntry *, gpointer) {
        claude_save_fields();
        speech_show();
    }), nullptr);
    gen_add(sp, entry_row("Model", g_clui.voice));

    static const char *const langs[] = {"The language of the system", "Czech", "English", "Recognize it", nullptr};
    static const char *const lang_ids[] = {"", "cs", "en", "auto"};
    GtkWidget *ld = gtk_drop_down_new_from_strings(langs);
    guint sel = 0;
    for (guint i = 0; i < G_N_ELEMENTS(lang_ids); ++i)
        if (g_state.buttons.claude_voice_lang == lang_ids[i]) sel = i;
    gtk_drop_down_set_selected(GTK_DROP_DOWN(ld), sel);
    g_signal_connect(ld, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer ids) {
        guint i = gtk_drop_down_get_selected(GTK_DROP_DOWN(o));
        g_state.buttons.claude_voice_lang = i < 4 ? static_cast<const char *const *>(ids)[i] : "";
        std::string err;
        bcfg::save(g_state.buttons, &err);
        claude_apply();
    }), const_cast<char **>(lang_ids));
    gen_add(sp, entry_row("Language", ld));

    static const char *const modes[] = {"After each sentence (a pause)", "All at once at the end", nullptr};
    GtkWidget *md = gtk_drop_down_new_from_strings(modes);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(md), g_state.buttons.voice_mode == "end" ? 1 : 0);
    GtkWidget *pause = gtk_spin_button_new_with_range(0.3, 3.0, 0.1);
    gtk_spin_button_set_digits(GTK_SPIN_BUTTON(pause), 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(pause), g_state.buttons.voice_pause.empty() ? 0.8
                              : g_ascii_strtod(g_state.buttons.voice_pause.c_str(), nullptr));
    gtk_widget_set_sensitive(pause, g_state.buttons.voice_mode != "end");
    g_signal_connect(md, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer p) {
        bool end = gtk_drop_down_get_selected(GTK_DROP_DOWN(o)) == 1;
        g_state.buttons.voice_mode = end ? "end" : "";
        gtk_widget_set_sensitive(GTK_WIDGET(p), !end);
        std::string err;
        bcfg::save(g_state.buttons, &err);
        voice_mode_apply(g_state.buttons);
    }), pause);
    gen_add(sp, tip(entry_row("Writes it down", md),
                    "After each sentence: what you said appears as soon as you pause, while you go on speaking. "
                    "At the end: all of it after the second click of the microphone"));
    g_signal_connect(pause, "value-changed", G_CALLBACK(+[](GtkSpinButton *b, gpointer) {
        char num[G_ASCII_DTOSTR_BUF_SIZE];
        g_ascii_formatd(num, sizeof num, "%.1f", gtk_spin_button_get_value(b));
        g_state.buttons.voice_pause = num;
        std::string err;
        bcfg::save(g_state.buttons, &err);
        voice_mode_apply(g_state.buttons);
    }), nullptr);
    gen_add(sp, tip(entry_row("Pause that ends a sentence (s)", pause),
                    "How long a silence ends a sentence: shorter = sooner, longer = fewer cut sentences"));

    // the download of a model: pick one, Download (Stop while it runs), the progress under it
    std::vector<const char *> names;
    for (const auto &m : speech::models()) names.push_back(m.label);
    names.push_back(nullptr);
    g_spui.pick = gtk_drop_down_new_from_strings(names.data());
    g_spui.get = gtk_button_new_with_label("Download");
    g_signal_connect(g_spui.get, "clicked", G_CALLBACK(+[](GtkButton *, gpointer) {
        if (speech::running()) { speech::cancel(); return; }
        std::string err;
        int i = static_cast<int>(gtk_drop_down_get_selected(GTK_DROP_DOWN(g_spui.pick)));
        if (!speech::download(i, &err) && g_spui.progress) gtk_label_set_text(GTK_LABEL(g_spui.progress), err.c_str());
        else speech_show();
    }), nullptr);
    GtkWidget *drow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(drow), gtk_label_new("Download"));
    gtk_widget_set_hexpand(g_spui.pick, TRUE);
    gtk_box_append(GTK_BOX(drow), g_spui.pick);
    gtk_box_append(GTK_BOX(drow), g_spui.get);
    gen_add(sp, tip(drow, "Downloads the speech model into ~/.local/share/whisper (from Hugging Face, with curl), and "
                          "the small voice activity model with it. Large v3 turbo writes Czech best; it goes on when "
                          "the settings are closed"));
    g_spui.bar = gtk_progress_bar_new();
    gen_add_field(sp, g_spui.bar);
    g_spui.progress = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(g_spui.progress), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(g_spui.progress), TRUE);
    gen_add_field(sp, g_spui.progress);

    g_spui.state = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(g_spui.state), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(g_spui.state), TRUE);
    gtk_label_set_selectable(GTK_LABEL(g_spui.state), TRUE);
    gen_add_field(sp, g_spui.state);
    for (GtkWidget **w : {&g_spui.state, &g_spui.bar, &g_spui.progress, &g_spui.get, &g_spui.pick})
        g_object_add_weak_pointer(G_OBJECT(*w), reinterpret_cast<gpointer *>(w));
    speech::on_change(speech_show);                    // the weak pointers say when the settings are gone
    speech_show();

    GtkWidget *n = gtk_label_new(
        "Dictation writes down what you say, on this computer: whisper.cpp (whisper-cli) and a speech model, "
        "nothing goes to the internet. It needs the program (Gentoo: USE flag \"whisper\" of OpusFM, the package "
        "app-accessibility/whisper-cpp from GURU), a recorder (PipeWire) and a model: download it here. Until all "
        "is there, no microphone is shown. The same model serves the Audio to Text and Audio to SRT buttons.");
    gtk_label_set_xalign(GTK_LABEL(n), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(n), TRUE);
    about_text(about_card(sp), n);
}

void apply_terminals();

GtkWidget *build_services_page() {
    GtkWidget *P[1];                                   // one row per module: its card | its description
    GtkWidget *sw = card_page(1, P);

    // the four cards share the columns: the labels, then the fields (all as wide), buttons and states under them
    GtkSizeGroup *labs = gtk_size_group_new(GTK_SIZE_GROUP_HORIZONTAL);
    GtkSizeGroup *flds = gtk_size_group_new(GTK_SIZE_GROUP_HORIZONTAL);
    auto shared = [&](GenCard c) {
        c.labels = labs;
        c.fields = flds;
        c.field_w = 420;
        gtk_widget_set_halign(c.grid, GTK_ALIGN_START);   // only as wide as it needs, from the left edge
        return c;
    };
    GenCard t = shared(gen_card(P[0], "Torrents (Transmission)"));
    GtkWidget *at = about_card(t);
    g_tui.url = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(g_tui.url), "http://localhost:9091");
    gtk_editable_set_text(GTK_EDITABLE(g_tui.url), g_state.buttons.torrent_url.empty() ? "http://localhost:9091"
                                                                                    : g_state.buttons.torrent_url.c_str());
    g_tui.user = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(g_tui.user), "empty = no login");
    gtk_editable_set_text(GTK_EDITABLE(g_tui.user), g_state.buttons.torrent_user.c_str());
    g_tui.pass = gtk_password_entry_new();
    gtk_password_entry_set_show_peek_icon(GTK_PASSWORD_ENTRY(g_tui.pass), TRUE);
    g_object_set(g_tui.pass, "placeholder-text", "empty = keep the saved one", nullptr);
    gen_add(t, entry_row("Address", g_tui.url));
    gen_add(t, entry_row("User", g_tui.user));
    gen_add(t, entry_row("Password", g_tui.pass));

    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(row), gtk_label_new(""));
    GtkWidget *btns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *save = gtk_button_new_with_label("Save");
    g_signal_connect(save, "clicked", G_CALLBACK(torrent_save), nullptr);
    GtkWidget *forget = gtk_button_new_with_label("Forget the password");
    g_signal_connect(forget, "clicked", G_CALLBACK(torrent_save), GINT_TO_POINTER(1));
    gtk_box_append(GTK_BOX(btns), save);
    gtk_box_append(GTK_BOX(btns), forget);
    gtk_box_append(GTK_BOX(row), btns);
    gen_add(t, row);

    gen_add(t, torrent_progress_row());
    gen_add_field(t, tip(check("Enter opens the folder", g_state.buttons.torrent_open != "0", [](bool on) {
        g_state.buttons.torrent_open = on ? "1" : "0";
        std::string err;
        bcfg::save(g_state.buttons, &err);
    }), "Enter on a torrent opens its folder; off: shows it selected in the download folder"));
    gen_add_field(t, tip(check("Open magnet links", magnet_is_ours(), [](bool on) {
        std::string err;
        if (!set_magnet_handler(on, &err) && g_tui.status)
            gtk_label_set_text(GTK_LABEL(g_tui.status), ("Cannot change ~/.config/mimeapps.list: " + err).c_str());
    }), "Magnet links and .torrent files clicked in Firefox, Tox … go through OpusFM to Transmission"));
    g_tui.status = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(g_tui.status), 0.0f);
    gen_add_field(t, g_tui.status);
    std::string note = std::string("The Transmission daemon, or transmission-qt / -gtk with remote access on "
                                   "(Preferences → Remote). The password goes ") +
                       (connections::has_keyring() ? "into the system keyring." : "into buttons.conf (no keyring).") +
                       (torrentpane::available() ? "" : "\nThis OpusFM was built without torrents (USE flag \"torrent\").");
    GtkWidget *tn = gtk_label_new(note.c_str());
    gtk_label_set_xalign(GTK_LABEL(tn), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(tn), TRUE);
    about_text(at, tn);

    GenCard wb = shared(gen_card(P[0], "Web pages (WebKitGTK)"));
    GtkWidget *aw = about_card(wb);
    static GtkWidget *ab_state = nullptr;
    gen_add_field(wb, tip(check("Block ads and trackers", g_state.buttons.web_adblock != "0",
                      [](bool on) {
        g_state.buttons.web_adblock = on ? "1" : "0";
        std::string err;
        bcfg::save(g_state.buttons, &err);
        apply_ui_css();                              // passes the setting on (webview::set_adblock)
        if (ab_state) gtk_label_set_text(GTK_LABEL(ab_state), webview::adblock_state().c_str());
    }), "Content blocker lists, like GNOME Web"));
    gen_add_field(wb, tip(check("Force dark pages", g_state.buttons.web_force_dark == "1", [](bool on) {
        g_state.buttons.web_force_dark = on ? "1" : "0";
        std::string err;
        bcfg::save(g_state.buttons, &err);
        apply_ui_css();
    }), "Also pages without a dark mode: colors inverted, pictures kept"));
    GtkWidget *flist = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(flist), "empty = EasyList; more addresses separated by spaces");
    {
        std::string shown = g_state.buttons.web_filters;
        std::replace(shown.begin(), shown.end(), '\n', ' ');
        gtk_editable_set_text(GTK_EDITABLE(flist), shown.c_str());
    }
    gen_add(wb, entry_row("Lists", flist));
    GtkWidget *frow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(frow), gtk_label_new(""));
    GtkWidget *fsave = gtk_button_new_with_label("Save");
    g_signal_connect(fsave, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer e) {
        g_state.buttons.web_filters = gtk_editable_get_text(GTK_EDITABLE(e));
        std::string err;
        if (bcfg::save(g_state.buttons, &err)) settingsui::flash_saved(GTK_WIDGET(b));
        apply_ui_css();                              // passes the setting on (webview::set_adblock)
        if (ab_state) gtk_label_set_text(GTK_LABEL(ab_state), webview::adblock_state().c_str());
    }), flist);
    GtkWidget *fbtns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);   // a button of its own width, like the others
    gtk_box_append(GTK_BOX(fbtns), fsave);
    gtk_box_append(GTK_BOX(frow), fbtns);
    gen_add(wb, frow);
    ab_state = gtk_label_new(webview::adblock_state().c_str());
    gtk_label_set_xalign(GTK_LABEL(ab_state), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(ab_state), TRUE);
    gen_add_field(wb, ab_state);
    GtkWidget *wn = gtk_label_new("The lists are downloaded once a day. They must be in the WebKit content blocker format "
                                  "(JSON), e.g. https://easylist-downloads.adblockplus.org/easylist_min_content_blocker.json "
                                  "(the default). Cookies and logins: the function Clear web data.");
    gtk_label_set_xalign(GTK_LABEL(wn), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(wn), TRUE);
    about_text(aw, wn);

    GenCard te = shared(gen_card(P[0], "Terminal"));
    GtkWidget *ate = about_card(te);
    GtkWidget *tet = check("Terminals in a tab of the lister", g_state.buttons.term_tab == "1", [](bool on) {
        g_state.buttons.term_tab = on ? "1" : "";
        std::string err;
        bcfg::save(g_state.buttons, &err);
        apply_terminals();
    });
    gtk_widget_set_sensitive(tet, termpane::available());
    gen_add_field(te, tip(tet, "Terminal Here, scripts, the command line and SSH open in a tab; off: in your terminal program"));
    GtkWidget *ten = gtk_label_new(termpane::available()
        ? "In the terminal all keys belong to the program in it, except: Ctrl+Shift+C / V copy and paste, Ctrl+Shift+F finds, "
          "Ctrl+Shift+T a new terminal, Ctrl+Shift+L back to the files, Ctrl+Shift+W closes it, F5 the paths of the files of the other lister, Ctrl + wheel the size of the text, Ctrl+Tab the other lister. "
          "The colors and the font are those of kitty (~/.config/kitty/kitty.conf). Quitting OpusFM ends the programs running there."
        : "This OpusFM was built without VTE (USE flag \"vte\").");
    gtk_label_set_xalign(GTK_LABEL(ten), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(ten), TRUE);
    about_text(ate, ten);

    GenCard tx = shared(gen_card(P[0], "Tox"));
    GtkWidget *ax = about_card(tx);
    {   // the own profile (Tox must run: the Tox tab starts it)
        static GtkWidget *pname, *pstatus, *ppres, *pmsg;
        pname = gtk_entry_new();
        pstatus = gtk_entry_new();
        const char *pres[] = {"Online", "Away", "Busy", nullptr};
        ppres = gtk_drop_down_new_from_strings(pres);
        std::string n, st;
        int pr = 0;
        bool running = toxpane::profile(&n, &st, &pr);
        gtk_editable_set_text(GTK_EDITABLE(pname), n.c_str());
        gtk_editable_set_text(GTK_EDITABLE(pstatus), st.c_str());
        gtk_drop_down_set_selected(GTK_DROP_DOWN(ppres), static_cast<guint>(pr));
        gen_add(tx, entry_row("Your name", pname));
        gen_add(tx, entry_row("Status message", pstatus));
        gen_add(tx, entry_row("State", ppres));
        GtkWidget *prow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_box_append(GTK_BOX(prow), gtk_label_new(""));
        GtkWidget *pbtns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        GtkWidget *psave = gtk_button_new_with_label("Save profile");
        GtkWidget *pav = gtk_button_new_with_label("Avatar…");
        gtk_widget_set_tooltip_text(pav, "A picture of you for your contacts (PNG, JPEG …)");
        gtk_box_append(GTK_BOX(pbtns), psave);
        gtk_box_append(GTK_BOX(pbtns), pav);
        gtk_box_append(GTK_BOX(prow), pbtns);
        gen_add(tx, prow);
        pmsg = gtk_label_new(running ? "" : "Tox is not running: open the Tox tab, then the profile can be changed here.");
        gtk_label_set_xalign(GTK_LABEL(pmsg), 0.0f);
        gen_add_field(tx, pmsg);
        for (GtkWidget *w : {pname, pstatus, ppres, psave, pav}) gtk_widget_set_sensitive(w, running);
        g_signal_connect(psave, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer) {
            std::string err = toxpane::set_profile(gtk_editable_get_text(GTK_EDITABLE(pname)),
                                                   gtk_editable_get_text(GTK_EDITABLE(pstatus)),
                                                   static_cast<int>(gtk_drop_down_get_selected(GTK_DROP_DOWN(ppres))));
            gtk_label_set_text(GTK_LABEL(pmsg), err.c_str());
            if (err.empty()) settingsui::flash_saved(GTK_WIDGET(b));
        }), nullptr);
        g_signal_connect(pav, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer) {
            GtkFileDialog *fd = gtk_file_dialog_new();
            gtk_file_dialog_set_title(fd, "Your Tox avatar");
            GtkFileFilter *ff = gtk_file_filter_new();
            gtk_file_filter_set_name(ff, "Pictures");
            gtk_file_filter_add_pixbuf_formats(ff);
            GListStore *fl = g_list_store_new(GTK_TYPE_FILE_FILTER);
            g_list_store_append(fl, ff);
            gtk_file_dialog_set_filters(fd, G_LIST_MODEL(fl));
            g_object_unref(fl);
            g_object_unref(ff);
            gtk_file_dialog_open(fd, GTK_WINDOW(gtk_widget_get_root(GTK_WIDGET(b))), nullptr,
                                 [](GObject *src, GAsyncResult *res, gpointer) {
                GFile *f = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, nullptr);
                if (!f) return;
                char *p = g_file_get_path(f);
                std::string err = p ? toxpane::set_avatar(p) : "Not a local file.";
                g_free(p);
                g_object_unref(f);
                gtk_label_set_text(GTK_LABEL(pmsg), err.empty() ? "The avatar is set." : err.c_str());
            }, nullptr);
            g_object_unref(fd);
        }), nullptr);
    }
    {   // where the received files go
        static GtkWidget *rdir;
        rdir = gtk_entry_new();
        gtk_entry_set_placeholder_text(GTK_ENTRY(rdir), "empty = in the Tox profile");
        gtk_editable_set_text(GTK_EDITABLE(rdir), g_state.buttons.tox_received.c_str());
        gen_add(tx, entry_row("Received files", rdir));
        GtkWidget *rrow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_box_append(GTK_BOX(rrow), gtk_label_new(""));
        GtkWidget *rbtns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        GtkWidget *rsave = gtk_button_new_with_label("Save");
        GtkWidget *rpick = gtk_button_new_with_label("Choose…");
        gtk_box_append(GTK_BOX(rbtns), rsave);
        gtk_box_append(GTK_BOX(rbtns), rpick);
        gtk_box_append(GTK_BOX(rrow), rbtns);
        gen_add(tx, rrow);
        auto save_dir = +[](GtkWidget *flash) {
            g_state.buttons.tox_received = gtk_editable_get_text(GTK_EDITABLE(rdir));
            std::string err;
            bcfg::save(g_state.buttons, &err);
            toxpane::set_received(g_state.buttons.tox_received, g_state.buttons.tox_per_contact == "1");
            if (flash) settingsui::flash_saved(flash);
        };
        static void (*save_fn)(GtkWidget *) = save_dir;
        g_signal_connect(rsave, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer) { save_fn(GTK_WIDGET(b)); }), nullptr);
        g_signal_connect(rpick, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer) {
            GtkFileDialog *fd = gtk_file_dialog_new();
            gtk_file_dialog_set_title(fd, "The folder of received Tox files");
            gtk_file_dialog_select_folder(fd, GTK_WINDOW(gtk_widget_get_root(GTK_WIDGET(b))), nullptr,
                                          [](GObject *src, GAsyncResult *res, gpointer) {
                GFile *f = gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(src), res, nullptr);
                if (!f) return;
                if (char *p = g_file_get_path(f)) {
                    gtk_editable_set_text(GTK_EDITABLE(rdir), p);
                    g_free(p);
                    save_fn(nullptr);
                }
                g_object_unref(f);
            }, nullptr);
            g_object_unref(fd);
        }), nullptr);
        gen_add_field(tx, tip(check("A folder for each contact", g_state.buttons.tox_per_contact == "1",
                                    [](bool on) {
            g_state.buttons.tox_per_contact = on ? "1" : "";
            std::string err;
            bcfg::save(g_state.buttons, &err);
            toxpane::set_received(g_state.buttons.tox_received, on);
        }), "Received files go into a subfolder named after the contact"));
    }
    gen_add_field(tx, tip(check("Call bar during a call", g_state.buttons.tox_call_bar != "0", [](bool on) {
        g_state.buttons.tox_call_bar = on ? "" : "0";
        std::string err;
        bcfg::save(g_state.buttons, &err);
        toxpane::set_call_bar_shown(on);
    }), "A bar where the docked player is (Settings → Player & YouTube); without it the call is answered, muted "
        "and hung up on the strip of the contact's conversation"));
    if (!toxpane::available()) {
        GtkWidget *txn = gtk_label_new("This OpusFM was built without Tox (USE flag \"tox\").");
        gtk_label_set_xalign(GTK_LABEL(txn), 0.0f);
        gtk_label_set_wrap(GTK_LABEL(txn), TRUE);
        about_text(ax, txn);
    }

    GenCard gh = shared(gen_card(P[0], "GitHub"));
    GtkWidget *ag = about_card(gh);
    g_ghui.user = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(g_ghui.user), "your GitHub user name");
    gtk_editable_set_text(GTK_EDITABLE(g_ghui.user), g_state.buttons.github_user.c_str());
    g_ghui.token = gtk_password_entry_new();
    gtk_password_entry_set_show_peek_icon(GTK_PASSWORD_ENTRY(g_ghui.token), TRUE);
    g_object_set(g_ghui.token, "placeholder-text", "empty = keep the saved one", nullptr);
    gen_add(gh, entry_row("User", g_ghui.user));
    gen_add(gh, entry_row("Token", g_ghui.token));
    gen_add_field(gh, tip(check("Clone with SSH", g_state.buttons.github_https != "1", [](bool on) {
        g_state.buttons.github_https = on ? "0" : "1";
        std::string err;
        bcfg::save(g_state.buttons, &err);
        github_account(false);
    }), "Cloning uses your SSH key; off: HTTPS (with the token)"));
    GtkWidget *grow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(grow), gtk_label_new(""));
    GtkWidget *gbtns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *gsave = gtk_button_new_with_label("Save");
    g_signal_connect(gsave, "clicked", G_CALLBACK(github_save), nullptr);
    GtkWidget *gforget = gtk_button_new_with_label("Forget the token");
    g_signal_connect(gforget, "clicked", G_CALLBACK(github_save), GINT_TO_POINTER(1));
    gtk_box_append(GTK_BOX(gbtns), gsave);
    gtk_box_append(GTK_BOX(gbtns), gforget);
    gtk_box_append(GTK_BOX(grow), gbtns);
    gen_add(gh, grow);
    g_ghui.status = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(g_ghui.status), 0.0f);
    gen_add_field(gh, g_ghui.status);
    std::string gnote = std::string("Without a token the tab shows the public repositories of the user. A token "
                                    "(github.com → Settings → Developer settings → Personal access tokens, read access "
                                    "to the repositories) shows the private ones too; it goes ") +
                        (connections::has_keyring() ? "into the system keyring." : "into buttons.conf (no keyring).") +
                        (githubpane::available() ? "" : "\nThis OpusFM was built without GitHub (USE flag \"github\").");
    GtkWidget *gn = gtk_label_new(gnote.c_str());
    gtk_label_set_xalign(GTK_LABEL(gn), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(gn), TRUE);
    about_text(ag, gn);

    GenCard cl = shared(gen_card(P[0], "Claude"));
    // three parts: the settings and buttons | who is logged in and the usage | the program found and what the tab does
    GtkWidget *ac = about_card(cl);
    GtkWidget *rc = gtk_widget_get_parent(ac);           // the row: the About card goes under the Account card
    GtkWidget *cside = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_hexpand(cside, TRUE);
    g_object_ref(ac);
    gtk_box_remove(GTK_BOX(rc), ac);
    gtk_box_append(GTK_BOX(cside), ac);
    g_object_unref(ac);
    gtk_box_append(GTK_BOX(rc), cside);
    g_clui.email = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(g_clui.email), "the e-mail of your Claude account");
    gtk_editable_set_text(GTK_EDITABLE(g_clui.email), g_state.buttons.claude_email.c_str());
    gen_add(cl, entry_row("E-mail", g_clui.email));
    g_clui.path = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(g_clui.path), "empty = found by itself");
    gtk_editable_set_text(GTK_EDITABLE(g_clui.path), g_state.buttons.claude_path.c_str());
    gen_add(cl, entry_row("Program", g_clui.path));
    {
        static const char *const models[] = {"Claude's default", "Opus", "Sonnet", "Haiku", "Fable", nullptr};
        static const char *const model_ids[] = {"", "opus", "sonnet", "haiku", "fable"};
        GtkWidget *dd = gtk_drop_down_new_from_strings(models);
        guint sel = 0;
        for (guint i = 0; i < G_N_ELEMENTS(model_ids); ++i)
            if (g_state.buttons.claude_model == model_ids[i]) sel = i;
        gtk_drop_down_set_selected(GTK_DROP_DOWN(dd), sel);
        g_signal_connect(dd, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer ids) {
            guint i = gtk_drop_down_get_selected(GTK_DROP_DOWN(o));
            g_state.buttons.claude_model = i < 5 ? static_cast<const char *const *>(ids)[i] : "";
            std::string err;
            bcfg::save(g_state.buttons, &err);
            claude_apply();
        }), const_cast<char **>(model_ids));
        gen_add(cl, entry_row("Model", dd));
        static const char *const efforts[] = {"Claude's default", "Low", "Medium", "High", "Extra high", "Max", nullptr};
        static const char *const effort_ids[] = {"", "low", "medium", "high", "xhigh", "max"};
        GtkWidget *ef = gtk_drop_down_new_from_strings(efforts);
        sel = 0;
        for (guint i = 0; i < G_N_ELEMENTS(effort_ids); ++i)
            if (g_state.buttons.claude_effort == effort_ids[i]) sel = i;
        gtk_drop_down_set_selected(GTK_DROP_DOWN(ef), sel);
        gtk_widget_set_tooltip_text(ef, "How much Claude thinks before it answers: more = better and slower");
        g_signal_connect(ef, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer ids) {
            guint i = gtk_drop_down_get_selected(GTK_DROP_DOWN(o));
            g_state.buttons.claude_effort = i < 6 ? static_cast<const char *const *>(ids)[i] : "";
            std::string err;
            bcfg::save(g_state.buttons, &err);
            claude_apply();
        }), const_cast<char **>(effort_ids));
        gen_add(cl, entry_row("Effort", ef));
        static const char *const perms[] = {"Ask before every change", "Edit files without asking, ask for commands",
                                            "Only plan, change nothing", nullptr};
        static const char *const perm_ids[] = {"", "acceptEdits", "plan"};
        GtkWidget *pd = gtk_drop_down_new_from_strings(perms);
        sel = 0;
        for (guint i = 0; i < G_N_ELEMENTS(perm_ids); ++i)
            if (g_state.buttons.claude_perm == perm_ids[i]) sel = i;
        gtk_drop_down_set_selected(GTK_DROP_DOWN(pd), sel);
        g_signal_connect(pd, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer ids) {
            guint i = gtk_drop_down_get_selected(GTK_DROP_DOWN(o));
            g_state.buttons.claude_perm = i < 3 ? static_cast<const char *const *>(ids)[i] : "";
            std::string err;
            bcfg::save(g_state.buttons, &err);
            claude_apply();
        }), const_cast<char **>(perm_ids));
        gen_add(cl, entry_row("Permissions", pd));
    }
    GtkWidget *crow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(crow), gtk_label_new(""));
    GtkWidget *cbtns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *clogin = gtk_button_new_with_label("Log in");
    gtk_widget_add_css_class(clogin, "suggested-action");
    g_signal_connect(clogin, "clicked", G_CALLBACK(claude_auth), nullptr);
    GtkWidget *clogout = gtk_button_new_with_label("Log out");
    g_signal_connect(clogout, "clicked", G_CALLBACK(claude_auth), GINT_TO_POINTER(1));
    GtkWidget *ccheck = gtk_button_new_with_label("Check");
    g_signal_connect(ccheck, "clicked", G_CALLBACK(+[](GtkButton *, gpointer) {
        claude_save_fields();
        claude_show_status();
    }), nullptr);
    GtkWidget *cusage = gtk_button_new_with_label("Usage");
    gtk_widget_set_tooltip_text(cusage, "How much of the limits of your subscription is used (asks Claude with one word to Haiku)");
    g_signal_connect(cusage, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer) {
        if (!g_clui.usage) return;
        gtk_label_set_text(GTK_LABEL(g_clui.usage), "Asking Claude…");
        gtk_widget_set_sensitive(GTK_WIDGET(b), FALSE);
        g_object_ref(b);
        claudepane::usage_check([b](const claudepane::Usage &u, const std::string &err) {
            gtk_widget_set_sensitive(GTK_WIDGET(b), TRUE);
            g_object_unref(b);
            if (!g_clui.usage) return;
            gtk_label_set_text(GTK_LABEL(g_clui.usage), err.empty() ? claudepane::usage_text(u).c_str() : err.c_str());
        });
    }), nullptr);
    gtk_box_append(GTK_BOX(cbtns), clogin);
    gtk_box_append(GTK_BOX(cbtns), clogout);
    gtk_box_append(GTK_BOX(cbtns), ccheck);
    gtk_box_append(GTK_BOX(cbtns), cusage);
    gtk_box_append(GTK_BOX(crow), cbtns);
    gen_add(cl, crow);
    g_clui.status = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(g_clui.status), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(g_clui.status), TRUE);
    g_object_add_weak_pointer(G_OBJECT(g_clui.status), reinterpret_cast<gpointer *>(&g_clui.status));
    g_clui.usage = gtk_label_new(claudepane::usage_text(claudepane::last_usage()).c_str());
    gtk_label_set_xalign(GTK_LABEL(g_clui.usage), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(g_clui.usage), TRUE);
    g_object_add_weak_pointer(G_OBJECT(g_clui.usage), reinterpret_cast<gpointer *>(&g_clui.usage));
    g_clui.found = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(g_clui.found), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(g_clui.found), TRUE);
    gtk_label_set_selectable(GTK_LABEL(g_clui.found), TRUE);
    g_object_add_weak_pointer(G_OBJECT(g_clui.found), reinterpret_cast<gpointer *>(&g_clui.found));
    GtkWidget *cn = gtk_label_new(claudepane::available()
        ? "The Claude tab (the function \"claude\") runs Claude Code in the folder of the active lister, with your "
          "Claude account: Log in opens the login page in the browser (the e-mail is filled in). The program is found "
          "in PATH, ~/.local/bin, ~/.claude/local or in the Claude Code extension of VS Code. The microphone of the "
          "tab (Ctrl+M) writes down what you say (see Speech below)."
        : "This OpusFM was built without Claude (USE flag \"claude\").");
    gtk_label_set_xalign(GTK_LABEL(cn), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(cn), TRUE);
    gtk_box_prepend(GTK_BOX(cside), info_card("Account", {g_clui.status, g_clui.usage}));
    about_text(ac, g_clui.found);
    about_text(ac, cn);
    claude_show_status();

    // Ollama and Radiance (a server with the OpenAI API): the address (Radiance: an API key too), Save, Check
    struct LocalAi { ollamapane::Kind kind; GtkWidget *url = nullptr, *key = nullptr, *state = nullptr; };
    static LocalAi lai[2] = {{ollamapane::Kind::Ollama}, {ollamapane::Kind::Radiance}};
    static void (*lai_check)(LocalAi *) = [](LocalAi *a) {
        if (!a->state) return;
        gtk_label_set_text(GTK_LABEL(a->state), "Asking the server…");
        ollamapane::check(a->kind, [a](const std::string &what, const std::string &err) {
            if (a->state) gtk_label_set_text(GTK_LABEL(a->state), err.empty() ? what.c_str() : err.c_str());
        });
    };
    for (LocalAi &a : lai) {
        bool rad = a.kind == ollamapane::Kind::Radiance;
        GenCard ol = shared(gen_card(P[0], rad ? "Radiance (OpenAI API)" : "Ollama"));
        GtkWidget *aol = about_card(ol);
        a.url = gtk_entry_new();
        gtk_entry_set_placeholder_text(GTK_ENTRY(a.url), rad ? "http://127.0.0.1:8000" : "http://127.0.0.1:11434");
        gtk_editable_set_text(GTK_EDITABLE(a.url), (rad ? g_state.buttons.radiance_url : g_state.buttons.ollama_url).c_str());
        g_object_add_weak_pointer(G_OBJECT(a.url), reinterpret_cast<gpointer *>(&a.url));
        gen_add(ol, entry_row("Address", a.url));
        if (rad) {
            a.key = gtk_password_entry_new();
            gtk_password_entry_set_show_peek_icon(GTK_PASSWORD_ENTRY(a.key), TRUE);
            g_object_set(a.key, "placeholder-text", "empty = none (RADIANCE_API_KEY of the server)", nullptr);
            gtk_editable_set_text(GTK_EDITABLE(a.key), g_state.buttons.radiance_key.c_str());
            g_object_add_weak_pointer(G_OBJECT(a.key), reinterpret_cast<gpointer *>(&a.key));
            gen_add(ol, entry_row("API key", a.key));
        }
        GtkWidget *orow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_box_append(GTK_BOX(orow), gtk_label_new(""));
        GtkWidget *obtns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        GtkWidget *osave = gtk_button_new_with_label("Save");
        g_signal_connect(osave, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer p) {
            auto *a = static_cast<LocalAi *>(p);
            if (!a->url) return;
            std::string u = gtk_editable_get_text(GTK_EDITABLE(a->url));
            while (!u.empty() && (u.back() == '/' || u.back() == ' ')) u.pop_back();
            auto &c = g_state.buttons;
            if (a->kind == ollamapane::Kind::Radiance) {
                c.radiance_url = u;
                if (a->key) c.radiance_key = gtk_editable_get_text(GTK_EDITABLE(a->key));
                ollamapane::set_config(a->kind, c.radiance_url, c.radiance_model, c.radiance_key);
            } else {
                c.ollama_url = u;
                ollamapane::set_config(a->kind, c.ollama_url, c.ollama_model);
            }
            std::string err;
            if (bcfg::save(c, &err)) settingsui::flash_saved(GTK_WIDGET(b));
            lai_check(a);
        }), &a);
        GtkWidget *ocheck = gtk_button_new_with_label("Check");
        g_signal_connect(ocheck, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) { lai_check(static_cast<LocalAi *>(p)); }), &a);
        gtk_box_append(GTK_BOX(obtns), osave);
        gtk_box_append(GTK_BOX(obtns), ocheck);
        gtk_box_append(GTK_BOX(orow), obtns);
        gen_add(ol, orow);
        a.state = gtk_label_new("");
        gtk_label_set_xalign(GTK_LABEL(a.state), 0.0f);
        gtk_label_set_wrap(GTK_LABEL(a.state), TRUE);
        g_object_add_weak_pointer(G_OBJECT(a.state), reinterpret_cast<gpointer *>(&a.state));
        gen_add_field(ol, a.state);
        GtkWidget *on = gtk_label_new(!ollamapane::available()
            ? "This OpusFM was built without Ollama and Radiance (USE flag \"ollama\")."
            : rad
            ? "The Radiance tab (the function \"radiance\") talks with a model of a server with the OpenAI API on this "
              "computer: radiance (AMD GPUs, ROCm), llama-server of llama.cpp, LM Studio, vLLM … The model is chosen in "
              "the head of the tab (the models the server has). The API key only when the server wants one. Everything "
              "else as in the Ollama tab."
            : "The Ollama tab (the function \"ollama\") talks with a model that runs on this computer: nothing you write "
              "leaves it. The model is chosen in the head of the tab (the models Ollama has; new ones: ollama pull NAME). "
              "Copy (F5) puts the selected files into the message: text files as their contents, pictures for the models "
              "that see them. The model cannot open files or run commands itself. The microphone (Ctrl+M) as in the Claude tab.");
        gtk_label_set_xalign(GTK_LABEL(on), 0.0f);
        gtk_label_set_wrap(GTK_LABEL(on), TRUE);
        about_text(aol, on);
        if (ollamapane::available()) lai_check(&a);
    }
    build_speech_card(shared(gen_card(P[0], "Speech (Whisper)")));
    g_object_unref(labs);                              // the widgets in them keep them
    g_object_unref(flds);
    return sw;
}

// A page of the settings: `n` columns of cards side by side (the whole page scrolls if the window is small).

GtkWidget *card_page(int n, GtkWidget **cols) {
    GtkWidget *page = page_box();
    gtk_orientable_set_orientation(GTK_ORIENTABLE(page), GTK_ORIENTATION_HORIZONTAL);
    gtk_box_set_spacing(GTK_BOX(page), 12);
    {   // one column: the cards below each other, each with its About card beside it (gen_card)
        GtkWidget *one = gtk_box_new(GTK_ORIENTATION_VERTICAL, 9);   // the titles above the frames give the gap
        gtk_widget_set_valign(one, GTK_ALIGN_START);
        gtk_widget_set_hexpand(one, TRUE);
        gtk_box_append(GTK_BOX(page), one);
        for (int i = 0; i < n; ++i) cols[i] = one;
        GtkWidget *sw = gtk_scrolled_window_new();
        // in a lister tab (narrow) a wide page scrolls sideways: it must not push the OpusFM window off the screen
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), g_settings_narrow ? GTK_POLICY_AUTOMATIC : GTK_POLICY_NEVER,
                                       GTK_POLICY_AUTOMATIC);
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), page);
        return sw;
    }
    for (int i = 0; i < n; ++i) {
        cols[i] = gtk_box_new(GTK_ORIENTATION_VERTICAL, 9);
        gtk_widget_set_valign(cols[i], GTK_ALIGN_START);
        gtk_widget_set_hexpand(cols[i], TRUE);
        gtk_box_append(GTK_BOX(page), cols[i]);
    }
    GtkWidget *sw = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), page);
    return sw;
}

// ---- palettes of the whole look (Settings → Look → Palette, palette.hh)
//
// Applying a palette writes the mapped colours into the setup (buttons.conf, filetypes.conf), so each can still be
// changed by hand. The user's own colours are kept aside first (palette-original.conf); another palette is always
// mapped from them (not from the palette before), and "My colors" puts them back.

std::string palette_snapshot_path() {
    gchar *p = g_build_filename(g_get_user_config_dir(), "opusfm", "palette-original.conf", nullptr);
    std::string s = p;
    g_free(p);
    return s;
}

const char *const kSideKeys[2][2] = {{"fg", "bg"}, {"right_fg", "right_bg"}};

void snapshot_side(GKeyFile *kf, const std::string &g, const bcfg::Override &o) {
    for (int s = 0; s < 2; ++s) {
        if (o.side[s].has_fg) g_key_file_set_string(kf, g.c_str(), kSideKeys[s][0], o.side[s].fg.c_str());
        if (o.side[s].has_bg) g_key_file_set_string(kf, g.c_str(), kSideKeys[s][1], o.side[s].bg.c_str());
    }
    g_key_file_set_boolean(kf, g.c_str(), "slot", TRUE);    // the slot was there (also without colours)
}

void restore_side(GKeyFile *kf, const std::string &g, bcfg::Override &o) {
    for (int s = 0; s < 2; ++s) {
        auto get = [&](const char *k, bool &has, std::string &v) {
            gchar *x = g_key_file_get_string(kf, g.c_str(), k, nullptr);
            has = x != nullptr;
            v = x ? x : "";
            g_free(x);
        };
        get(kSideKeys[s][0], o.side[s].has_fg, o.side[s].fg);
        get(kSideKeys[s][1], o.side[s].has_bg, o.side[s].bg);
    }
}

const char *const kUiColourKeys[] = {"selected", "selected_text", "cursor", "active", "status_bg", "status_fg", "caret"};
std::string *ui_colour_field(int i) {
    bcfg::Config &c = g_state.buttons;
    std::string *f[] = {&c.ui_selected, &c.ui_selected_text, &c.ui_cursor, &c.ui_active, &c.ui_status_bg,
                        &c.ui_status_fg, &c.ui_caret};
    return f[i];
}

void write_palette_snapshot() {
    GKeyFile *kf = g_key_file_new();
    bcfg::Config &c = g_state.buttons;
    for (const auto &[k, o] : c.slots) snapshot_side(kf, "b" + std::to_string(k.first) + "." + std::to_string(k.second), o);
    for (const auto &[k, o] : c.hidden)
        snapshot_side(kf, "h" + std::to_string(std::get<0>(k)) + "." + std::to_string(std::get<1>(k)) + "." +
                          std::to_string(std::get<2>(k)), o);
    for (int i = 0; i < 7; ++i) g_key_file_set_string(kf, "ui", kUiColourKeys[i], ui_colour_field(i)->c_str());
    g_key_file_set_string(kf, "media", "fg", c.media_fg.c_str());
    g_key_file_set_string(kf, "media", "bg", c.media_bg.c_str());
    g_key_file_set_string(kf, "sysdirs", "fg", c.sysdir_fg.c_str());
    g_key_file_set_string(kf, "sysdirs", "bg", c.sysdir_bg.c_str());
    for (size_t i = 0; i < g_state.rules.size(); ++i) {
        std::string g = "rule" + std::to_string(i);
        g_key_file_set_string(kf, g.c_str(), "name", g_state.rules[i].name.c_str());
        g_key_file_set_string(kf, g.c_str(), "fg", g_state.rules[i].fg.c_str());
        g_key_file_set_string(kf, g.c_str(), "bg", g_state.rules[i].bg.c_str());
    }
    g_key_file_save_to_file(kf, palette_snapshot_path().c_str(), nullptr);
    g_key_file_free(kf);
}

// The user's own colours back into the setup (in memory). Buttons and rules added since then keep theirs.
bool read_palette_snapshot() {
    GKeyFile *kf = g_key_file_new();
    if (!g_key_file_load_from_file(kf, palette_snapshot_path().c_str(), G_KEY_FILE_NONE, nullptr)) {
        g_key_file_free(kf);
        return false;
    }
    bcfg::Config &c = g_state.buttons;
    for (auto &[k, o] : c.slots) {
        std::string g = "b" + std::to_string(k.first) + "." + std::to_string(k.second);
        if (g_key_file_has_group(kf, g.c_str())) restore_side(kf, g, o);
    }
    for (auto &[k, o] : c.hidden) {
        std::string g = "h" + std::to_string(std::get<0>(k)) + "." + std::to_string(std::get<1>(k)) + "." +
                        std::to_string(std::get<2>(k));
        if (g_key_file_has_group(kf, g.c_str())) restore_side(kf, g, o);
    }
    auto str = [&](const char *g, const char *k, std::string &out) {
        if (gchar *x = g_key_file_get_string(kf, g, k, nullptr)) { out = x; g_free(x); }
    };
    for (int i = 0; i < 7; ++i) str("ui", kUiColourKeys[i], *ui_colour_field(i));
    str("media", "fg", c.media_fg);
    str("media", "bg", c.media_bg);
    str("sysdirs", "fg", c.sysdir_fg);
    str("sysdirs", "bg", c.sysdir_bg);
    for (size_t i = 0; i < g_state.rules.size(); ++i) {
        std::string g = "rule" + std::to_string(i), name;
        str(g.c_str(), "name", name);
        if (name != g_state.rules[i].name) continue;      // the rules were changed meanwhile: that one stays
        str(g.c_str(), "fg", g_state.rules[i].fg);
        str(g.c_str(), "bg", g_state.rules[i].bg);
    }
    g_key_file_free(kf);
    return true;
}

// GTK's accent in the palette's (check boxes, switches, tabs, suggested buttons …); none = GTK's blue.
void apply_palette_theme() {
    static GtkCssProvider *cp = nullptr;
    const palette::Palette *p = palette::find(g_state.buttons.palette);
    std::string css = p ? palette::theme_css(palette::Mapper(*p).accent) : "";
    if (!cp) {
        cp = gtk_css_provider_new();
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION - 2);   // below OpusFM's own
    }
    gtk_css_provider_load_from_string(cp, css.c_str());
}

// name "" = the user's own colours again.
void apply_palette(const std::string &name) {
    const palette::Palette *p = palette::find(name);
    bool have_snapshot = g_file_test(palette_snapshot_path().c_str(), G_FILE_TEST_EXISTS);
    if (!p) {                                            // My colours
        if (have_snapshot) {
            read_palette_snapshot();
            g_remove(palette_snapshot_path().c_str());
        }
        g_state.buttons.palette.clear();
    } else {
        if (!have_snapshot) write_palette_snapshot();    // the user's own colours, once
        else read_palette_snapshot();                    // always mapped from them
        palette::Mapper m(*p);
        bcfg::Config &c = g_state.buttons;
        auto learn = [&](const bcfg::Override &o) {
            for (const auto &sd : o.side) {
                if (sd.has_bg) m.add_bg(sd.bg);
                if (sd.has_fg) m.add_fg(sd.fg);
            }
        };
        for (const auto &[k, o] : c.slots) learn(o);
        for (const auto &[k, o] : c.hidden) learn(o);
        m.add_bg(c.media_bg);
        m.add_fg(c.media_fg);
        m.add_bg(c.sysdir_bg);
        m.add_fg(c.sysdir_fg);
        for (const auto &r : g_state.rules) {
            m.add_fg(r.fg);
            m.add_bg(r.bg);
        }
        m.build();
        auto recolour = [&](bcfg::Override &o) {
            for (auto &sd : o.side) {
                std::string nbg = sd.has_bg && !sd.bg.empty() ? m.map_bg(sd.bg) : "";
                if (sd.has_bg && !sd.bg.empty()) sd.bg = nbg;
                if (sd.has_fg && !sd.fg.empty()) sd.fg = m.map_fg(sd.fg, nbg);
                else if (!nbg.empty()) {                 // the theme's text on a new background: readable
                    sd.has_fg = true;
                    sd.fg = m.map_fg("rgb(255,255,255)", nbg);
                }
            }
        };
        for (auto &[k, o] : c.slots) recolour(o);
        for (auto &[k, o] : c.hidden) recolour(o);
        std::string mbg = c.media_bg.empty() ? "" : m.map_bg(c.media_bg);
        if (!mbg.empty()) c.media_bg = mbg;
        if (!c.media_fg.empty() || !mbg.empty()) c.media_fg = m.map_fg(c.media_fg.empty() ? "rgb(255,255,255)" : c.media_fg, mbg);
        std::string sbg = c.sysdir_bg.empty() ? "" : m.map_bg(c.sysdir_bg);
        if (!sbg.empty()) c.sysdir_bg = sbg;
        if (!c.sysdir_fg.empty() || !sbg.empty()) c.sysdir_fg = m.map_fg(c.sysdir_fg.empty() ? "rgb(255,255,255)" : c.sysdir_fg, sbg);
        for (auto &r : g_state.rules) {
            std::string rbg = r.bg.empty() ? "" : m.map_bg(r.bg);
            if (!rbg.empty()) r.bg = rbg;
            if (!r.fg.empty()) r.fg = m.map_fg(r.fg, rbg);
        }
        c.ui_selected = palette::with_alpha_of(m.accent, c.ui_selected, 0.35);
        c.ui_cursor = palette::with_alpha_of(m.accent, c.ui_cursor, 0.35);
        c.ui_active = m.accent_light;
        c.ui_selected_text = m.highlight;
        c.ui_status_bg = m.darkest;
        c.ui_status_fg = m.map_fg("rgb(255,255,255)", m.darkest);
        c.ui_caret = m.accent_light;
        c.palette = name;
    }
    std::string err;
    bcfg::save(g_state.buttons, &err);
    ftypes::save(g_state.rules, &err);
    FilePanel::apply_file_rules(g_state.rules);
    for (auto &l : g_state.lister)
        if (l) l->reload_all();
    rebuild_bar();
    apply_ui_css();
    apply_palette_theme();
}

// Settings → Look → Palette: the list, the five colours of the chosen one, applied at once.
GtkWidget *palette_row(GtkWidget **swatches_out) {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(row), gtk_label_new("Palette"));
    static std::vector<std::string> names;
    names = {"Original colors (before any palette)"};
    for (const auto &p : palette::all()) names.push_back(p.name);
    std::vector<const char *> items;
    for (const auto &n : names) items.push_back(n.c_str());
    items.push_back(nullptr);
    GtkWidget *dd = gtk_drop_down_new_from_strings(items.data());
    guint sel = 0;
    for (guint i = 0; i < palette::all().size(); ++i)
        if (g_state.buttons.palette == palette::all()[i].name) sel = i + 1;
    gtk_drop_down_set_selected(GTK_DROP_DOWN(dd), sel);
    gtk_drop_down_set_enable_search(GTK_DROP_DOWN(dd), TRUE);
    gtk_box_append(GTK_BOX(row), dd);
    // the five colours of the palette, beside the list
    GtkWidget *sw = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);
    gtk_widget_set_valign(sw, GTK_ALIGN_CENTER);
    for (int i = 0; i < 5; ++i) {
        GtkWidget *a = gtk_drawing_area_new();
        gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(a), 22);
        gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(a), 22);
        g_object_set_data(G_OBJECT(a), "i", GINT_TO_POINTER(i));
        gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(a), [](GtkDrawingArea *da, cairo_t *cr, int w, int h, gpointer) {
            const palette::Palette *p = palette::find(g_state.buttons.palette);
            if (!p) return;
            GdkRGBA c;
            if (!gdk_rgba_parse(&c, p->c[GPOINTER_TO_INT(g_object_get_data(G_OBJECT(da), "i"))])) return;
            double r = 4;
            cairo_new_sub_path(cr);
            cairo_arc(cr, w - r, r, r, -G_PI / 2, 0);
            cairo_arc(cr, w - r, h - r, r, 0, G_PI / 2);
            cairo_arc(cr, r, h - r, r, G_PI / 2, G_PI);
            cairo_arc(cr, r, r, r, G_PI, 3 * G_PI / 2);
            cairo_close_path(cr);
            gdk_cairo_set_source_rgba(cr, &c);
            cairo_fill(cr);
        }, nullptr, nullptr);
        gtk_box_append(GTK_BOX(sw), a);
    }
    *swatches_out = sw;
    g_signal_connect(dd, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer swb) {
        guint i = gtk_drop_down_get_selected(GTK_DROP_DOWN(o));
        apply_palette(i == 0 || i > palette::all().size() ? std::string() : std::string(palette::all()[i - 1].name));
        for (GtkWidget *a = gtk_widget_get_first_child(GTK_WIDGET(swb)); a; a = gtk_widget_get_next_sibling(a))
            gtk_widget_queue_draw(a);
    }), sw);
    return row;
}

// Five pages of the settings built together (they share the helpers):
//   General:          Behaviour, Modules | Bottom bar
//   Listers:          Lists, Start folders | Columns, Thumbnails
//   Look:             Fonts and code colours | Colours
//   Tabs & Window:    Tabs, Button bar | Path column, Window sizes
//   Player & YouTube: Player, YouTube | Keys of the music player
GtkWidget *build_general_pages(GtkWidget **listers_page, GtkWidget **look_page, GtkWidget **window_page,
                               GtkWidget **player_page) {
    settingsui::ensure_css();
    GtkWidget *G[2], *Ls[2], *K[2], *W[2];
    GtkWidget *P[2];                                 // Player | Keys of the music player, side by side
    GtkWidget *general_sw = card_page(2, G);
    *listers_page = card_page(2, Ls);
    *look_page = card_page(2, K);
    *window_page = card_page(2, W);
    *player_page = card_page(2, P);
    GtkWidget *L = Ls[0], *row_columns = Ls[1], *row_looks = K[0];
    auto card = [](GtkWidget *col, const char *title) { return gen_card(col, title); };

    // ---- left column ----
    GenCard lists = card(L, "Lists");
    gen_add(lists, tip(up_mode_row(), "The \"..\" button that opens the parent folder: in every row, as one strip "
                                      "along the list, or none (Backspace still goes up)"));
    gen_add(lists, tip(up_width_row(), "The width of the \"..\" button"));
    gen_add(lists, tip(path_pos_row(), "The line with the path of the folder: below or above the list"));
    gen_add(lists, tooltip_only(tip(nav_pos_row(0), "Back / forward through the folders of the tab (Alt+Left / Alt+Right work also when hidden)")));
    gen_add(lists, tip(nav_pos_row(1), "Back / forward through the folders of the tab (Alt+Left / Alt+Right work also when hidden)"));
    gen_add(lists, tip(status_pos_row(), "The line with the counts and sizes of the files: below or above the list"));
    gen_add(lists, tip(row_spacing_row(), "Closer rows show more files at once"));
    gen_add(lists, general_checks({
        check("Icons of folders", g_state.buttons.icons_dirs != "0", [](bool on) {
            g_state.buttons.icons_dirs = on ? "1" : "0";
            FilePanel::set_icons(on, g_state.buttons.icons_files != "0");
            std::string err;
            bcfg::save(g_state.buttons, &err);
        }),
        check("Icons of files", g_state.buttons.icons_files != "0", [](bool on) {
            g_state.buttons.icons_files = on ? "1" : "0";
            FilePanel::set_icons(g_state.buttons.icons_dirs != "0", on);
            std::string err;
            bcfg::save(g_state.buttons, &err);
        })}));
    gen_add(lists, tip(check("Coloured address line of the active lister", g_state.buttons.active_bar == "1", [](bool on) {
        g_state.buttons.active_bar = on ? "1" : "0";
        std::string err;
        bcfg::save(g_state.buttons, &err);
        apply_ui_css();
    }), "The line with the path of the active lister (or the head of a module tab) in the colour of the column titles: "
        "you see at once which lister is active"));
    gen_add(lists, tip(check("Command palette: show the buttons", g_state.buttons.palette_chips != "0", [](bool on) {
        g_state.buttons.palette_chips = on ? "1" : "0";
        std::string err;
        bcfg::save(g_state.buttons, &err);
    }), "Ctrl+Shift+P opens a list of every function to find by typing; before each line the button of your bar "
        "that runs it, in its label and colours"));
    gen_add(lists, tip(check("Command palette: sorted into groups", g_state.buttons.palette_groups != "0", [](bool on) {
        g_state.buttons.palette_groups = on ? "1" : "0";
        std::string err;
        bcfg::save(g_state.buttons, &err);
    }), "The list of the command palette under headings: Recently used, Mounted disks, Servers, Folders, Functions. "
        "Off: one list, A–Z"));

    GenCard starts = card(L, "Start folders");
    const char *start_help = "The first tab of the lister opens here; the other tabs are saved and restored as before. "
                             "Empty = the last saved folder.";
    gen_add(starts, tooltip_only(tip(start_dir_row(0), start_help)));
    gen_add(starts, tip(start_dir_row(1), start_help));

    GenCard columns = card(row_columns, "Columns");
    gen_add(columns, columns_table());
    gen_add(columns, tip(check("Name without extension", g_state.buttons.name_noext == "1", [](bool on) {
        g_state.buttons.name_noext = on ? "1" : "0";
        FilePanel::set_name_noext(on);
        std::string err;
        bcfg::save(g_state.buttons, &err);
    }), "The Name column without the extension where the Extension column is shown"));
    {   // what the columns do when a folder / a new tab opens
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_box_append(GTK_BOX(row), gtk_label_new("When another folder opens in a tab"));
        const char *items[] = {"Fit the columns to its texts (Fit Columns)", "Default widths (Reset Columns)",
                               "My saved widths", "Keep the columns as they are", nullptr};
        GtkWidget *dd = gtk_drop_down_new_from_strings(items);
        static const int kModeOf[] = {1, 2, 3, 0};      // drop-down row → FilePanel::auto_fit_
        int shown = 0;
        for (int k = 0; k < 4; ++k) if (kModeOf[k] == FilePanel::auto_fit_) shown = k;
        gtk_drop_down_set_selected(GTK_DROP_DOWN(dd), static_cast<guint>(shown));
        gtk_widget_set_tooltip_text(dd, "Fit: every column as wide as its longest text; a long name is cut so that "
                                        "all the columns stay in sight. My saved widths: every folder, tab and window "
                                        "opens with the widths you set; a drag saves them (or right-click the column "
                                        "titles → Save these widths). Otherwise widths you drag stay in their folder "
                                        "until another folder opens in that tab");
        g_signal_connect(dd, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer) {
            guint s = gtk_drop_down_get_selected(GTK_DROP_DOWN(o));
            if (s > 3) return;
            FilePanel::auto_fit_ = kModeOf[s];
            if (FilePanel::auto_fit_ == 3) {             // nothing saved yet: the widths of the active tab now
                if (FilePanel::saved_widths_.empty() && g_state.lister[g_state.active])
                    FilePanel::saved_widths_ = g_state.lister[g_state.active]->current().column_widths();
                FilePanel::use_saved_widths(FilePanel::saved_widths_);
            }
            save_fit_auto();
        }), nullptr);
        gtk_box_append(GTK_BOX(row), dd);
        gen_add(columns, tip(row, "What the column widths do when another folder opens in a tab (a new tab too); "
                                  "widths dragged with the mouse are kept in their folder"));
    }
    GenCard thumbs = card(row_columns, "Thumbnails");
    gen_add(thumbs, tip(check("Thumbnails in the list", g_state.buttons.thumbs_rows == "1", [](bool on) {
        g_state.buttons.thumbs_rows = on ? "1" : "0";
        FilePanel::set_row_thumbs(on);
        std::string err;
        bcfg::save(g_state.buttons, &err);
    }), "Small thumbnails of pictures (icon size) in place of their icons"));
    {
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_box_append(GTK_BOX(row), gtk_label_new("Size of the grid"));
        static const char *const sizes[] = {"Small", "Medium", "Large", nullptr};
        GtkWidget *dd = gtk_drop_down_new_from_strings(sizes);
        const std::string &gs = g_state.buttons.grid_size;
        (void)gs;
        gtk_drop_down_set_selected(GTK_DROP_DOWN(dd), static_cast<guint>(FilePanel::grid_size_));   // the nearest
        g_signal_connect(dd, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer) {
            guint i = gtk_drop_down_get_selected(GTK_DROP_DOWN(o));
            g_state.buttons.grid_size = i == 0 ? "small" : i == 2 ? "large" : "medium";
            FilePanel::set_grid_size(static_cast<int>(i));
            std::string err;
            bcfg::save(g_state.buttons, &err);
        }), nullptr);
        gtk_box_append(GTK_BOX(row), dd);
        gen_add(thumbs, tip(row, "The size of the thumbnails in the grid. The grid itself is switched per lister by "
                                 "the button Grid / List (view_grid); each lister remembers it."));
    }

    {   // the palette of the whole look
        GenCard pal = card(row_looks, "Palette");
        GtkWidget *swatches = nullptr;
        GtkWidget *prow = palette_row(&swatches);
        gen_add(pal, tip(prow, "The whole look in the five colors of a palette: the buttons, the path column, the file "
                               "colors, the selection, the frame, the bottom bar and GTK's accent. Each color can still "
                               "be changed by hand afterwards; Original colors brings back yours from before the first palette (another palette is always "
                               "made from them, changes by hand meanwhile are not kept)"));
        gen_add_field(pal, swatches);
    }
    GenCard fonts = card(row_looks, "Fonts and code colors");
    gen_add(fonts, tip(all_fonts_row(), "One font for the file lists, buttons, tabs and bottom bar at once (a narrow "
                                        "one such as Roboto Condensed fits more text on a button). The font of the "
                                        "editor and viewer stays: it should be a monospace one"));
    gen_add(fonts, tip(ui_font_row("File lists and paths", &g_state.buttons.font_list),
                       "The lists of files and the tabs Torrents, GitHub, Tox and Claude; best seen after a restart"));
    gen_add(fonts, ui_font_row("Buttons", &g_state.buttons.font_buttons));
    gen_add(fonts, ui_font_row("Tabs", &g_state.buttons.font_tabs));
    gen_add(fonts, ui_font_row("Bottom bar", &g_state.buttons.font_status));
    gen_add(fonts, ui_font_row("Editor and viewer", &g_state.buttons.font_code));
    gen_add(fonts, syntax_row());
    {   // the calculator's display: the system's (monospace) font or the digital DSEG
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_box_append(GTK_BOX(row), gtk_label_new("Calculator display"));
        static std::string digital_item;
        digital_item = calc::digital_font_installed() ? "Digital (DSEG)"
                                                      : "Digital (DSEG – not installed: emerge media-fonts/dseg)";
        const char *items[] = {"System font", digital_item.c_str(), nullptr};
        GtkWidget *dd = gtk_drop_down_new_from_strings(items);
        gtk_drop_down_set_selected(GTK_DROP_DOWN(dd), g_state.buttons.calc_font == "digital" ? 1 : 0);
        gtk_widget_set_tooltip_text(dd, "Digital: the numbers like on a calculator's display (the font DSEG, "
                                        "media-fonts/dseg from GURU, USE flag dseg)");
        g_signal_connect(dd, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer) {
            bool dig = gtk_drop_down_get_selected(GTK_DROP_DOWN(o)) == 1;
            g_state.buttons.calc_font = dig ? "digital" : "";
            calc::set_digital(dig);                      // the next calculator window
            std::string err;
            bcfg::save(g_state.buttons, &err);
        }), nullptr);
        gtk_box_append(GTK_BOX(row), dd);
        gen_add(fonts, row);
    }
    {   // the colour of the digital display
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_box_append(GTK_BOX(row), gtk_label_new("Digital display color"));
        const char *items[] = {"Green", "Yellow", "Red", "Blue", nullptr};
        static const char *const ids[] = {"", "yellow", "red", "blue"};
        GtkWidget *dd = gtk_drop_down_new_from_strings(items);
        guint sel = 0;
        for (guint i = 1; i < 4; ++i) if (g_state.buttons.calc_lcd == ids[i]) sel = i;
        gtk_drop_down_set_selected(GTK_DROP_DOWN(dd), sel);
        gtk_widget_set_tooltip_text(dd, "The color the digits of the calculator's digital display light in");
        g_signal_connect(dd, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer) {
            guint i = gtk_drop_down_get_selected(GTK_DROP_DOWN(o));
            g_state.buttons.calc_lcd = i < 4 ? ids[i] : "";
            calc::set_lcd(g_state.buttons.calc_lcd);       // the next calculator window
            std::string err;
            bcfg::save(g_state.buttons, &err);
        }), nullptr);
        gtk_box_append(GTK_BOX(row), dd);
        gen_add(fonts, row);
    }

    // ---- General ----
    GenCard window = card(G[0], "Behavior");
    GtkWidget *tray_cover_row = nullptr;
    gen_add(window, tip(check("Always dark", g_state.buttons.force_dark != "0", [](bool on) {
        g_state.buttons.force_dark = on ? "" : "0";
        std::string err;
        bcfg::save(g_state.buttons, &err);
        apply_dark_mode(on || geteuid() == 0);           // as root OpusFM stays dark
    }), "Dark also on a light desktop (XFCE, KDE …); off: the desktop's theme"));
    gen_add(window, tip(check("Remember window and tabs", g_state.saved.remember,
                              [](bool on) { g_state.saved.remember = on; }),
                        "The window, the tabs and the column widths are kept when OpusFM ends"));
    gen_add(window, tip(check("Close to the tray", g_state.buttons.close_to_tray == "1", [](bool on) {
        g_state.buttons.close_to_tray = on ? "1" : "";
        std::string err;
        bcfg::save(g_state.buttons, &err);
    }), "The close button of the window hides OpusFM into the tray; Quit ends it"));
    gen_add(window, tip(check("Underscores in names", g_state.buttons.name_underscores == "1", [](bool on) {
        g_state.buttons.name_underscores = on ? "1" : "";
        fileops::set_underscores(on);
        std::string err;
        bcfg::save(g_state.buttons, &err);
    }), "Spaces in the names of files and folders become underscores when you make or rename them (New file, New "
        "directory, Rename, Copy as, Move as); the arrow button of the dialog gives the name back as it was"));
    gen_add(window, tip(check("Show the keys pressed", !g_state.buttons.show_keys.empty(), [](bool on) {
        g_state.buttons.show_keys = on ? "1" : "";
        std::string err;
        bcfg::save(g_state.buttons, &err);
    }), "A small sign names each shortcut you use (to learn them)"));
    gen_add(window, tip(check("Descriptions of options", settings_desc_on(), [](bool on) {
        g_state.buttons.settings_desc = on ? "" : "0";
        std::string err;
        bcfg::save(g_state.buttons, &err);
        if (GtkWidget *r = settings_root()) apply_settings_help(r);
    }), "The help of each option in the About card beside its card (like this one)"));
    gen_add(window, tip(check("Help on hover", settings_tips_on(), [](bool on) {
        g_state.buttons.settings_tips = on ? "" : "0";
        std::string err;
        bcfg::save(g_state.buttons, &err);
        if (GtkWidget *r = settings_root()) apply_settings_help(r);
    }), "The same help as a tooltip when the mouse rests on an option of the Settings"));
    gen_add(window, tip(check("Settings in a tab", g_state.buttons.settings_tab == "1", [](bool on) {
        g_state.buttons.settings_tab = on ? "1" : "";
        std::string err;
        bcfg::save(g_state.buttons, &err);
    }), "Settings open next time in a tab of the lister (changes are seen at once in the other lister); "
        "Buttons then open in a window of their own, as wide as the button bar"));

    GenCard modules = card(G[0], "Modules");
    gen_add(modules, tip(check("One tab per module", g_state.buttons.module_single != "0", [](bool on) {
        g_state.buttons.module_single = on ? "" : "0";
        std::string err;
        bcfg::save(g_state.buttons, &err);
    }), "Tox, Torrents, GitHub, Apps (Claude, Ollama, Radiance: one for each folder) in one tab only: opening a module again shows its tab"));
    gen_add(modules, tip(check("Folders open beside a module", g_state.buttons.module_path != "replace", [](bool on) {
        g_state.buttons.module_path = on ? "" : "replace";
        std::string err;
        bcfg::save(g_state.buttons, &err);
    }), "A folder opened over a module (a path button, a disk …) opens in a new tab and the module stays; "
        "off: the folder replaces the module"));
    {
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_box_append(GTK_BOX(row), gtk_label_new("Album cover in the tray"));
        const char *items[] = {"While OpusFM is hidden", "Always", "Never", nullptr};
        GtkWidget *dd = gtk_drop_down_new_from_strings(items);
        const std::string &tc = g_state.buttons.tray_cover;
        gtk_drop_down_set_selected(GTK_DROP_DOWN(dd), tc == "always" ? 1 : tc == "never" ? 2 : 0);
        g_signal_connect(dd, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer) {
            guint sel = gtk_drop_down_get_selected(GTK_DROP_DOWN(o));
            g_state.buttons.tray_cover = sel == 1 ? "always" : sel == 2 ? "never" : "hidden";
            update_tray_icon();
            std::string err;
            bcfg::save(g_state.buttons, &err);
        }), nullptr);
        gtk_box_append(GTK_BOX(row), dd);
        tray_cover_row = tip(row, "The cover of the playing song as the tray icon");   // goes to the Player page (below)
    }
    {
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_box_append(GTK_BOX(row), gtk_label_new("Preview"));
        const char *items[] = {"As a tab of the other lister", "In a window", nullptr};
        GtkWidget *dd = gtk_drop_down_new_from_strings(items);
        gtk_drop_down_set_selected(GTK_DROP_DOWN(dd), g_state.buttons.preview_mode == "window" ? 1 : 0);
        g_signal_connect(dd, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer) {
            g_state.buttons.preview_mode = gtk_drop_down_get_selected(GTK_DROP_DOWN(o)) == 1 ? "window" : "lister";
            std::string err;
            bcfg::save(g_state.buttons, &err);
        }), nullptr);
        gtk_box_append(GTK_BOX(row), dd);
        gen_add(lists, tip(row, "Where the preview (Alt+P) shows the file under the cursor"));
    }

    // ---- Tabs & Window ----
    GenCard pathc = card(W[1], "Path column");
    gen_add(pathc, tip(path_side_row(), "The column of folder and disk buttons: left or right of the button bar"));
    gen_add(pathc, tip(path_width_row(), "The width of the path column"));
    gen_add(pathc, tip(check("Open places in a new tab", g_state.buttons.place_tab != "0", [](bool on) {
        g_state.buttons.place_tab = on ? "" : "0";
        std::string err;
        bcfg::save(g_state.buttons, &err);
    }), "On: a folder, disk or connection button opens in a new tab, so the folder open now is never replaced "
        "(when the place is open in a tab already, that tab is shown). Off: it opens in the current tab"));
    gen_add(pathc, tip(check("Right click opens in the right lister", g_state.buttons.path_click != "active", [](bool on) {
        g_state.buttons.path_click = on ? "" : "active";
        std::string err;
        bcfg::save(g_state.buttons, &err);
        rebuild_bar();
    }), "On: a left click on a folder button opens it in the left lister, a right click in the right one. "
        "Off: a click opens it in the active lister (click into the lister you want first)"));
    gen_add(pathc, tip(check("Lister icons on the buttons", g_state.buttons.path_arrows != "0", [](bool on) {
        g_state.buttons.path_arrows = on ? "1" : "0";
        std::string err;
        bcfg::save(g_state.buttons, &err);
        rebuild_bar();
    }), "Each folder button has two small parts: open in the left or in the right lister"));
    gen_add(pathc, tip(check("Device icons", g_state.buttons.path_icon_dev == "1", [](bool on) {
        g_state.buttons.path_icon_dev = on ? "1" : "0";
        std::string err;
        bcfg::save(g_state.buttons, &err);
        rebuild_bar();
    }), "Icons of the devices: USB stick, CD / DVD, disk, FTP, SFTP, SMB"));
    gen_add(pathc, tip(check("Folder icons", g_state.buttons.path_icon_dir == "1", [](bool on) {
        g_state.buttons.path_icon_dir = on ? "1" : "0";
        std::string err;
        bcfg::save(g_state.buttons, &err);
        rebuild_bar();
    }), "Folder icons on the folder buttons"));
    gen_add(pathc, tip(check("Folder names as on the disk", g_state.buttons.path_names == "1", [](bool on) {
        g_state.buttons.path_names = on ? "1" : "";
        std::string err;
        bcfg::save(g_state.buttons, &err);
        rebuild_bar();
    }), "The folder buttons show the folder's own name (Documents in place of DOCUMENTS); "
        "a middle click on the column switches it too"));

    GenCard sizes = card(W[1], "Window sizes");
    const char *size_help = "The size of the window in px when it opens (0 × 0 = default)";
    gen_add(sizes, tooltip_only(tip(size_row("Editor (F4)", &bcfg::Config::size_editor, winsize::Editor), size_help)));
    gen_add(sizes, tooltip_only(tip(size_row("Text viewer (F3)", &bcfg::Config::size_viewer, winsize::Viewer), size_help)));
    gen_add(sizes, tooltip_only(tip(size_row("Image viewer", &bcfg::Config::size_image, winsize::Image), size_help)));
    gen_add(sizes, tip(size_row("Markdown", &bcfg::Config::size_markdown, winsize::Markdown), size_help));

    GenCard bottom = card(G[1], "Bottom bar");
    gen_add(bottom, general_checks({
        check("Date and time", g_state.saved.show_clock,
              [](bool on) { g_state.saved.show_clock = on; update_status_bar(); }),
        check("Free disk space", g_state.saved.show_disk,
              [](bool on) { g_state.saved.show_disk = on; update_status_bar(); }),
        check("Memory (RAM)", g_state.saved.show_ram,
              [](bool on) { g_state.saved.show_ram = on; update_status_bar(); }),
        check("CPU usage and load", g_state.saved.show_cpu,
              [](bool on) { g_state.saved.show_cpu = on; update_status_bar(); }),
        check("Kernel version", g_state.saved.show_kernel,
              [](bool on) { g_state.saved.show_kernel = on; update_status_bar(); })}));

    GenCard tabs = card(W[0], "Tabs");
    GtkWidget *trows = tabs_rows();
    g_object_ref_sink(trows);
    std::vector<GtkWidget *> tparts;
    for (GtkWidget *ch = gtk_widget_get_first_child(trows); ch; ch = gtk_widget_get_next_sibling(ch)) tparts.push_back(ch);
    for (GtkWidget *ch : tparts) { g_object_ref(ch); gtk_box_remove(GTK_BOX(trows), ch); }
    for (GtkWidget *ch : tparts) { gen_add(tabs, ch); g_object_unref(ch); }
    g_object_unref(trows);

    GenCard bbar = card(W[0], "Button bar");
    {
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        GtkWidget *lbl = gtk_label_new("Button height (px)");
        gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
        gtk_widget_set_hexpand(lbl, TRUE);
        GtkWidget *sp = gtk_spin_button_new_with_range(-6, 10, 1);
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(sp), g_state.buttons.button_height.empty() ? 0 : std::atoi(g_state.buttons.button_height.c_str()));
        gtk_widget_set_tooltip_text(sp, "Lower buttons leave more room for the listers; higher ones are easier to hit");

        g_signal_connect(sp, "value-changed", G_CALLBACK(+[](GtkSpinButton *s, gpointer) {
            int v = gtk_spin_button_get_value_as_int(s);
            g_state.buttons.button_height = v ? std::to_string(v) : "";
            std::string err;
            bcfg::save(g_state.buttons, &err);
            apply_ui_css();                          // at once, every bar
        }), nullptr);
        gtk_box_append(GTK_BOX(row), lbl);
        gtk_box_append(GTK_BOX(row), sp);
        gen_add(bbar, tip(row, "Pixels added to the height of the buttons (0 = the theme's)"));
    }
    {   // the chips of minimised copy / move / delete / command windows in the strip above the buttons
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        GtkWidget *lbl = gtk_label_new("Minimized window: minimal width (px)");
        gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
        gtk_widget_set_hexpand(lbl, TRUE);
        GtkWidget *sp = gtk_spin_button_new_with_range(150, 900, 10);
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(sp), g_state.buttons.chip_width.empty() ? 250 : std::atoi(g_state.buttons.chip_width.c_str()));
        g_signal_connect(sp, "value-changed", G_CALLBACK(+[](GtkSpinButton *s, gpointer) {
            int v = gtk_spin_button_get_value_as_int(s);
            g_state.buttons.chip_width = v == 250 ? "" : std::to_string(v);
            std::string err;
            bcfg::save(g_state.buttons, &err);
            taskbar::set_chip_width(v);                  // at once, the chips shown too
        }), nullptr);
        gtk_box_append(GTK_BOX(row), lbl);
        gtk_box_append(GTK_BOX(row), sp);
        gen_add(bbar, tip(row, "The chips of minimized copy, move, delete or command windows above the buttons share the width "
                               "of the window equally (one: the left half, two: a half each); this is the least a chip "
                               "gets. The name gets as much of it as it needs, the progress bar the rest"));
    }

    {
        GenCard ic = card(P[0], "Image viewer");
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        GtkWidget *lbl = gtk_label_new("Mouse wheel");
        gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
        gtk_widget_set_size_request(lbl, 190, -1);
        const char *items[] = {"Zooms", "Goes to the previous / next picture", nullptr};
        GtkWidget *dd = gtk_drop_down_new_from_strings(items);
        gtk_drop_down_set_selected(GTK_DROP_DOWN(dd), g_state.buttons.img_wheel == "browse" ? 1 : 0);
        g_signal_connect(dd, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer) {
            bool browse = gtk_drop_down_get_selected(GTK_DROP_DOWN(o)) == 1;
            g_state.buttons.img_wheel = browse ? "browse" : "zoom";
            imageview::set_wheel_browse(browse);
            std::string err;
            bcfg::save(g_state.buttons, &err);
        }), nullptr);
        gtk_box_append(GTK_BOX(row), lbl);
        gtk_box_append(GTK_BOX(row), dd);
        gen_add(ic, tip(row, "What the mouse wheel does in the image viewer (F3 on a picture): zoom the picture in and out, "
                             "or go to the previous / next picture of the folder (Ctrl + wheel zooms then). "
                             "A big picture is moved by dragging it with the mouse"));
    }
    GenCard pc = card(P[0], "Player");
    gen_add(pc, tip(hwdec_row(), "Videos decoded by the graphics card (faster, cooler) or by the processor (when the GPU makes trouble)"));
    {
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_box_append(GTK_BOX(row), gtk_label_new("Title width (characters)"));
        GtkWidget *sp = gtk_spin_button_new_with_range(10, 120, 1);
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(sp), g_state.buttons.player_title.empty() ? 40 : std::atoi(g_state.buttons.player_title.c_str()));
        g_signal_connect(sp, "value-changed", G_CALLBACK(+[](GtkSpinButton *s, gpointer) {
            int v = gtk_spin_button_get_value_as_int(s);
            g_state.buttons.player_title = std::to_string(v);
            mpvview::set_title_width(v);
            std::string err;
            bcfg::save(g_state.buttons, &err);
        }), nullptr);
        gtk_box_append(GTK_BOX(row), sp);
        gen_add(pc, tip(row, "How much of the song title the docked player shows"));
    }
    {
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_box_append(GTK_BOX(row), gtk_label_new("Docked player and Tox call"));
        const char *items[] = {"At the very bottom", "Above the buttons", nullptr};
        GtkWidget *dd = gtk_drop_down_new_from_strings(items);
        gtk_drop_down_set_selected(GTK_DROP_DOWN(dd), g_state.buttons.player_dock_pos == "above" ? 1 : 0);
        g_signal_connect(dd, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer) {
            bool above = gtk_drop_down_get_selected(GTK_DROP_DOWN(o)) == 1;
            g_state.buttons.player_dock_pos = above ? "above" : "";
            std::string err;
            bcfg::save(g_state.buttons, &err);
            place_dock(above);                           // at once, also while it plays
        }), nullptr);
        gtk_box_append(GTK_BOX(row), dd);
        gen_add(pc, tip(row, "Where the docked player and the bar of a Tox call stand (always both in one place)"));
    }
    {
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_box_append(GTK_BOX(row), gtk_label_new("Player window colors"));
        const char *items[] = {"System (GTK)", "OpusFM", nullptr};
        GtkWidget *dd = gtk_drop_down_new_from_strings(items);
        gtk_drop_down_set_selected(GTK_DROP_DOWN(dd), g_state.buttons.player_colors == "opusfm" ? 1 : 0);
        g_signal_connect(dd, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer) {
            bool own = gtk_drop_down_get_selected(GTK_DROP_DOWN(o)) == 1;
            g_state.buttons.player_colors = own ? "opusfm" : "";
            std::string err;
            bcfg::save(g_state.buttons, &err);
            playercolors::set_system(!own);              // at once, also while it plays
        }), nullptr);
        gtk_box_append(GTK_BOX(row), dd);
        gen_add(pc, tip(row, "The music and video player in its own window: in the colors of the desktop, or of OpusFM"));
    }
    if (tray_cover_row) gen_add(pc, tray_cover_row);
    GenCard pc_player = pc;
    {   // YouTube: the layout of the viewer and the format of the audio downloads
        GenCard yc = card(P[0], "YouTube");
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_box_append(GTK_BOX(row), gtk_label_new("Layout"));
        const char *items[] = {"Player above the list", "Player beside the list", nullptr};
        GtkWidget *dd = gtk_drop_down_new_from_strings(items);
        gtk_drop_down_set_selected(GTK_DROP_DOWN(dd), g_state.buttons.yt_layout == "side" ? 1 : 0);
        g_signal_connect(dd, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer) {
            g_state.buttons.yt_layout = gtk_drop_down_get_selected(GTK_DROP_DOWN(o)) == 1 ? "side" : "top";
            std::string err;
            bcfg::save(g_state.buttons, &err);
        }), nullptr);
        gtk_box_append(GTK_BOX(row), dd);
        gen_add(yc, tip(row, "How the YouTube viewer opens next time (its own button switches it too)"));
        static const char *const fmts[] = {"opus", "mp3", "m4a", "flac", "wav", "aac", "vorbis", nullptr};
        GtkWidget *row2 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_box_append(GTK_BOX(row2), gtk_label_new("Audio format"));
        GtkWidget *fd = gtk_drop_down_new_from_strings(fmts);
        guint fsel = 0;
        for (guint i = 0; fmts[i]; ++i)
            if (g_state.buttons.yt_audio == fmts[i]) fsel = i;
        gtk_drop_down_set_selected(GTK_DROP_DOWN(fd), fsel);
        g_signal_connect(fd, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer) {
            guint i = gtk_drop_down_get_selected(GTK_DROP_DOWN(o));
            g_state.buttons.yt_audio = i == 0 || i >= 7 ? "" : fmts[i];
            std::string err;
            bcfg::save(g_state.buttons, &err);
        }), nullptr);
        gtk_box_append(GTK_BOX(row2), fd);
        gen_add(yc, tip(row2, "The format of the audio downloads (yt-dlp --audio-format); the next YouTube window "
                              "names its button after it"));
    }
    {   // the keys of the music player
        GenCard kc = card(P[1], "Keys of the music player");
        const char *keys_help = "The keys work while OpusFM has the focus and music plays (in the main window and in "
                                "the player); without music the keys are what they were (Ctrl+P: the Preview window). "
                                "The multimedia keys of the keyboard (▶ ⏭ ⏮) go through the system and work always. "
                                "In text fields (the path, search) the keys stay the text's.";
        for (int i = 0; i < 6; ++i) gen_add(kc, player_key_row(i));
        GtkWidget *kn = gtk_label_new(keys_help);                // the help once, under the keys
        gtk_label_set_xalign(GTK_LABEL(kn), 0.0f);
        gtk_label_set_wrap(GTK_LABEL(kn), TRUE);
        gtk_widget_add_css_class(kn, "gen-note");
        gen_add(kc, kn);
    }
    pc = card(K[1], "Colors");
    gen_add(pc, ui_colour_row("Selected files", &g_state.buttons.ui_selected, "rgba(53,132,228,0.35)"));
    gen_add(pc, ui_colour_row("Selected text", &g_state.buttons.ui_selected_text, "#f6d32d"));
    gen_add(pc, ui_colour_row("Active panel frame", &g_state.buttons.ui_active, "#3584e4"));
    // As root OpusFM takes these two instead (one buttons.conf can serve both; the red tells "careful, root").
    gen_add(pc, ui_colour_row("Root: selected files", &g_state.buttons.ui_root_selected, "rgba(165,29,45,0.35)"));
    gen_add(pc, ui_colour_row("Root: active panel frame", &g_state.buttons.ui_root_active, "rgb(165,29,45)"));
    // the bottom bar (clock, disk, CPU …) is a big button (it switches the banks): coloured like one
    gen_add(pc, ui_colour_row("Bottom bar background", &g_state.buttons.ui_status_bg, "rgba(0,0,0,0)"));
    gen_add(pc, ui_colour_row("Bottom bar text", &g_state.buttons.ui_status_fg, "#ffffff"));
    gen_add(pc, ui_colour_row("Text cursor", &g_state.buttons.ui_caret, "#ffffff"));
    {
        // the "Recently used" colours of OpusFM's colour box (~/.config/opusfm/colors-recent): emptied here
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        gtk_box_append(GTK_BOX(row), gtk_label_new("Recently used colors"));
        GtkWidget *hold = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        GtkWidget *clr = gtk_button_new_with_label("Clear");
        gtk_widget_set_halign(clr, GTK_ALIGN_START);
        g_signal_connect(clr, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer) {
            gtk_button_set_label(b, colorpick::clear_recent() ? "Cleared" : "Could not clear");
        }), nullptr);
        gtk_box_append(GTK_BOX(hold), clr);
        gtk_box_append(GTK_BOX(row), hold);
        gen_add(pc, row);
    }
    (void)pc_player;
    return general_sw;
}

ButtonSpec effective_spec(int bank, int slot);

// ---- Disks and media: what is mounted (Add) and what the path column holds now (move / remove) ----

// The system directories offered in Settings → Disks; their buttons share one look (sysdir_fg / sysdir_bg).
// /home is not one (the users' own folders: the HOME button and the user's folders cover it).
const char *const kSysdirs[] = {"/", "/boot", "/dev", "/etc", "/media", "/mnt", "/opt", "/proc",
                                "/root", "/run", "/srv", "/sys", "/tmp", "/usr", "/var", nullptr};
const char *const kSysdirFg = "#ffffff";
const char *const kSysdirBg = "#1c71d8";

bool is_sysdir(const std::string &dir) {
    for (int i = 0; kSysdirs[i]; ++i)
        if (dir == kSysdirs[i]) return true;
    return false;
}

struct DisksUi {
    GtkWidget *mounted = nullptr, *column = nullptr, *status = nullptr, *e_label = nullptr, *e_path = nullptr;
    GtkWidget *cb_fg = nullptr, *cb_bg = nullptr, *bt_fg = nullptr, *bt_bg = nullptr, *editing = nullptr;
    int sel = -1;                                        // the path button being edited (-1 = none)
    std::vector<GtkWidget *> sysdirs;                    // the check boxes of the system directories
    bool syncing = false;                                // refresh_disks() is setting them (no add / remove)
};
DisksUi *g_disks = nullptr;

void refresh_disks();

bool path_slot_used(int s) {
    ButtonSpec e = effective_spec(bcfg::kPathBank, s);
    return !e.label.empty() || e.on_left || e.on_right;
}

std::vector<int> used_path_slots() {
    std::vector<int> v;
    for (int s = 0; s < path_rows(); ++s)
        if (path_slot_used(s)) v.push_back(s);
    return v;
}

// Rewrites the column so that the given slots (in this order) follow each other from the top.
void rewrite_path_column(const std::vector<int> &order) {
    bcfg::Config &cfg = g_state.buttons;
    std::vector<bcfg::Override> list;
    for (int s : order) {
        const bcfg::Override *o = cfg.find(bcfg::kPathBank, s);
        list.push_back(o ? *o : bcfg::Override{});
    }
    for (auto it = cfg.slots.begin(); it != cfg.slots.end();)
        it = it->first.first == bcfg::kPathBank ? cfg.slots.erase(it) : std::next(it);
    for (size_t i = 0; i < list.size(); ++i) cfg.slots[{bcfg::kPathBank, static_cast<int>(i)}] = list[i];
    int n = static_cast<int>(list.size());
    cfg.path_rows = n > cfg.rows ? n : 0;
}

void disks_commit(const std::string &ok_text) {
    std::string err;
    bool ok = bcfg::save(g_state.buttons, &err);
    rebuild_bar();
    refresh_disks();
    buttoned::refresh();                       // the Buttons page shows the same column
    if (g_disks) gtk_label_set_text(GTK_LABEL(g_disks->status), (ok ? ok_text : "Cannot save: " + err).c_str());
}

struct DiskAct { int kind; int slot; std::string label, path; };   // 0 add mounted, 1 remove, 2 up, 3 down, 4 add typed, 5 edit, 6 save edited

std::string disk_colour(GtkWidget *check, GtkWidget *button) {
    if (!gtk_check_button_get_active(GTK_CHECK_BUTTON(check))) return "";
    return colorpick::css(button);
}

void disk_set_colour(GtkWidget *check, GtkWidget *button, const std::string &css) {
    GdkRGBA c;
    bool on = !css.empty() && gdk_rgba_parse(&c, css.c_str());
    gtk_check_button_set_active(GTK_CHECK_BUTTON(check), on);
    if (on) colorpick::set_rgba(button, &c);
}

void disk_act(GtkButton *, gpointer p) {
    DiskAct act = *static_cast<DiskAct *>(p);     // the button (and with it *p) goes away when the lists are rebuilt
    DiskAct *a = &act;
    make_owned();
    bcfg::Config &cfg = g_state.buttons;
    std::vector<int> used = used_path_slots();

    if (a->kind == 5) {                                  // load a path button into the form
        if (!g_disks) return;
        ButtonSpec e = effective_spec(bcfg::kPathBank, a->slot);
        const bcfg::Override *o = cfg.find(bcfg::kPathBank, a->slot);
        std::string path = o && o->side[0].has_func && o->side[0].func.id == "goto" ? o->side[0].func.arg : "";
        gtk_editable_set_text(GTK_EDITABLE(g_disks->e_label), e.label.c_str());
        gtk_editable_set_text(GTK_EDITABLE(g_disks->e_path), path.c_str());
        disk_set_colour(g_disks->cb_fg, g_disks->bt_fg, e.fg);
        disk_set_colour(g_disks->cb_bg, g_disks->bt_bg, e.bg);
        g_disks->sel = a->slot;
        gtk_label_set_text(GTK_LABEL(g_disks->editing), ("Editing the button in row " + std::to_string(a->slot + 1) +
                           (path.empty() ? " (its function is not a directory: only label and colors are changed)" : "")).c_str());
        return;
    }
    if (a->kind == 6) {                                  // save the form into the selected button
        if (!g_disks) return;
        if (g_disks->sel < 0 || !path_slot_used(g_disks->sel)) {
            gtk_label_set_text(GTK_LABEL(g_disks->status), "Choose a button with Edit first.");
            return;
        }
        std::string label = gtk_editable_get_text(GTK_EDITABLE(g_disks->e_label));
        std::string path = gtk_editable_get_text(GTK_EDITABLE(g_disks->e_path));
        bcfg::Override &o = cfg.get(bcfg::kPathBank, g_disks->sel);
        if (!label.empty()) { o.side[0].has_label = true; o.side[0].label = label.substr(0, 10); }
        if (!path.empty()) {
            o.side[0].has_func = true;
            o.side[0].func = bcfg::Func{"goto", path};
            o.side[1].has_func = true;
            o.side[1].func = bcfg::Func{"goto_other", path};
        }
        std::string fg = disk_colour(g_disks->cb_fg, g_disks->bt_fg), bg = disk_colour(g_disks->cb_bg, g_disks->bt_bg);
        o.side[0].has_fg = !fg.empty(); o.side[0].fg = fg;
        o.side[0].has_bg = !bg.empty(); o.side[0].bg = bg;
        disks_commit("Saved.");
        return;
    }

    if (a->kind == 0 || a->kind == 4) {
        std::string shown = a->kind == 0 ? a->label : "";
        if (a->kind == 4) {                              // typed in by hand
            if (!g_disks) return;
            a->path = gtk_editable_get_text(GTK_EDITABLE(g_disks->e_path));
            a->label = gtk_editable_get_text(GTK_EDITABLE(g_disks->e_label));
            if (a->path.empty()) { gtk_label_set_text(GTK_LABEL(g_disks->status), "Enter a directory."); return; }
            shown = a->label;
        }
        if (shown.empty()) {
            gchar *base = g_path_get_basename(a->path.c_str());
            shown = (a->path == "/" || !*base) ? "/" : base;
            g_free(base);
        }
        if (shown.size() > 10) shown = shown.substr(0, 10);

        bcfg::Override o;
        o.side[0].has_label = true;
        o.side[0].label = shown;
        o.side[0].has_func = true;
        o.side[0].func = bcfg::Func{"goto", a->path};
        o.side[1].has_func = true;
        o.side[1].func = bcfg::Func{"goto_other", a->path};
        if (a->kind == 4 && g_disks) {
            std::string fg = disk_colour(g_disks->cb_fg, g_disks->bt_fg), bg = disk_colour(g_disks->cb_bg, g_disks->bt_bg);
            if (!fg.empty()) { o.side[0].has_fg = true; o.side[0].fg = fg; }
            if (!bg.empty()) { o.side[0].has_bg = true; o.side[0].bg = bg; }
        }
        int slot = path_rows();                          // after the last used place
        if (!used.empty()) slot = std::max(slot, used.back() + 1);
        cfg.slots[{bcfg::kPathBank, slot}] = o;
        used.push_back(slot);
        rewrite_path_column(used);
        disks_commit("Added: " + shown);
        return;
    }

    auto it = std::find(used.begin(), used.end(), a->slot);
    if (it == used.end()) return;
    if (a->kind == 1) {
        used.erase(it);
        rewrite_path_column(used);
        disks_commit("Removed.");
    } else {
        auto other = a->kind == 2 ? (it == used.begin() ? it : it - 1) : (it + 1 == used.end() ? it : it + 1);
        std::iter_swap(it, other);
        rewrite_path_column(used);
        disks_commit("Moved.");
    }
}

void disk_act_free(gpointer p, GClosure *) { delete static_cast<DiskAct *>(p); }

GtkWidget *disk_button(const char *text, DiskAct act) {
    GtkWidget *b = gtk_button_new_with_label(text);
    g_signal_connect_data(b, "clicked", G_CALLBACK(disk_act), new DiskAct(std::move(act)), disk_act_free, GConnectFlags(0));
    return b;
}

GtkWidget *disk_row() {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    for (auto set : {gtk_widget_set_margin_top, gtk_widget_set_margin_bottom})
        set(row, 4);
    gtk_widget_set_margin_start(row, 6);
    gtk_widget_set_margin_end(row, 6);
    return row;
}

std::string mount_icon(GMount *m);   // below (the path column)

// A row of the two lists: the name | icon + where it goes (like the rules of File types). device: a disk / medium.
// `names` gives the names of both lists one width: that of the longest name (a very long one is cut at 48 characters,
// the tooltip shows it whole).
void disk_row_text(GtkWidget *row, GtkSizeGroup *names, const std::string &name, const std::string &where,
                   const std::string &icon) {
    GtkWidget *n = gtk_label_new(name.c_str());
    gtk_label_set_xalign(GTK_LABEL(n), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(n), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(n), 48);
    gtk_widget_set_tooltip_text(n, name.c_str());
    gtk_size_group_add_widget(names, n);
    gtk_box_append(GTK_BOX(row), n);
    gtk_box_append(GTK_BOX(row), gtk_separator_new(GTK_ORIENTATION_VERTICAL));
    if (GIcon *gi = icon.empty() ? nullptr : g_icon_new_for_string(icon.c_str(), nullptr)) {
        GtkWidget *ic = gtk_image_new_from_gicon(gi);
        g_object_unref(gi);
        gtk_widget_add_css_class(ic, "dim-label");
        gtk_box_append(GTK_BOX(row), ic);
    }
    GtkWidget *w = gtk_label_new(where.c_str());
    gtk_label_set_xalign(GTK_LABEL(w), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(w), PANGO_ELLIPSIZE_MIDDLE);
    gtk_widget_set_hexpand(w, TRUE);
    gtk_widget_add_css_class(w, "dim-label");
    gtk_box_append(GTK_BOX(row), w);
}

void clear_list(GtkWidget *list) {
    while (GtkWidget *c = gtk_widget_get_first_child(list)) gtk_list_box_remove(GTK_LIST_BOX(list), c);
}

void refresh_disks() {
    if (!g_disks) return;
    clear_list(g_disks->mounted);
    clear_list(g_disks->column);

    std::set<std::string> have;
    std::vector<int> used = used_path_slots();
    GtkSizeGroup *names = gtk_size_group_new(GTK_SIZE_GROUP_HORIZONTAL);   // one width of the names in both lists
    // the roots of what is mounted: their buttons get the icon of a disk
    std::map<std::string, std::string> mount_roots;      // path → its icon
    {
        GVolumeMonitor *vm0 = g_volume_monitor_get();
        GList *ms = g_volume_monitor_get_mounts(vm0);
        for (GList *l = ms; l; l = l->next) {
            GFile *r = g_mount_get_root(G_MOUNT(l->data));
            if (char *p = g_file_get_path(r)) { mount_roots[p] = mount_icon(G_MOUNT(l->data)); g_free(p); }
            g_object_unref(r);
        }
        g_list_free_full(ms, g_object_unref);
        g_object_unref(vm0);
    }
    for (size_t i = 0; i < used.size(); ++i) {
        ButtonSpec e = effective_spec(bcfg::kPathBank, used[i]);
        std::string target = e.left_title.empty() ? e.tooltip : e.left_title;
        const bcfg::Override *o = g_state.buttons.find(bcfg::kPathBank, used[i]);
        bool is_dir = o && o->side[0].has_func && o->side[0].func.id == "goto";
        if (is_dir) {
            have.insert(o->side[0].func.arg);
            target = o->side[0].func.arg;                // just the directory (the icon says "go there")
        }

        GtkWidget *row = disk_row();
        std::string icon;
        if (is_dir) {
            auto mr = mount_roots.find(target);
            icon = mr != mount_roots.end() ? mr->second : "opusfm-folder-symbolic";
        }
        disk_row_text(row, names, e.label, target, icon);
        GtkWidget *up = disk_button("▲", {2, used[i], "", ""});
        GtkWidget *down = disk_button("▼", {3, used[i], "", ""});
        gtk_widget_set_sensitive(up, i > 0);
        gtk_widget_set_sensitive(down, i + 1 < used.size());
        gtk_box_append(GTK_BOX(row), disk_button("Edit", {5, used[i], "", ""}));
        gtk_box_append(GTK_BOX(row), up);
        gtk_box_append(GTK_BOX(row), down);
        gtk_box_append(GTK_BOX(row), disk_button("Remove", {1, used[i], "", ""}));
        gtk_list_box_append(GTK_LIST_BOX(g_disks->column), row);
    }
    g_disks->syncing = true;                             // ticked = the path column has a button for it
    for (GtkWidget *cb : g_disks->sysdirs) {
        const char *dir = static_cast<const char *>(g_object_get_data(G_OBJECT(cb), "dir"));
        gtk_check_button_set_active(GTK_CHECK_BUTTON(cb), dir && have.count(dir) > 0);
    }
    g_disks->syncing = false;

    GVolumeMonitor *vm = g_volume_monitor_get();
    GList *mounts = g_volume_monitor_get_mounts(vm);
    for (GList *l = mounts; l; l = l->next) {
        GMount *mnt = G_MOUNT(l->data);
        if (g_mount_is_shadowed(mnt)) continue;
        GFile *root = g_mount_get_root(mnt);
        char *path = g_file_get_path(root);
        char *name = g_mount_get_name(mnt);
        if (path) {
            GtkWidget *row = disk_row();
            disk_row_text(row, names, name ? name : "?", path, mount_icon(mnt));
            gtk_list_box_append(GTK_LIST_BOX(g_disks->mounted), row);
        }
        g_free(path);
        g_free(name);
        g_object_unref(root);
    }
    g_list_free_full(mounts, g_object_unref);
    g_object_unref(vm);
    g_object_unref(names);
}

GtkWidget *scrolled_list(GtkWidget **list_out) {
    GtkWidget *list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
    GtkWidget *sw = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), list);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_EXTERNAL);   // mouse wheel, no bar
    gtk_widget_set_vexpand(sw, TRUE);
    GtkWidget *frame = gtk_frame_new(nullptr);
    gtk_frame_set_child(GTK_FRAME(frame), sw);
    gtk_widget_set_vexpand(frame, TRUE);
    *list_out = list;
    return frame;
}

// A colour of the automatic look of some path buttons (mounted media, system directories): `field` in buttons.conf.
GtkWidget *look_colour_button(std::string *field, const char *def) {
    GtkWidget *b = colorpick::button_new();
    GdkRGBA c;
    if (field->empty() || !gdk_rgba_parse(&c, field->c_str())) gdk_rgba_parse(&c, def);
    colorpick::set_rgba(b, &c);
    colorpick::on_changed(b, [field](GtkWidget *w) {
        *field = colorpick::css(w);
        std::string err;
        bcfg::save(g_state.buttons, &err);
        rebuild_bar();
    });
    return b;
}

GtkWidget *media_colour_button(bool foreground) {
    return foreground ? look_colour_button(&g_state.buttons.media_fg, "#ffffff")
                      : look_colour_button(&g_state.buttons.media_bg, "#1a7f5a");
}

GtkWidget *disks_column(const char *title, GtkWidget **list_out) {
    GtkWidget *col = settingsui::card(title, scrolled_list(list_out));
    gtk_widget_set_hexpand(col, TRUE);
    return col;
}

// A system directory ticked / unticked: adds a button "/boot" to the path column, or removes its button.
void sysdir_toggled(GtkCheckButton *cb, gpointer) {
    if (!g_disks || g_disks->syncing) return;
    std::string dir = static_cast<const char *>(g_object_get_data(G_OBJECT(cb), "dir"));
    if (gtk_check_button_get_active(cb)) {
        std::string label = dir == "/" ? "/" : dir.substr(1);      // "/boot" -> "BOOT"
        for (char &ch : label) ch = static_cast<char>(g_ascii_toupper(ch));
        DiskAct act{0, -1, label, dir};
        disk_act(nullptr, &act);
        return;
    }
    for (int s : used_path_slots()) {
        const bcfg::Override *o = g_state.buttons.find(bcfg::kPathBank, s);
        if (o && o->side[0].has_func && o->side[0].func.id == "goto" && o->side[0].func.arg == dir) {
            DiskAct act{1, s, "", ""};
            disk_act(nullptr, &act);
            return;
        }
    }
}

GtkWidget *build_disks_page() {
    GtkWidget *box = page_box();
    delete g_disks;
    g_disks = new DisksUi;

    GtkWidget *cols = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);   // the cards below each other
    gtk_widget_set_vexpand(cols, TRUE);

    // top: mounted media (first in the path column, own colours)
    GtkWidget *left = disks_column("Mounted media (shown at the top of the path column)", &g_disks->mounted);
    if (GtkWidget *msw = gtk_widget_get_ancestor(g_disks->mounted, GTK_TYPE_SCROLLED_WINDOW)) {
        // above the path column: only as high as its media need (a few rows), the rest goes to the path column
        gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(msw), TRUE);
        gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(msw), 170);
        gtk_widget_set_vexpand(msw, FALSE);
        if (GtkWidget *fr = gtk_widget_get_parent(msw)) gtk_widget_set_vexpand(fr, FALSE);
        gtk_widget_set_vexpand(left, FALSE);
    }
    // nothing mounted: a line of text instead of an empty frame (it was drawn as a dark line over the colours)
    GtkWidget *none = gtk_label_new("No media mounted now");
    gtk_widget_set_margin_top(none, 8);
    gtk_widget_set_margin_bottom(none, 8);
    gtk_widget_add_css_class(none, "dim-label");
    gtk_list_box_set_placeholder(GTK_LIST_BOX(g_disks->mounted), none);
    GtkWidget *colours = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(colours), gtk_label_new("Text"));
    gtk_box_append(GTK_BOX(colours), media_colour_button(true));
    gtk_box_append(GTK_BOX(colours), gtk_label_new("Background"));
    gtk_box_append(GTK_BOX(colours), media_colour_button(false));
    gtk_box_append(GTK_BOX(left), colours);
    gtk_box_append(GTK_BOX(cols), left);

    // right: the path buttons
    GtkWidget *right = disks_column("Path column", &g_disks->column);
    g_disks->editing = gtk_label_new("Add a path below, or press Edit on a button to change it.");
    gtk_label_set_xalign(GTK_LABEL(g_disks->editing), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(g_disks->editing), TRUE);
    settingsui::note(g_disks->editing);
    gtk_box_append(GTK_BOX(right), g_disks->editing);

    GtkWidget *own = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    g_disks->e_label = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(g_disks->e_label), "Label");
    gtk_entry_set_max_length(GTK_ENTRY(g_disks->e_label), 10);
    gtk_widget_set_size_request(g_disks->e_label, 90, -1);
    g_disks->e_path = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(g_disks->e_path), "Directory, e.g. ~/Music");
    gtk_widget_set_hexpand(g_disks->e_path, TRUE);
    gtk_box_append(GTK_BOX(own), g_disks->e_label);
    gtk_box_append(GTK_BOX(own), g_disks->e_path);
    gtk_box_append(GTK_BOX(right), own);

    GtkWidget *cl = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    g_disks->cb_fg = gtk_check_button_new_with_label("Text color");
    g_disks->bt_fg = colorpick::button_new();
    colorpick::on_changed(g_disks->bt_fg, [](GtkWidget *) { gtk_check_button_set_active(GTK_CHECK_BUTTON(g_disks->cb_fg), TRUE); });
    g_disks->cb_bg = gtk_check_button_new_with_label("Background");
    g_disks->bt_bg = colorpick::button_new();
    colorpick::on_changed(g_disks->bt_bg, [](GtkWidget *) { gtk_check_button_set_active(GTK_CHECK_BUTTON(g_disks->cb_bg), TRUE); });
    for (GtkWidget *w : {g_disks->cb_fg, g_disks->bt_fg, g_disks->cb_bg, g_disks->bt_bg}) gtk_box_append(GTK_BOX(cl), w);
    gtk_box_append(GTK_BOX(right), cl);

    GtkWidget *acts = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_halign(acts, GTK_ALIGN_END);
    gtk_box_append(GTK_BOX(acts), disk_button("Save changes", {6, -1, "", ""}));
    gtk_box_append(GTK_BOX(acts), disk_button("Add as new", {4, -1, "", ""}));
    gtk_box_append(GTK_BOX(right), acts);
    gtk_box_append(GTK_BOX(cols), right);
    gtk_box_append(GTK_BOX(box), cols);

    {   // system directories: tick the ones that should have a button in the path column
        GtkWidget *flow = gtk_flow_box_new();
        gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(flow), GTK_SELECTION_NONE);
        gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(flow), TRUE);
        gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(flow), 16);
        const char *const *dirs = kSysdirs;
        for (int i = 0; dirs[i]; ++i) {
            GtkWidget *cb = gtk_check_button_new_with_label(dirs[i]);
            g_object_set_data(G_OBJECT(cb), "dir", const_cast<char *>(dirs[i]));
            g_signal_connect(cb, "toggled", G_CALLBACK(sysdir_toggled), nullptr);
            gtk_widget_set_sensitive(cb, g_file_test(dirs[i], G_FILE_TEST_IS_DIR));
            g_disks->sysdirs.push_back(cb);
            gtk_flow_box_append(GTK_FLOW_BOX(flow), cb);
        }
        GtkWidget *card = settingsui::card("System directories (ticked = a button in the path column)", flow);
        GtkWidget *colours = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_box_append(GTK_BOX(colours), gtk_label_new("Text"));
        gtk_box_append(GTK_BOX(colours), look_colour_button(&g_state.buttons.sysdir_fg, kSysdirFg));
        gtk_box_append(GTK_BOX(colours), gtk_label_new("Background"));
        gtk_box_append(GTK_BOX(colours), look_colour_button(&g_state.buttons.sysdir_bg, kSysdirBg));
        gtk_box_append(GTK_BOX(card), colours);
        gtk_box_append(GTK_BOX(box), card);
    }

    g_disks->status = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(g_disks->status), 0.0f);
    gtk_box_append(GTK_BOX(box), g_disks->status);

    g_signal_connect(box, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer) {
        delete g_disks;
        g_disks = nullptr;
    }), nullptr);
    refresh_disks();
    return box;
}

// What the welcome window opens (Settings → Buttons, Report a problem) and the user's buttons for its band.
welcome::Hooks welcome_hooks() {
    welcome::Hooks h;
    h.buttons = [] { show_settings_page("buttons"); };
    h.report = [] { report::open(GTK_WINDOW(g_state.win), false); };
    // the buttons of the banks (left click: label and colours, already in the palette in use), in their order
    for (const auto &[key, o] : g_state.buttons.slots) {
        const bcfg::Side &sd = o.side[0];
        if (key.first == bcfg::kPathBank || !sd.has_label || sd.label.empty()) continue;
        h.chips.push_back({sd.label, sd.has_bg ? sd.bg : "", sd.has_fg ? sd.fg : ""});
    }
    return h;
}

GtkWidget *build_about_page() {
    GtkWidget *page = page_box();
    gtk_box_set_spacing(GTK_BOX(page), 12);
    GtkWidget *box = settingsui::card("OpusFM");
    gtk_box_append(GTK_BOX(page), box);
    auto line = [&](const std::string &text, const char *css) {
        GtkWidget *l = gtk_label_new(text.c_str());
        gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
        gtk_label_set_wrap(GTK_LABEL(l), TRUE);
        gtk_label_set_selectable(GTK_LABEL(l), TRUE);
        if (css) gtk_widget_add_css_class(l, css);
        gtk_box_append(GTK_BOX(box), l);
    };
    line(std::string("Version ") + OPUSFM_VERSION, nullptr);
    line("Modern GTK dual-panel file manager inspired by Directory Opus.", nullptr);
    line("OpusFM is a symphony led by a conductor who plays no instrument, but perfectly leads a philharmonic of free "
         "programs that play theirs brilliantly.", nullptr);   // his motto (2026-12-18)
    if (GtkWidget *motto = gtk_widget_get_last_child(box)) {     // in italics
        PangoAttrList *at = pango_attr_list_new();
        pango_attr_list_insert(at, pango_attr_style_new(PANGO_STYLE_ITALIC));
        gtk_label_set_attributes(GTK_LABEL(motto), at);
        pango_attr_list_unref(at);
    }
    line("Author: Klika Miroslav", nullptr);
    line("Copyright (C) 2026 Klika Designs", nullptr);
    {
        GtkWidget *rep = gtk_button_new_with_label("Report a problem…");
        gtk_widget_set_halign(rep, GTK_ALIGN_START);
        gtk_widget_set_tooltip_text(rep, "Something does not work or OpusFM crashed: tell the developer (the log and a picture of the window go with it)");
        g_signal_connect(rep, "clicked", G_CALLBACK(+[](GtkButton *, gpointer) {
            report::open(GTK_WINDOW(g_state.win), false);
        }), nullptr);
        gtk_box_append(GTK_BOX(box), rep);
        GtkWidget *wel = gtk_button_new_with_label("Welcome and what's new…");
        gtk_widget_set_halign(wel, GTK_ALIGN_START);
        gtk_widget_set_tooltip_text(wel, "The window of the first start: a thank you, what is new in this version, help");
        g_signal_connect(wel, "clicked", G_CALLBACK(+[](GtkButton *, gpointer) {
            welcome::open(GTK_WINDOW(g_state.win), "news", welcome_hooks());
        }), nullptr);
        gtk_box_append(GTK_BOX(box), wel);
    }
    box = settingsui::card("License");
    gtk_box_append(GTK_BOX(page), box);
    line("License: GNU General Public License, version 2 or (at your option) any later version (GPL-2.0-or-later).", nullptr);
    {
        // one sentence; the address in it is a clickable link (opens in the web browser)
        GtkWidget *l = gtk_label_new(nullptr);
        gtk_label_set_markup(GTK_LABEL(l),
            "This program comes with ABSOLUTELY NO WARRANTY. It is free software, and you may redistribute it "
            "under the terms of the GNU GPL. See "
            "<a href=\"https://www.gnu.org/licenses/old-licenses/gpl-2.0.html\">"
            "https://www.gnu.org/licenses/old-licenses/gpl-2.0.html</a>");
        gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
        gtk_label_set_wrap(GTK_LABEL(l), TRUE);
        gtk_box_append(GTK_BOX(box), l);
    }
    // ---- libraries (the versions that run now; the optional ones: the version OpusFM was built with)
    auto table = [](GtkWidget *card) {
        GtkWidget *g = gtk_grid_new();
        gtk_grid_set_column_spacing(GTK_GRID(g), 16);
        gtk_grid_set_row_spacing(GTK_GRID(g), 4);
        gtk_box_append(GTK_BOX(card), g);
        return g;
    };
    auto put = [](GtkWidget *grid, int r, const std::string &name, const std::string &value, const std::string &what) {
        GtkWidget *n = gtk_label_new(name.c_str());
        gtk_label_set_xalign(GTK_LABEL(n), 0.0f);
        gtk_widget_set_valign(n, GTK_ALIGN_BASELINE_FILL);   // the name and the (monospace) version on one baseline
        gtk_grid_attach(GTK_GRID(grid), n, 0, r, 1, 1);
        GtkWidget *v = gtk_label_new(value.c_str());
        gtk_label_set_xalign(GTK_LABEL(v), 0.0f);
        gtk_widget_set_valign(v, GTK_ALIGN_BASELINE_FILL);
        gtk_label_set_selectable(GTK_LABEL(v), TRUE);
        gtk_widget_add_css_class(v, "monospace");
        gtk_grid_attach(GTK_GRID(grid), v, 1, r, 1, 1);
        (void)what;                                       // what each one is for: in the README, not here
        return v;
    };
    box = settingsui::card("Libraries");
    gtk_box_append(GTK_BOX(page), box);
    {
        GtkWidget *g = table(box);
        int r = 0;
        auto v3 = [](unsigned a, unsigned b, unsigned c) { return std::to_string(a) + "." + std::to_string(b) + "." + std::to_string(c); };
        put(g, r++, "GTK", v3(gtk_get_major_version(), gtk_get_minor_version(), gtk_get_micro_version()), "windows, lists, buttons");
        put(g, r++, "GLib / GIO", v3(glib_major_version, glib_minor_version, glib_micro_version), "files, network (gvfs), D-Bus");
        put(g, r++, "Pango", pango_version_string(), "text");
        put(g, r++, "Cairo", cairo_version_string(), "drawing");
        put(g, r++, "gdk-pixbuf", gdk_pixbuf_version, "pictures, covers");
#ifdef OPUSFM_LIBMPV_VERSION
        put(g, r++, "libmpv", OPUSFM_LIBMPV_VERSION, "built-in player");
#else
        put(g, r++, "libmpv", "not built in", "built-in player (the external mpv is used)");
#endif
#ifdef OPUSFM_SOURCEVIEW_VERSION
        put(g, r++, "GtkSourceView", OPUSFM_SOURCEVIEW_VERSION, "syntax colors in the editor");
#else
        put(g, r++, "GtkSourceView", "not built in", "syntax colors in the editor");
#endif
#ifdef OPUSFM_TAGLIB_VERSION
        put(g, r++, "TagLib", OPUSFM_TAGLIB_VERSION, "tags of music files");
#else
        put(g, r++, "TagLib", "not built in", "tags of music files");
#endif
#ifdef OPUSFM_LIBSECRET_VERSION
        put(g, r++, "libsecret", OPUSFM_LIBSECRET_VERSION, "passwords in the keyring");
#else
        put(g, r++, "libsecret", "not built in", "passwords in the keyring");
#endif
#ifdef OPUSFM_TOXCORE_VERSION
        put(g, r++, "toxcore", OPUSFM_TOXCORE_VERSION, "Tox chat: messages, files, calls");
        put(g, r++, "PipeWire", OPUSFM_PIPEWIRE_VERSION, "Tox chat: sound of the calls");
        put(g, r++, "qrencode", OPUSFM_QRENCODE_VERSION, "Tox chat: the QR code of the own Tox ID");
#else
        put(g, r++, "toxcore, PipeWire, qrencode", "not built in", "Tox chat");
#endif
#ifdef OPUSFM_LIBSOUP_VERSION
        put(g, r++, "libsoup", OPUSFM_LIBSOUP_VERSION, "Torrents tab: the RPC of Transmission (HTTP)");
        put(g, r++, "json-glib", OPUSFM_JSONGLIB_VERSION, "Torrents tab: the answers of Transmission (JSON)");
#else
        put(g, r++, "libsoup, json-glib", "not built in", "Torrents tab (Transmission)");
#endif
#ifdef OPUSFM_VTE_VERSION
        put(g, r++, "VTE", OPUSFM_VTE_VERSION, "terminals in a tab of the lister");
#else
        put(g, r++, "VTE", "not built in", "terminals in a tab of the lister");
#endif
#ifdef OPUSFM_WEBKIT_VERSION
        put(g, r++, "WebKitGTK", OPUSFM_WEBKIT_VERSION, "HTML pages live in the preview and the viewer");
#else
        put(g, r++, "WebKitGTK", "not built in", "HTML pages live in the preview and the viewer");
#endif
    }

    // ---- programs: found in PATH and their versions (asked in the background, the page opens at once)
    box = settingsui::card("External programs");
    gtk_box_append(GTK_BOX(page), box);
    {
        GtkWidget *g = table(box);
        struct Prog { const char *name; std::vector<const char *> args; const char *what; };
        const std::vector<Prog> progs = {
            {"mpv", {"mpv", "--version"}, "player (outside OpusFM)"},
            {"yt-dlp", {"yt-dlp", "--version"}, "YouTube"},
            {"whisper-cli", {"whisper-cli", "--version"}, "dictation, Audio to Text / SRT (Settings → Services → Speech)"},
            {"avfsd", {"avfsd", "-V"}, "archives as folders (AVFS)"},
            {"kitty", {"kitty", "--version"}, "terminal"},
            {"ssh", {"ssh", "-V"}, "SSH, SFTP"},
            {"sudo", {"sudo", "--version"}, "OpusFM as root, CIFS"},
            {"mount.cifs", {"mount.cifs", "-V"}, "SMB with CIFS (kernel)"},
            {"udisksctl", {"udisksctl", "help"}, "disks and USB sticks"},
            {"transmission-daemon", {"transmission-daemon", "--version"}, "Torrents tab (or a Transmission app with remote access)"},
            {"xdg-open", {"xdg-open", "--version"}, "the system's default programs"},
            {"qfile", {"qfile", "--version"}, "Version: the Gentoo package of a file"},
            {"7z", {"7z"}, "buttons: 7Z, ZIP, unpacking"},
            {"zip", {"zip", "-v"}, "buttons: ZIP"},
            {"rar", {"rar"}, "buttons: RAR"},
            {"tar", {"tar", "--version"}, "buttons: TAR"},
            {"xz", {"xz", "--version"}, "buttons: TAR.XZ"},
            {"zstd", {"zstd", "--version"}, "buttons: TAR.ZST"},
            {"lha", {"lha"}, "buttons: LHA"},
        };
        int r = 0;
        for (const Prog &pr : progs) {
            gchar *where = g_find_program_in_path(pr.name);
            GtkWidget *v = put(g, r++, pr.name, where ? "…" : "not installed", pr.what);
            if (!where) { gtk_widget_add_css_class(v, "dim-label"); continue; }
            g_free(where);
            // run it with stdin closed, read stdout and stderr, take the first version number (1.2, 9.6p1, 2024.08.06 …)
            std::vector<const char *> av = pr.args;
            av.push_back(nullptr);
            GSubprocess *sp = g_subprocess_newv(av.data(), static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDIN_PIPE |
                                                G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_MERGE), nullptr);
            if (!sp) { gtk_label_set_text(GTK_LABEL(v), "?"); continue; }
            GWeakRef *weak = g_new0(GWeakRef, 1);                       // the page may be closed before the answer
            g_weak_ref_init(weak, v);
            GSubprocess *kill = G_SUBPROCESS(g_object_ref(sp));        // a program that does not end in 3 s is stopped
            g_timeout_add_seconds_full(G_PRIORITY_DEFAULT, 3, [](gpointer p) -> gboolean {
                g_subprocess_force_exit(G_SUBPROCESS(p));
                return G_SOURCE_REMOVE;
            }, kill, g_object_unref);
            g_subprocess_communicate_utf8_async(sp, "", nullptr, [](GObject *src, GAsyncResult *res, gpointer p) {
                auto *wr = static_cast<GWeakRef *>(p);
                char *out = nullptr;
                g_subprocess_communicate_utf8_finish(G_SUBPROCESS(src), res, &out, nullptr, nullptr);
                std::string ver = "installed";
                if (out) {
                    GRegex *re = g_regex_new("[0-9]+(\\.[0-9]+)+[0-9a-z.+-]*", G_REGEX_DEFAULT, G_REGEX_MATCH_DEFAULT, nullptr);
                    GMatchInfo *mi = nullptr;
                    if (re && g_regex_match(re, out, G_REGEX_MATCH_DEFAULT, &mi)) {
                        gchar *m = g_match_info_fetch(mi, 0);
                        if (m) ver = m;
                        g_free(m);
                    }
                    if (mi) g_match_info_free(mi);
                    if (re) g_regex_unref(re);
                    g_free(out);
                }
                if (GtkWidget *lbl = static_cast<GtkWidget *>(g_weak_ref_get(wr))) {
                    gtk_label_set_text(GTK_LABEL(lbl), ver.c_str());
                    g_object_unref(lbl);
                }
                g_weak_ref_clear(wr);
                g_free(wr);
                g_object_unref(src);
            }, weak);
        }
    }

    GtkWidget *sw = gtk_scrolled_window_new();                       // the page is taller than the window now
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), page);
    return sw;
}

// The pages of the Settings in a stack. tab: for a tab of the lister: Buttons is only a button that
// opens them in a window of their own (they need the width of the button bar).
GtkWidget *settings_launcher(const char *title, const char *text, const char *page) {
    GtkWidget *box = page_box();
    GtkWidget *card = settingsui::card(title);
    GtkWidget *l = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(l), TRUE);
    gtk_widget_add_css_class(l, "gen-note");
    gtk_box_append(GTK_BOX(card), l);
    GtkWidget *b = gtk_button_new_with_label((std::string("Open ") + title).c_str());
    gtk_widget_add_css_class(b, "suggested-action");
    gtk_widget_set_halign(b, GTK_ALIGN_START);
    gtk_widget_set_margin_top(b, 6);
    g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton *, gpointer pg) {
        show_settings_page(static_cast<const char *>(pg));
    }), const_cast<char *>(page));
    gtk_box_append(GTK_BOX(card), b);
    gtk_box_append(GTK_BOX(box), card);
    return box;
}

// Settings in a tab: its Buttons page shows the editor, or a launcher while the editor is in a window of its own
// (one editor at a time: the editor keeps one state).
void tab_buttons_fill(bool editor) {
    if (!g_tab_buttons) return;
    while (GtkWidget *c = gtk_widget_get_first_child(g_tab_buttons)) gtk_box_remove(GTK_BOX(g_tab_buttons), c);
    GtkWidget *pg = editor
        ? build_buttons_page([] { g_idle_add_once([](gpointer) { show_settings_page("buttons"); }, nullptr); })
        : settings_launcher("Buttons", "The button editor is open in a window of its own; closing that window "
                                       "brings it back here.", "buttons");
    gtk_widget_set_vexpand(pg, TRUE);
    gtk_box_append(GTK_BOX(g_tab_buttons), pg);
}

GtkWidget *build_settings_stack(bool tab) {
    GtkWidget *stack = gtk_stack_new();
    gtk_stack_set_transition_type(GTK_STACK(stack), GTK_STACK_TRANSITION_TYPE_NONE);
    gtk_widget_set_hexpand(stack, TRUE);
    gtk_widget_set_vexpand(stack, TRUE);
    g_settings_narrow = tab;
    GtkWidget *listers_page = nullptr, *look_page = nullptr, *window_page = nullptr, *player_page = nullptr;
    GtkWidget *general_page = build_general_pages(&listers_page, &look_page, &window_page, &player_page);
    gtk_stack_add_titled(GTK_STACK(stack), general_page, "general", "General");
    gtk_stack_add_titled(GTK_STACK(stack), listers_page, "listers", "Listers");
    gtk_stack_add_titled(GTK_STACK(stack), look_page, "look", "Look");
    gtk_stack_add_titled(GTK_STACK(stack), window_page, "window", "Tabs & Window");
    gtk_stack_add_titled(GTK_STACK(stack), player_page, "player", "Player & YouTube");
    if (tab) {
        // the editor right in the tab (it scrolls sideways in a narrow lister; "Open in a window" beside Close)
        GtkWidget *holder = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_widget_set_hexpand(holder, TRUE);
        gtk_widget_set_vexpand(holder, TRUE);
        g_tab_buttons = holder;
        g_object_add_weak_pointer(G_OBJECT(holder), reinterpret_cast<gpointer *>(&g_tab_buttons));
        tab_buttons_fill(!(g_page_win && g_strcmp0(static_cast<const char *>(g_object_get_data(G_OBJECT(g_page_win),
                                                                                                "page")), "buttons") == 0));
        gtk_stack_add_titled(GTK_STACK(stack), holder, "buttons", "Buttons");
        gtk_stack_add_titled(GTK_STACK(stack), build_filetypes_page(), "types", "File types");   // fits a lister
    } else {
        gtk_stack_add_titled(GTK_STACK(stack), build_buttons_page(), "buttons", "Buttons");
        gtk_stack_add_titled(GTK_STACK(stack), build_filetypes_page(), "types", "File types");
    }
    gtk_stack_add_titled(GTK_STACK(stack), build_disks_page(), "disks", "Disks and media");
    gtk_stack_add_titled(GTK_STACK(stack), build_services_page(), "services", "Services");
    gtk_stack_add_titled(GTK_STACK(stack), build_about_page(), "about", "About");
    g_settings_narrow = false;
    return stack;
}

// A window size remembered as "WxH" (the Settings window, the Buttons window): used when it is sensible, never
// bigger than 95 % of the monitor of OpusFM. False: nothing usable, the size stays as computed.
bool saved_size(const std::string &s, int *w, int *h) {
    int a = 0, b = 0;
    if (std::sscanf(s.c_str(), "%dx%d", &a, &b) != 2 || a < 400 || b < 300) return false;
    if (GdkSurface *surf = gtk_native_get_surface(GTK_NATIVE(g_state.win)))
        if (GdkMonitor *mon = gdk_display_get_monitor_at_surface(gdk_display_get_default(), surf)) {
            GdkRectangle geo;
            gdk_monitor_get_geometry(mon, &geo);
            if (geo.width > 0) a = std::min(a, geo.width * 95 / 100);
            if (geo.height > 0) b = std::min(b, geo.height * 95 / 100);
        }
    *w = a;
    *h = b;
    return true;
}

// When the window closes its size is kept in `slot` (buttons.conf [ui]); null = nothing kept. Not when maximized.
void remember_size(GtkWidget *win, std::string *slot) {
    if (!slot) return;
    g_signal_connect(win, "close-request", G_CALLBACK(+[](GtkWindow *w, gpointer sp) -> gboolean {
        int a = 0;
        int b = 0;
        gtk_window_get_default_size(w, &a, &b);
        if (a > 0 && b > 0 && !gtk_window_is_maximized(w)) {
            auto *s = static_cast<std::string *>(sp);
            std::string v = std::to_string(a) + "x" + std::to_string(b);
            if (*s != v) {
                *s = v;
                std::string err;
                bcfg::save(g_state.buttons, &err);
            }
        }
        return FALSE;
    }), slot);
}

// The size of a Settings window: almost as wide as the OpusFM window (80 px less, the button bar fits) and as tall
// as it fits, never more than 95 % of the monitor.
void settings_window_size(int *sw_out, int *sh_out) {
    int mw = gtk_widget_get_width(GTK_WIDGET(g_state.win)), mh = gtk_widget_get_height(GTK_WIDGET(g_state.win));
    int sw = mw > 400 ? mw - 80 : 1993, sh = mh > 300 ? mh - 20 : 1151;
    if (GdkSurface *surf = gtk_native_get_surface(GTK_NATIVE(g_state.win))) {
        if (GdkMonitor *mon = gdk_display_get_monitor_at_surface(gdk_display_get_default(), surf)) {
            GdkRectangle geo;
            gdk_monitor_get_geometry(mon, &geo);
            if (geo.height > 0 && sh < geo.height * 80 / 100) sh = geo.height * 90 / 100;   // a small window: tall anyway
            if (geo.width > 0 && sw > geo.width * 95 / 100) sw = geo.width * 95 / 100;
            if (geo.height > 0 && sh > geo.height * 95 / 100) sh = geo.height * 95 / 100;
        }
    }
    *sw_out = sw;
    *sh_out = sh;
}

// Settings in a tab: the Buttons or the File types page in a window of its own, as wide as the button bar.
void show_settings_page(const char *page, int width, int height) {
    if (g_page_win) {
        if (g_strcmp0(static_cast<const char *>(g_object_get_data(G_OBJECT(g_page_win), "page")), page) == 0) {
            gtk_window_present(GTK_WINDOW(g_page_win));
            return;
        }
        gtk_window_destroy(GTK_WINDOW(g_page_win));      // the other page: one of them at a time
    }
    bool buttons = std::strcmp(page, "buttons") == 0;
    if (buttons) tab_buttons_fill(false);                // the editor of the Settings tab gives way to this one
    GtkWidget *w = gtk_window_new();
    g_page_win = w;
    g_object_add_weak_pointer(G_OBJECT(w), reinterpret_cast<gpointer *>(&g_page_win));
    g_object_set_data(G_OBJECT(w), "page", const_cast<char *>(buttons ? "buttons" : "types"));
    dlgframe::header(GTK_WINDOW(w), buttons ? "Buttons" : "File types");
    gtk_widget_add_css_class(w, "settings-win");
    gtk_window_set_transient_for(GTK_WINDOW(w), GTK_WINDOW(g_state.win));
    gtk_window_set_destroy_with_parent(GTK_WINDOW(w), TRUE);
    int sw = 0, sh = 0;
    settings_window_size(&sw, &sh);
    if (width <= 0 || height <= 0) {                     // no size given by the button: as the user left it
        saved_size(g_state.buttons.page_size, &sw, &sh);
        remember_size(w, &g_state.buttons.page_size);
    }
    if (width > 0 && height > 0) {                       // the size given to the button (e.g. 1400x1000) …
        sw = width;
        sh = height;
        if (GdkSurface *surf = gtk_native_get_surface(GTK_NATIVE(g_state.win)))   // … never bigger than the screen
            if (GdkMonitor *mon = gdk_display_get_monitor_at_surface(gdk_display_get_default(), surf)) {
                GdkRectangle geo;
                gdk_monitor_get_geometry(mon, &geo);
                if (geo.width > 0) sw = std::min(sw, geo.width * 95 / 100);
                if (geo.height > 0) sh = std::min(sh, geo.height * 95 / 100);
            }
    }
    gtk_window_set_default_size(GTK_WINDOW(w), sw, sh);
    GtkWidget *content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    for (auto set : {gtk_widget_set_margin_top, gtk_widget_set_margin_bottom,
                     gtk_widget_set_margin_start, gtk_widget_set_margin_end})
        set(content, 10);
    GtkWidget *pg = buttons ? build_buttons_page() : build_filetypes_page();
    gtk_widget_set_vexpand(pg, TRUE);
    gtk_box_append(GTK_BOX(content), pg);
    gtk_window_set_child(GTK_WINDOW(w), content);
    g_signal_connect(w, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer b) {
        g_idle_add_once([](gpointer) { if (g_state.lister[0]) refocus(); }, nullptr);
        if (b) g_idle_add_once([](gpointer) { tab_buttons_fill(true); }, nullptr);   // the editor back in the tab
    }), GINT_TO_POINTER(buttons));
    gtk_window_present(GTK_WINDOW(w));
}

void close_settings_page() {
    if (g_page_win) gtk_window_close(GTK_WINDOW(g_page_win));
    else if (g_state.settings) gtk_window_close(GTK_WINDOW(g_state.settings));
    else if (g_settings_tab)                             // the Settings tab is closed (the last tab of a lister shows a folder again)
        if (auto *p = static_cast<FilePanel *>(g_object_get_data(G_OBJECT(g_settings_tab), "panel")))
            for (int i = 0; i < 2; ++i)
                if (g_state.lister[i] && g_state.lister[i]->alive() && g_state.lister[i]->close_tab_of(p)) break;
}

// Settings in a tab of the lister (the module "@settings"): the list of the pages on the left, the page beside it.
GtkWidget *settings_tab(FilePanel *p) {
    if (g_state.settings) gtk_window_destroy(GTK_WINDOW(g_state.settings));   // never both (they share their state)
    static bool css = false;
    if (!css) {
        css = true;
        GtkCssProvider *cp = gtk_css_provider_new();
        gtk_css_provider_load_from_string(cp,
            ".settings-head { padding: 0 10px; }"
            ".settings-head .title { font-weight: 700; }"
            ".settings-strip { padding: 0; font-weight: 600; }"
            ".settings-side { border-right: 1px solid alpha(currentColor, 0.15); }");
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(cp);
    }
    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_add_css_class(root, "settings-root");   // the fonts of OpusFM (apply_ui_css), as the window
    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_add_css_class(head, "settings-head");
    GtkWidget *title = gtk_label_new("Settings");
    gtk_widget_add_css_class(title, "title");
    gtk_label_set_xalign(GTK_LABEL(title), 0.0f);
    gtk_widget_set_hexpand(title, TRUE);
    gtk_box_append(GTK_BOX(head), title);
    // no "back to a folder" button: Settings is only opened and closed (the tab's ✕)
    // as high as the path line of the lister (like the other module tabs): the title as high as the tallest thing of the
    // path line (the head has the same gaps round it), it is the only thing in the head now
    g_signal_connect(head, "map", G_CALLBACK(+[](GtkWidget *w, gpointer pp) {
        gtk_widget_set_size_request(gtk_widget_get_first_child(w), -1, static_cast<FilePanel *>(pp)->path_row_height());
    }), p);
    gtk_box_append(GTK_BOX(root), head);

    GtkWidget *stack = build_settings_stack(true);
    // the strip under the head like the other modules (colour and height of the column titles): the page shown
    GtkWidget *strip = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(strip, "settings-strip");
    gtk_widget_add_css_class(strip, "apps-cats");        // the font of the lists
    GtkWidget *page = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(page), 0.0f);
    gtk_box_append(GTK_BOX(strip), page);
    p->size_like_column_titles(strip);
    auto show_page = +[](GObject *st, GParamSpec *, gpointer lbl) {
        GtkWidget *c = gtk_stack_get_visible_child(GTK_STACK(st));
        const char *t = c ? gtk_stack_page_get_title(gtk_stack_get_page(GTK_STACK(st), c)) : nullptr;
        gtk_label_set_text(GTK_LABEL(lbl), t ? t : "");
    };
    g_signal_connect(stack, "notify::visible-child", G_CALLBACK(show_page), page);
    show_page(G_OBJECT(stack), nullptr, page);
    GtkWidget *body = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_vexpand(body, TRUE);
    GtkWidget *side = gtk_stack_sidebar_new();
    gtk_stack_sidebar_set_stack(GTK_STACK_SIDEBAR(side), GTK_STACK(stack));
    gtk_widget_add_css_class(side, "settings-side");
    gtk_widget_set_size_request(side, 170, -1);
    gtk_box_append(GTK_BOX(body), side);
    gtk_box_append(GTK_BOX(body), stack);
    GtkWidget *below = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);   // the strip and the pages: one block, like the
    gtk_widget_set_vexpand(below, TRUE);                           // lister's column titles and its list
    gtk_box_append(GTK_BOX(below), strip);
    gtk_box_append(GTK_BOX(below), body);
    // the name of the page starts where the names in the list below start (measured: the theme gives their gaps)
    g_object_set_data(G_OBJECT(strip), "side", side);
    g_signal_connect(strip, "map", G_CALLBACK(+[](GtkWidget *s, gpointer) {
        g_idle_add_once([](gpointer sp) {                // after the layout (the list has its places then)
            auto *s = static_cast<GtkWidget *>(sp);
            GtkWidget *w = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(s), "side"));
            while (w && !GTK_IS_LABEL(w)) w = gtk_widget_get_first_child(w);   // the first name of the list
            graphene_point_t from, at;
            graphene_point_init(&from, 0, 0);
            if (w && gtk_widget_get_root(s) && gtk_widget_compute_point(w, s, &from, &at))
                gtk_widget_set_margin_start(gtk_widget_get_first_child(s), std::max(0, (int)at.x));
            g_object_unref(s);
        }, g_object_ref(s));
    }), nullptr);
    gtk_box_append(GTK_BOX(root), below);

    g_settings_tab = root;
    g_object_set_data(G_OBJECT(root), "stack", stack);
    g_object_set_data(G_OBJECT(root), "panel", p);
    g_object_set_data(G_OBJECT(root), "focus", side);
    // closed (a folder again, the tab closed, OpusFM ends): saved like the window (the remember switch, the bottom bar)
    g_signal_connect(root, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer) {
        g_settings_tab = nullptr;
        if (g_page_win) gtk_window_destroy(GTK_WINDOW(g_page_win));
        // not while OpusFM ends (it saves itself; the listers are going): only when the tab alone was closed
        g_idle_add_once([](gpointer) {
            if (g_state.lister[0] && g_state.lister[1] && g_state.lister[0]->alive() && g_state.lister[1]->alive())
                save_state();
        }, nullptr);
    }), nullptr);
    // Settings need a wide lister: GTK moves the divider of the listers while they are shown. Once they go out of
    // sight (the tab closed, another tab chosen), the listers get back the width they had (the ratio of the user).
    // shown: its lister gets 70 % of the width (the pages fit, the Buttons editor too); the user's ratio comes back
    // when it goes out of sight (below)
    g_signal_connect(root, "map", G_CALLBACK(+[](GtkWidget *r, gpointer) {
        g_idle_add_once([](gpointer rp) {
            if (!g_state.paned || g_settings_tab != rp) return;
            int w = gtk_widget_get_width(g_state.paned);
            if (w <= 0) return;
            GtkWidget *start = gtk_paned_get_start_child(GTK_PANED(g_state.paned));
            bool left = start && gtk_widget_is_ancestor(static_cast<GtkWidget *>(rp), start);
            g_pratio.setting = true;
            gtk_paned_set_position(GTK_PANED(g_state.paned), left ? w * 70 / 100 : w * 30 / 100);
            g_pratio.setting = false;
        }, r);
    }), nullptr);
    g_signal_connect(root, "unmap", G_CALLBACK(+[](GtkWidget *, gpointer) {
        g_idle_add_once([](gpointer) {
            if (!g_state.paned) return;
            int w = gtk_widget_get_width(g_state.paned);
            if (w <= 0) return;
            g_pratio.setting = true;
            gtk_paned_set_position(GTK_PANED(g_state.paned), static_cast<int>(g_pratio.ratio * w));
            g_pratio.setting = false;
        }, nullptr);
    }), nullptr);
    p->set_chat_title("Settings");
    return root;
}

void show_settings() {
    // Settings in a tab (or that tab is open already): the tab, one at a time
    if (g_settings_tab || g_state.buttons.settings_tab == "1") {
        open_module(kSettingsPk, [](const std::string &pk) { return pk == kSettingsPk; });
        return;
    }
    if (g_state.settings) { gtk_window_present(GTK_WINDOW(g_state.settings)); return; }

    GtkWidget *w = gtk_window_new();
    g_state.settings = w;
    dlgframe::header(GTK_WINDOW(w), "OpusFM settings");
    gtk_widget_add_css_class(w, "settings-win");
    gtk_window_set_transient_for(GTK_WINDOW(w), GTK_WINDOW(g_state.win));
    gtk_window_set_destroy_with_parent(GTK_WINDOW(w), TRUE);
    // Almost as wide as the OpusFM window is now (80 px less) and as tall as it fits (settings_window_size)
    int sw = 0, sh = 0;
    settings_window_size(&sw, &sh);
    saved_size(g_state.buttons.settings_size, &sw, &sh);   // the size the user left it in
    remember_size(w, &g_state.buttons.settings_size);
    gtk_window_set_default_size(GTK_WINDOW(w), sw, sh);

    GtkWidget *stack = build_settings_stack(false);
    g_object_set_data(G_OBJECT(w), "stack", stack);             // tray menu → About opens this page

    // The pages as tabs along the top (General, Buttons, File types, Disks and media, About).
    static bool tabs_css = false;
    if (!tabs_css) {
        tabs_css = true;
        GtkCssProvider *cp = gtk_css_provider_new();
        gtk_css_provider_load_from_string(cp,
            ".settings-tabs { padding: 8px 10px 0 10px; border-bottom: 1px solid alpha(currentColor, 0.18); }"
            ".settings-tabs button { min-width: 0; margin: 0 4px 0 0; padding: 6px 14px; border-radius: 6px 6px 0 0; border: 1px solid alpha(currentColor, 0.18);"
            "  border-bottom-width: 0; background: none; box-shadow: none; min-height: 0; }"
            ".settings-tabs button:hover { background: alpha(#3584e4, 0.12); }"
            ".settings-tabs button:checked { background: alpha(#3584e4, 0.28); }");
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(cp);
    }
    GtkWidget *tabs = gtk_stack_switcher_new();
    gtk_stack_switcher_set_stack(GTK_STACK_SWITCHER(tabs), GTK_STACK(stack));
    gtk_widget_remove_css_class(tabs, "linked");                // separate tabs, not one joined button
    gtk_widget_set_halign(tabs, GTK_ALIGN_START);
    GtkWidget *tabrow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);   // the line under the tabs goes across the window
    gtk_widget_add_css_class(tabrow, "settings-tabs");
    gtk_box_append(GTK_BOX(tabrow), tabs);
    // the "Button set" of the Buttons page sits next to About (its card starts higher, more of the page is seen)
    if (GtkWidget *pr = buttoned::take_preset_row()) {
        gtk_widget_set_margin_start(pr, 16);
        gtk_widget_set_valign(pr, GTK_ALIGN_CENTER);
        gtk_box_append(GTK_BOX(tabrow), pr);
        g_object_unref(pr);
        auto sync_pr = +[](GObject *st, GParamSpec *, gpointer row) {
            const char *n = gtk_stack_get_visible_child_name(GTK_STACK(st));
            gtk_widget_set_visible(GTK_WIDGET(row), n && !strcmp(n, "buttons"));
        };
        g_signal_connect(stack, "notify::visible-child-name", G_CALLBACK(sync_pr), pr);
        sync_pr(G_OBJECT(stack), nullptr, pr);
    }

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(box), tabrow);
    GtkWidget *content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    for (auto set : {gtk_widget_set_margin_top, gtk_widget_set_margin_bottom,
                     gtk_widget_set_margin_start, gtk_widget_set_margin_end})
        set(content, 10);
    gtk_widget_set_margin_top(content, 2);    // the pages start right under the tabs
    gtk_box_append(GTK_BOX(content), stack);
    GtkWidget *close = gtk_button_new_with_label("Close");
    gtk_widget_set_halign(close, GTK_ALIGN_END);
    gtk_widget_set_margin_top(close, 8);
    gtk_widget_set_size_request(close, 88, -1);
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_window_close), w);
    gtk_box_append(GTK_BOX(content), close);
    // Buttons / File types pages carry their own "Apply … Close" row.
    auto sync_close = +[](GObject *st, GParamSpec *, gpointer cb) {
        const char *n = gtk_stack_get_visible_child_name(GTK_STACK(st));
        bool own = n && (!strcmp(n, "buttons") || !strcmp(n, "types"));
        gtk_widget_set_visible(GTK_WIDGET(cb), !own);
    };
    g_signal_connect(stack, "notify::visible-child-name", G_CALLBACK(sync_close), close);
    sync_close(G_OBJECT(stack), nullptr, close);
    gtk_widget_set_hexpand(content, TRUE);
    gtk_box_append(GTK_BOX(box), content);
    gtk_window_set_child(GTK_WINDOW(w), box);

    GtkEventController *sc = gtk_shortcut_controller_new();
    gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(sc),
        gtk_shortcut_new(gtk_shortcut_trigger_parse_string("Escape"),
                         gtk_callback_action_new([](GtkWidget *win, GVariant *, gpointer) -> gboolean {
                             gtk_window_close(GTK_WINDOW(win)); return TRUE; }, nullptr, nullptr)));
    gtk_widget_add_controller(w, sc);

    // The window is the only way to change the "remember" switch and the bottom bar: save with the rest.
    g_signal_connect(w, "close-request", G_CALLBACK(+[](GtkWindow *, gpointer) -> gboolean {
        save_state();
        return FALSE;
    }), nullptr);
    g_signal_connect(w, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer) {
        g_state.settings = nullptr;
        g_idle_add_once([](gpointer) { if (g_state.lister[0]) refocus(); }, nullptr);
    }), nullptr);
    gtk_window_present(GTK_WINDOW(w));
}

// Tab switches between the two listers. Captured at window
// level so the column view does not swallow it for focus traversal.
bool player_key_press(guint keyval, GdkModifierType state, GtkWidget *focus) {
    if (!mpvview::now_playing().active) return false;   // no music: the keys are the lister's / the fields'
    const char *act = player_key_action(keyval, state);
    if (!act) return false;
    // in a text field (the path, a search …) the keys are the text's (Ctrl+arrows jump by words …); only Esc
    // (stop) reaches the player there
    if (keyval != GDK_KEY_Escape && focus && (GTK_IS_EDITABLE(focus) || GTK_IS_TEXT_VIEW(focus))) return false;
    for (int i = 0; i < 6; ++i)
        if (std::strcmp(kPlayerKeys[i].control, act) == 0) show_key_sign(player_key_label(i), kPlayerKeys[i].title);
    mpvview::control(act);
    return true;
}

void open_shortcuts();

gboolean on_key(GtkEventControllerKey *c, guint keyval, guint, GdkModifierType state, gpointer) {
    if (cmdpalette::is_open()) return FALSE;         // the command palette has its own keys (Tab, Esc, the arrows)
    if (g_state.win && termpane::is_terminal(gtk_root_get_focus(GTK_ROOT(g_state.win)))) return FALSE;   // a terminal takes all keys
    // Ctrl+? (the keyboard shortcuts) wherever the focus is: "?" is Shift+/ on an English keyboard (some setups
    // report the slash with Shift), Shift+, on a Czech one; Ctrl+F1 too. Esc in the dialog closes it.
    if ((state & GDK_CONTROL_MASK) && !(state & GDK_ALT_MASK) &&
        (keyval == GDK_KEY_question || keyval == GDK_KEY_F1 || (keyval == GDK_KEY_slash && (state & GDK_SHIFT_MASK)))) {
        open_shortcuts();
        return TRUE;
    }
    {
        GtkWidget *w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(c));
        GtkWidget *focus = w ? gtk_root_get_focus(GTK_ROOT(w)) : nullptr;
        if (player_key_press(keyval, state, focus)) return TRUE;
    }
    if (keyval != GDK_KEY_Tab && keyval != GDK_KEY_ISO_Left_Tab) return FALSE;
    if (state & (GDK_CONTROL_MASK | GDK_ALT_MASK)) return FALSE;
    GtkWidget *focus = g_state.win ? gtk_root_get_focus(GTK_ROOT(g_state.win)) : nullptr;
    for (int i = 0; i < 2; ++i) {
        // the list of files, or a module tab (Torrents, GitHub, Tox, Claude …) in place of it
        GtkWidget *module = g_state.lister[i]->current().chat_widget();
        if (g_state.lister[i]->list_has_focus() ||
            (module && focus && (focus == module || gtk_widget_is_ancestor(focus, module)))) {
            mark_active(g_state.lister[1 - i].get());
            g_state.lister[1 - i]->grab_list_focus();
            return TRUE;
        }
    }
    return FALSE;
}

GtkCssProvider *g_ui_css = nullptr;
GtkCssProvider *g_tab_css = nullptr;      // the tabs (see apply_ui_css)
GtkCssProvider *g_head_css = nullptr;     // the heads of the module tabs (see apply_ui_css)

// Colours of the selected rows, the cursor row and the frame of the active panel (Settings → General).
void apply_ui_css() {
    if (!g_ui_css) return;
    const bcfg::Config &c = g_state.buttons;
    std::string heads;                       // the heads of the module tabs as low as the path line (compact rows)
    std::string sel = c.ui_selected.empty() ? "rgba(53,132,228,0.35)" : c.ui_selected;
    std::string act = c.ui_active.empty() ? "#3584e4" : c.ui_active;
    if (geteuid() == 0) {                            // as root: its own colours (red), so it is clear at a glance
        sel = c.ui_root_selected.empty() ? "rgba(165,29,45,0.35)" : c.ui_root_selected;
        act = c.ui_root_active.empty() ? "rgb(165,29,45)" : c.ui_root_active;
    }
    std::string seltext = c.ui_selected_text.empty() ? "#f6d32d" : c.ui_selected_text;
    std::string css =
        // Settings → Tabs → 3D buttons: the small buttons of the tabs and by the path raised (default flat)
        std::string(c.buttons_3d == "1"
            ? "button.tab-close, button.path-nav { background-color: alpha(currentColor, 0.09); "
              "border: 1px solid alpha(currentColor, 0.22); box-shadow: 0 1px 1px rgba(0,0,0,0.3); border-radius: 4px; }\n"
              "button.tab-close:hover, button.path-nav:hover { background-color: alpha(currentColor, 0.16); }\n"
            : "") +
        ".pane row:selected label { color: " + seltext + "; }\n"   /* selected rows: one text colour over the file types */
        ".pane.active { border-color: " + act + "; }\n"
        // the tabs, the column titles and the ".." row in the same colour (they were a fixed blue)
        "notebook > header > tabs > tab:hover { background: alpha(" + act + ", 0.12); }\n"
        "notebook > header > tabs > tab:checked { background: alpha(" + act + ", 0.28); }\n"
        // the line under the titles: one line under the whole header, not a piece under each title (the dividers
        // of the columns cut a pixel out of every piece's top row)
        ".pane columnview > header > button { background: alpha(" + act + ", 0.22); border-bottom: none; }\n"
        ".pane columnview > header { border-bottom: 2px solid alpha(" + act + ", 0.7); }\n"
        ".pane columnview > header > button:hover { background: alpha(" + act + ", 0.4); }\n"
        // the strips of the modules under their heads (FilePanel::size_like_column_titles): the same colours
        ".column-strip { background: alpha(" + act + ", 0.22); border-bottom: 2px solid alpha(" + act + ", 0.7); }\n"
        ".column-strip button:hover { background: alpha(" + act + ", 0.4); }\n"
        ".column-strip button.strip-on { background: alpha(" + act + ", 0.55); }\n"
        // Notes: the buttons under the mouse and the switched on ones (Pin, Secret)
        ".notes-tools button:hover { background: alpha(" + act + ", 0.4); }\n"
        ".notes-tools button:checked { background: alpha(" + act + ", 0.55); }\n"
        ".notes-tools button:checked:hover, .notes-tools button:active { background: alpha(" + act + ", 0.75); }\n"
        // your own messages in a Tox conversation (the others' are grey)
        ".tox-out { background: alpha(" + act + ", 0.30); }\n"
        ".up-cell, .up-strip { background: alpha(" + act + ", 0.14); }\n"
        ".up-cell:hover, .up-strip:hover { background: alpha(" + act + ", 0.5); }\n"
        ".pane columnview row cell.dotdot-cell { background: alpha(" + act + ", 0.10); }\n"
        ".pane row:selected { background-color: " + sel + "; }\n"
        /* no "cursor row" colour: only the selected rows are coloured */
        ".pane row:focus { background-color: transparent; }\n"
        ".pane row:selected, .pane row:selected:focus { background-color: " + sel + "; }\n"
        ".pane gridview > child:selected { background-color: " + sel + "; }\n"   /* the grid of thumbnails too */
        ".pane gridview > child:selected label { color: " + seltext + "; }\n";
    // Fonts (Settings → General → Fonts; stored in buttons.conf [ui]); empty = the theme's font.
    // Settings (its window or its tab) in the font of the lists, not the system's: on a small screen it fits as well
    if (std::string f = font_css(c.font_list); !f.empty())
        css += "window.settings-win, window.settings-win *, .settings-root, .settings-root * { " + f + " }\n";
    if (std::string f = font_css(c.font_list); !f.empty())
        css += ".pane columnview, .pane columnview label, .pane columnview header label, .pane .apps-cats label, .pane entry { " + f + " }\n"
               // the GitHub tab: the font of the lists too (the names stay bold)
               ".gh-head label, .gh-head entry, .gh-lrow label, .gh-state, .gh-state label { " + f + " }\n"
               // the Torrents, Apps and Tox tabs too (the titles stay bold, the round initials keep their size)
               ".torrent-head label, .torrent-row label, .torrent-state, .apps-head label, .apps-tile label, "
               ".tox-head label, .tox-row label:not(.tox-initial), .tox-lrow label:not(.tox-initial), .tox-bubble label, .tox-input, "
               ".tox-input text, .claude-input textview, .claude-input textview text, .claude-placeholder, "
               ".ollama-input textview, .ollama-input textview text, .ollama-placeholder { " + f + " }\n"
               // the Claude tab all through (its answers, the head, the tools, the status), not the code and the commands
               ".claude-root label:not(.md-code):not(.claude-tool-out):not(.claude-ask-body), "
               ".claude-root textview.md-inline, .claude-root textview.md-inline text { " + f + " }\n"
               // the Ollama tab the same way (not the code)
               ".ollama-root label:not(.md-code), .ollama-root textview.md-inline, .ollama-root textview.md-inline text { " + f + " }\n"
               ".torrent-head label.title, .apps-head label.title, .tox-head label.title, .gh-head label.title { font-weight: 700; }\n";
    // the spacing of the rows in the listers (Settings → General → Lists); "" = the theme's (normal)
    {
        int pad = c.row_spacing == "compact" ? 3 : c.row_spacing == "tight" ? 1 : -1;   // "roomy" (dropped): normal
        FilePanel::row_px_ = c.row_spacing == "compact" ? 23 : c.row_spacing == "tight" ? 19 : 33;
        if (pad >= 0) {
            css += ".pane columnview > listview > row > cell { padding-top: " + std::to_string(pad) +
                   "px; padding-bottom: " + std::to_string(pad) + "px; }\n";
            // the titles of the columns (the sort bar, also of the module tabs) as low as the rows: one setting
            css += ".pane columnview > header > button { min-height: 0; padding-top: " + std::to_string(pad + 1) +
                   "px; padding-bottom: " + std::to_string(pad + 1) + "px; }\n";
            // the path line too (the arrows, the history, the address): lower with the rows; the heads of the module
            // tabs measure it (path_row_height), so they follow
            std::string ph = std::to_string(pad == 1 ? 22 : 26);
            // the heads of the module tabs stand in its place: their buttons, fields and drop-downs as low as its own
            for (const char *row : {".pane .path-row", ".pane .torrent-head", ".pane .gh-head", ".pane .tox-head",
                                    ".pane .apps-head", ".pane .claude-head", ".pane .ollama-head"})   // (the Settings head has no controls)
                heads += std::string(row) + " button { min-height: " + ph + "px; min-width: " + ph + "px; padding: 0 2px; }\n" +
                         row + " entry { min-height: " + ph + "px; padding-top: 0; padding-bottom: 0; }\n";
            heads += ".pane .tox-head { padding-top: 0; padding-bottom: 0; }\n"
                     ".pane .claude-head .claude-chip-dd > button, .pane .claude-head .claude-chip-btn, .pane .ollama-head .ollama-chip-btn, "
                     ".pane .torrent-head dropdown > button, .pane .gh-head .linked > button { padding: 0 10px; }\n";   // labels: not the icons' 2 px
            // the title bar of the dialogs (dlgframe: Settings, Copy, Rename …) lower too; its round ✕ held it high
            if (pad == 1)
                css += "headerbar.dlg-header { min-height: 26px; }\n"
                       "headerbar.dlg-header button.circular { min-height: 20px; min-width: 20px; padding: 0; margin: 2px 0; }\n";
            // the controls of Settings (buttons, number fields, drop-downs, entries) small too
            if (pad == 1)
                for (const char *r : {".settings-root", "window.settings-win.settings-win"})   // twice: above the rows' 34 px
                    css += std::string(r) + " button { min-height: 22px; padding-top: 1px; padding-bottom: 1px; }\n" +
                           r + " checkbutton, " + r + " dropdown { min-height: 24px; }\n" +
                           r + " colorbutton > button { padding: 2px 4px; min-height: 0; }\n" +
                           r + " colorbutton colorswatch { min-height: 16px; min-width: 32px; }\n" +
                           r + " spinbutton { min-height: 22px; }\n" +
                           r + " spinbutton > button { min-height: 0; min-width: 20px; padding: 0 4px; }\n" +
                           r + " spinbutton > text, " + r + " entry { min-height: 22px; padding-top: 0; padding-bottom: 0; }\n" +
                           r + " .settings-tabs button { padding-top: 2px; padding-bottom: 2px; }\n";
        }
        // the ".." segments fill the whole height of their row at every spacing (the spacing above would shrink them
        // to a smaller box): no padding of their cell, the segment stretches
        css += ".pane columnview > listview > row > cell.up-cellbox { padding-top: 0; padding-bottom: 0; }\n";
        // the path line: 6 px from the frame of the lister (its 2 px padding + 4) and 6 px from the column titles too
        // (2 + the 4 px the titles keep themselves): the same room on every side (his wish 2026-12-18)
        // (the heads of the modules stand there in their place: the same gap, so they stay as high as the path line)
        // the heads of the module tabs (in the path line's place), once for the rules below: "<pre> .torrent-head, …"
        auto mod_heads = [](const char *pre) {
            std::string s;
            for (const char *h : {"torrent", "gh", "tox", "apps", "claude", "ollama", "settings"})
                s += std::string(s.empty() ? "" : ", ") + pre + " ." + h + "-head";
            return s;
        };
        css += ".pane .path-row, " + mod_heads(".pane") + " { margin: " +
               (c.path_pos == "top" ? "4px 4px 2px 4px" : "2px 4px 4px 4px") + "; }\n";
        // Settings → Lists → Coloured address line of the active lister. EVERYTHING STAYS WHERE IT IS WITHOUT IT (his
        // wish): the field, the arrows and the column titles keep their places to the pixel, only the colour comes. The
        // strip reaches the frame (the lister's 2 px padding taken back by -2 px, given back inside: -2 + 6 = the 4 px
        // margin above); towards the column titles it ends 2 px before them (-2 + 4 = the 2 px margin above). No line
        // (his decision). Both listers get the shape, only the active one the colour. The heads of the module tabs
        // (Claude, Torrents, Tox …) stand in its place and get the same strip: their own 10 px at the sides + the 6 px of the gap (in
        // `heads`, the user priority: it sets the Tox head's padding with compact rows).
        if (c.active_bar == "1") {
            const char *tb = c.path_pos == "top" ? "6px" : "4px", *bb = c.path_pos == "top" ? "4px" : "6px";
            css += std::string(".pane .path-row { margin: -2px; padding: ") + tb + " 6px " + bb + " 6px; }\n"
                   ".pane.active .path-row { background: alpha(" + act + ", 0.22); }\n";
            heads += mod_heads(".pane") + " { margin: -2px; padding: " + tb + " 16px " + bb + " 16px; border-bottom: none; }\n" +
                     mod_heads(".pane.active") + " { background: alpha(" + act + ", 0.22); }\n";
        }
        // the one-line list of the Torrents tab: the same spacing as the cells (8 px = the theme's cells at Normal)
        int tpad = pad >= 0 ? pad : 8;
        css += "list > row > .torrent-row.compact, list > row > .tox-lrow, list > row > .gh-lrow { padding-top: " + std::to_string(tpad) +
               "px; padding-bottom: " + std::to_string(tpad) + "px; }\n";
    }
    // the height of the buttons of the bar (Settings → General → Button bar): ± px against the theme's button
    // (min-height 24 px, 4 px inside at the top and bottom): both move, so one step is about one pixel
    if (int dh = std::clamp(c.button_height.empty() ? 0 : std::atoi(c.button_height.c_str()), -6, 10); dh != 0) {
        int top = std::max(0, 4 + dh / 2), bottom = std::max(0, 4 + dh - dh / 2);
        css += ".button-bar button, .task-bar .task-chip, .ed-grid > button, window.settings-win .ed-grid > button, .settings-root .ed-grid > button { min-height: " + std::to_string(std::max(0, 24 + dh)) + "px; padding-top: " +
               std::to_string(top) + "px; padding-bottom: " + std::to_string(bottom) + "px; }\n";
    }
    if (std::string f = font_css(c.font_buttons); !f.empty()) {
        css += ".button-bar button, .button-bar button label, .task-chip, .task-chip label { " + f + " }\n";   // the chips of minimised windows alike
        // the keys of the calculator in the same font, but their own (bigger) size; + - × ÷ = stay bold (calc.cc)
        std::string fk = f;
        if (size_t a = fk.find("font-size:"); a != std::string::npos) fk.erase(a, fk.find(';', a) + 2 - a);
        std::string fw;
        if (size_t a = fk.find("font-weight:"); a != std::string::npos) {
            fw = fk.substr(a, fk.find(';', a) + 2 - a);
            fk.erase(a, fw.size());
        }
        css += ".calc-key, .calc-key label { " + fk + " }\n";
        if (!fw.empty()) css += ".calc-key:not(.calc-op):not(.calc-eq), .calc-key:not(.calc-op):not(.calc-eq) label { " + fw + " }\n";
    }
    if (std::string f = font_css(c.font_tabs); !f.empty())
        css += "notebook > header > tabs > tab label { " + f + " }\n";
    if (std::string f = font_css(c.font_status); !f.empty())
        css += ".statusbar, .statusbar label, .pane-status { " + f + " }\n";
    // the colours of the bottom bar (Settings → Colours); "" = the theme's. Hover: a bit lighter, like a button.
    if (!c.ui_status_bg.empty())
        css += ".statusbar { background-color: " + c.ui_status_bg + "; }\n"
               ".statusbar:hover { background-image: linear-gradient(alpha(white, 0.10), alpha(white, 0.10)); }\n";
    if (!c.ui_status_fg.empty())
        css += ".statusbar, .statusbar label { color: " + c.ui_status_fg + "; }\n";
    // the text cursor (Settings → Colours): the editor, the viewer and every text field
    if (!c.ui_caret.empty())
        css += "textview, textview text, entry, entry text, text { caret-color: " + c.ui_caret + "; }\n";
    if (std::string f = font_css(c.font_code); !f.empty())       // the editor (F4), the viewer (F3), the preview
        css += "textview.opusfm-code, textview.opusfm-code text, window .choose-detail .mono { " + f + " }\n";   // + git's output in a message
    {   // tabs (Settings → General → Tabs). Own provider with USER priority: the rules hold against a gtk.css of the
        // user or the theme (which give the selected tab other margins) and every state gets the same margins.
        auto num = [](const std::string &s, int def, int lo, int hi) {
            int v = s.empty() ? def : std::atoi(s.c_str());
            return std::clamp(v, lo, hi);
        };
        int gap = num(c.tab_gap, 4, 0, 16), rad = num(c.tab_radius, 8, 0, 16);
        const char *pad = c.tab_height == "large" ? "10px 18px" : c.tab_height == "normal" ? "6px 14px" :
                          c.tab_height == "tight" ? "0 8px" : "2px 10px";
        std::string g = std::to_string(gap) + "px", r = std::to_string(rad) + "px";
        // The selectors carry the classes "opusfm-tabs" (notebook) and "opusfm-tab" (every tab incl. the "+"): they are
        // more specific than any rule of a theme or of the user's gtk.css, so all states get the same margins.
        const std::string N = "notebook.opusfm-tabs > header.top > tabs > tab.opusfm-tab";
        std::string all;
        for (const char *st : {"", ":checked", ":hover", ":first-child", ":last-child", ":only-child", ":checked:hover",
                               ":checked:first-child", ":checked:last-child", ":first-child:last-child"})
            all += std::string(all.empty() ? "" : ", ") + N + st;
        std::string tcss =
            "notebook.opusfm-tabs > header.top { padding: " + g + " " + g + " 0 " + g + "; margin: 0; border-bottom: none; border-top: none; }\n"
            "notebook.opusfm-tabs > header.top > tabs { margin: 0; padding: 0; }\n" +
            all + " { padding: " + pad + "; min-height: 0; min-width: 0; margin: 0 " + g + " 0 0; border-radius: " + r + " " + r +
            " 0 0; border: 1px solid alpha(currentColor, 0.18); border-bottom-width: 0; box-shadow: none; outline: none; }\n" +
            N + ":last-child, " + N + ":only-child { margin-right: 0; }\n" +
            N + ":hover { background: alpha(" + act + ", 0.12); }\n" +
            N + ":checked { background: alpha(" + act + ", 0.28); }\n";
        // Very compact (small screens): the close button and the "+" do not hold the tab high
        if (c.tab_height == "tight")
            tcss += "notebook.opusfm-tabs > header.top button.tab-close, " + N +
                    " button { min-height: 18px; min-width: 18px; padding: 0; margin: 1px 0; }\n";
        if (!g_tab_css) {
            g_tab_css = gtk_css_provider_new();
            gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(g_tab_css),
                                                       GTK_STYLE_PROVIDER_PRIORITY_USER);
        }
        gtk_css_provider_load_from_string(g_tab_css, tcss.c_str());
    }
    gtk_css_provider_load_from_string(g_ui_css, css.c_str());
    // own provider with USER priority: the modules load their own styles later, which would win at the same priority
    if (!g_head_css) {
        g_head_css = gtk_css_provider_new();
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(g_head_css),
                                                   GTK_STYLE_PROVIDER_PRIORITY_USER);
    }
    gtk_css_provider_load_from_string(g_head_css, heads.c_str());
    for (auto &l : g_state.lister)
        if (l) { Lister::tabs_expand_ = c.tab_expand != "0"; l->apply_tabs_expand(); }
    FilePanel::set_up_mode(up_mode_from(c.up_mode));
    mpvview::set_hwdec(c.mpv_hwdec);
    mpvview::set_prefer_docked(c.player_docked == "1");
    playercolors::set_system(c.player_colors != "opusfm");
    mpvview::set_title_width(c.player_title.empty() ? 40 : std::atoi(c.player_title.c_str()));
    static bool dock_hook = false;                         // saved when the player is docked / undocked
    if (!dock_hook) {
        dock_hook = true;
        mpvview::on_dock_change([](bool docked) {
            g_state.buttons.player_docked = docked ? "1" : "0";
            std::string err;
            bcfg::save(g_state.buttons, &err);
        });
    }
    fileops::set_underscores(c.name_underscores == "1");
    imageview::set_wheel_browse(c.img_wheel == "browse");
    textedit::set_wrap(c.text_wrap == "1");
    textedit::on_saved([](const std::string &path) {    // a saved file: new size, date and Git letter in its list
        gchar *dir = g_path_get_dirname(path.c_str());
        for (int i = 0; i < 2; ++i) {
            if (!g_state.lister[i]) continue;
            FilePanel &p = g_state.lister[i]->current();
            GFile *cur = p.is_chat() ? nullptr : p.current_dir();
            char *cp = cur ? g_file_get_path(cur) : nullptr;
            if (cp && std::strcmp(cp, dir) == 0) p.reload();   // only the lister that shows the file
            g_free(cp);
        }
        g_free(dir);
    });
    static bool wrap_hook = false;                         // the Wrap check box of the text windows is remembered
    if (!wrap_hook) {
        wrap_hook = true;
        textedit::on_wrap_change([](bool on) {
            g_state.buttons.text_wrap = on ? "1" : "0";
            std::string err;
            bcfg::save(g_state.buttons, &err);
        });
    }
    for (int side = 0; side < 2; ++side) {
        bool on[FilePanel::kColumns];
        columns_of(side, on);
        FilePanel::set_columns(side, on);
    }
    {
        int order[FilePanel::kColumns];
        column_order(order);
        FilePanel::set_order(order);
    }
    FilePanel::set_name_noext(c.name_noext == "1");
    syntaxtheme::set_choice(c.syntax_scheme == "auto" ? "" : c.syntax_scheme);
    mdview::set_code_font(c.font_code);              // code blocks of Markdown in the same font as the editor
    winsize::set(winsize::Editor, c.size_editor);
    winsize::set(winsize::Viewer, c.size_viewer);
    winsize::set(winsize::Image, c.size_image);
    winsize::set(winsize::Markdown, c.size_markdown);
    {   // blocking of ads in the web views (Settings → Services)
        std::vector<std::string> urls;
        gchar **parts = g_strsplit_set(c.web_filters.c_str(), "\n ", -1);
        for (gchar **q = parts; q && *q; ++q)
            if (**q) urls.push_back(*q);
        g_strfreev(parts);
        webview::set_adblock(c.web_adblock != "0", urls);
        webview::set_force_dark(c.web_force_dark == "1");
        apply_terminals();
    }
    FilePanel::set_row_thumbs(c.thumbs_rows == "1");
    FilePanel::set_grid(0, c.grid_left == "1");
    FilePanel::set_grid(1, c.grid_right == "1");
    // "small" / "medium" / "large", or the size in px (Ctrl + wheel in the grid)
    if (c.grid_size == "small" || c.grid_size == "large" || c.grid_size == "medium" || c.grid_size.empty())
        FilePanel::set_grid_size(c.grid_size == "small" ? 0 : c.grid_size == "large" ? 2 : 1);
    else
        FilePanel::set_grid_px(std::atoi(c.grid_size.c_str()));
    FilePanel::on_key_used_ = [](const char *accel, const char *what) {
        // the arrows up / down, PgUp / PgDn, Home / End: only with show_keys=2 (the videos), they would flash all the time
        static const std::set<std::string> moves = {"Up", "Down", "Page_Up", "Page_Down", "Home", "End"};
        if (moves.count(accel) && g_state.buttons.show_keys != "2") return;
        show_key_sign(key_label(accel), what);
    };
    FilePanel::on_grid_size_ = [](int px) {              // changed in the lister (its button, Ctrl + wheel): kept
        g_state.buttons.grid_size = px == FilePanel::kGridPx[0] ? "small" : px == FilePanel::kGridPx[1] ? "medium"
                                  : px == FilePanel::kGridPx[2] ? "large" : std::to_string(px);
        std::string err;
        bcfg::save(g_state.buttons, &err);
    };
    appspane::icon_px_ = std::atoi(c.apps_icon.c_str());   // "" = 0: by the grid size
    appspane::on_icon_px = [](int px) {                   // Ctrl + wheel in the Apps tab: kept
        g_state.buttons.apps_icon = std::to_string(px);
        std::string err;
        bcfg::save(g_state.buttons, &err);
    };
    FilePanel::set_icons(c.icons_dirs != "0", c.icons_files != "0");
    apply_fit_auto(c);
}

void load_css() {
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css,
        ".pane { border: 2px solid transparent; padding: 2px; }"

        "notebook > header > tabs > tab label { font-size: 110%; font-weight: 600; }"
        "entry.archive { box-shadow: inset 0 0 0 2px #e5a50a; }"
        // no padding of its own: it stretches over its row; with padding it held every row taller than the row
        // spacing (Very compact looked like Normal)
        ".up-cell { padding: 0; min-width: 0; min-height: 0; }"
        /* the header of the ".." column: no side padding, so a narrow column does not push into Name */
        ".pane columnview.up-col-on > header > button:first-child { padding-left: 0; padding-right: 0; min-width: 0; }"
        ".up-strip { padding: 0; min-width: 0; border-right: 1px solid alpha(currentColor, 0.15); }"
        "cell.up-cellbox { padding: 0; border-right: 1px solid alpha(currentColor, 0.15); }"   // the same line as between the other columns
        ".statusbar { padding: 3px 8px; }"
        /* column headers (the sort buttons): as high as a row and clearly visible */
        ".pane columnview > header > button { min-height: 30px; padding: 4px 8px; border-radius: 0; font-weight: 600; }"
        ".button-area { padding: 2px 0 0 0; }"   /* below: the status bar has its own 3 px: the same gap as above and at the sides */
        /* the control row of the player's own window: room around the buttons (docked: the strip has its own) */
        ".player-sheet { background-color: alpha(@theme_bg_color, 0.72); }"
        ".player-sheet .dim-label { opacity: 0.8; }"
        ".player-sheet list, .player-sheet list row:not(:selected):not(:hover) { background: none; }"
        ".player-bar { padding: 5px 10px; }"
        "revealer .player-bar button { min-height: 24px; min-width: 24px; padding: 3px 5px; }"
        ".player-dock .player-bar { padding: 0; }"
        ".player-dock { padding: 3px 8px; background: alpha(#000, 0.25); }"
        ".player-dock scale trough { background-color: alpha(currentColor, 0.22); min-height: 5px; border-radius: 3px; }"
        ".player-dock scale highlight { min-height: 5px; border-radius: 3px; }"
        ".pane-status { padding: 4px 8px; background: alpha(currentColor, 0.07); border-radius: 6px; }"
        ".statusbar:hover { background: alpha(#3584e4, 0.18); }"
        ".unsupported { opacity: 0.5; }"
        /* Settings window: a larger font than the (small) theme default, and evenly tall rows */
        "window.settings-win { font-size: 12pt; }"
        "window.settings-win checkbutton { min-height: 34px; }"
        "window.settings-win dropdown, window.settings-win entry { min-height: 34px; }"
        "window.settings-win .heading { font-size: 13pt; margin-top: 8px; }");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    {   // our own symbolic icons (lister icons of the path buttons, Tox …), installed in datadir/opusfm/icons
        GtkIconTheme *th = gtk_icon_theme_get_for_display(gdk_display_get_default());
#ifdef OPUSFM_SRCDIR
        // run from builddir: the icons of the source tree first (when it is still there), so new icons show at once
        if (g_file_test(OPUSFM_SRCDIR "/data/icons", G_FILE_TEST_IS_DIR))
            gtk_icon_theme_add_search_path(th, OPUSFM_SRCDIR "/data/icons");
#endif
#ifdef OPUSFM_DOCDIR
        gtk_icon_theme_add_search_path(th, OPUSFM_DOCDIR "/icons");
#endif
        gtk_icon_theme_add_search_path(th, "/usr/share/opusfm/icons");
    }
    g_ui_css = gtk_css_provider_new();                 // selection / cursor / active frame: see apply_ui_css()
    gtk_style_context_add_provider_for_display(gdk_display_get_default(),
        GTK_STYLE_PROVIDER(g_ui_css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
}

bool open_with_rule(FilePanel &panel, const std::string &path);
void open_default_program(const std::string &path);

shellcmd::Env make_env() {
    using fileops::Kind;
    shellcmd::Env e;
    e.active = []() -> FilePanel & { return active_panel(); };
    e.other  = []() -> FilePanel & { return other_panel(); };
    e.side   = [](int i) -> FilePanel & { return g_state.lister[i]->current(); };
    e.file_copy   = [] { op_run(Kind::Copy, active_panel(), other_panel()); };
    e.file_move   = [] { op_run(Kind::Move, active_panel(), other_panel()); };
    e.file_delete = [] { op_run(Kind::Delete, active_panel(), other_panel()); };
    e.file_trash  = [] { op_run(Kind::Trash, active_panel(), other_panel()); };
    e.make_dir = [] { op_mkdir(active_panel()); };
    e.copy_as = [] { op_copy_as(active_panel(), other_panel()); };
    e.move_as = [] { op_copy_as(active_panel(), other_panel(), fileops::Kind::Move); };
    e.rename   = [] { op_rename(active_panel()); };
    e.perms = [] { open_perms(); };
    e.dirsize = [] { open_dirsize(); };
    e.fit_columns = [] {                             // a Torrents tab fits its own columns
        FilePanel *p = &g_state.lister[g_state.active]->current();
        if (!torrentpane::fit_columns(p)) {
            g_state.lister[g_state.active]->fit_columns();
            if (FilePanel::auto_fit_ == 3) { FilePanel::use_saved_widths(p->column_widths()); save_fit_auto(); }   // saved
        }
    };
    e.reset_columns = [] {
        FilePanel *p = &g_state.lister[g_state.active]->current();
        if (!torrentpane::reset_columns(p)) {
            g_state.lister[g_state.active]->reset_columns();
            if (FilePanel::auto_fit_ == 3) { FilePanel::use_saved_widths(p->column_widths()); save_fit_auto(); }   // saved
        }
    };
    e.find  = [] { open_find(); };
    // "tab: cmd" (Run Script, Run as root): your terminal, started exactly like Terminal Here (kitty with the
    // class opusfm-terminal, so the rules of your compositor for that window apply); it stays open at the end
    e.run_in_tab = [](const std::string &cmd, const std::string &workdir) -> bool {
        termwin::open(g_state.win ? GTK_WINDOW(g_state.win) : nullptr, workdir, {"/bin/sh", "-c", cmd}, "Script", true);
        return true;
    };
    e.quit = [] { quit_opusfm(); };   // goes through close-request, so the state is saved
    e.switch_lister = [] {
        int o = 1 - g_state.active;
        mark_active(g_state.lister[o].get());
        g_state.lister[o]->grab_list_focus();
    };
    e.new_tab   = [] { g_state.lister[g_state.active]->new_tab(); };
    e.close_tab = [] { g_state.lister[g_state.active]->close_tab(); };
    e.next_tab  = [] { g_state.lister[g_state.active]->next_tab(); };
    e.prev_tab  = [] { g_state.lister[g_state.active]->prev_tab(); };
    e.command_state = [](const std::string &name, bool started) {
        auto &r = g_state.running;
        if (started) r.push_back(name);
        else if (auto it = std::find(r.begin(), r.end(), name); it != r.end()) r.erase(it);
        update_status_bar();
    };
    e.info = [](const std::string &t, const std::string &d) { fileops::show_message(active_panel().window(), t, d); };
    e.open_file = [](const std::string &path) {
        if (!open_with_rule(active_panel(), path)) open_default_program(path);
    };
    return e;
}

void open_default_program(const std::string &path) {
    GFile *f = g_file_new_for_path(path.c_str());
    char *uri = g_file_get_uri(f);
    GError *err = nullptr;
    if (!g_app_info_launch_default_for_uri(uri, nullptr, &err)) {
        fileops::show_message(active_panel().window(), "Open", err ? err->message : "Cannot open the file");
        g_clear_error(&err);
    }
    g_free(uri);
    g_object_unref(f);
}

// A file type rule with its own command opens the file; false = nothing special, use the default.
bool open_with_rule(FilePanel &, const std::string &path) {
    // The first matching rule that has a command of its own. Rules without a command (only colours, such as
    // "Link") do not stop the search: a link to a text file opens like the text file itself.
    const ftypes::Info finfo = ftypes::classify(path);
    int idx = -1;
    for (size_t k = 0; k < g_state.rules.size(); ++k)
        if (!g_state.rules[k].open.empty() && ftypes::matches(g_state.rules[k], finfo)) { idx = static_cast<int>(k); break; }
    dlog("open_with_rule %s -> rule %d open=\"%s\"", path.c_str(), idx,
         idx >= 0 ? g_state.rules[idx].open.c_str() : "");
    if (idx < 0 || g_state.rules[idx].open.empty()) {
        // No command of its own: pictures go to the built-in viewer, everything else to the system.
        gchar *ct = g_content_type_guess(path.c_str(), nullptr, 0, nullptr);
        bool image = ct && g_str_has_prefix(ct, "image/");
        bool media = ct && (g_str_has_prefix(ct, "video/") || g_str_has_prefix(ct, "audio/"));
        g_free(ct);
        if (path.size() > 4 && g_ascii_strcasecmp(path.c_str() + path.size() - 4, ".cue") == 0) media = true;   // CUE sheet of an album image
        if (mdview::is_markdown(path)) {             // Markdown: the built-in viewer
            mdview::open(active_panel().window(), path);
            return true;
        }
        if (media && mpvview::embedded()) {          // video and music: the built-in mpv window
            mpvview::open(active_panel().window(), path);
            return true;
        }
        if (!image) return false;
        imageview::open(active_panel().window(), path);
        return true;
    }
    const ftypes::Rule &r = g_state.rules[idx];
    if (r.open == "@play") {                          // built-in mpv window
        mpvview::open(active_panel().window(), path);
        return true;
    }
    if (r.open == "@markdown") {                      // built-in Markdown viewer
        mdview::open(active_panel().window(), path);
        return true;
    }
    if (r.open == "@html") {                          // the page live (WebKitGTK); without it, the system
        if (!webview::available()) return false;
        webview::open(active_panel().window(), path);
        return true;
    }
    if (r.open == "@image") {                         // built-in image viewer
        imageview::open(active_panel().window(), path);
        return true;
    }
    if (r.open == "@view" || r.open == "@edit") {     // built-in viewer / editor
        textedit::open(active_panel().window(), path, r.open == "@edit");
        return true;
    }
    std::string why;
    auto act = shellcmd::shell_action_on(make_env(), r.open, g_state.terminal, path, &why);
    if (!act) {
        fileops::show_message(active_panel().window(), "Open",
                              "The file type rule \"" + r.name + "\" cannot be used: " + why);
        return true;
    }
    act();
    return true;
}

// ---- button functions the user can pick in the editor ---------------------------

struct Cmd { const char *id, *title, *arg_label; };      // arg_label: nullptr = no argument
const Cmd kCommands[] = {
    {"copy",           "Copy: selected files → the other lister (F5)", nullptr},
    {"copy_back",      "Copy Back: selected files of the OTHER lister → here", nullptr},
    {"copy_as",        "Copy as... (with a new name)",       nullptr},
    {"move_as",        "Move as... (with a new name)",       nullptr},
    {"move",           "Move: selected files → the other lister (F6)", nullptr},
    {"move_back",      "Move Back: selected files of the OTHER lister → here", nullptr},
    {"delete",         "Delete",                            nullptr},
    {"trash",          "Move to trash",                     nullptr},
    {"empty_trash",    "Empty the trash (asks first; deletes for good)", nullptr},
    {"mkdir",          "Make directory",                    nullptr},
    {"undo",           "Undo the last file operation (Ctrl+Z; the last 3: copy, move, trash, rename, new)", nullptr},
    {"new_file",       "New file (asks for the name; an empty file in the active lister)", nullptr},
    {"new_file_edit",  "New file and open it in the editor (F4)", nullptr},
    {"rename",         "Rename",                            nullptr},
    {"symlink",        "Make symbolic link (active → other)", nullptr},
    {"version",        "Version of the selected files (package, $VER:, library, --version)", nullptr},
    {"comment",        "Edit the comment of the selected files (like an Amiga file note)", nullptr},
    {"checksum",       "Checksums of the selected files (MD5, SHA-1, SHA-256, SHA-512; compare with a given sum)", nullptr},
    {"tags",           "Edit the tags of the selected music files (title, artist, album, year, genre, cover; many at once)", nullptr},
    {"write_image",    "Write the disk image under the cursor (.iso, .img) to a USB stick / memory card (dd) or burn it to a CD / DVD (xorriso)", nullptr},
    {"compare",        "Compare the folders of both listers (the subfolders too): selects what is only on one side or newer", nullptr},
    {"diff",           "Differences of two text files (two selected, or the same name in the other lister)", nullptr},
    {"view_grid",      "The active lister: list / grid of thumbnails (switches)", nullptr},
    {"path_names",     "Path buttons: the folder names as on the disk / their own labels (switches)", nullptr},
    {"tox",            "Tox chat: the contacts in a new tab (Copy into a chat tab sends files, calls)", nullptr},
    {"apps",           "Applications in a new tab (Enter starts; F5 into it opens files with the one under the cursor)", nullptr},
    {"torrents",       "Torrents of Transmission in a new tab (F5 of .torrent files into it adds them; Settings → Services)", nullptr},
    {"claude",         "Claude: an assistant in a new tab, working in the folder of the other lister (F5 adds files; Settings → Services)", nullptr},
    {"ollama",         "Ollama: a local AI model in a new tab, nothing leaves the computer (F5 puts files into the message; Settings → Services)", nullptr},
    {"radiance",       "Radiance: a local AI model of a server with the OpenAI API (radiance, llama-server …) in a new tab (F5 puts files into the message; Settings → Services)", nullptr},
    {"github",         "Your GitHub repositories in a new tab (Enter clones one into the other lister; Settings → Services)", nullptr},
    {"git_pull",       "Git: pull (the repository of the active lister)", nullptr},
    {"git_push",       "Git: push (the repository of the active lister)", nullptr},
    {"git_commit",     "Git: commit the selected files or the one under the cursor (cursor on .. = all changes), asks for the message", nullptr},
    {"git_log",        "Git: history of the repository in a window", nullptr},
    {"git_status",     "Git: status of the whole repository in a window (the selection does not matter), the Git column read again", nullptr},
    {"git_diff",       "Git: changes of the selected files (or of the folder) against the last commit", nullptr},
    {"git_publish",    "Git: put the folder of the active lister on GitHub (init, first commit, new repository, push)", nullptr},
    {"up",             "Parent directory (active)",         nullptr},
    {"up_other",       "Parent directory (other)",          nullptr},
    {"hidden",         "Hidden files on/off (active)",      nullptr},
    {"hidden_other",   "Hidden files on/off (other)",       nullptr},
    {"reload",         "Reload (active)",                   nullptr},
    {"reload_other",   "Reload (other)",                    nullptr},
    {"mirror",         "Mirror: the other lister opens this folder", nullptr},
    {"mirror_back",    "Mirror Back: this lister opens the folder of the OTHER", nullptr},
    {"swap",           "Swap the directories of both panels", nullptr},
    {"lister_copy",    "Copy Lister: the other lister gets all my tabs", nullptr},
    {"lister_copy_back", "Copy Lister Back: I get all tabs of the OTHER lister", nullptr},
    {"select_all",     "Select all (active)",               nullptr},
    {"select_none",    "Select none (active)",              nullptr},
    {"select_invert",  "Invert selection (active)",         nullptr},
    {"select_all_other",    "Select all (other)",           nullptr},
    {"select_none_other",   "Select none (other)",          nullptr},
    {"select_invert_other", "Invert selection (other)",     nullptr},
    {"goto",           "Go to directory (active)",          "Directory, e.g. ~/Documents"},
    {"goto_other",     "Go to directory (other)",           "Directory, e.g. ~/Documents"},
    {"shell",          "Run a command",                     "Command, e.g. xdg-open {F}  (progress: cmd = with a progress window)"},
    {"script",         "Run an sh script",                  "Script and parameters, e.g. ~/bin/pack.sh {A} (empty = the selected file, in a terminal)"},
    {"script_sudo",    "Run the selected script as root (sudo, in a terminal)", nullptr},
    {"enter_path",     "Edit the path",                     nullptr},
    {"tab_new",        "New tab",                           nullptr},
    {"columns_fit",    "Columns: fit to the longest text",  nullptr},
    {"columns_reset",  "Columns: default widths",           nullptr},
    {"tab_close",      "Close tab",                         nullptr},
    {"tab_next",       "Next tab",                          nullptr},
    {"tab_prev",       "Previous tab",                      nullptr},
    {"switch_lister",  "Switch to the other lister",        nullptr},
    {"bank_next",      "Next button bank",                  nullptr},
    {"bank_prev",      "Previous button bank",              nullptr},
    {"view",           "View file(s) in the built-in viewer", nullptr},
    {"markdown",       "Markdown viewer (formatted)",       nullptr},
    {"html",           "HTML page viewer (live, WebKitGTK)", nullptr},
    {"web",            "Web page in a new tab (WebKitGTK)",  "Address, e.g. https://klikadesigns.cz (empty = type it in the tab)"},
    {"web_clear",      "Clear web data (cookies, logins, cache of the web tabs)", nullptr},
    {"documentation",  "Documentation (what OpusFM can do)", nullptr},
    {"shortcuts",      "Keyboard shortcuts: every key of OpusFM in one window (Ctrl+? / Ctrl+F1)", nullptr},
    {"edit",           "Edit file(s) in the built-in editor", nullptr},
    {"image",          "View picture in the built-in image viewer", nullptr},
    {"play",           "Play in the built-in mpv window",   nullptr},
    {"play_url",       "Play a web address (YouTube ...) in the built-in player", nullptr},
    {"player_stop",    "Stop and close the music player (also Ctrl+Esc: Settings → Player → Keys)", nullptr},
    {"settings",       "Settings window",                   nullptr},
    {"buttons_editor", "Button editor (the Buttons page of Settings in its own window)", "Window size, e.g. 1400x1000 (empty = 2100x1310, smaller on a small screen)"},
    {"calculator",     "Calculator (normal and scientific: sin, cos, ln, √, powers …; Enter computes, Esc clears)", nullptr},
    {"palette",        "Command palette: find a function by typing and run it (Ctrl+Shift+P)", nullptr},
    {"welcome",        "Welcome and what's new (the window of the first start and of a new version)", nullptr},
    {"report",         "Report a problem: what happened (written or dictated), the log and a picture of the window to the developer", nullptr},
    {"notes",          "Notes: your notebook (written or dictated, pictures, pinned and secret notes; sorted, searched)", nullptr},
    {"terminal",       "Terminal in the current folder",    nullptr},
    {"terminal_root",  "Terminal as root in the current folder (sudo)", nullptr},
    {"cmdline",        "Command line (run a command in the current folder)", nullptr},
    {"ssh",            "SSH session in a terminal window",  nullptr},
    {"share_web",      "Share the folder of the lister over the web (a page with sorting and thumbnails; a phone by the QR code)",
                       "Port, and \"lan\" for the local network, e.g. 8000 lan (empty = 8000, this computer only)"},
    {"connect",        "Connections: saved servers and connecting (SFTP, FTP, SMB, WebDAV ...)", nullptr},
    {"connections",    "Saved servers (name, host, port, user, folder)", nullptr},
    {"preview",        "Preview window on / off (Alt+P; Ctrl+P while no music plays)",           nullptr},
    {"batch_rename",   "Batch rename the selected files",   nullptr},
    {"perms",          "Permissions and owner (chmod, chown)", nullptr},
    {"dirsize",        "Folder sizes (selected entries or the whole folder)", nullptr},
    {"find",           "Find files (name, text inside)",    nullptr},
    {"youtube",        "YouTube: search, play, download",   nullptr},
    {"as_root",        "Open OpusFM as root (sudo)",      nullptr},
    {"quit",           "Quit",                              nullptr},
};

// The groups of the editor's list of internal commands, in this order; within a group alphabetical (build_buttons_page).
const char *const kCmdGroups[] = {"Files", "Selection", "Navigation", "Tabs, listers and view", "Information and comparing",
                                  "Viewers and player", "Git and GitHub", "Network and services", "Terminal and programs",
                                  "OpusFM", "Other"};
constexpr int kCmdOther = 10;                            // a command missing below lands here (it still shows)

int cmd_group(const std::string &id) {
    static const std::map<std::string, int> groups = [] {
        std::map<std::string, int> g;
        const std::vector<std::vector<const char *>> ids = {
            {"copy", "copy_back", "copy_as", "move", "move_as", "move_back", "delete", "trash", "empty_trash", "mkdir",
             "new_file", "new_file_edit", "rename", "batch_rename", "symlink", "perms", "undo"},
            {"select_all", "select_none", "select_invert", "select_all_other", "select_none_other", "select_invert_other"},
            {"up", "up_other", "goto", "goto_other", "enter_path", "mirror", "mirror_back", "swap", "reload",
             "reload_other", "hidden", "hidden_other"},
            {"tab_new", "tab_close", "tab_next", "tab_prev", "switch_lister", "lister_copy", "lister_copy_back",
             "columns_fit", "columns_reset", "view_grid", "path_names", "preview", "bank_next", "bank_prev"},
            {"version", "comment", "checksum", "tags", "write_image", "compare", "diff", "dirsize", "find"},
            {"view", "edit", "markdown", "html", "image", "play", "play_url", "player_stop", "youtube"},
            {"git_pull", "git_push", "git_commit", "git_log", "git_status", "git_diff", "git_publish", "github"},
            {"web", "web_clear", "connect", "connections", "ssh", "share_web", "tox", "torrents"},
            {"terminal", "terminal_root", "cmdline", "script_sudo", "apps", "claude", "ollama", "radiance", "calculator", "notes", "as_root"},
            {"settings", "buttons_editor", "documentation", "shortcuts", "palette", "welcome", "report", "quit"},
        };
        for (size_t i = 0; i < ids.size(); ++i)
            for (const char *id : ids[i]) g[id] = static_cast<int>(i);
        return g;
    }();
    auto it = groups.find(id);
    return it == groups.end() ? kCmdOther : it->second;
}

const Cmd *find_cmd(const std::string &id) {
    for (const auto &c : kCommands)
        if (id == c.id) return &c;
    return nullptr;
}

// Built-in viewer / editor on the selected files (or the cursor file) of the active panel.
void open_in_textedit(bool edit) {
    std::vector<GFile *> files = active_panel().selected_files();
    int n = 0;
    for (GFile *f : files) {
        if (n < 8 && g_file_query_file_type(f, G_FILE_QUERY_INFO_NONE, nullptr) != G_FILE_TYPE_DIRECTORY) {
            if (char *p = g_file_get_path(f)) {
                textedit::open(active_panel().window(), p, edit);
                g_free(p);
                ++n;
            }
        }
        g_object_unref(f);
    }
}

// Markdown viewer on the first selected file (or the cursor file) of the active panel.
void open_in_markdown() {
    std::vector<GFile *> files = active_panel().selected_files();
    bool done = false;
    for (GFile *f : files) {
        if (!done && g_file_query_file_type(f, G_FILE_QUERY_INFO_NONE, nullptr) != G_FILE_TYPE_DIRECTORY) {
            if (char *p = g_file_get_path(f)) {
                mdview::open(active_panel().window(), p);
                g_free(p);
                done = true;
            }
        }
        g_object_unref(f);
    }
}

// The HTML page viewer on the first selected file (or the cursor file) of the active panel.
void open_in_html() {
    if (!webview::available()) {
        fileops::show_message(active_panel().window(), "HTML page viewer",
                              "OpusFM was built without WebKitGTK (meson -Dwebkit, USE=webkit).");
        return;
    }
    std::vector<GFile *> files = active_panel().selected_files();
    bool done = false;
    for (GFile *f : files) {
        if (!done && g_file_query_file_type(f, G_FILE_QUERY_INFO_NONE, nullptr) != G_FILE_TYPE_DIRECTORY) {
            if (char *p = g_file_get_path(f)) {
                webview::open(active_panel().window(), p);
                g_free(p);
                done = true;
            }
        }
        g_object_unref(f);
    }
}

// The documentation (README.md, installed with the program) in the Markdown viewer.
// ---- Keyboard shortcuts (Ctrl+? / Ctrl+F1, the function "shortcuts"): every key of OpusFM in one window ----
void open_documentation();
struct KeyRow { const char *keys, *what; };
struct KeyGroup { const char *title; std::vector<KeyRow> rows; };

const std::vector<KeyGroup> &key_groups() {
    static const std::vector<KeyGroup> g = {
        {"Listers", {
            {"F5 / F6", "Copy / move to the other lister"}, {"F2 / Shift+F6", "Rename / batch rename"},
            {"↑ / ↓, PgUp / PgDn, Home / End", "Move the cursor"}, {"Enter / →", "Open (→: folders and archives)"},
            {"Backspace / ←", "Parent folder"}, {"F7", "New folder"}, {"F8 / Shift+Delete", "Delete"}, {"Delete", "Move to the trash"},
            {"Ctrl+Z", "Undo the last file operation"}, {"Tab", "The other lister"},
            {"Space / Insert", "Mark (Space on a folder measures it)"}, {"Esc", "Clear the marks"},
            {"Letters", "Jump to a name (type-ahead)"}, {"Key under Esc (~ or ;)", "Recent folders of the tab"},
            {"Alt+← / Alt+→", "Back / forward in the folders"}, {"Alt+↑", "Parent folder"},
            {"Ctrl+H", "Hidden files"}, {"Ctrl+L", "Edit the path"}, {"Alt+Enter", "Permissions and owner"},
            {"Ctrl+Shift+D", "Copy the lister into the other"}}},
        {"Window and tabs", {
            {"Ctrl+T / Ctrl+W", "New tab / close tab"}, {"Ctrl+PgUp / Ctrl+PgDn", "Previous / next tab"},
            {"Ctrl+F", "Find files"}, {"Alt+P", "Preview window (Ctrl+P while no music plays)"},
            {"Ctrl+,", "Settings"}, {"F1", "Documentation"}, {"Ctrl+? / Ctrl+F1", "This list of keys"},
            {"Ctrl+Shift+T", "Terminal"}, {"Ctrl+Shift+C", "Command line"}, {"Ctrl+Shift+K", "Connections"},
            {"Ctrl+Alt+Y", "YouTube"}, {"Ctrl+Alt+N", "Notes"}, {"Ctrl+Shift+P", "Command palette"}}},
        {"Tabs: Torrents, GitHub, Apps, Claude", {
            {"Space", "Torrents: pause / resume"}, {"Delete / F8", "Torrents: remove · GitHub: delete"},
            {"Enter", "Torrents: the folder · GitHub: clone · Apps: start"}, {"F2", "GitHub: rename"},
            {"Backspace", "GitHub, Apps: back"}, {"Enter / Shift+Enter", "Claude: send / new line"},
            {"Ctrl+M", "Claude, Tox: dictation"}, {"Esc", "Claude: stop the answer"}}},
        {"Player window, web, calculator", {
            {"Space / F / Esc", "Player: pause / full screen / close"}, {"Ctrl+W", "Player: close"},
            {"Ctrl+L / Ctrl+R / F5", "Web: address / reload"}, {"Alt+← / Alt+→", "Web: back / forward"},
            {"Ctrl++ / Ctrl+− / Ctrl+0", "Web: zoom"}, {"Ctrl+F, F3 / Shift+F3", "Editor, viewer: find, next / previous"},
{"Ctrl+Tab / Ctrl+Shift+Tab", "Editor, viewer: next / previous tab"}, {"Ctrl+W / Esc", "Editor, viewer: close the tab"},
{"Ctrl + mouse wheel", "Grid of thumbnails: bigger / smaller"},
            {"Enter / Esc", "Calculator: result / clear"}}},
    };
    return g;
}

void open_shortcuts() {
    GtkWidget *win = gtk_window_new();
    dlgframe::header(GTK_WINDOW(win), "OpusFM – keyboard shortcuts");   // the title bar of OpusFM's dialogs, with ✕
    gtk_window_set_transient_for(GTK_WINDOW(win), GTK_WINDOW(g_state.win));
    gtk_window_set_modal(GTK_WINDOW(win), TRUE);          // a dialog over OpusFM: Esc closes it
    gtk_window_set_destroy_with_parent(GTK_WINDOW(win), TRUE);
    static bool css = false;
    if (!css) {
        css = true;
        GtkCssProvider *cp = gtk_css_provider_new();
        gtk_css_provider_load_from_string(cp,
            ".keys-win .keycap { font-weight: 700; padding: 1px 7px; border-radius: 5px;"
            " background: alpha(currentColor, 0.10); border: 1px solid alpha(currentColor, 0.25); }"
            ".keys-win .keys-title { font-weight: 700; font-size: 115%; margin-top: 6px; }"
            ".keys-win .keys-note { opacity: 0.7; }");
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(cp);
    }
    gtk_widget_add_css_class(win, "keys-win");

    // the groups: the fixed ones, the music player (its keys from the settings) and the user's own buttons
    std::vector<KeyGroup> groups = key_groups();
    KeyGroup player{"Music player (while music plays; Settings → Player → Keys)", {}};
    std::deque<std::string> keep;                         // the texts of the changeable rows (a deque: they never move)
    for (int i = 0; i < 6; ++i) {
        keep.push_back(player_key_label(i));
        player.rows.push_back({keep.back().c_str(), kPlayerKeys[i].title});
    }
    groups.insert(groups.begin() + 1, player);
    KeyGroup own{"Your buttons (Settings → Buttons → Shortcut)", {}};
    for (const auto &[at, o] : g_state.buttons.slots)
        for (int side = 0; side < 2; ++side) {
            const bcfg::Side &sd = o.side[side];
            if (!sd.has_key || sd.key.empty()) continue;
            keep.push_back(key_label(sd.key));
            const char *k = keep.back().c_str();
            std::string what = sd.has_label && !sd.label.empty() ? sd.label : (o.side[0].has_label ? o.side[0].label : "");
            if (what.empty()) what = sd.func.id;
            keep.push_back(what);
            own.rows.push_back({k, keep.back().c_str()});
        }
    if (!own.rows.empty()) groups.push_back(own);

    // the groups as cards (like the settings), in three columns of about the same height; the keys of all the cards
    // one width, so the descriptions start at one line; lines do not wrap (wrapped lines made GTK guess a far too
    // tall window)
    GtkWidget *cols = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
    gtk_box_set_homogeneous(GTK_BOX(cols), TRUE);
    constexpr int kCols = 3;                           // wide and low: all of it fits a screen without scrolling
    GtkWidget *col[kCols];
    int height[kCols] = {0, 0, 0};
    for (GtkWidget *&c : col) {
        c = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
        gtk_widget_set_valign(c, GTK_ALIGN_START);
        gtk_box_append(GTK_BOX(cols), c);
    }
    GtkSizeGroup *caps = gtk_size_group_new(GTK_SIZE_GROUP_HORIZONTAL);
    // which column each card goes to: the biggest cards first, each into the shortest column (even heights);
    // within a column the cards keep their order
    std::vector<int> column_of(groups.size(), 0);
    {
        std::vector<size_t> by_size(groups.size());
        for (size_t i = 0; i < by_size.size(); ++i) by_size[i] = i;
        std::stable_sort(by_size.begin(), by_size.end(),
                         [&](size_t x, size_t y) { return groups[x].rows.size() > groups[y].rows.size(); });
        for (size_t i : by_size) {
            int side = static_cast<int>(std::min_element(height, height + kCols) - height);
            column_of[i] = side;
            height[side] += static_cast<int>(groups[i].rows.size()) + 3;
        }
    }
    for (size_t gi = 0; gi < groups.size(); ++gi) {
        const KeyGroup &g = groups[gi];
        int side = column_of[gi];
        GtkWidget *grid = gtk_grid_new();
        gtk_grid_set_column_spacing(GTK_GRID(grid), 16);
        gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
        int r = 0;
        for (const KeyRow &k : g.rows) {
            GtkWidget *kl = gtk_label_new(k.keys);
            gtk_widget_add_css_class(kl, "keycap");
            gtk_widget_set_halign(kl, GTK_ALIGN_START);
            GtkWidget *cell = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);   // the key at its natural width
            gtk_box_append(GTK_BOX(cell), kl);
            gtk_size_group_add_widget(caps, cell);
            GtkWidget *wl = gtk_label_new(k.what);
            gtk_label_set_xalign(GTK_LABEL(wl), 0.0f);
            gtk_widget_set_hexpand(wl, TRUE);
            gtk_grid_attach(GTK_GRID(grid), cell, 0, r, 1, 1);
            gtk_grid_attach(GTK_GRID(grid), wl, 1, r, 1, 1);
            ++r;
        }
        gtk_box_append(GTK_BOX(col[side]), settingsui::card(g.title, grid));
    }
    g_object_unref(caps);
    GtkWidget *note = gtk_label_new("The multimedia keys of the keyboard (▶ ⏭ ⏮) go through the system and work always  ·  "
                                    "A shortcut of your own button wins over a key of OpusFM  ·  Esc closes this window");
    gtk_label_set_xalign(GTK_LABEL(note), 0.0f);
    gtk_widget_set_hexpand(note, TRUE);
    settingsui::note(note);
    // the bottom line: the note across, Documentation and Close at its right end
    GtkWidget *foot = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(foot), note);
    GtkWidget *doc = gtk_button_new_with_label("Documentation (F1)");
    g_signal_connect_swapped(doc, "clicked", G_CALLBACK(+[](GtkWindow *w) {
        gtk_window_close(w);
        open_documentation();
    }), win);
    GtkWidget *close = gtk_button_new_with_label("Close");
    gtk_widget_add_css_class(close, "suggested-action");
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_window_close), win);
    for (GtkWidget *b : {doc, close}) {
        gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
        gtk_box_append(GTK_BOX(foot), b);
    }
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    settingsui::page_margin(box);
    gtk_widget_set_margin_start(box, 22);
    gtk_widget_set_margin_end(box, 22);
    gtk_box_append(GTK_BOX(box), cols);
    gtk_box_append(GTK_BOX(box), foot);
    GtkWidget *sw = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(sw), TRUE);   // as big as its content …
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sw), TRUE);
    // … as high as it needs (the compositor keeps it on the screen; a small screen scrolls)
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), box);
    gtk_window_set_child(GTK_WINDOW(win), sw);
    GtkEventController *kc = gtk_event_controller_key_new();
    g_signal_connect(kc, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *c, guint kv, guint, GdkModifierType,
                                                       gpointer) -> gboolean {
        if (kv != GDK_KEY_Escape) return FALSE;
        gtk_window_destroy(GTK_WINDOW(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(c))));
        return TRUE;
    }), nullptr);
    gtk_widget_add_controller(win, kc);
    gtk_window_present(GTK_WINDOW(win));
}

void open_documentation() {
    std::vector<std::string> where;
    if (const char *e = g_getenv("OPUSFM_DOC"); e && *e) where.push_back(e);
    // a Czech system gets the Czech documentation (README.cs.md), every other language the English one
    bool czech = false;
    for (const gchar *const *l = g_get_language_names(); *l; ++l)
        if (g_str_has_prefix(*l, "cs")) { czech = true; break; }
        else if (std::strcmp(*l, "C") != 0 && std::strcmp(*l, "POSIX") != 0) break;
    std::vector<std::string> names;
    if (czech) names.push_back("README.cs.md");
    names.push_back("README.md");
    for (const std::string &n : names) {
#ifdef OPUSFM_DOCDIR
        where.push_back(std::string(OPUSFM_DOCDIR) + "/" + n);
#endif
        where.push_back("/usr/share/opusfm/" + n);
        where.push_back("/usr/local/share/opusfm/" + n);
    }
    for (const std::string &w : where)
        if (g_file_test(w.c_str(), G_FILE_TEST_IS_REGULAR)) {
            mdview::open(active_panel().window(), w);
            return;
        }
    fileops::show_message(active_panel().window(), "Documentation",
                          "The documentation file (README.md) was not found. It is installed to " 
#ifdef OPUSFM_DOCDIR
                          OPUSFM_DOCDIR
#else
                          "/usr/share/opusfm"
#endif
                          " together with the program.");
}

// Built-in mpv window on the first selected file (or the cursor file) of the active panel.
void open_in_mpv() {
    std::vector<GFile *> files = active_panel().selected_files();
    bool done = false;
    for (GFile *f : files) {
        if (!done && g_file_query_file_type(f, G_FILE_QUERY_INFO_NONE, nullptr) != G_FILE_TYPE_DIRECTORY) {
            if (char *p = g_file_get_path(f)) {
                mpvview::open(active_panel().window(), p);
                g_free(p);
                done = true;
            }
        }
        g_object_unref(f);
    }
}

// Built-in image viewer on the first selected file (or the cursor file) of the active panel.
void open_in_imageview() {
    std::vector<GFile *> files = active_panel().selected_files();
    bool done = false;
    for (GFile *f : files) {
        if (!done && g_file_query_file_type(f, G_FILE_QUERY_INFO_NONE, nullptr) != G_FILE_TYPE_DIRECTORY) {
            if (char *p = g_file_get_path(f)) {
                imageview::open(active_panel().window(), p);
                g_free(p);
                done = true;
            }
        }
        g_object_unref(f);
    }
}

// ---- terminal, command line, ssh, servers (SFTP / FTP ...), preview, batch rename ----

std::string active_dir_path() {
    if (std::string d = termpane::folder(&active_panel()); !d.empty()) return d;   // the folder of the shell in the tab
    GFile *d = active_panel().current_dir();
    char *p = d ? g_file_get_path(d) : nullptr;
    std::string s = p ? p : g_get_home_dir();
    g_free(p);
    return s;
}

// Terminals in a tab of the active lister (Settings → Services → Terminal), or your own terminal program.
bool open_term_tab(const std::string &dir, const std::vector<std::string> &argv, const std::string &title, bool keep) {
    if (!g_state.win || !termpane::available()) return false;
    g_state.lister[g_state.active]->new_tab();
    termpane::run_next(argv, title, keep);
    active_panel().open_chat(std::string(termpane::kPrefix) + ":" + dir);
    return true;
}

void apply_terminals() {
    if (g_state.buttons.term_tab == "1" && termpane::available()) termwin::set_embedded(open_term_tab);
    else termwin::set_embedded({});
}

void setup_terminals() {
    auto side_of = [](FilePanel *p) {
        for (int i = 0; i < 2; ++i)
            if (g_state.lister[i] && &g_state.lister[i]->current() == p) return i;
        return g_state.active;
    };
    termpane::Hooks h;
    h.close = [](FilePanel *p) {
        for (int i = 0; i < 2; ++i)
            if (g_state.lister[i] && g_state.lister[i]->alive() && g_state.lister[i]->close_tab_of(p)) return;
    };
    h.another = [](const std::string &dir) { open_term_tab(dir, {}, "", false); };
    h.show_folder = [side_of](FilePanel *p, const std::string &dir) {
        show_in_lister(*g_state.lister[1 - side_of(p)], dir, true);
    };
    FilePanel::on_open_tab_ = [](FilePanel *p, GFile *dir) {
        for (int i = 0; i < 2; ++i)
            if (g_state.lister[i] && g_state.lister[i]->alive() && &g_state.lister[i]->current() == p) {
                mark_active(g_state.lister[i].get());
                g_state.lister[i]->new_tab(dir);          // or the tab that shows it already
                return;
            }
    };
    h.to_list = [](FilePanel *p, const std::string &dir, bool keep) {
        GFile *f = g_file_new_for_path(dir.c_str());
        for (int i = 0; i < 2; ++i) {
            Lister *l = g_state.lister[i].get();
            if (!l || !l->alive() || &l->current() != p) continue;
            mark_active(l);
            if (keep) l->new_tab(f);
            else p->set_directory(f);                    // the terminal closes
            l->grab_list_focus();
            break;
        }
        g_object_unref(f);
    };
    h.insert_files = [] { op_run(fileops::Kind::Copy, active_panel(), other_panel()); };
    h.other_lister = [] {
        int o = 1 - g_state.active;
        mark_active(g_state.lister[o].get());
        g_state.lister[o]->grab_list_focus();
    };
    h.tab = [](int d) {
        Lister &l = *g_state.lister[g_state.active];
        if (d > 0) l.next_tab();
        else l.prev_tab();
    };
    h.zoom = [] {
        double z = g_ascii_strtod(g_state.buttons.term_zoom.c_str(), nullptr);
        return z >= 0.4 && z <= 4.0 ? z : 1.0;
    };
    h.set_zoom = [](double z) {
        char b[G_ASCII_DTOSTR_BUF_SIZE];
        g_state.buttons.term_zoom = g_ascii_formatd(b, sizeof b, "%.2f", z);
        std::string err;
        bcfg::save(g_state.buttons, &err);
    };
    termpane::setup(h);
    apply_terminals();
}

// A terminal in the folder of the active panel: your login shell (e.g. zsh).
// With terminals in a tab (Settings → Services → Terminal): Terminal Here stands in the tab over its list, and
// when the shell ends (exit, Ctrl+D) the list comes back in the folder the shell was in (like Ctrl+O of mc).
void open_terminal() {
    FilePanel &p = active_panel();
    if (g_state.buttons.term_tab == "1" && termpane::available() && g_state.win && !p.is_chat()) {
        termpane::run_next({}, "", false, true);
        p.open_chat(std::string(termpane::kPrefix) + ":" + active_dir_path());
        return;
    }
    termwin::open(p.window(), active_dir_path(), {}, "Terminal", false);
}

// The same as root: sudo asks for the password in the terminal; the shell stays in the folder of the active lister.
void open_terminal_root() {
    termwin::open(active_panel().window(), active_dir_path(), {"sudo", "-s"}, "Terminal (root)", false);
}

// Asks for a command and runs it in the folder of the active panel; the output stays on the screen.
void open_cmdline() {
    std::string dir = active_dir_path();
    const char *sh = g_getenv("SHELL");
    std::string shell = sh && *sh ? sh : "/bin/sh";
    termwin::ask_text(active_panel().window(), "Command line", "Command to run in " + dir + " (" + shell + ")", "",
                      [dir, shell](const std::string &cmd) {
                          termwin::open(active_panel().window(), dir, {shell, "-i", "-c", cmd}, cmd, true);
                      });
}

// SSH: the account, the address and the port in fields of their own (the port 22 unless it is changed), the
// usual options as switches (graphical programs, compression, details, a key file) and more ssh options if
// wanted; the command they make is shown above them as it will run. "Keep running after disconnect" starts the
// session in tmux (else screen) on the server: it goes on after the window is closed or the line drops, and the
// same button comes back to it; "Sessions" lists the ones running there (connect / end). The last connections
// are remembered (▾ next to the address fills the fields).
struct SavedPw { std::string pw; int asked = 0; };

// `tab`: the connection opens in a tab of its own (or the tab already showing it); false = in the active tab
// (an address typed into the path field).
void connect_url(const std::string &url, const std::string &password, bool tab) {
    if (url.rfind("file://", 0) == 0) {                  // already a folder (an SMB share mounted with CIFS): just go there
        GFile *dir = g_file_new_for_path(url.substr(7).c_str());
        if (tab && g_state.buttons.place_tab != "0") open_place_tab(g_state.active, dir, true);
        else active_panel().set_directory(dir);
        g_object_unref(dir);
        refocus();
        return;
    }
    std::string u = url;
    if (u.rfind("ssh://", 0) == 0) u = "sftp://" + u.substr(6);
    GFile *f = g_file_new_for_uri(u.c_str());
    GMountOperation *op = gtk_mount_operation_new(active_panel().window());
    if (!password.empty()) {
        g_object_set_data_full(G_OBJECT(op), "opusfm-pw", new SavedPw{password, 0},
                               +[](gpointer p) { delete static_cast<SavedPw *>(p); });
        g_signal_connect(op, "ask-password", G_CALLBACK(+[](GMountOperation *o, const char *, const char *def_user,
                                                           const char *def_domain, GAskPasswordFlags flags, gpointer) {
            auto *sp = static_cast<SavedPw *>(g_object_get_data(G_OBJECT(o), "opusfm-pw"));
            if (!sp || sp->asked++ > 0 || !(flags & G_ASK_PASSWORD_NEED_PASSWORD)) return;   // the dialog takes over
            if (flags & G_ASK_PASSWORD_NEED_USERNAME) g_mount_operation_set_username(o, def_user ? def_user : g_get_user_name());
            if (flags & G_ASK_PASSWORD_NEED_DOMAIN) g_mount_operation_set_domain(o, def_domain ? def_domain : "");
            g_mount_operation_set_password(o, sp->pw.c_str());
            g_mount_operation_reply(o, G_MOUNT_OPERATION_HANDLED);
            g_signal_stop_emission_by_name(o, "ask-password");
        }), nullptr);
    }
    g_file_mount_enclosing_volume(f, G_MOUNT_MOUNT_NONE, op, nullptr,
        +[](GObject *src, GAsyncResult *res, gpointer tabp) {
            GFile *file = G_FILE(src);
            GError *err = nullptr;
            bool ok = g_file_mount_enclosing_volume_finish(file, res, &err);
            if (!ok && err && g_error_matches(err, G_IO_ERROR, G_IO_ERROR_ALREADY_MOUNTED)) ok = true;
            if (!ok) {
                fileops::show_message(active_panel().window(), "Connect", err ? err->message : "Cannot connect");
            } else if (char *path = g_file_get_path(file)) {
                GFile *dir = g_file_new_for_path(path);
                if (tabp && g_state.buttons.place_tab != "0") open_place_tab(g_state.active, dir, true);
                else active_panel().set_directory(dir);
                g_object_unref(dir);
                g_free(path);
            } else {
                fileops::show_message(active_panel().window(), "Connect",
                                      "The server is connected, but its files are not reachable as a folder. "
                                      "Install gvfs with the fuse USE flag and check that gvfsd-fuse is running.");
            }
            if (err) g_error_free(err);
            g_object_unref(file);
        }, tab ? GINT_TO_POINTER(1) : nullptr);
    g_object_unref(op);
}

void connect_to(const std::string &url, const std::string &password = "") { connect_url(url, password, true); }

// Typed into the path field of a panel: a scheme://address.
bool open_uri_in_panel(FilePanel &panel, const std::string &uri) {
    if (uri.rfind("file://", 0) == 0) {
        char *path = g_filename_from_uri(uri.c_str(), nullptr, nullptr);
        if (!path) return false;
        GFile *d = g_file_new_for_path(path);
        panel.set_directory(d);
        g_object_unref(d);
        g_free(path);
        return true;
    }
    connect_url(uri, "", false);
    return true;
}

void toggle_preview() {
    auto current = []() -> std::string {
        GFile *f = active_panel().cursor_file();
        if (!f) return "";
        char *p = g_file_get_path(f);
        std::string s = p ? p : "";
        g_free(p);
        g_object_unref(f);
        return s;
    };
    if (preview::is_open()) { preview::close(); refocus(); return; }
    if (g_state.buttons.preview_mode == "window") {          // a window; its size is remembered
        int w = 0, h = 0;
        std::sscanf(g_state.buttons.preview_size.c_str(), "%dx%d", &w, &h);
        preview::toggle(g_state.win ? GTK_WINDOW(g_state.win) : nullptr, current, w, h, [](int nw, int nh) {
            g_state.buttons.preview_size = std::to_string(nw) + "x" + std::to_string(nh);
            std::string err;
            bcfg::save(g_state.buttons, &err);
        });
        return;
    }
    // A tab of the other lister (like Quick View): it shows the file under the cursor of this one.
    int act = g_state.active;
    int other = 1 - act;
    if (!g_state.lister[other]) return;
    g_state.lister[other]->new_tab();
    g_state.lister[other]->current().open_chat(kPreviewPk);      // the tab factory starts the preview
    mark_active(g_state.lister[act].get());
    refocus();
}

// Sizes of the folders in the Size column: the selected ones (two or more), otherwise all folders of the panel.
void open_dirsize() {
    if (archive_blocks(active_panel(), "measuring sizes")) return;
    active_panel().measure_dirs();
}

void open_perms() {
    if (archive_blocks(active_panel(), "changing permissions")) return;
    std::vector<std::string> paths;
    for (GFile *f : active_panel().selected_files()) {
        char *p = g_file_get_path(f);
        if (p) paths.push_back(p);
        g_free(p);
        g_object_unref(f);
    }
    if (paths.empty()) {
        fileops::show_message(active_panel().window(), "Permissions", "Select one or more entries first.");
        return;
    }
    perms::open(active_panel().window(), paths, [] { active_panel().reload(); });
}

void open_find() {
    std::string dir = active_panel().in_archive() ? std::string(g_get_home_dir()) : active_dir_path();
    findfiles::Actions a;
    a.reveal = [](const std::string &p) {
        GFile *f = g_file_new_for_path(p.c_str());
        active_panel().reveal(f);
        g_object_unref(f);
    };
    auto run = [](fileops::Kind kind) {
        return [kind](const std::vector<std::string> &paths) {
            std::vector<GFile *> files;
            for (const auto &p : paths) files.push_back(g_file_new_for_path(p.c_str()));
            bool dest = kind == fileops::Kind::Copy || kind == fileops::Kind::Move;
            if (dest && archive_blocks(other_panel(), "copying files into it")) {
                for (GFile *f : files) g_object_unref(f);
                return;
            }
            fileops::start(kind, std::move(files), dest ? other_panel().current_dir() : nullptr,
                           active_panel().window(), [kind] {
                               if (kind == fileops::Kind::Copy || kind == fileops::Kind::Move) other_panel().reload();
                               if (kind != fileops::Kind::Copy) touched(&active_panel());
                           });
        };
    };
    a.copy = run(fileops::Kind::Copy);
    a.move = run(fileops::Kind::Move);
    a.trash = run(fileops::Kind::Trash);
    a.view = [](const std::vector<std::string> &paths) {
        int n = 0;
        for (const auto &p : paths)
            if (n < 8 && !g_file_test(p.c_str(), G_FILE_TEST_IS_DIR)) { textedit::open(active_panel().window(), p, false); ++n; }
    };
    a.edit = [](const std::vector<std::string> &paths) {      // up to 8 at once, each in its window
        int n = 0;
        for (const auto &p : paths)
            if (n < 8 && !g_file_test(p.c_str(), G_FILE_TEST_IS_DIR)) { textedit::open(active_panel().window(), p, true); ++n; }
    };
    findfiles::open(active_panel().window(), dir, std::move(a));
}

void open_youtube() {
    ytview::Actions a;
    a.play = [](const std::string &url) { mpvview::open(active_panel().window(), url); };
    // Downloads run in the folder of the active lister, with the progress window.
    auto download = [](bool audio) {
        return [audio](const std::vector<std::string> &urls) {
            std::string fmt = g_state.buttons.yt_audio.empty() ? "opus" : g_state.buttons.yt_audio;
            for (char c : fmt) if (!g_ascii_isalnum(c)) { fmt = "opus"; break; }     // it goes into a shell command
            std::string cmd = audio ? "progress: yt-dlp -f bestaudio --extract-audio --audio-format " + fmt
                                    : "progress: yt-dlp -f 'bv*+ba/b' --merge-output-format mkv --remux-video mkv";
            for (const auto &u : urls) {
                gchar *q = g_shell_quote(u.c_str());
                cmd += std::string(" ") + q;
                g_free(q);
            }
            std::string why;
            auto act = shellcmd::shell_action(make_env(), cmd, g_state.terminal, &why);
            if (act) act();
            else fileops::show_message(active_panel().window(), "Download", why);
        };
    };
    a.audio = download(true);
    a.video = download(false);
    {
        std::string fmt = g_state.buttons.yt_audio.empty() ? "opus" : g_state.buttons.yt_audio;
        for (char c : fmt) if (!g_ascii_isalnum(c)) { fmt = "opus"; break; }
        for (auto &ch : fmt) ch = static_cast<char>(g_ascii_toupper(ch));
        a.audio_label = "YT " + fmt + " Audio";
        a.video_label = "YT MKV Video";
    }
    a.side = g_state.buttons.yt_layout == "side";
    auto parse_size = [](const std::string &s, int &w, int &h) {
        int ww = 0, hh = 0;
        if (std::sscanf(s.c_str(), "%dx%d", &ww, &hh) == 2 && ww >= 300 && hh >= 300 && ww <= 8000 && hh <= 8000) { w = ww; h = hh; }
    };
    parse_size(g_state.buttons.yt_size_top, a.top_w, a.top_h);
    parse_size(g_state.buttons.yt_size_side, a.side_w, a.side_h);
    a.size_changed = [](bool side, int w, int h) {
        (side ? g_state.buttons.yt_size_side : g_state.buttons.yt_size_top) = std::to_string(w) + "x" + std::to_string(h);
        std::string err;
        bcfg::save(g_state.buttons, &err);
    };
    a.layout_changed = [](bool side) {
        g_state.buttons.yt_layout = side ? "side" : "top";
        std::string err;
        bcfg::save(g_state.buttons, &err);
    };
    ytview::open(active_panel().window(), std::move(a));
}

void open_batch_rename() {
    std::vector<GFile *> files = active_panel().selected_files();
    std::vector<std::string> names;
    for (GFile *f : files) {
        char *b = g_file_get_basename(f);
        if (b) names.push_back(b);
        g_free(b);
        g_object_unref(f);
    }
    if (names.empty()) return;
    batchrename::open(active_panel().window(), active_dir_path(), names, [] { active_panel().reload(); });
}

// Starts a second OpusFM as root (script opusfm-root: sudo with a graphical password window) in the
// directories of both panels.
void run_as_root() {
    auto dir_of = [](int side) -> std::string {
        GFile *d = g_state.lister[side] ? g_state.lister[side]->current().current_dir() : nullptr;
        char *p = d ? g_file_get_path(d) : nullptr;
        std::string s = p ? p : g_get_home_dir();
        g_free(p);
        return s;
    };
    std::vector<std::string> args = {"opusfm-root", dir_of(0), dir_of(1)};
    std::vector<char *> av;
    for (auto &a : args) av.push_back(const_cast<char *>(a.c_str()));
    av.push_back(nullptr);
    GError *err = nullptr;
    if (!g_spawn_async(nullptr, av.data(), nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, &err)) {
        dlog("as_root: cannot start opusfm-root: %s", err ? err->message : "?");
        std::fprintf(stderr, "OpusFM: cannot start opusfm-root: %s\n", err ? err->message : "?");
        if (err) g_error_free(err);
    }
}

// Empty the trash: counts what is in trash:///, asks, then deletes every item for good (in a thread).
void empty_trash() {
    GtkWindow *parent = active_panel().window();
    GFile *trash = g_file_new_for_uri("trash:///");
    int n = 0;
    if (GFileEnumerator *en = g_file_enumerate_children(trash, G_FILE_ATTRIBUTE_STANDARD_NAME,
                                                        G_FILE_QUERY_INFO_NONE, nullptr, nullptr)) {
        while (GFileInfo *fi = g_file_enumerator_next_file(en, nullptr, nullptr)) {
            ++n;
            g_object_unref(fi);
        }
        g_object_unref(en);
    }
    g_object_unref(trash);
    if (n == 0) {
        fileops::show_message(parent, "Empty trash", "The trash is empty.");
        return;
    }
    std::string q = "Delete " + std::to_string(n) + (n == 1 ? " item" : " items") +
                    " in the trash for good? This cannot be undone.";
    fileops::ask(parent, "Empty trash", q, {"Cancel", "Empty trash"}, 0, 0, [](int answer) {
        if (answer != 1) return;
        GTask *task = g_task_new(nullptr, nullptr, nullptr, nullptr);
        g_task_run_in_thread(task, [](GTask *t, gpointer, gpointer, GCancellable *) {
            GFile *tr = g_file_new_for_uri("trash:///");
            if (GFileEnumerator *en = g_file_enumerate_children(tr, G_FILE_ATTRIBUTE_STANDARD_NAME,
                                                                G_FILE_QUERY_INFO_NONE, nullptr, nullptr)) {
                while (GFileInfo *fi = g_file_enumerator_next_file(en, nullptr, nullptr)) {
                    GFile *child = g_file_get_child(tr, g_file_info_get_name(fi));
                    g_file_delete(child, nullptr, nullptr);       // a top item of trash:// goes with its contents
                    g_object_unref(child);
                    g_object_unref(fi);
                }
                g_object_unref(en);
            }
            g_object_unref(tr);
            g_task_return_boolean(t, TRUE);
        });
        g_object_unref(task);
    });
}

// Empty result + *why when the function cannot be used.
std::function<void()> make_action(const bcfg::Func &f, std::string *why) {
    using fileops::Kind;
    const std::string &id = f.id;
    const std::string arg = f.arg;
    shellcmd::Env env = make_env();

    if (id == "copy")      return env.file_copy;
    if (id == "move")      return env.file_move;
    if (id == "delete")    return env.file_delete;
    if (id == "trash")     return env.file_trash;
    if (id == "empty_trash") return [] { empty_trash(); };
    if (id == "mkdir")     return env.make_dir;
    if (id == "undo") return [] { op_undo(); };
    if (id == "new_file" || id == "new_file_edit") {
        bool edit = id == "new_file_edit";
        return [edit] { op_new_file(active_panel(), edit); };
    }
    if (id == "rename")    return env.rename;
    if (id == "symlink")   return [] { op_symlink(active_panel(), other_panel()); };
    if (id == "comment")   return [] {                     // user.xdg.comment of the selected files (or the cursor's)
        // the files are let go when the question is answered or cancelled (the last copy of the pointer goes)
        std::shared_ptr<std::vector<GFile *>> files(new std::vector<GFile *>(active_panel().selected_files()),
                                                    [](std::vector<GFile *> *v) { for (GFile *f : *v) g_object_unref(f); delete v; });
        if (files->empty())
            if (GFile *f = active_panel().cursor_file()) files->push_back(f);
        if (files->empty()) { fileops::show_message(active_panel().window(), "Comment", "Select one or more files first."); return; }
        std::string now;                                       // the first file's comment is the starting text
        if (GFileInfo *fi = g_file_query_info(files->front(), "xattr::xdg.comment", G_FILE_QUERY_INFO_NONE, nullptr, nullptr)) {
            if (const char *c = g_file_info_get_attribute_string(fi, "xattr::xdg.comment")) now = c;
            g_object_unref(fi);
        }
        std::string prompt = files->size() == 1 ? "Comment (empty = remove it):"
                                                : "Comment for " + std::to_string(files->size()) + " files (empty = remove it):";
        fileops::prompt_text(active_panel().window(), "Comment", prompt.c_str(), now.c_str(), [files](const std::string &text) {
            std::string why;
            for (GFile *f : *files) {
                GError *err = nullptr;
                bool ok;
                char *lp = text.empty() ? g_file_get_path(f) : nullptr;
                if (lp) {                                          // remove: the attribute itself goes away
                    ok = removexattr(lp, "user.xdg.comment") == 0 || errno == ENODATA;
                    if (!ok && why.empty()) why = g_strerror(errno);
                    g_free(lp);
                } else {
                    ok = g_file_set_attribute_string(f, "xattr::xdg.comment", text.c_str(), G_FILE_QUERY_INFO_NONE, nullptr, &err);
                }
                if (!ok && err && why.empty()) why = err->message;
                if (err) g_error_free(err);
            }
            active_panel().reload();                           // the Comment column shows it (the cursor stays)
            if (!why.empty())
                fileops::show_message(active_panel().window(), "Comment", "Not saved: " + why + "\n(The file system may not keep comments, e.g. FAT or NTFS.)");
        }, true);
    };
    if (id == "checksum")  return [] {                     // the selected files, or the one under the cursor
        std::vector<std::string> paths;
        for (GFile *f : active_panel().selected_files()) {
            if (char *p = g_file_get_path(f)) { paths.push_back(p); g_free(p); }
            g_object_unref(f);
        }
        if (paths.empty())
            if (GFile *f = active_panel().cursor_file()) {
                if (char *p = g_file_get_path(f)) { paths.push_back(p); g_free(p); }
                g_object_unref(f);
            }
        if (paths.empty()) fileops::show_message(active_panel().window(), "Checksum", "Select one or more files first.");
        else checksum::open(active_panel().window(), paths);
    };
    if (id == "tags")  return [] {                         // the selected files / folders, or the one under the cursor
        FilePanel *panel = &active_panel();
        std::vector<std::string> paths;
        std::vector<GFile *> sel = panel->is_chat() ? std::vector<GFile *>() : panel->selected_files();
        if (sel.empty() && !panel->is_chat())
            if (GFile *f = panel->cursor_file()) sel.push_back(f);
        for (GFile *f : sel) {
            if (char *p = g_file_get_path(f)) { paths.push_back(p); g_free(p); }
            g_object_unref(f);
        }
        tagedit::open(active_panel().window(), paths, [] {
            for (int i = 0; i < 2; ++i)
                if (g_state.lister[i]) touched(&g_state.lister[i]->current());
        });
    };
    if (id == "write_image") return [] {                   // the one selected file, or the one under the cursor
        std::string path;
        std::vector<GFile *> sel = active_panel().selected_files();
        if (sel.size() == 1)
            if (char *p = g_file_get_path(sel[0])) { path = p; g_free(p); }
        for (GFile *f : sel) g_object_unref(f);
        if (path.empty() && sel.size() <= 1)
            if (GFile *f = active_panel().cursor_file()) {
                if (char *p = g_file_get_path(f)) { path = p; g_free(p); }
                g_object_unref(f);
            }
        if (path.empty())
            fileops::show_message(active_panel().window(), "Write image",
                                  "Put the cursor on one disk image (.iso, .img …) or select just that one.");
        else writeimage::open(active_panel().window(), path);
    };
    if (id == "compare")   return [] { compare_dirs(); };
    if (id == "view_grid") return [] {
        int side = g_state.active;
        bool on = !FilePanel::grid_side_[side];
        FilePanel::set_grid(side, on);
        (side == 0 ? g_state.buttons.grid_left : g_state.buttons.grid_right) = on ? "1" : "0";
        std::string err;
        bcfg::save(g_state.buttons, &err);
        refocus();
    };
    if (id == "diff")      return [] {
        // which two files: two selected in the active lister; else the selected (or cursor) one and, in the other
        // lister, the one selected there or the file of the same name
        auto paths = [](FilePanel &p) {
            std::vector<std::string> v;
            for (GFile *f : p.selected_files()) {
                if (char *c = g_file_get_path(f)) { v.push_back(c); g_free(c); }
                g_object_unref(f);
            }
            return v;
        };
        FilePanel &A = active_panel();
        FilePanel &B = other_panel();
        std::vector<std::string> a = paths(A);
        if (a.empty())
            if (GFile *f = A.cursor_file()) {
                if (char *c = g_file_get_path(f)) { a.push_back(c); g_free(c); }
                g_object_unref(f);
            }
        std::string x, y;
        if (a.size() >= 2) {
            x = a[0];
            y = a[1];
        } else if (a.size() == 1) {
            x = a[0];
            std::vector<std::string> b = paths(B);
            if (b.size() == 1) {
                y = b[0];
            } else if (!B.is_chat() && B.current_dir()) {
                gchar *bn = g_path_get_basename(x.c_str());
                if (char *dir = g_file_get_path(B.current_dir())) {
                    y = std::string(dir) + "/" + bn;
                    g_free(dir);
                }
                g_free(bn);
            }
        }
        if (x.empty() || y.empty() || !g_file_test(x.c_str(), G_FILE_TEST_IS_REGULAR) || !g_file_test(y.c_str(), G_FILE_TEST_IS_REGULAR)) {
            fileops::show_message(A.window(), "Differences",
                                  "Select two files in one lister, or one file here and one in the other lister\n"
                                  "(or a file with the same name there).");
            return;
        }
        diffview::open(A.window(), x, y);
    };
    if (id == "apps")      return [] {
        open_module(appspane::kPrefix, [](const std::string &pk) { return pk.rfind(appspane::kPrefix, 0) == 0; });
    };
    if (id == "github")    return [] {
        if (!githubpane::available()) {
            fileops::show_message(active_panel().window(), "GitHub",
                                  "This OpusFM was built without GitHub (USE flag \"github\", meson option -Dgithub=enabled).");
            return;
        }
        open_module(githubpane::kPrefix, [](const std::string &pk) { return pk.rfind(githubpane::kPrefix, 0) == 0; });
    };
    if (id == "git_publish") return [] { git_publish(); };
    if (id == "git_pull" || id == "git_push" || id == "git_commit" || id == "git_log" || id == "git_diff" ||
        id == "git_status") {
        std::string what = id;
        return [what] {
            std::string dir;
            std::vector<std::string> files;
            if (!git_target(&dir, &files)) return;
            GtkWindow *w = active_panel().window();
            auto again = [] {                            // the listers read their folders again (Git letters too)
                for (int i = 0; i < 2; ++i)
                    if (g_state.lister[i]) g_state.lister[i]->current().reload();
            };
            if (what == "git_pull") gitops::pull(w, dir, again);
            else if (what == "git_push") gitops::push(w, dir, again);
            else if (what == "git_commit") gitops::commit(w, dir, files, again);
            else if (what == "git_log") gitops::log(w, dir);
            else if (what == "git_status") {
                again();                                 // the letters of the Git column up to date as well
                gitops::status(w, dir);
            }
            else gitops::diff(w, dir, files.empty() ? std::vector<std::string>{"."} : files);
        };
    }
    if (id == "web") {
        std::string addr = arg;
        return [addr] {
            if (!webview::available()) {
                fileops::show_message(active_panel().window(), "Web page",
                                      "This OpusFM was built without WebKitGTK (USE flag \"webkit\", meson option -Dwebkit=enabled).");
                return;
            }
            g_state.lister[g_state.active]->new_tab();
            active_panel().open_chat(webview::pk_for(addr));
        };
    }
    if (id == "web_clear") return [] {
        if (!webview::available()) {
            fileops::show_message(active_panel().window(), "Web data", "This OpusFM was built without WebKitGTK.");
            return;
        }
        webview::clear_data([](bool ok) {
            fileops::show_message(active_panel().window(), "Web data",
                                  ok ? "Cookies, logins and the cache of the web pages were deleted."
                                     : "The web data could not be deleted.");
        });
    };
    if (id == "report")    return [] { report::open(GTK_WINDOW(g_state.win), false); };
    if (id == "notes")     return [] { notes::open(GTK_WINDOW(g_state.win)); };
    if (id == "calculator") return [] { calc::open(GTK_WINDOW(g_state.win)); };
    if (id == "claude")    return [] {
        if (!claudepane::available()) {
            fileops::show_message(active_panel().window(), "Claude",
                                  "This OpusFM was built without Claude (USE flag \"claude\", meson option -Dclaude=enabled).");
            return;
        }
        // the tab opens in this lister, Claude works in the folder of the other one (so it stays in view there:
        // git, the changed files); the other lister without a folder (a module) → this lister's folder
        std::string dir = g_get_home_dir();
        for (FilePanel *p : {&other_panel(), &active_panel()})
            if (!p->is_chat() && p->current_dir())
                if (char *d = g_file_get_path(p->current_dir())) { dir = d; g_free(d); break; }
        std::string ck = claudepane::pk_for(dir);       // one Claude tab for each folder
        open_module(ck, [ck](const std::string &pk) { return pk == ck; });
    };
    if (id == "ollama" || id == "radiance") {
        auto kind = id == "radiance" ? ollamapane::Kind::Radiance : ollamapane::Kind::Ollama;
        return [kind] {
        if (!ollamapane::available()) {
            fileops::show_message(active_panel().window(), kind == ollamapane::Kind::Radiance ? "Radiance" : "Ollama",
                                  "This OpusFM was built without Ollama and Radiance (USE flag \"ollama\", meson option -Dollama=enabled).");
            return;
        }
        // like Claude: the tab in this lister, named after the folder of the other one (one tab for each folder)
        std::string dir = g_get_home_dir();
        for (FilePanel *p : {&other_panel(), &active_panel()})
            if (!p->is_chat() && p->current_dir())
                if (char *d = g_file_get_path(p->current_dir())) { dir = d; g_free(d); break; }
        std::string ok = ollamapane::pk_for(dir, kind);
        open_module(ok, [ok](const std::string &pk) { return pk == ok; });
        };
    }
    if (id == "torrents")  return [] {
        if (!torrentpane::available()) {
            fileops::show_message(active_panel().window(), "Torrents",
                                  "This OpusFM was built without torrents (USE flag \"torrent\", meson option -Dtorrent=enabled).");
            return;
        }
        open_module(torrentpane::kPrefix, [](const std::string &pk) { return pk.rfind(torrentpane::kPrefix, 0) == 0; });
    };
    if (id == "tox")       return [] {
        if (!toxpane::available()) {
            fileops::show_message(active_panel().window(), "Tox chat",
                                  "This OpusFM was built without Tox (USE flag \"tox\", meson option -Dtox=enabled).");
            return;
        }
        // Tox: its contacts or a conversation (no "@" key) count as the one Tox tab
        open_module("", [](const std::string &pk) { return pk.empty() || pk[0] != '@'; });
    };
    if (id == "version")   return [] {                     // the selected files, or the one under the cursor
        std::vector<std::string> paths;
        for (GFile *f : active_panel().selected_files()) {
            if (char *p = g_file_get_path(f)) { paths.push_back(p); g_free(p); }
            g_object_unref(f);
        }
        if (paths.empty())
            if (GFile *f = active_panel().cursor_file()) {
                if (char *p = g_file_get_path(f)) { paths.push_back(p); g_free(p); }
                g_object_unref(f);
            }
        if (paths.empty()) fileops::show_message(active_panel().window(), "Version", "Select one or more files first.");
        else version::open(active_panel().window(), paths);
    };
    if (id == "quit")      return env.quit;
    if (id == "as_root")   return run_as_root;
    if (id == "terminal")  return [] { open_terminal(); };
    if (id == "terminal_root") return [] { open_terminal_root(); };
    if (id == "cmdline")   return [] { open_cmdline(); };
    if (id == "ssh")       return [] { sshwin::open(active_panel().window(), active_dir_path()); };
    if (id == "share_web") {                               // parameter: "8000", "8000 lan", "lan"
        int port = 0;
        std::sscanf(arg.c_str(), "%d", &port);
        bool lan = arg.find("lan") != std::string::npos;
        return [port, lan] {
            FilePanel &p = active_panel();
            char *dir = p.current_dir() ? g_file_get_path(p.current_dir()) : nullptr;
            if (!dir) {
                fileops::show_message(p.window(), "Share over the web", "Only a folder on this computer can be shared.");
                return;
            }
            webshare::open(p.window(), dir, port, lan);
            g_free(dir);
        };
    }
    if (id == "connect")   return [] { connections::open(active_panel().window(), connect_to); };   // the manager window
    if (id == "connections") return [] { connections::open(active_panel().window(), connect_to); };
    if (id == "preview")   return [] { toggle_preview(); };
    if (id == "batch_rename") return [] { open_batch_rename(); };
    if (id == "perms")     return [] { open_perms(); };
    if (id == "dirsize")   return [] { open_dirsize(); };
    if (id == "find")      return [] { open_find(); };
    if (id == "youtube")   return [] { open_youtube(); };
    if (id == "settings")  return [] { show_settings(); };
    if (id == "buttons_editor") {
        int w = 2100, h = 1310;                            // no size given: big enough for the whole bar and both forms
        std::sscanf(arg.c_str(), "%dx%d", &w, &h);
        return [w, h] { show_settings_page("buttons", w, h); };
    }
    if (id == "play_url")  return [] {
        fileops::prompt_text(active_panel().window(), "Play", "Web address (YouTube, a stream ...):", "",
                             [](const std::string &url) {
                                 if (url.rfind("http", 0) == 0) mpvview::open(active_panel().window(), url);
                                 else fileops::show_message(active_panel().window(), "Play", "Enter an address starting with http:// or https://");
                             });
    };
    if (id == "view")      return [] { open_in_textedit(false); };
    if (id == "markdown")  return [] { open_in_markdown(); };
    if (id == "html")      return [] { open_in_html(); };
    if (id == "lister_copy")      return [] { g_state.lister[1 - g_state.active]->copy_from(*g_state.lister[g_state.active]); refocus(); };
    if (id == "lister_copy_back") return [] { g_state.lister[g_state.active]->copy_from(*g_state.lister[1 - g_state.active]); refocus(); };
    if (id == "documentation") return [] { open_documentation(); };
    if (id == "welcome")   return [] { welcome::open(GTK_WINDOW(g_state.win), "", welcome_hooks()); };
    if (id == "shortcuts")     return [] { open_shortcuts(); };
    if (id == "palette")   return [] { open_palette(); };
    if (id == "edit")      return [] { open_in_textedit(true); };
    if (id == "image")     return [] { open_in_imageview(); };
    if (id == "play")      return [] { open_in_mpv(); };
    if (id == "switch_lister") return env.switch_lister;
    if (id == "tab_new")   return env.new_tab;
    if (id == "copy_as")   return env.copy_as;
    if (id == "move_as")   return env.move_as;
    if (id == "columns_fit")   return env.fit_columns;
    if (id == "columns_reset") return env.reset_columns;
    if (id == "tab_close") return env.close_tab;
    if (id == "tab_next")  return env.next_tab;
    if (id == "tab_prev")  return env.prev_tab;

    if (id == "copy_back") return [] { op_run(Kind::Copy, other_panel(), active_panel()); };
    if (id == "move_back") return [] { op_run(Kind::Move, other_panel(), active_panel()); };

    if (id == "up")           return [] { active_panel().go_up(); };
    if (id == "up_other")     return [] { other_panel().go_up(); };
    if (id == "hidden")       return [] { active_panel().toggle_hidden(); };
    if (id == "hidden_other") return [] { other_panel().toggle_hidden(); };
    if (id == "reload")       return [] { active_panel().reload(); };
    if (id == "reload_other") return [] { other_panel().reload(); };
    if (id == "enter_path")   return [] { active_panel().focus_path_entry(); };
    if (id == "mirror")       return [] { other_panel().set_directory(active_panel().current_dir()); };
    if (id == "mirror_back")  return [] { active_panel().set_directory(other_panel().current_dir()); };
    if (id == "swap")         return swap_directories;
    if (id == "select_all")          return [] { active_panel().select_all(); };
    if (id == "select_none")         return [] { active_panel().select_none(); };
    if (id == "select_invert")       return [] { active_panel().invert_selection(); };
    if (id == "select_all_other")    return [] { other_panel().select_all(); };
    if (id == "select_none_other")   return [] { other_panel().select_none(); };
    if (id == "select_invert_other") return [] { other_panel().invert_selection(); };
    if (id == "path_names")   return [] { toggle_path_names(); };
    if (id == "player_stop")  return [] { mpvview::control("stop"); };
    if (id == "bank_next")    return [] { if (g_state.bar) g_state.bar->next_bank(); };
    if (id == "bank_prev")    return [] { if (g_state.bar) g_state.bar->prev_bank(); };

    if (id == "goto" || id == "goto_other") {
        if (arg.empty()) { if (why) *why = "no directory given"; return {}; }
        bool other = id == "goto_other";
        return [arg, other] {
            std::string p = textutil::expand_home(arg);
            FilePanel &panel = other ? other_panel() : active_panel();
            // a local folder that is not there (a button set for another computer, a renamed folder): say so,
            // instead of showing an empty list of a folder that does not exist
            if (!p.empty() && p[0] == '/' && !g_file_test(p.c_str(), G_FILE_TEST_IS_DIR)) {
                bool file = g_file_test(p.c_str(), G_FILE_TEST_EXISTS);
                fileops::show_message(panel.window(), file ? "Not a folder" : "Folder not found",
                    std::string(file ? "This is a file, not a folder:\n\n" : "This folder does not exist:\n\n") + p +
                    "\n\nChange the path of the button: Settings → Disks and media (the path column), or the "
                    "button's editor (Settings → Buttons). Deleting ~/.config/opusfm/paths.conf brings back the path "
                    "column with your own folders (Documents, Downloads …).");
                return;
            }
            goto_path(panel, p.c_str());
        };
    }
    if (id == "shell") {
        if (arg.empty()) { if (why) *why = "no command given"; return {}; }
        auto run = shellcmd::shell_action(env, arg, g_state.terminal, why);
        if (!run || arg.find("/gvfs/cdda:") == std::string::npos) return run;
        // Convert Audio in an audio CD: the window of Copy (F5), so the songs get their names, tags and the cover
        return [run] {
            FilePanel &p = active_panel();
            char *d = !p.is_chat() && p.current_dir() ? g_file_get_path(p.current_dir()) : nullptr;
            bool cd = d && audiocd::is_cd(d);
            g_free(d);
            if (cd) op_run(fileops::Kind::Copy, p, other_panel());
            else run();
        };
    }
    if (id == "script_sudo")   // the selected file as root: sudo asks for the password in the terminal
        return shellcmd::shell_action(env, "tab: f={F}; set -- {Rs{Parameters for the script (empty = none):}{}}; "
                                      "if [ -x \"$f\" ]; then sudo \"$f\" \"$@\"; else sudo sh \"$f\" \"$@\"; fi",
                                      g_state.terminal, why);
    if (id == "script") {
        if (arg.empty()) {
            // no script given: the selected file (the cursor) is the script; it runs in a terminal in its folder
            // (its own interpreter by #! when it is executable, otherwise sh), the window waits for Enter
            return shellcmd::shell_action(env, "tab: f={F}; set -- {Rs{Parameters for the script (empty = none):}{}}; "
                                          "if [ -x \"$f\" ]; then \"$f\" \"$@\"; else sh \"$f\" \"$@\"; fi",
                                          g_state.terminal, why);
        }
        std::string cmd = "sh " + (arg.rfind("~/", 0) == 0 ? std::string(g_get_home_dir()) + arg.substr(1) : arg);
        return shellcmd::shell_action(env, cmd, g_state.terminal, why);
    }
    if (why) *why = "unknown function \"" + id + "\"";
    return {};
}

// ---- the button bars: imported / built-in set + the user's file (buttons.conf) ----

int bar_banks() { return g_state.buttons.owned ? g_state.buttons.banks : static_cast<int>(g_state.base_banks.size()); }
int bar_rows() { return g_state.buttons.owned ? g_state.buttons.rows : g_state.bar_rows; }
int bar_cols() { return g_state.buttons.owned ? g_state.buttons.cols : g_state.bar_cols; }
int path_rows() { return g_state.buttons.owned ? std::max(g_state.buttons.prows(), 1) : g_state.bar_rows; }
void rebuild_shortcuts();

const ButtonSpec *base_spec(int bank, int slot) {
    if (bank == bcfg::kPathBank)
        return slot >= 0 && slot < static_cast<int>(g_state.base_path.size()) ? &g_state.base_path[slot] : nullptr;
    if (bank >= 0 && bank < static_cast<int>(g_state.base_banks.size()) &&
        slot >= 0 && slot < static_cast<int>(g_state.base_banks[bank].size()))
        return &g_state.base_banks[bank][slot];
    return nullptr;
}

// A module (a special tab) into a new tab of the active lister, or (Settings, the default) its tab shown when it is
// open already, in either lister. `same`: the tab of the same module.
void open_module(const std::string &pk, const std::function<bool(const std::string &)> &same) {
    // Settings: always one tab only (its pages share their state), whatever the setting says
    if (g_state.buttons.module_single != "0" || pk == kSettingsPk) {
        for (int k = 0; k < 2; ++k) {
            int i = k == 0 ? g_state.active : 1 - g_state.active;   // the active lister first
            if (g_state.lister[i] && g_state.lister[i]->select_chat_tab(same)) {
                mark_active(g_state.lister[i].get());
                g_state.lister[i]->grab_list_focus();
                return;
            }
        }
    }
    g_state.lister[g_state.active]->new_tab();
    active_panel().open_chat(pk);
}

// The keys OpusFM gives some functions itself (rebuild_shortcuts / main): shown in the tooltips of the buttons.
const char *builtin_key_of(const std::string &id) {
    static const std::pair<const char *, const char *> keys[] = {
        {"copy", "F5"}, {"move", "F6"}, {"rename", "F2"}, {"mkdir", "F7"}, {"delete", "F8"}, {"trash", "Delete"},
        {"undo", "Ctrl+Z"}, {"settings", "Ctrl+,"}, {"documentation", "F1"}, {"shortcuts", "Ctrl+? / Ctrl+F1"},
        {"lister_copy", "Ctrl+Shift+D"}, {"batch_rename", "Shift+F6"}, {"find", "Ctrl+F"}, {"youtube", "Ctrl+Alt+Y"}, {"notes", "Ctrl+Alt+N"},
        {"perms", "Alt+Enter"}, {"preview", "Alt+P"}, {"terminal", "Ctrl+Shift+T"}, {"connections", "Ctrl+Shift+K"},
        {"cmdline", "Ctrl+Shift+C"}, {"tab_new", "Ctrl+T"}, {"tab_close", "Ctrl+W"}, {"tab_next", "Ctrl+PgDn"},
        {"tab_prev", "Ctrl+PgUp"}, {"hidden", "Ctrl+H"}, {"enter_path", "Ctrl+L"}, {"up", "Alt+Up"},
        {"switch_lister", "Tab"}, {"palette", "Ctrl+Shift+P"},
    };
    for (const auto &k : keys)
        if (id == k.first) return k.second;
    return nullptr;
}

// The button as imported / built in (the path column: bank == bcfg::kPathBank), with the user's
// changes on top. When buttons.conf owns the bar there is no base: everything comes from the file.
// What the lines of the palette that are no button function do (the disks, the servers): key → action.
std::map<std::string, std::function<void()>> g_palette_extra;

// The saved servers as lines of the palette (in the colours of the media buttons).
std::vector<cmdpalette::Item> palette_server_items(const std::vector<connections::Server> &servers) {
    std::vector<cmdpalette::Item> out;
    for (const connections::Server &s : servers) {
        cmdpalette::Item it;
        it.key = "server\t" + s.name;
        it.title = "Connect to " + s.name;
        it.detail = s.url;
        it.show_detail = true;
        it.group = "Servers";
        it.chip = s.name;
        it.chip_fg = g_state.buttons.media_fg.empty() ? "#ffffff" : g_state.buttons.media_fg;
        it.chip_bg = g_state.buttons.media_bg.empty() ? "#1a7f5a" : g_state.buttons.media_bg;
        std::string name = s.name;
        g_palette_extra[it.key] = [name] {
            connections::connect_saved(name, active_panel().window(),
                                       [](const std::string &url, const std::string &pw) { connect_to(url, pw); });
        };
        out.push_back(std::move(it));
    }
    return out;
}

// The command palette (Ctrl+Shift+P, function "palette"): every function without an argument, and every button whose
// function has one (the path buttons, own commands …), with the label and the colours of its button.
void open_palette() {
    if (!g_win_overlay) return;
    struct Btn { std::string label, fg, bg, accel; };
    std::map<std::string, Btn> buttons;                       // "id" or "id<TAB>arg" → the first button with it
    std::vector<std::pair<std::string, bcfg::Func>> with_arg; // the buttons' functions with an argument, in bar order
    for (const auto &[pos, o] : g_state.buttons.slots) {
        ButtonSpec spec = effective_spec(pos.first, pos.second);
        for (int side = 0; side < 2; ++side) {
            const bcfg::Side &sd = o.side[side];
            if (!sd.has_func || sd.func.empty() || sd.func.id == "base") continue;
            std::string key = sd.func.arg.empty() ? sd.func.id : sd.func.id + "\t" + sd.func.arg;
            if (buttons.count(key)) continue;
            Btn b;                                            // the right click: its own look, else the left one's
            b.label = side == 1 && !spec.right_label.empty() ? spec.right_label : spec.label;
            b.fg = side == 1 && !spec.right_fg.empty() ? spec.right_fg : spec.fg;
            b.bg = side == 1 && !spec.right_bg.empty() ? spec.right_bg : spec.bg;
            if (sd.has_key && !sd.key.empty()) b.accel = key_label(sd.key);
            buttons[key] = b;
            if (!sd.func.arg.empty() || sd.func.id == "shell" || sd.func.id == "script") with_arg.push_back({key, sd.func});
        }
    }
    cmdpalette::Host h;
    h.overlay = g_win_overlay;
    h.area = g_state.lister[g_state.active]->widget();
    h.chips = g_state.buttons.palette_chips != "0";
    h.grouped = g_state.buttons.palette_groups != "0";
    h.groups = {"Mounted disks", "Servers", "Folders", "Functions"};   // his order (2026-12-20: "13425")
    // the chips as big as a button of the bar: the widest one shown (the columns are equal; a split button's
    // parts are narrower)
    std::function<void(GtkWidget *)> measure = [&](GtkWidget *w) {
        for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c)) {
            if (!gtk_widget_get_mapped(c)) continue;
            if (GTK_IS_BUTTON(c)) {
                graphene_rect_t r;                     // the whole button (get_width() leaves its padding out)
                if (gtk_widget_compute_bounds(c, c, &r) && r.size.width > h.chip_w) {
                    h.chip_w = static_cast<int>(r.size.width + 0.5);
                    h.chip_h = static_cast<int>(r.size.height + 0.5);
                }
            } else {
                measure(c);
            }
        }
    };
    if (g_state.bar) measure(g_state.bar->widget());
    h.accent = g_state.buttons.ui_active.empty() ? "#3584e4" : g_state.buttons.ui_active;
    auto add = [&](const std::string &key, const std::string &title, const std::string &detail, const std::string &id) {
        cmdpalette::Item it;
        it.key = key;
        it.title = title;
        it.detail = detail;
        auto b = buttons.find(key);
        if (b != buttons.end()) {
            it.chip = b->second.label;
            it.chip_fg = b->second.fg;
            it.chip_bg = b->second.bg;
            it.accel = b->second.accel;
        }
        if (it.accel.empty() && key == id)            // the keys OpusFM gives it itself
            if (const char *k = builtin_key_of(id)) it.accel = k;
        it.show_detail = id == "goto" || id == "goto_other";   // the path of a folder; not the text of a command
        it.group = it.show_detail ? "Folders" : "Functions";
        h.items.push_back(std::move(it));
    };
    // a short name in the list (the titles are written for the button editor, they explain too much); the whole
    // title stays searchable and is the line's tooltip. A few names said by hand, the rest: the title up to " (",
    // and of "Name: what it does" only the name.
    static const std::map<std::string, const char *> short_name = {
        {"new_file_edit", "New file and edit"}, {"comment", "Edit comment"}, {"tags", "Edit music tags"},
        {"write_image", "Write disk image"}, {"compare", "Compare folders"}, {"view_grid", "List / grid of thumbnails"},
        {"path_names", "Path buttons: names / labels"}, {"torrents", "Torrents"}, {"github", "GitHub"},
        {"git_commit", "Git commit"}, {"git_log", "Git log"}, {"git_status", "Git status"}, {"git_diff", "Git diff"},
        {"git_publish", "Git publish"}, {"git_pull", "Git pull"}, {"git_push", "Git push"}, {"swap", "Swap panels"},
        {"view", "View"}, {"edit", "Edit"}, {"image", "Image viewer"}, {"terminal_root", "Terminal as root"},
        {"share_web", "Share over the web"},
    };
    for (const auto &c : kCommands) {
        std::string id = c.id;
        if (c.arg_label || id == "shell" || id == "script" || id == "palette") continue;
        std::string name = c.title;
        if (auto s = short_name.find(id); s != short_name.end()) name = s->second;
        else {
            if (size_t p = name.find(" ("); p != std::string::npos) name.resize(p);
            if (size_t p = name.find(": "); p != std::string::npos && p <= 24) name.resize(p);
        }
        add(id, name, c.title, id);
    }
    for (const auto &[key, f] : with_arg) {
        const Btn &b = buttons[key];
        const Cmd *c = find_cmd(f.id);
        std::string title;
        if (f.id == "goto" || f.id == "goto_other")           // a folder: "Go to Music" with its path on the right
            title = std::string(f.id == "goto" ? "Go to " : "Open in the other lister: ") + (b.label.empty() ? f.arg : b.label);
        else
            title = !b.label.empty() ? b.label : c ? c->title : f.id;
        add(key, title, f.arg, f.id);
    }
    // the mounted disks (as their buttons in the path column) and the saved servers: run by their own action
    g_palette_extra.clear();
    for (const ButtonSpec &m : media_specs()) {
        if (m.label.empty() || !m.on_left) continue;
        cmdpalette::Item it;
        std::string path = m.tooltip.substr(0, m.tooltip.find('\n'));
        bool mount = m.left_title.rfind("Mount ", 0) == 0;            // not mounted yet: a click mounts it
        it.key = "medium\t" + (mount ? m.left_title : path);
        it.title = mount ? m.left_title : "Open " + m.label;
        it.detail = mount ? "" : path;
        it.show_detail = true;
        it.group = "Mounted disks";
        it.chip = m.label;
        it.chip_fg = m.fg;
        it.chip_bg = m.bg;
        if (g_palette_extra.emplace(it.key, m.on_left).second) h.items.push_back(std::move(it));
    }
    for (auto &it : palette_server_items(connections::servers([] {   // the list came from the keyring later
             if (cmdpalette::is_open()) cmdpalette::add_items(palette_server_items(connections::servers({})));
         })))
        h.items.push_back(std::move(it));
    h.closed = [] { refocus(); };
    h.run = [](const std::string &key) {
        if (auto e = g_palette_extra.find(key); e != g_palette_extra.end()) { e->second(); return; }
        size_t tab = key.find('\t');
        bcfg::Func f{key.substr(0, tab), tab == std::string::npos ? "" : key.substr(tab + 1)};
        std::string why;
        if (auto act = make_action(f, &why)) act();
        else fileops::show_message(active_panel().window(), "Command palette", why.empty() ? "This function cannot be used here." : why);
    };
    cmdpalette::open(std::move(h));
}

ButtonSpec effective_spec(int bank, int slot) {
    ButtonSpec s;
    if (!g_state.buttons.owned)
        if (const ButtonSpec *b = base_spec(bank, slot)) s = *b;

    const bcfg::Override *o = g_state.buttons.find(bank, slot);
    if (!o) return s;

    const bcfg::Side &L = o->side[0], &R = o->side[1];
    if (L.has_label) s.label = L.label;
    if (L.has_fg) s.fg = L.fg;
    if (L.has_bg) s.bg = L.bg;
    if (bank == bcfg::kPathBank && !L.has_fg && !L.has_bg && L.has_func && L.func.id == "goto" && is_sysdir(L.func.arg)) {
        s.fg = g_state.buttons.sysdir_fg.empty() ? kSysdirFg : g_state.buttons.sysdir_fg;   // one look for /boot, /etc …
        s.bg = g_state.buttons.sysdir_bg.empty() ? kSysdirBg : g_state.buttons.sysdir_bg;
    }
    if (R.has_label) s.right_label = R.label;      // the right-click look; empty = same as the left
    if (R.has_fg) s.right_fg = R.fg;
    if (R.has_bg) s.right_bg = R.bg;

    // side 0 = left click, 1 = right click
    auto apply = [&](int side, const bcfg::Side &sd) {
        if (!sd.has_func) return;
        std::function<void()> &fn = side == 0 ? s.on_left : s.on_right;
        std::string &title = side == 0 ? s.left_title : s.right_title;
        const bcfg::Func &f = sd.func;
        if (f.empty()) { fn = nullptr; title.clear(); return; }

        if (f.id == "base") {                      // the function of a built-in button (arg "bank.slot")
            int bb = 0, bs = 0;
            if (std::sscanf(f.arg.c_str(), "%d.%d", &bb, &bs) == 2) {
                const ButtonSpec *src = base_spec(bb, bs);
                if (src) {
                    fn = side == 0 ? src->on_left : src->on_right;
                    title = side == 0 ? src->left_title : src->right_title;
                    if (side == 0 && src->css_class.size()) s.css_class = src->css_class;
                    if (title.empty() && side == 0) title = "(built-in function)";
                    if (title.empty() && side == 1 && fn) title = "(built-in function)";
                }
            }
            return;
        }

        std::string why;
        std::function<void()> act = make_action(f, &why);
        const Cmd *c = find_cmd(f.id);
        std::string t = c ? c->title : f.id;
        if (!f.arg.empty()) t += ": " + f.arg;
        if (!act) {
            t += "  (not usable: " + why + ")";
            std::string msg = t;
            act = [msg] { fileops::show_message(active_panel().window(), "Button", msg); };
        }
        fn = act;
        title = t;
        if (side == 0) s.css_class.clear();        // a replaced "unsupported" button is usable now
    };
    apply(0, L);
    apply(1, R);

    if (L.has_func || R.has_func) {
        s.tooltip = s.label;
        // the key of each side: the button's own shortcut, else the one OpusFM gives the function
        auto key_of = [](const bcfg::Side &sd) -> std::string {
            if (sd.has_key && !sd.key.empty()) return key_label(sd.key);
            const char *k = sd.has_func ? builtin_key_of(sd.func.id) : nullptr;
            return k ? k : "";
        };
        std::string kl = key_of(L), kr = key_of(R);
        if (!s.left_title.empty())  s.tooltip += "\nLeft click: " + s.left_title + (kl.empty() ? "" : "  [" + kl + "]");
        if (!s.right_title.empty()) s.tooltip += "\nRight click: " + s.right_title + (kr.empty() ? "" : "  [" + kr + "]");
    }
    return s;
}

// The file takes over the whole bar (size, every button, the path column). Functions of
// built-in buttons cannot be written to a file, so they are kept as "base bank.slot".
void make_owned() {
    bcfg::Config &c = g_state.buttons;
    if (c.owned) return;
    std::map<std::pair<int, int>, bcfg::Override> out;

    auto take = [&](int bank, int slot, const ButtonSpec *b) {
        bcfg::Override o;
        if (auto *old = c.find(bank, slot)) o = *old;
        if (b) {
            bcfg::Side &L = o.side[0], &R = o.side[1];
            if (!L.has_label && !b->label.empty()) { L.has_label = true; L.label = b->label; }
            if (!L.has_fg && !b->fg.empty()) { L.has_fg = true; L.fg = b->fg; }
            if (!L.has_bg && !b->bg.empty()) { L.has_bg = true; L.bg = b->bg; }
            if (!R.has_label && !b->right_label.empty()) { R.has_label = true; R.label = b->right_label; }
            if (!R.has_fg && !b->right_fg.empty()) { R.has_fg = true; R.fg = b->right_fg; }
            if (!R.has_bg && !b->right_bg.empty()) { R.has_bg = true; R.bg = b->right_bg; }
            std::string ref = std::to_string(bank) + "." + std::to_string(slot);
            if (!L.has_func && b->on_left) { L.has_func = true; L.func = {"base", ref}; }
            if (!R.has_func && b->on_right) { R.has_func = true; R.func = {"base", ref}; }
        }
        out[{bank, slot}] = o;
    };
    for (int b = 0; b < static_cast<int>(g_state.base_banks.size()); ++b)
        for (int s = 0; s < g_state.bar_rows * g_state.bar_cols; ++s)
            take(b, s, base_spec(b, s));
    int prow = std::max<int>(g_state.bar_rows, g_state.base_path.size());
    for (int s = 0; s < prow; ++s) take(bcfg::kPathBank, s, base_spec(bcfg::kPathBank, s));

    c.slots = std::move(out);
    c.owned = true;
    c.rows = g_state.bar_rows;
    c.path_rows = prow > g_state.bar_rows ? prow : 0;
    c.cols = g_state.bar_cols;
    c.banks = std::max<int>(1, g_state.base_banks.size());
}

std::string g_media_sig;

void media_check();

// Media that were unmounted from here stay in the column (dimmed) so that they can be mounted again:
// a mount that belongs to no volume (fstab) disappears from the monitor when it is unmounted.
struct KnownMedium { std::string label, path, dev; std::shared_ptr<GVolume> vol; };
std::vector<KnownMedium> g_known;

// The button text of a network connection: "sftp: name" with the name of the saved server (Connections),
// otherwise "sftp: host" (the address). "" for a local medium.
std::string network_label(GMount *m) {
    GFile *rt = m ? g_mount_get_root(m) : nullptr;
    if (!rt) return "";
    std::string out;
    if (g_file_has_uri_scheme(rt, "cdda")) {
        out = "CD Audio";
    } else if (!g_file_has_uri_scheme(rt, "file")) {
        char *uri = g_file_get_uri(rt);
        GUri *u = uri ? g_uri_parse(uri, G_URI_FLAGS_NONE, nullptr) : nullptr;
        if (u) {
            const char *sch = g_uri_get_scheme(u), *host = g_uri_get_host(u), *usr = g_uri_get_user(u);
            int port = g_uri_get_port(u);
            std::string name = connections::saved_name(sch ? sch : "", host ? host : "", port > 0 ? port : 0, usr ? usr : "");
            out = std::string(sch ? sch : "net") + ": " + (!name.empty() ? name : (host ? host : "?"));
            g_uri_unref(u);
        }
        g_free(uri);
    }
    g_object_unref(rt);
    return out;
}

std::string mount_root_path(GMount *m) {
    GFile *root = g_mount_get_root(m);
    char *p = g_file_get_path(root);
    std::string r = p ? p : "";
    g_free(p);
    g_object_unref(root);
    return r;
}

// The set of media as the column shows it: every volume (mounted or not) and the mounts that belong to none.
std::string media_signature() {
    std::string sig;
    GVolumeMonitor *vm = g_volume_monitor_get();
    GList *vols = g_volume_monitor_get_volumes(vm);
    for (GList *l = vols; l; l = l->next) {
        GVolume *v = G_VOLUME(l->data);
        char *name = g_volume_get_name(v);
        GMount *m = g_volume_get_mount(v);
        sig += std::string(name ? name : "?") + "|" + (m ? mount_root_path(m) : "-") + "\n";
        if (m) g_object_unref(m);
        g_free(name);
    }
    g_list_free_full(vols, g_object_unref);
    GList *mounts = g_volume_monitor_get_mounts(vm);
    for (GList *l = mounts; l; l = l->next) {
        if (g_mount_is_shadowed(G_MOUNT(l->data))) continue;      // an audio CD: its volume shows it already
        GVolume *v = g_mount_get_volume(G_MOUNT(l->data));
        if (v) { g_object_unref(v); continue; }
        sig += "mount|" + mount_root_path(G_MOUNT(l->data)) + "\n";
    }
    g_list_free_full(mounts, g_object_unref);
    g_object_unref(vm);
    for (const auto &k : g_known) sig += "known|" + k.path + "\n";
    return sig;
}

struct MountGo { bool other; };

void volume_mounted(GObject *src, GAsyncResult *res, gpointer data) {
    std::unique_ptr<MountGo> go(static_cast<MountGo *>(data));
    GError *err = nullptr;
    if (!g_volume_mount_finish(G_VOLUME(src), res, &err)) {
        if (err && !g_error_matches(err, G_IO_ERROR, G_IO_ERROR_FAILED_HANDLED))
            fileops::show_message(active_panel().window(), "Mount", err->message);
        g_clear_error(&err);
        return;
    }
    GMount *m = g_volume_get_mount(G_VOLUME(src));
    if (m) {
        std::string p = mount_root_path(m);
        g_object_unref(m);
        if (!p.empty()) {
            FilePanel &panel = go->other ? other_panel() : active_panel();
            char *cur = panel.current_dir() ? g_file_get_path(panel.current_dir()) : nullptr;
            bool there = cur && p == cur && !panel.is_chat();
            g_free(cur);
            if (there) panel.reload();                   // stood in it already (empty until now)
            else goto_path(panel, p.c_str());
        }
    }
    media_check();
}

// Mounts the volume (asks for a password if needed), then shows its contents.
void mount_and_go(const std::shared_ptr<GVolume> &vol, bool other) {
    GMountOperation *op = gtk_mount_operation_new(GTK_WINDOW(g_state.win));
    g_volume_mount(vol.get(), G_MOUNT_MOUNT_NONE, op, nullptr, volume_mounted, new MountGo{other});
    g_object_unref(op);
}

void unmounted_cb(GObject *src, GAsyncResult *res, gpointer) {
    GError *err = nullptr;
    if (!g_mount_unmount_with_operation_finish(G_MOUNT(src), res, &err)) {
        if (err && !g_error_matches(err, G_IO_ERROR, G_IO_ERROR_FAILED_HANDLED))
            fileops::show_message(active_panel().window(), "Unmount", err->message);
        g_clear_error(&err);
    }
    media_check();
}

// A panel that shows something inside the medium would keep it busy: send it home first.
void leave_mount(FilePanel &p, const std::string &mp) {
    char *cur = g_file_get_path(p.current_dir());
    std::string c = cur ? cur : "";
    g_free(cur);
    if (!mp.empty() && (c == mp || c.compare(0, mp.size() + 1, mp + "/") == 0)) goto_path(p, g_get_home_dir());
}

void unmount_medium(const std::shared_ptr<GMount> &mount) {
    std::string mp = mount_root_path(mount.get());
    if (!mp.empty() && connections::is_cifs(mp)) {      // SMB mounted by the kernel: umount (sudo -A unless fstab allows it)
        for (auto &l : g_state.lister)
            if (l) leave_mount(l->current(), mp);
        connections::cifs_unmount(mp, GTK_WINDOW(g_state.win), [] {});
        return;
    }
    // A network connection (sftp, ftp, smb, dav…): right click disconnects it for good (forced, so a dead connection
    // goes too) and the button disappears; the connection itself stays in the Connection manager.
    bool remote = false;
    {
        GFile *root = g_mount_get_root(mount.get());
        remote = root && !g_file_has_uri_scheme(root, "file");
        g_clear_object(&root);
    }
    if (remote) {
        // Every tab on that server goes (not only the shown one): a tab left there would still look connected.
        // The only tab of a lister cannot be closed: it goes home.
        GFile *root = g_mount_get_root(mount.get());
        auto inside = [&](GFile *dir) {
            if (g_file_equal(dir, root) || g_file_has_prefix(dir, root)) return true;
            char *cur = g_file_get_path(dir);             // the same server through the gvfs FUSE folder
            std::string c = cur ? cur : "";
            g_free(cur);
            return !mp.empty() && (c == mp || c.compare(0, mp.size() + 1, mp + "/") == 0);
        };
        for (auto &l : g_state.lister) {
            if (!l) continue;
            for (FilePanel *p : l->dir_tabs(inside)) {
                if (l->tab_count() > 1) l->close_tab_of(p);
                else goto_path(*p, g_get_home_dir());
            }
        }
        g_object_unref(root);
        GMountOperation *op = gtk_mount_operation_new(GTK_WINDOW(g_state.win));
        g_mount_unmount_with_operation(mount.get(), G_MOUNT_UNMOUNT_FORCE, op, nullptr, unmounted_cb, nullptr);
        g_object_unref(op);
        return;
    }
    {   // remember it: it is offered for mounting again when it is gone
        KnownMedium k;
        gchar *base = g_path_get_basename(mp.c_str());
        k.label = (*base && std::string(base) != "/") ? base : "";
        g_free(base);
        std::string net = network_label(mount.get());
        if (!net.empty()) k.label = net;
        if (k.label.empty()) {
            char *n = g_mount_get_name(mount.get());
            k.label = n ? n : "?";
            g_free(n);
        }
        if (glong lim = net.empty() ? 10 : 20; g_utf8_strlen(k.label.c_str(), -1) > lim) {   // by letters, not bytes (č, ř …)
            gchar *cut = g_utf8_substring(k.label.c_str(), 0, lim);
            k.label = cut;
            g_free(cut);
        }
        k.path = mp;
        {   // the device behind the mount point, from /proc/mounts (for udisksctl)
            gchar *txt = nullptr;
            if (g_file_get_contents("/proc/mounts", &txt, nullptr, nullptr)) {
                std::istringstream is(txt);
                std::string line;
                while (std::getline(is, line)) {
                    std::istringstream ls(line);
                    std::string dev, dir;
                    ls >> dev >> dir;
                    // mount points with a space are written as \040
                    size_t p;
                    while ((p = dir.find("\\040")) != std::string::npos) dir.replace(p, 4, " ");
                    if (dir == mp && dev.rfind("/dev/", 0) == 0) { k.dev = dev; break; }
                }
                g_free(txt);
            }
        }
        if (GVolume *v = g_mount_get_volume(mount.get())) k.vol.reset(v, g_object_unref);
        g_known.erase(std::remove_if(g_known.begin(), g_known.end(), [&](const KnownMedium &o) { return o.path == mp; }), g_known.end());
        if (!mp.empty()) g_known.push_back(k);
    }
    for (auto &l : g_state.lister)
        if (l) leave_mount(l->current(), mp);
    GMountOperation *op = gtk_mount_operation_new(GTK_WINDOW(g_state.win));
    g_mount_unmount_with_operation(mount.get(), G_MOUNT_UNMOUNT_NONE, op, nullptr, unmounted_cb, nullptr);
    g_object_unref(op);
}

// Mounts an fstab entry by its directory (`mount DIR`); the error text of mount is shown if it fails.
void mount_path(const std::string &path, const std::string &dev = "") {
    // Without the gvfs volume monitor a volume cannot be mounted through GIO: udisks does it directly.
    std::vector<const char *> av;
    if (dev.empty()) av = {"mount", path.c_str(), nullptr};
    else av = {"udisksctl", "mount", "-b", dev.c_str(), nullptr};
    const char **argv = av.data();
    gchar *err_out = nullptr;
    gint status = 0;
    GError *err = nullptr;
    if (!g_spawn_sync(nullptr, const_cast<gchar **>(argv), nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr,
                      &err_out, &status, &err)) {
        fileops::show_message(active_panel().window(), "Mount", err ? err->message : "cannot start mount");
        g_clear_error(&err);
    } else if (!g_spawn_check_wait_status(status, nullptr)) {
        std::string t = err_out && *err_out ? err_out : "mount failed (is there an entry with the option 'user' for it in /etc/fstab?)";
        fileops::show_message(active_panel().window(), "Mount", t);
    }
    g_free(err_out);
    media_check();
}

void forget_medium(const std::string &path) {
    g_known.erase(std::remove_if(g_known.begin(), g_known.end(), [&](const KnownMedium &o) { return o.path == path; }), g_known.end());
    rebuild_bar();
}

// The symbolic icon of a medium (g_icon_to_string): a server by the kind of its address, otherwise the icon GIO gives
// the drive (USB stick, CD / DVD, disk, card …).
std::string icon_string(GIcon *gi) {
    std::string s;
    if (gi) {
        if (gchar *t = g_icon_to_string(gi)) { s = t; g_free(t); }
    }
    return s;
}

// The icon of the system (theme) → the own Tabler icon of OpusFM (one look whatever the icon theme is).
std::string own_icon(const std::string &sys) {
    auto has = [&](const char *w) { return sys.find(w) != std::string::npos; };
    if (has("usb")) return "opusfm-usb-symbolic";
    if (has("optical") || has("cdrom") || has("disc") || has("dvd")) return "opusfm-disc-symbolic";
    if (has("flash") || has("sdcard") || has("sd-card") || has("memory")) return "opusfm-sd-card-symbolic";
    if (has("network-server")) return "opusfm-server-symbolic";
    if (has("network-workgroup")) return "opusfm-network-symbolic";
    if (has("folder-remote")) return "opusfm-cloud-symbolic";
    if (has("folder")) return "opusfm-folder-symbolic";
    return "opusfm-harddisk-symbolic";
}

std::string mount_icon(GMount *m) {
    if (!m) return "opusfm-harddisk-symbolic";
    GFile *root = g_mount_get_root(m);
    gchar *scheme = root ? g_file_get_uri_scheme(root) : nullptr;
    std::string sc = scheme ? scheme : "";
    g_free(scheme);
    if (root) g_object_unref(root);
    if (sc == "cdda") return "opusfm-disc-symbolic";
    if (sc == "sftp" || sc == "ssh") return "opusfm-server-symbolic";
    if (sc == "ftp" || sc == "ftps") return "opusfm-cloud-symbolic";
    if (sc == "smb") return "opusfm-network-symbolic";
    if (sc == "dav" || sc == "davs") return "opusfm-cloud-symbolic";
    GIcon *gi = g_mount_get_symbolic_icon(m);
    std::string s = icon_string(gi);
    if (gi) g_object_unref(gi);
    return own_icon(s);
}

// Removable media and other volumes: a mounted one goes to its directory, one that is not mounted yet
// is mounted by a click. Mounts that belong to no volume (network, fstab) follow.
std::vector<ButtonSpec> media_specs() {
    std::vector<ButtonSpec> out;
    std::string fg = g_state.buttons.media_fg.empty() ? "#ffffff" : g_state.buttons.media_fg;
    std::string bg = g_state.buttons.media_bg.empty() ? "#1a7f5a" : g_state.buttons.media_bg;

    std::set<std::string> shown_paths, shown_labels;
    auto add_dir = [&](const std::string &path, const std::string &name, GMount *mount) {
        gchar *base = g_path_get_basename(path.c_str());
        ButtonSpec b;
        if (path == "/") b.label = "/";
        else if (*base && std::string(base) != "/") b.label = base;
        else b.label = name;
        g_free(base);
        std::string net = network_label(mount);          // "sftp: server" instead of "sftp:host=…"
        if (net.empty() && connections::is_cifs(path)) {  // an SMB share mounted with CIFS
            gchar *bn = g_path_get_basename(path.c_str());
            net = std::string("cifs: ") + bn;
            g_free(bn);
        }
        if (!net.empty()) b.label = net;
        if (glong lim = net.empty() ? 10 : 20; g_utf8_strlen(b.label.c_str(), -1) > lim) {   // by letters, not bytes (č, ř …)
            gchar *cut = g_utf8_substring(b.label.c_str(), 0, lim);
            b.label = cut;
            g_free(cut);
        }
        shown_paths.insert(path);
        shown_labels.insert(b.label);
        std::string why;
        std::shared_ptr<GMount> mp(static_cast<GMount *>(g_object_ref(mount)), g_object_unref);
        // One plain button: a left click opens the medium, a right click unmounts it (the unmounted media are dimmed).
        auto go = make_action(bcfg::Func{"goto", path}, &why);
        b.on_left = [go] { if (go) { PlaceTab t(2); go(); } };   // its own tab, one per disk / connection
        b.on_right = [mp] { unmount_medium(mp); };
        b.left_title = "Open " + path;                   // no right_title: no folded corner on the disks
        {
            GFile *rt = g_mount_get_root(mount);
            bool net = rt && !g_file_has_uri_scheme(rt, "file");
            g_clear_object(&rt);
            b.tooltip = path + (net ? "\nLeft click: open, right click: disconnect" : "\nLeft click: open, right click: unmount");
        }
        b.fg = fg;
        b.bg = bg;
        b.icon = mount_icon(mount);
        out.push_back(b);
    };

    GVolumeMonitor *vm = g_volume_monitor_get();
    GList *vols = g_volume_monitor_get_volumes(vm);
    for (GList *l = vols; l; l = l->next) {
        GVolume *v = G_VOLUME(l->data);
        char *name = g_volume_get_name(v);
        std::string nm = name ? name : "?";
        g_free(name);
        GMount *m = g_volume_get_mount(v);
        if (m) {
            std::string p = mount_root_path(m);
            dlog("media: %s (%s)", nm.c_str(), p.c_str());
            if (!p.empty()) add_dir(p, nm, m);
            g_object_unref(m);
        } else if (g_volume_can_mount(v)) {
            dlog("media: %s (not mounted)", nm.c_str());
            ButtonSpec b;
            if (GFile *ar = g_volume_get_activation_root(v)) {
                if (g_file_has_uri_scheme(ar, "cdda")) nm = "CD Audio";
                g_object_unref(ar);
            }
            b.label = nm;
            if (g_utf8_strlen(nm.c_str(), -1) > 10) {
                gchar *cut = g_utf8_substring(nm.c_str(), 0, 10);
                b.label = cut;
                g_free(cut);
            }
            shown_labels.insert(b.label);
            std::shared_ptr<GVolume> vp(static_cast<GVolume *>(g_object_ref(v)), g_object_unref);
            b.on_left = [vp] { mount_and_go(vp, false); };
            b.left_title = "Mount " + nm;
            b.tooltip = "Not mounted: click to mount " + nm;
            {
                GIcon *gi = g_volume_get_symbolic_icon(v);
                b.icon = own_icon(icon_string(gi));
                if (gi) g_object_unref(gi);
            }
            b.fg = fg;
            b.bg = "alpha(" + bg + ", 0.45)";
            out.push_back(b);
        }
    }
    g_list_free_full(vols, g_object_unref);

    GList *mounts = g_volume_monitor_get_mounts(vm);
    for (GList *l = mounts; l; l = l->next) {
        if (g_mount_is_shadowed(G_MOUNT(l->data))) continue;      // an audio CD: its volume shows it already
        GVolume *v = g_mount_get_volume(G_MOUNT(l->data));
        if (v) { g_object_unref(v); continue; }
        std::string p = mount_root_path(G_MOUNT(l->data));
        char *name = g_mount_get_name(G_MOUNT(l->data));
        dlog("media: mount %s", p.c_str());
        if (!p.empty() && !shown_paths.count(p)) add_dir(p, name ? name : "?", G_MOUNT(l->data));
        g_free(name);
    }
    g_list_free_full(mounts, g_object_unref);
    g_object_unref(vm);

    // The media unmounted from here: dimmed, a click mounts them again, a right click forgets them.
    for (auto it = g_known.begin(); it != g_known.end();) {
        if (shown_paths.count(it->path)) { it = g_known.erase(it); continue; }    // mounted again
        if (shown_labels.count(it->label)) { ++it; continue; }                      // its volume has a button of its own
        KnownMedium k = *it;
        ButtonSpec b;
        b.label = k.label;
        b.on_left = [k] {
            if (k.vol && g_volume_can_mount(k.vol.get())) mount_and_go(k.vol, false);
            else mount_path(k.path, k.dev);
        };
        b.on_right = [k] { forget_medium(k.path); };
        b.left_title = "Mount " + k.path;
        b.right_title = "Forget this medium";
        b.tooltip = k.path + "\nNot mounted. Left click: mount, right click: forget";
        b.icon = "opusfm-harddisk-symbolic";
        b.fg = fg;
        b.bg = "alpha(" + bg + ", 0.45)";
        out.push_back(b);
        ++it;
    }
    return out;
}

int g_path_scroll_rows = 1;      // rows of the path / disks column (the wheel scrolls it by whole buttons)
int g_path_top_row = 0;          // the button at the top of that column (kept when the buttons change height)

// Path buttons: the folders' own names <-> their labels (the function path_names, the middle button on the column)
void rebuild_bar();
void toggle_path_names() {
    g_state.buttons.path_names = g_state.buttons.path_names == "1" ? "" : "1";
    std::string err;
    bcfg::save(g_state.buttons, &err);
    // the bar is built again after the click (the clicked button itself goes away)
    g_idle_add_once([](gpointer) { rebuild_bar(); }, nullptr);
}

// The name of a folder as it is on the disk ("~/Documents" -> "Documents", "~" -> the name of the home folder,
// "/" stays "/"), for the path buttons (Settings: folder names in place of the labels).
std::string folder_name(const std::string &arg) {
    std::string p = arg;
    if (p == "~" || p.rfind("~/", 0) == 0) p = g_get_home_dir() + p.substr(1);
    while (p.size() > 1 && p.back() == '/') p.pop_back();
    if (p == "/") return p;
    gchar *b = g_path_get_basename(p.c_str());
    std::string n = b ? b : p;
    g_free(b);
    return n;
}

void rebuild_bar() {
    dlog("rebuild_bar");
    if (!g_state.bar) return;
    int cur = g_state.bar->current_bank();
    int rows = bar_rows(), cols = bar_cols(), banks = bar_banks();

    g_state.bar->clear();
    g_state.bar->set_size(rows, cols);
    for (int b = 0; b < banks; ++b) {
        std::vector<ButtonSpec> specs;
        for (int s = 0; s < rows * cols; ++s) specs.push_back(effective_spec(b, s));
        g_state.bar->add_bank(specs);
    }
    g_state.bar->show_bank(std::min(cur, std::max(0, banks - 1)));

    if (g_state.path_bar) {
        g_state.path_bar->clear();
        int prow = path_rows();
        std::vector<ButtonSpec> specs;
        for (int s = 0; s < prow; ++s) {
            ButtonSpec sp = effective_spec(bcfg::kPathBank, s);
            if (g_state.buttons.path_names == "1") {         // the folder's own name in place of the label
                const bcfg::Override *o = g_state.buttons.find(bcfg::kPathBank, s);
                if (o && o->side[0].has_func && o->side[0].func.id == "goto" && !o->side[0].func.arg.empty())
                    sp.label = folder_name(o->side[0].func.arg);
            }
            if (g_state.buttons.path_icon_dir == "1") {      // a folder icon on the directory buttons
                const bcfg::Override *o = g_state.buttons.find(bcfg::kPathBank, s);
                if (o && o->side[0].has_func && o->side[0].func.id == "goto") sp.icon = "opusfm-folder-symbolic";
            }
            if (!sp.label.empty() && sp.on_left) {
                // One button: the left click goes to the left lister, the right click to the right one
                // (its function, e.g. "goto /etc", runs on the lister that was meant).
                // The folder opens in a tab of its own, or the tab that shows it already is selected.
                std::function<void()> fn = sp.on_left;
                auto in = [fn](int i) -> std::function<void()> {
                    return [fn, i] { mark_active(g_state.lister[i].get()); PlaceTab t(1); fn(); };
                };
                bool both = g_state.buttons.path_click != "active";   // Settings: "Right click opens in the right lister"
                sp.on_left = both ? in(0) : std::function<void()>([fn] { PlaceTab t(1); fn(); });
                sp.on_right = both ? in(1) : std::function<void()>();
                sp.right_title.clear();                    // no folded corner on the path buttons
                sp.right_label.clear();
                sp.tooltip = both ? "Left click: left lister   Right click: right lister" : "Click: the active lister";
                if (g_state.buttons.path_arrows != "0") {  // [▌][name][▐]: the lister icons open in their lister
                    sp.arrows = true;
                    sp.on_arrow_left = in(0);
                    sp.on_arrow_right = in(1);
                }
            }
            specs.push_back(sp);
        }
        // The mounted media come first, then the path buttons: one column.
        std::vector<ButtonSpec> media = media_specs();
        if (g_state.buttons.path_icon_dev != "1")         // the icons of the devices only when wanted
            for (ButtonSpec &b : media) b.icon.clear();
        specs.insert(specs.begin(), media.begin(), media.end());
        // Same number of rows as the main bar (empty cells), so both columns have equally high buttons.
        prow = std::max<int>({prow, static_cast<int>(specs.size()), rows});
        g_path_scroll_rows = prow;
        g_state.path_bar->set_size(prow, 1);
        g_state.path_bar->add_bank(specs);
    }

    if (g_state.media_scroll) gtk_widget_set_visible(g_state.media_scroll, FALSE);   // the media live in the path column now
    rebuild_shortcuts();
    tray::menu_changed();                            // Places / Disks in the tray menu
}

// ---- bottom bar: bank, date and time, free disk space, RAM. Clicking it switches the banks. ----

std::string memory_text() {
    gchar *data = nullptr;
    gsize len = 0;
    if (!g_file_get_contents("/proc/meminfo", &data, &len, nullptr)) return "";
    long total = 0, avail = 0;
    std::sscanf(std::strstr(data, "MemTotal:") ? std::strstr(data, "MemTotal:") : "", "MemTotal: %ld", &total);
    std::sscanf(std::strstr(data, "MemAvailable:") ? std::strstr(data, "MemAvailable:") : "", "MemAvailable: %ld", &avail);
    g_free(data);
    if (total <= 0) return "";
    char *used = fmt_size(static_cast<guint64>(total - avail) * 1024);
    char *all = fmt_size(static_cast<guint64>(total) * 1024);
    std::string s = std::string("RAM ") + used + " / " + all;
    g_free(used);
    g_free(all);
    return s;
}

std::string cpu_text() {
    // CPU usage since the previous call (/proc/stat) plus the 1-minute load average.
    static unsigned long long prev_total = 0, prev_idle = 0;
    static std::string last;                 // asked again too soon (the bar redrawn twice): the last number stays
    static gint64 last_at = 0;
    gchar *data = nullptr;
    gsize len = 0;
    std::string s;
    if (g_file_get_contents("/proc/stat", &data, &len, nullptr)) {
        unsigned long long v[8] = {0, 0, 0, 0, 0, 0, 0, 0};
        if (std::sscanf(data, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
                        &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]) >= 4) {
            unsigned long long total = 0;
            for (unsigned long long x : v) total += x;
            unsigned long long idle = v[3] + v[4];
            gint64 now = g_get_monotonic_time();
            if (!last.empty() && now - last_at < G_USEC_PER_SEC / 2) {
                s = last;                            // too short to measure: keep the numbers of the last second
            } else {
                if (prev_total && total > prev_total) {
                    double pct = 100.0 * (1.0 - double(idle - prev_idle) / double(total - prev_total));
                    char buf[32];
                    std::snprintf(buf, sizeof buf, "CPU %.0f %%", pct < 0 ? 0 : pct);
                    s = last = buf;
                    last_at = now;
                } else s = "CPU ...";
                prev_total = total;
                prev_idle = idle;
            }
        }
        g_free(data);
    }
    if (g_file_get_contents("/proc/loadavg", &data, &len, nullptr)) {
        double l1 = 0;
        if (std::sscanf(data, "%lf", &l1) == 1) {
            char buf[32];
            std::snprintf(buf, sizeof buf, "load %.2f", l1);
            s += (s.empty() ? "" : "  ") + std::string(buf);
        }
        g_free(data);
    }
    return s;
}

std::string kernel_text() {
    struct utsname u;
    if (uname(&u) != 0) return "";
    return std::string("Kernel ") + u.release;
}

// The free space of the active folder's disk for the bottom bar. Asked in the background (the bar is drawn every
// second): a disk that does not answer (a hanging USB stick, a dead FTP behind GVfs FUSE) blocked the whole window in
// the kernel, past any kill. Now only that question waits, no second one is sent meanwhile, and the bar shows the
// numbers only when they belong to the folder shown.
struct DiskAsk { std::string text, text_for, asking_for; bool busy = false; gint64 at = 0; };
DiskAsk g_disk;

std::string disk_text() {
    if (!g_state.lister[0] || !g_state.lister[1]) return "";
    GFile *dir = active_panel().current_dir();
    if (!dir) return "";
    gchar *uri = g_file_get_uri(dir);
    std::string key = uri ? uri : "";
    g_free(uri);
    gint64 now = g_get_monotonic_time();
    if (!g_disk.busy && (key != g_disk.asking_for || now - g_disk.at > 3 * G_USEC_PER_SEC)) {
        g_disk.busy = true;
        g_disk.asking_for = key;
        g_disk.at = now;
        g_file_query_filesystem_info_async(dir, "filesystem::free,filesystem::size", G_PRIORITY_LOW, nullptr,
            [](GObject *src, GAsyncResult *res, gpointer) {
            g_disk.busy = false;
            g_disk.text_for = g_disk.asking_for;
            g_disk.text.clear();
            if (GFileInfo *fi = g_file_query_filesystem_info_finish(G_FILE(src), res, nullptr)) {
                char *free_s = fmt_size(g_file_info_get_attribute_uint64(fi, "filesystem::free"));
                char *size_s = fmt_size(g_file_info_get_attribute_uint64(fi, "filesystem::size"));
                g_disk.text = std::string("Disk ") + free_s + " free of " + size_s;
                g_free(free_s);
                g_free(size_s);
                g_object_unref(fi);
            }
        }, nullptr);
    }
    if (g_disk.text_for == key) return g_disk.text;
    // Another folder is being asked about: the last numbers stay for a moment (otherwise they vanish for up to a
    // second at every change of folder or tab); a disk that does not answer still loses them after 1.5 s.
    if (g_disk.busy && g_disk.asking_for == key && now - g_disk.at < 3 * G_USEC_PER_SEC / 2) return g_disk.text;
    return "";
}

void update_status_bar() {
    if (!g_state.status_label) return;
    std::vector<std::string> parts;
    if (!g_state.running.empty()) {                      // commands started from buttons that are still running
        std::string r = "Running: ";
        for (size_t i = 0; i < g_state.running.size(); ++i) r += (i ? ", " : "") + g_state.running[i];
        parts.push_back(r);
    }
    if (g_state.saved.show_clock) {
        GDateTime *dt = g_date_time_new_now_local();
        char *day = g_date_time_format(dt, "%a");                  // the day in capitals: ÚT, not út
        char *dayup = g_utf8_strup(day ? day : "", -1);
        char *s = g_date_time_format(dt, "%d.%m.%Y  %H:%M:%S");
        parts.push_back(std::string(dayup) + " " + (s ? s : ""));
        g_free(s);
        g_free(dayup);
        g_free(day);
        g_date_time_unref(dt);
    }
    if (g_state.saved.show_disk) { std::string d = disk_text(); if (!d.empty()) parts.push_back(d); }
    if (g_state.saved.show_ram) { std::string r = memory_text(); if (!r.empty()) parts.push_back(r); }
    if (g_state.saved.show_cpu) { std::string c = cpu_text(); if (!c.empty()) parts.push_back(c); }
    if (g_state.saved.show_kernel) { std::string k = kernel_text(); if (!k.empty()) parts.push_back(k); }

    std::string text;
    for (size_t i = 0; i < parts.size(); ++i) text += (i ? "      |      " : "") + parts[i];
    gtk_label_set_text(GTK_LABEL(g_state.status_label), text.c_str());
}

GtkWidget *build_buttons_page(std::function<void()> popout) {
    buttoned::Host h;
    h.popout = std::move(popout);
    h.banks = bar_banks;
    h.rows = bar_rows;
    h.cols = bar_cols;
    h.base = [](int bank, int slot) {
        if (g_state.buttons.owned) return ButtonSpec{};
        const ButtonSpec *b = base_spec(bank, slot);
        return b ? *b : ButtonSpec{};
    };
    h.effective = effective_spec;
    // "shell" and "script" have their own function types in the editor
    // sorted by group, then alphabetically by title (the editor shows a heading over each group)
    std::vector<std::pair<int, const Cmd *>> sorted;
    for (const auto &c : kCommands) {
        std::string id = c.id;
        if (id != "shell" && id != "script") sorted.push_back({cmd_group(id), &c});
    }
    std::stable_sort(sorted.begin(), sorted.end(), [](const auto &a, const auto &b) {
        if (a.first != b.first) return a.first < b.first;
        return g_utf8_collate(a.second->title, b.second->title) < 0;
    });
    for (const auto &[g, c] : sorted)
        h.commands.push_back({c->id, c->title, c->arg_label ? c->arg_label : "", kCmdGroups[g]});
    h.config = &g_state.buttons;
    h.make_owned = make_owned;
    h.apply = [](std::string *err) {
        bool ok = bcfg::save(g_state.buttons, err);
        rebuild_bar();
        apply_ui_css();                          // a button set may bring its fonts
        refresh_font_rows();
        return ok;
    };
    h.close = [] { close_settings_page(); };
    return buttoned::build(h);
}

GtkWidget *build_filetypes_page() {
    ftedit::Host h;
    h.rules = &g_state.rules;
    h.apply = [](std::string *err) {
        bool ok = ftypes::save(g_state.rules, err);
        FilePanel::apply_file_rules(g_state.rules);
        for (auto &l : g_state.lister)
            if (l) l->reload_all();
        return ok;
    };
    h.close = [] { close_settings_page(); };
    GtkWidget *editor = ftedit::build(h);

    // Above the rules (they are for OpusFM itself): which files other programs open in OpusFM, without asking.
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *sys = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    gtk_widget_set_margin_start(sys, 16);
    gtk_widget_set_margin_end(sys, 16);
    gtk_widget_set_margin_top(sys, 10);
    gtk_widget_set_margin_bottom(sys, 4);
    GtkWidget *lab = gtk_label_new("Other programs open in OpusFM:");
    gtk_widget_set_tooltip_text(lab, "Files opened from Firefox, Tox … or the \"Open with\" window of the desktop go "
                                     "straight to the viewer of OpusFM, without asking. Only for you; unticked, "
                                     "what the system had before applies again.");
    gtk_box_append(GTK_BOX(sys), lab);
    static GtkWidget *sys_status = nullptr;
    sys_status = gtk_label_new("");
    struct Item { const char *text; ViewerGroup g; };
    for (Item it : {Item{"Pictures", ViewerGroup::Pictures}, Item{"Markdown", ViewerGroup::Markdown},
                    Item{"Text files", ViewerGroup::Text}}) {
        ViewerGroup g = it.g;
        gtk_box_append(GTK_BOX(sys), check(it.text, viewer_is_ours(g), [g](bool on) {
            std::string err;
            bool ok = set_viewer_handler(g, on, &err);
            if (sys_status) gtk_label_set_text(GTK_LABEL(sys_status), ok ? "" : ("Cannot change ~/.config/mimeapps.list: " + err).c_str());
        }));
    }
    gtk_box_append(GTK_BOX(sys), sys_status);
    gtk_box_append(GTK_BOX(box), sys);
    gtk_widget_set_vexpand(editor, TRUE);
    gtk_box_append(GTK_BOX(box), editor);
    return box;
}


using Fn = std::function<void()>;

// ---- the keys pressed, shown (Settings → General → Window → Show the keys pressed): a small sign at the bottom
// of the window for a moment, "Ctrl+T  New tab", as in screencasts; to learn the keys. Only shortcuts that did
// something, never plain typing.
GtkWidget *g_key_sign = nullptr, *g_key_sign_key = nullptr, *g_key_sign_what = nullptr;
guint g_key_sign_timer = 0;

void show_key_sign(const std::string &keys, const std::string &what) {
    if (g_state.buttons.show_keys.empty() || !g_key_sign) return;   // "1", or "2" = also the cursor moves
    gtk_label_set_text(GTK_LABEL(g_key_sign_key), keys.c_str());
    gtk_label_set_text(GTK_LABEL(g_key_sign_what), what.c_str());
    gtk_widget_set_visible(g_key_sign_what, !what.empty());
    // Just above the buttons (and the docked player when it sits above them), not over them: lost among the
    // buttons there. 80 px (~2 cm) over their top edge.
    if (GtkWidget *ov = gtk_widget_get_parent(g_key_sign)) {
        float top = -1;
        for (GtkWidget *w : {g_dock_place.bottom, g_dock_place.host}) {
            graphene_point_t o = GRAPHENE_POINT_INIT(0, 0), p;
            if (w && gtk_widget_get_mapped(w) && gtk_widget_compute_point(w, ov, &o, &p))
                top = top < 0 ? p.y : std::min(top, p.y);
        }
        int h = gtk_widget_get_height(ov);
        gtk_widget_set_margin_bottom(g_key_sign, top > 0 && top < h ? int(h - top) + 80 : 120);
    }
    gtk_revealer_set_reveal_child(GTK_REVEALER(g_key_sign), TRUE);
    if (g_key_sign_timer) g_source_remove(g_key_sign_timer);
    g_key_sign_timer = g_timeout_add(1600, [](gpointer) -> gboolean {
        g_key_sign_timer = 0;
        if (g_key_sign) gtk_revealer_set_reveal_child(GTK_REVEALER(g_key_sign), FALSE);
        return G_SOURCE_REMOVE;
    }, nullptr);
}

// The sign laid over the window's content (`content`): returns the overlay that becomes the window's child.
GtkWidget *g_win_overlay = nullptr;          // the window's overlay (the key sign, the command palette)

GtkWidget *key_sign_overlay(GtkWidget *content) {
    GtkWidget *ov = gtk_overlay_new();
    g_win_overlay = ov;
    gtk_overlay_set_child(GTK_OVERLAY(ov), content);
    g_key_sign = gtk_revealer_new();
    gtk_revealer_set_transition_type(GTK_REVEALER(g_key_sign), GTK_REVEALER_TRANSITION_TYPE_CROSSFADE);
    gtk_revealer_set_transition_duration(GTK_REVEALER(g_key_sign), 180);
    gtk_widget_set_halign(g_key_sign, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(g_key_sign, GTK_ALIGN_END);
    gtk_widget_set_margin_bottom(g_key_sign, 120);
    gtk_widget_set_can_target(g_key_sign, FALSE);            // never in the way of a click
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_add_css_class(box, "key-sign");
    g_key_sign_key = gtk_label_new("");
    gtk_widget_add_css_class(g_key_sign_key, "key-sign-key");
    g_key_sign_what = gtk_label_new("");
    gtk_box_append(GTK_BOX(box), g_key_sign_key);
    gtk_box_append(GTK_BOX(box), g_key_sign_what);
    gtk_revealer_set_child(GTK_REVEALER(g_key_sign), box);
    gtk_overlay_add_overlay(GTK_OVERLAY(ov), g_key_sign);
    GtkCssProvider *cp = gtk_css_provider_new();
    gtk_css_provider_load_from_string(cp,
        ".key-sign { background: alpha(black, 0.78); color: white; border-radius: 12px; padding: 10px 18px;"
        " box-shadow: 0 2px 10px alpha(black, 0.4); font-size: 130%; }"
        ".key-sign-key { font-weight: 800; padding: 2px 10px; border-radius: 6px; background: alpha(white, 0.16);"
        " border: 1px solid alpha(white, 0.35); }");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(cp);
    return ov;
}

// What a built-in key does, for the sign (the keys of rebuild_shortcuts / main).
const char *builtin_key_title(const std::string &accel) {
    static const std::pair<const char *, const char *> t[] = {
        {"F5", "Copy"}, {"F6", "Move"}, {"F2", "Rename"}, {"<Control>z", "Undo"}, {"F7", "New folder"},
        {"F8", "Delete"}, {"<Shift>Delete", "Delete"}, {"Delete", "Move to the trash"}, {"<Control>comma", "Settings"},
        {"F1", "Documentation"}, {"<Control>question", "Keyboard shortcuts"}, {"<Control>F1", "Keyboard shortcuts"},
        {"<Control><Shift>d", "Copy the lister"}, {"<Shift>F6", "Batch rename"}, {"<Control>f", "Find files"},
        {"<Control><Alt>y", "YouTube"}, {"<Control><Alt>n", "Notes"}, {"<Alt>Return", "Permissions"}, {"<Control>p", "Preview"},
        {"<Alt>p", "Preview"}, {"<Control><Shift>t", "Terminal"}, {"<Control><Shift>k", "Connections"},
        {"<Control><Shift>c", "Command line"}, {"<Control>t", "New tab"}, {"<Control>w", "Close tab"},
        {"<Control>Page_Down", "Next tab"}, {"<Control>Page_Up", "Previous tab"},
        {"<Control><Shift>p", "Command palette"},
    };
    for (const auto &x : t)
        if (accel == x.first) return x.second;
    return "";
}

void add_shortcut(GtkEventController *sc, const std::string &accel, Fn fn, bool only_in_list, bool user = false,
                  const std::string &title = "") {
    GtkShortcutTrigger *trigger = gtk_shortcut_trigger_parse_string(accel.c_str());
    if (!trigger) return;
    struct Data { Fn fn; bool only_in_list; bool user; std::string accel, title; };
    auto *d = new Data{std::move(fn), only_in_list, user, accel, title.empty() ? builtin_key_title(accel) : title};
    GtkShortcutAction *action = gtk_callback_action_new(
        [](GtkWidget *, GVariant *, gpointer p) -> gboolean {
            auto *dd = static_cast<Data *>(p);
            if (g_state.win && termpane::is_terminal(gtk_root_get_focus(GTK_ROOT(g_state.win)))) return FALSE;   // its own keys
            if (cmdpalette::is_open()) return FALSE;     // the palette's field takes the keys (F5 there is no copy)
            // A key the user gave to a button wins over the built-in meaning of the same key.
            if (!dd->user && g_state.user_keys.count(dd->accel)) return FALSE;
            // Plain keys must not fire while the user types into the path entry.
            if (dd->only_in_list && !g_state.lister[g_state.active]->list_has_focus()) return FALSE;
            show_key_sign(key_label(dd->accel), dd->title);
            dd->fn();
            return TRUE;
        }, d, [](gpointer p) { delete static_cast<Data *>(p); });
    gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(sc), gtk_shortcut_new(trigger, action));
}

// Keyboard shortcuts given to buttons (any bank, any click): one controller, rebuilt with the bar.
void rebuild_shortcuts() {
    if (!g_state.win) return;
    // Replacing the controller while nothing changed is pointless and can disturb a click in progress.
    static std::string last_sig;
    std::string sig;
    for (const auto &[at, o] : g_state.buttons.slots)
        for (int side = 0; side < 2; ++side)
            if (o.side[side].has_key)
                sig += std::to_string(at.first) + "." + std::to_string(at.second) + "." + std::to_string(side) + "=" +
                       o.side[side].key + "|" + o.side[side].func.id + " " + o.side[side].func.arg + "\n";
    if (g_state.button_keys && sig == last_sig) return;
    last_sig = sig;
    if (g_state.button_keys) {
        gtk_widget_remove_controller(g_state.win, g_state.button_keys);
        g_state.button_keys = nullptr;
    }
    g_state.user_keys.clear();
    GtkEventController *sc = gtk_shortcut_controller_new();
    gtk_event_controller_set_propagation_phase(sc, GTK_PHASE_CAPTURE);
    std::set<std::string> done;
    for (const auto &[at, o] : g_state.buttons.slots) {
        for (int side = 0; side < 2; ++side) {
            const bcfg::Side &sd = o.side[side];
            if (!sd.has_key || sd.key.empty() || done.count(sd.key)) continue;
            guint key = 0;
            GdkModifierType mods = static_cast<GdkModifierType>(0);
            if (!gtk_accelerator_parse(sd.key.c_str(), &key, &mods) || !key) continue;
            ButtonSpec e = effective_spec(at.first, at.second);
            Fn fn = side == 0 ? e.on_left : e.on_right;
            if (!fn) continue;
            done.insert(sd.key);
            g_state.user_keys.insert(sd.key);
            bool plain = !mods && !(key >= GDK_KEY_F1 && key <= GDK_KEY_F35);
            std::string title = side == 1 && !e.right_label.empty() ? e.right_label
                              : side == 1 && !e.right_title.empty() ? e.right_title : e.label;
            add_shortcut(sc, sd.key, std::move(fn), plain, true, title);
        }
    }
    gtk_widget_add_controller(g_state.win, sc);
    g_state.button_keys = sc;
}

// Rebuilds the media column when the set of mounted media really changed.
void media_check() {
    std::string now = media_signature();
    if (now == g_media_sig) return;
    g_media_sig = now;
    dlog("media changed");
    rebuild_bar();
    refresh_disks();
}

// ---- tray icon -------------------------------------------------------------------------------------------

void quit_opusfm() {
    g_quitting = true;
    if (g_state.win) gtk_window_close(GTK_WINDOW(g_state.win));
}

void show_main_window() {
    if (!g_state.win) return;
    gtk_widget_set_visible(g_state.win, TRUE);
    gtk_window_present(GTK_WINDOW(g_state.win));
}

void toggle_main_window() {
    if (!g_state.win) return;
    if (gtk_widget_get_visible(g_state.win) && gtk_window_is_active(GTK_WINDOW(g_state.win)))
        gtk_widget_set_visible(g_state.win, FALSE);
    else
        show_main_window();
}

// An action from the tray: the window comes up first, then the action, then the list gets the focus.
std::function<void()> with_window(std::function<void()> fn) {
    return [fn] {
        show_main_window();
        if (fn) fn();
        refocus();
    };
}

std::vector<tray::MenuEntry> tray_menu() {
    std::vector<tray::MenuEntry> m;
    auto sep = [&] { tray::MenuEntry e; e.separator = true; m.push_back(e); };
    bool shown = g_state.win && gtk_widget_get_visible(g_state.win);
    m.push_back({shown ? "Hide OpusFM" : "Show OpusFM", [] { toggle_main_window(); }, {}, false, true});
    sep();

    tray::MenuEntry places;                                  // the path column buttons
    places.label = "Places";
    for (int s : used_path_slots()) {
        ButtonSpec e = effective_spec(bcfg::kPathBank, s);
        if (e.label.empty() || !e.on_left) continue;
        places.children.push_back({e.label, with_window(e.on_left), {}, false, true});
    }
    if (!places.children.empty()) m.push_back(places);

    tray::MenuEntry disks;                                   // mounted media: open / unmount
    disks.label = "Disks";
    for (const ButtonSpec &d : media_specs()) {
        if (d.label.empty()) continue;
        tray::MenuEntry one;
        one.label = d.label;
        auto open = d.split ? d.on_split_left : d.on_left;
        auto off = d.split ? d.on_split_umount : d.on_right;
        if (open) one.children.push_back({"Open", with_window(open), {}, false, true});
        if (off) one.children.push_back({"Unmount", off, {}, false, true});
        if (!one.children.empty()) disks.children.push_back(one);
    }
    if (!disks.children.empty()) m.push_back(disks);

    mpvview::NowPlaying np = mpvview::now_playing();         // the built-in player, while music plays
    if (np.active) {
        sep();
        m.push_back({std::string(np.paused ? "♪ Paused: " : "♪ Playing: ") + (np.title.empty() ? std::string("music") : np.title),
                     {}, {}, false, false});
        m.push_back({np.paused ? "Play" : "Pause", [] { mpvview::control("play_pause"); }, {}, false, true});
        m.push_back({"Previous", [] { mpvview::control("prev"); }, {}, false, true});
        m.push_back({"Next", [] { mpvview::control("next"); }, {}, false, true});
        m.push_back({"Stop", [] { mpvview::control("stop"); }, {}, false, true});
    }

    sep();
    m.push_back({"Settings", [] { show_main_window(); show_settings(); }, {}, false, true});
    m.push_back({"About", [] {
        show_main_window();
        show_settings();
        if (GtkWidget *r = settings_root())
            if (auto *st = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(r), "stack")))
                gtk_stack_set_visible_child_name(GTK_STACK(st), "about");
    }, {}, false, true});
    sep();
    m.push_back({"Quit", [] { quit_opusfm(); }, {}, false, true});
    return m;
}

// The tray icon: the album cover of the music that plays, by the setting (Settings → General → Window):
// "hidden" (default) only while the OpusFM window is hidden, "always", or "never"; otherwise the OpusFM icon.
void update_tray_icon() {
    static std::string last_cover = "\x01";                  // nothing set yet
    mpvview::NowPlaying np = mpvview::now_playing();
    const std::string &mode = g_state.buttons.tray_cover;
    bool shown = g_state.win && gtk_widget_get_visible(g_state.win);
    bool use = np.active && mode != "never" && (mode == "always" || !shown);
    std::string cover = use ? np.cover : std::string();
    if (cover != last_cover) {
        tray::set_cover(cover);
        last_cover = cover;
    }
}

void start_tray() {
    tray::start(tray_menu, [] { toggle_main_window(); }, [] { mpvview::control("play_pause"); });
    // The music player: the cover becomes the icon, the title goes to the tooltip, the menu gets the controls.
    mpvview::on_playing_change([] {
        mpvview::NowPlaying np = mpvview::now_playing();
        update_tray_icon();
        tray::set_tooltip(np.active ? (np.paused ? "Paused: " : "Playing: ") + np.title : std::string());
        tray::menu_changed();
        mpris::changed();                            // the media keys, playerctl and Waybar's mpris module
    });
    // The player on the session bus (MPRIS): media keys, Waybar, playerctl.
    mpris::start([] {
        gtk_widget_set_visible(GTK_WIDGET(g_state.win), TRUE);
        gtk_window_present(GTK_WINDOW(g_state.win));
    });
    // Show / Hide in the menu and the cover follow the window.
    g_signal_connect(g_state.win, "notify::visible", G_CALLBACK(+[](GObject *, GParamSpec *, gpointer) {
        update_tray_icon();
        tray::menu_changed();
    }), nullptr);
    // For development: OPUSFM_SETTINGS_SHOT=<page>:<file.png> opens Settings on that page (or "@apps": a module tab), saves a picture of the
    // window and quits (to check the look of the settings without clicking through them).
    if (const char *shot = g_getenv("OPUSFM_SETTINGS_SHOT")) {
        static std::string spec = shot;
        g_timeout_add_once(1200, [](gpointer) {
            if (spec[0] == '@') {                        // "@apps:<file>": a module tab instead of Settings
                std::string pk = spec.substr(0, spec.find(':'));
                open_module(pk, [pk](const std::string &k) { return k == pk; });
                g_timeout_add_once(1500, [](gpointer) {
                    if (GBytes *png = report::window_picture(GTK_WINDOW(g_state.win))) {
                        g_file_set_contents(spec.substr(spec.find(':') + 1).c_str(),
                                            static_cast<const char *>(g_bytes_get_data(png, nullptr)),
                                            static_cast<gssize>(g_bytes_get_size(png)), nullptr);
                        g_bytes_unref(png);
                    }
                    exit(0);
                }, nullptr);
                return;
            }
            show_settings();
            if (const char *wd = g_getenv("OPUSFM_SHOT_W"); wd && g_state.settings)
                gtk_window_set_default_size(GTK_WINDOW(g_state.settings), atoi(wd), 1300);
            g_timeout_add_once(400, [](gpointer) {
                size_t c = spec.find(':');
                GtkWidget *w = g_state.settings ? g_state.settings : g_settings_tab;   // a window or a lister tab
                auto *stack = w ? static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(w), "stack")) : nullptr;
                if (stack) gtk_stack_set_visible_child_name(GTK_STACK(stack), spec.substr(0, c).c_str());
                g_timeout_add_once(1200, [](gpointer) {
                    size_t c = spec.find(':');
                    GtkWidget *win = g_state.settings ? g_state.settings : g_state.win;
                    if (GBytes *png = win ? report::window_picture(GTK_WINDOW(win)) : nullptr) {
                        g_file_set_contents(spec.substr(c + 1).c_str(), static_cast<const char *>(g_bytes_get_data(png, nullptr)),
                                            static_cast<gssize>(g_bytes_get_size(png)), nullptr);
                        g_bytes_unref(png);
                    }
                    exit(0);
                }, nullptr);
            }, nullptr);
        }, nullptr);
    }
}

void on_app_activate(GtkApplication *app, gpointer) {
    // GTK took the language of the system for everything; numbers keep the decimal point of the English interface
    // ("3.2 GB", not "3,2 GB"). Dates and the sorting of names still follow the system language.
    std::setlocale(LC_NUMERIC, "C");
    using fileops::Kind;
    load_css();

    gtk_window_set_default_icon_name("opusfm");
    // The root instance is always dark, so it cannot be mistaken for the normal one.
    const bool is_root = geteuid() == 0;
    if (is_root) {
        g_object_set(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", TRUE, nullptr);
        use_user_gtk_settings();                     // the user's letters, icons and cursor (root has none of its own)
    }
    GtkWidget *win = gtk_application_window_new(app);
    g_state.win = win;
    gtk_window_set_title(GTK_WINDOW(win), is_root ? "OpusFM (root)" : "OpusFM");

    seed_config_from_user();
    migrate_ini_to_conf();
    // the page of share_web takes OpusFM's colours (live: another palette, other file type colours)
    webshare::set_colours([] { return g_state.buttons.ui_active.empty() ? std::string("#3584e4") : g_state.buttons.ui_active; },
                          [](const std::string &path) {
                              int i = ftypes::find_rule(g_state.rules, ftypes::classify(path));
                              return i < 0 ? std::string() : g_state.rules[static_cast<size_t>(i)].fg;
                          },
                          [] { return ftypes::generation() * 31u + static_cast<unsigned>(std::hash<std::string>()(g_state.buttons.ui_active)); });
    const bool new_user = bcfg::ensure_default();
    move_old_magnet_handler();                                        // opusfm-magnet.desktop → its new name                     // the first start: the welcome window (below)
    if (new_user && calc::digital_font_installed()) {                 // first start: the default layout becomes buttons.conf
        bcfg::Config fresh;                                             // (before anything reads it); the calculator in
        if (bcfg::load(fresh)) { fresh.calc_font = "digital"; bcfg::save(fresh); }   // DSEG when it is there
    }

    // ---- file types (row colours, openers)
    if (!ftypes::load(g_state.rules)) g_state.rules = ftypes::defaults();
    FilePanel::apply_file_rules(g_state.rules);
    FilePanel::set_open_handler(open_with_rule);
    FilePanel::set_uri_handler(open_uri_in_panel);

    // ---- remembered state (own file)
    g_state.restored = ostate::load(g_state.saved) && g_state.saved.remember;
    const ostate::Data &sv = g_state.saved;
    gtk_window_set_default_size(GTK_WINDOW(win), g_state.restored ? sv.width : 1200,
                                                 g_state.restored ? sv.height : 760);
    if (g_state.restored ? sv.maximized : true) gtk_window_maximize(GTK_WINDOW(win));   // the first start: maximized (default state)
    g_signal_connect(win, "close-request", G_CALLBACK(+[](GtkWindow *w, gpointer) -> gboolean {
        std::string err;
        if (!save_state(&err)) std::fprintf(stderr, "opusfm: cannot save %s: %s\n", ostate::path().c_str(), err.c_str());
        if (!g_quitting && g_state.buttons.close_to_tray == "1" && tray::available()) {
            gtk_widget_set_visible(GTK_WIDGET(w), FALSE);       // Close to tray: OpusFM keeps running, the tray icon brings it back
            return TRUE;
        }
        FilePanel::closing_ = true;   // the widgets go now: late answers (free space, Git …) must not touch them
        return FALSE;   // let GTK close the window
    }), nullptr);

    std::string start_dir[2];                        // Settings → General → Start folders ("" = the last saved tab)
    {   // the address line position must be known before the panels are built
        bcfg::Config early;
        bcfg::load(early);
        if (early.force_dark != "0") apply_dark_mode(true);   // before the window shows: no light flash
        calc::set_digital(early.calc_font == "digital");
        calc::set_lcd(early.calc_lcd);
        calc::set_column_probe([](GtkWidget *rel, calc::Columns &out) -> bool {
            if (!g_state.bar || !g_path_col || !rel) return false;
            GtkWidget *grid = g_state.bar->widget();
            auto span = [rel](GtkWidget *w, int &x, int &wd) {
                graphene_rect_t r;
                if (!gtk_widget_get_visible(w) || !gtk_widget_compute_bounds(w, rel, &r)) return false;
                x = static_cast<int>(std::lround(r.origin.x)); wd = static_cast<int>(std::lround(r.size.width));
                return wd > 0;
            };
            int gx, gw, px, pw, mx, mw;
            if (!span(grid, gx, gw) || !span(g_path_col, px, pw)) return false;
            out.side_x = px; out.side_w = pw;
            if (g_media_col && span(g_media_col, mx, mw)) {   // the media column beside it: the side covers both
                int a = std::min(px, mx), b = std::max(px + pw, mx + mw);
                out.side_x = a; out.side_w = b - a;
            }
            int n = std::max(1, bar_cols()), gap = 3;           // the button grid: equal columns, 3 px apart (buttonbar.cc)
            double cw = (gw - gap * (n - 1)) / static_cast<double>(n);
            out.grid.clear();
            for (int i = 0; i < n; ++i) {
                int x0 = gx + static_cast<int>(std::lround(i * (cw + gap)));
                int x1 = gx + static_cast<int>(std::lround(i * (cw + gap) + cw));
                out.grid.push_back({x0, x1 - x0});
            }
            out.height = std::max(24, static_cast<int>(std::lround((gtk_widget_get_height(grid) - gap * (bar_rows() - 1)) /
                                                                  static_cast<double>(std::max(1, bar_rows())))));
            return true;
        });
        colorpick::set_palette_source([] { return g_state.buttons.palette; });   // its squares: the palette in use
        calc::set_docked(early.calc_docked == "1", [](bool on) {   // docked or a window: the next one opens so
            g_state.buttons.calc_docked = on ? "1" : "";
            std::string err;
            bcfg::save(g_state.buttons, &err);
        });
        taskbar::set_chip_width(std::atoi(early.chip_width.c_str()));
        toxpane::set_call_bar_shown(early.tox_call_bar != "0");
        toxpane::set_received(early.tox_received, early.tox_per_contact == "1");
        toxpane::set_profile_opener([] {                 // the own avatar / name in the Tox head: the profile
            show_settings();
            if (GtkWidget *r = settings_root())
                if (auto *st = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(r), "stack")))
                    gtk_stack_set_visible_child_name(GTK_STACK(st), "services");
        });
        start_dir[0] = textutil::expand_home(early.start_left);
        start_dir[1] = textutil::expand_home(early.start_right);
        FilePanel::path_at_bottom_ = early.path_pos != "top";
        FilePanel::status_at_bottom_ = early.status_pos != "top";
        apply_fit_auto(early);
        claudepane::set_config(early.claude_path, early.claude_model, early.claude_perm, early.claude_effort);
        claudepane::on_file_saved([](const std::string &dir) {
            GFile *d = g_file_new_for_path(dir.c_str());
            for (int i = 0; i < 2; ++i) {
                if (!g_state.lister[i]) continue;
                FilePanel &p = g_state.lister[i]->current();
                if (p.chat_pk().empty() && p.current_dir() && g_file_equal(d, p.current_dir())) p.reload();
            }
            g_object_unref(d);
        });
        claudepane::on_choice([](const std::string &model, const std::string &effort, const std::string &perm) {
            g_state.buttons.claude_model = model;     // a choice in a Claude tab: the new default, kept
            g_state.buttons.claude_effort = effort;
            g_state.buttons.claude_perm = perm;
            std::string err;
            bcfg::save(g_state.buttons, &err);
        });
        claudepane::set_voice(early.claude_voice_model, early.claude_voice_lang);
        claudepane::set_voice_enabled(early.voice_off != "1");
        voice_mode_apply(early);
        ollamapane::set_config(ollamapane::Kind::Ollama, early.ollama_url, early.ollama_model);
        ollamapane::set_config(ollamapane::Kind::Radiance, early.radiance_url, early.radiance_model, early.radiance_key);
        ollamapane::on_choice([](ollamapane::Kind k, const std::string &model) {
            // a model chosen in an Ollama / Radiance tab: the default of new tabs
            (k == ollamapane::Kind::Radiance ? g_state.buttons.radiance_model : g_state.buttons.ollama_model) = model;
            std::string err;
            bcfg::save(g_state.buttons, &err);
        });
        torrentpane::set_progress(early.torrent_compact);
        torrentpane::set_columns(early.torrent_cols, [](const std::string &w) {   // the widths of its columns
            g_state.buttons.torrent_cols = w;
            std::string err;
            bcfg::save(g_state.buttons, &err);
        });
        githubpane::set_view(early.github_cols, early.github_desc != "0", [](const std::string &w, bool desc) {
            g_state.buttons.github_cols = w;             // the GitHub tab: widths of its columns, descriptions on / off
            g_state.buttons.github_desc = desc ? "" : "0";
            std::string err;
            bcfg::save(g_state.buttons, &err);
        });
        torrentpane::set_sort(early.torrent_sort, [](const std::string &order) {   // the order of the Torrents tab
            g_state.buttons.torrent_sort = order == "name" ? "" : order;
            std::string err;
            bcfg::save(g_state.buttons, &err);
        });
        FilePanel::nav_pos_[0] = FilePanel::nav_pos_from(early.nav_left);
        FilePanel::nav_pos_[1] = FilePanel::nav_pos_from(early.nav_right);
        FilePanel::set_up_width(early.up_width.empty() ? 36 : std::atoi(early.up_width.c_str()));
    }
    // Special tabs in place of a folder (before the panels: a saved one opens at once): applications, Tox chat.
    FilePanel::chat_factory_ = [](FilePanel *p, const std::string &pk) -> GtkWidget * {
        if (appspane::is_apps(pk)) return appspane::create(p, pk);
        if (pk == kSettingsPk) return g_state.win ? settings_tab(p) : nullptr;   // not before the window is there
        if (claudepane::is_claude(pk)) return claudepane::create(p, pk);
        if (ollamapane::is_ollama(pk)) return ollamapane::create(p, pk);
        if (githubpane::is_github(pk)) {
            github_account(false);
            return githubpane::create(p, pk);
        }
        if (torrentpane::is_torrents(pk)) {
            torrent_server(false);                     // the address and the password (keyring) when first needed
            return torrentpane::create(p, pk);
        }
        if (webview::is_web(pk)) return webview::create(p, pk);
        if (termpane::is_term(pk)) return termpane::create(p, pk);   // (nullptr without VTE: the tab shows its folder)
        if (pk == kPreviewPk) {
            if (preview::is_open()) preview::close();           // one preview at a time
            GtkWidget *slot = gtk_stack_new();
            gtk_widget_set_hexpand(slot, TRUE);
            gtk_widget_set_vexpand(slot, TRUE);
            p->set_chat_title("Preview");
            auto current = [p]() -> std::string {
                // always the lister without the preview tab (switching tabs there does not move the preview);
                // p: the tab itself, before it is marked as the preview (the first look)
                for (int i = 0; i < 2; ++i) {
                    if (!g_state.lister[i] || g_state.lister[i]->has_chat_tab(kPreviewPk)) continue;
                    if (&g_state.lister[i]->current() == p) continue;
                    FilePanel &cp = g_state.lister[i]->current();
                    if (cp.is_chat()) continue;
                    GFile *f = cp.cursor_file();
                    if (!f) return "";
                    char *path = g_file_get_path(f);
                    std::string s = path ? path : "";
                    g_free(path);
                    g_object_unref(f);
                    return s;
                }
                return "";
            };
            // Ctrl+P again (preview::close) closes the tab too; closing the tab ends the preview.
            preview::open_in(slot, current, [] {
                g_idle_add_once([](gpointer) {
                    for (int i = 0; i < 2; ++i)
                        if (g_state.lister[i]) g_state.lister[i]->close_chat_tab(kPreviewPk);
                }, nullptr);
            }, FilePanel::status_at_bottom_);
            return slot;
        }
        return toxpane::available() ? toxpane::create(p, pk) : nullptr;
    };
    setup_terminals();
    githubpane::setup([](FilePanel *tab) -> std::string {
        int side = 1 - g_state.active;                   // the lister without the tab
        for (int i = 0; i < 2; ++i)
            if (g_state.lister[i] && &g_state.lister[i]->current() == tab) side = 1 - i;
        FilePanel &o = g_state.lister[side]->current();
        GFile *d = o.is_chat() ? nullptr : o.current_dir();
        char *p = d ? g_file_get_path(d) : nullptr;
        std::string r = p ? p : "";
        g_free(p);
        return r;
    }, [](FilePanel *tab, const std::string &dir) {
        int side = 1 - g_state.active;
        for (int i = 0; i < 2; ++i)
            if (g_state.lister[i] && &g_state.lister[i]->current() == tab) side = 1 - i;
        show_in_lister(*g_state.lister[side], dir, true);
    });
    torrentpane::on_reconnect([] { torrent_server(true); });
    webview::on_magnet([](const std::string &uri) {         // a magnet clicked in a web page of OpusFM
        torrent_server(false);
        torrentpane::add_link(uri, active_panel().window(), [](bool ok, const std::string &msg) {
            if (!msg.empty()) fileops::show_message(active_panel().window(), ok ? "Torrent" : "Torrent not added", msg);
        });
    });
    torrentpane::setup([](FilePanel *tab, const std::string &path) {
        // Enter on a torrent: its files in the lister that does not hold the tab
        int side = 1 - g_state.active;
        for (int i = 0; i < 2; ++i)
            if (g_state.lister[i] && &g_state.lister[i]->current() == tab) side = 1 - i;
        // a folder is opened (Settings → Services can say "only show it"); a single file is shown in its folder
        show_in_lister(*g_state.lister[side], path,
                       g_state.buttons.torrent_open != "0" && g_file_test(path.c_str(), G_FILE_TEST_IS_DIR));
    });
    if (toxpane::available()) {
        toxpane::setup([](FilePanel *chat, const std::string &path) {
            // a received file: shown in the lister that does not hold the chat
            int side = 1 - g_state.active;
            for (int i = 0; i < 2; ++i)
                if (g_state.lister[i] && &g_state.lister[i]->current() == chat) side = 1 - i;
            show_in_lister(*g_state.lister[side], path, false);
        }, [] { show_main_window(); });
    }
    // What the user sets in one tab (dragged widths, a click on a column title) is what the tabs opened later get.
    if (g_state.restored) Lister::default_sort_ = sv.sort;
    FilePanel::on_user_widths_ = [](FilePanel *p) {
        std::vector<int> w = p->column_widths();
        for (auto &l : g_state.lister) if (l) l->set_default_widths(w);
    };
    FilePanel::on_user_sort_ = [](FilePanel *p) { Lister::default_sort_ = p->sort_spec(); };
    FilePanel::on_saved_widths_ = [] { save_fit_auto(); };
    for (int i = 0; i < 2; ++i) {
        // A directory given on the command line wins over the remembered tabs of that side.
        const ostate::Side &side = sv.side[i];
        bool use_saved = g_state.restored && !g_state.start_given[i] && !side.tabs.empty();
        // A start folder of the side replaces the first tab; the other saved tabs come back as they were.
        bool own_start = !g_state.start_given[i] && !start_dir[i].empty() &&
                         g_file_test(start_dir[i].c_str(), G_FILE_TEST_IS_DIR);
        if (own_start && !use_saved) g_state.start[i] = start_dir[i];
        g_state.lister[i] = std::make_unique<Lister>(use_saved ? (own_start ? start_dir[i] : side.tabs[0]) : g_state.start[i],
                                                     i == 0 ? FilePanel::Edge::Left : FilePanel::Edge::Right);
        g_state.lister[i]->set_focus_callback(mark_active);
        g_state.lister[i]->set_settings_callback(show_settings);
        if (use_saved) {
            std::vector<Lister::TabInfo> tabs;
            for (size_t k = 0; k < side.tabs.size(); ++k)
                tabs.push_back({side.tabs[k], side.hidden[k] != 0, k < side.tab_columns.size() ? side.tab_columns[k] : "",
                                k < side.tab_sort.size() ? side.tab_sort[k] : ""});
            if (own_start) tabs[0].path = start_dir[i];
            g_state.lister[i]->restore_tabs(tabs, side.current);
            if (FilePanel::auto_fit_ == 3 && !FilePanel::saved_widths_.empty())   // saved widths win over the session's
                g_state.lister[i]->restore_column_widths(FilePanel::saved_widths_);
            else if (!side.columns.empty()) g_state.lister[i]->restore_column_widths(side.columns);
        }
    }

    GtkWidget *paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_vexpand(paned, TRUE);
    gtk_paned_set_start_child(GTK_PANED(paned), g_state.lister[0]->widget());
    gtk_paned_set_end_child(GTK_PANED(paned), g_state.lister[1]->widget());
    gtk_paned_set_resize_start_child(GTK_PANED(paned), TRUE);
    gtk_paned_set_resize_end_child(GTK_PANED(paned), TRUE);
    gtk_paned_set_shrink_start_child(GTK_PANED(paned), FALSE);
    gtk_paned_set_shrink_end_child(GTK_PANED(paned), FALSE);
    gtk_paned_set_position(GTK_PANED(paned), 600);
    g_state.paned = paned;
    // the saved ratio of the two listers (the first start: half and half), kept at every change of the width:
    // a drawing area laid over the paned (it draws nothing, takes no clicks) reports the width ("resize")
    g_pratio.ratio = g_state.restored ? std::clamp(sv.ratio, 0.1, 0.9) : 0.5;
    g_signal_connect(paned, "notify::position", G_CALLBACK(paned_moved), nullptr);
    {   // watching (not taking) the presses: one on the divider starts a drag of the user
        GtkEventController *pe = gtk_event_controller_legacy_new();
        gtk_event_controller_set_propagation_phase(pe, GTK_PHASE_CAPTURE);
        g_signal_connect(pe, "event", G_CALLBACK(paned_event), nullptr);
        gtk_widget_add_controller(paned, pe);
    }
    GtkWidget *paned_box = gtk_overlay_new();
    gtk_widget_set_vexpand(paned_box, TRUE);
    gtk_overlay_set_child(GTK_OVERLAY(paned_box), paned);
    {
        GtkWidget *watch = gtk_drawing_area_new();
        gtk_widget_set_can_target(watch, FALSE);
        gtk_widget_set_can_focus(watch, FALSE);
        g_signal_connect(watch, "resize", G_CALLBACK(paned_width_changed), nullptr);
        gtk_overlay_add_overlay(GTK_OVERLAY(paned_box), watch);
    }

    // ---- button area: [path buttons | button bank], below it the bar with bank, time, disk, RAM
    g_state.base_banks = build_buttons();
    g_state.base_path = default_path_buttons(g_state.bar_rows);
    bcfg::load(g_state.buttons);          // the user's own file (buttons.conf; written at the start if there was none)
    apply_ui_css();
    apply_palette_theme();                // GTK's accent in the colour of the palette (Settings → Look → Palette)
    g_state.bar = std::make_unique<ButtonBar>(bar_rows(), bar_cols());
    g_state.path_bar = std::make_unique<ButtonBar>(path_rows(), 1);
    g_state.bar->set_after_action(refocus);
    g_state.path_bar->set_after_action(refocus);
    g_state.path_bar->set_wheel_banks(false);
    g_state.media_bar = std::make_unique<ButtonBar>(bar_rows(), 1);
    g_state.media_bar->set_after_action(refocus);
    g_state.media_bar->set_wheel_banks(false);
    rebuild_bar();
    if (g_state.restored) g_state.bar->show_bank(sv.bank);
    fileops::set_dialog_closed_hook(refocus);
    fileops::set_renamed_hook(FilePanel::follow_renamed);

    // The bottom bar: the whole width of the window; click / wheel switches the banks.
    GtkWidget *status_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(status_box, "statusbar");
    gtk_widget_set_cursor_from_name(status_box, "pointer");
    gtk_widget_set_tooltip_text(status_box, "Click or mouse wheel: next bank. Right click: previous bank.");
    g_state.status_label = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(g_state.status_label), 0.5f);
    gtk_widget_set_hexpand(g_state.status_label, TRUE);
    gtk_box_append(GTK_BOX(status_box), g_state.status_label);

    GtkGesture *lc = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(lc), GDK_BUTTON_PRIMARY);
    g_signal_connect(lc, "pressed", G_CALLBACK(+[](GtkGestureClick *, int, double, double, gpointer) {
        g_state.bar->next_bank();
        refocus();
    }), nullptr);
    gtk_widget_add_controller(status_box, GTK_EVENT_CONTROLLER(lc));
    GtkGesture *rc = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(rc), GDK_BUTTON_SECONDARY);
    g_signal_connect(rc, "pressed", G_CALLBACK(+[](GtkGestureClick *g, int, double, double, gpointer) {
        gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
        g_state.bar->prev_bank();
        refocus();
    }), nullptr);
    gtk_widget_add_controller(status_box, GTK_EVENT_CONTROLLER(rc));
    GtkEventController *wheel = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
    g_signal_connect(wheel, "scroll", G_CALLBACK(+[](GtkEventControllerScroll *, double, double dy, gpointer) -> gboolean {
        if (dy > 0) g_state.bar->next_bank(); else if (dy < 0) g_state.bar->prev_bank();
        return TRUE;
    }), nullptr);
    gtk_widget_add_controller(status_box, wheel);

    g_state.bar->set_bank_callback([](int, int) { update_status_bar(); });
    // every second: the bottom bar, and the heartbeat for the watchdog (dbg::start_watchdog) with what is shown
    g_timeout_add_seconds(1, +[](gpointer) -> gboolean {
        std::string ctx;
        for (int i = 0; i < 2; ++i)
            if (g_state.lister[i] && g_state.lister[i]->alive())
                ctx += std::string(i ? " | right: " : "left: ") + g_state.lister[i]->current().display_path() +
                       (g_state.active == i ? " (active)" : "");
        dbg::heartbeat(ctx);
        update_status_bar();
        return G_SOURCE_CONTINUE;
    }, nullptr);
    dbg::start_watchdog();

    GtkWidget *bottom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_set_margin_start(bottom, 4);
    gtk_widget_set_margin_end(bottom, 4);
    // The path column scrolls when it has more buttons than the bar is high.
    GtkWidget *path_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(path_scroll), GTK_POLICY_NEVER, GTK_POLICY_EXTERNAL);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(path_scroll), g_state.path_bar->widget());
    gtk_widget_set_size_request(path_scroll, path_col_width(), -1);   // Settings → General → Window (default 210)
    g_path_col = path_scroll;
    gtk_widget_set_hexpand(path_scroll, FALSE);          // the buttons inside are hexpand: without this the column takes a share of the free width
    {   // The wheel moves the column by whole buttons, not by halves.
        GtkEventController *wheel = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
        gtk_event_controller_set_propagation_phase(wheel, GTK_PHASE_CAPTURE);
        g_signal_connect(wheel, "scroll", G_CALLBACK(+[](GtkEventControllerScroll *c, double, double dy, gpointer) -> gboolean {
            GtkWidget *sw = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(c));
            GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sw));
            double upper = gtk_adjustment_get_upper(adj);
            double page = gtk_adjustment_get_page_size(adj);
            if (upper <= page + 1 || g_path_scroll_rows < 1) return FALSE;
            double h = (upper + 3.0) / g_path_scroll_rows;       // one button + the 3 px gap of the button grid (buttonbar.cc)
            double v = std::round(gtk_adjustment_get_value(adj) / h) + (dy > 0 ? 1 : (dy < 0 ? -1 : 0));
            double maxv = std::floor((upper - page) / h + 0.999) * h;    // the last step may show a whole last button
            double nv = std::clamp(v * h, 0.0, std::max(0.0, maxv));
            gtk_adjustment_set_value(adj, nv);
            g_path_top_row = static_cast<int>(std::lround(nv / h));
            return TRUE;
        }), nullptr);
        gtk_widget_add_controller(path_scroll, wheel);
        // The buttons got higher / lower (Settings → Button height, a font): the column stays on the same whole
        // button at the top, not on the old pixel (that showed halves of buttons until a restart)
        g_signal_connect(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(path_scroll)), "changed",
                         G_CALLBACK(+[](GtkAdjustment *adj, gpointer) {
            double upper = gtk_adjustment_get_upper(adj);
            double page = gtk_adjustment_get_page_size(adj);
            if (g_path_scroll_rows < 1 || upper <= 0) return;
            double h = (upper + 3.0) / g_path_scroll_rows;
            double maxv = upper <= page + 1 ? 0.0 : std::floor((upper - page) / h + 0.999) * h;
            double want = std::clamp(g_path_top_row * h, 0.0, std::max(0.0, maxv));
            if (std::abs(gtk_adjustment_get_value(adj) - want) > 0.5) gtk_adjustment_set_value(adj, want);
        }), nullptr);
    }
    {   // The middle button (a press of the wheel) anywhere on the column: folder names / labels (like path_names)
        GtkGesture *mid = gtk_gesture_click_new();
        gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(mid), GDK_BUTTON_MIDDLE);
        gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(mid), GTK_PHASE_CAPTURE);
        g_signal_connect(mid, "pressed", G_CALLBACK(+[](GtkGestureClick *g, int, double, double, gpointer) {
            gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
            toggle_path_names();
        }), nullptr);
        gtk_widget_add_controller(path_scroll, GTK_EVENT_CONTROLLER(mid));
    }
    GtkWidget *media_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(media_scroll), GTK_POLICY_NEVER, GTK_POLICY_EXTERNAL);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(media_scroll), g_state.media_bar->widget());
    gtk_widget_set_size_request(media_scroll, 140, -1);
    gtk_widget_set_hexpand(media_scroll, FALSE);
    g_state.media_scroll = media_scroll;
    gtk_box_append(GTK_BOX(bottom), media_scroll);
    gtk_box_append(GTK_BOX(bottom), path_scroll);
    rebuild_bar();                                   // the media column is filled (or hidden)
    gtk_widget_set_hexpand(g_state.bar->widget(), TRUE);
    gtk_box_append(GTK_BOX(bottom), g_state.bar->widget());
    g_bottom_box = bottom;
    g_media_col = media_scroll;
    gtk_widget_add_tick_callback(bottom, path_follow_buttons, nullptr, nullptr);   // "Like a button" (Settings)
    apply_path_side();                               // Settings: the path column on the right of the buttons

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);   // the gaps: dock_gap, and 4 px over the bottom strip
    gtk_widget_add_css_class(bottom, "button-area");
    // the listers and (Settings → Player: above the buttons) a Tox call and the docked player right under them,
    // without the 4 px gap of the window's rows: the frame of the active lister sits on the player
    GtkWidget *top_block = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_vexpand(top_block, TRUE);
    gtk_box_append(GTK_BOX(top_block), paned_box);
    gtk_box_append(GTK_BOX(vbox), top_block);
    g_dock_place.vbox = top_block;
    g_dock_place.bottom = bottom;
    g_dock_place.above_after = paned_box;
    g_dock_place.call = toxpane::call_bar();             // a Tox call (hidden without one): placed by place_dock
    g_dock_place.tasks = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);   // minimised copy / command windows (taskbar)
    taskbar::set_host(g_dock_place.tasks);
    GtkWidget *dock_host = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);   // the docked audio player
    gtk_widget_set_visible(dock_host, FALSE);
    mpvview::set_dock_host(dock_host);
    mpvview::set_key_hook([](guint kv, GdkModifierType st) {   // the player's own window: the same keys
        const char *act = player_key_action(kv, st);
        if (!act) return false;
        mpvview::control(act);
        return true;
    });
    gtk_box_append(GTK_BOX(vbox), bottom);               // the button bar is below the listers
    GtkWidget *low_tasks = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);   // under the buttons: the web sharings
    taskbar::set_low_host(low_tasks);
    gtk_box_append(GTK_BOX(vbox), low_tasks);
    // the bottom bar and the docked player in one block, without the 4 px gap of the window's rows: in the same
    // colour (Settings → Colours → Bottom bar) they make one strip
    GtkWidget *bottom_strip = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(bottom_strip), status_box);
    gtk_widget_set_margin_top(bottom_strip, 4);
    gtk_box_append(GTK_BOX(vbox), bottom_strip);
    for (GtkWidget *w : {dock_host, g_dock_place.tasks})
        g_signal_connect(w, "notify::visible", G_CALLBACK(+[](GObject *, GParamSpec *, gpointer) { dock_gap(); }), nullptr);
    g_dock_place.strip = bottom_strip;
    g_dock_place.host = dock_host;
    place_dock(g_state.buttons.player_dock_pos == "above");   // the very bottom, or above the buttons
    gtk_window_set_child(GTK_WINDOW(win), key_sign_overlay(vbox));   // the sign of the keys pressed over it

    // ---- keys. Capture phase: GtkPaned binds F6/F8 itself and would swallow them otherwise.
    // the window's own keys first (Ctrl+?, the player's keys, Tab): added before the shortcut controllers, so they
    // run before them (a key of a button would else take Ctrl+? as Ctrl+, / Ctrl+/)
    GtkEventController *kc = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(kc, GTK_PHASE_CAPTURE);
    g_signal_connect(kc, "key-pressed", G_CALLBACK(on_key), nullptr);
    gtk_widget_add_controller(win, kc);
    GtkEventController *sc = gtk_shortcut_controller_new();
    gtk_event_controller_set_propagation_phase(sc, GTK_PHASE_CAPTURE);
    std::set<std::string> used;
    auto builtin = [&](const char *accel, Fn fn, bool only_in_list) {
        used.insert(accel);
        add_shortcut(sc, accel, std::move(fn), only_in_list);
    };
    builtin("F5", [] { op_run(Kind::Copy, active_panel(), other_panel()); }, false);
    builtin("F6", [] { op_run(Kind::Move, active_panel(), other_panel()); }, false);
    builtin("F2", [] { op_rename(active_panel()); }, false);
    builtin("<Control>z", [] { op_undo(); }, true);       // only in the list: Ctrl+Z in a text field stays its own
    builtin("F7", [] { op_mkdir(active_panel()); }, false);
    builtin("F8", [] { op_run(Kind::Delete, active_panel(), other_panel()); }, false);
    builtin("<Shift>Delete", [] { op_run(Kind::Delete, active_panel(), other_panel()); }, true);
    builtin("Delete", [] { op_run(Kind::Trash, active_panel(), other_panel()); }, true);
    // Tab handling lives in on_key().
    for (const char *t : {"Tab", "<Shift>Tab", "ISO_Left_Tab"}) used.insert(t);

    // Keys: the built-in ones above and the shortcuts the user gives to buttons (Settings → Buttons → Shortcut).
    auto default_key = [&](const char *accel, Fn fn) {
        if (!used.count(accel)) { used.insert(accel); add_shortcut(sc, accel, std::move(fn), true); }
    };
    default_key("<Control>comma", [] { show_settings(); });
    default_key("F1", [] { open_documentation(); });
    // Ctrl+? / Ctrl+F1 (the keyboard shortcuts): on_key, before every other key (any focus, any keyboard layout)
    default_key("<Control><Shift>d", [] { g_state.lister[1 - g_state.active]->copy_from(*g_state.lister[g_state.active]); refocus(); });
    default_key("<Shift>F6", [] { open_batch_rename(); });
    default_key("<Control>f", [] { open_find(); });
    default_key("<Control><Alt>y", [] { open_youtube(); });
    default_key("<Control><Alt>n", [] { notes::open(GTK_WINDOW(g_state.win)); });
    default_key("<Alt>Return", [] { open_perms(); });
    default_key("<Control>p", [] { toggle_preview(); });   // while music plays Ctrl+P is the player's track list
    default_key("<Alt>p", [] { toggle_preview(); });       // the Preview window always, music or not
    default_key("<Control><Shift>t", [] { open_terminal(); });
    default_key("<Control><Shift>p", [] { open_palette(); });   // Ctrl+P is the preview / the track list
    default_key("<Control><Shift>k", [] { connections::open(active_panel().window(), connect_to); });
    default_key("<Control><Shift>c", [] { open_cmdline(); });     // Settings, also without a button
    default_key("<Control>t", [] { g_state.lister[g_state.active]->new_tab(); });
    default_key("<Control>w", [] { g_state.lister[g_state.active]->close_tab(); });
    default_key("<Control>Page_Down", [] { g_state.lister[g_state.active]->next_tab(); });
    default_key("<Control>Page_Up", [] { g_state.lister[g_state.active]->prev_tab(); });
    // the keys of the music player: on_key (Settings → Player → Keys)
    gtk_widget_add_controller(win, sc);
    rebuild_shortcuts();

    // Plugging in / removing a disk updates the path column (and the lists in the settings).
    GVolumeMonitor *monitor = g_volume_monitor_get();               // lives as long as the program
    g_media_sig = media_signature();
    if (!g_media_sig.empty()) rebuild_bar();            // disks that are already mounted
    for (const char *sig : {"mount-added", "mount-removed", "mount-changed"})
        g_signal_connect(monitor, sig, G_CALLBACK(+[](GVolumeMonitor *, GMount *, gpointer) {
            g_idle_add_once([](gpointer) { media_check(); }, nullptr);
        }), nullptr);
    // The signals do not arrive in every session (it depends on the volume monitor): look every 2 s as well.
    g_timeout_add_seconds(2, +[](gpointer) -> gboolean { media_check(); return G_SOURCE_CONTINUE; }, nullptr);

    // Debug: every mouse press in the window and the widget it lands on (OPUSFM_DEBUG=0 disables the log).
    GtkGesture *dbg = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(dbg), 0);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(dbg), GTK_PHASE_CAPTURE);
    g_signal_connect(dbg, "pressed", G_CALLBACK(+[](GtkGestureClick *g, int n, double x, double y, gpointer) {
        GtkWidget *w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));
        GtkWidget *t = gtk_widget_pick(w, x, y, GTK_PICK_DEFAULT);
        dlog("press button=%u n_press=%d at %.0f,%.0f -> %s (%s)", gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(g)),
             n, x, y, t ? G_OBJECT_TYPE_NAME(t) : "none", t && gtk_widget_get_css_name(t) ? gtk_widget_get_css_name(t) : "");
    }), nullptr);
    gtk_widget_add_controller(win, GTK_EVENT_CONTROLLER(dbg));
    dlog("OpusFM %s started", OPUSFM_VERSION);


    gtk_window_present(GTK_WINDOW(win));
    start_tray();                                    // the icon in the panel's tray (Waybar …), if there is a tray
    // a new user: the welcome; a new version: what is new (once each; not after a crash: the report comes first)
    if (dbg::previous_crashed())                     // the last run did not end normally: offer a report
        g_timeout_add_once(1500, [](gpointer) { report::open(GTK_WINDOW(g_state.win), true); }, nullptr);
    else
        g_timeout_add_once(800, [](gpointer p) { welcome::maybe_show(GTK_WINDOW(g_state.win), p != nullptr, welcome_hooks()); },
                           new_user ? GINT_TO_POINTER(1) : nullptr);
    g_timeout_add_seconds_once(20, [](gpointer) { report::send_pending(); }, nullptr);   // reports saved offline
    // Focus the list once the window is mapped; otherwise GTK picks the first
    // focusable widget (the path entry).
    g_idle_add([](gpointer) -> gboolean {
        int a = g_state.restored ? g_state.saved.active : 0;
        mark_active(g_state.lister[a].get());
        g_state.lister[a]->grab_list_focus();
        return G_SOURCE_REMOVE;
    }, nullptr);
}

} // namespace

// `opusfm --askpass [prompt]`: a graphical password window for `sudo -A` (SUDO_ASKPASS). Prints the
// typed password on stdout; exit code 1 when cancelled.
// opusfm --edit FILE…: only the editor of OpusFM (F4), each file in its own window; OpusFM's editor font and word
// wrap; root files are saved through sudo (the password window). Used by fugis-portage for /etc/portage.
// opusfm -v FILE…: the built-in viewer that OpusFM itself opens for that file (pictures, Markdown, video and music,
// else the text viewer), without the file manager; the system can take OpusFM as the program for pictures
// (org.example.OpusFM.viewer.desktop)
bool g_cli_view = false;

void cli_view(const std::string &p) {
    gchar *ct = g_content_type_guess(p.c_str(), nullptr, 0, nullptr);
    bool image = ct && g_str_has_prefix(ct, "image/");
    bool media = ct && (g_str_has_prefix(ct, "video/") || g_str_has_prefix(ct, "audio/"));
    g_free(ct);
    if (mdview::is_markdown(p)) mdview::open(nullptr, p);
    else if (media && mpvview::embedded()) mpvview::open(nullptr, p);
    else if (image) imageview::open(nullptr, p);
    else textedit::open(nullptr, p, false);
}

int run_edit_cli(int n, char **files, bool view = false) {
    g_cli_view = view;
    static std::vector<std::string> paths;
    for (int i = 0; i < n; ++i) {
        char *abs = g_canonicalize_filename(files[i], nullptr);
        paths.push_back(abs);
        g_free(abs);
    }
    if (paths.empty()) {
        std::fprintf(stderr, view ? "usage: opusfm --view FILE…  (or -v FILE…)\n" : "usage: opusfm --edit FILE…  (or -e FILE…)\n");
        return 2;
    }
    GtkApplication *app = gtk_application_new(view ? "org.example.OpusFM.Viewer" : "org.example.OpusFM.Editor",
                                              G_APPLICATION_NON_UNIQUE);
    g_signal_connect(app, "activate", G_CALLBACK(+[](GApplication *a, gpointer) {
        bcfg::Config c;
        bcfg::load(c);
        textedit::set_wrap(c.text_wrap == "1");
        std::string css;
        if (std::string f = font_css(c.font_code); !f.empty())
            css += "textview.opusfm-code, textview.opusfm-code text { " + f + " }\n";
        if (!c.ui_caret.empty()) css += "textview, textview text { caret-color: " + c.ui_caret + "; }\n";
        if (!css.empty()) {
            GtkCssProvider *cp = gtk_css_provider_new();
            gtk_css_provider_load_from_string(cp, css.c_str());
            gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                                       GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
            g_object_unref(cp);
        }
        GtkIconTheme *th = gtk_icon_theme_get_for_display(gdk_display_get_default());
#ifdef OPUSFM_DOCDIR
        gtk_icon_theme_add_search_path(th, OPUSFM_DOCDIR "/icons");
#endif
        gtk_icon_theme_add_search_path(th, "/usr/share/opusfm/icons");
        for (const auto &p : paths) {
            if (g_cli_view) cli_view(p);
            else textedit::open(nullptr, p, true);
        }
        g_application_hold(a);                        // the editor windows are not the application's: it waits for them
        g_timeout_add(500, [](gpointer app) -> gboolean {
            if (g_list_model_get_n_items(gtk_window_get_toplevels()) > 0 || textedit::waiting()) return G_SOURCE_CONTINUE;
            g_application_release(G_APPLICATION(app));
            return G_SOURCE_REMOVE;
        }, a);
    }), nullptr);
    int status = g_application_run(G_APPLICATION(app), 1, files - 2);
    g_object_unref(app);
    return status;
}

int run_askpass(const char *prompt) {
    gtk_init();
    struct Ctx { GMainLoop *loop; GtkWidget *entry; bool ok; };
    Ctx ctx{g_main_loop_new(nullptr, FALSE), nullptr, false};

    // SSH asks questions this way too: "… (yes/no/[fingerprint])?" (answered with "yes" / "no"), or, with
    // SSH_ASKPASS_PROMPT=confirm, a confirmation (only the exit code counts). Then: Yes / No buttons, no field.
    std::string ptext = prompt ? prompt : "";
    const char *askmode = g_getenv("SSH_ASKPASS_PROMPT");
    bool confirm = askmode && std::strcmp(askmode, "confirm") == 0;
    bool yesno = !confirm && ptext.find("(yes/no") != std::string::npos;
    bool question = confirm || yesno;

    GtkWidget *win = gtk_window_new();
    dlgframe::header(GTK_WINDOW(win), question ? "OpusFM - question" : "OpusFM - password");
    gtk_window_set_resizable(GTK_WINDOW(win), FALSE);
    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 6);
    gtk_widget_set_margin_start(box, 14);
    gtk_widget_set_margin_end(box, 14);
    std::string text = prompt && *prompt ? prompt : "Password:";
    GtkWidget *label = gtk_label_new(text.c_str());
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 48);
    ctx.entry = gtk_password_entry_new();
    gtk_password_entry_set_show_peek_icon(GTK_PASSWORD_ENTRY(ctx.entry), TRUE);
    gtk_widget_set_size_request(ctx.entry, 340, -1);
    GtkWidget *row = dlgframe::button_row();
    GtkWidget *cancel = gtk_button_new_with_label(question ? "No" : "Cancel");
    GtkWidget *okb = gtk_button_new_with_label(question ? "Yes" : "OK");
    gtk_widget_add_css_class(okb, "suggested-action");
    gtk_box_append(GTK_BOX(row), cancel);
    gtk_box_append(GTK_BOX(row), okb);
    gtk_box_append(GTK_BOX(box), label);
    gtk_box_append(GTK_BOX(box), ctx.entry);
    gtk_widget_set_visible(ctx.entry, !question);
    gtk_box_append(GTK_BOX(outer), box);
    gtk_box_append(GTK_BOX(outer), row);
    gtk_window_set_child(GTK_WINDOW(win), outer);

    auto accept = +[](GtkWidget *, gpointer p) {
        Ctx *c = static_cast<Ctx *>(p);
        c->ok = true;
        g_main_loop_quit(c->loop);
    };
    auto reject = +[](GtkWidget *, gpointer p) { g_main_loop_quit(static_cast<Ctx *>(p)->loop); };
    g_signal_connect(okb, "clicked", G_CALLBACK(accept), &ctx);
    g_signal_connect(ctx.entry, "activate", G_CALLBACK(accept), &ctx);
    g_signal_connect(cancel, "clicked", G_CALLBACK(reject), &ctx);
    g_signal_connect(win, "close-request", G_CALLBACK(+[](GtkWindow *, gpointer p) -> gboolean {
        g_main_loop_quit(static_cast<Ctx *>(p)->loop);
        return TRUE;
    }), &ctx);

    gtk_window_present(GTK_WINDOW(win));
    gtk_widget_grab_focus(question ? okb : ctx.entry);
    g_main_loop_run(ctx.loop);

    int rc = 1;
    if (yesno) {                                       // ssh reads the answer
        std::printf("%s\n", ctx.ok ? "yes" : "no");
        std::fflush(stdout);
        rc = 0;
    } else if (confirm) {
        rc = ctx.ok ? 0 : 1;
    } else if (ctx.ok) {
        std::printf("%s\n", gtk_editable_get_text(GTK_EDITABLE(ctx.entry)));
        std::fflush(stdout);
        rc = 0;
    }
    gtk_window_destroy(GTK_WINDOW(win));
    return rc;
}

int add_magnet_cli(const char *link) {
    bcfg::Config c;
    bcfg::load(c);
    std::string pass = connections::has_keyring() ? connections::secret_lookup("torrent") : c.torrent_pass;
    torrentpane::set_server(c.torrent_url, c.torrent_user, pass);
    std::string msg;
    bool ok = false;
    if (torrentpane::available() && gtk_init_check()) {   // the window with its files, then the answer
        struct Ctx { GMainLoop *loop; bool *ok; std::string *msg; bool over; };
        Ctx ctx{g_main_loop_new(nullptr, FALSE), &ok, &msg, false};
        torrentpane::add_link(link, nullptr, [&ctx](bool o, const std::string &m) {
            *ctx.ok = o;
            *ctx.msg = m;
            ctx.over = true;
            g_main_loop_quit(ctx.loop);
        });
        if (!ctx.over) g_main_loop_run(ctx.loop);
        g_main_loop_unref(ctx.loop);
        if (ok && msg.empty()) return 0;                  // cancelled
    } else {
        ok = torrentpane::add_link_sync(link, &msg);
    }
    // the desktop's notification (swaync, mako, GNOME …): straight over D-Bus, notify-send only if that fails
    const char *title = ok ? "Torrent added" : "Torrent not added";
    bool shown = false;
    if (GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr)) {
        GVariantBuilder actions, hints;
        g_variant_builder_init(&actions, G_VARIANT_TYPE("as"));
        g_variant_builder_init(&hints, G_VARIANT_TYPE("a{sv}"));
        g_variant_builder_add(&hints, "{sv}", "desktop-entry", g_variant_new_string("org.example.OpusFM"));
        if (!ok) g_variant_builder_add(&hints, "{sv}", "urgency", g_variant_new_byte(2));
        GVariant *r = g_dbus_connection_call_sync(
            bus, "org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications",
            "Notify", g_variant_new("(susssasa{sv}i)", "OpusFM", 0u, "opusfm", title, msg.c_str(), &actions, &hints, 6000),
            G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NONE, 3000, nullptr, nullptr);
        if (r) { shown = true; g_variant_unref(r); }
        g_object_unref(bus);
    }
    if (!shown)
        if (gchar *ns = g_find_program_in_path("notify-send")) {
            const char *argv2[] = {ns, "-a", "OpusFM", "-i", "opusfm", title, msg.c_str(), nullptr};
            g_spawn_sync(nullptr, const_cast<char **>(argv2), nullptr, G_SPAWN_DEFAULT, nullptr, nullptr, nullptr, nullptr,
                         nullptr, nullptr);
            g_free(ns);
        }
    std::fprintf(ok ? stdout : stderr, "%s\n", msg.c_str());
    return ok ? 0 : 1;
}

// Harmless start-up noise on the terminal is kept out: GTK's "Cannot get portal …" (no xdg-desktop-portal, or one
// without that interface) and Mesa's "radv is not a conformant Vulkan implementation". Everything else is printed.
GLogWriterOutput quiet_log_writer(GLogLevelFlags level, const GLogField *fields, gsize n, gpointer data) {
    const char *domain = nullptr, *msg = nullptr;
    for (gsize i = 0; i < n; ++i) {
        if (g_strcmp0(fields[i].key, "GLIB_DOMAIN") == 0) domain = static_cast<const char *>(fields[i].value);
        else if (g_strcmp0(fields[i].key, "MESSAGE") == 0) msg = static_cast<const char *>(fields[i].value);
    }
    if (g_strcmp0(domain, "Gdk") == 0 && msg && g_str_has_prefix(msg, "Cannot get portal ")) return G_LOG_WRITER_HANDLED;
    // GDK says "Error 71 (Protocol error) dispatching to Wayland display" only as a message and then ends the
    // program (_exit, no crash handler): the messages of GDK / GTK go into debug.log too, so a report shows it.
    bool gtk_msg = (level & G_LOG_LEVEL_MESSAGE) && (g_strcmp0(domain, "Gdk") == 0 || g_strcmp0(domain, "Gtk") == 0);
    if (gtk_msg || (level & (G_LOG_LEVEL_ERROR | G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_WARNING)))   // into debug.log too (reports)
        dlog("%s %s: %s", (level & G_LOG_LEVEL_ERROR) ? "ERROR" : (level & G_LOG_LEVEL_CRITICAL) ? "CRITICAL"
                          : (level & G_LOG_LEVEL_WARNING) ? "WARNING" : "MESSAGE",
             domain ? domain : "?", msg ? msg : "");
    return g_log_writer_default(level, fields, n, data);
}

// The optional parts this OpusFM was built with (the header of the log, error reports).
std::string built_parts() {
    std::string p;
    auto add = [&](const char *s) { p += (p.empty() ? "" : " ") + std::string(s); };
    (void)add;                                       // built without any optional part: not used
#ifdef HAVE_CLAUDE
    add("claude");
#endif
#ifdef HAVE_OLLAMA
    add("ollama");
#endif
#ifdef HAVE_GITHUB
    add("github");
#endif
#ifdef HAVE_GTKSOURCEVIEW
    add("sourceview");
#endif
#ifdef HAVE_LIBMPV
    add("mpv");
#endif
#ifdef HAVE_LIBSECRET
    add("libsecret");
#endif
#ifdef HAVE_TAGLIB
    add("taglib");
#endif
#ifdef HAVE_TORRENT
    add("torrent");
#endif
#ifdef HAVE_TOX
    add("tox");
#endif
#ifdef HAVE_VTE
    add("vte");
#endif
#ifdef HAVE_WEBKIT
    add("webkit");
#endif
    return p;
}

int main(int argc, char **argv) {
    g_log_set_writer_func(quiet_log_writer, nullptr, nullptr);
    g_setenv("MESA_VK_IGNORE_CONFORMANCE_WARNING", "1", FALSE);   // Mesa's warning (a value set by the user wins)
    // WebKit draws by a timer, not by the vblank of a monitor (which may disconnect in its sleep)
    g_setenv("WEBKIT_FORCE_VBLANK_TIMER", "1", FALSE);
    if (argc > 1 && std::string(argv[1]) == "--askpass") return run_askpass(argc > 2 ? argv[2] : nullptr);
    // the editor alone: opusfm --edit FILE…, or short -e (his wish); a file not there yet opens empty, Save creates it
    if (argc > 1 && (std::string(argv[1]) == "--edit" || std::string(argv[1]) == "-e")) return run_edit_cli(argc - 2, argv + 2);
    // only the viewer: opusfm --view FILE…, or -v (his wish: OpusFM as the system's program for pictures)
    if (argc > 1 && (std::string(argv[1]) == "--view" || std::string(argv[1]) == "-v")) return run_edit_cli(argc - 2, argv + 2, true);
    if (argc > 1 && std::string(argv[1]) == "--version") {
        std::printf("OpusFM %s\n", OPUSFM_VERSION);
        return 0;
    }
    // opusfm "magnet:…" (the system, for a clicked magnet link; Settings → Services → Torrents): straight to
    // Transmission, no window; the answer as a desktop notification (notify-send) or on the terminal.
    // Also a .torrent file (a path or file://): what Firefox hands over for a downloaded one.
    if (argc > 1 && (g_str_has_prefix(argv[1], "magnet:") ||
                     ((g_str_has_prefix(argv[1], "http://") || g_str_has_prefix(argv[1], "https://") ||
                       g_str_has_prefix(argv[1], "file://") || argv[1][0] == '/') &&
                      (g_str_has_suffix(argv[1], ".torrent") || g_str_has_suffix(argv[1], ".TORRENT")))))
        return add_magnet_cli(argv[1]);
    char *cwd = g_get_current_dir();
    g_state.start[0] = argc > 1 ? argv[1] : cwd;
    g_state.start[1] = argc > 2 ? argv[2] : g_get_home_dir();
    g_state.start_given = {argc > 1, argc > 2};
    g_free(cwd);

    dbg::start(OPUSFM_VERSION, built_parts());     // the log (the last run's kept), the crash handler
    report::setup(OPUSFM_VERSION, built_parts());
    GtkApplication *app = gtk_application_new("org.example.OpusFM", G_APPLICATION_NON_UNIQUE);
    g_signal_connect(app, "activate", G_CALLBACK(on_app_activate), nullptr);
    // argc=1: paths are parsed above, GApplication must not treat them as files.
    int status = g_application_run(G_APPLICATION(app), 1, argv);
    dbg::finish();                                 // a normal end: the next start does not ask about a crash
    g_object_unref(app);
    g_state.bar.reset();
    g_state.path_bar.reset();
    g_state.media_bar.reset();
    g_state.lister = {};
    return status;
}
