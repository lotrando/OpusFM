// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// imageview – built-in image viewer (F3 on pictures). Uses gdk-pixbuf, so it opens whatever the
// installed loaders know (JPEG, PNG, GIF incl. animations, BMP, TIFF, ICO, WebP / SVG / AVIF with their modules).
// Left / Right: previous / next picture of the same directory, mouse wheel: zoom (or previous / next picture,
// see set_wheel_browse; Ctrl + wheel zooms then), + / - and the buttons: zoom, drag: move,
// 0 = fit, 1 = 100 %, R / L = rotate, F = full screen, Esc = close.
#pragma once

#include <gtk/gtk.h>

#include <string>

namespace imageview {

// Opens `path` and lets the user browse the other pictures of its directory.
void open(GtkWindow *parent, const std::string &path);

// true: the mouse wheel goes to the previous / next picture and Ctrl + wheel zooms; false (default): the wheel zooms.
void set_wheel_browse(bool on);

}  // namespace imageview
