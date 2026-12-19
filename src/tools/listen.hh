// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// listen – the recording of dictation, shared by the microphones (the Claude tab, voice::mic_button): the
// microphone is read as it records (pw-record / parecord, 16 kHz mono) and given to whisper-cli either sentence by
// sentence (a piece ends after a pause; Settings → Services → Speech: "After each sentence") or all at once when
// the recording stops ("At the end"). The pieces are written down one after another, in order.
#pragma once

#include <functional>
#include <string>

namespace listen {

// Settings → Services → Speech: sentence by sentence (pause = the seconds of silence that end a sentence) or at the end
void set_mode(bool sentences, double pause);
bool sentences();

struct Session;

// Starts recording. on_text gets what whisper wrote down (raw: the caller cleans it), once a piece; on_change is
// called when the state changes (recording / writing) and, with done = true, once at the very end: the session is
// gone after that call. nullptr (and *err) when the recorder cannot start.
Session *start(const std::string &model, const std::string &language, std::function<void(const std::string &)> on_text,
               std::function<void(bool done)> on_change, std::string *err);
void stop(Session *s);            // the recording ends; what was said is still written down, then on_change(true)
void abandon(Session *s);         // the owner is gone: no more calls, the recording stops, the session cleans up itself
bool recording(const Session *s);
bool writing(const Session *s);   // whisper is writing a piece down (or one waits for it)

// What whisper wrote, ready to insert: the sentences it makes up in silence (learnt from subtitles: "Titulky
// vytvořil …", "Thanks for watching") and its marks of no speech ("[BLANK_AUDIO]", "(music)") left out, one line.
std::string clean(const std::string &raw);

}  // namespace listen
