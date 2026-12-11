// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// undo – the last 3 file operations can be taken back (Ctrl+Z, the function "undo").
// Only while OpusFM runs. A permanent delete cannot be undone: it is remembered as such, so that Undo says so
// instead of silently taking back the step before it.
#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace undo {

enum class Type { Copy, Move, Trash, Rename, Mkdir, NewFile, Delete };

struct Op {
    Type type;
    // Copy: {"", copy}; Move / Rename: {before, after}; Trash: {original, ""}; Mkdir / NewFile: {"", made}
    // (URIs, so servers work too)
    std::vector<std::pair<std::string, std::string>> items;
};

void push(Op op);                                   // the oldest is forgotten after 3
bool empty();

// Asks ("Undo: move of 3 items back to …?") and takes the last operation back; after() runs at the end
// (e.g. reload the listers).
void run(GtkWindow *parent, std::function<void()> after);

}  // namespace undo
