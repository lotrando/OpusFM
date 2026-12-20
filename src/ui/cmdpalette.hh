// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// cmdpalette – the command palette (Ctrl+Shift+P, function "palette"): a small box over the active lister with a
// field and a list of every function. Typing narrows the list (all the words must be found, in any order), the
// arrows choose, Enter runs it exactly as its button would, Esc (or a click beside it) closes it. The lister
// under it is darkened. Before each line the button of the bar that has this function, in its own label and
// colours (Settings → Lists → "Command palette: show the buttons"). The functions used last come first.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include <gtk/gtk.h>

namespace cmdpalette {

struct Item {
    std::string key;            // what run() gets back (unique): "id" or "id<TAB>argument"
    std::string group;          // its heading in the list (one of Host::groups); the last used have their own on top
    std::string title;          // the line shown and searched
    std::string detail;         // searched too, else the tooltip (the whole title, the command of a button, the path)
    bool show_detail = false;   // the detail shown dim on the right when there is no key (the path of a folder)
    std::string accel;          // its keyboard shortcut as shown ("F5", "Ctrl+T"), "" = none
    std::string chip;           // the label of its button, "" = no button has it
    std::string chip_fg, chip_bg;   // the button's colours ("" = the theme's button)
};

struct Host {
    GtkWidget *overlay = nullptr;       // the window's GtkOverlay: the palette is laid over it
    GtkWidget *area = nullptr;          // the active lister: darkened, the palette stands in its middle
    std::vector<Item> items;
    std::vector<std::string> groups;    // the headings in their order ("Functions", "Folders" …)
    bool grouped = true;                // false: one list (the best first, then the used last, then A–Z), no headings
    bool chips = true;                  // show the buttons before the lines
    int chip_w = 0, chip_h = 0;         // the size of a button of the bar (px): the chips are as big; 0 = their own
    std::string accent;                 // the colour of the found letters and of the chosen line's mark
    std::function<void(const std::string &key)> run;   // called after the palette closed
    std::function<void()> closed;       // the palette closed without running anything (give the focus back)
};

void open(Host host);
void add_items(std::vector<Item> items);   // more lines while it is open (e.g. the servers read aside)
bool is_open();
void close();

} // namespace cmdpalette
