// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// taskbar – see taskbar.hh.
#include "taskbar.hh"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace taskbar {

namespace {

// the strips: 0 = where the docked player is, 1 = under the buttons (set_low_host)
GtkWidget *g_hosts[2] = {nullptr, nullptr};
GtkWidget *g_fillers[2] = {nullptr, nullptr};          // the empty second half beside a single chip
GtkWidget *&g_host = g_hosts[0];
int g_chip_w = 250;                                     // set_chip_width: the smallest width of a chip

// The chips share the strip equally (one chip: the left half, two: a half each, split in the middle of the window);
// a chip is never narrower than the setting. Inside it the name gets as much as it needs, the bar the rest.
void size_chip(GtkWidget *chip) { gtk_widget_set_size_request(chip, g_chip_w, -1); }

void ensure_css() {
    static bool done = false;
    if (done) return;
    done = true;
    GtkCssProvider *cp = gtk_css_provider_new();
    gtk_css_provider_load_from_string(cp,
        ".task-bar { padding: 3px 4px 0 4px; }"   /* the same edge as the buttons below; 3 px as between them (below: dock_gap) */
        ".task-chip { padding: 4px 12px; }"   /* the theme's button (as the buttons of the bar); main.cc adds their height and font */
        ".task-chip progressbar trough, .task-chip progressbar progress { min-height: 6px; border-radius: 3px; }"
        ".task-chip .task-pct { font-feature-settings: \"tnum\"; opacity: 0.8; }"
        ".task-chip.task-face { padding: 0; }");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(cp);
}

void update_one(int k) {
    GtkWidget *host = g_hosts[k];
    if (!host) return;
    GtkWidget *&filler = g_fillers[k];
    if (!filler) {
        filler = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        g_object_ref_sink(filler);
    }
    int n = 0;
    bool face = false;                                   // a chip with its own face (the docked calculator): whole width
    for (GtkWidget *c = gtk_widget_get_first_child(host); c; c = gtk_widget_get_next_sibling(c))
        if (c != filler) {
            ++n;
            if (gtk_widget_has_css_class(c, "task-face")) face = true;
        }
    bool want = n == 1 && !face && k == 0;              // under the buttons: one sharing = the whole width
    if (want != (gtk_widget_get_parent(filler) == host)) {
        if (want) gtk_box_append(GTK_BOX(host), filler);
        else gtk_box_remove(GTK_BOX(host), filler);
    }
    gtk_widget_set_visible(host, n > 0);
}

void update_visible() {
    update_one(0);
    update_one(1);
}

// The chip of a window (or null).
GtkWidget *chip_of(GtkWindow *win) { return static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(win), "task-chip")); }

void drop_chip(GtkWindow *win) {
    GtkWidget *chip = chip_of(win);
    if (!chip) return;
    g_object_set_data(G_OBJECT(win), "task-chip", nullptr);
    for (GtkWidget *h : g_hosts)
        if (h && gtk_widget_get_parent(chip) == h) gtk_box_remove(GTK_BOX(h), chip);
    update_visible();
}

void follow(GtkWidget *chip, GtkWidget *bar) {
    auto *mini = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(chip), "mini"));
    auto *pct = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(chip), "pct"));
    double f = gtk_progress_bar_get_fraction(GTK_PROGRESS_BAR(bar));
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(mini), f);
    char t[16];
    if (f > 0) std::snprintf(t, sizeof t, "%d %%", static_cast<int>(std::floor(f * 100)));
    else std::snprintf(t, sizeof t, "…");
    gtk_label_set_text(GTK_LABEL(pct), t);
}

}  // namespace

void set_host(GtkWidget *box) {
    ensure_css();
    g_host = box;
    gtk_widget_add_css_class(box, "task-bar");
    gtk_box_set_spacing(GTK_BOX(box), 6);
    gtk_box_set_homogeneous(GTK_BOX(box), TRUE);          // equal parts
    update_visible();
}

void set_low_host(GtkWidget *box) {
    ensure_css();
    g_hosts[1] = box;
    gtk_widget_add_css_class(box, "task-bar");
    gtk_box_set_spacing(GTK_BOX(box), 6);
    gtk_box_set_homogeneous(GTK_BOX(box), TRUE);
    update_visible();
}

bool available() { return g_host != nullptr; }

void restore(GtkWindow *win) {
    if (!win || !chip_of(win)) return;
    drop_chip(win);
    if (g_object_get_data(G_OBJECT(win), "task-modal")) gtk_window_set_modal(win, TRUE);
    gtk_widget_set_visible(GTK_WIDGET(win), TRUE);
    gtk_window_present(win);
}

void minimise(GtkWindow *win, const std::string &title, GtkWidget *bar) {
    if (!g_host || !win || chip_of(win)) return;
    using Face = GtkWidget *(*)(GtkWindow *);
    auto face = reinterpret_cast<Face>(g_object_get_data(G_OBJECT(win), "task-face"));
    if (face && g_object_get_data(G_OBJECT(win), "task-plain")) {   // a face that is a chip like the others
        GtkWidget *chip = face(win);
        gtk_widget_add_css_class(chip, "task-chip");
        gtk_widget_set_focusable(chip, FALSE);
        gtk_widget_set_hexpand(chip, TRUE);
        size_chip(chip);
        g_object_set_data(G_OBJECT(win), "task-chip", chip);
        if (!g_object_get_data(G_OBJECT(win), "task-watch")) {
            g_object_set_data(G_OBJECT(win), "task-watch", GINT_TO_POINTER(1));
            g_signal_connect(win, "destroy", G_CALLBACK(+[](GtkWidget *w, gpointer) { drop_chip(GTK_WINDOW(w)); }), nullptr);
        }
        g_object_set_data(G_OBJECT(win), "task-modal", GINT_TO_POINTER(gtk_window_get_modal(win) ? 1 : 0));
        gtk_window_set_modal(win, FALSE);
        int k = g_object_get_data(G_OBJECT(win), "task-low") && g_hosts[1] ? 1 : 0;
        if (g_fillers[k] && gtk_widget_get_parent(g_fillers[k]) == g_hosts[k]) gtk_box_remove(GTK_BOX(g_hosts[k]), g_fillers[k]);
        gtk_box_append(GTK_BOX(g_hosts[k]), chip);
        update_visible();
        gtk_widget_set_visible(GTK_WIDGET(win), FALSE);
        return;
    }
    // a window with its own face (the calculator: a display and keys to go on counting) gets a row, not one button:
    // only its name brings the window back
    GtkWidget *chip = face ? gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6) : gtk_button_new();
    gtk_widget_add_css_class(chip, "task-chip");
    if (face) gtk_widget_add_css_class(chip, "task-face");
    gtk_widget_set_focusable(chip, FALSE);
    gtk_widget_set_tooltip_text(chip, (title + "\nClick: show the window again").c_str());
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *name = gtk_label_new(title.c_str());
    gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_MIDDLE);
    // the name first: as much of it as fits (up to 34 letters); the bar takes the rest of the chip, at least 40 px.
    // The chip keeps one width, so a short name gets a long bar.
    gtk_label_set_xalign(GTK_LABEL(name), 0.0f);
    gtk_label_set_max_width_chars(GTK_LABEL(name), 200);  // the whole name when there is room (ellipsized when not)
    g_object_set_data(G_OBJECT(chip), "name", name);
    gtk_widget_set_hexpand(chip, TRUE);
    size_chip(chip);
    GtkWidget *mini = gtk_progress_bar_new();
    gtk_widget_set_size_request(mini, 40, -1);
    gtk_widget_set_hexpand(mini, TRUE);
    gtk_widget_set_valign(mini, GTK_ALIGN_CENTER);
    GtkWidget *pct = gtk_label_new("…");
    gtk_widget_add_css_class(pct, "task-pct");
    gtk_label_set_width_chars(GTK_LABEL(pct), 5);
    gtk_label_set_xalign(GTK_LABEL(pct), 1.0f);
    if (face) {                                          // the face is the whole chip, with its own way back
        GtkWidget *f = face(win);
        gtk_widget_set_hexpand(f, TRUE);
        gtk_box_append(GTK_BOX(chip), f);
        g_object_unref(g_object_ref_sink(box));
        g_object_unref(g_object_ref_sink(name));
    } else {
        gtk_box_append(GTK_BOX(box), name);
        gtk_box_append(GTK_BOX(box), mini);
        gtk_box_append(GTK_BOX(box), pct);
        gtk_button_set_child(GTK_BUTTON(chip), box);
    }
    g_object_set_data(G_OBJECT(chip), "mini", mini);
    g_object_set_data(G_OBJECT(chip), "pct", pct);
    if (bar) {
        follow(chip, bar);
        // disconnected by itself when the chip goes away
        g_signal_connect_object(bar, "notify::fraction", G_CALLBACK(+[](GObject *b, GParamSpec *, gpointer c) {
            follow(GTK_WIDGET(c), GTK_WIDGET(b));
        }), chip, G_CONNECT_DEFAULT);
    }
    if (!face) g_signal_connect(chip, "clicked", G_CALLBACK(+[](GtkButton *, gpointer w) { restore(GTK_WINDOW(w)); }), win);
    g_object_set_data(G_OBJECT(win), "task-chip", chip);
    if (!g_object_get_data(G_OBJECT(win), "task-watch")) {   // the window ends (the job is done): its chip too
        g_object_set_data(G_OBJECT(win), "task-watch", GINT_TO_POINTER(1));
        g_signal_connect(win, "destroy", G_CALLBACK(+[](GtkWidget *w, gpointer) { drop_chip(GTK_WINDOW(w)); }), nullptr);
    }
    // a hidden modal window must not keep the main window blocked
    g_object_set_data(G_OBJECT(win), "task-modal", GINT_TO_POINTER(gtk_window_get_modal(win) ? 1 : 0));
    gtk_window_set_modal(win, FALSE);
    int k = g_object_get_data(G_OBJECT(win), "task-low") && g_hosts[1] ? 1 : 0;
    if (g_fillers[k] && gtk_widget_get_parent(g_fillers[k]) == g_hosts[k]) gtk_box_remove(GTK_BOX(g_hosts[k]), g_fillers[k]);
    gtk_box_append(GTK_BOX(g_hosts[k]), chip);
    update_visible();
    gtk_widget_set_visible(GTK_WIDGET(win), FALSE);
}

void set_title(GtkWindow *win, const std::string &title) {
    if (!win || title.empty()) return;
    g_object_set_data_full(G_OBJECT(win), "task-title", g_strdup(title.c_str()), g_free);
    if (GtkWidget *chip = chip_of(win)) {
        if (auto *name = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(chip), "name")))
            gtk_label_set_text(GTK_LABEL(name), title.c_str());
        gtk_widget_set_tooltip_text(chip, (title + "\nClick: show the window again").c_str());
    }
}

void set_chip_width(int px) {
    g_chip_w = px > 0 ? std::clamp(px, 150, 900) : 250;
    for (int k = 0; k < 2; ++k)
        if (g_hosts[k])
            for (GtkWidget *c = gtk_widget_get_first_child(g_hosts[k]); c; c = gtk_widget_get_next_sibling(c))
                if (c != g_fillers[k]) size_chip(c);
}

GtkWidget *button(GtkWindow *win, const std::string &title, GtkWidget *bar) {
    if (!g_host) return nullptr;
    GtkWidget *b = gtk_button_new_with_label("Minimize");
    gtk_widget_set_tooltip_text(b, "Into the strip of the main window; it keeps running, a click there brings it back");
    auto *t = new std::string(title);
    g_object_set_data(G_OBJECT(b), "task-bar-widget", bar);
    g_signal_connect_data(b, "clicked", G_CALLBACK(+[](GtkButton *btn, gpointer p) {
        GtkRoot *root = gtk_widget_get_root(GTK_WIDGET(btn));
        if (!root || !GTK_IS_WINDOW(root)) return;
        auto *later = static_cast<const char *>(g_object_get_data(G_OBJECT(root), "task-title"));   // set_title
        minimise(GTK_WINDOW(root), later ? std::string(later) : *static_cast<std::string *>(p),
                 static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(btn), "task-bar-widget")));
    }), t, [](gpointer p, GClosure *) { delete static_cast<std::string *>(p); }, G_CONNECT_DEFAULT);
    (void)win;
    return b;
}

}  // namespace taskbar
