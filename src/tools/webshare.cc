// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// webshare – see webshare.hh. The window follows dlgframe (variant B); the server is libsoup's SoupServer in the
// main loop (a file is sent mapped from the disk, not read into memory). The icons are Tabler's (MIT).
#include "webshare.hh"
#include "dlgframe.hh"
#include "taskbar.hh"

#ifdef HAVE_SHARE
#include <libsoup/soup.h>
#endif
#ifdef HAVE_QRENCODE
#include <qrencode.h>
#endif

#include <gio/gio.h>

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <sys/stat.h>

#include <algorithm>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <ctime>
#include <thread>
#include <utility>
#include <vector>

namespace webshare {

namespace {
std::function<std::string()> g_accent;
std::function<std::string(const std::string &)> g_colour;
std::function<unsigned()> g_generation;
}  // namespace

void set_colours(std::function<std::string()> accent, std::function<std::string(const std::string &path)> colour,
                 std::function<unsigned()> generation) {
    g_accent = std::move(accent);
    g_colour = std::move(colour);
    g_generation = std::move(generation);
}

#ifndef HAVE_SHARE

void open(GtkWindow *parent, const std::string &, int, bool) {
    GtkAlertDialog *a = gtk_alert_dialog_new("Sharing over the web is not built in");
    gtk_alert_dialog_set_detail(a, "OpusFM was built without libsoup (meson option share, USE flag share).");
    gtk_alert_dialog_show(a, parent);
    g_object_unref(a);
}

#else

namespace {

struct Share {
    int id = 0;
    SoupServer *server = nullptr;
    std::string root, name;           // the shared folder (real path, no "/" at the end), its name
    int port = 8000;
    bool lan = false;
    GtkWidget *win = nullptr, *addrs = nullptr, *qr_card = nullptr, *qr = nullptr, *stats = nullptr, *status = nullptr;
    GtkWidget *face_time = nullptr, *face_left = nullptr, *face_left_icon = nullptr, *face_addr = nullptr;
    std::string url;                  // the main address (the local network one when shared there)
    gint64 started = 0;               // g_get_monotonic_time() when the server listened
    gint64 stop_at = 0;               // automatic stop (monotonic µs; 0 = never)
    guint tick = 0;
};

std::vector<Share *> g_shares;
int g_next_id = 1;

Share *find_id(int id) {
    for (Share *s : g_shares)
        if (s->id == id) return s;
    return nullptr;
}

// the Tabler icons of the page (outline, MIT): the inside of each <svg>
const char *const kIcons = R"JS(const P = {
  folder: '<path d="M5 4h4l3 3h7a2 2 0 0 1 2 2v8a2 2 0 0 1 -2 2h-14a2 2 0 0 1 -2 -2v-11a2 2 0 0 1 2 -2" />',
  image: '<path d="M15 8h.01" /> <path d="M3 6a3 3 0 0 1 3 -3h12a3 3 0 0 1 3 3v12a3 3 0 0 1 -3 3h-12a3 3 0 0 1 -3 -3v-12" /> <path d="M3 16l5 -5c.928 -.893 2.072 -.893 3 0l5 5" /> <path d="M14 14l1 -1c.928 -.893 2.072 -.893 3 0l3 3" />',
  audio: '<path d="M3 17a3 3 0 1 0 6 0a3 3 0 0 0 -6 0" /> <path d="M13 17a3 3 0 1 0 6 0a3 3 0 0 0 -6 0" /> <path d="M9 17v-13h10v13" /> <path d="M9 8h10" />',
  video: '<path d="M4 6a2 2 0 0 1 2 -2h12a2 2 0 0 1 2 2v12a2 2 0 0 1 -2 2h-12a2 2 0 0 1 -2 -2l0 -12" /> <path d="M8 4l0 16" /> <path d="M16 4l0 16" /> <path d="M4 8l4 0" /> <path d="M4 16l4 0" /> <path d="M4 12l16 0" /> <path d="M16 8l4 0" /> <path d="M16 16l4 0" />',
  archive: '<path d="M6 20.735a2 2 0 0 1 -1 -1.735v-14a2 2 0 0 1 2 -2h7l5 5v11a2 2 0 0 1 -2 2h-1" /> <path d="M11 17a2 2 0 0 1 2 2v2a1 1 0 0 1 -1 1h-2a1 1 0 0 1 -1 -1v-2a2 2 0 0 1 2 -2" /> <path d="M11 5l-1 0" /> <path d="M13 7l-1 0" /> <path d="M11 9l-1 0" /> <path d="M13 11l-1 0" /> <path d="M11 13l-1 0" /> <path d="M13 15l-1 0" />',
  disc: '<path d="M3 12a9 9 0 1 0 18 0a9 9 0 1 0 -18 0" /> <path d="M11 12a1 1 0 1 0 2 0a1 1 0 1 0 -2 0" /> <path d="M7 12a5 5 0 0 1 5 -5" /> <path d="M12 17a5 5 0 0 0 5 -5" />',
  pdf: '<path d="M14 3v4a1 1 0 0 0 1 1h4" /> <path d="M5 12v-7a2 2 0 0 1 2 -2h7l5 5v4" /> <path d="M5 18h1.5a1.5 1.5 0 0 0 0 -3h-1.5v6" /> <path d="M17 18h2" /> <path d="M20 15h-3v6" /> <path d="M11 15v6h1a2 2 0 0 0 2 -2v-2a2 2 0 0 0 -2 -2h-1" />',
  document: '<path d="M14 3v4a1 1 0 0 0 1 1h4" /> <path d="M17 21h-10a2 2 0 0 1 -2 -2v-14a2 2 0 0 1 2 -2h7l5 5v11a2 2 0 0 1 -2 2" /> <path d="M9 9l1 0" /> <path d="M9 13l6 0" /> <path d="M9 17l6 0" />',
  code: '<path d="M7 8l-4 4l4 4" /> <path d="M17 8l4 4l-4 4" /> <path d="M14 4l-4 16" />',
  text: '<path d="M14 3v4a1 1 0 0 0 1 1h4" /> <path d="M17 21h-10a2 2 0 0 1 -2 -2v-14a2 2 0 0 1 2 -2h7l5 5v11a2 2 0 0 1 -2 2" /> <path d="M9 9l1 0" /> <path d="M9 13l6 0" /> <path d="M9 17l6 0" />',
  file: '<path d="M14 3v4a1 1 0 0 0 1 1h4" /> <path d="M17 21h-10a2 2 0 0 1 -2 -2v-14a2 2 0 0 1 2 -2h7l5 5v11a2 2 0 0 1 -2 2" />',
  dl: '<path d="M4 17v2a2 2 0 0 0 2 2h12a2 2 0 0 0 2 -2v-2" /> <path d="M7 11l5 5l5 -5" /> <path d="M12 4l0 12" />',
  sun: '<path d="M8 12a4 4 0 1 0 8 0a4 4 0 1 0 -8 0" /> <path d="M3 12h1m8 -9v1m8 8h1m-9 8v1m-6.4 -15.4l.7 .7m12.1 -.7l-.7 .7m0 11.4l.7 .7m-12.1 -.7l-.7 .7" />',
  moon: '<path d="M12 3c.132 0 .263 0 .393 0a7.5 7.5 0 0 0 7.92 12.446a9 9 0 1 1 -8.313 -12.454l0 .008" />',
  auto: '<path d="M3 5a1 1 0 0 1 1 -1h16a1 1 0 0 1 1 1v10a1 1 0 0 1 -1 1h-16a1 1 0 0 1 -1 -1v-10" /> <path d="M7 20h10" /> <path d="M9 16v4" /> <path d="M15 16v4" />',
  x: '<path d="M18 6l-12 12" /> <path d="M6 6l12 12" />',
  prev: '<path d="M15 6l-6 6l6 6" />',
  next: '<path d="M9 6l6 6l-6 6" />',
  world: '<path d="M3 12a9 9 0 1 0 18 0a9 9 0 0 0 -18 0" /> <path d="M3.6 9h16.8" /> <path d="M3.6 15h16.8" /> <path d="M11.5 3a17 17 0 0 0 0 18" /> <path d="M12.5 3a17 17 0 0 1 0 18" />'
};)JS";

// ---- the page --------------------------------------------------------------------------------------------------

std::string html_escape(const std::string &s) {
    std::string o;
    for (char c : s) {
        switch (c) {
            case '&': o += "&amp;"; break;
            case '<': o += "&lt;"; break;
            case '>': o += "&gt;"; break;
            case '"': o += "&quot;"; break;
            default: o += c;
        }
    }
    return o;
}

// a JSON string, safe inside <script> too ("</" never appears)
std::string json_str(const std::string &s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '"') o += "\\\"";
        else if (c == '\\') o += "\\\\";
        else if (c == '<') o += "\\u003c";
        else if (c == '>') o += "\\u003e";
        else if (c == '&') o += "\\u0026";
        else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += static_cast<char>(c);
    }
    return o + "\"";
}

std::string lower_ext(const std::string &name) {
    size_t dot = name.rfind('.');
    if (dot == std::string::npos || dot == 0) return "";
    std::string e = name.substr(dot + 1);
    for (char &c : e) c = static_cast<char>(g_ascii_tolower(c));
    return e;
}

bool ext_in(const std::string &e, std::initializer_list<const char *> list) {
    for (const char *x : list)
        if (e == x) return true;
    return false;
}

// the kind of a file for its icon and the Type column
const char *kind_of(const std::string &name) {
    std::string e = lower_ext(name);
    if (ext_in(e, {"jpg", "jpeg", "png", "gif", "webp", "svg", "bmp", "avif", "ico", "heic", "heif", "jxl", "tif", "tiff"})) return "image";
    if (ext_in(e, {"mp3", "flac", "ogg", "opus", "m4a", "wav", "aac", "ape", "wv", "wma", "mka"})) return "audio";
    if (ext_in(e, {"mp4", "mkv", "webm", "avi", "mov", "m4v", "wmv", "mpg", "mpeg", "ts", "flv"})) return "video";
    if (ext_in(e, {"zip", "tar", "gz", "xz", "bz2", "zst", "7z", "rar", "tgz", "txz", "deb", "rpm", "apk"})) return "archive";
    if (ext_in(e, {"iso", "img", "qcow2", "vdi", "vmdk"})) return "disc";
    if (e == "pdf") return "pdf";
    if (ext_in(e, {"odt", "doc", "docx", "rtf", "ods", "xls", "xlsx", "csv", "odp", "ppt", "pptx", "epub"})) return "document";
    if (ext_in(e, {"c", "cc", "cpp", "h", "hh", "hpp", "py", "sh", "js", "ts", "css", "html", "htm", "php", "rs", "go",
                   "java", "json", "xml", "yml", "yaml", "toml", "lua", "rb", "pl", "sql", "ebuild"})) return "code";
    if (ext_in(e, {"txt", "md", "log", "conf", "ini", "cfg", "nfo", "srt", "ass", "cue"})) return "text";
    return "file";
}

// pictures a browser shows by itself: they get a thumbnail
bool web_picture(const std::string &name) {
    return ext_in(lower_ext(name), {"jpg", "jpeg", "png", "gif", "webp", "svg", "bmp", "avif", "ico"});
}

bool inside(const Share &s, const std::string &real) {
    return real == s.root || real.rfind(s.root + "/", 0) == 0;
}

std::string accent() {
    std::string a = g_accent ? g_accent() : "";
    return a.empty() ? "#5a9e8f" : a;
}

// The entries of a folder as JSON: name, folder?, size, modified, kind, thumbnail?, colour of OpusFM's rule.
std::string folder_items(const Share &s, const std::string &dir) {
    std::string items = "[";
    if (GDir *d = g_dir_open(dir.c_str(), 0, nullptr)) {
        bool first = true;
        while (const char *n = g_dir_read_name(d)) {
            if (n[0] == '.') continue;                               // hidden files are not shared
            std::string full = dir + "/" + n;
            struct stat st;
            if (stat(full.c_str(), &st) != 0) continue;
            char real[PATH_MAX];                                     // a link out of the shared folder is not listed
            if (!realpath(full.c_str(), real) || !inside(s, real)) continue;
            bool is_dir = S_ISDIR(st.st_mode);
            if (!is_dir && !S_ISREG(st.st_mode)) continue;           // no sockets, devices …
            if (!first) items += ",";
            first = false;
            items += "{\"n\":" + json_str(n) + ",\"d\":" + (is_dir ? "1" : "0") +
                     ",\"s\":" + std::to_string(is_dir ? 0 : static_cast<long long>(st.st_size)) +
                     ",\"m\":" + std::to_string(static_cast<long long>(st.st_mtime)) +
                     ",\"k\":" + json_str(is_dir ? "folder" : kind_of(n)) +
                     ",\"t\":" + ((!is_dir && web_picture(n)) ? "1" : "0") +
                     ",\"c\":" + json_str(g_colour ? g_colour(full) : "") + "}";
        }
        g_dir_close(d);
    }
    return items + "]";
}

// what the page asks every few seconds: OpusFM's accent and a number that changes with its colours
std::string theme_json() {
    return "{\"a\":" + json_str(accent()) + ",\"g\":" + std::to_string(g_generation ? g_generation() : 0) + "}";
}

// The page of one folder: the list as JSON, drawn and sorted by the script (folders first, like OpusFM).
std::string folder_page(const Share &s, const std::string &rel, const std::string &dir) {
    std::string title = rel == "/" ? s.name : s.name + rel.substr(0, rel.size() - 1);
    std::string page = R"HTML(<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>@TITLE@ · OpusFM</title>
<script>document.documentElement.dataset.theme = localStorage.getItem('opusfm-theme') || 'auto';</script>
<style>
:root { --accent: @ACCENT@; --bg: #1e2124; --panel: #272b2f; --line: #353a40; --text: #e6e8ea; --dim: #9aa1a8; --hover: #2f3439; color-scheme: dark; }
@media (prefers-color-scheme: light) {
  :root[data-theme=auto] { --bg: #f4f5f6; --panel: #ffffff; --line: #e1e4e7; --text: #1d2125; --dim: #6b737b; --hover: #eef1f3; color-scheme: light; }
}
:root[data-theme=light] { --bg: #f4f5f6; --panel: #ffffff; --line: #e1e4e7; --text: #1d2125; --dim: #6b737b; --hover: #eef1f3; color-scheme: light; }
* { box-sizing: border-box; }
body { margin: 0; background: var(--bg); color: var(--text); font: 15px/1.4 system-ui, "Cantarell", "Noto Sans", sans-serif; }
svg { width: 22px; height: 22px; fill: none; stroke: currentColor; stroke-width: 2; stroke-linecap: round; stroke-linejoin: round; }
header { position: sticky; top: 0; z-index: 2; background: var(--panel); border-bottom: 1px solid var(--line); padding: 12px 20px; display: flex; gap: 16px; align-items: center; flex-wrap: wrap; }
.brand { display: flex; align-items: center; gap: 8px; font-weight: 700; color: var(--accent); white-space: nowrap; }
.crumbs { flex: 1; min-width: 200px; display: flex; flex-wrap: wrap; gap: 2px; align-items: center; }
.crumbs a { color: var(--text); text-decoration: none; padding: 3px 7px; border-radius: 6px; }
.crumbs a:hover { background: var(--hover); }
.crumbs span { color: var(--dim); }
.tools { display: flex; gap: 8px; align-items: center; }
#filter { background: var(--bg); color: var(--text); border: 1px solid var(--line); border-radius: 8px; padding: 7px 12px; width: 240px; max-width: 100%; font: inherit; outline: none; }
#filter:focus { border-color: var(--accent); }
.modes { display: flex; border: 1px solid var(--line); border-radius: 8px; overflow: hidden; flex: none; }
.modes button { background: transparent; color: var(--dim); border: none; padding: 5px 8px; cursor: pointer; display: grid; place-items: center; }
.modes button + button { border-left: 1px solid var(--line); }
.modes button:hover { color: var(--text); background: var(--hover); }
.modes button.on { color: var(--accent); background: color-mix(in srgb, var(--accent) 14%, transparent); }
.modes svg { width: 18px; height: 18px; }
main { max-width: 1200px; margin: 18px auto; padding: 0 16px; }
table { width: 100%; border-collapse: separate; border-spacing: 0; background: var(--panel); border: 1px solid var(--line); border-radius: 12px; overflow: hidden; }
th { text-align: left; font-weight: 600; color: var(--dim); padding: 10px 14px; border-bottom: 1px solid var(--line); cursor: pointer; user-select: none; white-space: nowrap; }
th:hover { color: var(--text); }
th.on { color: var(--accent); }
th .ar { display: inline-block; width: 1em; }
td { padding: 6px 14px; border-bottom: 1px solid var(--line); white-space: nowrap; }
tr:last-child td { border-bottom: none; }
tbody tr:hover { background: var(--hover); }
td.name { width: 100%; white-space: normal; word-break: break-word; }
td.name a { color: var(--text); text-decoration: none; display: flex; align-items: center; gap: 12px; }
td.name a:hover span { color: var(--accent); }
.ic { width: 40px; height: 40px; flex: none; display: grid; place-items: center; border-radius: 8px; background: color-mix(in srgb, var(--c) 16%, transparent); color: var(--c); }
.ic img { width: 40px; height: 40px; object-fit: cover; border-radius: 8px; }
td.num, th.num { text-align: right; }
td.dim { color: var(--dim); }
.dl { color: var(--dim); display: inline-grid; place-items: center; width: 32px; height: 32px; border-radius: 8px; }
.dl:hover { color: var(--accent); background: var(--hover); }
.dl svg { width: 18px; height: 18px; }
.empty { text-align: center; color: var(--dim); padding: 40px; }
.zipbtn { display: flex; align-items: center; gap: 6px; color: var(--dim); text-decoration: none; border: 1px solid var(--line); border-radius: 8px; padding: 5px 10px; white-space: nowrap; }
.zipbtn:hover { color: var(--accent); border-color: var(--accent); }
.zipbtn svg { width: 18px; height: 18px; }
#viewer { position: fixed; inset: 0; z-index: 10; background: rgba(0, 0, 0, .9); display: none; flex-direction: column; color: #eee; }
#viewer.on { display: flex; }
.vbar { display: flex; align-items: center; gap: 12px; padding: 10px 16px; }
.vbar .vt { flex: 1; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; font-weight: 600; }
.vbar .vn { color: #aaa; white-space: nowrap; }
.vbtn { background: rgba(255, 255, 255, .08); color: #eee; border: none; border-radius: 50%; width: 44px; height: 44px; cursor: pointer; display: grid; place-items: center; flex: none; }
.vbtn:hover { background: var(--accent); color: #fff; }
.vbtn[hidden] { display: none; }
.vstage { flex: 1; min-height: 0; display: flex; align-items: center; justify-content: center; gap: 12px; padding: 0 12px 16px; }
.vbox { flex: 1; min-width: 0; height: 100%; display: grid; place-items: center; }
.vbox img, .vbox video { max-width: 100%; max-height: 100%; object-fit: contain; border-radius: 6px; }
.vaudio { display: flex; flex-direction: column; align-items: center; gap: 18px; width: min(560px, 100%); text-align: center; }
.vaudio .big svg { width: 120px; height: 120px; color: var(--accent); }
.vaudio audio { width: 100%; }
.vmsg { color: #ccc; text-align: center; }
.vmsg a { color: var(--accent); }
@media (max-width: 700px) { .vstage .vbtn { display: none; } }
footer { text-align: center; color: var(--dim); font-size: 13px; margin: 18px 0 30px; }
@media (max-width: 700px) { .hide-s { display: none; } #filter { width: 100%; } .tools { width: 100%; } }
</style></head><body>
<header>
  <div class="brand" id="brand">OpusFM</div>
  <nav class="crumbs" id="crumbs"></nav>
  <div class="tools">
    <input id="filter" type="search" placeholder="Filter…" autocomplete="off">
    <a class="zipbtn" href="?zip" title="Download this whole folder as one ZIP file" id="zipall"></a>
    <div class="modes" id="modes"></div>
  </div>
</header>
<main>
<table>
  <thead><tr>
    <th data-k="n">Name <span class="ar"></span></th>
    <th data-k="s" class="num">Size <span class="ar"></span></th>
    <th data-k="m" class="hide-s">Modified <span class="ar"></span></th>
    <th data-k="k" class="hide-s">Type <span class="ar"></span></th>
    <th></th>
  </tr></thead>
  <tbody id="list"></tbody>
</table>
<footer id="foot"></footer>
</main>
<div id="viewer" role="dialog" aria-modal="true">
  <div class="vbar"><span class="vt" id="vt"></span><span class="vn" id="vn"></span><button class="vbtn" id="vx" title="Close (Esc)"></button></div>
  <div class="vstage"><button class="vbtn" id="vp" title="Previous (←)"></button><div class="vbox" id="vbox"></div><button class="vbtn" id="vf" title="Next (→)"></button></div>
</div>
<script>
let ITEMS = @ITEMS@;
const PATH = @PATH@;
const ROOT = @ROOT@;
let GEN = @GEN@;
@ICONS@
const C = { folder: '#e5a50a', image: '#c061cb', audio: '#2ec27e', video: '#e66100', archive: '#986a44', disc: '#77767b',
            pdf: '#e01b24', document: '#3584e4', code: '#26a269', text: '#9a9996', file: '#8a8f95' };
const NAMES = { folder: 'Folder', image: 'Picture', audio: 'Music', video: 'Video', archive: 'Archive', disc: 'Disk image',
                pdf: 'PDF', document: 'Document', code: 'Source code', text: 'Text', file: 'File' };
const svg = k => '<svg viewBox="0 0 24 24">' + (P[k] || P.file) + '</svg>';
const esc = s => s.replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
const size = b => { if (b < 1024) return b + ' B'; const u = ['KB', 'MB', 'GB', 'TB']; let i = -1; do { b /= 1024; i++; } while (b >= 1024 && i < 3); return b.toFixed(b < 10 ? 1 : 0) + ' ' + u[i]; };
const date = t => { const d = new Date(t * 1000), p = n => String(n).padStart(2, '0'); return d.getFullYear() + '-' + p(d.getMonth() + 1) + '-' + p(d.getDate()) + ' ' + p(d.getHours()) + ':' + p(d.getMinutes()); };
const coll = new Intl.Collator(undefined, { numeric: true, sensitivity: 'base' });
let key = localStorage.getItem('opusfm-sort') || 'n', dir = Number(localStorage.getItem('opusfm-dir') || 1);
document.getElementById('brand').insertAdjacentHTML('afterbegin', svg('world'));
document.getElementById('zipall').innerHTML = svg('archive') + '<span>ZIP</span>';

// ---- the viewer: pictures, films and music over the page (← → the next of the same kind, music plays on)
let SHOWN = [], VIEW = null;
const ext = n => (n.match(/\.([^.]+)$/) || ['', ''])[1].toLowerCase();
const PLAY = { video: ['mp4', 'm4v', 'webm', 'mov', 'mkv', 'ogv'], audio: ['mp3', 'flac', 'ogg', 'opus', 'm4a', 'wav', 'aac', 'oga'] };
const view = i => !i.d && ((i.k === 'image' && i.t) || ((i.k === 'video' || i.k === 'audio') && PLAY[i.k].includes(ext(i.n))));
const $ = id => document.getElementById(id);
$('vx').innerHTML = svg('x'); $('vp').innerHTML = svg('prev'); $('vf').innerHTML = svg('next');
function group() { return VIEW ? SHOWN.filter(i => view(i) && i.k === VIEW.k) : []; }
function show(item, push) {
  const was = VIEW;
  VIEW = item;
  const g = group(), at = g.findIndex(i => i.n === item.n), href = encodeURIComponent(item.n);
  $('vt').textContent = item.n;
  $('vn').textContent = g.length > 1 ? (at + 1) + ' / ' + g.length : '';
  $('vp').hidden = $('vf').hidden = g.length < 2;
  const box = $('vbox');
  const bad = () => { box.innerHTML = '<div class="vmsg">This browser cannot play this file.<br><a href="' + href + '?dl">Download it</a></div>'; };
  if (item.k === 'image') box.innerHTML = '<img alt="" src="' + href + '">';
  else if (item.k === 'video') box.innerHTML = '<video controls autoplay playsinline src="' + href + '"></video>';
  else box.innerHTML = '<div class="vaudio"><div class="big">' + svg('audio') + '</div><div>' + esc(item.n) + '</div><audio controls autoplay src="' + href + '"></audio></div>';
  const media = box.querySelector('video, audio, img');
  media.addEventListener('error', bad);
  if (item.k === 'audio') media.addEventListener('ended', () => { const n = group(), k = n.findIndex(i => i.n === VIEW.n); if (k >= 0 && k + 1 < n.length) show(n[k + 1]); });
  $('viewer').classList.add('on');
  document.body.style.overflow = 'hidden';
  if (push && !was) history.pushState({ viewer: 1 }, '');
}
function step(d) {
  const g = group();
  if (g.length < 2) return;
  const k = Math.max(0, g.findIndex(i => i.n === VIEW.n));   // the list may be new (OpusFM's colours changed)
  show(g[(k + d + g.length) % g.length]);
}
function hide(fromHistory) {
  if (!VIEW) return;
  VIEW = null;
  $('vbox').innerHTML = '';
  $('viewer').classList.remove('on');
  document.body.style.overflow = '';
  if (!fromHistory && history.state && history.state.viewer) history.back();
}
$('list').addEventListener('click', e => {
  const a = e.target.closest('a[data-v]');
  if (!a || e.ctrlKey || e.metaKey || e.shiftKey || e.button !== 0) return;
  const item = SHOWN.find(i => i.n === a.dataset.v);
  if (!item) return;
  e.preventDefault();
  show(item, true);
});
$('vx').onclick = () => hide();
$('vp').onclick = () => step(-1);
$('vf').onclick = () => step(1);
$('vbox').addEventListener('click', e => { if (e.target === $('vbox')) hide(); });
window.addEventListener('popstate', () => hide(true));
window.addEventListener('keydown', e => {
  if (!VIEW) return;
  if (e.key === 'Escape') { e.preventDefault(); hide(); }
  else if (e.key === 'ArrowLeft' || e.key === 'ArrowRight') { e.preventDefault(); e.stopPropagation(); step(e.key === 'ArrowLeft' ? -1 : 1); }
}, true);
let touchX = null;                                     // a swipe on a phone: the next / previous one
$('vbox').addEventListener('touchstart', e => { touchX = e.touches[0].clientX; }, { passive: true });
$('vbox').addEventListener('touchend', e => {
  if (touchX === null) return;
  const dx = e.changedTouches[0].clientX - touchX;
  touchX = null;
  if (Math.abs(dx) > 60 && VIEW && VIEW.k === 'image') step(dx < 0 ? 1 : -1);
});

function modes() {                                  // light / dark / like the system
  const now = document.documentElement.dataset.theme;
  const tips = { light: 'Light', dark: 'Dark', auto: 'Like the system' }, icons = { light: 'sun', dark: 'moon', auto: 'auto' };
  document.getElementById('modes').innerHTML = ['light', 'dark', 'auto'].map(m =>
    '<button data-m="' + m + '" title="' + tips[m] + '"' + (m === now ? ' class="on"' : '') + '>' + svg(icons[m]) + '</button>').join('');
  for (const b of document.querySelectorAll('#modes button'))
    b.onclick = () => { localStorage.setItem('opusfm-theme', b.dataset.m); document.documentElement.dataset.theme = b.dataset.m; modes(); };
}

function crumbs() {
  const parts = PATH.split('/').filter(Boolean);
  let h = '<a href="/">' + esc(ROOT) + '</a>', href = '/';
  for (const p of parts) { href += encodeURIComponent(p) + '/'; h += '<span>/</span><a href="' + href + '">' + esc(p) + '</a>'; }
  document.getElementById('crumbs').innerHTML = h;
}

function draw() {
  const f = document.getElementById('filter').value.trim().toLowerCase();
  const rows = ITEMS.filter(i => !f || i.n.toLowerCase().includes(f));
  rows.sort((a, b) => {
    if (a.d !== b.d) return b.d - a.d;                         // folders first
    let r = key === 'n' ? coll.compare(a.n, b.n) : key === 'k' ? coll.compare(NAMES[a.k], NAMES[b.k]) || coll.compare(a.n, b.n)
                        : (a[key] - b[key]) || coll.compare(a.n, b.n);
    return r * dir;
  });
  let h = '';
  if (PATH !== '/') h += '<tr><td class="name" colspan="5"><a href="../"><div class="ic" style="--c:' + C.folder + '">' + svg('folder') + '</div><span>..</span></a></td></tr>';
  for (const i of rows) {
    const href = encodeURIComponent(i.n) + (i.d ? '/' : '');
    const ic = i.t ? '<img loading="lazy" src="' + href + '" alt="">' : svg(i.k);
    h += '<tr><td class="name"><a href="' + href + '"' + (view(i) ? ' data-v="' + esc(i.n) + '"' : '') + '><div class="ic" style="--c:' + (i.c || C[i.k]) + '">' + ic + '</div><span>' + esc(i.n) + '</span></a></td>' +
         '<td class="num dim">' + (i.d ? '' : size(i.s)) + '</td><td class="dim hide-s">' + date(i.m) + '</td>' +
         '<td class="dim hide-s">' + NAMES[i.k] + '</td>' +
         '<td>' + (i.d ? '<a class="dl" href="' + href + '?zip" title="Download the folder as ZIP">' + svg('archive') + '</a>'
                       : '<a class="dl" href="' + href + '?dl" title="Download">' + svg('dl') + '</a>') + '</td></tr>';
  }
  SHOWN = rows;
  if (!rows.length) h += '<tr><td class="empty" colspan="5">' + (f ? 'Nothing matches the filter.' : 'This folder is empty.') + '</td></tr>';
  document.getElementById('list').innerHTML = h;
  for (const th of document.querySelectorAll('th[data-k]')) {
    th.classList.toggle('on', th.dataset.k === key);
    th.querySelector('.ar').textContent = th.dataset.k === key ? (dir > 0 ? '▲' : '▼') : '';
  }
  const nd = ITEMS.filter(i => i.d).length, nf = ITEMS.length - nd, total = ITEMS.reduce((a, i) => a + i.s, 0);
  const pl = (n, w) => n + ' ' + w + (n === 1 ? '' : 's');
  document.getElementById('foot').textContent = pl(nd, 'folder') + ', ' + pl(nf, 'file') + ' (' + size(total) + ') · shared from OpusFM';
}

// OpusFM's colours, live: another palette or other file type colours there recolour this page
async function follow() {
  try {
    const t = await (await fetch('?opusfm-theme', { cache: 'no-store' })).json();
    document.documentElement.style.setProperty('--accent', t.a);
    if (t.g !== GEN) { GEN = t.g; ITEMS = await (await fetch('?opusfm-list', { cache: 'no-store' })).json(); draw(); }
  } catch (e) { /* the sharing stopped: the page stays as it is */ }
}

for (const th of document.querySelectorAll('th[data-k]'))
  th.addEventListener('click', () => {
    if (key === th.dataset.k) dir = -dir; else { key = th.dataset.k; dir = key === 'n' || key === 'k' ? 1 : -1; }
    localStorage.setItem('opusfm-sort', key); localStorage.setItem('opusfm-dir', dir); draw();
  });
document.getElementById('filter').addEventListener('input', draw);
modes(); crumbs(); draw();
setInterval(follow, 3000);
</script>
</body></html>
)HTML";
    auto put = [&page](const std::string &mark, const std::string &value) {
        size_t at = page.find(mark);
        if (at != std::string::npos) page.replace(at, mark.size(), value);
    };
    put("@TITLE@", html_escape(title));
    put("@ACCENT@", accent());
    put("@ITEMS@", folder_items(s, dir));
    put("@PATH@", json_str(rel));
    put("@ROOT@", json_str(s.name));
    put("@GEN@", std::to_string(g_generation ? g_generation() : 0));
    put("@ICONS@", kIcons);
    return page;
}

// ---- a folder as a ZIP ------------------------------------------------------------------------------------------
// Made while it is sent (nothing kept in memory or on the disk): the files are "stored" (pictures, films and music
// are packed already), the CRC follows each file in a data descriptor, ZIP64 only where a size or a place needs it.
// The length is counted before the first byte, so the browser shows how much is left; a file that changes meanwhile
// is cut or filled up with zeros to its counted size, so the archive stays whole.

namespace zip {

guint32 crc_table[256];

void init_crc() {
    static bool done = false;
    if (done) return;
    done = true;
    for (guint32 i = 0; i < 256; ++i) {
        guint32 c = i;
        for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        crc_table[i] = c;
    }
}

guint32 crc(guint32 c, const guchar *p, size_t n) {
    c = ~c;
    while (n--) c = crc_table[(c ^ *p++) & 0xFF] ^ (c >> 8);
    return ~c;
}

constexpr guint64 kMax32 = 0xFFFFFFFFull;

struct Entry {
    std::string name;            // inside the archive ("Folder/sub/file.jpg", a folder ends with "/")
    std::string path;            // on the disk ("" for a folder)
    guint64 size = 0;
    bool dir = false;
    guint16 time = 0, date = 0;  // DOS
    guint32 mode = 0;
    guint32 crc = 0;
    guint64 offset = 0;          // of its local header
    bool big() const { return size >= kMax32; }
};

struct Job {
    std::vector<Entry> e;
    guint64 total = 0;           // the whole length
    size_t i = 0;                // the entry being written
    int phase = 0;               // 0 local header, 1 data, 2 descriptor, 3 the central directory, 4 done
    FILE *f = nullptr;
    guint64 sent = 0;            // of the current file's data
    guint64 pos = 0;             // bytes written so far
    ~Job() { if (f) fclose(f); }
};

void put16(std::string &o, unsigned v) { o += char(v & 0xFF); o += char((v >> 8) & 0xFF); }
void put32(std::string &o, guint32 v) { put16(o, v & 0xFFFF); put16(o, v >> 16); }
void put64(std::string &o, guint64 v) { put32(o, guint32(v & kMax32)); put32(o, guint32(v >> 32)); }

guint64 local_len(const Entry &x) { return 30 + x.name.size() + (x.big() ? 20 : 0); }
guint64 desc_len(const Entry &x) { return x.dir ? 0 : (x.big() ? 24 : 16); }
guint64 central_extra(const Entry &x) {
    guint64 n = (x.big() ? 16 : 0) + (x.offset >= kMax32 ? 8 : 0);
    return n ? 4 + n : 0;
}

// The files and folders under `dir` (hidden ones and links out of the share left out), in the archive under `prefix`.
void walk(const std::string &root, const std::string &dir, const std::string &prefix, std::vector<Entry> &out,
          std::vector<std::string> &seen) {
    std::vector<std::string> names;
    if (GDir *d = g_dir_open(dir.c_str(), 0, nullptr)) {
        while (const char *n = g_dir_read_name(d))
            if (n[0] != '.') names.push_back(n);
        g_dir_close(d);
    }
    std::sort(names.begin(), names.end());
    for (const auto &n : names) {
        std::string full = dir + "/" + n;
        char real[PATH_MAX];
        if (!realpath(full.c_str(), real)) continue;
        std::string r = real;
        if (r != root && r.rfind(root + "/", 0) != 0) continue;
        struct stat st;
        if (stat(r.c_str(), &st) != 0) continue;
        Entry x;
        x.name = prefix + n;
        x.mode = st.st_mode;
        struct tm tm {};
        time_t mt = st.st_mtime;
        localtime_r(&mt, &tm);
        if (tm.tm_year < 80) { tm.tm_year = 80; tm.tm_mon = 0; tm.tm_mday = 1; tm.tm_hour = tm.tm_min = tm.tm_sec = 0; }
        x.time = guint16((tm.tm_hour << 11) | (tm.tm_min << 5) | (tm.tm_sec / 2));
        x.date = guint16(((tm.tm_year - 80) << 9) | ((tm.tm_mon + 1) << 5) | tm.tm_mday);
        if (S_ISDIR(st.st_mode)) {
            if (std::find(seen.begin(), seen.end(), r) != seen.end()) continue;   // a link back up: no loop
            seen.push_back(r);
            x.dir = true;
            x.name += "/";
            out.push_back(x);
            walk(root, r, x.name, out, seen);
        } else if (S_ISREG(st.st_mode)) {
            x.path = r;
            x.size = static_cast<guint64>(st.st_size);
            out.push_back(x);
        }
    }
}

// The places of the entries and the whole length.
void plan(Job &j) {
    guint64 at = 0;
    for (auto &x : j.e) {
        x.offset = at;
        at += local_len(x) + x.size + desc_len(x);
    }
    guint64 cd = 0;
    for (const auto &x : j.e) cd += 46 + x.name.size() + central_extra(x);
    bool z64 = j.e.size() >= 0xFFFF || at >= kMax32 || cd >= kMax32;
    j.total = at + cd + (z64 ? 56 + 20 : 0) + 22;
}

void local_header(const Entry &x, std::string &o) {
    put32(o, 0x04034b50);
    put16(o, x.big() ? 45 : 20);
    put16(o, (1u << 11) | (x.dir ? 0 : (1u << 3)));   // UTF-8 names; the CRC and sizes follow the data
    put16(o, 0);                                       // stored
    put16(o, x.time);
    put16(o, x.date);
    put32(o, 0);
    put32(o, x.big() ? guint32(kMax32) : 0);
    put32(o, x.big() ? guint32(kMax32) : 0);
    put16(o, x.name.size());
    put16(o, x.big() ? 20 : 0);
    o += x.name;
    if (x.big()) { put16(o, 1); put16(o, 16); put64(o, 0); put64(o, 0); }
}

void central(const Job &j, std::string &o) {
    guint64 start = 0;
    for (const auto &x : j.e) start += local_len(x) + x.size + desc_len(x);
    guint64 cd = 0;
    for (const auto &x : j.e) {
        size_t before = o.size();
        bool big = x.big(), far = x.offset >= kMax32;
        put32(o, 0x02014b50);
        put16(o, (3u << 8) | 45);                      // made on Unix
        put16(o, big || far ? 45 : 20);
        put16(o, (1u << 11) | (x.dir ? 0 : (1u << 3)));
        put16(o, 0);
        put16(o, x.time);
        put16(o, x.date);
        put32(o, x.crc);
        put32(o, big ? guint32(kMax32) : guint32(x.size));
        put32(o, big ? guint32(kMax32) : guint32(x.size));
        put16(o, x.name.size());
        put16(o, central_extra(x));
        put16(o, 0);                                   // comment
        put16(o, 0);                                   // disk
        put16(o, 0);                                   // internal attributes
        put32(o, (x.mode & 0xFFFF) << 16 | (x.dir ? 0x10 : 0));
        put32(o, far ? guint32(kMax32) : guint32(x.offset));
        o += x.name;
        if (central_extra(x)) {
            put16(o, 1);
            put16(o, central_extra(x) - 4);
            if (big) { put64(o, x.size); put64(o, x.size); }
            if (far) put64(o, x.offset);
        }
        cd += o.size() - before;
    }
    guint64 n = j.e.size();
    bool z64 = n >= 0xFFFF || start >= kMax32 || cd >= kMax32;
    if (z64) {
        put32(o, 0x06064b50);                          // the ZIP64 end record
        put64(o, 44);
        put16(o, (3u << 8) | 45);
        put16(o, 45);
        put32(o, 0);
        put32(o, 0);
        put64(o, n);
        put64(o, n);
        put64(o, cd);
        put64(o, start);
        put32(o, 0x07064b50);                          // … and where it is
        put32(o, 0);
        put64(o, start + cd);
        put32(o, 1);
    }
    put32(o, 0x06054b50);
    put16(o, 0);
    put16(o, 0);
    put16(o, z64 ? 0xFFFF : n);
    put16(o, z64 ? 0xFFFF : n);
    put32(o, z64 ? guint32(kMax32) : guint32(cd));
    put32(o, z64 ? guint32(kMax32) : guint32(start));
    put16(o, 0);
}

// The next piece of the archive (up to about 256 KB); empty when all was written.
std::string next(Job &j) {
    constexpr size_t kPiece = 256 * 1024;
    std::string o;
    while (o.size() < kPiece && j.phase != 4) {
        if (j.phase == 3) { central(j, o); j.phase = 4; break; }
        if (j.i >= j.e.size()) { j.phase = 3; continue; }
        Entry &x = j.e[j.i];
        if (j.phase == 0) {
            local_header(x, o);
            x.crc = 0;
            j.sent = 0;
            if (x.dir) { ++j.i; continue; }
            j.f = fopen(x.path.c_str(), "rb");
            j.phase = 1;
        } else if (j.phase == 1) {
            guint64 want = std::min<guint64>(x.size - j.sent, kPiece - o.size());
            if (want) {
                size_t at = o.size();
                o.resize(at + want, '\0');
                size_t got = j.f ? fread(&o[at], 1, want, j.f) : 0;
                (void)got;                             // a shorter file: the rest stays zeros
                x.crc = crc(x.crc, reinterpret_cast<const guchar *>(&o[at]), want);
                j.sent += want;
            }
            if (j.sent >= x.size) {
                if (j.f) { fclose(j.f); j.f = nullptr; }
                j.phase = 2;
            }
        } else if (j.phase == 2) {
            put32(o, 0x08074b50);
            put32(o, x.crc);
            if (x.big()) { put64(o, x.size); put64(o, x.size); }
            else { put32(o, guint32(x.size)); put32(o, guint32(x.size)); }
            ++j.i;
            j.phase = 0;
        }
    }
    j.pos += o.size();
    return o;
}

void feed(SoupServerMessage *msg, gpointer p) {
    auto *j = static_cast<Job *>(p);
    SoupMessageBody *body = soup_server_message_get_response_body(msg);
    std::string piece = next(*j);
    if (piece.empty()) soup_message_body_complete(body);
    else soup_message_body_append(body, SOUP_MEMORY_COPY, piece.data(), piece.size());
    soup_server_message_unpause(msg);
}

// The folder `dir` (real path) as "<name>.zip": the files are listed in a thread, then the archive is sent.
void send(SoupServerMessage *msg, const std::string &root, const std::string &dir, const std::string &name) {
    init_crc();
    soup_server_message_pause(msg);
    g_object_ref(msg);
    std::thread([msg, root, dir, name] {
        auto *j = new Job;
        std::vector<std::string> seen{dir};
        walk(root, dir, name + "/", j->e, seen);
        plan(*j);
        auto *ctx = new std::pair<SoupServerMessage *, std::pair<Job *, std::string>>(msg, {j, name});
        g_idle_add([](gpointer p) -> gboolean {
            auto *c = static_cast<std::pair<SoupServerMessage *, std::pair<Job *, std::string>> *>(p);
            SoupServerMessage *m = c->first;
            Job *job = c->second.first;
            SoupMessageHeaders *hdr = soup_server_message_get_response_headers(m);
            soup_server_message_set_status(m, SOUP_STATUS_OK, nullptr);
            soup_message_headers_set_content_type(hdr, "application/zip", nullptr);
            soup_message_headers_set_content_length(hdr, static_cast<goffset>(job->total));
            gchar *fn = g_uri_escape_string((c->second.second + ".zip").c_str(), nullptr, FALSE);
            std::string cd = std::string("attachment; filename*=UTF-8''") + fn;
            g_free(fn);
            soup_message_headers_replace(hdr, "Content-Disposition", cd.c_str());
            soup_message_headers_replace(hdr, "Cache-Control", "no-cache");
            soup_message_body_set_accumulate(soup_server_message_get_response_body(m), FALSE);
            g_signal_connect(m, "wrote-chunk", G_CALLBACK(feed), job);
            g_signal_connect(m, "finished", G_CALLBACK(+[](SoupServerMessage *mm, gpointer jp) {
                g_signal_handlers_disconnect_by_data(mm, jp);
                delete static_cast<Job *>(jp);
            }), job);
            if (std::strcmp(soup_server_message_get_method(m), "HEAD") == 0) soup_server_message_unpause(m);
            else feed(m, job);
            g_object_unref(m);
            delete c;
            return G_SOURCE_REMOVE;
        }, ctx);
    }).detach();
}

}  // namespace zip

// ---- the server ------------------------------------------------------------------------------------------------

void answer(SoupServerMessage *msg, guint code, const char *type, const std::string &body) {
    soup_server_message_set_status(msg, code, nullptr);
    soup_message_headers_replace(soup_server_message_get_response_headers(msg), "Cache-Control", "no-cache");
    soup_server_message_set_response(msg, type, SOUP_MEMORY_COPY, body.data(), body.size());
}

void answer_text(SoupServerMessage *msg, guint code, const char *text) {
    answer(msg, code, "text/plain; charset=utf-8", text);
}

void handle(SoupServer *, SoupServerMessage *msg, const char *path, GHashTable *, gpointer p) {
    Share *s = find_id(GPOINTER_TO_INT(p));
    if (!s) { answer_text(msg, SOUP_STATUS_GONE, "The sharing stopped."); return; }
    const char *method = soup_server_message_get_method(msg);
    if (std::strcmp(method, "GET") != 0 && std::strcmp(method, "HEAD") != 0) {
        answer_text(msg, SOUP_STATUS_METHOD_NOT_ALLOWED, "Only reading is allowed.");
        return;
    }
    gchar *un = g_uri_unescape_string(path, nullptr);
    if (!un || un[0] != '/') { g_free(un); answer_text(msg, SOUP_STATUS_BAD_REQUEST, "Bad address."); return; }
    std::string rel = un;
    g_free(un);
    // hidden names (.ssh, .git …) and ".." are never served
    if (rel.find("/.") != std::string::npos) { answer_text(msg, SOUP_STATUS_NOT_FOUND, "Not found."); return; }
    std::string full = s->root + rel;
    char real[PATH_MAX];
    if (!realpath(full.c_str(), real)) { answer_text(msg, SOUP_STATUS_NOT_FOUND, "Not found."); return; }
    std::string r = real;
    if (!inside(*s, r)) { answer_text(msg, SOUP_STATUS_FORBIDDEN, "Outside the shared folder."); return; }
    struct stat st;
    if (stat(r.c_str(), &st) != 0) { answer_text(msg, SOUP_STATUS_NOT_FOUND, "Not found."); return; }
    GUri *uri = soup_server_message_get_uri(msg);
    std::string q = uri && g_uri_get_query(uri) ? g_uri_get_query(uri) : "";
    SoupMessageHeaders *hdr = soup_server_message_get_response_headers(msg);
    soup_message_headers_replace(hdr, "X-Content-Type-Options", "nosniff");
    if (S_ISDIR(st.st_mode)) {
        if (rel.back() != '/') {                                    // folders end with "/" (relative links work)
            gchar *esc = g_uri_escape_string((rel + "/").c_str(), "/", FALSE);
            soup_server_message_set_redirect(msg, SOUP_STATUS_MOVED_PERMANENTLY, esc);
            g_free(esc);
            return;
        }
        if (q == "zip") {                                           // the whole folder as one ZIP
            gchar *b = g_path_get_basename(r.c_str());
            std::string zname = r == s->root ? s->name : b;
            g_free(b);
            zip::send(msg, s->root, r, zname);
        } else if (q == "opusfm-theme") answer(msg, SOUP_STATUS_OK, "application/json", theme_json());
        else if (q == "opusfm-list") answer(msg, SOUP_STATUS_OK, "application/json", folder_items(*s, r));
        else answer(msg, SOUP_STATUS_OK, "text/html; charset=utf-8", folder_page(*s, rel, r));
    } else if (S_ISREG(st.st_mode)) {
        GError *err = nullptr;
        GMappedFile *mf = g_mapped_file_new(r.c_str(), FALSE, &err);
        if (!mf) {
            answer_text(msg, SOUP_STATUS_FORBIDDEN, err ? err->message : "Cannot read the file.");
            if (err) g_error_free(err);
            return;
        }
        GBytes *bytes = g_mapped_file_get_bytes(mf);
        g_mapped_file_unref(mf);                                    // the bytes keep the mapping
        gchar *base = g_path_get_basename(r.c_str());
        gboolean uncertain = FALSE;
        gchar *ct = g_content_type_guess(base, nullptr, 0, &uncertain);
        gchar *mime = g_content_type_get_mime_type(ct);
        std::string type = mime ? mime : "application/octet-stream";
        if (type.rfind("text/", 0) == 0) type += "; charset=utf-8";
        soup_server_message_set_status(msg, SOUP_STATUS_OK, nullptr);
        soup_message_headers_set_content_type(hdr, type.c_str(), nullptr);
        soup_message_headers_replace(hdr, "Accept-Ranges", "bytes");   // libsoup answers a part (films can be wound)
        if (q == "dl") {                                            // the download icon
            gchar *fn = g_uri_escape_string(base, nullptr, FALSE);
            std::string cd = std::string("attachment; filename*=UTF-8''") + fn;
            soup_message_headers_replace(hdr, "Content-Disposition", cd.c_str());
            g_free(fn);
        }
        soup_message_body_append_bytes(soup_server_message_get_response_body(msg), bytes);
        g_bytes_unref(bytes);
        g_free(mime);
        g_free(ct);
        g_free(base);
    } else {
        answer_text(msg, SOUP_STATUS_NOT_FOUND, "Not found.");
    }
}

// the IPv4 addresses of this computer in the local network
std::vector<std::string> lan_addresses() {
    std::vector<std::string> out;
    struct ifaddrs *list = nullptr;
    if (getifaddrs(&list) != 0) return out;
    for (struct ifaddrs *i = list; i; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET) continue;
        if (std::strcmp(i->ifa_name, "lo") == 0 || std::strncmp(i->ifa_name, "docker", 6) == 0 ||
            std::strncmp(i->ifa_name, "veth", 4) == 0 || std::strncmp(i->ifa_name, "virbr", 5) == 0) continue;
        char b[INET_ADDRSTRLEN];
        if (inet_ntop(AF_INET, &reinterpret_cast<struct sockaddr_in *>(i->ifa_addr)->sin_addr, b, sizeof b))
            out.push_back(b);
    }
    freeifaddrs(list);
    return out;
}

void stop_server(Share *s) {
    if (s->server) {
        soup_server_disconnect(s->server);
        g_object_unref(s->server);
        s->server = nullptr;
    }
}

#ifdef HAVE_QRENCODE
GdkTexture *qr_texture(const std::string &text) {
    QRcode *q = QRcode_encodeString(text.c_str(), 0, QR_ECLEVEL_M, QR_MODE_8, 1);
    if (!q) return nullptr;
    const int scale = 6, quiet = 3, w = q->width, side = (w + 2 * quiet) * scale;
    std::vector<guchar> px(static_cast<size_t>(side) * side * 3, 255);
    for (int y = 0; y < w; ++y)
        for (int x = 0; x < w; ++x)
            if (q->data[y * w + x] & 1)
                for (int dy = 0; dy < scale; ++dy)
                    for (int dx = 0; dx < scale; ++dx) {
                        size_t at = ((static_cast<size_t>(y + quiet) * scale + dy) * side + (x + quiet) * scale + dx) * 3;
                        px[at] = px[at + 1] = px[at + 2] = 0;
                    }
    QRcode_free(q);
    GBytes *b = g_bytes_new(px.data(), px.size());
    GdkTexture *t = gdk_memory_texture_new(side, side, GDK_MEMORY_R8G8B8, b, static_cast<gsize>(side) * 3);
    g_bytes_unref(b);
    return t;
}
#endif

bool port_ours(int port, const Share *except) {
    for (const Share *o : g_shares)
        if (o != except && o->server && o->port == port) return true;
    return false;
}

std::string clock_text(gint64 us) {
    long sec = static_cast<long>(std::max<gint64>(0, us) / G_USEC_PER_SEC);
    char b[32];
    if (sec >= 3600) std::snprintf(b, sizeof b, "%ld:%02ld:%02ld", sec / 3600, sec / 60 % 60, sec % 60);
    else std::snprintf(b, sizeof b, "%ld:%02ld", sec / 60, sec % 60);
    return b;
}

std::string short_addr(const Share &s) {
    std::string a = s.url;
    if (a.rfind("http://", 0) == 0) a = a.substr(7);
    if (!a.empty() && a.back() == '/') a.pop_back();
    return a;
}

// one line of the addresses: what it is for, the address, a copy key
void add_address(Share *s, int row, const char *what, const std::string &url) {
    GtkWidget *l = gtk_label_new(what);
    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    gtk_widget_add_css_class(l, "dim-label");
    GtkWidget *a = gtk_label_new(url.c_str());
    gtk_label_set_xalign(GTK_LABEL(a), 0.0f);
    gtk_label_set_selectable(GTK_LABEL(a), TRUE);
    gtk_widget_add_css_class(a, "ws-addr");
    gtk_widget_set_hexpand(a, TRUE);
    GtkWidget *c = gtk_button_new_from_icon_name("opusfm-copy-symbolic");
    gtk_widget_add_css_class(c, "flat");
    gtk_widget_set_focusable(c, FALSE);
    gtk_widget_set_tooltip_text(c, "Copy the address");
    g_object_set_data_full(G_OBJECT(c), "url", g_strdup(url.c_str()), g_free);
    g_signal_connect(c, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer) {
        auto *u = static_cast<const char *>(g_object_get_data(G_OBJECT(b), "url"));
        gdk_clipboard_set_text(gtk_widget_get_clipboard(GTK_WIDGET(b)), u);
        gtk_widget_add_css_class(GTK_WIDGET(b), "ws-copied");
        g_object_ref(b);
        g_timeout_add(700, [](gpointer w) -> gboolean {
            gtk_widget_remove_css_class(GTK_WIDGET(w), "ws-copied");
            g_object_unref(w);
            return G_SOURCE_REMOVE;
        }, b);
    }), nullptr);
    gtk_grid_attach(GTK_GRID(s->addrs), l, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(s->addrs), a, 1, row, 1, 1);
    gtk_grid_attach(GTK_GRID(s->addrs), c, 2, row, 1, 1);
}

// (Re)starts the server with the current choice (a taken port: the next free one) and shows the addresses.
bool start(Share *s) {
    stop_server(s);
    GError *err = nullptr;
    bool ok = false;
    for (int tries = 0; tries < 40; ++tries, ++s->port) {
        if (s->port > 65535) s->port = 1024;
        if (port_ours(s->port, s)) continue;
        s->server = soup_server_new("server-header", "OpusFM", nullptr);
        soup_server_add_handler(s->server, nullptr, handle, GINT_TO_POINTER(s->id), nullptr);
        g_clear_error(&err);
        ok = s->lan ? soup_server_listen_all(s->server, s->port, static_cast<SoupServerListenOptions>(0), &err)
                    : soup_server_listen_local(s->server, s->port, SOUP_SERVER_LISTEN_IPV4_ONLY, &err);
        if (ok) break;
        stop_server(s);
        if (!g_error_matches(err, G_IO_ERROR, G_IO_ERROR_ADDRESS_IN_USE)) break;   // another trouble: no use going on
    }
    while (GtkWidget *c = gtk_widget_get_first_child(s->addrs)) gtk_grid_remove(GTK_GRID(s->addrs), c);
    if (!ok) {
        std::string t = std::string("Cannot share: ") + (err ? err->message : "no free port");
        GtkWidget *l = gtk_label_new(t.c_str());
        gtk_label_set_wrap(GTK_LABEL(l), TRUE);
        gtk_grid_attach(GTK_GRID(s->addrs), l, 0, 0, 3, 1);
        s->url.clear();
    } else {
        std::string port = std::to_string(s->port);
        s->url = "http://localhost:" + port + "/";
        int row = 0;
        add_address(s, row++, "This computer", s->url);
        add_address(s, row++, "Virtual machine (QEMU)", "http://10.0.2.2:" + port + "/");
        if (s->lan) {
            std::vector<std::string> ips = lan_addresses();
            for (const auto &ip : ips) add_address(s, row++, "Local network", "http://" + ip + ":" + port + "/");
            if (!ips.empty()) s->url = "http://" + ips.front() + ":" + port + "/";
        }
        if (!s->started) s->started = g_get_monotonic_time();
    }
    g_clear_error(&err);
#ifdef HAVE_QRENCODE
    GdkTexture *t = (ok && s->lan) ? qr_texture(s->url) : nullptr;
    gtk_picture_set_paintable(GTK_PICTURE(s->qr), t ? GDK_PAINTABLE(t) : nullptr);
    gtk_widget_set_visible(s->qr_card, t != nullptr);
    if (t) g_object_unref(t);
#endif
    if (s->face_addr) gtk_label_set_text(GTK_LABEL(s->face_addr), short_addr(*s).c_str());
    taskbar::set_title(GTK_WINDOW(s->win), s->name + " · " + short_addr(*s));
    return ok;
}

// every second: how long it runs, the time left; the automatic stop
gboolean tick(gpointer p) {
    Share *s = find_id(GPOINTER_TO_INT(p));
    if (!s) return G_SOURCE_REMOVE;
    gint64 now = g_get_monotonic_time();
    if (s->stop_at && now >= s->stop_at) {
        s->tick = 0;
        gtk_window_destroy(GTK_WINDOW(s->win));                     // stops the sharing (destroy)
        return G_SOURCE_REMOVE;
    }
    std::string run = s->started ? clock_text(now - s->started) : "–";
    std::string left = s->stop_at ? clock_text(s->stop_at - now) : "";
    std::string st = "Running " + run + (s->stop_at ? "  ·  stops in " + left : "");
    gtk_label_set_text(GTK_LABEL(s->status), st.c_str());
    if (s->face_time) gtk_label_set_text(GTK_LABEL(s->face_time), run.c_str());
    if (s->face_left && s->face_left_icon) {
        gtk_label_set_text(GTK_LABEL(s->face_left), left.c_str());
        gtk_widget_set_visible(s->face_left, s->stop_at != 0);
        gtk_widget_set_visible(s->face_left_icon, s->stop_at != 0);
    }
    return G_SOURCE_CONTINUE;
}

// How much is shared: folders, files and their size under the folder (hidden ones left out), counted in a thread.
void count_shared(Share *s) {
    int id = s->id;
    std::string root = s->root;
    std::thread([id, root] {
        long long dirs = 0, files = 0, bytes = 0;
        std::vector<std::string> todo{root};
        while (!todo.empty() && files < 2000000) {
            std::string d = todo.back();
            todo.pop_back();
            GDir *dir = g_dir_open(d.c_str(), 0, nullptr);
            if (!dir) continue;
            while (const char *n = g_dir_read_name(dir)) {
                if (n[0] == '.') continue;
                std::string f = d + "/" + n;
                struct stat st;
                if (lstat(f.c_str(), &st) != 0) continue;            // links are not followed (they may lead out)
                if (S_ISDIR(st.st_mode)) { ++dirs; todo.push_back(f); }
                else if (S_ISREG(st.st_mode)) { ++files; bytes += st.st_size; }
            }
            g_dir_close(dir);
        }
        auto *res = new std::pair<int, std::string>(id, "");
        gchar *sz = g_format_size(static_cast<guint64>(bytes));
        res->second = std::to_string(dirs) + (dirs == 1 ? " folder" : " folders") + "  ·  " + std::to_string(files) +
                      (files == 1 ? " file" : " files") + "  ·  " + sz + " shared";
        g_free(sz);
        g_idle_add([](gpointer p) -> gboolean {
            auto *r = static_cast<std::pair<int, std::string> *>(p);
            if (Share *sh = find_id(r->first)) gtk_label_set_text(GTK_LABEL(sh->stats), r->second.c_str());
            delete r;
            return G_SOURCE_REMOVE;
        }, res);
    }).detach();
}

void ensure_css() {
    static bool done = false;
    if (done) return;
    done = true;
    GtkCssProvider *cp = gtk_css_provider_new();
    gtk_css_provider_load_from_string(cp,
        ".ws-card { padding: 10px 12px; border-radius: 8px; background: alpha(currentColor, 0.05); }"
        ".ws-addr { font-family: monospace; }"
        ".ws-folder { font-weight: bold; font-size: 1.1em; }"
        ".ws-qr { padding: 8px; border-radius: 6px; background: white; }"
        "button.ws-copied, button.ws-copied:hover { background: #2ec27e; color: #0b2e1b; }"
        ".ws-chip image { opacity: 0.8; }"
        ".ws-chip .ws-num { font-feature-settings: \"tnum\"; opacity: 0.8; }");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(cp);
}

// The chip of a minimised sharing: the folder, the address, how long it runs, the time left (a click: the window).
GtkWidget *face(GtkWindow *w) {
    Share *s = find_id(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "share-id")));
    GtkWidget *b = gtk_button_new();                    // looks like the chip of a copy (taskbar adds task-chip)
    gtk_widget_add_css_class(b, "ws-chip");
    gtk_widget_set_hexpand(b, TRUE);
    gtk_widget_set_focusable(b, FALSE);
    if (!s) return b;
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    auto icon = [&box](const char *name, const char *tip) {
        GtkWidget *i = gtk_image_new_from_icon_name(name);
        gtk_widget_set_tooltip_text(i, tip);
        gtk_box_append(GTK_BOX(box), i);
        return i;
    };
    icon("opusfm-share-world-symbolic", "Shared over the web");
    GtkWidget *n = gtk_label_new(s->root.c_str());     // the shared folder, its whole path (… in the middle)
    gtk_label_set_ellipsize(GTK_LABEL(n), PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_width_chars(GTK_LABEL(n), 8);
    gtk_label_set_max_width_chars(GTK_LABEL(n), 200);
    gtk_widget_set_hexpand(n, TRUE);
    gtk_label_set_xalign(GTK_LABEL(n), 0.0f);
    gtk_box_append(GTK_BOX(box), n);
    s->face_addr = gtk_label_new(short_addr(*s).c_str());
    gtk_widget_add_css_class(s->face_addr, "ws-num");
    gtk_box_append(GTK_BOX(box), s->face_addr);
    icon("opusfm-share-clock-symbolic", "Running for");
    s->face_time = gtk_label_new("");
    gtk_widget_add_css_class(s->face_time, "ws-num");
    gtk_box_append(GTK_BOX(box), s->face_time);
    s->face_left_icon = icon("opusfm-share-hourglass-symbolic", "Stops in");
    s->face_left = gtk_label_new("");
    gtk_widget_add_css_class(s->face_left, "ws-num");
    gtk_box_append(GTK_BOX(box), s->face_left);
    for (GtkWidget **p : {&s->face_addr, &s->face_time, &s->face_left, &s->face_left_icon})
        g_object_add_weak_pointer(G_OBJECT(*p), reinterpret_cast<gpointer *>(p));
    gtk_button_set_child(GTK_BUTTON(b), box);
    gtk_widget_set_tooltip_text(b, (s->root + "\n" + s->url + "\nClick: the window of the sharing").c_str());
    g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) {
        if (Share *sh = find_id(GPOINTER_TO_INT(p))) taskbar::restore(GTK_WINDOW(sh->win));
    }), GINT_TO_POINTER(s->id));
    tick(GINT_TO_POINTER(s->id));
    return b;
}

// the choices of "Stop automatically" in minutes (0 = never)
int stop_minutes(guint i) {
    static const int minutes[] = {0, 15, 60, 240};
    return i < 4 ? minutes[i] : 0;
}

// the chip's labels no longer point into a sharing that ends
void forget_face(Share *s) {
    for (GtkWidget **w : {&s->face_addr, &s->face_time, &s->face_left, &s->face_left_icon})
        if (*w) g_object_remove_weak_pointer(G_OBJECT(*w), reinterpret_cast<gpointer *>(w));
}

}  // namespace

void open(GtkWindow *parent, const std::string &folder, int port, bool lan) {
    char real[PATH_MAX];
    if (!realpath(folder.c_str(), real)) return;
    std::string root = real;
    if (root.size() > 1 && root.back() == '/') root.pop_back();
    for (Share *o : g_shares)                                       // shared already: its window again
        if (o->root == root) {
            if (gtk_widget_get_visible(o->win)) gtk_window_present(GTK_WINDOW(o->win));
            else taskbar::restore(GTK_WINDOW(o->win));
            return;
        }
    ensure_css();
    auto *s = new Share;
    s->id = g_next_id++;
    g_shares.push_back(s);
    s->root = root;
    gchar *base = g_path_get_basename(root.c_str());
    s->name = base;
    g_free(base);
    s->port = port >= 1024 && port <= 65535 ? port : 8000;
    s->lan = lan;

    s->win = gtk_window_new();
    dlgframe::header(GTK_WINDOW(s->win), "Share the folder over the web");
    if (parent) gtk_window_set_transient_for(GTK_WINDOW(s->win), parent);
    gtk_window_set_default_size(GTK_WINDOW(s->win), 720, -1);
    g_object_set_data(G_OBJECT(s->win), "share-id", GINT_TO_POINTER(s->id));
    g_object_set_data(G_OBJECT(s->win), "task-face", reinterpret_cast<gpointer>(&face));
    g_object_set_data(G_OBJECT(s->win), "task-plain", GINT_TO_POINTER(1));   // a chip like a copy's …
    g_object_set_data(G_OBJECT(s->win), "task-low", GINT_TO_POINTER(1));     // … under the buttons

    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    for (auto set : {gtk_widget_set_margin_top, gtk_widget_set_margin_start, gtk_widget_set_margin_end}) set(box, 14);
    gtk_widget_set_margin_bottom(box, 6);

    // the folder and how much of it is shared
    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_box_append(GTK_BOX(head), gtk_image_new_from_icon_name("opusfm-folder-symbolic"));
    GtkWidget *ht = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    GtkWidget *what = gtk_label_new(root.c_str());
    gtk_widget_add_css_class(what, "ws-folder");
    gtk_label_set_xalign(GTK_LABEL(what), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(what), PANGO_ELLIPSIZE_MIDDLE);
    s->stats = gtk_label_new("counting…");
    gtk_label_set_xalign(GTK_LABEL(s->stats), 0.0f);
    gtk_widget_add_css_class(s->stats, "dim-label");
    gtk_box_append(GTK_BOX(ht), what);
    gtk_box_append(GTK_BOX(ht), s->stats);
    gtk_box_append(GTK_BOX(head), ht);
    gtk_box_append(GTK_BOX(box), head);

    // the addresses, and the QR code beside them
    GtkWidget *mid = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    s->addrs = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(s->addrs), 14);
    gtk_grid_set_row_spacing(GTK_GRID(s->addrs), 2);
    gtk_widget_add_css_class(s->addrs, "ws-card");
    gtk_widget_set_hexpand(s->addrs, TRUE);
    gtk_widget_set_valign(s->addrs, GTK_ALIGN_FILL);            // as high as the QR card beside it
    gtk_grid_set_row_homogeneous(GTK_GRID(s->addrs), TRUE);      // the lines spread over that height
    gtk_box_append(GTK_BOX(mid), s->addrs);
    s->qr_card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_add_css_class(s->qr_card, "ws-card");
    gtk_widget_set_visible(s->qr_card, FALSE);
#ifdef HAVE_QRENCODE
    s->qr = gtk_picture_new();
    gtk_widget_add_css_class(s->qr, "ws-qr");
    gtk_widget_set_size_request(s->qr, 140, 140);
    gtk_picture_set_can_shrink(GTK_PICTURE(s->qr), TRUE);
    gtk_widget_set_tooltip_text(s->qr, "Phone: point the camera here");
    gtk_widget_set_valign(s->qr, GTK_ALIGN_CENTER);
    gtk_widget_set_vexpand(s->qr, TRUE);
    gtk_box_append(GTK_BOX(s->qr_card), s->qr);
    gtk_box_append(GTK_BOX(mid), s->qr_card);
#endif
    gtk_box_append(GTK_BOX(box), mid);

    // the choices
    GtkWidget *lan_check = gtk_check_button_new_with_label("Also for the local network (other computers, a phone)");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(lan_check), lan);
    gtk_widget_set_tooltip_text(lan_check, "Off: only this computer (and its virtual machines) can open the page");
    gtk_box_append(GTK_BOX(box), lan_check);
    GtkWidget *auto_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(auto_row), gtk_label_new("Stop automatically"));
    const char *stops[] = {"never", "in 15 minutes", "in 1 hour", "in 4 hours", nullptr};
    GtkWidget *stop_dd = gtk_drop_down_new_from_strings(stops);
    gtk_box_append(GTK_BOX(auto_row), stop_dd);
    gtk_box_append(GTK_BOX(box), auto_row);
    s->status = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(s->status), 0.0f);
    gtk_widget_add_css_class(s->status, "dim-label");
    gtk_box_append(GTK_BOX(box), s->status);
    GtkWidget *note = gtk_label_new("Read only  ·  hidden files are left out  ·  closing this window stops the sharing");
    gtk_label_set_xalign(GTK_LABEL(note), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(note), TRUE);
    gtk_widget_add_css_class(note, "dim-label");
    gtk_box_append(GTK_BOX(box), note);
    gtk_box_append(GTK_BOX(outer), box);

    // Stop alone on the left; Minimize and Open on the right
    GtkWidget *buttons = dlgframe::button_row();
    gtk_widget_set_halign(buttons, GTK_ALIGN_FILL);
    GtkWidget *stop = gtk_button_new_with_label("Stop sharing");
    gtk_widget_add_css_class(stop, "destructive-action");
    gtk_box_append(GTK_BOX(buttons), stop);
    GtkWidget *gap = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_hexpand(gap, TRUE);
    gtk_box_append(GTK_BOX(buttons), gap);
    if (GtkWidget *mini = taskbar::button(GTK_WINDOW(s->win), s->name, nullptr)) gtk_box_append(GTK_BOX(buttons), mini);
    GtkWidget *show = gtk_button_new_with_label("Open in the browser");
    gtk_widget_add_css_class(show, "suggested-action");
    gtk_box_append(GTK_BOX(buttons), show);
    gtk_box_append(GTK_BOX(outer), buttons);
    gtk_window_set_child(GTK_WINDOW(s->win), outer);

    g_signal_connect_swapped(stop, "clicked", G_CALLBACK(gtk_window_destroy), s->win);
    g_signal_connect(show, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) {
        Share *sh = find_id(GPOINTER_TO_INT(p));
        if (!sh || sh->url.empty()) return;
        GtkUriLauncher *l = gtk_uri_launcher_new(("http://localhost:" + std::to_string(sh->port) + "/").c_str());
        gtk_uri_launcher_launch(l, GTK_WINDOW(sh->win), nullptr, nullptr, nullptr);
        g_object_unref(l);
    }), GINT_TO_POINTER(s->id));
    g_signal_connect(lan_check, "toggled", G_CALLBACK(+[](GtkCheckButton *c, gpointer p) {
        Share *sh = find_id(GPOINTER_TO_INT(p));
        if (!sh) return;
        sh->lan = gtk_check_button_get_active(c);
        start(sh);
    }), GINT_TO_POINTER(s->id));
    g_signal_connect(stop_dd, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer p) {
        Share *sh = find_id(GPOINTER_TO_INT(p));
        if (!sh) return;
        int m = stop_minutes(gtk_drop_down_get_selected(GTK_DROP_DOWN(o)));
        sh->stop_at = m ? g_get_monotonic_time() + static_cast<gint64>(m) * 60 * G_USEC_PER_SEC : 0;
        tick(GINT_TO_POINTER(sh->id));
    }), GINT_TO_POINTER(s->id));
    g_signal_connect(s->win, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer p) {
        Share *sh = find_id(GPOINTER_TO_INT(p));
        if (!sh) return;
        stop_server(sh);
        if (sh->tick) g_source_remove(sh->tick);
        forget_face(sh);                                            // a chip may outlive it
        g_shares.erase(std::remove(g_shares.begin(), g_shares.end(), sh), g_shares.end());
        delete sh;
    }), GINT_TO_POINTER(s->id));

    start(s);
    gtk_window_set_focus(GTK_WINDOW(s->win), show);                // not the first address (it would show selected)
    count_shared(s);
    s->tick = g_timeout_add_seconds(1, tick, GINT_TO_POINTER(s->id));
    tick(GINT_TO_POINTER(s->id));
    gtk_window_present(GTK_WINDOW(s->win));
}

#endif  // HAVE_SHARE

}  // namespace webshare
