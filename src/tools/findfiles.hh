// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// findfiles – search for files: a name mask (*.jpg; *.png), optional text inside the files, from a folder down.
// The search runs in the background; a double click on a result shows it in the active lister.
#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>
#include <vector>

namespace findfiles {

// What the buttons under the results do (full paths of the selected results).
struct Actions {
    std::function<void(const std::string &path)> reveal;                    // show in the lister (double click, Enter)
    std::function<void(const std::vector<std::string> &)> copy, move, trash, view, edit;
};

// `dir`: where the search starts.
void open(GtkWindow *parent, const std::string &dir, Actions actions);

}  // namespace findfiles
