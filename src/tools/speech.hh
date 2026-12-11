// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// speech – what dictation needs (whisper-cli of whisper.cpp, a recorder, a ggml model) and the download of the
// models into ~/.local/share/whisper (curl; one download at a time, it goes on when the settings are closed).
// Used by Settings → Services → Speech. The microphones themselves are in voice.cc and the Claude tab.
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace speech {

struct Model {
    const char *label;                             // shown in the drop-down
    const char *file;                              // the file name in dir()
    const char *url;
    long long size;                                // bytes (for the progress)
};

const std::vector<Model> &models();                // the speech models offered for download (the best first)
const Model &vad_model();                          // the voice activity model (the Audio to Text / SRT buttons)
std::string dir();                                 // ~/.local/share/whisper
bool installed(const Model &m);                    // the file is in dir() with its full size

bool whisper_found();                              // whisper-cli in PATH
bool recorder_found();                             // pw-record or parecord in PATH
bool curl_found();

// Downloads model `index` of models() (and the voice activity model after it when it is missing).
// Returns false with *err when it cannot start (one already runs, no curl …).
bool download(int index, std::string *err);
void cancel();
bool running();
// The state of the download in words ("Downloading … 120 / 548 MB", "Downloaded …", an error) and its share 0 … 1.
std::string progress_text();
double progress_fraction();
// Called on every change of the download (progress, done, error); one listener (the settings), nullptr = none.
void on_change(std::function<void()> cb);

}  // namespace speech
