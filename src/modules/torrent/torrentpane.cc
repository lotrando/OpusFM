// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// torrentpane – see torrentpane.hh. Transmission RPC: POST JSON to the address, the daemon answers 409 with
// X-Transmission-Session-Id first; the request is then sent again with that header.
#include "torrentpane.hh"
#include "dlgframe.hh"
#include "stripes.hh"
#include "sizefmt.hh"

#include "fileops.hh"
#include "filepanel.hh"

#ifdef HAVE_TORRENT
#include <json-glib/json-glib.h>
#include <libsoup/soup.h>
#endif

#include <cstdint>
#include <map>
#include <memory>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>

namespace torrentpane {

namespace {
std::string g_url = "http://localhost:9091/transmission/rpc";
std::string g_user;
std::string g_pass;
std::function<void(FilePanel *, const std::string &)> g_open_dir;
std::function<void()> g_reconnect;
std::string g_sort = "name";                       // the order of the list (set_sort): "size", "-size" = reversed
int g_progress = 0;                                // 0 bar (two lines), 1 circle, 2 nothing (set_progress)
std::function<void(const std::string &)> g_sort_save;
int g_col_w[8] = {0};                              // widths of the columns dragged / fitted (0 = the default)
std::function<void(const std::string &)> g_cols_save;
}  // namespace

void set_columns(const std::string &widths, std::function<void(const std::string &)> save) {
    g_cols_save = std::move(save);
    // 7 widths: the columns after Name. 6 = saved before Ratio came (after Size): Priority and Status move one
    // to the right, Ratio gets its default. Another count (an older OpusFM): the defaults.
    long commas = std::count(widths.begin(), widths.end(), ',');
    if (!widths.empty() && commas != 6 && commas != 5) return;
    int i = 1;                                     // column 0 (Name) takes the rest
    for (const char *s = widths.c_str(); *s && i < 8; ++i) {
        if (commas == 5 && i == 5) ++i;            // the old list had no Ratio
        g_col_w[i] = std::max(0, std::atoi(s));
        const char *c = std::strchr(s, ',');
        if (!c) break;
        s = c + 1;
    }
}

void set_sort(const std::string &order, std::function<void(const std::string &)> save) {
    if (!order.empty()) g_sort = order;
    g_sort_save = std::move(save);
}

void on_reconnect(std::function<void()> fn) { g_reconnect = std::move(fn); }

bool is_torrents(const std::string &pk) { return pk.rfind(kPrefix, 0) == 0; }

void set_server(const std::string &url, const std::string &user, const std::string &password) {
    // "http://localhost:9091" is enough: without a path the RPC path of Transmission is added; "host:port" too
    std::string u = url.empty() ? "http://localhost:9091" : url;
    if (u.find("://") == std::string::npos) u = "http://" + u;
    while (!u.empty() && u.back() == '/') u.pop_back();
    if (u.find('/', u.find("://") + 3) == std::string::npos) u += "/transmission/rpc";
    g_url = u;
    g_user = user;
    g_pass = password;
}

void setup(std::function<void(FilePanel *, const std::string &)> open_dir) { g_open_dir = std::move(open_dir); }

#ifndef HAVE_TORRENT

bool available() { return false; }
GtkWidget *create(FilePanel *, const std::string &) { return nullptr; }
void add_files(FilePanel *, const std::vector<std::string> &, GtkWindow *parent) {
    fileops::show_message(parent, "Torrents", "This OpusFM was built without torrents (USE flag \"torrent\").");
}
void remove_selected(FilePanel *) {}
void add_link(const std::string &, GtkWindow *, std::function<void(bool, const std::string &)> done) {
    if (done) done(false, "This OpusFM was built without torrents (USE flag \"torrent\").");
}
bool add_link_sync(const std::string &, std::string *msg) {
    if (msg) *msg = "This OpusFM was built without torrents (USE flag \"torrent\").";
    return false;
}

void set_progress(const std::string &mode) { g_progress = mode == "1" ? 1 : mode == "none" ? 2 : 0; }
bool fit_columns(FilePanel *) { return false; }
bool reset_columns(FilePanel *) { return false; }
#else

void choose_files(GtkWindow *parent, const std::string &hash);

namespace {

std::string g_session_id;                     // X-Transmission-Session-Id (the daemon gives a new one now and then)

SoupSession *session() {
    static SoupSession *s = nullptr;
    if (!s) {
        s = soup_session_new();
        soup_session_set_timeout(s, 15);
    }
    return s;
}

// The colours of the state (the ring, the bar, the texts of the row): complete green, downloading orange (not the yellow of the selection),
// an error red (the GNOME palette, readable on a dark and a light theme)
enum { kDone = 1, kLoading = 2, kFailed = 3 };
const char *tone_colour(int tone) {
    return tone == kDone ? "#33d17a" : tone == kLoading ? "#ffa348" : tone == kFailed ? "#f66151" : nullptr;
}

struct Row {
    GtkWidget *row = nullptr, *name = nullptr, *bar = nullptr;
    GtkWidget *added_l = nullptr, *prog_l = nullptr, *speed_l = nullptr, *state_l = nullptr;   // the cells of the columns
    GtkWidget *prio_l = nullptr, *size_l = nullptr, *ratio_l = nullptr;
    // the seed ratio: sent / downloaded (Transmission's uploadRatio: -1 none yet, -2 endless); when seeding stops:
    // ratio_mode 0 = Transmission's own setting, 1 = at ratio_limit, 2 = never
    double ratio = -1, ratio_limit = 2.0;
    int ratio_mode = 0;
    int prio = 0;                               // Transmission's bandwidthPriority: -1 low, 0 normal, 1 high
    GtkWidget *pie = nullptr;                     // the ring (Progress: circle) before the name, in the Name column
    GtkWidget *cells[8] = {nullptr};              // the labels under the columns 1 … (index = the column)
    int64_t added = 0;                            // when it was added (unix time)
    std::string tracker;                          // the site of its first tracker (the category of the filter)
    int64_t dl_limit = 0, ul_limit = 0;           // its own speed limits in kB/s (only when *_limited)
    bool dl_limited = false, ul_limited = false;
    std::string dir, title, hash;                 // hash: the name of the torrent everywhere (Choose files…)
    int status = 0;
    int64_t id = 0;                               // the order of adding (Transmission numbers them)
    double pct = 0, speed = 0, size = 0;          // for sorting
    double down = 0, up = 0;                      // the speeds (the status line of a selection)
    std::string info_text;                        // the text after the name (the status line of one selected)
    std::string key;                              // the name as a sort key (natural order, case ignored)
    int tone = 0;                                 // the colour of the progress: 0 the text's, kDone, kLoading, kFailed
};

struct View {
    FilePanel *panel = nullptr;
    GtkWidget *root = nullptr, *list = nullptr, *title = nullptr, *state = nullptr, *scroll = nullptr;
    GtkWidget *head = nullptr, *body = nullptr, *status = nullptr;   // placed like the lister's rows (arrange)
    GtkColumnViewColumn *cols[8] = {nullptr};     // the header's columns (their widths go to the cells)
    double down = 0, up = 0;                  // all the torrents together (the status line)
    bool loaded = false;                      // the first answer came
    bool connected = false;                   // the last answer came (after a pause the snail is read again)
    // the filter of the head: a text in the names, a tracker ("" = all); the trackers offered
    GtkWidget *search = nullptr, *cat_dd = nullptr, *turtle = nullptr;
    std::string filter_text, filter_cat;
    std::vector<std::string> cats;
    bool turtle_setting = false;              // the button is being set from Transmission's state (no request)
    bool alt_on = false;                      // the snail is on, with these limits (kB/s)
    int64_t alt_down = 0, alt_up = 0;
    bool seed_ratio_on = false;               // Transmission's own seed ratio (Seed ratio… "Like Transmission")
    double seed_ratio = 2.0;
    GdkRectangle menu_at{0, 0, 1, 1};         // where the menu of the right click was, in `body` (Speed limit… opens there)
    std::map<int64_t, Row> rows;
    double keep_scroll = -1;                  // where the list was before an update (put back after the layout)
    guint timer = 0;
    int pending = 0;                          // requests on the way (the View lives until they come back)
    bool dead = false;                        // the tab is gone
};

void release(View *v) {
    if (v->dead && v->pending == 0) delete v;
}

// ---- the requests. Transmission answers the first one with 409 and a session id; it is then sent again with the id.

SoupMessage *new_message(const std::string &body) {          // null: g_url is not an address
    SoupMessage *msg = soup_message_new("POST", g_url.c_str());
    if (!msg) return nullptr;
    SoupMessageHeaders *h = soup_message_get_request_headers(msg);
    if (!g_session_id.empty()) soup_message_headers_replace(h, "X-Transmission-Session-Id", g_session_id.c_str());
    if (!g_user.empty() || !g_pass.empty()) {
        std::string up = g_user + ":" + g_pass;
        gchar *b64 = g_base64_encode(reinterpret_cast<const guchar *>(up.data()), up.size());
        soup_message_headers_replace(h, "Authorization", (std::string("Basic ") + b64).c_str());
        g_free(b64);
    }
    GBytes *b = g_bytes_new(body.data(), body.size());
    soup_message_set_request_body_from_bytes(msg, "application/json", b);
    g_bytes_unref(b);
    return msg;
}

// 409: keeps the new session id. True: send the request again.
bool new_session(SoupMessage *msg) {
    if (soup_message_get_status(msg) != 409) return false;
    const char *id = soup_message_headers_get_one(soup_message_get_response_headers(msg), "X-Transmission-Session-Id");
    if (id) g_session_id = id;
    return id != nullptr;
}

std::string problem_text(const std::string &what) { return "Transmission at " + g_url + ": " + what; }
const char *const kBadAddress = "not a valid address (Settings → Services)";

// The "arguments" of an answer (they live as long as `parser`; null when it has none); *problem = what went wrong, "" = all well.
JsonObject *read_answer(SoupMessage *msg, GBytes *reply, const GError *err, JsonParser *parser, std::string *problem) {
    guint status = soup_message_get_status(msg);
    std::string what;
    JsonObject *args = nullptr;
    if (err) {
        what = err->message;
    } else if (status == 401) {
        what = "wrong user or password (401)";
    } else if (status == 403) {
        what = "this computer is not allowed (403: rpc-whitelist of the daemon)";
    } else if (status != 200 || !reply) {
        what = "HTTP " + std::to_string(status);
    } else {
        gsize len = 0;
        auto *data = static_cast<const char *>(g_bytes_get_data(reply, &len));
        JsonNode *root = json_parser_load_from_data(parser, data, static_cast<gssize>(len), nullptr) ? json_parser_get_root(parser) : nullptr;
        if (root && JSON_NODE_HOLDS_OBJECT(root)) {
            JsonObject *o = json_node_get_object(root);
            std::string result = json_object_get_string_member_with_default(o, "result", "no result");
            if (result != "success") what = result;
            else if (json_object_has_member(o, "arguments")) args = json_object_get_object_member(o, "arguments");
        } else {
            what = "not an answer of Transmission";
        }
    }
    *problem = what.empty() ? "" : problem_text(what);
    return args;
}

// A request in the background: done(arguments, "") or done(nullptr, what went wrong), on the main thread.
using RpcDone = std::function<void(JsonObject *args, const std::string &problem)>;
struct Rpc {
    std::string body;
    RpcDone done;
    bool retried = false;
};

void rpc_send(Rpc *r);

void rpc_reply(GObject *src, GAsyncResult *res, gpointer p) {
    auto *r = static_cast<Rpc *>(p);
    auto *msg = SOUP_MESSAGE(g_object_ref(soup_session_get_async_result_message(SOUP_SESSION(src), res)));
    GError *err = nullptr;
    GBytes *reply = soup_session_send_and_read_finish(SOUP_SESSION(src), res, &err);
    if (!err && !r->retried && new_session(msg)) {
        r->retried = true;
        rpc_send(r);
    } else {
        if (!err && soup_message_get_status(msg) == 401) {   // the keyring may be open now: read the password again
            static gint64 last = 0;
            gint64 now = g_get_monotonic_time();
            if (g_reconnect && now - last > 10 * G_USEC_PER_SEC) {
                last = now;
                g_reconnect();
            }
        }
        JsonParser *parser = json_parser_new();
        std::string problem;
        JsonObject *args = read_answer(msg, reply, err, parser, &problem);
        r->done(args, problem);
        g_object_unref(parser);
        delete r;
    }
    g_clear_error(&err);
    if (reply) g_bytes_unref(reply);
    g_object_unref(msg);
}

void rpc_send(Rpc *r) {
    SoupMessage *msg = new_message(r->body);
    if (!msg) {
        r->done(nullptr, problem_text(kBadAddress));
        delete r;
        return;
    }
    soup_session_send_and_read_async(session(), msg, G_PRIORITY_DEFAULT, nullptr, rpc_reply, r);
    g_object_unref(msg);
}

void rpc(const std::string &body, RpcDone done) { rpc_send(new Rpc{body, std::move(done)}); }

void show_problem(View *v, const std::string &problem) {
    gtk_label_set_text(GTK_LABEL(v->state), problem.c_str());
    gtk_widget_set_visible(v->state, TRUE);
    gtk_label_set_text(GTK_LABEL(v->title), "Torrents  ·  not connected");
    v->connected = false;
}

// A request of a tab: `done` runs only when it went well and the tab is still there; a problem is shown in the tab.
void call(View *v, const std::string &body, std::function<void(View *, JsonObject *args)> done) {
    ++v->pending;
    rpc(body, [v, done = std::move(done)](JsonObject *args, const std::string &problem) {
        if (!v->dead) {
            if (problem.empty()) done(v, args);
            else show_problem(v, problem);
        }
        --v->pending;
        release(v);
    });
}

// {"method": m, "arguments": {...}} with the arguments filled by `fill`.
std::string request(const char *method, const std::function<void(JsonBuilder *)> &fill) {
    JsonBuilder *b = json_builder_new();
    json_builder_begin_object(b);
    json_builder_set_member_name(b, "method");
    json_builder_add_string_value(b, method);
    json_builder_set_member_name(b, "arguments");
    json_builder_begin_object(b);
    if (fill) fill(b);
    json_builder_end_object(b);
    json_builder_end_object(b);
    JsonNode *n = json_builder_get_root(b);
    JsonGenerator *g = json_generator_new();
    json_generator_set_root(g, n);
    gchar *t = json_generator_to_data(g, nullptr);
    std::string s = t ? t : "";
    g_free(t);
    json_node_unref(n);
    g_object_unref(g);
    g_object_unref(b);
    return s;
}

std::string size_text(double bytes) {
    // under 1 kB GLib writes the word of the system language ("bajtů"); the rest of the tab is English: "B"
    if (bytes < 1000) return std::to_string(static_cast<int>(bytes < 0 ? 0 : bytes)) + " B";
    char *s = fmt_size(static_cast<guint64>(bytes < 0 ? 0 : bytes));
    std::string r = s;
    g_free(s);
    return r;
}

std::string eta_text(int64_t sec) {
    if (sec < 0) return "";
    if (sec < 60) return std::to_string(sec) + " s left";
    if (sec < 3600) return std::to_string(sec / 60) + " min left";
    if (sec < 86400) return std::to_string(sec / 3600) + " h " + std::to_string(sec % 3600 / 60) + " min left";
    return std::to_string(sec / 86400) + " d " + std::to_string(sec % 86400 / 3600) + " h left";
}

const char *status_text(int st) {
    switch (st) {
    case 0: return "Paused";
    case 1: return "Waiting to check";
    case 2: return "Checking";
    case 3: return "Queued";
    case 4: return "Downloading";
    case 5: return "Queued to seed";
    case 6: return "Seeding";
    default: return "";
    }
}

// The date of adding, like the Modified column of the lister: 2026-11-29 00:21
std::string added_text(int64_t t) {
    GDateTime *d = g_date_time_new_from_unix_local(t);
    if (!d) return "";
    gchar *s = g_date_time_format(d, "%Y-%m-%d %H:%M");
    std::string out = s ? s : "";
    g_free(s);
    g_date_time_unref(d);
    return out;
}

// The order (the sort bar above the list): g_sort = the column, "-" before it = the other way round. The usual
// way: name A → Z, the others more first (added: the newest first).
std::string sort_key() { return !g_sort.empty() && g_sort[0] == '-' ? g_sort.substr(1) : g_sort; }
bool sort_usual() { return g_sort.empty() || g_sort[0] != '-'; }
// ascending = A → Z, the smaller (older) first
bool sort_ascending() { return (sort_key() == "name" || sort_key().empty()) == sort_usual(); }

// The order of the states (Status, ascending): errors, downloading, checking, waiting, seeding, paused
double status_rank(const Row &r) {
    if (r.tone == kFailed) return 0;
    switch (r.status) {
    case 4: return 1;
    case 2: return 2;
    case 1: return 3;
    case 3: return 4;
    case 6: return 5;
    case 5: return 6;
    default: return 7;                            // 0 paused
    }
}

int row_order(GtkListBoxRow *ra, GtkListBoxRow *rb, gpointer) {
    auto *a = static_cast<const Row *>(g_object_get_data(G_OBJECT(ra), "trow"));
    auto *b = static_cast<const Row *>(g_object_get_data(G_OBJECT(rb), "trow"));
    if (!a || !b) return 0;
    auto by_name = [&] { return a->key < b->key ? -1 : a->key > b->key ? 1 : 0; };
    int dir = sort_ascending() ? 1 : -1;
    auto cmp = [&](double x, double y) { return x < y ? -dir : x > y ? dir : by_name(); };
    const std::string k = sort_key();
    if (k == "added") {
        if (a->added != b->added) return cmp(static_cast<double>(a->added), static_cast<double>(b->added));
        return cmp(static_cast<double>(a->id), static_cast<double>(b->id));
    }
    if (k == "status") return cmp(status_rank(*a), status_rank(*b));
    if (k == "priority") return cmp(a->prio, b->prio);
    if (k == "progress") return cmp(a->pct, b->pct);
    if (k == "speed") return cmp(a->speed, b->speed);
    if (k == "size") return cmp(a->size, b->size);
    if (k == "ratio") return cmp(a->ratio, b->ratio);
    return dir * by_name();
}

// The columns: the header (the sort bar) and the cells of every row have the same widths, so the values stand
// under their titles. Width 0 = the one that takes the rest (Name). The ring stands before the name, in the Name cell.
// `longest`: the widest text the column can get (Fit Columns makes room for it, so "Seeding" today does not cut
// "Waiting to check" tomorrow).
struct Column { const char *title, *sort; int width; const char *longest; };
const Column kColumns[] = {
    {"Name", "name", 0, nullptr},
    // right after the name: mostly empty, but seen at once when it moves
    {"Speed", "speed", 200, "↓ 99.9 MB/s ↑ 999.9 kB/s · 23 h 59 min"},
    {"Added", "added", 140, "2026-12-30 20:58"},
    {"Progress", "progress", 90, "100 %"},
    {"Size", "size", 110, "999.9 MB"},       // sortable: which torrent takes the most of the disk
    {"Ratio", "ratio", 70, "99.99"},         // sent / downloaded: how much it has given back
    {"Priority", "priority", 90, "Normal"},
    {"Status", "status", 130, "Waiting to check"},
};
// The text of a header's button starts 9 px into its column (1 px + its 8 px padding, main: CSS) and ends 8 px
// before the next one: the cells keep the same, so the values stand exactly under the titles (measured).
constexpr int kCellStart = 9, kCellEnd = 8;
constexpr int kColumnCount = static_cast<int>(sizeof kColumns / sizeof kColumns[0]);

int col_width(int i) { return g_col_w[i] > 0 ? g_col_w[i] : kColumns[i].width; }

std::set<View *> g_views;                          // the open tabs (set_progress, apply_widths reach them all)
bool g_applying = false;                           // the widths are being put on the columns (no echo)

// The widths of the columns to every open tab: the header's columns and the cells of every row.
void apply_widths() {
    g_applying = true;
    for (View *v : g_views) {
        for (int i = 1; i < kColumnCount; ++i)
            if (v->cols[i] && gtk_column_view_column_get_fixed_width(v->cols[i]) != col_width(i))
                gtk_column_view_column_set_fixed_width(v->cols[i], col_width(i));
        for (auto &[id, r] : v->rows)
            for (int i = 1; i < kColumnCount; ++i)
                if (r.cells[i]) gtk_widget_set_size_request(r.cells[i], std::max(1, col_width(i) - kCellStart - kCellEnd), -1);
    }
    g_applying = false;
}

void save_widths() {
    if (!g_cols_save) return;
    std::string s;
    bool any = false;
    for (int i = 1; i < kColumnCount; ++i) {
        if (i > 1) s += ",";
        s += std::to_string(g_col_w[i]);
        any = any || g_col_w[i] > 0;
    }
    g_cols_save(any ? s : "");
}

// A column dragged wider / narrower in the header: the cells follow, the width is remembered.
void on_col_width(GObject *o, GParamSpec *, gpointer p) {
    if (g_applying) return;
    int i = GPOINTER_TO_INT(p);
    int w = gtk_column_view_column_get_fixed_width(GTK_COLUMN_VIEW_COLUMN(o));
    if (w <= 0 || w == col_width(i)) return;
    g_col_w[i] = std::max(40, w);
    apply_widths();
    save_widths();
}

// The sort bar: an empty column view (only its header shows), so it looks and works like the header of the lister.
// A click on a column sorts by it, another click turns the order round (the arrow shows which way).
void sort_changed(GtkSorter *sorter, GtkSorterChange, gpointer p) {
    auto *v = static_cast<View *>(p);
    if (v->dead) return;
    GtkColumnViewColumn *col = gtk_column_view_sorter_get_primary_sort_column(GTK_COLUMN_VIEW_SORTER(sorter));
    if (!col) return;
    auto *id = static_cast<const char *>(g_object_get_data(G_OBJECT(col), "sort-id"));
    if (!id) return;
    bool asc = gtk_column_view_sorter_get_primary_sort_order(GTK_COLUMN_VIEW_SORTER(sorter)) == GTK_SORT_ASCENDING;
    bool usual = (std::string(id) == "name") == asc;
    std::string order = usual ? id : std::string("-") + id;
    if (order == g_sort) return;
    g_sort = order;
    if (g_sort_save) g_sort_save(g_sort);
    gtk_list_box_invalidate_sort(GTK_LIST_BOX(v->list));
}

GtkWidget *make_sort_bar(View *v) {
    GtkSelectionModel *empty = GTK_SELECTION_MODEL(gtk_no_selection_new(G_LIST_MODEL(gtk_string_list_new(nullptr))));
    GtkWidget *cv = gtk_column_view_new(empty);
    gtk_widget_set_focusable(cv, FALSE);
    gtk_widget_set_vexpand(cv, FALSE);
    GtkColumnViewColumn *start = nullptr;
    const std::string key = sort_key().empty() ? "name" : sort_key();
    for (int i = 0; i < kColumnCount; ++i) {
        const Column &c = kColumns[i];
        GtkColumnViewColumn *col = gtk_column_view_column_new(c.title, gtk_signal_list_item_factory_new());
        g_object_set_data(G_OBJECT(col), "sort-id", const_cast<char *>(c.sort));
        gtk_column_view_column_set_sorter(col, GTK_SORTER(gtk_custom_sorter_new(nullptr, nullptr, nullptr)));
        if (c.width == 0) {
            gtk_column_view_column_set_expand(col, TRUE);   // Name: the rest of the width
        } else {
            gtk_column_view_column_set_resizable(col, TRUE);   // dragged at its edge: the cells follow (on_col_width)
            gtk_column_view_column_set_fixed_width(col, col_width(i));
            g_signal_connect(col, "notify::fixed-width", G_CALLBACK(on_col_width), GINT_TO_POINTER(i));
        }
        v->cols[i] = col;
        gtk_column_view_append_column(GTK_COLUMN_VIEW(cv), col);
        if (key == c.sort) start = col;
        g_object_unref(col);
    }
    if (start) gtk_column_view_sort_by_column(GTK_COLUMN_VIEW(cv), start,
                                              sort_ascending() ? GTK_SORT_ASCENDING : GTK_SORT_DESCENDING);
    g_signal_connect(gtk_column_view_get_sorter(GTK_COLUMN_VIEW(cv)), "changed", G_CALLBACK(sort_changed), v);
    return cv;
}

// The progress as a small pie (16×16, the colour of the text, like a symbolic icon): a ring, filled clockwise from
// the top as far as the torrent is done; full when it is complete.
void draw_pie(GtkDrawingArea *area, cairo_t *cr, int w, int h, gpointer) {
    auto *r = static_cast<const Row *>(g_object_get_data(G_OBJECT(area), "trow"));
    double pct = r ? std::clamp(r->pct, 0.0, 1.0) : 0;
    GdkRGBA c;
    gtk_widget_get_color(GTK_WIDGET(area), &c);
    if (const char *tc = r ? tone_colour(r->tone) : nullptr) gdk_rgba_parse(&c, tc);
    // a ring: a faint track all round, and over it the line drawn clockwise from the top as far as it is done
    const double line = 2.5;
    double cx = w / 2.0, cy = h / 2.0, rad = std::min(w, h) / 2.0 - line / 2 - 0.5;
    cairo_set_line_width(cr, line);
    cairo_set_source_rgba(cr, c.red, c.green, c.blue, c.alpha * 0.22);
    cairo_arc(cr, cx, cy, rad, 0, 2 * G_PI);
    cairo_stroke(cr);
    if (pct > 0) {
        cairo_set_line_cap(cr, pct < 1.0 ? CAIRO_LINE_CAP_ROUND : CAIRO_LINE_CAP_BUTT);
        cairo_set_source_rgba(cr, c.red, c.green, c.blue, c.alpha);
        cairo_new_path(cr);
        cairo_arc(cr, cx, cy, rad, -G_PI / 2, -G_PI / 2 + pct * 2 * G_PI);
        cairo_stroke(cr);
    }
}

void make_row(View *v, Row &r, int64_t id) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_add_css_class(box, "torrent-row");
    GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);   // the cells: as wide as the columns above
    auto cell = [&](int col, bool dim) {
        GtkWidget *l = gtk_label_new("");
        gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
        gtk_label_set_single_line_mode(GTK_LABEL(l), TRUE);
        gtk_widget_set_margin_start(l, kCellStart);
        gtk_widget_set_margin_end(l, kCellEnd);
        gtk_label_set_width_chars(GTK_LABEL(l), 1);
        gtk_label_set_max_width_chars(GTK_LABEL(l), 1);   // never wider than the column (a long text ends in …)
        gtk_widget_set_size_request(l, std::max(1, col_width(col) - kCellStart - kCellEnd), -1);
        r.cells[col] = l;
        if (dim) gtk_widget_add_css_class(l, "dim-label");
        gtk_box_append(GTK_BOX(top), l);
        return l;
    };
    // Name: the ring and the name in one cell, like the icon and the name of a file in the lister
    GtkWidget *name_cell = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_margin_start(name_cell, kCellStart);
    gtk_widget_set_margin_end(name_cell, kCellEnd);
    gtk_widget_set_hexpand(name_cell, TRUE);
    r.pie = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(r.pie), 16);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(r.pie), 16);
    gtk_widget_set_valign(r.pie, GTK_ALIGN_CENTER);
    g_object_set_data(G_OBJECT(r.pie), "trow", &r);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(r.pie), draw_pie, nullptr, nullptr);
    gtk_widget_set_visible(r.pie, g_progress == 1);
    gtk_box_append(GTK_BOX(name_cell), r.pie);
    r.name = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(r.name), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(r.name), PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_single_line_mode(GTK_LABEL(r.name), TRUE);
    gtk_label_set_width_chars(GTK_LABEL(r.name), 1);
    gtk_label_set_max_width_chars(GTK_LABEL(r.name), 1);
    gtk_widget_set_hexpand(r.name, TRUE);
    gtk_widget_add_css_class(r.name, "torrent-name");
    gtk_box_append(GTK_BOX(name_cell), r.name);
    gtk_box_append(GTK_BOX(top), name_cell);
    r.speed_l = cell(1, true);                      // the cells in the order of kColumns
    r.added_l = cell(2, true);
    r.prog_l = cell(3, true);
    r.size_l = cell(4, true);
    r.ratio_l = cell(5, true);
    r.prio_l = cell(6, true);
    r.state_l = cell(7, false);
    r.bar = gtk_progress_bar_new();
    gtk_widget_set_margin_start(r.bar, kCellStart);
    gtk_widget_set_margin_end(r.bar, kCellEnd);
    gtk_widget_set_visible(r.bar, g_progress == 0);
    if (g_progress != 0) gtk_widget_add_css_class(box, "compact");
    gtk_box_append(GTK_BOX(box), top);
    gtk_box_append(GTK_BOX(box), r.bar);
    r.row = gtk_list_box_row_new();
    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(r.row), box);
    g_object_set_data(G_OBJECT(r.row), "tid", GINT_TO_POINTER(static_cast<int>(id)));
    g_object_set_data(G_OBJECT(r.row), "trow", &r);       // the Row (in v->rows, a std::map: it does not move)
    r.id = id;
    gtk_list_box_append(GTK_LIST_BOX(v->list), r.row);
}

gboolean put_scroll_back(gpointer p) {
    auto *v = static_cast<View *>(p);
    if (!v->dead && v->keep_scroll >= 0)
        gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(v->scroll)), v->keep_scroll);
    v->keep_scroll = -1;
    --v->pending;
    release(v);
    return G_SOURCE_REMOVE;
}

// The seed ratio as a text: 1.52; "∞" when it sent something with nothing downloaded; "" none yet.
std::string ratio_text(double ratio) {
    if (ratio < -1.5) return "∞";
    if (ratio < 0) return "";
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.2f", ratio);
    return buf;
}

// When it stops seeding (its own setting, or Transmission's): "stops at ratio 2.00", "seeds forever", "" unknown.
std::string ratio_stop_text(const View *v, const Row &r) {
    if (r.ratio_mode == 2 || (r.ratio_mode == 0 && !v->seed_ratio_on)) return "seeds forever";
    return "stops at ratio " + ratio_text(r.ratio_mode == 1 ? r.ratio_limit : v->seed_ratio);
}

// The status line (like the lister's): all the torrents (how many, what they do, the speeds); one selected: its
// name and details; more selected: how many, their size and speeds.
void update_status(View *v) {
    if (!v->status || v->dead) return;
    if (!v->loaded) {
        gtk_label_set_text(GTK_LABEL(v->status), "");
        return;
    }
    std::vector<const Row *> sel;
    GList *rows = gtk_list_box_get_selected_rows(GTK_LIST_BOX(v->list));
    for (GList *l = rows; l; l = l->next)
        if (auto *r = static_cast<const Row *>(g_object_get_data(G_OBJECT(l->data), "trow"))) sel.push_back(r);
    g_list_free(rows);
    auto speeds = [](double d, double u) { return "↓ " + size_text(d) + "/s  ↑ " + size_text(u) + "/s"; };
    std::string s;
    if (sel.size() == 1) {
        s = sel[0]->title + "  ·  " + sel[0]->info_text;
        if (sel[0]->ratio >= 0 || sel[0]->ratio < -1.5) s += "  ·  ratio " + ratio_text(sel[0]->ratio);
        if (std::string stop = ratio_stop_text(v, *sel[0]); !stop.empty()) s += "  ·  " + stop;
        if (sel[0]->dl_limited || sel[0]->ul_limited)           // its own speed limit (Speed limit…)
            s += "  ·  limit" + (sel[0]->dl_limited ? " ↓ " + std::to_string(sel[0]->dl_limit) + " kB/s" : std::string()) +
                 (sel[0]->ul_limited ? " ↑ " + std::to_string(sel[0]->ul_limit) + " kB/s" : std::string());
    } else if (sel.size() > 1) {
        double size = 0, d = 0, u = 0;
        for (const Row *r : sel) {
            size += r->size;
            d += r->down;
            u += r->up;
        }
        s = std::to_string(sel.size()) + " of " + std::to_string(v->rows.size()) + " selected  ·  " + size_text(size) +
            "  ·  " + speeds(d, u);
    } else {
        int down = 0, seed = 0, paused = 0;
        double size = 0;
        for (const auto &[id, r] : v->rows) {
            size += r.size;
            if (r.status == 4) ++down;
            else if (r.status == 6) ++seed;
            else if (r.status == 0) ++paused;
        }
        s = std::to_string(v->rows.size()) + (v->rows.size() == 1 ? " torrent" : " torrents") + "  ·  " + size_text(size);
        if (down) s += "  ·  " + std::to_string(down) + " downloading";
        if (seed) s += "  ·  " + std::to_string(seed) + " seeding";
        if (paused) s += "  ·  " + std::to_string(paused) + " paused";
        s += "  ·  " + speeds(v->down, v->up);
    }
    if (v->alt_on)                                     // the snail: all of Transmission slowed down
        s += "  ·  🐌 slowed: ↓ " + std::to_string(v->alt_down) + " ↑ " + std::to_string(v->alt_up) + " kB/s";
    gtk_label_set_text(GTK_LABEL(v->status), s.c_str());
}

// The rows in the order of the lister's (Settings: the path line and the status line at the top or the bottom), so
// the two listers line up: [head] [status] list [status] [head]; between them the lister's gap.
void arrange(View *v) {
    if (!v->head || !v->status || !v->body) return;
    GtkWidget *prev = nullptr;
    auto put = [&](GtkWidget *w) {
        gtk_box_reorder_child_after(GTK_BOX(v->root), w, prev);
        prev = w;
    };
    if (!FilePanel::path_at_bottom_) put(v->head);
    if (!FilePanel::status_at_bottom_) put(v->status);
    put(v->body);
    if (FilePanel::status_at_bottom_) put(v->status);
    if (FilePanel::path_at_bottom_) put(v->head);
    gtk_widget_set_margin_bottom(v->status, gtk_widget_get_next_sibling(v->status) ? 0 : 6);
}

// The category of a torrent: the site of its first tracker ("sitename" of Transmission 4, else the host of the
// announce address without "tracker." / "www." …); "" = none (a magnet without trackers, DHT only).
std::string tracker_of(JsonObject *t) {
    if (!json_object_has_member(t, "trackers")) return "";
    JsonArray *a = json_object_get_array_member(t, "trackers");
    if (!a || json_array_get_length(a) == 0) return "";
    JsonObject *tr = json_array_get_object_element(a, 0);
    if (!tr) return "";
    const char *site = json_object_get_string_member_with_default(tr, "sitename", "");
    if (site && *site) return site;
    const char *ann = json_object_get_string_member_with_default(tr, "announce", "");
    std::string host;
    if (GUri *u = g_uri_parse(ann, G_URI_FLAGS_NONE, nullptr)) {
        if (const char *h = g_uri_get_host(u)) host = h;
        g_uri_unref(u);
    }
    for (const char *pre : {"tracker.", "announce.", "www.", "bt.", "t."})
        if (host.rfind(pre, 0) == 0 && host.size() > std::strlen(pre) + 3) { host = host.substr(std::strlen(pre)); break; }
    return host;
}

// The filter of the list: the text in the name (case ignored) and the tracker chosen.
gboolean row_visible(GtkListBoxRow *row, gpointer p) {
    auto *v = static_cast<View *>(p);
    auto *r = static_cast<const Row *>(g_object_get_data(G_OBJECT(row), "trow"));
    if (!r) return TRUE;
    if (!v->filter_cat.empty() && r->tracker != v->filter_cat) return FALSE;
    if (v->filter_text.empty()) return TRUE;
    gchar *a = g_utf8_casefold(r->title.c_str(), -1);
    gchar *b = g_utf8_casefold(v->filter_text.c_str(), -1);
    bool ok = std::strstr(a, b) != nullptr;
    g_free(a);
    g_free(b);
    return ok;
}

// The trackers of the torrents into the drop-down (only when they changed: an open list would close).
void update_categories(View *v) {
    if (!v->cat_dd) return;
    std::set<std::string> set;
    for (const auto &[id, r] : v->rows)
        if (!r.tracker.empty()) set.insert(r.tracker);
    std::vector<std::string> cats(set.begin(), set.end());
    if (cats == v->cats) return;
    v->cats = cats;
    GtkStringList *sl = gtk_string_list_new(nullptr);
    gtk_string_list_append(sl, "All trackers");
    guint keep = 0;
    for (size_t i = 0; i < cats.size(); ++i) {
        gtk_string_list_append(sl, cats[i].c_str());
        if (cats[i] == v->filter_cat) keep = static_cast<guint>(i + 1);
    }
    gtk_drop_down_set_model(GTK_DROP_DOWN(v->cat_dd), G_LIST_MODEL(sl));
    g_object_unref(sl);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(v->cat_dd), keep);
    if (keep == 0) v->filter_cat.clear();
}

// A popover set on a widget goes away for good once it is closed (after the click on its item has run).
void unparent_when_closed(GtkWidget *pop) {
    g_signal_connect(pop, "closed", G_CALLBACK(+[](GtkPopover *pp, gpointer) {
        g_idle_add_once([](gpointer w) {
            gtk_widget_unparent(GTK_WIDGET(w));
            g_object_unref(w);
        }, g_object_ref(pp));
    }), nullptr);
}

// A small popover with two speeds in kB/s (Download, Upload) and Apply: the snail's speeds, a torrent's limit.
// `at` null = under `parent`; else that point of `parent`.
void limits_popover(GtkWidget *parent, const GdkRectangle *at, const char *title, const char *note, int64_t down,
                    int64_t up, std::function<void(int64_t, int64_t)> apply) {
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    for (auto set : {gtk_widget_set_margin_top, gtk_widget_set_margin_bottom, gtk_widget_set_margin_start,
                     gtk_widget_set_margin_end})
        set(grid, 6);
    GtkWidget *t = gtk_label_new(title);
    gtk_widget_add_css_class(t, "heading");
    gtk_label_set_xalign(GTK_LABEL(t), 0.0f);
    gtk_grid_attach(GTK_GRID(grid), t, 0, 0, 2, 1);
    GtkWidget *sd = gtk_spin_button_new_with_range(0, 1000000, 10);
    GtkWidget *su = gtk_spin_button_new_with_range(0, 1000000, 10);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(sd), static_cast<double>(down));
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(su), static_cast<double>(up));
    GtkWidget *ld = gtk_label_new("↓ Download (kB/s)");
    GtkWidget *lu = gtk_label_new("↑ Upload (kB/s)");
    for (GtkWidget *l : {ld, lu}) gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    gtk_grid_attach(GTK_GRID(grid), ld, 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), sd, 1, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), lu, 0, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), su, 1, 2, 1, 1);
    if (note) {
        GtkWidget *n = gtk_label_new(note);
        gtk_widget_add_css_class(n, "dim-label");
        gtk_label_set_xalign(GTK_LABEL(n), 0.0f);
        gtk_grid_attach(GTK_GRID(grid), n, 0, 3, 2, 1);
    }
    GtkWidget *ok = gtk_button_new_with_label("Apply");
    gtk_widget_add_css_class(ok, "suggested-action");
    gtk_widget_set_halign(ok, GTK_ALIGN_END);
    gtk_grid_attach(GTK_GRID(grid), ok, 0, 4, 2, 1);
    GtkWidget *pop = gtk_popover_new();
    gtk_popover_set_child(GTK_POPOVER(pop), grid);
    gtk_widget_set_parent(pop, parent);
    if (at) gtk_popover_set_pointing_to(GTK_POPOVER(pop), at);
    struct Ctx { GtkWidget *pop, *sd, *su; std::function<void(int64_t, int64_t)> apply; };
    auto *c = new Ctx{pop, sd, su, std::move(apply)};
    g_signal_connect_data(ok, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) {
        auto *c = static_cast<Ctx *>(p);
        c->apply(gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(c->sd)),
                 gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(c->su)));
        gtk_popover_popdown(GTK_POPOVER(c->pop));
    }), c, +[](gpointer p, GClosure *) { delete static_cast<Ctx *>(p); }, GConnectFlags(0));
    unparent_when_closed(pop);
    gtk_popover_popup(GTK_POPOVER(pop));
    gtk_widget_grab_focus(sd);
}

// A small popover: when the torrents stop seeding. Three choices (Transmission's seedRatioMode: 0 its own setting,
// 1 at this ratio, 2 never) and the ratio; Apply gives `apply(mode, ratio)`. At `at` of `parent`.
void ratio_popover(GtkWidget *parent, const GdkRectangle *at, const char *title, const std::string &global, int mode,
                   double ratio, std::function<void(int, double)> apply) {
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    for (auto set : {gtk_widget_set_margin_top, gtk_widget_set_margin_bottom, gtk_widget_set_margin_start,
                     gtk_widget_set_margin_end})
        set(grid, 6);
    GtkWidget *t = gtk_label_new(title);
    gtk_widget_add_css_class(t, "heading");
    gtk_label_set_xalign(GTK_LABEL(t), 0.0f);
    gtk_grid_attach(GTK_GRID(grid), t, 0, 0, 2, 1);
    GtkWidget *like = gtk_check_button_new_with_label(("Like Transmission (" + global + ")").c_str());
    GtkWidget *at_ratio = gtk_check_button_new_with_label("Stop at ratio");
    GtkWidget *never = gtk_check_button_new_with_label("Seed forever");
    gtk_check_button_set_group(GTK_CHECK_BUTTON(at_ratio), GTK_CHECK_BUTTON(like));
    gtk_check_button_set_group(GTK_CHECK_BUTTON(never), GTK_CHECK_BUTTON(like));
    GtkWidget *spin = gtk_spin_button_new_with_range(0.1, 100, 0.1);
    gtk_spin_button_set_digits(GTK_SPIN_BUTTON(spin), 2);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(spin), ratio > 0 ? ratio : 2.0);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(mode == 1 ? at_ratio : mode == 2 ? never : like), TRUE);
    gtk_widget_set_sensitive(spin, mode == 1);
    g_signal_connect(at_ratio, "toggled", G_CALLBACK(+[](GtkCheckButton *b, gpointer s) {
        gtk_widget_set_sensitive(GTK_WIDGET(s), gtk_check_button_get_active(b));
    }), spin);
    gtk_grid_attach(GTK_GRID(grid), like, 0, 1, 2, 1);
    gtk_grid_attach(GTK_GRID(grid), at_ratio, 0, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), spin, 1, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), never, 0, 3, 2, 1);
    GtkWidget *n = gtk_label_new("Ratio = sent / downloaded");
    gtk_widget_add_css_class(n, "dim-label");
    gtk_label_set_xalign(GTK_LABEL(n), 0.0f);
    gtk_grid_attach(GTK_GRID(grid), n, 0, 4, 2, 1);
    GtkWidget *ok = gtk_button_new_with_label("Apply");
    gtk_widget_add_css_class(ok, "suggested-action");
    gtk_widget_set_halign(ok, GTK_ALIGN_END);
    gtk_grid_attach(GTK_GRID(grid), ok, 0, 5, 2, 1);
    GtkWidget *pop = gtk_popover_new();
    gtk_popover_set_child(GTK_POPOVER(pop), grid);
    gtk_widget_set_parent(pop, parent);
    if (at) gtk_popover_set_pointing_to(GTK_POPOVER(pop), at);
    struct Ctx { GtkWidget *pop, *at_ratio, *never, *spin; std::function<void(int, double)> apply; };
    auto *c = new Ctx{pop, at_ratio, never, spin, std::move(apply)};
    g_signal_connect_data(ok, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) {
        auto *c = static_cast<Ctx *>(p);
        int m = gtk_check_button_get_active(GTK_CHECK_BUTTON(c->at_ratio)) ? 1
              : gtk_check_button_get_active(GTK_CHECK_BUTTON(c->never))    ? 2 : 0;
        c->apply(m, gtk_spin_button_get_value(GTK_SPIN_BUTTON(c->spin)));
        gtk_popover_popdown(GTK_POPOVER(c->pop));
    }), c, +[](gpointer p, GClosure *) { delete static_cast<Ctx *>(p); }, GConnectFlags(0));
    unparent_when_closed(pop);
    gtk_popover_popup(GTK_POPOVER(pop));
    gtk_widget_grab_focus(ok);
}

// The snail (alternative speed limits of Transmission): its state and limits from session-get.
void read_turtle(View *v) {
    std::string body = request("session-get", [](JsonBuilder *b) {
        json_builder_set_member_name(b, "fields");
        json_builder_begin_array(b);
        for (const char *f : {"alt-speed-enabled", "alt-speed-down", "alt-speed-up", "seedRatioLimited", "seedRatioLimit"})
            json_builder_add_string_value(b, f);
        json_builder_end_array(b);
    });
    call(v, body, [](View *w, JsonObject *args) {
        if (!args || !w->turtle) return;
        bool on = json_object_get_boolean_member_with_default(args, "alt-speed-enabled", FALSE);
        int64_t down = json_object_get_int_member_with_default(args, "alt-speed-down", 0);
        int64_t up = json_object_get_int_member_with_default(args, "alt-speed-up", 0);
        w->turtle_setting = true;
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(w->turtle), on);
        w->turtle_setting = false;
        w->alt_on = on;
        w->alt_down = down;
        w->alt_up = up;
        w->seed_ratio_on = json_object_get_boolean_member_with_default(args, "seedRatioLimited", FALSE);
        w->seed_ratio = json_object_get_double_member_with_default(args, "seedRatioLimit", 2.0);
        if (on) gtk_widget_add_css_class(w->turtle, "turtle-on");     // clearly orange while it slows down
        else gtk_widget_remove_css_class(w->turtle, "turtle-on");
        update_status(w);
        std::string tip = std::string("Snail (slow mode): all of Transmission slowed down to ↓ ") + std::to_string(down) + " kB/s, ↑ " +
                          std::to_string(up) + " kB/s" + (on ? "  (on)" : "  (off)") + "\nRight click: set these speeds";
        gtk_widget_set_tooltip_text(w->turtle, tip.c_str());
    });
}

std::string percent(double part) { return std::to_string(static_cast<int>(part * 100)) + " %"; }

void update(View *v, JsonObject *args) {
    // the new texts make GTK lay the list out again, which scrolls it to the top: keep the place
    GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(v->scroll));
    double was = gtk_adjustment_get_value(adj);
    JsonArray *a = args && json_object_has_member(args, "torrents") ? json_object_get_array_member(args, "torrents") : nullptr;
    guint n = a ? json_array_get_length(a) : 0;
    std::set<int64_t> seen;
    double down = 0;
    double up = 0;
    for (guint i = 0; i < n; ++i) {
        JsonObject *t = json_array_get_object_element(a, i);
        if (!t) continue;
        int64_t id = json_object_get_int_member_with_default(t, "id", -1);
        if (id < 0) continue;
        seen.insert(id);
        Row &r = v->rows[id];
        if (!r.row) make_row(v, r, id);
        std::string title = json_object_get_string_member_with_default(t, "name", "?");
        if (title != r.title) {
            gchar *k = g_utf8_collate_key_for_filename(title.c_str(), -1);
            r.key = k;
            g_free(k);
        }
        r.title = title;
        r.dir = json_object_get_string_member_with_default(t, "downloadDir", "");
        r.hash = json_object_get_string_member_with_default(t, "hashString", "");
        r.status = static_cast<int>(json_object_get_int_member_with_default(t, "status", 0));
        double pct = json_object_get_double_member_with_default(t, "percentDone", 0.0);
        double rd = static_cast<double>(json_object_get_int_member_with_default(t, "rateDownload", 0));
        double ru = static_cast<double>(json_object_get_int_member_with_default(t, "rateUpload", 0));
        double size = static_cast<double>(json_object_get_int_member_with_default(t, "sizeWhenDone", 0));
        int64_t eta = json_object_get_int_member_with_default(t, "eta", -1);
        int64_t error = json_object_get_int_member_with_default(t, "error", 0);
        down += rd;
        up += ru;
        if (r.pie && std::fabs(r.pct - pct) > 0.0005) gtk_widget_queue_draw(r.pie);
        r.pct = pct;
        r.speed = rd + ru;
        r.down = rd;
        r.up = ru;
        r.size = size;
        r.added = json_object_get_int_member_with_default(t, "addedDate", 0);
        r.tracker = tracker_of(t);
        r.dl_limit = json_object_get_int_member_with_default(t, "downloadLimit", 0);
        r.ul_limit = json_object_get_int_member_with_default(t, "uploadLimit", 0);
        r.dl_limited = json_object_get_boolean_member_with_default(t, "downloadLimited", FALSE);
        r.ul_limited = json_object_get_boolean_member_with_default(t, "uploadLimited", FALSE);
        r.prio = static_cast<int>(json_object_get_int_member_with_default(t, "bandwidthPriority", 0));
        r.ratio = json_object_get_double_member_with_default(t, "uploadRatio", -1.0);
        r.ratio_limit = json_object_get_double_member_with_default(t, "seedRatioLimit", 2.0);
        r.ratio_mode = static_cast<int>(json_object_get_int_member_with_default(t, "seedRatioMode", 0));

        gtk_label_set_text(GTK_LABEL(r.name), r.title.c_str());
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(r.bar), pct < 0 ? 0 : pct > 1 ? 1 : pct);
        stripes::set(r.bar, r.status == 4 && pct < 1.0 && !error);   // moving only while it downloads
        // what it does: checking the data (Verify) says how far
        std::string st = error ? std::string("Error: ") + json_object_get_string_member_with_default(t, "errorString", "") : status_text(r.status);
        if (r.status == 2 && !error) st += " " + percent(json_object_get_double_member_with_default(t, "recheckProgress", 0.0));
        std::string info = percent(pct) + " of " + size_text(size);
        if (rd > 0) info += "  ·  ↓ " + size_text(rd) + "/s";
        if (ru > 0) info += "  ·  ↑ " + size_text(ru) + "/s";
        if (r.status == 4 && eta >= 0) info += "  ·  " + eta_text(eta);
        info += "  ·  " + st;
        int tone = error ? kFailed : pct >= 1.0 && r.status != 2 ? kDone : r.status == 4 ? kLoading : 0;
        if (tone != r.tone && r.pie) gtk_widget_queue_draw(r.pie);
        r.tone = tone;
        // the class on the row (its texts) and on the bar
        for (int k : {kDone, kLoading, kFailed}) {
            const char *cls = k == kDone ? "torrent-done" : k == kLoading ? "torrent-loading" : "torrent-failed";
            for (GtkWidget *w : {r.bar, gtk_widget_get_parent(r.bar)}) {
                if (k == tone) gtk_widget_add_css_class(w, cls);
                else gtk_widget_remove_css_class(w, cls);
            }
        }
        r.info_text = info;
        // the cells of the columns
        gtk_label_set_text(GTK_LABEL(r.added_l), r.added > 0 ? added_text(r.added).c_str() : "");
        gtk_label_set_text(GTK_LABEL(r.prog_l), percent(pct).c_str());
        gtk_label_set_text(GTK_LABEL(r.size_l), size_text(size).c_str());
        gtk_label_set_text(GTK_LABEL(r.ratio_l), ratio_text(r.ratio).c_str());
        std::string sp;
        if (rd > 0) sp = "↓ " + size_text(rd) + "/s";
        if (ru > 0) sp += (sp.empty() ? "" : " ") + std::string("↑ ") + size_text(ru) + "/s";
        if (r.status == 4 && eta >= 0 && !error) {   // with the speed: the time left, short ("left" is in the status line)
            std::string e = eta_text(eta);
            if (e.size() > 5 && e.compare(e.size() - 5, 5, " left") == 0) e.resize(e.size() - 5);
            sp += (sp.empty() ? "" : " · ") + e;
        }
        gtk_label_set_text(GTK_LABEL(r.speed_l), sp.c_str());
        gtk_label_set_text(GTK_LABEL(r.state_l), st.c_str());   // only the state: a short column
        gtk_label_set_text(GTK_LABEL(r.prio_l), r.prio > 0 ? "High" : r.prio < 0 ? "Low" : "Normal");
        gtk_widget_set_tooltip_text(r.state_l, error ? st.c_str() : nullptr);
        gtk_widget_set_tooltip_text(r.row, (r.dir + "/" + r.title).c_str());
        if (r.status == 0) gtk_widget_add_css_class(r.row, "torrent-paused");
        else gtk_widget_remove_css_class(r.row, "torrent-paused");
        if (error) gtk_widget_add_css_class(r.state_l, "error");
        else gtk_widget_remove_css_class(r.state_l, "error");
    }
    for (auto it = v->rows.begin(); it != v->rows.end();) {
        if (seen.count(it->first)) {
            ++it;
            continue;
        }
        gtk_list_box_remove(GTK_LIST_BOX(v->list), it->second.row);
        it = v->rows.erase(it);
    }
    gtk_list_box_invalidate_sort(GTK_LIST_BOX(v->list));   // names, progress and speeds changed
    update_categories(v);
    if (!v->filter_text.empty() || !v->filter_cat.empty()) gtk_list_box_invalidate_filter(GTK_LIST_BOX(v->list));
    gtk_adjustment_set_value(adj, was);
    if (v->keep_scroll < 0) {                   // once more after the layout
        v->keep_scroll = was;
        ++v->pending;
        g_idle_add_full(G_PRIORITY_LOW, put_scroll_back, v, nullptr);
    }
    gtk_widget_set_visible(v->state, FALSE);
    gtk_label_set_text(GTK_LABEL(v->title), "Torrents");
    v->down = down;
    v->up = up;
    v->loaded = true;
    update_status(v);
    if (!v->connected) {                        // the first answer, or Transmission is back: the snail may be different
        v->connected = true;
        read_turtle(v);
    }
}

void refresh(View *v) {
    if (v->dead) return;
    static const std::string body = request("torrent-get", [](JsonBuilder *b) {
        json_builder_set_member_name(b, "fields");
        json_builder_begin_array(b);
        for (const char *f : {"id", "hashString", "name", "status", "percentDone", "rateDownload", "rateUpload", "eta",
                              "sizeWhenDone", "downloadDir", "error", "errorString", "recheckProgress", "addedDate", "bandwidthPriority", "trackers",
                              "downloadLimit", "downloadLimited", "uploadLimit", "uploadLimited", "uploadRatio",
                              "seedRatioLimit", "seedRatioMode"})
            json_builder_add_string_value(b, f);
        json_builder_end_array(b);
    });
    call(v, body, [](View *w, JsonObject *args) { update(w, args); });
}

gboolean on_tick(gpointer p) {
    auto *v = static_cast<View *>(p);
    arrange(v);                                // the layout settings may have changed meanwhile
    if (v->pending == 0) refresh(v);           // never two on the way
    return G_SOURCE_CONTINUE;
}

// A method for some torrents (`more` adds its other arguments), then the list again.
void change(View *v, const char *method, const std::vector<int64_t> &ids, const std::function<void(JsonBuilder *)> &more = {}) {
    if (ids.empty()) return;
    std::string body = request(method, [&](JsonBuilder *b) {
        json_builder_set_member_name(b, "ids");
        json_builder_begin_array(b);
        for (int64_t id : ids) json_builder_add_int_value(b, id);
        json_builder_end_array(b);
        if (more) more(b);
    });
    call(v, body, [](View *w, JsonObject *) { refresh(w); });
}

std::vector<int64_t> selected_ids(View *v) {
    std::vector<int64_t> ids;
    GList *sel = gtk_list_box_get_selected_rows(GTK_LIST_BOX(v->list));
    for (GList *l = sel; l; l = l->next) ids.push_back(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(l->data), "tid")));
    g_list_free(sel);
    return ids;
}

void toggle_pause(View *v) {
    std::vector<int64_t> start;
    std::vector<int64_t> stop;
    for (int64_t id : selected_ids(v)) {
        auto it = v->rows.find(id);
        if (it == v->rows.end()) continue;
        (it->second.status == 0 ? start : stop).push_back(id);
    }
    change(v, "torrent-start", start);
    change(v, "torrent-stop", stop);
}

void ask_remove(View *v) {
    std::vector<int64_t> ids = selected_ids(v);
    if (ids.empty()) return;
    std::string q = ids.size() == 1 ? "Remove \"" + v->rows[ids[0]].title + "\" from Transmission?"
                                    : "Remove " + std::to_string(ids.size()) + " torrents from Transmission?";
    q += "\n\n\"Remove\" keeps the downloaded files; \"Remove with data\" deletes them too.";
    // the View may go meanwhile: count it as a request on the way until the answer
    ++v->pending;
    fileops::ask(v->panel->window(), "Remove torrents", q, {"Cancel", "Remove", "Remove with data"}, 0, 0,
                 [v, ids](int answer) {
                     if (!v->dead && answer > 0)
                         change(v, "torrent-remove", ids, [answer](JsonBuilder *b) {
                             json_builder_set_member_name(b, "delete-local-data");
                             json_builder_add_boolean_value(b, answer == 2);
                         });
                     --v->pending;
                     release(v);
                 });
}

void open_selected(View *v) {
    std::vector<int64_t> ids = selected_ids(v);
    if (ids.empty() || !g_open_dir) return;
    const Row &r = v->rows[ids[0]];
    if (r.dir.empty()) return;
    std::string path = r.dir + "/" + r.title;
    if (!g_file_test(path.c_str(), G_FILE_TEST_EXISTS)) path = r.dir;   // not there yet (or another computer)
    g_open_dir(v->panel, path);
}

void ask_magnet(View *v, const std::string &initial) {
    GtkWindow *win = v->panel->window();
    fileops::prompt_text(win, "Add torrent", "Magnet link or address of a .torrent file:", initial.c_str(),
                         [win](const std::string &link) {
                             if (link.empty()) return;
                             add_link(link, win, [win](bool ok, const std::string &msg) {
                                 if (!ok) fileops::show_message(win, "Torrent not added", msg);
                             });
                         });
}

// + : a magnet link in the clipboard is offered in the field (Enter adds it)
void add_magnet(View *v) {
    ++v->pending;
    GdkClipboard *cb = gdk_display_get_clipboard(gdk_display_get_default());
    gdk_clipboard_read_text_async(cb, nullptr, [](GObject *src, GAsyncResult *res, gpointer p) {
        auto *v = static_cast<View *>(p);
        gchar *t = gdk_clipboard_read_text_finish(GDK_CLIPBOARD(src), res, nullptr);
        std::string s = t ? t : "";
        g_free(t);
        while (!s.empty() && g_ascii_isspace(s.back())) s.pop_back();
        while (!s.empty() && g_ascii_isspace(s.front())) s.erase(0, 1);
        bool link = g_str_has_prefix(s.c_str(), "magnet:") ||
                    ((g_str_has_prefix(s.c_str(), "http://") || g_str_has_prefix(s.c_str(), "https://")) &&
                     g_str_has_suffix(s.c_str(), ".torrent"));
        --v->pending;
        if (v->dead) release(v);
        else ask_magnet(v, link ? s : "");
    }, v);
}

gboolean on_key(GtkEventControllerKey *, guint key, guint, GdkModifierType mods, gpointer p) {
    auto *v = static_cast<View *>(p);
    if (mods & (GDK_CONTROL_MASK | GDK_ALT_MASK)) return FALSE;
    switch (key) {
    case GDK_KEY_space: toggle_pause(v); return TRUE;
    case GDK_KEY_Delete:
    case GDK_KEY_KP_Delete: ask_remove(v); return TRUE;
    case GDK_KEY_Return:
    case GDK_KEY_KP_Enter: open_selected(v); return TRUE;
    case GDK_KEY_Escape: gtk_list_box_unselect_all(GTK_LIST_BOX(v->list)); return TRUE;   // the totals again
    default: return FALSE;
    }
}

GtkWidget *head_button(const char *icon, const char *tip, GCallback cb, View *v) {
    GtkWidget *b = gtk_button_new_from_icon_name(icon);
    gtk_widget_add_css_class(b, "flat");
    gtk_widget_set_focusable(b, FALSE);
    gtk_widget_set_tooltip_text(b, tip);
    g_signal_connect(b, "clicked", cb, v);
    return b;
}

void on_btn_add(GtkButton *, gpointer p) { add_magnet(static_cast<View *>(p)); }
void on_btn_reload(GtkButton *, gpointer p) {
    auto *v = static_cast<View *>(p);
    if (g_reconnect) g_reconnect();                 // the address and the password from Settings / the keyring again
    g_session_id.clear();
    gtk_label_set_text(GTK_LABEL(v->title), "Torrents  ·  connecting…");
    if (v->pending == 0) refresh(v);
}
void on_btn_start(GtkButton *, gpointer p) { auto *v = static_cast<View *>(p); change(v, "torrent-start", selected_ids(v)); }
void on_btn_stop(GtkButton *, gpointer p) { auto *v = static_cast<View *>(p); change(v, "torrent-stop", selected_ids(v)); }
void on_btn_remove(GtkButton *, gpointer p) { ask_remove(static_cast<View *>(p)); }
void on_btn_folder(GtkButton *, gpointer p) { static_cast<View *>(p)->panel->close_chat(); }
void on_row_activated(GtkListBox *, GtkListBoxRow *, gpointer p) { open_selected(static_cast<View *>(p)); }

// The menu of the right click: on a torrent that is not selected it selects it first (like the lister).
struct MenuItem {
    const char *label;
    void (*run)(View *);
};
// Priority of the selected torrents: torrent-set bandwidthPriority (1 high, 0 normal, -1 low): the higher ones get
// more of the line.
void set_priority(View *v, int prio) {
    change(v, "torrent-set", selected_ids(v), [prio](JsonBuilder *b) {
        json_builder_set_member_name(b, "bandwidthPriority");
        json_builder_add_int_value(b, prio);
    });
}

const MenuItem kMenu[] = {
    {"Resume", [](View *v) { change(v, "torrent-start", selected_ids(v)); }},
    {"Pause", [](View *v) { change(v, "torrent-stop", selected_ids(v)); }},
    {"Choose files…", [](View *v) {
        std::vector<int64_t> ids = selected_ids(v);
        if (!ids.empty()) choose_files(v->panel->window(), v->rows[ids[0]].hash);
    }},
    // Transmission reads the downloaded files again and compares them with the torrent (a damaged or moved file:
    // the missing parts download again)
    {"Verify local data", [](View *v) { change(v, "torrent-verify", selected_ids(v)); }},
    {"Priority: High", [](View *v) { set_priority(v, 1); }},
    {"Priority: Normal", [](View *v) { set_priority(v, 0); }},
    {"Priority: Low", [](View *v) { set_priority(v, -1); }},
    // a speed limit of the selected torrents (Transmission keeps it; 0 = no limit)
    {"Speed limit…", [](View *v) {
        std::vector<int64_t> ids = selected_ids(v);
        if (ids.empty()) return;
        const Row &r = v->rows[ids[0]];
        std::string title = ids.size() == 1 ? "Speed limit of this torrent"
                                            : "Speed limit of " + std::to_string(ids.size()) + " torrents";
        limits_popover(v->body, &v->menu_at, title.c_str(), "0 = no limit", r.dl_limited ? r.dl_limit : 0,
                       r.ul_limited ? r.ul_limit : 0, [v, ids](int64_t d, int64_t u) {
            if (v->dead) return;
            change(v, "torrent-set", ids, [d, u](JsonBuilder *b) {
                json_builder_set_member_name(b, "downloadLimited");
                json_builder_add_boolean_value(b, d > 0);
                json_builder_set_member_name(b, "downloadLimit");
                json_builder_add_int_value(b, d);
                json_builder_set_member_name(b, "uploadLimited");
                json_builder_add_boolean_value(b, u > 0);
                json_builder_set_member_name(b, "uploadLimit");
                json_builder_add_int_value(b, u);
            });
        });
    }},
    // when the selected torrents stop seeding (Transmission keeps it): its own setting, at a ratio, never
    {"Seed ratio…", [](View *v) {
        std::vector<int64_t> ids = selected_ids(v);
        if (ids.empty()) return;
        const Row &r = v->rows[ids[0]];
        std::string title = ids.size() == 1 ? "Seed ratio of this torrent"
                                            : "Seed ratio of " + std::to_string(ids.size()) + " torrents";
        std::string global = v->seed_ratio_on ? "stops at " + ratio_text(v->seed_ratio) : "seeds forever";
        ratio_popover(v->body, &v->menu_at, title.c_str(), global, r.ratio_mode,
                      r.ratio_mode == 1 ? r.ratio_limit : v->seed_ratio, [v, ids](int mode, double ratio) {
            if (v->dead) return;
            change(v, "torrent-set", ids, [mode, ratio](JsonBuilder *b) {
                json_builder_set_member_name(b, "seedRatioMode");
                json_builder_add_int_value(b, mode);
                if (mode == 1) {
                    json_builder_set_member_name(b, "seedRatioLimit");
                    json_builder_add_double_value(b, ratio);
                }
            });
        });
    }},
    {"Open folder", [](View *v) { open_selected(v); }},
    {"Remove…", [](View *v) { ask_remove(v); }},
};

void on_menu_item(GtkButton *b, gpointer p) {
    auto *v = static_cast<View *>(p);
    auto i = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(b), "menu-item"));
    if (GtkWidget *pop = gtk_widget_get_ancestor(GTK_WIDGET(b), GTK_TYPE_POPOVER)) gtk_popover_popdown(GTK_POPOVER(pop));
    if (!v->dead && i < G_N_ELEMENTS(kMenu)) kMenu[i].run(v);
}

void on_right_click(GtkGestureClick *g, int, double x, double y, gpointer p) {
    auto *v = static_cast<View *>(p);
    GtkListBoxRow *row = gtk_list_box_get_row_at_y(GTK_LIST_BOX(v->list), static_cast<int>(y));
    if (!row) return;
    gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
    // the menu hangs on the box round the list: a list box with a child that is no row never ends its own destruction
    graphene_point_t in{static_cast<float>(x), static_cast<float>(y)}, out;
    if (!gtk_widget_compute_point(v->list, v->body, &in, &out)) return;
    v->menu_at = {static_cast<int>(out.x), static_cast<int>(out.y), 1, 1};
    if (!gtk_list_box_row_is_selected(row)) {
        gtk_list_box_unselect_all(GTK_LIST_BOX(v->list));
        gtk_list_box_select_row(GTK_LIST_BOX(v->list), row);
    }
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    for (guint i = 0; i < G_N_ELEMENTS(kMenu); ++i) {
        GtkWidget *b = gtk_button_new_with_label(kMenu[i].label);
        gtk_widget_add_css_class(b, "flat");
        if (GtkWidget *l = gtk_button_get_child(GTK_BUTTON(b)); l && GTK_IS_LABEL(l)) gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
        g_object_set_data(G_OBJECT(b), "menu-item", GUINT_TO_POINTER(i));
        g_signal_connect(b, "clicked", G_CALLBACK(on_menu_item), v);
        gtk_box_append(GTK_BOX(box), b);
    }
    GtkWidget *pop = gtk_popover_new();
    gtk_popover_set_child(GTK_POPOVER(pop), box);
    gtk_popover_set_has_arrow(GTK_POPOVER(pop), FALSE);
    gtk_widget_set_halign(pop, GTK_ALIGN_START);
    gtk_widget_set_parent(pop, v->body);
    gtk_popover_set_pointing_to(GTK_POPOVER(pop), &v->menu_at);
    unparent_when_closed(pop);
    gtk_popover_popup(GTK_POPOVER(pop));
}

void on_destroy(GtkWidget *, gpointer p) {
    auto *v = static_cast<View *>(p);
    g_views.erase(v);
    v->dead = true;
    if (v->timer) g_source_remove(v->timer);
    v->timer = 0;
    release(v);
}

}  // namespace

bool available() { return true; }

GtkWidget *create(FilePanel *panel, const std::string &) {
    static bool css = false;
    if (!css) {
        css = true;
        GtkCssProvider *cp = gtk_css_provider_new();
        gtk_css_provider_load_from_string(cp,
            /* the head stands where the lister has its path line (as high: create), the sort bar under it */
            ".torrent-head { padding: 0 10px; }"
            ".torrent-head .title { font-weight: 700; }"
            ".torrent-row:not(.compact) { padding: 6px 0; }"
            /* one line: the top and bottom come from main (apply_ui_css), the same as the cells of the lister;
               no side padding: the cells have the header's (kCellStart, kCellEnd) */
            ".torrent-row.compact { padding-left: 0; padding-right: 0; }"
            /* the rows of the list add nothing of their own: the height is the row's (Settings → Row spacing) */
            "list.torrent-list > row { padding: 0; min-height: 0; }"
            ".torrent-paused .torrent-name { opacity: 0.6; }"
            /* the snail while it slows Transmission down: clearly orange */
            ".torrent-turtle.turtle-on, .torrent-turtle.turtle-on:hover { background: alpha(#ffa348, 0.30); color: #ffa348; }"
            /* the bar in the colour of the state (tone_colour) */
            "progressbar.torrent-done > trough > progress { background-color: #33d17a; }"
            "progressbar.torrent-loading > trough > progress { background-color: #ffa348; }"
            "progressbar.torrent-failed > trough > progress { background-color: #f66151; }"
            /* the texts of the row too (not while selected: then the colour of the selection's text) */
            "row:not(:selected) > .torrent-row.torrent-done label { color: #33d17a; }"
            "row:not(:selected) > .torrent-row.torrent-loading label { color: #ffa348; }"
            "row:not(:selected) > .torrent-row.torrent-failed label { color: #f66151; }"
            ".torrent-state { padding: 10px; }");
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(cp);
    }
    auto *v = new View;
    v->panel = panel;
    v->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);   // the gap between the rows of the lister
    g_views.insert(v);

    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_add_css_class(head, "torrent-head");
    v->title = gtk_label_new("Torrents");
    gtk_widget_add_css_class(v->title, "title");
    gtk_label_set_xalign(GTK_LABEL(v->title), 0.0f);
    gtk_widget_set_hexpand(v->title, TRUE);
    gtk_box_append(GTK_BOX(head), v->title);
    // find a torrent by its name; the category = its tracker
    v->search = gtk_search_entry_new();
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(v->search), "Find a torrent");
    gtk_widget_set_size_request(v->search, 180, -1);
    gtk_widget_set_valign(v->search, GTK_ALIGN_CENTER);
    g_signal_connect(v->search, "search-changed", G_CALLBACK(+[](GtkSearchEntry *e, gpointer p) {
        auto *v = static_cast<View *>(p);
        v->filter_text = gtk_editable_get_text(GTK_EDITABLE(e));
        gtk_list_box_invalidate_filter(GTK_LIST_BOX(v->list));
    }), v);
    gtk_box_append(GTK_BOX(head), v->search);
    {
        const char *all[] = {"All trackers", nullptr};
        v->cat_dd = gtk_drop_down_new_from_strings(all);
        gtk_widget_add_css_class(v->cat_dd, "flat");
        gtk_widget_set_focusable(v->cat_dd, FALSE);
        gtk_widget_set_valign(v->cat_dd, GTK_ALIGN_CENTER);
        gtk_widget_set_tooltip_text(v->cat_dd, "Only the torrents of one tracker (the site they came from)");
        g_signal_connect(v->cat_dd, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer p) {
            auto *v = static_cast<View *>(p);
            guint i = gtk_drop_down_get_selected(GTK_DROP_DOWN(o));
            v->filter_cat = i > 0 && i <= v->cats.size() ? v->cats[i - 1] : "";
            gtk_list_box_invalidate_filter(GTK_LIST_BOX(v->list));
        }), v);
        gtk_box_append(GTK_BOX(head), v->cat_dd);
    }
    // the snail: the alternative (slow) speed limits of Transmission on / off
    v->turtle = gtk_toggle_button_new();
    gtk_button_set_icon_name(GTK_BUTTON(v->turtle), "opusfm-turtle-symbolic");
    gtk_widget_add_css_class(v->turtle, "flat");
    gtk_widget_set_focusable(v->turtle, FALSE);
    gtk_widget_set_valign(v->turtle, GTK_ALIGN_CENTER);
    gtk_widget_set_tooltip_text(v->turtle, "Snail (slow mode): slow all of Transmission down to its alternative limits\nRight click: set these speeds");
    gtk_widget_add_css_class(v->turtle, "torrent-turtle");
    {   // right click: the snail's speeds (Transmission's alt-speed-down / -up)
        GtkGesture *rc = gtk_gesture_click_new();
        gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(rc), GDK_BUTTON_SECONDARY);
        g_signal_connect(rc, "pressed", G_CALLBACK(+[](GtkGestureClick *, int, double, double, gpointer p) {
            auto *v = static_cast<View *>(p);
            limits_popover(v->turtle, nullptr, "Snail speeds (all of Transmission)", "While the snail is on",
                           v->alt_down, v->alt_up, [v](int64_t d, int64_t u) {
                if (v->dead) return;
                std::string body = request("session-set", [&](JsonBuilder *b) {
                    json_builder_set_member_name(b, "alt-speed-down");
                    json_builder_add_int_value(b, d);
                    json_builder_set_member_name(b, "alt-speed-up");
                    json_builder_add_int_value(b, u);
                });
                call(v, body, [](View *w, JsonObject *) { read_turtle(w); });
            });
        }), v);
        gtk_widget_add_controller(v->turtle, GTK_EVENT_CONTROLLER(rc));
    }
    g_signal_connect(v->turtle, "toggled", G_CALLBACK(+[](GtkToggleButton *b, gpointer p) {
        auto *v = static_cast<View *>(p);
        if (v->turtle_setting) return;
        bool on = gtk_toggle_button_get_active(b);
        std::string body = request("session-set", [on](JsonBuilder *jb) {
            json_builder_set_member_name(jb, "alt-speed-enabled");
            json_builder_add_boolean_value(jb, on);
        });
        call(v, body, [](View *w, JsonObject *) { read_turtle(w); });
    }), v);
    gtk_box_append(GTK_BOX(head), v->turtle);
    gtk_box_append(GTK_BOX(head), head_button("opusfm-refresh-symbolic", "Connect again (reads the address and the password again)", G_CALLBACK(on_btn_reload), v));
    gtk_box_append(GTK_BOX(head), head_button("opusfm-add-symbolic", "Add a magnet link", G_CALLBACK(on_btn_add), v));
    gtk_box_append(GTK_BOX(head), head_button("opusfm-play-symbolic", "Resume (Space)", G_CALLBACK(on_btn_start), v));
    gtk_box_append(GTK_BOX(head), head_button("opusfm-pause-symbolic", "Pause (Space)", G_CALLBACK(on_btn_stop), v));
    gtk_box_append(GTK_BOX(head), head_button("opusfm-trash-symbolic", "Remove (Delete)", G_CALLBACK(on_btn_remove), v));
    gtk_box_append(GTK_BOX(head), head_button("opusfm-folder-symbolic", "Close: this tab shows a folder again", G_CALLBACK(on_btn_folder), v));
    gtk_box_append(GTK_BOX(v->root), head);
    // as high as the path line of the lister, measured when shown (fonts may have changed meanwhile)
    g_signal_connect(head, "map", G_CALLBACK(+[](GtkWidget *w, gpointer p) {
        auto *v = static_cast<View *>(p);
        if (v->panel) gtk_widget_set_size_request(w, -1, v->panel->path_row_height());
    }), v);
    v->head = head;
    v->body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);  // the sort bar and the list: one block, like the lister's
    gtk_widget_set_vexpand(v->body, TRUE);
    gtk_box_append(GTK_BOX(v->root), v->body);
    gtk_box_append(GTK_BOX(v->body), make_sort_bar(v));

    v->state = gtk_label_new("");
    gtk_widget_add_css_class(v->state, "torrent-state");
    gtk_widget_add_css_class(v->state, "error");
    gtk_label_set_wrap(GTK_LABEL(v->state), TRUE);
    gtk_label_set_xalign(GTK_LABEL(v->state), 0.0f);
    gtk_widget_set_visible(v->state, FALSE);
    gtk_box_append(GTK_BOX(v->body), v->state);

    v->list = gtk_list_box_new();
    gtk_widget_add_css_class(v->list, "torrent-list");
    gtk_list_box_set_sort_func(GTK_LIST_BOX(v->list), row_order, nullptr, nullptr);
    gtk_list_box_set_filter_func(GTK_LIST_BOX(v->list), row_visible, v, nullptr);
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(v->list), GTK_SELECTION_MULTIPLE);
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(v->list), FALSE);
    g_signal_connect(v->list, "row-activated", G_CALLBACK(on_row_activated), v);
    GtkEventController *k = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(k, GTK_PHASE_CAPTURE);
    g_signal_connect(k, "key-pressed", G_CALLBACK(on_key), v);
    gtk_widget_add_controller(v->list, k);
    GtkWidget *sw = gtk_scrolled_window_new();
    v->scroll = sw;
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), v->list);
    // the viewport would scroll to the focused widget (the whole list = its top) whenever the rows change
    if (GtkWidget *vp = gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(sw)); vp && GTK_IS_VIEWPORT(vp))
        gtk_viewport_set_scroll_to_focus(GTK_VIEWPORT(vp), FALSE);
    gtk_widget_set_vexpand(sw, TRUE);
    gtk_box_append(GTK_BOX(v->body), sw);
    GtkGesture *rc = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(rc), GDK_BUTTON_SECONDARY);
    g_signal_connect(rc, "pressed", G_CALLBACK(on_right_click), v);
    gtk_widget_add_controller(v->list, GTK_EVENT_CONTROLLER(rc));
    // nothing selected again (the status line shows all the torrents and their total speed): a click into the empty
    // space under the rows, Esc, or leaving the tab
    GtkGesture *empty_click = gtk_gesture_click_new();
    g_signal_connect(empty_click, "pressed", G_CALLBACK(+[](GtkGestureClick *g, int, double x, double y, gpointer p) {
        auto *v = static_cast<View *>(p);
        graphene_point_t in;
        graphene_point_t out;
        in.x = static_cast<float>(x);
        in.y = static_cast<float>(y);
        GtkWidget *sw = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));
        if (!gtk_widget_compute_point(sw, v->list, &in, &out)) return;
        if (out.y < 0 || out.y >= gtk_widget_get_height(v->list) ||
            !gtk_list_box_get_row_at_y(GTK_LIST_BOX(v->list), static_cast<int>(out.y)))
            gtk_list_box_unselect_all(GTK_LIST_BOX(v->list));
    }), v);
    gtk_widget_add_controller(sw, GTK_EVENT_CONTROLLER(empty_click));
    g_signal_connect(sw, "unmap", G_CALLBACK(+[](GtkWidget *, gpointer p) {
        gtk_list_box_unselect_all(GTK_LIST_BOX(static_cast<View *>(p)->list));
    }), v);
    g_signal_connect(v->list, "selected-rows-changed", G_CALLBACK(+[](GtkListBox *, gpointer p) {
        update_status(static_cast<View *>(p));
    }), v);

    // the status line: the same look and place as the lister's (Settings → the status line at the top / bottom)
    v->status = gtk_label_new("");
    gtk_widget_add_css_class(v->status, "pane-status");
    gtk_label_set_xalign(GTK_LABEL(v->status), 0.5f);
    gtk_widget_set_hexpand(v->status, TRUE);
    gtk_label_set_ellipsize(GTK_LABEL(v->status), PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_width_chars(GTK_LABEL(v->status), 1);
    gtk_widget_set_margin_start(v->status, 6);
    gtk_widget_set_margin_end(v->status, 6);
    gtk_box_append(GTK_BOX(v->root), v->status);
    arrange(v);

    g_object_set_data(G_OBJECT(v->root), "focus", v->list);
    g_object_set_data(G_OBJECT(v->root), "torrent-view", v);
    g_signal_connect(v->root, "destroy", G_CALLBACK(on_destroy), v);
    panel->set_chat_title("Torrents");
    refresh(v);
    v->timer = g_timeout_add_seconds(2, on_tick, v);
    return v->root;
}

void remove_selected(FilePanel *tab) {
    GtkWidget *root = tab ? tab->chat_widget() : nullptr;
    if (auto *v = root ? static_cast<View *>(g_object_get_data(G_OBJECT(root), "torrent-view")) : nullptr) ask_remove(v);
}

// ---- a link without a tab

namespace {

// A magnet / the address of a .torrent: Transmission fetches it ("filename"). A .torrent file on this computer
// (a path or file://, e.g. downloaded by Firefox and handed over): its contents go along ("metainfo"), so a
// Transmission on another computer gets it too. `choose`: it waits (paused) until its files are chosen; a magnet
// must run, else its list of files never comes.
std::string link_body(const std::string &link, bool choose) {
    auto wait = [&](JsonBuilder *b) {
        if (!choose) return;
        json_builder_set_member_name(b, "paused");
        json_builder_add_boolean_value(b, !g_str_has_prefix(link.c_str(), "magnet:"));
    };
    std::string path;
    if (g_str_has_prefix(link.c_str(), "file://")) {
        if (gchar *p = g_filename_from_uri(link.c_str(), nullptr, nullptr)) { path = p; g_free(p); }
    } else if (!link.empty() && link[0] == '/') {
        path = link;
    }
    gchar *data = nullptr;
    gsize len = 0;
    if (!path.empty() && g_file_get_contents(path.c_str(), &data, &len, nullptr)) {
        gchar *b64 = g_base64_encode(reinterpret_cast<const guchar *>(data), len);
        g_free(data);
        std::string meta = b64;
        g_free(b64);
        return request("torrent-add", [&](JsonBuilder *b) {
            json_builder_set_member_name(b, "metainfo");
            json_builder_add_string_value(b, meta.c_str());
            wait(b);
        });
    }
    return request("torrent-add", [&](JsonBuilder *b) {
        json_builder_set_member_name(b, "filename");
        json_builder_add_string_value(b, link.c_str());
        wait(b);
    });
}

// What torrent-add did, from its arguments; *hash = the torrent (a new one only).
std::string added_message(JsonObject *args, std::string *hash, std::string *name) {
    bool dup = args && json_object_has_member(args, "torrent-duplicate");
    const char *key = dup ? "torrent-duplicate" : "torrent-added";
    JsonObject *t = args && json_object_has_member(args, key) ? json_object_get_object_member(args, key) : nullptr;
    *name = t ? json_object_get_string_member_with_default(t, "name", "") : "";
    *hash = t && !dup ? json_object_get_string_member_with_default(t, "hashString", "") : "";
    return std::string(dup ? "Already in Transmission" : "Added to Transmission") + (name->empty() ? "." : ": " + *name);
}

}  // namespace

// ---- adding a torrent: which of its files to download (the window "Choose what to download")

namespace {

void add_ids(JsonBuilder *b, const std::string &hash) {
    json_builder_set_member_name(b, "ids");
    json_builder_begin_array(b);
    json_builder_add_string_value(b, hash.c_str());
    json_builder_end_array(b);
}

std::string simple(const char *method, const std::string &hash) {
    return request(method, [&](JsonBuilder *b) { add_ids(b, hash); });
}

using AddDone = std::function<void(bool ok, const std::string &msg)>;

// A line of the window: a folder (its content follows it, up to `end`) or a file of the torrent.
struct Node {
    std::string label;
    int depth = 0;
    int file = -1;                                // its number in the torrent; -1 = a folder
    double size = 0;
    bool want = true;                             // (files)
    size_t end = 0;                               // (folders) one past the last line of its content
    bool open = false;                            // (folders) its content is shown
};

struct Chooser {
    GtkWindow *parent = nullptr;                  // held; null = no window of OpusFM (a magnet from the system)
    GtkWidget *win = nullptr, *title = nullptr, *info = nullptr, *list = nullptr, *scroll = nullptr, *spin = nullptr;
    GtkWidget *all = nullptr, *none = nullptr, *ok = nullptr;
    GtkSingleSelection *sel = nullptr;            // of the list
    std::string hash, name;
    bool fresh = true;                            // just added: Cancel takes it away again
    bool magnet = false;                          // its list of files comes from the other people first
    bool listed = false;                          // the files are in the window
    bool over = false;                            // decided (or the window is gone)
    guint timer = 0;
    std::vector<Node> nodes;
    std::vector<size_t> shown;                    // the lines of the list: numbers in `nodes` (not those in closed folders)
    GtkStringList *model = nullptr;               // of the list, as long as `shown`
    std::set<GtkWidget *> rows;                   // the lines on the screen now (their data "node" = the number)
    bool setting = false;                         // they are being set by the program
    AddDone done;
    ~Chooser() { if (parent) g_object_unref(parent); }
};
using Ch = std::shared_ptr<Chooser>;

void ch_close(const Ch &c) {
    c->over = true;
    if (c->timer) g_source_remove(c->timer);
    c->timer = 0;
    if (GtkWidget *w = c->win) {
        c->win = nullptr;
        gtk_window_destroy(GTK_WINDOW(w));
    }
}

void ch_finish(const Ch &c, bool ok, const std::string &msg) {
    ch_close(c);
    AddDone d = std::move(c->done);
    c->done = nullptr;
    if (d) d(ok, msg);
}

std::string ch_added(const Ch &c) { return "Added to Transmission" + (c->name.empty() ? std::string(".") : ": " + c->name); }

// 0 none of it is to be downloaded, 1 all, 2 something
int ch_state(const Chooser *c, size_t i) {
    const Node &n = c->nodes[i];
    if (n.file >= 0) return n.want ? 1 : 0;
    bool yes = false, no = false;
    for (size_t k = i + 1; k < n.end; ++k)
        if (c->nodes[k].file >= 0) (c->nodes[k].want ? yes : no) = true;
    return yes && no ? 2 : yes ? 1 : 0;
}

// A line of the list: [arrow of a folder] [check box] [name] [size]
size_t ch_node_of(gpointer row) { return GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(row), "node")); }

void ch_show_row(Chooser *c, GtkWidget *row) {    // its arrow and its check box
    size_t i = ch_node_of(row);
    if (i >= c->nodes.size()) return;
    GtkWidget *arrow = gtk_widget_get_first_child(row);
    GtkWidget *check = gtk_widget_get_next_sibling(arrow);
    gtk_image_set_from_icon_name(GTK_IMAGE(arrow), c->nodes[i].file >= 0 ? nullptr : c->nodes[i].open ? "pan-down-symbolic" : "pan-end-symbolic");
    int st = ch_state(c, i);
    c->setting = true;
    gtk_check_button_set_inconsistent(GTK_CHECK_BUTTON(check), st == 2);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(check), st == 1);
    c->setting = false;
}

void ch_show(Chooser *c) {                        // the lines on the screen and the totals as `nodes` say
    for (GtkWidget *row : c->rows) ch_show_row(c, row);
    int n = 0, total = 0;
    double size = 0, whole = 0;
    for (const Node &k : c->nodes) {
        if (k.file < 0) continue;
        ++total;
        whole += k.size;
        if (k.want) { ++n; size += k.size; }
    }
    gtk_label_set_text(GTK_LABEL(c->info), (std::to_string(n) + " of " + std::to_string(total) + (total == 1 ? " file" : " files") +
                                            "  ·  " + size_text(size) + " of " + size_text(whole)).c_str());
    gtk_widget_set_sensitive(c->ok, n > 0);       // nothing at all: that is Cancel
}

void ch_toggle(Chooser *c, size_t i) {
    if (i >= c->nodes.size()) return;
    bool want = ch_state(c, i) != 1;
    if (c->nodes[i].file >= 0) c->nodes[i].want = want;
    else for (size_t k = i + 1; k < c->nodes[i].end; ++k) c->nodes[k].want = want;
    ch_show(c);
}

// The lines from `from` to `to` that are seen: without the content of the closed folders.
void ch_seen(const Chooser *c, size_t from, size_t to, std::vector<size_t> &out) {
    for (size_t k = from; k < to;) {
        const Node &n = c->nodes[k];
        out.push_back(k);
        k = n.file < 0 && !n.open ? n.end : k + 1;
    }
}

// Opens / closes a folder: its content comes into the list or goes out of it.
void ch_fold(Chooser *c, size_t i) {
    auto at = std::find(c->shown.begin(), c->shown.end(), i);
    if (at == c->shown.end() || c->nodes[i].file >= 0) return;
    Node &n = c->nodes[i];
    n.open = !n.open;
    std::vector<size_t> content;                  // the lines that come in / go out
    ch_seen(c, i + 1, n.end, content);
    auto pos = static_cast<guint>(at - c->shown.begin()) + 1;
    if (n.open) {
        c->shown.insert(c->shown.begin() + pos, content.begin(), content.end());
        std::vector<const char *> lines(content.size(), "");
        lines.push_back(nullptr);
        gtk_string_list_splice(c->model, pos, 0, lines.data());
    } else {
        c->shown.erase(c->shown.begin() + pos, c->shown.begin() + pos + static_cast<long>(content.size()));
        gtk_string_list_splice(c->model, pos, static_cast<guint>(content.size()), nullptr);
    }
    for (GtkWidget *row : c->rows)
        if (ch_node_of(row) == i) ch_show_row(c, row);
}

void ch_item_setup(GtkSignalListItemFactory *, GObject *o, gpointer p) {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *arrow = gtk_image_new();
    gtk_widget_set_size_request(arrow, 16, -1);
    GtkWidget *check = gtk_check_button_new();
    gtk_widget_set_focusable(check, FALSE);
    g_signal_connect(check, "toggled", G_CALLBACK(+[](GtkCheckButton *b, gpointer p) {
        auto *c = static_cast<Chooser *>(p);
        if (!c->setting) ch_toggle(c, ch_node_of(gtk_widget_get_parent(GTK_WIDGET(b))));
    }), p);
    GtkWidget *name = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(name), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_MIDDLE);
    gtk_widget_set_hexpand(name, TRUE);
    GtkWidget *size = gtk_label_new("");
    gtk_widget_add_css_class(size, "dim-label");
    for (GtkWidget *w : {arrow, check, name, size}) gtk_box_append(GTK_BOX(row), w);
    gtk_widget_set_margin_start(row, 6);
    gtk_widget_set_margin_end(row, 8);
    // a click on the arrow or the name of a folder opens / closes it (a double click counts as one)
    for (GtkWidget *w : {arrow, name}) {
        GtkGesture *click = gtk_gesture_click_new();
        g_signal_connect(click, "released", G_CALLBACK(+[](GtkGestureClick *g, int n, double, double, gpointer p) {
            if (n == 1) ch_fold(static_cast<Chooser *>(p), ch_node_of(gtk_widget_get_parent(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g)))));
        }), p);
        gtk_widget_add_controller(w, GTK_EVENT_CONTROLLER(click));
    }
    gtk_list_item_set_child(GTK_LIST_ITEM(o), row);
}

void ch_item_bind(GtkSignalListItemFactory *, GObject *o, gpointer p) {
    auto *c = static_cast<Chooser *>(p);
    guint pos = gtk_list_item_get_position(GTK_LIST_ITEM(o));
    if (pos >= c->shown.size()) return;
    const Node &n = c->nodes[c->shown[pos]];
    GtkWidget *row = gtk_list_item_get_child(GTK_LIST_ITEM(o));
    GtkWidget *arrow = gtk_widget_get_first_child(row);
    GtkWidget *name = gtk_widget_get_next_sibling(gtk_widget_get_next_sibling(arrow));
    g_object_set_data(G_OBJECT(row), "node", GUINT_TO_POINTER(c->shown[pos]));
    gtk_widget_set_margin_start(arrow, n.depth * 24);
    gtk_label_set_text(GTK_LABEL(name), n.label.c_str());
    gtk_widget_set_tooltip_text(name, n.label.c_str());
    if (n.file < 0) gtk_widget_add_css_class(name, "heading");
    else gtk_widget_remove_css_class(name, "heading");
    gtk_label_set_text(GTK_LABEL(gtk_widget_get_next_sibling(name)), size_text(n.size).c_str());
    c->rows.insert(row);
    ch_show_row(c, row);
}

void ch_item_unbind(GtkSignalListItemFactory *, GObject *o, gpointer p) {
    static_cast<Chooser *>(p)->rows.erase(gtk_list_item_get_child(GTK_LIST_ITEM(o)));
}

// The keys of the list: Space = the check box, → opens a folder, ← closes it (from inside: goes to its folder).
bool ch_key(Chooser *c, guint key) {
    guint pos = c->sel ? gtk_single_selection_get_selected(c->sel) : GTK_INVALID_LIST_POSITION;
    if (pos >= c->shown.size()) return false;
    size_t i = c->shown[pos];
    bool folder = c->nodes[i].file < 0;
    if (key == GDK_KEY_space) {
        ch_toggle(c, i);
    } else if (key == GDK_KEY_Right) {
        if (folder && !c->nodes[i].open) ch_fold(c, i);
    } else if (key == GDK_KEY_Left) {
        if (folder && c->nodes[i].open) {
            ch_fold(c, i);
        } else {
            int depth = c->nodes[i].depth;
            while (pos > 0 && c->nodes[c->shown[pos]].depth >= depth) --pos;
            if (c->nodes[c->shown[pos]].depth < depth)
                gtk_list_view_scroll_to(GTK_LIST_VIEW(c->list), pos, static_cast<GtkListScrollFlags>(GTK_LIST_SCROLL_FOCUS | GTK_LIST_SCROLL_SELECT), nullptr);
        }
    } else {
        return false;
    }
    return true;
}

void ch_error(const Ch &c, const std::string &problem) {
    if (!c->win) return;
    c->over = false;                              // Download can be pressed again
    gtk_label_set_text(GTK_LABEL(c->info), problem.c_str());
    gtk_widget_set_sensitive(c->win, TRUE);
}

// Download / Apply: which files, then the start (of one just added).
void ch_accept(const Ch &c) {
    if (c->over || !c->win) return;
    gtk_widget_set_sensitive(c->win, FALSE);
    auto start = [c] {
        if (!c->fresh) { ch_finish(c, true, ""); return; }
        rpc(simple("torrent-start", c->hash), [c](JsonObject *, const std::string &problem) {
            if (problem.empty()) ch_finish(c, true, ch_added(c));
            else ch_error(c, problem);
        });
    };
    if (!c->listed) {                             // a magnet whose list has not come: all of it
        if (c->timer) g_source_remove(c->timer);
        c->timer = 0;
        c->over = true;
        start();
        return;
    }
    std::string body = request("torrent-set", [&](JsonBuilder *b) {
        add_ids(b, c->hash);
        for (bool want : {true, false}) {
            // an empty list would mean "all the files": then not there at all
            if (std::none_of(c->nodes.begin(), c->nodes.end(), [&](const Node &n) { return n.file >= 0 && n.want == want; })) continue;
            json_builder_set_member_name(b, want ? "files-wanted" : "files-unwanted");
            json_builder_begin_array(b);
            for (const Node &n : c->nodes)
                if (n.file >= 0 && n.want == want) json_builder_add_int_value(b, n.file);
            json_builder_end_array(b);
        }
    });
    rpc(body, [c, start](JsonObject *, const std::string &problem) {
        if (problem.empty()) start();
        else ch_error(c, problem);
    });
}

// Cancel, ✕, Esc: one just added goes away again. Its files stay: they may have been there before.
void ch_cancel(const Ch &c) {
    if (!c->win) return;
    ch_close(c);
    if (!c->fresh) { ch_finish(c, true, ""); return; }
    rpc(simple("torrent-remove", c->hash), [c](JsonObject *, const std::string &problem) { ch_finish(c, problem.empty(), problem); });
}

void ch_window(const Ch &c) {
    c->win = gtk_window_new();
    dlgframe::header(GTK_WINDOW(c->win), c->fresh ? "Choose what to download" : "Files of the torrent");
    if (c->parent) {
        gtk_window_set_transient_for(GTK_WINDOW(c->win), c->parent);
        gtk_window_set_default_size(GTK_WINDOW(c->win), 760, 560);
    } else {                                      // alone: a fixed size, so a tiling compositor lets it float
        gtk_window_set_resizable(GTK_WINDOW(c->win), FALSE);
    }
    // the window holds the Chooser (its callbacks have the bare pointer)
    g_object_set_data_full(G_OBJECT(c->win), "chooser", new Ch(c), +[](gpointer p) { delete static_cast<Ch *>(p); });

    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 6);
    gtk_widget_set_margin_start(box, 14);
    gtk_widget_set_margin_end(box, 14);
    gtk_widget_set_vexpand(box, TRUE);
    c->title = gtk_label_new(c->name.c_str());
    gtk_widget_add_css_class(c->title, "heading");
    gtk_label_set_xalign(GTK_LABEL(c->title), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(c->title), PANGO_ELLIPSIZE_MIDDLE);
    gtk_box_append(GTK_BOX(box), c->title);

    c->spin = gtk_spinner_new();                  // until a magnet's list is here
    gtk_widget_set_size_request(c->spin, 32, 32);
    gtk_widget_set_halign(c->spin, GTK_ALIGN_CENTER);
    gtk_widget_set_vexpand(c->spin, TRUE);
    gtk_spinner_start(GTK_SPINNER(c->spin));
    gtk_box_append(GTK_BOX(box), c->spin);

    GtkListItemFactory *f = gtk_signal_list_item_factory_new();
    g_signal_connect(f, "setup", G_CALLBACK(ch_item_setup), c.get());
    g_signal_connect(f, "bind", G_CALLBACK(ch_item_bind), c.get());
    g_signal_connect(f, "unbind", G_CALLBACK(ch_item_unbind), c.get());
    c->list = gtk_list_view_new(nullptr, f);
    g_signal_connect(c->list, "activate", G_CALLBACK(+[](GtkListView *, guint pos, gpointer p) {   // a double click on a file
        auto *c = static_cast<Chooser *>(p);
        if (pos < c->shown.size() && c->nodes[c->shown[pos]].file >= 0) ch_toggle(c, c->shown[pos]);
    }), c.get());
    GtkEventController *k = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(k, GTK_PHASE_CAPTURE);
    g_signal_connect(k, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint key, guint, GdkModifierType, gpointer p) -> gboolean {
        auto *c = static_cast<Chooser *>(p);
        if (ch_key(c, key)) return TRUE;
        if (key == GDK_KEY_Return || key == GDK_KEY_KP_Enter) {
            if (gtk_widget_is_sensitive(c->ok)) g_signal_emit_by_name(c->ok, "clicked");
            return TRUE;
        }
        return FALSE;
    }), c.get());
    gtk_widget_add_controller(c->list, k);
    c->scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(c->scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_has_frame(GTK_SCROLLED_WINDOW(c->scroll), TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(c->scroll), c->list);
    gtk_widget_set_vexpand(c->scroll, TRUE);
    gtk_widget_set_visible(c->scroll, FALSE);
    gtk_box_append(GTK_BOX(box), c->scroll);

    GtkWidget *line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    c->info = gtk_label_new("Getting the list of files…");
    gtk_label_set_xalign(GTK_LABEL(c->info), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(c->info), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(c->info, TRUE);
    gtk_box_append(GTK_BOX(line), c->info);
    c->all = gtk_button_new_with_label("All");
    c->none = gtk_button_new_with_label("None");
    for (GtkWidget *b : {c->all, c->none}) {
        gtk_widget_set_visible(b, FALSE);
        g_object_set_data(G_OBJECT(b), "want", GINT_TO_POINTER(b == c->all));
        g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer p) {
            auto *c = static_cast<Chooser *>(p);
            for (Node &n : c->nodes) n.want = g_object_get_data(G_OBJECT(b), "want") != nullptr;
            ch_show(c);
        }), c.get());
        gtk_box_append(GTK_BOX(line), b);
    }
    gtk_box_append(GTK_BOX(box), line);

    GtkWidget *row = dlgframe::button_row();
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    g_signal_connect_swapped(cancel, "clicked", G_CALLBACK(gtk_window_close), c->win);
    c->ok = gtk_button_new_with_label("Download all");
    gtk_widget_set_visible(c->ok, c->fresh);
    gtk_widget_add_css_class(c->ok, "suggested-action");
    g_signal_connect(c->ok, "clicked", G_CALLBACK(+[](GtkButton *, gpointer w) {
        Ch c = *static_cast<Ch *>(g_object_get_data(G_OBJECT(w), "chooser"));
        ch_accept(c);
    }), c->win);
    gtk_box_append(GTK_BOX(row), cancel);
    gtk_box_append(GTK_BOX(row), c->ok);
    gtk_widget_set_size_request(box, c->parent ? 420 : 760, c->parent ? 260 : 480);
    gtk_box_append(GTK_BOX(outer), box);
    gtk_box_append(GTK_BOX(outer), row);
    gtk_window_set_child(GTK_WINDOW(c->win), outer);
    g_signal_connect(c->win, "close-request", G_CALLBACK(+[](GtkWindow *w, gpointer) -> gboolean {
        Ch c = *static_cast<Ch *>(g_object_get_data(G_OBJECT(w), "chooser"));
        // Download was pressed and Transmission is being told: it is not cancelled any more
        if (gtk_widget_get_sensitive(GTK_WIDGET(w))) ch_cancel(c);
        return TRUE;
    }), nullptr);
    g_signal_connect(c->win, "destroy", G_CALLBACK(+[](GtkWidget *w, gpointer) {   // with its parent (OpusFM closes)
        Ch c = *static_cast<Ch *>(g_object_get_data(G_OBJECT(w), "chooser"));
        c->win = nullptr;
        c->over = true;
        if (c->timer) g_source_remove(c->timer);
        c->timer = 0;
    }), nullptr);
    gtk_window_present(GTK_WINDOW(c->win));
}

// The files of the torrent as lines: folders first, then files, each in the natural order.
struct Tree {
    std::map<std::string, std::pair<std::string, Tree>> dirs;               // sort key → name, content
    std::multimap<std::string, Node> files;
};

double ch_flatten(const Tree &t, int depth, std::vector<Node> &out) {
    double sum = 0;
    for (const auto &[key, d] : t.dirs) {
        size_t i = out.size();
        Node n;
        n.label = d.first;
        n.depth = depth;
        out.push_back(n);
        double s = ch_flatten(d.second, depth + 1, out);
        out[i].size = s;
        out[i].end = out.size();
        sum += s;
    }
    for (const auto &[key, f] : t.files) {
        out.push_back(f);
        out.back().depth = depth;
        sum += f.size;
    }
    return sum;
}

void ch_fill(const Ch &c, JsonObject *t) {
    JsonArray *files = json_object_get_array_member(t, "files");
    JsonArray *wanted = json_object_has_member(t, "wanted") ? json_object_get_array_member(t, "wanted") : nullptr;
    auto key_of = [](const std::string &s) {
        gchar *k = g_utf8_collate_key_for_filename(s.c_str(), -1);
        std::string r = std::string(k) + '\x01' + s;                          // the same key of two names: both stay
        g_free(k);
        return r;
    };
    Tree root;
    for (guint i = 0; i < json_array_get_length(files); ++i) {
        JsonObject *f = json_array_get_object_element(files, i);
        std::string path = json_object_get_string_member_with_default(f, "name", "?");
        Tree *at = &root;
        size_t s;
        while ((s = path.find('/')) != std::string::npos) {
            std::string dir = path.substr(0, s);
            path.erase(0, s + 1);
            auto &e = at->dirs[key_of(dir)];
            e.first = dir;
            at = &e.second;
        }
        Node n;
        n.label = path;
        n.file = static_cast<int>(i);
        n.size = static_cast<double>(json_object_get_int_member_with_default(f, "length", 0));
        if (wanted && i < json_array_get_length(wanted)) {                    // 0 / 1 or true / false
            JsonNode *w = json_array_get_element(wanted, i);
            n.want = json_node_get_value_type(w) == G_TYPE_BOOLEAN ? json_node_get_boolean(w) : json_node_get_int(w) != 0;
        }
        at->files.emplace(key_of(path), n);
    }
    // the folder of the torrent itself holds everything: without it
    const Tree *top = &root;
    if (root.files.empty() && root.dirs.size() == 1) top = &root.dirs.begin()->second.second;
    ch_flatten(*top, 0, c->nodes);
    c->listed = true;

    if (!c->win) ch_window(c);
    gtk_label_set_text(GTK_LABEL(c->title), c->name.c_str());
    gtk_spinner_stop(GTK_SPINNER(c->spin));
    gtk_widget_set_visible(c->spin, FALSE);
    for (GtkWidget *w : {c->scroll, c->all, c->none, c->ok}) gtk_widget_set_visible(w, TRUE);
    gtk_button_set_label(GTK_BUTTON(c->ok), c->fresh ? "Download" : "Apply");
    ch_seen(c.get(), 0, c->nodes.size(), c->shown);                           // the folders are closed at first
    c->model = gtk_string_list_new(nullptr);                                  // only as long as `shown`: ch_item_bind
    for (size_t i = 0; i < c->shown.size(); ++i) gtk_string_list_append(c->model, "");
    c->sel = gtk_single_selection_new(G_LIST_MODEL(c->model));
    gtk_list_view_set_model(GTK_LIST_VIEW(c->list), GTK_SELECTION_MODEL(c->sel));
    g_object_unref(c->sel);                                                   // the list holds it
    ch_show(c.get());
    gtk_widget_grab_focus(c->list);
}

std::string ch_query(const std::string &hash, bool files) {
    return request("torrent-get", [&](JsonBuilder *b) {
        add_ids(b, hash);
        json_builder_set_member_name(b, "fields");
        json_builder_begin_array(b);
        json_builder_add_string_value(b, "name");
        json_builder_add_string_value(b, "metadataPercentComplete");
        if (files) {
            json_builder_add_string_value(b, "files");
            json_builder_add_string_value(b, "wanted");
        }
        json_builder_end_array(b);
    });
}

JsonObject *ch_torrent(JsonObject *args) {
    JsonArray *a = args && json_object_has_member(args, "torrents") ? json_object_get_array_member(args, "torrents") : nullptr;
    return a && json_array_get_length(a) ? json_array_get_object_element(a, 0) : nullptr;
}

// The list of files → the window (a single file just added: nothing to choose, it starts).
void ch_files(const Ch &c) {
    rpc(ch_query(c->hash, true), [c](JsonObject *args, const std::string &problem) {
        if (c->over) return;
        if (!problem.empty()) { ch_finish(c, false, problem); return; }   // never start it without the choice
        JsonObject *t = ch_torrent(args);
        JsonArray *files = t && json_object_has_member(t, "files") ? json_object_get_array_member(t, "files") : nullptr;
        guint n = files ? json_array_get_length(files) : 0;
        if (t) c->name = json_object_get_string_member_with_default(t, "name", c->name.c_str());
        if (!c->fresh && n == 0) {
            ch_finish(c, false, "The list of files is not known yet (a magnet link still looking for it).");
            return;
        }
        if (c->fresh && n <= 1) {
            ch_close(c);
            rpc(simple("torrent-start", c->hash), [c](JsonObject *, const std::string &p) { ch_finish(c, p.empty(), p.empty() ? ch_added(c) : p); });
            return;
        }
        ch_fill(c, t);
    });
}

// A magnet: until its list of files is here; then it stops and waits for the choice.
gboolean ch_poll(gpointer p) {
    Ch c = *static_cast<Ch *>(p);
    rpc(ch_query(c->hash, false), [c](JsonObject *args, const std::string &problem) {
        if (c->over || !c->timer) return;         // decided, or an earlier answer has gone on
        JsonObject *t = ch_torrent(args);
        if (!t) {
            if (problem.empty()) ch_finish(c, true, "");      // removed meanwhile
            return;                               // no answer: again in a moment
        }
        double done = json_object_get_double_member_with_default(t, "metadataPercentComplete", 0.0);
        std::string name = json_object_get_string_member_with_default(t, "name", "");
        if (!name.empty() && c->win) gtk_label_set_text(GTK_LABEL(c->title), name.c_str());
        if (done < 1.0) return;
        g_source_remove(c->timer);
        c->timer = 0;
        rpc(simple("torrent-stop", c->hash), [c](JsonObject *, const std::string &) { if (!c->over) ch_files(c); });
    });
    return G_SOURCE_CONTINUE;
}

// `body` = torrent-add (add_body). done(ok, what happened; "" = nothing to say, e.g. cancelled).
void add_chosen(GtkWindow *parent, const std::string &body, bool magnet, AddDone done) {
    Ch c = std::make_shared<Chooser>();
    c->parent = parent ? GTK_WINDOW(g_object_ref(parent)) : nullptr;
    c->magnet = magnet;
    c->done = std::move(done);
    rpc(body, [c](JsonObject *a, const std::string &problem) {
        if (!problem.empty()) { ch_finish(c, false, problem); return; }
        std::string said = added_message(a, &c->hash, &c->name);
        if (c->hash.empty()) { ch_finish(c, true, said); return; }       // there already
        if (!c->magnet) { ch_files(c); return; }
        ch_window(c);
        c->timer = g_timeout_add_full(G_PRIORITY_DEFAULT, 500, ch_poll, new Ch(c), +[](gpointer p) { delete static_cast<Ch *>(p); });
    });
}

}  // namespace

// Choose files… (the menu): another choice for a torrent that is there already.
void choose_files(GtkWindow *parent, const std::string &hash) {
    Ch c = std::make_shared<Chooser>();
    c->parent = parent ? GTK_WINDOW(g_object_ref(parent)) : nullptr;
    c->hash = hash;
    c->fresh = false;
    c->done = [parent](bool ok, const std::string &msg) { if (!ok) fileops::show_message(parent, "Torrents", msg); };
    ch_files(c);
}

void add_files(FilePanel *, const std::vector<std::string> &paths, GtkWindow *parent) {
    auto todo = std::make_shared<std::vector<std::string>>();
    for (const auto &p : paths)
        if ((g_str_has_suffix(p.c_str(), ".torrent") || g_str_has_suffix(p.c_str(), ".TORRENT")) &&
            g_file_test(p.c_str(), G_FILE_TEST_IS_REGULAR)) todo->push_back(p);
    size_t skipped = paths.size() - todo->size();
    if (skipped)
        fileops::show_message(parent, "Torrents", std::to_string(skipped) + " file(s) skipped: only .torrent files can be added.");
    // one after another: each has its own window with its files
    struct Step {
        static void run(std::shared_ptr<std::vector<std::string>> todo, size_t i, GtkWindow *parent) {
            if (i >= todo->size()) return;
            add_chosen(parent, link_body((*todo)[i], true), false, [todo, i, parent](bool ok, const std::string &msg) {
                if (!ok) fileops::show_message(parent, "Torrent not added", msg);
                run(todo, i + 1, parent);
            });
        }
    };
    Step::run(todo, 0, parent);
}

void add_link(const std::string &link, GtkWindow *parent, std::function<void(bool, const std::string &)> done) {
    add_chosen(parent, link_body(link, true), g_str_has_prefix(link.c_str(), "magnet:"), std::move(done));
}

bool add_link_sync(const std::string &link, std::string *msg) {
    std::string body = link_body(link, false);
    SoupMessage *m = nullptr;
    GBytes *reply = nullptr;
    GError *err = nullptr;
    auto ask = [&] {
        m = new_message(body);
        if (m) reply = soup_session_send_and_read(session(), m, nullptr, &err);
        return m != nullptr;
    };
    auto drop = [&] {
        g_clear_error(&err);
        g_clear_pointer(&reply, g_bytes_unref);
        g_clear_object(&m);
    };
    if (!ask()) { *msg = problem_text(kBadAddress); return false; }
    if (!err && new_session(m)) {                        // the session id first, then the same again
        drop();
        ask();
    }
    JsonParser *parser = json_parser_new();
    JsonObject *args = read_answer(m, reply, err, parser, msg);
    bool ok = msg->empty();
    std::string hash, name;
    if (ok) *msg = added_message(args, &hash, &name);
    g_object_unref(parser);
    drop();
    return ok;
}

// Fit Columns on a Torrents tab: every column as wide as its longest text (or its title with the sort arrow).
bool fit_columns(FilePanel *tab) {
    GtkWidget *root = tab ? tab->chat_widget() : nullptr;
    auto *v = root ? static_cast<View *>(g_object_get_data(G_OBJECT(root), "torrent-view")) : nullptr;
    if (!v) return false;
    auto text_w = [](GtkWidget *w, const char *text) {
        PangoLayout *l = gtk_widget_create_pango_layout(w, text);
        int pw = 0, ph = 0;
        pango_layout_get_pixel_size(l, &pw, &ph);
        g_object_unref(l);
        return pw;
    };
    for (int i = 1; i < kColumnCount; ++i) {
        int w = 0;
        for (auto &[id, r] : v->rows)
            if (r.cells[i]) w = std::max(w, text_w(r.cells[i], gtk_label_get_text(GTK_LABEL(r.cells[i]))));
        // the widest text it can get, and the title (bold in the header) with its sort arrow
        GtkWidget *ref = v->list;                  // measured in the font of the cells (Settings → Fonts)
        if (!v->rows.empty() && v->rows.begin()->second.cells[i]) ref = v->rows.begin()->second.cells[i];
        if (kColumns[i].longest) w = std::max(w, text_w(ref, kColumns[i].longest));
        w = std::max(w, text_w(v->list, kColumns[i].title) * 11 / 10 + 20);
        g_col_w[i] = std::max(40, w + kCellStart + kCellEnd + 4);
    }
    apply_widths();
    save_widths();
    return true;
}

// Columns: reset on a Torrents tab: the default widths.
bool reset_columns(FilePanel *tab) {
    GtkWidget *root = tab ? tab->chat_widget() : nullptr;
    auto *v = root ? static_cast<View *>(g_object_get_data(G_OBJECT(root), "torrent-view")) : nullptr;
    if (!v) return false;
    for (int &w : g_col_w) w = 0;
    apply_widths();
    save_widths();
    return true;
}

void set_progress(const std::string &mode) {
    g_progress = mode == "1" ? 1 : mode == "none" ? 2 : 0;
    bool on = g_progress != 0;
    for (View *v : g_views)
        for (auto &[id, r] : v->rows) {
            if (r.bar) gtk_widget_set_visible(r.bar, g_progress == 0);
            if (r.pie) gtk_widget_set_visible(r.pie, g_progress == 1);
            if (GtkWidget *box = r.bar ? gtk_widget_get_parent(r.bar) : nullptr) {
                if (on) gtk_widget_add_css_class(box, "compact");
                else gtk_widget_remove_css_class(box, "compact");
            }
        }
}

#endif  // HAVE_TORRENT

}  // namespace torrentpane
