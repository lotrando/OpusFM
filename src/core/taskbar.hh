// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// taskbar – a strip in the main window for minimised progress windows (copy, move, delete, commands such as the
// YouTube downloads). A minimised window is hidden and a small chip stands for it: its title, a little bar and the
// percentage; a click on the chip shows the window again. The chips stand side by side like tabs. The strip is
// where the docked player and a Tox call are (Settings → Player & YouTube), and only while it holds a chip.
#pragma once

#include <gtk/gtk.h>

#include <string>

namespace taskbar {

// The strip of the main window (a horizontal box); without it nothing can be minimised.
void set_host(GtkWidget *box);
// A second strip under the buttons (above the bottom bar): the chips of windows that set the data "task-low"
// (the web sharings) stand there, the others in the first one.
void set_low_host(GtkWidget *box);
bool available();

// Hides `win` and puts its chip into the strip. `bar` (may be null) is the window's progress bar: the chip follows
// its fraction. The chip goes away when the window is shown again or destroyed.
void minimise(GtkWindow *win, const std::string &title, GtkWidget *bar);

// A window may set the data "task-face" (GtkWidget *(*)(GtkWindow *)) before it is minimised: its chip then shows
// that widget alone (the calculator: its display and keys; it calls restore() itself). With the data "task-plain" too
// the face is a chip like the others (half the strip, the look of a copy chip; it is a button that calls restore()).

// Shows a minimised window again (e.g. it has a question); nothing when it is not minimised.
void restore(GtkWindow *win);

// A "Minimize" button for the button row of such a window (nullptr when there is no strip).
GtkWidget *button(GtkWindow *win, const std::string &title, GtkWidget *bar);

// A better name found later (e.g. the title of the video being downloaded): the chip shows it at once, also when
// the window is minimised later.
void set_title(GtkWindow *win, const std::string &title);

// The smallest width of a chip in px (Settings → Button bar; 0 = the default 250); the chips share the strip
// equally and are never narrower. The chips shown change at once.
void set_chip_width(int px);

}  // namespace taskbar
