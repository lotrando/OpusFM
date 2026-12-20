// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "connections.hh"

#include "askpass.hh"
#include "debuglog.hh"
#include "dlgframe.hh"
#include "fileops.hh"
#include "textutil.hh"

#include <fcntl.h>
#include <glib/gstdio.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

#ifdef HAVE_LIBSECRET
#include <libsecret/secret.h>
#endif

namespace connections {

namespace {

enum Scheme { kSftp, kFtp, kSmb, kDav, kDavs, kSchemeCount };       // the order of the three lists below
const char *const kSchemes[] = {"sftp", "ftp", "smb", "dav", "davs"};
const char *const kSchemeNames[] = {"SFTP (SSH)", "FTP", "SMB (Windows share)", "WebDAV", "WebDAV (secure)", nullptr};
const int kDefaultPorts[] = {22, 21, 0, 80, 443};

struct Entry {
    std::string name, group, host, user, folder;
    int scheme = kSftp, port = 0;
    bool pw_saved = false;              // the password is in the keyring (never in the .conf)
    bool cifs = false;                  // SMB: mounted by the kernel (mount.cifs) instead of gvfs
    std::string mountpoint;             // CIFS: where ("" = ~/Network/<name>)
};

struct Dlg {
    GtkWidget *win = nullptr, *list = nullptr, *name = nullptr, *proto = nullptr, *host = nullptr, *port = nullptr,
              *user = nullptr, *folder = nullptr, *url = nullptr, *group = nullptr, *pass = nullptr,
              *savepw = nullptr, *cifs = nullptr, *mountpoint = nullptr;
    std::vector<Entry> items;
    std::vector<int> row_item;          // list row -> index in items (-1: a group heading)
    int current = -1;
    bool loading = false;
    bool in_keyring = false;            // the list is kept in the keyring (the file only says so)
    bool keyring_unread = false;        // … but it could not be read: never save over it
    std::function<void(const std::string &, const std::string &)> connect;
};

enum class ListRead { Ok, Missing, Failed };     // Missing: the keyring is open and has no list; Failed: it could not be asked
bool g_quiet = false;                        // servers() for the palette: never wait for the keyring (see there)

#ifdef HAVE_LIBSECRET
SecretSchema make_schema(const char *name, const char *attribute) {
    SecretSchema sc{};                           // everything zeroed, so no unset "reserved" members
    sc.name = name;
    sc.flags = SECRET_SCHEMA_NONE;
    sc.attributes[0].name = attribute;
    sc.attributes[0].type = SECRET_SCHEMA_ATTRIBUTE_STRING;
    return sc;
}
const SecretSchema *pw_schema() {
    static const SecretSchema schema = make_schema("org.opusfm.Connection", "name");
    return &schema;
}
// The default keyring locked (after a login without its automatic unlock): ask the system to unlock it; gnome-keyring
// shows its own password window (gcr-prompter). Asked at most once per run while it stays locked (a cancel
// must not make every lookup ask again). True: the default keyring is there and open.
bool ensure_unlocked() {
    static bool asked = false;
    GError *err = nullptr;
    SecretService *svc = secret_service_get_sync(SECRET_SERVICE_NONE, nullptr, &err);
    if (!svc) { g_clear_error(&err); return false; }
    SecretCollection *col = secret_collection_for_alias_sync(svc, SECRET_COLLECTION_DEFAULT, SECRET_COLLECTION_NONE,
                                                             nullptr, &err);
    g_clear_error(&err);
    bool open = false;
    if (col && secret_collection_get_locked(col) && !asked) {
        asked = true;
        dlog("keyring: the default collection is locked, asking to unlock it");
        GList *objs = g_list_append(nullptr, col);
        GList *unlocked = nullptr;
        secret_service_unlock_sync(svc, objs, nullptr, &unlocked, &err);
        dlog("keyring: unlock %s", err ? err->message : (unlocked ? "done" : "cancelled"));
        g_clear_error(&err);
        open = unlocked != nullptr;
        g_list_free_full(unlocked, g_object_unref);
        g_list_free(objs);
    }
    open = open || (col && !secret_collection_get_locked(col));
    if (col) g_object_unref(col);
    g_object_unref(svc);
    return open;
}

bool pw_store(const std::string &name, const std::string &pw) {
    ensure_unlocked();
    GError *err = nullptr;
    std::string label = "OpusFM: " + name;
    bool ok = secret_password_store_sync(pw_schema(), SECRET_COLLECTION_DEFAULT, label.c_str(), pw.c_str(), nullptr, &err,
                                         "name", name.c_str(), nullptr);
    if (err) g_error_free(err);
    return ok;
}
std::string pw_lookup(const std::string &name) {
    ensure_unlocked();
    GError *err = nullptr;
    gchar *p = secret_password_lookup_sync(pw_schema(), nullptr, &err, "name", name.c_str(), nullptr);
    std::string r = p ? p : "";
    if (p) secret_password_free(p);
    if (err) g_error_free(err);
    return r;
}
void pw_clear(const std::string &name) {
    GError *err = nullptr;
    secret_password_clear_sync(pw_schema(), nullptr, &err, "name", name.c_str(), nullptr);
    if (err) g_error_free(err);
}
// The whole list of servers (the text of connections.conf) as one secret of the keyring: the keyring encrypts it,
// the file on disk only says where the list is.
const SecretSchema *list_schema() {
    static const SecretSchema schema = make_schema("org.opusfm.ConnectionList", "kind");
    return &schema;
}
std::string g_list_cache;                    // the last text read or written: the keyring is asked once per run
bool list_store(const std::string &text) {
    ensure_unlocked();
    GError *err = nullptr;
    bool ok = secret_password_store_sync(list_schema(), SECRET_COLLECTION_DEFAULT, "OpusFM: saved servers", text.c_str(),
                                         nullptr, &err, "kind", "connections", nullptr);
    if (err) g_error_free(err);
    if (ok) g_list_cache = text;
    return ok;
}
ListRead list_lookup(std::string &out) {
    if (!g_list_cache.empty()) { out = g_list_cache; return ListRead::Ok; }
    if (g_quiet) return ListRead::Failed;        // not read yet: the palette does not wait (servers() reads it aside)
    bool open = ensure_unlocked();
    GError *err = nullptr;
    gchar *p = secret_password_lookup_sync(list_schema(), nullptr, &err, "kind", "connections", nullptr);
    bool asked = open && !err;                   // a locked keyring answers "nothing" without an error
    out = p ? p : "";
    if (p) secret_password_free(p);
    if (err) g_error_free(err);
    if (out.empty()) return asked ? ListRead::Missing : ListRead::Failed;
    g_list_cache = out;
    return ListRead::Ok;
}
constexpr bool kHaveKeyring = true;
#else
bool list_store(const std::string &) { return false; }
ListRead list_lookup(std::string &) { return ListRead::Failed; }
bool pw_store(const std::string &, const std::string &) { return false; }
std::string pw_lookup(const std::string &) { return ""; }
void pw_clear(const std::string &) {}
constexpr bool kHaveKeyring = false;
#endif

// The password of a server. "torrent" and "github" are the names under which OpusFM keeps the passwords of its own
// modules (secret_store): a server called so must not write over them.
bool server_pw_store(const std::string &name, const std::string &pw) {
    return name != "torrent" && name != "github" && pw_store(name, pw);
}

std::string ini_path() {
    gchar *dir = g_build_filename(g_get_user_config_dir(), "opusfm", nullptr);
    g_mkdir_with_parents(dir, 0755);
    gchar *p = g_build_filename(dir, "connections.conf", nullptr);
    std::string s = p;
    g_free(p);
    g_free(dir);
    return s;
}

void sort_items(Dlg *d) {
    std::stable_sort(d->items.begin(), d->items.end(), [](const Entry &a, const Entry &b) {
        if (a.group != b.group) return a.group < b.group;        // no group first
        return a.name < b.name;
    });
}

constexpr const char *kMarker =
    "# OpusFM: the saved servers are kept encrypted in the system keyring (\"OpusFM: saved servers\").\n"
    "# This file only says so; without the keyring of this user the list cannot be read.\n"
    "[opusfm]\nstored=keyring\n";

enum class Saved { Keyring, PlainFile, Failed };
Saved save(Dlg *d);

void load(Dlg *d) {
    d->items.clear();
    d->in_keyring = d->keyring_unread = false;
    GKeyFile *kf = g_key_file_new();
    bool loaded = g_key_file_load_from_file(kf, ini_path().c_str(), G_KEY_FILE_NONE, nullptr);
    if (loaded) {
        gchar *st = g_key_file_get_string(kf, "opusfm", "stored", nullptr);
        d->in_keyring = g_strcmp0(st, "keyring") == 0;
        g_free(st);
    }
    bool plain_list = loaded && !d->in_keyring;          // an older file with the servers in plain text
    if (d->in_keyring) {                                  // the real list: from the keyring
        std::string text;
        g_key_file_free(kf);
        kf = g_key_file_new();
        ListRead r = list_lookup(text);
        loaded = r == ListRead::Ok && g_key_file_load_from_data(kf, text.c_str(), text.size(), G_KEY_FILE_NONE, nullptr);
        d->keyring_unread = r == ListRead::Failed;       // locked: show nothing, change nothing
    }
    if (loaded) {
        gsize n = 0;
        gchar **groups = g_key_file_get_groups(kf, &n);
        for (gsize i = 0; i < n; ++i) {
            const char *g = groups[i];
            auto str = [&](const char *k) {
                gchar *v = g_key_file_get_string(kf, g, k, nullptr);
                std::string s = v ? v : "";
                g_free(v);
                return s;
            };
            Entry e;
            e.name = g;
            e.host = str("host");
            e.user = str("user");
            e.folder = str("folder");
            e.group = str("group");
            e.pw_saved = str("password") == "keyring";
            e.cifs = str("cifs") == "1";
            e.mountpoint = str("mountpoint");
            std::string sch = str("protocol");
            for (int k = 0; k < kSchemeCount; ++k)
                if (sch == kSchemes[k]) e.scheme = k;
            e.port = g_key_file_get_integer(kf, g, "port", nullptr);
            d->items.push_back(e);
        }
        sort_items(d);
        g_strfreev(groups);
    }
    g_key_file_free(kf);
    if (plain_list && kHaveKeyring && !d->items.empty() && !g_quiet) save(d);   // an older plain file: into the keyring now
}

Saved save(Dlg *d) {
    if (d->keyring_unread) return Saved::Failed;         // the list in the keyring was not read: keep it as it is
    GKeyFile *kf = g_key_file_new();
    for (const Entry &e : d->items) {
        g_key_file_set_string(kf, e.name.c_str(), "protocol", kSchemes[e.scheme]);
        g_key_file_set_string(kf, e.name.c_str(), "host", e.host.c_str());
        g_key_file_set_integer(kf, e.name.c_str(), "port", e.port);
        g_key_file_set_string(kf, e.name.c_str(), "user", e.user.c_str());
        g_key_file_set_string(kf, e.name.c_str(), "folder", e.folder.c_str());
        if (e.cifs) g_key_file_set_string(kf, e.name.c_str(), "cifs", "1");
        if (!e.mountpoint.empty()) g_key_file_set_string(kf, e.name.c_str(), "mountpoint", e.mountpoint.c_str());
        if (!e.group.empty()) g_key_file_set_string(kf, e.name.c_str(), "group", e.group.c_str());
        if (e.pw_saved) g_key_file_set_string(kf, e.name.c_str(), "password", "keyring");
    }
    gchar *text = g_key_file_to_data(kf, nullptr, nullptr);
    std::string body = text && *text ? text : "# no servers\n";   // never empty: empty would read as "not found"
    g_free(text);
    g_key_file_free(kf);
    auto write_file = [](const char *what) {             // readable only by this user
        return g_file_set_contents_full(ini_path().c_str(), what, -1, G_FILE_SET_CONTENTS_CONSISTENT, 0600, nullptr);
    };
    if (list_store(body)) {
        if (!write_file(kMarker)) return Saved::Failed;
        d->in_keyring = true;
        return Saved::Keyring;
    }
    if (d->in_keyring) return Saved::Failed;             // never from the keyring back into a plain file
    return write_file(body.c_str()) ? Saved::PlainFile : Saved::Failed;
}

// What to tell the user about a save ("" = all is well).
const char *save_note(const Dlg *d, Saved s) {
    if (d->keyring_unread)
        return "Not saved: the list in the system keyring could not be read. Open the keyring and this window again.";
    if (s == Saved::Failed) return "Not saved: the system keyring or the file did not take the list of servers.";
    if (s == Saved::PlainFile && kHaveKeyring) return "Saved without encryption: the system keyring is not available.";
    return "";
}

std::string make_url(const Entry &e) {
    std::string u = kSchemes[e.scheme];
    u += "://";
    if (!e.user.empty()) {
        gchar *eu = g_uri_escape_string(e.user.c_str(), nullptr, FALSE);
        u += eu;
        g_free(eu);
        u += "@";
    }
    u += e.host;
    if (e.port > 0) u += ":" + std::to_string(e.port);
    std::string f = e.folder;
    if (f.empty() || f[0] != '/') f = "/" + f;
    gchar *ef = g_uri_escape_string(f.c_str(), "/", TRUE);
    u += ef;
    g_free(ef);
    return u;
}

std::string text_of(GtkWidget *w) { return gtk_editable_get_text(GTK_EDITABLE(w)); }

std::string trim(std::string s) {
    size_t a = s.find_first_not_of(" \t");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t");
    return s.substr(a, b - a + 1);
}

// The name is the [group] of an ini file: no brackets, no line breaks.
std::string ini_name(std::string name) {
    for (char &c : name)
        if (c == '[' || c == ']' || c == '\n') c = ' ';
    return name;
}

int find_name(const Dlg *d, const std::string &name) {         // -1: no such server
    for (size_t i = 0; i < d->items.size(); ++i)
        if (d->items[i].name == name) return (int)i;
    return -1;
}

Entry read_form(Dlg *d) {
    Entry e;
    e.scheme = (int)gtk_drop_down_get_selected(GTK_DROP_DOWN(d->proto));
    if (e.scheme < 0 || e.scheme >= kSchemeCount) e.scheme = kSftp;
    e.host = trim(text_of(d->host));
    e.name = ini_name(trim(text_of(d->name)));
    if (e.name.empty()) e.name = ini_name(e.host);
    e.port = atoi(text_of(d->port).c_str());
    e.user = trim(text_of(d->user));
    e.folder = trim(text_of(d->folder));
    e.group = trim(text_of(d->group));
    e.cifs = d->cifs && gtk_check_button_get_active(GTK_CHECK_BUTTON(d->cifs));
    if (d->mountpoint) e.mountpoint = trim(text_of(d->mountpoint));
    return e;
}

void update_url(Dlg *d) {
    if (d->cifs) {                                // the CIFS options belong to SMB only
        bool smb = gtk_drop_down_get_selected(GTK_DROP_DOWN(d->proto)) == kSmb;
        gtk_widget_set_sensitive(d->cifs, smb);
        gtk_widget_set_sensitive(d->mountpoint, smb && gtk_check_button_get_active(GTK_CHECK_BUTTON(d->cifs)));
    }
    if (d->loading) return;
    Entry e = read_form(d);
    gtk_label_set_text(GTK_LABEL(d->url), e.host.empty() ? "" : make_url(e).c_str());
}

void fill_form(Dlg *d, const Entry &e) {
    d->loading = true;
    gtk_editable_set_text(GTK_EDITABLE(d->name), e.name.c_str());
    gtk_drop_down_set_selected(GTK_DROP_DOWN(d->proto), e.scheme);
    gtk_editable_set_text(GTK_EDITABLE(d->host), e.host.c_str());
    gtk_editable_set_text(GTK_EDITABLE(d->port), e.port > 0 ? std::to_string(e.port).c_str() : "");
    gtk_editable_set_text(GTK_EDITABLE(d->user), e.user.c_str());
    gtk_editable_set_text(GTK_EDITABLE(d->folder), e.folder.c_str());
    gtk_editable_set_text(GTK_EDITABLE(d->group), e.group.c_str());
    gtk_check_button_set_active(GTK_CHECK_BUTTON(d->cifs), e.cifs);
    gtk_editable_set_text(GTK_EDITABLE(d->mountpoint), e.mountpoint.c_str());
    gtk_editable_set_text(GTK_EDITABLE(d->pass), "");
    gtk_entry_set_placeholder_text(GTK_ENTRY(d->pass), e.pw_saved ? "(saved in the keyring)" : "");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(d->savepw), e.pw_saved);
    d->loading = false;
    update_url(d);
}

void rebuild_list(Dlg *d) {
    while (GtkWidget *c = gtk_widget_get_first_child(d->list)) gtk_list_box_remove(GTK_LIST_BOX(d->list), c);
    d->row_item.clear();
    std::string last_group;
    for (size_t i = 0; i < d->items.size(); ++i) {
        const Entry &e = d->items[i];
        bool heading = !e.group.empty() && e.group != last_group;
        last_group = e.group;
        if (heading) {
            GtkWidget *h = gtk_label_new(e.group.c_str());
            gtk_label_set_xalign(GTK_LABEL(h), 0);
            gtk_widget_add_css_class(h, "heading");
            gtk_widget_set_margin_start(h, 6);
            gtk_widget_set_margin_top(h, 8);
            gtk_widget_set_margin_bottom(h, 2);
            gtk_list_box_append(GTK_LIST_BOX(d->list), h);
            GtkListBoxRow *hr = gtk_list_box_get_row_at_index(GTK_LIST_BOX(d->list), (int)d->row_item.size());
            gtk_list_box_row_set_selectable(hr, FALSE);
            gtk_list_box_row_set_activatable(hr, FALSE);
            d->row_item.push_back(-1);
        }
        GtkWidget *l = gtk_label_new(e.name.c_str());
        gtk_label_set_xalign(GTK_LABEL(l), 0);
        gtk_widget_set_margin_start(l, e.group.empty() ? 6 : 16);
        gtk_widget_set_margin_end(l, 6);
        gtk_widget_set_margin_top(l, 4);
        gtk_widget_set_margin_bottom(l, 4);
        gtk_list_box_append(GTK_LIST_BOX(d->list), l);
        d->row_item.push_back((int)i);
    }
    for (size_t r = 0; r < d->row_item.size(); ++r)
        if (d->row_item[r] == d->current && d->current >= 0) {
            gtk_list_box_select_row(GTK_LIST_BOX(d->list), gtk_list_box_get_row_at_index(GTK_LIST_BOX(d->list), (int)r));
            break;
        }
}

bool name_taken(const Dlg *d, const std::string &name) {       // by another server than the selected one
    int i = find_name(d, name);
    return i >= 0 && i != d->current;
}

void set_note(Dlg *d, const std::string &text) { gtk_label_set_text(GTK_LABEL(d->url), text.c_str()); }

// Saves the form as the selected server, or as a new one. False: nothing was saved, the reason is shown.
bool do_save(Dlg *d) {
    Entry e = read_form(d);
    if (e.host.empty()) { set_note(d, "Enter the host."); return false; }
    int idx = d->current >= 0 && d->current < (int)d->items.size() ? d->current : -1;
    if (name_taken(d, e.name)) {                               // never over another server
        set_note(d, "Not saved: there is already a server named \"" + e.name + "\". Choose another name.");
        return false;
    }
    std::string old_name = idx >= 0 ? d->items[idx].name : "";
    bool was_saved = idx >= 0 && d->items[idx].pw_saved;

    // password: the keyring is the only place it is kept
    std::string pw = text_of(d->pass);
    bool want = kHaveKeyring && gtk_check_button_get_active(GTK_CHECK_BUTTON(d->savepw));
    bool renamed = was_saved && old_name != e.name;
    bool pw_failed = false;
    if (want && pw.empty() && was_saved && !renamed) {
        e.pw_saved = true;                                           // nothing new: it stays as it is
    } else if (want && (!pw.empty() || was_saved)) {
        if (pw.empty()) pw = pw_lookup(old_name);                    // the saved one follows a rename
        e.pw_saved = !pw.empty() && server_pw_store(e.name, pw);
        pw_failed = !e.pw_saved;
    }

    std::vector<Entry> before = d->items;
    if (idx >= 0) d->items[idx] = e;
    else d->items.push_back(e);
    sort_items(d);
    Saved s = save(d);
    if (s == Saved::Failed) {
        d->items = std::move(before);
        set_note(d, save_note(d, s));
        return false;
    }
    if (was_saved && (!want || (renamed && e.pw_saved))) pw_clear(old_name);   // only now: the new list is safe
    d->current = find_name(d, e.name);
    d->loading = true;
    rebuild_list(d);
    d->loading = false;
    set_note(d, pw_failed ? "Saved, but the keyring did not take the password." : save_note(d, s));
    return true;
}

// ---- SMB through the kernel (mount.cifs) ----------------------------------------------------------------

std::string unescape_mount_field(std::string s) {        // /proc/mounts and fstab write a space as \040
    for (size_t i; (i = s.find("\\040")) != std::string::npos;) s.replace(i, 4, " ");
    return s;
}

// The mount point in /proc/mounts: its file system type ("" = not mounted).
std::string mounted_type(const std::string &mp) {
    gchar *txt = nullptr;
    std::string type;
    if (g_file_get_contents("/proc/mounts", &txt, nullptr, nullptr)) {
        std::istringstream is(txt);
        std::string line;
        while (std::getline(is, line)) {
            std::istringstream ls(line);
            std::string dev, dir, t;
            ls >> dev >> dir >> t;
            if (unescape_mount_field(dir) == mp) type = t;          // the last one wins (mounted over)
        }
        g_free(txt);
    }
    return type;
}

// /etc/fstab has the mount point with a "user" / "users" / "owner" option: a normal user may mount it.
bool user_fstab(const std::string &mp) {
    gchar *txt = nullptr;
    bool found = false;
    if (g_file_get_contents("/etc/fstab", &txt, nullptr, nullptr)) {
        std::istringstream is(txt);
        std::string line;
        while (!found && std::getline(is, line)) {
            std::istringstream ls(line);
            std::string dev, dir, t, opts;
            ls >> dev >> dir >> t >> opts;
            if (dev.empty() || dev[0] == '#' || unescape_mount_field(dir) != mp) continue;
            std::string o = "," + opts + ",";
            found = o.find(",user,") != std::string::npos || o.find(",users,") != std::string::npos ||
                    o.find(",owner,") != std::string::npos || o.find(",user=") != std::string::npos;
        }
        g_free(txt);
    }
    return found;
}

// Runs a command (mount / umount, maybe through sudo -A with the graphical password window) without blocking the
// window; `fin` gets success and what the command wrote to stderr.
struct RunCtx {
    std::function<void(bool, const std::string &)> fin;
    std::string remove_after;            // a file to delete when the command is done (the credentials)
};

void run_cmd(const std::vector<std::string> &args, std::function<void(bool, const std::string &)> fin,
             const std::string &remove_after = "") {
    GSubprocessLauncher *l = g_subprocess_launcher_new(
        static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_PIPE));
    std::string ap = askpass::program();
    if (!ap.empty()) g_subprocess_launcher_setenv(l, "SUDO_ASKPASS", ap.c_str(), TRUE);
    std::vector<const char *> av;
    for (const auto &a : args) av.push_back(a.c_str());
    av.push_back(nullptr);
    GError *err = nullptr;
    GSubprocess *sp = g_subprocess_launcher_spawnv(l, av.data(), &err);
    g_object_unref(l);
    if (!sp) {
        std::string why = err ? err->message : "cannot start";
        if (err) g_error_free(err);
        if (!remove_after.empty()) g_unlink(remove_after.c_str());
        fin(false, why);
        return;
    }
    auto *ctx = new RunCtx{std::move(fin), remove_after};
    g_subprocess_communicate_utf8_async(sp, nullptr, nullptr, [](GObject *src, GAsyncResult *res, gpointer p) {
        auto *c = static_cast<RunCtx *>(p);
        char *errout = nullptr;
        GError *e = nullptr;
        bool done = g_subprocess_communicate_utf8_finish(G_SUBPROCESS(src), res, nullptr, &errout, &e);
        bool ok = done && g_subprocess_get_successful(G_SUBPROCESS(src));
        std::string text = errout ? errout : (e ? e->message : "");
        g_free(errout);
        if (e) g_error_free(e);
        if (!c->remove_after.empty()) g_unlink(c->remove_after.c_str());
        g_object_unref(src);
        c->fin(ok, text);
        delete c;
    }, ctx);
}

void cifs_mount(const Entry &e, const std::string &pw, GtkWindow *parent, std::function<void(const std::string &)> done) {
    std::string mp = e.mountpoint.empty() ? std::string(g_get_home_dir()) + "/Network/" + (e.name.empty() ? e.host : e.name)
                                          : textutil::expand_home(e.mountpoint);
    while (mp.size() > 1 && mp.back() == '/') mp.pop_back();
    if (!mounted_type(mp).empty()) { done(mp); return; }          // already mounted: just go there
    std::string share = e.folder;
    while (!share.empty() && share[0] == '/') share.erase(0, 1);
    if (share.empty()) {
        fileops::show_message(parent, "CIFS", "Enter the name of the shared folder in Folder (e.g. Public or Data/Photos).");
        return;
    }
    std::string unc = "//" + e.host + "/" + share;
    g_mkdir_with_parents(mp.c_str(), 0755);                        // in the home folder this works without root
    auto fin = [mp, unc, parent, done](bool ok, const std::string &why) {
        if (ok) { done(mp); return; }
        std::string msg = "Cannot mount " + unc + " on " + mp + ".\n\n" + why;
        if (why.find("cifs") != std::string::npos && why.find("unknown") != std::string::npos)
            msg += "\n(The kernel / system needs CIFS support: net-fs/cifs-utils and CONFIG_CIFS.)";
        fileops::show_message(parent, "CIFS", msg);
    };
    if (user_fstab(mp)) {                                           // /etc/fstab allows it: no password needed
        run_cmd({"mount", mp}, fin);
        return;
    }
    // The login goes to a file only the user can read (not on the command line, where everyone could see it).
    std::string opts, cred;
    if (e.user.empty()) {
        opts = "guest";
    } else {
        std::string user = e.user, domain;
        size_t bs = user.find('\\');
        if (bs != std::string::npos) { domain = user.substr(0, bs); user = user.substr(bs + 1); }
        std::string body = "username=" + user + "\npassword=" + pw + "\n" + (domain.empty() ? "" : "domain=" + domain + "\n");
        std::string tmpl = std::string(g_get_user_runtime_dir()) + "/opusfm-cifs-XXXXXX";
        std::vector<char> buf(tmpl.begin(), tmpl.end());
        buf.push_back('\0');
        int fd = g_mkstemp_full(buf.data(), O_RDWR, 0600);
        if (fd < 0) { fileops::show_message(parent, "CIFS", "Cannot write the login file in " + std::string(g_get_user_runtime_dir())); return; }
        ssize_t w = write(fd, body.data(), body.size());
        close(fd);
        cred = buf.data();
        if (w != static_cast<ssize_t>(body.size())) { g_unlink(cred.c_str()); fileops::show_message(parent, "CIFS", "Cannot write the login file."); return; }
        opts = "credentials=" + cred;
    }
    opts += ",uid=" + std::to_string(getuid()) + ",gid=" + std::to_string(getgid()) + ",iocharset=utf8";
    if (e.port > 0) opts += ",port=" + std::to_string(e.port);
    run_cmd({"sudo", "-A", "mount", "-t", "cifs", unc, mp, "-o", opts}, fin, cred);
}

void do_connect(Dlg *d) {
    Entry e = read_form(d);
    if (e.host.empty()) return;
    std::string url = make_url(e);
    std::string pw = text_of(d->pass);
    GtkWindow *parent = gtk_window_get_transient_for(GTK_WINDOW(d->win));
    if (name_taken(d, e.name)) { do_save(d); return; }       // it says why
    if (!do_save(d))                              // connecting also saves the entry; without a keyring it connects anyway
        fileops::show_message(parent, "Connections", gtk_label_get_text(GTK_LABEL(d->url)));
    if (pw.empty() && d->current >= 0 && d->current < (int)d->items.size() && d->items[d->current].pw_saved)
        pw = pw_lookup(d->items[d->current].name);
    auto cb = d->connect;
    gtk_window_destroy(GTK_WINDOW(d->win));
    if (e.scheme == kSmb && e.cifs) {              // SMB through the kernel: the panel goes to the mount point
        cifs_mount(e, pw, parent, [cb](const std::string &dir) { if (cb) cb("file://" + dir, ""); });
        return;
    }
    if (cb) cb(url, pw);
}

void do_new(Dlg *d) {
    d->current = -1;
    gtk_list_box_unselect_all(GTK_LIST_BOX(d->list));
    Entry e;
    fill_form(d, e);
    gtk_widget_grab_focus(d->name);
}

void do_delete(Dlg *d) {
    if (d->current < 0 || d->current >= (int)d->items.size()) return;
    Entry gone = d->items[d->current];
    d->items.erase(d->items.begin() + d->current);
    Saved s = save(d);
    if (s == Saved::Failed) {
        d->items.insert(d->items.begin() + d->current, gone);
        set_note(d, save_note(d, s));
        return;
    }
    if (gone.pw_saved) pw_clear(gone.name);
    d->current = -1;
    rebuild_list(d);
    do_new(d);
    set_note(d, save_note(d, s));
}

// Saves and shows the servers an import added; returns what to tell the user.
std::string finish_import(Dlg *d, const std::string &said) {
    sort_items(d);
    Saved s = save(d);
    d->current = -1;
    rebuild_list(d);
    std::string note = save_note(d, s);
    return note.empty() ? said : said + ". " + note;
}

// Hosts of ~/.ssh/config become SFTP entries named after the alias; ssh itself then applies the config of that host
// (IdentityFile, port, user, ProxyJump ...), so key logins work without anything stored here.
void do_import_ssh(Dlg *d) {
    gchar *path = g_build_filename(g_get_home_dir(), ".ssh", "config", nullptr);
    gchar *text = nullptr;
    bool ok = g_file_get_contents(path, &text, nullptr, nullptr);
    g_free(path);
    if (!ok) return;
    std::vector<Entry> found;
    bool open_host = false;
    std::string data = text;
    g_free(text);
    size_t pos = 0;
    while (pos <= data.size()) {
        size_t nl = data.find('\n', pos);
        std::string line = trim(data.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos));
        pos = nl == std::string::npos ? data.size() + 1 : nl + 1;
        if (line.empty() || line[0] == '#') continue;
        size_t sp = line.find_first_of(" \t=");
        if (sp == std::string::npos) continue;
        std::string key = line.substr(0, sp);
        std::string val = trim(line.substr(line.find_first_not_of(" \t=", sp) == std::string::npos
                                               ? line.size() : line.find_first_not_of(" \t=", sp)));
        for (char &c : key) c = (char)g_ascii_tolower(c);
        if (key == "host") {
            open_host = false;
            std::string first = val.substr(0, val.find_first_of(" \t"));
            if (!first.empty() && first.find_first_of("*?!") == std::string::npos) {
                Entry e;
                e.name = first;
                e.host = first;          // the alias: ssh resolves HostName, port and key from the config
                e.group = "SSH config";
                found.push_back(e);
                open_host = true;
            }
        } else if (open_host && !found.empty()) {
            if (key == "user") found.back().user = val;
            else if (key == "port") found.back().port = atoi(val.c_str());
        }
    }
    int added = 0;
    for (Entry &e : found) {
        e.name = ini_name(e.name);
        if (find_name(d, e.name) < 0) { d->items.push_back(e); ++added; }
    }
    set_note(d, added ? finish_import(d, "Imported " + std::to_string(added) + " host(s) from ~/.ssh/config")
                      : "Nothing new in ~/.ssh/config");
}

// ---- FileZilla: sitemanager.xml (~/.config/filezilla/ or an export) -------------------------------------------------
struct FzParse {
    std::vector<std::string> path;            // element names
    std::vector<std::string> folders;
    std::vector<int> folder_named;            // 1 once the text of the <Folder> was read
    Entry cur;
    std::string text, pw, pw_enc, remote_dir;
    int protocol = 0;
    bool in_server = false;
    std::vector<Entry> out;
    std::vector<std::string> pws;
};

// "1 0 4 home 3 foo" -> /home/foo  (type, flag, then length-prefixed segments)
std::string fz_remote_dir(const std::string &s) {
    size_t pos = 0;
    for (int skip = 0; skip < 2; ++skip) {
        size_t sp = s.find(' ', pos);
        if (sp == std::string::npos) return "";
        pos = sp + 1;
    }
    std::string out;
    while (pos < s.size()) {
        size_t sp = s.find(' ', pos);
        if (sp == std::string::npos) break;
        int n = atoi(s.substr(pos, sp - pos).c_str());
        pos = sp + 1;
        if (n < 0 || pos + n > s.size()) break;
        out += "/" + s.substr(pos, n);
        pos += n + 1;
    }
    return out;
}

void fz_start(GMarkupParseContext *, const gchar *name, const gchar **an, const gchar **av, gpointer p, GError **) {
    auto *f = static_cast<FzParse *>(p);
    std::string n = name;
    f->path.push_back(n);
    f->text.clear();
    if (n == "Folder") { f->folders.push_back(""); f->folder_named.push_back(0); }
    else if (n == "Server") { f->in_server = true; f->cur = Entry(); f->pw.clear(); f->pw_enc.clear(); f->remote_dir.clear(); f->protocol = 0; }
    else if (n == "Pass") {
        f->pw_enc.clear();
        for (int i = 0; an[i]; ++i) if (std::string(an[i]) == "encoding") f->pw_enc = av[i];
    }
}

void fz_text(GMarkupParseContext *, const gchar *t, gsize len, gpointer p, GError **) {
    static_cast<FzParse *>(p)->text.append(t, len);
}

void fz_end(GMarkupParseContext *, const gchar *name, gpointer p, GError **) {
    auto *f = static_cast<FzParse *>(p);
    std::string n = name, v = trim(f->text);
    if (f->in_server) {
        if (n == "Host") f->cur.host = v;
        else if (n == "Port") f->cur.port = atoi(v.c_str());
        else if (n == "Protocol") f->protocol = atoi(v.c_str());
        else if (n == "User") f->cur.user = v;
        else if (n == "Name") f->cur.name = v;
        else if (n == "RemoteDir") f->remote_dir = v;
        else if (n == "Pass") {
            if (f->pw_enc == "base64") {
                gsize l = 0;
                guchar *d = g_base64_decode(v.c_str(), &l);
                if (d) { f->pw.assign(reinterpret_cast<char *>(d), l); g_free(d); }
            } else if (f->pw_enc.empty()) f->pw = v;       // "crypt" (master password): not readable
        } else if (n == "Server") {
            // FileZilla: 0 FTP, 1 SFTP, 3/4 FTPS / FTPES, 5/6 WebDAV (http / https)
            f->cur.scheme = f->protocol == 1 ? kSftp : f->protocol == 5 ? kDav : f->protocol == 6 ? kDavs : kFtp;
            f->cur.folder = fz_remote_dir(f->remote_dir);
            std::string g;
            for (const std::string &x : f->folders) if (!x.empty()) g += (g.empty() ? "" : " / ") + x;
            f->cur.group = g;
            if (f->cur.name.empty()) f->cur.name = f->cur.host;
            if (!f->cur.host.empty()) { f->out.push_back(f->cur); f->pws.push_back(f->pw); }
            f->in_server = false;
        }
    } else if (n == "Folder") {
        if (!f->folders.empty()) { f->folders.pop_back(); f->folder_named.pop_back(); }
    }
    if (!f->path.empty()) f->path.pop_back();
    f->text.clear();
}

// Returns what to tell the user.
std::string import_filezilla_file(Dlg *d, const std::string &file) {
    gchar *data = nullptr;
    gsize len = 0;
    if (!g_file_get_contents(file.c_str(), &data, &len, nullptr)) return "Cannot read that file";
    FzParse fp;
    // GMarkup gives the text of <Folder> in pieces between its children: take it when the first child starts
    GMarkupParser parser = {
        +[](GMarkupParseContext *c, const gchar *name, const gchar **an, const gchar **av, gpointer p, GError **e) {
            auto *f = static_cast<FzParse *>(p);
            if (!f->folders.empty() && !f->folder_named.back() && !f->in_server) {
                std::string t = trim(f->text);
                if (!t.empty()) { f->folders.back() = t; f->folder_named.back() = 1; }
            }
            fz_start(c, name, an, av, p, e);
        },
        fz_end, fz_text, nullptr, nullptr};
    GMarkupParseContext *ctx = g_markup_parse_context_new(&parser, G_MARKUP_DEFAULT_FLAGS, &fp, nullptr);
    bool ok = g_markup_parse_context_parse(ctx, data, (gssize)len, nullptr) && g_markup_parse_context_end_parse(ctx, nullptr);
    g_markup_parse_context_free(ctx);
    g_free(data);
    if (!ok && fp.out.empty()) return "Cannot read that file";

    int added = 0;
    for (size_t i = 0; i < fp.out.size(); ++i) {
        Entry e = fp.out[i];
        e.name = ini_name(e.name);
        if (find_name(d, e.name) >= 0) continue;
        if (!fp.pws[i].empty()) e.pw_saved = server_pw_store(e.name, fp.pws[i]);
        d->items.push_back(e);
        ++added;
    }
    return added ? finish_import(d, "Imported " + std::to_string(added) + " server(s) from FileZilla")
                 : "Nothing new in the FileZilla file";
}

void do_import_filezilla(Dlg *d) {
    GtkFileDialog *dlg = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dlg, "FileZilla: sitemanager.xml");
    gchar *def = g_build_filename(g_get_user_config_dir(), "filezilla", "sitemanager.xml", nullptr);
    if (g_file_test(def, G_FILE_TEST_EXISTS)) {
        GFile *gf = g_file_new_for_path(def);
        gtk_file_dialog_set_initial_file(dlg, gf);
        g_object_unref(gf);
    }
    g_free(def);
    gtk_file_dialog_open(dlg, GTK_WINDOW(d->win), nullptr,
        +[](GObject *src, GAsyncResult *res, gpointer p) {
            auto *dd = static_cast<Dlg *>(g_object_get_data(G_OBJECT(p), "dlg"));   // null: the window was closed meanwhile
            GFile *f = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, nullptr);
            char *path = f ? g_file_get_path(f) : nullptr;
            if (dd && path) set_note(dd, import_filezilla_file(dd, path));
            g_free(path);
            g_clear_object(&f);
            g_object_unref(p);
        }, g_object_ref(d->win));
    g_object_unref(dlg);
}

}  // namespace

void open(GtkWindow *parent, std::function<void(const std::string &, const std::string &)> connect) {
    Dlg *d = new Dlg;
    d->connect = std::move(connect);
    load(d);

    d->win = gtk_window_new();
    dlgframe::header(GTK_WINDOW(d->win), "Connections");
    gtk_window_set_default_size(GTK_WINDOW(d->win), 1190, 690);   // all the buttons fit in one row
    if (parent) { gtk_window_set_transient_for(GTK_WINDOW(d->win), parent); gtk_window_set_modal(GTK_WINDOW(d->win), TRUE); }
    g_object_set_data(G_OBJECT(d->win), "dlg", d);
    g_signal_connect(d->win, "destroy", G_CALLBACK(+[](GtkWidget *w, gpointer p) {
        g_object_set_data(G_OBJECT(w), "dlg", nullptr);
        delete static_cast<Dlg *>(p);
    }), d);

    GtkWidget *hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_margin_start(hbox, 14);
    gtk_widget_set_margin_end(hbox, 14);
    gtk_widget_set_margin_top(hbox, 14);
    gtk_widget_set_margin_bottom(hbox, 14);
    gtk_window_set_child(GTK_WINDOW(d->win), hbox);   // Close and Connect stand in the row of the other buttons

    // list of servers
    GtkWidget *sw = gtk_scrolled_window_new();
    gtk_widget_set_size_request(sw, 230, -1);
    gtk_widget_set_vexpand(sw, TRUE);
    gtk_box_append(GTK_BOX(hbox), sw);
    d->list = gtk_list_box_new();
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(d->list), FALSE);   // one click selects (to edit), a double click connects
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), d->list);

    // form
    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_hexpand(vbox, TRUE);
    gtk_box_append(GTK_BOX(hbox), vbox);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
    gtk_box_append(GTK_BOX(vbox), grid);

    auto row = [&](int r, const char *label, GtkWidget *w) {
        GtkWidget *l = gtk_label_new(label);
        gtk_label_set_xalign(GTK_LABEL(l), 0);
        gtk_grid_attach(GTK_GRID(grid), l, 0, r, 1, 1);
        gtk_widget_set_hexpand(w, TRUE);
        gtk_grid_attach(GTK_GRID(grid), w, 1, r, 1, 1);
    };
    d->name = gtk_entry_new();
    d->proto = gtk_drop_down_new_from_strings(kSchemeNames);
    d->host = gtk_entry_new();
    d->port = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(d->port), "default");
    d->user = gtk_entry_new();
    d->folder = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(d->folder), "/");
    d->group = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(d->group), "optional, servers with the same group are listed together");
    d->pass = gtk_entry_new();
    gtk_entry_set_visibility(GTK_ENTRY(d->pass), FALSE);
    gtk_entry_set_input_purpose(GTK_ENTRY(d->pass), GTK_INPUT_PURPOSE_PASSWORD);
    d->savepw = gtk_check_button_new_with_label(kHaveKeyring ? "Save the password in the keyring"
                                                             : "Save the password (needs libsecret in the build)");
    gtk_widget_set_sensitive(d->savepw, kHaveKeyring);
    row(0, "Name", d->name);
    row(1, "Protocol", d->proto);
    row(2, "Host", d->host);
    row(3, "Port", d->port);
    row(4, "User", d->user);
    row(5, "Folder", d->folder);
    row(6, "Group", d->group);
    row(7, "Password", d->pass);
    gtk_grid_attach(GTK_GRID(grid), d->savepw, 1, 8, 1, 1);
    // SMB through the kernel (mount.cifs): a real folder, faster for big files; needs sudo (or a user line in /etc/fstab)
    d->cifs = gtk_check_button_new_with_label("SMB: mount with CIFS (kernel, sudo)");
    gtk_grid_attach(GTK_GRID(grid), d->cifs, 1, 9, 1, 1);
    d->mountpoint = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(d->mountpoint), "~/Network/<name>");
    row(10, "Mount point", d->mountpoint);
    g_signal_connect_swapped(d->cifs, "toggled", G_CALLBACK(+[](gpointer p) { update_url(static_cast<Dlg *>(p)); }), d);

    d->url = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(d->url), 0);
    gtk_label_set_selectable(GTK_LABEL(d->url), TRUE);
    gtk_widget_add_css_class(d->url, "dim-label");
    gtk_box_append(GTK_BOX(vbox), d->url);
    GtkWidget *hint = gtk_label_new(d->keyring_unread
        ? "The saved servers are in the system keyring, but it could not be opened (locked?). Nothing is changed; open it and try again."
        : kHaveKeyring ? "The list of servers and the passwords are kept encrypted in the system keyring. Key logins: Import ~/.ssh/config."
                       : "Passwords cannot be saved (no libsecret in the build). Key logins: Import ~/.ssh/config.");
    gtk_label_set_wrap(GTK_LABEL(hint), TRUE);
    gtk_label_set_xalign(GTK_LABEL(hint), 0);
    gtk_widget_add_css_class(hint, "dim-label");
    gtk_box_append(GTK_BOX(vbox), hint);

    GtkWidget *spacer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_vexpand(spacer, TRUE);
    gtk_box_append(GTK_BOX(vbox), spacer);

    GtkWidget *btns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(vbox), btns);
    auto button = [&](const char *label, void (*fn)(Dlg *)) {
        GtkWidget *b = gtk_button_new_with_label(label);
        g_object_set_data(G_OBJECT(b), "fn", (gpointer)fn);
        g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer p) {
            auto f = (void (*)(Dlg *))g_object_get_data(G_OBJECT(b), "fn");
            f(static_cast<Dlg *>(p));
        }), d);
        gtk_box_append(GTK_BOX(btns), b);
        return b;
    };
    button("New", do_new);
    button("Save", [](Dlg *dd) { do_save(dd); });
    button("Delete", do_delete);
    button("Import ssh config", do_import_ssh);
    button("Import FileZilla", do_import_filezilla);
    // Close and Connect (the main action) in the same row, on its right
    GtkWidget *gap = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_hexpand(gap, TRUE);
    gtk_box_append(GTK_BOX(btns), gap);
    GtkWidget *close = gtk_button_new_with_label("Close");
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_window_close), d->win);
    gtk_box_append(GTK_BOX(btns), close);
    GtkWidget *conn = button("Connect", do_connect);
    gtk_widget_add_css_class(conn, "suggested-action");

    // events
    for (GtkWidget *w : {d->name, d->host, d->port, d->user, d->folder, d->group, d->mountpoint})
        g_signal_connect_swapped(w, "changed", G_CALLBACK(+[](gpointer p) { update_url(static_cast<Dlg *>(p)); }), d);
    g_signal_connect_swapped(d->proto, "notify::selected", G_CALLBACK(+[](gpointer p) {
        Dlg *dd = static_cast<Dlg *>(p);
        if (!dd->loading) update_url(dd);
    }), d);
    g_signal_connect(d->list, "row-selected", G_CALLBACK(+[](GtkListBox *, GtkListBoxRow *r, gpointer p) {
        Dlg *dd = static_cast<Dlg *>(p);
        if (dd->loading || !r) return;
        int ri = gtk_list_box_row_get_index(r);
        int i = (ri >= 0 && ri < (int)dd->row_item.size()) ? dd->row_item[ri] : -1;
        if (i < 0 || i >= (int)dd->items.size()) return;
        dd->current = i;
        fill_form(dd, dd->items[i]);
    }), d);
    g_signal_connect(d->list, "row-activated", G_CALLBACK(+[](GtkListBox *, GtkListBoxRow *r, gpointer p) {
        Dlg *dd = static_cast<Dlg *>(p);
        int ri = gtk_list_box_row_get_index(r);
        int i = (ri >= 0 && ri < (int)dd->row_item.size()) ? dd->row_item[ri] : -1;
        if (i < 0 || i >= (int)dd->items.size()) return;
        dd->current = i;
        fill_form(dd, dd->items[i]);
        do_connect(dd);
    }), d);

    // Esc closes
    GtkEventController *key = gtk_event_controller_key_new();
    g_signal_connect(key, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint kv, guint, GdkModifierType, gpointer p) -> gboolean {
        if (kv == GDK_KEY_Escape) { gtk_window_destroy(GTK_WINDOW(static_cast<Dlg *>(p)->win)); return TRUE; }
        return FALSE;
    }), d);
    gtk_widget_add_controller(d->win, key);

    if (!d->items.empty()) d->current = 0;
    rebuild_list(d);
    if (!d->items.empty()) {
        fill_form(d, d->items[0]);
    } else {
        Entry e;
        fill_form(d, e);
    }
    gtk_window_present(GTK_WINDOW(d->win));
}

bool is_cifs(const std::string &mount_point) {
    std::string t = mounted_type(mount_point);
    return t == "cifs" || t == "smb3";
}

void cifs_unmount(const std::string &mount_point, GtkWindow *parent, std::function<void()> done) {
    auto fin = [mount_point, parent, done](bool ok, const std::string &why) {
        if (ok) { if (done) done(); return; }
        fileops::show_message(parent, "CIFS", "Cannot unmount " + mount_point + ".\n\n" + why);
    };
    if (user_fstab(mount_point)) run_cmd({"umount", mount_point}, fin);
    else run_cmd({"sudo", "-A", "umount", mount_point}, fin);
}

std::string saved_name(const std::string &scheme, const std::string &host, int port, const std::string &user) {
    Dlg tmp;
    load(&tmp);
    for (const Entry &e : tmp.items) {
        if (e.scheme < 0 || e.scheme >= kSchemeCount || scheme != kSchemes[e.scheme]) continue;
        if (g_ascii_strcasecmp(e.host.c_str(), host.c_str()) != 0) continue;
        int ep = e.port > 0 ? e.port : kDefaultPorts[e.scheme];
        if (port > 0 && ep > 0 && port != ep) continue;
        if (!user.empty() && !e.user.empty() && user != e.user) continue;
        return e.name;
    }
    return "";
}

bool has_keyring() { return kHaveKeyring; }

bool secret_store(const std::string &name, const std::string &password) {
    if (!password.empty()) return pw_store(name, password);
    pw_clear(name);
    return kHaveKeyring;
}

std::string secret_lookup(const std::string &name) { return pw_lookup(name); }

// The list in the keyring is read in a thread (a keyring that is slow or missing would freeze the window: libsecret
// waits up to 25 s), once per run; `ready` is called on the main thread when it came, the palette then adds them.
std::vector<Server> servers(std::function<void()> ready) {
    std::vector<Server> out;
    Dlg d;
    g_quiet = true;
    load(&d);
    g_quiet = false;
    for (const Entry &e : d.items)
        if (!e.host.empty()) out.push_back({e.name, make_url(e)});
#ifdef HAVE_LIBSECRET
    static bool reading = false;
    if (d.in_keyring && g_list_cache.empty() && !reading) {
        reading = true;
        auto *cb = new std::function<void()>(std::move(ready));
        GTask *t = g_task_new(nullptr, nullptr, [](GObject *, GAsyncResult *res, gpointer p) {
            std::unique_ptr<std::function<void()>> c(static_cast<std::function<void()> *>(p));
            auto *text = static_cast<std::string *>(g_task_propagate_pointer(G_TASK(res), nullptr));
            reading = false;
            if (text && !text->empty() && g_list_cache.empty()) {
                g_list_cache = *text;
                if (*c) (*c)();
            }
            delete text;
        }, cb);
        g_task_run_in_thread(t, [](GTask *task, gpointer, gpointer, GCancellable *) {
            // only the lookup: no unlock window (a locked keyring answers nothing), no shared state touched here
            GError *err = nullptr;
            gchar *p = secret_password_lookup_sync(list_schema(), nullptr, &err, "kind", "connections", nullptr);
            auto *text = new std::string(p ? p : "");
            if (p) secret_password_free(p);
            g_clear_error(&err);
            g_task_return_pointer(task, text, [](gpointer x) { delete static_cast<std::string *>(x); });
        });
        g_object_unref(t);
    }
#else
    (void)ready;
#endif
    return out;
}

bool connect_saved(const std::string &name, GtkWindow *parent,
                   std::function<void(const std::string &url, const std::string &password)> connect) {
    Dlg d;
    load(&d);
    int i = find_name(&d, name);
    if (i < 0) return false;
    const Entry &e = d.items[i];
    std::string pw = e.pw_saved ? pw_lookup(e.name) : "";
    if (e.scheme == kSmb && e.cifs) {             // SMB through the kernel: the panel goes to the mount point
        cifs_mount(e, pw, parent, [connect](const std::string &dir) { if (connect) connect("file://" + dir, ""); });
        return true;
    }
    if (connect) connect(make_url(e), pw);
    return true;
}

}  // namespace connections
