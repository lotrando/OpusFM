// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// webshare – see webshare.hh. The window follows dlgframe (variant B); the server is libsoup's SoupServer in the
// main loop (a file is sent mapped from the disk, not read into memory).
#include "webshare.hh"
#include "dlgframe.hh"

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
#include <vector>

namespace webshare {

#ifndef HAVE_SHARE

void open(GtkWindow *parent, const std::string &, int, bool, const std::string &) {
    GtkAlertDialog *a = gtk_alert_dialog_new("Sharing over the web is not built in");
    gtk_alert_dialog_set_detail(a, "OpusFM was built without libsoup (meson option share, USE flag share).");
    gtk_alert_dialog_show(a, parent);
    g_object_unref(a);
}

#else

namespace {

struct Share {
    SoupServer *server = nullptr;
    std::string root;                 // the shared folder (real path, no "/" at the end)
    std::string accent;
    int port = 8000;
    bool lan = false;
    GtkWidget *win = nullptr, *urls = nullptr, *status = nullptr, *qr = nullptr, *lan_check = nullptr;
    std::string url;                  // the main address (the local network one when shared there)
    guint served = 0;
};

Share *g_share = nullptr;            // one sharing at a time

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

// The page of one folder: the list as JSON, drawn and sorted by the script (folders first, like OpusFM).
std::string folder_page(const Share &s, const std::string &rel, const std::string &dir) {
    std::string items = "[";
    if (GDir *d = g_dir_open(dir.c_str(), 0, nullptr)) {
        bool first = true;
        while (const char *n = g_dir_read_name(d)) {
            if (n[0] == '.') continue;                               // hidden files are not shared
            std::string full = dir + "/" + n;
            struct stat st;
            if (stat(full.c_str(), &st) != 0) continue;
            char real[PATH_MAX];                                     // a link out of the shared folder is not listed
            if (!realpath(full.c_str(), real)) continue;
            if (std::string(real) != s.root && std::string(real).rfind(s.root + "/", 0) != 0) continue;
            bool is_dir = S_ISDIR(st.st_mode);
            if (!is_dir && !S_ISREG(st.st_mode)) continue;           // no sockets, devices …
            if (!first) items += ",";
            first = false;
            items += "{\"n\":" + json_str(n) + ",\"d\":" + (is_dir ? "1" : "0") +
                     ",\"s\":" + std::to_string(is_dir ? 0 : static_cast<long long>(st.st_size)) +
                     ",\"m\":" + std::to_string(static_cast<long long>(st.st_mtime)) +
                     ",\"k\":" + json_str(is_dir ? "folder" : kind_of(n)) +
                     ",\"t\":" + ((!is_dir && web_picture(n)) ? "1" : "0") + "}";
        }
        g_dir_close(d);
    }
    items += "]";

    gchar *base = g_path_get_basename(s.root.c_str());
    std::string root_name = base;
    g_free(base);
    std::string title = rel == "/" ? root_name : root_name + rel.substr(0, rel.size() - 1);

    std::string page = R"HTML(<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>@TITLE@ · OpusFM</title>
<style>
:root { --accent: @ACCENT@; --bg: #1e2124; --panel: #272b2f; --line: #353a40; --text: #e6e8ea; --dim: #9aa1a8; --hover: #2f3439; }
@media (prefers-color-scheme: light) {
  :root { --bg: #f4f5f6; --panel: #ffffff; --line: #e1e4e7; --text: #1d2125; --dim: #6b737b; --hover: #eef1f3; }
}
* { box-sizing: border-box; }
body { margin: 0; background: var(--bg); color: var(--text); font: 15px/1.4 system-ui, "Cantarell", "Noto Sans", sans-serif; }
header { position: sticky; top: 0; z-index: 2; background: var(--panel); border-bottom: 1px solid var(--line); padding: 12px 20px; display: flex; gap: 16px; align-items: center; flex-wrap: wrap; }
.brand { display: flex; align-items: center; gap: 8px; font-weight: 700; color: var(--accent); white-space: nowrap; }
.brand svg { width: 22px; height: 22px; }
.crumbs { flex: 1; min-width: 200px; display: flex; flex-wrap: wrap; gap: 2px; align-items: center; }
.crumbs a { color: var(--text); text-decoration: none; padding: 3px 7px; border-radius: 6px; }
.crumbs a:hover { background: var(--hover); }
.crumbs span { color: var(--dim); }
#filter { background: var(--bg); color: var(--text); border: 1px solid var(--line); border-radius: 8px; padding: 7px 12px; width: 260px; max-width: 100%; font: inherit; outline: none; }
#filter:focus { border-color: var(--accent); }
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
.ic svg { width: 22px; height: 22px; }
.ic img { width: 40px; height: 40px; object-fit: cover; border-radius: 8px; }
td.num, th.num { text-align: right; }
td.dim { color: var(--dim); }
.dl { color: var(--dim); display: inline-grid; place-items: center; width: 32px; height: 32px; border-radius: 8px; }
.dl:hover { color: var(--accent); background: var(--hover); }
.dl svg { width: 18px; height: 18px; }
.empty { text-align: center; color: var(--dim); padding: 40px; }
footer { text-align: center; color: var(--dim); font-size: 13px; margin: 18px 0 30px; }
@media (max-width: 700px) { .hide-s { display: none; } #filter { width: 100%; } }
</style></head><body>
<header>
  <div class="brand"><svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M3 7a2 2 0 0 1 2-2h4l2 2h8a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2z"/></svg>OpusFM</div>
  <nav class="crumbs" id="crumbs"></nav>
  <input id="filter" type="search" placeholder="Filter…" autocomplete="off">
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
const ITEMS = @ITEMS@;
const PATH = @PATH@;
const ROOT = @ROOT@;
const C = { folder: '#e5a50a', image: '#c061cb', audio: '#2ec27e', video: '#e66100', archive: '#986a44', disc: '#77767b',
            pdf: '#e01b24', document: '#3584e4', code: '#26a269', text: '#9a9996', file: '#8a8f95' };
const P = {
  folder: '<path d="M3 7a2 2 0 0 1 2-2h4l2 2h8a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2z"/>',
  image: '<rect x="3" y="3" width="18" height="18" rx="2"/><circle cx="9" cy="9" r="2"/><path d="m21 15-5-5L5 21"/>',
  audio: '<path d="M9 18V5l12-2v13"/><circle cx="6" cy="18" r="3"/><circle cx="18" cy="16" r="3"/>',
  video: '<rect x="2" y="5" width="15" height="14" rx="2"/><path d="m17 10 5-3v10l-5-3z"/>',
  archive: '<rect x="3" y="4" width="18" height="4" rx="1"/><path d="M5 8v11a1 1 0 0 0 1 1h12a1 1 0 0 0 1-1V8M10 12h4"/>',
  disc: '<circle cx="12" cy="12" r="9"/><circle cx="12" cy="12" r="2"/>',
  pdf: '<path d="M14 3H6a2 2 0 0 0-2 2v14a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V9z"/><path d="M14 3v6h6M8 15h8M8 18h5"/>',
  document: '<path d="M14 3H6a2 2 0 0 0-2 2v14a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V9z"/><path d="M14 3v6h6M8 13h8M8 17h8"/>',
  code: '<path d="m8 8-5 4 5 4M16 8l5 4-5 4M14 5l-4 14"/>',
  text: '<path d="M14 3H6a2 2 0 0 0-2 2v14a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V9z"/><path d="M14 3v6h6M8 13h6M8 17h8"/>',
  file: '<path d="M14 3H6a2 2 0 0 0-2 2v14a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V9z"/><path d="M14 3v6h6"/>'
};
const NAMES = { folder: 'Folder', image: 'Picture', audio: 'Music', video: 'Video', archive: 'Archive', disc: 'Disk image',
                pdf: 'PDF', document: 'Document', code: 'Source code', text: 'Text', file: 'File' };
const svg = (k, extra) => '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"' + (extra || '') + '>' + (P[k] || P.file) + '</svg>';
const DL = svg('file').replace(P.file, '<path d="M12 4v12m-5-5 5 5 5-5M5 20h14"/>');
const esc = s => s.replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
const size = b => { if (b < 1024) return b + ' B'; const u = ['KB', 'MB', 'GB', 'TB']; let i = -1; do { b /= 1024; i++; } while (b >= 1024 && i < 3); return b.toFixed(b < 10 ? 1 : 0) + ' ' + u[i]; };
const date = t => { const d = new Date(t * 1000), p = n => String(n).padStart(2, '0'); return d.getFullYear() + '-' + p(d.getMonth() + 1) + '-' + p(d.getDate()) + ' ' + p(d.getHours()) + ':' + p(d.getMinutes()); };
const coll = new Intl.Collator(undefined, { numeric: true, sensitivity: 'base' });
let key = localStorage.getItem('opusfm-sort') || 'n', dir = Number(localStorage.getItem('opusfm-dir') || 1);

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
    h += '<tr><td class="name"><a href="' + href + '"><div class="ic" style="--c:' + C[i.k] + '">' + ic + '</div><span>' + esc(i.n) + '</span></a></td>' +
         '<td class="num dim">' + (i.d ? '' : size(i.s)) + '</td><td class="dim hide-s">' + date(i.m) + '</td>' +
         '<td class="dim hide-s">' + NAMES[i.k] + '</td>' +
         '<td>' + (i.d ? '' : '<a class="dl" href="' + href + '?dl" title="Download">' + DL + '</a>') + '</td></tr>';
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

for (const th of document.querySelectorAll('th[data-k]'))
  th.addEventListener('click', () => {
    if (key === th.dataset.k) dir = -dir; else { key = th.dataset.k; dir = key === 'n' || key === 'k' ? 1 : -1; }
    localStorage.setItem('opusfm-sort', key); localStorage.setItem('opusfm-dir', dir); draw();
  });
document.getElementById('filter').addEventListener('input', draw);
crumbs(); draw();
</script>
</body></html>
)HTML";
    auto put = [&page](const std::string &mark, const std::string &value) {
        size_t at = page.find(mark);
        if (at != std::string::npos) page.replace(at, mark.size(), value);
    };
    put("@TITLE@", html_escape(title));
    put("@ACCENT@", s.accent);
    put("@ITEMS@", items);
    put("@PATH@", json_str(rel));
    put("@ROOT@", json_str(root_name));
    return page;
}

// ---- the server ------------------------------------------------------------------------------------------------

void answer_text(SoupServerMessage *msg, guint code, const char *text) {
    soup_server_message_set_status(msg, code, nullptr);
    soup_server_message_set_response(msg, "text/plain; charset=utf-8", SOUP_MEMORY_COPY, text, std::strlen(text));
}

void handle(SoupServer *, SoupServerMessage *msg, const char *path, GHashTable *query, gpointer p) {
    auto *s = static_cast<Share *>(p);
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
    if (r != s->root && r.rfind(s->root + "/", 0) != 0) {           // a link out of the shared folder
        answer_text(msg, SOUP_STATUS_FORBIDDEN, "Outside the shared folder.");
        return;
    }
    struct stat st;
    if (stat(r.c_str(), &st) != 0) { answer_text(msg, SOUP_STATUS_NOT_FOUND, "Not found."); return; }
    SoupMessageHeaders *hdr = soup_server_message_get_response_headers(msg);
    soup_message_headers_replace(hdr, "X-Content-Type-Options", "nosniff");
    if (S_ISDIR(st.st_mode)) {
        if (rel.back() != '/') {                                    // folders end with "/" (relative links work)
            gchar *esc = g_uri_escape_string((rel + "/").c_str(), "/", FALSE);
            soup_server_message_set_redirect(msg, SOUP_STATUS_MOVED_PERMANENTLY, esc);
            g_free(esc);
            return;
        }
        std::string page = folder_page(*s, rel, r);
        soup_server_message_set_status(msg, SOUP_STATUS_OK, nullptr);
        soup_message_headers_replace(hdr, "Cache-Control", "no-cache");
        soup_server_message_set_response(msg, "text/html; charset=utf-8", SOUP_MEMORY_COPY, page.data(), page.size());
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
        GUri *uri = soup_server_message_get_uri(msg);
        const char *q = uri ? g_uri_get_query(uri) : nullptr;
        if (q && (std::strcmp(q, "dl") == 0 || (query && g_hash_table_contains(query, "dl")))) {   // the download icon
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
        ++s->served;
        if (s->status) {
            std::string t = "Files sent: " + std::to_string(s->served);
            gtk_label_set_text(GTK_LABEL(s->status), t.c_str());
        }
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

void stop(Share *s) {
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

// (Re)starts the server with the current choice and shows the addresses.
bool start(Share *s) {
    stop(s);
    s->server = soup_server_new("server-header", "OpusFM", nullptr);
    soup_server_add_handler(s->server, nullptr, handle, s, nullptr);
    GError *err = nullptr;
    gboolean ok = s->lan ? soup_server_listen_all(s->server, s->port, static_cast<SoupServerListenOptions>(0), &err)
                         : soup_server_listen_local(s->server, s->port, SOUP_SERVER_LISTEN_IPV4_ONLY, &err);
    std::string text;
    if (!ok) {
        text = std::string("Cannot share on port ") + std::to_string(s->port) + ": " + (err ? err->message : "?") +
               "\nChoose another port (the parameter of the button).";
        if (err) g_error_free(err);
        stop(s);
        s->url.clear();
    } else {
        std::string port = std::to_string(s->port);
        s->url = "http://localhost:" + port + "/";
        text = "This computer:  " + s->url + "\nA virtual machine (QEMU):  http://10.0.2.2:" + port + "/";
        if (s->lan) {
            std::vector<std::string> ips = lan_addresses();
            for (const auto &ip : ips) text += "\nLocal network:  http://" + ip + ":" + port + "/";
            if (!ips.empty()) s->url = "http://" + ips.front() + ":" + port + "/";
        }
    }
    gtk_label_set_text(GTK_LABEL(s->urls), text.c_str());
#ifdef HAVE_QRENCODE
    if (s->qr) {
        GdkTexture *t = (ok && s->lan) ? qr_texture(s->url) : nullptr;
        gtk_picture_set_paintable(GTK_PICTURE(s->qr), t ? GDK_PAINTABLE(t) : nullptr);
        gtk_widget_set_visible(s->qr, t != nullptr);
        if (t) g_object_unref(t);
    }
#endif
    return ok;
}

}  // namespace

void open(GtkWindow *parent, const std::string &folder, int port, bool lan, const std::string &accent) {
    if (g_share) gtk_window_close(GTK_WINDOW(g_share->win));       // one sharing at a time: the new folder wins
    char real[PATH_MAX];
    if (!realpath(folder.c_str(), real)) return;
    auto *s = new Share;
    g_share = s;
    s->root = real;
    if (s->root.size() > 1 && s->root.back() == '/') s->root.pop_back();
    s->port = port >= 1024 && port <= 65535 ? port : 8000;
    s->lan = lan;
    s->accent = accent.empty() ? "#5a9e8f" : accent;

    s->win = gtk_window_new();
    dlgframe::header(GTK_WINDOW(s->win), "Share the folder over the web");
    if (parent) gtk_window_set_transient_for(GTK_WINDOW(s->win), parent);
    gtk_window_set_default_size(GTK_WINDOW(s->win), 620, -1);

    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 6);
    gtk_widget_set_margin_start(box, 14);
    gtk_widget_set_margin_end(box, 14);

    GtkWidget *what = gtk_label_new(nullptr);
    gchar *mk = g_markup_printf_escaped("<b>%s</b>", s->root.c_str());
    gtk_label_set_markup(GTK_LABEL(what), mk);
    g_free(mk);
    gtk_label_set_xalign(GTK_LABEL(what), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(what), TRUE);
    gtk_box_append(GTK_BOX(box), what);

    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    s->urls = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(s->urls), 0.0f);
    gtk_label_set_yalign(GTK_LABEL(s->urls), 0.0f);
    gtk_label_set_selectable(GTK_LABEL(s->urls), TRUE);
    gtk_label_set_wrap(GTK_LABEL(s->urls), TRUE);
    gtk_widget_set_hexpand(s->urls, TRUE);
    gtk_box_append(GTK_BOX(row), s->urls);
#ifdef HAVE_QRENCODE
    s->qr = gtk_picture_new();
    gtk_widget_set_size_request(s->qr, 150, 150);
    gtk_picture_set_can_shrink(GTK_PICTURE(s->qr), TRUE);
    gtk_widget_set_tooltip_text(s->qr, "Point the phone's camera here");
    gtk_box_append(GTK_BOX(row), s->qr);
#endif
    gtk_box_append(GTK_BOX(box), row);

    s->lan_check = gtk_check_button_new_with_label("Also for the local network (other computers, a phone)");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(s->lan_check), lan);
    gtk_widget_set_tooltip_text(s->lan_check, "Off: only this computer (and its virtual machines) can open the page");
    gtk_box_append(GTK_BOX(box), s->lan_check);

    GtkWidget *note = gtk_label_new("Read only: the page lists the folder and what is under it (hidden files are left out). "
                                    "The sharing stops when this window is closed.");
    gtk_label_set_xalign(GTK_LABEL(note), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(note), TRUE);
    gtk_widget_add_css_class(note, "dim-label");
    gtk_box_append(GTK_BOX(box), note);
    s->status = gtk_label_new("Files sent: 0");
    gtk_label_set_xalign(GTK_LABEL(s->status), 0.0f);
    gtk_widget_add_css_class(s->status, "dim-label");
    gtk_box_append(GTK_BOX(box), s->status);
    gtk_box_append(GTK_BOX(outer), box);

    GtkWidget *buttons = dlgframe::button_row();
    GtkWidget *close = gtk_button_new_with_label("Stop sharing");
    GtkWidget *copy = gtk_button_new_with_label("Copy the address");
    GtkWidget *show = gtk_button_new_with_label("Open in the browser");
    gtk_widget_add_css_class(show, "suggested-action");
    gtk_box_append(GTK_BOX(buttons), close);
    gtk_box_append(GTK_BOX(buttons), copy);
    gtk_box_append(GTK_BOX(buttons), show);
    gtk_box_append(GTK_BOX(outer), buttons);
    gtk_window_set_child(GTK_WINDOW(s->win), outer);

    g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_window_close), s->win);
    g_signal_connect(copy, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer p) {
        auto *sh = static_cast<Share *>(p);
        if (!sh->url.empty()) gdk_clipboard_set_text(gtk_widget_get_clipboard(GTK_WIDGET(b)), sh->url.c_str());
    }), s);
    g_signal_connect(show, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) {
        auto *sh = static_cast<Share *>(p);
        if (sh->url.empty()) return;
        GtkUriLauncher *l = gtk_uri_launcher_new(("http://localhost:" + std::to_string(sh->port) + "/").c_str());
        gtk_uri_launcher_launch(l, GTK_WINDOW(sh->win), nullptr, nullptr, nullptr);
        g_object_unref(l);
    }), s);
    g_signal_connect(s->lan_check, "toggled", G_CALLBACK(+[](GtkCheckButton *c, gpointer p) {
        auto *sh = static_cast<Share *>(p);
        sh->lan = gtk_check_button_get_active(c);
        start(sh);
    }), s);
    g_signal_connect(s->win, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer p) {
        auto *sh = static_cast<Share *>(p);
        stop(sh);
        if (g_share == sh) g_share = nullptr;
        delete sh;
    }), s);

    start(s);
    gtk_window_present(GTK_WINDOW(s->win));
}

#endif  // HAVE_SHARE

}  // namespace webshare
