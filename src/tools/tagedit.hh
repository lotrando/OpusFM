// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// tagedit – the "Edit Tags" window: the tags (title, artist, album, year, genre …) and the cover inside music files
// (MP3, FLAC, M4A, OGG, Opus, WAV …), one or many at once. Uses TagLib (optional).
#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>
#include <vector>

namespace tagedit {

// `paths`: music files, and folders (the music in them). `done`: files were changed.
void open(GtkWindow *parent, const std::vector<std::string> &paths, std::function<void()> done);

}  // namespace tagedit
