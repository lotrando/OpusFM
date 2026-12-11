// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// Stahování náhledů odkazů (libsoup3). Bezpečnost shodná s Android verzí: jen http(s) na portech 80/443,
// žádné přihlašovací údaje v URL, hostitel nesmí ukazovat do loopbacku ani lokální sítě (příchozí odkaz
// od kontaktu by se jinak dal zneužít k GET požadavkům na router apod.). Kontroluje se i každé přesměrování.
#pragma once

#include <functional>
#include <string>

#include <gio/gio.h>

#include "linkparse.hpp"

namespace tc {

/// true = adresa patří do loopbacku / lokální sítě / vyhrazeného rozsahu a nesmí se na ni sahat.
bool is_private_address(const std::string& ip);

/// Důvod, proč adresu nepovolit (schéma, port, přihlašovací údaje); prázdné = v pořádku.
/// Neřeší DNS, ten se kontroluje až při stahování.
std::string url_block_reason(const std::string& url);

struct LinkPreview {
    OgData og;
    GBytes* image = nullptr;      // vlastní reference, volající ji uvolní (g_bytes_unref); může být nullptr
};

/// Asynchronně stáhne náhled. Callback se vždy zavolá v hlavní smyčce GLib: ok=false → `error` je důvod.
/// Při úspěchu patří `preview.image` volajícímu.
#ifdef TOXCHAT_TESTING
/// JEN PRO TESTY (definováno jen v testovací sestavě): povolí loopback a libovolný port, aby šel
/// stahovač vyzkoušet proti lokálnímu serveru. Ostrá aplikace tuto funkci vůbec neobsahuje.
void testing_allow_local(bool on);
#endif

using PreviewCallback = std::function<void(bool ok, LinkPreview preview, const std::string& error)>;
void fetch_link_preview(const std::string& url, PreviewCallback cb);

}  // namespace tc
