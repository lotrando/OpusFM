// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "batchrename.hh"
#include "dlgframe.hh"

#include <glib/gstdio.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace batchrename {

namespace {

struct Opts {
    std::string search, replace, mask, ext_mask;
    bool regex = false;
    int start = 1, step = 1, width = 1, case_mode = 0;      // 0 keep, 1 lower, 2 UPPER, 3 Capitalize Words
};

struct Dlg {
    GtkWidget *win = nullptr, *search = nullptr, *replace = nullptr, *regex = nullptr, *mask = nullptr, *ext = nullptr;
    GtkWidget *start = nullptr, *step = nullptr, *width = nullptr, *casemode = nullptr;
    GtkWidget *status = nullptr, *ok = nullptr;
    GtkTextBuffer *before = nullptr, *after = nullptr;
    std::string dir;
    std::vector<std::string> names, result;
    bool valid = false;
    std::function<void()> done;
};

std::string replace_all(const std::string &s, const std::string &from, const std::string &to) {
    if (from.empty()) return s;
    std::string out;
    size_t pos = 0;
    for (;;) {
        size_t f = s.find(from, pos);
        if (f == std::string::npos) { out += s.substr(pos); break; }
        out += s.substr(pos, f - pos) + to;
        pos = f + from.size();
    }
    return out;
}

std::string change_case(const std::string &s, int mode) {
    if (mode == 1) { gchar *r = g_utf8_strdown(s.c_str(), -1); std::string o = r; g_free(r); return o; }
    if (mode == 2) { gchar *r = g_utf8_strup(s.c_str(), -1); std::string o = r; g_free(r); return o; }
    if (mode != 3) return s;
    std::string out;
    bool start = true;
    for (const gchar *p = s.c_str(); *p; p = g_utf8_next_char(p)) {
        gunichar c = g_utf8_get_char(p);
        gunichar r = start ? g_unichar_toupper(c) : g_unichar_tolower(c);
        char buf[8] = {0};
        g_unichar_to_utf8(r, buf);
        out += buf;
        start = (c == ' ' || c == '_' || c == '-' || c == '.');
    }
    return out;
}

// ---- the mask (as in Total Commander's Multi-Rename Tool)

// The characters of `s` from `a` to `b` (0-based, b inclusive, clamped); UTF-8 aware.
std::string chars(const std::string &s, long a, long b) {
    long n = g_utf8_strlen(s.c_str(), -1);
    a = std::max(0L, a);
    b = std::min(n - 1, b);
    if (a > b) return "";
    const gchar *pa = g_utf8_offset_to_pointer(s.c_str(), a), *pb = g_utf8_offset_to_pointer(s.c_str(), b + 1);
    return std::string(pa, static_cast<size_t>(pb - pa));
}

// A part of a name by Total Commander's syntax after [N / [E: "" all, "3" the 3rd character, "2-5" 2nd to 5th,
// "3-" from the 3rd, "2,4" 4 characters from the 2nd, "-5-" the last 5, "1--4" up to the 4th from the end,
// "-8,3" 3 characters from the 8th from the end. Positions count from 1; a minus counts from the end.
// false: not such a spec (the placeholder stays as written).
bool part(const std::string &s, const std::string &spec, std::string &out) {
    long n = g_utf8_strlen(s.c_str(), -1);
    if (spec.empty()) { out = s; return true; }
    size_t i = 0;
    auto number = [&](long &v) {                        // [-]digits
        size_t b = i;
        bool neg = i < spec.size() && spec[i] == '-';
        if (neg) ++i;
        size_t d = i;
        while (i < spec.size() && g_ascii_isdigit(spec[i])) ++i;
        if (i == d) { i = b; return false; }
        v = std::strtol(spec.c_str() + d, nullptr, 10) * (neg ? -1 : 1);
        return true;
    };
    auto index = [&](long p) { return p > 0 ? p - 1 : n + p; };   // 1-based, or from the end
    long a = 0;
    if (!number(a) || a == 0) return false;
    if (i == spec.size()) { out = chars(s, index(a), index(a)); return true; }
    if (spec[i] == ',') {
        ++i;
        long cnt = 0;
        if (!number(cnt) || cnt < 0 || i != spec.size()) return false;
        out = chars(s, index(a), index(a) + cnt - 1);
        return true;
    }
    if (spec[i] != '-') return false;
    ++i;
    if (i == spec.size()) { out = chars(s, index(a), n - 1); return true; }   // "3-": to the end
    long b = 0;
    if (!number(b) || b == 0 || i != spec.size()) return false;
    out = chars(s, index(a), index(b));
    return true;
}

// The time of the last change of a file, as a field of the date (Y M D h m s).
std::string mtime_field(const std::string &path, char f) {
    GStatBuf st;
    if (g_stat(path.c_str(), &st) != 0) return "";
    GDateTime *dt = g_date_time_new_from_unix_local(st.st_mtime);
    if (!dt) return "";
    const char *fmt = f == 'Y' ? "%Y" : f == 'M' ? "%m" : f == 'D' ? "%d" : f == 'h' ? "%H" : f == 'm' ? "%M" : "%S";
    gchar *r = g_date_time_format(dt, fmt);
    std::string out = r ? r : "";
    g_free(r);
    g_date_time_unref(dt);
    return out;
}

// The mask filled for one file: [N…] [E…] [C…] [P] [G] [Y] [M] [D] [h] [m] [s]; the old {name} and {n} too.
// Anything else in brackets stays as it is written.
std::string fill_mask(const std::string &mask_in, const std::string &base, const std::string &ext, const Opts &o,
                      int index, const std::string &dir, const std::string &old) {
    std::string mask = replace_all(replace_all(mask_in, "{name}", "[N]"), "{n}", "[C]");
    std::string out;
    for (size_t i = 0; i < mask.size();) {
        if (mask[i] != '[') { out += mask[i++]; continue; }
        size_t e = mask.find(']', i);
        if (e == std::string::npos) { out += mask.substr(i); break; }
        std::string tag = mask.substr(i + 1, e - i - 1), got;
        bool ok = false;
        if (!tag.empty() && (tag[0] == 'N' || tag[0] == 'E')) {
            ok = part(tag[0] == 'N' ? base : ext, tag.substr(1), got);
        } else if (!tag.empty() && tag[0] == 'C') {    // [C] or [C10+5:3]: start, step, digits
            long start = o.start, step = o.step, width = o.width;
            const char *p = tag.c_str() + 1;
            char *q = nullptr;
            ok = true;
            if (g_ascii_isdigit(*p)) { start = std::strtol(p, &q, 10); p = q; }
            if (*p == '+') { step = std::strtol(p + 1, &q, 10); p = q; }
            if (*p == ':') { width = std::strtol(p + 1, &q, 10); p = q; }
            if (*p) ok = false;
            char num[32];
            std::snprintf(num, sizeof num, "%0*ld", static_cast<int>(std::clamp(width, 1L, 12L)), start + index * step);
            got = num;
        } else if (tag == "P" || tag == "G") {          // the folder of the file, the one above it
            gchar *d = tag == "P" ? g_path_get_basename(dir.c_str()) : nullptr;
            if (tag == "G") {
                gchar *up = g_path_get_dirname(dir.c_str());
                d = g_path_get_basename(up);
                g_free(up);
            }
            got = d ? d : "";
            g_free(d);
            ok = true;
        } else if (tag.size() == 1 && std::strchr("YMDhms", tag[0])) {
            gchar *full = g_build_filename(dir.c_str(), old.c_str(), nullptr);
            got = mtime_field(full, tag[0]);
            g_free(full);
            ok = true;
        }
        out += ok ? got : mask.substr(i, e - i + 1);
        i = e + 1;
    }
    return out;
}

// "IMG_*_" (* = any characters, ? = one character) as a regular expression; the rest literally.
std::string wildcard_regex(const std::string &w) {
    std::string re;
    std::string lit;
    auto flush = [&] {
        if (lit.empty()) return;
        gchar *e = g_regex_escape_string(lit.c_str(), -1);
        re += e;
        g_free(e);
        lit.clear();
    };
    for (char c : w) {
        if (c == '*') { flush(); re += ".*?"; }
        else if (c == '?') { flush(); re += "."; }
        else lit += c;
    }
    flush();
    return re;
}

// The new name of `old` (the `index`-th file); *err is set for an invalid regular expression.
// The order of Total Commander: the masks, then search and replace, then the letter case.
std::string compute(const Opts &o, const std::string &old, int index, const std::string &dir, std::string *err) {
    size_t dot = old.rfind('.');
    bool has_ext = dot != std::string::npos && dot > 0 && dot + 1 < old.size();
    if (has_ext && dot >= 5 && old.compare(dot - 4, 4, ".tar") == 0) dot -= 4;   // archive.tar.gz: the extension tar.gz
    std::string base = has_ext ? old.substr(0, dot) : old;
    std::string ext = has_ext ? old.substr(dot + 1) : "";
    std::string nb = o.mask.empty() ? base : fill_mask(o.mask, base, ext, o, index, dir, old);
    std::string ne = o.ext_mask.empty() ? ext : fill_mask(o.ext_mask, base, ext, o, index, dir, old);
    std::string s = ne.empty() ? nb : nb + "." + ne;
    if (!o.search.empty()) {
        bool wild = !o.regex && o.search.find_first_of("*?") != std::string::npos;
        if (o.regex || wild) {
            std::string pat = wild ? wildcard_regex(o.search) : o.search;
            std::string rep = o.replace;
            if (wild) rep = replace_all(rep, "\\", "\\\\");   // the replacement literally (no \1 then)
            GError *e = nullptr;
            GRegex *re = g_regex_new(pat.c_str(), G_REGEX_DEFAULT, G_REGEX_MATCH_DEFAULT, &e);
            if (!re) {
                *err = e ? e->message : "bad regular expression";
                if (e) g_error_free(e);
                return old;
            }
            gchar *r = g_regex_replace(re, s.c_str(), -1, 0, rep.c_str(), G_REGEX_MATCH_DEFAULT, &e);
            g_regex_unref(re);
            if (r) { s = r; g_free(r); }
            else { *err = e ? e->message : "replacement failed"; if (e) g_error_free(e); return old; }
        } else {
            s = replace_all(s, o.search, o.replace);
        }
    }
    // the letter case of the name (the extension as it came)
    // (only when the name still ends with it: search and replace may have changed the extension too)
    std::string tail = "." + ne;
    if (!ne.empty() && s.size() > tail.size() && s.compare(s.size() - tail.size(), tail.size(), tail) == 0) {
        size_t d2 = s.size() - tail.size();
        return change_case(s.substr(0, d2), o.case_mode) + s.substr(d2);
    }
    return change_case(s, o.case_mode);
}

Opts read_opts(Dlg *d) {
    Opts o;
    o.search = gtk_editable_get_text(GTK_EDITABLE(d->search));
    o.replace = gtk_editable_get_text(GTK_EDITABLE(d->replace));
    o.mask = gtk_editable_get_text(GTK_EDITABLE(d->mask));
    o.ext_mask = gtk_editable_get_text(GTK_EDITABLE(d->ext));
    o.regex = gtk_check_button_get_active(GTK_CHECK_BUTTON(d->regex));
    o.start = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(d->start));
    o.step = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(d->step));
    o.width = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(d->width));
    o.case_mode = static_cast<int>(gtk_drop_down_get_selected(GTK_DROP_DOWN(d->casemode)));
    return o;
}

GtkTextTag *tag_of(GtkTextBuffer *b, const char *name, const char *prop, const char *value) {
    GtkTextTagTable *t = gtk_text_buffer_get_tag_table(b);
    if (GtkTextTag *x = gtk_text_tag_table_lookup(t, name)) return x;
    return gtk_text_buffer_create_tag(b, name, prop, value, nullptr);
}

void append(GtkTextBuffer *b, const std::string &text, const char *tag) {
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(b, &end);
    if (tag) gtk_text_buffer_insert_with_tags_by_name(b, &end, text.c_str(), -1, tag, nullptr);
    else gtk_text_buffer_insert(b, &end, text.c_str(), -1);
}

// The two columns: the names before, and after (unchanged ones dim, problems red with the reason).
void update(Dlg *d) {
    Opts o = read_opts(d);
    std::string err;
    d->result.clear();
    std::set<std::string> old_names(d->names.begin(), d->names.end()), used;
    int changed = 0, problems = 0;
    gtk_text_buffer_set_text(d->before, "", 0);
    gtk_text_buffer_set_text(d->after, "", 0);
    tag_of(d->after, "same", "foreground", "#8a8a89");
    tag_of(d->after, "bad", "foreground", "#f66151");
    tag_of(d->after, "new", "foreground", "#8ff0a4");
    for (size_t i = 0; i < d->names.size(); ++i) {
        std::string n = compute(o, d->names[i], static_cast<int>(i), d->dir, &err);
        d->result.push_back(n);
        std::string mark;
        if (n.empty() || n == "." || n == ".." || n.find('/') != std::string::npos) mark = "invalid name";
        else if (used.count(n)) mark = "duplicate";
        else if (n != d->names[i]) {
            gchar *full = g_build_filename(d->dir.c_str(), n.c_str(), nullptr);
            if (g_file_test(full, G_FILE_TEST_EXISTS) && !old_names.count(n)) mark = "already exists";
            g_free(full);
        }
        used.insert(n);
        if (!mark.empty()) ++problems;
        if (n != d->names[i]) ++changed;
        append(d->before, d->names[i] + "\n", nullptr);
        if (!mark.empty()) append(d->after, n + "   [" + mark + "]\n", "bad");
        else append(d->after, n + "\n", n == d->names[i] ? "same" : "new");
    }
    d->valid = err.empty() && problems == 0 && changed > 0;
    std::string st = !err.empty() ? "Regular expression: " + err
                   : problems ? std::to_string(problems) + " name(s) cannot be used"
                   : changed ? std::to_string(changed) + " of " + std::to_string(d->names.size()) + " file(s) will be renamed"
                             : "Nothing to rename";
    gtk_label_set_text(GTK_LABEL(d->status), st.c_str());
    gtk_widget_set_sensitive(d->ok, d->valid);
}

void on_changed(GtkWidget *, gpointer p) { update(static_cast<Dlg *>(p)); }
void on_dropdown(GObject *, GParamSpec *, gpointer p) { update(static_cast<Dlg *>(p)); }

void on_rename(GtkWidget *, gpointer p) {
    auto *d = static_cast<Dlg *>(p);
    if (!d->valid) return;
    // Two steps (old -> temporary -> new) so that swapped or shifted names do not collide.
    std::vector<std::string> temp(d->names.size());
    std::string error;
    for (size_t i = 0; i < d->names.size() && error.empty(); ++i) {
        if (d->result[i] == d->names[i]) continue;
        temp[i] = ".opusfm-rename-" + std::to_string(i) + "-" + std::to_string(g_get_monotonic_time());
        gchar *from = g_build_filename(d->dir.c_str(), d->names[i].c_str(), nullptr);
        gchar *to = g_build_filename(d->dir.c_str(), temp[i].c_str(), nullptr);
        GFile *a = g_file_new_for_path(from), *b = g_file_new_for_path(to);
        GError *e = nullptr;
        if (!g_file_move(a, b, G_FILE_COPY_NONE, nullptr, nullptr, nullptr, &e)) {
            error = d->names[i] + ": " + (e ? e->message : "cannot rename");
            temp[i].clear();
        }
        if (e) g_error_free(e);
        g_object_unref(a);
        g_object_unref(b);
        g_free(from);
        g_free(to);
    }
    for (size_t i = 0; i < d->names.size(); ++i) {
        if (temp[i].empty()) continue;
        gchar *from = g_build_filename(d->dir.c_str(), temp[i].c_str(), nullptr);
        // After an error the files already moved to a temporary name go back to their old name.
        gchar *to = g_build_filename(d->dir.c_str(), (error.empty() ? d->result[i] : d->names[i]).c_str(), nullptr);
        GFile *a = g_file_new_for_path(from), *b = g_file_new_for_path(to);
        GError *e = nullptr;
        if (!g_file_move(a, b, G_FILE_COPY_NONE, nullptr, nullptr, nullptr, &e) && error.empty())
            error = d->result[i] + ": " + (e ? e->message : "cannot rename");
        if (e) g_error_free(e);
        g_object_unref(a);
        g_object_unref(b);
        g_free(from);
        g_free(to);
    }
    auto done = d->done;
    if (!error.empty()) {
        gtk_label_set_text(GTK_LABEL(d->status), ("Error: " + error).c_str());
        if (done) done();
        return;                                         // the dialog stays open to show the error
    }
    gtk_window_destroy(GTK_WINDOW(d->win));
    if (done) done();
}

void on_cancel(GtkWidget *, gpointer p) { gtk_window_destroy(GTK_WINDOW(static_cast<Dlg *>(p)->win)); }

gboolean on_key(GtkEventControllerKey *, guint kv, guint, GdkModifierType, gpointer p) {
    if (kv != GDK_KEY_Escape) return FALSE;
    gtk_window_destroy(GTK_WINDOW(static_cast<Dlg *>(p)->win));
    return TRUE;
}

void on_destroy(GtkWidget *, gpointer p) { delete static_cast<Dlg *>(p); }

GtkWidget *entry_with(Dlg *d, const char *text) {
    GtkWidget *e = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(e), text);
    gtk_widget_set_hexpand(e, TRUE);
    g_signal_connect(e, "changed", G_CALLBACK(on_changed), d);
    return e;
}

GtkWidget *spin_with(Dlg *d, double min, double max, double value) {
    GtkWidget *s = gtk_spin_button_new_with_range(min, max, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(s), value);
    g_signal_connect(s, "value-changed", G_CALLBACK(on_changed), d);
    return s;
}

// The marks of the mask with what they do (the "?" button); a click puts one into the mask.
struct Mark { const char *tag, *what; };
const Mark kMarks[] = {
    {"[N]", "the name (without the extension)"},
    {"[N5-]", "the name from its 5th character (4 removed from the left)"},
    {"[N1--4]", "the name up to its 4th character from the end (3 removed from the right)"},
    {"[N5,8]", "8 characters from the 5th (a piece from the middle)"},
    {"[N2-5]", "the 2nd to the 5th character"},
    {"[N-7-]", "the last 7 characters"},
    {"[N1]", "the 1st character"},
    {"[E]", "the extension (in the extension field: [E] keeps it)"},
    {"[C]", "the counter (start, step and digits below)"},
    {"[C1+1:2]", "a counter of its own: from 1, step 1, 2 digits (01, 02 …)"},
    {"[P]", "the name of the folder of the file"},
    {"[G]", "the name of the folder above it"},
    {"[Y]-[M]-[D]", "the date of the last change (year, month, day)"},
    {"[h].[m].[s]", "the time of the last change (hours, minutes, seconds)"},
};

GtkWidget *marks_button(Dlg *d) {
    GtkWidget *b = gtk_menu_button_new();
    gtk_menu_button_set_label(GTK_MENU_BUTTON(b), "?");
    gtk_widget_set_tooltip_text(b, "The marks of the mask (click one to put it in)");
    GtkWidget *pop = gtk_popover_new();
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 2);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
    for (auto set : {gtk_widget_set_margin_top, gtk_widget_set_margin_bottom, gtk_widget_set_margin_start,
                     gtk_widget_set_margin_end})
        set(grid, 6);
    int r = 0;
    for (const Mark &m : kMarks) {
        GtkWidget *t = gtk_button_new_with_label(m.tag);
        gtk_widget_add_css_class(t, "flat");
        gtk_widget_add_css_class(t, "monospace");
        g_object_set_data(G_OBJECT(t), "tag", const_cast<char *>(m.tag));
        g_signal_connect(t, "clicked", G_CALLBACK(+[](GtkButton *btn, gpointer p) {
            auto *d = static_cast<Dlg *>(p);
            auto *tag = static_cast<const char *>(g_object_get_data(G_OBJECT(btn), "tag"));
            int pos = gtk_editable_get_position(GTK_EDITABLE(d->mask));
            gtk_editable_insert_text(GTK_EDITABLE(d->mask), tag, -1, &pos);
            gtk_editable_set_position(GTK_EDITABLE(d->mask), pos);
            if (GtkWidget *po = gtk_widget_get_ancestor(GTK_WIDGET(btn), GTK_TYPE_POPOVER)) gtk_popover_popdown(GTK_POPOVER(po));
            gtk_widget_grab_focus(d->mask);
        }), d);
        GtkWidget *w = gtk_label_new(m.what);
        gtk_label_set_xalign(GTK_LABEL(w), 0.0f);
        gtk_grid_attach(GTK_GRID(grid), t, 0, r, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), w, 1, r, 1, 1);
        ++r;
    }
    GtkWidget *note = gtk_label_new("Positions count from 1; a minus counts from the end. Search for: * = any characters, "
                                    "? = one character (or a regular expression).");
    gtk_label_set_xalign(GTK_LABEL(note), 0.0f);
    gtk_widget_add_css_class(note, "dim-label");
    gtk_widget_set_margin_top(note, 6);
    gtk_grid_attach(GTK_GRID(grid), note, 0, r, 2, 1);
    gtk_popover_set_child(GTK_POPOVER(pop), grid);
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(b), pop);
    return b;
}

// One column of the preview: a title over a text that does not scroll by itself (both scroll together).
GtkWidget *column(const char *title, GtkTextBuffer **buf) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    GtkWidget *t = gtk_label_new(title);
    gtk_label_set_xalign(GTK_LABEL(t), 0.0f);
    gtk_widget_add_css_class(t, "heading");
    GtkWidget *v = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(v), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(v), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(v), TRUE);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(v), 6);
    gtk_widget_set_hexpand(v, TRUE);
    gtk_widget_set_vexpand(v, TRUE);
    *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(v));
    gtk_box_append(GTK_BOX(box), t);
    gtk_box_append(GTK_BOX(box), v);
    gtk_widget_set_hexpand(box, TRUE);
    return box;
}

}  // namespace

void open(GtkWindow *parent, const std::string &dir, const std::vector<std::string> &names, std::function<void()> done) {
    if (names.empty()) return;
    auto *d = new Dlg;
    d->dir = dir;
    d->names = names;
    d->done = std::move(done);

    d->win = gtk_window_new();
    dlgframe::header(GTK_WINDOW(d->win), "Batch rename");
    gtk_window_set_modal(GTK_WINDOW(d->win), TRUE);
    if (parent) gtk_window_set_transient_for(GTK_WINDOW(d->win), parent);
    gtk_window_set_default_size(GTK_WINDOW(d->win), 1100, 720);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    auto caption = [&](const char *t, int row) {
        GtkWidget *l = gtk_label_new(t);
        gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
        gtk_grid_attach(GTK_GRID(grid), l, 0, row, 1, 1);
    };
    d->mask = entry_with(d, "[N]");
    gtk_widget_set_tooltip_text(d->mask, "[N] the name, [N5-] from its 5th character, [N1--4] without the last 3, "
                                         "[C] the counter, [P] the folder … (the ? button lists them all)");
    d->ext = entry_with(d, "[E]");
    gtk_widget_set_tooltip_text(d->ext, "[E] keeps the extension; e.g. jpg makes every file .jpg, empty: no extension");
    d->search = entry_with(d, "");
    gtk_widget_set_tooltip_text(d->search, "Plain text, or with * (any characters) and ? (one character): IMG_*_");
    d->replace = entry_with(d, "");
    d->regex = gtk_check_button_new_with_label("Regular expression (the replacement may use \\1, \\2 …)");
    g_signal_connect(d->regex, "toggled", G_CALLBACK(on_changed), d);
    d->start = spin_with(d, 0, 999999, 1);
    d->step = spin_with(d, 1, 9999, 1);
    d->width = spin_with(d, 1, 10, 1);
    static const char *const cases[] = {"Keep", "lower case", "UPPER CASE", "Capitalize Words", nullptr};
    d->casemode = gtk_drop_down_new_from_strings(cases);
    g_signal_connect(d->casemode, "notify::selected", G_CALLBACK(on_dropdown), d);

    GtkWidget *mrow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);   // the mask and its "?" list
    gtk_box_append(GTK_BOX(mrow), d->mask);
    gtk_box_append(GTK_BOX(mrow), marks_button(d));
    caption("Name mask", 0);         gtk_grid_attach(GTK_GRID(grid), mrow, 1, 0, 3, 1);
    caption("Extension", 1);         gtk_grid_attach(GTK_GRID(grid), d->ext, 1, 1, 3, 1);
    caption("Search for", 2);        gtk_grid_attach(GTK_GRID(grid), d->search, 1, 2, 3, 1);
    caption("Replace with", 3);      gtk_grid_attach(GTK_GRID(grid), d->replace, 1, 3, 3, 1);
    gtk_grid_attach(GTK_GRID(grid), d->regex, 1, 4, 3, 1);
    caption("Counter: start", 5);    gtk_grid_attach(GTK_GRID(grid), d->start, 1, 5, 1, 1);
    GtkWidget *step_label = gtk_label_new("step");
    gtk_label_set_xalign(GTK_LABEL(step_label), 1.0f);
    gtk_grid_attach(GTK_GRID(grid), step_label, 2, 5, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), d->step, 3, 5, 1, 1);
    caption("Digits", 6);            gtk_grid_attach(GTK_GRID(grid), d->width, 1, 6, 1, 1);
    caption("Letters", 7);           gtk_grid_attach(GTK_GRID(grid), d->casemode, 1, 7, 3, 1);

    // the preview: before | after, side by side, scrolled together
    GtkWidget *cols = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_box_set_homogeneous(GTK_BOX(cols), TRUE);
    gtk_box_append(GTK_BOX(cols), column("Before", &d->before));
    gtk_box_append(GTK_BOX(cols), gtk_separator_new(GTK_ORIENTATION_VERTICAL));
    gtk_box_append(GTK_BOX(cols), column("After", &d->after));
    gtk_box_set_homogeneous(GTK_BOX(cols), FALSE);
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), cols);
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_widget_set_size_request(scroll, -1, 260);

    d->status = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(d->status), 0.0f);
    GtkWidget *row = dlgframe::button_row();
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    d->ok = gtk_button_new_with_label("Rename");
    gtk_widget_add_css_class(d->ok, "suggested-action");
    gtk_box_append(GTK_BOX(row), cancel);
    gtk_box_append(GTK_BOX(row), d->ok);

    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 6);
    gtk_widget_set_margin_start(box, 14);
    gtk_widget_set_margin_end(box, 14);
    gtk_widget_set_vexpand(box, TRUE);
    gtk_box_append(GTK_BOX(box), grid);
    gtk_box_append(GTK_BOX(box), scroll);
    gtk_box_append(GTK_BOX(box), d->status);
    gtk_box_append(GTK_BOX(outer), box);
    gtk_box_append(GTK_BOX(outer), row);
    gtk_window_set_child(GTK_WINDOW(d->win), outer);

    g_signal_connect(cancel, "clicked", G_CALLBACK(on_cancel), d);
    g_signal_connect(d->ok, "clicked", G_CALLBACK(on_rename), d);
    GtkEventController *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_key), d);
    gtk_widget_add_controller(d->win, keys);
    g_signal_connect(d->win, "destroy", G_CALLBACK(on_destroy), d);

    update(d);
    gtk_window_present(GTK_WINDOW(d->win));
    gtk_widget_grab_focus(d->mask);
    gtk_editable_select_region(GTK_EDITABLE(d->mask), 0, -1);
}

}  // namespace batchrename
