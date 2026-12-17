// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// textedit – built-in text viewer / editor window (F3 View, F4 Edit).
// With GtkSourceView 5 (HAVE_GTKSOURCEVIEW) the text gets syntax highlighting; the language is
// guessed from the file name, the content type and the "#!" line. Without it a plain GtkTextView is used.
#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>

namespace textedit {

// Opens `path` (a local file) in a tab of the editor / the viewer. edit = false: read-only viewer.
void open(GtkWindow *parent, const std::string &path, bool edit);

// A file of root waits for its password (sudo); its window comes after that.
bool waiting();

bool highlighting_available();

// Word wrap of the text: the windows start with this value and tell the program when the user changes it.
void set_wrap(bool on);
void on_wrap_change(std::function<void(bool on)> hook);

// After a file is saved (the listers read their folders again: size, date, the Git column).
void on_saved(std::function<void(const std::string &path)> hook);

}  // namespace textedit
