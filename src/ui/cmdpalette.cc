// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// cmdpalette – the command palette, see cmdpalette.hh.
#include "cmdpalette.hh"

#include <algorithm>
#include <functional>
#include <fstream>
#include <map>
#include <memory>

namespace cmdpalette {
namespace {

constexpr size_t kRecentMax = 12;           // how many functions used last are remembered

struct State {
    Host host;
    GtkWidget *dim = nullptr, *card = nullptr, *entry = nullptr, *list = nullptr, *scroll = nullptr, *foot = nullptr;
    GtkCssProvider *css = nullptr;          // the colours of the buttons of this opening
    std::string css_text;                   // its text (add_items adds the colours of new buttons)
    std::map<std::string, std::string> chip_class;   // "fg|bg" → its CSS class
    std::vector<size_t> shown;              // the items in the list, in its order
    std::vector<int> shown_group;           // their heading: 0 = used last, then 1 + the index in host.groups
    graphene_rect_t placed{};               // where the lister was when the palette was last placed
};
std::unique_ptr<State> g;
std::vector<std::string> g_recent;          // keys, the last used first
bool g_recent_loaded = false;

std::string recent_path() {
    char *p = g_build_filename(g_get_user_config_dir(), "opusfm", "palette-recent", nullptr);
    std::string s = p;
    g_free(p);
    return s;
}

void recent_load() {
    if (g_recent_loaded) return;
    g_recent_loaded = true;
    std::ifstream in(recent_path());
    std::string line;
    while (std::getline(in, line) && g_recent.size() < kRecentMax)
        if (!line.empty()) g_recent.push_back(line);
}

void recent_add(const std::string &key) {
    g_recent.erase(std::remove(g_recent.begin(), g_recent.end(), key), g_recent.end());
    g_recent.insert(g_recent.begin(), key);
    if (g_recent.size() > kRecentMax) g_recent.resize(kRecentMax);
    std::ofstream out(recent_path());
    for (const auto &k : g_recent) out << k << '\n';
}

int recent_rank(const std::string &key) {
    auto it = std::find(g_recent.begin(), g_recent.end(), key);
    return it == g_recent.end() ? -1 : static_cast<int>(it - g_recent.begin());
}

std::string lower(const std::string &s) {
    char *l = g_utf8_strdown(s.c_str(), -1);
    std::string r = l;
    g_free(l);
    return r;
}

std::vector<std::string> words_of(const std::string &q) {
    std::vector<std::string> w;
    std::string cur;
    for (char ch : lower(q)) {
        if (ch == ' ' || ch == '\t') { if (!cur.empty()) w.push_back(cur); cur.clear(); }
        else cur += ch;
    }
    if (!cur.empty()) w.push_back(cur);
    return w;
}

std::string esc(const std::string &s) {
    char *e = g_markup_escape_text(s.c_str(), -1);
    std::string r = e;
    g_free(e);
    return r;
}

// The title with the found words in the accent colour (bold).
// A CSS colour ("rgb(1,2,3)", "#abc", a name) as Pango markup takes it: "#rrggbb".
std::string pango_color(const std::string &css) {
    GdkRGBA c;
    if (!gdk_rgba_parse(&c, css.c_str())) return "#3584e4";
    char buf[8];
    g_snprintf(buf, sizeof buf, "#%02x%02x%02x", static_cast<int>(c.red * 255 + 0.5), static_cast<int>(c.green * 255 + 0.5),
               static_cast<int>(c.blue * 255 + 0.5));
    return buf;
}

std::string marked(const std::string &title, const std::vector<std::string> &words, const std::string &accent) {
    std::string low = lower(title);
    if (low.size() != title.size() || words.empty()) return esc(title);   // a letter changed its length: no marks
    std::vector<bool> on(title.size(), false);
    for (const auto &w : words) {
        size_t at = low.find(w);
        if (at != std::string::npos) std::fill(on.begin() + at, on.begin() + at + w.size(), true);
    }
    std::string out;
    size_t i = 0;
    while (i < title.size()) {
        size_t j = i;
        while (j < title.size() && on[j] == on[i]) ++j;
        std::string part = esc(title.substr(i, j - i));
        out += on[i] ? "<span foreground=\"" + esc(accent) + "\" weight=\"bold\">" + part + "</span>" : part;
        i = j;
    }
    return out;
}

void finish(const std::string *key);

void scroll_to(GtkListBoxRow *row) {
    if (!row || !g) return;
    graphene_rect_t b;
    if (!gtk_widget_compute_bounds(GTK_WIDGET(row), g->list, &b)) return;
    GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(g->scroll));
    double top = gtk_adjustment_get_value(adj), page = gtk_adjustment_get_page_size(adj);
    if (b.origin.y < top) gtk_adjustment_set_value(adj, b.origin.y);
    else if (b.origin.y + b.size.height > top + page) gtk_adjustment_set_value(adj, b.origin.y + b.size.height - page);
}

void select_index(int i) {
    if (!g || g->shown.empty()) return;
    i = std::clamp(i, 0, static_cast<int>(g->shown.size()) - 1);
    GtkListBoxRow *row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(g->list), i);
    gtk_list_box_select_row(GTK_LIST_BOX(g->list), row);
    // after the list got its size (a new filter): scroll when GTK has measured the rows
    g_idle_add_once([](gpointer) {
        if (g) scroll_to(gtk_list_box_get_selected_row(GTK_LIST_BOX(g->list)));
    }, nullptr);
}

GtkWidget *make_row(const Item &it, const std::vector<std::string> &words) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_add_css_class(box, "cmdpal-row");
    if (g->host.chips) {
        // the button as it stands on the bar: a real button in a "button-bar" box (the bar's font and height), its
        // colours, the size of a bar button; not clickable (the line is). No folded corner: each click of a button
        // with two functions is its own line here, with that click's look
        GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        gtk_widget_add_css_class(bar, "button-bar");
        gtk_widget_add_css_class(bar, "cmdpal-bar");
        gtk_widget_set_valign(bar, GTK_ALIGN_CENTER);
        gtk_widget_set_can_target(bar, FALSE);
        if (it.chip.empty()) {                                 // no button: its room stays empty, the lines aligned
            gtk_widget_set_size_request(bar, g->host.chip_w > 0 ? g->host.chip_w : 110, g->host.chip_h);
        } else {
            GtkWidget *btn = gtk_button_new();
            GtkWidget *label = gtk_label_new(it.chip.c_str());
            gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
            gtk_label_set_width_chars(GTK_LABEL(label), 1);
            gtk_label_set_max_width_chars(GTK_LABEL(label), 1);   // the size of the bar's button, not of the text
            gtk_button_set_child(GTK_BUTTON(btn), label);
            gtk_widget_set_focusable(btn, FALSE);
            gtk_widget_add_css_class(btn, g->chip_class[it.chip_fg + "|" + it.chip_bg].c_str());
            gtk_widget_set_size_request(btn, g->host.chip_w > 0 ? g->host.chip_w : 110, g->host.chip_h > 0 ? g->host.chip_h : -1);
            gtk_box_append(GTK_BOX(bar), btn);
        }
        gtk_box_append(GTK_BOX(box), bar);
    }
    GtkWidget *title = gtk_label_new(nullptr);
    gtk_label_set_markup(GTK_LABEL(title), marked(it.title, words, pango_color(g->host.accent)).c_str());
    gtk_label_set_xalign(GTK_LABEL(title), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(title), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(title, TRUE);
    gtk_box_append(GTK_BOX(box), title);
    const std::string right = !it.accel.empty() ? it.accel : it.show_detail ? it.detail : "";
    if (!right.empty()) {
        GtkWidget *k = gtk_label_new(right.c_str());
        gtk_widget_add_css_class(k, it.accel.empty() ? "cmdpal-detail" : "cmdpal-key");
        gtk_label_set_ellipsize(GTK_LABEL(k), PANGO_ELLIPSIZE_MIDDLE);
        gtk_label_set_max_width_chars(GTK_LABEL(k), 28);
        gtk_widget_set_valign(k, GTK_ALIGN_CENTER);
        gtk_box_append(GTK_BOX(box), k);
    }
    if (!it.show_detail && !it.detail.empty()) gtk_widget_set_tooltip_text(box, it.detail.c_str());   // the whole text
    return box;
}

// Fills the list for the text of the field.
void refill() {
    if (!g) return;
    std::vector<std::string> words = words_of(gtk_editable_get_text(GTK_EDITABLE(g->entry)));
    struct Hit { size_t i; int score, recent, group; };
    std::vector<Hit> hits;
    const auto &items = g->host.items;
    for (size_t i = 0; i < items.size(); ++i) {
        const Item &it = items[i];
        int recent = recent_rank(it.key);
        int group = 1 + static_cast<int>(std::find(g->host.groups.begin(), g->host.groups.end(), it.group) - g->host.groups.begin());
        if (recent >= 0) group = 0;                       // the last used: their own group on top
        if (!g->host.grouped) group = 0;                  // one list
        if (words.empty()) { hits.push_back({i, 0, recent, group}); continue; }
        std::string t = lower(it.title), hay = t + "\n" + lower(it.detail) + "\n" + lower(it.chip);
        bool all = true;
        for (const auto &w : words) all = all && hay.find(w) != std::string::npos;
        if (!all) continue;
        // the best first: the title begins with it, then a word of the title begins with it, then anywhere
        const std::string &w0 = words[0];
        size_t at = t.find(w0);
        int score = at == 0 ? 0 : (at != std::string::npos && !g_ascii_isalnum(t[at - 1])) ? 1 : 2;
        hits.push_back({i, score, recent, group});
    }
    std::stable_sort(hits.begin(), hits.end(), [&](const Hit &a, const Hit &b) {
        if (a.group != b.group) return a.group < b.group;  // by the headings, in each the best first, then A–Z
        if (a.score != b.score) return a.score < b.score;
        bool ra = a.recent >= 0, rb = b.recent >= 0;      // the used ones first, the last used on top
        if (ra != rb) return ra;
        if (ra && a.recent != b.recent) return a.recent < b.recent;
        return g_utf8_collate(items[a.i].title.c_str(), items[b.i].title.c_str()) < 0;
    });
    gtk_list_box_remove_all(GTK_LIST_BOX(g->list));
    g->shown.clear();
    g->shown_group.clear();
    for (const Hit &h : hits) {
        g->shown.push_back(h.i);
        g->shown_group.push_back(h.group);
        gtk_list_box_append(GTK_LIST_BOX(g->list), make_row(items[h.i], words));
    }
    gtk_label_set_text(GTK_LABEL(g->foot), (std::string("↑↓ choose    Enter run    Esc close    ") +
                       std::to_string(hits.size()) + " of " + std::to_string(items.size())).c_str());
    gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(g->scroll)), 0);
    select_index(0);
}

void run_selected() {
    if (!g) return;
    GtkListBoxRow *row = gtk_list_box_get_selected_row(GTK_LIST_BOX(g->list));
    if (!row) return;
    int i = gtk_list_box_row_get_index(row);
    if (i < 0 || i >= static_cast<int>(g->shown.size())) return;
    std::string key = g->host.items[g->shown[i]].key;
    finish(&key);
}

gboolean on_key(GtkEventControllerKey *, guint kv, guint, GdkModifierType st, gpointer) {
    if (!g) return FALSE;
    int cur = -1;
    if (GtkListBoxRow *r = gtk_list_box_get_selected_row(GTK_LIST_BOX(g->list))) cur = gtk_list_box_row_get_index(r);
    int page = 8;
    switch (kv) {
    case GDK_KEY_Escape: finish(nullptr); return TRUE;
    case GDK_KEY_Return: case GDK_KEY_KP_Enter: run_selected(); return TRUE;
    case GDK_KEY_Down: case GDK_KEY_KP_Down: select_index(cur + 1); return TRUE;
    case GDK_KEY_Up: case GDK_KEY_KP_Up: select_index(cur - 1); return TRUE;
    case GDK_KEY_Page_Down: select_index(cur + page); return TRUE;
    case GDK_KEY_Page_Up: select_index(cur - page); return TRUE;
    case GDK_KEY_Tab: case GDK_KEY_ISO_Left_Tab:          // Tab would leave the field: it moves like the arrows
        select_index(cur + ((st & GDK_SHIFT_MASK) || kv == GDK_KEY_ISO_Left_Tab ? -1 : 1));
        return TRUE;
    default: return FALSE;
    }
}

std::string chip_rule(const std::string &cls, const std::string &fg, const std::string &bg) {
    std::string r = ".cmdpal button." + cls + " {";
    if (!bg.empty()) r += " background: " + bg + ";";
    if (!fg.empty()) r += " color: " + fg + ";";
    return r + " }\n";
}

// a CSS class for every pair of button colours not seen yet (into css_text)
void add_chip_classes(const std::vector<Item> &items) {
    if (!g->host.chips) return;
    for (const Item &it : items) {
        if (it.chip.empty()) continue;
        std::string k = it.chip_fg + "|" + it.chip_bg;
        if (g->chip_class.count(k)) continue;
        std::string cls = "cmdpal-c" + std::to_string(g->chip_class.size());
        g->chip_class[k] = cls;
        g->css_text += chip_rule(cls, it.chip_fg, it.chip_bg);
    }
}

void place() {
    if (!g) return;
    graphene_rect_t b;
    if (!gtk_widget_compute_bounds(g->host.area, g->host.overlay, &b)) return;
    if (graphene_rect_equal(&b, &g->placed)) return;     // the lister did not move: nothing to do
    g->placed = b;
    int x = static_cast<int>(b.origin.x), y = static_cast<int>(b.origin.y);
    int w = static_cast<int>(b.size.width), h = static_cast<int>(b.size.height);
    gtk_widget_set_margin_start(g->dim, x);
    gtk_widget_set_margin_top(g->dim, y);
    gtk_widget_set_size_request(g->dim, w, h);
    // 2 cm from the left and the right edge of the lister (his wish): the pixels of a centimetre from the monitor's size
    int cm = 38;                                              // 96 dpi when the monitor does not say its size
    if (GdkSurface *sf = gtk_native_get_surface(gtk_widget_get_native(g->host.overlay)))
        if (GdkMonitor *mon = gdk_display_get_monitor_at_surface(gdk_surface_get_display(sf), sf)) {
            GdkRectangle geo;
            gdk_monitor_get_geometry(mon, &geo);
            if (int mm = gdk_monitor_get_width_mm(mon); mm > 50) cm = std::max(10, geo.width * 10 / mm);
        }
    int edge = std::min(2 * cm, std::max(8, (w - 260) / 2));  // a narrow lister: less room at the sides
    int cw = std::max(260, w - 2 * edge);
    gtk_widget_set_margin_start(g->card, x + (w - cw) / 2);
    int top = y + h / 8;                                      // the top as it was (he liked it)
    gtk_widget_set_margin_top(g->card, top);
    // down to 2 cm above the status line of the lister (the counts, the free space); without one: above its bottom
    int bottom = y + h;
    std::function<GtkWidget *(GtkWidget *)> status = [&](GtkWidget *w0) -> GtkWidget * {
        for (GtkWidget *c = gtk_widget_get_first_child(w0); c; c = gtk_widget_get_next_sibling(c)) {
            if (!gtk_widget_get_mapped(c)) continue;
            if (gtk_widget_has_css_class(c, "pane-status")) return c;
            if (GtkWidget *f = status(c)) return f;
        }
        return nullptr;
    };
    graphene_rect_t sb;
    if (GtkWidget *st = status(g->host.area))
        if (gtk_widget_compute_bounds(st, g->host.overlay, &sb) && sb.origin.y > top) bottom = static_cast<int>(sb.origin.y);
    int ch = std::max(200, bottom - 2 * cm - top);            // always this high: the list fills it
    gtk_widget_set_size_request(g->card, cw, ch);
}

void finish(const std::string *key) {
    if (!g) return;
    std::unique_ptr<State> s = std::move(g);              // is_open() is false from here on
    gtk_overlay_remove_overlay(GTK_OVERLAY(s->host.overlay), s->card);
    gtk_overlay_remove_overlay(GTK_OVERLAY(s->host.overlay), s->dim);
    if (s->css) {
        gtk_style_context_remove_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(s->css));
        g_object_unref(s->css);
    }
    if (!key) {
        if (s->host.closed) s->host.closed();
        return;
    }
    recent_add(*key);
    if (s->host.closed) s->host.closed();                 // the focus back in the lister first: the function acts there
    // run it after this key press is over (a function may open a window that would get the Enter)
    auto *run = new std::pair<std::function<void(const std::string &)>, std::string>(s->host.run, *key);
    g_idle_add_once([](gpointer p) {
        std::unique_ptr<std::pair<std::function<void(const std::string &)>, std::string>> r(
            static_cast<std::pair<std::function<void(const std::string &)>, std::string> *>(p));
        if (r->first) r->first(r->second);
    }, run);
}

} // namespace

bool is_open() { return g != nullptr; }

void add_items(std::vector<Item> items) {
    if (!g || items.empty()) return;
    add_chip_classes(items);
    gtk_css_provider_load_from_string(g->css, g->css_text.c_str());
    for (Item &it : items) g->host.items.push_back(std::move(it));
    // the chosen line stays chosen (refill would choose the first one)
    std::string key;
    if (GtkListBoxRow *r = gtk_list_box_get_selected_row(GTK_LIST_BOX(g->list)))
        if (int i = gtk_list_box_row_get_index(r); i >= 0 && i < static_cast<int>(g->shown.size()))
            key = g->host.items[g->shown[i]].key;
    refill();
    for (size_t i = 0; i < g->shown.size(); ++i)
        if (g->host.items[g->shown[i]].key == key) { select_index(static_cast<int>(i)); break; }
}

void close() { finish(nullptr); }

void open(Host host) {
    if (g) { gtk_widget_grab_focus(g->entry); return; }
    if (!host.overlay || !host.area) return;
    recent_load();
    g = std::make_unique<State>();
    g->host = std::move(host);
    if (g->host.accent.empty()) g->host.accent = "#3584e4";

    // the look: the colours of the buttons met in this list, one class for each pair
    std::string css =
        ".cmdpal-dim { background: alpha(black, 0.45); }\n"
        ".cmdpal { background: @theme_bg_color; border: 2px solid alpha(" + g->host.accent + ", 0.6); "
        "box-shadow: 0 6px 24px alpha(black, 0.55); padding: 8px; }\n"
        ".cmdpal entry.cmdpal-entry { min-height: 34px; margin-bottom: 6px; }\n"
        ".cmdpal list { background: transparent; }\n"
        ".cmdpal list > row { padding: 3px 8px; border-left: 4px solid transparent; }\n"
        ".cmdpal list > row:selected { background: alpha(" + g->host.accent + ", 0.28); border-left-color: " +
        g->host.accent + "; }\n"
        // the keyboard shortcut like a key: the accent colour in a frame, so it does not get lost beside the name
        ".cmdpal .cmdpal-key { color: " + g->host.accent + "; font-weight: bold; font-size: 90%; padding: 0 6px; "
        "border: 1px solid alpha(" + g->host.accent + ", 0.6); border-radius: 4px; background: alpha(" + g->host.accent + ", 0.12); }\n"
        ".cmdpal .cmdpal-detail { opacity: 0.55; }\n"
        ".cmdpal .cmdpal-head { padding: 8px 8px 2px 8px; }\n"
        ".cmdpal .cmdpal-head label { color: " + g->host.accent + "; font-weight: bold; font-size: 85%; letter-spacing: 1px; }\n"
        ".cmdpal .cmdpal-head separator { background: alpha(" + g->host.accent + ", 0.3); min-height: 1px; }\n"
        ".cmdpal .cmdpal-foot { opacity: 0.6; font-size: 90%; margin-top: 6px; padding-top: 6px; "
        "border-top: 1px solid alpha(currentColor, 0.15); }\n";
    g->css_text = css;
    add_chip_classes(g->host.items);
    g->css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(g->css, g->css_text.c_str());
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(g->css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 2);

    g->dim = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(g->dim, "cmdpal-dim");
    gtk_widget_set_halign(g->dim, GTK_ALIGN_START);
    gtk_widget_set_valign(g->dim, GTK_ALIGN_START);
    GtkGesture *click = gtk_gesture_click_new();              // a click beside the palette closes it
    g_signal_connect(click, "pressed", G_CALLBACK(+[](GtkGestureClick *, int, double, double, gpointer) {
        g_idle_add_once([](gpointer) { finish(nullptr); }, nullptr);
    }), nullptr);
    gtk_widget_add_controller(g->dim, GTK_EVENT_CONTROLLER(click));

    g->card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(g->card, "cmdpal");
    gtk_widget_set_halign(g->card, GTK_ALIGN_START);
    gtk_widget_set_valign(g->card, GTK_ALIGN_START);

    g->entry = gtk_entry_new();
    gtk_widget_add_css_class(g->entry, "cmdpal-entry");
    gtk_entry_set_placeholder_text(GTK_ENTRY(g->entry), "Type what you want to do…");
    gtk_entry_set_icon_from_icon_name(GTK_ENTRY(g->entry), GTK_ENTRY_ICON_PRIMARY, "system-search-symbolic");
    GtkEventController *kc = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(kc, GTK_PHASE_CAPTURE);
    g_signal_connect(kc, "key-pressed", G_CALLBACK(on_key), nullptr);
    gtk_widget_add_controller(g->entry, kc);
    g_signal_connect(g->entry, "changed", G_CALLBACK(+[](GtkEditable *, gpointer) { refill(); }), nullptr);
    gtk_box_append(GTK_BOX(g->card), g->entry);

    g->list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(g->list), GTK_SELECTION_SINGLE);
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(g->list), TRUE);
    gtk_widget_set_focusable(g->list, FALSE);                 // the field keeps the keys
    g_signal_connect(g->list, "row-activated", G_CALLBACK(+[](GtkListBox *l, GtkListBoxRow *r, gpointer) {
        gtk_list_box_select_row(l, r);
        run_selected();
    }), nullptr);
    // a heading over the first line of each group
    gtk_list_box_set_header_func(GTK_LIST_BOX(g->list), [](GtkListBoxRow *row, GtkListBoxRow *, gpointer) {
        if (!g || !g->host.grouped) return;
        int i = gtk_list_box_row_get_index(row);
        if (i < 0 || i >= static_cast<int>(g->shown_group.size())) return;
        int grp = g->shown_group[i];
        if (i > 0 && g->shown_group[i - 1] == grp) { gtk_list_box_row_set_header(row, nullptr); return; }
        std::string name = grp == 0 ? "Recently used" : grp - 1 < static_cast<int>(g->host.groups.size())
                                                         ? g->host.groups[grp - 1] : "Other";
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        gtk_widget_add_css_class(box, "cmdpal-head");
        char *up = g_utf8_strup(name.c_str(), -1);
        GtkWidget *l = gtk_label_new(up);
        g_free(up);
        GtkWidget *line = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
        gtk_widget_set_hexpand(line, TRUE);
        gtk_widget_set_valign(line, GTK_ALIGN_CENTER);
        gtk_box_append(GTK_BOX(box), l);
        gtk_box_append(GTK_BOX(box), line);
        gtk_list_box_row_set_header(row, box);
    }, nullptr, nullptr);
    g->scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(g->scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(g->scroll, TRUE);                  // the list takes the height of the box
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(g->scroll), g->list);
    gtk_box_append(GTK_BOX(g->card), g->scroll);

    g->foot = gtk_label_new("");
    gtk_widget_add_css_class(g->foot, "cmdpal-foot");
    gtk_label_set_xalign(GTK_LABEL(g->foot), 0.0f);
    gtk_box_append(GTK_BOX(g->card), g->foot);

    gtk_overlay_add_overlay(GTK_OVERLAY(g->host.overlay), g->dim);
    gtk_overlay_add_overlay(GTK_OVERLAY(g->host.overlay), g->card);
    place();
    // the window resized, the divider of the listers moved …: the darkening and the box follow the lister (every frame
    // a cheap look whether it moved; the callback goes with the box)
    gtk_widget_add_tick_callback(g->card, [](GtkWidget *, GdkFrameClock *, gpointer) -> gboolean {
        place();
        return G_SOURCE_CONTINUE;
    }, nullptr, nullptr);
    refill();
    gtk_widget_grab_focus(g->entry);
}

} // namespace cmdpalette
