// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// version – the "Version" command: what version the selected files are, like Version on the Amiga.
// Sources: the Gentoo package that owns the file (qfile), an Amiga "$VER:" string inside the file, the version in the
// name of a shared library (libfoo.so.1.2.3), and – only on request, because it runs the program – `prog --version`.
// The found version can be stored as the file's comment (the extended attribute user.xdg.comment, the Linux
// counterpart of an Amiga file note).
#pragma once

#include <gtk/gtk.h>

#include <string>
#include <vector>

namespace version {

void open(GtkWindow *parent, const std::vector<std::string> &paths);

}  // namespace version
