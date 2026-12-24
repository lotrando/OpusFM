// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "ollamapane.hh"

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
std::string g_url;                                 // "" = http://127.0.0.1:11434
std::string g_model;                               // the model of new tabs ("" = the first one Ollama has)
std::function<void(const std::string &)> g_save;
}  // namespace

void set_config(const std::string &u, const std::string &model) {
    g_url = u;
    while (!g_url.empty() && g_url.back() == '/') g_url.pop_back();
    g_model = model;
}

std::string url() { return g_url.empty() ? std::string("http://127.0.0.1:11434") : g_url; }
void on_choice(std::function<void(const std::string &)> save) { g_save = std::move(save); }
bool is_ollama(const std::string &pk) { return pk == kPrefix || pk.rfind(std::string(kPrefix) + ":", 0) == 0; }
std::string pk_for(const std::string &dir) { return std::string(kPrefix) + ":" + dir; }

#ifndef HAVE_OLLAMA

bool available() { return false; }
GtkWidget *create(FilePanel *, const std::string &) { return nullptr; }
void add_files(FilePanel *, const std::vector<std::string> &, GtkWindow *) {}
void check(std::function<void(const std::string &, const std::string &)> done) {
    if (done) done("", "This OpusFM was built without Ollama (USE flag \"ollama\").");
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

// ---- the models Ollama has (/api/tags) ----
struct Model { std::string name, params, quant; gint64 size = 0; };
std::vector<Model> g_models;
bool g_models_known = false;

void load_models(std::function<void(const std::string &err)> done) {
    SoupMessage *msg = soup_message_new("GET", (url() + "/api/tags").c_str());
    if (!msg) {
        if (done) done("Not an address: " + url());
        return;
    }
    auto *cb = new std::function<void(const std::string &)>(std::move(done));
    soup_session_send_and_read_async(session(), msg, G_PRIORITY_DEFAULT, nullptr, [](GObject *src, GAsyncResult *res, gpointer d) {
        auto *cb = static_cast<std::function<void(const std::string &)> *>(d);
        SoupMessage *m = soup_session_get_async_result_message(SOUP_SESSION(src), res);
        GError *e = nullptr;
        GBytes *body = soup_session_send_and_read_finish(SOUP_SESSION(src), res, &e);
        std::string err;
        if (!body) {
            err = std::string("Ollama does not answer at ") + url() + " (" + (e ? e->message : "?") + ").";
        } else if (soup_message_get_status(m) != SOUP_STATUS_OK) {
            err = "Ollama answered " + std::to_string(soup_message_get_status(m)) + ".";
        } else {
            JsonParser *p = json_parser_new();
            gsize n = 0;
            const char *data = static_cast<const char *>(g_bytes_get_data(body, &n));
            if (json_parser_load_from_data(p, data, static_cast<gssize>(n), nullptr) &&
                JSON_NODE_HOLDS_OBJECT(json_parser_get_root(p))) {
                JsonObject *o = json_node_get_object(json_parser_get_root(p));
                g_models.clear();
                if (json_object_has_member(o, "models")) {
                    JsonArray *a = json_object_get_array_member(o, "models");
                    for (guint i = 0; a && i < json_array_get_length(a); ++i) {
                        JsonObject *mo = json_array_get_object_element(a, i);
                        Model md;
                        if (const char *s = jstr(mo, "name")) md.name = s;
                        md.size = jint(mo, "size");
                        JsonObject *det = jobj(mo, "details");
                        if (const char *s = jstr(det, "parameter_size")) md.params = s;
                        if (const char *s = jstr(det, "quantization_level")) md.quant = s;
                        if (!md.name.empty()) g_models.push_back(md);
                    }
                }
                std::sort(g_models.begin(), g_models.end(), [](const Model &a, const Model &b) { return a.name < b.name; });
                g_models_known = true;
            } else {
                err = "Ollama sent something that is not a list of models.";
            }
            g_object_unref(p);
        }
        if (body) g_bytes_unref(body);
        g_clear_error(&e);
        if (*cb) (*cb)(err);
        delete cb;
    }, cb);
    g_object_unref(msg);
}

// ---- a tab ----

struct Msg {                                       // one message of the conversation, as Ollama gets it
    std::string role, content;
    std::vector<std::string> images;               // base64
};

struct View {
    FilePanel *panel = nullptr;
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
    gint64 turn_start = 0, think_start = 0;
    std::string answer, thought;                   // the whole answer (without the thinking) / the thinking
    bool in_think = false;                         // inside <think> … </think> of the content

    GtkWidget *turn = nullptr;                     // the answer being written: beside the mark
    GtkWidget *think = nullptr, *think_label = nullptr;   // the folded thinking of this answer
    GtkWidget *stream = nullptr, *stream_box = nullptr, *code = nullptr;
    std::string stream_text;
    bool skip_line = false;

    double speed = 0;                              // tokens per second of the last answer
    gint64 context = 0;                            // tokens the conversation took in the last answer

    GtkWidget *mic = nullptr;
    listen::Session *listen = nullptr;
    bool heard = false;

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
    t += "  ·  " + url();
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

void finish(View *v, const std::string &err) {
    if (v->discard) {                              // the conversation it belonged to is gone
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
    if (v->reader) {
        g_object_unref(v->reader);
        v->reader = nullptr;
    }
    g_clear_object(&v->cancel);
    if (!v->answer.empty()) v->history.push_back({"assistant", v->answer, {}});
    else if (!v->history.empty() && v->history.back().role == "user" && err.empty() && !v->stopped)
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

void read_next(View *v);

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
        else if (!e && !v->got_done && !v->stopped)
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
        if (const char *er = jstr(json_node_get_object(json_parser_get_root(jp)), "error")) err = er;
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
                        : std::string("Ollama does not answer at ") + url() + " (" + (e ? e->message : "?") +
                          "). Is it running? (rc-service ollama start / systemctl start ollama)";
        g_clear_error(&e);
        finish(v, err);
        return;
    }
    guint code = soup_message_get_status(msg);
    if (code != SOUP_STATUS_OK) {
        std::string why = body_error(s);
        g_object_unref(s);
        finish(v, "Ollama refused it (" + std::to_string(code) + ")" + (why.empty() ? "." : ": " + why));
        return;
    }
    v->reader = g_data_input_stream_new(s);
    g_object_unref(s);
    read_next(v);
}

void start_request(View *v) {
    JsonBuilder *b = json_builder_new();
    json_builder_begin_object(b);
    json_builder_set_member_name(b, "model");
    json_builder_add_string_value(b, v->model.c_str());
    json_builder_set_member_name(b, "stream");
    json_builder_add_boolean_value(b, TRUE);
    json_builder_set_member_name(b, "messages");
    json_builder_begin_array(b);
    for (const auto &m : v->history) {
        json_builder_begin_object(b);
        json_builder_set_member_name(b, "role");
        json_builder_add_string_value(b, m.role.c_str());
        json_builder_set_member_name(b, "content");
        json_builder_add_string_value(b, m.content.c_str());
        if (!m.images.empty()) {
            json_builder_set_member_name(b, "images");
            json_builder_begin_array(b);
            for (const auto &i : m.images) json_builder_add_string_value(b, i.c_str());
            json_builder_end_array(b);
        }
        json_builder_end_object(b);
    }
    json_builder_end_array(b);
    json_builder_end_object(b);
    JsonGenerator *g = json_generator_new();
    JsonNode *root = json_builder_get_root(b);
    json_generator_set_root(g, root);
    gsize len = 0;
    gchar *body = json_generator_to_data(g, &len);
    json_node_unref(root);
    g_object_unref(g);
    g_object_unref(b);

    SoupMessage *msg = soup_message_new("POST", (url() + "/api/chat").c_str());
    if (!msg) {
        g_free(body);
        add_row(v, note("Not an address: " + url() + " (Settings → Services → Ollama).", "ollama-error"));
        return;
    }
    GBytes *bytes = g_bytes_new_take(body, len);
    soup_message_set_request_body_from_bytes(msg, "application/json", bytes);
    g_bytes_unref(bytes);
    v->cancel = g_cancellable_new();
    v->got_done = false;
    v->stopped = false;
    v->turn = v->think = v->think_label = nullptr;
    set_busy(v, true, "Waiting for " + v->model + "… (a model that is not loaded yet takes a while)");
    ++v->pending;
    soup_session_send_async(session(), msg, G_PRIORITY_DEFAULT, v->cancel, on_sent, v);
    g_object_unref(msg);
}

void stop_turn(View *v) {
    if (!v->busy_now || !v->cancel) return;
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
void pack_files(View *v, const std::vector<std::string> &files, std::string &text, std::vector<std::string> &images) {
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
        add_row(v, note("No model: choose one in the head (or get one: ollama pull qwen3).", "ollama-error"));
        return;
    }
    std::vector<std::string> files = v->attach;
    v->attach.clear();
    show_chips(v);
    gtk_text_buffer_set_text(buf, "", -1);
    v->turn = nullptr;
    add_row(v, user_bubble(text, files));
    Msg m{"user", text, {}};
    pack_files(v, files, m.content, m.images);
    if (m.content.empty() && m.images.empty()) return;   // nothing of it could go
    v->history.push_back(std::move(m));
    start_request(v);
}

void new_conversation(View *v) {
    if (v->busy_now) {
        stop_turn(v);
        v->discard = true;
    }
    v->history.clear();
    v->speed = 0;
    v->context = 0;
    for (GtkWidget *c = gtk_widget_get_first_child(v->list); c;) {
        GtkWidget *next = gtk_widget_get_next_sibling(c);
        gtk_box_remove(GTK_BOX(v->list), c);
        c = next;
    }
    v->turn = v->think = v->think_label = nullptr;
    end_stream(v);
    v->welcome = note("A model that runs on this computer (Ollama): nothing you write leaves it.\n"
                      "Copy (F5) in the other lister puts the selected files into the message: text files as their "
                      "contents, pictures for the models that see them. The model cannot open files or run anything itself.",
                      "ollama-welcome");
    gtk_box_append(GTK_BOX(v->list), v->welcome);
    update_status(v);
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
    if (g_models.empty()) {
        GtkWidget *l = gtk_label_new("Ollama has no models yet. In a terminal: ollama pull qwen3");
        gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
        gtk_box_append(GTK_BOX(box), l);
        return;
    }
    GtkWidget *list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(list), TRUE);
    for (const auto &m : g_models) {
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
        g_model = v->model;
        if (g_save) g_save(v->model);
        update_chip(v);
        gtk_popover_popdown(GTK_POPOVER(g_object_get_data(G_OBJECT(l), "popover")));
    }), v);
    gtk_box_append(GTK_BOX(box), list);
}

void show_models(View *v, GtkWidget *button) {
    GtkWidget *pop = gtk_popover_new();
    gtk_widget_set_parent(pop, button);
    gtk_widget_add_css_class(pop, "ollama-models");
    g_signal_connect(pop, "closed", G_CALLBACK(+[](GtkPopover *p, gpointer) {
        g_idle_add_once([](gpointer w) { gtk_widget_unparent(GTK_WIDGET(w)); g_object_unref(w); }, g_object_ref(p));
    }), nullptr);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_popover_set_child(GTK_POPOVER(pop), box);
    fill_models(v, box, pop, g_models_known ? "" : "Asking Ollama…");
    gtk_popover_popup(GTK_POPOVER(pop));
    // the list again (a model pulled meanwhile); the popover may be closed by then
    GWeakRef *weak = g_new0(GWeakRef, 1);
    g_weak_ref_init(weak, box);
    ++v->pending;
    load_models([v, weak, pop](const std::string &err) {
        --v->pending;
        GtkWidget *box = GTK_WIDGET(g_weak_ref_get(weak));
        g_weak_ref_clear(weak);
        g_free(weak);
        if (v->dead) {
            if (box) g_object_unref(box);
            release(v);
            return;
        }
        if (box) {
            fill_models(v, box, pop, err);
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
        ".ollama-models list { background: none; }"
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
    v->dir = pk.size() > std::strlen(kPrefix) + 1 ? pk.substr(std::strlen(kPrefix) + 1) : g_get_home_dir();
    if (!g_file_test(v->dir.c_str(), G_FILE_TEST_IS_DIR)) v->dir = g_get_home_dir();
    v->model = g_model;
    v->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(v->root, "ollama-root");   // main.cc gives it the font of the lists

    // the head: as high as the path line of the lister, where it stands
    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_add_css_class(head, "ollama-head");
    GtkWidget *name = gtk_label_new("Ollama");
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
    gtk_widget_set_tooltip_text(v->model_btn, "The model of this tab (the models Ollama has)");
    g_signal_connect(v->model_btn, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer p) {
        show_models(static_cast<View *>(p), GTK_WIDGET(b));
    }), v);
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
    load_models([v](const std::string &err) {
        --v->pending;
        if (v->dead) { release(v); return; }
        if (!err.empty()) {
            add_row(v, note(err + " Start it: rc-service ollama start (or systemctl start ollama); "
                            "another address: Settings → Services → Ollama.", "ollama-error"));
            return;
        }
        bool have = std::any_of(g_models.begin(), g_models.end(), [v](const Model &m) { return m.name == v->model; });
        if (!have) {
            v->model = g_models.empty() ? "" : g_models.front().name;
            update_chip(v);
        }
        if (g_models.empty())
            add_row(v, note("Ollama has no models yet. In a terminal: ollama pull qwen3", "ollama-error"));
    });

    gchar *base = g_path_get_basename(v->dir.c_str());
    panel->set_chat_title(std::string("Ollama · ") + base);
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

void check(std::function<void(const std::string &, const std::string &)> done) {
    SoupMessage *msg = soup_message_new("GET", (url() + "/api/version").c_str());
    if (!msg) {
        if (done) done("", "Not an address: " + url());
        return;
    }
    auto *cb = new std::function<void(const std::string &, const std::string &)>(std::move(done));
    soup_session_send_and_read_async(session(), msg, G_PRIORITY_DEFAULT, nullptr, [](GObject *src, GAsyncResult *res, gpointer d) {
        auto *cb = static_cast<std::function<void(const std::string &, const std::string &)> *>(d);
        GError *e = nullptr;
        GBytes *body = soup_session_send_and_read_finish(SOUP_SESSION(src), res, &e);
        std::string version, err;
        if (!body) {
            err = std::string("No answer at ") + url() + ": " + (e ? e->message : "?");
        } else {
            JsonParser *p = json_parser_new();
            gsize n = 0;
            const char *data = static_cast<const char *>(g_bytes_get_data(body, &n));
            if (json_parser_load_from_data(p, data, static_cast<gssize>(n), nullptr) &&
                JSON_NODE_HOLDS_OBJECT(json_parser_get_root(p)))
                if (const char *s = jstr(json_node_get_object(json_parser_get_root(p)), "version")) version = s;
            if (version.empty()) err = "Something answers at " + url() + ", but it is not Ollama.";
            g_object_unref(p);
            g_bytes_unref(body);
        }
        g_clear_error(&e);
        if (*cb) (*cb)(version, err);
        delete cb;
    }, cb);
    g_object_unref(msg);
}

#endif  // HAVE_OLLAMA

}  // namespace ollamapane
