// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// winsize – the sizes of the viewer / editor windows set in Settings ([ui] size_editor, size_viewer, size_image,
// size_markdown as "WxH" in px). 0 / empty = the window's own default.
#pragma once

#include <cstdio>
#include <string>

namespace winsize {

enum Kind { Editor = 0, Viewer, Image, Markdown, Count };

inline int g_w[Count] = {};
inline int g_h[Count] = {};

// "1400x900" -> sets the size of `k`; anything else (empty, "0x0") -> back to the default.
inline void set(Kind k, const std::string &wxh) {
    int w = 0;
    int h = 0;
    if (std::sscanf(wxh.c_str(), "%dx%d", &w, &h) != 2 || w < 200 || h < 150) {
        w = 0;
        h = 0;
    }
    g_w[k] = w;
    g_h[k] = h;
}

// The size from Settings, or the given default.
inline void get(Kind k, int def_w, int def_h, int *w, int *h) {
    *w = g_w[k] > 0 ? g_w[k] : def_w;
    *h = g_h[k] > 0 ? g_h[k] : def_h;
}

}  // namespace winsize
