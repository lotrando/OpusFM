// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "claudepane.hh"

#include "filepanel.hh"
#include "emojibtn.hh"
#include "fileops.hh"
#include "mdview.hh"
#include "listen.hh"
#include "thumbs.hh"

#include <fcntl.h>
#include <glib/gstdio.h>
#include <sys/file.h>
#include <unistd.h>

#include <cerrno>
#include <cmath>
#include <csignal>
#include <cstdint>

#include <algorithm>
#include <cstring>
#include <map>
#include <set>

#ifdef HAVE_CLAUDE
#include <json-glib/json-glib.h>
#endif

namespace claudepane {

namespace {
std::string g_program, g_model, g_perm, g_effort;  // Settings → Services → Claude
std::function<void(const std::string &, const std::string &, const std::string &)> g_save_choice;
std::string g_voice_model, g_voice_lang;          // dictation
std::function<void(const std::string &)> g_file_saved;   // a code block saved as a file (its folder)

std::string home_path(const std::string &p) {
    if (p == "~") return g_get_home_dir();
    if (p.rfind("~/", 0) == 0) return std::string(g_get_home_dir()) + p.substr(1);
    return p;
}

bool runnable(const std::string &p) { return !p.empty() && g_file_test(p.c_str(), G_FILE_TEST_IS_EXECUTABLE); }

// The Claude Code extension of VS Code (and its forks) brings the program along: the newest version is taken.
std::string from_vscode() {
    std::string best, best_dir;
    for (const char *base : {".vscode/extensions", ".vscode-oss/extensions", ".cursor/extensions", ".windsurf/extensions"}) {
        std::string dir = std::string(g_get_home_dir()) + "/" + base;
        GDir *d = g_dir_open(dir.c_str(), 0, nullptr);
        if (!d) continue;
        while (const char *name = g_dir_read_name(d)) {
            if (!g_str_has_prefix(name, "anthropic.claude-code-")) continue;
            std::string bin = dir + "/" + name + "/resources/native-binary/claude";
            if (runnable(bin) && (best_dir.empty() || strverscmp(name, best_dir.c_str()) > 0)) {
                best = bin;
                best_dir = name;
            }
        }
        g_dir_close(d);
    }
    return best;
}
}  // namespace

void set_config(const std::string &program, const std::string &model, const std::string &permissions,
                const std::string &effort) {
    g_program = program;
    g_model = model;
    g_perm = permissions;
    g_effort = effort;
}

void on_choice(std::function<void(const std::string &, const std::string &, const std::string &)> save) {
    g_save_choice = std::move(save);
}

void on_file_saved(std::function<void(const std::string &dir)> f) { g_file_saved = std::move(f); }

namespace {
// The choice of a tab becomes the default of new tabs and is kept in the settings.
[[maybe_unused]] void remember_choice(const std::string &model, const std::string &effort, const std::string &perm) {
    g_model = model;
    g_effort = effort;
    g_perm = perm;
    if (g_save_choice) g_save_choice(model, effort, perm);
}
}  // namespace

std::string program() {
    if (runnable(home_path(g_program))) return home_path(g_program);
    if (gchar *p = g_find_program_in_path("claude")) {
        std::string r = p;
        g_free(p);
        return r;
    }
    for (const char *p : {"~/.local/bin/claude", "~/.claude/local/claude"})
        if (runnable(home_path(p))) return home_path(p);
    return from_vscode();
}

namespace { bool g_voice_on = true; }
void set_voice_enabled(bool on) { g_voice_on = on; }

void set_voice(const std::string &model, const std::string &language) {
    g_voice_model = model;
    g_voice_lang = language;
}

std::string voice_model() {
    if (!g_voice_model.empty()) return g_file_test(home_path(g_voice_model).c_str(), G_FILE_TEST_IS_REGULAR) ? home_path(g_voice_model) : "";
    // the best one in ~/.local/share/whisper: large-v3-turbo first, otherwise the biggest file
    std::string dir = std::string(g_get_user_data_dir()) + "/whisper", best;
    goffset best_size = -1;
    GDir *d = g_dir_open(dir.c_str(), 0, nullptr);
    if (!d) return "";
    while (const char *name = g_dir_read_name(d)) {
        if (!g_str_has_prefix(name, "ggml-") || !g_str_has_suffix(name, ".bin")) continue;
        std::string p = dir + "/" + name;
        GStatBuf st;
        if (g_stat(p.c_str(), &st) != 0) continue;
        goffset size = st.st_size + (strstr(name, "turbo") ? (goffset(1) << 40) : 0);
        if (size > best_size) { best_size = size; best = p; }
    }
    g_dir_close(d);
    return best;
}

bool voice_available() {
    if (!g_voice_on) return false;
    gchar *w = g_find_program_in_path("whisper-cli");
    gchar *r = g_find_program_in_path("pw-record");
    if (!r) r = g_find_program_in_path("parecord");
    bool ok = w && r;
    g_free(w);
    g_free(r);
    return ok;
}

#ifdef HAVE_CLAUDE
namespace {
std::string when(gint64 t) {                      // the time of a reset: "23:30", or "Sun 12:00" when not today
    if (t <= 0) return "?";
    GDateTime *d = g_date_time_new_from_unix_local(t);
    GDateTime *now = g_date_time_new_now_local();
    bool today = g_date_time_get_day_of_year(d) == g_date_time_get_day_of_year(now) &&
                 g_date_time_get_year(d) == g_date_time_get_year(now);
    gchar *s = g_date_time_format(d, today ? "%H:%M" : "%a %d.%m. %H:%M");
    std::string r = s ? s : "?";
    g_free(s);
    g_date_time_unref(d);
    g_date_time_unref(now);
    return r;
}
}  // namespace

std::string usage_text(const Usage &u) {
    if (!u.known) return "Not known yet (it comes with the first answer, or press Usage).";
    char buf[256];
    std::string s;
    g_snprintf(buf, sizeof buf, "5-hour window: %.0f %% used, starts again at %s", u.five_hour * 100,
               when(u.five_hour_reset).c_str());
    s = buf;
    g_snprintf(buf, sizeof buf, "\nWeek: %.0f %% used, starts again on %s", u.week * 100, when(u.week_reset).c_str());
    s += buf;
    if (!u.status.empty() && u.status != "allowed") s += "\nState: " + u.status;
    return s;
}
#endif

bool is_claude(const std::string &pk) { return pk == kPrefix || pk.rfind(std::string(kPrefix) + ":", 0) == 0; }
std::string pk_for(const std::string &dir) { return std::string(kPrefix) + ":" + dir; }

// also without Claude: the dictation of other fields (tools/voice) uses it
std::string voice_language() {
    if (!g_voice_lang.empty()) return g_voice_lang;
    const char *const *langs = g_get_language_names();      // e.g. cs_CZ.UTF-8, cs_CZ, cs, C
    for (int i = 0; langs && langs[i]; ++i) {
        std::string l = langs[i];
        if (l.size() == 2 && l != "C") return l;
    }
    return "auto";
}

#ifndef HAVE_CLAUDE

bool available() { return false; }
GtkWidget *create(FilePanel *, const std::string &) { return nullptr; }
void add_files(FilePanel *, const std::vector<std::string> &, GtkWindow *parent) {
    fileops::show_message(parent, "Claude", "This OpusFM was built without Claude (USE flag \"claude\").");
}
void auth_status(std::function<void(const Auth &)> done) {
    Auth a;
    a.err = "This OpusFM was built without Claude (USE flag \"claude\").";
    if (done) done(a);
}
const Usage &last_usage() {
    static Usage u;
    return u;
}
std::string usage_text(const Usage &) { return ""; }
void usage_check(std::function<void(const Usage &, const std::string &)> done) {
    if (done) done(Usage{}, "This OpusFM was built without Claude (USE flag \"claude\").");
}

#else

bool available() { return true; }

namespace {

// Told to Claude at the start: where it runs and how the files come.
constexpr const char *kSystemNote =
    "You are running inside OpusFM, a dual-pane file manager for Linux, in a tab of one of its listers; the user "
    "talks to you there, not in a terminal. Files the user adds from the file manager are named by their full paths "
    "at the end of the message: read them when they matter. The panel is narrow: keep answers compact.";

// ---- JSON helpers ---------------------------------------------------------------------------------------------

const char *jstr(JsonObject *o, const char *k) {
    if (!o || !json_object_has_member(o, k)) return nullptr;
    JsonNode *n = json_object_get_member(o, k);
    return JSON_NODE_HOLDS_VALUE(n) && json_node_get_value_type(n) == G_TYPE_STRING ? json_node_get_string(n) : nullptr;
}
JsonObject *jobj(JsonObject *o, const char *k) {
    if (!o || !json_object_has_member(o, k)) return nullptr;
    JsonNode *n = json_object_get_member(o, k);
    return JSON_NODE_HOLDS_OBJECT(n) ? json_node_get_object(n) : nullptr;
}
JsonArray *jarr(JsonObject *o, const char *k) {
    if (!o || !json_object_has_member(o, k)) return nullptr;
    JsonNode *n = json_object_get_member(o, k);
    return JSON_NODE_HOLDS_ARRAY(n) ? json_node_get_array(n) : nullptr;
}
bool jbool(JsonObject *o, const char *k) {
    if (!o || !json_object_has_member(o, k)) return false;
    JsonNode *n = json_object_get_member(o, k);
    return JSON_NODE_HOLDS_VALUE(n) && json_node_get_value_type(n) == G_TYPE_BOOLEAN && json_node_get_boolean(n);
}
std::string to_json(JsonNode *n) {
    gchar *s = json_to_string(n, FALSE);
    std::string r = s ? s : "";
    g_free(s);
    return r;
}

// The text of a tool result: a string, or a list of {type: text, text}.
std::string result_text(JsonNode *content) {
    if (!content) return "";
    if (JSON_NODE_HOLDS_VALUE(content) && json_node_get_value_type(content) == G_TYPE_STRING)
        return json_node_get_string(content);
    std::string out;
    if (JSON_NODE_HOLDS_ARRAY(content)) {
        JsonArray *a = json_node_get_array(content);
        for (guint i = 0; i < json_array_get_length(a); ++i) {
            JsonObject *b = json_array_get_object_element(a, i);
            if (const char *t = jstr(b, "text")) out += t;
            else if (const char *ty = jstr(b, "type")) out += std::string("[") + ty + "]";
            out += "\n";
        }
    }
    return out;
}

std::string shorten(std::string s, size_t n) {
    for (char &c : s)
        if (c == '\n' || c == '\t') c = ' ';
    if (g_utf8_strlen(s.c_str(), -1) > static_cast<glong>(n)) {
        gchar *cut = g_utf8_substring(s.c_str(), 0, static_cast<glong>(n));
        s = std::string(cut) + "…";
        g_free(cut);
    }
    return s;
}

// What a tool works on, in a few words: its command, file, pattern, address …
std::string tool_summary(JsonObject *input) {
    for (const char *k : {"command", "file_path", "notebook_path", "path", "pattern", "url", "query", "description",
                          "prompt", "skill"})
        if (const char *s = jstr(input, k)) return shorten(s, 140);
    return "";
}

// ---- the tab ----------------------------------------------------------------------------------------------------

Usage g_usage;                                     // the last limits Claude told

// rate_limit_event.rate_limit_info → g_usage
void read_usage(JsonObject *info) {
    if (!info) return;
    if (const char *st = jstr(info, "status")) g_usage.status = st;
    JsonObject *w = jobj(info, "unifiedWindows");
    auto window = [&](const char *name, double *util, gint64 *reset) {
        JsonObject *o = jobj(w, name);
        if (!o) return;
        if (json_object_has_member(o, "utilization")) *util = json_object_get_double_member(o, "utilization");
        if (json_object_has_member(o, "resetsAt")) *reset = json_object_get_int_member(o, "resetsAt");
        g_usage.known = true;
    };
    window("five_hour", &g_usage.five_hour, &g_usage.five_hour_reset);
    window("seven_day", &g_usage.week, &g_usage.week_reset);
}

const char *const kPerms[] = {"Ask before changes", "Edit files freely", "Only plan", nullptr};
const char *const kPermIds[] = {"", "acceptEdits", "plan"};

// The versions of the models: the ones known now, corrected by Claude Code itself ("model" when it starts).
std::map<std::string, std::string> &model_versions() {
    static std::map<std::string, std::string> m = {{"opus", "5.5"}, {"sonnet", "5.5"}, {"haiku", "5.5"}, {"fable", "5.2"}};
    return m;
}
std::string g_default_family;                      // what "Default model" turned out to be (opus …)

// "claude-opus-5-5" / "claude-sonnet-4-5-20250929" → family "opus", version "5.5"
bool parse_model(const std::string &id, std::string *family, std::string *version) {
    gchar **parts = g_strsplit(id.c_str(), "-", -1);
    int i = 0;
    if (parts[i] && !strcmp(parts[i], "claude")) ++i;
    if (!parts[i]) { g_strfreev(parts); return false; }
    *family = parts[i++];
    version->clear();
    for (; parts[i]; ++i) {
        size_t n = strlen(parts[i]);
        bool digits = n > 0 && n <= 2 && strspn(parts[i], "0123456789") == n;
        if (!digits) break;
        *version += (version->empty() ? "" : ".") + std::string(parts[i]);
    }
    g_strfreev(parts);
    return !version->empty();
}

const char *const kModelIds[] = {"", "opus", "sonnet", "haiku", "fable"};
const char *const kModelDesc[] = {"Best for everyday complex tasks", "For complex work and everyday tasks",
                                  "The most efficient, for simple tasks", "The fastest, for quick answers",
                                  "For your toughest challenges"};
const char *const kEfforts[] = {"Default", "Low", "Medium", "High", "Extra high", "Max", nullptr};
const char *const kEffortIds[] = {"", "low", "medium", "high", "xhigh", "max"};

std::string model_label(guint i);
guint model_index(const std::string &id) {
    for (guint i = 0; i < G_N_ELEMENTS(kModelIds); ++i)
        if (id == kModelIds[i]) return i;
    return 0;
}

std::string model_label(guint i) {
    static const char *const fam[] = {"", "opus", "sonnet", "haiku", "fable"};
    auto name = [](const std::string &f) {
        std::string n = f;
        if (!n.empty()) n[0] = static_cast<char>(g_ascii_toupper(n[0]));
        auto it = model_versions().find(f);
        return it != model_versions().end() ? n + " " + it->second : n;
    };
    if (i == 0) return g_default_family.empty() ? "Default model" : "Default (" + name(g_default_family) + ")";
    return i < G_N_ELEMENTS(fam) ? name(fam[i]) : "?";
}

struct View;

struct Ask {                                       // a permission card waiting for a click
    View *v = nullptr;
    std::string request_id, tool, input_json;
    GtkWidget *card = nullptr, *buttons = nullptr;
};

// An earlier conversation of the folder.
struct Past { std::string id, title; gint64 mtime = 0; int asked = 0; };   // asked: the messages written in it

// A message written while Claude works. In the queue (Enter): sent when Claude is done. Sent at once (Ctrl+Enter):
// Claude reads it after the step it is at; the program then repeats it with its uuid (--replay-user-messages).
struct Message { std::string text; std::vector<std::string> files; std::string uuid; };

struct View {
    FilePanel *panel = nullptr;
    gint64 context = 0, context_max = 0;           // tokens the conversation takes now / Claude's limit (0 = not known)
    std::string dir, model, perm;                  // perm: the permission mode of this tab
    GtkWidget *root = nullptr, *title = nullptr, *list = nullptr, *scroll = nullptr, *input = nullptr;
    GtkWidget *send = nullptr, *stop = nullptr, *busy = nullptr, *busy_label = nullptr, *chips = nullptr;
    GtkWidget *welcome = nullptr;
    GtkWidget *status = nullptr, *ibox = nullptr;   // the status line (like the lister's), the input box
    GtkWidget *strip = nullptr;                    // the line above the chat (the folder, how files come in)
    GtkWidget *history = nullptr, *hist_view = nullptr, *hist_btn = nullptr;   // earlier conversations: a list in the tab
    GtkStringList *hist_items = nullptr;           // of the list: numbers in `past`
    std::vector<Past> past;
    std::vector<std::string> attach;               // files for the next message
    std::vector<Message> unread, queue;            // sent at once but not read yet / waiting until Claude is done
    GtkWidget *waiting = nullptr, *hint = nullptr; // their lines above the input; the hint in the empty input

    GSubprocess *proc = nullptr;
    GOutputStream *in = nullptr;
    GDataInputStream *out = nullptr, *err = nullptr;
    std::string err_tail;                          // the end of its stderr (shown when it ends badly)
    std::string session;                           // the conversation (a restarted program goes on with --resume)
    int lock_fd = -1;                              // the conversation belongs to this tab (lock_conversation)
    bool busy_now = false;
    gint64 turn_start = 0;
    guint stop_timer = 0;
    int interrupt_no = 0;

    GtkWidget *stream = nullptr;                   // the label the answer is written into now
    GtkWidget *stream_box = nullptr;               // its row: the finished parts (formatted) and the label
    std::string stream_text;                       // what the label shows (not formatted yet)
    size_t stream_done = 0;                        // bytes of the text block already shown formatted / as code
    GtkWidget *code = nullptr;                     // the code block being written now (coloured at once)
    bool skip_line = false;                        // the rest of a closing fence line still to come: dropped
    std::map<std::string, GtkWidget *> tools;      // tool_use_id → its expander
    GtkWidget *turn = nullptr;                     // the answer being written: beside Claude's mark (answer_box)
    GtkWidget *tool_group = nullptr, *tool_box = nullptr;   // the tools in a row: one line "Read 2 files, …"
    std::vector<std::pair<std::string, int>> tool_counts;   // of that line, in the order they came
    std::set<std::string> always;                  // tools allowed without asking (in this tab)
    std::vector<Ask *> asks;

    GtkWidget *usage = nullptr;                    // the limits in the head: 5 h ▬▬|▬ 68 %  week ▬|▬▬ 35 %
    GtkWidget *usage_5h = nullptr, *usage_week = nullptr;   // one limit each (limit_new)
    GtkWidget *model_btn = nullptr;                // the chip "Opus 5.5 · High": opens the choice of the model
    std::string effort;                            // --effort of this tab ("" = Claude's default)
    GtkWidget *mic = nullptr;                      // dictation: recording → whisper-cli → the text into the input
    listen::Session *listen = nullptr;             // recording and writing it down (src/tools/listen)
    bool heard = false;                            // something of this dictation reached the input

    int pending = 0;                               // reads on the way (the View lives until they come back)
    bool dead = false;
};

void release(View *v) {
    if (v->dead && v->pending == 0) delete v;
}

// To the end at every frame until the height has stayed the same for a few frames (new rows get their height only
// in a later layout; a formatted answer replaces the plain one). The tick goes with the widget.
void scroll_down(View *v) {
    GtkWidget *sw = v->scroll;
    g_object_set_data(G_OBJECT(sw), "opusfm-calm", GINT_TO_POINTER(0));
    if (g_object_get_data(G_OBJECT(sw), "opusfm-tick")) return;     // already running: it counts again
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

// ---- the look of the conversation (like claude.ai): your messages in a grey bubble on the right, Claude's answers as
// plain text beside its mark, the tools of a row folded into one line

// The answer being written: a row with Claude's mark on the left and its parts (text, tools, questions) beside it.
GtkWidget *answer_box(View *v) {
    if (!v->turn) {
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        gtk_widget_add_css_class(row, "claude-answer");
        GtkWidget *mark = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        gtk_widget_add_css_class(mark, "claude-mark");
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

void add_answer(View *v, GtkWidget *w) {
    gtk_box_append(GTK_BOX(answer_box(v)), w);
    scroll_down(v);
}

void end_turn(View *v) {                           // a message of yours (or a new conversation): a new answer later
    v->turn = nullptr;
    v->tool_group = v->tool_box = nullptr;
    v->tool_counts.clear();
}

bool picture_file(const std::string &path) {
    size_t dot = path.rfind('.');
    if (dot == std::string::npos) return false;
    std::string e = path.substr(dot + 1);
    for (char &c : e) c = static_cast<char>(g_ascii_tolower(c));
    for (const char *x : {"jpg", "jpeg", "png", "gif", "webp", "bmp", "avif", "jxl", "tif", "tiff", "heic", "svg", "ico"})
        if (e == x) return true;
    return false;
}

// A small picture of an image file (from OpusFM's thumbnail cache), at most `px` square, rounded.
GtkWidget *thumb(const std::string &path, int px) {
    GtkWidget *img = gtk_image_new_from_icon_name("image-x-generic-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(img), px);       // a picture is never bigger than this square
    gtk_widget_set_overflow(img, GTK_OVERFLOW_HIDDEN);
    gtk_widget_add_css_class(img, "claude-thumb");
    gtk_widget_set_tooltip_text(img, path.c_str());
    g_object_ref(img);                             // kept until the thumbnail comes (the tab may close meanwhile)
    thumbs::request(path, px > 128 ? 256 : 128, [img](GdkTexture *t) {
        if (t) gtk_image_set_from_paintable(GTK_IMAGE(img), GDK_PAINTABLE(t));
        g_object_unref(img);
    });
    return img;
}

// Your message: the pictures sent as thumbnails, the other files by name, then the text; a grey bubble on the right.
GtkWidget *user_bubble(const std::string &text, const std::vector<std::string> &files) {
    GtkWidget *b = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_add_css_class(b, "claude-user");
    gtk_widget_set_halign(b, GTK_ALIGN_END);
    GtkWidget *pics = nullptr, *line = nullptr;    // the pictures in lines of four, on the right
    int in_line = 0;
    for (const auto &f : files) {
        if (!picture_file(f)) continue;
        if (!pics) {
            pics = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
            gtk_widget_set_halign(pics, GTK_ALIGN_END);
            gtk_box_append(GTK_BOX(b), pics);
        }
        if (!line || in_line == 4) {
            line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
            gtk_widget_set_halign(line, GTK_ALIGN_END);
            gtk_box_append(GTK_BOX(pics), line);
            in_line = 0;
        }
        gtk_box_append(GTK_BOX(line), thumb(f, 96));
        ++in_line;
    }
    for (const auto &f : files) {
        if (picture_file(f)) continue;
        gchar *base = g_path_get_basename(f.c_str());
        GtkWidget *l = note(std::string("📎 ") + base, "claude-file");
        g_free(base);
        gtk_widget_set_tooltip_text(l, f.c_str());
        gtk_box_append(GTK_BOX(b), l);
    }
    if (!text.empty()) gtk_box_append(GTK_BOX(b), note(text, "claude-user-text"));
    return b;
}

// A message as it was sent ("text\n\nFiles from OpusFM:\n- /path …"): the text and the files apart.
std::string split_files(const std::string &all, std::vector<std::string> &files) {
    const std::string mark = "Files from OpusFM:";
    size_t at = all.rfind(mark);
    if (at == std::string::npos || (at > 0 && all[at - 1] != '\n')) return all;
    size_t pos = at + mark.size();
    while (pos < all.size()) {
        size_t nl = all.find('\n', pos + 1);
        std::string line = all.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        while (!line.empty() && line.front() == '\n') line.erase(0, 1);
        if (line.rfind("- ", 0) == 0) files.push_back(line.substr(2));
        if (nl == std::string::npos) break;
        pos = nl;
    }
    std::string text = all.substr(0, at);
    while (!text.empty() && (text.back() == '\n' || text.back() == ' ')) text.pop_back();
    return text;
}

// The line of a row of tools: "Read 2 files, edited 1 file, ran 3 commands".
std::string tools_line(const std::vector<std::pair<std::string, int>> &counts) {
    std::string out;
    for (const auto &[kind, n] : counts) {
        auto pl = [n](const char *one, const char *more) { return std::to_string(n) + " " + (n == 1 ? one : more); };
        std::string part = kind == "read" ? "read " + pl("file", "files")
                         : kind == "edit" ? "edited " + pl("file", "files")
                         : kind == "run" ? "ran " + pl("command", "commands")
                         : kind == "search" ? "searched " + pl("time", "times")
                         : kind == "web" ? "looked at " + pl("page", "pages")
                         : kind == "agent" ? "asked " + pl("helper", "helpers")
                         : kind == "todo" ? "updated the plan" + std::string(n > 1 ? " " + std::to_string(n) + "×" : "")
                         : "used " + pl("tool", "tools");
        out += (out.empty() ? "" : ", ") + part;
    }
    if (!out.empty()) out[0] = static_cast<char>(g_ascii_toupper(out[0]));
    return out;
}

std::string tool_kind(const char *name) {
    std::string n = name ? name : "";
    if (n == "Read") return "read";
    if (n == "Edit" || n == "Write" || n == "MultiEdit" || n == "NotebookEdit") return "edit";
    if (n == "Bash" || n == "BashOutput") return "run";
    if (n == "Grep" || n == "Glob" || n == "LS") return "search";
    if (n == "WebFetch" || n == "WebSearch") return "web";
    if (n == "Task" || n == "Agent") return "agent";
    if (n == "TodoWrite") return "todo";
    return "other";
}

// The status line (like the lister's and the other modules'): what Claude does, the files to send, the folder.
void update_status(View *v, const std::string &what = "") {
    if (!v->status) return;
    std::string t = v->busy_now ? (what.empty() ? std::string("Claude is working…") : what) : std::string("Ready");
    if (!v->attach.empty())
        t += "  ·  " + std::to_string(v->attach.size()) + (v->attach.size() == 1 ? " file" : " files") + " to send";
    if (v->context > 0) {                         // like VS Code: how full Claude's memory of this conversation is
        auto k = [](gint64 n) {                   // 999 · 45k · 1M · 1.5M
            if (n >= 999500) {
                gint64 t = (n + 50000) / 100000;  // in tenths of a million
                return std::to_string(t / 10) + (t % 10 ? "." + std::to_string(t % 10) : std::string()) + "M";
            }
            return n >= 1000 ? std::to_string((n + 500) / 1000) + "k" : std::to_string(n);
        };
        t += "  ·  Context " + k(v->context);
        if (v->context_max > 0)
            t += " / " + k(v->context_max) + " (" + std::to_string(v->context * 100 / v->context_max) + " %)";
    }
    t += "  ·  " + v->dir;
    gtk_label_set_text(GTK_LABEL(v->status), t.c_str());
}

// The status line at the top (under the head) or at the bottom (under the input), as Settings put the lister's.
void arrange_status(View *v) {
    if (!v->status || !v->ibox) return;
    GtkWidget *box = v->root;
    if (FilePanel::status_at_bottom_) gtk_box_reorder_child_after(GTK_BOX(box), v->status, v->ibox);
    else gtk_box_reorder_child_after(GTK_BOX(box), v->status, FilePanel::path_at_bottom_ ? nullptr : gtk_widget_get_first_child(box));
    gtk_widget_set_margin_bottom(v->status, gtk_widget_get_next_sibling(v->status) ? 0 : 6);   // as the lister's
}

const char *const kHint = "Write to Claude…   (Enter sends, Shift+Enter new line)";
const char *const kHintBusy = "Write to Claude…   (Enter: when it is done, Ctrl+Enter: at once)";

void set_busy(View *v, bool on, const std::string &what = "Claude is working…") {
    v->busy_now = on;
    update_status(v, what);
    gtk_widget_set_visible(v->busy, on);
    gtk_label_set_text(GTK_LABEL(v->busy_label), what.c_str());
    gtk_widget_set_visible(v->stop, on);
    if (v->hint) gtk_label_set_text(GTK_LABEL(v->hint), on ? kHintBusy : kHint);
    if (on && !v->turn_start) v->turn_start = g_get_monotonic_time();
    if (!on) v->turn_start = 0;
}

// ---- the limits in the head: a bar filled by what is used, a line across it where the time of the window is now
// (the fill past the line = used faster than the time goes) ----
constexpr double kFiveHours = 5 * 3600.0, kWeek = 7 * 86400.0;

double time_gone(gint64 reset, double window) {    // 0 … 1, -1 = not known
    if (reset <= 0) return -1;
    double left = static_cast<double>(reset) - g_get_real_time() / 1e6;
    return std::clamp(1.0 - left / window, 0.0, 1.0);
}

void limit_draw(GtkDrawingArea *area, cairo_t *cr, int w, int h, gpointer week) {
    double used = std::clamp(week ? g_usage.week : g_usage.five_hour, 0.0, 1.0);
    double gone = week ? time_gone(g_usage.week_reset, kWeek) : time_gone(g_usage.five_hour_reset, kFiveHours);
    GdkRGBA c;
    gtk_widget_get_color(GTK_WIDGET(area), &c);
    const double bar = 6, r = bar / 2, y = (h - bar) / 2.0;
    cairo_new_path(cr);
    cairo_arc(cr, r, y + r, r, G_PI / 2, 3 * G_PI / 2);
    cairo_arc(cr, w - r, y + r, r, -G_PI / 2, G_PI / 2);
    cairo_close_path(cr);
    cairo_save(cr);
    cairo_clip(cr);
    cairo_set_source_rgba(cr, c.red, c.green, c.blue, c.alpha * 0.25);
    cairo_paint(cr);
    cairo_set_source_rgba(cr, c.red, c.green, c.blue, c.alpha * 0.75);
    cairo_rectangle(cr, 0, y, w * used, bar);
    cairo_fill(cr);
    cairo_restore(cr);
    if (gone < 0) return;
    cairo_set_source_rgba(cr, c.red, c.green, c.blue, c.alpha);
    cairo_rectangle(cr, std::round(gone * (w - 2)), 0, 2, h);
    cairo_fill(cr);
}

GtkWidget *limit_new(const char *name, bool week) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
    gtk_widget_add_css_class(box, "claude-limit");
    gtk_box_append(GTK_BOX(box), gtk_label_new(name));
    GtkWidget *area = gtk_drawing_area_new();
    gtk_widget_set_size_request(area, 56, 12);
    gtk_widget_set_valign(area, GTK_ALIGN_CENTER);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area), limit_draw, GINT_TO_POINTER(week), nullptr);
    gtk_box_append(GTK_BOX(box), area);
    gtk_box_append(GTK_BOX(box), gtk_label_new(""));
    return box;
}

void limit_show(GtkWidget *box, double used) {     // only the limit that is nearly used up is coloured
    char buf[32];
    g_snprintf(buf, sizeof buf, "%.0f %%", used * 100);
    GtkWidget *percent = gtk_widget_get_last_child(box);
    gtk_label_set_text(GTK_LABEL(percent), buf);
    if (used >= 0.85) gtk_widget_add_css_class(box, "warn");
    else gtk_widget_remove_css_class(box, "warn");
    gtk_widget_queue_draw(gtk_widget_get_prev_sibling(percent));
}

void show_usage(View *v) {
    limit_show(v->usage_5h, g_usage.five_hour);
    limit_show(v->usage_week, g_usage.week);
    gtk_widget_set_tooltip_text(v->usage, (usage_text(g_usage) + "\nThe line across a bar: how much of its time is over.").c_str());
    gtk_widget_set_visible(v->usage, g_usage.known);
}

void update_title(View *v, const std::string &model = "") {
    gchar *base = g_path_get_basename(v->dir.c_str());
    std::string t = std::string(base) + (model.empty() ? "" : "  ·  " + model);   // "Claude" stands before it
    g_free(base);
    gtk_label_set_text(GTK_LABEL(v->title), t.c_str());
}

// ---- the program ------------------------------------------------------------------------------------------------

void write_line(View *v, JsonNode *n) {
    if (!v->in) return;
    std::string s = to_json(n) + "\n";
    GError *e = nullptr;
    if (!g_output_stream_write_all(v->in, s.data(), s.size(), nullptr, nullptr, &e) ||
        !g_output_stream_flush(v->in, nullptr, &e)) {
        add_row(v, note(std::string("Cannot talk to Claude: ") + (e ? e->message : "?"), "claude-error"));
        g_clear_error(&e);
    }
}

void handle_line(View *v, const std::string &line);
void update_chip(View *v);
void stopped(View *v);
void take_back(View *v);
void write_message(View *v, const Message &m);
void send_next(View *v);
void message_read(View *v, const char *uuid);

void on_err_line(GObject *src, GAsyncResult *res, gpointer p) {
    auto *v = static_cast<View *>(p);
    --v->pending;
    gsize len = 0;
    char *line = g_data_input_stream_read_line_finish_utf8(G_DATA_INPUT_STREAM(src), res, &len, nullptr);
    if (v->dead || !line || G_DATA_INPUT_STREAM(src) != v->err) {   // gone, ended, or of a program before
        g_free(line);
        release(v);
        return;
    }
    v->err_tail += line;
    v->err_tail += "\n";
    if (v->err_tail.size() > 4000) v->err_tail.erase(0, v->err_tail.size() - 4000);
    g_free(line);
    ++v->pending;
    g_data_input_stream_read_line_async(v->err, G_PRIORITY_DEFAULT, nullptr, on_err_line, v);
}

void on_out_line(GObject *src, GAsyncResult *res, gpointer p) {
    auto *v = static_cast<View *>(p);
    --v->pending;
    gsize len = 0;
    char *line = g_data_input_stream_read_line_finish_utf8(G_DATA_INPUT_STREAM(src), res, &len, nullptr);
    if (v->dead || G_DATA_INPUT_STREAM(src) != v->out) {   // the tab is gone, or a program stopped before (restart)
        g_free(line);
        release(v);
        return;
    }
    if (!line) {                                   // the program ended
        stopped(v);
        return;
    }
    if (len) handle_line(v, line);
    g_free(line);
    if (v->dead || G_DATA_INPUT_STREAM(src) != v->out) return;
    ++v->pending;
    g_data_input_stream_read_line_async(v->out, G_PRIORITY_DEFAULT, nullptr, on_out_line, v);
}

void kill_program(View *v) {
    if (v->stop_timer) g_source_remove(v->stop_timer);
    v->stop_timer = 0;
    if (v->proc) {
        g_subprocess_force_exit(v->proc);
        g_object_unref(v->proc);
    }
    v->proc = nullptr;
    v->in = nullptr;                               // owned by the subprocess
    g_clear_object(&v->out);
    g_clear_object(&v->err);
}

void stopped(View *v) {
    bool was_busy = v->busy_now;
    std::string tail = v->err_tail;
    kill_program(v);
    set_busy(v, false);
    if (was_busy) {
        while (!tail.empty() && (tail.back() == '\n' || tail.back() == ' ')) tail.pop_back();
        add_row(v, note("Claude stopped." + (tail.empty() ? std::string() : "\n" + tail), "claude-error"));
    }
    take_back(v);
    v->err_tail.clear();
}

// One tab for one conversation: two (a second OpusFM window too) would both write into it and work on the same thing
// without knowing of each other. The lock ends with the process, also after a crash. -1 = it is open elsewhere,
// -2 = no lock can be made here (goes on without one).
int lock_conversation(const std::string &id) {
    std::string dir = std::string(g_get_user_runtime_dir()) + "/opusfm";
    g_mkdir_with_parents(dir.c_str(), 0700);
    int fd = ::open((dir + "/claude-" + id + ".lock").c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return -2;
    if (::flock(fd, LOCK_EX | LOCK_NB) == 0) return fd;
    bool taken = errno == EWOULDBLOCK;
    ::close(fd);
    return taken ? -1 : -2;
}

// Claude runs in one OpusFM only (like Tox): the first one with a Claude tab has it until its last Claude tab closes.
int g_views = 0;                                   // the Claude tabs of this OpusFM
std::vector<View *> g_open;                        // the same tabs (to show the limits in all of them)
int g_app_lock = -1;
constexpr const char *kElsewhere = "Claude is already open in another running OpusFM. Go on there, or close it there and "
                                   "write here again.";

bool claude_is_ours() {
    if (g_app_lock == -1) g_app_lock = lock_conversation("app");
    return g_app_lock != -1;
}

void view_closed() {
    if (--g_views > 0) return;
    if (g_app_lock >= 0) ::close(g_app_lock);
    g_app_lock = -1;
}

// The conversation of the tab and its lock ("" = none).
void set_session(View *v, const std::string &id, int lock_fd) {
    if (v->lock_fd >= 0) ::close(v->lock_fd);
    v->lock_fd = lock_fd;
    v->session = id;
}

bool start(View *v) {
    if (!claude_is_ours()) {
        add_row(v, note(kElsewhere, "claude-error"));
        return false;
    }
    std::string prog = program();
    if (prog.empty()) {
        add_row(v, note("The program claude was not found. Install Claude Code (or its extension of VS Code), "
                        "or set its path in Settings → Services → Claude.", "claude-error"));
        return false;
    }
    std::vector<std::string> args = {prog, "-p", "--input-format", "stream-json", "--output-format", "stream-json",
                                     "--verbose", "--include-partial-messages", "--replay-user-messages", "--permission-prompt-tool", "stdio",
                                     "--append-system-prompt", kSystemNote};
    std::string model = v->model.empty() ? g_model : v->model;
    if (!model.empty() && model != "default") { args.push_back("--model"); args.push_back(model); }
    if (!v->perm.empty()) { args.push_back("--permission-mode"); args.push_back(v->perm); }
    if (!v->effort.empty()) { args.push_back("--effort"); args.push_back(v->effort); }
    if (!v->session.empty()) { args.push_back("--resume"); args.push_back(v->session); }
    std::vector<const char *> argv;
    for (const auto &a : args) argv.push_back(a.c_str());
    argv.push_back(nullptr);

    GSubprocessLauncher *l = g_subprocess_launcher_new(static_cast<GSubprocessFlags>(
        G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE));
    g_subprocess_launcher_set_cwd(l, v->dir.c_str());
    g_subprocess_launcher_unsetenv(l, "CLAUDECODE");       // OpusFM started from a Claude Code terminal
    {   // its own folder first in PATH: Claude can run `claude …` itself (the program of VS Code is not in PATH)
        gchar *pdir = g_path_get_dirname(prog.c_str());
        const char *path = g_getenv("PATH");
        std::string np = std::string(pdir) + (path && *path ? std::string(":") + path : std::string());
        g_subprocess_launcher_setenv(l, "PATH", np.c_str(), TRUE);
        g_free(pdir);
    }
    GError *e = nullptr;
    v->proc = g_subprocess_launcher_spawnv(l, argv.data(), &e);
    g_object_unref(l);
    if (!v->proc) {
        add_row(v, note(std::string("Cannot start Claude: ") + (e ? e->message : "?"), "claude-error"));
        g_clear_error(&e);
        return false;
    }
    v->in = g_subprocess_get_stdin_pipe(v->proc);
    v->out = g_data_input_stream_new(g_subprocess_get_stdout_pipe(v->proc));
    v->err = g_data_input_stream_new(g_subprocess_get_stderr_pipe(v->proc));
    g_data_input_stream_set_newline_type(v->out, G_DATA_STREAM_NEWLINE_TYPE_LF);
    v->pending += 2;
    g_data_input_stream_read_line_async(v->out, G_PRIORITY_DEFAULT, nullptr, on_out_line, v);
    g_data_input_stream_read_line_async(v->err, G_PRIORITY_DEFAULT, nullptr, on_err_line, v);
    return true;
}

// ---- what Claude says -------------------------------------------------------------------------------------------

void end_stream(View *v) {
    v->stream = nullptr;
    v->stream_box = nullptr;
    v->stream_text.clear();
    v->stream_done = 0;
    v->code = nullptr;
    v->skip_line = false;
}

bool is_fence(const std::string &t, size_t line_start, size_t line_end) {
    size_t a = t.find_first_not_of(" \t", line_start);
    return a != std::string::npos && a < line_end && a + 3 <= t.size() &&
           (t.compare(a, 3, "```") == 0 || t.compare(a, 3, "~~~") == 0);
}

bool blank(const std::string &t) { return t.find_first_not_of(" \n\t\r") == std::string::npos; }

// A finished part of the answer (Markdown) or a code block, in the row above the label being written.
void stream_put(View *v, GtkWidget *w) {
    gtk_box_insert_child_after(GTK_BOX(v->stream_box), w, gtk_widget_get_prev_sibling(v->stream));
}

// What has come so far: text before a code block formatted, the code block shown coloured from its first line
// (and filled in as it is written), the text after it in the label again. `final`: the whole block is here.
void pump(View *v, bool final) {
    std::string &t = v->stream_text;
    for (;;) {
        if (v->skip_line) {                                   // the rest of the closing fence line
            size_t nl = t.find('\n');
            if (nl == std::string::npos) {
                if (final) { v->stream_done += t.size(); t.clear(); v->skip_line = false; }
                break;
            }
            v->stream_done += nl + 1;
            t.erase(0, nl + 1);
            v->skip_line = false;
            continue;
        }
        if (!v->code) {                                       // text: look for the line that opens a code block
            size_t pos = 0, open_at = std::string::npos, open_end = 0;
            while (pos < t.size()) {
                size_t nl = t.find('\n', pos);
                if (nl == std::string::npos && !final) break;   // the fence line is not complete yet
                size_t end = nl == std::string::npos ? t.size() : nl;
                if (is_fence(t, pos, end)) { open_at = pos; open_end = end; break; }
                pos = end + 1;
            }
            if (open_at == std::string::npos) {
                if (final) {
                    if (!blank(t)) stream_put(v, mdview::text_widget(t));
                    v->stream_done += t.size();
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
            size_t cut = std::min(open_end + 1, t.size());
            v->stream_done += cut;
            t.erase(0, cut);
            continue;
        }
        // in a code block: up to its closing fence (a line starting with ``` even before its end has come)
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
            if (!final) {                                     // a beginning fence of the last line ("``") not shown
                size_t ls = code.rfind('\n');
                ls = ls == std::string::npos ? 0 : ls + 1;
                size_t a = code.find_first_not_of(" \t", ls);
                if (a != std::string::npos && (code[a] == '`' || code[a] == '~')) code.resize(ls);
            }
            while (!code.empty() && code.back() == '\n') code.pop_back();
            mdview::code_set_text(v->code, code);
            if (final) { v->stream_done += t.size(); t.clear(); v->code = nullptr; }
            break;
        }
        std::string code = t.substr(0, close_at);
        while (!code.empty() && code.back() == '\n') code.pop_back();
        mdview::code_set_text(v->code, code);
        v->code = nullptr;
        size_t nl = t.find('\n', close_at);
        size_t cut = nl == std::string::npos ? t.size() : nl + 1;
        if (nl == std::string::npos && !final) v->skip_line = true;
        v->stream_done += cut;
        t.erase(0, cut);
    }
    gtk_label_set_text(GTK_LABEL(v->stream), v->code ? "" : t.c_str());
    gtk_widget_set_visible(v->stream, !v->code && !blank(t));
}

void stream_delta(View *v, const char *text) {
    if (!v->stream) {
        v->stream_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_widget_add_css_class(v->stream_box, "claude-text");
        v->stream = note("", "claude-stream");
        gtk_label_set_selectable(GTK_LABEL(v->stream), FALSE);   // while it is written (a selection would jump)
        gtk_box_append(GTK_BOX(v->stream_box), v->stream);
        v->tool_group = v->tool_box = nullptr;     // text: the next tools make a new line
        add_answer(v, v->stream_box);
    }
    v->stream_text += text;
    pump(v, false);
    scroll_down(v);
}

// A finished text block: what is not shown formatted yet (from where the written parts ended) formatted now.
void text_block(View *v, const char *text) {
    if (v->stream) {
        std::string all = text;
        v->stream_text = v->stream_done <= all.size() ? all.substr(v->stream_done) : std::string();
        pump(v, true);
        gtk_box_remove(GTK_BOX(v->stream_box), v->stream);
        scroll_down(v);
    } else {
        GtkWidget *md = mdview::text_widget(text);
        gtk_widget_add_css_class(md, "claude-text");
        v->tool_group = v->tool_box = nullptr;
        add_answer(v, md);
    }
    end_stream(v);
}

void tool_use(View *v, JsonObject *b) {
    const char *id = jstr(b, "id");
    const char *name = jstr(b, "name");
    std::string what = tool_summary(jobj(b, "input"));
    gchar *head = g_markup_printf_escaped("<b>%s</b>  <span alpha='70%%'>%s</span>", name ? name : "?", what.c_str());
    GtkWidget *x = gtk_expander_new(head);
    g_free(head);
    gtk_expander_set_use_markup(GTK_EXPANDER(x), TRUE);
    if (GtkWidget *lbl = gtk_expander_get_label_widget(GTK_EXPANDER(x)); lbl && GTK_IS_LABEL(lbl)) {
        gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
        gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    }
    gtk_widget_add_css_class(x, "claude-tool");
    gtk_expander_set_child(GTK_EXPANDER(x), note("…", "claude-tool-out"));
    if (id) v->tools[id] = x;
    if (!v->tool_group) {                          // the first of a row: its folded line
        v->tool_group = gtk_expander_new("");
        gtk_widget_add_css_class(v->tool_group, "claude-tools");
        v->tool_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_expander_set_child(GTK_EXPANDER(v->tool_group), v->tool_box);
        v->tool_counts.clear();
        add_answer(v, v->tool_group);
    }
    gtk_box_append(GTK_BOX(v->tool_box), x);
    std::string kind = tool_kind(name);
    auto c = std::find_if(v->tool_counts.begin(), v->tool_counts.end(), [&](const auto &p) { return p.first == kind; });
    if (c == v->tool_counts.end()) v->tool_counts.push_back({kind, 1});
    else ++c->second;
    gtk_expander_set_label(GTK_EXPANDER(v->tool_group), tools_line(v->tool_counts).c_str());
    scroll_down(v);
}

void tool_result(View *v, JsonObject *b) {
    const char *id = jstr(b, "tool_use_id");
    auto it = id ? v->tools.find(id) : v->tools.end();
    if (it == v->tools.end()) return;
    std::string text = result_text(json_object_has_member(b, "content") ? json_object_get_member(b, "content") : nullptr);
    if (text.size() > 8000) text = text.substr(0, 8000) + "\n…";
    while (!text.empty() && text.back() == '\n') text.pop_back();
    GtkWidget *out = note(text.empty() ? "(nothing)" : text, "claude-tool-out");
    gtk_expander_set_child(GTK_EXPANDER(it->second), out);
    if (jbool(b, "is_error")) {
        gtk_widget_add_css_class(it->second, "failed");
        GtkWidget *box = gtk_widget_get_parent(it->second);   // its folded line shows it too
        if (GtkWidget *grp = box ? gtk_widget_get_parent(box) : nullptr; grp && GTK_IS_EXPANDER(grp))
            gtk_widget_add_css_class(grp, "failed");
    }
    else gtk_widget_add_css_class(it->second, "done");
}

// ---- permissions ------------------------------------------------------------------------------------------------

void answer(View *v, const std::string &request_id, bool allow, const std::string &input_json) {
    JsonBuilder *b = json_builder_new();
    json_builder_begin_object(b);
    json_builder_set_member_name(b, "type");
    json_builder_add_string_value(b, "control_response");
    json_builder_set_member_name(b, "response");
    json_builder_begin_object(b);
    json_builder_set_member_name(b, "subtype");
    json_builder_add_string_value(b, "success");
    json_builder_set_member_name(b, "request_id");
    json_builder_add_string_value(b, request_id.c_str());
    json_builder_set_member_name(b, "response");
    json_builder_begin_object(b);
    json_builder_set_member_name(b, "behavior");
    json_builder_add_string_value(b, allow ? "allow" : "deny");
    if (allow) {
        json_builder_set_member_name(b, "updatedInput");
        JsonNode *in = json_from_string(input_json.empty() ? "{}" : input_json.c_str(), nullptr);
        json_builder_add_value(b, in ? in : json_node_init_object(json_node_alloc(), json_object_new()));
    } else {
        json_builder_set_member_name(b, "message");
        json_builder_add_string_value(b, "The user did not allow this (in the OpusFM tab).");
    }
    json_builder_end_object(b);
    json_builder_end_object(b);
    json_builder_end_object(b);
    JsonNode *root = json_builder_get_root(b);
    write_line(v, root);
    json_node_unref(root);
    g_object_unref(b);
}

void ask_done(Ask *a, int how) {                   // 0 deny, 1 allow, 2 allow always (this tool, this tab)
    View *v = a->v;
    if (how == 2) v->always.insert(a->tool);
    answer(v, a->request_id, how != 0, a->input_json);
    GtkWidget *res = gtk_label_new(how == 0 ? "Not allowed" : how == 1 ? "Allowed" : ("Allowed: " + a->tool + " always in this tab").c_str());
    gtk_widget_add_css_class(res, "dim-label");
    gtk_label_set_xalign(GTK_LABEL(res), 0.0f);
    gtk_box_insert_child_after(GTK_BOX(a->card), res, a->buttons);
    // the clicked button is still in the middle of its click and has the focus: not destroyed now (GTK would touch a
    // freed widget), only hidden, without its handlers (they point to `a`, deleted below)
    gtk_widget_grab_focus(v->input);
    for (GtkWidget *b = gtk_widget_get_first_child(a->buttons); b; b = gtk_widget_get_next_sibling(b))
        g_signal_handlers_disconnect_by_data(b, a);
    gtk_widget_set_visible(a->buttons, FALSE);
    gtk_widget_add_css_class(a->card, how ? "allowed" : "denied");
    v->asks.erase(std::remove(v->asks.begin(), v->asks.end(), a), v->asks.end());
    delete a;
    set_busy(v, true);
}

void on_allow(GtkButton *, gpointer p) { ask_done(static_cast<Ask *>(p), 1); }
void on_always(GtkButton *, gpointer p) { ask_done(static_cast<Ask *>(p), 2); }
void on_deny(GtkButton *, gpointer p) { ask_done(static_cast<Ask *>(p), 0); }

// What will happen, shown on the card: the command, the file and the beginning of its new text, the change …
std::string ask_details(const std::string &tool, JsonObject *in) {
    std::string d;
    auto add = [&](const char *label, const char *key, size_t max) {
        if (const char *s = jstr(in, key)) {
            std::string t = s;
            if (t.size() > max) t = t.substr(0, max) + "\n…";
            d += (d.empty() ? "" : "\n") + std::string(label) + t;
        }
    };
    if (tool == "Bash") {
        add("", "command", 2000);
        add("# ", "description", 300);
    } else if (tool == "Write") {
        add("", "file_path", 500);
        add("\n", "content", 1200);
    } else if (tool == "Edit" || tool == "MultiEdit") {
        add("", "file_path", 500);
        add("\n− ", "old_string", 800);
        add("\n+ ", "new_string", 800);
    } else {
        std::string s = tool_summary(in);
        if (!s.empty()) d = s;
        else if (in) {
            JsonNode *n = json_node_init_object(json_node_alloc(), in);
            d = shorten(to_json(n), 600);
            json_node_unref(n);
        }
    }
    return d;
}

void can_use_tool(View *v, const char *request_id, JsonObject *req) {
    const char *tool = jstr(req, "tool_name");
    JsonObject *in = jobj(req, "input");
    std::string input_json = "{}";
    if (json_object_has_member(req, "input")) input_json = to_json(json_object_get_member(req, "input"));
    if (tool && v->always.count(tool)) {
        answer(v, request_id, true, input_json);
        return;
    }
    end_stream(v);
    auto *a = new Ask;
    a->v = v;
    a->request_id = request_id;
    a->tool = tool ? tool : "?";
    a->input_json = input_json;
    a->card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_add_css_class(a->card, "claude-ask");
    const char *desc = jstr(req, "description");
    std::string head = "Claude wants to use " + a->tool + (desc && *desc ? std::string(": ") + desc : std::string());
    GtkWidget *h = note(head, "claude-ask-head");
    gtk_box_append(GTK_BOX(a->card), h);
    std::string details = ask_details(a->tool, in);
    if (!details.empty()) gtk_box_append(GTK_BOX(a->card), note(details, "claude-ask-body"));
    a->buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *yes = gtk_button_new_with_label("Allow");
    gtk_widget_add_css_class(yes, "suggested-action");
    GtkWidget *always = gtk_button_new_with_label(("Always " + a->tool + " in this tab").c_str());
    GtkWidget *no = gtk_button_new_with_label("Do not allow");
    g_signal_connect(yes, "clicked", G_CALLBACK(on_allow), a);
    g_signal_connect(always, "clicked", G_CALLBACK(on_always), a);
    g_signal_connect(no, "clicked", G_CALLBACK(on_deny), a);
    gtk_box_append(GTK_BOX(a->buttons), yes);
    gtk_box_append(GTK_BOX(a->buttons), always);
    gtk_box_append(GTK_BOX(a->buttons), no);
    gtk_box_append(GTK_BOX(a->card), a->buttons);
    v->asks.push_back(a);
    add_answer(v, a->card);
    set_busy(v, true, "Claude waits for your answer above");
    // not while you write a message: the next Space or Enter would press Allow
    if (gtk_widget_get_root(yes) && gtk_text_buffer_get_char_count(gtk_text_view_get_buffer(GTK_TEXT_VIEW(v->input))) == 0)
        gtk_widget_grab_focus(yes);
}

void control_request(View *v, JsonObject *o) {
    const char *id = jstr(o, "request_id");
    JsonObject *req = jobj(o, "request");
    const char *sub = jstr(req, "subtype");
    if (!id || !sub) return;
    if (!strcmp(sub, "can_use_tool")) {
        can_use_tool(v, id, req);
        return;
    }
    // anything else (hooks, MCP …) is not offered by this tab: an error answer, so that nothing waits for it
    JsonBuilder *b = json_builder_new();
    json_builder_begin_object(b);
    json_builder_set_member_name(b, "type");
    json_builder_add_string_value(b, "control_response");
    json_builder_set_member_name(b, "response");
    json_builder_begin_object(b);
    json_builder_set_member_name(b, "subtype");
    json_builder_add_string_value(b, "error");
    json_builder_set_member_name(b, "request_id");
    json_builder_add_string_value(b, id);
    json_builder_set_member_name(b, "error");
    json_builder_add_string_value(b, "Not supported by the OpusFM tab.");
    json_builder_end_object(b);
    json_builder_end_object(b);
    JsonNode *root = json_builder_get_root(b);
    write_line(v, root);
    json_node_unref(root);
    g_object_unref(b);
}

void result(View *v, JsonObject *o) {
    end_stream(v);
    bool stopping = v->stop_timer != 0;            // the end of a turn you stopped: no error for it
    if (v->stop_timer) g_source_remove(v->stop_timer);
    v->stop_timer = 0;
    double secs = v->turn_start ? (g_get_monotonic_time() - v->turn_start) / 1e6 : 0;
    set_busy(v, false);
    if (stopping) {
        add_answer(v, note("Stopped.", "claude-done"));
        if (!v->unread.empty()) kill_program(v);   // it would go on with them now; the next message resumes
        take_back(v);
        return;
    }
    bool more = !v->unread.empty();                // sent at once, but the answer was already ending: read now
    if (more) set_busy(v, true);
    const char *sub = jstr(o, "subtype");
    if (jbool(o, "is_error") || (sub && strcmp(sub, "success"))) {
        const char *r = jstr(o, "result");
        std::string why = r && *r ? r : (sub ? sub : "error");
        add_answer(v, note("Claude: " + why, "claude-error"));
        if (!more) take_back(v);                   // the limit, the network …: nothing more is sent by itself
        return;
    }
    char buf[64];
    if (secs >= 60) g_snprintf(buf, sizeof buf, "✓  %d min %d s", static_cast<int>(secs) / 60, static_cast<int>(secs) % 60);
    else g_snprintf(buf, sizeof buf, "✓  %.0f s", secs);
    add_answer(v, note(buf, "claude-done"));
    if (!more) send_next(v);
}

void handle_line(View *v, const std::string &line) {
    JsonParser *p = json_parser_new();
    if (!json_parser_load_from_data(p, line.c_str(), static_cast<gssize>(line.size()), nullptr) ||
        !JSON_NODE_HOLDS_OBJECT(json_parser_get_root(p))) {
        g_object_unref(p);
        return;
    }
    JsonObject *o = json_node_get_object(json_parser_get_root(p));
    const char *type = jstr(o, "type");
    const char *parent = jstr(o, "parent_tool_use_id");   // set = inside a sub-agent: not shown
    if (!type) {
    } else if (!strcmp(type, "system")) {
        const char *sub = jstr(o, "subtype");
        if (sub && !strcmp(sub, "init")) {
            if (const char *s = jstr(o, "session_id"); s && v->session != s) set_session(v, s, lock_conversation(s));
            const char *m = jstr(o, "model");
            update_title(v, m ? m : "");
            std::string fam, ver;
            if (m && parse_model(m, &fam, &ver)) {
                model_versions()[fam] = ver;
                if (v->model.empty()) g_default_family = fam;
                update_chip(v);
            }
        }
    } else if (!strcmp(type, "stream_event") && !parent) {
        JsonObject *ev = jobj(o, "event");
        const char *et = jstr(ev, "type");
        if (et && !strcmp(et, "content_block_delta")) {
            JsonObject *d = jobj(ev, "delta");
            const char *dt = jstr(d, "type");
            if (dt && !strcmp(dt, "text_delta"))
                if (const char *t = jstr(d, "text")) stream_delta(v, t);
        }
    } else if (!strcmp(type, "assistant") && !parent) {
        // what this answer was given and wrote = what the conversation takes now
        if (JsonObject *u = jobj(jobj(o, "message"), "usage")) {
            gint64 n = 0;
            for (const char *k : {"input_tokens", "cache_creation_input_tokens", "cache_read_input_tokens", "output_tokens"})
                if (json_object_has_member(u, k)) n += json_object_get_int_member(u, k);
            if (n > 0) { v->context = n; update_status(v, gtk_label_get_text(GTK_LABEL(v->busy_label))); }
        }
        JsonArray *content = jarr(jobj(o, "message"), "content");
        for (guint i = 0; content && i < json_array_get_length(content); ++i) {
            JsonObject *b = json_array_get_object_element(content, i);
            const char *bt = jstr(b, "type");
            if (!bt) continue;
            if (!strcmp(bt, "text")) {
                if (const char *t = jstr(b, "text"); t && *t) text_block(v, t);
            } else if (!strcmp(bt, "tool_use")) {
                end_stream(v);
                tool_use(v, b);
            }
        }
    } else if (!strcmp(type, "user") && jbool(o, "isReplay")) {
        message_read(v, jstr(o, "uuid"));
    } else if (!strcmp(type, "user")) {
        JsonArray *content = jarr(jobj(o, "message"), "content");
        for (guint i = 0; content && i < json_array_get_length(content); ++i) {
            JsonObject *b = json_array_get_object_element(content, i);
            const char *bt = jstr(b, "type");
            if (bt && !strcmp(bt, "tool_result")) tool_result(v, b);
        }
    } else if (!strcmp(type, "rate_limit_event")) {
        read_usage(jobj(o, "rate_limit_info"));
        if (v->usage) show_usage(v);
    } else if (!strcmp(type, "control_request")) {
        control_request(v, o);
    } else if (!strcmp(type, "result")) {
        if (JsonObject *mu = jobj(o, "modelUsage")) {        // the limit of the model that answered
            GList *names = json_object_get_members(mu);
            for (GList *i = names; i; i = i->next) {
                JsonObject *m = jobj(mu, static_cast<const char *>(i->data));
                if (m && json_object_has_member(m, "contextWindow"))
                    v->context_max = std::max(v->context_max, json_object_get_int_member(m, "contextWindow"));
            }
            g_list_free(names);
        }
        result(v, o);
    }
    g_object_unref(p);
}

// ---- what you say -----------------------------------------------------------------------------------------------

void show_chips(View *v) {
    update_status(v);
    while (GtkWidget *c = gtk_widget_get_first_child(v->chips)) gtk_box_remove(GTK_BOX(v->chips), c);
    for (size_t i = 0; i < v->attach.size(); ++i) {
        gchar *base = g_path_get_basename(v->attach[i].c_str());
        GtkWidget *chip = gtk_button_new();
        GtkWidget *cb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        if (picture_file(v->attach[i])) gtk_box_append(GTK_BOX(cb), thumb(v->attach[i], 32));   // what it is, at a glance
        GtkWidget *cl = gtk_label_new((std::string(base) + "  ✕").c_str());
        gtk_label_set_ellipsize(GTK_LABEL(cl), PANGO_ELLIPSIZE_MIDDLE);
        gtk_label_set_max_width_chars(GTK_LABEL(cl), 28);
        gtk_box_append(GTK_BOX(cb), cl);
        gtk_button_set_child(GTK_BUTTON(chip), cb);
        g_free(base);
        gtk_widget_add_css_class(chip, "claude-chip");
        gtk_widget_set_tooltip_text(chip, (v->attach[i] + "\nClick: leave it out").c_str());
        g_object_set_data(G_OBJECT(chip), "index", GINT_TO_POINTER(static_cast<int>(i)));
        g_signal_connect(chip, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer p) {
            auto *v = static_cast<View *>(p);
            size_t i = static_cast<size_t>(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "index")));
            if (i < v->attach.size()) v->attach.erase(v->attach.begin() + static_cast<long>(i));
            show_chips(v);
        }), v);
        gtk_box_append(GTK_BOX(v->chips), chip);
    }
    gtk_widget_set_visible(v->chips, !v->attach.empty());
}

void back_to_input(View *v, const std::vector<Message> &list);

// The messages written while Claude works, above the input: the sent ones it has not read yet, then the queue.
void show_waiting(View *v) {
    while (GtkWidget *c = gtk_widget_get_first_child(v->waiting)) gtk_box_remove(GTK_BOX(v->waiting), c);
    auto line = [](const char *what, const Message &m, const char *end) {
        std::string t = m.text;
        for (char &c : t)
            if (c == '\n') c = ' ';
        if (!m.files.empty())
            t += (t.empty() ? "" : "  ") + std::string("📎 ") + std::to_string(m.files.size());
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        GtkWidget *l = gtk_label_new((std::string(what) + t).c_str());
        gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
        gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
        gtk_widget_set_hexpand(l, TRUE);
        gtk_box_append(GTK_BOX(row), l);
        gtk_box_append(GTK_BOX(row), gtk_label_new(end));
        return row;
    };
    for (const Message &m : v->unread) {
        GtkWidget *row = line("Sent:  ", m, "");
        gtk_widget_add_css_class(row, "claude-sent");
        gtk_widget_set_tooltip_text(row, "Claude reads it after the step it is at");
        gtk_box_append(GTK_BOX(v->waiting), row);
    }
    for (size_t i = 0; i < v->queue.size(); ++i) {
        GtkWidget *b = gtk_button_new();
        gtk_button_set_child(GTK_BUTTON(b), line("In the queue:  ", v->queue[i], "✕"));
        gtk_widget_add_css_class(b, "claude-chip");
        gtk_widget_set_focusable(b, FALSE);
        gtk_widget_set_tooltip_text(b, "Sent when Claude is done\nClick: back into the input");
        g_object_set_data(G_OBJECT(b), "index", GINT_TO_POINTER(static_cast<int>(i)));
        g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer p) {
            auto *v = static_cast<View *>(p);
            size_t i = static_cast<size_t>(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "index")));
            if (i >= v->queue.size()) return;
            Message m = v->queue[i];
            v->queue.erase(v->queue.begin() + static_cast<long>(i));
            back_to_input(v, {m});
        }), v);
        gtk_widget_set_hexpand(b, TRUE);
        // like VS Code: this one goes to Claude now, as Ctrl+Enter would have sent it
        GtkWidget *now = gtk_button_new_from_icon_name("opusfm-send-symbolic");
        gtk_widget_add_css_class(now, "claude-chip");
        gtk_widget_set_focusable(now, FALSE);
        gtk_widget_set_tooltip_text(now, "Send it now (Claude reads it after the step it is at)");
        g_object_set_data(G_OBJECT(now), "index", GINT_TO_POINTER(static_cast<int>(i)));
        g_signal_connect(now, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer p) {
            auto *v = static_cast<View *>(p);
            size_t i = static_cast<size_t>(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "index")));
            if (i >= v->queue.size() || !v->proc || v->stop_timer) return;   // being stopped: nothing goes into that
            Message m = v->queue[i];
            v->queue.erase(v->queue.begin() + static_cast<long>(i));
            v->unread.push_back(m);
            write_message(v, m);
            show_waiting(v);
        }), v);
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
        gtk_box_append(GTK_BOX(row), b);
        gtk_box_append(GTK_BOX(row), now);
        gtk_box_append(GTK_BOX(v->waiting), row);
    }
    gtk_widget_set_visible(v->waiting, !v->unread.empty() || !v->queue.empty());
}

// Messages not sent (or not read) go back into the input, before what is written there.
void back_to_input(View *v, const std::vector<Message> &list) {
    std::string text;
    for (const Message &m : list) {
        if (!m.text.empty()) text += m.text + "\n";
        for (const auto &f : m.files)
            if (std::find(v->attach.begin(), v->attach.end(), f) == v->attach.end()) v->attach.push_back(f);
    }
    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(v->input));
    if (gtk_text_buffer_get_char_count(buf) == 0 && !text.empty()) text.pop_back();
    GtkTextIter start;
    gtk_text_buffer_get_start_iter(buf, &start);
    gtk_text_buffer_insert(buf, &start, text.c_str(), -1);
    show_chips(v);
    show_waiting(v);
    if (gtk_widget_get_root(v->input)) gtk_widget_grab_focus(v->input);
}

void take_back(View *v) {
    if (v->unread.empty() && v->queue.empty()) return;
    std::vector<Message> all = std::move(v->unread);
    all.insert(all.end(), v->queue.begin(), v->queue.end());
    v->unread.clear();
    v->queue.clear();
    back_to_input(v, all);
}

void write_message(View *v, const Message &m) {
    std::string content = m.text;
    if (!m.files.empty()) {
        content += std::string(content.empty() ? "" : "\n\n") + "Files from OpusFM:";
        for (const auto &f : m.files) content += "\n- " + f;
    }
    JsonBuilder *jb = json_builder_new();
    json_builder_begin_object(jb);
    json_builder_set_member_name(jb, "type");
    json_builder_add_string_value(jb, "user");
    json_builder_set_member_name(jb, "uuid");
    json_builder_add_string_value(jb, m.uuid.c_str());
    json_builder_set_member_name(jb, "message");
    json_builder_begin_object(jb);
    json_builder_set_member_name(jb, "role");
    json_builder_add_string_value(jb, "user");
    json_builder_set_member_name(jb, "content");
    json_builder_add_string_value(jb, content.c_str());
    json_builder_end_object(jb);
    json_builder_end_object(jb);
    JsonNode *root = json_builder_get_root(jb);
    write_line(v, root);
    json_node_unref(root);
    g_object_unref(jb);
}

// The bubble of a message Claude reads now; what it says next is a new answer.
void show_message(View *v, const Message &m) {
    end_turn(v);
    end_stream(v);
    add_row(v, user_bubble(m.text, m.files));
}

// A message sent at once: now Claude has read it.
void message_read(View *v, const char *uuid) {
    auto it = std::find_if(v->unread.begin(), v->unread.end(), [&](const Message &m) { return uuid && m.uuid == uuid; });
    if (it == v->unread.end()) return;             // one sent while Claude was free: shown already
    show_message(v, *it);
    v->unread.erase(it);
    show_waiting(v);
}

// Claude is done: the first message of the queue.
void send_next(View *v) {
    if (v->queue.empty() || !v->proc) return;
    Message m = v->queue.front();
    v->queue.erase(v->queue.begin());
    show_waiting(v);
    show_message(v, m);
    write_message(v, m);
    set_busy(v, true);
}

// Enter / Send. While Claude works, the message waits in the queue, or (`at_once`, Ctrl+Enter) goes to it now.
void send_message(View *v, bool at_once) {
    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(v->input));
    GtkTextIter a, b;
    gtk_text_buffer_get_bounds(buf, &a, &b);
    gchar *raw = gtk_text_buffer_get_text(buf, &a, &b, FALSE);
    Message m;
    m.text = raw ? raw : "";
    g_free(raw);
    while (!m.text.empty() && (m.text.back() == '\n' || m.text.back() == ' ')) m.text.pop_back();
    if (m.text.empty() && v->attach.empty()) return;
    if (!v->busy_now && !v->proc && !start(v)) return;

    m.files = std::move(v->attach);
    v->attach.clear();
    gchar *id = g_uuid_string_random();
    m.uuid = id;
    g_free(id);
    gtk_text_buffer_set_text(buf, "", 0);
    show_chips(v);
    if (v->busy_now) {
        bool now = at_once && v->proc && !v->stop_timer;       // being stopped: nothing is sent into that
        (now ? v->unread : v->queue).push_back(m);
        if (now) write_message(v, m);
        show_waiting(v);
        return;
    }
    show_message(v, m);
    write_message(v, m);
    set_busy(v, true);
}

// Stop: Claude is asked to stop the turn; if it does not answer soon, the program goes (the next message continues
// the same conversation with --resume).
void stop_turn(View *v) {
    if (!v->proc) return;
    for (Ask *a : std::vector<Ask *>(v->asks)) ask_done(a, 0);
    JsonBuilder *b = json_builder_new();
    json_builder_begin_object(b);
    json_builder_set_member_name(b, "type");
    json_builder_add_string_value(b, "control_request");
    json_builder_set_member_name(b, "request_id");
    json_builder_add_string_value(b, ("opusfm-stop-" + std::to_string(++v->interrupt_no)).c_str());
    json_builder_set_member_name(b, "request");
    json_builder_begin_object(b);
    json_builder_set_member_name(b, "subtype");
    json_builder_add_string_value(b, "interrupt");
    json_builder_end_object(b);
    json_builder_end_object(b);
    JsonNode *root = json_builder_get_root(b);
    write_line(v, root);
    json_node_unref(root);
    g_object_unref(b);
    set_busy(v, true, "Stopping…");
    if (v->stop_timer) g_source_remove(v->stop_timer);
    v->stop_timer = g_timeout_add_seconds_once(4, [](gpointer p) {
        auto *v = static_cast<View *>(p);
        v->stop_timer = 0;
        if (!v->busy_now) return;
        kill_program(v);
        set_busy(v, false);
        end_stream(v);
        add_row(v, note("Stopped.", "claude-done"));
        take_back(v);
    }, v);
}

void new_conversation(View *v) {
    kill_program(v);
    for (Ask *a : v->asks) delete a;
    v->asks.clear();
    set_session(v, "", -1);
    v->context = 0;
    v->tools.clear();
    v->always.clear();
    end_stream(v);
    set_busy(v, false);
    take_back(v);
    while (GtkWidget *c = gtk_widget_get_first_child(v->list)) gtk_box_remove(GTK_BOX(v->list), c);
    end_turn(v);
    v->welcome = nullptr;                          // an empty conversation shows no text (he asked 2026-11-29)
    update_title(v);
}

void mic_click(View *v);                           // dictation (below)

// ---- the history: the conversations Claude Code keeps of this folder (~/.claude/projects/<folder>/*.jsonl) ----

std::string projects_dir(const std::string &dir) {
    std::string enc;                               // Claude Code: every character but a letter or digit is "-"
    for (char c : dir) enc += g_ascii_isalnum(c) ? c : '-';
    const char *cfg = g_getenv("CLAUDE_CONFIG_DIR");
    std::string base = cfg && *cfg ? cfg : std::string(g_get_home_dir()) + "/.claude";
    return base + "/projects/" + enc;
}


// The text a person wrote (a string, or its text blocks without the notes added by the program: "<…>")
std::string user_text(JsonObject *msg) {
    if (!msg || !json_object_has_member(msg, "content")) return "";
    JsonNode *c = json_object_get_member(msg, "content");
    if (JSON_NODE_HOLDS_VALUE(c) && json_node_get_value_type(c) == G_TYPE_STRING) {
        const char *t = json_node_get_string(c);
        return t && *t != '<' ? t : "";
    }
    std::string out;
    if (JSON_NODE_HOLDS_ARRAY(c)) {
        JsonArray *a = json_node_get_array(c);
        for (guint i = 0; i < json_array_get_length(a); ++i) {
            JsonObject *b = json_array_get_object_element(a, i);
            const char *bt = jstr(b, "type");
            const char *t = jstr(b, "text");
            if (bt && !strcmp(bt, "text") && t && *t != '<') out += std::string(out.empty() ? "" : "\n") + t;
        }
    }
    return out;
}

std::vector<Past> past_conversations(const std::string &dir) {
    std::vector<Past> all;
    std::string pdir = projects_dir(dir);
    GDir *d = g_dir_open(pdir.c_str(), 0, nullptr);
    if (!d) return all;
    while (const char *name = g_dir_read_name(d)) {
        if (!g_str_has_suffix(name, ".jsonl")) continue;
        GStatBuf st;
        std::string path = pdir + "/" + name;
        if (g_stat(path.c_str(), &st) != 0) continue;
        Past p;
        p.id = std::string(name, strlen(name) - 6);
        p.mtime = st.st_mtime;
        all.push_back(p);
    }
    g_dir_close(d);
    std::sort(all.begin(), all.end(), [](const Past &a, const Past &b) { return a.mtime > b.mtime; });
    std::vector<Past> out;
    for (auto &p : all) {                          // the newest 40 with a title (the name Claude gave, or the 1st question)
        if (out.size() >= 40) break;
        gchar *data = nullptr;
        if (!g_file_get_contents((pdir + "/" + p.id + ".jsonl").c_str(), &data, nullptr, nullptr)) continue;
        std::string first, title;
        for (char *line = data, *nl; line && *line; line = nl ? nl + 1 : nullptr) {
            nl = strchr(line, '\n');
            if (nl) *nl = 0;
            bool t = strstr(line, "\"ai-title\"") != nullptr;
            bool u = strstr(line, "\"type\":\"user\"") != nullptr;
            if (!t && !u) continue;
            JsonParser *jp = json_parser_new();
            if (json_parser_load_from_data(jp, line, -1, nullptr) && JSON_NODE_HOLDS_OBJECT(json_parser_get_root(jp))) {
                JsonObject *o = json_node_get_object(json_parser_get_root(jp));
                if (t) { if (const char *s = jstr(o, "aiTitle")) title = s; }
                else if (!jbool(o, "isSidechain") && !jbool(o, "isMeta")) {
                    std::string said = user_text(jobj(o, "message"));
                    if (!said.empty()) {
                        ++p.asked;
                        if (first.empty()) first = said;
                    }
                }
            }
            g_object_unref(jp);
        }
        g_free(data);
        if (first.empty() && title.empty()) continue;          // nothing said in it
        if (first.rfind("Reply with the single word OK.", 0) == 0) continue;   // the old checks of the limits
        p.title = shorten(title.empty() ? first : title, 70);
        out.push_back(p);
    }
    return out;
}

void open_conversation(View *v, const std::string &id) {
    if (id == v->session) return;                  // it is in this tab already
    int lock = lock_conversation(id);
    if (lock == -1) {
        add_row(v, note("This conversation is open in another tab or in another running OpusFM. Go on there, or close it "
                        "there and open it here again.", "claude-error"));
        return;
    }
    new_conversation(v);
    set_session(v, id, lock);                      // the next message goes on with --resume <id>
    v->context = 0;                                // known again with the next answer
    gchar *data = nullptr;
    if (!g_file_get_contents((projects_dir(v->dir) + "/" + id + ".jsonl").c_str(), &data, nullptr, nullptr)) {
        add_row(v, note("This conversation cannot be read.", "claude-error"));
        return;
    }
    int shown = 0;
    for (char *line = data, *nl; line && *line; line = nl ? nl + 1 : nullptr) {
        nl = strchr(line, '\n');
        if (nl) *nl = 0;
        bool is_user = strstr(line, "\"type\":\"user\"") != nullptr;
        bool is_asst = strstr(line, "\"type\":\"assistant\"") != nullptr;
        bool is_queued = strstr(line, "\"queued_command\"") != nullptr;   // a message sent while Claude worked
        if (!is_user && !is_asst && !is_queued) continue;
        JsonParser *jp = json_parser_new();
        if (json_parser_load_from_data(jp, line, -1, nullptr) && JSON_NODE_HOLDS_OBJECT(json_parser_get_root(jp))) {
            JsonObject *o = json_node_get_object(json_parser_get_root(jp));
            const char *type = jstr(o, "type");
            JsonObject *msg = jobj(o, "message");
            if (type && !jbool(o, "isSidechain") && !jbool(o, "isMeta")) {
                if (!strcmp(type, "attachment")) {
                    JsonObject *q = jobj(o, "attachment");
                    const char *kind = jstr(q, "type"), *mode = jstr(q, "commandMode"), *t = jstr(q, "prompt");
                    if (kind && !strcmp(kind, "queued_command") && mode && !strcmp(mode, "prompt") && t && *t) {
                        Message m;
                        m.text = split_files(t, m.files);
                        show_message(v, m);
                        ++shown;
                    }
                } else if (!strcmp(type, "user")) {
                    std::string t = user_text(msg);
                    if (!t.empty()) {
                        std::vector<std::string> files;
                        std::string text = split_files(t, files);
                        end_turn(v);
                        gtk_box_append(GTK_BOX(v->list), user_bubble(text, files));
                        ++shown;
                    }
                    JsonArray *c = jarr(msg, "content");
                    for (guint i = 0; c && i < json_array_get_length(c); ++i) {
                        JsonObject *b = json_array_get_object_element(c, i);
                        const char *bt = jstr(b, "type");
                        if (bt && !strcmp(bt, "tool_result")) tool_result(v, b);
                    }
                } else {
                    JsonArray *c = jarr(msg, "content");
                    for (guint i = 0; c && i < json_array_get_length(c); ++i) {
                        JsonObject *b = json_array_get_object_element(c, i);
                        const char *bt = jstr(b, "type");
                        if (!bt) continue;
                        if (!strcmp(bt, "text")) {
                            if (const char *t = jstr(b, "text"); t && *t) {
                                GtkWidget *md = mdview::text_widget(t);
                                gtk_widget_add_css_class(md, "claude-text");
                                v->tool_group = v->tool_box = nullptr;
                                add_answer(v, md);
                                ++shown;
                            }
                        } else if (!strcmp(bt, "tool_use")) {
                            tool_use(v, b);
                        }
                    }
                }
            }
        }
        g_object_unref(jp);
    }
    g_free(data);
    add_row(v, note(shown ? "— an earlier conversation: write and it goes on —" : "This conversation has no messages.",
                    "claude-done"));
}

// Delete = to the trash of the system (it can be taken back): the conversation and its folder (sub-agents, outputs).
bool trash_conversation(const std::string &dir, const std::string &id) {
    std::string base = projects_dir(dir) + "/" + id;
    GFile *f = g_file_new_for_path((base + ".jsonl").c_str());
    bool ok = g_file_trash(f, nullptr, nullptr);
    g_object_unref(f);
    if (g_file_test(base.c_str(), G_FILE_TEST_IS_DIR)) {
        GFile *d = g_file_new_for_path(base.c_str());
        g_file_trash(d, nullptr, nullptr);
        g_object_unref(d);
    }
    return ok;
}

// ---- earlier conversations: a list in the whole tab (like a folder in the lister): Enter opens one, Delete puts it
// into the trash, Esc (or the clock again) goes back to the chat

void history_close(View *v) {
    if (!v->history || !gtk_widget_get_visible(v->history)) return;
    gtk_widget_set_visible(v->history, FALSE);
    for (GtkWidget *w : {v->strip, v->scroll, v->ibox}) gtk_widget_set_visible(w, TRUE);
    gtk_widget_set_visible(v->busy, v->busy_now);
    show_waiting(v);
    gtk_widget_set_tooltip_text(v->hist_btn, "Earlier conversations in this folder");
    update_status(v);
    gtk_widget_grab_focus(v->input);
}

const Past *past_at(View *v, gpointer item) {
    guint i = static_cast<guint>(std::atoi(gtk_string_object_get_string(GTK_STRING_OBJECT(item))));
    return i < v->past.size() ? &v->past[i] : nullptr;
}

void history_status(View *v) {
    gchar *base = g_path_get_basename(v->dir.c_str());
    guint n = g_list_model_get_n_items(G_LIST_MODEL(v->hist_items));
    std::string t = std::to_string(n) + (n == 1 ? " conversation" : " conversations") + " in " + base;
    g_free(base);
    gtk_label_set_text(GTK_LABEL(v->status), t.c_str());
}

void history_delete(View *v) {
    auto *sel = GTK_SINGLE_SELECTION(gtk_column_view_get_model(GTK_COLUMN_VIEW(v->hist_view)));
    gpointer item = gtk_single_selection_get_selected_item(sel);
    const Past *p = item ? past_at(v, item) : nullptr;
    if (!p) return;
    if (p->id != v->session) {
        int lock = lock_conversation(p->id);
        if (lock == -1) {
            gtk_label_set_text(GTK_LABEL(v->status), "This conversation is open in another tab or OpusFM: not deleted.");
            return;
        }
        if (lock >= 0) ::close(lock);
    }
    std::string id = p->id, number = gtk_string_object_get_string(GTK_STRING_OBJECT(item));
    ++v->pending;                                  // the View lives until the answer
    fileops::ask(v->panel->window(), "Delete conversation", "\"" + p->title + "\" goes to the trash.", {"Cancel", "Delete"},
                 0, 1, [v, id, number](int answer) {
        if (!v->dead && answer == 1) {
            if (!trash_conversation(v->dir, id)) {
                gtk_label_set_text(GTK_LABEL(v->status), "This conversation cannot be put into the trash.");
            } else {
                for (guint i = 0, n = g_list_model_get_n_items(G_LIST_MODEL(v->hist_items)); i < n; ++i)
                    if (number == gtk_string_list_get_string(v->hist_items, i)) {
                        gtk_string_list_remove(v->hist_items, i);
                        break;
                    }
                if (id == v->session && !v->busy_now) new_conversation(v);
                history_status(v);
            }
        }
        --v->pending;
        release(v);
    });
}

// One column: the text of a conversation by `text`, sorted by `less`.
void history_column(View *v, const char *title, int width, float xalign, std::string (*text)(const Past &),
                    bool (*less)(const Past &, const Past &)) {
    GtkListItemFactory *f = gtk_signal_list_item_factory_new();
    g_signal_connect(f, "setup", G_CALLBACK(+[](GtkSignalListItemFactory *, GObject *o, gpointer x) {
        GtkWidget *l = gtk_label_new("");
        gtk_label_set_xalign(GTK_LABEL(l), *static_cast<float *>(x));
        gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
        gtk_list_item_set_child(GTK_LIST_ITEM(o), l);
    }), new float(xalign));
    g_object_set_data(G_OBJECT(f), "text", reinterpret_cast<gpointer>(text));
    g_signal_connect(f, "bind", G_CALLBACK(+[](GtkSignalListItemFactory *fac, GObject *o, gpointer pv) {
        auto *v = static_cast<View *>(pv);
        auto text = reinterpret_cast<std::string (*)(const Past &)>(g_object_get_data(G_OBJECT(fac), "text"));
        const Past *p = past_at(v, gtk_list_item_get_item(GTK_LIST_ITEM(o)));
        GtkWidget *l = gtk_list_item_get_child(GTK_LIST_ITEM(o));
        gtk_label_set_text(GTK_LABEL(l), p ? text(*p).c_str() : "");
        if (p && p->id == v->session) gtk_widget_add_css_class(l, "heading");   // the one in the tab now
        else gtk_widget_remove_css_class(l, "heading");
    }), v);
    GtkColumnViewColumn *col = gtk_column_view_column_new(title, f);
    if (width > 0) gtk_column_view_column_set_fixed_width(col, width);
    else gtk_column_view_column_set_expand(col, TRUE);
    gtk_column_view_column_set_resizable(col, TRUE);
    auto *sorter = gtk_custom_sorter_new(+[](gconstpointer a, gconstpointer b, gpointer pv) -> int {
        auto *v = static_cast<View *>(pv);
        auto less = reinterpret_cast<bool (*)(const Past &, const Past &)>(g_object_get_data(G_OBJECT(v->hist_view), "less-now"));
        const Past *x = past_at(v, const_cast<gpointer>(a)), *y = past_at(v, const_cast<gpointer>(b));
        if (!x || !y || !less) return 0;
        return less(*x, *y) ? -1 : less(*y, *x) ? 1 : 0;
    }, v, nullptr);
    g_object_set_data(G_OBJECT(sorter), "less", reinterpret_cast<gpointer>(less));
    gtk_column_view_column_set_sorter(col, GTK_SORTER(sorter));
    g_object_unref(sorter);
    gtk_column_view_append_column(GTK_COLUMN_VIEW(v->hist_view), col);
    g_object_unref(col);
}

void history_build(View *v) {
    v->hist_view = gtk_column_view_new(nullptr);
    gtk_column_view_set_reorderable(GTK_COLUMN_VIEW(v->hist_view), FALSE);
    history_column(v, "Conversation", 0, 0.0f, [](const Past &p) { return p.title; },
                   [](const Past &a, const Past &b) {
                       gchar *x = g_utf8_collate_key_for_filename(a.title.c_str(), -1), *y = g_utf8_collate_key_for_filename(b.title.c_str(), -1);
                       bool r = strcmp(x, y) < 0;
                       g_free(x);
                       g_free(y);
                       return r;
                   });
    history_column(v, "Messages", 100, 1.0f, [](const Past &p) { return std::to_string(p.asked); },
                   [](const Past &a, const Past &b) { return a.asked < b.asked; });
    history_column(v, "Changed", 150, 0.0f, [](const Past &p) {
                       GDateTime *dt = g_date_time_new_from_unix_local(p.mtime);
                       gchar *t = g_date_time_format(dt, "%Y-%m-%d %H:%M");     // like the Modified column of the lister
                       std::string s = t;
                       g_free(t);
                       g_date_time_unref(dt);
                       return s;
                   }, [](const Past &a, const Past &b) { return a.mtime < b.mtime; });
    // the column view sorter tells which column: its "less" is put where the comparing finds it
    g_signal_connect(gtk_column_view_get_sorter(GTK_COLUMN_VIEW(v->hist_view)), "changed",
                     G_CALLBACK(+[](GtkSorter *s, GtkSorterChange, gpointer pv) {
        auto *v = static_cast<View *>(pv);
        GtkColumnViewColumn *c = gtk_column_view_sorter_get_primary_sort_column(GTK_COLUMN_VIEW_SORTER(s));
        g_object_set_data(G_OBJECT(v->hist_view), "less-now", c ? g_object_get_data(G_OBJECT(gtk_column_view_column_get_sorter(c)), "less") : nullptr);
    }), v);
    v->hist_items = gtk_string_list_new(nullptr);
    auto *sorted = gtk_sort_list_model_new(G_LIST_MODEL(g_object_ref(v->hist_items)),
                                           GTK_SORTER(g_object_ref(gtk_column_view_get_sorter(GTK_COLUMN_VIEW(v->hist_view)))));
    gtk_column_view_set_model(GTK_COLUMN_VIEW(v->hist_view), GTK_SELECTION_MODEL(gtk_single_selection_new(G_LIST_MODEL(sorted))));
    GListModel *cols = gtk_column_view_get_columns(GTK_COLUMN_VIEW(v->hist_view));
    auto *changed = GTK_COLUMN_VIEW_COLUMN(g_list_model_get_item(cols, 2));
    gtk_column_view_sort_by_column(GTK_COLUMN_VIEW(v->hist_view), changed, GTK_SORT_DESCENDING);   // the newest first
    g_object_unref(changed);
    g_signal_connect(v->hist_view, "activate", G_CALLBACK(+[](GtkColumnView *cv, guint pos, gpointer pv) {
        auto *v = static_cast<View *>(pv);
        gpointer item = g_list_model_get_item(G_LIST_MODEL(gtk_column_view_get_model(cv)), pos);
        const Past *p = item ? past_at(v, item) : nullptr;
        std::string id = p ? p->id : "";
        if (item) g_object_unref(item);
        if (id.empty() || v->busy_now) return;
        history_close(v);
        open_conversation(v, id);
    }), v);
    GtkEventController *k = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(k, GTK_PHASE_CAPTURE);   // before the list's own keys
    g_signal_connect(k, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint key, guint, GdkModifierType, gpointer pv) -> gboolean {
        auto *v = static_cast<View *>(pv);
        if (key == GDK_KEY_Escape) history_close(v);
        else if (key == GDK_KEY_Delete || key == GDK_KEY_KP_Delete) history_delete(v);
        else return FALSE;
        return TRUE;
    }), v);
    gtk_widget_add_controller(v->hist_view, k);
    v->history = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(v->history), v->hist_view);
    gtk_widget_set_vexpand(v->history, TRUE);
    gtk_widget_set_visible(v->history, FALSE);
    gtk_box_insert_child_after(GTK_BOX(v->root), v->history, v->scroll);
}

void show_history(View *v) {
    if (v->history && gtk_widget_get_visible(v->history)) { history_close(v); return; }
    if (!v->history) history_build(v);
    v->past = past_conversations(v->dir);
    std::vector<std::string> numbers;
    for (size_t i = 0; i < v->past.size(); ++i) numbers.push_back(std::to_string(i));
    std::vector<const char *> list;
    for (const auto &n : numbers) list.push_back(n.c_str());
    list.push_back(nullptr);
    gtk_string_list_splice(v->hist_items, 0, g_list_model_get_n_items(G_LIST_MODEL(v->hist_items)), list.data());
    for (GtkWidget *w : {v->strip, v->scroll, v->ibox, v->busy, v->waiting}) gtk_widget_set_visible(w, FALSE);
    gtk_widget_set_visible(v->history, TRUE);
    gtk_widget_set_tooltip_text(v->hist_btn, "Back to the chat (Esc)");
    history_status(v);
    gtk_widget_grab_focus(v->hist_view);
}

gboolean on_input_key(GtkEventControllerKey *, guint key, guint, GdkModifierType st, gpointer p) {
    auto *v = static_cast<View *>(p);
    if ((key == GDK_KEY_Return || key == GDK_KEY_KP_Enter) && !(st & GDK_SHIFT_MASK)) {
        send_message(v, st & GDK_CONTROL_MASK);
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

// ---- dictation: the microphone records (PipeWire), whisper.cpp writes it down into the input ----

void mic_state(View *v) {
    if (!v->mic) return;
    bool rec = listen::recording(v->listen), writing = listen::writing(v->listen);
    gtk_widget_remove_css_class(v->mic, "recording");
    if (rec) {
        gtk_widget_add_css_class(v->mic, "recording");
        gtk_widget_set_tooltip_text(v->mic, listen::sentences() ? "Listening: each sentence is written down after a pause; click to stop"
                                                                : "Recording… click again to write it down");
    } else {
        gtk_widget_set_tooltip_text(v->mic, writing ? "Writing it down…" : "Dictate: click, speak, click again");
    }
    gtk_widget_set_sensitive(v->mic, rec || !v->listen);   // after the stop: until the last piece is written
}

// true when something was written into the input
bool insert_dictation(View *v, const std::string &text) {
    std::string out = listen::clean(text);
    if (out.empty()) return false;
    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(v->input));
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(buf, &end);
    if (gtk_text_buffer_get_char_count(buf) > 0) out = " " + out;
    gtk_text_buffer_insert(buf, &end, out.c_str(), -1);
    if (gtk_widget_get_root(v->input)) gtk_widget_grab_focus(v->input);
    return true;
}

// the line above the input while dictating (hidden again when Claude is not working)
void dictation_label(View *v) {
    if (!v->listen) return;
    bool rec = listen::recording(v->listen), writing = listen::writing(v->listen);
    gtk_widget_set_visible(v->busy, TRUE);
    gtk_label_set_text(GTK_LABEL(v->busy_label),
                       rec && listen::sentences() ? (writing ? "Listening… (writing down the last sentence)"
                                                             : "Listening… each sentence appears after a pause")
                       : rec ? "Recording… click the microphone to write it down"
                             : "Writing down what you said…");
}

void mic_click(View *v) {
    if (v->listen) {                               // stop: what was said is still written down
        if (listen::recording(v->listen)) listen::stop(v->listen);
        return;
    }
    std::string model = voice_model();
    if (model.empty()) {
        add_row(v, note("No Whisper model: put a ggml model of whisper.cpp into ~/.local/share/whisper "
                        "(e.g. ggml-large-v3-turbo-q5_0.bin) or set it in Settings → Services → Speech.", "claude-error"));
        return;
    }
    v->heard = false;
    std::string err;
    v->listen = listen::start(model, voice_language(),
        [v](const std::string &text) {
            if (insert_dictation(v, text)) v->heard = true;
        },
        [v](bool done) {
            if (!done) {
                mic_state(v);
                dictation_label(v);
                return;
            }
            v->listen = nullptr;                   // the session is gone after this call
            mic_state(v);
            if (v->heard) {
                gtk_widget_set_visible(v->busy, v->busy_now);
                return;
            }
            gtk_widget_set_visible(v->busy, TRUE);
            gtk_label_set_text(GTK_LABEL(v->busy_label), "Nothing was heard (the microphone is quiet?).");
            ++v->pending;
            g_timeout_add_seconds_once(3, [](gpointer d) {
                auto *v = static_cast<View *>(d);
                --v->pending;
                if (v->dead) { release(v); return; }
                if (!v->busy_now && !v->listen) gtk_widget_set_visible(v->busy, FALSE);
            }, v);
        }, &err);
    if (!v->listen) {
        add_row(v, note("Cannot record: " + err, "claude-error"));
        return;
    }
    mic_state(v);
    dictation_label(v);
}

GtkWidget *head_button(const char *icon, const char *tip, GCallback cb, View *v) {
    GtkWidget *b = gtk_button_new_from_icon_name(icon);
    gtk_widget_add_css_class(b, "flat");
    gtk_widget_set_focusable(b, FALSE);
    gtk_widget_set_tooltip_text(b, tip);
    g_signal_connect(b, "clicked", cb, v);
    return b;
}



void update_chip(View *v) {
    if (!v->model_btn) return;
    std::string t = model_label(model_index(v->model));
    if (!v->effort.empty()) {
        for (guint i = 0; i < G_N_ELEMENTS(kEffortIds); ++i)
            if (v->effort == kEffortIds[i]) t += std::string("  ·  ") + kEfforts[i];
    }
    if (auto *l = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(v->model_btn), "label")))
        gtk_label_set_text(GTK_LABEL(l), t.c_str());
}

// The choice of the model (like VS Code): each with what it is good for, the chosen one ticked; the effort below.
void show_models(View *v, GtkWidget *button) {
    GtkWidget *pop = gtk_popover_new();
    gtk_widget_set_parent(pop, button);
    gtk_widget_add_css_class(pop, "claude-models");
    g_signal_connect(pop, "closed", G_CALLBACK(+[](GtkPopover *p, gpointer) {
        g_idle_add_once([](gpointer w) { gtk_widget_unparent(GTK_WIDGET(w)); g_object_unref(w); }, g_object_ref(p));
    }), nullptr);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    GtkWidget *head = gtk_label_new("Select a model");
    gtk_widget_add_css_class(head, "dim-label");
    gtk_label_set_xalign(GTK_LABEL(head), 0.0f);
    gtk_box_append(GTK_BOX(box), head);
    GtkWidget *list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(list), TRUE);
    guint chosen = model_index(v->model);
    for (guint i = 0; i < G_N_ELEMENTS(kModelIds); ++i) {
        GtkWidget *line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
        GtkWidget *texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
        gtk_widget_set_hexpand(texts, TRUE);
        std::string name = i == 0 ? "Default (recommended)" : model_label(i);
        std::string desc = kModelDesc[i];
        if (i == 0 && !g_default_family.empty()) {        // "Default (Opus 5.5)" → "Opus 5.5  ·  …"
            std::string l = model_label(0);
            size_t a = l.find('('), b = l.rfind(')');
            if (a != std::string::npos && b != std::string::npos && b > a) desc = l.substr(a + 1, b - a - 1) + "  ·  " + desc;
        }
        GtkWidget *n = gtk_label_new(name.c_str());
        gtk_label_set_xalign(GTK_LABEL(n), 0.0f);
        GtkWidget *d = gtk_label_new(desc.c_str());
        gtk_label_set_xalign(GTK_LABEL(d), 0.0f);
        gtk_widget_add_css_class(d, "dim-label");
        gtk_widget_add_css_class(d, "claude-model-desc");
        gtk_box_append(GTK_BOX(texts), n);
        gtk_box_append(GTK_BOX(texts), d);
        gtk_box_append(GTK_BOX(line), texts);
        GtkWidget *tick = gtk_label_new(i == chosen ? "✓" : "");
        gtk_widget_add_css_class(tick, "claude-tick");
        gtk_box_append(GTK_BOX(line), tick);
        gtk_list_box_append(GTK_LIST_BOX(list), line);
        g_object_set_data(G_OBJECT(gtk_widget_get_parent(line)), "index", GUINT_TO_POINTER(i));
    }
    g_object_set_data(G_OBJECT(list), "popover", pop);
    g_signal_connect(list, "row-activated", G_CALLBACK(+[](GtkListBox *l, GtkListBoxRow *row, gpointer pv) {
        auto *v = static_cast<View *>(pv);
        guint i = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(row), "index"));
        v->model = i < G_N_ELEMENTS(kModelIds) ? kModelIds[i] : "";
        remember_choice(v->model, v->effort, v->perm);
        if (v->proc && !v->busy_now) kill_program(v);   // the next message: the new model, the same conversation
        update_chip(v);
        gtk_popover_popdown(GTK_POPOVER(g_object_get_data(G_OBJECT(l), "popover")));
    }), v);
    gtk_box_append(GTK_BOX(box), list);
    gtk_box_append(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    GtkWidget *erow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_add_css_class(erow, "claude-effort");
    GtkWidget *el = gtk_label_new("Effort");
    gtk_widget_set_hexpand(el, TRUE);
    gtk_label_set_xalign(GTK_LABEL(el), 0.0f);
    gtk_widget_set_tooltip_text(el, "How much Claude thinks before it answers: more = better and slower (and more of your limits)");
    GtkWidget *ed = gtk_drop_down_new_from_strings(kEfforts);
    for (guint i = 0; i < G_N_ELEMENTS(kEffortIds); ++i)
        if (v->effort == kEffortIds[i]) gtk_drop_down_set_selected(GTK_DROP_DOWN(ed), i);
    g_signal_connect(ed, "notify::selected", G_CALLBACK(+[](GObject *dd, GParamSpec *, gpointer pv) {
        auto *v = static_cast<View *>(pv);
        guint i = gtk_drop_down_get_selected(GTK_DROP_DOWN(dd));
        v->effort = i < G_N_ELEMENTS(kEffortIds) ? kEffortIds[i] : "";
        remember_choice(v->model, v->effort, v->perm);
        if (v->proc && !v->busy_now) kill_program(v);
        update_chip(v);
    }), v);
    gtk_box_append(GTK_BOX(erow), el);
    gtk_box_append(GTK_BOX(erow), ed);
    gtk_box_append(GTK_BOX(box), erow);
    gtk_popover_set_child(GTK_POPOVER(pop), box);
    gtk_popover_popup(GTK_POPOVER(pop));
}

void on_perm(GObject *dd, GParamSpec *, gpointer p) {
    auto *v = static_cast<View *>(p);
    guint i = gtk_drop_down_get_selected(GTK_DROP_DOWN(dd));
    v->perm = i < G_N_ELEMENTS(kPermIds) ? kPermIds[i] : "";
    remember_choice(v->model, v->effort, v->perm);
    if (v->proc && !v->busy_now) kill_program(v);   // the next message starts it so (the same conversation)
}

void on_destroy(GtkWidget *, gpointer p) {
    auto *v = static_cast<View *>(p);
    v->dead = true;
    g_open.erase(std::remove(g_open.begin(), g_open.end(), v), g_open.end());
    kill_program(v);
    set_session(v, "", -1);                        // free for another tab
    view_closed();
    if (v->listen) listen::abandon(v->listen);
    v->listen = nullptr;
    for (Ask *a : v->asks) delete a;
    v->asks.clear();
    release(v);
}

// The save button of a code block: a file of that code in the folder of the tab (the name asked, the extension of
// its language already there; an existing file only after a question).
void save_code(GtkWidget *from, const std::string &text, const std::string &ext) {
    View *v = nullptr;
    for (GtkWidget *w = from; w && !v; w = gtk_widget_get_parent(w))
        v = static_cast<View *>(g_object_get_data(G_OBJECT(w), "opusfm-claude-view"));
    std::string dir = v && !v->dir.empty() ? v->dir : g_get_home_dir();
    GtkWindow *win = GTK_WINDOW(gtk_widget_get_root(from));
    fileops::prompt_text(win, "Save the code", ("File name (in " + dir + "):").c_str(), ("code." + ext).c_str(),
                         [win, dir, text](const std::string &name) {
        if (name.empty()) return;
        std::string path = g_path_is_absolute(name.c_str()) ? name : dir + "/" + name;
        auto write = [win, path, text] {
            GError *e = nullptr;
            if (!g_file_set_contents(path.c_str(), text.c_str(), static_cast<gssize>(text.size()), &e)) {
                fileops::show_message(win, "Save the code", std::string("Cannot save ") + path + ": " + (e ? e->message : "?"),
                                      fileops::MsgKind::Error);
                if (e) g_error_free(e);
                return;
            }
            gchar *d = g_path_get_dirname(path.c_str());      // the listers showing that folder read it again
            if (g_file_saved) g_file_saved(d);
            g_free(d);
        };
        if (g_file_test(path.c_str(), G_FILE_TEST_EXISTS))
            fileops::ask(win, "Save the code", name + " is there already. Overwrite it?", {"Cancel", "Overwrite"}, 0, 0,
                         [write](int i) { if (i == 1) write(); });
        else
            write();
    });
}

void ensure_css() {
    static bool done = false;
    if (done) return;
    done = true;
    mdview::set_code_save(save_code);
    GtkCssProvider *cp = gtk_css_provider_new();
    gtk_css_provider_load_from_string(cp,
        /* the head like the Tox and Torrents tabs: as high as the path line of the lister, Claude's square badge */
        ".claude-head { padding: 0 10px; }"
        ".claude-head .claude-name { font-weight: 700; }"
        ".claude-head .title { opacity: 0.65; }"

        ".claude-usage { font-size: 0.9em; margin: 0 8px; }"
        ".claude-limit { opacity: 0.6; }"
        ".claude-limit.warn { opacity: 1; color: @warning_color; }"

        ".claude-list { padding: 12px 14px; }"
        /* like claude.ai: your message in a grey bubble on the right, the answer as plain text beside Claude's mark */
        ".claude-user { background: alpha(currentColor, 0.09); border-radius: 14px; padding: 8px 14px;"
        "  margin: 14px 0 8px 60px; }"
        ".claude-thumb { border-radius: 8px; }"
        ".claude-file { opacity: 0.8; }"
        ".claude-answer { margin: 4px 0 6px 0; }"
        ".claude-mark { min-width: 14px; min-height: 14px; border-radius: 4px; background: #c15f3c; margin-top: 5px; }"
        ".claude-text { margin: 3px 0; }"
        ".claude-tools { margin: 2px 0; }"
        ".claude-tools > title { opacity: 0.6; }"
        ".claude-tools.failed > title { color: @error_color; opacity: 0.9; }"
        ".claude-tools > box { margin-left: 4px; }"
        "textview.md-inline, textview.md-inline text { background: transparent; }"
        ".claude-tool { margin: 1px 0 1px 13px; opacity: 0.85; }"
        ".claude-tool.failed > title { color: @error_color; }"
        ".claude-tool-out { font-family: monospace; font-size: 0.9em; opacity: 0.8; padding: 4px 0 6px 18px; }"
        ".claude-ask { border: 1px solid alpha(@warning_color, 0.8); border-radius: 8px; padding: 10px 12px;"
        "  margin: 8px 0; background: alpha(@warning_color, 0.08); }"
        ".claude-ask.allowed { border-color: alpha(@success_color, 0.6); background: none; }"
        ".claude-ask.denied { border-color: alpha(@error_color, 0.6); background: none; }"
        ".claude-ask-head { font-weight: 700; }"
        ".claude-ask-body { font-family: monospace; font-size: 0.9em; }"
        ".claude-done { opacity: 0.45; font-size: 0.9em; margin: 4px 0 2px 0; }"
        ".claude-error { color: @error_color; margin: 6px 0; }"
        ".claude-busy { padding: 4px 14px; opacity: 0.7; }"
        ".claude-chips { padding: 4px 10px 0 10px; }"
        ".claude-chip { padding: 2px 8px; min-height: 0; font-size: 0.9em; }"
        ".claude-sent { padding: 2px 8px; font-size: 0.9em; opacity: 0.7; }"
        ".claude-chip .claude-thumb { border-radius: 5px; }"
        /* the input like the Tox chat's: one line high (it grows with the text), the font of the lists */
        ".claude-inputbox { padding: 6px 10px 10px 10px; border-top: 1px solid alpha(currentColor, 0.15); }"
        /* the frame: an entry, as high as the Tox chat's; focused: Claude's colour */
        ".claude-composer > entry.claude-frame { min-height: 44px; }"
        ".claude-composer:focus-within > entry.claude-frame { outline: 2px solid alpha(#c15f3c, 0.7);"
        "  outline-offset: -2px; }"
        /* the frame of the active panel while it shows a Claude tab: Claude's colour */
        ".pane.active.claude-pane { border-color: #c15f3c; }"
        ".claude-input { background: none; border: none; }"
        ".claude-bar { padding: 2px 6px 6px 6px; }"
        ".claude-bar button { min-height: 30px; min-width: 30px; padding: 0 6px; border-radius: 6px; }"
        ".claude-chip-dd > button, .claude-chip-btn { min-height: 30px; padding: 0 10px;"
        "  border-radius: 6px; background: alpha(currentColor, 0.08); font-size: 0.92em; box-shadow: none; }"
        ".claude-models list { background: none; }"
        ".claude-models row { padding: 6px 10px; border-radius: 6px; }"
        ".claude-model-desc { font-size: 0.85em; }"
        ".claude-tick { color: #c15f3c; font-weight: 700; }"
        ".claude-effort { padding: 6px 10px 2px 10px; }"
        ".claude-input textview, .claude-input textview text { background: transparent; }"
        ".claude-placeholder { opacity: 0.45; }"
        /* the buttons as high as the field; Send in Claude's own colour */
        ".claude-send { min-width: 52px; min-height: 44px; padding: 0; border-radius: 6px; }"
        /* the emoji and the microphone: 34 px squares, 4 px from the frame of the 42 px line */
        /* (36 px with the button's frame, 5 px from the bottom: lower than the 46 px entry, so they never make it higher) */
        ".claude-composer button.claude-mic { min-width: 34px; min-height: 34px; padding: 0; margin-bottom: 5px;"
        "  border-radius: 6px; opacity: 0.75; box-shadow: none; }"
        ".claude-composer button.claude-mic:hover { opacity: 1; background: alpha(currentColor, 0.1); }"
        ".claude-composer button.claude-mic.recording { opacity: 1; }"
        ".claude-head .claude-chip-dd > button, .claude-head .claude-chip-btn { min-height: 0; padding: 4px 10px; }"
        ".claude-send { background: #c15f3c; color: white; }"
        ".claude-send:hover { background: #d06b46; }"
        ".claude-send:active { background: #a94f30; }"
        ".claude-composer button.claude-mic.recording, .claude-composer button.claude-mic.recording:hover {"
        "  background: @error_color; color: white; }");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(cp);
}

View *view_of(FilePanel *tab) {
    GtkWidget *root = tab ? tab->chat_widget() : nullptr;
    return root ? static_cast<View *>(g_object_get_data(G_OBJECT(root), "claude-view")) : nullptr;
}

}  // namespace

GtkWidget *create(FilePanel *panel, const std::string &pk) {
    ensure_css();
    auto *v = new View;
    v->panel = panel;
    v->dir = pk.size() > std::strlen(kPrefix) + 1 ? pk.substr(std::strlen(kPrefix) + 1) : g_get_home_dir();
    if (!g_file_test(v->dir.c_str(), G_FILE_TEST_IS_DIR)) v->dir = g_get_home_dir();
    v->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(v->root, "claude-root");   // main.cc gives it the font of the lists

    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_add_css_class(head, "claude-head");
    {   // the name (no logo: the head says it in words)
        GtkWidget *name = gtk_label_new("Claude");
        gtk_widget_add_css_class(name, "claude-name");
        gtk_box_append(GTK_BOX(head), name);
    }
    v->title = gtk_label_new("");
    gtk_widget_add_css_class(v->title, "title");
    gtk_label_set_xalign(GTK_LABEL(v->title), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(v->title), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(v->title, TRUE);
    gtk_widget_set_tooltip_text(v->title, v->dir.c_str());
    gtk_box_append(GTK_BOX(head), v->title);
    v->usage = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_add_css_class(v->usage, "claude-usage");
    v->usage_5h = limit_new("5 h", false);
    v->usage_week = limit_new("week", true);
    gtk_box_append(GTK_BOX(v->usage), v->usage_5h);
    gtk_box_append(GTK_BOX(v->usage), v->usage_week);
    show_usage(v);
    // the lines move with the time
    g_object_set_data_full(G_OBJECT(v->usage), "minute", GUINT_TO_POINTER(g_timeout_add_seconds(60, [](gpointer w) -> gboolean {
        for (GtkWidget *l = gtk_widget_get_first_child(GTK_WIDGET(w)); l; l = gtk_widget_get_next_sibling(l))
            gtk_widget_queue_draw(gtk_widget_get_next_sibling(gtk_widget_get_first_child(l)));
        return G_SOURCE_CONTINUE;
    }, v->usage)), [](gpointer id) { g_source_remove(GPOINTER_TO_UINT(id)); });
    gtk_box_append(GTK_BOX(head), v->usage);
    GtkWidget *head_chips = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);   // history, model, permissions (below)
    gtk_widget_set_valign(head_chips, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(head), head_chips);
    v->stop = head_button("opusfm-pause-symbolic", "Stop Claude (Esc)", G_CALLBACK(+[](GtkButton *, gpointer p) {
        stop_turn(static_cast<View *>(p));
    }), v);
    gtk_widget_set_visible(v->stop, FALSE);
    gtk_box_append(GTK_BOX(head), v->stop);
    gtk_box_append(GTK_BOX(head), head_button("opusfm-add-symbolic", "New conversation", G_CALLBACK(+[](GtkButton *, gpointer p) {
        new_conversation(static_cast<View *>(p));
    }), v));
    gtk_box_append(GTK_BOX(v->root), head);
    // as high as the path line of the lister, where it stands (the top or, Settings, the bottom of the tab)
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
            gtk_widget_set_margin_bottom(w, 4);           // the gap of the lister between the path and the list
            gtk_widget_set_margin_top(w, 0);
        }
    }), v);

    // a strip like the column titles of the lister (no columns): where Claude works and how files come in
    {
        GtkSelectionModel *empty = GTK_SELECTION_MODEL(gtk_no_selection_new(G_LIST_MODEL(gtk_string_list_new(nullptr))));
        GtkWidget *strip = gtk_column_view_new(empty);
        v->strip = strip;
        gtk_widget_set_focusable(strip, FALSE);
        gtk_widget_set_vexpand(strip, FALSE);
        GtkListItemFactory *f = gtk_signal_list_item_factory_new();
        std::string text = v->dir + "   ·   Copy (F5) in the other lister adds the selected files to the message";
        GtkColumnViewColumn *col = gtk_column_view_column_new(text.c_str(), f);
        gtk_column_view_column_set_expand(col, TRUE);
        gtk_column_view_append_column(GTK_COLUMN_VIEW(strip), col);
        g_object_unref(col);
        gtk_box_append(GTK_BOX(v->root), strip);
    }

    v->list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    g_object_set_data(G_OBJECT(v->list), "opusfm-claude-view", v);   // the save button of a code block finds its tab
    gtk_widget_add_css_class(v->list, "claude-list");
    v->scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(v->scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(v->scroll), v->list);
    gtk_widget_set_vexpand(v->scroll, TRUE);
    gtk_box_append(GTK_BOX(v->root), v->scroll);

    v->busy = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_add_css_class(v->busy, "claude-busy");
    GtkWidget *spin = gtk_spinner_new();
    gtk_spinner_start(GTK_SPINNER(spin));
    v->busy_label = gtk_label_new("");
    gtk_box_append(GTK_BOX(v->busy), spin);
    gtk_box_append(GTK_BOX(v->busy), v->busy_label);
    gtk_widget_set_visible(v->busy, FALSE);
    gtk_box_append(GTK_BOX(v->root), v->busy);

    v->waiting = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_add_css_class(v->waiting, "claude-chips");
    gtk_widget_set_margin_bottom(v->waiting, 6);    // not stuck on the line of the input below
    gtk_widget_set_visible(v->waiting, FALSE);
    gtk_box_append(GTK_BOX(v->root), v->waiting);

    v->chips = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_add_css_class(v->chips, "claude-chips");
    gtk_widget_set_visible(v->chips, FALSE);
    gtk_box_append(GTK_BOX(v->root), v->chips);

    GtkWidget *ibox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(ibox, "claude-inputbox");
    // the input only, like the Tox chat: the field (three lines, growing with the text) with the microphone inside,
    // Send beside it; the history, the model and the permissions are in the head
    GtkWidget *irow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_append(GTK_BOX(ibox), irow);
    // the frame of the field is a real (empty, untouchable) entry like the Tox chat's, so it has exactly its size,
    // colours and frame from the theme; over it the row: the text, the emoji and the microphone (real parts of the
    // row: they cannot cover each other or the text). With more lines the row makes the frame higher.
    GtkWidget *frame = gtk_overlay_new();
    gtk_widget_set_hexpand(frame, TRUE);
    gtk_widget_add_css_class(frame, "claude-composer");
    GtkWidget *look = gtk_entry_new();
    gtk_widget_add_css_class(look, "claude-frame");
    gtk_widget_set_focusable(look, FALSE);
    gtk_widget_set_can_focus(look, FALSE);
    gtk_widget_set_can_target(look, FALSE);
    gtk_editable_set_width_chars(GTK_EDITABLE(look), 1);
    gtk_overlay_set_child(GTK_OVERLAY(frame), look);
    GtkWidget *composer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_overlay_add_overlay(GTK_OVERLAY(frame), composer);
    gtk_overlay_set_measure_overlay(GTK_OVERLAY(frame), composer, TRUE);
    gtk_box_append(GTK_BOX(irow), frame);
    {   // a click anywhere in the frame writes into the field (one line is only a thin strip in its middle)
        GtkGesture *g = gtk_gesture_click_new();
        g_signal_connect(g, "pressed", G_CALLBACK(+[](GtkGestureClick *, int, double, double, gpointer p) {
            auto *v = static_cast<View *>(p);
            if (v->input && !gtk_widget_has_focus(v->input)) gtk_widget_grab_focus(v->input);
        }), v);
        gtk_widget_add_controller(frame, GTK_EVENT_CONTROLLER(g));
    }
    GtkWidget *bar = head_chips;
    // the line in the middle of the frame (as in the entry); the hint starts where the cursor does
    constexpr int kPadX = 10, kPadY = 4;
    v->input = gtk_text_view_new();
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(v->input), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(v->input), kPadX);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(v->input), 4);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(v->input), kPadY);
    gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(v->input), kPadY);
    GtkWidget *isw = gtk_scrolled_window_new();
    gtk_widget_add_css_class(isw, "claude-input");
    // no scrollbar (the wheel and the cursor still scroll): a vertical scrollbar wants ~46 px for itself, which made
    // the field higher than the Tox entry and put one line at its top instead of its middle
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(isw), GTK_POLICY_NEVER, GTK_POLICY_EXTERNAL);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(isw), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(isw), 220);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(isw), v->input);
    gtk_widget_set_hexpand(isw, TRUE);
    // a new tab: the empty text view first says its line is 0 px high (it lays its text out later), so the line
    // sat off the middle and the first letters were written above the frame; at least one line of its font
    g_signal_connect(v->input, "map", G_CALLBACK(+[](GtkWidget *w, gpointer sw) {
        PangoLayout *l = gtk_widget_create_pango_layout(w, "Ag");
        int h = 0;
        pango_layout_get_pixel_size(l, nullptr, &h);
        g_object_unref(l);
        h += gtk_text_view_get_top_margin(GTK_TEXT_VIEW(w)) + gtk_text_view_get_bottom_margin(GTK_TEXT_VIEW(w));
        gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(sw), h);
    }), isw);
    // the hint while it is empty (a text view has no placeholder of its own)
    GtkWidget *overlay = gtk_overlay_new();
    gtk_overlay_set_child(GTK_OVERLAY(overlay), isw);
    GtkWidget *hint = gtk_label_new(kHint);
    v->hint = hint;
    gtk_widget_add_css_class(hint, "claude-placeholder");
    gtk_label_set_ellipsize(GTK_LABEL(hint), PANGO_ELLIPSIZE_END);
    gtk_label_set_xalign(GTK_LABEL(hint), 0.0f);
    gtk_widget_set_halign(hint, GTK_ALIGN_FILL);
    gtk_widget_set_valign(hint, GTK_ALIGN_START);
    gtk_widget_set_margin_start(hint, kPadX);
    gtk_widget_set_margin_top(hint, kPadY);
    gtk_widget_set_can_target(hint, FALSE);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), hint);
    gtk_widget_set_hexpand(overlay, TRUE);
    gtk_widget_set_valign(overlay, GTK_ALIGN_CENTER);
    g_signal_connect(gtk_text_view_get_buffer(GTK_TEXT_VIEW(v->input)), "changed",
                     G_CALLBACK(+[](GtkTextBuffer *b, gpointer h) {
        gtk_widget_set_visible(GTK_WIDGET(h), gtk_text_buffer_get_char_count(b) == 0);
    }), hint);
    GtkEventController *k = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(k, GTK_PHASE_CAPTURE);
    g_signal_connect(k, "key-pressed", G_CALLBACK(on_input_key), v);
    gtk_widget_add_controller(v->input, k);
    v->send = gtk_button_new_from_icon_name("opusfm-send-symbolic");
    gtk_widget_set_tooltip_text(v->send, "Send (Enter)\nWhile Claude works: into the queue, Ctrl+Enter sends at once");
    gtk_widget_set_valign(v->send, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class(v->send, "claude-send");
    g_signal_connect(v->send, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) {
        send_message(static_cast<View *>(p), false);
    }), v);
    gtk_box_append(GTK_BOX(composer), overlay);
    // left: earlier conversations, the model, the permissions (files come with F5 from the other lister)
    v->hist_btn = head_button("opusfm-history-symbolic", "Earlier conversations in this folder",
                              G_CALLBACK(+[](GtkButton *, gpointer p) { show_history(static_cast<View *>(p)); }), v);
    gtk_box_append(GTK_BOX(bar), v->hist_btn);
    v->model = g_model;
    v->effort = g_effort;
    v->model_btn = gtk_button_new();
    {   // the label and the arrow of a drop-down (the same as the chip of the permissions next to it)
        GtkWidget *inner = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        GtkWidget *lbl = gtk_label_new("");
        gtk_box_append(GTK_BOX(inner), lbl);
        gtk_box_append(GTK_BOX(inner), gtk_image_new_from_icon_name("pan-down-symbolic"));
        gtk_button_set_child(GTK_BUTTON(v->model_btn), inner);
        g_object_set_data(G_OBJECT(v->model_btn), "label", lbl);
    }
    gtk_widget_add_css_class(v->model_btn, "claude-chip-btn");
    gtk_widget_set_focusable(v->model_btn, FALSE);
    gtk_widget_set_tooltip_text(v->model_btn, "The model and the effort of this tab");
    g_signal_connect(v->model_btn, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer p) {
        show_models(static_cast<View *>(p), GTK_WIDGET(b));
    }), v);
    gtk_box_append(GTK_BOX(bar), v->model_btn);
    update_chip(v);
    v->perm = g_perm;
    GtkWidget *perm = gtk_drop_down_new_from_strings(kPerms);
    for (guint i = 0; i < G_N_ELEMENTS(kPermIds); ++i)
        if (g_perm == kPermIds[i]) gtk_drop_down_set_selected(GTK_DROP_DOWN(perm), i);
    gtk_widget_add_css_class(perm, "flat");
    gtk_widget_add_css_class(perm, "claude-chip-dd");
    gtk_widget_set_focusable(perm, FALSE);
    gtk_widget_set_tooltip_text(perm, "What Claude may do without asking, in this tab");
    g_signal_connect(perm, "notify::selected", G_CALLBACK(on_perm), v);
    gtk_box_append(GTK_BOX(bar), perm);
    // inside the frame, right of the text: the emoji, then the microphone (as in the Tox chat); at the bottom of
    // the frame, so with more lines they stay by the last one. Send beside the frame.
    {
        GtkWidget *emo = emojibtn::button([v](const char *text) {
            GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(v->input));
            gtk_text_buffer_insert_at_cursor(b, text, -1);
        }, [v] { gtk_widget_grab_focus(v->input); });
        gtk_widget_add_css_class(emo, "claude-mic");           // the look of the microphone
        gtk_widget_set_valign(emo, GTK_ALIGN_END);
        gtk_box_append(GTK_BOX(composer), emo);
        if (!(voice_available() && !voice_model().empty())) gtk_widget_set_margin_end(emo, 5);
    }
    if (voice_available() && !voice_model().empty()) {   // a microphone only when dictation can work
        v->mic = gtk_button_new_from_icon_name("opusfm-mic-symbolic");
        gtk_widget_add_css_class(v->mic, "claude-mic");
        gtk_widget_add_css_class(v->mic, "flat");
        gtk_widget_set_focusable(v->mic, FALSE);
        g_signal_connect(v->mic, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) {
            mic_click(static_cast<View *>(p));
        }), v);
        mic_state(v);
        gtk_widget_set_valign(v->mic, GTK_ALIGN_END);
        gtk_widget_set_margin_end(v->mic, 5);
        gtk_box_append(GTK_BOX(composer), v->mic);
    }
    gtk_widget_set_valign(v->send, GTK_ALIGN_END);            // by the last line, as high as one line
    gtk_box_append(GTK_BOX(irow), v->send);
    gtk_box_append(GTK_BOX(v->root), ibox);
    v->ibox = ibox;
    // the status line, like the lister's and the other modules' (Torrents, GitHub)
    v->status = gtk_label_new("");
    gtk_widget_add_css_class(v->status, "pane-status");
    gtk_label_set_xalign(GTK_LABEL(v->status), 0.5f);
    gtk_widget_set_hexpand(v->status, TRUE);
    gtk_label_set_ellipsize(GTK_LABEL(v->status), PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_width_chars(GTK_LABEL(v->status), 1);
    gtk_widget_set_margin_start(v->status, 6);
    gtk_widget_set_margin_end(v->status, 6);
    gtk_box_append(GTK_BOX(v->root), v->status);
    // placed when shown: the head moves itself (top / bottom) when it is mapped, the status line after it
    g_signal_connect(v->status, "map", G_CALLBACK(+[](GtkWidget *, gpointer p) { arrange_status(static_cast<View *>(p)); }), v);
    update_status(v);

    g_object_set_data(G_OBJECT(v->root), "focus", v->input);
    g_object_set_data(G_OBJECT(v->root), "claude-view", v);
    auto mark_pane = [](GtkWidget *w, bool on) {
        for (GtkWidget *a = gtk_widget_get_parent(w); a; a = gtk_widget_get_parent(a))
            if (gtk_widget_has_css_class(a, "pane")) {
                if (on) gtk_widget_add_css_class(a, "claude-pane");
                else gtk_widget_remove_css_class(a, "claude-pane");
                return;
            }
    };
    static void (*mark)(GtkWidget *, bool) = mark_pane;
    g_signal_connect(v->root, "map", G_CALLBACK(+[](GtkWidget *w, gpointer) { mark(w, true); }), nullptr);
    g_signal_connect(v->root, "unmap", G_CALLBACK(+[](GtkWidget *w, gpointer) { mark(w, false); }), nullptr);
    g_signal_connect(v->root, "destroy", G_CALLBACK(on_destroy), v);
    new_conversation(v);
    ++g_views;
    g_open.push_back(v);
    if (!claude_is_ours()) add_row(v, note(kElsewhere, "claude-error"));
    else if (!g_usage.known) {                     // the limits right away, not only after the first question (once a run)
        static bool asked = false;
        if (!asked) {
            asked = true;
            usage_check([](const Usage &, const std::string &) {
                for (View *o : g_open)
                    if (o->usage) show_usage(o);
            });
        }
    }
    gchar *base = g_path_get_basename(v->dir.c_str());
    panel->set_chat_title(std::string("Claude · ") + base);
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

const Usage &last_usage() { return g_usage; }

namespace {
struct UsageJob {
    std::function<void(const Usage &, const std::string &)> done;
    GDataInputStream *out = nullptr;
    GSubprocess *proc = nullptr;
    bool told = false;
};
void usage_line(GObject *src, GAsyncResult *res, gpointer p) {
    auto *j = static_cast<UsageJob *>(p);
    char *line = g_data_input_stream_read_line_finish_utf8(G_DATA_INPUT_STREAM(src), res, nullptr, nullptr);
    if (line) {
        JsonParser *jp = json_parser_new();
        if (json_parser_load_from_data(jp, line, -1, nullptr) && JSON_NODE_HOLDS_OBJECT(json_parser_get_root(jp))) {
            JsonObject *o = json_node_get_object(json_parser_get_root(jp));
            const char *t = jstr(o, "type");
            if (t && !strcmp(t, "rate_limit_event")) read_usage(jobj(o, "rate_limit_info"));
        }
        g_object_unref(jp);
        g_free(line);
        g_data_input_stream_read_line_async(j->out, G_PRIORITY_DEFAULT, nullptr, usage_line, j);
        return;
    }
    if (j->done) j->done(g_usage, g_usage.known ? "" : "Claude did not tell the limits (logged in?).");
    g_object_unref(j->out);
    g_object_unref(j->proc);
    delete j;
}
}  // namespace

void usage_check(std::function<void(const Usage &, const std::string &)> done) {
    std::string prog = program();
    if (prog.empty()) {
        if (done) done(g_usage, "The program claude was not found.");
        return;
    }
    // no tools (--tools takes several values: it stands before the other options, the prompt is the last word)
    const char *argv[] = {prog.c_str(), "-p", "--tools", "", "--model", "haiku", "--output-format", "stream-json",
                          "--verbose", "--no-session-persistence", "Reply with the single word OK.", nullptr};
    GSubprocessLauncher *l = g_subprocess_launcher_new(static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                                                                     G_SUBPROCESS_FLAGS_STDERR_SILENCE));
    g_subprocess_launcher_set_cwd(l, g_get_home_dir());
    g_subprocess_launcher_unsetenv(l, "CLAUDECODE");
    GError *e = nullptr;
    GSubprocess *p = g_subprocess_launcher_spawnv(l, argv, &e);
    g_object_unref(l);
    if (!p) {
        if (done) done(g_usage, e ? e->message : "cannot start claude");
        g_clear_error(&e);
        return;
    }
    auto *j = new UsageJob;
    j->done = std::move(done);
    j->proc = p;
    j->out = g_data_input_stream_new(g_subprocess_get_stdout_pipe(p));
    g_data_input_stream_read_line_async(j->out, G_PRIORITY_DEFAULT, nullptr, usage_line, j);
}

void auth_status(std::function<void(const Auth &)> done) {
    std::string prog = program();
    if (prog.empty()) {
        Auth a;
        a.err = "The program claude was not found.";
        if (done) done(a);
        return;
    }
    const char *argv[] = {prog.c_str(), "auth", "status", "--json", nullptr};
    GError *e = nullptr;
    GSubprocess *p = g_subprocess_newv(argv, static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                                                          G_SUBPROCESS_FLAGS_STDERR_MERGE), &e);
    if (!p) {
        Auth a;
        a.err = e ? e->message : "cannot start claude";
        g_clear_error(&e);
        if (done) done(a);
        return;
    }
    auto *cb = new std::function<void(const Auth &)>(std::move(done));
    g_subprocess_communicate_utf8_async(p, nullptr, nullptr, [](GObject *src, GAsyncResult *res, gpointer d) {
        auto *cb = static_cast<std::function<void(const Auth &)> *>(d);
        char *out = nullptr;
        Auth a;
        GError *e = nullptr;
        if (!g_subprocess_communicate_utf8_finish(G_SUBPROCESS(src), res, &out, nullptr, &e)) {
            a.err = e ? e->message : "?";
            g_clear_error(&e);
        } else {
            JsonParser *jp = json_parser_new();
            if (out && json_parser_load_from_data(jp, out, -1, nullptr) && JSON_NODE_HOLDS_OBJECT(json_parser_get_root(jp))) {
                JsonObject *o = json_node_get_object(json_parser_get_root(jp));
                a.logged_in = jbool(o, "loggedIn");
                if (const char *s = jstr(o, "email")) a.email = s;
                if (const char *s = jstr(o, "authMethod")) a.method = s;
                if (const char *s = jstr(o, "subscriptionType")) a.method += std::string(a.method.empty() ? "" : ", ") + s;
                if (const char *s = jstr(o, "orgName")) a.org = s;
                if (const char *s = jstr(o, "loginExpiresAt")) a.expires = s;
            } else {
                a.err = out && *out ? out : "no answer";
            }
            g_object_unref(jp);
        }
        g_free(out);
        if (*cb) (*cb)(a);
        delete cb;
        g_object_unref(src);
    }, cb);
}

#endif  // HAVE_CLAUDE

}  // namespace claudepane
