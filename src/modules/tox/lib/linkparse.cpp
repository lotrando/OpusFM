// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "linkparse.hpp"

#include <glib.h>

#include <algorithm>
#include <map>
#include <memory>

namespace tc {

namespace {

struct RegexDeleter {
    void operator()(GRegex* r) const { g_regex_unref(r); }
};
using RegexPtr = std::unique_ptr<GRegex, RegexDeleter>;

RegexPtr make_regex(const char* pattern, int flags) {
    GError* err = nullptr;
    GRegex* r = g_regex_new(pattern, static_cast<GRegexCompileFlags>(flags), static_cast<GRegexMatchFlags>(0), &err);
    if (err) g_error_free(err);
    return RegexPtr(r);
}

size_t count_char(const std::string& s, char c) { return static_cast<size_t>(std::count(s.begin(), s.end(), c)); }

std::string lower(const std::string& s) {
    gchar* l = g_utf8_strdown(s.c_str(), -1);
    std::string r = l ? l : "";
    g_free(l);
    return r;
}

std::string collapse_spaces(const std::string& s) {
    static RegexPtr re = make_regex("\\s+", G_REGEX_OPTIMIZE);
    gchar* r = g_regex_replace_literal(re.get(), s.c_str(), -1, 0, " ", static_cast<GRegexMatchFlags>(0), nullptr);
    std::string out = r ? r : s;
    g_free(r);
    return out;
}

std::string trim_ws(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return {};
    return s.substr(b, s.find_last_not_of(" \t\r\n") - b + 1);
}

std::string clean(const std::string& s) { return trim_ws(collapse_spaces(decode_entities(s))); }

}  // namespace

std::string trim_url(const std::string& raw) {
    std::string s = raw;
    while (!s.empty()) {
        bool drop = false;
        switch (s.back()) {
            case '.': case ',': case ';': case ':': case '!': case '?': case '\'': case '"': drop = true; break;
            case ')': drop = count_char(s, '(') < count_char(s, ')'); break;
            case ']': drop = count_char(s, '[') < count_char(s, ']'); break;
            default: break;
        }
        if (!drop) break;
        s.pop_back();
    }
    return s;
}

std::vector<UrlMatch> find_urls(const std::string& text) {
    // \p{L}\p{N}: české znaky v adrese (https://cs.wikipedia.org/wiki/Český_rozhlas) nesmí URL useknout
    static RegexPtr re = make_regex("https?://[\\p{L}\\p{N}\\-._~:/?#\\[\\]@!$&'()*+,;=%]+",
                                    G_REGEX_CASELESS | G_REGEX_OPTIMIZE);
    std::vector<UrlMatch> out;
    if (!re) return out;
    GMatchInfo* mi = nullptr;
    g_regex_match(re.get(), text.c_str(), static_cast<GRegexMatchFlags>(0), &mi);
    while (g_match_info_matches(mi)) {
        gint s = 0, e = 0;
        g_match_info_fetch_pos(mi, 0, &s, &e);
        std::string url = trim_url(text.substr(static_cast<size_t>(s), static_cast<size_t>(e - s)));
        if (url.size() > std::string("https://").size())
            out.push_back({static_cast<size_t>(s), static_cast<size_t>(s) + url.size(), url});
        g_match_info_next(mi, nullptr);
    }
    g_match_info_free(mi);
    return out;
}

std::string url_host(const std::string& url) {
    GUri* u = g_uri_parse(url.c_str(), G_URI_FLAGS_PARSE_RELAXED, nullptr);
    if (!u) return {};
    std::string h = g_uri_get_host(u) ? g_uri_get_host(u) : "";
    g_uri_unref(u);
    if (h.rfind("www.", 0) == 0) h = h.substr(4);
    return h;
}

std::string url_to_ascii(const std::string& url) {
    if (std::all_of(url.begin(), url.end(), [](unsigned char c) { return c < 128; })) return url;
    const size_t scheme_end = url.find("://");
    if (scheme_end == std::string::npos) return url;
    const size_t start = scheme_end + 3;
    size_t end = url.size();
    for (char c : {'/', '?', '#'}) {
        size_t i = url.find(c, start);
        if (i != std::string::npos && i < end) end = i;
    }
    std::string host = url.substr(start, end - start);
    std::string port;
    const size_t colon = host.rfind(':');
    if (colon != std::string::npos && colon > 0 &&
        std::all_of(host.begin() + static_cast<long>(colon) + 1, host.end(), [](unsigned char c) { return std::isdigit(c); })) {
        port = host.substr(colon);
        host = host.substr(0, colon);
    }
    gchar* ascii_host = g_hostname_to_ascii(host.c_str());
    if (!ascii_host) return url;
    std::string out = url.substr(0, start) + ascii_host + port;
    g_free(ascii_host);
    // zbytek: ASCII beze změny, ostatní bajty procentově (UTF-8)
    for (size_t i = end; i < url.size(); i++) {
        unsigned char c = static_cast<unsigned char>(url[i]);
        if (c < 128) out += static_cast<char>(c);
        else {
            char buf[4];
            g_snprintf(buf, sizeof buf, "%%%02X", c);
            out += buf;
        }
    }
    return out;
}

std::string decode_entities(const std::string& s) {
    if (s.find('&') == std::string::npos) return s;
    static const std::map<std::string, std::string> named = {
        {"amp", "&"},   {"lt", "<"},     {"gt", ">"},     {"quot", "\""},  {"apos", "'"},   {"nbsp", " "},
        {"ndash", "–"}, {"mdash", "—"},  {"hellip", "…"}, {"laquo", "«"},  {"raquo", "»"},  {"lsquo", "‘"},
        {"rsquo", "’"}, {"ldquo", "“"},  {"rdquo", "”"},  {"copy", "©"},   {"reg", "®"},     {"trade", "™"},
        {"bull", "•"},  {"middot", "·"}, {"euro", "€"},
    };
    static RegexPtr re = make_regex("&(#[xX][0-9a-fA-F]+|#[0-9]+|[a-zA-Z]+);", G_REGEX_OPTIMIZE);
    std::string out;
    size_t last = 0;
    GMatchInfo* mi = nullptr;
    g_regex_match(re.get(), s.c_str(), static_cast<GRegexMatchFlags>(0), &mi);
    while (g_match_info_matches(mi)) {
        gint ms = 0, me = 0;
        g_match_info_fetch_pos(mi, 0, &ms, &me);
        gchar* ent = g_match_info_fetch(mi, 1);
        std::string e = ent;
        g_free(ent);
        std::string repl = s.substr(static_cast<size_t>(ms), static_cast<size_t>(me - ms));    // neznámé zůstane
        if (e[0] == '#') {
            long cp = -1;
            char* endp = nullptr;
            cp = (e[1] == 'x' || e[1] == 'X') ? std::strtol(e.c_str() + 2, &endp, 16) : std::strtol(e.c_str() + 1, &endp, 10);
            if (cp >= 1 && cp <= 0x10FFFF && !(cp >= 0xD800 && cp <= 0xDFFF)) {
                char buf[8] = {0};
                g_unichar_to_utf8(static_cast<gunichar>(cp), buf);
                repl = buf;
            }
        } else {
            auto it = named.find(e);
            if (it != named.end()) repl = it->second;
        }
        out += s.substr(last, static_cast<size_t>(ms) - last) + repl;
        last = static_cast<size_t>(me);
        g_match_info_next(mi, nullptr);
    }
    g_match_info_free(mi);
    out += s.substr(last);
    return out;
}

bool parse_html(const std::string& html, const std::string& base_url, OgData* out) {
    static RegexPtr meta_re = make_regex("<meta\\s[^>]*>", G_REGEX_CASELESS | G_REGEX_OPTIMIZE);
    static RegexPtr attr_re = make_regex(
        "([a-zA-Z_:][-a-zA-Z0-9_:.]*)\\s*=\\s*(?:\"([^\"]*)\"|'([^']*)'|([^\\s\"'>]+))", G_REGEX_OPTIMIZE);
    static RegexPtr title_re = make_regex("<title[^>]*>(.*?)</title>", G_REGEX_CASELESS | G_REGEX_DOTALL | G_REGEX_OPTIMIZE);

    std::map<std::string, std::string> metas;
    GMatchInfo* mi = nullptr;
    g_regex_match(meta_re.get(), html.c_str(), static_cast<GRegexMatchFlags>(0), &mi);
    while (g_match_info_matches(mi)) {
        gchar* tag = g_match_info_fetch(mi, 0);
        std::map<std::string, std::string> attrs;
        GMatchInfo* ai = nullptr;
        g_regex_match(attr_re.get(), tag, static_cast<GRegexMatchFlags>(0), &ai);
        while (g_match_info_matches(ai)) {
            gchar* k = g_match_info_fetch(ai, 1);
            gchar* v2 = g_match_info_fetch(ai, 2);
            gchar* v3 = g_match_info_fetch(ai, 3);
            gchar* v4 = g_match_info_fetch(ai, 4);
            std::string v = v2 && *v2 ? v2 : (v3 && *v3 ? v3 : (v4 ? v4 : ""));
            attrs.emplace(lower(k), v);
            g_free(k); g_free(v2); g_free(v3); g_free(v4);
            g_match_info_next(ai, nullptr);
        }
        g_match_info_free(ai);
        g_free(tag);
        std::string key;
        for (const char* name : {"property", "name", "itemprop"})
            if (attrs.count(name)) { key = lower(attrs[name]); break; }
        if (!key.empty() && attrs.count("content") && !trim_ws(attrs["content"]).empty())
            metas.emplace(key, attrs["content"]);
        g_match_info_next(mi, nullptr);
    }
    g_match_info_free(mi);

    auto pick = [&](std::initializer_list<const char*> keys) -> std::string {
        for (const char* k : keys) {
            auto it = metas.find(k);
            if (it != metas.end()) return it->second;
        }
        return {};
    };

    std::string title_raw = pick({"og:title", "twitter:title"});
    if (title_raw.empty()) {
        GMatchInfo* ti = nullptr;
        g_regex_match(title_re.get(), html.c_str(), static_cast<GRegexMatchFlags>(0), &ti);
        if (g_match_info_matches(ti)) {
            gchar* t = g_match_info_fetch(ti, 1);
            title_raw = t ? t : "";
            g_free(t);
        }
        g_match_info_free(ti);
    }
    OgData d;
    d.url = base_url;
    d.title = clean(title_raw);
    d.description = clean(pick({"og:description", "twitter:description", "description"}));
    d.site = clean(pick({"og:site_name"}));
    if (d.site.empty()) d.site = url_host(base_url);

    std::string image_raw = trim_ws(decode_entities(pick({"og:image", "og:image:url", "og:image:secure_url",
                                                          "twitter:image", "twitter:image:src"})));
    if (!image_raw.empty()) {
        GError* err = nullptr;
        gchar* abs = g_uri_resolve_relative(base_url.c_str(), image_raw.c_str(), G_URI_FLAGS_PARSE_RELAXED, &err);
        if (err) g_error_free(err);
        if (abs) {
            std::string a = abs;
            g_free(abs);
            if (a.rfind("http://", 0) == 0 || a.rfind("https://", 0) == 0) d.image_url = a;
        }
    }
    if (d.title.empty() && d.description.empty() && d.image_url.empty()) return false;
    if (out) *out = d;
    return true;
}

}  // namespace tc
