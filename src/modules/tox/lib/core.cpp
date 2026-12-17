// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "core.hpp"
#include "history.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <thread>

#include <tox/tox.h>
#include <tox/toxav.h>
#include <tox/toxencryptsave.h>

namespace tc {

// ───────────────────────── pomocné funkce ─────────────────────────

static int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string to_hex(const uint8_t* data, size_t n) {
    static const char* d = "0123456789ABCDEF";
    std::string s;
    s.reserve(n * 2);
    for (size_t i = 0; i < n; i++) {
        s += d[data[i] >> 4];
        s += d[data[i] & 15];
    }
    return s;
}

bool from_hex(const std::string& hex, std::vector<uint8_t>& out) {
    out.clear();
    if (hex.size() % 2 != 0) return false;
    auto val = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < hex.size(); i += 2) {
        int hi = val(hex[i]), lo = val(hex[i + 1]);
        if (hi < 0 || lo < 0) return false;
        out.push_back(static_cast<uint8_t>(hi << 4 | lo));
    }
    return true;
}

std::string image_ext(const std::string& name) {
    size_t dot = name.find_last_of('.');
    if (dot == std::string::npos || dot + 1 >= name.size()) return {};
    std::string e = name.substr(dot + 1);
    for (auto& c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (e == "jpg" || e == "jpeg") return "jpg";
    if (e == "png" || e == "gif" || e == "webp") return e;
    return {};
}

bool image_magic_ok(const uint8_t* d, size_t n, const std::string& ext) {
    if (n < 12) return false;
    if (ext == "jpg") return d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF;
    if (ext == "png") return d[0] == 0x89 && d[1] == 'P' && d[2] == 'N' && d[3] == 'G';
    if (ext == "gif") return d[0] == 'G' && d[1] == 'I' && d[2] == 'F' && d[3] == '8';
    if (ext == "webp") return std::memcmp(d, "RIFF", 4) == 0 && std::memcmp(d + 8, "WEBP", 4) == 0;
    return false;
}

static std::string truncate_utf8(const std::string& s, size_t max_bytes) {
    if (s.size() <= max_bytes) return s;
    size_t cut = max_bytes;
    while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) --cut;
    return s.substr(0, cut);
}

// Zobrazované jméno přílohy: bez lomítek a řídicích znaků, max 120 bajtů (jako Android).
std::string clean_display_name(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (unsigned char c : in)
        out.push_back((c < 0x20 || c == 0x7F || c == '/' || c == '\\') ? '_' : static_cast<char>(c));
    size_t b = out.find_first_not_of(' ');
    if (b == std::string::npos) return "soubor";
    out = out.substr(b, out.find_last_not_of(' ') - b + 1);
    out = truncate_utf8(out, 120);
    return out.empty() ? std::string("soubor") : out;
}

// ".pdf" apod. podle zobrazovaného jména (jen krátká ASCII přípona), jinak "".
static std::string safe_ext(const std::string& name) {
    size_t dot = name.find_last_of('.');
    if (dot == std::string::npos || dot + 1 >= name.size()) return {};
    std::string e = name.substr(dot + 1);
    if (e.size() > 8) return {};
    for (auto& ch : e) {
        unsigned char u = static_cast<unsigned char>(ch);
        if (u >= 0x80 || !std::isalnum(u)) return {};
        ch = static_cast<char>(std::tolower(u));
    }
    return "." + e;
}

static bool read_file(const std::string& path, std::vector<uint8_t>& out) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    uint8_t buf[8192];
    size_t n;
    out.clear();
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) out.insert(out.end(), buf, buf + n);
    const bool ok = !std::ferror(f);
    std::fclose(f);
    return ok;
}

// Atomický zápis: do dočasného souboru, fsync, rename. Profil obsahuje privátní klíč → 0600.
static bool write_file_atomic(const std::string& path, const uint8_t* data, size_t size) {
    const std::string tmp = path + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return false;
    ::fchmod(::fileno(f), 0600);
    bool ok = std::fwrite(data, 1, size, f) == size && std::fflush(f) == 0 && ::fsync(::fileno(f)) == 0;
    ok = (std::fclose(f) == 0) && ok;
    if (!ok) {
        ::unlink(tmp.c_str());
        return false;
    }
    return std::rename(tmp.c_str(), path.c_str()) == 0;
}

static std::string resolve_ip(const std::string& host) {
    addrinfo hints;
    std::memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo* res = nullptr;
    if (getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0 || !res) return {};
    std::string ip;
    for (addrinfo* p = res; p && ip.empty(); p = p->ai_next) {
        char buf[INET6_ADDRSTRLEN];
        if (p->ai_family == AF_INET &&
            inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(p->ai_addr)->sin_addr, buf, sizeof(buf)))
            ip = buf;
    }
    for (addrinfo* p = res; p && ip.empty(); p = p->ai_next) {
        char buf[INET6_ADDRSTRLEN];
        if (p->ai_family == AF_INET6 &&
            inet_ntop(AF_INET6, &reinterpret_cast<sockaddr_in6*>(p->ai_addr)->sin6_addr, buf, sizeof(buf)))
            ip = buf;
    }
    freeaddrinfo(res);
    return ip;
}

// Výchozí bootstrap uzly (stejné jako v Android verzi).
struct BootNode {
    const char* host;
    uint16_t port;
    const char* key;
};
static const BootNode BOOT_NODES[] = {
    {"144.217.167.73", 33445, "7E5668E0EE09E19F320AD47902419331FFEE147BB3606769CFBE921A2A2FD34C"},
    {"tox.abilinski.com", 33445, "10C00EB250C3233E343E2AEBA07115A5C28920E9C8D29492F6D00B29049EDC7E"},
    {"node.toxbootstrap.org", 33445, "451C6B9B11DAF61336D8C5892BB00210EEFF3E9C58BE1827BFD442C163155B79"},
};

// DNS se překládá na pozadí (getaddrinfo může viset i sekundy a GUI nesmí zamrznout).
// Hotové IP si pak vyzvedne iterate() a zavolá tox_bootstrap ve vlákně, které smí na Tox sahat.
struct Core::BootShared {
    struct Resolved {
        std::string ip;
        uint16_t port;
        std::vector<uint8_t> key;
    };
    std::mutex m;
    std::vector<Resolved> ready;
    std::atomic<bool> running{false};
};

// Jeden probíhající přenos (příchozí / odchozí soubor nebo avatar).
struct Core::Xfer {
    Transfer t;
    uint32_t file_number = 0;
    FILE* fp = nullptr;
    bool avatar = false;
    std::vector<uint8_t> mem;      // avatar: odesílaná / přijímaná data
    int64_t last_emit_ms = 0;
};

static const int64_t kRingOutMs = 60 * 1000;
static const int64_t kRingInMs = 90 * 1000;
static const uint32_t kAudioKbps = 48;
static const uint32_t kRate = 48000;

// ───────────────────────── callbacky toxcore → Core ─────────────────────────

struct Trampolines {
    static Core* self(void* ud) { return static_cast<Core*>(ud); }

    static void request(Tox*, const uint8_t* pk, const uint8_t* msg, size_t len, void* ud) {
        Core* c = self(ud);
        if (c->cb.request)
            c->cb.request(to_hex(pk, TOX_PUBLIC_KEY_SIZE), valid_utf8(std::string(reinterpret_cast<const char*>(msg), len)));
    }

    static void message(Tox*, uint32_t fn, Tox_Message_Type type, const uint8_t* msg, size_t len, void* ud) {
        Core* c = self(ud);
        if (!c->cb.message) return;
        std::string text = valid_utf8(std::string(reinterpret_cast<const char*>(msg), len));
        if (type == TOX_MESSAGE_TYPE_ACTION) text = "/me " + text;
        c->cb.message(fn, text);
    }

    static void read_receipt(Tox*, uint32_t fn, uint32_t receipt, void* ud) {
        Core* c = self(ud);
        if (c->cb.read_receipt) c->cb.read_receipt(fn, receipt);
    }

    static void friend_name(Tox*, uint32_t fn, const uint8_t*, size_t, void* ud) {
        Core* c = self(ud);
        c->dirty_ = true;
        if (c->cb.friend_changed) c->cb.friend_changed(fn);
    }

    static void friend_status_message(Tox*, uint32_t fn, const uint8_t*, size_t, void* ud) {
        Core* c = self(ud);
        c->dirty_ = true;
        if (c->cb.friend_changed) c->cb.friend_changed(fn);
    }

    static void friend_status(Tox*, uint32_t fn, Tox_User_Status, void* ud) {
        Core* c = self(ud);
        if (c->cb.friend_changed) c->cb.friend_changed(fn);
    }

    static void friend_connection(Tox*, uint32_t fn, Tox_Connection status, void* ud) {
        Core* c = self(ud);
        c->on_friend_connection(fn, status != TOX_CONNECTION_NONE);
        if (c->cb.friend_changed) c->cb.friend_changed(fn);
    }

    static void friend_typing(Tox*, uint32_t fn, bool typing, void* ud) {
        Core* c = self(ud);
        if (c->cb.typing) c->cb.typing(fn, typing);
    }

    static void self_connection(Tox*, Tox_Connection status, void* ud) {
        Core* c = self(ud);
        c->connected_ = status != TOX_CONNECTION_NONE;
        if (c->cb.self_connection) c->cb.self_connection(c->connected_);
    }

    static void file_recv(Tox*, uint32_t fn, uint32_t file, uint32_t kind, uint64_t size, const uint8_t* name,
                          size_t nlen, void* ud) {
        self(ud)->on_file_recv(fn, file, kind, size,
                               name && nlen ? valid_utf8(std::string(reinterpret_cast<const char*>(name), nlen)) : std::string());
    }

    static void file_recv_chunk(Tox*, uint32_t fn, uint32_t file, uint64_t pos, const uint8_t* data, size_t len,
                                void* ud) {
        self(ud)->on_recv_chunk(fn, file, pos, data, len);
    }

    static void file_chunk_request(Tox*, uint32_t fn, uint32_t file, uint64_t pos, size_t len, void* ud) {
        self(ud)->on_chunk_request(fn, file, pos, len);
    }

    static void file_recv_control(Tox*, uint32_t fn, uint32_t file, Tox_File_Control control, void* ud) {
        self(ud)->on_file_control(fn, file, static_cast<int>(control));
    }

    static void av_call(ToxAV*, uint32_t fn, bool audio, bool video, void* ud) { self(ud)->on_call(fn, audio, video); }
    static void av_state(ToxAV*, uint32_t fn, uint32_t state, void* ud) { self(ud)->on_call_state(fn, state); }
    static void av_audio(ToxAV*, uint32_t fn, const int16_t* pcm, size_t n, uint8_t ch, uint32_t rate, void* ud) {
        self(ud)->on_audio(fn, pcm, n, ch, rate);
    }
};

// ───────────────────────── Core: start a konec ─────────────────────────

Core::Core(const Options& o) : profile_path_(o.profile_path), boot_(std::make_shared<BootShared>()) {
    data_dir_ = profile_path_.empty() ? std::string("/tmp/toxchat-nodata")
                                      : std::filesystem::path(profile_path_).parent_path().string();
    std::vector<uint8_t> savedata;

    // Konstruktor nemůže vracet hodnotu, proto makro: nastaví chybu a skončí.
#define FAIL(...) do { fail(__VA_ARGS__); return; } while (0)
    auto fail = [&](ErrorKind k, const std::string& msg) {
        error_kind_ = k;
        error_ = msg;
        profile_path_.clear();      // poškozený / nečitelný profil se nikdy nepřepisuje
        if (pass_key_) {
            tox_pass_key_free(pass_key_);
            pass_key_ = nullptr;
        }
    };

    if (!profile_path_.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(data_dir_, ec);
        ::chmod(data_dir_.c_str(), 0700);
        // One process for one profile: two would be online with the same Tox ID and overwrite each other's contacts.
        // The lock ends with the process, also after a crash. (A file system without locks: goes on without one.)
        lock_fd_ = ::open((data_dir_ + "/profile.lock").c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (lock_fd_ >= 0 && ::flock(lock_fd_, LOCK_EX | LOCK_NB) != 0 && errno == EWOULDBLOCK)
            FAIL(ErrorKind::Other, "the profile is already open in another running OpusFM. Quit that OpusFM, "
                                   "then try again here.");
        // Only a file that is not there means a new profile: one that cannot be read must never be replaced by a new one.
        struct stat st;
        if ((::stat(profile_path_.c_str(), &st) == 0 || errno != ENOENT) && !read_file(profile_path_, savedata))
            FAIL(ErrorKind::Other, "the profile could not be read (nothing was changed in it): " + profile_path_);
    }

    // Profil zašifrovaný heslem (toxencryptsave): odvodit klíč z uložené soli a dešifrovat.
    if (savedata.size() >= TOX_PASS_ENCRYPTION_EXTRA_LENGTH && std::memcmp(savedata.data(), "toxEsave", 8) == 0) {
        if (o.passphrase.empty()) FAIL(ErrorKind::NeedPassphrase, "The profile is encrypted with a password.");
        uint8_t salt[TOX_PASS_SALT_LENGTH];
        Tox_Err_Get_Salt se;
        Tox_Err_Key_Derivation ke;
        if (!tox_get_salt(savedata.data(), salt, &se))
            FAIL(ErrorKind::Invalid, "The encrypted profile is damaged: " + profile_path_);
        pass_key_ = tox_pass_key_derive_with_salt(reinterpret_cast<const uint8_t*>(o.passphrase.data()),
                                                  o.passphrase.size(), salt, &ke);
        if (!pass_key_) FAIL(ErrorKind::Other, "No key could be derived from the password (out of memory?).");
        std::vector<uint8_t> plain(savedata.size() - TOX_PASS_ENCRYPTION_EXTRA_LENGTH);
        Tox_Err_Decryption de;
        if (!tox_pass_key_decrypt(pass_key_, savedata.data(), savedata.size(), plain.data(), &de))
            FAIL(de == TOX_ERR_DECRYPTION_FAILED ? ErrorKind::WrongPassphrase : ErrorKind::Invalid,
                        de == TOX_ERR_DECRYPTION_FAILED ? "Wrong password." : "The encrypted profile is damaged.");
        savedata.swap(plain);
    }

    if (!savedata.empty()) {
        // toxcore bere i nesmysly jako "profil" a pak by je destruktor přepsal. Formát ověříme sami:
        // platný profil začíná 00 00 00 00 1F 1B ED 15.
        static const uint8_t kCookie[8] = {0, 0, 0, 0, 0x1F, 0x1B, 0xED, 0x15};
        if (savedata.size() < 8 || std::memcmp(savedata.data(), kCookie, 8) != 0)
            FAIL(ErrorKind::Invalid, "The file is not a valid Tox profile (nothing was changed in it): " + profile_path_);
    }
    new_profile_ = savedata.empty();

    // Záložní postup, když se nepodaří otevřít porty: (IPv6+UDP) → (jen IPv4+UDP) → (jen TCP přes relé).
    struct Attempt { bool ipv6, udp; };
    const Attempt attempts[] = {{o.ipv6, o.udp}, {false, o.udp}, {false, false}};
    Tox_Err_New nerr = TOX_ERR_NEW_OK;
    for (size_t i = 0; i < 3 && !tox_; i++) {
        if (i > 0 && nerr != TOX_ERR_NEW_PORT_ALLOC) break;
        if (i > 0 && attempts[i].ipv6 == attempts[i - 1].ipv6 && attempts[i].udp == attempts[i - 1].udp) continue;

        Tox_Err_Options_New oerr;
        Tox_Options* opts = tox_options_new(&oerr);
        if (!opts) FAIL(ErrorKind::Other, "The toxcore options could not be created.");
        tox_options_set_udp_enabled(opts, attempts[i].udp);
        tox_options_set_ipv6_enabled(opts, attempts[i].ipv6);
        tox_options_set_local_discovery_enabled(opts, o.local_discovery && attempts[i].udp);
        tox_options_set_start_port(opts, o.start_port);
        tox_options_set_end_port(opts, o.end_port);
        if (!savedata.empty()) {
            tox_options_set_savedata_type(opts, TOX_SAVEDATA_TYPE_TOX_SAVE);
            tox_options_set_savedata_data(opts, savedata.data(), savedata.size());
        }
        tox_ = tox_new(opts, &nerr);
        tox_options_free(opts);
    }
    if (!tox_)
        FAIL(nerr == TOX_ERR_NEW_LOAD_BAD_FORMAT ? ErrorKind::Invalid : ErrorKind::Other,
                    nerr == TOX_ERR_NEW_LOAD_BAD_FORMAT
                        ? "The profile file is damaged: " + profile_path_
                        : "toxcore could not be started (code " + std::to_string(static_cast<int>(nerr)) + ").");

    tox_callback_friend_request(tox_, Trampolines::request);
    tox_callback_friend_message(tox_, Trampolines::message);
    tox_callback_friend_read_receipt(tox_, Trampolines::read_receipt);
    tox_callback_friend_name(tox_, Trampolines::friend_name);
    tox_callback_friend_status_message(tox_, Trampolines::friend_status_message);
    tox_callback_friend_status(tox_, Trampolines::friend_status);
    tox_callback_friend_connection_status(tox_, Trampolines::friend_connection);
    tox_callback_friend_typing(tox_, Trampolines::friend_typing);
    tox_callback_self_connection_status(tox_, Trampolines::self_connection);
    tox_callback_file_recv(tox_, Trampolines::file_recv);
    tox_callback_file_recv_chunk(tox_, Trampolines::file_recv_chunk);
    tox_callback_file_chunk_request(tox_, Trampolines::file_chunk_request);
    tox_callback_file_recv_control(tox_, Trampolines::file_recv_control);

    Toxav_Err_New aerr;
    av_ = toxav_new(tox_, &aerr);     // hovory jsou volitelné, bez nich zprávy fungují dál
    if (av_) {
        toxav_callback_call(av_, Trampolines::av_call, this);
        toxav_callback_call_state(av_, Trampolines::av_state, this);
        toxav_callback_audio_receive_frame(av_, Trampolines::av_audio, this);
    }

    if (!profile_path_.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(attachments_dir(), ec);
        ::chmod(attachments_dir().c_str(), 0700);
        std::filesystem::create_directories(data_dir_ + "/avatars", ec);
        ::chmod((data_dir_ + "/avatars").c_str(), 0700);
        read_file(self_avatar_path(), self_avatar_);
        if (self_avatar_.size() > kMaxAvatarBytes) self_avatar_.clear();
    }

    if (new_profile_) {
        dirty_ = true;
        save();     // hned uložit, ať se Tox ID po dalším spuštění nezmění
    }
#undef FAIL
}

Core::~Core() {
    if (tox_) {
        save();
        if (av_) toxav_kill(av_);
        for (auto& x : xfers_)
            if (x->fp) std::fclose(x->fp);
        tox_kill(tox_);
    }
    if (pass_key_) tox_pass_key_free(pass_key_);
    if (lock_fd_ >= 0) ::close(lock_fd_);       // after the last save
}

void Core::iterate() {
    if (!tox_) return;
    std::vector<BootShared::Resolved> ready;
    {
        std::lock_guard<std::mutex> lock(boot_->m);
        ready.swap(boot_->ready);
    }
    for (const auto& r : ready) {
        tox_bootstrap(tox_, r.ip.c_str(), r.port, r.key.data(), nullptr);
        tox_add_tcp_relay(tox_, r.ip.c_str(), r.port, r.key.data(), nullptr);
    }
    tox_iterate(tox_, this);
    if (av_) {
        toxav_iterate(av_);
        av_housekeeping();
    }
}

uint32_t Core::interval_ms() const {
    if (!tox_) return 100;
    uint32_t i = tox_iteration_interval(tox_);
    if (av_) i = std::min(i, toxav_iteration_interval(av_));
    // hovor: audio rámce po 20 ms, smyčka musí běžet hustě
    if (call_state_ != CallState::Idle) i = std::max<uint32_t>(5, std::min<uint32_t>(i, 20));
    return i;
}

// ───────────────────────── profil ─────────────────────────

std::string Core::address_hex() const {
    uint8_t a[TOX_ADDRESS_SIZE];
    tox_self_get_address(tox_, a);
    return to_hex(a, sizeof(a));
}

std::string Core::dht_id_hex() const {
    uint8_t k[TOX_PUBLIC_KEY_SIZE];
    tox_self_get_dht_id(tox_, k);
    return to_hex(k, sizeof(k));
}

uint16_t Core::udp_port() const {
    Tox_Err_Get_Port e;
    return tox_self_get_udp_port(tox_, &e);
}

std::string Core::name() const {
    std::vector<uint8_t> n(tox_self_get_name_size(tox_));
    if (!n.empty()) tox_self_get_name(tox_, n.data());
    return std::string(n.begin(), n.end());
}

std::string Core::status_message() const {
    std::vector<uint8_t> n(tox_self_get_status_message_size(tox_));
    if (!n.empty()) tox_self_get_status_message(tox_, n.data());
    return std::string(n.begin(), n.end());
}

void Core::set_name(const std::string& name) {
    Tox_Err_Set_Info e;
    tox_self_set_name(tox_, reinterpret_cast<const uint8_t*>(name.data()), name.size(), &e);
    dirty_ = true;
}

void Core::set_status_message(const std::string& msg) {
    Tox_Err_Set_Info e;
    tox_self_set_status_message(tox_, reinterpret_cast<const uint8_t*>(msg.data()), msg.size(), &e);
    dirty_ = true;
}

Presence Core::presence() const {
    switch (tox_self_get_status(tox_)) {
        case TOX_USER_STATUS_AWAY: return Presence::Away;
        case TOX_USER_STATUS_BUSY: return Presence::Busy;
        default: return Presence::Online;
    }
}

void Core::set_presence(Presence p) {
    tox_self_set_status(tox_, p == Presence::Away   ? TOX_USER_STATUS_AWAY
                              : p == Presence::Busy ? TOX_USER_STATUS_BUSY
                                                    : TOX_USER_STATUS_NONE);
    dirty_ = true;
}

std::string Core::set_passphrase(const std::string& passphrase) {
    if (!tox_) return "Tox is not running.";
    if (passphrase.empty()) {
        if (pass_key_) tox_pass_key_free(pass_key_);
        pass_key_ = nullptr;
    } else {
        Tox_Err_Key_Derivation ke;
        Tox_Pass_Key* k = tox_pass_key_derive(reinterpret_cast<const uint8_t*>(passphrase.data()),
                                              passphrase.size(), &ke);
        if (!k) return "No key could be derived from the password.";
        if (pass_key_) tox_pass_key_free(pass_key_);
        pass_key_ = k;
    }
    dirty_ = true;
    return save() ? "" : "The profile could not be saved.";
}

// ───────────────────────── kontakty a zprávy ─────────────────────────

Friend Core::friend_info(uint32_t id) const {
    Friend f;
    f.id = id;
    Tox_Err_Friend_Query q;
    size_t n = tox_friend_get_name_size(tox_, id, &q);
    if (q == TOX_ERR_FRIEND_QUERY_OK && n > 0) {
        std::vector<uint8_t> b(n);
        if (tox_friend_get_name(tox_, id, b.data(), &q)) f.name = valid_utf8(std::string(b.begin(), b.end()));
    }
    n = tox_friend_get_status_message_size(tox_, id, &q);
    if (q == TOX_ERR_FRIEND_QUERY_OK && n > 0) {
        std::vector<uint8_t> b(n);
        if (tox_friend_get_status_message(tox_, id, b.data(), &q)) f.status_message = valid_utf8(std::string(b.begin(), b.end()));
    }
    uint8_t pk[TOX_PUBLIC_KEY_SIZE];
    Tox_Err_Friend_Get_Public_Key pe;
    if (tox_friend_get_public_key(tox_, id, pk, &pe)) f.pk_hex = to_hex(pk, sizeof(pk));
    Tox_Err_Friend_Query ce;
    f.online = tox_friend_get_connection_status(tox_, id, &ce) != TOX_CONNECTION_NONE;
    Tox_Err_Friend_Query se;
    switch (tox_friend_get_status(tox_, id, &se)) {
        case TOX_USER_STATUS_AWAY: f.presence = Presence::Away; break;
        case TOX_USER_STATUS_BUSY: f.presence = Presence::Busy; break;
        default: f.presence = Presence::Online;
    }
    return f;
}

std::vector<Friend> Core::friends() const {
    std::vector<uint32_t> ids(tox_self_get_friend_list_size(tox_));
    if (!ids.empty()) tox_self_get_friend_list(tox_, ids.data());
    std::vector<Friend> out;
    out.reserve(ids.size());
    for (uint32_t id : ids) out.push_back(friend_info(id));
    return out;
}

std::string Core::add_friend(const std::string& address_hex, const std::string& message, uint32_t* out_id) {
    std::vector<uint8_t> addr;
    if (!from_hex(address_hex, addr) || addr.size() != TOX_ADDRESS_SIZE)
        return "A Tox ID has exactly 76 hexadecimal characters.";
    if (message.empty()) return "Write a message to introduce yourself to the contact.";
    Tox_Err_Friend_Add err;
    uint32_t id = tox_friend_add(tox_, addr.data(), reinterpret_cast<const uint8_t*>(message.data()),
                                 message.size(), &err);
    switch (err) {
        case TOX_ERR_FRIEND_ADD_OK:
            dirty_ = true;
            if (out_id) *out_id = id;
            return "";
        case TOX_ERR_FRIEND_ADD_OWN_KEY: return "That is your own Tox ID.";
        case TOX_ERR_FRIEND_ADD_ALREADY_SENT: return "This contact is already in your list.";
        case TOX_ERR_FRIEND_ADD_BAD_CHECKSUM:
            return "Invalid Tox ID (wrong checksum). Check that it was copied whole.";
        case TOX_ERR_FRIEND_ADD_SET_NEW_NOSPAM:
            return "You already have this contact, but its Tox ID has a changed nospam. Delete it and add it again.";
        case TOX_ERR_FRIEND_ADD_TOO_LONG: return "The message of the request is too long.";
        case TOX_ERR_FRIEND_ADD_NO_MESSAGE: return "Write a message to introduce yourself to the contact.";
        default: return "The contact could not be added.";
    }
}

std::string Core::accept_request(const std::string& pk_hex, uint32_t* out_id) {
    std::vector<uint8_t> pk;
    if (!from_hex(pk_hex, pk) || pk.size() != TOX_PUBLIC_KEY_SIZE) return "Invalid key.";
    Tox_Err_Friend_Add err;
    uint32_t id = tox_friend_add_norequest(tox_, pk.data(), &err);
    if (err != TOX_ERR_FRIEND_ADD_OK) return "The request could not be accepted.";
    dirty_ = true;
    if (out_id) *out_id = id;
    return "";
}

void Core::remove_friend(uint32_t id) {
    fail_transfers_of(id, "The contact was deleted.");
    Tox_Err_Friend_Delete e;
    tox_friend_delete(tox_, id, &e);
    dirty_ = true;
}

std::string Core::send_message(uint32_t id, const std::string& text, uint32_t* receipt) {
    if (text.empty()) return "Empty message.";
    const size_t max = tox_max_message_length();
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = std::min(text.size(), pos + max);
        // nedělit uprostřed vícebajtového UTF-8 znaku
        while (end < text.size() && end > pos && (static_cast<uint8_t>(text[end]) & 0xC0) == 0x80) end--;
        if (end == pos) end = std::min(text.size(), pos + max);
        Tox_Err_Friend_Send_Message e;
        uint32_t r = tox_friend_send_message(tox_, id, TOX_MESSAGE_TYPE_NORMAL,
                                             reinterpret_cast<const uint8_t*>(text.data()) + pos, end - pos, &e);
        switch (e) {
            case TOX_ERR_FRIEND_SEND_MESSAGE_OK:
                if (receipt) *receipt = r;
                break;
            case TOX_ERR_FRIEND_SEND_MESSAGE_FRIEND_NOT_CONNECTED:
                return "The contact is offline – the message cannot be sent now.";
            case TOX_ERR_FRIEND_SEND_MESSAGE_SENDQ: return "The send queue is full, try again in a moment.";
            case TOX_ERR_FRIEND_SEND_MESSAGE_EMPTY: return "Empty message.";
            default: return "The message could not be sent.";
        }
        pos = end;
    }
    return "";
}

void Core::set_typing(uint32_t id, bool typing) {
    Tox_Err_Set_Typing e;
    tox_self_set_typing(tox_, id, typing, &e);
}

// ───────────────────────── soubory, obrázky, avatary ─────────────────────────

Core::Xfer* Core::find_xfer(uint32_t fn, uint32_t file, bool outgoing) {
    for (auto& x : xfers_)
        if (x->t.friend_id == fn && x->file_number == file && x->t.outgoing == outgoing) return x.get();
    return nullptr;
}

void Core::emit_progress(Xfer* x, bool force) {
    if (x->avatar || !cb.transfer) return;
    const int64_t t = now_ms();
    if (!force && t - x->last_emit_ms < 150) return;
    x->last_emit_ms = t;
    cb.transfer(x->t);
}

void Core::end_xfer(Xfer* x, Transfer::State st, const std::string& note) {
    x->t.state = st;
    x->t.note = note;
    if (x->fp) {
        std::fclose(x->fp);
        x->fp = nullptr;
    }
    // nedokončený přijatý soubor se maže
    if (!x->t.outgoing && !x->avatar && st != Transfer::State::Finished && !x->t.path.empty()) {
        std::error_code ec;
        std::filesystem::remove(x->t.path, ec);
    }
    Transfer snapshot = x->t;
    const bool avatar = x->avatar;
    xfers_.erase(std::remove_if(xfers_.begin(), xfers_.end(), [x](const std::unique_ptr<Xfer>& p) { return p.get() == x; }),
                 xfers_.end());
    if (!avatar && cb.transfer) cb.transfer(snapshot);
}

void Core::fail_transfers_of(uint32_t fn, const std::string& why) {
    std::vector<Xfer*> victims;
    for (auto& x : xfers_)
        if (x->t.friend_id == fn) victims.push_back(x.get());
    for (Xfer* x : victims) end_xfer(x, Transfer::State::Failed, why);
}

std::string Core::avatar_path(const std::string& pk_hex) const {
    if (pk_hex.size() != 64) return {};
    const std::string p = data_dir_ + "/avatars/" + pk_hex + ".png";
    return std::filesystem::exists(p) ? p : std::string();
}

std::string Core::self_avatar_path() const { return data_dir_ + "/avatars/self.png"; }

void Core::on_friend_connection(uint32_t fn, bool online) {
    if (online) {
        send_avatar_to(fn, false);
    } else {
        fail_transfers_of(fn, "The contact went offline.");
        if (call_state_ != CallState::Idle && call_friend_ == static_cast<int>(fn)) {
            set_call_state(CallState::Idle, 0);
            if (cb.call_changed) cb.call_changed();
        }
    }
}

void Core::send_avatar_to(uint32_t fn, bool allow_empty) {
    if (!tox_ || (self_avatar_.empty() && !allow_empty)) return;
    Tox_Err_Friend_Query q;
    if (tox_friend_get_connection_status(tox_, fn, &q) == TOX_CONNECTION_NONE) return;

    // jen předchozí přenos avataru k tomuto kontaktu (ostatní přenosy zůstávají)
    for (auto& x : xfers_)
        if (x->avatar && x->t.outgoing && x->t.friend_id == fn) {
            Tox_Err_File_Control ce;
            tox_file_control(tox_, fn, x->file_number, TOX_FILE_CONTROL_CANCEL, &ce);
            end_xfer(x.get(), Transfer::State::Canceled, "");
            break;
        }

    uint8_t id[TOX_FILE_ID_LENGTH];
    uint8_t* idp = nullptr;
    if (!self_avatar_.empty() && tox_hash(id, self_avatar_.data(), self_avatar_.size())) idp = id;
    static const char name[] = "avatar.png";
    Tox_Err_File_Send e;
    uint32_t file = tox_file_send(tox_, fn, TOX_FILE_KIND_AVATAR, self_avatar_.size(), idp,
                                  reinterpret_cast<const uint8_t*>(name), sizeof(name) - 1, &e);
    if (e != TOX_ERR_FILE_SEND_OK) return;
    auto x = std::make_unique<Xfer>();
    x->avatar = true;
    x->file_number = file;
    x->t.friend_id = fn;
    x->t.outgoing = true;
    x->t.size = self_avatar_.size();
    x->mem = self_avatar_;
    xfers_.push_back(std::move(x));
}

void Core::broadcast_avatar() {
    std::vector<uint32_t> ids(tox_self_get_friend_list_size(tox_));
    if (!ids.empty()) tox_self_get_friend_list(tox_, ids.data());
    for (uint32_t id : ids) send_avatar_to(id, true);
}

std::string Core::set_self_avatar(const std::string& path) {
    if (!tox_) return "Tox is not running.";
    std::vector<uint8_t> data;
    if (!path.empty()) {
        if (!read_file(path, data) || data.empty()) return "The file could not be read.";
        if (data.size() > kMaxAvatarBytes) return "The avatar is too big (max 64 KB).";
        bool ok = false;
        for (const char* e : {"jpg", "png", "gif", "webp"}) ok = ok || image_magic_ok(data.data(), data.size(), e);
        if (!ok) return "The file is not a valid picture (png, jpg, gif, webp).";
    }
    std::error_code ec;
    std::filesystem::create_directories(data_dir_ + "/avatars", ec);
    if (data.empty()) {
        std::filesystem::remove(self_avatar_path(), ec);
    } else if (!write_file_atomic(self_avatar_path(), data.data(), data.size())) {
        return "The avatar could not be saved.";
    }
    self_avatar_ = std::move(data);
    broadcast_avatar();
    return "";
}

void Core::on_file_recv(uint32_t fn, uint32_t file, uint32_t kind, uint64_t size, const std::string& raw_name) {
    auto cancel = [&] {
        Tox_Err_File_Control e;
        tox_file_control(tox_, fn, file, TOX_FILE_CONTROL_CANCEL, &e);
    };
    auto resume = [&] {
        Tox_Err_File_Control e;
        tox_file_control(tox_, fn, file, TOX_FILE_CONTROL_RESUME, &e);
    };
    const Friend f = friend_info(fn);
    if (f.pk_hex.empty()) return cancel();

    // ── avatar ──
    if (kind == TOX_FILE_KIND_AVATAR) {
        const std::string ap = data_dir_ + "/avatars/" + f.pk_hex + ".png";
        if (size == 0) {                       // kontakt avatar odstranil
            std::error_code ec;
            std::filesystem::remove(ap, ec);
            if (cb.avatar_changed) cb.avatar_changed(fn);
            return cancel();
        }
        if (size > kMaxAvatarBytes) return cancel();
        // už ho máme? (porovnání hashe)
        uint8_t id[TOX_FILE_ID_LENGTH];
        Tox_Err_File_Get ge;
        std::vector<uint8_t> existing;
        if (tox_file_get_file_id(tox_, fn, file, id, &ge) && read_file(ap, existing) && !existing.empty()) {
            uint8_t h[TOX_HASH_LENGTH];
            if (tox_hash(h, existing.data(), existing.size()) && std::memcmp(h, id, TOX_HASH_LENGTH) == 0)
                return cancel();
        }
        auto x = std::make_unique<Xfer>();
        x->avatar = true;
        x->file_number = file;
        x->t.friend_id = fn;
        x->t.pk_hex = f.pk_hex;
        x->t.size = size;
        x->mem.reserve(static_cast<size_t>(size));
        xfers_.push_back(std::move(x));
        return resume();
    }

    if (kind != TOX_FILE_KIND_DATA) return cancel();    // jiné druhy nepřijímáme

    // ── obrázek / soubor ──
    const std::string display = clean_display_name(raw_name);
    const std::string ext = image_ext(display);
    const bool image = !ext.empty() && size >= 12 && size <= kMaxImageBytes;
    if (size == 0 || size > kMaxFileBytes) return cancel();

    size_t count = 0;
    uint64_t inflight_images = 0;
    for (auto& x : xfers_) {
        if (x->avatar || x->t.outgoing) continue;
        if (x->t.friend_id == fn) ++count;
        if (x->t.image) inflight_images += x->t.size;
    }
    if (count >= kMaxInflightPerFriend) return cancel();
    if (image && inflight_images + size > kMaxInflightImageBytes) return cancel();

    auto x = std::make_unique<Xfer>();
    x->file_number = file;
    x->t.uid = (static_cast<uint64_t>(::time(nullptr)) << 20) | (++uid_counter_ & 0xFFFFF);
    x->t.friend_id = fn;
    x->t.pk_hex = f.pk_hex;
    x->t.outgoing = false;
    x->t.image = image;
    x->t.name = display;
    x->t.size = size;
    // uloženo pod vlastním jménem (nikdy pod jménem od protistrany) – žádné procházení adresáři
    x->t.path = attachments_dir() + "/" + std::to_string(x->t.uid) + (image ? "." + ext : safe_ext(display));
    // vlastní složka (OpusFM): čitelné jméno souboru, očištěné (bez lomítek, bez tečky na začátku), nikdy nepřepíše
    // existující soubor (" (2)" před příponou)
    if (received_dir) {
        const std::string dir = received_dir(f.pk_hex);
        std::error_code ec;
        if (!dir.empty() && (std::filesystem::create_directories(dir, ec), std::filesystem::is_directory(dir, ec))) {
            std::string name = display;
            if (name.empty() || name[0] == '.') name = "_" + name;
            const size_t dot = name.find_last_of('.');
            const std::string stem = dot == std::string::npos || dot == 0 ? name : name.substr(0, dot);
            const std::string tail = dot == std::string::npos || dot == 0 ? "" : name.substr(dot);
            std::string p = dir + "/" + name;
            for (int n = 2; std::filesystem::exists(std::filesystem::symlink_status(p, ec)) && n < 1000; ++n)
                p = dir + "/" + stem + " (" + std::to_string(n) + ")" + tail;
            x->t.path = p;
        }
    }
    struct statvfs vfs;                 // room on the disk the file goes to
    if (statvfs(std::filesystem::path(x->t.path).parent_path().c_str(), &vfs) == 0) {
        const uint64_t avail = static_cast<uint64_t>(vfs.f_bavail) * static_cast<uint64_t>(vfs.f_frsize);
        if (avail < size + kMinFreeBytes) return cancel();
    }
    // always a new file, never through a link: what is there already stays as it is
    const int fd = ::open(x->t.path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    x->fp = fd >= 0 ? ::fdopen(fd, "wb") : nullptr;
    if (!x->fp) {
        if (fd >= 0) ::close(fd);
        return cancel();
    }
    Xfer* raw = x.get();
    xfers_.push_back(std::move(x));
    emit_progress(raw, true);
    resume();
}

void Core::on_recv_chunk(uint32_t fn, uint32_t file, uint64_t pos, const uint8_t* data, size_t len) {
    Xfer* x = find_xfer(fn, file, false);
    if (!x) return;

    if (x->avatar) {
        if (len == 0) {                          // hotovo
            const std::string ap = data_dir_ + "/avatars/" + x->t.pk_hex + ".png";
            bool ok = false;
            for (const char* e : {"jpg", "png", "gif", "webp"})
                ok = ok || image_magic_ok(x->mem.data(), x->mem.size(), e);
            const bool good = ok && write_file_atomic(ap, x->mem.data(), x->mem.size());
            end_xfer(x, good ? Transfer::State::Finished : Transfer::State::Failed, "");
            if (good && cb.avatar_changed) cb.avatar_changed(fn);
            return;
        }
        if (pos + len > kMaxAvatarBytes || pos != x->mem.size()) {
            Tox_Err_File_Control e;
            tox_file_control(tox_, fn, file, TOX_FILE_CONTROL_CANCEL, &e);
            end_xfer(x, Transfer::State::Failed, "Invalid avatar.");
            return;
        }
        x->mem.insert(x->mem.end(), data, data + len);
        return;
    }

    if (len == 0) {                              // hotovo
        if (x->fp) {                             // the last data goes to the disk here: it may be full
            const bool written = std::fclose(x->fp) == 0;
            x->fp = nullptr;
            if (!written) {
                end_xfer(x, Transfer::State::Failed, "The file could not be written to the disk.");
                return;
            }
        }
        if (x->t.image) {                        // obsah musí opravdu vypadat jako obrázek dané přípony
            std::vector<uint8_t> head;
            read_file(x->t.path, head);
            if (!image_magic_ok(head.data(), head.size(), image_ext(x->t.path))) {
                end_xfer(x, Transfer::State::Failed, "The file is not a valid picture.");
                return;
            }
        }
        x->t.done = x->t.size;
        end_xfer(x, Transfer::State::Finished, "");
        return;
    }
    if (!x->fp || pos + len > x->t.size || std::fseek(x->fp, static_cast<long>(pos), SEEK_SET) != 0 ||
        std::fwrite(data, 1, len, x->fp) != len) {
        Tox_Err_File_Control e;
        tox_file_control(tox_, fn, file, TOX_FILE_CONTROL_CANCEL, &e);
        end_xfer(x, Transfer::State::Failed, "The file could not be written to the disk.");
        return;
    }
    x->t.done = std::max<uint64_t>(x->t.done, pos + len);
    emit_progress(x, false);
}

void Core::on_chunk_request(uint32_t fn, uint32_t file, uint64_t pos, size_t len) {
    Xfer* x = find_xfer(fn, file, true);
    if (!x) return;
    if (len == 0) {                              // druhá strana má vše
        x->t.done = x->t.size;
        end_xfer(x, Transfer::State::Finished, "");
        return;
    }
    std::vector<uint8_t> buf(len);
    if (x->avatar) {
        if (pos + len > x->mem.size()) return end_xfer(x, Transfer::State::Failed, "");
        std::memcpy(buf.data(), x->mem.data() + pos, len);
    } else {
        if (!x->fp || std::fseek(x->fp, static_cast<long>(pos), SEEK_SET) != 0 ||
            std::fread(buf.data(), 1, len, x->fp) != len) {
            Tox_Err_File_Control e;
            tox_file_control(tox_, fn, file, TOX_FILE_CONTROL_CANCEL, &e);
            return end_xfer(x, Transfer::State::Failed, "The file could not be read.");
        }
    }
    Tox_Err_File_Send_Chunk e;
    if (!tox_file_send_chunk(tox_, fn, file, pos, buf.data(), len, &e)) {
        if (e == TOX_ERR_FILE_SEND_CHUNK_SENDQ) return;     // fronta plná – toxcore si chunk vyžádá znovu
        return end_xfer(x, Transfer::State::Failed, "Sending failed.");
    }
    x->t.done = std::max<uint64_t>(x->t.done, pos + len);
    emit_progress(x, false);
}

void Core::on_file_control(uint32_t fn, uint32_t file, int control) {
    if (control != TOX_FILE_CONTROL_CANCEL) return;
    // zrušil protistrana: může jít o příchozí i odchozí přenos se stejným číslem
    for (bool outgoing : {false, true})
        if (Xfer* x = find_xfer(fn, file, outgoing)) {
            end_xfer(x, Transfer::State::Canceled, "Cancelled by the other side.");
            return;
        }
}

std::string Core::send_file(uint32_t id, const std::string& path, Transfer* out) {
    if (!tox_) return "Tox is not running.";
    const Friend f = friend_info(id);
    if (f.pk_hex.empty()) return "The contact does not exist.";
    if (!f.online) return "The contact is offline – files can be sent only while it is online.";

    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) return "That is not a file.";
    const uint64_t size = std::filesystem::file_size(path, ec);
    if (ec || size == 0) return "The file is empty or its size could not be found out.";
    if (size > kMaxFileBytes) return "The file is too big (max 64 MB).";

    const std::string base = clean_display_name(std::filesystem::path(path).filename().string());
    const std::string name = truncate_utf8(base, TOX_MAX_FILENAME_LENGTH);
    const std::string ext = image_ext(name);
    const bool image = !ext.empty() && size >= 12 && size <= kMaxImageBytes;
    if (image) {
        std::vector<uint8_t> head;
        FILE* hf = std::fopen(path.c_str(), "rb");
        if (!hf) return "The file could not be opened.";
        head.resize(16);
        head.resize(std::fread(head.data(), 1, head.size(), hf));
        std::fclose(hf);
        if (!image_magic_ok(head.data(), head.size(), ext)) return "The file is not a valid picture.";
    }

    size_t count = 0;
    for (auto& x : xfers_)
        if (!x->avatar && x->t.outgoing && x->t.friend_id == id) ++count;
    if (count >= kMaxInflightPerFriend) return "Too many transfers are running, wait until some of them are done.";

    FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp) return "The file could not be opened.";
    Tox_Err_File_Send e;
    uint32_t file = tox_file_send(tox_, id, TOX_FILE_KIND_DATA, size, nullptr,
                                  reinterpret_cast<const uint8_t*>(name.data()), name.size(), &e);
    if (e != TOX_ERR_FILE_SEND_OK) {
        std::fclose(fp);
        return "Sending the file failed (too many transfers?).";
    }
    auto x = std::make_unique<Xfer>();
    x->file_number = file;
    x->fp = fp;
    x->t.uid = (static_cast<uint64_t>(::time(nullptr)) << 20) | (++uid_counter_ & 0xFFFFF);
    x->t.friend_id = id;
    x->t.pk_hex = f.pk_hex;
    x->t.outgoing = true;
    x->t.image = image;
    x->t.name = name;
    x->t.path = path;
    x->t.size = size;
    if (out) *out = x->t;
    Xfer* raw = x.get();
    xfers_.push_back(std::move(x));
    emit_progress(raw, true);
    return "";
}

void Core::cancel_transfer(uint64_t uid) {
    for (auto& x : xfers_)
        if (x->t.uid == uid && !x->avatar) {
            Tox_Err_File_Control e;
            tox_file_control(tox_, x->t.friend_id, x->file_number, TOX_FILE_CONTROL_CANCEL, &e);
            end_xfer(x.get(), Transfer::State::Canceled, "Cancelled.");
            return;
        }
}

// ───────────────────────── hovory (ToxAV) ─────────────────────────

void Core::set_call_state(CallState s, uint32_t fn) {
    call_state_ = s;
    call_friend_ = s == CallState::Idle ? -1 : static_cast<int>(fn);
    call_since_ms_ = now_ms();
    if (s == CallState::Active) call_active_ms_ = call_since_ms_;
}

// Příchozí hovor. Tady se NESMÍ volat toxav_answer / toxav_call_control; případné odmítnutí
// (už jeden hovor probíhá) se vyřídí v av_housekeeping po návratu z toxav_iterate.
void Core::on_call(uint32_t fn, bool audio, bool) {
    if (call_state_ == CallState::Idle && audio) {
        set_call_state(CallState::Incoming, fn);
        if (cb.call_changed) cb.call_changed();
    } else {
        call_cancel_.push_back(fn);
    }
}

void Core::on_call_state(uint32_t fn, uint32_t state) {
    if (call_state_ == CallState::Idle || static_cast<int>(fn) != call_friend_) return;
    if (state & (TOXAV_FRIEND_CALL_STATE_FINISHED | TOXAV_FRIEND_CALL_STATE_ERROR)) {
        set_call_state(CallState::Idle, 0);
        if (cb.call_changed) cb.call_changed();
    } else if (call_state_ == CallState::Outgoing &&
               (state & (TOXAV_FRIEND_CALL_STATE_SENDING_A | TOXAV_FRIEND_CALL_STATE_ACCEPTING_A))) {
        set_call_state(CallState::Active, fn);
        if (cb.call_changed) cb.call_changed();
    }
}

// Přijatý zvuk → mono 48 kHz. Jiné kmitočty (16/24 kHz od jiných klientů) se lineárně převzorkují.
void Core::on_audio(uint32_t fn, const int16_t* pcm, size_t n, uint8_t ch, uint32_t rate) {
    if (!pcm || n == 0 || ch == 0 || rate == 0 || !cb.call_audio) return;
    if ((call_state_ != CallState::Active && call_state_ != CallState::Outgoing) || static_cast<int>(fn) != call_friend_)
        return;
    std::vector<int16_t> mono(n);
    if (ch == 1) {
        std::memcpy(mono.data(), pcm, n * sizeof(int16_t));
    } else {
        for (size_t i = 0; i < n; i++) {
            int sum = 0;
            for (uint8_t c = 0; c < ch; c++) sum += pcm[i * ch + c];
            mono[i] = static_cast<int16_t>(sum / ch);
        }
    }
    if (rate == kRate) return cb.call_audio(mono.data(), mono.size());
    const size_t out_n = static_cast<size_t>(static_cast<uint64_t>(n) * kRate / rate);
    if (out_n == 0) return;
    std::vector<int16_t> out(out_n);
    for (size_t j = 0; j < out_n; j++) {
        double src = static_cast<double>(j) * rate / kRate;
        size_t i0 = static_cast<size_t>(src);
        size_t i1 = i0 + 1 < n ? i0 + 1 : i0;
        double frac = src - static_cast<double>(i0);
        out[j] = static_cast<int16_t>(mono[i0] * (1.0 - frac) + mono[i1] * frac);
    }
    cb.call_audio(out.data(), out.size());
}

// Po každém toxav_iterate: odmítnutá druhá volání a vypršelé vyzvánění.
void Core::av_housekeeping() {
    std::vector<uint32_t> cancels;
    cancels.swap(call_cancel_);
    for (uint32_t fn : cancels) {
        Toxav_Err_Call_Control e;
        toxav_call_control(av_, fn, TOXAV_CALL_CONTROL_CANCEL, &e);
    }
    const int64_t now = now_ms();
    if ((call_state_ == CallState::Incoming && now - call_since_ms_ > kRingInMs) ||
        (call_state_ == CallState::Outgoing && now - call_since_ms_ > kRingOutMs)) {
        const uint32_t fn = static_cast<uint32_t>(call_friend_);
        set_call_state(CallState::Idle, 0);
        Toxav_Err_Call_Control e;
        toxav_call_control(av_, fn, TOXAV_CALL_CONTROL_CANCEL, &e);
        if (cb.call_changed) cb.call_changed();
    }
}

std::string Core::call(uint32_t id) {
    if (!av_) return "Calls are not available.";
    if (call_state_ != CallState::Idle) return "Another call is already running.";
    if (!friend_info(id).online) return "The contact is offline.";
    Toxav_Err_Call e;
    if (!toxav_call(av_, id, kAudioKbps, 0, &e)) {
        switch (e) {
            case TOXAV_ERR_CALL_FRIEND_NOT_CONNECTED: return "The contact is offline.";
            case TOXAV_ERR_CALL_FRIEND_ALREADY_IN_CALL: return "A call with this contact is already running.";
            default: return "The call could not be started.";
        }
    }
    set_call_state(CallState::Outgoing, id);
    if (cb.call_changed) cb.call_changed();
    return "";
}

std::string Core::call_answer() {
    if (!av_) return "Calls are not available.";
    if (call_state_ != CallState::Incoming) return "No incoming call.";
    const uint32_t fn = static_cast<uint32_t>(call_friend_);
    Toxav_Err_Answer e;
    if (!toxav_answer(av_, fn, kAudioKbps, 0, &e)) {
        set_call_state(CallState::Idle, 0);
        if (cb.call_changed) cb.call_changed();
        return "The call could not be answered.";
    }
    set_call_state(CallState::Active, fn);
    if (cb.call_changed) cb.call_changed();
    return "";
}

void Core::call_hangup() {
    if (!av_ || call_state_ == CallState::Idle) return;
    const uint32_t fn = static_cast<uint32_t>(call_friend_);
    set_call_state(CallState::Idle, 0);
    Toxav_Err_Call_Control e;
    toxav_call_control(av_, fn, TOXAV_CALL_CONTROL_CANCEL, &e);
    if (cb.call_changed) cb.call_changed();
}

bool Core::call_send_audio(const int16_t* pcm, size_t samples) {
    if (!av_ || call_state_ != CallState::Active || !pcm || samples == 0) return false;
    Toxav_Err_Send_Frame e;
    return toxav_audio_send_frame(av_, static_cast<uint32_t>(call_friend_), pcm, samples, 1, kRate, &e);
}

// ───────────────────────── síť a ukládání ─────────────────────────

void Core::bootstrap_default() {
    if (!tox_ || boot_->running.exchange(true)) return;
    auto shared = boot_;    // vlákno drží vlastní kopii, takže přežije i zničení Core
    std::thread([shared]() {
        for (const auto& n : BOOT_NODES) {
            std::string ip = resolve_ip(n.host);
            std::vector<uint8_t> key;
            if (ip.empty() || !from_hex(n.key, key)) continue;
            std::lock_guard<std::mutex> lock(shared->m);
            shared->ready.push_back({ip, n.port, key});
        }
        shared->running = false;
    }).detach();
}

bool Core::bootstrap_node(const std::string& host, uint16_t port, const std::string& key_hex) {
    std::vector<uint8_t> key;
    if (!tox_ || !from_hex(key_hex, key) || key.size() != TOX_PUBLIC_KEY_SIZE) return false;
    bool ok = tox_bootstrap(tox_, host.c_str(), port, key.data(), nullptr);
    tox_add_tcp_relay(tox_, host.c_str(), port, key.data(), nullptr);
    return ok;
}

bool Core::save() {
    if (!tox_ || profile_path_.empty()) return false;
    std::vector<uint8_t> data(tox_get_savedata_size(tox_));
    tox_get_savedata(tox_, data.data());
    if (pass_key_) {
        std::vector<uint8_t> enc(data.size() + TOX_PASS_ENCRYPTION_EXTRA_LENGTH);
        Tox_Err_Encryption ee;
        if (!tox_pass_key_encrypt(pass_key_, data.data(), data.size(), enc.data(), &ee)) return false;
        data.swap(enc);
    }
    if (!write_file_atomic(profile_path_, data.data(), data.size())) return false;
    dirty_ = false;
    return true;
}

}  // namespace tc
