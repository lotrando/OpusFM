// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// playercolors – the music player's own window in the colours of the desktop, whatever it is: GTK's colours
// (~/.config/gtk-4.0/gtk.css: matugen, KDE …), on a tiling desktop the palette of Waybar or pywal, the accent of the
// portal (GNOME, KDE); what is not found comes from the GTK theme. A change of the palette shows at once.
#pragma once

namespace playercolors {

void set_system(bool on);   // Settings → Player: false = the colours of OpusFM; shows at once
void use();     // before a player opens: reads the colours (the style class "player-win"), then watches them

}  // namespace playercolors
