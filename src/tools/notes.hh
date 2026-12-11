// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// notes – the notebook of OpusFM (function "notes", Ctrl+Alt+N): a window like the error report (write or dictate
// with the microphone, add a picture of the OpusFM window or a file), with every note kept: a list on the left
// (search, sorting, pinned notes first), the note on the right, saved by itself while you write.
//
// Each note is a small key file in ~/.config/opusfm/notes/<id>.note (title, created, changed, pinned, secret, text);
// its pictures are in ~/.config/opusfm/notes/<id>/. A secret note keeps its text in the system keyring (libsecret,
// encrypted there): its file holds only the title and the dates.
#pragma once

#include <gtk/gtk.h>

namespace notes {

void open(GtkWindow *parent);

}  // namespace notes
