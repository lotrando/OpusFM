// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
#include "colorpick.hh"

#include "palette.hh"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <glib/gstdio.h>
#include <vector>

namespace colorpick {
namespace {

constexpr int kRecent = 8;                    // colours kept in ~/.config/opusfm/colors-recent

std::function<std::string()> g_palette_name;

struct Pick {
    GdkRGBA c{0, 0, 0, 1}, before{0, 0, 0, 1};
    std::function<void(GtkWidget *)> changed;
    GtkWidget *button = nullptr, *swatch = nullptr;
    GtkWidget *pop = nullptr;                      // made at the first click, kept with the button
    // the parts of the open box (nullptr while it is closed)
    GtkWidget *preview = nullptr, *entry = nullptr, *slider[3] = {}, *spin[3] = {};
    bool updating = false, escaped = false;
};

Pick *pick_of(GtkWidget *button) { return static_cast<Pick *>(g_object_get_data(G_OBJECT(button), "colorpick")); }

int byte(double v) { return static_cast<int>(std::lround(std::clamp(v, 0.0, 1.0) * 255.0)); }

std::string code_of(const GdkRGBA &c) {
    char b[48];
    if (c.alpha < 0.999)
        std::snprintf(b, sizeof b, "rgba(%d,%d,%d,%.2f)", byte(c.red), byte(c.green), byte(c.blue), c.alpha);
    else
        std::snprintf(b, sizeof b, "#%02x%02x%02x", byte(c.red), byte(c.green), byte(c.blue));
    return b;
}

GdkRGBA mix(const GdkRGBA &a, double r, double g, double b, double t) {
    return GdkRGBA{static_cast<float>(a.red + (r - a.red) * t), static_cast<float>(a.green + (g - a.green) * t),
                   static_cast<float>(a.blue + (b - a.blue) * t), 1.0f};
}

void rounded(cairo_t *cr, double x, double y, double w, double h, double r) {
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
    cairo_close_path(cr);
}

// a rounded field of one colour with a thin frame (the button, the squares, the big preview)
void draw_colour(cairo_t *cr, int w, int h, const GdkRGBA &c, double radius) {
    rounded(cr, 0.5, 0.5, w - 1, h - 1, radius);
    gdk_cairo_set_source_rgba(cr, &c);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.25);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
}

// --- the colours used last ---

std::string recent_path() {
    gchar *p = g_build_filename(g_get_user_config_dir(), "opusfm", "colors-recent", nullptr);
    std::string s = p;
    g_free(p);
    return s;
}

std::vector<std::string> recent_load() {
    std::vector<std::string> out;
    gchar *text = nullptr;
    if (!g_file_get_contents(recent_path().c_str(), &text, nullptr, nullptr)) return out;
    gchar **lines = g_strsplit(text, "\n", -1);
    GdkRGBA c;
    for (gchar **l = lines; *l && static_cast<int>(out.size()) < kRecent; ++l)
        if (**l && gdk_rgba_parse(&c, *l)) out.push_back(*l);
    g_strfreev(lines);
    g_free(text);
    return out;
}

void recent_add(const GdkRGBA &c) {
    std::vector<std::string> list = recent_load();
    std::string code = code_of(c);
    list.erase(std::remove(list.begin(), list.end(), code), list.end());
    list.insert(list.begin(), code);
    if (static_cast<int>(list.size()) > kRecent) list.resize(kRecent);
    std::string text;
    for (const auto &s : list) text += s + "\n";
    gchar *dir = g_path_get_dirname(recent_path().c_str());
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);
    g_file_set_contents(recent_path().c_str(), text.c_str(), -1, nullptr);
}

// --- showing the colour everywhere in the box ---

void show(Pick *p) {
    gtk_widget_queue_draw(p->swatch);
    if (!p->preview) return;
    p->updating = true;
    gtk_widget_queue_draw(p->preview);
    for (GtkWidget *s : p->slider) gtk_widget_queue_draw(s);
    const double v[3] = {p->c.red, p->c.green, p->c.blue};
    for (int i = 0; i < 3; ++i) gtk_spin_button_set_value(GTK_SPIN_BUTTON(p->spin[i]), byte(v[i]));
    if (!gtk_widget_get_focus_child(p->entry))      // not while the user types into it
        gtk_editable_set_text(GTK_EDITABLE(p->entry), code_of(p->c).c_str());
    p->updating = false;
}

void set_by_user(Pick *p, const GdkRGBA &c) {
    if (gdk_rgba_equal(&c, &p->c)) return;
    p->c = c;
    show(p);
    if (p->changed) p->changed(p->button);
}

void set_part(Pick *p, int part, int value) {     // 0 red, 1 green, 2 blue: 0 … 255
    GdkRGBA c = p->c;
    float f = static_cast<float>(std::clamp(value, 0, 255) / 255.0);
    (part == 0 ? c.red : part == 1 ? c.green : c.blue) = f;
    set_by_user(p, c);
}

// --- a slider: the track shows the colour with this part from 0 to 255 ---

void slider_draw(GtkDrawingArea *da, cairo_t *cr, int w, int h, gpointer data) {
    auto *p = static_cast<Pick *>(data);
    int part = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(da), "part"));
    const double knob = 8, x0 = knob, x1 = w - knob, ty = h / 2.0 - 5;
    GdkRGBA a = p->c, b = p->c;
    (part == 0 ? a.red : part == 1 ? a.green : a.blue) = 0;
    (part == 0 ? b.red : part == 1 ? b.green : b.blue) = 1;
    cairo_pattern_t *g = cairo_pattern_create_linear(x0, 0, x1, 0);
    cairo_pattern_add_color_stop_rgb(g, 0, a.red, a.green, a.blue);
    cairo_pattern_add_color_stop_rgb(g, 1, b.red, b.green, b.blue);
    rounded(cr, x0, ty, x1 - x0, 10, 5);
    cairo_set_source(cr, g);
    cairo_fill(cr);
    cairo_pattern_destroy(g);
    double v = part == 0 ? p->c.red : part == 1 ? p->c.green : p->c.blue;
    double kx = x0 + (x1 - x0) * v;
    cairo_arc(cr, kx, h / 2.0, knob, 0, 2 * G_PI);
    cairo_set_source_rgb(cr, 0.92, 0.93, 0.91);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.6);
    cairo_set_line_width(cr, 1.5);
    cairo_stroke(cr);
}

void slider_to(GtkWidget *da, double x) {
    auto *p = static_cast<Pick *>(g_object_get_data(G_OBJECT(da), "pick"));
    int part = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(da), "part"));
    const double knob = 8, span = gtk_widget_get_width(da) - 2 * knob;
    if (span <= 0) return;
    set_part(p, part, static_cast<int>(std::lround((x - knob) / span * 255.0)));
}

void slider_pressed(GtkGestureClick *g, int, double x, double, gpointer) {
    slider_to(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g)), x);
}

void slider_dragged(GtkGestureDrag *g, double dx, double, gpointer) {
    double sx = 0, sy = 0;
    gtk_gesture_drag_get_start_point(g, &sx, &sy);
    slider_to(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g)), sx + dx);
}

gboolean slider_scrolled(GtkEventControllerScroll *s, double, double dy, gpointer) {
    GtkWidget *da = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(s));
    auto *p = static_cast<Pick *>(g_object_get_data(G_OBJECT(da), "pick"));
    int part = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(da), "part"));
    double v = part == 0 ? p->c.red : part == 1 ? p->c.green : p->c.blue;
    set_part(p, part, byte(v) + (dy < 0 ? 1 : -1));
    return TRUE;
}

GtkWidget *slider_new(Pick *p, int part) {
    GtkWidget *da = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(da), 260);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(da), 20);
    gtk_widget_set_hexpand(da, TRUE);
    gtk_widget_set_valign(da, GTK_ALIGN_CENTER);
    g_object_set_data(G_OBJECT(da), "pick", p);
    g_object_set_data(G_OBJECT(da), "part", GINT_TO_POINTER(part));
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(da), slider_draw, p, nullptr);
    GtkGesture *click = gtk_gesture_click_new();
    g_signal_connect(click, "pressed", G_CALLBACK(slider_pressed), nullptr);
    gtk_widget_add_controller(da, GTK_EVENT_CONTROLLER(click));
    GtkGesture *drag = gtk_gesture_drag_new();
    g_signal_connect(drag, "drag-update", G_CALLBACK(slider_dragged), nullptr);
    gtk_widget_add_controller(da, GTK_EVENT_CONTROLLER(drag));
    GtkEventController *scroll = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
    g_signal_connect(scroll, "scroll", G_CALLBACK(slider_scrolled), nullptr);
    gtk_widget_add_controller(da, scroll);
    return da;
}

// --- the squares of the palette and of the colours used last ---

void chip_draw(GtkDrawingArea *da, cairo_t *cr, int w, int h, gpointer) {
    auto *c = static_cast<GdkRGBA *>(g_object_get_data(G_OBJECT(da), "rgba"));
    if (c) draw_colour(cr, w, h, *c, 5);
}

void chip_clicked(GtkButton *b, gpointer data) {
    auto *c = static_cast<GdkRGBA *>(g_object_get_data(G_OBJECT(b), "rgba"));
    auto *p = static_cast<Pick *>(data);
    GdkRGBA n = *c;
    n.alpha = p->c.alpha;                          // a colour with transparency (the selection) keeps it
    set_by_user(p, n);
}

GtkWidget *chip_new(Pick *p, const GdkRGBA &c) {
    GtkWidget *b = gtk_button_new();
    gtk_widget_add_css_class(b, "colorpick-chip");
    gtk_widget_set_tooltip_text(b, code_of(c).c_str());
    auto *keep = g_new(GdkRGBA, 1);
    *keep = c;
    g_object_set_data_full(G_OBJECT(b), "rgba", keep, g_free);
    GtkWidget *da = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(da), 30);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(da), 22);
    g_object_set_data(G_OBJECT(da), "rgba", keep);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(da), chip_draw, nullptr, nullptr);
    gtk_button_set_child(GTK_BUTTON(b), da);
    g_signal_connect(b, "clicked", G_CALLBACK(chip_clicked), p);
    return b;
}

GtkWidget *heading(const char *text) {
    GtkWidget *l = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    gtk_widget_add_css_class(l, "colorpick-head");
    return l;
}

// --- the box ---

void preview_draw(GtkDrawingArea *, cairo_t *cr, int w, int h, gpointer data) {
    draw_colour(cr, w, h, static_cast<Pick *>(data)->c, 8);
}

void spin_changed(GtkSpinButton *s, gpointer data) {
    auto *p = static_cast<Pick *>(data);
    if (p->updating) return;
    int part = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(s), "part"));
    set_part(p, part, gtk_spin_button_get_value_as_int(s));
}

// "#4f5c64", "4f5c64", "79,92,100", "79 92 100" or any CSS colour
bool parse_code(const std::string &text, GdkRGBA &out) {
    std::string t = text;
    t.erase(0, t.find_first_not_of(" \t"));
    t.erase(t.find_last_not_of(" \t") + 1);
    if (t.empty()) return false;
    if (gdk_rgba_parse(&out, t.c_str())) return true;
    if (gdk_rgba_parse(&out, ("#" + t).c_str())) return true;
    int r = 0, g = 0, b = 0;
    char tail = 0;
    if (std::sscanf(t.c_str(), "%d%*[ ,;]%d%*[ ,;]%d%c", &r, &g, &b, &tail) == 3 && r >= 0 && r <= 255 && g >= 0 &&
        g <= 255 && b >= 0 && b <= 255) {
        out = GdkRGBA{r / 255.0f, g / 255.0f, b / 255.0f, 1.0f};
        return true;
    }
    return false;
}

void entry_changed(GtkEditable *e, gpointer data) {
    auto *p = static_cast<Pick *>(data);
    if (p->updating) return;
    GdkRGBA c;
    if (!parse_code(gtk_editable_get_text(e), c)) {
        gtk_widget_add_css_class(GTK_WIDGET(e), "error");
        return;
    }
    gtk_widget_remove_css_class(GTK_WIDGET(e), "error");
    set_by_user(p, c);
}

gboolean pop_key(GtkEventControllerKey *, guint key, guint, GdkModifierType, gpointer data) {
    auto *p = static_cast<Pick *>(data);
    if (key != GDK_KEY_Escape) return FALSE;
    p->escaped = true;                             // the old colour back
    set_by_user(p, p->before);
    gtk_popover_popdown(GTK_POPOVER(p->pop));
    return TRUE;
}

void pop_closed(GtkPopover *, gpointer data) {
    auto *p = static_cast<Pick *>(data);
    if (!p->escaped && !gdk_rgba_equal(&p->c, &p->before)) recent_add(p->c);
    p->preview = p->entry = nullptr;
    for (int i = 0; i < 3; ++i) p->slider[i] = p->spin[i] = nullptr;
}

// Inside the window, not only inside the screen (GTK keeps a popover on the screen only): below the button when it
// fits there, else above, else where there is more room; moved sideways when it would stand out of the window
// (its arrow still points at the button).
void place(Pick *p, GtkWidget *box) {
    GtkWidget *root = GTK_WIDGET(gtk_widget_get_root(p->button));
    graphene_rect_t b;
    if (!root || !gtk_widget_compute_bounds(p->button, root, &b)) return;
    const int room = 8;                            // a little air at the edges of the window
    int minh = 0, nath = 0, minw = 0, natw = 0;    // the whole popover: its frame, padding and arrow too
    gtk_widget_measure(p->pop, GTK_ORIENTATION_HORIZONTAL, -1, &minw, &natw, nullptr, nullptr);
    gtk_widget_measure(p->pop, GTK_ORIENTATION_VERTICAL, natw, &minh, &nath, nullptr, nullptr);
    if (natw <= 0) gtk_widget_measure(box, GTK_ORIENTATION_HORIZONTAL, -1, &minw, &natw, nullptr, nullptr);
    const double ph = nath + 24, pw = natw + 24;   // its frame and padding count only once it is shown
    const double rw = gtk_widget_get_width(root), rh = gtk_widget_get_height(root);
    const double below = rh - (b.origin.y + b.size.height) - room, above = b.origin.y - room;
    bool down = below >= ph || (above < ph && below >= above);
    gtk_popover_set_position(GTK_POPOVER(p->pop), down ? GTK_POS_BOTTOM : GTK_POS_TOP);
    double left = b.origin.x + b.size.width / 2 - pw / 2, dx = 0;
    if (left + pw > rw - room) dx = rw - room - (left + pw);
    if (left + dx < room) dx = room - left;
    gtk_popover_set_offset(GTK_POPOVER(p->pop), static_cast<int>(std::lround(dx)), 0);
    gtk_popover_set_has_arrow(GTK_POPOVER(p->pop), TRUE);   // GTK points it at the button also when moved
}

void open_box(GtkButton *, gpointer data) {
    auto *p = static_cast<Pick *>(data);
    if (p->preview) return;
    p->before = p->c;
    p->escaped = false;
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_add_css_class(box, "colorpick-box");

    const palette::Palette *pal = g_palette_name ? palette::find(g_palette_name()) : nullptr;
    if (pal) {
        gtk_box_append(GTK_BOX(box), heading((std::string("Palette: ") + pal->name).c_str()));
        GtkWidget *grid = gtk_grid_new();
        gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
        gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
        for (int i = 0; i < 5; ++i) {
            GdkRGBA c;
            if (!gdk_rgba_parse(&c, pal->c[i])) continue;
            gtk_grid_attach(GTK_GRID(grid), chip_new(p, mix(c, 1, 1, 1, 0.35)), i, 0, 1, 1);
            gtk_grid_attach(GTK_GRID(grid), chip_new(p, c), i, 1, 1, 1);
            gtk_grid_attach(GTK_GRID(grid), chip_new(p, mix(c, 0, 0, 0, 0.35)), i, 2, 1, 1);
        }
        gtk_box_append(GTK_BOX(box), grid);
    }
    std::vector<std::string> recent = recent_load();
    if (!recent.empty()) {
        gtk_box_append(GTK_BOX(box), heading("Recently used"));
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        for (const auto &s : recent) {
            GdkRGBA c;
            if (gdk_rgba_parse(&c, s.c_str())) gtk_box_append(GTK_BOX(row), chip_new(p, c));
        }
        gtk_box_append(GTK_BOX(box), row);
    }

    GtkWidget *mid = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_set_margin_top(mid, 4);
    p->preview = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(p->preview), 84);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(p->preview), 56);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(p->preview), preview_draw, p, nullptr);
    gtk_box_append(GTK_BOX(mid), p->preview);
    GtkWidget *codebox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_valign(codebox, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(codebox), heading("Colour code"));
    p->entry = gtk_entry_new();
    gtk_editable_set_width_chars(GTK_EDITABLE(p->entry), 18);
    gtk_widget_add_css_class(p->entry, "colorpick-code");
    gtk_widget_set_tooltip_text(p->entry, "#4f5c64, 79,92,100 or any CSS colour");
    g_signal_connect(p->entry, "changed", G_CALLBACK(entry_changed), p);
    gtk_box_append(GTK_BOX(codebox), p->entry);
    gtk_box_append(GTK_BOX(mid), codebox);
    gtk_box_append(GTK_BOX(box), mid);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    const char *names[3] = {"R", "G", "B"};
    for (int i = 0; i < 3; ++i) {
        GtkWidget *l = gtk_label_new(names[i]);
        gtk_widget_add_css_class(l, "colorpick-head");
        gtk_grid_attach(GTK_GRID(grid), l, 0, i, 1, 1);
        p->slider[i] = slider_new(p, i);
        gtk_grid_attach(GTK_GRID(grid), p->slider[i], 1, i, 1, 1);
        p->spin[i] = gtk_spin_button_new_with_range(0, 255, 1);
        g_object_set_data(G_OBJECT(p->spin[i]), "part", GINT_TO_POINTER(i));
        g_signal_connect(p->spin[i], "value-changed", G_CALLBACK(spin_changed), p);
        gtk_grid_attach(GTK_GRID(grid), p->spin[i], 2, i, 1, 1);
    }
    gtk_box_append(GTK_BOX(box), grid);

    if (!p->pop) {
        p->pop = gtk_popover_new();
        gtk_widget_set_parent(p->pop, p->button);
        gtk_popover_set_position(GTK_POPOVER(p->pop), GTK_POS_BOTTOM);
        GtkEventController *keys = gtk_event_controller_key_new();
        gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
        g_signal_connect(keys, "key-pressed", G_CALLBACK(pop_key), p);
        gtk_widget_add_controller(p->pop, keys);
        g_signal_connect(p->pop, "closed", G_CALLBACK(pop_closed), p);
    }
    gtk_popover_set_child(GTK_POPOVER(p->pop), box);  // made anew: the palette or the recent colours may differ
    place(p, box);
    show(p);
    gtk_popover_popup(GTK_POPOVER(p->pop));
}

void swatch_draw(GtkDrawingArea *, cairo_t *cr, int w, int h, gpointer data) {
    draw_colour(cr, w, h, static_cast<Pick *>(data)->c, 4);
}

void ensure_css() {
    static bool done = false;
    if (done) return;
    done = true;
    GtkCssProvider *cp = gtk_css_provider_new();
    gtk_css_provider_load_from_string(cp,
        ".colorpick-btn { padding: 4px; min-width: 0; min-height: 0; }\n"
        ".colorpick-chip { padding: 0; min-width: 0; min-height: 0; border: none; background: none; box-shadow: none;"
        " border-radius: 5px; }\n"
        ".colorpick-chip:hover { outline: 2px solid alpha(white, 0.7); outline-offset: 1px; }\n"
        ".colorpick-box { margin: 8px; }\n"
        ".colorpick-head { font-weight: bold; opacity: 0.75; }\n"
        ".colorpick-code { font-family: monospace; }\n");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(cp);
}

void pick_free(gpointer data) { delete static_cast<Pick *>(data); }

void button_destroy(GtkWidget *button, gpointer) {     // the box goes with its button
    Pick *p = pick_of(button);
    if (p && p->pop) {
        g_signal_handlers_disconnect_by_data(p->pop, p);
        gtk_widget_unparent(p->pop);
        p->pop = nullptr;
    }
}

}  // namespace

GtkWidget *button_new() {
    ensure_css();
    auto *p = new Pick;
    p->button = gtk_button_new();
    gtk_widget_add_css_class(p->button, "colorpick-btn");
    gtk_widget_set_valign(p->button, GTK_ALIGN_CENTER);
    gtk_widget_set_tooltip_text(p->button, "Choose a colour");
    p->swatch = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(p->swatch), 36);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(p->swatch), 18);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(p->swatch), swatch_draw, p, nullptr);
    gtk_button_set_child(GTK_BUTTON(p->button), p->swatch);
    g_object_set_data_full(G_OBJECT(p->button), "colorpick", p, pick_free);
    g_signal_connect(p->button, "clicked", G_CALLBACK(open_box), p);
    g_signal_connect(p->button, "destroy", G_CALLBACK(button_destroy), nullptr);
    return p->button;
}

void set_rgba(GtkWidget *button, const GdkRGBA *c) {
    Pick *p = pick_of(button);
    if (!p || !c) return;
    p->c = *c;
    show(p);
}

const GdkRGBA *get_rgba(GtkWidget *button) {
    Pick *p = pick_of(button);
    return p ? &p->c : nullptr;
}

std::string css(GtkWidget *button) {
    const GdkRGBA *c = get_rgba(button);
    if (!c) return "";
    char *t = gdk_rgba_to_string(c);
    std::string s = t;
    g_free(t);
    return s;
}

void on_changed(GtkWidget *button, std::function<void(GtkWidget *)> f) {
    if (Pick *p = pick_of(button)) p->changed = std::move(f);
}

void set_palette_source(std::function<std::string()> f) { g_palette_name = std::move(f); }

bool clear_recent() {
    std::string f = recent_path();
    return g_remove(f.c_str()) == 0 || !g_file_test(f.c_str(), G_FILE_TEST_EXISTS);
}

}  // namespace colorpick
