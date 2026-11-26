// settingsui – one look for all pages of the Settings window (General, Buttons, File types, Disks and media, About):
//   * every section is a framed card with a bold title,
//   * the captions of the form rows are right-aligned in their own column,
//   * notes are small and dim,
//   * every page has the same margin.
#pragma once

#include <gtk/gtk.h>

namespace settingsui {

inline void ensure_css() {
    static bool done = false;
    if (done) return;
    done = true;
    GtkCssProvider *cp = gtk_css_provider_new();
    gtk_css_provider_load_from_string(cp,
        ".gen-card { border: 1px solid alpha(currentColor, 0.18); border-radius: 8px; padding: 10px 14px 12px 14px; }"
        ".gen-card-title { font-weight: bold; margin-bottom: 4px; }"
        ".gen-note { opacity: 0.6; font-size: 90%; }");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(cp);
}

// A card with a title; `child` (may be null) goes below the title. Returns the card (a vertical box: more can be
// appended to it).
inline GtkWidget *card(const char *title, GtkWidget *child = nullptr) {
    ensure_css();
    GtkWidget *c = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_add_css_class(c, "gen-card");
    GtkWidget *h = gtk_label_new(title);
    gtk_label_set_xalign(GTK_LABEL(h), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(h), TRUE);
    gtk_widget_add_css_class(h, "gen-card-title");
    gtk_box_append(GTK_BOX(c), h);
    if (child) gtk_box_append(GTK_BOX(c), child);
    return c;
}

// A caption of a form row (right-aligned, so all controls start at the same place).
inline GtkWidget *caption(const char *text) {
    GtkWidget *l = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(l), 1.0f);
    gtk_widget_set_halign(l, GTK_ALIGN_FILL);
    gtk_widget_set_valign(l, GTK_ALIGN_CENTER);
    return l;
}

// A small dim note.
inline void note(GtkWidget *label) {
    ensure_css();
    gtk_widget_remove_css_class(label, "dim-label");
    gtk_widget_add_css_class(label, "gen-note");
}

// The same margin around every page.
inline void page_margin(GtkWidget *w) {
    gtk_widget_set_margin_top(w, 16);
    gtk_widget_set_margin_bottom(w, 16);
    gtk_widget_set_margin_start(w, 16);
    gtk_widget_set_margin_end(w, 16);
}

} // namespace settingsui
