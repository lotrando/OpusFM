// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// ollamapane – a local AI model as a tab of a lister: a conversation with a model that runs on this computer. Two
// kinds of servers, each a tab of its own with its own settings:
//   Ollama   – its own API (/api/chat, /api/tags; the answer as JSON lines)
//   Radiance – the OpenAI API (/v1/chat/completions, /v1/models; the answer as server-sent events), so it works with
//              radiance and with anything else that speaks it (llama-server of llama.cpp, LM Studio, vLLM …)
// The model is chosen in the head. Copy (F5) of files of the other lister puts them into the next message: text files
// as their contents, pictures as pictures (for models that see). The model never touches the disk itself.
// Built only with libsoup and json-glib (meson option "ollama"); otherwise available() is false.
#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>
#include <vector>

class FilePanel;

namespace ollamapane {

enum class Kind { Ollama, Radiance };

bool available();
bool is_ollama(const std::string &pk);            // a tab of this module (Ollama or Radiance)
std::string pk_for(const std::string &dir, Kind k = Kind::Ollama);   // "@ollama:" / "@radiance:" + the folder
GtkWidget *create(FilePanel *panel, const std::string &pk);

// Copy (F5) into the tab: the files go with the next message.
void add_files(FilePanel *tab, const std::vector<std::string> &paths, GtkWindow *parent);

// Settings → Services: the address of the server ("" = http://127.0.0.1:11434 for Ollama, :8000 for Radiance), the
// model of new tabs ("" = the first one the server has) and the API key ("" = none; sent as "Authorization: Bearer").
void set_config(Kind k, const std::string &url, const std::string &model, const std::string &key = "");
std::string url(Kind k);                          // the address that is used
// A model chosen in a tab becomes the default: `save` stores it in the settings.
void on_choice(std::function<void(Kind k, const std::string &model)> save);

// Asks the server whether it is there (done on the main thread; what "" + err = it did not answer).
void check(Kind k, std::function<void(const std::string &what, const std::string &err)> done);

}  // namespace ollamapane
