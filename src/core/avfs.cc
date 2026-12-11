// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "avfs.hh"

#include <glib.h>
#include <glib/gstdio.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace avfs {

namespace {

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
    return s;
}

bool ends_with(const std::string &s, const std::string &suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// /proc/mounts escapes space, tab, newline and backslash as \040 \011 \012 \134
std::string unescape_mount(const std::string &s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 3 < s.size() + 0 && std::isdigit(static_cast<unsigned char>(s[i + 1]))) {
            out += static_cast<char>(std::strtol(s.substr(i + 1, 3).c_str(), nullptr, 8));
            i += 3;
        } else {
            out += s[i];
        }
    }
    return out;
}

bool mounted_now() {
    std::ifstream in("/proc/self/mounts");
    std::string line, mp = root();
    while (std::getline(in, line)) {
        std::istringstream ls(line);
        std::string dev, point, type;
        if (!(ls >> dev >> point >> type)) continue;
        if (type == "fuse.avfsd" && unescape_mount(point) == mp) return true;
    }
    return false;
}

} // namespace

std::string root() {
    if (const char *e = g_getenv("OPUSFM_AVFS"); e && *e) return e;
    return std::string(g_get_home_dir()) + "/.avfs";
}

bool is_archive_name(const std::string &name) {
    static const char *const kSuffixes[] = {
        ".tar", ".tgz", ".tar.gz", ".tbz", ".tbz2", ".tar.bz2", ".txz", ".tar.xz",
        ".tzst", ".tar.zst", ".zip", ".jar", ".war", ".ear", ".apk", ".cbz",
        ".rar", ".gz", ".bz2", ".xz", ".zst", ".lz", ".ar", ".a",
        ".deb", ".rpm", ".cpio", ".lha", ".lzh", ".zoo", ".7z", ".iso",
    };
    std::string n = lower(name);
    for (const char *s : kSuffixes)
        if (ends_with(n, s) && n.size() > std::char_traits<char>::length(s)) return true;
    return false;
}

bool is_virtual_path(const std::string &path) {
    std::string r = root();
    return path == r || (path.size() > r.size() && path.compare(0, r.size(), r) == 0 && path[r.size()] == '/');
}

std::string to_display(const std::string &path) {
    if (!is_virtual_path(path)) return path;
    std::string rest = path.substr(root().size());
    return rest.empty() ? "/" : rest;
}

std::string from_display(const std::string &text) {
    if (text.find('#') == std::string::npos || is_virtual_path(text)) return text;
    return root() + (text.empty() || text[0] != '/' ? "/" : "") + text;
}

std::string open_path(const std::string &file_path) {
    return (is_virtual_path(file_path) ? file_path : root() + file_path) + "#";
}

std::string parent_of(const std::string &p, std::string *leave_name) {
    auto split = [](const std::string &s, std::string *base) {
        size_t slash = s.find_last_of('/');
        if (slash == std::string::npos) { if (base) *base = s; return std::string("/"); }
        if (base) *base = s.substr(slash + 1);
        return slash == 0 ? std::string("/") : s.substr(0, slash);
    };

    std::string path = p;
    while (path.size() > 1 && path.back() == '/') path.pop_back();

    std::string base;
    split(path, &base);

    if (!base.empty() && base.back() == '#') {
        // Root of an archive: the parent is whatever contains the archive file.
        std::string file_path = path.substr(0, path.size() - 1);
        std::string file_name;
        std::string dir = split(file_path, &file_name);
        if (leave_name) *leave_name = file_name;
        if (dir.find('#') == std::string::npos) return to_display(dir);   // back to the real tree
        return dir;                                                       // archive inside an archive
    }
    if (leave_name) *leave_name = base;
    return split(path, nullptr);
}

bool ensure_mounted(std::string *error) {
    if (mounted_now()) return true;

    const char *override_path = g_getenv("OPUSFM_AVFSD");
    gchar *prog = override_path && *override_path ? g_strdup(override_path) : g_find_program_in_path("avfsd");
    if (!prog) {
        if (error) *error = "AVFS is not available: 'avfsd' was not found in PATH (install avfs with FUSE support).";
        return false;
    }

    std::string mp = root();
    g_mkdir_with_parents(mp.c_str(), 0700);

    gchar *argv[] = {prog, const_cast<gchar *>(mp.c_str()), nullptr};
    GError *err = nullptr;
    gint status = 0;
    // avfsd daemonizes itself; don't capture its output (a pipe held open by
    // the daemon would block g_spawn_sync).
    bool spawned = g_spawn_sync(nullptr, argv, nullptr,
                                static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL |
                                                         G_SPAWN_STDERR_TO_DEV_NULL),
                                nullptr, nullptr, nullptr, nullptr, &status, &err);
    g_free(prog);

    bool ok = spawned && mounted_now();
    if (!ok && error) {
        std::string why = err ? err->message : "avfsd did not mount (is FUSE available and /dev/fuse accessible?)";
        *error = "Cannot mount AVFS at " + mp + ": " + why;
    }
    g_clear_error(&err);
    return ok;
}

} // namespace avfs
