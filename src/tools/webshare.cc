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
#include <cstdlib>
#include <cstring>
#include <string>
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
footer { text-align: center; color: var(--dim); font-size: 13px; margin: 18px 0 30px; }
@media (max-width: 700px) { .hide-s { display: none; } #filter { width: 100%; } .tools { width: 100%; } }
</style></head><body>
<header>
  <div class="brand" id="brand">OpusFM</div>
  <nav class="crumbs" id="crumbs"></nav>
  <div class="tools">
    <input id="filter" type="search" placeholder="Filter…" autocomplete="off">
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
    h += '<tr><td class="name"><a href="' + href + '"><div class="ic" style="--c:' + (i.c || C[i.k]) + '">' + ic + '</div><span>' + esc(i.n) + '</span></a></td>' +
         '<td class="num dim">' + (i.d ? '' : size(i.s)) + '</td><td class="dim hide-s">' + date(i.m) + '</td>' +
         '<td class="dim hide-s">' + NAMES[i.k] + '</td>' +
         '<td>' + (i.d ? '' : '<a class="dl" href="' + href + '?dl" title="Download">' + svg('dl') + '</a>') + '</td></tr>';
  }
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
        if (q == "opusfm-theme") answer(msg, SOUP_STATUS_OK, "application/json", theme_json());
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
        ".ws-chip { padding: 0 8px; min-height: 0; }"
        ".ws-chip image { -gtk-icon-size: 14px; opacity: 0.8; }"
        ".ws-chip .ws-chip-addr { font-family: monospace; }");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(cp);
}

// The chip of a minimised sharing: the folder, the address, how long it runs, the time left (a click: the window).
GtkWidget *face(GtkWindow *w) {
    Share *s = find_id(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "share-id")));
    GtkWidget *b = gtk_button_new();
    gtk_widget_add_css_class(b, "flat");
    gtk_widget_add_css_class(b, "ws-chip");
    gtk_widget_set_hexpand(b, TRUE);
    gtk_widget_set_focusable(b, FALSE);
    if (!s) return b;
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    auto icon = [&box](const char *name, const char *tip) {
        GtkWidget *i = gtk_image_new_from_icon_name(name);
        gtk_widget_set_tooltip_text(i, tip);
        gtk_box_append(GTK_BOX(box), i);
        return i;
    };
    icon("opusfm-share-world-symbolic", "Shared over the web");
    GtkWidget *n = gtk_label_new(s->name.c_str());
    gtk_label_set_ellipsize(GTK_LABEL(n), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(n, TRUE);
    gtk_label_set_xalign(GTK_LABEL(n), 0.0f);
    gtk_box_append(GTK_BOX(box), n);
    s->face_addr = gtk_label_new(short_addr(*s).c_str());
    gtk_widget_add_css_class(s->face_addr, "ws-chip-addr");
    gtk_box_append(GTK_BOX(box), s->face_addr);
    icon("opusfm-share-clock-symbolic", "Running for");
    s->face_time = gtk_label_new("");
    gtk_box_append(GTK_BOX(box), s->face_time);
    s->face_left_icon = icon("opusfm-share-hourglass-symbolic", "Stops in");
    s->face_left = gtk_label_new("");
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
    gtk_widget_set_valign(s->addrs, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(mid), s->addrs);
    s->qr_card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_add_css_class(s->qr_card, "ws-card");
    gtk_widget_set_visible(s->qr_card, FALSE);
#ifdef HAVE_QRENCODE
    s->qr = gtk_picture_new();
    gtk_widget_add_css_class(s->qr, "ws-qr");
    gtk_widget_set_size_request(s->qr, 140, 140);
    gtk_picture_set_can_shrink(GTK_PICTURE(s->qr), TRUE);
    gtk_box_append(GTK_BOX(s->qr_card), s->qr);
    GtkWidget *ql = gtk_label_new("Phone: point the camera here");
    gtk_widget_add_css_class(ql, "dim-label");
    gtk_label_set_wrap(GTK_LABEL(ql), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(ql), 16);
    gtk_label_set_justify(GTK_LABEL(ql), GTK_JUSTIFY_CENTER);
    gtk_box_append(GTK_BOX(s->qr_card), ql);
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
