#include "calc.hh"

#include <cctype>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <string>
#include <vector>

namespace calc {

namespace {

// ---- the expression: a small recursive descent parser -----------------------------------------------------------
//   expr   = term { (+|-) term }
//   term   = factor { (*|/|%mod) factor }          (implicit multiplication: 2π, 3(4), 2sin(30))
//   unary  = (+|-) unary | power                    (-2^2 = -4)
//   power  = postfix [ ^ unary ]                    (right associative; 2^-1 works)
//   postfix= primary { ! | % }                      (n!  and  50% = 0.5)
//   primary= number | constant | function ( expr ) | ( expr )

struct Parser {
    const std::string &s;
    size_t i = 0;
    bool deg = false;
    bool ok = true;

    void ws() { while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i; }
    bool eat(const char *t) {
        ws();
        size_t n = strlen(t);
        if (s.compare(i, n, t) == 0) { i += n; return true; }
        return false;
    }
    bool at_end() { ws(); return i >= s.size(); }

    double expr() {
        double v = term();
        for (;;) {
            if (eat("+")) v += term();
            else if (eat("-") || eat("−")) v -= term();
            else return v;
        }
    }
    bool starts_primary() {
        ws();
        if (i >= s.size()) return false;
        unsigned char c = static_cast<unsigned char>(s[i]);
        return std::isdigit(c) || c == '.' || c == ',' || c == '(' || std::isalpha(c) || s.compare(i, 2, "π") == 0 ||
               s.compare(i, 3, "√") == 0;
    }
    double term() {
        double v = factor();
        for (;;) {
            if (eat("*") || eat("×")) v *= factor();
            else if (eat("/") || eat("÷")) {
                double d = factor();
                if (d == 0) ok = false;
                v = d != 0 ? v / d : 0;
            } else if (eat("mod")) {
                double d = factor();
                if (d == 0) ok = false;
                v = d != 0 ? std::fmod(v, d) : 0;
            } else if (starts_primary()) {
                v *= factor();                     // 2π, 3(4+1), 2sin(30)
            } else {
                return v;
            }
        }
    }
    double factor() { return unary(); }
    double unary() {
        if (eat("-") || eat("−")) return -unary();
        if (eat("+")) return unary();
        return power();
    }
    double power() {
        double b = postfix();
        if (eat("^")) return std::pow(b, unary());
        return b;
    }
    double postfix() {
        double v = primary();
        for (;;) {
            if (eat("!")) {
                if (v < 0 || v > 170 || v != std::floor(v)) ok = false;
                v = std::tgamma(v + 1);
            } else if (eat("%")) {
                v /= 100;                          // 50% = 0.5;  200*15% = 30
            } else {
                return v;
            }
        }
    }
    double arg() {                                 // ( expr ) of a function
        if (!eat("(")) { ok = false; return 0; }
        double v = expr();
        if (!eat(")") && !at_end()) ok = false;    // a missing ")" at the end is forgiven
        return v;
    }
    double rad(double x) { return deg ? x * M_PI / 180 : x; }
    double from_rad(double x) { return deg ? x * 180 / M_PI : x; }
    double primary() {
        ws();
        if (i >= s.size()) { ok = false; return 0; }
        if (eat("(")) {
            double v = expr();
            if (!eat(")") && !at_end()) ok = false;
            return v;
        }
        if (eat("π") || eat("pi")) return M_PI;
        if (eat("√")) return std::sqrt(unary());
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (std::isdigit(c) || c == '.' || c == ',') {
            std::string num;
            while (i < s.size() && (std::isdigit(static_cast<unsigned char>(s[i])) || s[i] == '.' || s[i] == ',')) {
                num += s[i] == ',' ? '.' : s[i];
                ++i;
            }
            if (i < s.size() && (s[i] == 'e' || s[i] == 'E') && i + 1 < s.size() &&
                (std::isdigit(static_cast<unsigned char>(s[i + 1])) || s[i + 1] == '-' || s[i + 1] == '+')) {
                num += 'e';                        // 1.5e3
                ++i;
                if (s[i] == '-' || s[i] == '+') num += s[i++];
                while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) num += s[i++];
            }
            return g_ascii_strtod(num.c_str(), nullptr);
        }
        // names: functions and constants
        std::string name;
        while (i < s.size() && std::isalpha(static_cast<unsigned char>(s[i]))) name += static_cast<char>(std::tolower(s[i++]));
        if (name == "e") return M_E;
        if (name == "sin") return std::sin(rad(arg()));
        if (name == "cos") return std::cos(rad(arg()));
        if (name == "tan") return std::tan(rad(arg()));
        if (name == "asin") return from_rad(std::asin(arg()));
        if (name == "acos") return from_rad(std::acos(arg()));
        if (name == "atan") return from_rad(std::atan(arg()));
        if (name == "sqrt") return std::sqrt(arg());
        if (name == "ln") return std::log(arg());
        if (name == "log") return std::log10(arg());
        if (name == "exp") return std::exp(arg());
        if (name == "abs") return std::fabs(arg());
        ok = false;
        return 0;
    }
};

std::string format(double v) {
    if (std::fabs(v) < 1e-12) v = 0;               // sin(180°) = 1.2e-16 → 0
    char buf[64];
    g_snprintf(buf, sizeof buf, "%.12g", v);
    std::string s = buf;
    if (s == "-0") s = "0";
    return s;
}

// ---- the window ---------------------------------------------------------------------------------------------------

struct Calc {
    GtkWidget *win = nullptr, *entry = nullptr, *preview = nullptr, *history = nullptr, *sci = nullptr, *degbtn = nullptr;
    bool deg = true;
    std::string ans = "0";                         // the last result (Ans)
    // Hyprland: where the window was when Scientific changed (its centre is kept)
    std::string hypr_addr;
    int cx = 0, cy = 0, old_w = 0, wait_frames = 0;
};

void update_preview(Calc *c) {
    std::string e = gtk_editable_get_text(GTK_EDITABLE(c->entry));
    bool ok = false;
    double v = e.empty() ? 0 : evaluate(e, c->deg, &ok);
    gtk_label_set_text(GTK_LABEL(c->preview), e.empty() ? "" : ok ? ("= " + format(v)).c_str() : "…");
}

void equals(Calc *c) {
    std::string e = gtk_editable_get_text(GTK_EDITABLE(c->entry));
    if (e.empty()) return;
    bool ok = false;
    double v = evaluate(e, c->deg, &ok);
    if (!ok) {
        gtk_label_set_text(GTK_LABEL(c->preview), "Cannot compute this");
        return;
    }
    c->ans = format(v);
    gtk_label_set_text(GTK_LABEL(c->history), (e + " =").c_str());
    gtk_editable_set_text(GTK_EDITABLE(c->entry), c->ans.c_str());
    gtk_editable_set_position(GTK_EDITABLE(c->entry), -1);
    gtk_label_set_text(GTK_LABEL(c->preview), "");
}

void insert(Calc *c, const std::string &t) {
    int pos = gtk_editable_get_position(GTK_EDITABLE(c->entry));
    gtk_editable_insert_text(GTK_EDITABLE(c->entry), t.c_str(), -1, &pos);
    gtk_editable_set_position(GTK_EDITABLE(c->entry), pos);
    gtk_entry_grab_focus_without_selecting(GTK_ENTRY(c->entry));
}

// what a key does: text to insert, or a command (starting with "@")
void press(Calc *c, const std::string &what) {
    GtkEditable *ed = GTK_EDITABLE(c->entry);
    if (what == "@=") { equals(c); return; }
    if (what == "@C") {
        gtk_editable_set_text(ed, "");
        gtk_label_set_text(GTK_LABEL(c->history), "");
    } else if (what == "@back") {
        int pos = gtk_editable_get_position(ed);
        if (pos > 0) gtk_editable_delete_text(ed, pos - 1, pos);
    } else if (what == "@neg") {                   // ± the whole expression
        std::string e = gtk_editable_get_text(ed);
        if (e.empty()) return;
        if (e.rfind("-(", 0) == 0 && e.back() == ')') e = e.substr(2, e.size() - 3);
        else e = "-(" + e + ")";
        gtk_editable_set_text(ed, e.c_str());
        gtk_editable_set_position(ed, -1);
    } else if (what == "@ans") {
        insert(c, c->ans);
    } else {
        insert(c, what);
        return;
    }
    gtk_entry_grab_focus_without_selecting(GTK_ENTRY(c->entry));
}

GtkWidget *key(Calc *c, const char *label, const char *what, const char *css, const char *tip = nullptr) {
    GtkWidget *b = gtk_button_new_with_label(label);
    gtk_widget_add_css_class(b, "calc-key");
    if (css) gtk_widget_add_css_class(b, css);
    gtk_widget_set_focusable(b, FALSE);
    gtk_widget_set_hexpand(b, TRUE);
    gtk_widget_set_vexpand(b, TRUE);
    if (tip) gtk_widget_set_tooltip_text(b, tip);
    g_object_set_data_full(G_OBJECT(b), "what", g_strdup(what), g_free);
    g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer p) {
        press(static_cast<Calc *>(p), static_cast<const char *>(g_object_get_data(G_OBJECT(b), "what")));
    }), c);
    return b;
}

bool g_digital = false;                            // the display in the digital font (Settings, set_digital)

void ensure_css() {
    static bool done = false;
    if (done) return;
    done = true;
    GtkCssProvider *cp = gtk_css_provider_new();
    gtk_css_provider_load_from_string(cp,
        ".calc-display { padding: 10px 14px; border-radius: 8px; background: alpha(currentColor, 0.06); }"
        ".calc-history { opacity: 0.55; font-family: \"JetBrains Mono\", monospace; font-size: 11pt; min-height: 22px; }"
        ".calc-entry, .calc-entry text { font-family: \"JetBrains Mono\", monospace; font-size: 22pt; background: none;"
        "  border: none; box-shadow: none; }"
        /* no blue frame around the number (the focus ring of the field / of the selectable result) */
        ".calc-entry, .calc-entry:focus, .calc-entry:focus-within, .calc-preview, .calc-preview:focus,"
        " .calc-preview:focus-within { outline: none; box-shadow: none; }"
        /* the digital font (Settings: DSEG, media-fonts/dseg): 14 segments also have letters (sin, cos …) */
        ".calc-display.digital .calc-entry, .calc-display.digital .calc-entry text, .calc-display.digital .calc-preview,"
        " .calc-display.digital .calc-history { font-family: \"DSEG14 Classic\", \"DSEG7 Classic\", monospace; }"
        ".calc-preview { opacity: 0.6; font-family: \"JetBrains Mono\", monospace; font-size: 13pt; min-height: 26px; }"
        /* the display keeps one height (empty lines and the digital font made it jump) */
        ".calc-entry { min-height: 48px; }"
        ".calc-display.digital .calc-entry, .calc-display.digital .calc-entry text { font-size: 30pt; }"
        ".calc-display.digital .calc-entry { min-height: 64px; }"
        ".calc-display.digital .calc-preview { font-size: 12pt; }"
        ".calc-display.digital .calc-history { font-size: 10pt; }"
        ".calc-key { min-height: 46px; min-width: 56px; font-size: 14pt; border-radius: 8px; }"
        ".calc-num { background: alpha(currentColor, 0.10); }"
        ".calc-op { background: alpha(@accent_bg_color, 0.30); font-weight: 700; }"
        ".calc-fn { background: alpha(currentColor, 0.05); font-size: 12pt; }"
        ".calc-clear { background: alpha(@error_color, 0.35); }"
        ".calc-eq { background: @accent_bg_color; color: @accent_fg_color; font-weight: 700; }");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(cp);
}

}  // namespace

double evaluate(const std::string &expr, bool degrees, bool *ok) {
    Parser p{expr};
    p.deg = degrees;
    double v = p.expr();
    if (!p.at_end()) p.ok = false;
    if (std::isnan(v) || std::isinf(v)) p.ok = false;
    if (ok) *ok = p.ok;
    return v;
}

// ---- Hyprland: keep the window's centre when Scientific changes its width ----
// Where the window is (hyprctl activewindow -j: "address", "at", "size"); false = not known.
bool hypr_geometry(std::string *addr, int *x, int *y, int *w, int *h) {
    gchar *out = nullptr;
    const char *argv[] = {"hyprctl", "activewindow", "-j", nullptr};
    if (!g_spawn_sync(nullptr, const_cast<char **>(argv), nullptr, static_cast<GSpawnFlags>(G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL),
                      nullptr, nullptr, &out, nullptr, nullptr, nullptr) || !out)
        return false;
    std::string j = out;
    g_free(out);
    auto pair = [&](const char *name, int *a, int *b) {
        size_t at = j.find(std::string("\"") + name + "\"");
        return at != std::string::npos && std::sscanf(j.c_str() + j.find('[', at), "[%d, %d]", a, b) == 2;
    };
    size_t ad = j.find("\"address\"");
    if (ad == std::string::npos) return false;
    size_t q1 = j.find('"', j.find(':', ad));
    size_t q2 = j.find('"', q1 + 1);
    *addr = j.substr(q1 + 1, q2 - q1 - 1);
    return pair("at", x, y) && pair("size", w, h);
}

void remember_centre(Calc *c) {
    std::string addr;
    int x, y, w, h;
    if (!hypr_geometry(&addr, &x, &y, &w, &h)) { c->hypr_addr.clear(); return; }
    c->hypr_addr = addr;
    c->cx = x + w / 2;
    c->cy = y;                                          // the top stays (it grows downwards like a menu)
    c->old_w = gtk_widget_get_width(c->win);
}

// After the new width shows (a few frames), the window is put back around its centre.
void keep_centre(Calc *c) {
    if (c->hypr_addr.empty()) return;
    c->wait_frames = 0;
    gtk_widget_add_tick_callback(c->win, [](GtkWidget *w, GdkFrameClock *, gpointer p) -> gboolean {
        auto *c = static_cast<Calc *>(p);
        int nw = gtk_widget_get_width(w);
        if (nw == c->old_w && ++c->wait_frames < 30) return G_SOURCE_CONTINUE;   // not resized yet (≤ ½ s)
        std::string addr;
        int x, y, ww, hh;
        if (hypr_geometry(&addr, &x, &y, &ww, &hh) && addr == c->hypr_addr) {
            std::string arg = "exact " + std::to_string(c->cx - ww / 2) + " " + std::to_string(c->cy) +
                              ",address:" + addr;
            const char *argv[] = {"hyprctl", "dispatch", "movewindowpixel", arg.c_str(), nullptr};
            if (GSubprocess *s = g_subprocess_newv(argv, static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDOUT_SILENCE |
                                                                                     G_SUBPROCESS_FLAGS_STDERR_SILENCE), nullptr))
                g_object_unref(s);
        }
        return G_SOURCE_REMOVE;
    }, c, nullptr);
}

void set_digital(bool on) { g_digital = on; }

bool digital_font_installed() {
    PangoFontMap *fm = pango_cairo_font_map_get_default();
    PangoFontFamily **fams = nullptr;
    int n = 0;
    pango_font_map_list_families(fm, &fams, &n);
    bool found = false;
    for (int i = 0; i < n && !found; ++i)
        found = g_str_has_prefix(pango_font_family_get_name(fams[i]), "DSEG");
    g_free(fams);
    return found;
}

void open(GtkWindow *parent) {
    ensure_css();
    auto *c = new Calc;
    c->win = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(c->win), "Calculator");
    if (parent) gtk_window_set_transient_for(GTK_WINDOW(c->win), parent);
    gtk_window_set_resizable(GTK_WINDOW(c->win), FALSE);   // as big as its keys: grows with Scientific, shrinks back

    // the head: Scientific, DEG / RAD, Copy
    GtkWidget *hb = gtk_header_bar_new();
    // the title on the left, the buttons right after it (not centred); the close stays on the right
    GtkWidget *title = gtk_label_new("Calculator");
    gtk_widget_add_css_class(title, "title");
    gtk_widget_set_margin_start(title, 4);
    gtk_widget_set_margin_end(title, 6);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(hb), title);
    gtk_header_bar_set_title_widget(GTK_HEADER_BAR(hb), gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0));
    GtkWidget *sci = gtk_toggle_button_new_with_label("Scientific");
    gtk_widget_set_tooltip_text(sci, "sin, cos, tan, ln, log, √, powers, n!, π, e, brackets");
    gtk_header_bar_pack_start(GTK_HEADER_BAR(hb), sci);
    c->degbtn = gtk_toggle_button_new_with_label("DEG");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(c->degbtn), TRUE);
    gtk_widget_set_tooltip_text(c->degbtn, "Angles in degrees (DEG) or radians (RAD)");
    gtk_widget_set_visible(c->degbtn, FALSE);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(hb), c->degbtn);
    GtkWidget *copy = gtk_button_new_from_icon_name("edit-copy-symbolic");
    gtk_widget_set_tooltip_text(copy, "Copy the result");
    gtk_header_bar_pack_start(GTK_HEADER_BAR(hb), copy);   // on the left with Scientific / DEG, the close alone
    gtk_window_set_titlebar(GTK_WINDOW(c->win), hb);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    for (auto set : {gtk_widget_set_margin_top, gtk_widget_set_margin_bottom, gtk_widget_set_margin_start, gtk_widget_set_margin_end})
        set(box, 12);

    GtkWidget *disp = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_add_css_class(disp, "calc-display");
    if (g_digital) gtk_widget_add_css_class(disp, "digital");
    c->history = gtk_label_new("");
    gtk_widget_add_css_class(c->history, "calc-history");
    gtk_label_set_xalign(GTK_LABEL(c->history), 1.0f);
    gtk_label_set_ellipsize(GTK_LABEL(c->history), PANGO_ELLIPSIZE_START);
    gtk_label_set_width_chars(GTK_LABEL(c->history), 1);
    gtk_label_set_max_width_chars(GTK_LABEL(c->history), 1);
    gtk_label_set_single_line_mode(GTK_LABEL(c->history), TRUE);
    c->entry = gtk_entry_new();
    gtk_widget_add_css_class(c->entry, "calc-entry");
    gtk_entry_set_alignment(GTK_ENTRY(c->entry), 1.0f);
    gtk_entry_set_placeholder_text(GTK_ENTRY(c->entry), "0");
    c->preview = gtk_label_new("");
    gtk_widget_add_css_class(c->preview, "calc-preview");
    gtk_label_set_xalign(GTK_LABEL(c->preview), 1.0f);
    // never wider than the display (a long result would widen the window): its start goes out of sight
    gtk_label_set_ellipsize(GTK_LABEL(c->preview), PANGO_ELLIPSIZE_START);
    gtk_label_set_width_chars(GTK_LABEL(c->preview), 1);
    gtk_label_set_max_width_chars(GTK_LABEL(c->preview), 1);
    gtk_label_set_single_line_mode(GTK_LABEL(c->preview), TRUE);
    gtk_label_set_selectable(GTK_LABEL(c->preview), TRUE);
    gtk_box_append(GTK_BOX(disp), c->history);
    gtk_box_append(GTK_BOX(disp), c->entry);
    gtk_box_append(GTK_BOX(disp), c->preview);
    gtk_box_append(GTK_BOX(box), disp);

    GtkWidget *keys = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_vexpand(keys, TRUE);
    // the scientific panel (left, shown with "Scientific")
    c->sci = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(c->sci), 6);
    gtk_grid_set_column_spacing(GTK_GRID(c->sci), 6);
    gtk_grid_set_row_homogeneous(GTK_GRID(c->sci), TRUE);
    gtk_grid_set_column_homogeneous(GTK_GRID(c->sci), TRUE);
    struct K { const char *l, *w, *tip; };
    const K sk[5][4] = {
        {{"(", "(", nullptr}, {")", ")", nullptr}, {"π", "π", "pi"}, {"e", "e", "Euler's number"}},
        {{"sin", "sin(", nullptr}, {"cos", "cos(", nullptr}, {"tan", "tan(", nullptr}, {"1/x", "1/(", nullptr}},
        {{"asin", "asin(", nullptr}, {"acos", "acos(", nullptr}, {"atan", "atan(", nullptr}, {"x²", "^2", nullptr}},
        {{"ln", "ln(", "natural logarithm"}, {"log", "log(", "logarithm, base 10"}, {"√", "sqrt(", "square root"}, {"xʸ", "^", "power"}},
        {{"n!", "!", "factorial"}, {"|x|", "abs(", "absolute value"}, {"eˣ", "exp(", nullptr}, {"Ans", "@ans", "the last result"}},
    };
    for (int r = 0; r < 5; ++r)
        for (int k = 0; k < 4; ++k)
            gtk_grid_attach(GTK_GRID(c->sci), key(c, sk[r][k].l, sk[r][k].w, "calc-fn", sk[r][k].tip), k, r, 1, 1);
    gtk_widget_set_visible(c->sci, FALSE);
    gtk_box_append(GTK_BOX(keys), c->sci);

    // the normal keys
    GtkWidget *g = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(g), 6);
    gtk_grid_set_column_spacing(GTK_GRID(g), 6);
    gtk_grid_set_row_homogeneous(GTK_GRID(g), TRUE);
    gtk_grid_set_column_homogeneous(GTK_GRID(g), TRUE);
    gtk_widget_set_hexpand(g, TRUE);
    struct N { const char *l, *w, *css; };
    const N nk[5][4] = {
        {{"C", "@C", "calc-clear"}, {"⌫", "@back", "calc-fn"}, {"%", "%", "calc-op"}, {"÷", "÷", "calc-op"}},
        {{"7", "7", "calc-num"}, {"8", "8", "calc-num"}, {"9", "9", "calc-num"}, {"×", "×", "calc-op"}},
        {{"4", "4", "calc-num"}, {"5", "5", "calc-num"}, {"6", "6", "calc-num"}, {"−", "-", "calc-op"}},
        {{"1", "1", "calc-num"}, {"2", "2", "calc-num"}, {"3", "3", "calc-num"}, {"+", "+", "calc-op"}},
        {{"±", "@neg", "calc-fn"}, {"0", "0", "calc-num"}, {".", ".", "calc-num"}, {"=", "@=", "calc-eq"}},
    };
    for (int r = 0; r < 5; ++r)
        for (int k = 0; k < 4; ++k) gtk_grid_attach(GTK_GRID(g), key(c, nk[r][k].l, nk[r][k].w, nk[r][k].css), k, r, 1, 1);
    gtk_box_append(GTK_BOX(keys), g);
    gtk_box_append(GTK_BOX(box), keys);
    gtk_window_set_child(GTK_WINDOW(c->win), box);

    g_signal_connect(sci, "toggled", G_CALLBACK(+[](GtkToggleButton *t, gpointer p) {
        auto *c = static_cast<Calc *>(p);
        bool on = gtk_toggle_button_get_active(t);
        // Hyprland: the window grows / shrinks from its top left corner; it is moved back so that its centre stays
        // where it was: it widens and narrows to both sides alike (a program on Wayland cannot move itself; elsewhere
        // nothing happens)
        if (g_getenv("HYPRLAND_INSTANCE_SIGNATURE")) remember_centre(c);
        gtk_widget_set_visible(c->sci, on);
        gtk_widget_set_visible(c->degbtn, on);
        gtk_entry_grab_focus_without_selecting(GTK_ENTRY(c->entry));
        if (g_getenv("HYPRLAND_INSTANCE_SIGNATURE")) keep_centre(c);
    }), c);
    g_signal_connect(c->degbtn, "toggled", G_CALLBACK(+[](GtkToggleButton *t, gpointer p) {
        auto *c = static_cast<Calc *>(p);
        c->deg = gtk_toggle_button_get_active(t);
        gtk_button_set_label(GTK_BUTTON(t), c->deg ? "DEG" : "RAD");
        update_preview(c);
        gtk_entry_grab_focus_without_selecting(GTK_ENTRY(c->entry));
    }), c);
    g_signal_connect(copy, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) {
        auto *c = static_cast<Calc *>(p);
        std::string e = gtk_editable_get_text(GTK_EDITABLE(c->entry));
        bool ok = false;
        double v = e.empty() ? 0 : evaluate(e, c->deg, &ok);
        std::string t = ok ? format(v) : c->ans;
        gdk_clipboard_set_text(gtk_widget_get_clipboard(c->win), t.c_str());
    }), c);
    g_signal_connect(c->entry, "changed", G_CALLBACK(+[](GtkEditable *, gpointer p) { update_preview(static_cast<Calc *>(p)); }), c);
    g_signal_connect(c->entry, "activate", G_CALLBACK(+[](GtkEntry *, gpointer p) { equals(static_cast<Calc *>(p)); }), c);
    GtkEventController *k = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(k, GTK_PHASE_CAPTURE);
    g_signal_connect(k, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint kv, guint, GdkModifierType, gpointer p) -> gboolean {
        auto *c = static_cast<Calc *>(p);
        if (kv == GDK_KEY_Escape) {                // clear; empty: close
            if (*gtk_editable_get_text(GTK_EDITABLE(c->entry))) press(c, "@C");
            else gtk_window_close(GTK_WINDOW(c->win));
            return TRUE;
        }
        if (kv == GDK_KEY_KP_Enter || kv == GDK_KEY_equal) {
            equals(c);
            return TRUE;
        }
        return FALSE;
    }), c);
    gtk_widget_add_controller(c->win, k);
    g_signal_connect(c->win, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer p) { delete static_cast<Calc *>(p); }), c);
    gtk_window_present(GTK_WINDOW(c->win));
    gtk_entry_grab_focus_without_selecting(GTK_ENTRY(c->entry));
}

}  // namespace calc
