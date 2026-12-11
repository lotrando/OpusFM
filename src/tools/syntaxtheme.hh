// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// syntaxtheme – the colours of the code in the built-in editor, viewer and preview (GtkSourceView style schemes),
// chosen in Settings; "terminal colors" = a scheme made from a terminal palette (foreground, background, color0–15).
#pragma once

#include <string>
#include <utility>
#include <vector>

typedef struct _GtkSourceStyleScheme GtkSourceStyleScheme;

namespace syntaxtheme {

constexpr const char *kTerminalId = "opusfm-terminal";

void set_choice(const std::string &id);                  // "" = Adwaita / Adwaita-dark by the theme
const std::string &choice();
std::vector<std::pair<std::string, std::string>> schemes();   // id, name of the installed schemes

// Reads a palette (lines like `export color1="#f38ba8"`, `foreground=#abb2bf`, `color1 #f38ba8` of kitty …) and
// writes the scheme kTerminalId into ~/.local/share/gtksourceview-5/styles. false + `err` when nothing usable.
bool import_palette(const std::string &path, std::string &err);

#ifdef HAVE_GTKSOURCEVIEW
GtkSourceStyleScheme *scheme(bool dark);                  // the chosen one (or the default for light / dark)
#endif

}  // namespace syntaxtheme
