// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// state – remembered UI state of OpusFM, stored in its own file
// ~/.config/opusfm/state.conf ($XDG_CONFIG_HOME is honoured, $OPUSFM_STATE
// overrides the whole path).
//
//     [general] remember (false = only the [general] keys are written, nothing else is restored)
//               show_clock, show_disk, show_ram (parts of the status bar)
//     [window]  width, height, maximized, ratio (left share of the paned), active (0/1), bank,
//               sort (the sorting of new tabs: the last one clicked, "Size:d")
//     [left] / [right]
//               tabs     = path;path;...      (display paths, archives as /x.tar.gz#/dir)
//               hidden   = 0;1;...            (show hidden files, one value per tab)
//               tab_columns = -;name,size,mtime;...  (the tab's own columns, "-" = as in Settings; one per tab)
//               current  = index of the selected tab
//               columns  = w;w;…              (Name, Size, Modified, Mode, Owner, Group, Comment, Ext, Type; 0 = default)
#pragma once

#include <string>
#include <vector>

namespace ostate {

struct Side {
    std::vector<std::string> tabs;
    std::vector<int> hidden;      // same length as tabs after load()
    std::vector<std::string> tab_columns;   // the tabs' own columns ("name,size,…"; "" = as in Settings), as tabs
    std::vector<std::string> tab_sort;      // the tabs' sorting ("Size:d"; "" = by name), as tabs
    int current = 0;
    std::vector<int> columns;     // 0 or 4…9 values (Name, Size, Modified, Mode, Owner, Group, Comment, Ext, Type)
};

struct Data {
    bool remember = true;
    bool show_clock = true, show_disk = true, show_ram = true, show_cpu = true, show_kernel = true;   // parts of the status bar
    int width = 1200, height = 760;
    bool maximized = false;
    double ratio = 0.5;           // left lister width / (left + right), 0.1 .. 0.9
    int active = 0;
    int bank = 0;
    std::string sort;             // the sorting of new tabs ("Size:d"; "" = by name)
    Side side[2];
};

std::string path();
bool load(Data &out);             // false: no file / unreadable -> defaults stay in `out`
bool save(const Data &in, std::string *error = nullptr);

} // namespace ostate
