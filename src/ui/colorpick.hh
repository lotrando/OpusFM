// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// colorpick – OpusFM's own colour button, in place of GTK's colour dialog (which needs scrolling and a second window
// to reach a colour of your own). A click opens a small box right under the button: the colours of the palette in
// use (each lighter / as is / darker), the colours used last, the colour code (#4f5c64, 79,92,100, rgba(…)) and
// R / G / B sliders. Every change shows at once; a click beside the box closes it, Esc gives the old colour back.
#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>

namespace colorpick {

GtkWidget *button_new();
void set_rgba(GtkWidget *button, const GdkRGBA *c);          // from the program: no "changed" call
const GdkRGBA *get_rgba(GtkWidget *button);
std::string css(GtkWidget *button);                          // the colour as gdk_rgba_to_string writes it
// called for every change the user makes (live, also while a slider moves)
void on_changed(GtkWidget *button, std::function<void(GtkWidget *)> f);

// where the name of the palette in use comes from (Settings → Look → Palette; "" = none)
void set_palette_source(std::function<std::string()> f);

// empties the "Recently used" colours of the box (Settings → Look → Colors); false: the file could not be removed
bool clear_recent();

}  // namespace colorpick
