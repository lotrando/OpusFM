// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// tray – the OpusFM icon in the panel's tray (Waybar, KDE, …) through the StatusNotifierItem standard (D-Bus),
// with its menu through com.canonical.dbusmenu. GTK 4 has no tray icon of its own; this needs no extra library.
// Without a tray host (no StatusNotifierWatcher on the session bus) nothing is shown and available() stays false.
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace tray {

struct MenuEntry {
    std::string label;
    std::function<void()> action;          // run when clicked (empty: nothing)
    std::vector<MenuEntry> children;       // not empty: a submenu
    bool separator = false;
    bool enabled = true;
};

// Starts the icon. `build_menu` is asked for the menu whenever menu_changed() is called (and at the start);
// `activate` runs on a left click on the icon, `middle` on a middle click.
void start(std::function<std::vector<MenuEntry>()> build_menu, std::function<void()> activate,
           std::function<void()> middle = {});

void menu_changed();                                   // rebuild the menu (e.g. the player started or stopped)
void set_cover(const std::string &image_file);         // the icon shows this picture; "" = the OpusFM icon
void set_tooltip(const std::string &text);             // the second line of the tooltip ("" = none)
bool available();                                      // a tray host has taken the icon

}  // namespace tray
