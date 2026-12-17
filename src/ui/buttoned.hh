// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// buttoned – the "Buttons" page of the settings window: two grids that mirror a button bank
// (left click | right click), a form per click for label, colours and function, the size of
// the grid, banks and the column of path buttons. Buttons can be dragged: dropping one on
// another swaps them, with Ctrl (or the "copy" switch) the button is copied.
#pragma once

#include "buttonbar.hh"
#include "buttoncfg.hh"

#include <functional>
#include <string>
#include <vector>

namespace buttoned {

struct CommandInfo {
    std::string id, title;
    std::string arg_label;      // empty = the function takes no argument
    std::string category;       // heading of its group in the list (the list comes sorted by group, then title)
};

struct Host {
    std::function<int()> banks, rows, cols;                     // current size of the bar
    // bank == bcfg::kPathBank: the column of path buttons
    std::function<ButtonSpec(int bank, int slot)> base;         // as imported / built in (empty when the bar is owned)
    std::function<ButtonSpec(int bank, int slot)> effective;    // with the user's changes
    std::vector<CommandInfo> commands;
    bcfg::Config *config = nullptr;
    std::function<void()> make_owned;                           // the config file takes over the whole bar
    std::function<void()> close;                                // closes the settings window
    std::function<void()> popout;                               // in a lister tab: "Open in a window" (else empty)
    std::function<bool(std::string *error)> apply;              // saves buttons.conf and rebuilds the bars
};

GtkWidget *build(const Host &host);
void refresh();                  // the config changed elsewhere: redraw the grids
GtkWidget *take_preset_row();    // the "Button set" row out of the page (null if none); a new reference

} // namespace buttoned
