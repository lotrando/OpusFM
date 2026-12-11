// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// ftedit – the "File types" page of the settings window: the list of rules (row colours and the
// program that opens a file) with a form for the selected rule.
#pragma once

#include "filetypes.hh"

#include <gtk/gtk.h>

#include <functional>
#include <string>
#include <vector>

namespace ftedit {

struct Host {
    std::vector<ftypes::Rule> *rules = nullptr;
    std::function<void()> close;                                // closes the settings window
    std::function<bool(std::string *error)> apply;     // saves filetypes.conf, restyles and reloads the listers
};

GtkWidget *build(const Host &host);          // the "File types" page of the settings window

} // namespace ftedit
