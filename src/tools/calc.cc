// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "calc.hh"
#include "taskbar.hh"
#include "dlgframe.hh"

#include <algorithm>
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
    GtkWidget *win = nullptr, *entry = nullptr, *history = nullptr, *sci = nullptr, *degbtn = nullptr;
    GtkWidget *disp = nullptr, *big = nullptr;     // the display; its big line (the simple display)
    GtkWidget *chip_num = nullptr;                 // the number on the chip of the minimised window (or null)
    bool deg = true;
    bool result = false;                           // the simple display shows a result ("=" was pressed, nothing typed since)
    bool in_equals = false;
    std::string ans = "0";                         // the last result (Ans)
    // Hyprland: where the window was when Scientific changed (its centre is kept)
    std::string hypr_addr;
    int cx = 0, cy = 0, old_w = 0, wait_frames = 0;
};


// the operators between two numbers (UTF-8 too); the simple display splits the expression at the last one
const char *const k_ops[] = {"+", "-", "−", "×", "÷", "*", "/", "^"};

// length of the operator at s[i], 0 = none
size_t op_at(const std::string &s, size_t i) {
    for (const char *o : k_ops)
        if (s.compare(i, std::strlen(o), o) == 0) return std::strlen(o);
    return 0;
}

// a binary operator (not the sign at the start, after "(", "e" of 1e-3 or after another operator)
bool binary_at(const std::string &s, size_t i) {
    if (!op_at(s, i)) return false;
    size_t j = i;
    while (j > 0 && s[j - 1] == ' ') --j;
    if (j == 0 || s[j - 1] == '(') return false;
    if ((s[j - 1] == 'e' || s[j - 1] == 'E') && j >= 2 && std::isdigit(static_cast<unsigned char>(s[j - 2]))) return false;
    for (size_t k = 0; k < j; ) {                  // directly after another operator: a sign (2×-3)
        size_t n = op_at(s, k);
        if (n && k + n == j) return false;
        k += n ? n : 1;
    }
    return true;
}

extern bool g_digital;

// The digital font (DSEG14) has no ×, ÷, −: drawn by another font they are wider than a cell and the digits leave
// their 8s. On the digital display they are *, /, - (one cell each; the calculator reads them the same).
std::string lcd_text(const std::string &t) {
    if (!g_digital) return t;
    std::string out;
    for (size_t i = 0; i < t.size();) {
        if (t.compare(i, 2, "×") == 0) { out += '*'; i += 2; }
        else if (t.compare(i, 2, "÷") == 0) { out += '/'; i += 2; }
        else if (t.compare(i, 3, "−") == 0) { out += '-'; i += 3; }
        else out += t[i++];
    }
    return out;
}

// "36*666666-2" → "36 × 666666 − 2": the operators as on the keys, with spaces
std::string pretty(const std::string &e) {
    std::string out;
    for (size_t i = 0; i < e.size();) {
        size_t n = op_at(e, i);
        if (n && binary_at(e, i)) {
            std::string o = e.substr(i, n);
            if (o == "*") o = "×";
            else if (o == "/") o = "÷";
            else if (o == "-") o = "−";
            while (!out.empty() && out.back() == ' ') out.pop_back();
            out += " " + o + " ";
            i += n;
            while (i < e.size() && e[i] == ' ') ++i;
        } else {
            out += e[i++];
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return lcd_text(out);
}

// where the last operator between two numbers is (npos = none); after = the index behind it
size_t last_op(const std::string &e, size_t *after) {
    size_t cut = std::string::npos;
    for (size_t i = 0; i < e.size();) {
        size_t n = op_at(e, i);
        if (n && binary_at(e, i)) { cut = i; *after = i + n; }
        i += n ? n : 1;
    }
    return cut;
}

// The simple display: small = the expression up to its last operator ("36 ×"), big = the number being typed;
// right after an operator the value so far (2 + 3 + → 5); after "=" the expression above and the result big.
void update_simple(Calc *c) {
    if (!c->big) return;
    std::string e = gtk_editable_get_text(GTK_EDITABLE(c->entry));
    if (c->result) {                               // the history line was set by equals()
        gtk_label_set_text(GTK_LABEL(c->big), e.empty() ? "0" : e.c_str());
        return;
    }
    size_t after = 0, cut = last_op(e, &after);
    std::string left = cut == std::string::npos ? "" : e.substr(0, after);
    std::string right = cut == std::string::npos ? e : e.substr(after);
    while (!right.empty() && right.front() == ' ') right.erase(0, 1);
    std::string big = right;
    if (big.empty() && cut != std::string::npos) { // just after an operator: the value so far
        bool ok = false;
        double v = evaluate(e.substr(0, cut), c->deg, &ok);
        big = ok ? format(v) : pretty(e.substr(0, cut));
    }
    gtk_label_set_text(GTK_LABEL(c->history), left.empty() ? "" : pretty(left).c_str());
    gtk_label_set_text(GTK_LABEL(c->big), big.empty() ? "0" : big.c_str());
}

// the display: the expression small on top, the number typed or the result big (the field is hidden: the keys go to it)
void show_mode(Calc *c) {
    gtk_widget_set_visible(c->entry, FALSE);
    gtk_widget_add_css_class(c->disp, "simple");
    update_simple(c);
}

void equals(Calc *c) {
    std::string e = gtk_editable_get_text(GTK_EDITABLE(c->entry));
    if (e.empty()) return;
    bool ok = false;
    double v = evaluate(e, c->deg, &ok);
    if (!ok) {
        gtk_label_set_text(GTK_LABEL(c->big), "Error");
        return;
    }
    c->ans = format(v);
    gtk_label_set_text(GTK_LABEL(c->history), (pretty(e) + " =").c_str());
    c->in_equals = true;
    c->result = true;                              // before the text: its "changed" keeps the line above
    gtk_editable_set_text(GTK_EDITABLE(c->entry), c->ans.c_str());
    c->in_equals = false;
    gtk_editable_set_position(GTK_EDITABLE(c->entry), -1);
    update_simple(c);
}

void insert(Calc *c, const std::string &t_in) {
    std::string t = lcd_text(t_in);
    // after a result a number starts anew, an operator goes on with the result
    if (c->result && !t.empty() && !op_at(t, 0) && t[0] != '%' && t[0] != '!')
        gtk_editable_set_text(GTK_EDITABLE(c->entry), "");
    gtk_editable_set_position(GTK_EDITABLE(c->entry), -1);   // the field is hidden: always at the end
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
    } else if (what == "@neg") {    // ± the number being typed (or the result)
        std::string e = gtk_editable_get_text(ed);
        size_t after = 0;
        size_t at = last_op(e, &after) == std::string::npos ? 0 : after;
        while (at < e.size() && e[at] == ' ') ++at;
        if (at >= e.size()) return;
        bool keep = c->result;
        if (e[at] == '-') e.erase(at, 1);
        else if (e.compare(at, 3, "−") == 0) e.erase(at, 3);
        else e.insert(at, "-");
        gtk_editable_set_text(ed, e.c_str());
        gtk_editable_set_position(ed, -1);
        if (keep) {                                // still the result: an operator goes on with it
            c->result = true;
            update_simple(c);
        }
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

// The chip of the minimised window shows what the display shows (the number typed, or the result).
void chip_show(Calc *c) {
    if (!c->chip_num) return;
    std::string v;
    update_simple(c);
    v = gtk_label_get_text(GTK_LABEL(c->big));
    std::string h = gtk_label_get_text(GTK_LABEL(c->history));
    if (!c->result && !h.empty()) v = h + " " + v;                  // "36 × 2": the expression so far too
    gtk_label_set_text(GTK_LABEL(c->chip_num), v.empty() ? "0" : v.c_str());
}

GtkWidget *key(Calc *c, const char *label, const char *what, const char *css, const char *tip = nullptr) {
    GtkWidget *b = gtk_button_new_with_label(label);
    if (!strcmp(label, "⌫")) gtk_button_set_icon_name(GTK_BUTTON(b), "edit-clear-symbolic");   // the backspace key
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
std::string g_lcd = "green";                       // its colour (Settings, set_lcd)

void ensure_css() {
    static bool done = false;
    if (done) return;
    done = true;
    GtkCssProvider *cp = gtk_css_provider_new();
    gtk_css_provider_load_from_string(cp,
        /* the display: dark, the digits in a light shade of the palette's accent (like an LCD), no blinking cursor
           (typing still works) */
        ".calc-display { padding: 10px 14px; border-radius: 8px; background: alpha(black, 0.30);"
        "  color: mix(@theme_selected_bg_color, white, 0.45); }"
        ".calc-display label, .calc-entry, .calc-entry text { color: mix(@theme_selected_bg_color, white, 0.45); }"
        ".calc-entry text { caret-color: transparent; }"
        ".calc-entry text placeholder { color: mix(@theme_selected_bg_color, white, 0.45); opacity: 0.55; font-style: normal; }"
        ".calc-history { opacity: 0.55; font-family: \"JetBrains Mono\", monospace; font-size: 14pt; min-height: 26px; }"
        ".calc-entry, .calc-entry text { font-family: \"JetBrains Mono\", monospace; font-size: 22pt; background: none;"
        "  border: none; box-shadow: none; }"
        /* no blue frame around the number (the focus ring of the field / of the selectable result) */
        ".calc-entry, .calc-entry:focus, .calc-entry:focus-within { outline: none; box-shadow: none; }"
        /* the digital font (Settings: DSEG, media-fonts/dseg): 14 segments also have letters (sin, cos …) */
        ".calc-display.digital .calc-entry, .calc-display.digital .calc-entry text,"
        " .calc-display.digital .calc-history { font-family: \"DSEG14 Classic\", \"DSEG7 Classic\", monospace; }"
        /* the result line as big as the number typed, only lighter: the display reads as even lines */
        /* the display keeps one height (empty lines and the digital font made it jump) */
        ".calc-entry { min-height: 48px; padding-left: 0; padding-right: 0; }"   /* its text on its 8s (no side padding) */
        ".calc-display.digital .calc-entry, .calc-display.digital .calc-entry text { font-size: 30pt; }"
        ".calc-display.digital .calc-entry { min-height: 64px; }"
        /* the simple display: one big line (the number typed or the result), lighter */
        ".calc-big { font-family: \"JetBrains Mono\", monospace; font-size: 22pt; min-height: 48px; }"
        ".calc-display .calc-big { color: mix(@theme_selected_bg_color, white, 0.80); }"
        ".calc-display.digital .calc-big { font-family: \"DSEG14 Classic\", \"DSEG7 Classic\", monospace; font-size: 30pt;"
        "  min-height: 64px; }"
        ".calc-display.digital .calc-history { font-size: 14pt; }"
        ".calc-ghost { opacity: 0; }"
        /* the chip of a minimised calculator: a small display with the number */
        ".calc-display.calc-chip { padding: 0 8px; border-radius: 4px; }"
        ".calc-chip-num { font-family: \"DSEG14 Classic\", \"DSEG7 Classic\", monospace; font-size: 11pt; }"
        ".calc-chip-key { min-width: 0; min-height: 0; padding: 0 2px; margin: 0; font-weight: 600; }"
        ".calc-display.digital .calc-big.calc-ghost { font-family: \"DSEG14 Classic\", \"DSEG7 Classic\", monospace; }"
        ".calc-key { min-height: 46px; min-width: 56px; font-size: 14pt; border-radius: 8px; }"
        ".calc-num { background: alpha(currentColor, 0.10); }"
        /* the accent of the palette (Settings → Look): GTK's theme has no @accent_bg_color, the palette recolours
           @theme_selected_bg_color (palette::theme_css) */
        ".calc-op { background: alpha(@theme_selected_bg_color, 0.45); font-weight: 700; }"
        ".calc-fn { background: alpha(currentColor, 0.05); font-size: 12pt; }"
        ".calc-clear { background: alpha(@error_color, 0.35); }"
        /* Scientific / DEG / RAD switched on: lit in the palette's accent (the theme showed no difference) */
        ".calc-switch:checked { background: @theme_selected_bg_color; color: @theme_selected_fg_color; }"
        ".calc-eq { background: @theme_selected_bg_color; color: @theme_selected_fg_color; font-weight: 700; }"
        /* Copy beside the display: lit green for a moment when the number went to the clipboard */
        /* Copy inside the display, in the colour of its digits (an LCD: its colour, set with the lcd-… rules) */
        /* Copy inside the display: grey; lit in the colour of the digits for a moment when the number was copied */
        ".calc-copy { min-width: 0; min-height: 0; padding: 0; margin: 0; border-radius: 2px;"
        "  background: transparent; box-shadow: none; color: alpha(@theme_fg_color, 0.30); }"
        ".calc-copy:hover { background: alpha(@theme_fg_color, 0.08); color: alpha(@theme_fg_color, 0.50); }"
        "button.calc-copy.calc-copied, button.calc-copy.calc-copied:hover { background: transparent;"
        "  color: mix(@theme_selected_bg_color, white, 0.45); -gtk-icon-shadow: 0 0 6px alpha(@theme_selected_bg_color, 0.5); }"
        ".calc-chip .calc-copy { padding: 0; margin: 0; border-radius: 2px; }"
        "button.calc-mini-copy { min-width: 0; min-height: 0; padding: 0; margin: 0; border-radius: 4px; }"
        "button.calc-copied, button.calc-copied:hover { background: @theme_selected_bg_color;"
        "  color: @theme_selected_fg_color; opacity: 1; }"   /* the palette's accent, like Scientific */);
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(cp);
    // the digital display lights like an LCD in one of four colours, with a glow; behind the numbers the segments
    // that are off (Settings: calc_lcd)
    struct Lcd { const char *name, *on, *bg; };
    const Lcd lcds[] = {{"green", "#4dff6e", "#0a100b"}, {"yellow", "#ffd23f", "#12100a"},
                        {"red", "#ff4b3e", "#130a09"}, {"blue", "#4dc3ff", "#090f14"}};
    std::string css;
    for (const Lcd &l : lcds) {
        std::string d = std::string(".calc-display.digital.lcd-") + l.name;
        css += d + " { background: " + l.bg + "; box-shadow: inset 0 0 0 1px alpha(" + l.on + ", 0.10); }\n";
        css += d + " label, " + d + " .calc-entry, " + d + " .calc-entry text { color: " + l.on +
               "; text-shadow: 0 0 6px alpha(" + l.on + ", 0.75); }\n";
        css += d + " .calc-entry text placeholder { color: " + l.on + "; }\n";
        // Copy: dark like the segments that are off; lit like the digits when the number was copied
        css += d + " .calc-copy { color: alpha(" + l.on + ", 0.06); }\n";   // exactly the segments that are off
        css += d + " .calc-copy:hover { color: alpha(" + l.on + ", 0.25); background: transparent; }\n";
        css += d + " button.calc-copy.calc-copied, " + d + " button.calc-copy.calc-copied:hover { color: " + l.on +
               "; -gtk-icon-shadow: 0 0 6px alpha(" + l.on + ", 0.75); background: transparent; }\n";
        css += d + " .calc-ghost { opacity: 1; color: alpha(" + l.on + ", 0.06); text-shadow: none; }\n";
    }
    GtkCssProvider *lp = gtk_css_provider_new();
    gtk_css_provider_load_from_string(lp, css.c_str());
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(lp),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(lp);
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
bool on_hyprland() { return g_getenv("HYPRLAND_INSTANCE_SIGNATURE") != nullptr; }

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
            // Hyprland 0.54 remembers the size a window opened with and pulls it back to that while it is dragged (the
            // calculator was cut, blinking). resizewindowpixel adds the difference to the remembered size; the window
            // itself has a fixed size and stays as it is.
            std::string arg = "dispatch resizewindowpixel " + std::to_string(nw - c->old_w) + " 0,address:" + addr +
                              " ; dispatch movewindowpixel exact " + std::to_string(c->cx - nw / 2) + " " +
                              std::to_string(c->cy) + ",address:" + addr;
            const char *argv[] = {"hyprctl", "--batch", arg.c_str(), nullptr};
            if (GSubprocess *s = g_subprocess_newv(argv, static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDOUT_SILENCE |
                                                                                     G_SUBPROCESS_FLAGS_STDERR_SILENCE), nullptr))
                g_object_unref(s);
        }
        return G_SOURCE_REMOVE;
    }, c, nullptr);
}

void set_digital(bool on) { g_digital = on; }
void set_lcd(const std::string &color) {
    g_lcd = color == "yellow" || color == "red" || color == "blue" ? color : "green";
}

bool g_docked = false;
void (*g_dock_saver)(bool) = nullptr;
void set_docked(bool on, void (*saver)(bool)) {
    g_docked = on;
    g_dock_saver = saver;
}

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

bool (*g_probe)(GtkWidget *, Columns &) = nullptr;
void set_column_probe(bool (*probe)(GtkWidget *, Columns &)) { g_probe = probe; }

// The docked face on its GtkFixed: the head over the side column, the keys in pairs over the grid's columns (or,
// when that is not known, spread evenly). Only when the columns changed.
void place_face(GtkWidget *fx) {
    Columns cols;
    int fw = gtk_widget_get_width(fx);
    if (fw <= 0) return;
    if (!g_probe || !g_probe(fx, cols) || cols.grid.empty()) {
        cols = Columns{};
        int side = std::max(200, fw / 5);
        cols.side_x = 0; cols.side_w = side;
        int n = 10, gap = 3, cw = (fw - side - gap * n) / n;
        for (int i = 0; i < n; ++i) cols.grid.push_back({side + gap + i * (cw + gap), cw});
    }
    std::string key = std::to_string(cols.side_x) + "," + std::to_string(cols.side_w) + "," + std::to_string(cols.height);
    for (auto &g : cols.grid) key += ";" + std::to_string(g.first) + "," + std::to_string(g.second);
    auto *last = static_cast<std::string *>(g_object_get_data(G_OBJECT(fx), "placed"));
    if (last && *last == key) return;
    g_object_set_data_full(G_OBJECT(fx), "placed", new std::string(key), [](gpointer p) { delete static_cast<std::string *>(p); });
    int h = cols.height > 0 ? cols.height : 30;
    GtkWidget *child = gtk_widget_get_first_child(fx);              // the head first, then the keys in order
    gtk_widget_set_size_request(child, cols.side_w, h);
    if (GtkWidget *sq = gtk_widget_get_first_child(child); sq && g_object_get_data(G_OBJECT(sq), "square"))
        gtk_widget_set_size_request(sq, h, h);                      // the Copy key: a square as high as the keys
    gtk_fixed_move(GTK_FIXED(fx), child, cols.side_x, 0);
    std::vector<GtkWidget *> keys;
    for (GtkWidget *k = gtk_widget_get_next_sibling(child); k; k = gtk_widget_get_next_sibling(k)) keys.push_back(k);
    size_t slots = cols.grid.size() * 2, n = keys.size();
    for (size_t i = 0; i < n; ++i) {
        // two keys over a button; fewer columns than needed: the keys share the width of the grid evenly
        int x, w;
        if (slots >= n) {
            size_t slot = i + 2 == n ? slots - 1 : i + 1 == n ? slots - 2 : i;   // "Calculator", then close at the right
            auto [cx, cw] = cols.grid[slot / 2];
            int half = (cw - 3) / 2;
            x = slot % 2 ? cx + cw - half : cx;
            w = half;
        } else {
            int gx = cols.grid.front().first, gw = cols.grid.back().first + cols.grid.back().second - gx;
            int kw = (gw - 3 * (static_cast<int>(n) - 1)) / static_cast<int>(n);
            x = gx + static_cast<int>(i) * (kw + 3);
            w = kw;
        }
        gtk_widget_set_size_request(keys[i], std::max(10, w), h);
        gtk_fixed_move(GTK_FIXED(fx), keys[i], x, 0);
    }
}

// Copy: the result (or the number typed) to the clipboard; the key lights green for a moment.
static void copy_result(Calc *c, GtkWidget *key) {
    std::string e = gtk_editable_get_text(GTK_EDITABLE(c->entry));
    bool ok = false;
    double v = e.empty() ? 0 : evaluate(e, c->deg, &ok);
    std::string t = ok ? format(v) : c->ans;
    gdk_clipboard_set_text(gtk_widget_get_clipboard(key), t.c_str());
    gtk_widget_add_css_class(key, "calc-copied");
    g_object_ref(key);
    g_timeout_add(700, [](gpointer w) -> gboolean {
        gtk_widget_remove_css_class(GTK_WIDGET(w), "calc-copied");
        g_object_unref(w);
        return G_SOURCE_REMOVE;
    }, key);
}

// The segments that are off, behind a line of the digital display: as many whole 8s as the line is wide (no half 8 at
// the left). They follow the lit text sign by sign: a sign of the font has an 8 under it (one cell), so the lit digits
// always stand on their 8s and the lines share one grid. Measured again when the line changes its width (a tick:
// Scientific makes the window wider). The main line has Copy in its first cell from the left, in place of that 8.
struct Ghost {
    static int px(GtkWidget *g, const std::string &t) {
        PangoLayout *l = gtk_widget_create_pango_layout(g, t.c_str());
        int w = 0, h = 0;
        pango_layout_get_pixel_size(l, &w, &h);
        g_object_unref(l);
        return w;
    }
    static void set(GtkWidget *g, const char *lit) {
        g_object_set_data_full(G_OBJECT(g), "lit", g_strdup(lit ? lit : ""), g_free);
        fit(g);
    }
    static void fit(GtkWidget *g) {
        GtkWidget *ov = gtk_widget_get_parent(g);
        GtkWidget *line = ov ? gtk_overlay_get_child(GTK_OVERLAY(ov)) : nullptr;
        int avail = ov ? gtk_widget_get_width(ov) : 0;
        bool vis = line && gtk_widget_get_visible(line);
        g_object_set_data(G_OBJECT(g), "avail", GINT_TO_POINTER(avail));
        g_object_set_data(G_OBJECT(g), "vis", GINT_TO_POINTER(vis ? 1 : 2));
        std::string m;
        for (const char *q = static_cast<const char *>(g_object_get_data(G_OBJECT(g), "lit")); q && *q; ++q)
            // a sign of the font = one cell ('.' and ':' sit between the cells; π, √ … from another font: their own)
            m += (*q > ' ' - 1 && *q < 0x7f && *q != '.' && *q != ':') ? '8' : *q;
        auto *copy = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(g), "copy"));
        int w8 = px(g, "8");
        int n = avail > 0 && w8 > 0 ? std::max(0, (avail - px(g, m)) / w8) : 0;
        std::string t = std::string(static_cast<size_t>(n), '8') + m;
        while (n > 0 && px(g, t) > avail) { t.erase(0, 1); --n; }   // never a part of an 8
        while (avail > 0 && px(g, "8" + t) <= avail) { t.insert(0, 1, '8'); ++n; }   // … and every whole 8 that fits
        int fixed = copy ? GPOINTER_TO_INT(g_object_get_data(G_OBJECT(copy), "icon-px")) : 0;
        if (copy && fixed > 0 && n > 0) {                           // the small display: Copy as big as set, in
            int cells = std::min(n, (fixed + 3 + w8 - 1) / w8);     // as many cells as it needs (no 8 under it, a gap)
            int cell = avail - px(g, t);
            t.erase(0, static_cast<size_t>(cells));
            if (vis) {
                PangoLayout *l = gtk_widget_create_pango_layout(g, "8");
                PangoRectangle ink, logical;
                pango_layout_get_pixel_extents(l, &ink, &logical);
                g_object_unref(l);
                int top = (gtk_widget_get_height(ov) - logical.height) / 2;
                int mid = top + ink.y + ink.height / 2;             // centred on the digits
                if (GtkWidget *img = gtk_button_get_child(GTK_BUTTON(copy)); img && GTK_IS_IMAGE(img))
                    gtk_image_set_pixel_size(GTK_IMAGE(img), fixed);
                gtk_widget_set_size_request(copy, fixed, fixed);
                gtk_widget_set_margin_start(copy, std::max(0, cell + (cells * w8 - fixed) / 2));
                gtk_widget_set_margin_top(copy, std::max(0, mid - fixed / 2));
            }
        } else if (copy && n > 0) {                                 // the first cell is Copy's
            int cell = avail - px(g, t);                            // where the first 8 starts
            t.erase(0, 1);
            if (vis) {
                // Copy = the lower half of that 8: half a digit high, its bottom on the digits' bottom edge
                PangoLayout *l = gtk_widget_create_pango_layout(g, "8");
                PangoRectangle ink, logical;
                pango_layout_get_pixel_extents(l, &ink, &logical);
                g_object_unref(l);
                int h = gtk_widget_get_height(ov);
                int top = (h - logical.height) / 2;                 // the label is centred in its line
                int bottom = top + ink.y + ink.height;              // the bottom edge of the segments
                int half = std::max(6, ink.height / 2);
                if (GtkWidget *img = gtk_button_get_child(GTK_BUTTON(copy)); img && GTK_IS_IMAGE(img))
                    gtk_image_set_pixel_size(GTK_IMAGE(img), half);
                gtk_widget_set_size_request(copy, half, half);
                gtk_widget_set_margin_start(copy, std::max(0, cell + ink.x + (ink.width - half) / 2));
                gtk_widget_set_margin_top(copy, std::max(0, bottom - half));
            }
        }
        gtk_label_set_text(GTK_LABEL(g), t.c_str());
    }
};

// A line of the display over its 8s; copy_for: the main line, with Copy in its first cell (icon_px 0 = normal size)
static GtkWidget *ghosted(GtkWidget *line, const char *klass, Calc *copy_for = nullptr, int icon_px = 0,
                          bool reserve = false) {
    GtkWidget *ov = gtk_overlay_new();
    gtk_widget_set_overflow(ov, GTK_OVERFLOW_HIDDEN);
    GtkWidget *g = gtk_label_new("");
    if (reserve) g_object_set_data(G_OBJECT(g), "reserve", GINT_TO_POINTER(1));   // the first column left for Copy
    g_object_set_data(G_OBJECT(line), "ghost", g);
    if (GTK_IS_LABEL(line)) {
        g_object_set_data_full(G_OBJECT(g), "lit", g_strdup(gtk_label_get_text(GTK_LABEL(line))), g_free);
        g_signal_connect(line, "notify::label", G_CALLBACK(+[](GObject *o, GParamSpec *, gpointer gg) {
            Ghost::set(GTK_WIDGET(gg), gtk_label_get_text(GTK_LABEL(o)));
        }), g);
    }
    gtk_widget_add_tick_callback(g, [](GtkWidget *w, GdkFrameClock *, gpointer) -> gboolean {
        GtkWidget *ov = gtk_widget_get_parent(w);
        GtkWidget *line = ov ? gtk_overlay_get_child(GTK_OVERLAY(ov)) : nullptr;
        int avail = ov ? gtk_widget_get_width(ov) : 0;
        int vis = line && gtk_widget_get_visible(line) ? 1 : 2;
        int h = ov ? gtk_widget_get_height(ov) : 0;
        bool hchg = h != GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "h"));
        g_object_set_data(G_OBJECT(w), "h", GINT_TO_POINTER(h));
        if (hchg || avail != GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "avail")) ||
            vis != GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "vis")))
            Ghost::fit(w);
        return G_SOURCE_CONTINUE;
    }, nullptr, nullptr);
    gtk_widget_add_css_class(g, klass);
    gtk_widget_add_css_class(g, "calc-ghost");
    gtk_widget_set_halign(g, GTK_ALIGN_END);
    gtk_widget_set_valign(g, GTK_ALIGN_FILL);
    gtk_label_set_xalign(GTK_LABEL(g), 1.0f);
    if (GTK_IS_LABEL(line)) gtk_label_set_yalign(GTK_LABEL(g), gtk_label_get_yalign(GTK_LABEL(line)));
    gtk_widget_set_can_target(g, FALSE);
    gtk_overlay_add_overlay(GTK_OVERLAY(ov), g);
    gtk_overlay_set_child(GTK_OVERLAY(ov), line);
    gtk_widget_insert_before(g, ov, line);          // the lit line is drawn over its 8s
    if (copy_for) {
        GtkWidget *copy = gtk_button_new_from_icon_name("edit-copy-symbolic");
        for (const char *k : {"flat", "calc-copy"}) gtk_widget_add_css_class(copy, k);
        if (icon_px > 0) g_object_set_data(G_OBJECT(copy), "icon-px", GINT_TO_POINTER(icon_px));   // fixed size
        gtk_widget_set_focusable(copy, FALSE);
        gtk_widget_set_tooltip_text(copy, "Copy the result");
        gtk_widget_set_halign(copy, GTK_ALIGN_START);
        gtk_widget_set_valign(copy, GTK_ALIGN_START);   // placed by Ghost::fit (margins)
        g_signal_connect(copy, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer p) { copy_result(static_cast<Calc *>(p), GTK_WIDGET(b)); }), copy_for);
        gtk_overlay_add_overlay(GTK_OVERLAY(ov), copy);
        g_object_set_data(G_OBJECT(g), "copy", copy);
    }
    return ov;
}

static Calc *g_open_calc = nullptr;              // only one calculator: the button again shows the open one

void open(GtkWindow *parent) {
    if (g_open_calc) {                             // open already: docked stays docked, a window comes to the front
        if (gtk_widget_get_visible(g_open_calc->win)) gtk_window_present(GTK_WINDOW(g_open_calc->win));
        return;
    }
    ensure_css();
    auto *c = new Calc;
    g_open_calc = c;
    c->win = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(c->win), "Calculator");
    if (parent) gtk_window_set_transient_for(GTK_WINDOW(c->win), parent);
    gtk_window_set_resizable(GTK_WINDOW(c->win), FALSE);   // as big as its keys: grows with Scientific, shrinks back

    // the head: the title bar of all the dialogs (dlgframe::header: title, ✕) with Scientific, DEG / RAD, Copy
    // after the title and Minimize beside the ✕
    // Everything in ONE row as the headerbar's title widget: a headerbar keeps its title centred, so buttons packed at
    // the start made it ask twice their width (the classic calculator grew wider with every button).
    dlgframe::ensure_css();
    GtkWidget *hbw = gtk_header_bar_new();
    gtk_widget_add_css_class(hbw, "dlg-header");
    gtk_header_bar_set_show_title_buttons(GTK_HEADER_BAR(hbw), FALSE);
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_hexpand(row, TRUE);
    gtk_header_bar_set_title_widget(GTK_HEADER_BAR(hbw), row);
    GtkWidget *tl = gtk_label_new("Calculator");
    gtk_widget_add_css_class(tl, "dlg-title");
    gtk_widget_set_margin_end(tl, 8);                // not glued to Scientific
    gtk_box_append(GTK_BOX(row), tl);
    struct Row {
        GtkWidget *box;
        void pack_start(GtkWidget *w) { gtk_box_append(GTK_BOX(box), w); }
    } hbr{row};
    auto *hb = &hbr;
    GtkWidget *sci = gtk_toggle_button_new_with_label("Scientific");
    gtk_widget_set_tooltip_text(sci, "sin, cos, tan, ln, log, √, powers, n!, π, e, brackets");
    gtk_widget_add_css_class(sci, "calc-switch");
    gtk_widget_set_valign(sci, GTK_ALIGN_CENTER);
    hb->pack_start(sci);
    // [DEG | RAD]: two joined keys, the one in use lit (one key that only lit for DEG was not understood)
    c->degbtn = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(c->degbtn, "linked");
    GtkWidget *degk = gtk_toggle_button_new_with_label("DEG");
    GtkWidget *radk = gtk_toggle_button_new_with_label("RAD");
    gtk_toggle_button_set_group(GTK_TOGGLE_BUTTON(radk), GTK_TOGGLE_BUTTON(degk));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(degk), TRUE);
    for (GtkWidget *k : {degk, radk}) {
        gtk_widget_add_css_class(k, "calc-switch");          // lit like Scientific
        gtk_widget_set_focusable(k, FALSE);
        gtk_widget_set_tooltip_text(k, "Angles for sin, cos, tan: degrees (DEG, a circle = 360°) or radians "
                                       "(RAD, a circle = 2π)");
        gtk_box_append(GTK_BOX(c->degbtn), k);
    }
    gtk_widget_set_visible(c->degbtn, FALSE);
    gtk_widget_set_valign(c->degbtn, GTK_ALIGN_CENTER);
    hb->pack_start(c->degbtn);
    GtkWidget *hcopy = gtk_button_new_with_label("Copy");   // the result (or the number typed) to the clipboard
    gtk_widget_set_tooltip_text(hcopy, "Copy the result");
    gtk_widget_set_focusable(hcopy, FALSE);
    gtk_widget_set_valign(hcopy, GTK_ALIGN_CENTER);
    g_signal_connect(hcopy, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer p) { copy_result(static_cast<Calc *>(p), GTK_WIDGET(b)); }), c);
    hb->pack_start(hcopy);
    GtkWidget *gap = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_hexpand(gap, TRUE);
    gtk_box_append(GTK_BOX(row), gap);
    if (GtkWidget *mini = taskbar::button(GTK_WINDOW(c->win), "Calculator", nullptr)) {
        gtk_widget_set_valign(mini, GTK_ALIGN_CENTER);
        gtk_box_append(GTK_BOX(row), mini);
    }
    GtkWidget *x = gtk_button_new_from_icon_name("window-close-symbolic");   // ✕ as in dlgframe::header
    for (const char *k : {"flat", "circular"}) gtk_widget_add_css_class(x, k);
    gtk_widget_set_focusable(x, FALSE);
    gtk_widget_set_tooltip_text(x, "Close (Esc)");
    gtk_widget_set_valign(x, GTK_ALIGN_CENTER);
    g_signal_connect_swapped(x, "clicked", G_CALLBACK(gtk_window_close), c->win);
    gtk_box_append(GTK_BOX(row), x);
    // minimised: the chip in the strip is a small calculator display with the number shown now
    g_object_set_data(G_OBJECT(c->win), "calc", c);
    g_object_set_data(G_OBJECT(c->win), "task-face", reinterpret_cast<gpointer>(+[](GtkWindow *w) -> GtkWidget * {
        auto *cc = static_cast<Calc *>(g_object_get_data(G_OBJECT(w), "calc"));
        if (!g_docked && g_dock_saver) g_dock_saver(true);           // docked now: the next one opens docked too
        g_docked = true;
        // the display over the side column, the keys two by two over each button of the grid below, "Calculator" (the
        // window again, an Undock arrow) beside the close key at the right
        // (placed on a GtkFixed by place_face, again whenever the columns move)
        GtkWidget *fx = gtk_fixed_new();
        gtk_widget_set_hexpand(fx, TRUE);
        GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);
        GtkWidget *back = gtk_button_new_from_icon_name("go-up-symbolic");   // Undock: the arrow of the docked player
        gtk_widget_add_css_class(back, "calc-chip-key");
        gtk_widget_set_focusable(back, FALSE);
        gtk_widget_set_tooltip_text(back, "Undock: the calculator in its own window");
        g_signal_connect(back, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) {
            taskbar::restore(GTK_WINDOW(static_cast<Calc *>(p)->win));
        }), cc);
        GtkWidget *lcd = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        for (const char *k : {"calc-display", "digital", "calc-chip"}) gtk_widget_add_css_class(lcd, k);
        gtk_widget_add_css_class(lcd, ("lcd-" + g_lcd).c_str());
        gtk_widget_set_hexpand(lcd, TRUE);
        GtkWidget *num = gtk_label_new("");
        gtk_widget_add_css_class(num, "calc-chip-num");
        gtk_label_set_xalign(GTK_LABEL(num), 1.0f);
        gtk_label_set_ellipsize(GTK_LABEL(num), PANGO_ELLIPSIZE_START);
        gtk_label_set_width_chars(GTK_LABEL(num), 1);
        gtk_widget_set_hexpand(num, TRUE);
        GtkWidget *nov = ghosted(num, "calc-chip-num");   // its 8s
        gtk_widget_set_hexpand(nov, TRUE);
        gtk_box_append(GTK_BOX(lcd), nov);
        // Copy: a small square key right before the display, as high as the digits
        GtkWidget *ccopy = gtk_button_new_from_icon_name("edit-copy-symbolic");
        for (const char *k : {"calc-chip-key", "calc-fn", "calc-mini-copy"}) gtk_widget_add_css_class(ccopy, k);
        if (GtkWidget *img = gtk_button_get_child(GTK_BUTTON(ccopy)); img && GTK_IS_IMAGE(img))
            gtk_image_set_pixel_size(GTK_IMAGE(img), 12);
        gtk_widget_set_valign(ccopy, GTK_ALIGN_FILL);   // as high as the keys, square (place_face sets its width)
        g_object_set_data(G_OBJECT(ccopy), "square", GINT_TO_POINTER(1));
        gtk_widget_set_focusable(ccopy, FALSE);
        gtk_widget_set_tooltip_text(ccopy, "Copy the number");
        g_signal_connect(ccopy, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer p) { copy_result(static_cast<Calc *>(p), GTK_WIDGET(b)); }), cc);
        gtk_box_append(GTK_BOX(head), ccopy);
        gtk_box_append(GTK_BOX(head), lcd);
        gtk_fixed_put(GTK_FIXED(fx), head, 0, 0);
        cc->chip_num = num;
        g_object_add_weak_pointer(G_OBJECT(num), reinterpret_cast<gpointer *>(&cc->chip_num));
        chip_show(cc);
        static const char *const ks[][3] = {{"C", "@C", "calc-clear"}, {"⌫", "@back", "calc-fn"},
            {"1", "1", "calc-num"}, {"2", "2", "calc-num"}, {"3", "3", "calc-num"}, {"4", "4", "calc-num"},
            {"5", "5", "calc-num"}, {"6", "6", "calc-num"}, {"7", "7", "calc-num"}, {"8", "8", "calc-num"},
            {"9", "9", "calc-num"}, {"0", "0", "calc-num"}, {".", ".", "calc-num"},
            {"+", "+", "calc-op"}, {"−", "-", "calc-op"}, {"×", "×", "calc-op"}, {"÷", "÷", "calc-op"},
            {"=", "@=", "calc-eq"}, {"✕", "@close", "calc-fn"}};
        for (const auto &k : ks) {
            GtkWidget *b = gtk_button_new_with_label(k[0]);
            if (!strcmp(k[0], "⌫")) gtk_button_set_icon_name(GTK_BUTTON(b), "edit-clear-symbolic");
            for (const char *cl : {"calc-chip-key", k[2]}) gtk_widget_add_css_class(b, cl);
            gtk_widget_set_focusable(b, FALSE);
            if (!strcmp(k[1], "@close")) gtk_widget_set_tooltip_text(b, "Close the calculator (it opens docked again)");
            g_object_set_data_full(G_OBJECT(b), "what", g_strdup(k[1]), g_free);
            g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer p) {
                auto *c = static_cast<Calc *>(p);
                const char *what = static_cast<const char *>(g_object_get_data(G_OBJECT(b), "what"));
                if (!strcmp(what, "@close")) { gtk_window_destroy(GTK_WINDOW(c->win)); return; }
                press(c, what);
                chip_show(c);
            }), cc);
            gtk_fixed_put(GTK_FIXED(fx), b, 0, 0);
        }
        gtk_fixed_put(GTK_FIXED(fx), back, 0, 0);               // the window again: last, beside the close key
        gtk_widget_add_tick_callback(fx, [](GtkWidget *f, GdkFrameClock *, gpointer) -> gboolean {
            place_face(f);
            return G_SOURCE_CONTINUE;
        }, nullptr, nullptr);
        // the keys keep their places of the last width: on a GtkFixed they would hold the window that wide (after the
        // window came back from the tray wider for a moment, its right part was cut off). In a scrolled window with an
        // external scrollbar the face asks for no width; place_face puts the keys over the columns again.
        GtkWidget *sw = gtk_scrolled_window_new();
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_EXTERNAL, GTK_POLICY_NEVER);
        gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sw), TRUE);
        gtk_widget_set_hexpand(sw, TRUE);
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), fx);
        return sw;
    }));
    // shown again from the strip: a window of its own from now on (the next one opens so too)
    g_signal_connect(c->win, "notify::visible", G_CALLBACK(+[](GObject *w, GParamSpec *, gpointer) {
        if (!gtk_widget_get_visible(GTK_WIDGET(w)) || !g_docked) return;
        g_docked = false;
        if (g_dock_saver) g_dock_saver(false);
    }), nullptr);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    for (auto set : {gtk_widget_set_margin_top, gtk_widget_set_margin_bottom, gtk_widget_set_margin_start, gtk_widget_set_margin_end})
        set(box, 12);

    GtkWidget *disp = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    GtkWidget *dov = c->disp = gtk_overlay_new();      // the display: its lines, Copy in its top left corner
    gtk_overlay_set_child(GTK_OVERLAY(dov), disp);
    gtk_widget_add_css_class(dov, "calc-display");
    if (g_digital) gtk_widget_add_css_class(dov, "digital");
    gtk_widget_add_css_class(dov, ("lcd-" + g_lcd).c_str());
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
    c->big = gtk_label_new("0");
    gtk_widget_add_css_class(c->big, "calc-big");
    gtk_label_set_xalign(GTK_LABEL(c->big), 1.0f);
    gtk_label_set_ellipsize(GTK_LABEL(c->big), PANGO_ELLIPSIZE_START);
    gtk_label_set_width_chars(GTK_LABEL(c->big), 1);
    gtk_label_set_max_width_chars(GTK_LABEL(c->big), 1);
    gtk_label_set_single_line_mode(GTK_LABEL(c->big), TRUE);
    gtk_label_set_selectable(GTK_LABEL(c->big), TRUE);
    gtk_widget_set_focusable(c->big, FALSE);        // the keys stay with the window (no cursor in it)
    gtk_box_append(GTK_BOX(disp), c->history);
    gtk_box_append(GTK_BOX(disp), ghosted(c->big, "calc-big"));
    gtk_box_append(GTK_BOX(disp), c->entry);        // hidden: what is typed (the keys go to it)
    gtk_box_append(GTK_BOX(box), dov);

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
    if (on_hyprland()) {
        // The head inside the window and no frame drawn by GTK (Hyprland draws its own corners and shadow): with GTK's
        // shadow the window opened 20 px bigger than it is, and Hyprland pulled it back to that size while dragged.
        gtk_window_set_decorated(GTK_WINDOW(c->win), FALSE);
        GtkWidget *all = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_box_append(GTK_BOX(all), hbw);
        gtk_box_append(GTK_BOX(all), box);
        gtk_window_set_child(GTK_WINDOW(c->win), all);
    } else {
        gtk_window_set_titlebar(GTK_WINDOW(c->win), hbw);
        gtk_window_set_child(GTK_WINDOW(c->win), box);
    }

    g_signal_connect(sci, "toggled", G_CALLBACK(+[](GtkToggleButton *t, gpointer p) {
        auto *c = static_cast<Calc *>(p);
        bool on = gtk_toggle_button_get_active(t);
        // Hyprland: the window grows / shrinks from its top left corner; it is moved back so that its centre stays
        // where it was: it widens and narrows to both sides alike (a program on Wayland cannot move itself; elsewhere
        // nothing happens)
        if (on_hyprland()) remember_centre(c);
        gtk_widget_set_visible(c->sci, on);
        gtk_widget_set_visible(c->degbtn, on);
        gtk_entry_grab_focus_without_selecting(GTK_ENTRY(c->entry));
        if (on_hyprland()) keep_centre(c);
    }), c);
    g_signal_connect(gtk_widget_get_first_child(c->degbtn), "toggled", G_CALLBACK(+[](GtkToggleButton *t, gpointer p) {
        auto *c = static_cast<Calc *>(p);
        c->deg = gtk_toggle_button_get_active(t);          // the DEG key (RAD is the other of the group)
        update_simple(c);
        gtk_entry_grab_focus_without_selecting(GTK_ENTRY(c->entry));
    }), c);
    g_signal_connect(c->entry, "changed", G_CALLBACK(+[](GtkEditable *, gpointer p) {
        auto *c = static_cast<Calc *>(p);
        if (!c->in_equals) c->result = false;
        update_simple(c);
    }), c);
    g_signal_connect(c->entry, "activate", G_CALLBACK(+[](GtkEntry *, gpointer p) { equals(static_cast<Calc *>(p)); }), c);
    GtkEventController *k = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(k, GTK_PHASE_CAPTURE);
    g_signal_connect(k, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint kv, guint, GdkModifierType st, gpointer p) -> gboolean {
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
        // simple display: the field is hidden, the keys go to it from here
        if (st & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SUPER_MASK)) return FALSE;
        if (kv == GDK_KEY_Return) { equals(c); return TRUE; }
        if (kv == GDK_KEY_BackSpace) { press(c, "@back"); return TRUE; }
        if (kv == GDK_KEY_Delete) { press(c, "@C"); return TRUE; }
        gunichar u = gdk_keyval_to_unicode(kv);
        if (u == '*') { press(c, "×"); return TRUE; }
        if (u == '/') { press(c, "÷"); return TRUE; }
        if (u == ',') { press(c, "."); return TRUE; }
        if (u && u < 128 && (std::isalnum(static_cast<int>(u)) || std::strchr(".+-%^()!", static_cast<int>(u)))) {
            press(c, std::string(1, static_cast<char>(u)));
            return TRUE;
        }
        return FALSE;
    }), c);
    gtk_widget_add_controller(c->win, k);
    g_signal_connect(c->win, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer p) {
        if (g_open_calc == p) g_open_calc = nullptr;
        delete static_cast<Calc *>(p);
    }), c);
    show_mode(c);
    if (g_docked && taskbar::available()) {        // docked last time: straight into the strip
        taskbar::minimise(GTK_WINDOW(c->win), "Calculator", nullptr);
        return;
    }
    gtk_window_present(GTK_WINDOW(c->win));
    gtk_entry_grab_focus_without_selecting(GTK_ENTRY(c->entry));
}

}  // namespace calc
