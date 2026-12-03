// termwin – terminal in the current folder, command line, ssh: an external terminal emulator is started in that
// folder ($TERMINAL, konsole, kitty, foot, ...).
// Also ask_text(): a small modal question with one text field.
#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>
#include <vector>

namespace termwin {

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
