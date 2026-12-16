// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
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
        /* the title stands above the frame's line (not inside it): the frame is lower, the page starts higher */
        ".gen-card { border: 1px solid alpha(currentColor, 0.18); border-radius: 8px; padding: 2px 14px 6px 14px;"
        "  margin-top: calc(1.3em + 4px); }"
        ".gen-card-title { font-weight: bold; margin-top: calc(-8px - 1.3em); margin-bottom: 10px; margin-left: -10px; }"
        ".gen-note { opacity: 0.6; font-size: 90%; }"
        /* the short description under an option (tip() in main.cc) */
        /* muted by the colour, not by opacity (an opacity layer cut off the top pixel of the letters) */
        /* a whole pixel size: at 85 % the top strokes of E, F, T fell between two pixels and faded away */
        ".opt-help { color: alpha(currentColor, 0.62); font-size: 11px; padding-top: 2px; margin-top: 0; margin-bottom: 6px; }"
        /* under a check box: close to its text (the check box has its own space below) */
        ".opt-help.under-check { margin-top: -10px; }"
        /* a Save / Apply button for a moment after a successful save */
        "button.saved-flash, button.saved-flash:hover { background: @success_color; color: white; }");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(cp);
}

// A Save / Apply button shows for 1.5 s that it saved: green with "✓ Saved", then its own label again. Only after a
// save that worked (an error is said in the status line, the button stays as it is).
inline void flash_saved(GtkWidget *button) {
    if (!button || !GTK_IS_BUTTON(button)) return;
    ensure_css();
    if (!g_object_get_data(G_OBJECT(button), "flash-label"))            // a second click while green: keep the first
        g_object_set_data_full(G_OBJECT(button), "flash-label",
                               g_strdup(gtk_button_get_label(GTK_BUTTON(button)) ? gtk_button_get_label(GTK_BUTTON(button)) : ""),
                               g_free);
    gtk_button_set_label(GTK_BUTTON(button), "✓ Saved");
    gtk_widget_add_css_class(button, "saved-flash");
    guint old = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button), "flash-timer"));
    if (old) g_source_remove(old);
    guint id = g_timeout_add_full(G_PRIORITY_DEFAULT, 1500, [](gpointer b) -> gboolean {
        auto *w = static_cast<GtkWidget *>(b);
        if (const char *l = static_cast<const char *>(g_object_get_data(G_OBJECT(w), "flash-label")))
            gtk_button_set_label(GTK_BUTTON(w), l);
        gtk_widget_remove_css_class(w, "saved-flash");
        g_object_set_data(G_OBJECT(w), "flash-label", nullptr);
        g_object_set_data(G_OBJECT(w), "flash-timer", nullptr);
        return G_SOURCE_REMOVE;
    }, g_object_ref(button), g_object_unref);
    g_object_set_data(G_OBJECT(button), "flash-timer", GUINT_TO_POINTER(id));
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
    gtk_widget_set_margin_top(w, 8);
    gtk_widget_set_margin_bottom(w, 8);
    gtk_widget_set_margin_start(w, 16);
    gtk_widget_set_margin_end(w, 16);
}

} // namespace settingsui
