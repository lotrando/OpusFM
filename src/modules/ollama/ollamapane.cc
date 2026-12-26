// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "ollamapane.hh"

#include "agenttools.hh"

#include "claudepane.hh"       // dictation: the Whisper model and language of Settings → Services → Speech
#include "emojibtn.hh"
#include "filepanel.hh"
#include "listen.hh"
#include "mdview.hh"
#include "thumbs.hh"

#include <glib/gstdio.h>

#include <algorithm>
#include <cstring>

#ifdef HAVE_OLLAMA
#include <json-glib/json-glib.h>
#include <libsoup/soup.h>
#endif

namespace ollamapane {

namespace {
struct Model { std::string name, params, quant; gint64 size = 0; };

// A server of a tab: Ollama (its own API) or Radiance (the OpenAI API), each with its settings and its models.
struct Server {
    const char *name, *prefix, *def_url;
    bool openai;
    std::string url, model, key;                   // "" = def_url / the first model / no key
    std::vector<Model> models;
    bool known = false;                            // the models were read at least once
};
Server g_srv[2] = {{"Ollama", "@ollama", "http://127.0.0.1:11434", false, "", "", "", {}, false},
                   {"Radiance", "@radiance", "http://127.0.0.1:8000", true, "", "", "", {}, false}};
std::function<void(Kind, const std::string &)> g_save;

Server &srv(Kind k) { return g_srv[k == Kind::Radiance ? 1 : 0]; }
[[maybe_unused]] Kind kind_of(const Server *s) { return s == &g_srv[1] ? Kind::Radiance : Kind::Ollama; }
std::string addr(const Server *s) { return s->url.empty() ? std::string(s->def_url) : s->url; }
Server *server_of(const std::string &pk) {
    for (auto &s : g_srv) {
        std::string p = s.prefix;
        if (pk == p || pk.rfind(p + ":", 0) == 0) return &s;
    }
    return nullptr;
}
}  // namespace

void set_config(Kind k, const std::string &u, const std::string &model, const std::string &key) {
    Server &s = srv(k);
    s.url = u;
    while (!s.url.empty() && (s.url.back() == '/' || s.url.back() == ' ')) s.url.pop_back();
    if (s.openai && s.url.size() > 3 && s.url.compare(s.url.size() - 3, 3, "/v1") == 0) s.url.resize(s.url.size() - 3);
    s.model = model;
    s.key = key;
}

std::string url(Kind k) { return addr(&srv(k)); }
void on_choice(std::function<void(Kind, const std::string &)> save) { g_save = std::move(save); }
bool is_ollama(const std::string &pk) { return server_of(pk) != nullptr; }
std::string pk_for(const std::string &dir, Kind k) { return std::string(srv(k).prefix) + ":" + dir; }

#ifndef HAVE_OLLAMA

bool available() { return false; }
GtkWidget *create(FilePanel *, const std::string &) { return nullptr; }
void add_files(FilePanel *, const std::vector<std::string> &, GtkWindow *) {}
void check(Kind, std::function<void(const std::string &, const std::string &)> done) {
    if (done) done("", "This OpusFM was built without Ollama and Radiance (USE flag \"ollama\").");
}

#else  // HAVE_OLLAMA

bool available() { return true; }

namespace {

constexpr gsize kMaxText = 256 * 1024;             // a text file bigger than this is not put into a message
constexpr gsize kMaxPicture = 20 * 1024 * 1024;

SoupSession *session() {
    static SoupSession *s = nullptr;
    if (!s) {
        s = soup_session_new();
        soup_session_set_timeout(s, 0);            // a big model may load for a minute before its first word
    }
    return s;
}

// A request to the server of a tab; the API key (Radiance) as "Authorization: Bearer". nullptr: not an address.
SoupMessage *request(const Server *s, const char *method, const char *path) {
    SoupMessage *m = soup_message_new(method, (addr(s) + path).c_str());
    if (m && !s->key.empty())
        soup_message_headers_replace(soup_message_get_request_headers(m), "Authorization", ("Bearer " + s->key).c_str());
    return m;
}

const char *jstr(JsonObject *o, const char *k) {
    if (!o || !json_object_has_member(o, k)) return nullptr;
    JsonNode *n = json_object_get_member(o, k);
    return JSON_NODE_HOLDS_VALUE(n) && json_node_get_value_type(n) == G_TYPE_STRING ? json_node_get_string(n) : nullptr;
}

gint64 jint(JsonObject *o, const char *k) {
    if (!o || !json_object_has_member(o, k)) return 0;
    JsonNode *n = json_object_get_member(o, k);
    return JSON_NODE_HOLDS_VALUE(n) ? json_node_get_int(n) : 0;
}

JsonObject *jobj(JsonObject *o, const char *k) {
    if (!o || !json_object_has_member(o, k)) return nullptr;
    JsonNode *n = json_object_get_member(o, k);
    return JSON_NODE_HOLDS_OBJECT(n) ? json_node_get_object(n) : nullptr;
}

std::string human_size(gint64 b) {                 // 4.7 GB · 870 MB
    char buf[32];
    if (b >= 1000000000) g_snprintf(buf, sizeof buf, "%.1f GB", b / 1e9);
    else g_snprintf(buf, sizeof buf, "%.0f MB", b / 1e6);
    return buf;
}

std::string k_tokens(gint64 n) {                   // 999 · 45k
    return n >= 1000 ? std::to_string((n + 500) / 1000) + "k" : std::to_string(n);
}

// ---- the models of a server: Ollama /api/tags (with sizes), OpenAI /v1/models (only the names) ----
struct ModelsJob { Server *s; std::function<void(const std::string &)> done; };

void load_models(Server *srv_, std::function<void(const std::string &err)> done) {
    SoupMessage *msg = request(srv_, "GET", srv_->openai ? "/v1/models" : "/api/tags");
    if (!msg) {
        if (done) done("Not an address: " + addr(srv_));
        return;
    }
    auto *job = new ModelsJob{srv_, std::move(done)};
    soup_session_send_and_read_async(session(), msg, G_PRIORITY_DEFAULT, nullptr, [](GObject *src, GAsyncResult *res, gpointer d) {
        auto *job = static_cast<ModelsJob *>(d);
        Server *sv = job->s;
        SoupMessage *m = soup_session_get_async_result_message(SOUP_SESSION(src), res);
        GError *e = nullptr;
        GBytes *body = soup_session_send_and_read_finish(SOUP_SESSION(src), res, &e);
        std::string err;
        guint code = body ? soup_message_get_status(m) : 0;
        if (!body) {
            err = std::string(sv->name) + " does not answer at " + addr(sv) + " (" + (e ? e->message : "?") + ").";
        } else if (code == SOUP_STATUS_UNAUTHORIZED || code == SOUP_STATUS_FORBIDDEN) {
            err = std::string(sv->name) + " wants an API key (Settings → Services → " + sv->name + ").";
        } else if (code != SOUP_STATUS_OK) {
            err = std::string(sv->name) + " answered " + std::to_string(code) + " at " + addr(sv) + ".";
        } else {
            JsonParser *p = json_parser_new();
            gsize n = 0;
            const char *data = static_cast<const char *>(g_bytes_get_data(body, &n));
            if (json_parser_load_from_data(p, data, static_cast<gssize>(n), nullptr) &&
                JSON_NODE_HOLDS_OBJECT(json_parser_get_root(p))) {
                JsonObject *o = json_node_get_object(json_parser_get_root(p));
                const char *list = sv->openai ? "data" : "models";
                sv->models.clear();
                if (json_object_has_member(o, list) && JSON_NODE_HOLDS_ARRAY(json_object_get_member(o, list))) {
                    JsonArray *a = json_object_get_array_member(o, list);
                    for (guint i = 0; i < json_array_get_length(a); ++i) {
                        JsonNode *en = json_array_get_element(a, i);
                        if (!JSON_NODE_HOLDS_OBJECT(en)) continue;
                        JsonObject *mo = json_node_get_object(en);
                        Model md;
                        if (const char *s = jstr(mo, sv->openai ? "id" : "name")) md.name = s;
                        md.size = jint(mo, "size");
                        JsonObject *det = jobj(mo, "details");
                        if (const char *s = jstr(det, "parameter_size")) md.params = s;
                        if (const char *s = jstr(det, "quantization_level")) md.quant = s;
                        if (sv->openai)
                            if (const char *s = jstr(mo, "owned_by")) md.params = s;
                        if (!md.name.empty()) sv->models.push_back(md);
                    }
                }
                std::sort(sv->models.begin(), sv->models.end(), [](const Model &a, const Model &b) { return a.name < b.name; });
                sv->known = true;
            } else {
                err = std::string("Something answers at ") + addr(sv) + ", but it is not " +
                      (sv->openai ? "a server with the OpenAI API." : "Ollama.");
            }
            g_object_unref(p);
        }
        if (body) g_bytes_unref(body);
        g_clear_error(&e);
        if (job->done) job->done(err);
        delete job;
    }, job);
    g_object_unref(msg);
}

// ---- a tab ----

struct Msg {                                       // one message of the conversation, as Ollama gets it
    std::string role, content;
    std::vector<std::string> images;               // base64
    std::vector<std::string> mimes;                // of the images (the OpenAI API wants data: addresses)
    std::vector<agenttools::Call> calls;           // an answer that calls tools
    std::string call_id;                           // role "tool": the result of which call
};

struct View {
    FilePanel *panel = nullptr;
    Server *srv = nullptr;
    std::string dir, model;
    GtkWidget *root = nullptr, *title = nullptr, *list = nullptr, *scroll = nullptr, *input = nullptr;
    GtkWidget *send = nullptr, *stop = nullptr, *busy = nullptr, *busy_label = nullptr, *chips = nullptr;
    GtkWidget *welcome = nullptr, *status = nullptr, *ibox = nullptr, *hint = nullptr, *model_btn = nullptr;
    std::vector<std::string> attach;               // files for the next message
    std::vector<Msg> history;

    GCancellable *cancel = nullptr;                // the answer being written (Stop cancels it)
    GDataInputStream *reader = nullptr;
    bool busy_now = false, stopped = false, got_done = false;
    bool discard = false;                          // a new conversation while it wrote: the rest is thrown away
    bool asked = false;                            // the server was asked for its models when the tab opened
    gint64 turn_start = 0, think_start = 0;
    std::string answer, thought;                   // the whole answer (without the thinking) / the thinking
    bool in_think = false;                         // inside <think> … </think> of the content

    GtkWidget *turn = nullptr;                     // the answer being written: beside the mark
    GtkWidget *think = nullptr, *think_label = nullptr;   // the folded thinking of this answer
    GtkWidget *stream = nullptr, *stream_box = nullptr, *code = nullptr;
    std::string stream_text;
    bool skip_line = false;

    double speed = 0;                              // tokens per second of the last answer
    gint64 first_token = 0;                        // (OpenAI API: the speed from the time of the first piece)
    int pieces = 0;                                // pieces of the answer (OpenAI API without usage: about tokens)
    gint64 context = 0;                            // tokens the conversation took in the last answer

    GtkWidget *mic = nullptr;
    listen::Session *listen = nullptr;
    bool heard = false;

    // downloading a model (Ollama /api/pull): its row in the conversation, the progress, Cancel
    GCancellable *pull_cancel = nullptr;
    GDataInputStream *pull_reader = nullptr;
    GtkWidget *pull_label = nullptr, *pull_bar = nullptr, *pull_btn = nullptr;
    std::string pull_name, pull_error;
    bool pull_ok = false;

    // the agent (Radiance): the model calls tools, the results go back to it, until it answers
    bool tools_on = true;
    bool always = false;                           // writes, edits and commands without asking (this tab)
    std::vector<agenttools::Call> calls;           // of the answer being written / being done
    size_t call_i = 0;
    int steps = 0;                                 // answers with tools to one question
    bool in_tools = false;                         // the tools of an answer are being done
    GtkWidget *ok_box = nullptr, *ok_row = nullptr;   // a question to the user (Yes / No / Always)
    GtkWidget *tools_btn = nullptr;

    int pending = 0;                               // requests on the way (the View lives until they come back)
    bool dead = false;
};

void release(View *v) {
    if (v->dead && v->pending == 0) delete v;
}

void scroll_down(View *v) {                        // to the end until the height stays the same for a few frames
    GtkWidget *sw = v->scroll;
    g_object_set_data(G_OBJECT(sw), "opusfm-calm", GINT_TO_POINTER(0));
    if (g_object_get_data(G_OBJECT(sw), "opusfm-tick")) return;
    guint id = gtk_widget_add_tick_callback(sw, [](GtkWidget *w, GdkFrameClock *, gpointer) -> gboolean {
        GtkAdjustment *a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(w));
        int upper = static_cast<int>(gtk_adjustment_get_upper(a));
        int last = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "opusfm-last-upper"));
        int calm = upper == last ? GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "opusfm-calm")) + 1 : 0;
        g_object_set_data(G_OBJECT(w), "opusfm-last-upper", GINT_TO_POINTER(upper));
        g_object_set_data(G_OBJECT(w), "opusfm-calm", GINT_TO_POINTER(calm));
        double end = gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a);
        if (gtk_adjustment_get_value(a) < end) gtk_adjustment_set_value(a, end);
        if (calm < 6) return G_SOURCE_CONTINUE;
        g_object_set_data(G_OBJECT(w), "opusfm-tick", nullptr);
        return G_SOURCE_REMOVE;
    }, nullptr, nullptr);
    g_object_set_data(G_OBJECT(sw), "opusfm-tick", GUINT_TO_POINTER(id));
}

void add_row(View *v, GtkWidget *w) {
    if (v->welcome) {
        gtk_box_remove(GTK_BOX(v->list), v->welcome);
        v->welcome = nullptr;
    }
    gtk_box_append(GTK_BOX(v->list), w);
    scroll_down(v);
}

GtkWidget *note(const std::string &text, const char *css) {
    GtkWidget *l = gtk_label_new(text.c_str());
    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(l), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_selectable(GTK_LABEL(l), TRUE);
    gtk_widget_add_css_class(l, css);
    return l;
}

GtkWidget *answer_box(View *v) {
    if (!v->turn) {
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        gtk_widget_add_css_class(row, "ollama-answer");
        GtkWidget *mark = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        gtk_widget_add_css_class(mark, "ollama-mark");
        gtk_widget_set_valign(mark, GTK_ALIGN_START);
        gtk_widget_set_halign(mark, GTK_ALIGN_START);
        gtk_box_append(GTK_BOX(row), mark);
        v->turn = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        gtk_widget_set_hexpand(v->turn, TRUE);
        gtk_box_append(GTK_BOX(row), v->turn);
        add_row(v, row);
    }
    return v->turn;
}

bool picture_file(const std::string &path) {
    size_t dot = path.rfind('.');
    if (dot == std::string::npos) return false;
    std::string e = path.substr(dot + 1);
    for (char &c : e) c = static_cast<char>(g_ascii_tolower(c));
    for (const char *x : {"jpg", "jpeg", "png", "gif", "webp", "bmp"})   // what the vision models of Ollama read
        if (e == x) return true;
    return false;
}

GtkWidget *thumb(const std::string &path, int px) {
    GtkWidget *img = gtk_image_new_from_icon_name("image-x-generic-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(img), px);
    gtk_widget_set_overflow(img, GTK_OVERFLOW_HIDDEN);
    gtk_widget_add_css_class(img, "ollama-thumb");
    gtk_widget_set_tooltip_text(img, path.c_str());
    g_object_ref(img);
    thumbs::request(path, px > 128 ? 256 : 128, [img](GdkTexture *t) {
        if (t) gtk_image_set_from_paintable(GTK_IMAGE(img), GDK_PAINTABLE(t));
        g_object_unref(img);
    });
    return img;
}

GtkWidget *user_bubble(const std::string &text, const std::vector<std::string> &files) {
    GtkWidget *b = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_add_css_class(b, "ollama-user");
    gtk_widget_set_halign(b, GTK_ALIGN_END);
    GtkWidget *pics = nullptr;
    for (const auto &f : files) {
        if (!picture_file(f)) continue;
        if (!pics) {
            pics = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
            gtk_widget_set_halign(pics, GTK_ALIGN_END);
            gtk_box_append(GTK_BOX(b), pics);
        }
        gtk_box_append(GTK_BOX(pics), thumb(f, 96));
    }
    for (const auto &f : files) {
        if (picture_file(f)) continue;
        gchar *base = g_path_get_basename(f.c_str());
        GtkWidget *l = note(std::string("📎 ") + base, "ollama-file");
        g_free(base);
        gtk_widget_set_tooltip_text(l, f.c_str());
        gtk_box_append(GTK_BOX(b), l);
    }
    if (!text.empty()) gtk_box_append(GTK_BOX(b), note(text, "ollama-user-text"));
    return b;
}

void update_status(View *v) {
    if (!v->status) return;
    std::string t = v->busy_now ? std::string("Writing…") : std::string("Ready");
    if (!v->attach.empty())
        t += "  ·  " + std::to_string(v->attach.size()) + (v->attach.size() == 1 ? " file" : " files") + " to send";
    if (v->speed > 0) {
        char buf[32];
        g_snprintf(buf, sizeof buf, "%.1f tokens/s", v->speed);
        t += std::string("  ·  ") + buf;
    }
    if (v->context > 0) t += "  ·  Context " + k_tokens(v->context);
    t += "  ·  " + addr(v->srv);
    gtk_label_set_text(GTK_LABEL(v->status), t.c_str());
}

void arrange_status(View *v) {                     // at the top or the bottom, as Settings put the lister's
    if (!v->status || !v->ibox) return;
    GtkWidget *box = v->root;
    if (FilePanel::status_at_bottom_) gtk_box_reorder_child_after(GTK_BOX(box), v->status, v->ibox);
    else gtk_box_reorder_child_after(GTK_BOX(box), v->status, FilePanel::path_at_bottom_ ? nullptr : gtk_widget_get_first_child(box));
    gtk_widget_set_margin_bottom(v->status, gtk_widget_get_next_sibling(v->status) ? 0 : 6);
}

const char *const kHint = "Write to the model…   (Enter sends, Shift+Enter new line)";

void set_busy(View *v, bool on, const std::string &what = "") {
    v->busy_now = on;
    update_status(v);
    gtk_widget_set_visible(v->busy, on);
    gtk_label_set_text(GTK_LABEL(v->busy_label), what.c_str());
    gtk_widget_set_visible(v->stop, on);
    gtk_widget_set_sensitive(v->send, !on);
    if (on && !v->turn_start) v->turn_start = g_get_monotonic_time();
    if (!on) v->turn_start = 0;
}

void update_title(View *v) {
    gchar *base = g_path_get_basename(v->dir.c_str());
    std::string t = std::string(base) + (v->model.empty() ? "" : "  ·  " + v->model);
    g_free(base);
    gtk_label_set_text(GTK_LABEL(v->title), t.c_str());
}

void update_chip(View *v) {
    if (!v->model_btn) return;
    std::string t = v->model.empty() ? std::string("No model") : v->model;
    if (auto *l = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(v->model_btn), "label")))
        gtk_label_set_text(GTK_LABEL(l), t.c_str());
    update_title(v);
}

// ---- the answer as it is written: Markdown, code blocks coloured at once (as in the Claude tab) ----

void end_stream(View *v) {
    v->stream = nullptr;
    v->stream_box = nullptr;
    v->stream_text.clear();
    v->code = nullptr;
    v->skip_line = false;
}

bool is_fence(const std::string &t, size_t line_start, size_t line_end) {
    size_t a = t.find_first_not_of(" \t", line_start);
    return a != std::string::npos && a < line_end && a + 3 <= t.size() &&
           (t.compare(a, 3, "```") == 0 || t.compare(a, 3, "~~~") == 0);
}

bool blank(const std::string &t) { return t.find_first_not_of(" \n\t\r") == std::string::npos; }

void stream_put(View *v, GtkWidget *w) {
    gtk_box_insert_child_after(GTK_BOX(v->stream_box), w, gtk_widget_get_prev_sibling(v->stream));
}

void pump(View *v, bool final) {
    std::string &t = v->stream_text;
    for (;;) {
        if (v->skip_line) {
            size_t nl = t.find('\n');
            if (nl == std::string::npos) {
                if (final) { t.clear(); v->skip_line = false; }
                break;
            }
            t.erase(0, nl + 1);
            v->skip_line = false;
            continue;
        }
        if (!v->code) {
            size_t pos = 0, open_at = std::string::npos, open_end = 0;
            while (pos < t.size()) {
                size_t nl = t.find('\n', pos);
                if (nl == std::string::npos && !final) break;
                size_t end = nl == std::string::npos ? t.size() : nl;
                if (is_fence(t, pos, end)) { open_at = pos; open_end = end; break; }
                pos = end + 1;
            }
            if (open_at == std::string::npos) {
                if (final) {
                    if (!blank(t)) stream_put(v, mdview::text_widget(t));
                    t.clear();
                }
                break;
            }
            if (!blank(t.substr(0, open_at))) stream_put(v, mdview::text_widget(t.substr(0, open_at)));
            size_t a = t.find_first_not_of(" \t`~", open_at);
            std::string lang = a != std::string::npos && a < open_end ? t.substr(a, open_end - a) : "";
            if (size_t sp = lang.find_first_of(" {\r"); sp != std::string::npos) lang.resize(sp);
            gchar *low = g_ascii_strdown(lang.c_str(), -1);
            v->code = mdview::code_widget(low);
            g_free(low);
            gtk_widget_set_margin_top(v->code, 6);
            gtk_widget_set_margin_bottom(v->code, 6);
            stream_put(v, v->code);
            t.erase(0, std::min(open_end + 1, t.size()));
            continue;
        }
        size_t pos = 0, close_at = std::string::npos;
        while (pos < t.size()) {
            size_t nl = t.find('\n', pos);
            size_t end = nl == std::string::npos ? t.size() : nl;
            if (is_fence(t, pos, end)) { close_at = pos; break; }
            if (nl == std::string::npos) break;
            pos = nl + 1;
        }
        if (close_at == std::string::npos) {
            std::string code = t;
            if (!final) {                                     // a beginning fence on the last line not shown
                size_t ls = code.rfind('\n');
                ls = ls == std::string::npos ? 0 : ls + 1;
                size_t a = code.find_first_not_of(" \t", ls);
                if (a != std::string::npos && (code[a] == '`' || code[a] == '~')) code.resize(ls);
            }
            while (!code.empty() && code.back() == '\n') code.pop_back();
            mdview::code_set_text(v->code, code);
            if (final) { t.clear(); v->code = nullptr; }
            break;
        }
        std::string code = t.substr(0, close_at);
        while (!code.empty() && code.back() == '\n') code.pop_back();
        mdview::code_set_text(v->code, code);
        v->code = nullptr;
        size_t nl = t.find('\n', close_at);
        if (nl == std::string::npos && !final) v->skip_line = true;
        t.erase(0, nl == std::string::npos ? t.size() : nl + 1);
    }
    gtk_label_set_text(GTK_LABEL(v->stream), v->code ? "" : t.c_str());
    gtk_widget_set_visible(v->stream, !v->code && !blank(t));
}

void stream_delta(View *v, const std::string &text) {
    if (text.empty()) return;
    if (!v->stream) {
        if (blank(text)) return;                   // the empty lines after the thinking
        v->stream_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_widget_add_css_class(v->stream_box, "ollama-text");
        v->stream = note("", "ollama-stream");
        gtk_label_set_selectable(GTK_LABEL(v->stream), FALSE);
        gtk_box_append(GTK_BOX(v->stream_box), v->stream);
        gtk_box_append(GTK_BOX(answer_box(v)), v->stream_box);
        if (v->think_label) gtk_label_set_text(GTK_LABEL(v->busy_label), "Writing…");
    }
    v->answer += text;
    v->stream_text += text;
    pump(v, false);
    scroll_down(v);
}

void stream_final(View *v) {
    if (v->stream) {
        pump(v, true);
        gtk_box_remove(GTK_BOX(v->stream_box), v->stream);
    }
    end_stream(v);
}

// The thinking of a thinking model (qwen3, deepseek-r1 …): folded under the line "Thinking…".
void think_delta(View *v, const std::string &text) {
    if (text.empty()) return;
    if (!v->think) {
        if (blank(text)) return;
        v->think_start = g_get_monotonic_time();
        v->think = gtk_expander_new("Thinking…");
        gtk_widget_add_css_class(v->think, "ollama-think");
        v->think_label = note("", "ollama-think-text");
        gtk_expander_set_child(GTK_EXPANDER(v->think), v->think_label);
        gtk_box_append(GTK_BOX(answer_box(v)), v->think);
        gtk_label_set_text(GTK_LABEL(v->busy_label), "Thinking…");
    }
    v->thought += text;
    std::string shown = v->thought;
    size_t a = shown.find_first_not_of(" \n\t\r");
    gtk_label_set_text(GTK_LABEL(v->think_label), a == std::string::npos ? "" : shown.c_str() + a);
    scroll_down(v);
}

void think_done(View *v) {
    if (!v->think || !v->think_start) return;
    int s = static_cast<int>((g_get_monotonic_time() - v->think_start) / G_USEC_PER_SEC);
    std::string t = "Thought for " + std::to_string(std::max(1, s)) + " s";
    gtk_expander_set_label(GTK_EXPANDER(v->think), t.c_str());
    v->think_start = 0;
}

// The content of a line: <think> … </think> (models that write their thinking into the text) goes into the fold.
void content_delta(View *v, std::string text) {
    while (!text.empty()) {
        if (v->in_think) {
            size_t e = text.find("</think>");
            think_delta(v, text.substr(0, e));
            if (e == std::string::npos) return;
            v->in_think = false;
            think_done(v);
            text.erase(0, e + 8);
        } else {
            size_t s = text.find("<think>");
            if (s == std::string::npos) {
                if (v->think_start) think_done(v);
                stream_delta(v, text);
                return;
            }
            stream_delta(v, text.substr(0, s));
            v->in_think = true;
            text.erase(0, s + 7);
        }
    }
}

// ---- talking to Ollama ----

void start_request(View *v, bool fresh = true);
void run_tools(View *v);

bool agent(const View *v) { return v->srv->openai && v->tools_on; }

void finish(View *v, const std::string &err) {
    if (v->discard) {                              // the conversation it belonged to is gone
        v->calls.clear();
        v->call_i = 0;
        v->steps = 0;
        v->in_tools = false;
        end_stream(v);
        if (v->reader) {
            g_object_unref(v->reader);
            v->reader = nullptr;
        }
        g_clear_object(&v->cancel);
        v->answer.clear();
        v->thought.clear();
        v->in_think = v->stopped = v->discard = false;
        v->turn = v->think = v->think_label = nullptr;
        set_busy(v, false);
        return;
    }
    stream_final(v);
    think_done(v);
    if (v->srv->openai && v->first_token && v->pieces > 1) {
        double secs = (g_get_monotonic_time() - v->first_token) / 1e6;
        if (secs > 0.05) v->speed = (v->pieces - 1) / secs;
    }
    v->first_token = 0;
    v->pieces = 0;
    if (v->reader) {
        g_object_unref(v->reader);
        v->reader = nullptr;
    }
    g_clear_object(&v->cancel);
    if (err.empty() && !v->stopped && !v->calls.empty() && agent(v)) {   // the model wants tools: do them, then ask on
        for (size_t i = 0; i < v->calls.size(); ++i)
            if (v->calls[i].id.empty()) v->calls[i].id = "call_" + std::to_string(v->steps) + "_" + std::to_string(i);
        Msg m{"assistant", v->answer, {}, {}, {}, {}};
        m.calls = v->calls;
        v->history.push_back(std::move(m));
        v->answer.clear();
        v->thought.clear();
        v->in_think = false;
        v->think = v->think_label = nullptr;
        run_tools(v);
        return;
    }
    v->calls.clear();
    v->steps = 0;
    if (!v->answer.empty()) v->history.push_back({"assistant", v->answer, {}, {}, {}, {}});
    else if (!v->history.empty() && v->history.back().role != "assistant" && err.empty() && !v->stopped)
        gtk_box_append(GTK_BOX(answer_box(v)), note("(no answer)", "ollama-done"));
    if (v->stopped) gtk_box_append(GTK_BOX(answer_box(v)), note("Stopped.", "ollama-done"));
    if (!err.empty()) add_row(v, note(err, "ollama-error"));
    v->answer.clear();
    v->thought.clear();
    v->in_think = false;
    v->stopped = false;
    v->turn = v->think = v->think_label = nullptr;
    set_busy(v, false);
    scroll_down(v);
}

// ---- the agent: the tools the model calls (agenttools.cc), one after another ----

constexpr int kMaxSteps = 30;                      // answers with tools to one question
constexpr size_t kContextChars = 70000;            // about 32k tokens of context without the room for the answer

void end_tools(View *v, const std::string &why) {  // the agent ends without an answer of the model
    v->calls.clear();
    v->call_i = 0;
    v->steps = 0;
    v->in_tools = false;
    v->ok_box = v->ok_row = nullptr;
    g_clear_object(&v->cancel);
    if (!why.empty() && v->turn) gtk_box_append(GTK_BOX(v->turn), note(why, "ollama-done"));
    v->stopped = false;
    v->turn = v->think = v->think_label = nullptr;
    set_busy(v, false);
    scroll_down(v);
}

void set_tool_label(GtkWidget *ex, const std::string &text) {
    gtk_expander_set_label(GTK_EXPANDER(ex), text.c_str());
    if (GtkWidget *l = gtk_expander_get_label_widget(GTK_EXPANDER(ex)); l && GTK_IS_LABEL(l)) {
        gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
        gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    }
}

GtkWidget *tool_row(View *v, const agenttools::Call &c) {   // → read_file(path=main.py)  ·  what it gave
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_add_css_class(row, "ollama-tool");
    GtkWidget *ex = gtk_expander_new("");
    std::string label = "→ " + c.name + "(" + agenttools::short_args(c.args) + ")";
    set_tool_label(ex, label);
    gtk_widget_set_hexpand(ex, TRUE);
    gtk_box_append(GTK_BOX(row), ex);
    g_object_set_data(G_OBJECT(row), "ex", ex);
    g_object_set_data_full(G_OBJECT(row), "label", g_strdup(label.c_str()), g_free);
    gtk_box_append(GTK_BOX(answer_box(v)), row);
    scroll_down(v);
    return row;
}

void run_next(View *v);

void call_done(View *v, GtkWidget *row, const std::string &result) {
    if (v->discard) {                              // a new conversation meanwhile
        v->discard = false;
        end_tools(v, "");
        return;
    }
    const agenttools::Call &c = v->calls[v->call_i];
    size_t nl = result.find('\n');
    std::string first = result.substr(0, nl);
    int lines = static_cast<int>(std::count(result.begin(), result.end(), '\n')) + (result.empty() || result.back() == '\n' ? 0 : 1);
    if (g_utf8_strlen(first.c_str(), -1) > 90) first = std::string(first.c_str(), static_cast<const char *>(g_utf8_offset_to_pointer(first.c_str(), 90))) + "…";
    GtkWidget *ex = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(row), "ex"));
    const char *label = static_cast<const char *>(g_object_get_data(G_OBJECT(row), "label"));
    set_tool_label(ex, std::string(label) + "  ·  " + first + (lines > 1 ? "  (" + std::to_string(lines) + " lines)" : ""));
    std::string shown = result.size() > 8000 ? result.substr(0, 8000) : result;
    GtkWidget *out = note(g_utf8_validate(shown.c_str(), -1, nullptr) ? shown : result.substr(0, 4000), "ollama-tool-out");
    gtk_expander_set_child(GTK_EXPANDER(ex), out);
    Msg m{"tool", result, {}, {}, {}, {}};
    m.call_id = c.id;
    v->history.push_back(std::move(m));
    ++v->call_i;
    run_next(v);
}

struct ToolJob { View *v; GtkWidget *row; agenttools::Call c; std::string dir, result; };

void launch(View *v, GtkWidget *row) {             // in a thread: a search of a big tree, a command
    auto *job = new ToolJob{v, GTK_WIDGET(g_object_ref(row)), v->calls[v->call_i], v->dir, {}};
    set_busy(v, true, "Running " + job->c.name + "…");
    ++v->pending;
    GTask *t = g_task_new(nullptr, v->cancel, [](GObject *, GAsyncResult *res, gpointer) {
        auto *job = static_cast<ToolJob *>(g_task_get_task_data(G_TASK(res)));
        View *v = job->v;
        --v->pending;
        if (v->dead) release(v);
        else call_done(v, job->row, job->result);
    }, nullptr);
    g_task_set_task_data(t, job, [](gpointer d) {
        auto *j = static_cast<ToolJob *>(d);
        g_object_unref(j->row);
        delete j;
    });
    g_task_run_in_thread(t, [](GTask *t, gpointer, gpointer data, GCancellable *c) {
        auto *job = static_cast<ToolJob *>(data);
        job->result = agenttools::run(job->c, job->dir, c);
        g_task_return_boolean(t, TRUE);
    });
    g_object_unref(t);
}

void answer_ok(View *v, int ans) {                 // 0 no, 1 yes, 2 always
    if (!v->ok_box) return;
    GtkWidget *row = v->ok_row;
    gtk_box_remove(GTK_BOX(gtk_widget_get_parent(v->ok_box)), v->ok_box);
    v->ok_box = v->ok_row = nullptr;
    if (ans == 2) v->always = true;
    if (ans == 0) {
        call_done(v, row, v->stopped ? "Not done: the user stopped it."
                                     : "The user refused it. Do not try it another way; ask them what they want.");
        return;
    }
    launch(v, row);
}

void ask_ok(View *v, GtkWidget *row, const agenttools::Preview &pv) {   // the preview with Yes / No / Always
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_add_css_class(box, "ollama-ask");
    gtk_box_append(GTK_BOX(box), note(pv.title, "ollama-ask-title"));
    if (!pv.markup.empty()) {
        GtkWidget *l = gtk_label_new(nullptr);
        gtk_label_set_markup(GTK_LABEL(l), pv.markup.c_str());
        gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
        gtk_label_set_wrap(GTK_LABEL(l), TRUE);
        gtk_label_set_wrap_mode(GTK_LABEL(l), PANGO_WRAP_WORD_CHAR);
        gtk_label_set_selectable(GTK_LABEL(l), TRUE);
        gtk_widget_add_css_class(l, "ollama-ask-preview");
        gtk_box_append(GTK_BOX(box), l);
    }
    GtkWidget *btns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    struct B { const char *label, *tip; int ans; };
    for (const B &b : {B{"_Yes", "Do it", 1}, B{"_No", "Do not do it; the model hears that you refused", 0},
                       B{"_Always", "Writing, editing and commands without asking until a new conversation", 2}}) {
        GtkWidget *w = gtk_button_new_with_mnemonic(b.label);
        gtk_widget_set_tooltip_text(w, b.tip);
        if (b.ans == 1) gtk_widget_add_css_class(w, "suggested-action");
        g_object_set_data(G_OBJECT(w), "ans", GINT_TO_POINTER(b.ans));
        g_signal_connect(w, "clicked", G_CALLBACK(+[](GtkButton *w, gpointer p) {
            answer_ok(static_cast<View *>(p), GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "ans")));
        }), v);
        gtk_box_append(GTK_BOX(btns), w);
    }
    gtk_box_append(GTK_BOX(box), btns);
    gtk_box_append(GTK_BOX(row), box);
    v->ok_box = btns;
    v->ok_row = row;
    set_busy(v, true, "Waiting for your answer…");
    scroll_down(v);
}

void run_next(View *v) {
    if (v->call_i >= v->calls.size()) {            // all done: their results to the model
        v->calls.clear();
        v->call_i = 0;
        v->in_tools = false;
        g_clear_object(&v->cancel);
        if (v->stopped) { end_tools(v, "Stopped."); return; }
        if (++v->steps >= kMaxSteps) {
            end_tools(v, "The model called tools " + std::to_string(kMaxSteps) + " times and is not done; stopped. Write to it to go on.");
            return;
        }
        start_request(v, false);
        return;
    }
    const agenttools::Call &c = v->calls[v->call_i];
    GtkWidget *row = tool_row(v, c);
    if (v->stopped) { call_done(v, row, "Not done: the user stopped it."); return; }
    if (agenttools::needs_ok(c.name) && !v->always) {
        agenttools::Preview pv = agenttools::preview(c, v->dir);
        if (!pv.error.empty()) { call_done(v, row, pv.error); return; }
        ask_ok(v, row, pv);
        return;
    }
    launch(v, row);
}

void run_tools(View *v) {
    v->in_tools = true;
    v->call_i = 0;
    v->cancel = g_cancellable_new();
    run_next(v);
}

// The conversation into the context: first the old outputs of the tools, then the oldest questions with their answers.
size_t msg_size(const Msg &m) {
    size_t n = m.content.size() + 40;
    for (const auto &c : m.calls) n += c.name.size() + c.args.size() + 60;
    return n;
}

void trim_history(View *v) {
    auto total = [v] {
        size_t n = 0;
        for (const auto &m : v->history) n += msg_size(m);
        return n;
    };
    if (total() <= kContextChars) return;
    for (size_t i = 0; i + 6 < v->history.size(); ++i) {
        Msg &m = v->history[i];
        if (m.role == "tool" && m.content.size() > 200) {
            m.content = "[an old output, left out to save room]";
            if (total() <= kContextChars) return;
        }
    }
    while (total() > kContextChars) {
        size_t second = 0;
        int users = 0;
        for (size_t i = 0; i < v->history.size(); ++i)
            if (v->history[i].role == "user" && ++users == 2) { second = i; break; }
        if (!second) break;
        v->history.erase(v->history.begin(), v->history.begin() + static_cast<long>(second));
    }
}

void read_next(View *v);

std::string error_text(JsonObject *o) {            // {"error": "…"} (Ollama) or {"error": {"message": "…"}} (OpenAI)
    if (const char *er = jstr(o, "error")) return er;
    if (const char *er = jstr(jobj(o, "error"), "message")) return er;
    return "";
}

// One line of an OpenAI stream. "" = go on; else the error that ends it.
std::string openai_line(View *v, const char *line) {
    if (std::strncmp(line, "data:", 5) != 0) return "";   // empty lines, ": keep-alive", "event: …"
    const char *data = line + 5;
    while (*data == ' ') ++data;
    if (!std::strcmp(data, "[DONE]")) {
        v->got_done = true;
        return "";
    }
    JsonParser *jp = json_parser_new();
    std::string err;
    if (json_parser_load_from_data(jp, data, -1, nullptr) && JSON_NODE_HOLDS_OBJECT(json_parser_get_root(jp))) {
        JsonObject *o = json_node_get_object(json_parser_get_root(jp));
        err = error_text(o);
        if (json_object_has_member(o, "choices") && JSON_NODE_HOLDS_ARRAY(json_object_get_member(o, "choices"))) {
            JsonArray *ch = json_object_get_array_member(o, "choices");
            if (json_array_get_length(ch) > 0 && JSON_NODE_HOLDS_OBJECT(json_array_get_element(ch, 0))) {
                JsonObject *d = jobj(json_array_get_object_element(ch, 0), "delta");
                const char *think = jstr(d, "reasoning_content");
                if (!think) think = jstr(d, "reasoning");
                const char *text = jstr(d, "content");
                if ((think && *think) || (text && *text)) {
                    if (!v->first_token) v->first_token = g_get_monotonic_time();
                    ++v->pieces;
                }
                if (think) think_delta(v, think);
                if (text) content_delta(v, text);
                if (d && json_object_has_member(d, "tool_calls") && JSON_NODE_HOLDS_ARRAY(json_object_get_member(d, "tool_calls"))) {
                    JsonArray *tc = json_object_get_array_member(d, "tool_calls");   // in pieces: by index
                    for (guint i = 0; i < json_array_get_length(tc); ++i) {
                        if (!JSON_NODE_HOLDS_OBJECT(json_array_get_element(tc, i))) continue;
                        JsonObject *t = json_array_get_object_element(tc, i);
                        gint64 idx = json_object_has_member(t, "index") ? jint(t, "index") : i;
                        if (idx < 0 || idx > 64) continue;
                        if (v->calls.size() <= static_cast<size_t>(idx)) v->calls.resize(idx + 1);
                        agenttools::Call &c = v->calls[idx];
                        if (const char *id = jstr(t, "id"); id && *id) c.id = id;
                        JsonObject *fn = jobj(t, "function");
                        if (const char *nm = jstr(fn, "name"); nm && *nm && c.name.empty()) {
                            c.name = nm;
                            gtk_label_set_text(GTK_LABEL(v->busy_label), ("Preparing " + c.name + "…").c_str());
                        }
                        if (const char *ar = jstr(fn, "arguments")) c.args += ar;
                        else if (JsonObject *ao = jobj(fn, "arguments")) {   // a server that sends an object
                            JsonNode *n = json_node_alloc();
                            json_node_init_object(n, ao);
                            gchar *t2 = json_to_string(n, FALSE);
                            c.args += t2;
                            g_free(t2);
                            json_node_unref(n);
                        }
                    }
                    if (!v->first_token) v->first_token = g_get_monotonic_time();
                    ++v->pieces;
                }
            }
        }
        if (JsonObject *u = jobj(o, "usage")) {      // the last piece (stream_options.include_usage)
            gint64 ct = jint(u, "completion_tokens"), pt = jint(u, "prompt_tokens");
            if (ct > 0) v->pieces = static_cast<int>(ct);
            if (pt + ct > 0) v->context = pt + ct;
        }
    }
    g_object_unref(jp);
    if (!err.empty()) err = std::string(v->srv->name) + ": " + err;
    return err;
}

void on_line(GObject *src, GAsyncResult *res, gpointer p) {
    auto *v = static_cast<View *>(p);
    GError *e = nullptr;
    gsize n = 0;
    char *line = g_data_input_stream_read_line_finish_utf8(G_DATA_INPUT_STREAM(src), res, &n, &e);
    --v->pending;
    if (v->dead) {
        g_free(line);
        g_clear_error(&e);
        release(v);
        return;
    }
    if (!line) {
        std::string err;
        if (e && !g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED))
            err = std::string("The answer broke off: ") + e->message;
        else if (!e && !v->got_done && !v->stopped && !v->srv->openai)
            err = "The answer broke off (Ollama ended it).";
        g_clear_error(&e);
        finish(v, err);
        return;
    }
    if (v->discard) {
        g_free(line);
        read_next(v);                              // until the cancelled stream ends
        return;
    }
    if (v->srv->openai) {                          // server-sent events: "data: {…}", "data: [DONE]", empty lines
        std::string err = openai_line(v, line);
        g_free(line);
        if (!err.empty()) {
            finish(v, err);
            return;
        }
        read_next(v);
        return;
    }
    JsonParser *jp = json_parser_new();
    std::string err;
    if (n > 0 && json_parser_load_from_data(jp, line, static_cast<gssize>(n), nullptr) &&
        JSON_NODE_HOLDS_OBJECT(json_parser_get_root(jp))) {
        JsonObject *o = json_node_get_object(json_parser_get_root(jp));
        if (const char *er = jstr(o, "error")) err = std::string("Ollama: ") + er;
        JsonObject *m = jobj(o, "message");
        if (const char *t = jstr(m, "thinking")) think_delta(v, t);
        if (const char *t = jstr(m, "content")) content_delta(v, t);
        if (json_object_has_member(o, "done") && json_object_get_boolean_member(o, "done")) {
            v->got_done = true;
            gint64 ec = jint(o, "eval_count"), ed = jint(o, "eval_duration");
            if (ec > 0 && ed > 0) v->speed = ec / (ed / 1e9);
            gint64 pc = jint(o, "prompt_eval_count");
            if (pc + ec > 0) v->context = pc + ec;
        }
    }
    g_object_unref(jp);
    g_free(line);
    if (!err.empty()) {
        finish(v, err);
        return;
    }
    read_next(v);
}

void read_next(View *v) {
    ++v->pending;
    g_data_input_stream_read_line_async(v->reader, G_PRIORITY_DEFAULT, v->cancel, on_line, v);
}

std::string body_error(GInputStream *s) {          // {"error": "model 'x' not found"} of a refused request
    std::string out;
    char buf[4096];
    gssize n;
    while ((n = g_input_stream_read(s, buf, sizeof buf, nullptr, nullptr)) > 0 && out.size() < 65536) out.append(buf, n);
    JsonParser *jp = json_parser_new();
    std::string err;
    if (json_parser_load_from_data(jp, out.c_str(), static_cast<gssize>(out.size()), nullptr) &&
        JSON_NODE_HOLDS_OBJECT(json_parser_get_root(jp)))
        err = error_text(json_node_get_object(json_parser_get_root(jp)));
    g_object_unref(jp);
    return err;
}

void on_sent(GObject *src, GAsyncResult *res, gpointer p) {
    auto *v = static_cast<View *>(p);
    GError *e = nullptr;
    GInputStream *s = soup_session_send_finish(SOUP_SESSION(src), res, &e);
    SoupMessage *msg = soup_session_get_async_result_message(SOUP_SESSION(src), res);
    --v->pending;
    if (v->dead) {
        if (s) g_object_unref(s);
        g_clear_error(&e);
        release(v);
        return;
    }
    if (!s) {
        std::string err = e && g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED) ? std::string()
                        : std::string(v->srv->name) + " does not answer at " + addr(v->srv) + " (" + (e ? e->message : "?") +
                          (v->srv->openai ? "). Is the server running?" : "). Is it running? (rc-service ollama start / systemctl start ollama)");
        g_clear_error(&e);
        finish(v, err);
        return;
    }
    guint code = soup_message_get_status(msg);
    if (code != SOUP_STATUS_OK) {
        std::string why = body_error(s);
        g_object_unref(s);
        if (why.empty() && (code == SOUP_STATUS_UNAUTHORIZED || code == SOUP_STATUS_FORBIDDEN))
            why = std::string("an API key is needed (Settings → Services → ") + v->srv->name + ")";
        finish(v, std::string(v->srv->name) + " refused it (" + std::to_string(code) + ")" + (why.empty() ? "." : ": " + why));
        return;
    }
    v->reader = g_data_input_stream_new(s);
    g_object_unref(s);
    read_next(v);
}

void start_request(View *v, bool fresh) {
    bool tools = agent(v);
    if (tools) trim_history(v);
    JsonBuilder *b = json_builder_new();
    json_builder_begin_object(b);
    json_builder_set_member_name(b, "model");
    json_builder_add_string_value(b, v->model.c_str());
    json_builder_set_member_name(b, "stream");
    json_builder_add_boolean_value(b, TRUE);
    if (v->srv->openai) {                          // the counts of tokens in the last piece
        json_builder_set_member_name(b, "stream_options");
        json_builder_begin_object(b);
        json_builder_set_member_name(b, "include_usage");
        json_builder_add_boolean_value(b, TRUE);
        json_builder_end_object(b);
    }
    json_builder_set_member_name(b, "messages");
    json_builder_begin_array(b);
    if (tools) {                                   // what the agent may do, and where
        json_builder_begin_object(b);
        json_builder_set_member_name(b, "role");
        json_builder_add_string_value(b, "system");
        json_builder_set_member_name(b, "content");
        json_builder_add_string_value(b, agenttools::system_prompt(v->dir).c_str());
        json_builder_end_object(b);
    }
    for (const auto &m : v->history) {
        json_builder_begin_object(b);
        json_builder_set_member_name(b, "role");
        json_builder_add_string_value(b, m.role.c_str());
        json_builder_set_member_name(b, "content");
        if (v->srv->openai && !m.images.empty()) {  // OpenAI: the text and the pictures as parts of the content
            json_builder_begin_array(b);
            json_builder_begin_object(b);
            json_builder_set_member_name(b, "type");
            json_builder_add_string_value(b, "text");
            json_builder_set_member_name(b, "text");
            json_builder_add_string_value(b, m.content.c_str());
            json_builder_end_object(b);
            for (size_t i = 0; i < m.images.size(); ++i) {
                json_builder_begin_object(b);
                json_builder_set_member_name(b, "type");
                json_builder_add_string_value(b, "image_url");
                json_builder_set_member_name(b, "image_url");
                json_builder_begin_object(b);
                json_builder_set_member_name(b, "url");
                json_builder_add_string_value(b, ("data:" + m.mimes[i] + ";base64," + m.images[i]).c_str());
                json_builder_end_object(b);
                json_builder_end_object(b);
            }
            json_builder_end_array(b);
            json_builder_end_object(b);
            continue;
        }
        json_builder_add_string_value(b, m.content.c_str());
        if (!m.images.empty()) {
            json_builder_set_member_name(b, "images");
            json_builder_begin_array(b);
            for (const auto &i : m.images) json_builder_add_string_value(b, i.c_str());
            json_builder_end_array(b);
        }
        if (!m.call_id.empty()) {
            json_builder_set_member_name(b, "tool_call_id");
            json_builder_add_string_value(b, m.call_id.c_str());
        }
        if (!m.calls.empty()) {
            json_builder_set_member_name(b, "tool_calls");
            json_builder_begin_array(b);
            for (const auto &c : m.calls) {
                json_builder_begin_object(b);
                json_builder_set_member_name(b, "id");
                json_builder_add_string_value(b, c.id.c_str());
                json_builder_set_member_name(b, "type");
                json_builder_add_string_value(b, "function");
                json_builder_set_member_name(b, "function");
                json_builder_begin_object(b);
                json_builder_set_member_name(b, "name");
                json_builder_add_string_value(b, c.name.c_str());
                json_builder_set_member_name(b, "arguments");
                json_builder_add_string_value(b, c.args.empty() ? "{}" : c.args.c_str());
                json_builder_end_object(b);
                json_builder_end_object(b);
            }
            json_builder_end_array(b);
        }
        json_builder_end_object(b);
    }
    json_builder_end_array(b);
    if (tools) {
        static JsonNode *schema = [] {
            JsonParser *p = json_parser_new();
            json_parser_load_from_data(p, agenttools::schema(), -1, nullptr);
            JsonNode *n = json_node_copy(json_parser_get_root(p));
            g_object_unref(p);
            return n;
        }();
        json_builder_set_member_name(b, "tools");
        json_builder_add_value(b, json_node_copy(schema));
    }
    json_builder_end_object(b);
    JsonGenerator *g = json_generator_new();
    JsonNode *root = json_builder_get_root(b);
    json_generator_set_root(g, root);
    gsize len = 0;
    gchar *body = json_generator_to_data(g, &len);
    json_node_unref(root);
    g_object_unref(g);
    g_object_unref(b);

    SoupMessage *msg = request(v->srv, "POST", v->srv->openai ? "/v1/chat/completions" : "/api/chat");
    if (!msg) {
        g_free(body);
        add_row(v, note("Not an address: " + addr(v->srv) + " (Settings → Services → " + v->srv->name + ").", "ollama-error"));
        v->steps = 0;
        if (v->busy_now) set_busy(v, false);       // (between the steps of the agent)
        return;
    }
    GBytes *bytes = g_bytes_new_take(body, len);
    soup_message_set_request_body_from_bytes(msg, "application/json", bytes);
    g_bytes_unref(bytes);
    v->cancel = g_cancellable_new();
    v->got_done = false;
    v->stopped = false;
    v->first_token = 0;
    v->pieces = 0;
    v->calls.clear();
    v->call_i = 0;
    if (fresh) v->turn = nullptr;                  // the steps of the agent stay under one answer
    v->think = v->think_label = nullptr;
    set_busy(v, true, "Waiting for " + v->model + "… (a model that is not loaded yet takes a while)");
    ++v->pending;
    soup_session_send_async(session(), msg, G_PRIORITY_DEFAULT, v->cancel, on_sent, v);
    g_object_unref(msg);
}

void stop_turn(View *v) {
    if (!v->busy_now) return;
    if (v->ok_box) {                               // it waits for Yes / No: no
        v->stopped = true;
        answer_ok(v, 0);
        return;
    }
    if (!v->cancel) return;
    v->stopped = true;
    g_cancellable_cancel(v->cancel);
}

// ---- files for the next message ----

void show_chips(View *v) {
    for (GtkWidget *c = gtk_widget_get_first_child(v->chips); c;) {
        GtkWidget *next = gtk_widget_get_next_sibling(c);
        gtk_box_remove(GTK_BOX(v->chips), c);
        c = next;
    }
    for (const auto &f : v->attach) {
        GtkWidget *chip = gtk_button_new();
        gtk_widget_add_css_class(chip, "ollama-chip");
        gtk_widget_set_focusable(chip, FALSE);
        GtkWidget *inner = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        if (picture_file(f)) gtk_box_append(GTK_BOX(inner), thumb(f, 20));
        gchar *base = g_path_get_basename(f.c_str());
        gtk_box_append(GTK_BOX(inner), gtk_label_new(base));
        g_free(base);
        gtk_box_append(GTK_BOX(inner), gtk_image_new_from_icon_name("window-close-symbolic"));
        gtk_button_set_child(GTK_BUTTON(chip), inner);
        gtk_widget_set_tooltip_text(chip, (f + "\nClick: leave it out").c_str());
        g_object_set_data_full(G_OBJECT(chip), "path", g_strdup(f.c_str()), g_free);
        g_signal_connect(chip, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer p) {
            auto *v = static_cast<View *>(p);
            std::string path = static_cast<const char *>(g_object_get_data(G_OBJECT(b), "path"));
            v->attach.erase(std::remove(v->attach.begin(), v->attach.end(), path), v->attach.end());
            show_chips(v);
        }), v);
        gtk_box_append(GTK_BOX(v->chips), chip);
    }
    gtk_widget_set_visible(v->chips, !v->attach.empty());
    update_status(v);
}

// The files into the message: text as its contents (in a code block with the file name), pictures as base64.
// What cannot go (too big, not text) is said and left out.
std::string picture_mime(const std::string &path) {
    std::string e = path.substr(path.rfind('.') + 1);
    for (char &c : e) c = static_cast<char>(g_ascii_tolower(c));
    return e == "jpg" ? "image/jpeg" : "image/" + e;
}

void pack_files(View *v, const std::vector<std::string> &files, std::string &text, std::vector<std::string> &images,
                std::vector<std::string> &mimes) {
    for (const auto &f : files) {
        gchar *data = nullptr;
        gsize len = 0;
        GError *e = nullptr;
        gchar *base = g_path_get_basename(f.c_str());
        std::string name = base;
        g_free(base);
        if (picture_file(f)) {
            GStatBuf st;
            if (g_stat(f.c_str(), &st) == 0 && static_cast<gsize>(st.st_size) > kMaxPicture) {
                add_row(v, note(name + ": the picture is too big (over 20 MB), left out.", "ollama-error"));
                continue;
            }
            if (!g_file_get_contents(f.c_str(), &data, &len, &e)) {
                add_row(v, note(name + ": " + (e ? e->message : "cannot read it"), "ollama-error"));
                g_clear_error(&e);
                continue;
            }
            gchar *b64 = g_base64_encode(reinterpret_cast<const guchar *>(data), len);
            images.push_back(b64);
            mimes.push_back(picture_mime(f));
            g_free(b64);
            g_free(data);
            continue;
        }
        if (g_file_test(f.c_str(), G_FILE_TEST_IS_DIR)) {
            add_row(v, note(name + ": a folder, left out (only files go into a message).", "ollama-error"));
            continue;
        }
        if (!g_file_get_contents(f.c_str(), &data, &len, &e)) {
            add_row(v, note(name + ": " + (e ? e->message : "cannot read it"), "ollama-error"));
            g_clear_error(&e);
            continue;
        }
        if (len > kMaxText) {
            add_row(v, note(name + ": too big for a message (over 256 KB), left out.", "ollama-error"));
        } else if (!g_utf8_validate(data, static_cast<gssize>(len), nullptr) || memchr(data, 0, len)) {
            add_row(v, note(name + ": not a text file, left out.", "ollama-error"));
        } else {
            std::string body(data, len);
            std::string fence = body.find("```") != std::string::npos ? "~~~~" : "```";
            text += "\n\nFile " + f + ":\n" + fence + "\n" + body + (body.empty() || body.back() == '\n' ? "" : "\n") + fence;
        }
        g_free(data);
    }
}

void send_message(View *v) {
    if (v->busy_now) return;
    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(v->input));
    GtkTextIter a, z;
    gtk_text_buffer_get_bounds(buf, &a, &z);
    gchar *raw = gtk_text_buffer_get_text(buf, &a, &z, FALSE);
    std::string text = raw;
    g_free(raw);
    while (!text.empty() && (text.back() == '\n' || text.back() == ' ')) text.pop_back();
    if (text.empty() && v->attach.empty()) return;
    if (v->model.empty()) {
        add_row(v, note(v->srv->openai ? "No model: choose one in the head (the server has none loaded?)."
                                       : "No model: choose one in the head (or get one: ollama pull qwen3).", "ollama-error"));
        return;
    }
    std::vector<std::string> files = v->attach;
    v->attach.clear();
    show_chips(v);
    gtk_text_buffer_set_text(buf, "", -1);
    v->turn = nullptr;
    add_row(v, user_bubble(text, files));
    v->steps = 0;
    Msg m{"user", text, {}, {}, {}, {}};
    pack_files(v, files, m.content, m.images, m.mimes);
    if (m.content.empty() && m.images.empty()) return;   // nothing of it could go
    v->history.push_back(std::move(m));
    start_request(v);
}

std::string welcome_text(const View *v) {
    std::string t = std::string("A model that runs on this computer (") + v->srv->name + " at " + addr(v->srv) +
                    "): nothing you write leaves it.\n"
                    "Copy (F5) in the other lister puts the selected files into the message: text files as their "
                    "contents, pictures for the models that see them.";
    if (agent(v))
        return t + "\nTools are on: the model looks at the files itself, in " + v->dir +
               " and wherever you send it. Reading, searching and listing folders run at once; writing, editing and "
               "commands wait for your Yes.";
    return t + " The model cannot open files or run anything itself" +
           (v->srv->openai ? " (Tools in the head let it)." : ".");
}

void new_conversation(View *v) {
    if (v->busy_now) {
        stop_turn(v);
        if (v->busy_now) v->discard = true;        // (a question to the user ends at once)
    }
    v->history.clear();
    v->always = false;
    v->speed = 0;
    v->context = 0;
    for (GtkWidget *c = gtk_widget_get_first_child(v->list); c;) {
        GtkWidget *next = gtk_widget_get_next_sibling(c);
        gtk_box_remove(GTK_BOX(v->list), c);
        c = next;
    }
    v->turn = v->think = v->think_label = nullptr;
    end_stream(v);
    v->welcome = note(welcome_text(v), "ollama-welcome");
    gtk_box_append(GTK_BOX(v->list), v->welcome);
    update_status(v);
    if (v->model.empty() && v->asked) {            // + after the server came up: its models again
        ++v->pending;
        load_models(v->srv, [v](const std::string &err) {
            --v->pending;
            if (v->dead) { release(v); return; }
            if (!err.empty()) add_row(v, note(err, "ollama-error"));
            else if (v->model.empty() && !v->srv->models.empty()) {
                v->model = v->srv->models.front().name;
                update_chip(v);
            }
        });
    }
    if (gtk_widget_get_root(v->input)) gtk_widget_grab_focus(v->input);
}

// ---- the choice of the model (in the head) ----

void fill_models(View *v, GtkWidget *box, GtkWidget *pop, const std::string &err) {
    for (GtkWidget *c = gtk_widget_get_first_child(box); c;) {
        GtkWidget *next = gtk_widget_get_next_sibling(c);
        gtk_box_remove(GTK_BOX(box), c);
        c = next;
    }
    GtkWidget *head = gtk_label_new(err.empty() ? "Select a model" : err.c_str());
    gtk_widget_add_css_class(head, err.empty() ? "dim-label" : "ollama-error");
    gtk_label_set_xalign(GTK_LABEL(head), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(head), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(head), 50);
    gtk_box_append(GTK_BOX(box), head);
    if (!err.empty()) return;
    if (v->srv->models.empty()) {
        GtkWidget *l = gtk_label_new(v->srv->openai ? "The server has no models." : "Ollama has no models yet. In a terminal: ollama pull qwen3");
        gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
        gtk_box_append(GTK_BOX(box), l);
        return;
    }
    GtkWidget *list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(list), TRUE);
    for (const auto &m : v->srv->models) {
        GtkWidget *line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
        GtkWidget *texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
        gtk_widget_set_hexpand(texts, TRUE);
        GtkWidget *n = gtk_label_new(m.name.c_str());
        gtk_label_set_xalign(GTK_LABEL(n), 0.0f);
        std::string desc = m.params;
        if (!m.quant.empty()) desc += (desc.empty() ? "" : "  ·  ") + m.quant;
        if (m.size > 0) desc += (desc.empty() ? "" : "  ·  ") + human_size(m.size);
        GtkWidget *d = gtk_label_new(desc.c_str());
        gtk_label_set_xalign(GTK_LABEL(d), 0.0f);
        gtk_widget_add_css_class(d, "dim-label");
        gtk_widget_add_css_class(d, "ollama-model-desc");
        gtk_box_append(GTK_BOX(texts), n);
        gtk_box_append(GTK_BOX(texts), d);
        gtk_box_append(GTK_BOX(line), texts);
        GtkWidget *tick = gtk_label_new(m.name == v->model ? "✓" : "");
        gtk_widget_add_css_class(tick, "ollama-tick");
        gtk_box_append(GTK_BOX(line), tick);
        gtk_list_box_append(GTK_LIST_BOX(list), line);
        g_object_set_data_full(G_OBJECT(gtk_widget_get_parent(line)), "name", g_strdup(m.name.c_str()), g_free);
    }
    g_object_set_data(G_OBJECT(list), "popover", pop);
    g_signal_connect(list, "row-activated", G_CALLBACK(+[](GtkListBox *l, GtkListBoxRow *row, gpointer pv) {
        auto *v = static_cast<View *>(pv);
        v->model = static_cast<const char *>(g_object_get_data(G_OBJECT(row), "name"));
        v->srv->model = v->model;
        if (g_save) g_save(kind_of(v->srv), v->model);
        update_chip(v);
        gtk_popover_popdown(GTK_POPOVER(g_object_get_data(G_OBJECT(l), "popover")));
    }), v);
    gtk_box_append(GTK_BOX(box), list);
}

// ---- downloading a model: Ollama /api/pull, from its library (qwen3, llama3.2:3b …) or from Hugging Face ----

// What was typed as Ollama wants it: a Hugging Face address (https://huggingface.co/USER/REPO, also of a .gguf file
// in it) → hf.co/USER/REPO[:QUANT], the quantisation taken from the name of the file (…-Q4_K_M.gguf → Q4_K_M).
std::string pull_name(std::string t) {
    while (!t.empty() && (t.back() == ' ' || t.back() == '/' || t.back() == '\n')) t.pop_back();
    while (!t.empty() && t.front() == ' ') t.erase(0, 1);
    for (const char *pre : {"https://huggingface.co/", "http://huggingface.co/", "https://hf.co/", "huggingface.co/"})
        if (t.rfind(pre, 0) == 0) {
            t = "hf.co/" + t.substr(std::strlen(pre));
            break;
        }
    if (t.rfind("hf.co/", 0) != 0) return t;
    std::string rest = t.substr(6);
    if (size_t q = rest.find('?'); q != std::string::npos) rest.resize(q);
    std::vector<std::string> parts;
    for (size_t a = 0; a <= rest.size();) {
        size_t b = rest.find('/', a);
        if (b == std::string::npos) b = rest.size();
        if (b > a) parts.push_back(rest.substr(a, b - a));
        a = b + 1;
    }
    if (parts.size() < 2) return t;
    std::string name = "hf.co/" + parts[0] + "/" + parts[1];
    if (parts[1].find(':') == std::string::npos && parts.size() > 2) {   // …/blob/main/Model-Q4_K_M.gguf
        std::string file = parts.back();
        std::string low = file;
        for (char &c : low) c = static_cast<char>(g_ascii_tolower(c));
        if (low.size() > 5 && low.compare(low.size() - 5, 5, ".gguf") == 0) {
            file.resize(file.size() - 5);
            size_t cut = file.find_last_of("-.");
            if (cut != std::string::npos && cut + 1 < file.size()) name += ":" + file.substr(cut + 1);
        }
    }
    return name;
}

// The row of the download may go with a new conversation: its parts are watched (weak pointers), forgotten at the end.
void pull_watch(View *v, bool on) {
    for (GtkWidget **w : {&v->pull_label, &v->pull_bar, &v->pull_btn})
        if (*w) {
            if (on) g_object_add_weak_pointer(G_OBJECT(*w), reinterpret_cast<gpointer *>(w));
            else g_object_remove_weak_pointer(G_OBJECT(*w), reinterpret_cast<gpointer *>(w));
        }
}

void pull_end(View *v) {
    if (v->pull_reader) {
        g_object_unref(v->pull_reader);
        v->pull_reader = nullptr;
    }
    g_clear_object(&v->pull_cancel);
    if (v->pull_btn) gtk_widget_set_visible(v->pull_btn, FALSE);
    if (!v->pull_label || !v->pull_bar) {          // the row went with a new conversation: the result as a line
        GtkWidget *l = note(v->pull_ok ? "Downloaded: " + v->pull_name + "." : v->pull_error.empty()
                            ? "Download of " + v->pull_name + " cancelled." : v->pull_error,
                            v->pull_ok ? "ollama-done" : "ollama-error");
        pull_watch(v, false);
        v->pull_label = v->pull_bar = v->pull_btn = nullptr;
        add_row(v, l);
    }
    if (v->pull_ok) {
        if (v->pull_label) {
            gtk_label_set_text(GTK_LABEL(v->pull_label), ("Downloaded: " + v->pull_name + ". It is the model of this tab now.").c_str());
            gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(v->pull_bar), 1.0);
        }
        v->model = v->srv->model = v->pull_name;
        if (g_save) g_save(kind_of(v->srv), v->model);
        update_chip(v);
        ++v->pending;
        load_models(v->srv, [v](const std::string &) {
            --v->pending;
            if (v->dead) release(v);
        });
    } else if (v->pull_label) {
        gtk_widget_set_visible(v->pull_bar, FALSE);
        gtk_label_set_text(GTK_LABEL(v->pull_label), v->pull_error.empty() ? ("Download of " + v->pull_name + " cancelled.").c_str()
                                                                           : v->pull_error.c_str());
        gtk_widget_add_css_class(v->pull_label, v->pull_error.empty() ? "ollama-done" : "ollama-error");
    }
    pull_watch(v, false);
    v->pull_label = v->pull_bar = v->pull_btn = nullptr;
    scroll_down(v);
}

void pull_read(View *v);

void pull_line(GObject *src, GAsyncResult *res, gpointer p) {
    auto *v = static_cast<View *>(p);
    GError *e = nullptr;
    gsize n = 0;
    char *line = g_data_input_stream_read_line_finish_utf8(G_DATA_INPUT_STREAM(src), res, &n, &e);
    --v->pending;
    if (v->dead) {
        g_free(line);
        g_clear_error(&e);
        release(v);
        return;
    }
    if (!line) {
        if (e && !g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED) && v->pull_error.empty())
            v->pull_error = std::string("The download broke off: ") + e->message;
        else if (!e && !v->pull_ok && v->pull_error.empty())
            v->pull_error = "The download broke off (Ollama ended it).";
        g_clear_error(&e);
        pull_end(v);
        return;
    }
    JsonParser *jp = json_parser_new();
    if (n > 0 && json_parser_load_from_data(jp, line, static_cast<gssize>(n), nullptr) &&
        JSON_NODE_HOLDS_OBJECT(json_parser_get_root(jp))) {
        JsonObject *o = json_node_get_object(json_parser_get_root(jp));
        std::string er = error_text(o);
        if (!er.empty()) v->pull_error = "Ollama cannot download " + v->pull_name + ": " + er;
        const char *st = jstr(o, "status");
        gint64 total = jint(o, "total"), done = jint(o, "completed");
        if (st && !std::strcmp(st, "success")) v->pull_ok = true;
        if (st && v->pull_label && v->pull_bar) {
            std::string t = "Downloading " + v->pull_name + ": ";
            if (total > 0) {
                double f = std::clamp(static_cast<double>(done) / total, 0.0, 1.0);
                gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(v->pull_bar), f);
                char buf[96];
                g_snprintf(buf, sizeof buf, "%.0f %%  (%s of %s)", f * 100, human_size(done).c_str(), human_size(total).c_str());
                t += buf;
            } else {
                t += st;                           // "pulling manifest", "verifying sha256 digest", "writing manifest"
                gtk_progress_bar_pulse(GTK_PROGRESS_BAR(v->pull_bar));
            }
            gtk_label_set_text(GTK_LABEL(v->pull_label), t.c_str());
        }
    }
    g_object_unref(jp);
    g_free(line);
    if (!v->pull_error.empty()) {
        pull_end(v);
        return;
    }
    pull_read(v);
}

void pull_read(View *v) {
    ++v->pending;
    g_data_input_stream_read_line_async(v->pull_reader, G_PRIORITY_DEFAULT, v->pull_cancel, pull_line, v);
}

void start_pull(View *v, const std::string &typed) {
    std::string name = pull_name(typed);
    if (name.empty()) return;
    if (v->pull_cancel) {
        add_row(v, note("A model is being downloaded already: one at a time.", "ollama-error"));
        return;
    }
    JsonBuilder *b = json_builder_new();
    json_builder_begin_object(b);
    json_builder_set_member_name(b, "model");
    json_builder_add_string_value(b, name.c_str());
    json_builder_set_member_name(b, "stream");
    json_builder_add_boolean_value(b, TRUE);
    json_builder_end_object(b);
    JsonGenerator *g = json_generator_new();
    JsonNode *root = json_builder_get_root(b);
    json_generator_set_root(g, root);
    gsize len = 0;
    gchar *body = json_generator_to_data(g, &len);
    json_node_unref(root);
    g_object_unref(g);
    g_object_unref(b);
    SoupMessage *msg = request(v->srv, "POST", "/api/pull");
    if (!msg) {
        g_free(body);
        add_row(v, note("Not an address: " + addr(v->srv), "ollama-error"));
        return;
    }
    GBytes *bytes = g_bytes_new_take(body, len);
    soup_message_set_request_body_from_bytes(msg, "application/json", bytes);
    g_bytes_unref(bytes);

    // the row of the download in the conversation: the text, the bar, Cancel
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_add_css_class(row, "ollama-pull");
    GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    v->pull_label = note("Downloading " + name + "…", "ollama-pull-text");
    gtk_widget_set_hexpand(v->pull_label, TRUE);
    gtk_box_append(GTK_BOX(top), v->pull_label);
    v->pull_btn = gtk_button_new_with_label("Cancel");
    gtk_widget_set_valign(v->pull_btn, GTK_ALIGN_CENTER);
    g_signal_connect(v->pull_btn, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) {
        auto *v = static_cast<View *>(p);
        if (v->pull_cancel) g_cancellable_cancel(v->pull_cancel);
    }), v);
    gtk_box_append(GTK_BOX(top), v->pull_btn);
    gtk_box_append(GTK_BOX(row), top);
    v->pull_bar = gtk_progress_bar_new();
    gtk_progress_bar_set_pulse_step(GTK_PROGRESS_BAR(v->pull_bar), 0.1);
    gtk_box_append(GTK_BOX(row), v->pull_bar);
    v->turn = nullptr;
    add_row(v, row);
    pull_watch(v, true);

    v->pull_name = name;
    v->pull_error.clear();
    v->pull_ok = false;
    v->pull_cancel = g_cancellable_new();
    ++v->pending;
    soup_session_send_async(session(), msg, G_PRIORITY_DEFAULT, v->pull_cancel, [](GObject *src, GAsyncResult *res, gpointer p) {
        auto *v = static_cast<View *>(p);
        GError *e = nullptr;
        GInputStream *s = soup_session_send_finish(SOUP_SESSION(src), res, &e);
        SoupMessage *m = soup_session_get_async_result_message(SOUP_SESSION(src), res);
        --v->pending;
        if (v->dead) {
            if (s) g_object_unref(s);
            g_clear_error(&e);
            release(v);
            return;
        }
        if (!s) {
            if (e && !g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED))
                v->pull_error = std::string("Ollama does not answer at ") + addr(v->srv) + " (" + e->message + ").";
            g_clear_error(&e);
            pull_end(v);
            return;
        }
        if (soup_message_get_status(m) != SOUP_STATUS_OK) {
            std::string why = body_error(s);
            g_object_unref(s);
            v->pull_error = "Ollama cannot download " + v->pull_name + (why.empty() ? "." : ": " + why);
            pull_end(v);
            return;
        }
        v->pull_reader = g_data_input_stream_new(s);
        g_object_unref(s);
        pull_read(v);
    }, v);
    g_object_unref(msg);
}

// ---- searching Hugging Face: its public API (no account), the GGUF models, most downloaded first; a card in the
// conversation: a click on a model shows its quantisations with their sizes, a click on one downloads it ----

using HfDone = void (*)(View *, GtkWidget *target, const std::string &id, JsonNode *root, const std::string &err);
struct HfJob { View *v; GWeakRef target; std::string id; HfDone done; };

// GET of a Hugging Face address; `done` only while the tab and `target` are still there.
void hf_get(View *v, const std::string &address, GtkWidget *target, const std::string &id, HfDone done) {
    SoupMessage *m = soup_message_new("GET", address.c_str());
    if (!m) return;
    auto *j = new HfJob{v, {}, id, done};
    g_weak_ref_init(&j->target, target);
    ++v->pending;
    soup_session_send_and_read_async(session(), m, G_PRIORITY_DEFAULT, nullptr, [](GObject *src, GAsyncResult *res, gpointer d) {
        auto *j = static_cast<HfJob *>(d);
        View *v = j->v;
        SoupMessage *msg = soup_session_get_async_result_message(SOUP_SESSION(src), res);
        GError *e = nullptr;
        GBytes *body = soup_session_send_and_read_finish(SOUP_SESSION(src), res, &e);
        --v->pending;
        auto *t = static_cast<GtkWidget *>(g_weak_ref_get(&j->target));
        if (!v->dead && t) {
            std::string err;
            JsonParser *p = json_parser_new();
            JsonNode *root = nullptr;
            if (!body) {
                err = std::string("Hugging Face does not answer (") + (e ? e->message : "?") + ").";
            } else if (soup_message_get_status(msg) != SOUP_STATUS_OK) {
                err = "Hugging Face answered " + std::to_string(soup_message_get_status(msg)) + ".";
            } else {
                gsize n = 0;
                const char *data = static_cast<const char *>(g_bytes_get_data(body, &n));
                if (json_parser_load_from_data(p, data, static_cast<gssize>(n), nullptr)) root = json_parser_get_root(p);
                else err = "Hugging Face sent something unreadable.";
            }
            j->done(v, t, j->id, root, err);
            g_object_unref(p);
        }
        if (t) g_object_unref(t);
        if (body) g_bytes_unref(body);
        g_clear_error(&e);
        g_weak_ref_clear(&j->target);
        delete j;
        if (v->dead) release(v);
    }, j);
    g_object_unref(m);
}

std::string count_text(gint64 n) {                 // 950 · 12.3k · 1.4M
    char buf[32];
    if (n >= 1000000) g_snprintf(buf, sizeof buf, "%.1fM", n / 1e6);
    else if (n >= 1000) g_snprintf(buf, sizeof buf, "%.1fk", n / 1e3);
    else g_snprintf(buf, sizeof buf, "%" G_GINT64_FORMAT, n);
    return buf;
}

// The quantisation of a GGUF file: "Qwen3-8B-Q4_K_M.gguf" → "Q4_K_M", "x-Q8_0-00001-of-00002.gguf" → "Q8_0" (*part:
// the number of the part of a split model, 0 = not split). "" = not a model (mmproj: the eyes of a vision model).
std::string quant_of(const std::string &path, int *part) {
    *part = 0;
    std::string f = path.substr(path.rfind('/') + 1), low = f;
    for (char &c : low) c = static_cast<char>(g_ascii_tolower(c));
    if (low.size() < 6 || low.compare(low.size() - 5, 5, ".gguf") != 0 || low.find("mmproj") != std::string::npos) return "";
    f.resize(f.size() - 5);
    // -00001-of-00003
    if (f.size() > 15 && f.compare(f.size() - 9, 4, "-of-") == 0 && f[f.size() - 15] == '-') {
        *part = std::atoi(f.c_str() + f.size() - 14);
        f.resize(f.size() - 15);
    }
    size_t cut = f.find_last_of("-.");
    std::string q = cut == std::string::npos ? f : f.substr(cut + 1);
    if (q.empty() || !(q[0] == 'Q' || q[0] == 'q' || q[0] == 'I' || q[0] == 'i' || q[0] == 'F' || q[0] == 'f' ||
                       q[0] == 'B' || q[0] == 'b')) {
        size_t slash = path.rfind('/');                   // the quantisation as a folder: Q4_K_M/model-00001-of-2.gguf
        if (slash != std::string::npos) {
            size_t a = path.rfind('/', slash - 1);
            q = path.substr(a == std::string::npos ? 0 : a + 1, slash - (a == std::string::npos ? 0 : a + 1));
        }
    }
    return q;
}

void hf_files(View *v, GtkWidget *box, const std::string &id, JsonNode *root, const std::string &err) {
    for (GtkWidget *c = gtk_widget_get_first_child(box); c;) {
        GtkWidget *next = gtk_widget_get_next_sibling(c);
        gtk_box_remove(GTK_BOX(box), c);
        c = next;
    }
    // parts: of a split model (0 = one file); folder: in a subfolder of the repository (Ollama takes only the top)
    struct Quant { std::string name; gint64 size = 0; int parts = 0; bool folder = false; };
    std::vector<Quant> quants;                               // in the order of their size
    if (err.empty() && root && JSON_NODE_HOLDS_OBJECT(root)) {
        JsonObject *o = json_node_get_object(root);
        if (json_object_has_member(o, "siblings") && JSON_NODE_HOLDS_ARRAY(json_object_get_member(o, "siblings"))) {
            JsonArray *a = json_object_get_array_member(o, "siblings");
            for (guint i = 0; i < json_array_get_length(a); ++i) {
                JsonNode *en = json_array_get_element(a, i);
                if (!JSON_NODE_HOLDS_OBJECT(en)) continue;
                JsonObject *f = json_node_get_object(en);
                const char *name = jstr(f, "rfilename");
                int part = 0;
                std::string q = name ? quant_of(name, &part) : "";
                if (q.empty()) continue;
                gint64 size = jint(f, "size");
                bool folder = std::strchr(name, '/') != nullptr;
                auto it = std::find_if(quants.begin(), quants.end(), [&q](const Quant &x) { return x.name == q; });
                if (it != quants.end() && it->folder && !folder && part == 0) {   // the same at the top: that one
                    *it = {q, size, 0, false};
                    continue;
                }
                if (it == quants.end()) quants.push_back({q, size, part > 0 ? 1 : 0, folder});
                else if (part > 0) {                     // the parts of a split model together
                    it->size += size;
                    ++it->parts;
                }
            }
        }
    }
    std::sort(quants.begin(), quants.end(), [](const Quant &a, const Quant &b) { return a.size < b.size; });
    bool any_split = false, any_whole = false;
    if (!err.empty() || quants.empty()) {
        gtk_box_append(GTK_BOX(box), note(!err.empty() ? err : "No GGUF files here (Ollama needs a GGUF model).",
                                          !err.empty() ? "ollama-error" : "ollama-done"));
        return;
    }
    GtkWidget *flow = gtk_flow_box_new();
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(flow), GTK_SELECTION_NONE);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(flow), 6);
    gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(flow), 4);
    gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(flow), 4);
    for (const auto &[q, size, parts, folder] : quants) {
        std::string label = q + (size > 0 ? "  ·  " + human_size(size) : std::string());
        GtkWidget *b = gtk_button_new_with_label(label.c_str());
        gtk_widget_add_css_class(b, "ollama-hf-quant");
        if (parts > 0 || folder) {                 // Ollama cannot pull a split model, nor one in a subfolder
            any_split = true;
            gtk_widget_set_sensitive(b, FALSE);
            gtk_widget_set_tooltip_text(b, parts > 0 ? ("Split into " + std::to_string(parts) + " files: Ollama cannot download it").c_str()
                                                     : "In a subfolder of the repository: Ollama takes only the files at its top");
            gtk_flow_box_append(GTK_FLOW_BOX(flow), b);
            continue;
        }
        any_whole = true;
        gtk_widget_set_tooltip_text(b, ("Download hf.co/" + id + ":" + q + " into Ollama").c_str());
        g_object_set_data_full(G_OBJECT(b), "name", g_strdup(("hf.co/" + id + ":" + q).c_str()), g_free);
        g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer p) {
            start_pull(static_cast<View *>(p), static_cast<const char *>(g_object_get_data(G_OBJECT(b), "name")));
        }), v);
        gtk_flow_box_append(GTK_FLOW_BOX(flow), b);
    }
    gtk_box_append(GTK_BOX(box), flow);
    if (any_split)
        gtk_box_append(GTK_BOX(box), note(any_whole ? "The grey ones are split into several files or lie in a subfolder: "
                                                      "Ollama cannot download those."
                                                    : "All of them are split into several files or lie in subfolders: Ollama "
                                                      "cannot download this model. "
                                                      "Try another repository of it (bartowski, lmstudio-community …).",
                                          "ollama-error"));
    GtkWidget *hint = note("Smaller = faster and less memory, bigger (Q6, Q8) = closer to the original. Q4_K_M is "
                           "a good start; the model should fit into the memory of the graphics card.", "ollama-model-desc");
    gtk_box_append(GTK_BOX(box), hint);
    scroll_down(v);
}

void hf_results(View *v, GtkWidget *card, const std::string &query, JsonNode *root, const std::string &err) {
    GtkWidget *head = gtk_widget_get_first_child(card);
    if (!err.empty()) {
        gtk_label_set_text(GTK_LABEL(head), err.c_str());
        gtk_widget_add_css_class(head, "ollama-error");
        return;
    }
    JsonArray *a = root && JSON_NODE_HOLDS_ARRAY(root) ? json_node_get_array(root) : nullptr;
    guint n = a ? json_array_get_length(a) : 0;
    gtk_label_set_text(GTK_LABEL(head), (n == 0 ? "Hugging Face: no GGUF models for “" + query + "”."
                                                : "Hugging Face: GGUF models for “" + query + "”, most downloaded first. "
                                                  "A click shows the sizes.").c_str());
    if (n == 0) return;
    GtkWidget *list = gtk_list_box_new();
    gtk_widget_add_css_class(list, "ollama-hf-list");
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(list), TRUE);
    for (guint i = 0; i < n; ++i) {
        JsonNode *en = json_array_get_element(a, i);
        if (!JSON_NODE_HOLDS_OBJECT(en)) continue;
        JsonObject *m = json_node_get_object(en);
        const char *id = jstr(m, "id");
        if (!id) id = jstr(m, "modelId");
        if (!id) continue;
        GtkWidget *item = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
        GtkWidget *line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        GtkWidget *name = gtk_label_new(id);
        gtk_label_set_xalign(GTK_LABEL(name), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_MIDDLE);
        gtk_widget_set_hexpand(name, TRUE);
        gtk_box_append(GTK_BOX(line), name);
        std::string stats = count_text(jint(m, "downloads")) + " downloads   ♥ " + count_text(jint(m, "likes"));
        GtkWidget *st = gtk_label_new(stats.c_str());
        gtk_widget_add_css_class(st, "dim-label");
        gtk_widget_add_css_class(st, "ollama-model-desc");
        gtk_box_append(GTK_BOX(line), st);
        gtk_box_append(GTK_BOX(item), line);
        GtkWidget *files = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);   // its quantisations, after a click
        gtk_widget_add_css_class(files, "ollama-hf-files");
        gtk_widget_set_visible(files, FALSE);
        gtk_box_append(GTK_BOX(item), files);
        gtk_list_box_append(GTK_LIST_BOX(list), item);
        GtkWidget *row = gtk_widget_get_parent(item);
        g_object_set_data_full(G_OBJECT(row), "id", g_strdup(id), g_free);
        g_object_set_data(G_OBJECT(row), "files", files);
    }
    g_signal_connect(list, "row-activated", G_CALLBACK(+[](GtkListBox *, GtkListBoxRow *row, gpointer p) {
        auto *v = static_cast<View *>(p);
        auto *files = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(row), "files"));
        std::string id = static_cast<const char *>(g_object_get_data(G_OBJECT(row), "id"));
        bool show = !gtk_widget_get_visible(files);
        gtk_widget_set_visible(files, show);
        if (!show || gtk_widget_get_first_child(files)) return;   // read once
        gtk_box_append(GTK_BOX(files), note("Reading its files…", "ollama-done"));
        hf_get(v, "https://huggingface.co/api/models/" + id + "?blobs=true", files, id, hf_files);
    }), v);
    gtk_box_append(GTK_BOX(card), list);
    scroll_down(v);
}

void hf_search(View *v, const std::string &query) {
    GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_add_css_class(card, "ollama-pull");
    gtk_box_append(GTK_BOX(card), note("Searching Hugging Face for “" + query + "”…", "ollama-pull-text"));
    v->turn = nullptr;
    add_row(v, card);
    gchar *q = g_uri_escape_string(query.c_str(), nullptr, FALSE);
    hf_get(v, std::string("https://huggingface.co/api/models?filter=gguf&sort=downloads&direction=-1&limit=20&search=") + q,
           card, query, hf_results);
    g_free(q);
}

// What was typed: an address or NAME:TAG / USER/REPO is downloaded, plain words are searched for on Hugging Face.
bool looks_like_model(const std::string &t) {
    return t.find_first_of("/:") != std::string::npos;
}

// The bottom of the choice of the model: Ollama: a field to download one; Radiance: where its models come from.
GtkWidget *download_part(View *v, GtkWidget *pop) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_add_css_class(box, "ollama-download");
    GtkWidget *head = gtk_label_new(v->srv->openai ? "More models" : "Download a model");
    gtk_widget_add_css_class(head, "dim-label");
    gtk_label_set_xalign(GTK_LABEL(head), 0.0f);
    gtk_box_append(GTK_BOX(box), head);
    if (v->srv->openai) {
        GtkWidget *l = gtk_label_new("The models of this server are set in its own configuration. radiance: "
                                     "model: ORG/REPO in radiance.yaml downloads it from Hugging Face "
                                     "(or rad-convert packs a GGUF into .rad); then start the server again.");
        gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
        gtk_label_set_wrap(GTK_LABEL(l), TRUE);
        gtk_label_set_max_width_chars(GTK_LABEL(l), 50);
        gtk_widget_add_css_class(l, "ollama-model-desc");
        gtk_box_append(GTK_BOX(box), l);
        return box;
    }
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *e = gtk_entry_new();
    gtk_widget_set_hexpand(e, TRUE);
    gtk_editable_set_width_chars(GTK_EDITABLE(e), 34);
    gtk_entry_set_placeholder_text(GTK_ENTRY(e), "search Hugging Face · qwen3:8b · a Hugging Face link");
    gtk_widget_set_tooltip_text(e, "Words (qwen, gemma coder …): Search looks for GGUF models on Hugging Face (also Enter).\n"
                                   "Download: a model of the Ollama library (qwen3, gemma3:12b …), or one of Hugging Face: "
                                   "hf.co/USER/REPO:Q4_K_M, or simply the address of its page or of its .gguf file "
                                   "(with / or : Enter downloads it).");
    GtkWidget *find = gtk_button_new_with_label("Search");
    gtk_widget_set_tooltip_text(find, "Search Hugging Face for GGUF models");
    g_object_set_data(G_OBJECT(find), "entry", e);
    g_object_set_data(G_OBJECT(find), "popover", pop);
    auto search = +[](GtkWidget *w, gpointer p) {
        auto *v = static_cast<View *>(p);
        auto *e = GTK_WIDGET(g_object_get_data(G_OBJECT(w), "entry"));
        std::string t = gtk_editable_get_text(GTK_EDITABLE(e));
        while (!t.empty() && t.back() == ' ') t.pop_back();
        while (!t.empty() && t.front() == ' ') t.erase(0, 1);
        if (t.empty()) return;
        gtk_popover_popdown(GTK_POPOVER(g_object_get_data(G_OBJECT(w), "popover")));
        hf_search(v, t);
    };
    g_signal_connect(find, "clicked", G_CALLBACK(search), v);
    GtkWidget *go = gtk_button_new_with_label("Download");
    g_object_set_data(G_OBJECT(go), "entry", e);
    g_object_set_data(G_OBJECT(go), "popover", pop);
    auto start = +[](GtkWidget *w, gpointer p) {
        auto *v = static_cast<View *>(p);
        auto *e = GTK_WIDGET(g_object_get_data(G_OBJECT(w), "entry"));
        std::string t = gtk_editable_get_text(GTK_EDITABLE(e));
        if (pull_name(t).empty()) return;
        gtk_popover_popdown(GTK_POPOVER(g_object_get_data(G_OBJECT(w), "popover")));
        start_pull(v, t);
    };
    g_signal_connect(go, "clicked", G_CALLBACK(start), v);
    g_object_set_data(G_OBJECT(e), "entry", e);
    g_object_set_data(G_OBJECT(e), "popover", pop);
    g_object_set_data(G_OBJECT(e), "start", reinterpret_cast<gpointer>(start));
    g_object_set_data(G_OBJECT(e), "search", reinterpret_cast<gpointer>(search));
    g_signal_connect(e, "activate", G_CALLBACK(+[](GtkEntry *e, gpointer p) {
        std::string t = gtk_editable_get_text(GTK_EDITABLE(e));
        auto f = reinterpret_cast<void (*)(GtkWidget *, gpointer)>(g_object_get_data(G_OBJECT(e), looks_like_model(t) ? "start" : "search"));
        f(GTK_WIDGET(e), p);
    }), v);
    gtk_box_append(GTK_BOX(row), e);
    gtk_box_append(GTK_BOX(row), find);
    gtk_box_append(GTK_BOX(row), go);
    gtk_box_append(GTK_BOX(box), row);
    return box;
}

void show_models(View *v, GtkWidget *button) {
    GtkWidget *pop = gtk_popover_new();
    gtk_widget_set_parent(pop, button);
    gtk_widget_add_css_class(pop, "ollama-models");
    g_signal_connect(pop, "closed", G_CALLBACK(+[](GtkPopover *p, gpointer) {
        g_idle_add_once([](gpointer w) { gtk_widget_unparent(GTK_WIDGET(w)); g_object_unref(w); }, g_object_ref(p));
    }), nullptr);
    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);   // the models (filled again when they come)
    gtk_box_append(GTK_BOX(outer), box);
    gtk_box_append(GTK_BOX(outer), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    gtk_box_append(GTK_BOX(outer), download_part(v, pop));
    gtk_popover_set_child(GTK_POPOVER(pop), outer);
    fill_models(v, box, pop, v->srv->known ? "" : std::string("Asking ") + v->srv->name + "…");
    gtk_popover_popup(GTK_POPOVER(pop));
    // the list again (a model pulled meanwhile); the popover may be closed by then. The same models: left as they
    // are (a list taken away under the mouse confused the focus of the popover)
    std::vector<std::string> shown;
    if (v->srv->known)
        for (const auto &m : v->srv->models) shown.push_back(m.name);
    GWeakRef *weak = g_new0(GWeakRef, 1);
    g_weak_ref_init(weak, box);
    ++v->pending;
    load_models(v->srv, [v, weak, pop, shown](const std::string &err) {
        --v->pending;
        GtkWidget *box = GTK_WIDGET(g_weak_ref_get(weak));
        g_weak_ref_clear(weak);
        g_free(weak);
        if (v->dead) {
            if (box) g_object_unref(box);
            release(v);
            return;
        }
        std::vector<std::string> now;
        for (const auto &m : v->srv->models) now.push_back(m.name);
        if (v->model.empty() && !now.empty()) {    // the server came up after the tab opened
            v->model = now.front();
            update_chip(v);
        }
        if (box) {
            if (!err.empty() || now != shown || shown.empty()) fill_models(v, box, pop, err);
            g_object_unref(box);
        }
    });
}

// ---- dictation (as in the Claude tab) ----

void mic_state(View *v) {
    if (!v->mic) return;
    bool rec = listen::recording(v->listen), writing = listen::writing(v->listen);
    gtk_widget_remove_css_class(v->mic, "recording");
    if (rec) {
        gtk_widget_add_css_class(v->mic, "recording");
        gtk_widget_set_tooltip_text(v->mic, "Recording… click again to write it down");
    } else {
        gtk_widget_set_tooltip_text(v->mic, writing ? "Writing it down…" : "Dictate: click, speak, click again (Ctrl+M)");
    }
    gtk_widget_set_sensitive(v->mic, rec || !v->listen);
}

void mic_click(View *v) {
    if (v->listen) {
        if (listen::recording(v->listen)) listen::stop(v->listen);
        return;
    }
    std::string model = claudepane::voice_model();
    if (model.empty()) {
        add_row(v, note("No Whisper model (Settings → Services → Speech).", "ollama-error"));
        return;
    }
    v->heard = false;
    std::string err;
    v->listen = listen::start(model, claudepane::voice_language(),
        [v](const std::string &text) {
            std::string out = listen::clean(text);
            if (out.empty()) return;
            GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(v->input));
            GtkTextIter end;
            gtk_text_buffer_get_end_iter(buf, &end);
            if (gtk_text_buffer_get_char_count(buf) > 0) out = " " + out;
            gtk_text_buffer_insert(buf, &end, out.c_str(), -1);
            if (gtk_widget_get_root(v->input)) gtk_widget_grab_focus(v->input);
            v->heard = true;
        },
        [v](bool done) {
            if (done) v->listen = nullptr;         // the session is gone after this call
            mic_state(v);
            gtk_widget_set_visible(v->busy, v->busy_now || v->listen);
            if (v->listen)
                gtk_label_set_text(GTK_LABEL(v->busy_label), listen::recording(v->listen)
                                   ? "Recording… click the microphone to write it down" : "Writing down what you said…");
        }, &err);
    if (!v->listen) {
        add_row(v, note("Cannot record: " + err, "ollama-error"));
        return;
    }
    mic_state(v);
    gtk_widget_set_visible(v->busy, TRUE);
    gtk_label_set_text(GTK_LABEL(v->busy_label), "Recording… click the microphone to write it down");
}

gboolean on_input_key(GtkEventControllerKey *, guint key, guint, GdkModifierType st, gpointer p) {
    auto *v = static_cast<View *>(p);
    if ((key == GDK_KEY_Return || key == GDK_KEY_KP_Enter) && !(st & GDK_SHIFT_MASK)) {
        send_message(v);
        return TRUE;
    }
    if ((key == GDK_KEY_m || key == GDK_KEY_M) && (st & GDK_CONTROL_MASK) && v->mic) {
        mic_click(v);
        return TRUE;
    }
    if (key == GDK_KEY_Escape && v->busy_now) {
        stop_turn(v);
        return TRUE;
    }
    return FALSE;
}

GtkWidget *head_button(const char *icon, const char *tip, GCallback cb, View *v) {
    GtkWidget *b = gtk_button_new_from_icon_name(icon);
    gtk_widget_add_css_class(b, "flat");
    gtk_widget_set_focusable(b, FALSE);
    gtk_widget_set_tooltip_text(b, tip);
    g_signal_connect(b, "clicked", cb, v);
    return b;
}

void on_destroy(GtkWidget *, gpointer p) {
    auto *v = static_cast<View *>(p);
    v->dead = true;
    if (v->cancel) g_cancellable_cancel(v->cancel);
    if (v->pull_cancel) g_cancellable_cancel(v->pull_cancel);
    pull_watch(v, false);
    v->pull_label = v->pull_bar = v->pull_btn = nullptr;
    if (v->listen) listen::abandon(v->listen);
    v->listen = nullptr;
    release(v);
}

void ensure_css() {
    static bool done = false;
    if (done) return;
    done = true;
    GtkCssProvider *cp = gtk_css_provider_new();
    gtk_css_provider_load_from_string(cp,
        /* the same look as the Claude tab; the colour of the theme instead of Claude's */
        ".ollama-head { padding: 0 10px; }"
        ".ollama-head .ollama-name { font-weight: 700; }"
        ".ollama-head .title { opacity: 0.65; }"
        ".ollama-list { padding: 12px 14px; }"
        ".ollama-welcome { opacity: 0.6; margin: 6px 0; }"
        ".ollama-user { background: alpha(currentColor, 0.09); border-radius: 14px; padding: 8px 14px;"
        "  margin: 14px 0 8px 60px; }"
        ".ollama-thumb { border-radius: 8px; }"
        ".ollama-file { opacity: 0.8; }"
        ".ollama-answer { margin: 4px 0 6px 0; }"
        ".ollama-mark { min-width: 14px; min-height: 14px; border-radius: 7px; background: @theme_selected_bg_color;"
        "  margin-top: 5px; }"
        ".ollama-text { margin: 3px 0; }"
        ".ollama-think > title { opacity: 0.6; }"
        ".ollama-think-text { opacity: 0.6; font-size: 0.92em; padding: 4px 0 6px 18px; }"
        ".ollama-done { opacity: 0.45; font-size: 0.9em; margin: 4px 0 2px 0; }"
        ".ollama-error { color: @error_color; margin: 6px 0; }"
        ".ollama-busy { padding: 4px 14px; opacity: 0.7; }"
        ".ollama-chips { padding: 4px 10px 0 10px; }"
        ".ollama-chip { padding: 2px 8px; min-height: 0; font-size: 0.9em; }"
        ".ollama-chip .ollama-thumb { border-radius: 5px; }"
        ".ollama-inputbox { padding: 6px 10px 10px 10px; border-top: 1px solid alpha(currentColor, 0.15); }"
        ".ollama-composer > entry.ollama-frame { min-height: 44px; }"
        ".ollama-composer:focus-within > entry.ollama-frame { outline: 2px solid alpha(@theme_selected_bg_color, 0.7);"
        "  outline-offset: -2px; }"
        ".pane.active.ollama-pane { border-color: @theme_selected_bg_color; }"
        ".ollama-input { background: none; border: none; }"
        ".ollama-input textview, .ollama-input textview text { background: transparent; }"
        ".ollama-placeholder { opacity: 0.45; }"
        ".ollama-chip-btn { min-height: 30px; padding: 0 10px; border-radius: 6px; background: alpha(currentColor, 0.08);"
        "  font-size: 0.92em; box-shadow: none; }"
        ".ollama-head .ollama-chip-btn { min-height: 0; padding: 4px 10px; }"
        ".ollama-head .ollama-chip-btn:checked { background: alpha(@theme_selected_bg_color, 0.45); }"
        ".ollama-tool { margin: 1px 0; }"
        ".ollama-tool > expander > title { opacity: 0.7; font-size: 0.92em; }"
        ".ollama-tool-out { font-family: monospace; font-size: 0.88em; opacity: 0.8; padding: 4px 0 6px 18px; }"
        ".ollama-ask { margin: 4px 0 8px 0; padding: 8px 12px; border-radius: 8px; background: alpha(currentColor, 0.06); }"
        ".ollama-ask-title { font-weight: 700; }"
        ".ollama-ask-preview { font-family: monospace; font-size: 0.9em; }"
        ".ollama-models list { background: none; }"
        ".ollama-download { padding: 2px 4px; }"
        ".ollama-hf-list { background: none; }"
        ".ollama-hf-list row { padding: 5px 8px; border-radius: 6px; }"
        ".ollama-hf-files { padding: 6px 0 4px 12px; }"
        ".ollama-hf-quant { padding: 2px 10px; min-height: 0; font-size: 0.92em; }"
        ".ollama-pull { margin: 8px 0; padding: 8px 12px; border-radius: 8px; background: alpha(currentColor, 0.06); }"
        ".ollama-models row { padding: 6px 10px; border-radius: 6px; }"
        ".ollama-model-desc { font-size: 0.85em; }"
        ".ollama-tick { color: @theme_selected_bg_color; font-weight: 700; }"
        ".ollama-send { min-width: 52px; min-height: 44px; padding: 0; border-radius: 6px;"
        "  background: @theme_selected_bg_color; color: @theme_selected_fg_color; }"
        ".ollama-composer button.ollama-mic { min-width: 34px; min-height: 34px; padding: 0; margin-bottom: 5px;"
        "  border-radius: 6px; opacity: 0.75; box-shadow: none; }"
        ".ollama-composer button.ollama-mic:hover { opacity: 1; background: alpha(currentColor, 0.1); }"
        ".ollama-composer button.ollama-mic.recording, .ollama-composer button.ollama-mic.recording:hover {"
        "  opacity: 1; background: @error_color; color: white; }");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(cp);
}

View *view_of(FilePanel *tab) {
    GtkWidget *root = tab ? tab->chat_widget() : nullptr;
    return root ? static_cast<View *>(g_object_get_data(G_OBJECT(root), "ollama-view")) : nullptr;
}

}  // namespace

GtkWidget *create(FilePanel *panel, const std::string &pk) {
    ensure_css();
    auto *v = new View;
    v->panel = panel;
    v->srv = server_of(pk);
    if (!v->srv) v->srv = &g_srv[0];
    size_t colon = pk.find(':');
    v->dir = colon != std::string::npos && colon + 1 < pk.size() ? pk.substr(colon + 1) : g_get_home_dir();
    if (!g_file_test(v->dir.c_str(), G_FILE_TEST_IS_DIR)) v->dir = g_get_home_dir();
    v->model = v->srv->model;
    v->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(v->root, "ollama-root");   // main.cc gives it the font of the lists

    // the head: as high as the path line of the lister, where it stands
    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_add_css_class(head, "ollama-head");
    GtkWidget *name = gtk_label_new(v->srv->name);
    gtk_widget_add_css_class(name, "ollama-name");
    gtk_box_append(GTK_BOX(head), name);
    v->title = gtk_label_new("");
    gtk_widget_add_css_class(v->title, "title");
    gtk_label_set_xalign(GTK_LABEL(v->title), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(v->title), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(v->title, TRUE);
    gtk_widget_set_tooltip_text(v->title, v->dir.c_str());
    gtk_box_append(GTK_BOX(head), v->title);
    v->model_btn = gtk_button_new();
    {
        GtkWidget *inner = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        GtkWidget *lbl = gtk_label_new("");
        gtk_box_append(GTK_BOX(inner), lbl);
        gtk_box_append(GTK_BOX(inner), gtk_image_new_from_icon_name("pan-down-symbolic"));
        gtk_button_set_child(GTK_BUTTON(v->model_btn), inner);
        g_object_set_data(G_OBJECT(v->model_btn), "label", lbl);
    }
    gtk_widget_add_css_class(v->model_btn, "ollama-chip-btn");
    gtk_widget_set_focusable(v->model_btn, FALSE);
    gtk_widget_set_valign(v->model_btn, GTK_ALIGN_CENTER);
    gtk_widget_set_tooltip_text(v->model_btn, (std::string("The model of this tab (the models ") + v->srv->name + " has)").c_str());
    g_signal_connect(v->model_btn, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer p) {
        show_models(static_cast<View *>(p), GTK_WIDGET(b));
    }), v);
    if (v->srv->openai) {                          // the agent: the model calls the tools of agenttools.cc
        v->tools_btn = gtk_toggle_button_new_with_label("Tools");
        gtk_widget_add_css_class(v->tools_btn, "ollama-chip-btn");
        gtk_widget_set_focusable(v->tools_btn, FALSE);
        gtk_widget_set_valign(v->tools_btn, GTK_ALIGN_CENTER);
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(v->tools_btn), v->tools_on);
        gtk_widget_set_tooltip_text(v->tools_btn,
            "On: the model reads, searches and lists the files of this folder by itself; writing, editing "
            "and commands wait for your Yes.\nOff: only the conversation (the model needs tool calling).");
        g_signal_connect(v->tools_btn, "toggled", G_CALLBACK(+[](GtkToggleButton *b, gpointer p) {
            auto *v = static_cast<View *>(p);
            v->tools_on = gtk_toggle_button_get_active(b);
            if (v->welcome) gtk_label_set_text(GTK_LABEL(v->welcome), welcome_text(v).c_str());
        }), v);
        gtk_box_append(GTK_BOX(head), v->tools_btn);
    }
    gtk_box_append(GTK_BOX(head), v->model_btn);
    v->stop = head_button("opusfm-pause-symbolic", "Stop (Esc)", G_CALLBACK(+[](GtkButton *, gpointer p) {
        stop_turn(static_cast<View *>(p));
    }), v);
    gtk_widget_set_visible(v->stop, FALSE);
    gtk_box_append(GTK_BOX(head), v->stop);
    gtk_box_append(GTK_BOX(head), head_button("opusfm-add-symbolic", "New conversation", G_CALLBACK(+[](GtkButton *, gpointer p) {
        new_conversation(static_cast<View *>(p));
    }), v));
    gtk_box_append(GTK_BOX(v->root), head);
    g_signal_connect(head, "map", G_CALLBACK(+[](GtkWidget *w, gpointer p) {
        auto *v = static_cast<View *>(p);
        if (!v->panel) return;
        gtk_widget_set_size_request(w, -1, v->panel->path_row_height());
        GtkWidget *box = gtk_widget_get_parent(w);
        if (FilePanel::path_at_bottom_) {
            gtk_box_reorder_child_after(GTK_BOX(box), w, gtk_widget_get_last_child(box));
            gtk_widget_set_margin_top(w, 4);
            gtk_widget_set_margin_bottom(w, 0);
        } else {
            gtk_box_reorder_child_after(GTK_BOX(box), w, nullptr);
            gtk_widget_set_margin_bottom(w, 4);
            gtk_widget_set_margin_top(w, 0);
        }
    }), v);

    {   // a strip like the column titles of the lister: how files come in
        GtkSelectionModel *empty = GTK_SELECTION_MODEL(gtk_no_selection_new(G_LIST_MODEL(gtk_string_list_new(nullptr))));
        GtkWidget *strip = gtk_column_view_new(empty);
        gtk_widget_set_focusable(strip, FALSE);
        gtk_widget_set_vexpand(strip, FALSE);
        GtkListItemFactory *f = gtk_signal_list_item_factory_new();
        GtkColumnViewColumn *col = gtk_column_view_column_new(
            "Copy (F5) in the other lister puts the selected files into the message", f);
        gtk_column_view_column_set_expand(col, TRUE);
        gtk_column_view_append_column(GTK_COLUMN_VIEW(strip), col);
        g_object_unref(col);
        gtk_box_append(GTK_BOX(v->root), strip);
    }

    v->list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_add_css_class(v->list, "ollama-list");
    v->scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(v->scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(v->scroll), v->list);
    gtk_widget_set_vexpand(v->scroll, TRUE);
    gtk_box_append(GTK_BOX(v->root), v->scroll);

    v->busy = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_add_css_class(v->busy, "ollama-busy");
    GtkWidget *spin = gtk_spinner_new();
    gtk_spinner_start(GTK_SPINNER(spin));
    v->busy_label = gtk_label_new("");
    gtk_label_set_ellipsize(GTK_LABEL(v->busy_label), PANGO_ELLIPSIZE_END);
    gtk_box_append(GTK_BOX(v->busy), spin);
    gtk_box_append(GTK_BOX(v->busy), v->busy_label);
    gtk_widget_set_visible(v->busy, FALSE);
    gtk_box_append(GTK_BOX(v->root), v->busy);

    v->chips = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_add_css_class(v->chips, "ollama-chips");
    gtk_widget_set_visible(v->chips, FALSE);
    gtk_box_append(GTK_BOX(v->root), v->chips);

    // the input as in the Claude tab: an entry as the frame, over it the text, the emoji and the microphone
    GtkWidget *ibox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(ibox, "ollama-inputbox");
    GtkWidget *irow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_append(GTK_BOX(ibox), irow);
    GtkWidget *frame = gtk_overlay_new();
    gtk_widget_set_hexpand(frame, TRUE);
    gtk_widget_add_css_class(frame, "ollama-composer");
    GtkWidget *look = gtk_entry_new();
    gtk_widget_add_css_class(look, "ollama-frame");
    gtk_widget_set_focusable(look, FALSE);
    gtk_widget_set_can_focus(look, FALSE);
    gtk_widget_set_can_target(look, FALSE);
    gtk_editable_set_width_chars(GTK_EDITABLE(look), 1);
    gtk_overlay_set_child(GTK_OVERLAY(frame), look);
    GtkWidget *composer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_overlay_add_overlay(GTK_OVERLAY(frame), composer);
    gtk_overlay_set_measure_overlay(GTK_OVERLAY(frame), composer, TRUE);
    gtk_box_append(GTK_BOX(irow), frame);
    {
        GtkGesture *g = gtk_gesture_click_new();
        g_signal_connect(g, "pressed", G_CALLBACK(+[](GtkGestureClick *, int, double, double, gpointer p) {
            auto *v = static_cast<View *>(p);
            if (v->input && !gtk_widget_has_focus(v->input)) gtk_widget_grab_focus(v->input);
        }), v);
        gtk_widget_add_controller(frame, GTK_EVENT_CONTROLLER(g));
    }
    constexpr int kPadX = 10, kPadY = 4;
    v->input = gtk_text_view_new();
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(v->input), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(v->input), kPadX);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(v->input), 4);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(v->input), kPadY);
    gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(v->input), kPadY);
    GtkWidget *isw = gtk_scrolled_window_new();
    gtk_widget_add_css_class(isw, "ollama-input");
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(isw), GTK_POLICY_NEVER, GTK_POLICY_EXTERNAL);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(isw), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(isw), 220);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(isw), v->input);
    gtk_widget_set_hexpand(isw, TRUE);
    g_signal_connect(v->input, "map", G_CALLBACK(+[](GtkWidget *w, gpointer sw) {   // at least one line high
        PangoLayout *l = gtk_widget_create_pango_layout(w, "Ag");
        int h = 0;
        pango_layout_get_pixel_size(l, nullptr, &h);
        g_object_unref(l);
        h += gtk_text_view_get_top_margin(GTK_TEXT_VIEW(w)) + gtk_text_view_get_bottom_margin(GTK_TEXT_VIEW(w));
        gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(sw), h);
    }), isw);
    GtkWidget *overlay = gtk_overlay_new();
    gtk_overlay_set_child(GTK_OVERLAY(overlay), isw);
    v->hint = gtk_label_new(kHint);
    gtk_widget_add_css_class(v->hint, "ollama-placeholder");
    gtk_label_set_ellipsize(GTK_LABEL(v->hint), PANGO_ELLIPSIZE_END);
    gtk_label_set_xalign(GTK_LABEL(v->hint), 0.0f);
    gtk_widget_set_halign(v->hint, GTK_ALIGN_FILL);
    gtk_widget_set_valign(v->hint, GTK_ALIGN_START);
    gtk_widget_set_margin_start(v->hint, kPadX);
    gtk_widget_set_margin_top(v->hint, kPadY);
    gtk_widget_set_can_target(v->hint, FALSE);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), v->hint);
    gtk_widget_set_hexpand(overlay, TRUE);
    gtk_widget_set_valign(overlay, GTK_ALIGN_CENTER);
    g_signal_connect(gtk_text_view_get_buffer(GTK_TEXT_VIEW(v->input)), "changed",
                     G_CALLBACK(+[](GtkTextBuffer *b, gpointer h) {
        gtk_widget_set_visible(GTK_WIDGET(h), gtk_text_buffer_get_char_count(b) == 0);
    }), v->hint);
    GtkEventController *k = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(k, GTK_PHASE_CAPTURE);
    g_signal_connect(k, "key-pressed", G_CALLBACK(on_input_key), v);
    gtk_widget_add_controller(v->input, k);
    gtk_box_append(GTK_BOX(composer), overlay);
    bool mic_ok = claudepane::voice_available() && !claudepane::voice_model().empty();
    {
        GtkWidget *emo = emojibtn::button([v](const char *text) {
            GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(v->input));
            gtk_text_buffer_insert_at_cursor(b, text, -1);
        }, [v] { gtk_widget_grab_focus(v->input); });
        gtk_widget_add_css_class(emo, "ollama-mic");
        gtk_widget_set_valign(emo, GTK_ALIGN_END);
        gtk_box_append(GTK_BOX(composer), emo);
        if (!mic_ok) gtk_widget_set_margin_end(emo, 5);
    }
    if (mic_ok) {
        v->mic = gtk_button_new_from_icon_name("opusfm-mic-symbolic");
        gtk_widget_add_css_class(v->mic, "ollama-mic");
        gtk_widget_add_css_class(v->mic, "flat");
        gtk_widget_set_focusable(v->mic, FALSE);
        g_signal_connect(v->mic, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) { mic_click(static_cast<View *>(p)); }), v);
        mic_state(v);
        gtk_widget_set_valign(v->mic, GTK_ALIGN_END);
        gtk_widget_set_margin_end(v->mic, 5);
        gtk_box_append(GTK_BOX(composer), v->mic);
    }
    v->send = gtk_button_new_from_icon_name("opusfm-send-symbolic");
    gtk_widget_set_tooltip_text(v->send, "Send (Enter)");
    gtk_widget_add_css_class(v->send, "ollama-send");
    gtk_widget_set_valign(v->send, GTK_ALIGN_END);
    g_signal_connect(v->send, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) { send_message(static_cast<View *>(p)); }), v);
    gtk_box_append(GTK_BOX(irow), v->send);
    gtk_box_append(GTK_BOX(v->root), ibox);
    v->ibox = ibox;

    v->status = gtk_label_new("");
    gtk_widget_add_css_class(v->status, "pane-status");
    gtk_label_set_xalign(GTK_LABEL(v->status), 0.5f);
    gtk_widget_set_hexpand(v->status, TRUE);
    gtk_label_set_ellipsize(GTK_LABEL(v->status), PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_width_chars(GTK_LABEL(v->status), 1);
    gtk_widget_set_margin_start(v->status, 6);
    gtk_widget_set_margin_end(v->status, 6);
    gtk_box_append(GTK_BOX(v->root), v->status);
    g_signal_connect(v->status, "map", G_CALLBACK(+[](GtkWidget *, gpointer p) { arrange_status(static_cast<View *>(p)); }), v);

    g_object_set_data(G_OBJECT(v->root), "focus", v->input);
    g_object_set_data(G_OBJECT(v->root), "ollama-view", v);
    auto mark_pane = [](GtkWidget *w, bool on) {    // the frame of the active panel in the colour of the tab
        for (GtkWidget *a = gtk_widget_get_parent(w); a; a = gtk_widget_get_parent(a))
            if (gtk_widget_has_css_class(a, "pane")) {
                if (on) gtk_widget_add_css_class(a, "ollama-pane");
                else gtk_widget_remove_css_class(a, "ollama-pane");
                return;
            }
    };
    static void (*mark)(GtkWidget *, bool) = mark_pane;
    g_signal_connect(v->root, "map", G_CALLBACK(+[](GtkWidget *w, gpointer) { mark(w, true); }), nullptr);
    g_signal_connect(v->root, "unmap", G_CALLBACK(+[](GtkWidget *w, gpointer) { mark(w, false); }), nullptr);
    g_signal_connect(v->root, "destroy", G_CALLBACK(on_destroy), v);
    new_conversation(v);
    update_chip(v);

    // no model chosen yet: the first one Ollama has; Ollama not running: said at once
    ++v->pending;
    load_models(v->srv, [v](const std::string &err) {
        --v->pending;
        if (v->dead) { release(v); return; }
        v->asked = true;
        if (!err.empty()) {
            add_row(v, note(err + (v->srv->openai
                ? std::string(" Start the server (radiance: radiance --config radiance.yaml, or its docker compose); "
                              "another address or an API key: Settings → Services → Radiance.")
                : std::string(" Start it: rc-service ollama start (or systemctl start ollama); "
                              "another address: Settings → Services → Ollama.")), "ollama-error"));
            return;
        }
        const auto &ms = v->srv->models;
        bool have = std::any_of(ms.begin(), ms.end(), [v](const Model &m) { return m.name == v->model; });
        if (!have) {
            v->model = ms.empty() ? "" : ms.front().name;
            update_chip(v);
        }
        if (ms.empty())
            add_row(v, note(v->srv->openai ? "The server has no models." : "Ollama has no models yet. In a terminal: ollama pull qwen3",
                            "ollama-error"));
    });

    gchar *base = g_path_get_basename(v->dir.c_str());
    panel->set_chat_title(std::string(v->srv->name) + " · " + base);
    g_free(base);
    return v->root;
}

void add_files(FilePanel *tab, const std::vector<std::string> &paths, GtkWindow *) {
    View *v = view_of(tab);
    if (!v) return;
    for (const auto &p : paths)
        if (std::find(v->attach.begin(), v->attach.end(), p) == v->attach.end()) v->attach.push_back(p);
    show_chips(v);
    if (gtk_widget_get_root(v->input)) gtk_widget_grab_focus(v->input);
}

void check(Kind k, std::function<void(const std::string &, const std::string &)> done) {
    Server *sv = &srv(k);
    if (sv->openai) {                              // the OpenAI API has no version: the models will do
        load_models(sv, [sv, done](const std::string &err) {
            if (!done) return;
            if (!err.empty()) done("", err);
            else done("A server with the OpenAI API answers at " + addr(sv) + ": " + std::to_string(sv->models.size()) +
                      (sv->models.size() == 1 ? " model" : " models"), "");
        });
        return;
    }
    SoupMessage *msg = request(sv, "GET", "/api/version");
    if (!msg) {
        if (done) done("", "Not an address: " + addr(sv));
        return;
    }
    auto *cb = new std::function<void(const std::string &, const std::string &)>(std::move(done));
    soup_session_send_and_read_async(session(), msg, G_PRIORITY_DEFAULT, nullptr, [](GObject *src, GAsyncResult *res, gpointer d) {
        auto *cb = static_cast<std::function<void(const std::string &, const std::string &)> *>(d);
        GError *e = nullptr;
        GBytes *body = soup_session_send_and_read_finish(SOUP_SESSION(src), res, &e);
        std::string version, err, at = addr(&g_srv[0]);
        if (!body) {
            err = "No answer at " + at + ": " + (e ? e->message : "?");
        } else {
            JsonParser *p = json_parser_new();
            gsize n = 0;
            const char *data = static_cast<const char *>(g_bytes_get_data(body, &n));
            if (json_parser_load_from_data(p, data, static_cast<gssize>(n), nullptr) &&
                JSON_NODE_HOLDS_OBJECT(json_parser_get_root(p)))
                if (const char *s = jstr(json_node_get_object(json_parser_get_root(p)), "version")) version = s;
            if (version.empty()) err = "Something answers at " + at + ", but it is not Ollama.";
            g_object_unref(p);
            g_bytes_unref(body);
        }
        g_clear_error(&e);
        if (*cb) (*cb)(version.empty() ? "" : "Ollama " + version + " answers at " + at, err);
        delete cb;
    }, cb);
    g_object_unref(msg);
}

#endif  // HAVE_OLLAMA

}  // namespace ollamapane
