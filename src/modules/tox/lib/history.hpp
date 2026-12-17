// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// Historie zpráv: jeden textový soubor na kontakt, jeden řádek na záznam.
//
//   <unix čas> TAB <příznaky> TAB <obsah s escapovanými \\, \n, \r, \t>
//
// příznaky:  o|i            odchozí / příchozí text (jediná podoba ve verzi 0.1 → stále se čte)
//            [|I|F]         druh: obrázek / soubor (obsah = cesta \n velikost \n jméno [\n stav \n poznámka])
//            #<mid>         číslo odchozí zprávy, kterým se později označí doručení
//   řádek "d":  <čas> TAB d TAB <mid>   = zpráva <mid> byla doručena (append-only, nic se nepřepisuje)
//
// Adresář i soubory jsou jen pro uživatele (0700 / 0600).
#pragma once

#include <cctype>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <unordered_set>
#include <vector>

#include <sys/stat.h>

namespace tc {

/// Text from the network or from a file as valid UTF-8: every wrong byte (and a NUL) becomes U+FFFD. GTK and GLib
/// may crash on anything else.
inline std::string valid_utf8(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        const size_t n = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
        bool ok = c != 0 && n > 0 && i + n <= s.size();
        for (size_t k = 1; ok && k < n; ++k) {
            const unsigned char d = static_cast<unsigned char>(s[i + k]);
            ok = (d & 0xC0) == 0x80;
            if (k == 1)      // too long forms, surrogates, above U+10FFFF
                ok = ok && !(c == 0xE0 && d < 0xA0) && !(c == 0xED && d > 0x9F) && !(c == 0xF0 && d < 0x90) &&
                     !(c == 0xF4 && d > 0x8F);
        }
        if (ok) out.append(s, i, n);
        else out += "\xEF\xBF\xBD";
        i += ok ? n : 1;
    }
    return out;
}

struct HistoryEntry {
    enum class Kind { Text, Image, File, Call };   // Call: a missed call (older versions show its text)
    enum class FileState { Ok, Failed, Canceled };

    int64_t ts = 0;
    bool outgoing = false;
    Kind kind = Kind::Text;
    std::string text;            // Text: obsah zprávy; Image/File: zobrazované jméno
    uint64_t mid = 0;            // jen odchozí text: číslo pro potvrzení doručení (0 = bez)
    bool delivered = false;
    // Image / File
    std::string path;            // uložený / zdrojový soubor
    uint64_t size = 0;
    FileState file_state = FileState::Ok;
    std::string note;
};

class History {
public:
    explicit History(std::filesystem::path dir) : dir_(std::move(dir)) {
        std::error_code ec;
        std::filesystem::create_directories(dir_, ec);
        ::chmod(dir_.c_str(), 0700);
    }

    void append(const std::string& pk_hex, const HistoryEntry& e) const {
        std::string flags = e.outgoing ? "o" : "i";
        if (e.kind == HistoryEntry::Kind::Image) flags += "|I";
        else if (e.kind == HistoryEntry::Kind::File) flags += "|F";
        else if (e.kind == HistoryEntry::Kind::Call) flags += "|C";
        if (e.mid) flags += "#" + std::to_string(e.mid);
        std::string payload = e.text;
        if (e.kind == HistoryEntry::Kind::Image || e.kind == HistoryEntry::Kind::File) {
            payload = e.path + "\n" + std::to_string(e.size) + "\n" + e.text + "\n" +
                      std::to_string(static_cast<int>(e.file_state)) + "\n" + e.note;
        }
        write_line(pk_hex, std::to_string(e.ts) + "\t" + flags + "\t" + escape(payload) + "\n");
    }

    void mark_delivered(const std::string& pk_hex, uint64_t mid) const {
        write_line(pk_hex, "0\td\t" + std::to_string(mid) + "\n");
    }

    /// Posledních `max_last` záznamů (nejstarší první); značky doručení jsou už zapracované.
    std::vector<HistoryEntry> load(const std::string& pk_hex, size_t max_last = 200) const {
        std::ifstream in(file_for(pk_hex), std::ios::binary);
        std::deque<HistoryEntry> tail;
        std::unordered_set<uint64_t> delivered;
        std::string line;
        while (std::getline(in, line)) {
            const auto t1 = line.find('\t');
            const auto t2 = t1 == std::string::npos ? t1 : line.find('\t', t1 + 1);
            if (t2 == std::string::npos) continue;
            int64_t ts = 0;
            try { ts = std::stoll(line.substr(0, t1)); } catch (...) { continue; }
            const std::string flags = line.substr(t1 + 1, t2 - t1 - 1);
            const std::string payload = valid_utf8(unescape(line.substr(t2 + 1)));
            if (flags == "d") {
                try { delivered.insert(std::stoull(payload)); } catch (...) {}
                continue;
            }
            if (flags.empty() || (flags[0] != 'o' && flags[0] != 'i')) continue;
            HistoryEntry e;
            e.ts = ts;
            e.outgoing = flags[0] == 'o';
            size_t i = 1;
            if (i + 1 < flags.size() && flags[i] == '|') {
                e.kind = flags[i + 1] == 'I' ? HistoryEntry::Kind::Image
                         : flags[i + 1] == 'F' ? HistoryEntry::Kind::File
                         : flags[i + 1] == 'C' ? HistoryEntry::Kind::Call : HistoryEntry::Kind::Text;
                i += 2;
            }
            if (i < flags.size() && flags[i] == '#') {
                try { e.mid = std::stoull(flags.substr(i + 1)); } catch (...) {}
            }
            if (e.kind == HistoryEntry::Kind::Text || e.kind == HistoryEntry::Kind::Call) {
                e.text = payload;
            } else {
                std::vector<std::string> f = split_lines(payload);
                e.path = f.size() > 0 ? f[0] : "";
                try { e.size = f.size() > 1 ? std::stoull(f[1]) : 0; } catch (...) {}
                e.text = f.size() > 2 ? f[2] : "soubor";
                int st = 0;
                try { st = f.size() > 3 ? std::stoi(f[3]) : 0; } catch (...) {}
                e.file_state = st == 1 ? HistoryEntry::FileState::Failed
                               : st == 2 ? HistoryEntry::FileState::Canceled : HistoryEntry::FileState::Ok;
                e.note = f.size() > 4 ? f[4] : "";
            }
            tail.push_back(std::move(e));
            if (tail.size() > max_last + 1000) tail.pop_front();   // doručení se hledá i u starších, proto rezerva
        }
        for (auto& e : tail)
            if (e.mid && delivered.count(e.mid)) e.delivered = true;
        while (tail.size() > max_last) tail.pop_front();
        return {tail.begin(), tail.end()};
    }

    /// Poslední záznam (pro náhled v seznamu); prázdný ts = žádná historie.
    bool last(const std::string& pk_hex, HistoryEntry* out) const {
        auto v = load(pk_hex, 1);
        if (v.empty()) return false;
        *out = v.back();
        return true;
    }

    void remove(const std::string& pk_hex) const {
        std::error_code ec;
        std::filesystem::remove(file_for(pk_hex), ec);
    }

    void remove_all() const {
        std::error_code ec;
        for (auto& p : std::filesystem::directory_iterator(dir_, ec))
            if (p.path().extension() == ".log") std::filesystem::remove(p.path(), ec);
    }

    static std::string escape(const std::string& s) {
        std::string r;
        r.reserve(s.size());
        for (char c : s) {
            switch (c) {
                case '\\': r += "\\\\"; break;
                case '\n': r += "\\n"; break;
                case '\r': r += "\\r"; break;
                case '\t': r += "\\t"; break;
                default: r += c;
            }
        }
        return r;
    }

    static std::string unescape(const std::string& s) {
        std::string r;
        r.reserve(s.size());
        for (size_t i = 0; i < s.size(); i++) {
            if (s[i] == '\\' && i + 1 < s.size()) {
                switch (s[++i]) {
                    case 'n': r += '\n'; break;
                    case 'r': r += '\r'; break;
                    case 't': r += '\t'; break;
                    default: r += s[i];
                }
            } else {
                r += s[i];
            }
        }
        return r;
    }

private:
    static std::vector<std::string> split_lines(const std::string& s) {
        std::vector<std::string> out;
        size_t start = 0;
        while (true) {
            size_t nl = s.find('\n', start);
            if (nl == std::string::npos) {
                out.push_back(s.substr(start));
                break;
            }
            out.push_back(s.substr(start, nl - start));
            start = nl + 1;
        }
        return out;
    }

    void write_line(const std::string& pk_hex, const std::string& line) const {
        const auto path = file_for(pk_hex);
        const bool fresh = !std::filesystem::exists(path);
        std::ofstream out(path, std::ios::app | std::ios::binary);
        if (!out) return;
        out << line;
        out.close();
        if (fresh) ::chmod(path.c_str(), 0600);
    }

    std::filesystem::path file_for(const std::string& pk_hex) const {
        // pk_hex pochází z toxcore (jen hex znaky), přesto nepustit nic jiného do názvu souboru
        std::string safe;
        for (char c : pk_hex)
            if (std::isxdigit(static_cast<unsigned char>(c))) safe += c;
        return dir_ / (safe + ".log");
    }

    std::filesystem::path dir_;
};

}  // namespace tc
