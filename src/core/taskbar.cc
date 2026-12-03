// taskbar – see taskbar.hh.
#include "taskbar.hh"

#include <cmath>
#include <cstdio>

namespace taskbar {

namespace {

GtkWidget *g_host = nullptr;

void ensure_css() {
    static bool done = false;
    if (done) return;
    done = true;
    GtkCssProvider *cp = gtk_css_provider_new();
    gtk_css_provider_load_from_string(cp,
        ".task-bar { padding: 3px 6px; }"
        ".task-chip { padding: 2px 10px; min-height: 0; }"
        ".task-chip progressbar trough, .task-chip progressbar progress { min-height: 6px; border-radius: 3px; }"
        ".task-chip .task-pct { font-feature-settings: \"tnum\"; opacity: 0.8; }");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(cp);
}

void update_visible() {
    if (g_host) gtk_widget_set_visible(g_host, gtk_widget_get_first_child(g_host) != nullptr);
}

// The chip of a window (or null).
GtkWidget *chip_of(GtkWindow *win) { return static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(win), "task-chip")); }

void drop_chip(GtkWindow *win) {
    GtkWidget *chip = chip_of(win);
    if (!chip) return;
    g_object_set_data(G_OBJECT(win), "task-chip", nullptr);
    if (g_host && gtk_widget_get_parent(chip) == g_host) gtk_box_remove(GTK_BOX(g_host), chip);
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
    GtkWidget *chip = gtk_button_new();
    gtk_widget_add_css_class(chip, "task-chip");
    gtk_widget_set_focusable(chip, FALSE);
    gtk_widget_set_tooltip_text(chip, (title + "\nClick: show the window again").c_str());
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *name = gtk_label_new(title.c_str());
    gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_max_width_chars(GTK_LABEL(name), 28);
    g_object_set_data(G_OBJECT(chip), "name", name);
    GtkWidget *mini = gtk_progress_bar_new();
    gtk_widget_set_size_request(mini, 70, -1);
    gtk_widget_set_valign(mini, GTK_ALIGN_CENTER);
    GtkWidget *pct = gtk_label_new("…");
    gtk_widget_add_css_class(pct, "task-pct");
    gtk_label_set_width_chars(GTK_LABEL(pct), 5);
    gtk_label_set_xalign(GTK_LABEL(pct), 1.0f);
    gtk_box_append(GTK_BOX(box), name);
    gtk_box_append(GTK_BOX(box), mini);
    gtk_box_append(GTK_BOX(box), pct);
    gtk_button_set_child(GTK_BUTTON(chip), box);
    g_object_set_data(G_OBJECT(chip), "mini", mini);
    g_object_set_data(G_OBJECT(chip), "pct", pct);
    if (bar) {
        follow(chip, bar);
        // disconnected by itself when the chip goes away
        g_signal_connect_object(bar, "notify::fraction", G_CALLBACK(+[](GObject *b, GParamSpec *, gpointer c) {
            follow(GTK_WIDGET(c), GTK_WIDGET(b));
        }), chip, G_CONNECT_DEFAULT);
    }
    g_signal_connect(chip, "clicked", G_CALLBACK(+[](GtkButton *, gpointer w) { restore(GTK_WINDOW(w)); }), win);
    g_object_set_data(G_OBJECT(win), "task-chip", chip);
    if (!g_object_get_data(G_OBJECT(win), "task-watch")) {   // the window ends (the job is done): its chip too
        g_object_set_data(G_OBJECT(win), "task-watch", GINT_TO_POINTER(1));
        g_signal_connect(win, "destroy", G_CALLBACK(+[](GtkWidget *w, gpointer) { drop_chip(GTK_WINDOW(w)); }), nullptr);
    }
    // a hidden modal window must not keep the main window blocked
    g_object_set_data(G_OBJECT(win), "task-modal", GINT_TO_POINTER(gtk_window_get_modal(win) ? 1 : 0));
    gtk_window_set_modal(win, FALSE);
    gtk_box_append(GTK_BOX(g_host), chip);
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
