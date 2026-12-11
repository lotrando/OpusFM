// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// thumbs – thumbnails of pictures, made in background threads and kept in the shared freedesktop cache
// (~/.cache/thumbnails/normal|large, the same files Nautilus, Dolphin, Thunar … use), and in memory while OpusFM runs.
#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>

namespace thumbs {

bool is_image(GFileInfo *info);   // a picture by its type or extension (not folders)

// The thumbnail of `path` (`size` 128 → "normal", larger → "large"). `cb` runs in the main thread with the texture
// (nullptr: no thumbnail, e.g. a damaged file); at once when it is in memory already. The texture belongs to the cache.
void request(const std::string &path, int size, std::function<void(GdkTexture *)> cb);

}  // namespace thumbs
