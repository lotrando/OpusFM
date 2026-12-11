// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "audio.hpp"

#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <mutex>

namespace tc {

namespace {

constexpr size_t kMaxPlayBuffered = kAudioRate * 400 / 1000;     // víc než 400 ms zpoždění se zahodí
constexpr size_t kKeepAfterTrim = kAudioRate * 100 / 1000;
constexpr size_t kPrebuffer = kAudioRate * 40 / 1000;            // přehrávání začne až při 40 ms v zásobě (odolnost proti kolísání sítě)
constexpr size_t kMaxCapturedFrames = 25;                        // 0,5 s
constexpr double kTwoPi = 2 * 3.14159265358979323846;

std::once_flag g_pw_init;

// Vybere z bufferu PipeWire použitelné vzorky (int16, mono). Vrací počet vzorků a ukazatel.
const int16_t* in_samples(pw_buffer* b, size_t* n) {
    spa_data& d = b->buffer->datas[0];
    *n = 0;
    if (!d.data || !d.chunk) return nullptr;
    const uint32_t off = std::min(d.chunk->offset, d.maxsize);
    const uint32_t size = std::min(d.chunk->size, d.maxsize - off);
    *n = size / sizeof(int16_t);
    return reinterpret_cast<const int16_t*>(static_cast<const uint8_t*>(d.data) + off);
}

// Připraví výstupní buffer; vrací ukazatel a počet vzorků, které se mají naplnit.
int16_t* out_samples(pw_buffer* b, size_t* n) {
    spa_data& d = b->buffer->datas[0];
    *n = 0;
    if (!d.data) return nullptr;
    const size_t max = d.maxsize / sizeof(int16_t);
    *n = b->requested ? std::min<size_t>(b->requested, max) : max;
    return static_cast<int16_t*>(d.data);
}

void out_done(pw_stream* s, pw_buffer* b, size_t n) {
    spa_data& d = b->buffer->datas[0];
    d.chunk->offset = 0;
    d.chunk->stride = sizeof(int16_t);
    d.chunk->size = static_cast<uint32_t>(n * sizeof(int16_t));
    pw_stream_queue_buffer(s, b);
}

}  // namespace

struct CallAudio::Impl {
    CallAudio* owner = nullptr;
    pw_thread_loop* loop = nullptr;
    pw_stream* cap = nullptr;
    pw_stream* play = nullptr;
    pw_stream* ring = nullptr;

    bool buffering = true;             // přehrávání: čeká na zásobu (jen vlákno PipeWire)
    uint64_t ring_pos = 0;             // vyzvánění: pozice v cyklu (jen vlákno PipeWire)
    double ph1 = 0, ph2 = 0;

    // ── smyčka ──
    std::string ensure_loop() {
        if (loop) return "";
        std::call_once(g_pw_init, [] { pw_init(nullptr, nullptr); });
        loop = pw_thread_loop_new("toxchat-audio", nullptr);
        if (!loop) return "PipeWire: the loop could not be created.";
        if (pw_thread_loop_start(loop) < 0) {
            pw_thread_loop_destroy(loop);
            loop = nullptr;
            return "PipeWire: the loop could not be started.";
        }
        return "";
    }

    void release_if_idle() {
        if (!loop || cap || play || ring) return;
        pw_thread_loop_stop(loop);
        pw_thread_loop_destroy(loop);
        loop = nullptr;
    }

    // ── zpětná volání (vlákno PipeWire, ne RT: smějí zamykat běžné mutexy) ──
    static void cap_process(void* data) {
        auto* im = static_cast<Impl*>(data);
        pw_buffer* b = pw_stream_dequeue_buffer(im->cap);
        if (!b) return;
        size_t n = 0;
        const int16_t* p = in_samples(b, &n);
        CallAudio* a = im->owner;
        if (p && n && !a->muted_) {
            std::lock_guard<std::mutex> l(a->cap_m_);
            a->cap_.insert(a->cap_.end(), p, p + n);
            if (a->cap_.size() > kMaxCapturedFrames * kAudioFrame)
                a->cap_.erase(a->cap_.begin(), a->cap_.begin() + static_cast<long>(a->cap_.size() - kMaxCapturedFrames * kAudioFrame));
        }
        pw_stream_queue_buffer(im->cap, b);
    }

    static void play_process(void* data) {
        auto* im = static_cast<Impl*>(data);
        pw_buffer* b = pw_stream_dequeue_buffer(im->play);
        if (!b) return;
        size_t n = 0;
        int16_t* dst = out_samples(b, &n);
        if (!dst) {
            pw_stream_queue_buffer(im->play, b);
            return;
        }
        CallAudio* a = im->owner;
        {
            std::lock_guard<std::mutex> l(a->play_m_);
            if (im->buffering && a->play_.size() >= kPrebuffer) im->buffering = false;
            size_t have = im->buffering ? 0 : std::min(n, a->play_.size());
            std::copy(a->play_.begin(), a->play_.begin() + static_cast<long>(have), dst);
            a->play_.erase(a->play_.begin(), a->play_.begin() + static_cast<long>(have));
            std::fill(dst + have, dst + n, static_cast<int16_t>(0));      // podtečení = ticho
            if (have < n) im->buffering = true;
        }
        out_done(im->play, b, n);
    }

    // Klasický zvonící tón: 1 s dvojitého tónu (440 + 480 Hz), 2 s ticho; krátký náběh a doznění proti lupnutí.
    static void ring_process(void* data) {
        auto* im = static_cast<Impl*>(data);
        pw_buffer* b = pw_stream_dequeue_buffer(im->ring);
        if (!b) return;
        size_t n = 0;
        int16_t* dst = out_samples(b, &n);
        if (!dst) {
            pw_stream_queue_buffer(im->ring, b);
            return;
        }
        const uint64_t cycle = 3ull * kAudioRate;
        for (size_t i = 0; i < n; i++) {
            const uint64_t pos = im->ring_pos++ % cycle;
            if (pos < kAudioRate) {
                const double edge = std::min<double>(1.0, std::min<double>(static_cast<double>(pos), static_cast<double>(kAudioRate - pos)) / 240.0);
                dst[i] = static_cast<int16_t>(2600 * edge * (std::sin(im->ph1) + std::sin(im->ph2)));
                im->ph1 += kTwoPi * 440.0 / kAudioRate;
                im->ph2 += kTwoPi * 480.0 / kAudioRate;
                if (im->ph1 > kTwoPi) im->ph1 -= kTwoPi;
                if (im->ph2 > kTwoPi) im->ph2 -= kTwoPi;
            } else {
                dst[i] = 0;
            }
        }
        out_done(im->ring, b, n);
    }

    static const pw_stream_events* events(void (*process)(void*)) {
        static const pw_stream_events cap_ev = make(cap_process);
        static const pw_stream_events play_ev = make(play_process);
        static const pw_stream_events ring_ev = make(ring_process);
        return process == cap_process ? &cap_ev : process == play_process ? &play_ev : &ring_ev;
    }
    static pw_stream_events make(void (*process)(void*)) {
        pw_stream_events e{};
        e.version = PW_VERSION_STREAM_EVENTS;
        e.process = process;
        return e;
    }

    // Otevře proud; volat se zamčenou smyčkou. Vrací nullptr a text chyby při neúspěchu.
    pw_stream* open(const char* name, const char* media_name, pw_direction dir, void (*process)(void*), std::string* err) {
        pw_properties* props = pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio",
                                                 PW_KEY_MEDIA_CATEGORY, dir == PW_DIRECTION_INPUT ? "Capture" : "Playback",
                                                 PW_KEY_MEDIA_ROLE, "Communication",
                                                 PW_KEY_APP_NAME, "Tox Chat",
                                                 PW_KEY_MEDIA_NAME, media_name,
                                                 PW_KEY_NODE_LATENCY, "960/48000",
                                                 nullptr);
        pw_stream* s = pw_stream_new_simple(pw_thread_loop_get_loop(loop), name, props, events(process), this);
        if (!s) {
            *err = std::strerror(errno);
            return nullptr;
        }
        uint8_t buf[1024];
        spa_pod_builder b = SPA_POD_BUILDER_INIT(buf, sizeof buf);
        spa_audio_info_raw info{};
        info.format = SPA_AUDIO_FORMAT_S16;
        info.rate = kAudioRate;
        info.channels = 1;
        info.position[0] = SPA_AUDIO_CHANNEL_MONO;
        const spa_pod* params[1] = {spa_format_audio_raw_build(&b, SPA_PARAM_EnumFormat, &info)};
        const int r = pw_stream_connect(s, dir, PW_ID_ANY,
                                        static_cast<pw_stream_flags>(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS),
                                        params, 1);
        if (r < 0) {
            *err = std::strerror(-r);
            pw_stream_destroy(s);
            return nullptr;
        }
        return s;
    }
};

CallAudio::CallAudio() : impl_(new Impl) { impl_->owner = this; }

CallAudio::~CallAudio() {
    stop_ring();
    stop();
}

std::string CallAudio::start() {
    if (running_) return "";
    std::string err = impl_->ensure_loop();
    if (!err.empty()) return err;
    {
        std::lock_guard<std::mutex> l(cap_m_);
        cap_.clear();
    }
    {
        std::lock_guard<std::mutex> l(play_m_);
        play_.clear();
    }
    impl_->buffering = true;

    std::string problems, e;
    pw_thread_loop_lock(impl_->loop);
    impl_->cap = impl_->open("OpusFM microphone", "Call – microphone", PW_DIRECTION_INPUT, Impl::cap_process, &e);
    if (!impl_->cap) problems += "Microphone: " + e + ". ";
    impl_->play = impl_->open("OpusFM speakers", "Call – speakers", PW_DIRECTION_OUTPUT, Impl::play_process, &e);
    if (!impl_->play) problems += "Speakers: " + e + ". ";
    pw_thread_loop_unlock(impl_->loop);

    if (!impl_->cap && !impl_->play) {
        impl_->release_if_idle();
        return "No sound (is PipeWire running?). " + problems;
    }
    running_ = true;
    return problems;      // částečná chyba (např. jen mikrofon) se vrátí jako upozornění, hovor běží dál
}

void CallAudio::stop() {
    running_ = false;
    if (!impl_->loop) return;
    pw_thread_loop_lock(impl_->loop);
    if (impl_->cap) { pw_stream_destroy(impl_->cap); impl_->cap = nullptr; }
    if (impl_->play) { pw_stream_destroy(impl_->play); impl_->play = nullptr; }
    pw_thread_loop_unlock(impl_->loop);
    impl_->release_if_idle();
}

void CallAudio::play(const int16_t* pcm, size_t n) {
    if (!running_ || !pcm || n == 0) return;
    std::lock_guard<std::mutex> l(play_m_);
    play_.insert(play_.end(), pcm, pcm + n);
    if (play_.size() > kMaxPlayBuffered) {
        // zpoždění narostlo (síť zadrhla a pak dorazilo víc najednou) → zahodit nejstarší, ať se nezpožďuje trvale
        play_.erase(play_.begin(), play_.begin() + static_cast<long>(play_.size() - kKeepAfterTrim));
    }
}

bool CallAudio::pop_frame(int16_t* out) {
    std::lock_guard<std::mutex> l(cap_m_);
    if (cap_.size() < kAudioFrame) return false;
    std::copy(cap_.begin(), cap_.begin() + kAudioFrame, out);
    cap_.erase(cap_.begin(), cap_.begin() + kAudioFrame);
    return true;
}

void CallAudio::start_ring() {
    if (ringing_.exchange(true)) return;
    std::string e;
    if (!impl_->ensure_loop().empty()) {
        ringing_ = false;
        return;
    }
    pw_thread_loop_lock(impl_->loop);
    impl_->ring_pos = 0;
    impl_->ph1 = impl_->ph2 = 0;
    impl_->ring = impl_->open("OpusFM ringing", "Ringing", PW_DIRECTION_OUTPUT, Impl::ring_process, &e);
    pw_thread_loop_unlock(impl_->loop);
    if (!impl_->ring) {
        ringing_ = false;
        impl_->release_if_idle();
    }
}

void CallAudio::stop_ring() {
    if (!ringing_.exchange(false) || !impl_->loop) return;
    pw_thread_loop_lock(impl_->loop);
    if (impl_->ring) { pw_stream_destroy(impl_->ring); impl_->ring = nullptr; }
    pw_thread_loop_unlock(impl_->loop);
    impl_->release_if_idle();
}

}  // namespace tc
