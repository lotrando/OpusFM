// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// claudepane – Claude (Claude Code) as a tab of a lister: a conversation with the assistant that works in the folder
// the tab was opened in. The program `claude` runs in the background (--print with stream-json in and out); the
// answers come in as they are written, the tools it uses show as small lines, and whatever needs a permission
// (writing a file, a command) asks in the tab. Copy (F5) of files of the other lister adds them to the next message.
// Built only with json-glib (meson option "claude"); otherwise available() is false.
#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>
#include <vector>

class FilePanel;

namespace claudepane {

constexpr const char *kPrefix = "@claude";        // FilePanel::chat_pk() of a Claude tab: "@claude:" + the folder

bool available();
bool is_claude(const std::string &pk);
std::string pk_for(const std::string &dir);       // the tab of a folder
GtkWidget *create(FilePanel *panel, const std::string &pk);

// Copy (F5) into the tab: the files are named in the next message (Claude reads them itself).
void add_files(FilePanel *tab, const std::vector<std::string> &paths, GtkWindow *parent);

// Settings → Services → Claude: the program ("" = find it), the model ("" = Claude's default) and the permission
// mode ("" = ask for each change, "acceptEdits", "plan"). New conversations use them.
void set_config(const std::string &program, const std::string &model, const std::string &permissions,
                const std::string &effort);
// A model, an effort or permissions chosen in a tab become the defaults: `save` stores them in the settings.
void on_choice(std::function<void(const std::string &model, const std::string &effort, const std::string &perm)> save);
// A code block of an answer saved as a file (its save button): `f` gets the folder (to read it again).
void on_file_saved(std::function<void(const std::string &dir)> f);

// Dictation (the microphone of the tab): the Whisper model (a ggml .bin of whisper.cpp; "" = found in
// ~/.local/share/whisper) and the language ("" = that of the system, "auto", "cs", "en" …).
void set_voice(const std::string &model, const std::string &language);
std::string voice_model();                        // the model that will be used ("" = none found)
std::string voice_language();                     // the language that will be used (set, else the system's, "auto")
void set_voice_enabled(bool on);                   // Settings → Services → Speech: dictation on / off
bool voice_available();                           // whisper-cli and a recorder (pw-record / parecord) are there

// The program that will run: the configured one, else `claude` in PATH, ~/.local/bin, ~/.claude/local, or the one
// of the Claude Code extension of VS Code. "" = none found.
std::string program();

// The limits of the subscription (from Claude's answers): how much of the 5-hour and of the weekly window is used
// (0 … 1) and when they start again (Unix time). known = Claude has said it at least once.
struct Usage {
    bool known = false;
    double five_hour = 0, week = 0;
    gint64 five_hour_reset = 0, week_reset = 0;
    std::string status;                           // "allowed", "allowed_warning", "rejected" …
};
const Usage &last_usage();
std::string usage_text(const Usage &u, bool long_form);   // "5 h 68 % · week 35 %" / with the times of the resets
// Asks now: one word to the cheapest model (Haiku); done on the main thread (err = it did not work).
void usage_check(std::function<void(const Usage &, const std::string &err)> done);

// The login: `claude auth status` (done on the main thread). logged_in false + err = it could not be asked.
struct Auth {
    bool logged_in = false;
    std::string email, method, org, expires, err;
};
void auth_status(std::function<void(const Auth &)> done);

}  // namespace claudepane
