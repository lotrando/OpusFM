// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "listen.hh"

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <deque>
#include <vector>

namespace listen {

namespace {

constexpr int kRate = 16000;
constexpr size_t kFrame = 640;                     // 20 ms of 16-bit samples
constexpr size_t kShortest = kRate;                // ½ s in bytes: shorter is a click, not speech
constexpr size_t kLongest = 25 * kRate * 2;        // whisper takes 30 s at once: a longer piece is cut anyway
constexpr size_t kPreRoll = 12;                    // ¼ s kept before the speech (its first syllable)
constexpr size_t kRoomFrames = 150;                // the last 3 s tell how loud the room is

bool g_sentences = true;
double g_pause = 0.8;

double rms(const char *data, size_t len) {
    double sum = 0;
    size_t n = len / 2;
    for (size_t i = 0; i + 1 < len; i += 2) {
        auto smp = static_cast<int16_t>(static_cast<guint8>(data[i]) | (static_cast<guint8>(data[i + 1]) << 8));
        sum += static_cast<double>(smp) * smp;
    }
    return n ? std::sqrt(sum / static_cast<double>(n)) : 0;
}

void put_le(std::string &s, uint32_t v, int bytes) {
    for (int i = 0; i < bytes; ++i) s += static_cast<char>((v >> (8 * i)) & 0xff);
}

std::string wav(const std::string &pcm) {
    std::string h = "RIFF";
    put_le(h, static_cast<uint32_t>(36 + pcm.size()), 4);
    h += "WAVEfmt ";
    put_le(h, 16, 4);
    put_le(h, 1, 2);                               // PCM
    put_le(h, 1, 2);                               // mono
    put_le(h, kRate, 4);
    put_le(h, kRate * 2, 4);
    put_le(h, 2, 2);
    put_le(h, 16, 2);
    h += "data";
    put_le(h, static_cast<uint32_t>(pcm.size()), 4);
    return h + pcm;
}

}  // namespace

struct Session {
    std::string model, language;
    std::function<void(const std::string &)> on_text;
    std::function<void(bool)> on_change;
    bool sentences = true;
    int pause_frames = 40;

    GSubprocess *rec = nullptr;
    bool recording = false;
    std::string carry;                             // bytes not yet a whole frame
    std::string piece;                             // the sentence being said
    std::string whole;                             // "At the end": all of it
    std::deque<std::string> pre;
    std::vector<double> levels;
    bool speaking = false;
    int silent = 0;

    std::deque<std::string> queue;                 // pieces waiting for whisper
    bool whisper = false;
    int pending = 0;                               // async calls on the way (the session lives until they return)
    bool abandoned = false;
    bool finished = false;
};

namespace {

void next(Session *s);

void finish_if_done(Session *s) {
    if (s->finished || s->recording || s->whisper || !s->queue.empty() || s->pending > 0) return;
    s->finished = true;
    if (!s->abandoned && s->on_change) s->on_change(true);
    delete s;
}

void changed(Session *s) {
    if (!s->abandoned && s->on_change) s->on_change(false);
}

void cut(Session *s) {
    if (s->piece.size() >= kShortest) s->queue.push_back(std::move(s->piece));
    s->piece.clear();
    s->speaking = false;
    s->silent = 0;
    s->pre.clear();
    next(s);
}

void frame(Session *s, const char *f) {
    if (!s->sentences) {
        s->whole.append(f, kFrame);
        return;
    }
    double level = rms(f, kFrame);
    s->levels.push_back(level);
    if (s->levels.size() > kRoomFrames) s->levels.erase(s->levels.begin());
    if (s->levels.size() < 15) return;             // the first 0.3 s: only listening to the room
    std::vector<double> sorted = s->levels;
    std::nth_element(sorted.begin(), sorted.begin() + sorted.size() / 10, sorted.end());
    double room = sorted[sorted.size() / 10];
    // a microphone may hum at 500 in silence (Woody's does): speech is well above the room, not above a fixed number
    bool loud = level > std::max({room * 2.5, room + 400.0, 300.0});
    if (!s->speaking) {
        s->pre.emplace_back(f, kFrame);
        if (s->pre.size() > kPreRoll) s->pre.pop_front();
        if (loud) {
            s->speaking = true;
            s->silent = 0;
            s->piece.clear();
            for (const auto &p : s->pre) s->piece += p;
        }
        return;
    }
    s->piece.append(f, kFrame);
    s->silent = loud ? 0 : s->silent + 1;
    if (s->silent >= s->pause_frames || s->piece.size() >= kLongest) cut(s);
}

void recording_ended(Session *s) {
    if (s->rec) {
        g_object_unref(s->rec);
        s->rec = nullptr;
    }
    if (!s->recording) return;
    s->recording = false;
    if (s->sentences) {
        if (s->speaking) cut(s);
    } else if (s->whole.size() >= kShortest && rms(s->whole.data(), s->whole.size()) >= 250) {
        s->queue.push_back(std::move(s->whole));
    }
    s->whole.clear();
    if (s->abandoned) s->queue.clear();
    changed(s);
    next(s);
    finish_if_done(s);
}

void read_more(Session *s) {
    GInputStream *in = s->rec ? g_subprocess_get_stdout_pipe(s->rec) : nullptr;
    if (!in) {
        recording_ended(s);
        return;
    }
    ++s->pending;
    g_input_stream_read_bytes_async(in, 8192, G_PRIORITY_DEFAULT, nullptr, [](GObject *src, GAsyncResult *res, gpointer d) {
        auto *s = static_cast<Session *>(d);
        --s->pending;
        GBytes *b = g_input_stream_read_bytes_finish(G_INPUT_STREAM(src), res, nullptr);
        gsize len = 0;
        const char *data = b ? static_cast<const char *>(g_bytes_get_data(b, &len)) : nullptr;
        if (!len || !s->recording) {               // the recorder ended (or was told to)
            if (b) g_bytes_unref(b);
            recording_ended(s);
            return;
        }
        s->carry.append(data, len);
        g_bytes_unref(b);
        size_t at = 0;
        for (; at + kFrame <= s->carry.size(); at += kFrame) frame(s, s->carry.data() + at);
        s->carry.erase(0, at);
        read_more(s);
    }, s);
}

void next(Session *s) {
    if (s->whisper || s->queue.empty()) return;
    std::string pcm = std::move(s->queue.front());
    s->queue.pop_front();
    gchar *path = nullptr;
    int fd = g_file_open_tmp("opusfm-dictation-XXXXXX.wav", &path, nullptr);
    if (fd < 0) return;
    std::string data = wav(pcm);
    bool ok = write(fd, data.data(), data.size()) == static_cast<ssize_t>(data.size());
    close(fd);
    const char *argv[] = {"whisper-cli", "-m", s->model.c_str(), "-l", s->language.c_str(), "-nt", "-np", "-f", path, nullptr};
    GSubprocess *p = ok ? g_subprocess_newv(argv, static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                                                               G_SUBPROCESS_FLAGS_STDERR_SILENCE), nullptr)
                        : nullptr;
    if (!p) {
        g_remove(path);
        g_free(path);
        next(s);
        return;
    }
    s->whisper = true;
    changed(s);
    ++s->pending;
    struct Job { Session *s; gchar *path; };
    g_subprocess_communicate_utf8_async(p, nullptr, nullptr, [](GObject *src, GAsyncResult *res, gpointer d) {
        auto *job = static_cast<Job *>(d);
        Session *s = job->s;
        --s->pending;
        char *out = nullptr;
        bool ok = g_subprocess_communicate_utf8_finish(G_SUBPROCESS(src), res, &out, nullptr, nullptr);
        g_object_unref(src);
        g_remove(job->path);
        g_free(job->path);
        delete job;
        s->whisper = false;
        if (ok && out && !s->abandoned && s->on_text) s->on_text(out);
        g_free(out);
        if (s->abandoned) s->queue.clear();
        changed(s);
        next(s);
        finish_if_done(s);
    }, new Job{s, path});
}

}  // namespace

void set_mode(bool sentences, double pause) {
    g_sentences = sentences;
    g_pause = std::clamp(pause, 0.3, 3.0);
}

bool sentences() { return g_sentences; }

Session *start(const std::string &model, const std::string &language, std::function<void(const std::string &)> on_text,
               std::function<void(bool)> on_change, std::string *err) {
    gchar *pw = g_find_program_in_path("pw-record");
    std::vector<std::string> args;
    if (pw) args = {pw, "--raw", "--rate", "16000", "--channels", "1", "--format", "s16", "-"};
    else args = {"parecord", "--raw", "--rate=16000", "--channels=1", "--format=s16le"};
    g_free(pw);
    std::vector<const char *> argv;
    for (const auto &a : args) argv.push_back(a.c_str());
    argv.push_back(nullptr);
    GError *e = nullptr;
    GSubprocess *rec = g_subprocess_newv(argv.data(), static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                                                                   G_SUBPROCESS_FLAGS_STDERR_SILENCE), &e);
    if (!rec) {
        if (err) *err = e ? e->message : "?";
        g_clear_error(&e);
        return nullptr;
    }
    auto *s = new Session;
    s->model = model;
    s->language = language;
    s->on_text = std::move(on_text);
    s->on_change = std::move(on_change);
    s->sentences = g_sentences;
    s->pause_frames = static_cast<int>(g_pause * kRate / (kFrame / 2));
    s->rec = rec;
    s->recording = true;
    read_more(s);
    return s;
}

void stop(Session *s) {
    if (s && s->rec) g_subprocess_send_signal(s->rec, SIGINT);   // the recorder ends, the read sees the end
}

void abandon(Session *s) {
    if (!s) return;
    s->abandoned = true;
    s->queue.clear();
    stop(s);
}

bool recording(const Session *s) { return s && s->recording; }
bool writing(const Session *s) { return s && (s->whisper || !s->queue.empty()); }

namespace {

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

}  // namespace

std::string clean(const std::string &raw) {
    std::string kept, cur;                        // sentence by sentence, without the made-up ones
    for (char c : raw) {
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

}  // namespace listen
