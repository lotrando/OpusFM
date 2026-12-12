// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// termpane – a terminal as a tab of a lister (VTE, optional: meson -Dvte=disabled builds without it).
// A bar with Copy, Paste, Find …; the colours and the font are those of kitty (~/.config/kitty/kitty.conf) if there.
#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>
#include <vector>

class FilePanel;

namespace termpane {

// pk = "@term:<folder>": a saved tab comes back as a new shell in that folder (never as the command run before)
constexpr const char *kPrefix = "@term";
bool is_term(const std::string &pk);
bool available();                                   // false: built without VTE

// The next created tab runs argv instead of the shell. keep_open: the output stays until Enter is pressed.
// in_place: Terminal Here – the terminal stands in the tab over its list; when the shell ends, the list comes back
// in the folder the shell was in last (like Ctrl+O of Midnight Commander).
void run_next(const std::vector<std::string> &argv, const std::string &title, bool keep_open, bool in_place = false);
GtkWidget *create(FilePanel *panel, const std::string &pk);

std::string folder(FilePanel *panel);               // the current folder of the shell ("" = not a terminal)
void insert(FilePanel *panel, const std::vector<std::string> &paths);   // the full paths on the command line
bool is_terminal(GtkWidget *focus);                 // the focus is in a terminal: the keys are its own

struct Hooks {
    std::function<void(FilePanel *)> close;          // the shell ended: close the tab
    std::function<void(const std::string &dir)> another;       // a new terminal tab in dir
    std::function<void(FilePanel *, const std::string &dir)> show_folder;   // dir into the other lister
    // back to the list of files, in dir; keep = a program runs in the terminal: it stays, the list opens beside it
    std::function<void(FilePanel *, const std::string &dir, bool keep)> to_list;
    std::function<void()> insert_files;              // F5 in the shell: the files of the other lister
    std::function<void()> other_lister;              // Ctrl+Tab
    std::function<void(int)> tab;                    // Ctrl+Page Up / Down: -1 / 1
    std::function<double()> zoom;
    std::function<void(double)> set_zoom;            // the size of the text, saved
};
void setup(Hooks h);

}  // namespace termpane
