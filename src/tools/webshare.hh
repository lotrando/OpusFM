// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// webshare – the function share_web: the folder of the lister over the web (HTTP), from OpusFM itself (libsoup).
// Several folders can be shared at once, each on its own port and with its own window: the addresses (copy each,
// open, a QR code for a phone), how much is shared, an automatic stop; Minimize puts it into the strip of the main
// window as a chip (the folder, the address, how long it runs, the time left). Read only, only that folder and what is
// under it, hidden files left out; by default for this computer only (a QEMU guest reaches it as 10.0.2.2), the local
// network when switched on. The page: Tabler icons in the colours of OpusFM's file types, picture thumbnails, sorting
// by the column titles, a filter, light / dark / like the system; it follows OpusFM's colours while it is open.
#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>

namespace webshare {

// port: the first one tried (1024–65535, 0 = 8000; a taken one: the next free); lan: the local network too.
// The same folder shared already: its window comes back.
void open(GtkWindow *parent, const std::string &folder, int port, bool lan);

// Where the page takes OpusFM's colours from: the accent (a CSS colour), the colour of an entry (its file type rule;
// "" = none), and a number that changes whenever these change (the page asks for it every few seconds).
void set_colours(std::function<std::string()> accent, std::function<std::string(const std::string &path)> colour,
                 std::function<unsigned()> generation);

}  // namespace webshare
