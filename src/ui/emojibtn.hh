// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// emojibtn – a button with GTK's emoji chooser, for a message field (the Tox chat, the Claude tab). The chooser
// stays open for more emoji (GTK closes it after each one: it is opened again, at the same place of its list);
// Esc or a click outside closes it for good, and `done` gives the keys back to the field.
#pragma once

#include <gtk/gtk.h>

#include <functional>

namespace emojibtn {

namespace detail {
// The scrolled list inside GTK's chooser (GTK has no call for it).
inline GtkScrolledWindow *scroller(GtkWidget *w) {
    if (GTK_IS_SCROLLED_WINDOW(w)) return GTK_SCROLLED_WINDOW(w);
    for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c))
        if (GtkScrolledWindow *s = scroller(c)) return s;
    return nullptr;
}

struct Ctx {
    std::function<void(const char *)> insert;
    std::function<void()> done;
    double scroll = 0;
    bool picked = false;
};
}  // namespace detail

// A flat button with the smiley (opusfm-mood-smile-symbolic); `insert` puts the emoji into the field.
inline GtkWidget *button(std::function<void(const char *)> insert, std::function<void()> done) {
    GtkWidget *b = gtk_button_new_from_icon_name("opusfm-mood-smile-symbolic");
    gtk_widget_add_css_class(b, "flat");
    gtk_widget_set_focusable(b, FALSE);
    gtk_widget_set_tooltip_text(b, "Emoji (more in a row; Esc closes the list)");
    GtkWidget *chooser = gtk_emoji_chooser_new();
    gtk_widget_set_parent(chooser, b);
    auto *c = new detail::Ctx{std::move(insert), std::move(done)};
    g_object_set_data_full(G_OBJECT(chooser), "emoji-ctx", c, [](gpointer p) { delete static_cast<detail::Ctx *>(p); });
    g_signal_connect(chooser, "emoji-picked", G_CALLBACK(+[](GtkEmojiChooser *ch, const char *text, gpointer p) {
        auto *c = static_cast<detail::Ctx *>(p);
        if (c->insert) c->insert(text);
        c->picked = true;                                    // GTK closes it now: it is opened again
        if (GtkScrolledWindow *sw = detail::scroller(GTK_WIDGET(ch)))
            c->scroll = gtk_adjustment_get_value(gtk_scrolled_window_get_vadjustment(sw));
    }), c);
    g_signal_connect(chooser, "closed", G_CALLBACK(+[](GtkPopover *pop, gpointer p) {
        auto *c = static_cast<detail::Ctx *>(p);
        if (!c->picked) {                                    // Esc / a click outside: done
            if (c->done) c->done();
            return;
        }
        c->picked = false;
        g_idle_add_once([](gpointer w) {
            if (gtk_widget_get_parent(GTK_WIDGET(w))) {
                gtk_popover_popup(GTK_POPOVER(w));
                // back to the place in the list (GTK shows its first group when it opens)
                g_timeout_add_once(30, [](gpointer ww) {
                    auto *c = static_cast<detail::Ctx *>(g_object_get_data(G_OBJECT(ww), "emoji-ctx"));
                    if (GtkScrolledWindow *sw = c ? detail::scroller(GTK_WIDGET(ww)) : nullptr)
                        gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(sw), c->scroll);
                    g_object_unref(ww);
                }, g_object_ref(w));
            }
            g_object_unref(w);
        }, g_object_ref(pop));
    }), c);
    g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton *, gpointer ch) { gtk_popover_popup(GTK_POPOVER(ch)); }),
                     chooser);
    g_signal_connect(b, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer ch) { gtk_widget_unparent(GTK_WIDGET(ch)); }),
                     chooser);
    // smaller emoji than GTK's (it scales them 1.44x: 12px gives about 17px), more of them in sight
    static bool css = false;
    if (!css) {
        css = true;
        GtkCssProvider *cp = gtk_css_provider_new();
        gtk_css_provider_load_from_string(cp,
            "popover.emoji-picker emoji { font-size: 12px; padding: 2px; min-width: 26px; min-height: 26px; }");
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(cp);
    }
    return b;
}

}  // namespace emojibtn
