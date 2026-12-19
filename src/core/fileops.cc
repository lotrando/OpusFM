// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "fileops.hh"
#include "undo.hh"
#include "stripes.hh"
#include "sizefmt.hh"
#include "filepanel.hh"
#include <cmath>
#include <cstring>
#include <utility>
#include "dlgframe.hh"
#include "taskbar.hh"

#include <algorithm>
#include <vector>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>

namespace fileops {
namespace {

std::function<void()> g_dialog_closed;

void after_dialog() {
    if (!g_dialog_closed) return;
    g_idle_add_once([](gpointer) { if (g_dialog_closed) g_dialog_closed(); }, nullptr);
}

// ---------------------------------------------------------------------------
// Small dialog helpers (main thread only)
// ---------------------------------------------------------------------------

// A confirmation / question dialog of our own (looks the same for delete, copy and "file exists"): an icon with the
// heading, the details in a scrollable card, and a row of buttons. Esc = the cancel button, Enter = the default one.
struct ChooseCtx {
    GtkWidget *win = nullptr;
    std::function<void(int)> cb;
    int cancel_idx = -1;
    bool done = false;
    bool hook = true;            // run the "dialog closed" hook (refocus of the main window) afterwards
};

void choose_finish(ChooseCtx *c, int idx) {
    if (c->done) return;
    c->done = true;
    auto cb = std::move(c->cb);
    bool hook = c->hook;
    gtk_window_destroy(GTK_WINDOW(c->win));          // frees c
    if (cb) cb(idx);
    if (hook) after_dialog();
}

// `wtitle` is the short text in the title bar (e.g. "Copy"); `title` is the question shown in the dialog. With an
// empty `wtitle` the title bar shows `title` and the question is not repeated in the dialog.
void choose(GtkWindow *parent, const std::string &title, const std::string &detail,
            const std::vector<std::string> &buttons, int cancel_idx, int default_idx,
            std::function<void(int)> cb, const std::string &wtitle = "", bool hook = true,
            GtkWidget *extra = nullptr, bool danger = false, const char *icon = nullptr, const char *kind = nullptr,
            bool mono = false) {
    static bool css_done = false;
    if (!css_done) {
        css_done = true;
        GtkCssProvider *cp = gtk_css_provider_new();
        gtk_css_provider_load_from_string(cp,
            ".choose-detail { background: alpha(currentColor, 0.07); border-radius: 6px; padding: 8px 10px; }"
            ".choose-detail.mono, .choose-detail .mono { font-family: \"JetBrains Mono\", monospace; }"   /* main.cc: the editor's font when set */          /* the output of a program (git …) */
            ".choose-title { font-weight: bold; }"
            ".choose-heading { font-weight: bold; font-size: 1.15em; }"
            /* the icon of the kind: a round badge in its colour */
            ".choose-icon.error { color: shade(@error_color, 1.5); }"
            ".choose-icon.warning { color: @warning_color; }"
            ".choose-icon.success { color: @success_color; }"
            ".choose-icon.info, .choose-icon.question { color: @accent_bg_color; }");
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(cp);
    }
    auto *c = new ChooseCtx;
    c->cb = std::move(cb);
    c->cancel_idx = cancel_idx;
    c->hook = hook;
    c->win = gtk_window_new();
    bool own_head = !wtitle.empty();
    dlgframe::header(GTK_WINDOW(c->win), own_head ? wtitle.c_str() : title.c_str());
    if (parent) gtk_window_set_transient_for(GTK_WINDOW(c->win), parent);
    gtk_window_set_modal(GTK_WINDOW(c->win), TRUE);
    gtk_window_set_resizable(GTK_WINDOW(c->win), FALSE);
    // wide enough for a file name and an error on one or two lines (long texts get more room)
    int w = buttons.size() > 3 ? 720 : 620;
    if (detail.size() > 160 || title.size() > 120) w = 780;
    gtk_window_set_default_size(GTK_WINDOW(c->win), w, -1);
    g_object_set_data_full(G_OBJECT(c->win), "ctx", c, [](gpointer p) { delete static_cast<ChooseCtx *>(p); });

    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 6);
    gtk_widget_set_margin_start(box, 14);
    gtk_widget_set_margin_end(box, 14);

    GtkWidget *top = box;

    // The question, when the title bar shows something else (or when there is nothing else to show).
    if (own_head || detail.empty()) {
        GtkWidget *tl = gtk_label_new(title.c_str());
        gtk_widget_add_css_class(tl, kind ? "choose-heading" : "choose-title");
        if (danger) gtk_widget_add_css_class(tl, "error");           // Delete: the question in red
        gtk_label_set_xalign(GTK_LABEL(tl), 0);
        gtk_label_set_wrap(GTK_LABEL(tl), TRUE);
        gtk_box_append(GTK_BOX(box), tl);
    }

    if (extra) {
        gtk_box_append(GTK_BOX(box), extra);                         // own content (the table of the Copy / Delete … dialogs)
    } else if (!detail.empty()) {
        std::string d = detail;
        while (!d.empty() && d.back() == '\n') d.pop_back();
        if (mono) {                                      // git indents some lines: all start at the same edge
            std::string o;
            bool start = true;
            for (char ch : d) {
                if (start && (ch == ' ' || ch == '\t')) continue;
                start = ch == '\n';
                o += ch;
            }
            d = o;
        }
        GtkWidget *dl = gtk_label_new(d.c_str());
        gtk_label_set_xalign(GTK_LABEL(dl), 0);
        gtk_label_set_wrap(GTK_LABEL(dl), TRUE);
        gtk_label_set_wrap_mode(GTK_LABEL(dl), PANGO_WRAP_WORD_CHAR);
        gtk_label_set_selectable(GTK_LABEL(dl), FALSE);        // a selectable label shows its whole text selected (blue) when it gets the focus
        if (mono) gtk_widget_add_css_class(dl, "mono");
        // the grey card: the text, with a message the sign of its kind at its start (a round badge: × ! ✓ i)
        GtkWidget *card = dl;
        if (icon) {
            card = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
            GtkWidget *badge = gtk_image_new_from_icon_name(icon);   // Tabler: circle-x, alert-circle …
            gtk_image_set_pixel_size(GTK_IMAGE(badge), 30);
            gtk_widget_add_css_class(badge, "choose-icon");
            if (kind) gtk_widget_add_css_class(badge, kind);
            gtk_widget_set_valign(badge, GTK_ALIGN_CENTER);
            gtk_widget_set_hexpand(dl, TRUE);
            gtk_box_append(GTK_BOX(card), badge);
            gtk_box_append(GTK_BOX(card), dl);
        }
        gtk_widget_add_css_class(card, "choose-detail");
        GtkWidget *sw = gtk_scrolled_window_new();
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
        gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sw), TRUE);
        gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(sw), 260);
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), card);
        gtk_box_append(GTK_BOX(box), sw);
    }
    gtk_box_append(GTK_BOX(outer), top);

    // Buttons at the bottom right: the cancel button first, the others in their order.
    GtkWidget *row = dlgframe::button_row();
    GtkWidget *def = nullptr;
    std::vector<size_t> order;
    if (cancel_idx >= 0 && static_cast<size_t>(cancel_idx) < buttons.size()) order.push_back(static_cast<size_t>(cancel_idx));
    for (size_t i = 0; i < buttons.size(); ++i) if (static_cast<int>(i) != cancel_idx) order.push_back(i);
    for (size_t i : order) {
        GtkWidget *b = gtk_button_new_with_label(buttons[i].c_str());
        g_object_set_data(G_OBJECT(b), "idx", GINT_TO_POINTER(static_cast<int>(i)));
        const std::string &l = buttons[i];
        if (l == "Delete" || l == "Overwrite" || l == "Overwrite all") gtk_widget_add_css_class(b, "destructive-action");
        else if (static_cast<int>(i) == default_idx && static_cast<int>(i) != cancel_idx) gtk_widget_add_css_class(b, "suggested-action");
        g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton *btn, gpointer p) {
            choose_finish(static_cast<ChooseCtx *>(p), GPOINTER_TO_INT(g_object_get_data(G_OBJECT(btn), "idx")));
        }), c);
        if (static_cast<int>(i) == default_idx) def = b;
        gtk_box_append(GTK_BOX(row), b);
    }
    gtk_box_append(GTK_BOX(outer), row);
    gtk_window_set_child(GTK_WINDOW(c->win), outer);
    if (def) { gtk_window_set_default_widget(GTK_WINDOW(c->win), def); gtk_widget_grab_focus(def); }

    GtkEventController *k = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(k, GTK_PHASE_CAPTURE);
    g_signal_connect(k, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint kv, guint, GdkModifierType, gpointer p) -> gboolean {
        if (kv != GDK_KEY_Escape) return FALSE;
        auto *cc = static_cast<ChooseCtx *>(p);
        choose_finish(cc, cc->cancel_idx);
        return TRUE;
    }), c);
    gtk_widget_add_controller(c->win, k);
    g_signal_connect(c->win, "close-request", G_CALLBACK(+[](GtkWindow *, gpointer p) -> gboolean {
        auto *cc = static_cast<ChooseCtx *>(p);
        choose_finish(cc, cc->cancel_idx);
        return TRUE;
    }), c);
    gtk_window_present(GTK_WINDOW(c->win));
}

struct TextDialog {
    std::shared_ptr<NameOps> ops;        // several files in a row: the letters buttons that are on (null = one file)
    std::string base, made;              // the name before / after them
    GtkWidget *win = nullptr;
    GtkWidget *entry = nullptr;
    std::function<void(const std::string &)> cb;
    bool allow_empty = false;            // an empty answer is an answer too (e.g. "remove the comment")
    std::string hkey;                    // the history of this question ("" = none)
    std::vector<std::string> hist;       // its earlier answers, newest first
    int hpos = -1;                       // ↑ / ↓: where in hist (-1 = what was typed)
};

// ---- earlier answers of a question (~/.local/share/opusfm/answers.ini, the last 8 of each)

constexpr int kHistMax = 8;

std::string hist_file() {
    gchar *d = g_build_filename(g_get_user_data_dir(), "opusfm", nullptr);
    g_mkdir_with_parents(d, 0700);
    gchar *f = g_build_filename(d, "answers.ini", nullptr);
    std::string s = f;
    g_free(d);
    g_free(f);
    return s;
}

std::string hist_id(const std::string &key) {
    gchar *h = g_compute_checksum_for_string(G_CHECKSUM_SHA1, key.c_str(), -1);
    std::string s = h;
    g_free(h);
    return s;
}

std::vector<std::string> hist_load(const std::string &key) {
    std::vector<std::string> out;
    GKeyFile *kf = g_key_file_new();
    if (g_key_file_load_from_file(kf, hist_file().c_str(), G_KEY_FILE_NONE, nullptr)) {
        gsize n = 0;
        gchar **v = g_key_file_get_string_list(kf, "answers", hist_id(key).c_str(), &n, nullptr);
        for (gsize i = 0; v && i < n; ++i) out.push_back(v[i]);
        g_strfreev(v);
    }
    g_key_file_free(kf);
    return out;
}

void hist_save(const std::string &key, const std::string &answer) {
    std::vector<std::string> h = hist_load(key);
    h.erase(std::remove(h.begin(), h.end(), answer), h.end());
    h.insert(h.begin(), answer);
    if (h.size() > static_cast<size_t>(kHistMax)) h.resize(kHistMax);
    GKeyFile *kf = g_key_file_new();
    std::string file = hist_file();
    g_key_file_load_from_file(kf, file.c_str(), G_KEY_FILE_NONE, nullptr);
    std::vector<const gchar *> v;
    for (const auto &s : h) v.push_back(s.c_str());
    g_key_file_set_string_list(kf, "answers", hist_id(key).c_str(), v.data(), v.size());
    g_key_file_save_to_file(kf, file.c_str(), nullptr);
    g_key_file_free(kf);
}

// Where the extension of a file name starts (in characters, at its dot), or -1: "photo.jpg" → 5; a double one of an
// archive whole ("backup.tar.gz" → 6, not 10); none for ".bashrc" (a hidden name, not an extension) or "README".
int ext_start(const std::string &name) {
    size_t dot = name.rfind('.');
    if (dot == std::string::npos || dot == 0 || dot + 1 == name.size()) return -1;
    if (dot >= 5 && name.compare(dot - 4, 4, ".tar") == 0) dot -= 4;   // .tar.gz, .tar.xz, .tar.zst, .tar.bz2 …
    return static_cast<int>(g_utf8_strlen(name.c_str(), static_cast<gssize>(dot)));
}

// abc / ABC / Abc / a_b / _ ↔ - / Clean of the rename dialog (mode 1 … 6) on one part of a name
std::string change_letters(const std::string &part, int mode) {
    std::string out;
    if (mode == 1 || mode == 2) {
        gchar *r = mode == 1 ? g_utf8_strdown(part.c_str(), -1) : g_utf8_strup(part.c_str(), -1);
        out = r;
        g_free(r);
    } else if (mode == 4) {                  // spaces -> underscores
        out = part;
        for (char &ch : out)
            if (ch == ' ') ch = '_';
    } else if (mode == 5) {                  // underscores <-> dashes (each click swaps them)
        out = part;
        for (char &ch : out)
            ch = ch == '_' ? '-' : ch == '-' ? '_' : ch;
    } else if (mode == 6) {                  // Clean: no diacritics, no odd characters, no doubled separators
        gchar *ascii = g_str_to_ascii(part.c_str(), "C");        // č -> c, ü -> u, ß -> ss
        std::string kept;
        for (const char *q = ascii; *q; ++q) {
            char ch = *q;
            if (g_ascii_isalnum(ch) || std::strchr(" ._-()[]+,", ch)) kept += ch;
            else if (ch == '&') kept += "and";
            else if (!kept.empty() && kept.back() != ' ') kept += ' ';    // an odd character: a space
        }
        g_free(ascii);
        for (char ch : kept) {               // doubled spaces / underscores / dots / dashes: one
            if (!out.empty() && ch == out.back() && std::strchr(" _.-", ch)) continue;
            out += ch;
        }
        size_t b0 = out.find_first_not_of(" _"), e0 = out.find_last_not_of(" _");
        out = b0 == std::string::npos ? std::string() : out.substr(b0, e0 - b0 + 1);
        if (out.empty()) out = part;         // nothing would be left: keep it
    } else {                                 // Capitalize Words
        bool start = true;
        for (const gchar *q = part.c_str(); *q; q = g_utf8_next_char(q)) {
            gunichar ch = g_utf8_get_char(q);
            char u[8] = {0};
            g_unichar_to_utf8(start ? g_unichar_toupper(ch) : g_unichar_tolower(ch), u);
            out += u;
            start = ch == ' ' || ch == '_' || ch == '-' || ch == '.';
        }
    }
    return out;
}

// The part of a name in characters: 0 the name without its extension, 1 the extension (without its dot), 2 everything
bool part_range(const std::string &t, int part, int &a, int &b) {
    int len = static_cast<int>(g_utf8_strlen(t.c_str(), -1));
    int x = ext_start(t);
    if (part == 1 && x <= 0) return false;
    a = part == 1 ? x + 1 : 0;
    b = part == 0 && x > 0 ? x : len;
    return true;
}

std::string change_range(const std::string &t, int a, int b, int mode, int *new_len = nullptr) {
    const char *pa = g_utf8_offset_to_pointer(t.c_str(), a), *pb = g_utf8_offset_to_pointer(t.c_str(), b);
    std::string out = change_letters(std::string(pa, static_cast<size_t>(pb - pa)), mode);
    if (new_len) *new_len = static_cast<int>(g_utf8_strlen(out.c_str(), -1));
    return std::string(t.c_str(), static_cast<size_t>(pa - t.c_str())) + out + std::string(pb);
}

std::string apply_name_ops(std::string t, const NameOps &ops) {
    int a = 0;
    int b = 0;
    for (const auto &[mode, part] : ops)
        if (part_range(t, part, a, b)) t = change_range(t, a, b, mode);
    return t;
}

// Several files in a row: the buttons switched on are highlighted
void show_name_ops(GtkWidget *row, const NameOps &ops) {
    for (GtkWidget *b = gtk_widget_get_first_child(row); b; b = gtk_widget_get_next_sibling(b)) {
        int mode = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "mode"));
        bool on = mode && std::any_of(ops.begin(), ops.end(), [mode](const auto &o) { return o.first == mode; });
        if (on) gtk_widget_add_css_class(b, "suggested-action");
        else gtk_widget_remove_css_class(b, "suggested-action");
    }
}

// A letters button: the selected part of the name (none selected: the name without its extension); the part stays
// selected. Several files in a row: the button stays on for the next ones too, until it is clicked again (a piece
// selected by hand, e.g. one word, is changed once only: the next names do not have it).
void on_case_clicked(GtkButton *btn, gpointer p) {
    auto *d = static_cast<TextDialog *>(p);
    auto *e = GTK_EDITABLE(d->entry);
    int mode = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(btn), "mode"));
    std::string t = gtk_editable_get_text(e);
    int a = 0;
    int b = 0;
    if (!gtk_editable_get_selection_bounds(e, &a, &b)) part_range(t, 0, a, b);
    int part = -1;
    for (int i = 0; i < 3 && part < 0; ++i) {
        int x = 0;
        int y = 0;
        if (part_range(t, i, x, y) && x == a && y == b) part = i;
    }
    int n = 0;
    if (!d->ops || part < 0) {
        gtk_editable_set_text(e, change_range(t, a, b, mode, &n).c_str());
        gtk_editable_select_region(e, a, a + n);
    } else {
        NameOps &ops = *d->ops;
        const std::pair<int, int> op(mode, part);
        auto it = std::find(ops.begin(), ops.end(), op);
        bool off = it != ops.end();
        if (off) {
            ops.erase(it);
        } else {
            if (mode <= 3)                   // abc, ABC, Abc: one of them
                ops.erase(std::remove_if(ops.begin(), ops.end(), [part](const auto &o) {
                    return o.first <= 3 && (o.second == part || part == 2 || o.second == 2);
                }), ops.end());
            ops.push_back(op);
        }
        if (t == d->made) {                  // nothing typed by hand: made again from the file's own name
            gtk_editable_set_text(e, apply_name_ops(d->base, ops).c_str());
            d->made = gtk_editable_get_text(e);
        } else if (!off || mode == 5) {      // typed: only this change (switched off: the typed name stays)
            gtk_editable_set_text(e, change_range(t, a, b, mode).c_str());
        }
        if (part_range(gtk_editable_get_text(e), part, a, b)) gtk_editable_select_region(e, a, b);
        show_name_ops(gtk_widget_get_parent(GTK_WIDGET(btn)), ops);
    }
    gtk_entry_grab_focus_without_selecting(GTK_ENTRY(d->entry));   // grab_focus would select all, ext too
}

bool g_underscores = false;             // spaces of file names -> underscores (a setting)

// The questions for the name of a file or folder (the other ones keep their spaces)
bool asks_file_name(const char *title) {
    for (const char *t : {"Rename", "New directory", "New file", "Copy as", "Move as"})
        if (std::strcmp(title, t) == 0) return true;
    return g_str_has_prefix(title, "Rename (");          // several, one after another
}

void ask_text(GtkWindow *parent, const char *title, const char *prompt, const char *initial,
              std::function<void(const std::string &)> cb, bool allow_empty = false, const std::string &history = "",
              std::shared_ptr<NameOps> ops = nullptr) {
    auto *dlg = new TextDialog;
    dlg->ops = std::move(ops);
    dlg->cb = std::move(cb);
    dlg->allow_empty = allow_empty;
    dlg->hkey = history;
    if (!history.empty()) {
        dlg->hist = hist_load(history);
        if ((!initial || !*initial) && !dlg->hist.empty()) initial = nullptr;   // the last answer is offered
    }
    std::string init_text = initial ? initial : (dlg->hist.empty() ? "" : dlg->hist.front());

    dlg->win = gtk_window_new();
    dlgframe::header(GTK_WINDOW(dlg->win), title);
    gtk_window_set_transient_for(GTK_WINDOW(dlg->win), parent);
    gtk_window_set_modal(GTK_WINDOW(dlg->win), TRUE);
    // a file name (no earlier answers, never empty): twice as wide, a long name fits
    gtk_window_set_default_size(GTK_WINDOW(dlg->win), !allow_empty && history.empty() ? 840 : 420, -1);
    g_object_set_data_full(G_OBJECT(dlg->win), "dlg", dlg,
                           [](gpointer p) { delete static_cast<TextDialog *>(p); });

    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 6);
    gtk_widget_set_margin_start(box, 14);
    gtk_widget_set_margin_end(box, 14);

    GtkWidget *label = gtk_label_new(prompt);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    dlg->entry = gtk_entry_new();
    const std::string orig_text = init_text;             // ↺ gives it back
    if (g_underscores && asks_file_name(title)) {
        std::replace(init_text.begin(), init_text.end(), ' ', '_');
        // a space typed or pasted: an underscore at once (↺ switches it off for this window)
        GtkEditable *inner = gtk_editable_get_delegate(GTK_EDITABLE(dlg->entry));
        g_signal_connect(inner, "insert-text", G_CALLBACK(+[](GtkEditable *e, const char *t, int len, int *pos, gpointer en) {
            std::string s = len < 0 ? std::string(t) : std::string(t, static_cast<size_t>(len));
            if (s.find(' ') == std::string::npos || g_object_get_data(G_OBJECT(en), "spaces")) return;
            std::replace(s.begin(), s.end(), ' ', '_');
            g_signal_stop_emission_by_name(e, "insert-text");
            gtk_editable_insert_text(e, s.c_str(), static_cast<int>(s.size()), pos);
        }), dlg->entry);
    }
    dlg->base = init_text;
    if (dlg->ops) init_text = apply_name_ops(init_text, *dlg->ops);
    gtk_editable_set_text(GTK_EDITABLE(dlg->entry), init_text.c_str());
    dlg->made = gtk_editable_get_text(GTK_EDITABLE(dlg->entry));
    gtk_entry_set_activates_default(GTK_ENTRY(dlg->entry), TRUE);
    GtkWidget *hist_btn = nullptr;
    if (!dlg->hist.empty()) {
        dlg->hpos = init_text == dlg->hist.front() ? 0 : -1;      // the shown text is the newest answer
        gtk_entry_set_placeholder_text(GTK_ENTRY(dlg->entry), "↑ ↓ = earlier answers");
        // ↑ / ↓ go through the earlier answers
        GtkEventController *k = gtk_event_controller_key_new();
        g_signal_connect(k, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint kv, guint, GdkModifierType, gpointer p) -> gboolean {
            auto *d = static_cast<TextDialog *>(p);
            int n = static_cast<int>(d->hist.size());
            if (kv == GDK_KEY_Up) d->hpos = std::min(d->hpos + 1, n - 1);
            else if (kv == GDK_KEY_Down) d->hpos = std::max(d->hpos - 1, -1);
            else return FALSE;
            gtk_editable_set_text(GTK_EDITABLE(d->entry), d->hpos >= 0 ? d->hist[d->hpos].c_str() : "");
            gtk_editable_set_position(GTK_EDITABLE(d->entry), -1);
            return TRUE;
        }), dlg);
        gtk_widget_add_controller(dlg->entry, k);
        // ▾: the earlier answers as a list to click
        hist_btn = gtk_menu_button_new();
        gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(hist_btn), "pan-down-symbolic");
        gtk_widget_set_tooltip_text(hist_btn, "Earlier answers (also ↑ / ↓)");
        GtkWidget *pop = gtk_popover_new();
        GtkWidget *list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        for (const auto &h : dlg->hist) {
            GtkWidget *b = gtk_button_new_with_label(h.empty() ? "(empty)" : h.c_str());
            gtk_widget_add_css_class(b, "flat");
            if (GtkWidget *l = gtk_button_get_child(GTK_BUTTON(b)); l && GTK_IS_LABEL(l)) {
                gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
                gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
                gtk_label_set_max_width_chars(GTK_LABEL(l), 60);
            }
            g_object_set_data_full(G_OBJECT(b), "answer", g_strdup(h.c_str()), g_free);
            g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton *btn, gpointer p) {
                auto *d = static_cast<TextDialog *>(p);
                const char *a = static_cast<const char *>(g_object_get_data(G_OBJECT(btn), "answer"));
                gtk_editable_set_text(GTK_EDITABLE(d->entry), a ? a : "");
                if (GtkWidget *po = gtk_widget_get_ancestor(GTK_WIDGET(btn), GTK_TYPE_POPOVER)) gtk_popover_popdown(GTK_POPOVER(po));
                gtk_widget_grab_focus(d->entry);
                gtk_editable_set_position(GTK_EDITABLE(d->entry), -1);
            }), dlg);
            gtk_box_append(GTK_BOX(list), b);
        }
        gtk_popover_set_child(GTK_POPOVER(pop), list);
        gtk_popover_set_has_arrow(GTK_POPOVER(pop), FALSE);
        gtk_popover_set_position(GTK_POPOVER(pop), GTK_POS_BOTTOM);
        gtk_menu_button_set_popover(GTK_MENU_BUTTON(hist_btn), pop);
        // the list opens under the field, exactly as wide as the field (▾ stays alone beside it)
        g_signal_connect(pop, "show", G_CALLBACK(+[](GtkWidget *po, gpointer b) {
            GtkWidget *btn = GTK_WIDGET(b);
            GtkWidget *field = gtk_widget_get_prev_sibling(btn);
            // the field's whole box with its frame (gtk_widget_get_width leaves the frame and padding out:
            // the list came out ~18 px narrower)
            graphene_rect_t fb;
            if (!field || !gtk_widget_compute_bounds(field, btn, &fb)) return;
            int w = static_cast<int>(fb.size.width);
            GdkRectangle r;                                     // in ▾'s coordinates: exactly under the field
            r.x = static_cast<int>(fb.origin.x);
            r.y = 0;
            r.width = w;
            r.height = gtk_widget_get_height(btn);
            gtk_popover_set_pointing_to(GTK_POPOVER(po), &r);
            // the width goes to the visible frame (the popover's "contents"), not the popover with its shadow
            GtkWidget *child = gtk_popover_get_child(GTK_POPOVER(po));
            GtkWidget *frame = child ? gtk_widget_get_parent(child) : nullptr;
            gtk_widget_set_size_request(frame && frame != po ? frame : po, w, -1);
        }), hist_btn);
    }

    GtkWidget *row = dlgframe::button_row();
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    GtkWidget *ok = gtk_button_new_with_label("OK");
    gtk_widget_add_css_class(ok, "suggested-action");
    gtk_box_append(GTK_BOX(row), cancel);
    gtk_box_append(GTK_BOX(row), ok);

    gtk_box_append(GTK_BOX(box), label);
    if (hist_btn) {                                            // the field and ▾ side by side
        GtkWidget *er = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
        gtk_widget_set_hexpand(dlg->entry, TRUE);
        gtk_box_append(GTK_BOX(er), dlg->entry);
        gtk_box_append(GTK_BOX(er), hist_btn);
        gtk_box_append(GTK_BOX(box), er);
    } else {
        gtk_box_append(GTK_BOX(box), dlg->entry);
    }
    if (!allow_empty && dlg->hkey.empty()) {             // a file name: its letters (the selected part; none = the name)
        // abc ABC Abc as buttons on the left of the button row, Cancel and OK stay on the right
        GtkWidget *cr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        struct CaseBtn { const char *label, *tip; int mode; };
        static const CaseBtn kCase[] = {{"abc", "lower case (the selected part; Tab chooses it)", 1},
                                        {"ABC", "UPPER CASE (the selected part; Tab chooses it)", 2},
                                        {"Abc", "Capitalize Words (the selected part; Tab chooses it)", 3},
                                        {"a_b", "Spaces to underscores (the selected part; Tab chooses it)", 4},
                                        {"_ ↔ -", "Underscores to dashes and dashes to underscores, each click swaps "
                                                  "them (the selected part; Tab chooses it)", 5},
                                        {"Clean", "Clean the name: no diacritics (č → c), odd characters removed, "
                                                  "doubled spaces / underscores / dots / dashes made one, none at "
                                                  "the ends (the selected part; Tab chooses it)", 6}};
        for (const CaseBtn &c : kCase) {
            GtkWidget *b = gtk_button_new_with_label(c.label);
            gtk_widget_set_focusable(b, FALSE);          // the field keeps the keys and its selection
            gchar *tip = g_strdup_printf("%s - Alt+%d%s", c.tip, c.mode,
                                         dlg->ops ? "\nStays on for the next files; click again = off" : "");
            gtk_widget_set_tooltip_text(b, tip);
            g_free(tip);
            g_object_set_data(G_OBJECT(b), "mode", GINT_TO_POINTER(c.mode));
            g_signal_connect(b, "clicked", G_CALLBACK(on_case_clicked), dlg);
            gtk_box_append(GTK_BOX(cr), b);
        }
        // ↺: the name as it was when the window opened
        GtkWidget *orig = gtk_button_new_from_icon_name("edit-undo-symbolic");
        gtk_widget_set_focusable(orig, FALSE);
        gtk_widget_set_tooltip_text(orig, "The name as it was - Alt+7");
        g_object_set_data_full(G_OBJECT(orig), "orig", g_strdup(orig_text.c_str()), g_free);
        g_signal_connect(orig, "clicked", G_CALLBACK(+[](GtkButton *btn, gpointer p) {
            auto *e = GTK_EDITABLE(p);
            g_object_set_data(G_OBJECT(e), "spaces", GINT_TO_POINTER(1));
            const char *o = static_cast<const char *>(g_object_get_data(G_OBJECT(btn), "orig"));
            std::string t = o ? o : "";
            gtk_editable_set_text(e, t.c_str());
            int x = ext_start(t);
            gtk_editable_select_region(e, 0, x > 0 ? x : -1);
            gtk_widget_grab_focus(GTK_WIDGET(e));
        }), dlg->entry);
        gtk_box_append(GTK_BOX(cr), orig);
        if (dlg->ops) show_name_ops(cr, *dlg->ops);
        // Alt+1 … Alt+7: the buttons in their order (the field keeps the focus and its selection)
        GtkEventController *ak = gtk_event_controller_key_new();
        gtk_event_controller_set_propagation_phase(ak, GTK_PHASE_CAPTURE);
        g_signal_connect(ak, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint kv, guint, GdkModifierType st,
                                                           gpointer p) -> gboolean {
            if (!(st & GDK_ALT_MASK) || (st & (GDK_CONTROL_MASK | GDK_SHIFT_MASK))) return FALSE;
            int n = -1;
            if (kv >= GDK_KEY_1 && kv <= GDK_KEY_9) n = static_cast<int>(kv - GDK_KEY_1);
            else if (kv >= GDK_KEY_KP_1 && kv <= GDK_KEY_KP_9) n = static_cast<int>(kv - GDK_KEY_KP_1);
            if (n < 0) return FALSE;
            GtkWidget *b = gtk_widget_get_first_child(GTK_WIDGET(p));
            for (int i = 0; b && i < n; ++i) b = gtk_widget_get_next_sibling(b);
            if (!b || !GTK_IS_BUTTON(b)) return FALSE;
            gtk_widget_activate(b);              // pressed for a moment (seen), then its "clicked"
            return TRUE;
        }), cr);
        gtk_widget_add_controller(dlg->entry, ak);
        GtkWidget *gap = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        gtk_widget_set_hexpand(gap, TRUE);
        gtk_box_prepend(GTK_BOX(row), gap);
        gtk_box_prepend(GTK_BOX(row), cr);
        gtk_widget_set_halign(row, GTK_ALIGN_FILL);
    }
    gtk_box_append(GTK_BOX(outer), box);
    gtk_box_append(GTK_BOX(outer), row);
    gtk_window_set_child(GTK_WINDOW(dlg->win), outer);
    gtk_window_set_default_widget(GTK_WINDOW(dlg->win), ok);
    // ✕ / Esc / the window manager: same as Cancel.
    g_signal_connect(dlg->win, "close-request", G_CALLBACK(+[](GtkWindow *, gpointer) -> gboolean {
        after_dialog();
        return FALSE;
    }), nullptr);

    g_signal_connect(cancel, "clicked", G_CALLBACK(+[](GtkButton *, gpointer w) {
        gtk_window_destroy(GTK_WINDOW(w));
        after_dialog();
    }), dlg->win);
    g_signal_connect(ok, "clicked", G_CALLBACK(+[](GtkButton *, gpointer p) {
        auto *d = static_cast<TextDialog *>(p);
        std::string text = gtk_editable_get_text(GTK_EDITABLE(d->entry));
        auto cb = d->cb;                 // d dies with the window
        bool any = d->allow_empty;
        if (!d->hkey.empty() && (any || !text.empty())) hist_save(d->hkey, text);
        gtk_window_destroy(GTK_WINDOW(d->win));
        after_dialog();
        if (any || !text.empty()) cb(text);
    }), dlg);

    gtk_window_present(GTK_WINDOW(dlg->win));
    gtk_widget_grab_focus(dlg->entry);
    // Select the base name only (not the extension), like most file managers.
    int ext = ext_start(init_text);
    if (allow_empty || !dlg->hkey.empty()) {  // not a file name (or an earlier answer): the whole text
        gtk_editable_select_region(GTK_EDITABLE(dlg->entry), 0, -1);
    } else {
        if (ext > 0) gtk_editable_select_region(GTK_EDITABLE(dlg->entry), 0, ext);
        // Tab: the name → the extension → the whole name → the name … (Shift+Tab the other way); the parts are
        // found again in the text as it is now, so it works also after typing
        GtkEventController *tk = gtk_event_controller_key_new();
        gtk_event_controller_set_propagation_phase(tk, GTK_PHASE_CAPTURE);
        g_signal_connect(tk, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint kv, guint, GdkModifierType st,
                                                           gpointer p) -> gboolean {
            if (kv != GDK_KEY_Tab && kv != GDK_KEY_ISO_Left_Tab) return FALSE;
            if (st & (GDK_CONTROL_MASK | GDK_ALT_MASK)) return FALSE;
            auto *e = GTK_EDITABLE(p);
            std::string t = gtk_editable_get_text(e);
            int len = static_cast<int>(g_utf8_strlen(t.c_str(), -1));
            int x = ext_start(t);
            if (x <= 0) {                                   // no extension: the whole name
                gtk_editable_select_region(e, 0, -1);
                return TRUE;
            }
            int a = 0;
            int b = 0;
            gtk_editable_get_selection_bounds(e, &a, &b);
            // which part is selected now: 0 the name, 1 the extension (without its dot), 2 everything, -1 something else
            int now = (a == 0 && b == x) ? 0 : (a == x + 1 && b == len) ? 1 : (a == 0 && b == len) ? 2 : -1;
            bool back = kv == GDK_KEY_ISO_Left_Tab || (st & GDK_SHIFT_MASK);
            int next = now < 0 ? (back ? 2 : 0) : (now + (back ? 2 : 1)) % 3;
            if (next == 0) gtk_editable_select_region(e, 0, x);
            else if (next == 1) gtk_editable_select_region(e, x + 1, len);
            else gtk_editable_select_region(e, 0, -1);
            return TRUE;
        }), dlg->entry);
        gtk_widget_add_controller(dlg->entry, tk);
        gtk_widget_set_tooltip_text(dlg->entry, "Tab: the name → the extension → all (Shift+Tab back)");
    }
}

// One item: its name; several: how many folders and files (and the size of the files; the folders are not scanned).
std::string items_word(size_t n) { return std::to_string(n) + (n == 1 ? " item" : " items"); }

// ---- the content of the Copy / Move / Delete / Trash question: a table like the panel -------------------

struct Measure {                              // folder sizes, measured in a thread after the dialog is open
    std::vector<GFile *> dirs;
    std::vector<GtkWidget *> labels;          // the size cell of each folder
    std::vector<guint64> sizes;
    guint64 file_bytes = 0;                   // the files of the list (known at once)
    GtkWidget *total = nullptr;
    GCancellable *cancel = nullptr;
    ~Measure() {
        for (GFile *f : dirs) g_object_unref(f);
        g_object_unref(cancel);
    }
};

GtkWidget *size_label(const std::string &text) {
    GtkWidget *l = gtk_label_new(text.c_str());
    gtk_label_set_xalign(GTK_LABEL(l), 1.0f);
    gtk_widget_set_size_request(l, 90, -1);
    gtk_widget_add_css_class(l, "confirm-size");
    return l;
}

void colour_label(GtkWidget *label, const std::string &css) {
    GdkRGBA c;
    if (css.empty() || !gdk_rgba_parse(&c, css.c_str())) return;
    PangoAttrList *al = pango_attr_list_new();
    pango_attr_list_insert(al, pango_attr_foreground_new(static_cast<guint16>(c.red * 65535), static_cast<guint16>(c.green * 65535),
                                                         static_cast<guint16>(c.blue * 65535)));
    gtk_label_set_attributes(GTK_LABEL(label), al);
    pango_attr_list_unref(al);
}

GtkWidget *confirm_body(Kind kind, const std::vector<GFile *> &files, GFile *dest) {
    static bool css_done = false;
    if (!css_done) {
        css_done = true;
        GtkCssProvider *cp = gtk_css_provider_new();
        gtk_css_provider_load_from_string(cp,
            ".confirm-table { border: 1px solid alpha(currentColor, 0.18); border-radius: 6px; }"
            ".confirm-head, .confirm-foot { padding: 4px 8px; background: alpha(currentColor, 0.06); }"
            ".confirm-head { border-bottom: 1px solid alpha(currentColor, 0.12); opacity: 0.8; }"
            ".confirm-foot { border-top: 1px solid alpha(currentColor, 0.12); }"
            ".confirm-row { padding: 3px 8px; }"
            ".confirm-size { font-family: monospace; }"
            ".confirm-to { opacity: 0.8; }");
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(cp);
    }
    GtkWidget *body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_size_request(body, 520, -1);

    if (dest && (kind == Kind::Copy || kind == Kind::Move)) {        // where to
        GtkWidget *to = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        GtkWidget *tl = gtk_label_new("To");
        gtk_widget_add_css_class(tl, "confirm-to");
        gtk_box_append(GTK_BOX(to), tl);
        gtk_box_append(GTK_BOX(to), gtk_image_new_from_icon_name("folder"));
        char *dn = g_file_get_parse_name(dest);
        GtkWidget *dl = gtk_label_new(dn ? dn : "");
        g_free(dn);
        gtk_label_set_ellipsize(GTK_LABEL(dl), PANGO_ELLIPSIZE_START);
        gtk_label_set_xalign(GTK_LABEL(dl), 0.0f);
        gtk_widget_set_hexpand(dl, TRUE);
        gtk_box_append(GTK_BOX(to), dl);
        gtk_box_append(GTK_BOX(body), to);
    }

    GtkWidget *table = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(table, "confirm-table");
    auto row = [](const std::string &name, GtkWidget *size, GIcon *icon, const char *css_class) {
        GtkWidget *r = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        gtk_widget_add_css_class(r, css_class);
        if (icon) {
            GtkWidget *im = gtk_image_new_from_gicon(icon);
            gtk_image_set_pixel_size(GTK_IMAGE(im), 16);
            gtk_box_append(GTK_BOX(r), im);
        }
        GtkWidget *nl = gtk_label_new(name.c_str());
        gtk_label_set_xalign(GTK_LABEL(nl), 0.0f);
        gtk_label_set_ellipsize(GTK_LABEL(nl), PANGO_ELLIPSIZE_MIDDLE);
        gtk_widget_set_hexpand(nl, TRUE);
        gtk_box_append(GTK_BOX(r), nl);
        gtk_box_append(GTK_BOX(r), size);
        return std::make_pair(r, nl);
    };
    gtk_box_append(GTK_BOX(table), row("Name", size_label("Size"), nullptr, "confirm-head").first);

    auto *m = new Measure;
    m->cancel = g_cancellable_new();
    GtkWidget *list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    for (GFile *f : files) {
        GFileInfo *fi = g_file_query_info(f,
            "standard::name,standard::display-name,standard::type,standard::size,standard::icon,standard::is-symlink,"
            "standard::is-hidden,standard::fast-content-type,unix::mode", G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, nullptr, nullptr);
        char *base = g_file_get_basename(f);
        std::string name = fi && g_file_info_get_display_name(fi) ? g_file_info_get_display_name(fi) : (base ? base : "?");
        g_free(base);
        bool dir = fi && g_file_info_get_file_type(fi) == G_FILE_TYPE_DIRECTORY;
        GtkWidget *sz;
        if (dir) {
            sz = size_label("<DIR>");
            m->dirs.push_back(G_FILE(g_object_ref(f)));
            m->labels.push_back(sz);
        } else {
            guint64 b = fi ? g_file_info_get_size(fi) : 0;
            m->file_bytes += b;
            char *s = fmt_size(b);
            sz = size_label(s);
            g_free(s);
        }
        auto [r, nl] = row(name, sz, fi ? g_file_info_get_icon(fi) : nullptr, "confirm-row");
        if (fi) colour_label(nl, FilePanel::rule_colour(fi));        // the colour of its file type, as in the panel
        gtk_box_append(GTK_BOX(list), r);
        if (fi) g_object_unref(fi);
    }
    GtkWidget *sw = gtk_scrolled_window_new();                        // about 8 rows, then it scrolls
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sw), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(sw), 220);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), list);
    gtk_box_append(GTK_BOX(table), sw);

    std::string tot;
    {
        char *s = fmt_size(m->file_bytes);
        tot = s;
        g_free(s);
    }
    if (!m->dirs.empty()) tot = "…";                                   // the folders are still being measured
    m->total = size_label(tot);
    gtk_box_append(GTK_BOX(table), row(items_word(files.size()), m->total, nullptr, "confirm-foot").first);
    gtk_box_append(GTK_BOX(body), table);

    // Closing the dialog stops the measuring (and the result is not written into widgets that are gone).
    g_signal_connect_data(body, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer c) { g_cancellable_cancel(G_CANCELLABLE(c)); }),
                          g_object_ref(m->cancel), +[](gpointer c, GClosure *) { g_object_unref(c); }, G_CONNECT_DEFAULT);
    if (m->dirs.empty()) { delete m; return body; }
    m->sizes.assign(m->dirs.size(), 0);
    GTask *task = g_task_new(nullptr, m->cancel, [](GObject *, GAsyncResult *res, gpointer) {
        auto *mm = static_cast<Measure *>(g_task_get_task_data(G_TASK(res)));
        if (!mm || g_cancellable_is_cancelled(mm->cancel)) return;
        guint64 total = mm->file_bytes;
        for (size_t i = 0; i < mm->dirs.size(); ++i) {
            char *s = fmt_size(mm->sizes[i]);
            gtk_label_set_text(GTK_LABEL(mm->labels[i]), s);
            g_free(s);
            total += mm->sizes[i];
        }
        char *s = fmt_size(total);
        gtk_label_set_text(GTK_LABEL(mm->total), s);
        g_free(s);
    }, nullptr);
    g_task_set_task_data(task, m, [](gpointer p) { delete static_cast<Measure *>(p); });
    g_task_run_in_thread(task, [](GTask *t, gpointer, gpointer data, GCancellable *c) {
        auto *mm = static_cast<Measure *>(data);
        for (size_t i = 0; i < mm->dirs.size() && !g_cancellable_is_cancelled(c); ++i) {
            guint64 b = 0;
            if (g_file_measure_disk_usage(mm->dirs[i], G_FILE_MEASURE_APPARENT_SIZE, c, nullptr, nullptr, &b, nullptr, nullptr, nullptr))
                mm->sizes[i] = b;
        }
        g_task_return_boolean(t, TRUE);
    });
    g_object_unref(task);
    return body;
}


// ---------------------------------------------------------------------------
// Job
// ---------------------------------------------------------------------------

constexpr GFileQueryInfoFlags kNoFollow = G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS;

struct Job {
    Job(Kind k, std::vector<GFile *> src, GFile *dst, GtkWindow *p, std::function<void()> fin)
        : kind(k), sources(std::move(src)), dest(dst ? G_FILE(g_object_ref(dst)) : nullptr),
          parent(p), on_finished(std::move(fin)), cancel(g_cancellable_new()) {}

    ~Job() {
        if (thread.joinable()) thread.join();
        for (GFile *f : sources) g_object_unref(f);
        g_clear_object(&dest);
        g_object_unref(cancel);
    }

    // ---- data ----
    Kind kind;
    std::vector<GFile *> sources;
    GFile *dest;
    GtkWindow *parent;
    std::function<void()> on_finished;
    GCancellable *cancel;
    std::thread thread;

    std::atomic<guint64> done{0}, total{0};
    std::atomic<guint64> items_done{0}, items_total{0}, file_done{0}, file_total{0};   // item counter and current file (bytes)
    std::vector<guint64> item_cnt;
    gint64 t0 = 0;                                  // start of the transfer (after scanning), main thread
    gint64 line_at = 0;                             // the speed line written last (it changes twice a second)
    guint64 line_done = 0;                          // … the bytes done then
    double speed = 0;                               // smoothed bytes per second (main thread)
    std::atomic<bool> scanning{true}, finished{false};
    std::vector<guint64> item_size;
    std::string target_name;       // Copy As: the name of the (single) copy; empty = keep the names
    std::vector<std::pair<std::string, std::string>> undo_items;   // what can be taken back (undo.hh), worker

    std::mutex mu;
    std::condition_variable cv;
    std::string current;
    std::vector<std::string> errors;
    unsigned skipped = 0;          // items not (fully) processed; worker thread only
    int overwrite_policy = 0;      // 0 ask, 1 overwrite all, 2 skip all, 3 overwrite all older (the rest skipped)
    bool skip_all_errors = false;

    bool prompt_pending = false, prompt_showing = false;   // guarded by mu
    std::string p_title, p_msg;
    std::vector<std::string> p_choices;
    int p_answer = -1;

    GtkWidget *win = nullptr, *label = nullptr, *label2 = nullptr, *bar = nullptr;
    GtkWidget *bar_file = nullptr, *pct_file = nullptr, *pct_all = nullptr, *label_files = nullptr;
    guint timer = 0;

    bool cancelled() const { return g_cancellable_is_cancelled(cancel); }
    bool bytes_mode() const { return kind == Kind::Copy || kind == Kind::Move; }

    void request_cancel() {
        g_cancellable_cancel(cancel);
        std::lock_guard<std::mutex> lk(mu);
        cv.notify_all();
    }

    // ---- the queue (main thread): one Copy / Move at a time, the others wait with their window open ----
    bool queued = false;
    void start_work();                 // the thread and the progress timer
    void cancel_clicked();             // Cancel / ✕: a waiting job just leaves the queue
    static void show_places();         // "Waiting – 2nd in the queue" in the waiting windows

    // ---- UI (main thread) ----
    void launch();
    static gboolean tick(gpointer self);
    void show_prompt();
    void finish();

    // ---- worker thread ----
    void run();
    void scan_all();
    void scan(GFile *f, guint64 &bytes, guint64 &items);
    void run_copy_move();
    void run_delete();
    void process_one(GFile *src, GFile *dst);
    bool copy_item(GFile *src, GFile *dst);
    bool delete_item(GFile *f, bool tick_items);
    void set_current(GFile *f);

    int  ask(const std::string &title, const std::string &msg, std::vector<std::string> choices);
    int  resolve_conflict(GFile *src, GFile *dst);   // 0 overwrite, 1 skip, 2 cancel
    bool handle_error(GFile *f, GError *err); // consumes err; true = continue
    bool fail(GFile *f, const char *msg);
};

// ---------- worker: helpers -------------------------------------------------

// A server (FTP …) that refuses to overwrite an existing file: many FTP servers do not allow it (ProFTPD
// "AllowOverwrite off", answer 553, which gvfs reports as an invalid file name). The file is deleted first instead.
static bool overwrite_refused(GFile *dst, const GError *err) {
    return err && !g_file_is_native(dst) &&
           (g_error_matches(err, G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME) ||
            g_error_matches(err, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED) ||
            g_error_matches(err, G_IO_ERROR, G_IO_ERROR_EXISTS) ||
            g_error_matches(err, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED));
}

void Job::set_current(GFile *f) {
    char *n = g_file_get_basename(f);
    file_done = 0;
    file_total = 0;
    std::lock_guard<std::mutex> lk(mu);
    current = n ? n : "";
    g_free(n);
}

int Job::ask(const std::string &title, const std::string &msg, std::vector<std::string> choices) {
    std::unique_lock<std::mutex> lk(mu);
    p_title = title;
    p_msg = msg;
    p_choices = std::move(choices);
    p_answer = -1;
    prompt_pending = true;
    cv.wait(lk, [&] { return p_answer >= 0 || cancelled(); });
    prompt_pending = false;
    int a = p_answer >= 0 ? p_answer : static_cast<int>(p_choices.size()) - 1;
    return a;
}

// The time a file was last changed, in microseconds (0 = unknown)
static gint64 modified_us(GFile *f) {
    GFileInfo *i = g_file_query_info(f, G_FILE_ATTRIBUTE_TIME_MODIFIED "," G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC,
                                     G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, nullptr, nullptr);
    if (!i) return 0;
    gint64 t = static_cast<gint64>(g_file_info_get_attribute_uint64(i, G_FILE_ATTRIBUTE_TIME_MODIFIED)) * 1000000 +
               g_file_info_get_attribute_uint32(i, G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC);
    g_object_unref(i);
    return t;
}

int Job::resolve_conflict(GFile *src, GFile *dst) {
    // "Overwrite all older": the target is replaced only when it is older than the one copied (the same age or newer
    // stays; an unknown time too)
    auto older = [&] {
        gint64 s = modified_us(src), d = modified_us(dst);
        return s && d && d < s;
    };
    if (overwrite_policy == 1) return 0;
    if (overwrite_policy == 2) return 1;
    if (overwrite_policy == 3) return older() ? 0 : 1;
    char *name = g_file_get_parse_name(dst);
    std::string msg = std::string(name) + "\nalready exists.";
    g_free(name);
    switch (ask("File exists", msg, {"Overwrite", "Skip", "Overwrite all", "Overwrite all older", "Skip all", "Cancel"})) {
    case 0: return 0;
    case 1: return 1;
    case 2: overwrite_policy = 1; return 0;
    case 3: overwrite_policy = 3; return older() ? 0 : 1;
    case 4: overwrite_policy = 2; return 1;
    default: request_cancel(); return 2;
    }
}

bool Job::handle_error(GFile *f, GError *err) {
    if (g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
        g_error_free(err);
        return false;
    }
    ++skipped;
    char *name = g_file_get_parse_name(f);
    std::string msg = std::string(name) + ": " + err->message;
    g_free(name);
    g_error_free(err);

    if (skip_all_errors) {
        std::lock_guard<std::mutex> lk(mu);
        errors.push_back(msg);
        return true;
    }
    int a = ask("Error", msg, {"Skip", "Skip all", "Cancel"});
    if (a == 0) return true;
    if (a == 1) {
        skip_all_errors = true;
        std::lock_guard<std::mutex> lk(mu);
        errors.push_back(msg);
        return true;
    }
    request_cancel();
    return false;
}

bool Job::fail(GFile *f, const char *msg) {
    return handle_error(f, g_error_new_literal(G_IO_ERROR, G_IO_ERROR_FAILED, msg));
}

// ---------- worker: scan ----------------------------------------------------

void Job::scan(GFile *f, guint64 &bytes, guint64 &items) {
    if (cancelled()) return;
    GFileInfo *info = g_file_query_info(f, "standard::type,standard::size", kNoFollow, cancel, nullptr);
    if (!info) return;
    ++items;
    if (g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY) {
        GFileEnumerator *en = g_file_enumerate_children(f, "standard::name", kNoFollow, cancel, nullptr);
        if (en) {
            while (GFileInfo *ci = g_file_enumerator_next_file(en, cancel, nullptr)) {
                GFile *child = g_file_get_child(f, g_file_info_get_name(ci));
                scan(child, bytes, items);
                g_object_unref(child);
                g_object_unref(ci);
            }
            g_file_enumerator_close(en, nullptr, nullptr);
            g_object_unref(en);
        }
    } else {
        bytes += g_file_info_get_size(info);
    }
    g_object_unref(info);
}

void Job::scan_all() {
    guint64 all_bytes = 0, all_items = 0;
    item_size.assign(sources.size(), 0);
    item_cnt.assign(sources.size(), 0);
    if (kind == Kind::Trash) {
        total = sources.size();
        return;
    }
    for (size_t i = 0; i < sources.size() && !cancelled(); ++i) {
        guint64 b = 0, n = 0;
        scan(sources[i], b, n);
        item_size[i] = b;
        item_cnt[i] = n;
        all_bytes += b;
        all_items += n;
    }
    items_total = all_items;
    total = bytes_mode() ? all_bytes : all_items;
}

// ---------- worker: copy ----------------------------------------------------

struct ProgressCtx { Job *job; guint64 base; };

void progress_cb(goffset current, goffset total_bytes, gpointer data) {
    auto *c = static_cast<ProgressCtx *>(data);
    c->job->done = c->base + static_cast<guint64>(current);
    c->job->file_done = static_cast<guint64>(current);
    c->job->file_total = static_cast<guint64>(total_bytes);
}

// Returns false when the whole job must stop.
bool Job::copy_item(GFile *src, GFile *dst) {
    if (cancelled()) return false;

    GError *err = nullptr;
    GFileInfo *info = g_file_query_info(src, "standard::type,standard::size", kNoFollow, cancel, &err);
    if (!info) return handle_error(src, err);
    GFileType type = g_file_info_get_file_type(info);
    guint64 size = g_file_info_get_size(info);
    g_object_unref(info);

    set_current(src);
    ++items_done;

    if (type == G_FILE_TYPE_DIRECTORY) {
        if (!g_file_make_directory(dst, cancel, &err)) {
            if (g_error_matches(err, G_IO_ERROR, G_IO_ERROR_EXISTS) &&
                g_file_query_file_type(dst, kNoFollow, nullptr) == G_FILE_TYPE_DIRECTORY) {
                g_clear_error(&err);                 // merge into existing directory
            } else {
                return handle_error(dst, err);
            }
        }
        GFileEnumerator *en = g_file_enumerate_children(src, "standard::name", kNoFollow, cancel, &err);
        if (!en) return handle_error(src, err);

        bool ok = true;
        unsigned skipped_before = skipped;
        while (ok) {
            GFileInfo *ci = g_file_enumerator_next_file(en, cancel, &err);
            if (!ci) break;
            GFile *cs = g_file_get_child(src, g_file_info_get_name(ci));
            GFile *cd = g_file_get_child(dst, g_file_info_get_name(ci));
            ok = copy_item(cs, cd);
            g_object_unref(cs);
            g_object_unref(cd);
            g_object_unref(ci);
        }
        if (err) ok = handle_error(src, err) && ok;
        g_file_enumerator_close(en, nullptr, nullptr);
        g_object_unref(en);

        if (ok && skipped == skipped_before) {
            GError *e2 = nullptr;                    // best effort: mode, times
            g_file_copy_attributes(src, dst,
                static_cast<GFileCopyFlags>(G_FILE_COPY_ALL_METADATA | G_FILE_COPY_NOFOLLOW_SYMLINKS),
                cancel, &e2);
            g_clear_error(&e2);
        }
        return ok;
    }

    // regular file, symlink, special file
    int flags = G_FILE_COPY_ALL_METADATA | G_FILE_COPY_NOFOLLOW_SYMLINKS;
    guint64 base = done;
    if (g_file_query_file_type(dst, kNoFollow, nullptr) != G_FILE_TYPE_UNKNOWN) {
        int r = resolve_conflict(src, dst);
        if (r == 2) return false;
        if (r == 1) { ++skipped; done = base + size; return true; }
        flags |= G_FILE_COPY_OVERWRITE;
    }

    file_total = size;
    ProgressCtx ctx{this, base};
    bool ok = g_file_copy(src, dst, static_cast<GFileCopyFlags>(flags), cancel, progress_cb, &ctx, &err);
    if (!ok && (flags & G_FILE_COPY_OVERWRITE) && overwrite_refused(dst, err)) {
        // the overwrite was agreed to: delete the old one on the server, then copy again (as a new file)
        g_clear_error(&err);
        done = base;
        ok = g_file_delete(dst, cancel, &err) &&
             g_file_copy(src, dst, static_cast<GFileCopyFlags>(flags & ~G_FILE_COPY_OVERWRITE), cancel, progress_cb,
                         &ctx, &err);
    }
    if (!ok) return handle_error(src, err);
    done = base + size;
    return true;
}

// ---------- worker: delete --------------------------------------------------

bool Job::delete_item(GFile *f, bool tick_items) {
    if (cancelled()) return false;
    set_current(f);

    GError *err = nullptr;
    GFileType type = g_file_query_file_type(f, kNoFollow, cancel);
    if (type == G_FILE_TYPE_DIRECTORY) {
        GFileEnumerator *en = g_file_enumerate_children(f, "standard::name", kNoFollow, cancel, &err);
        if (!en) return handle_error(f, err);

        bool ok = true;
        unsigned skipped_before = skipped;
        while (ok) {
            GFileInfo *ci = g_file_enumerator_next_file(en, cancel, &err);
            if (!ci) break;
            GFile *child = g_file_get_child(f, g_file_info_get_name(ci));
            ok = delete_item(child, tick_items);
            g_object_unref(child);
            g_object_unref(ci);
        }
        if (err) ok = handle_error(f, err) && ok;
        g_file_enumerator_close(en, nullptr, nullptr);
        g_object_unref(en);
        if (!ok) return false;
        if (skipped != skipped_before) return true;   // something stayed inside: keep the dir
    }
    if (!g_file_delete(f, cancel, &err)) return handle_error(f, err);
    if (tick_items) ++done;
    return true;
}

void Job::run_delete() {
    for (GFile *f : sources) {
        if (cancelled()) break;
        if (kind == Kind::Trash) {
            set_current(f);
            GError *err = nullptr;
            if (g_file_trash(f, cancel, &err)) {
                gchar *u = g_file_get_uri(f);
                undo_items.push_back({u, ""});
                g_free(u);
            } else if (!handle_error(f, err)) {
                break;
            }
            ++done;
        } else if (!delete_item(f, true)) {
            break;
        }
    }
}

// ---------- worker: copy / move --------------------------------------------

void Job::process_one(GFile *src, GFile *dst) {
    GFileType st = g_file_query_file_type(src, kNoFollow, nullptr);
    if (st == G_FILE_TYPE_DIRECTORY &&
        (g_file_equal(src, dest) || g_file_has_prefix(dest, src))) {
        fail(src, "Cannot copy or move a directory into itself");
        return;
    }
    if (g_file_equal(src, dst)) {
        fail(src, "Source and destination are the same");
        return;
    }
    if (kind == Kind::Copy) {
        copy_item(src, dst);
        return;
    }

    // ---- move ----
    GFileType dt = g_file_query_file_type(dst, kNoFollow, nullptr);
    set_current(src);

    auto copy_then_delete = [&] {
        unsigned skipped_before = skipped;
        if (copy_item(src, dst) && skipped == skipped_before) delete_item(src, false);
    };

    if (st == G_FILE_TYPE_DIRECTORY && dt == G_FILE_TYPE_DIRECTORY) {   // merge
        copy_then_delete();
        return;
    }

    int flags = G_FILE_COPY_ALL_METADATA | G_FILE_COPY_NOFOLLOW_SYMLINKS;
    if (dt != G_FILE_TYPE_UNKNOWN) {
        int r = resolve_conflict(src, dst);
        if (r == 2) return;
        if (r == 1) { ++skipped; return; }
        flags |= G_FILE_COPY_OVERWRITE;
    }

    GError *err = nullptr;
    ProgressCtx ctx{this, done};
    if (g_file_move(src, dst, static_cast<GFileCopyFlags>(flags), cancel, progress_cb, &ctx, &err))
        return;
    if ((flags & G_FILE_COPY_OVERWRITE) && overwrite_refused(dst, err)) {   // see copy_item: delete, then move
        g_clear_error(&err);
        if (g_file_delete(dst, cancel, &err) &&
            g_file_move(src, dst, static_cast<GFileCopyFlags>(flags & ~G_FILE_COPY_OVERWRITE), cancel, progress_cb,
                        &ctx, &err))
            return;
    }

    // Directories across file systems can't be renamed: copy + delete instead.
    if (g_error_matches(err, G_IO_ERROR, G_IO_ERROR_WOULD_RECURSE) ||
        g_error_matches(err, G_IO_ERROR, G_IO_ERROR_WOULD_MERGE)) {
        g_clear_error(&err);
        copy_then_delete();
        return;
    }
    handle_error(src, err);
}

void Job::run_copy_move() {
    guint64 acc = 0, acc_items = 0;
    for (size_t i = 0; i < sources.size() && !cancelled(); ++i) {
        char *bn = g_file_get_basename(sources[i]);
        set_current(sources[i]);
        GFile *dst = g_file_get_child(dest, (!target_name.empty() && sources.size() == 1) ? target_name.c_str() : bn);
        g_free(bn);
        bool existed = g_file_query_file_type(dst, kNoFollow, nullptr) != G_FILE_TYPE_UNKNOWN;
        process_one(sources[i], dst);
        // Undo: only what came new (an overwritten or merged target cannot be given back)
        if (!existed && g_file_query_file_type(dst, kNoFollow, nullptr) != G_FILE_TYPE_UNKNOWN) {
            gchar *su = g_file_get_uri(sources[i]);
            gchar *du = g_file_get_uri(dst);
            bool gone = g_file_query_file_type(sources[i], kNoFollow, nullptr) == G_FILE_TYPE_UNKNOWN;
            if (kind == Kind::Copy) undo_items.push_back({"", du});
            else if (gone) undo_items.push_back({su, du});
            g_free(su);
            g_free(du);
        }
        g_object_unref(dst);
        acc += item_size[i];
        acc_items += item_cnt[i];
        done = acc;                 // re-sync after each top-level item
        items_done = acc_items;
    }
}

void Job::run() {
    scanning = true;
    scan_all();
    scanning = false;
    if (!cancelled()) {
        if (bytes_mode()) run_copy_move();
        else              run_delete();
    }
    finished = true;
}

// ---------- UI --------------------------------------------------------------

namespace {
Job *g_copy_running = nullptr;         // the Copy / Move that runs now
std::deque<Job *> g_copy_queue;        // the ones that wait for it (in order)
}

void Job::start_work() {
    queued = false;
    if (bytes_mode()) g_copy_running = this;
    gtk_label_set_text(GTK_LABEL(label), "Scanning…");
    thread = std::thread([this] { run(); });
    timer = g_timeout_add(80, tick, this);
}

void Job::show_places() {
    int place = 1;
    for (Job *j : g_copy_queue) {
        std::string s = "Waiting: " + std::to_string(place++) + ". in the queue – starts when the copy before it is done";
        gtk_label_set_text(GTK_LABEL(j->label), s.c_str());
        gtk_progress_bar_set_text(GTK_PROGRESS_BAR(j->bar), "Queued");
    }
}

void Job::cancel_clicked() {
    if (!queued) { request_cancel(); return; }
    g_copy_queue.erase(std::remove(g_copy_queue.begin(), g_copy_queue.end(), this), g_copy_queue.end());
    show_places();
    gtk_window_destroy(GTK_WINDOW(win));
    after_dialog();
    delete this;                       // nothing was done: no thread, no timer
}

void Job::launch() {
    const char *title = kind == Kind::Copy ? "Copying…" : kind == Kind::Move ? "Moving…"
                      : kind == Kind::Trash ? "Moving to trash…" : "Deleting…";
    static bool css_done = false;
    if (!css_done) {
        css_done = true;
        GtkCssProvider *cp = gtk_css_provider_new();
        gtk_css_provider_load_from_string(cp,
            ".job-title { font-weight: 700; font-size: 125%; }"
            ".job-pct { color: white; font-weight: 700;"
            "  text-shadow: 0 1px 2px rgba(0, 0, 0, 0.85), 0 0 1px rgba(0, 0, 0, 0.9); }"
            ".job-bar trough, .job-bar progress { min-height: 26px; border-radius: 6px; }"
            ".job-small { opacity: 0.75; font-feature-settings: \"tnum\"; }"   /* digits of one width: the text does not shake */
            "progressbar text { font-feature-settings: \"tnum\"; }");
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(cp);
    }
    win = gtk_window_new();
    dlgframe::header(GTK_WINDOW(win), title);
    g_object_set_data(G_OBJECT(win), "dlgframe-no-esc", GINT_TO_POINTER(1));   // a stray Esc must not cancel the copy
    gtk_window_set_transient_for(GTK_WINDOW(win), parent);
    // not modal: OpusFM can be used while files are copied, and more copies wait in the queue
    gtk_window_set_resizable(GTK_WINDOW(win), FALSE);
    gtk_window_set_default_size(GTK_WINDOW(win), 640, -1);
    // ✕ (or the window manager) = Cancel; the window itself goes away when the job has stopped.
    g_signal_connect(win, "close-request", G_CALLBACK(+[](GtkWindow *, gpointer p) -> gboolean {
        static_cast<Job *>(p)->cancel_clicked();
        return TRUE;
    }), this);

    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 6);
    gtk_widget_set_margin_start(box, 14);
    gtk_widget_set_margin_end(box, 14);

    label = gtk_label_new("Scanning…");
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_MIDDLE);
    gtk_box_append(GTK_BOX(box), label);

    auto bar_row = [&](GtkWidget **bar_out, GtkWidget **pct_out) {
        *bar_out = gtk_progress_bar_new();
        gtk_widget_add_css_class(*bar_out, "job-bar");
        stripes::set(*bar_out, true);                 // the window lives only while the job runs
        gtk_widget_set_hexpand(*bar_out, TRUE);
        // the percentage inside the bar, light (GTK would write the text above it): a label over the bar shows
        // whatever is set as the bar's text
        GtkWidget *ov = gtk_overlay_new();
        gtk_overlay_set_child(GTK_OVERLAY(ov), *bar_out);
        GtkWidget *pct = gtk_label_new("");
        gtk_widget_add_css_class(pct, "job-pct");
        gtk_widget_set_halign(pct, GTK_ALIGN_CENTER);
        gtk_widget_set_valign(pct, GTK_ALIGN_CENTER);
        gtk_widget_set_can_target(pct, FALSE);
        gtk_overlay_add_overlay(GTK_OVERLAY(ov), pct);
        g_signal_connect(*bar_out, "notify::text", G_CALLBACK(+[](GObject *b, GParamSpec *, gpointer l) {
            const char *t = gtk_progress_bar_get_text(GTK_PROGRESS_BAR(b));
            gtk_label_set_text(GTK_LABEL(l), t ? t : "");
        }), pct);
        *pct_out = nullptr;
        return ov;
    };
    GtkWidget *file_row = nullptr;
    if (bytes_mode()) {                          // Opus style: the current file and the whole job
        file_row = bar_row(&bar_file, &pct_file);
        gtk_box_append(GTK_BOX(box), file_row);
    }
    gtk_box_append(GTK_BOX(box), bar_row(&bar, &pct_all));

    label_files = gtk_label_new("");
    gtk_widget_add_css_class(label_files, "job-small");
    gtk_label_set_xalign(GTK_LABEL(label_files), 0.0f);
    gtk_widget_set_hexpand(label_files, TRUE);
    label2 = gtk_label_new("");
    gtk_widget_add_css_class(label2, "job-small");
    // one line under the bars: "Item 3 of 12" on the left, "1.2 GB of 4.5 GB  35 MB/s  1:20 left" on the right
    // (without items, e.g. Delete: the count alone on the left)
    gtk_label_set_xalign(GTK_LABEL(label2), bytes_mode() ? 1.0f : 0.0f);
    gtk_widget_set_hexpand(label2, !bytes_mode());
    GtkWidget *info_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
    gtk_box_append(GTK_BOX(info_row), label_files);
    gtk_box_append(GTK_BOX(info_row), label2);
    gtk_widget_set_visible(label_files, bytes_mode());
    gtk_box_append(GTK_BOX(box), info_row);

    GtkWidget *brow = dlgframe::button_row();
    GtkWidget *cancel_btn = gtk_button_new_with_label("Cancel");
    g_signal_connect_swapped(cancel_btn, "clicked", G_CALLBACK(+[](Job *j) { j->cancel_clicked(); }), this);
    {   // Minimise: into the strip of the main window ("Copying film.mkv", "Deleting 12 items")
        std::string what = kind == Kind::Copy ? "Copying" : kind == Kind::Move ? "Moving"
                         : kind == Kind::Trash ? "To trash" : "Deleting";
        if (sources.size() == 1) {
            gchar *bn = g_file_get_basename(sources[0]);
            what += std::string(" ") + (bn ? bn : "");
            g_free(bn);
        } else {
            what += " " + std::to_string(sources.size()) + " items";
        }
        if (GtkWidget *mb = taskbar::button(GTK_WINDOW(win), what, bar)) gtk_box_append(GTK_BOX(brow), mb);
    }
    gtk_box_append(GTK_BOX(brow), cancel_btn);
    gtk_box_append(GTK_BOX(outer), box);
    gtk_box_append(GTK_BOX(outer), brow);
    gtk_window_set_child(GTK_WINDOW(win), outer);
    gtk_window_present(GTK_WINDOW(win));

    if (bytes_mode() && g_copy_running) {      // another copy runs: this one waits (Delete / Trash never wait)
        queued = true;
        g_copy_queue.push_back(this);
        show_places();
        return;
    }
    start_work();
}

gboolean Job::tick(gpointer self) {
    auto *j = static_cast<Job *>(self);

    if (j->scanning) {
        gtk_progress_bar_set_text(GTK_PROGRESS_BAR(j->bar), "Scanning…");
        gtk_progress_bar_pulse(GTK_PROGRESS_BAR(j->bar));
    } else {
        if (!j->t0) j->t0 = g_get_monotonic_time();
        guint64 d = j->done, t = j->total;
        double frac = t ? std::min(1.0, static_cast<double>(d) / static_cast<double>(t)) : 1.0;
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(j->bar), frac);
        char *pa = g_strdup_printf("%.0f %%", frac * 100.0);
        gtk_progress_bar_set_text(GTK_PROGRESS_BAR(j->bar), pa);
        g_free(pa);
        std::string cur;
        { std::lock_guard<std::mutex> lk(j->mu); cur = j->current; }
        gtk_label_set_text(GTK_LABEL(j->label), cur.c_str());

        if (j->bar_file) {
            guint64 fd = j->file_done, ft = j->file_total;
            double ff = ft ? std::min(1.0, static_cast<double>(fd) / static_cast<double>(ft)) : 0.0;
            gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(j->bar_file), ff);
            char *pf = g_strdup_printf("%.0f %%", ff * 100.0);
            gtk_progress_bar_set_text(GTK_PROGRESS_BAR(j->bar_file), pf);
            g_free(pf);
        }

        gint64 now = g_get_monotonic_time();
        double secs = static_cast<double>(now - j->t0) / 1e6;
        std::string line;
        bool write_line = true;
        if (j->bytes_mode()) {
            // Twice a second, not at every tick (12 times): the numbers stay readable. The speed is smoothed over
            // the last seconds (an FTP sends in bursts), the time left comes from it, rounded above a minute.
            double dt = static_cast<double>(now - j->line_at) / 1e6;
            write_line = !j->line_at || dt >= 0.5;
            if (write_line) {
                if (j->line_at && d >= j->line_done) {
                    double inst = static_cast<double>(d - j->line_done) / dt;
                    j->speed = j->speed > 0 ? j->speed + (inst - j->speed) * (1.0 - std::exp(-dt / 3.0)) : inst;
                }
                j->line_at = now;
                j->line_done = d;
                char *a = fmt_size(d), *b = fmt_size(t);
                line = std::string(a) + " of " + b;
                g_free(a);
                g_free(b);
                if (secs > 1.0 && d > 0 && j->speed > 0) {
                    char *sp = fmt_size(static_cast<guint64>(j->speed));
                    int left = t > d ? static_cast<int>(static_cast<double>(t - d) / j->speed + 0.5) : 0;
                    if (left > 60) left = (left + 2) / 5 * 5;        // 1:05, 1:10 … instead of every second
                    char *tl = g_strdup_printf("   %s/s   %d:%02d left", sp, left / 60, left % 60);
                    line += tl;
                    g_free(sp);
                    g_free(tl);
                }
            }
        } else {
            char *tl = g_strdup_printf("%" G_GUINT64_FORMAT " of %" G_GUINT64_FORMAT " items", d, t);
            line = tl;
            g_free(tl);
        }
        if (write_line) gtk_label_set_text(GTK_LABEL(j->label2), line.c_str());
        if (j->bytes_mode()) {
            char *fl = g_strdup_printf("Item %" G_GUINT64_FORMAT " of %" G_GUINT64_FORMAT,
                                       std::min<guint64>(j->items_done, j->items_total), static_cast<guint64>(j->items_total));
            gtk_label_set_text(GTK_LABEL(j->label_files), fl);
            g_free(fl);
        }
    }

    bool want_prompt;
    bool showing;
    {
        std::lock_guard<std::mutex> lk(j->mu);
        want_prompt = j->prompt_pending && !j->prompt_showing;
        showing = j->prompt_showing;
    }
    if (want_prompt) j->show_prompt();

    if (j->finished && !showing && !want_prompt) {
        j->finish();
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

void Job::show_prompt() {
    taskbar::restore(GTK_WINDOW(win));               // minimised: a question needs the window
    std::string title, msg;
    std::vector<std::string> choices;
    {
        std::lock_guard<std::mutex> lk(mu);
        prompt_showing = true;
        title = p_title;
        msg = p_msg;
        choices = p_choices;
    }
    int last = static_cast<int>(choices.size()) - 1;
    choose(GTK_WINDOW(win), title, msg, choices, last, choices.size() > 1 ? 1 : 0, [this, last](int idx) {
        std::lock_guard<std::mutex> lk(mu);
        p_answer = idx >= 0 ? idx : last;      // closing the dialog = Cancel
        prompt_showing = false;
        cv.notify_all();
    });
}

void Job::finish() {
    if (thread.joinable()) thread.join();
    gtk_window_destroy(GTK_WINDOW(win));
    after_dialog();
    if (g_copy_running == this) {              // the next one in the queue starts
        g_copy_running = nullptr;
        if (!g_copy_queue.empty()) {
            Job *next = g_copy_queue.front();
            g_copy_queue.pop_front();
            next->start_work();
            show_places();
        }
    }

    {   // Undo (Ctrl+Z): what this job did
        undo::Op op{undo::Type::Copy, std::move(undo_items)};
        if (kind == Kind::Move) op.type = undo::Type::Move;
        else if (kind == Kind::Trash) op.type = undo::Type::Trash;
        else if (kind == Kind::Delete) op.type = undo::Type::Delete;
        undo::push(std::move(op));
    }
    GtkWindow *p = parent;
    std::function<void()> fin = on_finished;
    std::string detail;
    size_t n = errors.size();
    for (size_t i = 0; i < n && i < 10; ++i) detail += errors[i] + "\n";
    if (n > 10) detail += "… and " + std::to_string(n - 10) + " more";
    delete this;

    if (n > 0)
        show_message(p, std::to_string(n) + (n == 1 ? " item was skipped" : " items were skipped"), detail);
    if (fin) fin();
}

} // namespace

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

void prompt_text(GtkWindow *parent, const char *title, const char *prompt, const char *initial,
                 std::function<void(const std::string &)> cb, bool allow_empty, const std::string &history,
                 std::shared_ptr<NameOps> ops) {
    ask_text(parent, title, prompt, initial, std::move(cb), allow_empty, history, std::move(ops));
}

void set_underscores(bool on) { g_underscores = on; }
bool underscores() { return g_underscores; }

void set_dialog_closed_hook(std::function<void()> hook) { g_dialog_closed = std::move(hook); }

static std::function<void(GFile *, GFile *)> g_renamed;
void set_renamed_hook(std::function<void(GFile *, GFile *)> hook) { g_renamed = std::move(hook); }

void show_message(GtkWindow *parent, const std::string &title, const std::string &detail, MsgKind kind, bool mono) {
    if (kind == MsgKind::Auto) {                          // told by the words of the heading
        std::string t = title + " | " + detail.substr(0, 80);   // the heading and the start of the details
        for (char &ch : t) ch = static_cast<char>(g_ascii_tolower(ch));
        auto has = [&t](const char *w) { return t.find(w) != std::string::npos; };
        if (has("cannot") || has("can't") || has("failed") || has("not found") || has("invalid") || has("error") ||
            has("could not") || has("not added") || has("not created") || has("not everything") || has("skipped"))
            kind = MsgKind::Error;
        else if (has("nothing") || has("same ") || has("not a ") || has("read-only") || has("not supported"))
            kind = MsgKind::Warning;
        else
            kind = MsgKind::Info;
    }
    const char *icon = "opusfm-msg-info-symbolic", *cls = "info", *bar = "Information";
    switch (kind) {
    case MsgKind::Error:   icon = "opusfm-msg-error-symbolic";   cls = "error";   bar = "Error";   break;
    case MsgKind::Warning: icon = "opusfm-msg-warning-symbolic"; cls = "warning"; bar = "Warning"; break;
    case MsgKind::Success: icon = "opusfm-msg-done-symbolic";    cls = "success"; bar = "Done";    break;
    default: break;
    }
    // the title bar says the kind, the window the heading (bold) and the details below it
    choose(parent, title, detail, {"OK"}, 0, 0, [](int) {}, bar, true, nullptr, false, icon, cls, mono);
}

void ask(GtkWindow *parent, const std::string &wtitle, const std::string &question,
         const std::vector<std::string> &buttons, int cancel_idx, int default_idx, std::function<void(int)> cb) {
    choose(parent, question, "", buttons, cancel_idx, default_idx, std::move(cb), wtitle, false);
}

void ask_with(GtkWindow *parent, const std::string &wtitle, const std::string &question, GtkWidget *body,
              const std::vector<std::string> &buttons, int cancel_idx, int default_idx, std::function<void(int)> cb) {
    choose(parent, question, "", buttons, cancel_idx, default_idx, std::move(cb), wtitle, true, body);
}

void start(Kind kind, std::vector<GFile *> sources, GFile *dest_dir, GtkWindow *parent,
           std::function<void()> on_finished) {
    auto *job = new Job(kind, std::move(sources), dest_dir, parent, std::move(on_finished));

    if (job->sources.empty()) { delete job; return; }

    if (job->bytes_mode()) {
        if (!dest_dir) { show_message(parent, "No destination", "There is no target directory."); delete job; return; }
        for (GFile *f : job->sources) {
            GFile *par = g_file_get_parent(f);
            bool same = par && g_file_equal(par, dest_dir);
            g_clear_object(&par);
            if (same) {
                show_message(parent, "Same directory",
                             "Source and destination are the same directory.\nChoose a different target panel.");
                delete job;
                return;
            }
        }
    }

    size_t n = job->sources.size();
    std::string title, detail, action;
    switch (kind) {
    case Kind::Copy:   title = "Copy " + items_word(n) + "?";            action = "Copy";   break;
    case Kind::Move:   title = "Move " + items_word(n) + "?";            action = "Move";   break;
    case Kind::Delete: title = "Delete " + items_word(n) + " permanently?"; action = "Delete"; break;
    case Kind::Trash:  title = "Move " + items_word(n) + " to trash?";   action = "Trash";  break;
    }
    // the content: where to (Copy / Move) and a table of the entries with their sizes (folders measured meanwhile)
    GtkWidget *body = confirm_body(kind, job->sources, dest_dir);

    bool dangerous = kind == Kind::Delete;
    const char *wt = kind == Kind::Copy ? "Copy" : kind == Kind::Move ? "Move" : kind == Kind::Delete ? "Delete" : "Move to trash";
    choose(parent, title, detail, {"Cancel", action}, 0, dangerous ? 0 : 1, [job](int idx) {
        if (idx == 1) job->launch();
        else delete job;
    }, wt, true, body, kind == Kind::Delete || kind == Kind::Trash);
}

void copy_as(GFile *src, const std::string &new_name, GFile *dest_dir, GtkWindow *parent,
             std::function<void()> on_finished, Kind kind) {
    if (new_name.empty() || new_name.find('/') != std::string::npos || new_name == "." || new_name == "..") {
        show_message(parent, "Invalid name", "A name cannot contain '/' or be '.' or '..'.");
        return;
    }
    GFile *target = g_file_get_child(dest_dir, new_name.c_str());
    bool same = g_file_equal(src, target);
    g_object_unref(target);
    if (same) {
        show_message(parent, "Same file", "Choose a name that differs from the original, or another target folder.");
        return;
    }
    std::vector<GFile *> v{G_FILE(g_object_ref(src))};
    auto *job = new Job(kind, std::move(v), dest_dir, parent, std::move(on_finished));
    job->target_name = new_name;
    job->launch();
}

void make_directory(GFile *parent_dir, GtkWindow *parent, std::function<void()> on_done) {
    std::shared_ptr<GFile> hold(G_FILE(g_object_ref(parent_dir)), g_object_unref);
    ask_text(parent, "New directory", "Name of the new directory:", "",
             [hold, parent, on_done](const std::string &name) {
        if (name.find('/') != std::string::npos || name == "." || name == "..") {
            show_message(parent, "Invalid name", "A name cannot contain '/' or be '.' or '..'.");
            return;
        }
        GFile *child = g_file_get_child_for_display_name(hold.get(), name.c_str(), nullptr);
        GError *err = nullptr;
        if (!child || !g_file_make_directory(child, nullptr, &err)) {
            show_message(parent, "Cannot create directory", err ? err->message : "Invalid name");
        } else {
            gchar *u = g_file_get_uri(child);
            undo::push({undo::Type::Mkdir, {{"", u}}});
            g_free(u);
        }
        g_clear_error(&err);
        g_clear_object(&child);
        if (on_done) on_done();
    });
}

// Renames `file` to `name` (with undo); false: the name could not be used (a message said why).
bool do_rename(GFile *file, const std::string &name, GtkWindow *parent) {
    if (name.find('/') != std::string::npos || name == "." || name == "..") {
        show_message(parent, "Invalid name", "A name cannot contain '/' or be '.' or '..'.");
        return false;
    }
    char *base = g_file_get_basename(file);
    bool same = base && name == base;                    // Enter on the name as it was: nothing to do
    g_free(base);
    if (same) return true;
    GError *err = nullptr;
    gchar *before = g_file_get_uri(file);
    GFile *res = g_file_set_display_name(file, name.c_str(), nullptr, &err);
    bool ok = res != nullptr;
    if (!res) {
        show_message(parent, "Cannot rename", err ? err->message : "Unknown error");
    } else if (!g_file_equal(res, file)) {
        gchar *after = g_file_get_uri(res);
        undo::push({undo::Type::Rename, {{before, after}}});
        g_free(after);
        if (g_renamed) g_renamed(file, res);
    }
    g_free(before);
    g_clear_error(&err);
    g_clear_object(&res);
    return ok;
}

void rename_file(GFile *file, GtkWindow *parent, std::function<void(const std::string &)> on_done) {
    std::shared_ptr<GFile> hold(G_FILE(g_object_ref(file)), g_object_unref);
    char *base = g_file_get_basename(file);
    ask_text(parent, "Rename", "New name:", base ? base : "",
             [hold, parent, on_done](const std::string &name) {
        bool ok = do_rename(hold.get(), name, parent);
        if (on_done) on_done(ok ? name : std::string());   // the new name: the lister's cursor goes onto it
    });
    g_free(base);
}

// Several files one after another: "Rename (2 of 3)", Enter renames and goes on to the next (the name as it was:
// left as it is); Cancel / Esc ends the row (the files renamed so far stay so).
struct RenameRow {
    std::shared_ptr<NameOps> ops = std::make_shared<NameOps>();   // the letters buttons that are on
    std::vector<GFile *> files;
    size_t at = 0;
    GtkWindow *parent = nullptr;
    std::function<void(const std::string &)> done;
    ~RenameRow() { for (GFile *f : files) g_object_unref(f); }
};

void rename_next(const std::shared_ptr<RenameRow> &row) {
    if (row->at >= row->files.size()) return;
    GFile *f = row->files[row->at];
    char *base = g_file_get_basename(f);
    std::string title = "Rename (" + std::to_string(row->at + 1) + " of " + std::to_string(row->files.size()) + ")";
    ask_text(row->parent, title.c_str(), "New name:", base ? base : "", [row, f](const std::string &name) {
        bool ok = do_rename(f, name, row->parent);
        if (row->done) row->done(ok ? name : std::string());   // the lister shows the new name at once
        if (!ok) return;                                 // a message said why: the row ends there
        ++row->at;
        // the next one when this dialog has gone
        g_idle_add_once([](gpointer p) {
            std::unique_ptr<std::shared_ptr<RenameRow>> r(static_cast<std::shared_ptr<RenameRow> *>(p));
            rename_next(*r);
        }, new std::shared_ptr<RenameRow>(row));
    }, false, "", row->ops);
    g_free(base);
}

void rename_files(const std::vector<GFile *> &files, GtkWindow *parent, std::function<void(const std::string &)> on_done) {
    auto row = std::make_shared<RenameRow>();
    for (GFile *f : files) row->files.push_back(G_FILE(g_object_ref(f)));
    row->parent = parent;
    row->done = std::move(on_done);
    rename_next(row);
}

std::vector<std::string> history_load(const std::string &key) { return hist_load(key); }
void history_save(const std::string &key, const std::string &answer) { hist_save(key, answer); }

} // namespace fileops
