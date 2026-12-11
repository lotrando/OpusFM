// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// checksum – the "Checksum" window: MD5 / SHA-1 / SHA-256 / SHA-512 of the selected files, computed in a thread.
// A sum pasted into "Compare with" is checked against every file; files with the same contents are pointed out.
#pragma once

#include <gtk/gtk.h>

#include <string>
#include <vector>

namespace checksum {

void open(GtkWindow *parent, const std::vector<std::string> &paths);

}  // namespace checksum
