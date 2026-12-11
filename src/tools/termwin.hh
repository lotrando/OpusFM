// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// termwin – terminal in the current folder, command line, ssh: a tab of a lister (set_embedded) or an external terminal
// emulator started in that folder ($TERMINAL, konsole, kitty, foot, ...).
// Also ask_text(): a small modal question with one text field.
#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>
#include <vector>

namespace termwin {

// Terminals in a tab of a lister (main: Settings → Services → Terminal): `fn` opens one, false = an outside terminal.
using Opener = std::function<bool(const std::string &workdir, const std::vector<std::string> &argv,
                                  const std::string &title, bool keep_open)>;
void set_embedded(Opener fn);                       // {} = outside terminals
bool embedded();

// A terminal in `workdir`. Empty argv = the user's login shell ($SHELL, e.g. zsh).
// keep_open: after the command ends the window stays so that its output can be read.
void open(GtkWindow *parent, const std::string &workdir, const std::vector<std::string> &argv,
          const std::string &title, bool keep_open);

// The found terminal emulator as a command template: "%s" = the command to run, e.g. "foot %s", "kitty %s",
// "alacritty -e %s", "gnome-terminal -- %s" ("" = no terminal found).
std::string command_template();

void ask_text(GtkWindow *parent, const std::string &title, const std::string &prompt, const std::string &initial,
              std::function<void(const std::string &)> done);

}  // namespace termwin
