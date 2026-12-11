// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// stripes – progress bars with moving diagonal stripes while something is going on
// (copying, commands with progress, cloning, downloading torrents, Tox transfers).
// The stripes are a light layer over the bar's own colour (of the GTK theme), so they fit any theme.
#pragma once

#include <gtk/gtk.h>

namespace stripes {

inline void ensure_css() {
    static bool done = false;
    if (done) return;
    done = true;
    GtkCssProvider *cp = gtk_css_provider_new();
    gtk_css_provider_load_from_string(cp,
        "@keyframes opusfm-stripes { from { background-position: 0px 0px; } to { background-position: 24px 0px; } }"
        "progressbar.striped > trough > progress {"
        "  background-image: linear-gradient(135deg, rgba(255,255,255,0.22) 25%, transparent 25%, transparent 50%,"
        "                    rgba(255,255,255,0.22) 50%, rgba(255,255,255,0.22) 75%, transparent 75%, transparent);"
        "  background-size: 24px 24px;"
        "  background-repeat: repeat;"
        "  animation: opusfm-stripes 0.8s linear infinite; }");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(cp);
}

// Stripes moving (on) or a plain bar (off).
inline void set(GtkWidget *bar, bool on) {
    if (!bar) return;
    ensure_css();
    if (on) gtk_widget_add_css_class(bar, "striped");
    else gtk_widget_remove_css_class(bar, "striped");
}

}  // namespace stripes
