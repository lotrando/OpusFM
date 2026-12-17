// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// Jádro klienta: tenký C++ obal nad toxcore. Žádná závislost na GTK ani na vláknech UI –
// všechno (včetně callbacků) se děje ve vlákně, které volá iterate().
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct Tox;
struct ToxAV;
struct Tox_Pass_Key;

namespace tc {

// Limity shodné s Android verzí (aby se dorozuměly i s qTox a spol.).
constexpr uint64_t kMaxImageBytes = 8ull * 1024 * 1024;
constexpr uint64_t kMaxFileBytes = 64ull * 1024 * 1024;
constexpr uint64_t kMaxAvatarBytes = 65536;
constexpr size_t kMaxInflightPerFriend = 8;
constexpr uint64_t kMaxInflightImageBytes = 24ull * 1024 * 1024;
constexpr uint64_t kMinFreeBytes = 100ull * 1024 * 1024;

enum class Presence : int { Online = 0, Away = 1, Busy = 2 };

struct Friend {
    uint32_t id = 0;
    std::string name;            // prázdné, dokud kontakt neposlal jméno
    std::string status_message;
    std::string pk_hex;          // 64 hex znaků (veřejný klíč)
    bool online = false;
    Presence presence = Presence::Online;

    /// Jméno pro zobrazení: jméno, jinak začátek klíče.
    std::string display_name() const { return name.empty() ? pk_hex.substr(0, 12) + "…" : name; }
};

/// Přenos souboru (obrázek je soubor s příponou jpg/png/gif/webp do 8 MB).
struct Transfer {
    enum class State { Running, Finished, Canceled, Failed };
    uint64_t uid = 0;
    uint32_t friend_id = 0;
    std::string pk_hex;
    bool outgoing = false;
    bool image = false;
    std::string name;            // očištěné zobrazované jméno
    std::string path;            // odeslaný: zdrojový soubor; přijatý: soubor v attachments/
    uint64_t size = 0;
    uint64_t done = 0;
    State state = State::Running;
    std::string note;            // důvod selhání / zrušení
};

enum class CallState : int { Idle = 0, Incoming = 1, Outgoing = 2, Active = 3 };

enum class ErrorKind { None, NeedPassphrase, WrongPassphrase, Invalid, Other };

struct Options {
    std::string profile_path;    // prázdné = profil se nikam neukládá
    std::string passphrase;      // pro profil zašifrovaný heslem
    bool udp = true;
    bool ipv6 = true;
    bool local_discovery = true;
    uint16_t start_port = 0;     // 0/0 = výchozí rozsah toxcore
    uint16_t end_port = 0;
};

struct Callbacks {
    std::function<void(bool connected)> self_connection;
    std::function<void(uint32_t id)> friend_changed;                       // jméno / stav / online / presence
    std::function<void(uint32_t id, const std::string& text)> message;
    std::function<void(uint32_t id, uint32_t receipt)> read_receipt;       // zpráva s tímto číslem byla doručena
    std::function<void(const std::string& pk_hex, const std::string& msg)> request;
    std::function<void(uint32_t id, bool typing)> typing;
    std::function<void(const Transfer&)> transfer;                         // nový / průběh / konec přenosu
    std::function<void(uint32_t id)> avatar_changed;
    // hovory
    std::function<void()> call_changed;                                    // změna stavu hovoru (viz call_state())
    std::function<void(const int16_t* pcm, size_t samples)> call_audio;    // přijatý zvuk, 48 kHz mono
};

class Core {
public:
    explicit Core(const Options& opts);
    ~Core();
    Core(const Core&) = delete;
    Core& operator=(const Core&) = delete;

    bool ok() const { return tox_ != nullptr; }
    const std::string& error() const { return error_; }
    ErrorKind error_kind() const { return error_kind_; }
    bool is_new_profile() const { return new_profile_; }

    Callbacks cb;

    /// Jedna otáčka smyčky; volat po uplynutí interval_ms().
    void iterate();
    uint32_t interval_ms() const;
    bool connected() const { return connected_; }

    // ── profil ──
    std::string address_hex() const;     // Tox ID (76 hex znaků)
    std::string dht_id_hex() const;
    uint16_t udp_port() const;
    std::string name() const;
    std::string status_message() const;
    void set_name(const std::string& name);
    void set_status_message(const std::string& msg);
    Presence presence() const;
    void set_presence(Presence p);

    // ── heslo profilu (toxencryptsave, kompatibilní s Android verzí) ──
    bool encrypted() const { return pass_key_ != nullptr; }
    /// Zapne / změní heslo. Prázdné heslo = zrušit šifrování. Vrací text chyby, nebo "".
    std::string set_passphrase(const std::string& passphrase);

    // ── kontakty ──
    std::vector<Friend> friends() const;
    Friend friend_info(uint32_t id) const;
    /// Vrací text chyby pro uživatele, nebo "" při úspěchu. `out_id` dostane číslo nového kontaktu.
    std::string add_friend(const std::string& address_hex, const std::string& message, uint32_t* out_id = nullptr);
    std::string accept_request(const std::string& pk_hex, uint32_t* out_id = nullptr);
    void remove_friend(uint32_t id);
    /// Pošle zprávu (dlouhé rozdělí). Vrací text chyby, nebo "". `receipt` dostane číslo poslední části.
    std::string send_message(uint32_t id, const std::string& text, uint32_t* receipt = nullptr);
    void set_typing(uint32_t id, bool typing);

    // ── soubory, obrázky, avatary ──
    /// Odešle soubor (obrázek se pozná podle přípony). Vrací text chyby, nebo "". `out` dostane popis přenosu.
    std::string send_file(uint32_t id, const std::string& path, Transfer* out = nullptr);
    void cancel_transfer(uint64_t uid);
    /// Složka, kam se ukládají přijaté soubory a obrázky.
    std::string attachments_dir() const { return data_dir_ + "/attachments"; }
    /// Kam uložit přijatý soubor od kontaktu (OpusFM: Settings → Services → Tox); "" = attachments/ pod číslem.
    std::function<std::string(const std::string& pk_hex)> received_dir;
    /// Cesta k avataru kontaktu, nebo "" když ho nemá.
    std::string avatar_path(const std::string& pk_hex) const;
    std::string self_avatar_path() const;
    /// Nastaví vlastní avatar ze souboru (png/jpg/gif/webp, do 64 KiB); prázdná cesta = odebrat. Vrací text chyby, nebo "".
    std::string set_self_avatar(const std::string& path);

    // ── hovory (jen audio, 1:1) ──
    CallState call_state() const { return call_state_; }
    int call_friend() const { return call_friend_; }
    int64_t call_active_since_ms() const { return call_active_ms_; }
    std::string call(uint32_t id);       // vytočit; vrací text chyby, nebo ""
    std::string call_answer();
    void call_hangup();
    /// Jeden rámec z mikrofonu (48 kHz mono, 960 vzorků = 20 ms). Vrací true, když se odeslal.
    bool call_send_audio(const int16_t* pcm, size_t samples);
    bool av_available() const { return av_ != nullptr; }

    // ── síť ──
    /// Přeloží výchozí uzly na pozadí (DNS) a připojí se k nim; bezpečné volat opakovaně.
    void bootstrap_default();
    /// Přímé připojení (IP + DHT klíč v hex); pro testy a vlastní uzly.
    bool bootstrap_node(const std::string& host, uint16_t port, const std::string& key_hex);

    // ── ukládání ──
    bool save();
    void save_if_dirty() { if (dirty_) save(); }
    /// Dál už se nic neukládá (po obnovení zálohy, aby se obnovený profil nepřepsal starým stavem).
    void disable_saving() { profile_path_.clear(); dirty_ = false; }

private:
    struct BootShared;
    struct Xfer;

    // soubory
    void on_file_recv(uint32_t fn, uint32_t file, uint32_t kind, uint64_t size, const std::string& name);
    void on_recv_chunk(uint32_t fn, uint32_t file, uint64_t pos, const uint8_t* data, size_t len);
    void on_chunk_request(uint32_t fn, uint32_t file, uint64_t pos, size_t len);
    void on_file_control(uint32_t fn, uint32_t file, int control);
    void on_friend_connection(uint32_t fn, bool online);
    Xfer* find_xfer(uint32_t fn, uint32_t file, bool outgoing);
    void end_xfer(Xfer* x, Transfer::State st, const std::string& note);
    void emit_progress(Xfer* x, bool force);
    void send_avatar_to(uint32_t fn, bool allow_empty);
    void broadcast_avatar();
    void fail_transfers_of(uint32_t fn, const std::string& why);
    // hovory
    void on_call(uint32_t fn, bool audio, bool video);
    void on_call_state(uint32_t fn, uint32_t state);
    void on_audio(uint32_t fn, const int16_t* pcm, size_t n, uint8_t ch, uint32_t rate);
    void av_housekeeping();
    void set_call_state(CallState s, uint32_t fn);

    Tox* tox_ = nullptr;
    ToxAV* av_ = nullptr;
    Tox_Pass_Key* pass_key_ = nullptr;
    std::string error_;
    ErrorKind error_kind_ = ErrorKind::None;
    std::string profile_path_;
    std::string data_dir_;
    int lock_fd_ = -1;          // the profile belongs to this process as long as it is open (flock)
    bool new_profile_ = false;
    bool connected_ = false;
    bool dirty_ = false;
    std::shared_ptr<BootShared> boot_;
    std::vector<std::unique_ptr<Xfer>> xfers_;
    std::vector<uint8_t> self_avatar_;
    uint64_t uid_counter_ = 0;

    CallState call_state_ = CallState::Idle;
    int call_friend_ = -1;
    int64_t call_since_ms_ = 0;
    int64_t call_active_ms_ = 0;
    std::vector<uint32_t> call_cancel_;

    friend struct Trampolines;
};

/// pomocné funkce (viz core.cpp)
std::string to_hex(const uint8_t* data, size_t n);
bool from_hex(const std::string& hex, std::vector<uint8_t>& out);
/// "jpg" / "png" / "gif" / "webp" podle přípony, jinak "".
std::string image_ext(const std::string& filename);
bool image_magic_ok(const uint8_t* d, size_t n, const std::string& ext);
std::string clean_display_name(const std::string& in);

}  // namespace tc
