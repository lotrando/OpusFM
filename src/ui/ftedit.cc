// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "ftedit.hh"

#include "colorpick.hh"
#include "settingsui.hh"
#include "textutil.hh"

#include <algorithm>

namespace ftedit {
namespace {

// The choices of "Open with": what is saved in the rule (open=) and what the drop-down shows. After them comes
// "Custom command" (any other text: the user's own program).
struct Opener { const char *value, *title; };
const Opener kOpeners[] = {
    {"",          "System default program"},
    {"@edit",     "OpusFM editor"},
    {"@view",     "OpusFM text viewer"},
    {"@image",    "OpusFM image viewer"},
    {"@play",     "OpusFM player"},
    {"@markdown", "OpusFM Markdown viewer"},
    {"@html",     "OpusFM web page viewer"},
};
constexpr guint kCustomCommand = G_N_ELEMENTS(kOpeners);

guint opener_index(const std::string &open) {
    for (guint i = 0; i < kCustomCommand; ++i)
        if (open == kOpeners[i].value) return i;
    return kCustomCommand;
}

struct Editor {
    Host host;
    GtkWidget *list = nullptr, *status = nullptr;
    GtkWidget *name = nullptr, *match = nullptr, *pattern = nullptr;
    GtkWidget *fg_check = nullptr, *fg_btn = nullptr, *bg_check = nullptr, *bg_btn = nullptr;
    GtkWidget *open_type = nullptr, *open_cmd = nullptr;
    int sel = -1;
    bool loading = false;
};
Editor *ed = nullptr;

std::vector<ftypes::Rule> &rules() { return *ed->host.rules; }

void say(const std::string &t) { gtk_label_set_text(GTK_LABEL(ed->status), t.c_str()); }

bool parse_color(const std::string &s, GdkRGBA &out) { return !s.empty() && gdk_rgba_parse(&out, s.c_str()); }

void set_color(GtkWidget *check, GtkWidget *btn, const std::string &css) {
    GdkRGBA c;
    bool ok = parse_color(css, c);
    if (ok) colorpick::set_rgba(btn, &c);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(check), ok);
}

std::string color_of(GtkWidget *btn) {
    return colorpick::css(btn);
}

// The pattern in A–Z order, each entry once ("zip, 7z rar zip" → "7z rar zip"), so a newly added extension finds
// its place and a doubled one is seen. "*.log" / ".bashrc" sort by their letters; case does not matter.
// The entries that were there twice go to `twice`.
std::string sorted_pattern(const std::string &pattern, std::string &twice) {
    std::vector<std::string> items;
    std::string cur;
    for (char c : pattern + " ") {
        if (c == ' ' || c == ',' || c == ';' || c == '\t') {
            if (!cur.empty()) items.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    auto key = [](const std::string &s) {
        std::string k = textutil::lower_ascii(s);
        return k.substr(std::min(k.find_first_not_of(".*"), k.size()));
    };
    std::sort(items.begin(), items.end(), [&](const std::string &a, const std::string &b) {
        std::string ka = key(a), kb = key(b);
        return ka != kb ? ka < kb : a < b;
    });
    std::string out;
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0 && textutil::lower_ascii(items[i]) == textutil::lower_ascii(items[i - 1])) {
            twice += (twice.empty() ? "" : " ") + items[i];
            continue;
        }
        out += (out.empty() ? "" : " ") + items[i];
    }
    return out;
}

std::string row_name(const ftypes::Rule &r) { return r.name.empty() ? "(unnamed)" : r.name; }

std::string row_pattern(const ftypes::Rule &r) {
    return ftypes::needs_pattern(r.match) ? r.pattern : std::string(ftypes::match_title(r.match));
}

void update_state() {
    auto m = static_cast<ftypes::Match>(gtk_drop_down_get_selected(GTK_DROP_DOWN(ed->match)));
    gtk_widget_set_sensitive(ed->pattern, ftypes::needs_pattern(m));
    gtk_widget_set_sensitive(ed->open_cmd, gtk_drop_down_get_selected(GTK_DROP_DOWN(ed->open_type)) == kCustomCommand);
}

void load_form(int idx) {
    bool has = idx >= 0 && idx < static_cast<int>(rules().size());
    ftypes::Rule r = has ? rules()[idx] : ftypes::Rule{};
    gtk_editable_set_text(GTK_EDITABLE(ed->name), r.name.c_str());
    gtk_drop_down_set_selected(GTK_DROP_DOWN(ed->match), static_cast<guint>(r.match));
    gtk_editable_set_text(GTK_EDITABLE(ed->pattern), r.pattern.c_str());
    set_color(ed->fg_check, ed->fg_btn, r.fg);
    set_color(ed->bg_check, ed->bg_btn, r.bg);
    guint opener = opener_index(r.open);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(ed->open_type), opener);
    gtk_editable_set_text(GTK_EDITABLE(ed->open_cmd), opener == kCustomCommand ? r.open.c_str() : "");
    update_state();
}

void refresh_list(int select) {
    ed->loading = true;
    while (GtkWidget *c = gtk_widget_get_first_child(ed->list)) gtk_list_box_remove(GTK_LIST_BOX(ed->list), c);
    // Two columns: the name (all of the same width) | the extensions / what the rule matches.
    GtkSizeGroup *names = gtk_size_group_new(GTK_SIZE_GROUP_HORIZONTAL);
    for (const auto &r : rules()) {
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        gtk_widget_set_margin_top(row, 4);
        gtk_widget_set_margin_bottom(row, 4);
        gtk_widget_set_margin_start(row, 6);
        GtkWidget *name = gtk_label_new(row_name(r).c_str());
        gtk_label_set_xalign(GTK_LABEL(name), 0.0f);
        gtk_size_group_add_widget(names, name);
        GtkWidget *pat = gtk_label_new(row_pattern(r).c_str());
        gtk_label_set_xalign(GTK_LABEL(pat), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(pat), PANGO_ELLIPSIZE_END);
        gtk_widget_set_hexpand(pat, TRUE);
        gtk_widget_add_css_class(pat, "dim-label");
        gtk_box_append(GTK_BOX(row), name);
        gtk_box_append(GTK_BOX(row), gtk_separator_new(GTK_ORIENTATION_VERTICAL));
        gtk_box_append(GTK_BOX(row), pat);
        gtk_list_box_append(GTK_LIST_BOX(ed->list), row);
    }
    g_object_unref(names);
    ed->loading = false;

    int n = static_cast<int>(rules().size());
    if (select >= n) select = n - 1;
    ed->sel = select;
    if (select >= 0) gtk_list_box_select_row(GTK_LIST_BOX(ed->list), gtk_list_box_get_row_at_index(GTK_LIST_BOX(ed->list), select));
    load_form(select);
}

bool commit(const std::string &ok_text) {
    std::string err;
    bool ok = ed->host.apply(&err);
    say(ok ? ok_text : "Cannot save: " + err);
    return ok;
}

void on_row_selected(GtkListBox *, GtkListBoxRow *row, gpointer) {
    if (ed->loading) return;
    ed->sel = row ? gtk_list_box_row_get_index(row) : -1;
    load_form(ed->sel);
    say("");
}

void on_add(GtkButton *, gpointer) {
    ftypes::Rule r;
    r.name = "New rule";
    rules().push_back(r);
    refresh_list(static_cast<int>(rules().size()) - 1);
    commit("Rule added. Set what it matches, then press Apply.");
}

void on_remove(GtkButton *, gpointer) {
    if (ed->sel < 0) { say("Select a rule first."); return; }
    int keep = ed->sel;
    rules().erase(rules().begin() + ed->sel);
    refresh_list(keep);
    commit("Rule removed.");
}

void on_move(GtkButton *, gpointer dir) {
    int to = ed->sel + GPOINTER_TO_INT(dir);
    if (ed->sel < 0 || to < 0 || to >= static_cast<int>(rules().size())) return;
    std::swap(rules()[ed->sel], rules()[to]);
    refresh_list(to);
    commit("Rules are tried from the top; the first match wins.");
}

void on_defaults(GtkButton *, gpointer) {
    rules() = ftypes::defaults();
    refresh_list(0);
    commit("Default rules restored.");
}

void on_apply(GtkButton *apply_btn, gpointer) {
    if (ed->sel < 0) { say("Select a rule or press Add."); return; }

    ftypes::Rule r;
    r.name = gtk_editable_get_text(GTK_EDITABLE(ed->name));
    r.match = static_cast<ftypes::Match>(gtk_drop_down_get_selected(GTK_DROP_DOWN(ed->match)));
    r.pattern = ftypes::needs_pattern(r.match) ? gtk_editable_get_text(GTK_EDITABLE(ed->pattern)) : "";
    if (ftypes::needs_pattern(r.match) && r.pattern.find_first_not_of(" ,;\t") == std::string::npos) {
        say(std::string(ftypes::match_title(r.match)) + ": enter what it should match (e.g. jpg png).");
        return;
    }
    std::string twice;
    if (ftypes::needs_pattern(r.match)) r.pattern = sorted_pattern(r.pattern, twice);
    if (gtk_check_button_get_active(GTK_CHECK_BUTTON(ed->fg_check))) r.fg = color_of(ed->fg_btn);
    if (gtk_check_button_get_active(GTK_CHECK_BUTTON(ed->bg_check))) r.bg = color_of(ed->bg_btn);
    guint opener = gtk_drop_down_get_selected(GTK_DROP_DOWN(ed->open_type));
    if (opener < kCustomCommand) r.open = kOpeners[opener].value;
    if (opener == kCustomCommand) {
        r.open = gtk_editable_get_text(GTK_EDITABLE(ed->open_cmd));
        if (r.open.find_first_not_of(" \t") == std::string::npos) {
            say("Custom command: enter the program and its parameters, e.g. mpv {F}");
            return;
        }
    }
    rules()[ed->sel] = r;
    int keep = ed->sel;
    refresh_list(keep);
    if (commit(twice.empty() ? "Saved." : "Saved. Was there twice, kept once: " + twice))
        settingsui::flash_saved(GTK_WIDGET(apply_btn));
}

GtkWidget *captioned(GtkWidget *grid, int row, const char *caption, GtkWidget *w) {
    GtkWidget *l = settingsui::caption(caption);
    gtk_grid_attach(GTK_GRID(grid), l, 0, row, 1, 1);
    gtk_widget_set_hexpand(w, TRUE);
    gtk_grid_attach(GTK_GRID(grid), w, 1, row, 1, 1);
    return w;
}

GtkWidget *colour_box(GtkWidget **check, GtkWidget **btn) {
    *check = gtk_check_button_new_with_label("custom");
    *btn = colorpick::button_new();
    GtkWidget *tick = *check;                     // a colour chosen = "custom" on
    colorpick::on_changed(*btn, [tick](GtkWidget *) { gtk_check_button_set_active(GTK_CHECK_BUTTON(tick), TRUE); });
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(box), *check);
    gtk_box_append(GTK_BOX(box), *btn);
    gtk_widget_set_halign(box, GTK_ALIGN_START);
    return box;
}

GtkWidget *small_button(const char *label, GCallback cb, gpointer data = nullptr) {
    GtkWidget *b = gtk_button_new_with_label(label);
    g_signal_connect(b, "clicked", cb, data);
    return b;
}

} // namespace

GtkWidget *build(const Host &host) {
    delete ed;
    ed = new Editor;
    ed->host = host;

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    settingsui::page_margin(root);
    gtk_widget_set_hexpand(root, TRUE);
    gtk_widget_set_vexpand(root, TRUE);

    // Resizable split: the rules on top, the selected rule below (the fields get the whole width); the divider
    // can be dragged.
    GtkWidget *body = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
    gtk_paned_set_wide_handle(GTK_PANED(body), TRUE);
    gtk_paned_set_shrink_start_child(GTK_PANED(body), FALSE);
    gtk_paned_set_shrink_end_child(GTK_PANED(body), TRUE);
    gtk_paned_set_resize_start_child(GTK_PANED(body), TRUE);
    gtk_paned_set_resize_end_child(GTK_PANED(body), TRUE);
    gtk_widget_set_vexpand(body, TRUE);
    gtk_box_append(GTK_BOX(root), body);

    // --- top: the rules, tried from the top
    GtkWidget *left = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_size_request(left, -1, 200);
    GtkWidget *hint = gtk_label_new("Rules are tried from the top; the first match wins.");
    gtk_label_set_xalign(GTK_LABEL(hint), 0.0f);
    settingsui::note(hint);
    gtk_box_append(GTK_BOX(left), hint);

    ed->list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(ed->list), GTK_SELECTION_SINGLE);
    g_signal_connect(ed->list, "row-selected", G_CALLBACK(on_row_selected), nullptr);
    GtkWidget *sw = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), ed->list);
    gtk_widget_set_vexpand(sw, TRUE);
    gtk_box_append(GTK_BOX(left), sw);

    GtkWidget *tools = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_append(GTK_BOX(tools), small_button("Add", G_CALLBACK(on_add)));
    gtk_box_append(GTK_BOX(tools), small_button("Remove", G_CALLBACK(on_remove)));
    gtk_box_append(GTK_BOX(tools), small_button("▲", G_CALLBACK(on_move), GINT_TO_POINTER(-1)));
    gtk_box_append(GTK_BOX(tools), small_button("▼", G_CALLBACK(on_move), GINT_TO_POINTER(1)));
    GtkWidget *tools_gap = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);      // Restore on the right of the same row
    gtk_widget_set_hexpand(tools_gap, TRUE);
    gtk_box_append(GTK_BOX(tools), tools_gap);
    gtk_box_append(GTK_BOX(tools), small_button("Restore default rules", G_CALLBACK(on_defaults)));
    gtk_box_append(GTK_BOX(left), tools);
    gtk_widget_set_vexpand(left, TRUE);
    GtkWidget *left_card = settingsui::card("Rules", left);
    gtk_widget_set_margin_bottom(left_card, 6);
    gtk_paned_set_start_child(GTK_PANED(body), left_card);
    gtk_paned_set_position(GTK_PANED(body), 470);          // about 12 rules shown

    // --- below: the selected rule
    GtkWidget *form = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(form), 8);
    gtk_grid_set_column_spacing(GTK_GRID(form), 10);
    gtk_widget_set_hexpand(form, TRUE);

    ed->name = captioned(form, 0, "Name", gtk_entry_new());

    std::vector<const char *> titles;
    for (int i = 0; i < ftypes::kMatchCount; ++i) titles.push_back(ftypes::match_title(static_cast<ftypes::Match>(i)));
    titles.push_back(nullptr);
    ed->match = captioned(form, 1, "Matches", gtk_drop_down_new_from_strings(titles.data()));
    g_signal_connect(ed->match, "notify::selected", G_CALLBACK(+[](GObject *, GParamSpec *, gpointer) { if (ed) update_state(); }), nullptr);

    ed->pattern = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(ed->pattern), "jpg png webp   |   *.log   |   video/*");
    captioned(form, 2, "Pattern", ed->pattern);

    captioned(form, 3, "Text color", colour_box(&ed->fg_check, &ed->fg_btn));
    captioned(form, 4, "Background", colour_box(&ed->bg_check, &ed->bg_btn));

    std::vector<const char *> opens;
    for (const Opener &o : kOpeners) opens.push_back(o.title);
    opens.push_back("Custom command");
    opens.push_back(nullptr);
    ed->open_type = captioned(form, 5, "Open with", gtk_drop_down_new_from_strings(opens.data()));
    g_signal_connect(ed->open_type, "notify::selected", G_CALLBACK(+[](GObject *, GParamSpec *, gpointer) { if (ed) update_state(); }), nullptr);

    ed->open_cmd = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(ed->open_cmd), "Program and parameters, e.g. mpv {F}");
    captioned(form, 6, "Command", ed->open_cmd);

    GtkWidget *help = gtk_label_new(
        "The colors apply to the whole row. Placeholders in the command: {f} name, {F} full path of the file, "
        "{p} its directory, {op} directory of the other panel.");
    gtk_label_set_wrap(GTK_LABEL(help), TRUE);
    gtk_label_set_xalign(GTK_LABEL(help), 0.0f);
    settingsui::note(help);
    gtk_grid_attach(GTK_GRID(form), help, 0, 7, 2, 1);
    GtkWidget *form_card = settingsui::card("Selected rule", form);
    gtk_widget_set_margin_top(form_card, 6);
    gtk_widget_set_valign(form_card, GTK_ALIGN_START);
    GtkWidget *form_sw = gtk_scrolled_window_new();       // a narrow window scrolls the form instead of cutting it off
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(form_sw), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(form_sw), form_card);
    gtk_widget_set_size_request(form_sw, -1, 200);
    gtk_paned_set_end_child(GTK_PANED(body), form_sw);

    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    ed->status = gtk_label_new("");
    gtk_widget_set_hexpand(ed->status, TRUE);
    gtk_widget_set_halign(ed->status, GTK_ALIGN_START);
    GtkWidget *apply = small_button("Apply", G_CALLBACK(on_apply));
    gtk_widget_add_css_class(apply, "suggested-action");
    gtk_box_append(GTK_BOX(row), ed->status);
    if (host.close) {                            // dialog style: Close first, the main action (Apply) last
        GtkWidget *cl = gtk_button_new_with_label("Close");
        g_signal_connect_swapped(cl, "clicked", G_CALLBACK(+[](gpointer p) { (*static_cast<std::function<void()> *>(p))(); }),
                                 new std::function<void()>(host.close));
        gtk_widget_set_size_request(cl, 88, -1);
        gtk_box_append(GTK_BOX(row), cl);
    }
    gtk_widget_set_size_request(apply, 88, -1);
    gtk_box_append(GTK_BOX(row), apply);
    gtk_box_append(GTK_BOX(root), row);

    g_signal_connect(root, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer) {
        delete ed;
        ed = nullptr;
    }), nullptr);

    refresh_list(rules().empty() ? -1 : 0);
    return root;
}

} // namespace ftedit
