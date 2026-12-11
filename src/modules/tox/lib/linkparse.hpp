// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// Čistá logika odkazů a náhledů (bez sítě): hledání URL v textu, ořezání interpunkce, čtení OpenGraph značek.
// Port z Android verze (LinkPreviewCore.kt), takže se oba klienti chovají stejně.
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace tc {

struct UrlMatch {
    size_t start = 0;      // bajtový offset v UTF-8 textu
    size_t end = 0;        // exkluzivní
    std::string url;
};

struct OgData {
    std::string url;
    std::string title;
    std::string description;
    std::string site;
    std::string image_url;     // prázdné = bez obrázku
};

/// Odřízne interpunkci na konci ("viz https://a.cz/x.") a nevyvážené závorky.
std::string trim_url(const std::string& raw);
/// Najde http(s) odkazy včetně českých znaků v adrese.
std::vector<UrlMatch> find_urls(const std::string& text);
/// Hostitel bez "www." (prázdné, když adresa nejde přečíst).
std::string url_host(const std::string& url);
/// Adresa s diakritikou → čistě ASCII (IDN hostitel → punycode, zbytek procentově v UTF-8).
std::string url_to_ascii(const std::string& url);
std::string decode_entities(const std::string& s);
/// Vytáhne og:title / og:description / og:image / og:site_name (s náhradou za twitter:* a <title>).
/// Vrací false, když stránka nic použitelného neobsahuje.
bool parse_html(const std::string& html, const std::string& base_url, OgData* out);

}  // namespace tc
