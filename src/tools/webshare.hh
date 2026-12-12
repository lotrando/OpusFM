// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// webshare – the function share_web: the folder of the lister over the web (HTTP), from OpusFM itself (libsoup).
// A window shows the address (copy, open, QR code for a phone) and stops the sharing when it is closed. Read only,
// only that folder and what is under it; by default for this computer only (a QEMU guest reaches it as 10.0.2.2),
// the local network when switched on. The page: icons by type, picture thumbnails, sorting by the column titles,
// a filter field, light / dark like the system.
#pragma once

#include <gtk/gtk.h>

#include <string>

namespace webshare {

// port: 1024–65535 (0 = 8000); lan: the local network too (otherwise this computer only); accent: the colour of
// the page's highlights (a CSS colour, "" = OpusFM's green)
void open(GtkWindow *parent, const std::string &folder, int port, bool lan, const std::string &accent);

}  // namespace webshare
