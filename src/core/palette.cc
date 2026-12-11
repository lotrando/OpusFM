// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// palette – see palette.hh.
#include "palette.hh"

#include <gtk/gtk.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace palette {

namespace {

// Taken from palette pictures (their five colours, left to right).
const std::vector<Palette> kPalettes = {
    {"Antique Brass, Desert Sand, Ash Gray", {"#cb997e", "#ddbea9", "#ffe8d6", "#b7b7a4", "#6b705c"}},
    {"Ash Gray, Dark Slate, Dark Sea Green", {"#cad2c5", "#84a98c", "#52796f", "#354f52", "#2f3e46"}},
    {"Coral, Atomic Tangerine, Fire Opal", {"#f7b267", "#f79d65", "#f4845f", "#f27059", "#f25c54"}},
    {"Cornsilk, Fawn, Kombu Green", {"#606c38", "#283618", "#fefae0", "#dda15e", "#bc6c25"}},
    {"Dark Sienna, Rust, Blood Red", {"#3c1518", "#69140e", "#a44200", "#d58936", "#f2f3ae"}},
    {"Darkened Yellow, Dark Salmon, Tea Green", {"#d4e09b", "#f6f4d2", "#cbdfbd", "#f19c79", "#a44a3f"}},
    {"Deep Space, Auburn, Indian Yellow", {"#335c67", "#fff3b0", "#e09f3e", "#9e2a2b", "#540b0e"}},
    {"Gunmetal, Desert Sand, Terra Cotta", {"#223843", "#eff1f3", "#dbd3d8", "#d8b4a0", "#d77a61"}},
    {"Indigo Dye, Orange Soda, Orange Yellow", {"#083d77", "#ebebd3", "#f4d35e", "#ee964b", "#f95738"}},
    {"Mango Tango, Antique Bronze, Max Yellow Red", {"#585123", "#eec170", "#f2a65a", "#f58549", "#772f1a"}},
    {"Melon, New York Pink, Persian Orange", {"#ecc8af", "#e7ad99", "#ce796b", "#c18c5d", "#495867"}},
    {"Peach, Tumbleweed, Charleston Green", {"#f7dba7", "#f1ab86", "#c57b57", "#1e2d2f", "#041f1e"}},
    {"Rich Black, Wheat, Mahogany", {"#04151f", "#183a37", "#efd6ac", "#c44900", "#432534"}},
    {"Rose Dust, Tumbleweed, Blue", {"#355070", "#6d597a", "#b56576", "#e56b6f", "#eaac8b"}},
    {"Sage, Catawba, Peach", {"#c9cba3", "#ffe1a8", "#e26d5c", "#723d46", "#472d30"}},
    {"Selective Yellow, Vermilion", {"#03071e", "#6a040f", "#dc2f02", "#f48c06", "#ffba08"}},
    {"Skobeloff, Champagne Pink, Golden Gate Bridge", {"#283d3b", "#197278", "#edddd4", "#c44536", "#772e25"}},
    {"Steel Teal, Cedar Chest, Cadmium Orange", {"#588b8b", "#ffffff", "#ffd5c2", "#f28f3b", "#c8553d"}},
    {"Sugar Plum, Coral, Light Salmon", {"#faa275", "#ff8c61", "#ce6a85", "#985277", "#5c374c"}},
    {"Tan, Brown Sugar, Almond, Brown", {"#ede0d4", "#e6ccb2", "#ddb892", "#7f5539", "#9c6644"}},
    {"Tyrian Purple, Ruby Red, Spanish Orange", {"#5f0f40", "#9a031e", "#fb8b24", "#e36414", "#0f4c5c"}},
};

struct Hsl { double h = 0, s = 0, l = 0, a = 1; };

bool parse(const std::string &c, Hsl &out) {
    GdkRGBA rgba;
    if (c.empty() || !gdk_rgba_parse(&rgba, c.c_str())) return false;
    double r = rgba.red, g = rgba.green, b = rgba.blue;
    double mx = std::max({r, g, b}), mn = std::min({r, g, b});
    out.l = (mx + mn) / 2;
    out.a = rgba.alpha;
    if (mx - mn < 1e-6) { out.h = out.s = 0; return true; }
    double d = mx - mn;
    out.s = out.l > 0.5 ? d / (2 - mx - mn) : d / (mx + mn);
    if (mx == r) out.h = std::fmod((g - b) / d + (g < b ? 6 : 0), 6.0);
    else if (mx == g) out.h = (b - r) / d + 2;
    else out.h = (r - g) / d + 4;
    out.h *= 60;
    return true;
}

double hue2rgb(double p, double q, double t) {
    if (t < 0) t += 1;
    if (t > 1) t -= 1;
    if (t < 1.0 / 6) return p + (q - p) * 6 * t;
    if (t < 0.5) return q;
    if (t < 2.0 / 3) return p + (q - p) * (2.0 / 3 - t) * 6;
    return p;
}

void to_rgb(const Hsl &c, double &r, double &g, double &b) {
    double s = std::clamp(c.s, 0.0, 1.0), l = std::clamp(c.l, 0.0, 1.0);
    if (s < 1e-6) { r = g = b = l; return; }
    double q = l < 0.5 ? l * (1 + s) : l + s - l * s, p = 2 * l - q, h = c.h / 360;
    r = hue2rgb(p, q, h + 1.0 / 3);
    g = hue2rgb(p, q, h);
    b = hue2rgb(p, q, h - 1.0 / 3);
}

std::string css(const Hsl &c) {
    double r, g, b;
    to_rgb(c, r, g, b);
    char buf[64];
    auto v = [](double x) { return static_cast<int>(std::lround(std::clamp(x, 0.0, 1.0) * 255)); };
    if (c.a < 0.999) std::snprintf(buf, sizeof buf, "rgba(%d,%d,%d,%.2f)", v(r), v(g), v(b), c.a);
    else std::snprintf(buf, sizeof buf, "rgb(%d,%d,%d)", v(r), v(g), v(b));
    return buf;
}

double luminance(const Hsl &c) {                  // WCAG relative luminance
    double r, g, b;
    to_rgb(c, r, g, b);
    auto lin = [](double x) { return x <= 0.03928 ? x / 12.92 : std::pow((x + 0.055) / 1.055, 2.4); };
    return 0.2126 * lin(r) + 0.7152 * lin(g) + 0.0722 * lin(b);
}

double contrast(const Hsl &a, const Hsl &b) {
    double la = luminance(a), lb = luminance(b);
    return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

bool chromatic(const Hsl &c) { return c.s >= 0.18 && c.l > 0.08 && c.l < 0.95; }

// black or white text, whichever reads better on `bg`
std::string text_on(const Hsl &bg) {
    Hsl w{0, 0, 1, 1}, k{0, 0, 0, 1};
    return contrast(bg, w) >= contrast(bg, k) ? "rgb(255,255,255)" : "rgb(0,0,0)";
}

std::vector<Hsl> sorted_palette(const Palette &p) {
    std::vector<Hsl> v;
    for (const char *c : p.c) {
        Hsl h;
        parse(c, h);
        v.push_back(h);
    }
    std::sort(v.begin(), v.end(), [](const Hsl &a, const Hsl &b) {
        // the greys of a palette after its colours; colours by their hue
        bool ca = a.s >= 0.12, cb = b.s >= 0.12;
        if (ca != cb) return ca;
        return ca ? a.h < b.h : a.l < b.l;
    });
    return v;
}

}  // namespace

const std::vector<Palette> &all() { return kPalettes; }

const Palette *find(const std::string &name) {
    for (const auto &p : kPalettes)
        if (name == p.name) return &p;
    return nullptr;
}

Mapper::Mapper(const Palette &p) : p_(p) {
    std::vector<Hsl> v;
    for (const char *c : p.c) {
        Hsl h;
        parse(c, h);
        v.push_back(h);
    }
    // the accent: the most colourful of the middle tones
    const Hsl *best = &v[0];
    double score = -1;
    for (const auto &h : v) {
        double sc = h.s * (1 - std::min(1.0, std::fabs(h.l - 0.45) * 1.6));
        if (sc > score) { score = sc; best = &h; }
    }
    Hsl a = *best;
    a.l = std::clamp(a.l, 0.32, 0.55);
    accent = css(a);
    Hsl al = a;
    al.l = std::max(al.l, 0.65);
    accent_light = css(al);
    Hsl dk = *std::min_element(v.begin(), v.end(), [](const Hsl &x, const Hsl &y) { return x.l < y.l; });
    dk.l = std::min(dk.l, 0.2);
    darkest = css(dk);
    Hsl lt = *std::max_element(v.begin(), v.end(), [](const Hsl &x, const Hsl &y) { return x.l < y.l; });
    lightest = css(lt);
    // the text of selected files: the brightest colour that is a colour, light
    Hsl hl = lt;
    double hs = -1;
    for (const auto &h : v)
        if (h.s > 0.3 && h.l * h.s > hs) { hs = h.l * h.s; hl = h; }
    hl.l = std::max(hl.l, 0.72);
    highlight = css(hl);
}

void Mapper::add_bg(const std::string &c) {
    if (!c.empty() && std::find(bgs_.begin(), bgs_.end(), c) == bgs_.end()) bgs_.push_back(c);
}
void Mapper::add_fg(const std::string &c) {
    if (!c.empty() && std::find(fgs_.begin(), fgs_.end(), c) == fgs_.end()) fgs_.push_back(c);
}

// The colours of the user's setup sorted by their hue go round the colours of the palette (also sorted by hue): so
// all five are used, and colours that differed differ again. The sixth and further colours get the same palette
// colours lighter / darker.
void Mapper::build() {
    std::vector<Hsl> pal = sorted_palette(p_);
    Hsl darkp = *std::min_element(pal.begin(), pal.end(), [](const Hsl &x, const Hsl &y) { return x.l < y.l; });
    Hsl lightp = *std::max_element(pal.begin(), pal.end(), [](const Hsl &x, const Hsl &y) { return x.l < y.l; });
    auto spread = [&](const std::vector<std::string> &cols, bool text, std::vector<std::pair<std::string, std::string>> &out) {
        std::vector<std::pair<Hsl, std::string>> chrom;
        for (const auto &c : cols) {
            Hsl h;
            if (!parse(c, h)) continue;
            if (chromatic(h)) { chrom.push_back({h, c}); continue; }
            // greys, black and white: texts stay; backgrounds take the darkest / lightest colour of the palette
            if (text) { out.push_back({c, c}); continue; }
            Hsl n = h.l < 0.5 ? darkp : lightp;
            n.s *= h.l < 0.5 ? 0.6 : 0.8;
            n.l = h.l < 0.5 ? std::clamp(h.l, 0.1, 0.35) : std::max(n.l, std::min(h.l, 0.86));   // white: the palette's light
            n.a = h.a;
            out.push_back({c, css(n)});
        }
        // by hue, cut into as many groups as the palette has colours (neighbours together: the oranges, the greens
        // …); each group one colour of the palette, its members a little lighter / darker by their own lightness
        std::sort(chrom.begin(), chrom.end(), [](const auto &x, const auto &y) { return x.first.h < y.first.h; });
        size_t n = chrom.size(), k = pal.size();
        for (size_t g = 0; g < k; ++g) {
            size_t from = g * n / k, to = (g + 1) * n / k;
            std::vector<size_t> idx;
            for (size_t i = from; i < to; ++i) idx.push_back(i);
            std::sort(idx.begin(), idx.end(), [&](size_t x, size_t y) { return chrom[x].first.l < chrom[y].first.l; });
            for (size_t r = 0; r < idx.size(); ++r) {
                Hsl c = pal[g];
                double off = (static_cast<double>(r) - (static_cast<double>(idx.size()) - 1) / 2) * 0.06;
                c.l = std::clamp(c.l + off, 0.1, 0.92);
                if (text) c.l = std::max(c.l, 0.66);       // texts on the dark theme: light enough to read
                c.a = chrom[idx[r]].first.a;
                out.push_back({chrom[idx[r]].second, css(c)});
            }
        }
    };
    spread(bgs_, false, bg_map_);
    spread(fgs_, true, fg_map_);
}

std::string Mapper::map_bg(const std::string &c) const {
    for (const auto &[from, to] : bg_map_)
        if (from == c) return to;
    return c;
}

std::string Mapper::map_fg(const std::string &c, const std::string &new_bg) const {
    std::string mapped = c;
    for (const auto &[from, to] : fg_map_)
        if (from == c) { mapped = to; break; }
    Hsl bg;
    if (new_bg.empty() || !parse(new_bg, bg)) return mapped;
    Hsl orig, m;
    // a grey / black / white text on a coloured button, or one that does not read: black or white
    if (!parse(c, orig) || !chromatic(orig) || !parse(mapped, m) || contrast(m, bg) < 3.0) return text_on(bg);
    return mapped;
}

std::string with_alpha_of(const std::string &c, const std::string &like, double fallback) {
    Hsl h, l;
    if (!parse(c, h)) return c;
    h.a = parse(like, l) && l.a < 0.999 ? l.a : fallback;
    return css(h);
}

// GTK's dark theme (built into GTK, one rule a line): the rules with its blue, the blue made the accent of the
// palette (each shade keeps its lightness against the theme's main blue #15539e, so borders stay dark, links light).
std::string theme_css(const std::string &accent) {
    Hsl acc;
    if (accent.empty() || !parse(accent, acc)) return "";
    GBytes *b = g_resources_lookup_data("/org/gtk/libgtk/theme/Default/Default-dark.css", G_RESOURCE_LOOKUP_FLAGS_NONE, nullptr);
    if (!b) return "";
    gsize len = 0;
    std::string src(static_cast<const char *>(g_bytes_get_data(b, &len)), 0);
    src.assign(static_cast<const char *>(g_bytes_get_data(b, &len)), len);
    g_bytes_unref(b);
    const double base_l = 0.35, base_s = 0.77;           // #15539e
    auto blue = [](const Hsl &h) { return h.s > 0.35 && h.h > 205 && h.h < 220; };
    auto recolour = [&](const Hsl &h) {
        Hsl n = acc;
        n.s = std::clamp(acc.s * (h.s / base_s), 0.0, 1.0);
        n.l = std::clamp(acc.l + (h.l - base_l), 0.02, 0.97);
        n.a = h.a;
        return css(n);
    };
    // the blues of a piece of CSS in the accent; changed: whether there was one
    auto swap = [&](const std::string &line, bool &changed) {
        std::string res;
        for (size_t i = 0; i < line.size();) {
            if (line[i] == '#' && i + 7 <= line.size() && std::all_of(line.begin() + i + 1, line.begin() + i + 7, ::isxdigit) &&
                (i + 7 == line.size() || !std::isxdigit(static_cast<unsigned char>(line[i + 7])))) {
                Hsl h;
                if (parse(line.substr(i, 7), h) && blue(h)) { res += recolour(h); changed = true; i += 7; continue; }
            }
            if (line.compare(i, 4, "rgb(") == 0 || line.compare(i, 5, "rgba(") == 0) {
                size_t e = line.find(')', i);
                std::string fn = e == std::string::npos ? "" : line.substr(i, e - i + 1);
                Hsl h;
                if (!fn.empty() && fn.find("from") == std::string::npos && parse(fn, h) && blue(h)) {
                    res += recolour(h);
                    changed = true;
                    i = e + 1;
                    continue;
                }
            }
            res += line[i++];
        }
        return res;
    };
    // Only the declarations with a blue (colours, borders, shadows): sizes, paddings and the rest of a rule stay the
    // theme's and OpusFM's (a whole rule copied here won over flat buttons and the height of compact tabs).
    std::string out;
    size_t pos = 0;
    int skip = 0;                                        // inside an @keyframes (… ) block: its braces still open
    while (pos < src.size()) {
        size_t nl = src.find('\n', pos);
        std::string line = src.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        pos = nl == std::string::npos ? src.size() : nl + 1;
        // blocks of animations (and other @ blocks) are left out whole: a line of them alone is no valid CSS
        if (skip > 0 || (line.rfind("@", 0) == 0 && line.rfind("@define-color", 0) != 0)) {
            for (char ch : line) skip += ch == '{' ? 1 : ch == '}' ? -1 : 0;
            if (skip < 0) skip = 0;
            continue;
        }
        size_t ob = line.find('{'), cb = line.rfind('}');
        if (line.rfind("@define-color", 0) == 0) {
            bool ch = false;
            std::string r = swap(line, ch);
            if (ch) out += r + "\n";
            continue;
        }
        if (ob == std::string::npos || cb == std::string::npos || cb < ob) continue;
        std::string body = line.substr(ob + 1, cb - ob - 1), kept;
        size_t p = 0;
        while (p < body.size()) {
            size_t sc = body.find(';', p);
            std::string decl = body.substr(p, sc == std::string::npos ? std::string::npos : sc - p);
            p = sc == std::string::npos ? body.size() : sc + 1;
            bool ch = false;
            std::string r = swap(decl, ch);
            if (ch) kept += r + ";";
        }
        if (!kept.empty()) out += line.substr(0, ob + 1) + kept + " }\n";
    }
    return out;
}

}  // namespace palette
