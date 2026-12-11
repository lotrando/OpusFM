// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// voice – dictation into any text view: a microphone button records (PipeWire: pw-record / parecord) and whisper.cpp
// (whisper-cli) writes the speech down into the view. Used by the error report dialog. The model and the language
// come from Settings → Services → Claude (claudepane::voice_model(); "" language = that of the system).
#pragma once

#include <gtk/gtk.h>

namespace voice {

bool available();                                  // whisper-cli, a recorder and a model are there

// A round microphone button that dictates into `view` (click: record, click again: write it down).
// nullptr when dictation is not available (no button then).
GtkWidget *mic_button(GtkTextView *view);
// The same for a one-line field (GtkEntry …): the text is added at its end.
GtkWidget *mic_button(GtkEditable *field);

}  // namespace voice
