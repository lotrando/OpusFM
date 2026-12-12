// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// sshwin – the SSH window (the function "ssh"): the account, the address and the port, the switches -X / -C / -v / -i,
// the command it makes (shown and copied), "Keep running after disconnect" (tmux, else screen, on the server) and the
// sessions running there (asked with ssh BatchMode, no password question: Connect / End). The connections used are
// remembered (history "ssh-connections"). Nothing is sent anywhere but by the ssh program itself, in a terminal window.
#pragma once

#include <gtk/gtk.h>

#include <string>

namespace sshwin {

// parent: the main window; dir: the folder the terminal starts in (the active lister's)
void open(GtkWindow *parent, const std::string &dir);

}  // namespace sshwin
