// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// mpris – the built-in player as an MPRIS 2 player on the session bus (org.mpris.MediaPlayer2.opusfm):
// the media keys (through playerctl or the desktop), Waybar's mpris module, KDE Connect … see and control it.
#pragma once

#include <functional>

namespace mpris {

void start(std::function<void()> raise);   // `raise` brings the OpusFM window up (Raise)
void changed();                            // the music started, stopped, paused or changed: tell the listeners

}  // namespace mpris
