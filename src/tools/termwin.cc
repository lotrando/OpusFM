// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "termwin.hh"
#include "dlgframe.hh"

#include "debuglog.hh"

#include <algorithm>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace termwin {

namespace {

// ---- external terminal emulator ----

std::string find_terminal() {
    std::vector<std::string> candidates;
    if (const char *t = g_getenv("TERMINAL")) if (*t) candidates.push_back(t);
    for (const char *t : {"x-terminal-emulator", "konsole", "gnome-terminal", "xfce4-terminal", "mate-terminal",
                          "alacritty", "kitty", "foot", "wezterm", "lxterminal", "xterm"})
        candidates.push_back(t);
    for (const auto &c : candidates)
        if (gchar *path = g_find_program_in_path(c.c_str())) { g_free(path); return c; }
    return "";
}

void spawn_external(const std::string &workdir, const std::vector<std::string> &argv, bool keep_open) {
    std::vector<std::string> candidates;
    if (const char *t = g_getenv("TERMINAL")) if (*t) candidates.push_back(t);
    for (const char *t : {"x-terminal-emulator", "konsole", "gnome-terminal", "xfce4-terminal", "mate-terminal",
                          "alacritty", "kitty", "foot", "wezterm", "lxterminal", "xterm"})
        candidates.push_back(t);
    std::string term;
    for (const auto &c : candidates) {
        gchar *path = g_find_program_in_path(c.c_str());
        if (path) { term = c; g_free(path); break; }
    }
    if (term.empty()) { dlog("terminal: no terminal emulator found"); return; }
    gchar *base = g_path_get_basename(term.c_str());
    std::string name = base;
    g_free(base);

    std::vector<std::string> args = {term};
    if (name == "gnome-terminal" || name == "mate-terminal" || name == "xfce4-terminal")
        args.push_back("--working-directory=" + workdir);
    else if (name == "konsole") { args.push_back("--workdir"); args.push_back(workdir); }
    else if (name == "alacritty") { args.push_back("--class=opusfm-terminal"); args.push_back("--working-directory=" + workdir); }
    else if (name == "kitty") { args.push_back("--class=opusfm-terminal"); args.push_back("--directory=" + workdir); }
    else if (name == "foot") { args.push_back("--app-id=opusfm-terminal"); args.push_back("-D"); args.push_back(workdir); }
    else if (name == "wezterm") { args.push_back("start"); args.push_back("--cwd"); args.push_back(workdir); }

    if (!argv.empty()) {
        std::string line;
        for (const auto &a : argv) {
            gchar *q = g_shell_quote(a.c_str());
            line += (line.empty() ? "" : " ") + std::string(q);
            g_free(q);
        }
        if (keep_open) line += "; echo; printf '[finished - press Enter to close] '; read _x";
        if (name == "gnome-terminal") args.push_back("--");
        else if (name == "xfce4-terminal" || name == "mate-terminal") args.push_back("-x");
        else if (name == "wezterm") { /* "start --cwd dir" takes the program directly */ }
        else if (name != "kitty" && name != "foot") args.push_back("-e");
        args.push_back("sh");
        args.push_back("-c");
        args.push_back(line);
    }
    std::vector<char *> av;
    for (auto &a : args) av.push_back(const_cast<char *>(a.c_str()));
    av.push_back(nullptr);
    GError *err = nullptr;
    if (!g_spawn_async(workdir.c_str(), av.data(), nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, &err)) {
        dlog("terminal: cannot start %s: %s", term.c_str(), err ? err->message : "?");
        if (err) g_error_free(err);
    }
}

}  // namespace

std::string command_template() {
    std::string term = find_terminal();
    if (term.empty()) return "";
    gchar *base = g_path_get_basename(term.c_str());
    std::string name = base;
    g_free(base);
    gchar *q = g_shell_quote(term.c_str());
    std::string t = q;
    g_free(q);
    if (name == "gnome-terminal") return t + " -- %s";
    if (name == "xfce4-terminal" || name == "mate-terminal") return t + " -x %s";
    if (name == "wezterm") return t + " start %s";
    // the same class / app-id as Terminal Here: the window rules of the compositor apply to these windows too
    if (name == "kitty") return t + " --class=opusfm-terminal %s";
    if (name == "foot") return t + " --app-id=opusfm-terminal %s";
    if (name == "alacritty") return t + " --class=opusfm-terminal -e %s";
    return t + " -e %s";
}

static Opener g_opener;
void set_embedded(Opener fn) { g_opener = std::move(fn); }
bool embedded() { return static_cast<bool>(g_opener); }

void open(GtkWindow *, const std::string &workdir_in, const std::vector<std::string> &argv,
          const std::string &title, bool keep_open) {
    std::string workdir = workdir_in.empty() ? g_get_home_dir() : workdir_in;
    if (g_opener && g_opener(workdir, argv, title, keep_open)) return;
    spawn_external(workdir, argv, keep_open);
}

// ---- ask_text ----

namespace {

struct Ask {
    GtkWidget *win = nullptr, *entry = nullptr;
    std::function<void(const std::string &)> done;
};

void ask_ok(GtkWidget *, gpointer p) {
    auto *a = static_cast<Ask *>(p);
    std::string text = gtk_editable_get_text(GTK_EDITABLE(a->entry));
    auto done = std::move(a->done);
    gtk_window_destroy(GTK_WINDOW(a->win));         // frees a
    if (done && !text.empty()) done(text);
}

void ask_cancel(GtkWidget *, gpointer p) { gtk_window_destroy(GTK_WINDOW(static_cast<Ask *>(p)->win)); }

gboolean ask_key(GtkEventControllerKey *, guint kv, guint, GdkModifierType, gpointer p) {
    if (kv != GDK_KEY_Escape) return FALSE;
    gtk_window_destroy(GTK_WINDOW(static_cast<Ask *>(p)->win));
    return TRUE;
}

void ask_destroy(GtkWidget *, gpointer p) { delete static_cast<Ask *>(p); }

}  // namespace

void ask_text(GtkWindow *parent, const std::string &title, const std::string &prompt, const std::string &initial,
              std::function<void(const std::string &)> done) {
    auto *a = new Ask;
    a->done = std::move(done);
    a->win = gtk_window_new();
    dlgframe::header(GTK_WINDOW(a->win), title.c_str());
    gtk_window_set_modal(GTK_WINDOW(a->win), TRUE);
    if (parent) gtk_window_set_transient_for(GTK_WINDOW(a->win), parent);
    gtk_window_set_default_size(GTK_WINDOW(a->win), 520, -1);

    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 6);
    gtk_widget_set_margin_start(box, 14);
    gtk_widget_set_margin_end(box, 14);
    GtkWidget *label = gtk_label_new(prompt.c_str());
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    a->entry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(a->entry), initial.c_str());
    gtk_editable_set_position(GTK_EDITABLE(a->entry), -1);
    GtkWidget *row = dlgframe::button_row();
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    GtkWidget *ok = gtk_button_new_with_label("OK");
    gtk_widget_add_css_class(ok, "suggested-action");
    gtk_box_append(GTK_BOX(row), cancel);
    gtk_box_append(GTK_BOX(row), ok);
    gtk_box_append(GTK_BOX(box), label);
    gtk_box_append(GTK_BOX(box), a->entry);
    gtk_box_append(GTK_BOX(outer), box);
    gtk_box_append(GTK_BOX(outer), row);
    gtk_window_set_child(GTK_WINDOW(a->win), outer);

    g_signal_connect(ok, "clicked", G_CALLBACK(ask_ok), a);
    g_signal_connect(a->entry, "activate", G_CALLBACK(ask_ok), a);
    g_signal_connect(cancel, "clicked", G_CALLBACK(ask_cancel), a);
    GtkEventController *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(ask_key), a);
    gtk_widget_add_controller(a->win, keys);
    g_signal_connect(a->win, "destroy", G_CALLBACK(ask_destroy), a);
    gtk_window_present(GTK_WINDOW(a->win));
    gtk_widget_grab_focus(a->entry);
}

}  // namespace termwin
