// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// ollamapane – a local AI model (Ollama) as a tab of a lister: a conversation with a model that runs on this computer.
// It talks to the Ollama server over HTTP (/api/chat, the answer comes in as it is written); the model is chosen in
// the head (the models Ollama has, /api/tags). Copy (F5) of files of the other lister puts them into the next
// message: text files as their contents, pictures as pictures (for models that see). The model never touches the
// disk itself. Built only with libsoup and json-glib (meson option "ollama"); otherwise available() is false.
#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>
#include <vector>

class FilePanel;

namespace ollamapane {

constexpr const char *kPrefix = "@ollama";        // FilePanel::chat_pk() of an Ollama tab: "@ollama:" + the folder

bool available();
bool is_ollama(const std::string &pk);
std::string pk_for(const std::string &dir);       // the tab of a folder
GtkWidget *create(FilePanel *panel, const std::string &pk);

// Copy (F5) into the tab: the files go with the next message.
void add_files(FilePanel *tab, const std::vector<std::string> &paths, GtkWindow *parent);

// Settings → Services → Ollama: the address of the server ("" = http://127.0.0.1:11434) and the model of new tabs
// ("" = the first one Ollama has).
void set_config(const std::string &url, const std::string &model);
std::string url();                                // the address that is used
// A model chosen in a tab becomes the default: `save` stores it in the settings.
void on_choice(std::function<void(const std::string &model)> save);

// Asks the server for its version (done on the main thread; version "" + err = it did not answer).
void check(std::function<void(const std::string &version, const std::string &err)> done);

}  // namespace ollamapane
