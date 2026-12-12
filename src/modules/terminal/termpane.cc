// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "termpane.hh"

namespace termpane {
bool is_term(const std::string &pk) {
    return pk == kPrefix || pk.rfind(std::string(kPrefix) + ":", 0) == 0;
}
}  // namespace termpane

#ifndef HAVE_VTE

namespace termpane {
bool available() { return false; }
void run_next(const std::vector<std::string> &, const std::string &, bool, bool) {}
GtkWidget *create(FilePanel *, const std::string &) { return nullptr; }
std::string folder(FilePanel *) { return ""; }
void insert(FilePanel *, const std::vector<std::string> &) {}
bool is_terminal(GtkWidget *) { return false; }
void setup(Hooks) {}
}  // namespace termpane

#else

#include "debuglog.hh"
#include "filepanel.hh"

#include <vte/vte.h>

#include <algorithm>
#include <fstream>
#include <map>
#include <sstream>

#include <unistd.h>

namespace termpane {

namespace {

// the flags of PCRE2 (pcre2.h): VTE takes them as numbers
constexpr guint32 kCaseless = 0x00000008u, kMultiline = 0x00000400u, kNoUtfCheck = 0x40000000u, kUtf = 0x00080000u;

struct View {
    FilePanel *panel = nullptr;
    GtkWidget *root = nullptr, *term = nullptr, *title = nullptr, *doing = nullptr, *took = nullptr, *copy = nullptr;
    GtkWidget *find_row = nullptr, *find = nullptr, *menu = nullptr;
    std::string start_dir, fixed_title;
    std::string job;                                 // a tab made for one command: that command ("" = a shell)
    std::string cmd;                                 // the command running now, the last one once it has ended
    bool busy = false;
    gint64 since = 0;                                // when it started (monotonic)
    pid_t cmd_pid = 0;
    GPid pid = 0;
    guint tick = 0;
    bool gone = false;                               // the program has ended
    bool in_place = false;                           // Terminal Here: back to the list when the shell ends
    std::string last_dir;                            // … in this folder (the shell's, followed while it runs)
    guint follow = 0;
};

struct Pending { std::vector<std::string> argv; std::string title; bool keep = false, set = false, in_place = false; };
Pending g_next;
Hooks g_hooks;

VteTerminal *T(View *v) { return VTE_TERMINAL(v->term); }

// ---- the look: the colours and the font of kitty ----

struct Look { std::map<std::string, GdkRGBA> colors; std::string font; double size = 0; };

void read_kitty(const std::string &file, Look &l, int depth) {
    std::ifstream f(file);
    std::string line;
    while (std::getline(f, line)) {
        std::istringstream s(line);
        std::string key, val;
        if (!(s >> key) || key[0] == '#') continue;
        std::getline(s >> std::ws, val);
        while (!val.empty() && g_ascii_isspace(val.back())) val.pop_back();
        GdkRGBA c;
        if (key == "include" && depth < 5) {
            std::string inc = val;
            if (inc.rfind("~/", 0) == 0) inc = std::string(g_get_home_dir()) + inc.substr(1);
            if (inc.empty()) continue;
            if (inc[0] != '/') {
                gchar *d = g_path_get_dirname(file.c_str());
                inc = std::string(d) + "/" + inc;
                g_free(d);
            }
            read_kitty(inc, l, depth + 1);
        } else if (key == "font_family" && val != "monospace") l.font = val.rfind("family=", 0) == 0 ? "" : val;
        else if (key == "font_size") l.size = g_ascii_strtod(val.c_str(), nullptr);
        else if ((key == "foreground" || key == "background" || key == "cursor" || key == "selection_background" ||
                  key == "selection_foreground" || key.rfind("color", 0) == 0) && gdk_rgba_parse(&c, val.c_str()))
            l.colors[key] = c;
    }
}

void apply_look(View *v) {
    Look l;
    read_kitty(std::string(g_get_user_config_dir()) + "/kitty/kitty.conf", l, 0);
    auto col = [&](const char *k) -> const GdkRGBA * { auto i = l.colors.find(k); return i == l.colors.end() ? nullptr : &i->second; };
    static const char *kDef[16] = {"#3f4451", "#e05561", "#8cc265", "#d18f52", "#4aa5f0", "#c162de", "#42b3c2", "#d7dae0",
                                   "#4f5666", "#ff616e", "#a5e075", "#f0a45d", "#4dc4ff", "#de73ff", "#4cd1e0", "#ffffff"};
    GdkRGBA pal[16], fg, bg;
    for (int i = 0; i < 16; ++i) {
        if (const GdkRGBA *c = col(("color" + std::to_string(i)).c_str())) pal[i] = *c;
        else gdk_rgba_parse(&pal[i], kDef[i]);
    }
    if (const GdkRGBA *c = col("foreground")) fg = *c; else gdk_rgba_parse(&fg, "#dddddd");
    if (const GdkRGBA *c = col("background")) bg = *c; else gdk_rgba_parse(&bg, "#15181c");
    vte_terminal_set_colors(T(v), &fg, &bg, pal, 16);
    vte_terminal_set_color_cursor(T(v), col("cursor"));
    vte_terminal_set_color_highlight(T(v), col("selection_background"));
    vte_terminal_set_color_highlight_foreground(T(v), col("selection_foreground"));
    PangoFontDescription *fd = pango_font_description_from_string(l.font.empty() ? "Monospace" : (l.font + ", Monospace").c_str());
    pango_font_description_set_size(fd, static_cast<int>((l.size > 4 ? l.size : 11) * PANGO_SCALE));
    vte_terminal_set_font(T(v), fd);
    pango_font_description_free(fd);
    vte_terminal_set_font_scale(T(v), g_hooks.zoom ? g_hooks.zoom() : 1.0);
}

void zoom(View *v, int step) {                       // 0 = back to the size of the font
    double z = step ? vte_terminal_get_font_scale(T(v)) * (step > 0 ? 1.1 : 1 / 1.1) : 1.0;
    z = std::clamp(z, 0.4, 4.0);
    vte_terminal_set_font_scale(T(v), z);
    if (g_hooks.set_zoom) g_hooks.set_zoom(z);
}

// ---- the folder and the program ----

std::string link_of(const std::string &path) {
    std::string r;
    if (gchar *l = g_file_read_link(path.c_str(), nullptr)) { r = l; g_free(l); }
    return r;
}

// The program in the foreground (the shell itself when nothing runs).
pid_t front(View *v) {
    VtePty *pty = vte_terminal_get_pty(T(v));
    pid_t p = pty ? tcgetpgrp(vte_pty_get_fd(pty)) : -1;
    return p > 0 ? p : v->pid;
}

std::string dir_of(View *v) {
    std::string d = v->pid ? link_of("/proc/" + std::to_string(v->pid) + "/cwd") : "";
    if (d.empty() || !g_file_test(d.c_str(), G_FILE_TEST_IS_DIR)) d = v->start_dir;
    return d;
}

std::string tilde(const std::string &d) {
    std::string h = g_get_home_dir();
    if (d == h) return "~";
    return d.rfind(h + "/", 0) == 0 ? "~" + d.substr(h.size()) : d;
}

bool running(View *v) { return !v->gone && (!v->job.empty() || (v->pid && front(v) != v->pid)); }

std::vector<std::string> args_of(pid_t p) {
    std::vector<std::string> r;
    gchar *buf = nullptr;
    gsize n = 0;
    if (!g_file_get_contents(("/proc/" + std::to_string(p) + "/cmdline").c_str(), &buf, &n, nullptr)) return r;
    std::string cur;
    for (gsize i = 0; i < n; ++i) {
        if (buf[i]) cur += buf[i];
        else { r.push_back(cur); cur.clear(); }
    }
    if (!cur.empty()) r.push_back(cur);
    g_free(buf);
    return r;
}

std::vector<pid_t> children_of(pid_t p) {
    std::vector<pid_t> r;
    gchar *buf = nullptr;
    std::string t = std::to_string(p);
    if (!g_file_get_contents(("/proc/" + t + "/task/" + t + "/children").c_str(), &buf, nullptr, nullptr)) return r;
    std::istringstream in(buf);
    g_free(buf);
    for (pid_t c; in >> c;) r.push_back(c);
    return r;
}

std::string base(const std::string &s) {
    size_t i = s.rfind('/');
    return i == std::string::npos ? s : s.substr(i + 1);
}

// How the user knows the command: "emerge -av foo", not "/usr/bin/python3.13 /usr/lib/python-exec/…/emerge -av foo".
std::vector<std::string> plain(std::vector<std::string> a) {
    if (a.empty()) return a;
    std::string prog = base(a[0]);
    bool interp = prog == "sh" || prog == "bash" || prog == "zsh" || prog == "dash" || prog == "perl" || prog == "node" ||
                  prog == "ruby" || prog.rfind("python", 0) == 0;
    size_t i = 1;
    if (interp) while (i < a.size() && (a[i] == "-b" || a[i] == "-E" || a[i] == "-I" || a[i] == "-u")) ++i;   // python -b emerge
    if (interp && i + 1 < a.size() && a[i] == "-c") return {a[i + 1]};
    if (interp && i < a.size() && a[i][0] != '-') a.erase(a.begin(), a.begin() + static_cast<long>(i));
    if (!a.empty()) a[0] = base(a[0]);
    return a;
}

std::string valid(const std::string &s) {
    gchar *u = g_utf8_make_valid(s.c_str(), -1);
    for (gchar *c = u; *c; ++c)
        if (static_cast<guchar>(*c) < 32) *c = ' ';
    std::string r = u;
    g_free(u);
    return r;
}

// The command in the foreground, without sudo before it (with its own pty sudo runs it as a child).
std::vector<std::string> command(pid_t p) {
    std::vector<std::string> a = plain(args_of(p));
    for (int i = 0; i < 4 && !a.empty() && (a[0] == "sudo" || a[0] == "doas"); ++i) {
        std::vector<pid_t> c = children_of(p);
        if (c.empty()) break;                            // still asking for the password
        std::vector<std::string> n = plain(args_of(c.front()));
        if (n.empty()) break;
        p = c.front();
        a = n;
    }
    return a;
}

// What Portage builds under p: "cat/package-1.0 (compile)"; its processes are named "[cat/package-1.0] sandbox …".
void packages(pid_t p, std::vector<std::string> &out, int depth, int &left) {
    if (depth > 12 || --left < 0 || out.size() >= 4) return;
    std::vector<std::string> a = args_of(p);
    size_t e = a.empty() || a[0].empty() || a[0][0] != '[' ? std::string::npos : a[0].find(']');
    if (e != std::string::npos && a[0].find('/') < e) {
        std::string t = a[0].substr(1, e - 1), ph = a.back();
        if (a.size() > 1 && !ph.empty() && ph.find_first_not_of("abcdefghijklmnopqrstuvwxyz") == std::string::npos) t += " (" + ph + ")";
        if (std::find(out.begin(), out.end(), t) == out.end()) out.push_back(t);
        return;
    }
    for (pid_t c : children_of(p)) packages(c, out, depth + 1, left);
}

std::string clock_text(gint64 us) {
    int t = static_cast<int>(us / G_USEC_PER_SEC);
    char b[32];
    if (t >= 3600) g_snprintf(b, sizeof b, "%d:%02d:%02d", t / 3600, t / 60 % 60, t % 60);
    else g_snprintf(b, sizeof b, "%d:%02d", t / 60, t % 60);
    return b;
}

// The blue line: what runs in the terminal (emerge also: which package), how long.
void show_doing(View *v) {
    if (!running(v)) {
        if (v->busy) {
            v->busy = false;
            gtk_label_set_text(GTK_LABEL(v->doing), ("Finished: " + v->cmd).c_str());
            gtk_label_set_text(GTK_LABEL(v->took), clock_text(g_get_monotonic_time() - v->since).c_str());
        } else if (v->cmd.empty()) {
            gtk_label_set_text(GTK_LABEL(v->doing), "Ready");
        }
        return;
    }
    pid_t p = front(v);
    if (!v->busy || p != v->cmd_pid) {
        if (!v->busy || v->job.empty()) v->since = g_get_monotonic_time();
        v->busy = true;
        v->cmd_pid = p;
    }
    std::string cmd;
    if (!v->job.empty()) cmd = v->job;
    else
        for (const auto &a : command(p)) cmd += (cmd.empty() ? "" : " ") + a;
    if (!cmd.empty()) v->cmd = valid(cmd);
    std::string text = v->cmd;
    std::vector<std::string> pk;
    int left = 400;
    packages(p, pk, 0, left);
    // emerge says in the title of the terminal where it is: "(3 of 20) cat/package …" or "Jobs: 2 of 20 complete …"
    const char *ti = vte_terminal_get_window_title(T(v));
    static GRegex *rx = g_regex_new("(\\(\\d+ of \\d+\\)|Jobs: \\d+ of \\d+)(?: complete)?\\s*([\\w+-]+/[\\w+.-]+)?", G_REGEX_OPTIMIZE,
                                    static_cast<GRegexMatchFlags>(0), nullptr);
    bool portage = !pk.empty() || cmd.find("emerge") != std::string::npos;
    GMatchInfo *mi = nullptr;
    std::string at;
    if (portage && ti && g_regex_match(rx, ti, static_cast<GRegexMatchFlags>(0), &mi)) {
        gchar *n = g_match_info_fetch(mi, 1), *q = g_match_info_fetch(mi, 2);
        at = n;
        if (g_str_has_prefix(n, "Jobs: ")) at = "(" + at.substr(6) + ")";
        if (pk.empty() && q && *q) pk.push_back(q);      // a ready-made package: no process of its own
        g_free(n);
        g_free(q);
    }
    if (mi) g_match_info_free(mi);
    if (!at.empty()) text += "   " + at;
    for (size_t i = 0; i < pk.size(); ++i) text += (i ? ", " : "   ·   ") + valid(pk[i]);
    gtk_label_set_text(GTK_LABEL(v->doing), text.c_str());
    gtk_widget_set_tooltip_text(v->doing, text.c_str());
    gtk_label_set_text(GTK_LABEL(v->took), clock_text(g_get_monotonic_time() - v->since).c_str());
}

void refresh(View *v) {
    if (v->gone) return;
    std::string name;
    gchar *u = g_filename_display_name(tilde(dir_of(v)).c_str());
    std::string shown = u;
    g_free(u);
    gtk_label_set_text(GTK_LABEL(v->title), shown.c_str());
    show_doing(v);
    // the tab: the running program, else the folder
    if (!v->fixed_title.empty()) name = v->fixed_title;
    else if (running(v)) name = v->cmd.substr(0, v->cmd.find(' '));
    if (name.empty()) {
        gchar *b = g_path_get_basename(shown.c_str());
        name = b;
        g_free(b);
    }
    name = "❯ " + name;
    if (g_utf8_strlen(name.c_str(), -1) > 30) {
        gchar *cut = g_utf8_substring(name.c_str(), 0, 29);
        name = std::string(cut) + "…";
        g_free(cut);
    }
    static const char *kShown = "term-title";
    const char *old = static_cast<const char *>(g_object_get_data(G_OBJECT(v->root), kShown));
    if (old && name == old) return;
    g_object_set_data_full(G_OBJECT(v->root), kShown, g_strdup(name.c_str()), g_free);
    v->panel->set_chat_title(name);
}

// ---- what the buttons, the menu and the keys do ----

void do_copy(View *v) { if (vte_terminal_get_has_selection(T(v))) vte_terminal_copy_clipboard_format(T(v), VTE_FORMAT_TEXT); }
void do_paste(View *v) { vte_terminal_paste_clipboard(T(v)); gtk_widget_grab_focus(v->term); }
void do_all(View *v) { vte_terminal_select_all(T(v)); gtk_widget_grab_focus(v->term); }

void do_clear(View *v) {                             // the screen and what was above it; the shell draws its line again
    vte_terminal_reset(T(v), FALSE, TRUE);
    vte_terminal_feed_child(T(v), "\f", 1);
    gtk_widget_grab_focus(v->term);
}

void find_next(View *v, bool up) {
    std::string t = gtk_editable_get_text(GTK_EDITABLE(v->find));
    VteRegex *rx = nullptr;
    if (!t.empty()) {
        gchar *q = g_regex_escape_string(t.c_str(), -1);
        rx = vte_regex_new_for_search(q, -1, kCaseless | kMultiline | kUtf | kNoUtfCheck, nullptr);
        g_free(q);
    }
    vte_terminal_search_set_regex(T(v), rx, 0);
    vte_terminal_search_set_wrap_around(T(v), TRUE);
    if (!rx) return;
    vte_regex_unref(rx);
    if (up) vte_terminal_search_find_previous(T(v));
    else vte_terminal_search_find_next(T(v));
}

void do_find(View *v) {
    bool on = !gtk_widget_get_visible(v->find_row);
    gtk_widget_set_visible(v->find_row, on);
    gtk_widget_grab_focus(on ? v->find : v->term);
}

void do_another(View *v) { if (g_hooks.another) g_hooks.another(dir_of(v)); }
// Back to the list, in the folder of the shell. In the idle: the terminal may go.
void do_list(View *v) {
    g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, +[](gpointer w) -> gboolean {
        auto *v = static_cast<View *>(g_object_get_data(G_OBJECT(w), "term-view"));
        if (v && gtk_widget_get_parent(v->root) && g_hooks.to_list)
            g_hooks.to_list(v->panel, dir_of(v), running(v));
        return G_SOURCE_REMOVE;
    }, g_object_ref(v->root), g_object_unref);
}
void do_insert(View *) { if (g_hooks.insert_files) g_hooks.insert_files(); }
void do_folder(View *v) { if (g_hooks.show_folder) g_hooks.show_folder(v->panel, dir_of(v)); }

// Closing the tab destroys the terminal: never inside its own signal.
void close_later(View *v) {
    g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, +[](gpointer w) -> gboolean {
        auto *v = static_cast<View *>(g_object_get_data(G_OBJECT(w), "term-view"));
        if (v && gtk_widget_get_parent(v->root) && g_hooks.close) g_hooks.close(v->panel);
        return G_SOURCE_REMOVE;
    }, g_object_ref(v->root), g_object_unref);
}

// Terminal Here: the folder the shell is in, followed often (when it ends, /proc tells nothing any more); the
// shell's own word first when it gives it (OSC 7: oh-my-zsh, vte.sh)
void follow_dir(View *v) {
    if (v->gone) return;
    std::string d;
    if (const char *u = vte_terminal_get_current_directory_uri(T(v)))
        if (gchar *p = g_filename_from_uri(u, nullptr, nullptr)) { d = p; g_free(p); }
    if (d.empty() && v->pid) d = link_of("/proc/" + std::to_string(v->pid) + "/cwd");
    if (!d.empty() && g_file_test(d.c_str(), G_FILE_TEST_IS_DIR)) v->last_dir = d;
}

// The shell of Terminal Here ended: the list again, in the folder it was in last.
void back_to_list(View *v) {
    if (v->follow) { g_source_remove(v->follow); v->follow = 0; }
    g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, +[](gpointer w) -> gboolean {
        auto *v = static_cast<View *>(g_object_get_data(G_OBJECT(w), "term-view"));
        if (v && gtk_widget_get_parent(v->root) && g_hooks.to_list)
            g_hooks.to_list(v->panel, v->last_dir.empty() ? v->start_dir : v->last_dir, false);
        return G_SOURCE_REMOVE;
    }, g_object_ref(v->root), g_object_unref);
}

using Act = void (*)(View *);

GtkWidget *button(View *v, const char *icon, const char *tip, Act act) {
    GtkWidget *b = gtk_button_new_from_icon_name(icon);
    gtk_widget_add_css_class(b, "flat");
    gtk_widget_set_focus_on_click(b, FALSE);
    gtk_widget_set_tooltip_text(b, tip);
    g_object_set_data(G_OBJECT(b), "act", reinterpret_cast<gpointer>(act));
    g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer p) {
        reinterpret_cast<Act>(g_object_get_data(G_OBJECT(b), "act"))(static_cast<View *>(p));
    }), v);
    return b;
}

std::string link_at(View *v, double x, double y) {
    std::string r;
    char *l = vte_terminal_check_hyperlink_at(T(v), x, y);
    int tag = 0;
    if (!l) l = vte_terminal_check_match_at(T(v), x, y, &tag);
    if (l) { r = l; g_free(l); }
    return r.rfind("http://", 0) == 0 || r.rfind("https://", 0) == 0 ? r : "";
}

void open_link(View *v, const std::string &uri) {
    GtkUriLauncher *u = gtk_uri_launcher_new(uri.c_str());
    GtkRoot *r = gtk_widget_get_root(v->root);
    gtk_uri_launcher_launch(u, GTK_IS_WINDOW(r) ? GTK_WINDOW(r) : nullptr, nullptr, nullptr, nullptr);
    g_object_unref(u);
}

void menu(View *v, double x, double y) {
    if (v->menu) gtk_widget_unparent(v->menu);
    v->menu = gtk_popover_new();
    gtk_widget_set_parent(v->menu, v->root);
    gtk_popover_set_has_arrow(GTK_POPOVER(v->menu), FALSE);
    gtk_widget_set_halign(v->menu, GTK_ALIGN_START);
    graphene_point_t in = GRAPHENE_POINT_INIT(static_cast<float>(x), static_cast<float>(y)), out = in;
    if (!gtk_widget_compute_point(v->term, v->root, &in, &out)) out = in;
    GdkRectangle at = {static_cast<int>(out.x), static_cast<int>(out.y), 1, 1};
    gtk_popover_set_pointing_to(GTK_POPOVER(v->menu), &at);
    gtk_popover_set_position(GTK_POPOVER(v->menu), GTK_POS_BOTTOM);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    auto add = [&](const std::string &text, const char *key, bool on, Act act) {
        GtkWidget *b = gtk_button_new();
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 24);
        GtkWidget *l = gtk_label_new(text.c_str()), *k = gtk_label_new(key);
        gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
        gtk_widget_set_hexpand(l, TRUE);
        gtk_widget_add_css_class(k, "dim-label");
        gtk_box_append(GTK_BOX(row), l);
        gtk_box_append(GTK_BOX(row), k);
        gtk_button_set_child(GTK_BUTTON(b), row);
        gtk_widget_add_css_class(b, "flat");
        gtk_widget_set_sensitive(b, on);
        g_object_set_data(G_OBJECT(b), "act", reinterpret_cast<gpointer>(act));
        g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer p) {
            auto *v = static_cast<View *>(p);
            auto act = reinterpret_cast<Act>(g_object_get_data(G_OBJECT(b), "act"));
            gtk_popover_popdown(GTK_POPOVER(v->menu));
            act(v);
        }), v);
        gtk_box_append(GTK_BOX(box), b);
    };
    std::string link = link_at(v, x, y);
    g_object_set_data_full(G_OBJECT(v->menu), "link", g_strdup(link.c_str()), g_free);
    if (!link.empty())
        add("Open the link", "Ctrl+click", true, [](View *v) { open_link(v, static_cast<const char *>(g_object_get_data(G_OBJECT(v->menu), "link"))); });
    add("Copy", "Ctrl+Shift+C", vte_terminal_get_has_selection(T(v)), do_copy);
    add("Paste", "Ctrl+Shift+V", true, do_paste);
    add("Select all", "Ctrl+Shift+A", true, do_all);
    add("Find…", "Ctrl+Shift+F", true, do_find);
    add("Clear", "Ctrl+Shift+K", true, do_clear);
    add("New terminal", "Ctrl+Shift+T", true, do_another);
    add("Insert the files of the other lister", "F5", true, do_insert);
    add("Back to the files", "Ctrl+Shift+L", true, do_list);
    add("This folder in the other lister", "", true, do_folder);
    add("Close", "Ctrl+Shift+W", true, close_later);
    gtk_popover_set_child(GTK_POPOVER(v->menu), box);
    gtk_popover_popup(GTK_POPOVER(v->menu));
}

// The keys of the tab; every other key goes to the program in the terminal (also F5, Tab, Esc …).
gboolean on_key(GtkEventControllerKey *, guint kv, guint, GdkModifierType m, gpointer p) {
    auto *v = static_cast<View *>(p);
    bool ctrl = m & GDK_CONTROL_MASK, shift = m & GDK_SHIFT_MASK, alt = m & GDK_ALT_MASK;
    if (alt) return FALSE;
    // F5 in the shell = the files of the other lister; in a program (mc, htop …) it is the program's
    if (kv == GDK_KEY_F5 && !ctrl && !shift && v->pid && !running(v)) { do_insert(v); return TRUE; }
    if (shift && !ctrl && kv == GDK_KEY_Insert) { do_paste(v); return TRUE; }
    if (!ctrl) return FALSE;
    if (shift)
        switch (gdk_keyval_to_lower(kv)) {
        case GDK_KEY_c: do_copy(v); return TRUE;
        case GDK_KEY_v: do_paste(v); return TRUE;
        case GDK_KEY_a: do_all(v); return TRUE;
        case GDK_KEY_f: do_find(v); return TRUE;
        case GDK_KEY_k: do_clear(v); return TRUE;
        case GDK_KEY_t: do_another(v); return TRUE;
        case GDK_KEY_l: do_list(v); return TRUE;
        case GDK_KEY_w: close_later(v); return TRUE;
        }
    switch (kv) {
    case GDK_KEY_Tab: case GDK_KEY_ISO_Left_Tab: if (g_hooks.other_lister) g_hooks.other_lister(); return TRUE;
    case GDK_KEY_Page_Up: if (g_hooks.tab) g_hooks.tab(-1); return TRUE;
    case GDK_KEY_Page_Down: if (g_hooks.tab) g_hooks.tab(1); return TRUE;
    case GDK_KEY_plus: case GDK_KEY_equal: case GDK_KEY_KP_Add: zoom(v, 1); return TRUE;
    case GDK_KEY_minus: case GDK_KEY_KP_Subtract: zoom(v, -1); return TRUE;
    case GDK_KEY_0: case GDK_KEY_KP_0: zoom(v, 0); return TRUE;
    }
    return FALSE;
}

// Files dropped from the lister (or another program): their names on the command line.
gboolean on_drop(GtkDropTarget *, const GValue *val, double, double, gpointer p) {
    auto *v = static_cast<View *>(p);
    std::string text;
    if (G_VALUE_HOLDS(val, GDK_TYPE_FILE_LIST)) {
        GSList *l = gdk_file_list_get_files(static_cast<GdkFileList *>(g_value_get_boxed(val)));
        for (GSList *i = l; i; i = i->next)
            if (char *path = g_file_get_path(G_FILE(i->data))) {
                gchar *q = g_shell_quote(path);
                text += std::string(q) + " ";
                g_free(q);
                g_free(path);
            }
        g_slist_free(l);
    } else if (G_VALUE_HOLDS_STRING(val)) {
        text = g_value_get_string(val) ? g_value_get_string(val) : "";
    }
    if (text.empty()) return FALSE;
    vte_terminal_paste_text(T(v), text.c_str());
    gtk_widget_grab_focus(v->term);
    return TRUE;
}

// ---- the program ----

void spawned(VteTerminal *term, GPid pid, GError *err, gpointer p) {
    // (the tab may be closed already: term is NULL then)
    if (!term) return;
    auto *v = static_cast<View *>(p);
    if (err) {
        dlog("terminal: %s", err->message);
        vte_terminal_feed(term, err->message, -1);
        return;
    }
    v->pid = pid;
    refresh(v);
}

void spawn(View *v, const Pending &job) {
    std::vector<std::string> args;
    if (job.argv.empty()) {
        char *sh = vte_get_user_shell();
        const char *env = g_getenv("SHELL");
        args = {env && *env ? env : sh ? sh : "/bin/sh"};
        g_free(sh);
    } else if (job.keep) {
        std::string line;
        for (const auto &a : job.argv) {
            gchar *q = g_shell_quote(a.c_str());
            line += (line.empty() ? "" : " ") + std::string(q);
            g_free(q);
        }
        args = {"/bin/sh", "-c", line + "; echo; printf '[finished - press Enter to close] '; read _x"};
    } else {
        args = job.argv;
    }
    std::vector<char *> av;
    for (auto &a : args) av.push_back(a.data());
    av.push_back(nullptr);
    char **env = g_get_environ();
    for (const char *k : {"KITTY_WINDOW_ID", "KITTY_PID", "KITTY_LISTEN_ON", "WINDOWID", "CLAUDECODE"}) env = g_environ_unsetenv(env, k);
    env = g_environ_setenv(env, "TERM", "xterm-256color", TRUE);       // not the one OpusFM was started with (linux …)
    env = g_environ_setenv(env, "COLORTERM", "truecolor", TRUE);
    vte_terminal_spawn_async(T(v), VTE_PTY_DEFAULT, v->start_dir.c_str(), av.data(), env, G_SPAWN_SEARCH_PATH,
                             nullptr, nullptr, nullptr, -1, nullptr, spawned, v);
    g_strfreev(env);
}

View *view_of(FilePanel *p) {
    GtkWidget *w = p ? p->chat_widget() : nullptr;
    return w ? static_cast<View *>(g_object_get_data(G_OBJECT(w), "term-view")) : nullptr;
}

}  // namespace

bool available() { return true; }

void setup(Hooks h) { g_hooks = std::move(h); }

void run_next(const std::vector<std::string> &argv, const std::string &title, bool keep_open, bool in_place) {
    g_next = {argv, title, keep_open, true, in_place};
}

std::string folder(FilePanel *panel) {
    View *v = view_of(panel);
    return v ? dir_of(v) : "";
}

void insert(FilePanel *panel, const std::vector<std::string> &paths) {
    View *v = view_of(panel);
    if (!v) return;
    std::string text;
    for (const auto &p : paths) {
        // quoted only when needed: a plain path reads better
        bool plain = !p.empty() && p.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789/._-+,:@%") == std::string::npos;
        gchar *q = plain ? g_strdup(p.c_str()) : g_shell_quote(p.c_str());
        text += std::string(q) + " ";
        g_free(q);
    }
    if (!text.empty()) vte_terminal_paste_text(T(v), text.c_str());
}

bool is_terminal(GtkWidget *focus) { return focus && VTE_IS_TERMINAL(focus); }

GtkWidget *create(FilePanel *panel, const std::string &pk) {
    Pending job;
    std::swap(job, g_next);
    static bool css = false;
    if (!css) {
        css = true;
        GtkCssProvider *cp = gtk_css_provider_new();
        gtk_css_provider_load_from_string(cp, ".term-head { padding: 0 2px 0 10px; } .term-head .title { font-weight: 700; }"
                                              ".term-view { padding: 4px 8px; }"
            ".term-doing { min-height: 30px; padding: 4px 10px; font-weight: 600; background: alpha(#3584e4, 0.22);"
            " border-bottom: 2px solid alpha(#3584e4, 0.7); }");
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(cp);
    }
    auto *v = new View;
    v->panel = panel;
    v->start_dir = pk.size() > strlen(kPrefix) + 1 ? pk.substr(strlen(kPrefix) + 1) : "";
    if (!g_file_test(v->start_dir.c_str(), G_FILE_TEST_IS_DIR)) v->start_dir = g_get_home_dir();
    v->in_place = job.in_place;
    v->last_dir = v->start_dir;
    if (v->in_place)
        v->follow = g_timeout_add(250, +[](gpointer p) -> gboolean { follow_dir(static_cast<View *>(p)); return G_SOURCE_CONTINUE; }, v);
    if (!job.argv.empty()) {
        v->fixed_title = job.title;
        std::vector<std::string> a = job.argv;
        // not the wrapping "sh -c": the command in it; "sudo -s" is a shell of its own, its commands are looked up
        if (a.size() >= 3 && a[a.size() - 2] == "-c") a = {a.back()};
        if (!(a.size() == 2 && a[0] == "sudo" && a[1] == "-s"))
            for (const auto &x : a) v->job += (v->job.empty() ? "" : " ") + x;
        v->job = valid(v->job);
    }
    v->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    g_object_set_data(G_OBJECT(v->root), "term-view", v);

    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_widget_add_css_class(head, "apps-head");        // the place and the font of the module heads
    gtk_widget_add_css_class(head, "term-head");
    v->title = gtk_label_new("");
    gtk_widget_add_css_class(v->title, "title");
    gtk_label_set_xalign(GTK_LABEL(v->title), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(v->title), PANGO_ELLIPSIZE_START);
    gtk_widget_set_hexpand(v->title, TRUE);
    gtk_box_append(GTK_BOX(head), v->title);
    v->copy = button(v, "opusfm-copy-symbolic", "Copy (Ctrl+Shift+C)", do_copy);
    gtk_widget_set_sensitive(v->copy, FALSE);
    gtk_box_append(GTK_BOX(head), v->copy);
    gtk_box_append(GTK_BOX(head), button(v, "edit-paste-symbolic", "Paste (Ctrl+Shift+V)", do_paste));
    gtk_box_append(GTK_BOX(head), button(v, "opusfm-search-symbolic", "Find in the terminal (Ctrl+Shift+F)", do_find));
    gtk_box_append(GTK_BOX(head), button(v, "zoom-out-symbolic", "Smaller text (Ctrl+−)", [](View *v) { zoom(v, -1); }));
    gtk_box_append(GTK_BOX(head), button(v, "zoom-in-symbolic", "Bigger text (Ctrl++)", [](View *v) { zoom(v, 1); }));
    gtk_box_append(GTK_BOX(head), button(v, "edit-clear-all-symbolic", "Clear (Ctrl+Shift+K)", do_clear));
    gtk_box_append(GTK_BOX(head), button(v, "opusfm-add-symbolic", "New terminal (Ctrl+Shift+T)", do_another));
    gtk_box_append(GTK_BOX(head), button(v, "opusfm-folder-symbolic", "Back to the files, in the folder of the terminal (Ctrl+Shift+L)", do_list));
    g_signal_connect(head, "map", G_CALLBACK(+[](GtkWidget *w, gpointer p) {
        gtk_widget_set_size_request(w, -1, static_cast<View *>(p)->panel->path_row_height());
    }), v);

    // Find: Enter / Up = the one above, Down = the one below, Esc = back to the terminal
    v->find_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_set_margin_start(v->find_row, 6);
    gtk_widget_set_margin_end(v->find_row, 6);
    v->find = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(v->find), "Find in the terminal: Enter = the one above, Esc = close");
    gtk_widget_set_hexpand(v->find, TRUE);
    gtk_box_append(GTK_BOX(v->find_row), v->find);
    gtk_box_append(GTK_BOX(v->find_row), button(v, "go-up-symbolic", "The one above", [](View *v) { find_next(v, true); }));
    gtk_box_append(GTK_BOX(v->find_row), button(v, "go-down-symbolic", "The one below", [](View *v) { find_next(v, false); }));
    gtk_widget_set_visible(v->find_row, FALSE);
    g_signal_connect(v->find, "activate", G_CALLBACK(+[](GtkEntry *, gpointer p) { find_next(static_cast<View *>(p), true); }), v);
    GtkEventController *fk = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(fk, GTK_PHASE_CAPTURE);
    g_signal_connect(fk, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint kv, guint, GdkModifierType, gpointer p) -> gboolean {
        auto *v = static_cast<View *>(p);
        if (kv == GDK_KEY_Escape) { do_find(v); return TRUE; }
        if (kv == GDK_KEY_Up || kv == GDK_KEY_Down) { find_next(v, kv == GDK_KEY_Up); return TRUE; }
        return FALSE;
    }), v);
    gtk_widget_add_controller(v->find, fk);

    v->term = vte_terminal_new();
    gtk_widget_add_css_class(v->term, "term-view");
    vte_terminal_set_scrollback_lines(T(v), 20000);
    vte_terminal_set_mouse_autohide(T(v), TRUE);
    vte_terminal_set_audible_bell(T(v), FALSE);
    vte_terminal_set_allow_hyperlink(T(v), TRUE);
    vte_terminal_set_scroll_on_keystroke(T(v), TRUE);
    vte_terminal_set_scroll_on_output(T(v), FALSE);
    vte_terminal_set_cursor_shape(T(v), VTE_CURSOR_SHAPE_IBEAM);
    apply_look(v);
    if (VteRegex *rx = vte_regex_new_for_match("https?://[^\\s<>\"'`]+[^\\s<>\"'`.,;:!?)\\]}]", -1, kMultiline | kUtf | kNoUtfCheck, nullptr)) {
        int tag = vte_terminal_match_add_regex(T(v), rx, 0);
        vte_terminal_match_set_cursor_name(T(v), tag, "pointer");
        vte_regex_unref(rx);
    }
    GtkWidget *sw = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), v->term);
    gtk_widget_set_hexpand(sw, TRUE);
    gtk_widget_set_vexpand(sw, TRUE);

    // what runs: a line like the column titles of the lister, right above the terminal
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_add_css_class(bar, "term-doing");
    gtk_widget_add_css_class(bar, "apps-cats");          // the font of the lists
    v->doing = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(v->doing), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(v->doing), PANGO_ELLIPSIZE_MIDDLE);   // the package at the end stays seen
    gtk_label_set_width_chars(GTK_LABEL(v->doing), 1);
    gtk_widget_set_hexpand(v->doing, TRUE);
    v->took = gtk_label_new("");
    gtk_box_append(GTK_BOX(bar), v->doing);
    gtk_box_append(GTK_BOX(bar), v->took);
    GtkWidget *body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_vexpand(body, TRUE);
    gtk_box_append(GTK_BOX(body), bar);
    gtk_box_append(GTK_BOX(body), sw);

    gtk_box_append(GTK_BOX(v->root), head);
    gtk_box_append(GTK_BOX(v->root), v->find_row);
    gtk_box_append(GTK_BOX(v->root), body);

    GtkEventController *key = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(key, GTK_PHASE_CAPTURE);
    g_signal_connect(key, "key-pressed", G_CALLBACK(on_key), v);
    gtk_widget_add_controller(v->term, key);
    GtkGesture *rc = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(rc), GDK_BUTTON_SECONDARY);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(rc), GTK_PHASE_CAPTURE);
    g_signal_connect(rc, "pressed", G_CALLBACK(+[](GtkGestureClick *g, int, double x, double y, gpointer p) {
        gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
        menu(static_cast<View *>(p), x, y);
    }), v);
    gtk_widget_add_controller(v->term, GTK_EVENT_CONTROLLER(rc));
    GtkGesture *lc = gtk_gesture_click_new();            // Ctrl + click: the link
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(lc), GDK_BUTTON_PRIMARY);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(lc), GTK_PHASE_CAPTURE);
    g_signal_connect(lc, "pressed", G_CALLBACK(+[](GtkGestureClick *g, int, double x, double y, gpointer p) {
        auto *v = static_cast<View *>(p);
        if (!(gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(g)) & GDK_CONTROL_MASK)) return;
        std::string l = link_at(v, x, y);
        if (l.empty()) return;
        gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
        open_link(v, l);
    }), v);
    gtk_widget_add_controller(v->term, GTK_EVENT_CONTROLLER(lc));
    GtkEventController *wh = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);   // Ctrl + wheel
    gtk_event_controller_set_propagation_phase(wh, GTK_PHASE_CAPTURE);
    g_signal_connect(wh, "scroll", G_CALLBACK(+[](GtkEventControllerScroll *c, double, double dy, gpointer p) -> gboolean {
        if (!(gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(c)) & GDK_CONTROL_MASK)) return FALSE;
        if (dy != 0) zoom(static_cast<View *>(p), dy < 0 ? 1 : -1);
        return TRUE;
    }), v);
    gtk_widget_add_controller(sw, wh);
    GType types[] = {GDK_TYPE_FILE_LIST, G_TYPE_STRING};
    GtkDropTarget *dt = gtk_drop_target_new(G_TYPE_INVALID, static_cast<GdkDragAction>(GDK_ACTION_COPY | GDK_ACTION_MOVE));
    gtk_drop_target_set_gtypes(dt, types, 2);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(dt), GTK_PHASE_CAPTURE);
    g_signal_connect(dt, "motion", G_CALLBACK(+[](GtkDropTarget *, double, double, gpointer) { return GDK_ACTION_COPY; }), nullptr);
    g_signal_connect(dt, "drop", G_CALLBACK(on_drop), v);
    gtk_widget_add_controller(v->term, GTK_EVENT_CONTROLLER(dt));

    g_signal_connect(v->term, "selection-changed", G_CALLBACK(+[](VteTerminal *t, gpointer p) {
        gtk_widget_set_sensitive(static_cast<View *>(p)->copy, vte_terminal_get_has_selection(t));
    }), v);
    g_signal_connect(v->term, "child-exited", G_CALLBACK(+[](VteTerminal *, int, gpointer p) {
        auto *v = static_cast<View *>(p);
        v->gone = true;
        v->pid = 0;
        if (v->in_place) back_to_list(v);
        else close_later(v);
    }), v);
    // shown: the colours of now (the palette may have changed), the folder and the program every second
    g_signal_connect(v->root, "map", G_CALLBACK(+[](GtkWidget *, gpointer p) {
        auto *v = static_cast<View *>(p);
        apply_look(v);
        if (!v->tick)
            v->tick = g_timeout_add(1000, +[](gpointer p) -> gboolean { refresh(static_cast<View *>(p)); return G_SOURCE_CONTINUE; }, v);
    }), v);
    g_signal_connect(v->root, "unmap", G_CALLBACK(+[](GtkWidget *, gpointer p) {
        auto *v = static_cast<View *>(p);
        if (v->tick) g_source_remove(v->tick);
        v->tick = 0;
    }), v);
    g_object_ref_sink(v->term);                          // its handlers are taken off in "destroy", when the box has dropped it
    g_signal_connect(v->root, "destroy", G_CALLBACK(+[](GtkWidget *r, gpointer p) {
        auto *v = static_cast<View *>(p);
        if (v->tick) g_source_remove(v->tick);
        if (v->follow) g_source_remove(v->follow);
        if (v->menu) gtk_widget_unparent(v->menu);
        g_object_set_data(G_OBJECT(r), "term-view", nullptr);
        g_signal_handlers_disconnect_by_data(v->term, v);
        g_object_unref(v->term);                         // the end of the pty: the programs in it get SIGHUP
        delete v;
    }), v);
    g_object_set_data(G_OBJECT(v->root), "focus", v->term);
    panel->set_chat_title(v->fixed_title.empty() ? "❯ Terminal" : "❯ " + v->fixed_title);
    spawn(v, job);
    return v->root;
}

}  // namespace termpane

#endif  // HAVE_VTE
