// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// Zvuk hovoru přes PipeWire (nativní pw_stream, žádný PulseAudio): mikrofon + reproduktory a vyzvánění.
// Zvukové vlákno PipeWire se Toxu nikdy nedotýká: zachycené rámce čeká fronta, ze které je hlavní vlákno
// vybírá a posílá do jádra; přijatý zvuk hlavní vlákno vkládá do vyrovnávací paměti přehrávání.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>

namespace tc {

constexpr size_t kAudioFrame = 960;      // 20 ms při 48 kHz mono
constexpr uint32_t kAudioRate = 48000;

class CallAudio {
public:
    CallAudio();
    ~CallAudio();
    CallAudio(const CallAudio&) = delete;
    CallAudio& operator=(const CallAudio&) = delete;

    /// Otevře mikrofon a reproduktory. Vrací text chyby, nebo "" (pak proudy běží).
    std::string start();
    void stop();
    bool running() const { return running_; }

    /// Přijatý zvuk (48 kHz mono) k přehrání. Hlavní vlákno.
    void play(const int16_t* pcm, size_t n);
    /// Vybere jeden zachycený rámec (kAudioFrame vzorků). false = žádný není. Hlavní vlákno.
    bool pop_frame(int16_t* out);

    void set_muted(bool m) { muted_ = m; }
    bool muted() const { return muted_; }

    /// Vyzvánění (příchozí) / tón vytáčení (odchozí) do reproduktorů; samostatný proud, nezávislý na hovoru.
    void start_ring();
    void stop_ring();

private:
    struct Impl;                       // PipeWire smyčka a proudy (audio.cpp)
    std::unique_ptr<Impl> impl_;

    std::atomic<bool> running_{false};
    std::atomic<bool> muted_{false};
    std::atomic<bool> ringing_{false};

    std::mutex cap_m_;
    std::deque<int16_t> cap_;          // zachycené vzorky (po kAudioFrame se vybírají)

    std::mutex play_m_;
    std::deque<int16_t> play_;         // vzorky k přehrání
};

}  // namespace tc
