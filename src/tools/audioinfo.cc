// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "audioinfo.hh"

#include <gio/gio.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>

namespace audioinfo {

namespace {

// MP3: the first frame carries "Xing" / "VBRI" in a variable bit rate file, "Info" or nothing in a constant one.
bool mp3_variable(const std::string &path) {
    std::FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    unsigned char h[10];
    long start = 0;
    if (std::fread(h, 1, 10, f) == 10 && std::memcmp(h, "ID3", 3) == 0)
        start = 10 + ((h[6] & 0x7fL) << 21 | (h[7] & 0x7fL) << 14 | (h[8] & 0x7fL) << 7 | (h[9] & 0x7fL));
    bool var = false;
    char buf[4096];
    if (std::fseek(f, start, SEEK_SET) == 0) {
        std::string s(buf, std::fread(buf, 1, sizeof buf, f));
        var = s.find("Xing") != std::string::npos || s.find("VBRI") != std::string::npos;
    }
    std::fclose(f);
    return var;
}

std::string khz(double hz) {
    gchar num[32];
    g_ascii_formatd(num, sizeof num, std::fmod(hz, 1000) == 0 ? "%.0f" : "%.1f", hz / 1000);
    return std::string(num) + " kHz";
}

std::string row(const char *label, const std::string &v) {
    if (v.empty()) return "";
    std::string s = label;
    s.resize(11, ' ');
    return s + v + "\n";
}

Info read(const std::string &path) {
    Info r;
    std::map<std::string, std::string> v;       // the stream's and the file's values ("f:" = of the file)
    if (path.find("/gvfs/cdda:") != std::string::npos) {   // an audio CD is always the same; the slow drive is not asked
        r.ok = true;
        r.brief = "CD Audio lossless 16 bit / 44.1 kHz";
        r.lines = row("Format:", "CD Audio") + row("Quality:", "lossless") + row("Bit rate:", "1411 kbit/s") +
                  row("Sound:", "16 bit, 44.1 kHz, stereo");
        return r;
    }
    const char *argv[] = {"ffprobe", "-v", "error", "-select_streams", "a:0", "-show_entries",
                          "stream=codec_name,sample_rate,channels,bit_rate,bits_per_sample,bits_per_raw_sample:"
                          "stream_tags=title,artist,album:format=bit_rate,duration:format_tags=title,artist,album",
                          "-of", "flat=s=.", path.c_str(), nullptr};
    gchar *out = nullptr;
    gint st = 0;
    if (!g_spawn_sync(nullptr, const_cast<gchar **>(argv), nullptr,
                      static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL), nullptr, nullptr, &out,
                      nullptr, &st, nullptr))
        return r;
    gchar **ls = g_strsplit(out ? out : "", "\n", -1);
    g_free(out);
    for (gchar **l = ls; *l; ++l) {
        char *eq = std::strchr(*l, '=');
        if (!eq) continue;
        *eq = 0;
        std::string key = *l, val = eq + 1;
        if (val.size() >= 2 && val.front() == '"') {
            gchar *u = g_strcompress(val.substr(1, val.size() - 2).c_str());
            val = u;
            g_free(u);
        }
        if (val == "N/A") continue;
        bool file = key.compare(0, 7, "format.") == 0;
        std::string tail = key.substr(key.rfind('.') + 1);
        for (char &c : tail) c = g_ascii_tolower(c);
        if (key.find(".tags.") != std::string::npos) { if (!v.count("tag:" + tail)) v["tag:" + tail] = val; }
        else v[(file ? "f:" : "") + tail] = val;
    }
    g_strfreev(ls);
    std::string c = v["codec_name"];
    if (c.empty()) return r;
    r.ok = true;

    bool pcm = c.compare(0, 4, "pcm_") == 0;
    bool lossless = pcm || c == "flac" || c == "alac" || c == "ape" || c == "wavpack" || c == "tta" || c == "mlp" ||
                    c == "truehd" || c == "wmalossless" || c == "tak" || c.compare(0, 4, "dsd_") == 0;
    bool variable = c == "opus" || c == "vorbis" || (c == "mp3" && mp3_variable(path));
    std::string name = pcm ? "PCM (WAV)" : c == "vorbis" ? "OGG Vorbis" : c == "opus" ? "Opus" : "";
    if (name.empty()) {
        for (char ch : c) name += g_ascii_toupper(ch);
    }
    // of Opus / Vorbis / lossless the stream has only a nominal rate (or none): the one of the whole file
    auto num = [&v](const char *k) { return std::atol(v[k].c_str()); };
    long br = num("bit_rate"), fbr = num("f:bit_rate");
    if (br <= 0 || (variable && c != "mp3")) br = fbr > 0 ? fbr : br;
    long kbit = (br + 500) / 1000;
    long bits = num("bits_per_raw_sample");
    if (bits <= 0) bits = num("bits_per_sample");
    long hz = num("sample_rate"), ch = num("channels");
    std::string rate = kbit > 0 ? std::to_string(kbit) + " kbit/s" : "";

    std::string sound;
    if (bits > 0) sound = std::to_string(bits) + " bit";
    if (hz > 0) sound += (sound.empty() ? "" : " / ") + khz(hz);
    r.brief = name;
    if (lossless) r.brief += " lossless" + (sound.empty() ? "" : " " + sound);
    else if (variable) r.brief += " variable" + (rate.empty() ? "" : " ~" + rate);
    else if (!rate.empty()) r.brief += " " + rate;

    if (ch > 0) sound += (sound.empty() ? "" : ", ") + (ch == 1 ? std::string("mono") : ch == 2 ? "stereo" : std::to_string(ch) + " channels");
    std::string len;
    if (double d = g_ascii_strtod(v["f:duration"].c_str(), nullptr); d > 0) {
        long s = std::lround(d);
        char t[32];
        if (s >= 3600) std::snprintf(t, sizeof t, "%ld:%02ld:%02ld", s / 3600, s / 60 % 60, s % 60);
        else std::snprintf(t, sizeof t, "%ld:%02ld", s / 60, s % 60);
        len = t;
    }
    r.lines = row("Format:", name) +
              row("Quality:", lossless ? "lossless" : variable ? "variable bit rate" : c == "mp3" ? "constant bit rate" : "") +
              row("Bit rate:", rate.empty() ? "" : (variable || lossless ? "about " + rate : rate)) +
              row("Sound:", sound) + row("Length:", len) + row("Title:", v["tag:title"]) + row("Artist:", v["tag:artist"]) +
              row("Album:", v["tag:album"]);
    return r;
}

struct Job { std::string path; Info info; std::function<void(const Info &)> done; };

}  // namespace

void probe(const std::string &path, std::function<void(const Info &)> done) {
    GTask *t = g_task_new(nullptr, nullptr, [](GObject *, GAsyncResult *res, gpointer) {
        auto *j = static_cast<Job *>(g_task_get_task_data(G_TASK(res)));
        j->done(j->info);
    }, nullptr);
    g_task_set_task_data(t, new Job{path, {}, std::move(done)}, [](gpointer d) { delete static_cast<Job *>(d); });
    g_task_run_in_thread(t, [](GTask *k, gpointer, gpointer d, GCancellable *) {
        auto *j = static_cast<Job *>(d);
        j->info = read(j->path);
        g_task_return_boolean(k, TRUE);
    });
    g_object_unref(t);
}

}  // namespace audioinfo
