// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// welcome – the window of the first start and of a new version: a thank you, what is new, help.
// Shown once to a new user (Welcome) and once after every new version (What's new); which version was seen is kept
// in ~/.config/opusfm/welcome.conf. Opened again any time from Settings → About or the button function "welcome".
// The texts in English and Czech (the system's language first; an EN | CZ switch in the window).
#pragma once

#include <functional>
#include <string>
#include <vector>

#include <gtk/gtk.h>

namespace welcome {

// A button of the user's bar (its label and colours, in the palette in use): the band behind the logo is made of them
struct Chip { std::string label, bg, fg; };       // bg / fg "" = the theme's button

struct Hooks {
    std::function<void()> buttons;                 // Settings → Buttons
    std::function<void()> report;                  // Report a problem
    std::vector<Chip> chips;                       // the buttons of the banks, in their order
};

// The window at the start when it is due: a new user (Welcome) or a version not seen yet (What's new).
// `new_user`: the first start (the configuration was just made).
void maybe_show(GtkWindow *parent, bool new_user, const Hooks &hooks);

// The window on request: `page` "welcome", "news" or "help" ("" = welcome).
void open(GtkWindow *parent, const std::string &page, const Hooks &hooks);

}  // namespace welcome
