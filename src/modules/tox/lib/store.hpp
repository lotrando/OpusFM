// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// Malá lokální úložiště klienta (bez GTK): přezdívky kontaktů, nastavení a čekající žádosti o přátelství.
// Soubory jsou textové (klíč TAB hodnota, s escapováním), zapisují se atomicky a jen pro uživatele (0600).
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

#include "history.hpp"

namespace tc {

class TsvStore {
public:
    explicit TsvStore(std::string path) : path_(std::move(path)) { load(); }

    bool has(const std::string& k) const { return map_.count(k) != 0; }
    std::string get(const std::string& k, const std::string& def = "") const {
        auto it = map_.find(k);
        return it == map_.end() ? def : it->second;
    }
    void set(const std::string& k, const std::string& v) {
        map_[k] = v;
        save();
    }
    void erase(const std::string& k) {
        if (map_.erase(k)) save();
    }
    void clear() {
        map_.clear();
        save();
    }
    const std::map<std::string, std::string>& all() const { return map_; }

private:
    void load() {
        std::ifstream in(path_, std::ios::binary);
        std::string line;
        while (std::getline(in, line)) {
            const auto t = line.find('\t');
            if (t == std::string::npos || t == 0) continue;
            map_[History::unescape(line.substr(0, t))] = valid_utf8(History::unescape(line.substr(t + 1)));
        }
    }

    void save() const {
        std::error_code ec;
        std::filesystem::create_directories(std::filesystem::path(path_).parent_path(), ec);
        const std::string tmp = path_ + ".tmp";
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (!out) return;
            for (const auto& [k, v] : map_) out << History::escape(k) << '\t' << History::escape(v) << '\n';
            out.close();
            if (!out) {                 // a full disk: the old file stays
                ::unlink(tmp.c_str());
                return;
            }
        }
        ::chmod(tmp.c_str(), 0600);
        std::rename(tmp.c_str(), path_.c_str());
    }

    std::string path_;
    std::map<std::string, std::string> map_;
};

/// Vlastní přezdívky kontaktů (Tox žádné přejmenování nemá, proto jen lokálně podle veřejného klíče).
class Aliases {
public:
    explicit Aliases(const std::string& dir) : s_(dir + "/aliases.tsv") {}
    std::string get(const std::string& pk) const {
        std::string a = s_.get(pk);
        return trim(a);
    }
    /// Prázdná přezdívka = vrátit původní jméno. Max 64 bajtů.
    void set(const std::string& pk, const std::string& alias) {
        std::string a = trim(alias);
        if (a.size() > 64) {
            size_t cut = 64;     // nerozřezat vícebajtový znak: ustoupit na jeho začátek
            while (cut > 0 && (static_cast<unsigned char>(a[cut]) & 0xC0) == 0x80) cut--;
            a.resize(cut);
        }
        if (a.empty()) s_.erase(pk);
        else s_.set(pk, a);
    }

private:
    static std::string trim(const std::string& s) {
        size_t b = s.find_first_not_of(" \t\r\n");
        if (b == std::string::npos) return {};
        return s.substr(b, s.find_last_not_of(" \t\r\n") - b + 1);
    }
    TsvStore s_;
};

struct Settings {
    explicit Settings(const std::string& dir) : s(dir + "/settings.tsv") {}

    bool get_bool(const std::string& k, bool def) const { return s.has(k) ? s.get(k) == "1" : def; }
    void set_bool(const std::string& k, bool v) { s.set(k, v ? "1" : "0"); }

    // Enter odešle zprávu (jinak zalomí řádek a odesílá Ctrl+Enter)
    bool enter_to_send() const { return get_bool("enter_to_send", true); }
    void set_enter_to_send(bool v) { set_bool("enter_to_send", v); }
    // Náhledy odkazů: stáhnou titulek a obrázek stránky, web tak uvidí tvoji IP adresu → ve výchozím stavu vypnuto
    bool link_previews() const { return get_bool("link_previews", false); }
    void set_link_previews(bool v) { set_bool("link_previews", v); }
    bool notifications() const { return get_bool("notifications", true); }
    void set_notifications(bool v) { set_bool("notifications", v); }
    // Zavřením okna aplikace běží dál (jinak by upozornění na zprávy přestala chodit)
    bool run_in_background() const { return get_bool("run_in_background", true); }
    void set_run_in_background(bool v) { set_bool("run_in_background", v); }

    TsvStore s;
};

/// Čekající žádosti o přátelství. Tox žádost znovu neposílá, proto se přežívající žádosti ukládají.
class PendingRequests {
public:
    struct Item {
        std::string pk, msg;
    };
    explicit PendingRequests(const std::string& dir) : s_(dir + "/requests.tsv") {}

    std::vector<Item> list() const {
        std::vector<Item> v;
        for (const auto& [pk, msg] : s_.all()) v.push_back({pk, msg});
        return v;
    }
    /// false = žádost od tohoto klíče už čeká
    bool add(const std::string& pk, const std::string& msg) {
        if (s_.has(pk)) return false;
        size_t cut = std::min<size_t>(msg.size(), 1024);     // never inside a character
        while (cut > 0 && cut < msg.size() && (static_cast<unsigned char>(msg[cut]) & 0xC0) == 0x80) cut--;
        s_.set(pk, msg.substr(0, cut));
        return true;
    }
    void remove(const std::string& pk) { s_.erase(pk); }

private:
    TsvStore s_;
};

}  // namespace tc
