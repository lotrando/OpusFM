// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika

#include "mdview.hh"
#include "dlgframe.hh"
#include "winsize.hh"
#ifdef HAVE_GTKSOURCEVIEW
#include "syntaxtheme.hh"
#include <gtksourceview/gtksource.h>
#endif

#include <algorithm>
#include <cstring>
#include <initializer_list>
#include <map>
#include <utility>
#include <string>
#include <vector>

namespace mdview {

namespace {

constexpr size_t kMaxFile = 4 * 1024 * 1024;

struct View {
    GtkWidget *win = nullptr, *text = nullptr;
    GtkTextBuffer *buf = nullptr;
    std::vector<std::pair<GtkTextTag *, std::string>> links;      // link tag -> address
    std::map<std::string, GtkTextMark *> anchors;                 // heading slug -> position (for #links)
    std::string dir;                                              // folder of the file (relative links)
    bool syntax = false;                                          // code blocks coloured like the editor (Claude tab)
};

void open_file(GtkWindow *parent, const std::string &path);      // defined below

std::string g_code_family = "monospace";        // the family of code, tables (set_code_font)
CodeSave g_code_save;                            // the save button of code blocks (set_code_save)

void make_tags(GtkTextBuffer *b) {
    const char *mono = g_code_family.c_str();
    gtk_text_buffer_create_tag(b, "h1", "scale", 1.9, "weight", PANGO_WEIGHT_BOLD, "pixels-above-lines", 14, "pixels-below-lines", 6, nullptr);
    gtk_text_buffer_create_tag(b, "h2", "scale", 1.5, "weight", PANGO_WEIGHT_BOLD, "pixels-above-lines", 12, "pixels-below-lines", 4, nullptr);
    gtk_text_buffer_create_tag(b, "h3", "scale", 1.25, "weight", PANGO_WEIGHT_BOLD, "pixels-above-lines", 10, "pixels-below-lines", 3, nullptr);
    gtk_text_buffer_create_tag(b, "h4", "scale", 1.1, "weight", PANGO_WEIGHT_BOLD, "pixels-above-lines", 8, nullptr);
    gtk_text_buffer_create_tag(b, "bold", "weight", PANGO_WEIGHT_BOLD, nullptr);
    gtk_text_buffer_create_tag(b, "italic", "style", PANGO_STYLE_ITALIC, nullptr);
    gtk_text_buffer_create_tag(b, "code", "family", mono, "background", "#80808030", nullptr);
    gtk_text_buffer_create_tag(b, "block", "family", mono, "paragraph-background", "#80808030",
                               "left-margin", 26, "right-margin", 14, "pixels-above-lines", 2, "pixels-below-lines", 2,
                               "pixels-inside-wrap", 1, nullptr);
    gtk_text_buffer_create_tag(b, "gap", "size-points", 4.0, nullptr);
    gtk_text_buffer_create_tag(b, "table", "family", mono, "left-margin", 20, "wrap-mode", GTK_WRAP_NONE,
                               "pixels-above-lines", 0, "pixels-below-lines", 0, nullptr);
    gtk_text_buffer_create_tag(b, "tablehead", "weight", PANGO_WEIGHT_BOLD, nullptr);
    gtk_text_buffer_create_tag(b, "tableline", "foreground", "#808080", nullptr);
    gtk_text_buffer_create_tag(b, "quote", "left-margin", 34, "right-margin", 20, "paragraph-background", "#3584e41c",
                               "style", PANGO_STYLE_ITALIC, "pixels-above-lines", 1, "pixels-below-lines", 1, nullptr);
    gtk_text_buffer_create_tag(b, "list", "left-margin", 28, "indent", -14, nullptr);
    gtk_text_buffer_create_tag(b, "rule", "foreground", "#808080", nullptr);
    gtk_text_buffer_create_tag(b, "strike", "strikethrough", TRUE, nullptr);
}

void insert(GtkTextBuffer *b, const std::string &s, std::initializer_list<const char *> tags) {
    GtkTextIter it;
    gtk_text_buffer_get_end_iter(b, &it);
    GtkTextMark *start = gtk_text_buffer_create_mark(b, nullptr, &it, TRUE);
    gtk_text_buffer_insert(b, &it, s.c_str(), static_cast<int>(s.size()));
    GtkTextIter a, e;
    gtk_text_buffer_get_iter_at_mark(b, &a, start);
    gtk_text_buffer_get_end_iter(b, &e);
    for (const char *t : tags) gtk_text_buffer_apply_tag_by_name(b, t, &a, &e);
    gtk_text_buffer_delete_mark(b, start);
}

// **bold**, *italic*, _italic_, `code`, ~~strike~~, [text](address), ![alt](address)
void inline_text(View *v, const std::string &line, std::vector<const char *> base) {
    GtkTextBuffer *b = v->buf;
    std::string plain;
    auto flush = [&] {
        if (plain.empty()) return;
        GtkTextIter it;
        gtk_text_buffer_get_end_iter(b, &it);
        GtkTextMark *m = gtk_text_buffer_create_mark(b, nullptr, &it, TRUE);
        gtk_text_buffer_insert(b, &it, plain.c_str(), static_cast<int>(plain.size()));
        GtkTextIter a, e;
        gtk_text_buffer_get_iter_at_mark(b, &a, m);
        gtk_text_buffer_get_end_iter(b, &e);
        for (const char *t : base) gtk_text_buffer_apply_tag_by_name(b, t, &a, &e);
        gtk_text_buffer_delete_mark(b, m);
        plain.clear();
    };
    auto emit = [&](const std::string &s, const char *extra) {
        flush();
        std::vector<const char *> save = base;
        base.push_back(extra);
        plain = s;
        flush();
        base = save;
    };
    size_t i = 0, n = line.size();
    while (i < n) {
        char c = line[i];
        if (c == '\\' && i + 1 < n) { plain += line[i + 1]; i += 2; continue; }
        if (c == '`') {
            size_t e = line.find('`', i + 1);
            if (e != std::string::npos) { emit(line.substr(i + 1, e - i - 1), "code"); i = e + 1; continue; }
        }
        if ((c == '*' || c == '_') && i + 1 < n && line[i + 1] == c) {
            std::string d(2, c);
            size_t e = line.find(d, i + 2);
            if (e != std::string::npos && e > i + 2) { emit(line.substr(i + 2, e - i - 2), "bold"); i = e + 2; continue; }
        }
        if ((c == '*' || c == '_') && i + 1 < n && line[i + 1] != ' ' && (c == '*' || i == 0 || !g_ascii_isalnum(line[i - 1]))) {
            size_t e = line.find(c, i + 1);
            if (e != std::string::npos && e > i + 1 && line[e - 1] != ' ') { emit(line.substr(i + 1, e - i - 1), "italic"); i = e + 1; continue; }
        }
        if (c == '~' && i + 1 < n && line[i + 1] == '~') {
            size_t e = line.find("~~", i + 2);
            if (e != std::string::npos) { emit(line.substr(i + 2, e - i - 2), "strike"); i = e + 2; continue; }
        }
        if (c == '!' && i + 1 < n && line[i + 1] == '[') {
            size_t e = line.find(']', i + 2);
            if (e != std::string::npos && e + 1 < n && line[e + 1] == '(') {
                size_t close = line.find(')', e + 2);
                if (close != std::string::npos) { emit("[image: " + line.substr(i + 2, e - i - 2) + "]", "italic"); i = close + 1; continue; }
            }
        }
        if (c == '[') {
            size_t e = line.find(']', i + 1);
            if (e != std::string::npos && e + 1 < n && line[e + 1] == '(') {
                size_t close = line.find(')', e + 2);
                if (close != std::string::npos) {
                    flush();
                    std::string label = line.substr(i + 1, e - i - 1), url = line.substr(e + 2, close - e - 2);
                    GtkTextTag *t = gtk_text_buffer_create_tag(b, nullptr, "foreground", "#3584e4",
                                                               "underline", PANGO_UNDERLINE_SINGLE, nullptr);
                    v->links.emplace_back(t, url);
                    GtkTextIter it;
                    gtk_text_buffer_get_end_iter(b, &it);
                    GtkTextMark *m = gtk_text_buffer_create_mark(b, nullptr, &it, TRUE);
                    gtk_text_buffer_insert(b, &it, label.c_str(), static_cast<int>(label.size()));
                    GtkTextIter a, en;
                    gtk_text_buffer_get_iter_at_mark(b, &a, m);
                    gtk_text_buffer_get_end_iter(b, &en);
                    gtk_text_buffer_apply_tag(b, t, &a, &en);
                    for (const char *bt : base) gtk_text_buffer_apply_tag_by_name(b, bt, &a, &en);
                    gtk_text_buffer_delete_mark(b, m);
                    i = close + 1;
                    continue;
                }
            }
        }
        plain += c;
        ++i;
    }
    flush();
}

std::string trim_left(const std::string &s, size_t *indent = nullptr) {
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    if (indent) *indent = i;
    return s.substr(i);
}

bool is_rule(const std::string &t) {
    if (t.size() < 3) return false;
    char c = t[0];
    if (c != '-' && c != '*' && c != '_') return false;
    for (char x : t) if (x != c && x != ' ') return false;
    return true;
}

void ensure_css() {
    static bool done = false;
    if (done) return;
    done = true;
    GtkCssProvider *cp = gtk_css_provider_new();
    gtk_css_provider_load_from_string(cp,
        ".md-table { border-left: 1px solid alpha(currentColor, 0.30); border-top: 1px solid alpha(currentColor, 0.30); }\n"
        ".md-cell { border-right: 1px solid alpha(currentColor, 0.30); border-bottom: 1px solid alpha(currentColor, 0.30); padding: 5px 12px; }\n"
        ".md-head { font-weight: bold; background: alpha(currentColor, 0.10); }\n"
        ".md-code { background: alpha(currentColor, 0.10); border-radius: 6px; padding: 12px 18px; font-family: monospace; }\n"
        ".md-quote { background: rgba(53, 132, 228, 0.12); border-left: 4px solid #3584e4; border-radius: 0 6px 6px 0;"
        " padding: 10px 18px; font-style: italic; }\n");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(cp);
}

// A widget on a line of its own (a table, a code block, a quote), with a little air above and below.
void insert_widget(View *v, GtkWidget *w) {
    insert(v->buf, "\n", {"gap"});
    GtkTextIter it;
    gtk_text_buffer_get_end_iter(v->buf, &it);
    GtkTextChildAnchor *anchor = gtk_text_buffer_create_child_anchor(v->buf, &it);
    gtk_text_view_add_child_at_anchor(GTK_TEXT_VIEW(v->text), w, anchor);
    insert(v->buf, "\n", {});
    insert(v->buf, "\n", {"gap"});
}

// Code block / quote: a label in a padded box; the padding is real, so the text never touches the edge.
void insert_box(View *v, const std::vector<std::string> &lines, const char *css_class, int max_chars) {
    ensure_css();
    std::string text;
    int longest = 1;
    for (size_t i = 0; i < lines.size(); ++i) {
        text += lines[i];
        if (i + 1 < lines.size()) text += "\n";
        longest = std::max(longest, static_cast<int>(g_utf8_strlen(lines[i].c_str(), -1)));
    }
    GtkWidget *l = gtk_label_new(text.c_str());
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    gtk_label_set_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(l), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_selectable(GTK_LABEL(l), TRUE);
    gtk_label_set_width_chars(GTK_LABEL(l), std::min(longest, max_chars));
    gtk_label_set_max_width_chars(GTK_LABEL(l), max_chars);
    gtk_widget_set_halign(l, GTK_ALIGN_START);
    gtk_widget_add_css_class(l, css_class);
    if (strcmp(css_class, "md-code") == 0) {               // code blocks in the code font (Settings: font_code)
        PangoAttrList *al = pango_attr_list_new();
        pango_attr_list_insert(al, pango_attr_family_new(g_code_family.c_str()));
        gtk_label_set_attributes(GTK_LABEL(l), al);
        pango_attr_list_unref(al);
    }
    insert_widget(v, l);
}

// A code block with the colours of the editor (GtkSourceView, the scheme of Settings) in a rounded frame; the
// language from the fence (```html, ```py …). Without GtkSourceView: the plain box. Made empty, the text set with
// code_set_text (also again and again while Claude writes it).
GtkWidget *make_code(const std::string &lang_tag) {
    ensure_css();
#ifdef HAVE_GTKSOURCEVIEW
    GtkSourceBuffer *sb = gtk_source_buffer_new(nullptr);
    GtkSourceLanguageManager *lm = gtk_source_language_manager_get_default();
    std::string tag = lang_tag;
    static const std::map<std::string, std::string> alias = {
        {"javascript", "js"}, {"typescript", "ts"}, {"python", "py"}, {"bash", "sh"}, {"shell", "sh"}, {"zsh", "sh"},
        {"console", "sh"}, {"c++", "cpp"}, {"markdown", "md"}, {"yml", "yaml"}, {"rust", "rs"}, {"golang", "go"}};
    if (auto a = alias.find(tag); a != alias.end()) tag = a->second;
    GtkSourceLanguage *lang = tag.empty() ? nullptr : gtk_source_language_manager_get_language(lm, tag.c_str());
    if (!lang && !tag.empty()) lang = gtk_source_language_manager_guess_language(lm, ("x." + tag).c_str(), nullptr);
    if (lang) gtk_source_buffer_set_language(sb, lang);
    gtk_source_buffer_set_highlight_syntax(sb, TRUE);
    gtk_source_buffer_set_highlight_matching_brackets(sb, FALSE);   // read only: no cursor, no bracket pairs
    GtkSettings *gs = gtk_settings_get_default();
    gboolean prefer = FALSE;
    gchar *theme = nullptr;
    g_object_get(gs, "gtk-application-prefer-dark-theme", &prefer, "gtk-theme-name", &theme, nullptr);
    bool dark = prefer || (theme && g_strrstr(theme, "ark"));
    g_free(theme);
    GtkSourceStyleScheme *scheme = syntaxtheme::scheme(dark);
    if (scheme) gtk_source_buffer_set_style_scheme(sb, scheme);
    gtk_text_buffer_create_tag(GTK_TEXT_BUFFER(sb), "opusfm-code-family", "family", g_code_family.c_str(), nullptr);
    GtkWidget *sv = gtk_source_view_new_with_buffer(sb);
    g_object_unref(sb);
    gtk_text_view_set_editable(GTK_TEXT_VIEW(sv), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(sv), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(sv), TRUE);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(sv), 16);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(sv), 16);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(sv), 10);
    gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(sv), 10);
    // a text view in another text view does not ask for its text's size by itself: measured with the code font
    PangoLayout *pl = gtk_widget_create_pango_layout(sv, "MMMMMMMMMM");
    PangoFontDescription *fd = pango_font_description_copy(pango_context_get_font_description(gtk_widget_get_pango_context(sv)));
    pango_font_description_set_family(fd, g_code_family.c_str());
    pango_layout_set_font_description(pl, fd);
    pango_font_description_free(fd);
    int w10 = 0, line_h = 0;
    pango_layout_get_pixel_size(pl, &w10, &line_h);
    g_object_unref(pl);
    std::string bg = "alpha(currentColor, 0.08)";
    if (scheme)
        if (GtkSourceStyle *st = gtk_source_style_scheme_get_style(scheme, "text")) {
            gchar *c = nullptr;
            gboolean set = FALSE;
            g_object_get(st, "background", &c, "background-set", &set, nullptr);
            if (set && c && *c) bg = c;
            g_free(c);
        }
    static GtkCssProvider *cp = nullptr;                 // the colour of the chosen scheme (it may change in Settings)
    if (!cp) {
        cp = gtk_css_provider_new();
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
    }
    std::string css = ".md-codebox { background: " + bg + "; border-radius: 12px; border: 1px solid alpha(currentColor, 0.16); }\n"
                      ".md-codebox textview, .md-codebox textview text { background: transparent; }\n"
                      ".md-codesave { min-width: 28px; min-height: 28px; padding: 2px; border-radius: 8px; opacity: .55; }\n"
                      ".md-codesave:hover { opacity: 1; background: alpha(currentColor, .14); }\n";
    gtk_css_provider_load_from_string(cp, css.c_str());
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(box, "md-codebox");
    gtk_widget_set_overflow(box, GTK_OVERFLOW_HIDDEN);
    gtk_box_append(GTK_BOX(box), sv);
    // the extension of a file of this code: the language's first file pattern (*.py → py), else the fence's word
    std::string ext;
    if (lang)
        if (gchar **globs = gtk_source_language_get_globs(lang)) {
            for (gchar **g = globs; *g && ext.empty(); ++g)
                if (g_str_has_prefix(*g, "*.") && !strpbrk(*g + 2, "*?[")) ext = *g + 2;
            g_strfreev(globs);
        }
    if (ext.empty() && !tag.empty() && tag.size() <= 8 &&
        std::all_of(tag.begin(), tag.end(), [](char c) { return g_ascii_isalnum(c); }))
        ext = tag;
    if (ext.empty()) ext = "txt";
    GtkWidget *code = box;
    if (g_code_save) {                                  // copy and save buttons in the top right corner, over the code
        gtk_text_view_set_right_margin(GTK_TEXT_VIEW(sv), 76);
        GtkWidget *ov = gtk_overlay_new();
        gtk_overlay_set_child(GTK_OVERLAY(ov), box);
        GtkWidget *btns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
        gtk_widget_set_halign(btns, GTK_ALIGN_END);
        gtk_widget_set_valign(btns, GTK_ALIGN_START);
        gtk_widget_set_margin_top(btns, 6);
        gtk_widget_set_margin_end(btns, 6);
        GtkWidget *cb = gtk_button_new_from_icon_name("opusfm-copy-symbolic");
        gtk_widget_add_css_class(cb, "flat");
        gtk_widget_add_css_class(cb, "md-codesave");
        gtk_widget_set_tooltip_text(cb, "Copy the code");
        g_object_set_data(G_OBJECT(cb), "opusfm-sv", sv);
        g_signal_connect(cb, "clicked", G_CALLBACK(+[](GtkButton *btn, gpointer) {
            GtkWidget *view = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(btn), "opusfm-sv"));
            GtkTextBuffer *tb = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
            GtkTextIter a;
            GtkTextIter e;
            gtk_text_buffer_get_bounds(tb, &a, &e);
            gchar *t = gtk_text_buffer_get_text(tb, &a, &e, FALSE);
            gdk_clipboard_set_text(gtk_widget_get_clipboard(GTK_WIDGET(btn)), t);
            g_free(t);
            gtk_button_set_icon_name(btn, "opusfm-msg-done-symbolic");      // a tick for a moment: copied
            gtk_widget_set_tooltip_text(GTK_WIDGET(btn), "Copied");
            g_object_ref(btn);
            g_timeout_add(1400, [](gpointer p) -> gboolean {
                GtkButton *bb = GTK_BUTTON(p);
                gtk_button_set_icon_name(bb, "opusfm-copy-symbolic");
                gtk_widget_set_tooltip_text(GTK_WIDGET(bb), "Copy the code");
                g_object_unref(bb);
                return G_SOURCE_REMOVE;
            }, btn);
        }), nullptr);
        gtk_box_append(GTK_BOX(btns), cb);
        GtkWidget *b = gtk_button_new_from_icon_name("opusfm-download-symbolic");
        gtk_widget_add_css_class(b, "flat");
        gtk_widget_add_css_class(b, "md-codesave");
        gtk_widget_set_tooltip_text(b, ("Save as a file (." + ext + ")…").c_str());
        gtk_box_append(GTK_BOX(btns), b);
        gtk_overlay_add_overlay(GTK_OVERLAY(ov), btns);
        g_object_set_data_full(G_OBJECT(b), "opusfm-ext", g_strdup(ext.c_str()), g_free);
        g_object_set_data(G_OBJECT(b), "opusfm-sv", sv);
        g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton *btn, gpointer) {
            GtkWidget *view = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(btn), "opusfm-sv"));
            GtkTextBuffer *tb = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
            GtkTextIter a;
            GtkTextIter e;
            gtk_text_buffer_get_bounds(tb, &a, &e);
            gchar *t = gtk_text_buffer_get_text(tb, &a, &e, FALSE);
            std::string text = t;
            g_free(t);
            if (!text.empty() && text.back() != '\n') text += '\n';
            if (g_code_save) g_code_save(GTK_WIDGET(btn), text, static_cast<const char *>(g_object_get_data(G_OBJECT(btn), "opusfm-ext")));
        }), nullptr);
        code = ov;
    }
    gtk_widget_set_halign(code, GTK_ALIGN_START);
    g_object_set_data(G_OBJECT(code), "opusfm-sv", sv);
    g_object_set_data(G_OBJECT(code), "opusfm-w10", GINT_TO_POINTER(w10));
    g_object_set_data(G_OBJECT(code), "opusfm-lh", GINT_TO_POINTER(line_h));
    g_object_set_data(G_OBJECT(code), "opusfm-rm", GINT_TO_POINTER(gtk_text_view_get_right_margin(GTK_TEXT_VIEW(sv))));
    return code;
#else
    (void)lang_tag;
    GtkWidget *l = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    gtk_label_set_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(l), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_selectable(GTK_LABEL(l), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(l), 120);
    gtk_widget_set_halign(l, GTK_ALIGN_START);
    gtk_widget_add_css_class(l, "md-code");
    PangoAttrList *al = pango_attr_list_new();
    pango_attr_list_insert(al, pango_attr_family_new(g_code_family.c_str()));
    gtk_label_set_attributes(GTK_LABEL(l), al);
    pango_attr_list_unref(al);
    return l;
#endif
}

void set_code(GtkWidget *code, const std::string &text) {
    int longest = 1, lines = 1;
    size_t pos = 0;
    while (true) {
        size_t nl = text.find('\n', pos);
        std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        longest = std::max(longest, static_cast<int>(g_utf8_strlen(line.c_str(), -1)));
        if (nl == std::string::npos) break;
        ++lines;
        pos = nl + 1;
    }
#ifdef HAVE_GTKSOURCEVIEW
    GtkWidget *sv = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(code), "opusfm-sv"));
    if (!sv) return;
    GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(sv));
    gtk_text_buffer_set_text(b, text.c_str(), -1);
    GtkTextIter a, e;
    gtk_text_buffer_get_bounds(b, &a, &e);
    gtk_text_buffer_apply_tag_by_name(b, "opusfm-code-family", &a, &e);
    int w10 = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(code), "opusfm-w10"));
    int line_h = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(code), "opusfm-lh"));
    int rm = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(code), "opusfm-rm"));
    int width = (w10 * std::min(longest, 120) + 9) / 10 + 16 + rm + 8;  // as wide as its longest line, at most 120
    if (longest > 120) {                                               // characters (longer lines wrap)
        gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(sv), GTK_WRAP_WORD_CHAR);
        gtk_widget_set_size_request(sv, width, -1);
    } else {
        gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(sv), GTK_WRAP_NONE);
        gtk_widget_set_size_request(sv, width, lines * line_h + 20 + 4);
    }
#else
    gtk_label_set_text(GTK_LABEL(code), text.c_str());
    gtk_label_set_width_chars(GTK_LABEL(code), std::min(longest, 120));
#endif
}

void insert_code(View *v, const std::vector<std::string> &lines, const std::string &lang_tag) {
    if (!v->syntax) { insert_box(v, lines, "md-code", 120); return; }
    std::string text;
    for (size_t i = 0; i < lines.size(); ++i) {
        text += lines[i];
        if (i + 1 < lines.size()) text += "\n";
    }
    GtkWidget *w = make_code(lang_tag);
    set_code(w, text);
    insert_widget(v, w);
}

// Table cells are plain text: drop ** ` ~~ and the link syntax.
std::string strip_marks(std::string s) {
    for (const char *m : {"**", "__", "`", "~~"}) {
        size_t p;
        while ((p = s.find(m)) != std::string::npos) s.erase(p, strlen(m));
    }
    size_t a;
    while ((a = s.find('[')) != std::string::npos) {      // [text](url) -> text
        size_t e = s.find(']', a), c = e == std::string::npos ? e : s.find(')', e);
        if (e == std::string::npos || c == std::string::npos || e + 1 >= s.size() || s[e + 1] != '(') break;
        s = s.substr(0, a) + s.substr(a + 1, e - a - 1) + s.substr(c + 1);
    }
    return s;
}

std::vector<std::string> split_row(const std::string &line) {
    std::string t = trim_left(line);
    while (!t.empty() && (t.back() == ' ' || t.back() == '\r')) t.pop_back();
    if (!t.empty() && t[0] == '|') t.erase(0, 1);
    if (!t.empty() && t.back() == '|') t.pop_back();
    std::vector<std::string> cells;
    std::string cur;
    for (size_t i = 0; i < t.size(); ++i) {
        if (t[i] == '\\' && i + 1 < t.size() && t[i + 1] == '|') { cur += '|'; ++i; }
        else if (t[i] == '|') { cells.push_back(cur); cur.clear(); }
        else cur += t[i];
    }
    cells.push_back(cur);
    for (auto &c : cells) {
        size_t a = c.find_first_not_of(' '), z = c.find_last_not_of(' ');
        c = a == std::string::npos ? "" : strip_marks(c.substr(a, z - a + 1));
    }
    return cells;
}

bool is_separator_row(const std::vector<std::string> &cells) {
    if (cells.empty()) return false;
    for (const auto &c : cells) {
        if (c.empty()) return false;
        for (char x : c) if (x != '-' && x != ':') return false;
    }
    return true;
}

// A table is a real grid of labels placed into the text (a child anchor): the columns fit their
// content, long cells wrap, the header is bold.
void render_table(View *v, const std::vector<std::string> &lines) {
    ensure_css();
    std::vector<std::vector<std::string>> rows;
    std::vector<char> align;                          // l, r, c
    bool header = false;
    for (size_t i = 0; i < lines.size(); ++i) {
        auto cells = split_row(lines[i]);
        if (i == 1 && is_separator_row(cells)) {
            for (const auto &c : cells)
                align.push_back(c.back() == ':' ? (c.front() == ':' ? 'c' : 'r') : 'l');
            header = true;
            continue;
        }
        rows.push_back(cells);
    }
    size_t cols = 0;
    for (const auto &r : rows) cols = std::max(cols, r.size());
    if (!cols) return;
    align.resize(cols, 'l');

    // Every column is at least as wide as its widest cell (up to 32 characters; longer cells wrap).
    std::vector<int> colw(cols, 4);
    for (const auto &r : rows)
        for (size_t c = 0; c < r.size(); ++c)
            colw[c] = std::max(colw[c], std::min(32, static_cast<int>(g_utf8_strlen(r[c].c_str(), -1))));

    GtkWidget *grid = gtk_grid_new();
    gtk_widget_add_css_class(grid, "md-table");
    gtk_widget_set_halign(grid, GTK_ALIGN_START);
    for (size_t r = 0; r < rows.size(); ++r)
        for (size_t c = 0; c < cols; ++c) {
            GtkWidget *l = gtk_label_new(c < rows[r].size() ? rows[r][c].c_str() : "");
            gtk_label_set_xalign(GTK_LABEL(l), align[c] == 'r' ? 1.0f : align[c] == 'c' ? 0.5f : 0.0f);
            gtk_label_set_wrap(GTK_LABEL(l), TRUE);
            gtk_label_set_wrap_mode(GTK_LABEL(l), PANGO_WRAP_WORD_CHAR);
            gtk_label_set_width_chars(GTK_LABEL(l), colw[c]);
            gtk_label_set_max_width_chars(GTK_LABEL(l), colw[c]);
            gtk_label_set_selectable(GTK_LABEL(l), TRUE);
            gtk_widget_set_hexpand(l, TRUE);
            gtk_widget_add_css_class(l, "md-cell");
            if (header && r == 0) gtk_widget_add_css_class(l, "md-head");
            gtk_grid_attach(GTK_GRID(grid), l, static_cast<int>(c), static_cast<int>(r), 1, 1);
        }
    insert_widget(v, grid);
}

// GitHub-like heading id: lower case, spaces -> '-', punctuation dropped.
std::string slugify(const std::string &text) {
    gchar *low = g_utf8_strdown(text.c_str(), -1);
    std::string out;
    for (const gchar *p = low; *p; p = g_utf8_next_char(p)) {
        gunichar c = g_utf8_get_char(p);
        if (g_unichar_isalnum(c) || c == '-' || c == '_') out.append(p, g_utf8_next_char(p) - p);
        else if (c == ' ') out += '-';
    }
    g_free(low);
    return out;
}

void render(View *v, const std::string &src) {
    GtkTextBuffer *b = v->buf;
    bool in_code = false, in_quote = false;
    std::vector<std::string> code_lines, quote_lines;
    std::string code_lang;
    auto flush_quote = [&] { if (in_quote) insert_box(v, quote_lines, "md-quote", 100); quote_lines.clear(); in_quote = false; };
    size_t pos = 0;
    while (pos <= src.size()) {
        size_t nl = src.find('\n', pos);
        std::string line = src.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        pos = nl == std::string::npos ? src.size() + 1 : nl + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();

        size_t indent = 0;
        std::string t = trim_left(line, &indent);
        if (in_quote && (t.empty() || t[0] != '>')) flush_quote();
        if (t.rfind("```", 0) == 0 || t.rfind("~~~", 0) == 0) {
            if (in_code) { insert_code(v, code_lines, code_lang); code_lines.clear(); }
            else {                                          // ```html -> "html"
                code_lang = t.substr(3);
                while (!code_lang.empty() && (code_lang.back() == ' ' || code_lang.back() == '\t')) code_lang.pop_back();
                while (!code_lang.empty() && (code_lang[0] == ' ' || code_lang[0] == '`' || code_lang[0] == '~')) code_lang.erase(0, 1);
                if (size_t sp = code_lang.find_first_of(" {"); sp != std::string::npos) code_lang.resize(sp);
                gchar *low = g_ascii_strdown(code_lang.c_str(), -1);
                code_lang = low;
                g_free(low);
            }
            in_code = !in_code;
            continue;
        }
        if (in_code) { code_lines.push_back(line); continue; }
        if (t.empty()) {
            insert(b, "\n", {"gap"});
            continue;
        }
        if (is_rule(t)) { insert(b, std::string(60, '-') + "\n", {"rule"}); continue; }

        size_t h = 0;
        while (h < t.size() && t[h] == '#') ++h;
        if (h >= 1 && h <= 6 && h < t.size() && t[h] == ' ') {
            std::string body = trim_left(t.substr(h));
            const char *tag = h == 1 ? "h1" : h == 2 ? "h2" : h == 3 ? "h3" : "h4";
            {
                GtkTextIter hit;
                gtk_text_buffer_get_end_iter(b, &hit);
                std::string slug = slugify(strip_marks(body));
                if (!slug.empty() && !v->anchors.count(slug))
                    v->anchors[slug] = gtk_text_buffer_create_mark(b, nullptr, &hit, TRUE);
            }
            inline_text(v, body, {tag});
            insert(b, "\n", {tag});
            continue;
        }
        if (t[0] == '>') {
            std::string body = trim_left(t.substr(1));
            if (!body.empty() && body[0] == '>') body = trim_left(body.substr(1));     // nested quote: shown flat
            quote_lines.push_back(strip_marks(body));
            in_quote = true;
            continue;
        }
        if (t.size() > 2 && (t[0] == '-' || t[0] == '*' || t[0] == '+') && t[1] == ' ') {
            std::string body = t.substr(2);
            std::string pad(indent, ' ');
            if (body.rfind("[ ] ", 0) == 0) body = "\xe2\x98\x90 " + body.substr(4);
            else if (body.rfind("[x] ", 0) == 0 || body.rfind("[X] ", 0) == 0) body = "\xe2\x98\x91 " + body.substr(4);
            else body = "\xe2\x80\xa2 " + body;
            inline_text(v, pad + body, {"list"});
            insert(b, "\n", {"list"});
            continue;
        }
        size_t d = 0;
        while (d < t.size() && g_ascii_isdigit(t[d])) ++d;
        if (d > 0 && d + 1 < t.size() && (t[d] == '.' || t[d] == ')') && t[d + 1] == ' ') {
            inline_text(v, std::string(indent, ' ') + t, {"list"});
            insert(b, "\n", {"list"});
            continue;
        }
        if (t[0] == '|') {                                  // a table: all the following lines that start with |
            std::vector<std::string> tl{line};
            while (pos <= src.size()) {
                size_t e = src.find('\n', pos);
                std::string nx = src.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
                if (trim_left(nx).rfind("|", 0) != 0) break;
                tl.push_back(nx);
                pos = e == std::string::npos ? src.size() + 1 : e + 1;
            }
            render_table(v, tl);
            continue;
        }
        if (t.rfind("[![", 0) == 0 && t.back() == ')') continue;   // a badge (a picture from the web as a link): skipped
        inline_text(v, line, {});
        insert(b, "\n", {});
    }
    if (in_code && !code_lines.empty()) insert_code(v, code_lines, code_lang);   // unclosed code block
    flush_quote();
}

// The link (address) under the pointer, or "".
std::string link_at(View *v, double x, double y) {
    GtkTextView *tv = GTK_TEXT_VIEW(v->text);
    int bx, by;
    gtk_text_view_window_to_buffer_coords(tv, GTK_TEXT_WINDOW_WIDGET, static_cast<int>(x), static_cast<int>(y), &bx, &by);
    GtkTextIter it;
    if (!gtk_text_view_get_iter_at_location(tv, &it, bx, by)) return "";
    for (auto &l : v->links)
        if (gtk_text_iter_has_tag(&it, l.first)) return l.second;
    return "";
}

void follow_link(View *v, const std::string &url) {
    if (url.empty()) return;
    if (url[0] == '#') {                                   // a heading in this document
        auto it = v->anchors.find(slugify(url.substr(1)));
        if (it == v->anchors.end()) it = v->anchors.find(url.substr(1));
        if (it != v->anchors.end())
            gtk_text_view_scroll_to_mark(GTK_TEXT_VIEW(v->text), it->second, 0.0, TRUE, 0.0, 0.0);
        return;
    }
    if (url.find("://") != std::string::npos || url.rfind("mailto:", 0) == 0) {      // web, mail, ...
        GError *err = nullptr;
        if (!g_app_info_launch_default_for_uri(url.c_str(), nullptr, &err)) g_clear_error(&err);
        return;
    }
    std::string rel = url.substr(0, url.find('#'));         // a file next to this one
    if (rel.empty()) return;
    gchar *full = g_path_is_absolute(rel.c_str()) ? g_strdup(rel.c_str()) : g_build_filename(v->dir.c_str(), rel.c_str(), nullptr);
    open_file(GTK_WINDOW(v->win), full);
    g_free(full);
}

void on_click(GtkGestureClick *, int, double x, double y, gpointer pv) {
    auto *v = static_cast<View *>(pv);
    if (gtk_text_buffer_get_has_selection(v->buf)) return;          // the user was selecting text
    follow_link(v, link_at(v, x, y));
}

void on_motion(GtkEventControllerMotion *, double x, double y, gpointer pv) {
    auto *v = static_cast<View *>(pv);
    gtk_widget_set_cursor_from_name(v->text, link_at(v, x, y).empty() ? "text" : "pointer");
}

void open_file(GtkWindow *parent, const std::string &path) {
    if (!g_file_test(path.c_str(), G_FILE_TEST_EXISTS)) return;
    if (is_markdown(path)) { open(parent, path); return; }       // another Markdown file: a window of its own
    gchar *uri = g_filename_to_uri(path.c_str(), nullptr, nullptr);
    if (uri) {
        GError *err = nullptr;
        if (!g_app_info_launch_default_for_uri(uri, nullptr, &err)) g_clear_error(&err);
        g_free(uri);
    }
}

}  // namespace

bool is_markdown(const std::string &path) {
    gchar *low = g_ascii_strdown(path.c_str(), -1);
    bool r = g_str_has_suffix(low, ".md") || g_str_has_suffix(low, ".markdown");
    g_free(low);
    return r;
}

namespace {

bool read_source(const std::string &path, std::string *src) {
    gchar *data = nullptr;
    gsize len = 0;
    if (!g_file_get_contents(path.c_str(), &data, &len, nullptr)) return false;
    src->assign(data, len > kMaxFile ? kMaxFile : len);
    g_free(data);
    gchar *valid = g_utf8_make_valid(src->c_str(), static_cast<gssize>(src->size()));
    *src = valid;
    g_free(valid);
    return true;
}

// The text view with the formatted document, its links and the scrolled window around it.
GtkWidget *build_text(View *v, const std::string &src) {
    v->text = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(v->text), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(v->text), FALSE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(v->text), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(v->text), 24);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(v->text), 24);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(v->text), 16);
    gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(v->text), 24);
    gtk_text_view_set_pixels_below_lines(GTK_TEXT_VIEW(v->text), 3);
    v->buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(v->text));
    make_tags(v->buf);
    render(v, src);
    GtkGesture *click = gtk_gesture_click_new();
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(click), GTK_PHASE_CAPTURE);
    g_signal_connect(click, "released", G_CALLBACK(on_click), v);
    gtk_widget_add_controller(v->text, GTK_EVENT_CONTROLLER(click));
    GtkEventController *motion = gtk_event_controller_motion_new();
    g_signal_connect(motion, "motion", G_CALLBACK(on_motion), v);
    gtk_widget_add_controller(v->text, motion);
    GtkWidget *sw = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), v->text);
    return sw;
}

}  // namespace

GtkWidget *widget(const std::string &path) {
    std::string src;
    if (!read_source(path, &src)) return nullptr;
    auto *v = new View;
    if (gchar *d = g_path_get_dirname(path.c_str())) { v->dir = d; g_free(d); }
    GtkWidget *sw = build_text(v, src);
    g_signal_connect(sw, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer p) { delete static_cast<View *>(p); }), v);
    return sw;
}

GtkWidget *text_widget(const std::string &src) {
    auto *v = new View;
    v->syntax = true;                                   // the Claude tab: code blocks like in the editor
    GtkWidget *sw = build_text(v, src);
    // only the text view: the message sits in the scrolled conversation, the margins come from its bubble
    g_object_ref(v->text);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), nullptr);
    g_object_ref_sink(sw);
    g_object_unref(sw);
    for (auto set : {gtk_text_view_set_left_margin, gtk_text_view_set_right_margin, gtk_text_view_set_top_margin,
                     gtk_text_view_set_bottom_margin})
        set(GTK_TEXT_VIEW(v->text), 0);
    gtk_widget_add_css_class(v->text, "md-inline");
    GtkWidget *w = v->text;
    g_signal_connect(w, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer p) { delete static_cast<View *>(p); }), v);
    g_object_force_floating(G_OBJECT(w));   // our reference becomes the floating one: the parent that adds it owns it
    return w;
}

GtkWidget *code_widget(const std::string &lang) { return make_code(lang); }
void set_code_save(CodeSave f) { g_code_save = std::move(f); }
void code_set_text(GtkWidget *code, const std::string &text) { set_code(code, text); }

void set_code_font(const std::string &desc) {
    std::string fam = "monospace";
    if (!desc.empty())
        if (PangoFontDescription *fd = pango_font_description_from_string(desc.c_str())) {
            if (const char *f = pango_font_description_get_family(fd); f && *f) fam = f;
            pango_font_description_free(fd);
        }
    g_code_family = fam;
}

void open(GtkWindow *parent, const std::string &path) {
    gchar *data = nullptr;
    gsize len = 0;
    if (!g_file_get_contents(path.c_str(), &data, &len, nullptr)) return;
    std::string src(data, len > kMaxFile ? kMaxFile : len);
    g_free(data);
    gchar *valid = g_utf8_make_valid(src.c_str(), static_cast<gssize>(src.size()));
    src = valid;
    g_free(valid);

    auto *v = new View;
    if (gchar *d = g_path_get_dirname(path.c_str())) { v->dir = d; g_free(d); }
    v->win = gtk_window_new();
    gchar *base = g_path_get_basename(path.c_str());
    std::string title = std::string(base) + " - Markdown";
    g_free(base);
    dlgframe::header(GTK_WINDOW(v->win), title.c_str());
    // 70 % of the screen width and 85 % of its height (of the monitor the main window is on)
    int w = 1200, h = 800;
    if (GdkDisplay *dpy = gdk_display_get_default()) {
        GdkMonitor *mon = nullptr;
        if (parent)
            if (GdkSurface *surf = gtk_native_get_surface(GTK_NATIVE(parent))) mon = gdk_display_get_monitor_at_surface(dpy, surf);
        if (!mon) {
            GListModel *mons = gdk_display_get_monitors(dpy);
            mon = GDK_MONITOR(g_list_model_get_item(mons, 0));      // new reference
        } else {
            g_object_ref(mon);
        }
        if (mon) {
            GdkRectangle geo;
            gdk_monitor_get_geometry(mon, &geo);
            if (geo.width > 0) w = geo.width * 70 / 100;
            if (geo.height > 0) h = geo.height * 85 / 100;
            g_object_unref(mon);
        }
    }
    winsize::get(winsize::Markdown, w, h, &w, &h);     // Settings → Window sizes wins over the 70 % / 85 %
    gtk_window_set_default_size(GTK_WINDOW(v->win), w, h);
    if (parent) gtk_window_set_transient_for(GTK_WINDOW(v->win), parent);

    v->text = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(v->text), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(v->text), FALSE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(v->text), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(v->text), 24);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(v->text), 24);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(v->text), 16);
    gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(v->text), 24);
    gtk_text_view_set_pixels_below_lines(GTK_TEXT_VIEW(v->text), 3);
    v->buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(v->text));
    make_tags(v->buf);
    render(v, src);

    // Capture phase: the text view's own selection gesture would otherwise take the click.
    GtkGesture *click = gtk_gesture_click_new();
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(click), GTK_PHASE_CAPTURE);
    g_signal_connect(click, "released", G_CALLBACK(on_click), v);
    gtk_widget_add_controller(v->text, GTK_EVENT_CONTROLLER(click));
    GtkEventController *motion = gtk_event_controller_motion_new();
    g_signal_connect(motion, "motion", G_CALLBACK(on_motion), v);
    gtk_widget_add_controller(v->text, motion);

    GtkWidget *sw = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), v->text);
    gtk_window_set_child(GTK_WINDOW(v->win), sw);

    GtkEventController *key = gtk_event_controller_key_new();
    g_signal_connect(key, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint kv, guint, GdkModifierType, gpointer p) -> gboolean {
        if (kv == GDK_KEY_Escape) { gtk_window_destroy(GTK_WINDOW(static_cast<View *>(p)->win)); return TRUE; }
        return FALSE;
    }), v);
    gtk_widget_add_controller(v->win, key);
    g_signal_connect(v->win, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer p) { delete static_cast<View *>(p); }), v);
    gtk_window_present(GTK_WINDOW(v->win));
}

}  // namespace mdview
