// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// closebtn – a "Close" button row at the bottom of a window (windows without title bar, e.g. on tiling compositors,
// otherwise have no visible way to be closed except Esc). Nothing is covered: the content sits above the row.
#pragma once

#include <gtk/gtk.h>

// Puts `content` above a row with a Close button and returns the box; the caller puts it into the window.
inline GtkWidget *close_button_overlay(GtkWidget *content, GtkWindow *win) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_vexpand(content, TRUE);
    gtk_box_append(GTK_BOX(box), content);
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    for (auto set : {gtk_widget_set_margin_top, gtk_widget_set_margin_bottom, gtk_widget_set_margin_start, gtk_widget_set_margin_end})
        set(row, 6);
    gtk_widget_set_halign(row, GTK_ALIGN_END);
    GtkWidget *b = gtk_button_new_with_label("Close");
    gtk_widget_set_focusable(b, FALSE);
    gtk_widget_set_tooltip_text(b, "Close (Esc)");
    g_signal_connect_swapped(b, "clicked", G_CALLBACK(gtk_window_close), win);
    gtk_box_append(GTK_BOX(row), b);
    gtk_box_append(GTK_BOX(box), row);
    return box;
}
