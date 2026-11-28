// torrentpane – see torrentpane.hh. Transmission RPC: POST JSON to the address, the daemon answers 409 with
// X-Transmission-Session-Id first; the request is then sent again with that header.
#include "torrentpane.hh"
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
#include <set>

namespace torrentpane {

namespace {
std::string g_url = "http://localhost:9091/transmission/rpc";
std::string g_user;
std::string g_pass;
std::function<void(FilePanel *, const std::string &)> g_open_dir;
std::function<void()> g_reconnect;
std::string g_sort = "name";                       // the order of the list (set_sort)
bool g_compact = false;                            // no progress bars (set_compact)
std::function<void(const std::string &)> g_sort_save;
}  // namespace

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
void add_link(const std::string &, std::function<void(bool, const std::string &)> done) {
    if (done) done(false, "This OpusFM was built without torrents (USE flag \"torrent\").");
}
bool add_link_sync(const std::string &, std::string *msg) {
    if (msg) *msg = "This OpusFM was built without torrents (USE flag \"torrent\").";
    return false;
}

void set_compact(bool on) { g_compact = on; }
#else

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

struct Row {
    GtkWidget *row = nullptr, *name = nullptr, *info = nullptr, *bar = nullptr;
    std::string dir, title;
    int status = 0;
    int64_t id = 0;                               // the order of adding (Transmission numbers them)
    double pct = 0, speed = 0, size = 0;          // for sorting
    std::string key;                              // the name as a sort key (natural order, case ignored)
};

struct View {
    FilePanel *panel = nullptr;
    GtkWidget *root = nullptr, *list = nullptr, *title = nullptr, *state = nullptr, *scroll = nullptr;
    std::map<int64_t, Row> rows;
    double keep_scroll = -1;                  // where the list was before an update (put back after the layout)
    guint timer = 0;
    int pending = 0;                          // requests on the way (the View lives until they come back)
    bool dead = false;                        // the tab is gone
};

void release(View *v) {
    if (v->dead && v->pending == 0) delete v;
}

void show_problem(View *v, const std::string &what) {
    gtk_label_set_text(GTK_LABEL(v->state), ("Transmission at " + g_url + ": " + what).c_str());
    gtk_widget_set_visible(v->state, TRUE);
    gtk_label_set_text(GTK_LABEL(v->title), "Torrents  ·  not connected");
}

using Done = std::function<void(View *, JsonObject *args, const std::string &result)>;

struct Req {
    View *v;
    std::string body;
    Done done;
    SoupMessage *msg = nullptr;
    bool retried = false;
};

void send(Req *r);

void finish(Req *r) {
    View *v = r->v;
    --v->pending;
    if (r->msg) g_object_unref(r->msg);
    delete r;
    release(v);
}

void on_reply(GObject *src, GAsyncResult *res, gpointer p) {
    auto *r = static_cast<Req *>(p);
    View *v = r->v;
    GError *err = nullptr;
    GBytes *b = soup_session_send_and_read_finish(SOUP_SESSION(src), res, &err);
    guint status = soup_message_get_status(r->msg);
    if (!err && status == 409 && !r->retried) {          // first contact (or a new session): again with the id
        const char *id = soup_message_headers_get_one(soup_message_get_response_headers(r->msg), "X-Transmission-Session-Id");
        if (id) g_session_id = id;
        if (b) g_bytes_unref(b);
        g_object_unref(r->msg);
        r->msg = nullptr;
        r->retried = true;
        send(r);
        return;
    }
    std::string problem;
    std::string result;
    JsonParser *parser = nullptr;
    JsonObject *args = nullptr;
    if (err) {
        problem = err->message;
        g_error_free(err);
    } else if (status == 401) {
        problem = "wrong user or password (401)";
        static gint64 last = 0;                         // the keyring may be open now: read the password again
        gint64 now = g_get_monotonic_time();
        if (g_reconnect && now - last > 10 * G_USEC_PER_SEC) {
            last = now;
            g_reconnect();
        }
    } else if (status == 403) {
        problem = "this computer is not allowed (403: rpc-whitelist of the daemon)";
    } else if (status != 200) {
        problem = "HTTP " + std::to_string(status);
    } else if (b) {
        parser = json_parser_new();
        gsize len = 0;
        const char *data = static_cast<const char *>(g_bytes_get_data(b, &len));
        GError *je = nullptr;
        if (json_parser_load_from_data(parser, data, static_cast<gssize>(len), &je)) {
            JsonNode *root = json_parser_get_root(parser);
            if (root && JSON_NODE_HOLDS_OBJECT(root)) {
                JsonObject *o = json_node_get_object(root);
                result = json_object_get_string_member_with_default(o, "result", "");
                if (json_object_has_member(o, "arguments")) args = json_object_get_object_member(o, "arguments");
            }
        } else {
            problem = "not an answer of Transmission";
            if (je) g_error_free(je);
        }
    }
    if (b) g_bytes_unref(b);
    if (!v->dead) {
        if (!problem.empty()) show_problem(v, problem);
        else if (result != "success") show_problem(v, result.empty() ? "no result" : result);
        else if (r->done) r->done(v, args, result);
    }
    if (parser) g_object_unref(parser);
    finish(r);
}

void send(Req *r) {
    r->msg = soup_message_new("POST", g_url.c_str());
    if (!r->msg) {
        if (!r->v->dead) show_problem(r->v, "not a valid address (Settings → Services)");
        finish(r);
        return;
    }
    SoupMessageHeaders *h = soup_message_get_request_headers(r->msg);
    if (!g_session_id.empty()) soup_message_headers_replace(h, "X-Transmission-Session-Id", g_session_id.c_str());
    if (!g_user.empty() || !g_pass.empty()) {
        std::string up = g_user + ":" + g_pass;
        gchar *b64 = g_base64_encode(reinterpret_cast<const guchar *>(up.data()), up.size());
        std::string auth = std::string("Basic ") + b64;
        g_free(b64);
        soup_message_headers_replace(h, "Authorization", auth.c_str());
    }
    GBytes *body = g_bytes_new(r->body.data(), r->body.size());
    soup_message_set_request_body_from_bytes(r->msg, "application/json", body);
    g_bytes_unref(body);
    soup_session_send_and_read_async(session(), r->msg, G_PRIORITY_DEFAULT, nullptr, on_reply, r);
}

void call(View *v, const std::string &body, Done done) {
    ++v->pending;
    auto *r = new Req{v, body, std::move(done)};
    send(r);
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

void refresh(View *v);

// The order of the rows (Sort in the head): by name A → Z, added (newest first), progress, speed, size (more first).
int row_order(GtkListBoxRow *ra, GtkListBoxRow *rb, gpointer) {
    auto *a = static_cast<const Row *>(g_object_get_data(G_OBJECT(ra), "trow"));
    auto *b = static_cast<const Row *>(g_object_get_data(G_OBJECT(rb), "trow"));
    if (!a || !b) return 0;
    auto by_name = [&] { return a->key < b->key ? -1 : a->key > b->key ? 1 : 0; };
    auto more_first = [&](double x, double y) { return x > y ? -1 : x < y ? 1 : by_name(); };
    if (g_sort == "added") return a->id > b->id ? -1 : a->id < b->id ? 1 : 0;
    if (g_sort == "progress") return more_first(a->pct, b->pct);
    if (g_sort == "speed") return more_first(a->speed, b->speed);
    if (g_sort == "size") return more_first(a->size, b->size);
    return by_name();
}

const char *const kSortNames[] = {"Name", "Added", "Progress", "Speed", "Size", nullptr};
const char *const kSortIds[] = {"name", "added", "progress", "speed", "size"};

void make_row(View *v, Row &r, int64_t id) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_add_css_class(box, "torrent-row");
    GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    r.name = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(r.name), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(r.name), PANGO_ELLIPSIZE_MIDDLE);
    gtk_widget_set_hexpand(r.name, TRUE);
    gtk_widget_add_css_class(r.name, "torrent-name");
    r.info = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(r.info), 1.0f);
    gtk_widget_add_css_class(r.info, "dim-label");
    gtk_box_append(GTK_BOX(top), r.name);
    gtk_box_append(GTK_BOX(top), r.info);
    r.bar = gtk_progress_bar_new();
    gtk_widget_set_visible(r.bar, !g_compact);
    if (g_compact) gtk_widget_add_css_class(box, "compact");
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
        r.status = static_cast<int>(json_object_get_int_member_with_default(t, "status", 0));
        double pct = json_object_get_double_member_with_default(t, "percentDone", 0.0);
        double rd = static_cast<double>(json_object_get_int_member_with_default(t, "rateDownload", 0));
        double ru = static_cast<double>(json_object_get_int_member_with_default(t, "rateUpload", 0));
        double size = static_cast<double>(json_object_get_int_member_with_default(t, "sizeWhenDone", 0));
        int64_t eta = json_object_get_int_member_with_default(t, "eta", -1);
        int64_t error = json_object_get_int_member_with_default(t, "error", 0);
        down += rd;
        up += ru;
        r.pct = pct;
        r.speed = rd + ru;
        r.size = size;

        gtk_label_set_text(GTK_LABEL(r.name), r.title.c_str());
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(r.bar), pct < 0 ? 0 : pct > 1 ? 1 : pct);
        stripes::set(r.bar, r.status == 4 && pct < 1.0 && !error);   // moving only while it downloads
        std::string info = std::to_string(static_cast<int>(pct * 100)) + " % of " + size_text(size);
        if (rd > 0) info += "  ·  ↓ " + size_text(rd) + "/s";
        if (ru > 0) info += "  ·  ↑ " + size_text(ru) + "/s";
        if (r.status == 4 && eta >= 0) info += "  ·  " + eta_text(eta);
        info += "  ·  ";
        info += error ? "Error: " + std::string(json_object_get_string_member_with_default(t, "errorString", "")) : status_text(r.status);
        gtk_label_set_text(GTK_LABEL(r.info), info.c_str());
        gtk_widget_set_tooltip_text(r.row, (r.dir + "/" + r.title).c_str());
        if (r.status == 0) gtk_widget_add_css_class(r.row, "torrent-paused");
        else gtk_widget_remove_css_class(r.row, "torrent-paused");
        if (error) gtk_widget_add_css_class(r.info, "error");
        else gtk_widget_remove_css_class(r.info, "error");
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
    gtk_adjustment_set_value(adj, was);
    if (v->keep_scroll < 0) {                   // once more after the layout
        v->keep_scroll = was;
        ++v->pending;
        g_idle_add_full(G_PRIORITY_LOW, put_scroll_back, v, nullptr);
    }
    gtk_widget_set_visible(v->state, FALSE);
    std::string title = "Torrents  ·  " + std::to_string(n);
    title += "  ·  ↓ " + size_text(down) + "/s  ↑ " + size_text(up) + "/s";
    gtk_label_set_text(GTK_LABEL(v->title), title.c_str());
}

void refresh(View *v) {
    if (v->dead) return;
    static const std::string body = request("torrent-get", [](JsonBuilder *b) {
        json_builder_set_member_name(b, "fields");
        json_builder_begin_array(b);
        for (const char *f : {"id", "name", "status", "percentDone", "rateDownload", "rateUpload", "eta",
                              "sizeWhenDone", "downloadDir", "error", "errorString"})
            json_builder_add_string_value(b, f);
        json_builder_end_array(b);
    });
    call(v, body, [](View *w, JsonObject *args, const std::string &) { update(w, args); });
}

gboolean on_tick(gpointer p) {
    auto *v = static_cast<View *>(p);
    if (v->pending == 0) refresh(v);           // never two on the way
    return G_SOURCE_CONTINUE;
}

std::vector<int64_t> selected_ids(View *v) {
    std::vector<int64_t> ids;
    GList *sel = gtk_list_box_get_selected_rows(GTK_LIST_BOX(v->list));
    for (GList *l = sel; l; l = l->next) ids.push_back(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(l->data), "tid")));
    g_list_free(sel);
    return ids;
}

// torrent-start / torrent-stop / torrent-remove on the selected torrents.
void act(View *v, const char *method, const std::vector<int64_t> &ids, bool with_data = false) {
    if (ids.empty()) return;
    std::string body = request(method, [&](JsonBuilder *b) {
        json_builder_set_member_name(b, "ids");
        json_builder_begin_array(b);
        for (int64_t id : ids) json_builder_add_int_value(b, id);
        json_builder_end_array(b);
        if (with_data) {
            json_builder_set_member_name(b, "delete-local-data");
            json_builder_add_boolean_value(b, TRUE);
        }
    });
    call(v, body, [](View *w, JsonObject *, const std::string &) { refresh(w); });
}

void toggle_pause(View *v) {
    std::vector<int64_t> start;
    std::vector<int64_t> stop;
    for (int64_t id : selected_ids(v)) {
        auto it = v->rows.find(id);
        if (it == v->rows.end()) continue;
        (it->second.status == 0 ? start : stop).push_back(id);
    }
    act(v, "torrent-start", start);
    act(v, "torrent-stop", stop);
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
                     if (!v->dead && answer == 1) act(v, "torrent-remove", ids);
                     if (!v->dead && answer == 2) act(v, "torrent-remove", ids, true);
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

void ask_magnet(View *v, const std::string &initial);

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
        if (v->dead) { --v->pending; release(v); return; }
        ask_magnet(v, link ? s : "");
    }, v);
}

void ask_magnet(View *v, const std::string &initial) {
    fileops::prompt_text(v->panel->window(), "Add torrent", "Magnet link or address of a .torrent file:", initial.c_str(),
                         [v](const std::string &link) {
                             if (!v->dead && !link.empty()) {
                                 std::string body = request("torrent-add", [&](JsonBuilder *b) {
                                     json_builder_set_member_name(b, "filename");
                                     json_builder_add_string_value(b, link.c_str());
                                 });
                                 call(v, body, [](View *w, JsonObject *, const std::string &) { refresh(w); });
                             }
                             --v->pending;
                             release(v);
                         });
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
void on_btn_start(GtkButton *, gpointer p) { act(static_cast<View *>(p), "torrent-start", selected_ids(static_cast<View *>(p))); }
void on_btn_stop(GtkButton *, gpointer p) { act(static_cast<View *>(p), "torrent-stop", selected_ids(static_cast<View *>(p))); }
void on_btn_remove(GtkButton *, gpointer p) { ask_remove(static_cast<View *>(p)); }
void on_btn_folder(GtkButton *, gpointer p) { static_cast<View *>(p)->panel->close_chat(); }
void on_row_activated(GtkListBox *, GtkListBoxRow *, gpointer p) { open_selected(static_cast<View *>(p)); }

std::set<View *> g_views;                          // the open tabs (set_compact switches them at once)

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
            ".torrent-head { padding: 6px 10px; border-bottom: 1px solid alpha(currentColor, 0.15); }"
            ".torrent-head .title { font-weight: 700; }"
            ".torrent-row { padding: 6px 10px; }"
            ".torrent-row.compact { padding: 8px 10px; }"     /* one line: about as high as a row of the lister */
            ".torrent-paused .torrent-name { opacity: 0.6; }"
            ".torrent-state { padding: 10px; }");
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(cp);
    }
    auto *v = new View;
    v->panel = panel;
    v->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    g_views.insert(v);

    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_add_css_class(head, "torrent-head");
    v->title = gtk_label_new("Torrents");
    gtk_widget_add_css_class(v->title, "title");
    gtk_label_set_xalign(GTK_LABEL(v->title), 0.0f);
    gtk_widget_set_hexpand(v->title, TRUE);
    gtk_box_append(GTK_BOX(head), v->title);
    GtkWidget *hint = gtk_label_new("Space pauses · Delete removes · Enter shows the files · F5 of .torrent files adds them");
    gtk_widget_add_css_class(hint, "dim-label");
    gtk_label_set_ellipsize(GTK_LABEL(hint), PANGO_ELLIPSIZE_END);
    gtk_box_append(GTK_BOX(head), hint);
    {   // Sort
        GtkWidget *sort = gtk_drop_down_new_from_strings(kSortNames);
        for (guint i = 0; i < G_N_ELEMENTS(kSortIds); ++i)
            if (g_sort == kSortIds[i]) gtk_drop_down_set_selected(GTK_DROP_DOWN(sort), i);
        gtk_widget_add_css_class(sort, "flat");
        gtk_widget_set_focusable(sort, FALSE);
        gtk_widget_set_valign(sort, GTK_ALIGN_CENTER);
        gtk_widget_set_tooltip_text(sort, "The order of the torrents");
        g_signal_connect(sort, "notify::selected", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer p) {
            guint i = gtk_drop_down_get_selected(GTK_DROP_DOWN(o));
            g_sort = i < G_N_ELEMENTS(kSortIds) ? kSortIds[i] : "name";
            if (g_sort_save) g_sort_save(g_sort);
            gtk_list_box_invalidate_sort(GTK_LIST_BOX(static_cast<View *>(p)->list));
        }), v);
        gtk_box_append(GTK_BOX(head), sort);
    }
    gtk_box_append(GTK_BOX(head), head_button("opusfm-refresh-symbolic", "Connect again (reads the address and the password again)", G_CALLBACK(on_btn_reload), v));
    gtk_box_append(GTK_BOX(head), head_button("opusfm-add-symbolic", "Add a magnet link", G_CALLBACK(on_btn_add), v));
    gtk_box_append(GTK_BOX(head), head_button("opusfm-play-symbolic", "Resume (Space)", G_CALLBACK(on_btn_start), v));
    gtk_box_append(GTK_BOX(head), head_button("opusfm-pause-symbolic", "Pause (Space)", G_CALLBACK(on_btn_stop), v));
    gtk_box_append(GTK_BOX(head), head_button("opusfm-trash-symbolic", "Remove (Delete)", G_CALLBACK(on_btn_remove), v));
    gtk_box_append(GTK_BOX(head), head_button("opusfm-folder-symbolic", "Close: this tab shows a folder again", G_CALLBACK(on_btn_folder), v));
    gtk_box_append(GTK_BOX(v->root), head);

    v->state = gtk_label_new("");
    gtk_widget_add_css_class(v->state, "torrent-state");
    gtk_widget_add_css_class(v->state, "error");
    gtk_label_set_wrap(GTK_LABEL(v->state), TRUE);
    gtk_label_set_xalign(GTK_LABEL(v->state), 0.0f);
    gtk_widget_set_visible(v->state, FALSE);
    gtk_box_append(GTK_BOX(v->root), v->state);

    v->list = gtk_list_box_new();
    gtk_list_box_set_sort_func(GTK_LIST_BOX(v->list), row_order, nullptr, nullptr);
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
    gtk_box_append(GTK_BOX(v->root), sw);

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

void add_files(FilePanel *tab, const std::vector<std::string> &paths, GtkWindow *parent) {
    GtkWidget *root = tab->chat_widget();
    auto *v = root ? static_cast<View *>(g_object_get_data(G_OBJECT(root), "torrent-view")) : nullptr;
    if (!v) return;
    int skipped = 0;
    for (const auto &p : paths) {
        gchar *data = nullptr;
        gsize len = 0;
        bool is_torrent = g_str_has_suffix(p.c_str(), ".torrent") || g_str_has_suffix(p.c_str(), ".TORRENT");
        if (!is_torrent || !g_file_get_contents(p.c_str(), &data, &len, nullptr)) {
            ++skipped;
            continue;
        }
        gchar *b64 = g_base64_encode(reinterpret_cast<const guchar *>(data), len);
        g_free(data);
        std::string meta = b64;
        g_free(b64);
        std::string body = request("torrent-add", [&](JsonBuilder *b) {
            json_builder_set_member_name(b, "metainfo");
            json_builder_add_string_value(b, meta.c_str());
        });
        call(v, body, [](View *w, JsonObject *, const std::string &) { refresh(w); });
    }
    if (skipped)
        fileops::show_message(parent, "Torrents", std::to_string(skipped) + " file(s) skipped: only .torrent files can be added.");
}

// ---- a link without a tab

namespace {

SoupMessage *link_message(const std::string &body) {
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

std::string link_body(const std::string &link) {
    return request("torrent-add", [&](JsonBuilder *b) {
        json_builder_set_member_name(b, "filename");
        json_builder_add_string_value(b, link.c_str());
    });
}

// The answer of torrent-add: ok + "Added: name" / "Already there: name", or why not.
bool link_result(guint code, GBytes *reply, std::string *msg) {
    if (code == 401) { *msg = "Transmission refused the password (Settings → Services)."; return false; }
    if (code != 200 || !reply) { *msg = "Transmission did not answer (is it running? Settings → Services)."; return false; }
    JsonParser *p = json_parser_new();
    bool ok = false;
    gsize n = 0;
    const char *data = static_cast<const char *>(g_bytes_get_data(reply, &n));
    if (json_parser_load_from_data(p, data, static_cast<gssize>(n), nullptr)) {
        JsonObject *o = json_node_get_object(json_parser_get_root(p));
        const char *res = o && json_object_has_member(o, "result") ? json_object_get_string_member(o, "result") : nullptr;
        if (res && g_strcmp0(res, "success") == 0) {
            ok = true;
            JsonObject *a = json_object_has_member(o, "arguments") ? json_object_get_object_member(o, "arguments") : nullptr;
            const char *key = a && json_object_has_member(a, "torrent-added") ? "torrent-added"
                            : a && json_object_has_member(a, "torrent-duplicate") ? "torrent-duplicate" : nullptr;
            std::string name;
            if (key) {
                JsonObject *t = json_object_get_object_member(a, key);
                if (t && json_object_has_member(t, "name")) name = json_object_get_string_member(t, "name");
            }
            *msg = std::string(key && g_str_equal(key, "torrent-duplicate") ? "Already in Transmission" : "Added to Transmission") +
                   (name.empty() ? "." : ": " + name);
        } else {
            *msg = std::string("Transmission: ") + (res ? res : "no answer");
        }
    } else {
        *msg = "Transmission gave an answer that is not JSON.";
    }
    g_object_unref(p);
    return ok;
}

struct LinkReq {
    std::string body;
    std::function<void(bool, const std::string &)> done;
    SoupMessage *msg = nullptr;
    bool retried = false;
};

void link_send(LinkReq *r);

void link_reply(GObject *src, GAsyncResult *res, gpointer p) {
    auto *r = static_cast<LinkReq *>(p);
    GBytes *reply = soup_session_send_and_read_finish(SOUP_SESSION(src), res, nullptr);
    guint code = soup_message_get_status(r->msg);
    if (code == 409 && !r->retried) {                     // the session id first, then the same again
        const char *id = soup_message_headers_get_one(soup_message_get_response_headers(r->msg), "X-Transmission-Session-Id");
        if (id) g_session_id = id;
        if (reply) g_bytes_unref(reply);
        g_object_unref(r->msg);
        r->retried = true;
        link_send(r);
        return;
    }
    std::string m;
    bool ok = link_result(code, reply, &m);
    if (reply) g_bytes_unref(reply);
    g_object_unref(r->msg);
    if (r->done) r->done(ok, m);
    delete r;
}

void link_send(LinkReq *r) {
    r->msg = link_message(r->body);
    if (!r->msg) {
        if (r->done) r->done(false, "Not a valid address of Transmission (Settings → Services).");
        delete r;
        return;
    }
    soup_session_send_and_read_async(session(), r->msg, G_PRIORITY_DEFAULT, nullptr, link_reply, r);
}

}  // namespace

void add_link(const std::string &link, std::function<void(bool, const std::string &)> done) {
    link_send(new LinkReq{link_body(link), std::move(done)});
}

bool add_link_sync(const std::string &link, std::string *msg) {
    std::string body = link_body(link);
    for (int attempt = 0; attempt < 2; ++attempt) {
        SoupMessage *m = link_message(body);
        if (!m) { *msg = "Not a valid address of Transmission (Settings → Services)."; return false; }
        GBytes *reply = soup_session_send_and_read(session(), m, nullptr, nullptr);
        guint code = soup_message_get_status(m);
        if (code == 409 && attempt == 0) {
            const char *id = soup_message_headers_get_one(soup_message_get_response_headers(m), "X-Transmission-Session-Id");
            if (id) g_session_id = id;
            if (reply) g_bytes_unref(reply);
            g_object_unref(m);
            continue;
        }
        bool ok = link_result(code, reply, msg);
        if (reply) g_bytes_unref(reply);
        g_object_unref(m);
        return ok;
    }
    *msg = "Transmission did not accept the session.";
    return false;
}

void set_compact(bool on) {
    g_compact = on;
    for (View *v : g_views)
        for (auto &[id, r] : v->rows) {
            if (r.bar) gtk_widget_set_visible(r.bar, !on);
            if (GtkWidget *box = r.bar ? gtk_widget_get_parent(r.bar) : nullptr) {
                if (on) gtk_widget_add_css_class(box, "compact");
                else gtk_widget_remove_css_class(box, "compact");
            }
        }
}

#endif  // HAVE_TORRENT

}  // namespace torrentpane
