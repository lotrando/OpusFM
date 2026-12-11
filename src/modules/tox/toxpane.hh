// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// toxpane – Tox chat inside OpusFM (built with -Dtox; the Tox layer in lib/ comes from toxchat-gtk).
//
// A lister tab shows the contacts or a conversation in place of its file list (FilePanel::open_chat).
// Copy (F5) into a chat tab sends the selected files to that contact. Calls (audio, 1:1) show a strip at the
// bottom of the main window. The profile is in ~/.local/share/opusfm/tox ($TOXCHAT_DIR if set); when toxchat-gtk
// (the author's own Tox program) has a profile in ~/.local/share/toxchat-gtk, that one is used: the same Tox ID,
// contacts and history. The two programs must not run at the same time then (they would take the Tox ID from each
// other), so OpusFM does not start Tox while toxchat-gtk runs.
#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>
#include <vector>

class FilePanel;

namespace toxpane {

bool available();          // OpusFM was built with Tox

// `reveal`: show a received file in a lister (the one that does not hold `chat`); `raise`: bring OpusFM up.
void setup(std::function<void(FilePanel *chat, const std::string &path)> reveal, std::function<void()> raise);

GtkWidget *call_bar();     // the strip of a call, for the main window (hidden while there is no call)
// Settings → Services → Tox: the call bar (by the player) shown during a call or not (the conversation's strip
// shows the call anyway).
void set_call_bar_shown(bool on);

// Settings → Services → Tox: where the received files go ("" = in the Tox profile; `per_contact`: a folder of each
// contact's name in it).
void set_received(const std::string &dir, bool per_contact);
// A click on the own avatar / name in the head of the contacts: opens the profile (Settings → Services → Tox).
void set_profile_opener(std::function<void()> open);
// The own profile: false = Tox is not running. presence: 0 online, 1 away, 2 busy.
bool profile(std::string *name, std::string *status, int *presence);
std::string set_profile(const std::string &name, const std::string &status, int presence);   // "" = done
std::string set_avatar(const std::string &path);                                             // "" = done

// The content of a chat tab: the contacts (pk = "") or the conversation with the contact `pk`.
GtkWidget *create(FilePanel *panel, const std::string &pk);

// Copy into a chat tab: sends the files (folders are skipped) to the contact of `chat`.
void send_files(FilePanel *chat, const std::vector<std::string> &paths, GtkWindow *parent);

}  // namespace toxpane
