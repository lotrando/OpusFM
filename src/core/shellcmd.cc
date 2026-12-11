// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include <sys/wait.h>
#include "dlgframe.hh"
#include "taskbar.hh"
#include "termwin.hh"
#include "stripes.hh"
#include "shellcmd.hh"
#include "debuglog.hh"

#include "avfs.hh"
#include "fileops.hh"

#include <gio/gio.h>
#include <glib.h>

#include <algorithm>
#include <cctype>
#include <climits>
#include <cstring>
#include <csignal>
#include <cctype>
#include <deque>
#include <unistd.h>
#include <sys/wait.h>
#include <map>
#include <memory>
#include <set>

namespace shellcmd {

namespace {

using Action = std::function<void()>;

struct Ctx {
    Env env;
    std::string terminal;     // e.g. "xterm -e %s"
    std::string scripts;      // value of {scripts}
    std::string forced_file;  // non-empty: the command works on exactly this file (see shell_action_on)
};
using CtxP = std::shared_ptr<Ctx>;

// ---------------------------------------------------------------------------
// helpers
// ---------------------------------------------------------------------------

struct Entry { std::string name, path; bool is_dir; };

std::vector<Entry> entries_of(FilePanel &p) {
    std::vector<Entry> out;
    for (GFile *f : p.selected_files()) {
        char *n = g_file_get_basename(f), *pa = g_file_get_path(f);
        out.push_back({n ? n : "", pa ? pa : "",
                       g_file_query_file_type(f, G_FILE_QUERY_INFO_NONE, nullptr) == G_FILE_TYPE_DIRECTORY});
        g_free(n);
        g_free(pa);
        g_object_unref(f);
    }
    return out;
}

std::string dir_path(FilePanel &p) {
    char *s = g_file_get_path(p.current_dir());
    std::string r = s ? s : "";
    g_free(s);
    return r;
}

std::string quote(const std::string &s) {
    char *q = g_shell_quote(s.c_str());
    std::string r = q;
    g_free(q);
    return r;
}

// All {token} placeholders of a template (base name only: "Rs{..}{..}" -> "Rs").
std::vector<std::string> placeholders(const std::string &tpl) {
    std::vector<std::string> out;
    for (size_t i = 0; i < tpl.size();) {
        if (tpl[i] != '{' || (i > 0 && tpl[i - 1] == '$')) { ++i; continue; }   // "${var}" is shell syntax
        int depth = 0;
        size_t j = i;
        for (; j < tpl.size(); ++j) {
            if (tpl[j] == '{') ++depth;
            else if (tpl[j] == '}' && --depth == 0) break;
        }
        if (j >= tpl.size()) break;
        std::string tok = tpl.substr(i + 1, j - i - 1);
        size_t b = tok.find_first_of("{ ");
        out.push_back(b == std::string::npos ? tok : tok.substr(0, b));
        i = j + 1;
    }
    return out;
}

struct Sides {
    std::vector<Entry> act, oth;                  // selected entries of the active / the other side
    std::string cur, other, left, right, scripts;
    std::vector<std::string> answers;             // replies to {Rs{info}{default}} prompts, in order
    mutable size_t next_answer = 0;
};

// Entry placeholders: {f} {F} {a} {A}
//   prefix  o = entries of the other side      u = do not unselect afterwards
//   suffix  E = without extension
bool parse_entry_flag(const std::string &tok, bool &other, bool &keep_sel, char &kind, bool &noext) {
    size_t i = 0;
    other = keep_sel = noext = false;
    if (i < tok.size() && tok[i] == 'o') { other = true; ++i; }
    if (i < tok.size() && tok[i] == 'u') { keep_sel = true; ++i; }
    if (i >= tok.size() || !std::strchr("fFaA", tok[i])) return false;
    kind = tok[i++];
    if (i < tok.size() && tok[i] == 'E') { noext = true; ++i; }
    return i == tok.size();
}

bool supported_token(const std::string &tok) {
    bool o, u, e;
    char k;
    return tok == "p" || tok == "op" || tok == "lp" || tok == "rp" || tok == "scripts" || tok == "Rs" || tok == "Rc" ||
           (tok.size() > 1 && tok[0] == 'v') || parse_entry_flag(tok, o, u, k, e);
}

std::string strip_ext(const std::string &path) {
    size_t slash = path.rfind('/'), dot = path.rfind('.');
    if (dot != std::string::npos && (slash == std::string::npos || dot > slash + 1)) return path.substr(0, dot);
    return path;
}

// Expands the supported placeholders. `shell` quotes the substituted values.
std::string expand(const std::string &tpl, const Sides &s, bool shell) {
    auto q = [shell](const std::string &v) { return shell ? quote(v) : v; };
    std::string out;
    for (size_t i = 0; i < tpl.size();) {
        if (tpl[i] != '{' || (i > 0 && tpl[i - 1] == '$')) { out += tpl[i++]; continue; }   // "${var}" stays as is
        int depth = 0;
        size_t j = i;
        for (; j < tpl.size(); ++j) {
            if (tpl[j] == '{') ++depth;
            else if (tpl[j] == '}' && --depth == 0) break;
        }
        if (j >= tpl.size()) { out += tpl.substr(i); break; }
        std::string tok = tpl.substr(i + 1, j - i - 1);
        i = j + 1;

        bool other, keep, noext;
        char kind;
        if ((tok.compare(0, 2, "Rs") == 0 || tok.compare(0, 2, "Rc") == 0) && (tok.size() == 2 || tok[2] == '{')) {
            if (s.next_answer < s.answers.size()) out += s.answers[s.next_answer++];   // raw: the template adds quotes
        }
        else if (tok == "p")        out += q(s.cur);
        else if (tok == "op")       out += q(s.other);
        else if (tok == "lp")       out += q(s.left);
        else if (tok == "rp")       out += q(s.right);
        else if (tok == "scripts")  out += q(s.scripts);
        else if (tok.size() > 1 && tok[0] == 'v') {
            const char *v = g_getenv(tok.c_str() + 1);
            out += v ? v : "";
        } else if (parse_entry_flag(tok, other, keep, kind, noext)) {
            const auto &list = other ? s.oth : s.act;
            auto value = [&](const Entry &e) {
                std::string v = (kind == 'f' || kind == 'a') ? e.name : e.path;
                if (noext) v = strip_ext(v);
                // a name starting with "-" would be taken for an option ("-TT=cmd" makes zip run cmd): "./-name"
                if (!v.empty() && v[0] == '-') v = "./" + v;
                return v;
            };
            if (kind == 'f' || kind == 'F') {
                if (!list.empty()) out += q(value(list[0]));
            } else {
                for (size_t k = 0; k < list.size(); ++k) out += (k ? " " : "") + q(value(list[k]));
            }
        }
    }
    return out;
}

struct FlagUse { bool act = false, oth = false, unselect_act = false, unselect_oth = false; };

FlagUse flag_use(const std::string &tpl) {
    FlagUse u;
    for (const auto &t : placeholders(tpl)) {
        bool other, keep, noext;
        char kind;
        if (!parse_entry_flag(t, other, keep, kind, noext)) continue;
        (other ? u.oth : u.act) = true;
        if (!keep) (other ? u.unselect_oth : u.unselect_act) = true;
    }
    return u;
}

// ---- "progress: cmd": the command runs in the background and a small window shows its percentage ----
struct Job {
    CtxP ctx;
    std::string cmd, name, line;
    std::string fail_title;                       // run_progress: the message of a failure (its "! " lines)
    std::string title;                            // what is being downloaded (yt-dlp's file name), shown in the title
    std::deque<std::string> last;                 // the last lines of output (shown if the command fails)
    GPid pid = 0;
    GtkWidget *win = nullptr, *bar = nullptr, *label = nullptr, *pct = nullptr;
    // "@ NN%   text" lines: the progress of one item (a track of a CD) in a bar above the whole one, shown once used
    GtkWidget *item_box = nullptr, *item_bar = nullptr, *item_label = nullptr, *item_pct = nullptr;
    bool eof = false, exited = false, cancelled = false, done = false;
    int status = 0;
};
using JobP = std::shared_ptr<Job>;

void job_finish(const JobP &j) {
    if (j->done || !j->eof || !j->exited) return;
    j->done = true;
    dlog("progress job finished, status %d", j->status);
    if (j->win) gtk_window_destroy(GTK_WINDOW(j->win));
    if (j->ctx->env.command_state) j->ctx->env.command_state(j->name, false);
    j->ctx->env.active().reload();
    j->ctx->env.other().reload();
    if (j->cancelled || g_spawn_check_wait_status(j->status, nullptr)) return;
    if (!j->fail_title.empty()) {
        std::string t;
        for (const auto &l : j->last) t += l + "\n";
        j->ctx->env.info(j->fail_title, t);
        return;
    }
    int code = WIFEXITED(j->status) ? WEXITSTATUS(j->status) : -1;
    std::string text = "Command: " + j->cmd + "\n\n";
    text += code == 127 ? "The program was not found (is it in PATH of this program?)."
                        : code >= 0 ? "Exit code " + std::to_string(code) + "." : "The command was terminated.";
    if (!j->last.empty()) {
        text += "\n\n";
        for (const auto &l : j->last) text += l + "\n";
    }
    j->ctx->env.info("Command failed", text);
}

// The percentage before the first '%' of l (-1: none); rest = the text after it
double line_percent(const std::string &l, std::string *rest) {
    size_t pc = l.find('%');
    if (pc == std::string::npos || pc == 0) return -1;
    size_t s = pc;
    while (s > 0 && (std::isdigit(static_cast<unsigned char>(l[s - 1])) || l[s - 1] == '.')) --s;
    if (s == pc) return -1;
    if (rest) {
        size_t t = l.find_first_not_of(" \t", pc + 1);
        *rest = t == std::string::npos ? "" : l.substr(t);
    }
    return std::atof(l.substr(s, pc - s).c_str());
}

void set_bar(GtkWidget *bar, GtkWidget *pct, double v) {
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar), std::clamp(v / 100.0, 0.0, 1.0));
    char t[32];
    std::snprintf(t, sizeof t, "%.1f %%", v);
    if (pct) gtk_label_set_text(GTK_LABEL(pct), t);
}

void job_line(const JobP &j, std::string l) {
    size_t b = l.find_first_not_of(" \t");
    if (b == std::string::npos) return;
    l = l.substr(b);
    if (l.compare(0, 2, "@ ") == 0) {                    // one item: the upper bar
        std::string text;
        double v = line_percent(l.substr(2), &text);
        if (v >= 0 && j->item_bar) {
            gtk_widget_set_visible(j->item_box, TRUE);
            set_bar(j->item_bar, j->item_pct, v);
            gtk_label_set_text(GTK_LABEL(j->item_label), text.c_str());
        }
        return;
    }
    // percentage: the last number before a '%'
    size_t pc = l.find('%');
    if (pc != std::string::npos && pc > 0) {
        size_t s = pc;
        while (s > 0 && (std::isdigit(static_cast<unsigned char>(l[s - 1])) || l[s - 1] == '.')) --s;
        if (s < pc && j->bar) set_bar(j->bar, j->pct, std::atof(l.substr(s, pc - s).c_str()));
    } else if (j->bar && gtk_progress_bar_get_fraction(GTK_PROGRESS_BAR(j->bar)) <= 0.0) {
        gtk_progress_bar_pulse(GTK_PROGRESS_BAR(j->bar));
    }
    if (j->label) {                                      // "NN%   text": the number is in the bar already
        std::string text;
        bool lead = std::isdigit(static_cast<unsigned char>(l[0])) && line_percent(l, &text) >= 0 &&
                    l.find('%') == l.find_first_not_of("0123456789.") && !text.empty();
        gtk_label_set_text(GTK_LABEL(j->label), lead ? text.c_str() : l.c_str());
    }
    // yt-dlp names the file it writes: its title (without the [id] and the extension) names the window and its chip
    for (const char *tag : {"Destination: ", "Merging formats into \""}) {
        size_t d = l.find(tag);
        if (d == std::string::npos || !j->win) continue;
        std::string f = l.substr(d + std::strlen(tag));
        if (!f.empty() && f.back() == '"') f.pop_back();
        gchar *base = g_path_get_basename(f.c_str());
        std::string t = base;
        g_free(base);
        if (size_t dot = t.rfind('.'); dot != std::string::npos && dot > 0) t.erase(dot);
        if (size_t br = t.rfind(" ["); br != std::string::npos && t.back() == ']') t.erase(br);
        if (t.empty() || t == j->title) break;
        j->title = t;
        dlgframe::set_title(GTK_WINDOW(j->win), ("Downloading: " + t).c_str());
        taskbar::set_title(GTK_WINDOW(j->win), t);
        break;
    }
    if (!j->fail_title.empty()) {
        if (l.compare(0, 2, "! ") == 0) j->last.push_back(l.substr(2));
        return;
    }
    if (pc == std::string::npos || l.compare(0, 10, "[download]") != 0) {      // progress lines are not worth keeping
        j->last.push_back(l);
        if (j->last.size() > 8) j->last.pop_front();
    }
}

void spawn_progress(const CtxP &ctx, const std::string &cmd, const std::string &workdir, const std::string &name,
                    const std::string &fail_title = "") {
    auto j = std::make_shared<Job>();
    j->fail_title = fail_title;
    j->ctx = ctx;
    j->cmd = cmd;
    j->name = name;
    std::string full = "exec 2>&1; " + cmd;
    const gchar *argv[] = {"/bin/sh", "-c", full.c_str(), nullptr};
    gint out_fd = -1;
    GError *err = nullptr;
    if (!g_spawn_async_with_pipes(workdir.c_str(), const_cast<gchar **>(argv), nullptr,
                                  G_SPAWN_DO_NOT_REAP_CHILD, [](gpointer) { setsid(); }, nullptr,
                                  &j->pid, nullptr, &out_fd, nullptr, &err)) {
        ctx->env.info("Cannot start command", err ? err->message : "unknown error");
        g_clear_error(&err);
        return;
    }
    if (ctx->env.command_state) ctx->env.command_state(name, true);

    // the window in the middle of the main window
    GtkWidget *win = gtk_window_new();
    j->win = win;
    dlgframe::header(GTK_WINDOW(win), ("Running: " + name).c_str());
    gtk_window_set_transient_for(GTK_WINDOW(win), ctx->env.active().window());
    gtk_window_set_modal(GTK_WINDOW(win), TRUE);      // like the copy window: stays in front of the main window
    gtk_window_set_default_size(GTK_WINDOW(win), 640, -1);
    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 6);
    gtk_widget_set_margin_start(box, 14);
    gtk_widget_set_margin_end(box, 14);
    // the bar like the one of the copy window: tall, the percentage inside it, light on the bar
    static bool css_done = false;
    if (!css_done) {
        css_done = true;
        GtkCssProvider *cp = gtk_css_provider_new();
        gtk_css_provider_load_from_string(cp,
            ".cmd-bar trough, .cmd-bar progress { min-height: 26px; border-radius: 6px; }"
            ".cmd-pct { color: white; font-weight: 700;"
            "  text-shadow: 0 1px 2px rgba(0, 0, 0, 0.85), 0 0 1px rgba(0, 0, 0, 0.9); }");
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(cp);
    }
    j->bar = gtk_progress_bar_new();
    gtk_widget_add_css_class(j->bar, "cmd-bar");
    gtk_widget_set_hexpand(j->bar, TRUE);
    stripes::set(j->bar, true);                              // the window lives only while the command runs
    j->pct = gtk_label_new("");
    gtk_widget_add_css_class(j->pct, "cmd-pct");
    gtk_widget_set_halign(j->pct, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(j->pct, GTK_ALIGN_CENTER);
    gtk_widget_set_can_target(j->pct, FALSE);
    GtkWidget *bar_row = gtk_overlay_new();
    gtk_overlay_set_child(GTK_OVERLAY(bar_row), j->bar);
    gtk_overlay_add_overlay(GTK_OVERLAY(bar_row), j->pct);
    j->label = gtk_label_new("");
    gtk_label_set_ellipsize(GTK_LABEL(j->label), PANGO_ELLIPSIZE_END);
    gtk_label_set_xalign(GTK_LABEL(j->label), 0);
    gtk_widget_add_css_class(j->label, "dim-label");
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    GtkWidget *btns = dlgframe::button_row();
    // Minimise: into the strip of the main window, a click there brings it back; without the strip: Hide
    GtkWidget *hide = taskbar::button(GTK_WINDOW(win), name, j->bar);
    if (!hide) {
        hide = gtk_button_new_with_label("Hide (keeps running)");
        g_signal_connect_swapped(hide, "clicked", G_CALLBACK(gtk_window_destroy), win);
    }
    gtk_box_append(GTK_BOX(btns), hide);
    gtk_box_append(GTK_BOX(btns), cancel);
    {   // the bar of one item (hidden until a "@ NN%" line comes): the same look, above the whole one
        j->item_bar = gtk_progress_bar_new();
        gtk_widget_add_css_class(j->item_bar, "cmd-bar");
        gtk_widget_set_hexpand(j->item_bar, TRUE);
        stripes::set(j->item_bar, true);
        j->item_pct = gtk_label_new("");
        gtk_widget_add_css_class(j->item_pct, "cmd-pct");
        gtk_widget_set_halign(j->item_pct, GTK_ALIGN_CENTER);
        gtk_widget_set_valign(j->item_pct, GTK_ALIGN_CENTER);
        gtk_widget_set_can_target(j->item_pct, FALSE);
        GtkWidget *row = gtk_overlay_new();
        gtk_overlay_set_child(GTK_OVERLAY(row), j->item_bar);
        gtk_overlay_add_overlay(GTK_OVERLAY(row), j->item_pct);
        j->item_label = gtk_label_new("");
        gtk_label_set_ellipsize(GTK_LABEL(j->item_label), PANGO_ELLIPSIZE_END);
        gtk_label_set_xalign(GTK_LABEL(j->item_label), 0);
        gtk_widget_add_css_class(j->item_label, "dim-label");
        j->item_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
        gtk_box_append(GTK_BOX(j->item_box), row);
        gtk_box_append(GTK_BOX(j->item_box), j->item_label);
        gtk_widget_set_margin_bottom(j->item_box, 6);
        gtk_widget_set_visible(j->item_box, FALSE);
        gtk_box_append(GTK_BOX(box), j->item_box);
    }
    gtk_box_append(GTK_BOX(box), bar_row);
    gtk_box_append(GTK_BOX(box), j->label);
    gtk_box_append(GTK_BOX(outer), box);
    gtk_box_append(GTK_BOX(outer), btns);
    gtk_window_set_child(GTK_WINDOW(win), outer);
    g_signal_connect_data(cancel, "clicked", G_CALLBACK(+[](GtkButton *, gpointer d) {
        auto &jp = *static_cast<JobP *>(d);
        jp->cancelled = true;
        if (jp->pid > 0) kill(-jp->pid, SIGTERM);
    }), new JobP(j), [](gpointer d, GClosure *) { delete static_cast<JobP *>(d); }, G_CONNECT_DEFAULT);
    // closing the window leaves the command running in the background
    g_signal_connect_data(win, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer d) {
        auto &jp = *static_cast<JobP *>(d);
        jp->win = jp->bar = jp->label = jp->pct = nullptr;
        jp->item_box = jp->item_bar = jp->item_label = jp->item_pct = nullptr;
    }), new JobP(j), [](gpointer d, GClosure *) { delete static_cast<JobP *>(d); }, G_CONNECT_DEFAULT);
    {   // Esc = Minimise (Hide without the strip)
        GtkEventController *k = gtk_event_controller_key_new();
        g_signal_connect(k, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint kv, guint, GdkModifierType, gpointer h) -> gboolean {
            if (kv != GDK_KEY_Escape) return FALSE;
            g_signal_emit_by_name(h, "clicked");
            return TRUE;
        }), hide);
        gtk_widget_add_controller(win, k);
    }
    // Shown a little later: the question dialog that started this is just closing, and a window presented
    // in that moment may be lost by some compositors.
    g_timeout_add(250, +[](gpointer d) -> gboolean {
        auto *jp = static_cast<JobP *>(d);
        if ((*jp)->win) {
            gtk_window_present(GTK_WINDOW((*jp)->win));
            dlog("progress window shown");
        }
        delete jp;
        return G_SOURCE_REMOVE;
    }, new JobP(j));
    dlog("progress job started: %s", cmd.c_str());

    GIOChannel *ch = g_io_channel_unix_new(out_fd);
    g_io_channel_set_encoding(ch, nullptr, nullptr);
    g_io_channel_set_flags(ch, G_IO_FLAG_NONBLOCK, nullptr);
    g_io_channel_set_close_on_unref(ch, TRUE);
    g_io_add_watch_full(ch, G_PRIORITY_DEFAULT, static_cast<GIOCondition>(G_IO_IN | G_IO_HUP | G_IO_ERR),
        [](GIOChannel *c, GIOCondition, gpointer d) -> gboolean {
            auto &jp = *static_cast<JobP *>(d);
            char buf[4096];
            for (;;) {
                gsize n = 0;
                GIOStatus st = g_io_channel_read_chars(c, buf, sizeof buf, &n, nullptr);
                for (gsize i = 0; i < n; ++i) {
                    if (buf[i] == '\n' || buf[i] == '\r') { job_line(jp, jp->line); jp->line.clear(); }
                    else if (jp->line.size() < 2000) jp->line += buf[i];
                }
                if (st == G_IO_STATUS_AGAIN) return TRUE;
                if (st != G_IO_STATUS_NORMAL) {
                    if (!jp->line.empty()) { job_line(jp, jp->line); jp->line.clear(); }
                    jp->eof = true;
                    job_finish(jp);
                    return FALSE;
                }
            }
        }, new JobP(j), [](gpointer d) { delete static_cast<JobP *>(d); });
    g_io_channel_unref(ch);
    g_child_watch_add(j->pid, [](GPid p, gint status, gpointer d) {
        auto &jp = *static_cast<JobP *>(d);
        g_spawn_close_pid(p);
        jp->pid = 0;
        jp->status = status;
        jp->exited = true;
        job_finish(jp);
        delete static_cast<JobP *>(d);
    }, new JobP(j));
}

void spawn_shell(const CtxP &ctx, const std::string &cmd, std::string workdir, std::string start) {
    if (start == "tab") {                                // a terminal tab of OpusFM, or else an outside terminal
        std::string wd = workdir;
        if (avfs::is_virtual_path(wd) || !g_file_test(wd.c_str(), G_FILE_TEST_IS_DIR)) wd = g_get_home_dir();
        if (ctx->env.run_in_tab && ctx->env.run_in_tab(cmd, wd)) return;
        start = "terminalwait";
    }
    if ((start == "terminal" || start == "terminalwait") && ctx->terminal.empty() && termwin::embedded()) {
        if (avfs::is_virtual_path(workdir) || !g_file_test(workdir.c_str(), G_FILE_TEST_IS_DIR)) workdir = g_get_home_dir();
        std::string nm = cmd.substr(std::min(cmd.find_first_not_of(" \t"), cmd.size()));
        termwin::open(nullptr, workdir, {"/bin/sh", "-c", cmd}, nm.substr(0, nm.find_first_of(" \t;")), start == "terminalwait");
        return;
    }
    std::string full = cmd;
    if (start == "terminalwait")
        full = cmd + "; echo; printf '%s' '[Press Enter to close]'; read _unused";
    if (start == "terminal" || start == "terminalwait") {
        std::string t = ctx->terminal.empty() ? termwin::command_template() : ctx->terminal;   // your terminal (foot, kitty …)
        if (t.empty()) t = "xterm -e %s";
        std::string inner = "/bin/sh -c " + quote(full);
        size_t pos = t.find("%s");
        if (pos != std::string::npos) t.replace(pos, 2, inner);
        else t += " " + inner;
        full = t;
    }
    if (avfs::is_virtual_path(workdir) || !g_file_test(workdir.c_str(), G_FILE_TEST_IS_DIR))
        workdir = g_get_home_dir();

    if (start == "progress") {
        std::string nm = cmd;
        nm.erase(0, nm.find_first_not_of(" \t"));
        nm = nm.substr(0, nm.find_first_of(" \t;"));
        spawn_progress(ctx, cmd, workdir, nm.empty() ? "command" : nm);
        return;
    }
    dlog("spawn: sh -c %s  (cwd %s)", full.c_str(), workdir.c_str());
    const gchar *argv[] = {"/bin/sh", "-c", full.c_str(), nullptr};
    GError *err = nullptr;
    GPid pid = 0;
    if (!g_spawn_async(workdir.c_str(), const_cast<gchar **>(argv), nullptr, G_SPAWN_DO_NOT_REAP_CHILD,
                       nullptr, nullptr, &pid, &err)) {
        ctx->env.info("Cannot start command", err ? err->message : "unknown error");
        g_clear_error(&err);
        return;
    }
    // A command that fails at once (typically 127: program not found) is reported instead of
    // silently doing nothing. Programs that keep running are not affected.
    struct Watch { CtxP ctx; std::string cmd, name; };
    // Short name of the command for the "running" indicator: its first word (for a "for" loop the program after "do")
    std::string name = cmd;
    name.erase(0, name.find_first_not_of(" \t"));
    if (name.compare(0, 4, "for ") == 0) {                     // "for f in ..; do zip ..": the program after "do"
        size_t d = name.find("; do ");
        if (d != std::string::npos) name = name.substr(d + 5);
        name.erase(0, name.find_first_not_of(" \t"));
    }
    name = name.substr(0, name.find_first_of(" \t;"));
    if (name.empty()) name = "command";
    if (ctx->env.command_state) ctx->env.command_state(name, true);
    g_child_watch_add(pid, [](GPid p, gint status, gpointer data) {
        std::unique_ptr<Watch> w(static_cast<Watch *>(data));
        g_spawn_close_pid(p);
        dlog("child exited, status %d", status);
        if (w->ctx->env.command_state) w->ctx->env.command_state(w->name, false);
        // The command may have created, changed or removed files (zip, mv, ...): show the result.
        w->ctx->env.active().reload();
        w->ctx->env.other().reload();
        if (g_spawn_check_wait_status(status, nullptr)) return;
        int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        std::string text = "Command: " + w->cmd + "\n\n";
        text += code == 127 ? "The program was not found (is it in PATH of this program?)."
                            : code >= 0 ? "Exit code " + std::to_string(code) + "." : "The command was terminated.";
        w->ctx->env.info("Command failed", text);
    }, new Watch{ctx, cmd, name});
}

Sides make_sides(const CtxP &ctx, bool need_other_entries, bool takedirs) {
    Sides sd;
    FilePanel &a = ctx->env.active();
    FilePanel &o = ctx->env.other();
    auto drop_dirs = [takedirs](std::vector<Entry> &v) {
        if (!takedirs) v.erase(std::remove_if(v.begin(), v.end(), [](const Entry &e) { return e.is_dir; }), v.end());
    };
    sd.act = entries_of(a);
    if (!ctx->forced_file.empty()) {
        gchar *b = g_path_get_basename(ctx->forced_file.c_str());
        sd.act = {{b, ctx->forced_file, false}};
        g_free(b);
    }
    drop_dirs(sd.act);
    if (need_other_entries) { sd.oth = entries_of(o); drop_dirs(sd.oth); }
    sd.cur = dir_path(a);
    sd.other = dir_path(o);
    sd.left = dir_path(ctx->env.side(0));
    sd.right = dir_path(ctx->env.side(1));
    sd.scripts = ctx->scripts;
    return sd;
}

// A question of a button: {Rs{info}{default}} asks for a text; {Rc{info}{Label=value|Label=value}{button}} offers a
// choice (all the choices of a button in one window; the value goes into the command, the label is shown).
struct Prompt {
    std::string info, def;
    bool choice = false;
    std::vector<std::pair<std::string, std::string>> opts;   // label, value
    std::string button;                                       // the text of the OK button ("" = OK)
};

// Top-level {Rs{…}} / {Rc{…}} requesters of a template, in order.
std::vector<Prompt> rs_prompts(const std::string &tpl) {
    std::vector<Prompt> out;
    for (size_t i = 0; i < tpl.size();) {
        if (tpl[i] != '{') { ++i; continue; }
        int depth = 0;
        size_t j = i;
        for (; j < tpl.size(); ++j) {
            if (tpl[j] == '{') ++depth;
            else if (tpl[j] == '}' && --depth == 0) break;
        }
        if (j >= tpl.size()) break;
        std::string tok = tpl.substr(i + 1, j - i - 1);
        i = j + 1;
        bool choice = tok.compare(0, 3, "Rc{") == 0;
        if (tok.compare(0, 3, "Rs{") != 0 && !choice) continue;

        std::vector<std::string> groups;               // the two {...} groups after "Rs"
        size_t pos = 2;
        while (pos < tok.size() && tok[pos] == '{') {
            int d = 0;
            size_t e = pos;
            for (; e < tok.size(); ++e) {
                if (tok[e] == '{') ++d;
                else if (tok[e] == '}' && --d == 0) break;
            }
            if (e >= tok.size()) break;
            groups.push_back(tok.substr(pos + 1, e - pos - 1));
            pos = e + 1;
        }
        Prompt pr;
        pr.info = groups.size() > 0 ? groups[0] : "";
        pr.def = groups.size() > 1 ? groups[1] : "";
        pr.choice = choice;
        if (choice) {
            gchar **items = g_strsplit(pr.def.c_str(), "|", -1);
            for (gchar **it = items; *it; ++it) {
                std::string item = *it, label = item, value = item;
                if (size_t eq = item.find('='); eq != std::string::npos) {
                    label = item.substr(0, eq);
                    value = item.substr(eq + 1);
                }
                pr.opts.emplace_back(label, value);
            }
            g_strfreev(items);
            if (groups.size() > 2) pr.button = groups[2];
        }
        out.push_back(pr);
    }
    return out;
}

// The last choice of each question is kept (~/.config/opusfm/choices.conf), so the dialog offers it again.
std::string choices_path() { return std::string(g_get_user_config_dir()) + "/opusfm/choices.conf"; }

std::string last_choice(const std::string &info) {
    GKeyFile *kf = g_key_file_new();
    std::string r;
    if (g_key_file_load_from_file(kf, choices_path().c_str(), G_KEY_FILE_NONE, nullptr))
        if (gchar *v = g_key_file_get_string(kf, "choices", info.c_str(), nullptr)) { r = v; g_free(v); }
    g_key_file_free(kf);
    return r;
}

void keep_choice(const std::string &info, const std::string &label) {
    GKeyFile *kf = g_key_file_new();
    g_key_file_load_from_file(kf, choices_path().c_str(), G_KEY_FILE_KEEP_COMMENTS, nullptr);
    g_key_file_set_string(kf, "choices", info.c_str(), label.c_str());
    g_key_file_save_to_file(kf, choices_path().c_str(), nullptr);
    g_key_file_free(kf);
}

// All the choices of a button in one window: a row "question  [drop-down]" each; `done` gets the values (one per
// choice, in order), nothing on Cancel.
void ask_choices(GtkWindow *parent, const std::vector<Prompt> &ps, std::function<void(std::vector<std::string>)> done) {
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
    auto drops = std::make_shared<std::vector<GtkWidget *>>();
    std::string button = "OK";
    int row = 0;
    for (const Prompt &p : ps) {
        if (!p.choice) continue;
        if (!p.button.empty()) button = p.button;
        GtkWidget *l = gtk_label_new(p.info.c_str());
        gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
        std::vector<const char *> labels;
        for (const auto &o : p.opts) labels.push_back(o.first.c_str());
        labels.push_back(nullptr);
        GtkWidget *dd = gtk_drop_down_new_from_strings(labels.data());
        gtk_widget_set_hexpand(dd, TRUE);
        std::string last = last_choice(p.info);
        for (size_t k = 0; k < p.opts.size(); ++k)
            if (p.opts[k].first == last) gtk_drop_down_set_selected(GTK_DROP_DOWN(dd), static_cast<guint>(k));
        gtk_grid_attach(GTK_GRID(grid), l, 0, row, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), dd, 1, row, 1, 1);
        drops->push_back(dd);
        ++row;
    }
    fileops::ask_with(parent, "Options", "", grid, {"Cancel", button}, 0, 1, [ps, drops, done](int idx) {
        if (idx != 1) return;
        std::vector<std::string> vals;
        size_t d = 0;
        for (const Prompt &p : ps) {
            if (!p.choice) continue;
            guint k = gtk_drop_down_get_selected(GTK_DROP_DOWN((*drops)[d++]));
            if (k >= p.opts.size()) k = 0;
            keep_choice(p.info, p.opts[k].first);
            vals.push_back(p.opts.empty() ? "" : p.opts[k].second);
        }
        done(vals);
    });
}

void run_own(const CtxP &ctx, const std::string &com, bool separate, bool takedirs, bool dontcd,
             const std::string &start) {
    dlog("run_own: %s", com.c_str());
    FlagUse use = flag_use(com);
    Sides sd = make_sides(ctx, use.oth, takedirs);

    if ((use.act && sd.act.empty()) || (use.oth && sd.oth.empty())) {
        dlog("run_own: nothing selected (act=%zu oth=%zu)", sd.act.size(), sd.oth.size());
        ctx->env.info("Nothing to do", "This command works on files, but no file is selected.");
        return;
    }
    std::string workdir = dontcd ? g_get_home_dir() : sd.cur;

    // Everything after the questions have been answered.
    auto launch = [ctx, com, separate, workdir, start, use, sd](const std::vector<std::string> &answers) mutable {
        sd.answers = answers;
        if (separate && use.act) {
            std::vector<Entry> all = sd.act;
            for (const auto &e : all) {
                sd.act = {e};
                sd.next_answer = 0;
                spawn_shell(ctx, expand(com, sd, true), workdir, start);
            }
        } else {
            sd.next_answer = 0;
            spawn_shell(ctx, expand(com, sd, true), workdir, start);
        }
        // Entries handed to a command are unselected afterwards
        // (placeholders with the 'u' prefix keep the selection).
        if (use.unselect_act && ctx->forced_file.empty()) ctx->env.active().select_none();
        if (use.unselect_oth) ctx->env.other().select_none();
    };

    std::vector<Prompt> prompts = rs_prompts(com);
    if (prompts.empty()) { launch({}); return; }

    // The choices first (all in one window), then the texts one after the other; the answers in the template's order.
    auto answers = std::make_shared<std::vector<std::string>>(prompts.size());
    auto step = std::make_shared<std::function<void(size_t)>>();
    *step = [ctx, prompts, answers, step, sd, launch](size_t i) mutable {
        while (i < prompts.size() && prompts[i].choice) ++i;   // answered already
        if (i >= prompts.size()) {
            auto done = *answers;
            auto self = step;
            launch(done);
            *self = nullptr;                      // break the reference cycle
            return;
        }
        std::string info = prompts[i].info;
        std::replace(info.begin(), info.end(), '|', '\n');
        Sides tmp = sd;
        std::string def = expand(prompts[i].def, tmp, false);
        auto next = step;
        bool may_be_empty = info.find("(empty") != std::string::npos;   // e.g. the parameters of Run Script
        // the answers are remembered per question, and per script for the parameters of Run Script
        std::string hkey = "rs:" + prompts[i].info;
        if (info.find("for the script") != std::string::npos && !sd.act.empty()) hkey += "|" + sd.act[0].path;
        fileops::prompt_text(ctx->env.active().window(), "Input", info.c_str(), def.c_str(),
                             [answers, next, i](const std::string &text) {
                                 (*answers)[i] = text;
                                 if (*next) (*next)(i + 1);
                             }, may_be_empty, hkey);
    };
    bool any_choice = std::any_of(prompts.begin(), prompts.end(), [](const Prompt &p) { return p.choice; });
    if (!any_choice) { (*step)(0); return; }
    ask_choices(ctx->env.active().window(), prompts, [prompts, answers, step](std::vector<std::string> vals) {
        size_t v = 0;
        for (size_t i = 0; i < prompts.size(); ++i)
            if (prompts[i].choice) (*answers)[i] = vals[v++];
        (*step)(0);
    });
}

} // namespace

// ---------------------------------------------------------------------------

std::function<void()> shell_action(const Env &env, const std::string &command_in,
                                   const std::string &terminal, std::string *why) {
    // "terminalwait: cmd" / "terminal: cmd" run the command in a terminal window (progress is visible)
    std::string command = command_in, start = "normal";
    for (const char *pre : {"terminalwait:", "terminal:", "progress:", "tab:"}) {
        size_t n = std::strlen(pre);
        if (command.compare(0, n, pre) == 0) {
            start = std::string(pre).substr(0, n - 1);
            size_t b = command.find_first_not_of(" \t", n);
            command = b == std::string::npos ? "" : command.substr(b);
            break;
        }
    }
    for (const auto &t : placeholders(command)) {
        if (!supported_token(t)) {
            if (why) *why = "placeholder {" + t + "}";
            return {};
        }
    }
    auto ctx = std::make_shared<Ctx>();
    ctx->env = env;
    ctx->terminal = terminal;
    ctx->scripts = std::string(g_get_user_config_dir()) + "/opusfm/scripts";
    return [ctx, command, start] { run_own(ctx, command, false, false, false, start); };
}

void run_progress(const Env &env, const std::string &cmd, const std::string &workdir, const std::string &name,
                  const std::string &fail_title) {
    auto ctx = std::make_shared<Ctx>();
    ctx->env = env;
    spawn_progress(ctx, cmd, workdir, name, fail_title);
}

std::function<void()> shell_action_on(const Env &env, const std::string &command, const std::string &terminal,
                                      const std::string &file, std::string *why) {
    for (const auto &t : placeholders(command)) {
        if (!supported_token(t)) {
            if (why) *why = "placeholder {" + t + "}";
            return {};
        }
    }
    auto ctx = std::make_shared<Ctx>();
    ctx->env = env;
    ctx->terminal = terminal;
    ctx->scripts = std::string(g_get_user_config_dir()) + "/opusfm/scripts";
    ctx->forced_file = file;
    return [ctx, command] { run_own(ctx, command, false, false, false, "normal"); };
}

} // namespace shellcmd
