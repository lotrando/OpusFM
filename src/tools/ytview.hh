// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// ytview – search YouTube (through yt-dlp) and play or download the results.
// A window with a search field (or a video / playlist / channel address), a list of results and buttons:
// Play (built-in player), Download audio, Download video. yt-dlp must be installed.
#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>
#include <vector>

namespace ytview {

struct Actions {
    std::function<void(const std::string &url)> play;
    std::function<void(const std::vector<std::string> &urls)> audio, video;      // download into the active lister
    bool side = false;                                       // the player beside the list instead of above it
    int top_w = 760, top_h = 800, side_w = 1280, side_h = 640;   // window size per layout
    std::function<void(bool side, int w, int h)> size_changed;   // remembered by the program
    std::function<void(bool side)> layout_changed;           // the program remembers the choice
    std::string audio_label = "Download audio", video_label = "Download video";   // e.g. "YT Opus Audio"
};

void open(GtkWindow *parent, Actions actions);

}  // namespace ytview
