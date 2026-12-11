// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// palette – colour palettes for the whole look of OpusFM (Settings → Look → Palette). Each palette has five colours
// (taken from palette pictures). Applying one maps every colour of the user's setup onto it: the buttons of
// all banks, the path column, disks and system folders, the file type colours, the selection, the cursor, the frame
// of the active lister, the bottom bar, and GTK's own accent (check boxes, switches, tabs, suggested buttons …).
// The text of a coloured button is made black or white, whichever reads better.
#pragma once

#include <string>
#include <vector>

namespace palette {

struct Palette {
    const char *name;
    const char *c[5];
};

const std::vector<Palette> &all();
const Palette *find(const std::string &name);

// The colours of the user's setup, and how one palette maps them. Colours are CSS colours ("rgb(…)", "#…").
struct Mapper {
    explicit Mapper(const Palette &p);
    // Learn the colours first (all of them, before map_*): backgrounds of buttons, and texts that stand on the
    // theme's dark button (no background of their own).
    void add_bg(const std::string &c);
    void add_fg(const std::string &c);
    void build();
    std::string map_bg(const std::string &c) const;
    // the text of a button: on a background of its own (bg != "") readable on it; else readable on the dark theme
    std::string map_fg(const std::string &c, const std::string &new_bg) const;

    std::string accent, accent_light, darkest, lightest, highlight;   // for the parts of the UI
private:
    const Palette &p_;
    std::vector<std::string> bgs_, fgs_;
    std::vector<std::pair<std::string, std::string>> bg_map_, fg_map_;
};

// GTK's accent (the blue of check boxes, switches, tabs, suggested buttons, selections …) in the accent of the
// palette: the rules of GTK's dark theme that use it, with the colour replaced. "" = no palette.
std::string theme_css(const std::string &accent);

// alpha kept from `like` (e.g. "rgba(53,132,228,0.35)"), colour from `c`
std::string with_alpha_of(const std::string &c, const std::string &like, double fallback);

}  // namespace palette
