// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// audiocd – audio CDs (the folder gvfs makes of one: …/gvfs/cdda:host=sr0 with "Track 1.wav" …): the names of the album
// and of its tracks from the Internet (MusicBrainz; only the lengths of the tracks are sent, never anything about the
// user), and copying the tracks straight into FLAC, MP3 … in the other lister.
#pragma once

#include "shellcmd.hh"

#include <functional>
#include <string>
#include <vector>

namespace audiocd {

bool is_cd(const std::string &path);                     // the folder of an audio CD, or a track in it

// Reads what disc it is and finds its names (in a thread; remembered in ~/.cache/opusfm/cd). `done` in the main loop.
void lookup(const std::string &dir, std::function<void()> done);

std::string song(const std::string &path);               // "Artist - Title" of a track ("" = not known)
std::string album(const std::string &path);              // the album of a track ("" = not known)
std::string track_name(const std::string &path);         // "01 - Title" of a track ("" = not known / not a CD track)

// Copy (F5) of tracks: asks for the format, then converts them into `dest` with a progress window.
void copy(const shellcmd::Env &env, const std::vector<std::string> &tracks, const std::string &dest, GtkWindow *parent);

}  // namespace audiocd
