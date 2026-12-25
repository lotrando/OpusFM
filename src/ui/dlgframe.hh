// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// dlgframe – one look for all OpusFM dialogs ("variant B"):
//   * a title bar of our own: the title on the left, a ✕ button on the right (the ✕ closes the window the same way as
//     Esc / the window manager would, i.e. it emits "close-request");
//   * the content;
//   * a row of buttons at the bottom right: Cancel (or Close) first, the main action last.
// The title bar is drawn by GTK itself, so it is there on tiling compositors (Hyprland) too; on Hyprland it is inside
// the window (no frame of GTK: see header()).
#pragma once

#include <gtk/gtk.h>

namespace dlgframe {

inline void ensure_css() {
    static bool done = false;
    if (done) return;
    done = true;
    GtkCssProvider *cp = gtk_css_provider_new();
    gtk_css_provider_load_from_string(cp,
        "headerbar.dlg-header { min-height: 36px; padding: 0 4px 0 12px; }"
        ".dlg-title { font-weight: bold; }"
        ".dlg-buttons { margin: 6px 14px 14px 14px; }"
        ".dlg-buttons > button { min-width: 88px; }");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(cp);
}

inline bool on_hyprland() { return g_getenv("HYPRLAND_INSTANCE_SIGNATURE") != nullptr; }

// What the caller put into the window (on Hyprland the window's child is a box with our title bar above it).
inline GtkWidget *content(GtkWindow *win) {
    if (auto *c = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(win), "dlgframe-content"))) return c;
    return gtk_window_get_child(win);
}

// Sets the window title and puts our title bar on the window. Call it before the window is shown.
inline void header(GtkWindow *win, const char *title) {
    ensure_css();
    gtk_window_set_title(win, title);
    GtkWidget *hb = gtk_header_bar_new();
    gtk_widget_add_css_class(hb, "dlg-header");
    gtk_header_bar_set_show_title_buttons(GTK_HEADER_BAR(hb), FALSE);
    gtk_header_bar_set_title_widget(GTK_HEADER_BAR(hb), gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0));   // no centred title
    GtkWidget *tl = gtk_label_new(title);
    gtk_widget_add_css_class(tl, "dlg-title");
    gtk_label_set_ellipsize(GTK_LABEL(tl), PANGO_ELLIPSIZE_END);
    gtk_label_set_xalign(GTK_LABEL(tl), 0.0f);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(hb), tl);
    GtkWidget *x = gtk_button_new_from_icon_name("window-close-symbolic");
    gtk_widget_add_css_class(x, "flat");
    gtk_widget_add_css_class(x, "circular");
    gtk_widget_set_focusable(x, FALSE);
    gtk_widget_set_tooltip_text(x, "Close (Esc)");
    gtk_widget_set_valign(x, GTK_ALIGN_CENTER);
    g_signal_connect_swapped(x, "clicked", G_CALLBACK(gtk_window_close), win);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(hb), x);
    if (on_hyprland()) {
        // Hyprland: no frame of GTK, our title bar inside the window, above what the caller puts there. With GTK's
        // frame the window first tells a size 12-20 px bigger (the room of its shadow and resize border); Hyprland keeps
        // that size and gives it back while the window is dragged: a grey gap with a shadow on the left and at the
        // bottom (the copy window, the calculator). Hyprland draws its own border, corners and shadow.
        gtk_window_set_decorated(win, FALSE);
        g_object_set_data_full(G_OBJECT(win), "dlgframe-hb", g_object_ref_sink(hb), g_object_unref);
        g_signal_connect(win, "notify::child", G_CALLBACK(+[](GtkWindow *w, GParamSpec *, gpointer) {
            GtkWidget *c = gtk_window_get_child(w);
            if (!c || g_object_get_data(G_OBJECT(c), "dlgframe-wrap")) return;
            auto *bar = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(w), "dlgframe-hb"));
            g_object_ref(c);
            gtk_window_set_child(w, nullptr);
            if (GtkWidget *old = gtk_widget_get_parent(bar)) gtk_box_remove(GTK_BOX(old), bar);
            GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
            g_object_set_data(G_OBJECT(box), "dlgframe-wrap", GINT_TO_POINTER(1));
            gtk_box_append(GTK_BOX(box), bar);
            // the content takes all the room under the title bar: a box gives a child that does not expand only its
            // minimum height (a scrolled window: one line high, the Markdown viewer showed only its first line)
            gtk_widget_set_vexpand(c, TRUE);
            gtk_box_append(GTK_BOX(box), c);
            g_object_set_data(G_OBJECT(w), "dlgframe-content", c);
            gtk_window_set_child(w, box);
            g_object_unref(c);
        }), nullptr);
    } else {
        gtk_window_set_titlebar(win, hb);
    }
    g_object_set_data(G_OBJECT(win), "dlgframe-title", tl);
    // Esc closes the dialog like ✕ (Rename, New folder, New file, New archive …). Bubble phase: a dialog that
    // handles Esc itself (a popover, a field that clears first) gets it before; a window that must not close on a
    // stray Esc (a running copy: closing = Cancel) sets "dlgframe-no-esc".
    GtkEventController *k = gtk_event_controller_key_new();
    g_signal_connect(k, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *c, guint kv, guint, GdkModifierType st,
                                                      gpointer) -> gboolean {
        if (kv != GDK_KEY_Escape || (st & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SHIFT_MASK))) return FALSE;
        GtkWidget *w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(c));
        if (g_object_get_data(G_OBJECT(w), "dlgframe-no-esc")) return FALSE;
        gtk_window_close(GTK_WINDOW(w));
        return TRUE;
    }), nullptr);
    gtk_widget_add_controller(GTK_WIDGET(win), k);
}

// Changes the title later (window title and the label in our title bar).
inline void set_title(GtkWindow *win, const char *title) {
    gtk_window_set_title(win, title);
    if (auto *tl = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(win), "dlgframe-title")))
        gtk_label_set_text(GTK_LABEL(tl), title);
}

// The row for the buttons at the bottom right. Append Cancel first and the main action last.
inline GtkWidget *button_row() {
    ensure_css();
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_add_css_class(row, "dlg-buttons");
    gtk_widget_set_halign(row, GTK_ALIGN_END);
    gtk_widget_set_valign(row, GTK_ALIGN_END);
    // A window a little taller than its content (the compositor's doing): the buttons stay at its bottom. Where something
    // above them takes the room (a list, a text), they leave it to that.
    g_signal_connect(row, "map", G_CALLBACK(+[](GtkWidget *w, gpointer) {
        GtkWidget *box = gtk_widget_get_parent(w);
        for (GtkWidget *c = box ? gtk_widget_get_first_child(box) : nullptr; c; c = gtk_widget_get_next_sibling(c))
            if (c != w && gtk_widget_compute_expand(c, GTK_ORIENTATION_VERTICAL)) return;
        gtk_widget_set_vexpand(w, TRUE);
    }), nullptr);
    return row;
}

// Puts `content` above a button row with a single "Close" button (for windows that have nothing else to confirm).
inline GtkWidget *with_close_row(GtkWidget *content, GtkWindow *win) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_vexpand(content, TRUE);
    gtk_box_append(GTK_BOX(box), content);
    GtkWidget *row = button_row();
    GtkWidget *b = gtk_button_new_with_label("Close");
    g_signal_connect_swapped(b, "clicked", G_CALLBACK(gtk_window_close), win);
    gtk_box_append(GTK_BOX(row), b);
    gtk_box_append(GTK_BOX(box), row);
    return box;
}

} // namespace dlgframe
