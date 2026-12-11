// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// audioinfo – what a sound file is: format, bit rate (constant / variable / lossless), read with ffprobe (ffmpeg) in a
// thread. Without ffprobe nothing is shown.
#pragma once

#include <functional>
#include <string>

namespace audioinfo {

struct Info {
    bool ok = false;
    std::string brief;      // "MP3 320 kbit/s", "MP3 variable ~245 kbit/s", "FLAC lossless 16 bit / 44.1 kHz"
    std::string lines;      // the same and more as "Label:     value" lines (the preview)
};

// `done` is called in the main loop.
void probe(const std::string &path, std::function<void(const Info &)> done);

}  // namespace audioinfo
