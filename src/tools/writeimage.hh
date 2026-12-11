// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// writeimage – the "Write image to a USB stick, CD, DVD or Blu-ray" window: a disk image (.iso, .img …) written to a USB stick / memory
// card with dd, or burned to a CD / DVD / BD with xorriso (optional, USE cdr); as root through sudo -A and the
// OpusFM password window. Only removable / USB disks and disc writers are offered, never a disk with a mounted
// system folder (/, /boot, /home …) or swap in use.
#pragma once

#include <gtk/gtk.h>

#include <string>

namespace writeimage {

void open(GtkWindow *parent, const std::string &image);

}  // namespace writeimage
