// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// mdview – Markdown viewer: headings, bold / italic, code, lists, quotes, rules and links
// are drawn as formatted text. Tables are shown as monospaced text, images as their alt text.
#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>

namespace mdview {

void open(GtkWindow *parent, const std::string &path);
void set_code_font(const std::string &desc);   // the font of code (Settings → Fonts → Editor and viewer; "" = monospace)

bool is_markdown(const std::string &path);      // by the file name (.md, .markdown)

// The formatted document as a widget (a scrolled text view), e.g. for the preview. nullptr: the file cannot be read.
GtkWidget *widget(const std::string &path);

// Markdown text (not a file) as a text view without its own scrolling and margins, e.g. a message in the Claude tab.
GtkWidget *text_widget(const std::string &src);

// A code block alone (coloured like the editor, rounded), for code written piece by piece: `lang` from the fence
// (html, py …); code_set_text sets its whole text again.
GtkWidget *code_widget(const std::string &lang);
void code_set_text(GtkWidget *code, const std::string &text);

// Set: the code blocks of text_widget / code_widget get a save button; `from` = the button (for its window),
// `text` = the code, `ext` = the extension of its language (py, html … "txt" when unknown).
using CodeSave = std::function<void(GtkWidget *from, const std::string &text, const std::string &ext)>;
void set_code_save(CodeSave f);

}  // namespace mdview
