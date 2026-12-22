// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "buttoned.hh"

#include "colorpick.hh"
#include "settingsui.hh"

#include <algorithm>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <tuple>
#include <vector>

namespace buttoned {
namespace {

enum Type { Unchanged = 0, NoFunction = 1, System = 2, Custom = 3, Script = 4 };

// Widgets of one click (0 = left, 1 = right).
struct SideForm {
    GtkWidget *label = nullptr, *fg_check = nullptr, *fg_btn = nullptr, *bg_check = nullptr, *bg_btn = nullptr;
    GtkWidget *type = nullptr, *func = nullptr, *arg = nullptr, *key = nullptr;
};

struct Editor {
    Host host;
    std::vector<GtkWidget *> cells[2];             // the buttons of the grids (relabelled while dragging)
    GtkWidget *root = nullptr, *bank_label = nullptr, *grid[2] = {nullptr, nullptr}, *status = nullptr;
    GtkWidget *rows_spin = nullptr, *cols_spin = nullptr, *copy_check = nullptr;
    SideForm form[2];
    GtkCssProvider *css = nullptr;
    int bank = 0, slot = -1;
    bool updating = false;
    GtkWidget *preset_dd = nullptr;                // Button set: Simple / By Author / Custom
    GtkWidget *preset_row = nullptr, *preset_hint = nullptr;   // its row (the settings window moves it up)
    // search and duplicates: the buttons found (bank key, slot, side) are marked in the grids; results lists them
    GtkWidget *search = nullptr, *results = nullptr;
    std::set<std::tuple<int, int, int>> found, dups;
    // Undo: the whole configuration as it was before each change (a drop, an edited button, Restore, banks, size)
    std::vector<bcfg::Config> undo, redo;          // redo: what Undo took back (a new change empties it)
    GtkWidget *undo_btn = nullptr, *redo_btn = nullptr;
};
Editor *ed = nullptr;

// ---- helpers --------------------------------------------------------------

bool parse_color(const std::string &s, GdkRGBA &out) { return !s.empty() && gdk_rgba_parse(&out, s.c_str()); }

bool same_color(const std::string &a, const std::string &b) {
    GdkRGBA x, y;
    bool pa = parse_color(a, x), pb = parse_color(b, y);
    if (pa != pb) return false;
    return !pa || gdk_rgba_equal(&x, &y);
}

std::string color_of(GtkWidget *btn) {
    return colorpick::css(btn);
}

void set_color(GtkWidget *check, GtkWidget *btn, const std::string &css) {
    GdkRGBA c;
    bool ok = parse_color(css, c);
    if (ok) colorpick::set_rgba(btn, &c);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(check), ok);
}

const CommandInfo *command_at(int index) {
    return index >= 0 && index < static_cast<int>(ed->host.commands.size()) ? &ed->host.commands[index] : nullptr;
}

// The list of internal commands: one list, a heading over each group (the host gives them sorted by group).
GtkWidget *command_dropdown() {
    GtkStringList *names = gtk_string_list_new(nullptr);
    for (const auto &c : ed->host.commands) gtk_string_list_append(names, c.title.c_str());
    int group_no = 0;                                    // the number of the group (in the order of the host)
    for (guint i = 0; i < ed->host.commands.size(); ++i) {
        if (i > 0 && ed->host.commands[i].category != ed->host.commands[i - 1].category) ++group_no;
        GObject *o = G_OBJECT(g_list_model_get_item(G_LIST_MODEL(names), i));
        g_object_set_data(o, "group", const_cast<char *>(ed->host.commands[i].category.c_str()));
        g_object_set_data(o, "group-no", GINT_TO_POINTER(group_no + 1));
        bool first = i == 0 || ed->host.commands[i].category != ed->host.commands[i - 1].category;
        g_object_set_data(o, "group-first", GINT_TO_POINTER(first ? 1 : 0));   // its row shows the group's name
        g_object_unref(o);
    }
    // the sections: by the group number (the list is in that order already, so nothing moves)
    GtkCustomSorter *by_group = gtk_custom_sorter_new(+[](gconstpointer a, gconstpointer b, gpointer) -> int {
        int ga = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(a), "group-no"));
        int gb = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "group-no"));
        return ga < gb ? GTK_ORDERING_SMALLER : ga > gb ? GTK_ORDERING_LARGER : GTK_ORDERING_EQUAL;
    }, nullptr, nullptr);
    GtkSortListModel *sections = gtk_sort_list_model_new(G_LIST_MODEL(names), nullptr);
    gtk_sort_list_model_set_section_sorter(sections, GTK_SORTER(by_group));
    g_object_unref(by_group);
    GtkWidget *dd = gtk_drop_down_new(G_LIST_MODEL(sections),
                                      gtk_property_expression_new(GTK_TYPE_STRING_OBJECT, nullptr, "string"));
    // between two groups only a line (none above the first one)
    GtkListItemFactory *head = gtk_signal_list_item_factory_new();
    g_signal_connect(head, "setup", G_CALLBACK(+[](GtkSignalListItemFactory *, GObject *o, gpointer) {
        GtkWidget *line = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
        gtk_widget_set_margin_top(line, 6);
        gtk_widget_set_margin_bottom(line, 6);
        gtk_list_header_set_child(GTK_LIST_HEADER(o), line);
    }), nullptr);
    g_signal_connect(head, "bind", G_CALLBACK(+[](GtkSignalListItemFactory *, GObject *o, gpointer) {
        gtk_widget_set_visible(gtk_list_header_get_child(GTK_LIST_HEADER(o)),
                               gtk_list_header_get_start(GTK_LIST_HEADER(o)) > 0);
    }), nullptr);
    // a row of the open list: the command, and on the right of the first one of a group the group's name (dimmed)
    GtkListItemFactory *rows = gtk_signal_list_item_factory_new();
    g_signal_connect(rows, "setup", G_CALLBACK(+[](GtkSignalListItemFactory *, GObject *o, gpointer) {
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 24);
        GtkWidget *title = gtk_label_new("");
        gtk_label_set_xalign(GTK_LABEL(title), 0.0f);
        gtk_widget_set_hexpand(title, TRUE);
        gtk_widget_set_valign(title, GTK_ALIGN_CENTER);
        GtkWidget *group = gtk_label_new("");
        gtk_label_set_xalign(GTK_LABEL(group), 1.0f);
        gtk_widget_set_valign(group, GTK_ALIGN_CENTER);
        gtk_widget_add_css_class(group, "dim-label");    // bold by its attributes: ".heading" of the settings window
        PangoAttrList *bold = pango_attr_list_new();      // has a top margin and a bigger font (it would sit lower)
        pango_attr_list_insert(bold, pango_attr_weight_new(PANGO_WEIGHT_BOLD));
        gtk_label_set_attributes(GTK_LABEL(group), bold);
        pango_attr_list_unref(bold);
        gtk_box_append(GTK_BOX(box), title);
        gtk_box_append(GTK_BOX(box), group);
        gtk_list_item_set_child(GTK_LIST_ITEM(o), box);
    }), nullptr);
    g_signal_connect(rows, "bind", G_CALLBACK(+[](GtkSignalListItemFactory *, GObject *o, gpointer) {
        GObject *item = G_OBJECT(gtk_list_item_get_item(GTK_LIST_ITEM(o)));
        GtkWidget *title = gtk_widget_get_first_child(gtk_list_item_get_child(GTK_LIST_ITEM(o)));
        GtkWidget *group = gtk_widget_get_next_sibling(title);
        gtk_label_set_text(GTK_LABEL(title), item ? gtk_string_object_get_string(GTK_STRING_OBJECT(item)) : "");
        bool first = item && g_object_get_data(item, "group-first");
        const char *g = item ? static_cast<const char *>(g_object_get_data(item, "group")) : nullptr;
        gtk_label_set_text(GTK_LABEL(group), first && g ? g : "");
    }), nullptr);
    gtk_drop_down_set_list_factory(GTK_DROP_DOWN(dd), rows);
    g_object_unref(rows);
    // the chosen command on the closed button: cut with "…" (a long name such as "Checksums of the selected files
    // (MD5, SHA-1 …)" widened the whole Settings page past the window's edge)
    GtkListItemFactory *shown = gtk_signal_list_item_factory_new();
    g_signal_connect(shown, "setup", G_CALLBACK(+[](GtkSignalListItemFactory *, GObject *o, gpointer) {
        GtkWidget *l = gtk_label_new("");
        gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
        gtk_label_set_width_chars(GTK_LABEL(l), 10);
        gtk_list_item_set_child(GTK_LIST_ITEM(o), l);
    }), nullptr);
    g_signal_connect(shown, "bind", G_CALLBACK(+[](GtkSignalListItemFactory *, GObject *o, gpointer) {
        GObject *item = G_OBJECT(gtk_list_item_get_item(GTK_LIST_ITEM(o)));
        gtk_label_set_text(GTK_LABEL(gtk_list_item_get_child(GTK_LIST_ITEM(o))),
                           item ? gtk_string_object_get_string(GTK_STRING_OBJECT(item)) : "");
    }), nullptr);
    gtk_drop_down_set_factory(GTK_DROP_DOWN(dd), shown);
    g_object_unref(shown);
    gtk_drop_down_set_header_factory(GTK_DROP_DOWN(dd), head);
    g_object_unref(head);
    return dd;
}

bool g_keep_note = false;      // a "Saved" message stays when the next button is selected
void say(const std::string &text) { gtk_label_set_text(GTK_LABEL(ed->status), text.c_str()); }

// A change made in the editor: the bar is the user's own now ("Custom" in Button set), saved and rebuilt.
bool save_edit(std::string *err) {
    ed->host.config->preset = "mine";
    return ed->host.apply(err);
}

// "Simple (1 bank)", "By Author (2 banks)" …: how many banks each set has, so switching is not confusing
// (with one bank only the buttons change, with more the ◂ / ▸ of the bar turn them).
std::string preset_label(int i) {
    int n = 0;
    bcfg::Config c;
    const std::string id = bcfg::kPresets[i].id;
    if (id == "mine" && (ed->host.config->preset.empty() || ed->host.config->preset == "mine")) n = ed->host.banks();
    else if (bcfg::load_preset(id, c)) n = c.banks;
    std::string s = bcfg::kPresets[i].name;
    if (n > 0) s += " (" + std::to_string(n) + (n == 1 ? " bank)" : " banks)");
    return s;
}

void preset_labels() {
    GtkStringList *sl = GTK_STRING_LIST(gtk_drop_down_get_model(GTK_DROP_DOWN(ed->preset_dd)));
    std::vector<std::string> v;
    for (int i = 0; i < 3; ++i) v.push_back(preset_label(i));
    for (int i = 0; i < 3; ++i)
        if (v[i] != gtk_string_list_get_string(sl, i)) {
            const char *one[] = {v[i].c_str(), nullptr};
            gtk_string_list_splice(sl, i, 1, one);
        }
}

int preset_index(const std::string &id) {
    for (int i = 0; i < 3; ++i)
        if (id == bcfg::kPresets[i].id) return i;
    return 2;                                   // "" = the user's own set from before the sets (or a removed set): Custom
}

// Before a change: keep the configuration as it is now, for Undo (the last 50 changes).
void undo_buttons() {
    if (ed->undo_btn) gtk_widget_set_sensitive(ed->undo_btn, !ed->undo.empty());
    if (ed->redo_btn) gtk_widget_set_sensitive(ed->redo_btn, !ed->redo.empty());
}

void remember() {
    ed->undo.push_back(*ed->host.config);
    if (ed->undo.size() > 50) ed->undo.erase(ed->undo.begin());
    ed->redo.clear();                                  // a new change: the steps taken back are gone
    undo_buttons();
}

void refresh_grids();
void select_slot(int slot);
void commit_form();

// Undo: the configuration before the last change comes back, is saved and the bar rebuilt.
// Undo (back = true) / Redo: the configuration of the other list comes back, is saved and the bar rebuilt.
void step(bool back) {
    if (!ed) return;
    commit_form();                                     // a form being edited is a change too: Undo takes it back
    auto &from = back ? ed->undo : ed->redo, &to = back ? ed->redo : ed->undo;
    if (from.empty()) return;
    to.push_back(*ed->host.config);
    *ed->host.config = from.back();
    from.pop_back();
    undo_buttons();
    std::string err;
    bool ok = ed->host.apply(&err);
    if (ed->bank > ed->host.banks()) ed->bank = 0;     // a bank that came back / went away
    select_slot(ed->slot);
    say(ok ? (back ? "Undone." : "Redone.") : "Cannot save: " + err);
}

// The last "bank" of the selector is the column of path buttons.
bool is_path() { return ed->bank >= ed->host.banks(); }
int key() { return is_path() ? bcfg::kPathBank : ed->bank; }
int ncols() { return is_path() ? 1 : ed->host.cols(); }
int nslots() { return is_path() ? (ed->host.config->owned ? std::max(ed->host.rows(), ed->host.config->prows()) : ed->host.rows()) : ed->host.rows() * ed->host.cols(); }

bool is_base(const bcfg::Func &f) { return f.id == "base"; }
bool is_custom(const bcfg::Func &f) { return f.id == "shell"; }
bool is_script(const bcfg::Func &f) { return f.id == "script"; }

// ---- grids ---------------------------------------------------------------

void on_cell(GtkButton *, gpointer slot);
void select_slot(int slot);

struct Look { std::string text, fg, bg; bool shown; };

Look look_of(const ButtonSpec &e, int side) {
    if (side == 0) return {e.label.empty() ? "·" : e.label, e.fg, e.bg, true};
    bool own = !e.right_label.empty() || !e.right_fg.empty() || !e.right_bg.empty();
    if (!e.on_right && !own) return {"—", "", "", false};
    return {!e.right_label.empty() ? e.right_label : (e.label.empty() ? "·" : e.label),
            !e.right_fg.empty() ? e.right_fg : e.fg,
            !e.right_bg.empty() ? e.right_bg : e.bg, true};
}

int g_drag_bank = -1;            // the bank the dragged button comes from (-1 = no drag)
guint g_spring = 0;              // the timer that turns the bank while a dragged button hovers over ◂ / ▸

void refresh_grids();
void relabel_grids();

void spring_stop() {
    if (g_spring) g_source_remove(g_spring);
    g_spring = 0;
}

struct Drop { int from, fside, to, tside; bool copy; int fbank = -1, tbank = -1; };

void do_drop(const Drop &d) {
    commit_form();
    if (!(d.from == d.to && d.fside == d.tside && d.fbank == d.tbank)) remember();
    if (d.fbank >= 0 && d.tbank >= 0 && d.fbank != d.tbank) {   // into another bank (turned while dragging)
        ed->host.make_owned();
        if (d.copy) ed->host.config->copy_across(d.fbank, d.from, d.tbank, d.to);
        else ed->host.config->swap_across(d.fbank, d.from, d.tbank, d.to);
        std::string err;
        bool ok = save_edit(&err);
        select_slot(d.to);
        std::string bank = std::to_string(d.tbank + 1);
        say(ok ? (d.copy ? "Button copied to bank " + bank + "." : "Button moved to bank " + bank + ".") : "Cannot save: " + err);
        return;
    }
    if (d.from == d.to && d.fside == d.tside) { refresh_grids(); return; }
    ed->host.make_owned();
    if (d.fside != d.tside) {
        // Dragged between the left and the right grid: touch only those two sides.
        if (d.copy) ed->host.config->copy_side(key(), d.from, d.fside, d.to, d.tside);
        else ed->host.config->swap_side(key(), d.from, d.fside, d.to, d.tside);
    } else if (d.copy) ed->host.config->copy_slot(key(), d.from, d.to);
    else ed->host.config->swap_slots(key(), d.from, d.to);
    std::string err;
    bool ok = save_edit(&err);
    select_slot(d.to);
    say(ok ? (d.copy ? "Button copied." : "Buttons swapped.") : "Cannot save: " + err);
}

gboolean on_drop(GtkDropTarget *t, const GValue *v, double, double, gpointer to_slot) {
    if (!ed) return FALSE;
    GdkEvent *ev = gtk_event_controller_get_current_event(GTK_EVENT_CONTROLLER(t));
    bool ctrl = ev && (gdk_event_get_modifier_state(ev) & GDK_CONTROL_MASK);
    int src = g_value_get_int(v), dst = GPOINTER_TO_INT(to_slot);
    auto *d = new Drop{src % 100000, src / 100000, dst % 100000, dst / 100000,
                       ctrl || gtk_check_button_get_active(GTK_CHECK_BUTTON(ed->copy_check)),
                       g_drag_bank, is_path() ? -1 : ed->bank};
    spring_stop();
    // Rebuilding the grids destroys the widget that is still handling this drop: do it from an idle.
    g_idle_add(+[](gpointer p) -> gboolean {
        std::unique_ptr<Drop> dd(static_cast<Drop *>(p));
        if (ed) do_drop(*dd);
        return G_SOURCE_REMOVE;
    }, d);
    return TRUE;
}

// ---- dragging between banks: hold a dragged button over ◂ / ▸ and the bank turns (the grids are only
// relabelled, so the dragged button stays alive); drop it on any button of that bank.

gboolean spring_tick(gpointer dir) {
    if (!ed || g_drag_bank < 0 || ed->host.banks() < 2) { g_spring = 0; return G_SOURCE_REMOVE; }
    int banks = ed->host.banks();
    ed->bank = (ed->bank + GPOINTER_TO_INT(dir) + banks) % banks;   // the path column is skipped
    ed->slot = -1;
    relabel_grids();
    return G_SOURCE_CONTINUE;                                    // hovering longer turns further
}


void bank_drop_target(GtkWidget *arrow, int dir) {
    GtkDropTarget *tgt = gtk_drop_target_new(G_TYPE_INT, static_cast<GdkDragAction>(GDK_ACTION_COPY | GDK_ACTION_MOVE));
    g_signal_connect(tgt, "enter", G_CALLBACK(+[](GtkDropTarget *, double, double, gpointer d) -> GdkDragAction {
        spring_stop();
        if (g_drag_bank >= 0) g_spring = g_timeout_add(600, spring_tick, d);
        return GDK_ACTION_MOVE;
    }), GINT_TO_POINTER(dir));
    g_signal_connect(tgt, "leave", G_CALLBACK(+[](GtkDropTarget *, gpointer) { spring_stop(); }), nullptr);
    g_signal_connect(tgt, "drop", G_CALLBACK(+[](GtkDropTarget *, const GValue *, double, double, gpointer) -> gboolean {
        spring_stop();
        return FALSE;                                            // dropped on the arrow itself: nothing
    }), nullptr);
    gtk_widget_add_controller(arrow, GTK_EVENT_CONTROLLER(tgt));
    gtk_widget_set_tooltip_text(arrow, dir < 0 ? "Previous bank (hold a dragged button here to go to the previous bank)"
                                               : "Next bank (hold a dragged button here to go to the next bank)");
}

void make_draggable(GtkWidget *b, int slot, int side) {
    slot += side * 100000;
    GtkDragSource *src = gtk_drag_source_new();
    gtk_drag_source_set_actions(src, static_cast<GdkDragAction>(GDK_ACTION_COPY | GDK_ACTION_MOVE));
    g_signal_connect(src, "prepare", G_CALLBACK(+[](GtkDragSource *, double, double, gpointer s) -> GdkContentProvider * {
        GValue v = G_VALUE_INIT;
        g_value_init(&v, G_TYPE_INT);
        g_value_set_int(&v, GPOINTER_TO_INT(s));
        GdkContentProvider *p = gdk_content_provider_new_for_value(&v);
        g_value_unset(&v);
        return p;
    }), GINT_TO_POINTER(slot));
    g_signal_connect(src, "drag-begin", G_CALLBACK(+[](GtkDragSource *s, GdkDrag *, gpointer w) {
        // a still picture of the button: the grid shows another bank while dragging, the icon must not follow it
        GdkPaintable *live = gtk_widget_paintable_new(GTK_WIDGET(w));
        GdkPaintable *pa = gdk_paintable_get_current_image(live);
        gtk_drag_source_set_icon(s, pa, 0, 0);
        g_object_unref(pa);
        g_object_unref(live);
        g_drag_bank = ed && !is_path() ? ed->bank : -1;
    }), b);
    g_signal_connect(src, "drag-end", G_CALLBACK(+[](GtkDragSource *, GdkDrag *, gboolean, gpointer) {
        spring_stop();
        bool turned = ed && g_drag_bank >= 0 && g_drag_bank != ed->bank;
        g_drag_bank = -1;
        // no drop after the bank turned (cancelled): the grids are built again for the bank now shown
        if (turned) g_idle_add_once([](gpointer) { if (ed) refresh_grids(); }, nullptr);
    }), nullptr);
    gtk_widget_add_controller(b, GTK_EVENT_CONTROLLER(src));

    GtkDropTarget *tgt = gtk_drop_target_new(G_TYPE_INT, static_cast<GdkDragAction>(GDK_ACTION_COPY | GDK_ACTION_MOVE));
    g_signal_connect(tgt, "drop", G_CALLBACK(on_drop), GINT_TO_POINTER(slot));
    gtk_widget_add_controller(b, GTK_EVENT_CONTROLLER(tgt));
}

void refresh_grids() {
    std::string css;
    for (int side = 0; side < 2; ++side) {
        GtkWidget *grid = ed->grid[side];
        while (GtkWidget *c = gtk_widget_get_first_child(grid)) gtk_grid_remove(GTK_GRID(grid), c);
        ed->cells[side].clear();

        for (int i = 0; i < nslots(); ++i) {
            ButtonSpec e = ed->host.effective(key(), i);
            Look lk = look_of(e, side);
            GtkWidget *b = gtk_button_new_with_label(lk.text.c_str());
            gtk_widget_set_hexpand(b, TRUE);
            gtk_widget_set_vexpand(b, FALSE);
            gtk_widget_set_focusable(b, FALSE);
            if (GtkWidget *child = gtk_button_get_child(GTK_BUTTON(b)); child && GTK_IS_LABEL(child)) {
                gtk_label_set_ellipsize(GTK_LABEL(child), PANGO_ELLIPSIZE_END);
                gtk_label_set_width_chars(GTK_LABEL(child), 5);
            }
            const std::string &title = side == 0 ? e.left_title : e.right_title;
            std::string tip = lk.text + (title.empty() ? (side == 0 || e.on_right ? "\n(built-in function)" : "") : "\n" + title);
            tip += "\nDrag onto another button to swap, Ctrl+drag to copy; hold it over ◂ / ▸ to reach another bank";
            gtk_widget_set_tooltip_text(b, tip.c_str());

            std::string cls = std::string("edc") + (side == 0 ? "L-" : "R-") + std::to_string(i);
            gtk_widget_add_css_class(b, cls.c_str());
            if (lk.shown && (!lk.fg.empty() || !lk.bg.empty())) {
                css += "button." + cls + " {";
                if (!lk.bg.empty()) css += " background: " + lk.bg + ";";
                if (!lk.fg.empty()) css += " color: " + lk.fg + ";";
                css += " }\n";
            }
            if (i == ed->slot) gtk_widget_add_css_class(b, "ed-selected");
            if (ed->found.count({key(), i, side})) gtk_widget_add_css_class(b, "ed-found");
            if (ed->dups.count({key(), i, side})) gtk_widget_add_css_class(b, "ed-dup");
            g_signal_connect(b, "clicked", G_CALLBACK(on_cell), GINT_TO_POINTER(i));
            make_draggable(b, i, side);
            ed->cells[side].push_back(b);
            gtk_grid_attach(GTK_GRID(grid), b, i % ncols(), i / ncols(), 1, 1);
        }
    }
    css += "button.ed-selected { outline: 3px solid #e5a50a; outline-offset: -1px; }\n";
    css += "button.ed-found { outline: 3px solid #33d17a; outline-offset: -1px; }\n";
    css += "button.ed-dup { outline: 3px dashed #f66151; outline-offset: -1px; }\n";
    css += "button.ed-selected.ed-found, button.ed-selected.ed-dup { outline-color: #e5a50a; }\n";
    gtk_css_provider_load_from_string(ed->css, css.c_str());

    std::string t = is_path() ? "Path column" : "Bank " + std::to_string(ed->bank + 1) + "/" + std::to_string(ed->host.banks());
    gtk_label_set_text(GTK_LABEL(ed->bank_label), t.c_str());

    ed->updating = true;
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(ed->rows_spin), ed->host.rows());
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(ed->cols_spin), ed->host.cols());
    if (ed->preset_dd) {
        preset_labels();
        gtk_drop_down_set_selected(GTK_DROP_DOWN(ed->preset_dd), preset_index(ed->host.config->preset));
    }
    ed->updating = false;
}

// Button set: the banks of a ready-made set replace the current ones. The user's own banks ("Custom") are kept in
// buttons-mine.conf first, so choosing Custom brings them back; Undo takes the switch back too.
void on_preset(GObject *dd, GParamSpec *, gpointer) {
    if (!ed || ed->updating) return;
    int i = static_cast<int>(gtk_drop_down_get_selected(GTK_DROP_DOWN(dd)));
    if (i < 0 || i > 3) return;
    std::string id = bcfg::kPresets[i].id;
    bcfg::Config &cur = *ed->host.config;
    std::string now = cur.preset.empty() ? "mine" : cur.preset;
    if (id == now) return;
    bcfg::Config set;
    if (!bcfg::load_preset(id, set)) {
        say(id == "mine" ? "Nothing is kept as Custom yet: change the buttons of a set and they become Custom."
                         : "Cannot load the button set.");
        refresh_grids();
        return;
    }
    commit_form();
    remember();
    ed->host.make_owned();                      // the path column as it is now stays
    bool kept = now == "mine" && bcfg::save_mine(cur);
    bcfg::use_preset(cur, set);
    std::string err;
    bool ok = ed->host.apply(&err);
    ed->bank = 0;
    select_slot(-1);
    say(ok ? std::string("Button set: ") + bcfg::kPresets[i].name +
                 (kept ? ". Your own buttons are kept: choose Custom to get them back." : ".")
           : "Cannot save: " + err);
}

// The same buttons show another bank (labels, tooltips, colours): used while a button is dragged.
void relabel_grids() {
    std::string css;
    for (int side = 0; side < 2; ++side)
        for (int i = 0; i < static_cast<int>(ed->cells[side].size()); ++i) {
            GtkWidget *b = ed->cells[side][i];
            ButtonSpec e = ed->host.effective(key(), i);
            Look lk = look_of(e, side);
            gtk_button_set_label(GTK_BUTTON(b), lk.text.c_str());
            if (GtkWidget *child = gtk_button_get_child(GTK_BUTTON(b)); child && GTK_IS_LABEL(child)) {
                gtk_label_set_ellipsize(GTK_LABEL(child), PANGO_ELLIPSIZE_END);
                gtk_label_set_width_chars(GTK_LABEL(child), 5);
            }
            gtk_widget_set_tooltip_text(b, lk.text.c_str());
            gtk_widget_remove_css_class(b, "ed-selected");
            std::string cls = std::string("edc") + (side == 0 ? "L-" : "R-") + std::to_string(i);
            if (lk.shown && (!lk.fg.empty() || !lk.bg.empty())) {
                css += "button." + cls + " {";
                if (!lk.bg.empty()) css += " background: " + lk.bg + ";";
                if (!lk.fg.empty()) css += " color: " + lk.fg + ";";
                css += " }\n";
            }
        }
    css += "button.ed-selected { outline: 3px solid #e5a50a; outline-offset: -1px; }\n";
    gtk_css_provider_load_from_string(ed->css, css.c_str());
    std::string t = "Bank " + std::to_string(ed->bank + 1) + "/" + std::to_string(ed->host.banks());
    gtk_label_set_text(GTK_LABEL(ed->bank_label), t.c_str());
}

// ---- form <-> button -------------------------------------------------------

void update_side_state(int side) {
    SideForm &f = ed->form[side];
    int type = static_cast<int>(gtk_drop_down_get_selected(GTK_DROP_DOWN(f.type)));
    const CommandInfo *c = command_at(static_cast<int>(gtk_drop_down_get_selected(GTK_DROP_DOWN(f.func))));

    gtk_widget_set_sensitive(f.func, type == System);
    bool needs_arg = type == Custom || type == Script || (type == System && c && !c->arg_label.empty());
    gtk_widget_set_sensitive(f.arg, needs_arg);
    if (type == Custom)
        gtk_entry_set_placeholder_text(GTK_ENTRY(f.arg), "The whole command: program and parameters, e.g. subl {F}");
    else if (type == Script)
        gtk_entry_set_placeholder_text(GTK_ENTRY(f.arg), "Path of the sh script and parameters, e.g. ~/bin/pack.sh {A} (empty = run the selected file)");
    else
        gtk_entry_set_placeholder_text(GTK_ENTRY(f.arg), type == System && c ? c->arg_label.c_str() : "");
    if (!needs_arg) gtk_editable_set_text(GTK_EDITABLE(f.arg), "");
}

void load_side(int side, const ButtonSpec &e, const bcfg::Side &o) {
    SideForm &f = ed->form[side];
    gtk_editable_set_text(GTK_EDITABLE(f.label), (side == 0 ? e.label : e.right_label).c_str());
    set_color(f.fg_check, f.fg_btn, side == 0 ? e.fg : e.right_fg);
    set_color(f.bg_check, f.bg_btn, side == 0 ? e.bg : e.right_bg);

    guint type = Unchanged, func = 0;
    std::string arg;
    if (o.has_func) {
        if (o.func.empty()) {
            type = NoFunction;
        } else if (is_base(o.func)) {
            type = Unchanged;                   // an imported function: kept as it is
        } else if (is_custom(o.func)) {
            type = Custom;
            arg = o.func.arg;
        } else if (is_script(o.func)) {
            type = Script;
            arg = o.func.arg;
        } else {
            type = System;
            for (size_t i = 0; i < ed->host.commands.size(); ++i)
                if (ed->host.commands[i].id == o.func.id) { func = static_cast<guint>(i); break; }
            arg = o.func.arg;
        }
    }
    gtk_editable_set_text(GTK_EDITABLE(f.key), o.has_key ? o.key.c_str() : "");
    gtk_drop_down_set_selected(GTK_DROP_DOWN(f.type), type);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(f.func), func);
    update_side_state(side);
    if (gtk_widget_get_sensitive(f.arg)) gtk_editable_set_text(GTK_EDITABLE(f.arg), arg.c_str());
}

void select_slot(int slot) {
    ed->slot = slot;
    refresh_grids();
    if (slot < 0) { g_keep_note = false; return; }

    ButtonSpec e = ed->host.effective(key(), slot);
    const bcfg::Override *o = ed->host.config->find(key(), slot);
    bcfg::Override none;
    for (int side = 0; side < 2; ++side) load_side(side, e, (o ? *o : none).side[side]);
    if (!g_keep_note) say("");
    g_keep_note = false;
}

void on_cell(GtkButton *, gpointer slot) {
    int s = GPOINTER_TO_INT(slot);
    if (s != ed->slot) commit_form();
    select_slot(s);
}

// ---- search and duplicates ---------------------------------------------------------------------------
// Every button of every bank and of the path column: (bank key, slot, side) with what it shows and does.
struct Place { int bank, slot, side; std::string label, func; };

std::vector<Place> all_places() {
    std::vector<Place> out;
    int saved = ed->bank;
    int nb = std::max(1, ed->host.banks());
    for (int b = 0; b <= nb; ++b) {                     // the last one: the path column
        ed->bank = b;
        int k = key();
        for (int i = 0; i < nslots(); ++i) {
            ButtonSpec e = ed->host.effective(k, i);
            const bcfg::Override *o = ed->host.config->find(k, i);
            for (int side = 0; side < 2; ++side) {
                Look lk = look_of(e, side);
                if (!lk.shown && side == 1) continue;
                std::string func;
                if (o && o->side[side].has_func && !o->side[side].func.id.empty())
                    func = o->side[side].func.id + (o->side[side].func.arg.empty() ? "" : " " + o->side[side].func.arg);
                else
                    func = side == 0 ? e.left_title : e.right_title;
                if (side == 1 && !e.on_right) func.clear();
                out.push_back({k, i, side, lk.text == "·" || lk.text == "—" ? "" : lk.text, func});
            }
        }
    }
    ed->bank = saved;
    return out;
}

std::string where(const Place &p) {
    std::string s;
    if (p.bank == bcfg::kPathBank) s = "Path column, row " + std::to_string(p.slot + 1);
    else s = "Bank " + std::to_string(p.bank + 1) + ", row " + std::to_string(p.slot / std::max(1, ed->host.cols()) + 1) +
             ", column " + std::to_string(p.slot % std::max(1, ed->host.cols()) + 1);
    return s + (p.side ? " (right click)" : "");
}

void go_to(int bank, int slot) {
    commit_form();
    ed->bank = bank == bcfg::kPathBank ? std::max(1, ed->host.banks()) : bank;
    select_slot(slot);
}

// The results under the search: one line per button found, a click shows it.
void show_results(const std::vector<Place> &list, const std::string &head) {
    while (GtkWidget *c = gtk_widget_get_first_child(ed->results)) gtk_box_remove(GTK_BOX(ed->results), c);
    gtk_widget_set_visible(ed->results, !head.empty());
    if (head.empty()) return;
    GtkWidget *h = gtk_label_new(head.c_str());
    gtk_label_set_xalign(GTK_LABEL(h), 0.0f);
    gtk_label_set_wrap(GTK_LABEL(h), TRUE);
    gtk_box_append(GTK_BOX(ed->results), h);
    int n = 0;
    for (const Place &p : list) {
        if (++n > 40) break;
        std::string text = where(p) + ":  " + (p.label.empty() ? "(no label)" : p.label) + (p.func.empty() ? "" : "  ·  " + p.func);
        GtkWidget *b = gtk_button_new_with_label(text.c_str());
        gtk_widget_add_css_class(b, "flat");
        if (GtkWidget *l = gtk_button_get_child(GTK_BUTTON(b)); l && GTK_IS_LABEL(l)) gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
        g_object_set_data(G_OBJECT(b), "bank", GINT_TO_POINTER(p.bank));
        g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton *btn, gpointer slot) {
            go_to(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(btn), "bank")), GPOINTER_TO_INT(slot));
        }), GINT_TO_POINTER(p.slot));
        gtk_box_append(GTK_BOX(ed->results), b);
    }
}

// Typing in the search: the buttons whose label or function contain the text are marked green in every bank;
// the grid turns to the first bank with one (if the shown bank has none).
void on_search(GtkSearchEntry *e, gpointer) {
    std::string q = gtk_editable_get_text(GTK_EDITABLE(e));
    ed->found.clear();
    ed->dups.clear();
    if (q.empty()) {
        show_results({}, "");
        refresh_grids();
        return;
    }
    gchar *qf = g_utf8_casefold(q.c_str(), -1);
    std::vector<Place> hits;
    for (const Place &p : all_places()) {
        std::string hay = p.label + " " + p.func;
        gchar *hf = g_utf8_casefold(hay.c_str(), -1);
        if (std::strstr(hf, qf)) {
            hits.push_back(p);
            ed->found.insert({p.bank, p.slot, p.side});
        }
        g_free(hf);
    }
    g_free(qf);
    bool here = false;
    for (const Place &p : hits) here = here || p.bank == key();
    if (!here && !hits.empty()) ed->bank = hits[0].bank == bcfg::kPathBank ? std::max(1, ed->host.banks()) : hits[0].bank;
    show_results(hits, hits.empty() ? "Nothing found." : std::to_string(hits.size()) + " found (green; click a line to show it):");
    refresh_grids();
}

// Check duplicates: the same function on more buttons (colours and labels may differ): marked red, listed.
void on_dups(GtkButton *, gpointer) {
    gtk_editable_set_text(GTK_EDITABLE(ed->search), "");
    ed->found.clear();
    ed->dups.clear();
    std::map<std::string, std::vector<Place>> by_func;
    for (const Place &p : all_places())
        if (!p.func.empty() && p.func != "(built-in function)") by_func[p.func].push_back(p);
    std::vector<Place> list;
    int groups = 0;
    for (auto &[f, ps] : by_func) {
        if (ps.size() < 2) continue;
        ++groups;
        for (const Place &p : ps) {
            list.push_back(p);
            ed->dups.insert({p.bank, p.slot, p.side});
        }
    }
    bool here = false;                                  // the shown bank has none: turn to the first that has
    for (const Place &p : list) here = here || p.bank == key();
    if (!here && !list.empty()) ed->bank = list[0].bank == bcfg::kPathBank ? std::max(1, ed->host.banks()) : list[0].bank;
    show_results(list, groups == 0 ? "No duplicates: every function is on one button only."
                                   : std::to_string(groups) + (groups == 1 ? " function is" : " functions are") +
                                         " on more buttons (red; click a line to show it):");
    refresh_grids();
}

bool read_side(int side, const ButtonSpec &base, bcfg::Side &n) {
    SideForm &f = ed->form[side];
    const std::string &base_label = side == 0 ? base.label : base.right_label;
    const std::string &base_fg = side == 0 ? base.fg : base.right_fg;
    const std::string &base_bg = side == 0 ? base.bg : base.right_bg;
    const char *name = side == 0 ? "Left click" : "Right click";

    std::string text = gtk_editable_get_text(GTK_EDITABLE(f.label));
    n.has_label = text != base_label && !(side == 1 && text.empty());   // empty right label = same as left
    n.label = n.has_label ? text : "";

    std::string fg = color_of(f.fg_btn), bg = color_of(f.bg_btn);
    n.has_fg = gtk_check_button_get_active(GTK_CHECK_BUTTON(f.fg_check)) && !same_color(fg, base_fg);
    n.fg = n.has_fg ? fg : "";
    n.has_bg = gtk_check_button_get_active(GTK_CHECK_BUTTON(f.bg_check)) && !same_color(bg, base_bg);
    n.bg = n.has_bg ? bg : "";

    n.key = gtk_editable_get_text(GTK_EDITABLE(f.key));
    n.has_key = !n.key.empty();

    int type = static_cast<int>(gtk_drop_down_get_selected(GTK_DROP_DOWN(f.type)));
    std::string arg = gtk_editable_get_text(GTK_EDITABLE(f.arg));
    bool blank = arg.find_first_not_of(" \t") == std::string::npos;

    if (type == Unchanged) {                      // an imported function stays, otherwise no function
        if (!(n.has_func && is_base(n.func))) { n.has_func = false; n.func = {}; }
        return true;
    }
    n.has_func = true;
    n.func = {};
    if (type == Custom) {
        if (blank) { say(std::string(name) + ": enter the program and its parameters."); return false; }
        n.func = {"shell", arg};
    } else if (type == Script) {
        n.func = {"script", blank ? "" : arg};             // empty: the selected file is run (in a terminal)
    } else if (type == System) {
        const CommandInfo *c = command_at(static_cast<int>(gtk_drop_down_get_selected(GTK_DROP_DOWN(f.func))));
        if (!c) { n.has_func = false; return true; }
        bool optional = c->arg_label.find("(empty") != std::string::npos;   // e.g. web: "(empty = type it in the tab)"
        if (!c->arg_label.empty() && blank && !optional) {
            say(std::string(name) + ": \"" + c->title + "\" needs: " + c->arg_label);
            return false;
        }
        n.func = {c->id, c->arg_label.empty() ? "" : arg};
    }
    return true;
}

bool same_side(const bcfg::Side &a, const bcfg::Side &b) {
    return a.has_label == b.has_label && a.label == b.label && a.has_fg == b.has_fg && a.fg == b.fg &&
           a.has_bg == b.has_bg && a.bg == b.bg && a.has_key == b.has_key && a.key == b.key &&
           a.has_func == b.has_func && a.func.id == b.func.id && a.func.arg == b.func.arg;
}

// The forms of the selected button are saved by themselves when it is left: another button, another bank, the
// search, Undo, closing the window or another page (no Apply: before, a change not applied was lost silently).
// Nothing happens when nothing changed; an unfinished form (a custom command without its program) is not saved,
// the line at the bottom says why. Undo takes a saved form back like any other change.
void commit_form() {
    if (!ed || ed->slot < 0 || ed->updating) return;
    const bcfg::Override *cur = ed->host.config->find(key(), ed->slot);
    bcfg::Override was = cur ? *cur : bcfg::Override{}, n = was;
    ButtonSpec base = ed->host.base(key(), ed->slot);
    if (!read_side(0, base, n.side[0]) || !read_side(1, base, n.side[1])) return;
    if (same_side(n.side[0], was.side[0]) && same_side(n.side[1], was.side[1])) return;
    remember();
    if (n.any() || ed->host.config->owned) ed->host.config->get(key(), ed->slot) = n;
    else ed->host.config->drop(key(), ed->slot);
    std::string err;
    bool ok = save_edit(&err);
    std::string name = ed->host.effective(key(), ed->slot).label;
    say(ok ? "✓ Saved: " + (name.empty() ? std::string("the button") : "\"" + name + "\"") : "Cannot save: " + err);
    g_keep_note = true;                                // the next button selected does not wipe it at once
}

void on_reset(GtkButton *, gpointer) {
    if (ed->slot < 0) { say("Select a button first."); return; }
    remember();
    if (ed->host.config->owned) {
        // The button as it is in the built-in default set (same row and column); empty where the default has none.
        bcfg::Override o{};
        bcfg::Config def;
        const std::string &ps = ed->host.config->preset;
        if (ps == "simple" ? bcfg::load_preset(ps, def) : bcfg::load_default(def)) {
            int s = ed->slot, ds = -1;
            if (is_path()) {
                ds = s;
            } else {
                int cols = std::max(1, ed->host.cols());
                int r = s / cols, c = s % cols;
                if (c < def.cols && r < def.rows) ds = r * def.cols + c;
            }
            if (ds >= 0) {
                auto it = def.slots.find({key(), ds});
                if (it != def.slots.end()) o = it->second;
            }
        }
        ed->host.config->get(key(), ed->slot) = o;
    } else {
        ed->host.config->drop(key(), ed->slot);
    }
    std::string err;
    bool ok = save_edit(&err);
    int keep = ed->slot;
    select_slot(keep);
    say(ok ? "Button restored to its original." : "Cannot save: " + err);
}

void on_bank(GtkButton *, gpointer dir) {
    commit_form();
    int n = std::max(1, ed->host.banks()) + 1;          // banks + the path column
    ed->bank = (ed->bank + GPOINTER_TO_INT(dir) + n) % n;
    select_slot(-1);
}

void on_size(GtkSpinButton *, gpointer) {
    if (!ed || ed->updating) return;
    int r = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(ed->rows_spin));
    int c = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(ed->cols_spin));
    if (r == ed->host.rows() && c == ed->host.cols()) return;
    commit_form();
    remember();
    ed->host.make_owned();
    ed->host.config->resize(r, c);
    std::string err;
    bool ok = save_edit(&err);
    select_slot(-1);
    say(ok ? "Grid size changed." : "Cannot save: " + err);
}

void on_add_bank(GtkButton *, gpointer) {
    commit_form();
    remember();
    ed->host.make_owned();
    ed->host.config->set_banks(ed->host.config->banks + 1);
    ed->bank = ed->host.config->banks - 1;
    std::string err;
    bool ok = save_edit(&err);
    select_slot(-1);
    say(ok ? "Bank added." : "Cannot save: " + err);
}

void on_remove_bank(GtkButton *, gpointer) {
    if (is_path()) { say("The column of path buttons cannot be removed."); return; }
    if (ed->host.banks() <= 1) { say("At least one bank is needed."); return; }
    commit_form();
    remember();
    ed->host.make_owned();
    ed->host.config->remove_bank(ed->bank);
    ed->bank = std::min(ed->bank, ed->host.config->banks - 1);
    std::string err;
    bool ok = save_edit(&err);
    select_slot(-1);
    say(ok ? "Bank removed." : "Cannot save: " + err);
}

// ---- widgets --------------------------------------------------------------

// col 0 or 2: the form has two pairs of caption + field side by side (lower: more of the page is seen); span 3 =
// the field over the rest of the row
GtkWidget *captioned(GtkWidget *grid, int row, const char *caption, GtkWidget *w, int col = 0, int span = 1) {
    GtkWidget *l = settingsui::caption(caption);
    gtk_grid_attach(GTK_GRID(grid), l, col, row, 1, 1);
    gtk_widget_set_hexpand(w, TRUE);
    gtk_grid_attach(GTK_GRID(grid), w, col + 1, row, span, 1);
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

GtkWidget *build_side(int side) {
    SideForm &f = ed->form[side];
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 4);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);

    f.label = gtk_entry_new();
    if (side == 1) gtk_entry_set_placeholder_text(GTK_ENTRY(f.label), "(same as left click)");
    gtk_grid_set_column_homogeneous(GTK_GRID(grid), FALSE);
    captioned(grid, 0, "Label", f.label);
    captioned(grid, 1, "Text color", colour_box(&f.fg_check, &f.fg_btn));
    captioned(grid, 1, "Background", colour_box(&f.bg_check, &f.bg_btn), 2);

    const char *types[] = {"(keep / none)", "(no function)", "Internal command", "Custom command", "Shell script (sh)", nullptr};
    f.type = gtk_drop_down_new_from_strings(types);
    captioned(grid, 2, "Function", f.type);

    f.func = command_dropdown();
    captioned(grid, 2, "Which internal", f.func, 2);
    gtk_widget_set_tooltip_text(f.func,
        "This lister = the active one (with the colored frame), the other = the other side.\n"
        "… Other = the same action, done in the other lister (Reload Other, Hidden Other …).\n"
        "… Back = the other way round: from the other lister to this one (Copy Back, Mirror Back …);\n"
        "the same as pressing Tab (the other lister becomes active) and then the normal function.");

    f.arg = gtk_entry_new();
    // the help of the placeholders as the tooltip of the field (under the forms it took two lines of the page)
    gtk_widget_set_tooltip_text(f.arg,
        "Custom command = a program with parameters, run through the shell. Placeholders: "
        "{f} name and {F} full path of the selected file, {a} / {A} the same for all selected files, "
        "{p} current directory, {op} directory of the other panel. Prefix o = selection of the other panel "
        "({of}, {oF}), suffix E = without extension ({fE}).");
    captioned(grid, 3, "Command line", f.arg, 0, 3);

    // Keyboard shortcut: focus the field and press the key (F5, Ctrl+K, …). Delete clears it.
    f.key = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(f.key), "click here and press a key (Delete clears)");
    gtk_entry_set_icon_from_icon_name(GTK_ENTRY(f.key), GTK_ENTRY_ICON_SECONDARY, "edit-clear-symbolic");
    g_signal_connect(f.key, "icon-press", G_CALLBACK(+[](GtkEntry *e, GtkEntryIconPosition, gpointer) {
        gtk_editable_set_text(GTK_EDITABLE(e), "");
    }), nullptr);
    GtkEventController *kc = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(kc, GTK_PHASE_CAPTURE);
    g_signal_connect(kc, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *c, guint keyval, guint, GdkModifierType st, gpointer) -> gboolean {
        GtkWidget *w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(c));
        switch (keyval) {
        case GDK_KEY_Shift_L: case GDK_KEY_Shift_R: case GDK_KEY_Control_L: case GDK_KEY_Control_R:
        case GDK_KEY_Alt_L: case GDK_KEY_Alt_R: case GDK_KEY_Super_L: case GDK_KEY_Super_R:
        case GDK_KEY_Meta_L: case GDK_KEY_Meta_R: case GDK_KEY_ISO_Level3_Shift:
            return TRUE;
        case GDK_KEY_Tab: case GDK_KEY_ISO_Left_Tab: case GDK_KEY_Escape:
            return FALSE;                                   // keep moving focus / closing the window
        default: break;
        }
        GdkModifierType mods = static_cast<GdkModifierType>(st & gtk_accelerator_get_default_mod_mask());
        if ((keyval == GDK_KEY_BackSpace || keyval == GDK_KEY_Delete) && !mods) {
            gtk_editable_set_text(GTK_EDITABLE(w), "");
            return TRUE;
        }
        char *name = gtk_accelerator_name(gdk_keyval_to_lower(keyval), mods);
        gtk_editable_set_text(GTK_EDITABLE(w), name);
        g_free(name);
        return TRUE;
    }), nullptr);
    gtk_widget_add_controller(f.key, kc);
    captioned(grid, 0, "Shortcut", f.key, 2);

    g_signal_connect(f.type, "notify::selected", G_CALLBACK(+[](GObject *, GParamSpec *, gpointer s) {
        if (ed) update_side_state(GPOINTER_TO_INT(s));
    }), GINT_TO_POINTER(side));
    g_signal_connect(f.func, "notify::selected", G_CALLBACK(+[](GObject *, GParamSpec *, gpointer s) {
        if (ed) update_side_state(GPOINTER_TO_INT(s));
    }), GINT_TO_POINTER(side));
    update_side_state(side);

    return settingsui::card(side == 0 ? "Left click of the selected button" : "Right click of the selected button", grid);
}

} // namespace

void refresh() {
    if (ed) select_slot(-1);
}

GtkWidget *build(const Host &host) {
    delete ed;
    ed = new Editor;
    ed->host = host;

    ed->css = gtk_css_provider_new();
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(ed->css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 9);   // close: as much of the page seen as possible
    settingsui::page_margin(root);
    ed->root = root;
    gtk_widget_set_hexpand(root, TRUE);
    gtk_widget_set_vexpand(root, FALSE);
    gtk_widget_set_valign(root, GTK_ALIGN_START);

    // bank selector and size of the grid
    GtkWidget *nav = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *prev = gtk_button_new_with_label("◂");
    GtkWidget *next = gtk_button_new_with_label("▸");
    ed->bank_label = gtk_label_new("");
    gtk_widget_set_size_request(ed->bank_label, 90, -1);
    g_signal_connect(prev, "clicked", G_CALLBACK(on_bank), GINT_TO_POINTER(-1));
    g_signal_connect(next, "clicked", G_CALLBACK(on_bank), GINT_TO_POINTER(1));
    bank_drop_target(prev, -1);
    bank_drop_target(next, 1);
    gtk_box_append(GTK_BOX(nav), prev);
    gtk_box_append(GTK_BOX(nav), ed->bank_label);
    gtk_box_append(GTK_BOX(nav), next);

    GtkWidget *add_bank = gtk_button_new_with_label("Add bank");
    GtkWidget *rm_bank = gtk_button_new_with_label("Remove bank");
    g_signal_connect(add_bank, "clicked", G_CALLBACK(on_add_bank), nullptr);
    g_signal_connect(rm_bank, "clicked", G_CALLBACK(on_remove_bank), nullptr);
    gtk_box_append(GTK_BOX(nav), add_bank);
    gtk_box_append(GTK_BOX(nav), rm_bank);

    ed->rows_spin = gtk_spin_button_new_with_range(1, 8, 1);
    ed->cols_spin = gtk_spin_button_new_with_range(1, 24, 1);
    g_signal_connect(ed->rows_spin, "value-changed", G_CALLBACK(on_size), nullptr);
    g_signal_connect(ed->cols_spin, "value-changed", G_CALLBACK(on_size), nullptr);
    // find a button / check duplicates: in the same row, between the banks and the size of the grid
    // (one card less, so the grids fit on the screen without scrolling)
    ed->search = gtk_search_entry_new();
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(ed->search), "Find a button (all banks)");
    gtk_widget_set_tooltip_text(ed->search, "Its label or function, in every bank and the path column");
    gtk_widget_set_hexpand(ed->search, TRUE);
    gtk_widget_set_margin_start(ed->search, 8);
    g_signal_connect(ed->search, "search-changed", G_CALLBACK(on_search), nullptr);
    GtkWidget *dupb = gtk_button_new_with_label("Duplicates");
    gtk_widget_set_tooltip_text(dupb, "Buttons with the same function (in any bank, labels and colors may differ)");
    g_signal_connect(dupb, "clicked", G_CALLBACK(on_dups), nullptr);
    gtk_box_append(GTK_BOX(nav), ed->search);
    gtk_box_append(GTK_BOX(nav), dupb);
    gtk_widget_set_margin_start(dupb, 0);
    GtkWidget *rows_lbl = gtk_label_new("Rows");
    gtk_widget_set_margin_start(rows_lbl, 8);
    gtk_box_append(GTK_BOX(nav), rows_lbl);
    gtk_box_append(GTK_BOX(nav), ed->rows_spin);
    gtk_box_append(GTK_BOX(nav), gtk_label_new("Columns"));
    gtk_box_append(GTK_BOX(nav), ed->cols_spin);
    ed->copy_check = gtk_check_button_new_with_label("Drag copies");
    gtk_widget_set_tooltip_text(ed->copy_check, "Dropping a button on another one copies it instead of swapping (same as holding Ctrl)");
    gtk_box_append(GTK_BOX(nav), ed->copy_check);
    GtkWidget *top = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    {
        GtkWidget *prow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_box_append(GTK_BOX(prow), gtk_label_new("Button set"));
        const char *names[] = {bcfg::kPresets[0].name, bcfg::kPresets[1].name, bcfg::kPresets[2].name, nullptr};
        ed->preset_dd = gtk_drop_down_new_from_strings(names);
        preset_labels();
        gtk_drop_down_set_selected(GTK_DROP_DOWN(ed->preset_dd), preset_index(ed->host.config->preset));
        gtk_widget_set_tooltip_text(ed->preset_dd, "Ready-made banks: Simple (the basic functions), By Author (all of them, as the author uses OpusFM). Change "
                                                   "any of them and it becomes Custom; it is kept when you try another set.");
        g_signal_connect(ed->preset_dd, "notify::selected", G_CALLBACK(on_preset), nullptr);
        gtk_box_append(GTK_BOX(prow), ed->preset_dd);
        GtkWidget *hint = gtk_label_new("Try a set, then drag the buttons you like where you want them.");
        settingsui::note(hint);
        gtk_box_append(GTK_BOX(prow), hint);
        gtk_box_append(GTK_BOX(top), prow);
        ed->preset_row = prow;
        ed->preset_hint = hint;
    }
    gtk_box_append(GTK_BOX(top), nav);
    ed->results = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);     // the buttons found, under the row
    gtk_widget_set_visible(ed->results, FALSE);
    gtk_box_append(GTK_BOX(top), ed->results);
    gtk_box_append(GTK_BOX(root), settingsui::card("Banks, search and size of the grid", top));

    // the two grids: look and function of the left click, below it the right click (one above the other,
    // side by side they don't fit on the screen)
    GtkWidget *grids = gtk_box_new(GTK_ORIENTATION_VERTICAL, 9);
    gtk_box_set_homogeneous(GTK_BOX(grids), TRUE);
    const char *titles[2] = {"Left click", "Right click (shown while the right button is pressed)"};
    for (int side = 0; side < 2; ++side) {
        ed->grid[side] = gtk_grid_new();
        gtk_widget_add_css_class(ed->grid[side], "ed-grid");   // the buttons as high as in the bar (main: button_height)
        gtk_grid_set_row_spacing(GTK_GRID(ed->grid[side]), 3);
        gtk_grid_set_column_spacing(GTK_GRID(ed->grid[side]), 3);
        gtk_grid_set_row_homogeneous(GTK_GRID(ed->grid[side]), TRUE);
        gtk_widget_set_valign(ed->grid[side], GTK_ALIGN_START);
        gtk_grid_set_column_homogeneous(GTK_GRID(ed->grid[side]), TRUE);
        gtk_box_append(GTK_BOX(grids), settingsui::card(titles[side], ed->grid[side]));
    }
    gtk_widget_set_vexpand(grids, FALSE);
    gtk_widget_set_valign(grids, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(root), grids);

    GtkWidget *forms = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_box_set_homogeneous(GTK_BOX(forms), TRUE);
    gtk_box_append(GTK_BOX(forms), build_side(0));
    gtk_box_append(GTK_BOX(forms), build_side(1));
    gtk_box_append(GTK_BOX(root), forms);

    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    ed->status = gtk_label_new("");
    gtk_widget_set_hexpand(ed->status, TRUE);
    gtk_widget_set_halign(ed->status, GTK_ALIGN_START);
    GtkWidget *reset = gtk_button_new_with_label("Restore original");
    ed->undo_btn = gtk_button_new_with_label("Undo");
    gtk_widget_set_tooltip_text(ed->undo_btn, "Takes back the last change: a dragged button, an edited button, Restore original, "
                                              "a bank or the size of the grid (Ctrl+Z; each change is saved at once)");
    gtk_widget_set_sensitive(ed->undo_btn, FALSE);
    g_signal_connect(ed->undo_btn, "clicked", G_CALLBACK(+[](GtkButton *, gpointer) { step(true); }), nullptr);
    ed->redo_btn = gtk_button_new_with_label("Redo");
    gtk_widget_set_tooltip_text(ed->redo_btn, "Does again what Undo took back (Ctrl+Shift+Z)");
    gtk_widget_set_sensitive(ed->redo_btn, FALSE);
    g_signal_connect(ed->redo_btn, "clicked", G_CALLBACK(+[](GtkButton *, gpointer) { step(false); }), nullptr);
    {   // Ctrl+Z anywhere in the editor (a text field keeps its own Ctrl+Z for its text)
        GtkEventController *sc = gtk_shortcut_controller_new();
        gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(sc),
            gtk_shortcut_new(gtk_shortcut_trigger_parse_string("<Control>z"),
                             gtk_callback_action_new(+[](GtkWidget *, GVariant *, gpointer) -> gboolean {
                                 if (!ed || ed->undo.empty()) return FALSE;
                                 step(true);
                                 return TRUE;
                             }, nullptr, nullptr)));
        gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(sc),
            gtk_shortcut_new(gtk_shortcut_trigger_parse_string("<Control><Shift>z"),
                             gtk_callback_action_new(+[](GtkWidget *, GVariant *, gpointer) -> gboolean {
                                 if (!ed || ed->redo.empty()) return FALSE;
                                 step(false);
                                 return TRUE;
                             }, nullptr, nullptr)));
        // Ctrl+S: the forms saved now (otherwise when the button is left)
        gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(sc),
            gtk_shortcut_new(gtk_shortcut_trigger_parse_string("<Control>s"),
                             gtk_callback_action_new(+[](GtkWidget *, GVariant *, gpointer) -> gboolean {
                                 if (!ed || ed->slot < 0) return FALSE;
                                 commit_form();
                                 select_slot(ed->slot);
                                 return TRUE;
                             }, nullptr, nullptr)));
        gtk_widget_add_controller(root, sc);
    }
    g_signal_connect(reset, "clicked", G_CALLBACK(on_reset), nullptr);
    {   // the placeholders of a command in one line beside Undo … Close (always seen, no line of the page more);
        // the whole help is its tooltip and the tooltip of the Command line field
        GtkWidget *ph = gtk_label_new("Command: {f} name · {F} path · {a} {A} all selected · {p} folder · {op} other "
                                      "folder · {oF} other's · {fE} without extension");
        gtk_widget_set_tooltip_text(ph, gtk_widget_get_tooltip_text(ed->form[0].arg));
        gtk_label_set_xalign(GTK_LABEL(ph), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(ph), PANGO_ELLIPSIZE_END);
        gtk_widget_set_hexpand(ph, TRUE);
        settingsui::note(ph);
        gtk_box_append(GTK_BOX(row), ph);
        gtk_widget_set_hexpand(ed->status, FALSE);
        gtk_label_set_ellipsize(GTK_LABEL(ed->status), PANGO_ELLIPSIZE_END);   // a long message never widens the window
        gtk_label_set_max_width_chars(GTK_LABEL(ed->status), 40);
    }
    gtk_box_append(GTK_BOX(row), ed->status);
    gtk_box_append(GTK_BOX(row), ed->undo_btn);
    gtk_box_append(GTK_BOX(row), ed->redo_btn);
    gtk_box_append(GTK_BOX(row), reset);
    if (host.popout) {                           // in a lister tab: the same editor in a window of its own
        GtkWidget *pw = gtk_button_new_with_label("Open in a window");
        gtk_widget_set_tooltip_text(pw, "The editor in a window of its own (wider than the lister)");
        g_signal_connect_swapped(pw, "clicked", G_CALLBACK(+[](gpointer p) { (*static_cast<std::function<void()> *>(p))(); }),
                                 new std::function<void()>(host.popout));
        gtk_box_append(GTK_BOX(row), pw);
    }
    if (host.close) {                            // Close last (the forms are saved by themselves)
        GtkWidget *cl = gtk_button_new_with_label("Close");
        g_signal_connect_swapped(cl, "clicked", G_CALLBACK(+[](gpointer p) { (*static_cast<std::function<void()> *>(p))(); }),
                                 new std::function<void()>(host.close));
        gtk_box_append(GTK_BOX(row), cl);
    }
    for (GtkWidget *b : {ed->undo_btn, ed->redo_btn, reset}) gtk_widget_set_size_request(b, 88, -1);
    // the window closes or another page is shown: the forms of the selected button are saved (still all alive here)
    g_signal_connect(root, "unmap", G_CALLBACK(+[](GtkWidget *, gpointer) { commit_form(); }), nullptr);

    g_signal_connect(root, "destroy", G_CALLBACK(+[](GtkWidget *w, gpointer) {
        if (!ed || ed->root != w) return;        // an older editor going after a newer one was built: not ours
        gtk_style_context_remove_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(ed->css));
        g_object_unref(ed->css);
        delete ed;
        ed = nullptr;
    }), nullptr);

    select_slot(-1);
    GtkWidget *sw = gtk_scrolled_window_new();
    // in a lister tab the page may be wider than the lister: it scrolls sideways there (a window takes its width)
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), host.popout ? GTK_POLICY_AUTOMATIC : GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), root);
    gtk_widget_set_hexpand(sw, TRUE);
    // as tall as the page (Undo … Close right under the forms, no hole); shorter only when the screen is too low:
    // then the page scrolls and the row stays seen at the bottom
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sw), TRUE);
    gtk_widget_set_vexpand(sw, FALSE);
    // Undo … Close below the scrolled page, always seen (on a small screen they were scrolled away)
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(page), sw);
    gtk_widget_set_margin_top(row, 6);
    gtk_widget_set_margin_start(row, 16);
    gtk_widget_set_margin_end(row, 16);
    gtk_box_append(GTK_BOX(page), row);
    return page;
}

// The "Button set" row taken out of its card (the settings window puts it into the line of its tabs, next to
// About, so the page starts higher); its hint is left out there (no room), the drop-down's tooltip says it.
GtkWidget *take_preset_row() {
    if (!ed || !ed->preset_row || !gtk_widget_get_parent(ed->preset_row)) return nullptr;
    GtkWidget *r = ed->preset_row;
    g_object_ref(r);
    gtk_box_remove(GTK_BOX(gtk_widget_get_parent(r)), r);
    if (ed->preset_hint) gtk_widget_set_visible(ed->preset_hint, FALSE);
    return r;      // a new reference: the caller appends it and unrefs
}

} // namespace buttoned
