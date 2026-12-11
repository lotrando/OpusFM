// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// sizefmt – sizes as text: g_format_size, but under 1 kB "512 B" instead of the word of the system language
// ("512 bajtů"), so that it fits the English interface. Returns a string to be freed with g_free, like g_format_size.
#pragma once

#include <glib.h>

inline char *fmt_size(guint64 bytes) {
    if (bytes < 1000) return g_strdup_printf("%u B", static_cast<unsigned>(bytes));
    return g_format_size(bytes);
}
