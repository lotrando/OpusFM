// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// preview – a small window that shows the file under the cursor (picture, text, folder contents or
// file information) and follows the cursor while it stays open.
#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>

namespace preview {

// Opens the window, or closes it if it is open. `current` returns the path of the entry to show ("" = none).
// The window starts with `width` x `height` (0 = default); `save_size` gets its size when it is closed.
void toggle(GtkWindow *parent, std::function<std::string()> current, int width = 0, int height = 0,
            std::function<void(int, int)> save_size = {});

// The preview in place of the other lister: it is added to `slot` (a GtkStack) as the page "preview" and shown;
// close() removes it again and calls `on_closed` (which shows the lister page again).
// `name_at_bottom`: the line with the file name below the preview (like the status line of the panels), else above.
void open_in(GtkWidget *slot, std::function<std::string()> current, std::function<void()> on_closed,
             bool name_at_bottom = false);
bool is_open();                 // a preview is shown (window or lister)
bool is_in_lister();            // … in place of a lister
void close();

}  // namespace preview
