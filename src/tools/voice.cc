// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "voice.hh"

#include "claudepane.hh"
#include "listen.hh"

#include <glib/gstdio.h>
#include <unistd.h>

#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace voice {

namespace {

struct Mic {
    GtkWidget *button = nullptr;
    GtkWidget *target = nullptr;                   // a GtkTextView or a GtkEditable (entry)
    listen::Session *listen = nullptr;             // recording and writing it down (src/tools/listen)
    bool dead = false;                             // the button is gone
};

std::string language() {
    const char *const *langs = g_get_language_names();
    for (int i = 0; langs && langs[i]; ++i) {
        std::string l = langs[i];
        if (l.size() == 2 && l != "C") return l;
    }
    return "auto";
}

// the RMS of the 16-bit samples: silence (or a click) is not written down (whisper "hears" sentences in silence)
bool made_up(const std::string &sentence) {
    static const char *const phrases[] = {"titulky vytvořil", "titulky:", "děkuji za pozornost", "děkuji za sledování",
                                          "subtitles by", "thanks for watching", "thank you for watching",
                                          "amara.org", "www.", "sledujte nás"};
    gchar *low = g_utf8_strdown(sentence.c_str(), -1);
    bool hit = false;
    for (const char *p : phrases)
        if (strstr(low, p)) hit = true;
    g_free(low);
    return hit;
}

std::string clean(const std::string &text) {
    std::string kept, cur;
    for (char c : text) {
        cur += c;
        if (c == '.' || c == '!' || c == '?' || c == '\n') {
            if (!made_up(cur)) kept += cur;
            cur.clear();
        }
    }
    if (!made_up(cur)) kept += cur;
    std::string out;
    bool skip = false;
    for (char c : kept) {
        if (c == '[' || c == '(') { skip = true; continue; }
        if (c == ']' || c == ')') { skip = false; continue; }
        if (!skip) out += c == '\n' ? ' ' : c;
    }
    gchar *t = g_strstrip(g_strdup(out.c_str()));
    out = t;
    g_free(t);
    return out;
}

void state(Mic *m) {
    bool rec = listen::recording(m->listen), writing = listen::writing(m->listen);
    gtk_widget_remove_css_class(m->button, "recording");
    if (rec) gtk_widget_add_css_class(m->button, "recording");
    gtk_widget_set_tooltip_text(m->button, rec ? (listen::sentences() ? "Listening: each sentence is written down after a pause; click to stop"
                                                                      : "Recording… click again to write it down")
                                         : writing ? "Writing it down…" : "Dictate: click, speak, click again");
    gtk_widget_set_sensitive(m->button, rec || !m->listen);
}

void insert(Mic *m, const std::string &raw) {
    std::string text = clean(raw);
    if (text.empty()) return;
    if (GTK_IS_TEXT_VIEW(m->target)) {
        GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(m->target));
        GtkTextIter end;
        gtk_text_buffer_get_end_iter(buf, &end);
        if (gtk_text_buffer_get_char_count(buf) > 0) text = " " + text;
        gtk_text_buffer_insert(buf, &end, text.c_str(), -1);
        gtk_widget_grab_focus(m->target);
    } else if (GTK_IS_EDITABLE(m->target)) {
        GtkEditable *ed = GTK_EDITABLE(m->target);
        const char *have = gtk_editable_get_text(ed);
        if (have && *have) text = " " + text;
        int pos = -1;                              // the end
        gtk_editable_insert_text(ed, text.c_str(), -1, &pos);
        gtk_widget_grab_focus(m->target);
        gtk_editable_set_position(ed, -1);
    }
}

void click(Mic *m) {
    if (m->listen) {                               // stop: what was said is still written down
        if (listen::recording(m->listen)) listen::stop(m->listen);
        return;
    }
    std::string model = claudepane::voice_model();
    if (model.empty()) return;
    m->listen = listen::start(model, language(), [m](const std::string &text) { insert(m, text); },
                              [m](bool done) {
                                  if (done) m->listen = nullptr;   // the session is gone after this call
                                  state(m);
                              }, nullptr);
    state(m);
}

}  // namespace

bool available() { return claudepane::voice_available() && !claudepane::voice_model().empty(); }

namespace {
GtkWidget *make_mic(GtkWidget *target);
}

GtkWidget *mic_button(GtkTextView *view) { return make_mic(GTK_WIDGET(view)); }
GtkWidget *mic_button(GtkEditable *field) { return make_mic(GTK_WIDGET(field)); }

namespace {
GtkWidget *make_mic(GtkWidget *target) {
    if (!available()) return nullptr;
    static bool css = false;
    if (!css) {
        css = true;
        GtkCssProvider *cp = gtk_css_provider_new();
        gtk_css_provider_load_from_string(cp, ".voice-mic { border-radius: 999px; min-width: 34px; min-height: 34px; padding: 0; }"
                                              ".voice-mic.recording { background: @error_color; color: white; }");
        // a step below the application's: the look a window gives its microphone (Tox, the report) wins over this
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION - 1);
        g_object_unref(cp);
    }
    auto *m = new Mic;
    m->target = target;
    m->button = gtk_button_new_from_icon_name("opusfm-mic-symbolic");
    gtk_widget_add_css_class(m->button, "voice-mic");
    gtk_widget_set_focusable(m->button, FALSE);
    state(m);
    g_signal_connect(m->button, "clicked", G_CALLBACK(+[](GtkButton *, gpointer d) { click(static_cast<Mic *>(d)); }), m);
    g_signal_connect(m->button, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer d) {
        auto *m = static_cast<Mic *>(d);
        m->dead = true;
        if (m->listen) listen::abandon(m->listen);
        delete m;
    }), m);
    return m->button;
}
}  // namespace

}  // namespace voice
