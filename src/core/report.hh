// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// report – "Report a problem": a dialog that sends an error report to the developer (POST of JSON to
// https://api.opusfm.works/report, see docs/report-api.md). The user writes or dictates what happened; the
// version, the built-in parts, the end of the log and (when it still runs) a picture of the OpusFM window go with it.
// Nothing leaves without the Send button; the dialog shows what goes. A report that cannot be sent now (no network,
// the server not there yet) waits in ~/.local/share/opusfm/reports/pending/ and goes with send_pending().
#pragma once

#include <gtk/gtk.h>

#include <string>

namespace report {

// version and the built-in parts ("claude github …"): written into every report
void setup(const std::string &version, const std::string &parts);

// after_crash: the last run ended badly (its log is debug.1.log; no window picture, a picture can be added from a file)
void open(GtkWindow *parent, bool after_crash);

// the reports saved earlier (no network then): sent quietly now
void send_pending();

// a picture of the OpusFM window as PNG (GTK draws its own widgets: no permission, nothing else of the screen);
// nullptr when the window is not shown. Used by the notes too.
GBytes *window_picture(GtkWindow *win);

}  // namespace report
