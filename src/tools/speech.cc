// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "speech.hh"

#include <gio/gio.h>
#include <glib/gstdio.h>

#include <algorithm>
#include <cstdio>

namespace speech {

namespace {

struct Job {
    GSubprocess *proc = nullptr;
    GCancellable *cancel = nullptr;
    guint timer = 0;
    std::vector<const Model *> queue;              // what is still to download (the current one first)
    std::string text;                              // the last state in words
    double fraction = 0;
};
Job g_job;
std::function<void()> g_listener;

void notify() {
    if (g_listener) g_listener();
}

std::string mb(long long bytes) {
    char b[32];
    std::snprintf(b, sizeof b, "%.0f", static_cast<double>(bytes) / 1e6);
    return b;
}

std::string part_path(const Model &m) { return dir() + "/" + m.file + ".part"; }

long long file_size(const std::string &p) {
    GStatBuf st;
    return g_stat(p.c_str(), &st) == 0 ? static_cast<long long>(st.st_size) : -1;
}

gboolean on_tick(gpointer) {
    if (g_job.queue.empty()) { g_job.timer = 0; return G_SOURCE_REMOVE; }
    const Model &m = *g_job.queue.front();
    long long got = std::max(0LL, file_size(part_path(m)));
    g_job.fraction = m.size > 0 ? std::min(1.0, static_cast<double>(got) / m.size) : 0;
    g_job.text = std::string("Downloading ") + m.file + " … " + mb(got) + " / " + mb(m.size) + " MB";
    notify();
    return G_SOURCE_CONTINUE;
}

void start_next();

void on_done(GObject *src, GAsyncResult *res, gpointer) {
    GError *e = nullptr;
    bool ok = g_subprocess_wait_check_finish(G_SUBPROCESS(src), res, &e);
    bool cancelled = e && g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED);
    g_object_unref(src);
    g_job.proc = nullptr;
    if (g_job.queue.empty()) { if (e) g_error_free(e); return; }
    const Model &m = *g_job.queue.front();
    std::string part = part_path(m), final_path = dir() + "/" + m.file;
    if (ok && g_rename(part.c_str(), final_path.c_str()) == 0) {
        g_job.queue.erase(g_job.queue.begin());
        g_job.text = std::string("Downloaded ") + m.file + " (" + mb(m.size) + " MB).";
        g_job.fraction = 1;
        if (e) g_error_free(e);
        if (!g_job.queue.empty()) { start_next(); return; }
    } else {
        g_unlink(part.c_str());
        g_job.text = cancelled ? std::string("The download was stopped.")
                               : std::string("Cannot download ") + m.file + ": " +
                                     (e ? e->message : "?") + " (no connection?)";
        g_job.fraction = 0;
        g_job.queue.clear();
        if (e) g_error_free(e);
    }
    if (g_job.queue.empty()) {
        if (g_job.timer) { g_source_remove(g_job.timer); g_job.timer = 0; }
        if (g_job.cancel) { g_object_unref(g_job.cancel); g_job.cancel = nullptr; }
    }
    notify();
}

void start_next() {
    const Model &m = *g_job.queue.front();
    std::string part = part_path(m);
    GError *e = nullptr;
    // -f: an HTTP error is an error (not a saved error page), -L: the address redirects to the file
    g_job.proc = g_subprocess_new(static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_SILENCE), &e,
                                  "curl", "-L", "-f", "-s", "--retry", "3", "-o", part.c_str(), m.url, nullptr);
    if (!g_job.proc) {
        g_job.text = std::string("Cannot start curl: ") + (e ? e->message : "?");
        if (e) g_error_free(e);
        g_job.queue.clear();
        notify();
        return;
    }
    g_subprocess_wait_check_async(g_job.proc, g_job.cancel, on_done, nullptr);
    on_tick(nullptr);
}

bool in_path(const char *prog) {
    gchar *p = g_find_program_in_path(prog);
    bool ok = p != nullptr;
    g_free(p);
    return ok;
}

}  // namespace

const std::vector<Model> &models() {
    static const std::vector<Model> m = {
        {"Large v3 turbo (574 MB, the best; recommended)", "ggml-large-v3-turbo-q5_0.bin",
         "https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-large-v3-turbo-q5_0.bin", 574041195},
        {"Small (488 MB, faster, more mistakes)", "ggml-small.bin",
         "https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-small.bin", 487601967},
        {"Base (148 MB, the fastest, many mistakes)", "ggml-base.bin",
         "https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-base.bin", 147951465},
    };
    return m;
}

const Model &vad_model() {
    static const Model v = {"Voice activity (Silero, 1 MB)", "ggml-silero-v5.1.2.bin",
                            "https://huggingface.co/ggml-org/whisper-vad/resolve/main/ggml-silero-v5.1.2.bin", 885098};
    return v;
}

std::string dir() { return std::string(g_get_user_data_dir()) + "/whisper"; }

bool installed(const Model &m) { return file_size(dir() + "/" + m.file) >= m.size; }

bool whisper_found() { return in_path("whisper-cli"); }
bool recorder_found() { return in_path("pw-record") || in_path("parecord"); }
bool curl_found() { return in_path("curl"); }

bool download(int index, std::string *err) {
    if (running()) { if (err) *err = "A download is running already."; return false; }
    if (index < 0 || index >= static_cast<int>(models().size())) { if (err) *err = "?"; return false; }
    if (!curl_found()) { if (err) *err = "curl is not installed (net-misc/curl)."; return false; }
    if (g_mkdir_with_parents(dir().c_str(), 0755) != 0) { if (err) *err = "Cannot create " + dir(); return false; }
    g_job.queue.clear();
    if (!installed(models()[index])) g_job.queue.push_back(&models()[index]);
    if (!installed(vad_model())) g_job.queue.push_back(&vad_model());
    if (g_job.queue.empty()) { g_job.text = "Everything is downloaded already."; notify(); return true; }
    g_job.cancel = g_cancellable_new();
    g_job.timer = g_timeout_add(500, on_tick, nullptr);
    start_next();
    return true;
}

void cancel() {
    if (g_job.cancel) g_cancellable_cancel(g_job.cancel);
    if (g_job.proc) g_subprocess_force_exit(g_job.proc);
}

bool running() { return !g_job.queue.empty(); }
std::string progress_text() { return g_job.text; }
double progress_fraction() { return g_job.fraction; }
void on_change(std::function<void()> cb) { g_listener = std::move(cb); }

}  // namespace speech
