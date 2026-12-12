// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// calc – a small calculator window: the normal keys (+ − × ÷ % ±) and a scientific panel (sin, cos, tan and their
// inverses, ln, log, √, powers, n!, π, e, brackets; degrees / radians). The result shows while typing; Enter or "="
// takes it, Esc clears (and closes when it is empty). The keyboard works as well as the buttons; "," and "." both
// mean the decimal point.
#pragma once

#include <gtk/gtk.h>

#include <string>
#include <utility>
#include <vector>

namespace calc {

void open(GtkWindow *parent);

// The display in the digital font DSEG (Settings → Look → Fonts; media-fonts/dseg, USE flag dseg) or the system's.
void set_digital(bool on);
// The colour of the digital display: "" / "green", "yellow", "red", "blue" (the next calculator window).
void set_lcd(const std::string &color);
// The display: simple (like a pocket calculator: the number typed or the result big, the expression small above it)
// or detailed (the whole expression, the result while typing). The switch in the calculator's head calls `saver`.
void set_detailed(bool on, void (*saver)(bool));
// Docked (in the strip of the main window, across its width, like the docked player) or a window of its own: the
// last way is kept (`saver`) and the next calculator opens so.
void set_docked(bool on, void (*saver)(bool));
// Where the button bar's columns are, in the coordinates of `rel` (the docked calculator lines up with them): the
// side column(s) (paths / media) and each column of the button grid as {x, width}; false = not known.
struct Columns { int side_x = 0, side_w = 0, height = 0; std::vector<std::pair<int, int>> grid; };
void set_column_probe(bool (*probe)(GtkWidget *rel, Columns &out));
bool digital_font_installed();

// The value of an expression ("2*sin(30)+1"); ok false = it cannot be computed. degrees: sin / cos / tan take degrees.
double evaluate(const std::string &expr, bool degrees, bool *ok);

}  // namespace calc
