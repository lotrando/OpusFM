// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "voice.hh"

#include "claudepane.hh"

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
    GSubprocess *rec = nullptr;
    std::string file;
    bool busy = false;                             // writing it down
    bool dead = false;                             // the button is gone
    int pending = 0;
};

void release(Mic *m) {
    if (m->dead && m->pending == 0) delete m;
}

std::string language() {
    const char *const *langs = g_get_language_names();
    for (int i = 0; langs && langs[i]; ++i) {
        std::string l = langs[i];
        if (l.size() == 2 && l != "C") return l;
    }
    return "auto";
}

// the RMS of the 16-bit samples: silence (or a click) is not written down (whisper "hears" sentences in silence)
double loudness(const std::string &wav) {
    gchar *data = nullptr;
    gsize len = 0;
    if (!g_file_get_contents(wav.c_str(), &data, &len, nullptr)) return 0;
    double sum = 0;
    size_t n = 0;
    for (gsize i = 44; i + 1 < len; i += 2) {
        int16_t s = static_cast<int16_t>(static_cast<guint8>(data[i]) | (static_cast<guint8>(data[i + 1]) << 8));
        sum += static_cast<double>(s) * s;
        ++n;
    }
    g_free(data);
    return n > 8000 ? std::sqrt(sum / static_cast<double>(n)) : 0;
}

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
    gtk_widget_remove_css_class(m->button, "recording");
    if (m->rec) gtk_widget_add_css_class(m->button, "recording");
    gtk_widget_set_tooltip_text(m->button, m->rec ? "Recording… click again to write it down"
                                         : m->busy ? "Writing it down…" : "Dictate: click, speak, click again");
    gtk_widget_set_sensitive(m->button, !m->busy);
}

void transcribe(Mic *m) {
    std::string model = claudepane::voice_model();
    if (loudness(m->file) < 250 || model.empty()) {
        g_remove(m->file.c_str());
        return;
    }
    std::string lang = language();
    const char *argv[] = {"whisper-cli", "-m", model.c_str(), "-l", lang.c_str(), "-nt", "-np", "-f", m->file.c_str(), nullptr};
    GSubprocess *p = g_subprocess_newv(argv, static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                                                          G_SUBPROCESS_FLAGS_STDERR_SILENCE), nullptr);
    if (!p) {
        g_remove(m->file.c_str());
        return;
    }
    m->busy = true;
    state(m);
    ++m->pending;
    g_subprocess_communicate_utf8_async(p, nullptr, nullptr, [](GObject *src, GAsyncResult *res, gpointer d) {
        auto *m = static_cast<Mic *>(d);
        --m->pending;
        char *out = nullptr;
        bool ok = g_subprocess_communicate_utf8_finish(G_SUBPROCESS(src), res, &out, nullptr, nullptr);
        g_object_unref(src);
        g_remove(m->file.c_str());
        if (m->dead) {
            g_free(out);
            release(m);
            return;
        }
        m->busy = false;
        state(m);
        std::string text = ok && out ? clean(out) : "";
        g_free(out);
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
            int pos = -1;                          // the end
            gtk_editable_insert_text(ed, text.c_str(), -1, &pos);
            gtk_widget_grab_focus(m->target);
            gtk_editable_set_position(ed, -1);
        }
    }, m);
}

void click(Mic *m) {
    if (m->busy) return;
    if (m->rec) {
        g_subprocess_send_signal(m->rec, SIGINT);   // the recorder finishes the file
        return;
    }
    gchar *tmpl = g_build_filename(g_get_user_runtime_dir(), "opusfm-dictation-XXXXXX.wav", nullptr);
    int fd = g_mkstemp(tmpl);
    if (fd >= 0) close(fd);
    m->file = tmpl;
    g_free(tmpl);
    gchar *pw = g_find_program_in_path("pw-record");
    std::vector<std::string> args;
    if (pw) args = {pw, "--rate", "16000", "--channels", "1", "--format", "s16", m->file};
    else args = {"parecord", "--rate=16000", "--channels=1", "--format=s16le", "--file-format=wav", m->file};
    g_free(pw);
    std::vector<const char *> argv;
    for (const auto &a : args) argv.push_back(a.c_str());
    argv.push_back(nullptr);
    m->rec = g_subprocess_newv(argv.data(), G_SUBPROCESS_FLAGS_STDERR_SILENCE, nullptr);
    if (!m->rec) return;
    state(m);
    ++m->pending;
    g_subprocess_wait_async(m->rec, nullptr, [](GObject *src, GAsyncResult *res, gpointer d) {
        auto *m = static_cast<Mic *>(d);
        --m->pending;
        g_subprocess_wait_finish(G_SUBPROCESS(src), res, nullptr);
        if (m->rec == G_SUBPROCESS(src)) {
            g_object_unref(m->rec);
            m->rec = nullptr;
        }
        if (m->dead) {
            g_remove(m->file.c_str());
            release(m);
            return;
        }
        state(m);
        transcribe(m);
    }, m);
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
        if (m->rec) g_subprocess_send_signal(m->rec, SIGINT);
        release(m);
    }), m);
    return m->button;
}
}  // namespace

}  // namespace voice
