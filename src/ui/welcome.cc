// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// welcome – the window of the first start and of a new version (see welcome.hh).
#include "welcome.hh"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <vector>

#include "dlgframe.hh"

namespace welcome {
namespace {

// ---- the texts. Every text in English and Czech; the Czech one names the parts of OpusFM by their English
// names (the program itself is in English).
struct Text { const char *en, *cs; };

// What is new: the newest version first. A version gets its lines when it is released (`fix`: a fix, else new).
struct Item { bool fix; Text text; };
struct Release { const char *version; std::vector<Item> items; };
const std::vector<Release> kNews = {
    {"0.8.275", {
        {false, {"The player remembers the volume, music and video each its own: a new player starts as loud as the last one.",
                 "Přehrávač si pamatuje hlasitost, hudba a video každé svou: nový přehrávač začne tak hlasitě jako ten poslední."}},
        {false, {"New users start with the coloured address line of the active lister and short names of the file types.",
                 "Noví uživatelé začínají s barevným řádkem adresy aktivního listeru a krátkými názvy typů souborů."}},
        {true, {"While a video or music plays, the desktop no longer locks, switches the monitors off or sleeps.",
                "Když hraje video nebo hudba, plocha se už nezamkne, nevypne monitory ani neuspí."}},
        {true, {"Disconnecting a server closes every tab that shows it, in both listers.",
                "Odpojení serveru zavře všechny záložky, které ho ukazují, v obou listerech."}},
    }},
    {"0.8.274", {
        {false, {"The documentation checked against the program line by line, with the logo and a picture of OpusFM.",
                 "Dokumentace zkontrolovaná proti programu řádek po řádku, s logem a obrázkem OpusFM."}},
        {true, {"Settings → Look → Colors: Clear empties the recently used colours of the colour box.",
                "Settings → Look → Colors: Clear vymaže naposledy použité barvy v okénku barev."}},
    }},
    {"0.8.273", {
        {false, {"Choosing a colour no longer opens GTK's window: a small box right under the colour shows the colours of "
                 "your palette, the ones used last, the colour code and R / G / B sliders; Esc gives the old colour back.",
                 "Výběr barvy už neotevírá okno GTK: malé okénko hned pod barvou ukáže barvy tvé palety, naposledy "
                 "použité, kód barvy a posuvníky R / G / B; Esc vrátí původní barvu."}},
        {false, {"The documentation is complete and up to date, the Czech README says the same as the English one.",
                 "Dokumentace je úplná a aktuální, český README říká totéž co anglický."}},
    }},
    {"0.8.272", {
        {false, {"OpusFM can be chosen as the program that opens folders.",
                 "OpusFM jde zvolit jako program, který otevírá složky."}},
    }},
    {"0.8.271", {
        {true, {"The calculator is no longer cut and does not blink while it is dragged on Hyprland.",
                "Kalkulačka se při tažení na Hyprlandu už neořezává a nebliká."}},
    }},
    {"0.8.270", {
        {true, {"The time of files (the Modified column, the preview) is the local one: it was shown in UTC, one hour less "
                "in winter and two in summer in Central Europe.",
                "Čas souborů (sloupec Modified, náhled) je místní: ukazoval se světový (UTC), u nás v zimě o hodinu a "
                "v létě o dvě méně."}},
        {true, {"Claude runs in one OpusFM only and a conversation opens only once: two windows could work on the same "
                "thing without knowing of each other.",
                "Claude běží jen v jednom OpusFM a konverzace se otevře jen jednou: dvě okna mohla dělat na tomtéž a "
                "nevědět o sobě."}},
        {true, {"The ✕ of a tab (Ctrl+W) closes a module (Apps, Claude, Tox …) in the only tab of a lister too; the folder "
                "comes back.",
                "Křížek na záložce (Ctrl+W) zavře modul (Apps, Claude, Tox …) i v jediné záložce listeru a vrátí se složka."}},
    }},
    {"0.8.269", {
        {false, {"Command palette: mounted disks and saved servers too, sorted under headings (Recently used, Mounted "
                 "disks, Servers, Folders, Functions; one list instead: Settings → Listers → Lists). The box is wider "
                 "and taller: 2 cm from the edges of the lister.",
                 "Příkazová paleta: i připojené disky a uložené servery, seřazené pod nadpisy (Naposledy použité, "
                 "Připojené disky, Servery, Složky, Funkce; jeden seznam: Nastavení → Listery → Seznamy). Okno je "
                 "širší a vyšší: 2 cm od krajů listeru."}},
    }},
    {"0.8.268", {
        {false, {"Command palette (Ctrl+Shift+P): type what you want to do and press Enter. Every function, your own "
                 "buttons and folders, each line with your button in its colours and its key. The functions used last "
                 "come first; the buttons can be switched off in Settings → Listers → Lists.",
                 "Příkazová paleta (Ctrl+Shift+P): napiš, co chceš udělat, a dej Enter. Všechny funkce, tvá vlastní "
                 "tlačítka i složky, u každého řádku tvé tlačítko v jeho barvách a jeho klávesa. Naposledy použité "
                 "funkce jsou nahoře; tlačítka jde vypnout v Settings → Listers → Lists."}},
    }},
    {"0.8.267", {
        {false, {"Claude tab: the limits of the subscription are two small bars (5 hours and the week): the fill is what "
                 "is used, the line across it how much of the time is over. Only a limit from 85 % turns orange.",
                 "Záložka Claude: limity předplatného jsou dva malé proužky (5 hodin a týden): výplň je, kolik je "
                 "vyčerpáno, svislá čárka, kolik času z období uběhlo. Oranžově jen limit od 85 %."}},
    }},
    {"0.8.266", {
        {true, {"OpusFM can be built without Claude again (USE flag “claude” off).",
                "OpusFM jde znovu sestavit i bez Claude (vypnutý USE flag „claude“)."}},
    }},
    {"0.8.265", {
        {false, {"No folder opens twice: a place, a typed path or a new tab of a folder that is open already switches to "
                 "its tab. The middle button (the wheel) on a folder opens it in a new tab. Settings is only opened and "
                 "closed: closing it no longer leaves a folder tab behind.",
                 "Žádná složka se neotevře dvakrát: místo, napsaná cesta nebo nová záložka už otevřené složky přepne na "
                 "její záložku. Prostřední tlačítko (kolečko) na složce ji otevře v nové záložce. Nastavení se jen "
                 "otevírá a zavírá: po zavření už nezůstane záložka se složkou navíc."}},
    }},
    {"0.8.264", {
        {false, {"What's new shows the newest version; the older ones open under “Earlier versions”. The window title "
                 "is just “OpusFM”. Tested on Arch Linux (Wayland and X11).",
                 "Co je nového ukazuje nejnovější verzi; starší rozbalí „Starší verze“. Titulek okna je jen „OpusFM“. "
                 "Vyzkoušeno na Arch Linuxu (Wayland i X11)."}},
    }},
    {"0.8.263", {
        {false, {"File types: 42 short rules out of the box: program code, scripts, web, data, texts, build files and "
                 "dotfiles open in the editor. Apply puts the extensions of a rule in A–Z order; “Open with” lists "
                 "OpusFM's own viewers by name.",
                 "Typy souborů: hned 42 krátkých pravidel: zdrojový kód, skripty, web, data, texty, soubory pro "
                 "sestavení a tečkové soubory se otevřou v editoru. Apply seřadí přípony pravidla podle abecedy; "
                 "„Open with“ nabízí vestavěné prohlížeče OpusFM jménem."}},
        {false, {"Software installers (GNOME Software …) show the OpusFM icon, name and description.",
                 "Instalátory programů (GNOME Software …) ukážou ikonu, jméno a popis OpusFM."}},
    }},
    {"0.8.262", {
        {false, {"New users start with a ready setup: the palette Ash Gray / Dark Slate / Dark Sea Green, compact rows "
                 "and buttons for small screens, terminals in a tab of the lister.",
                 "Noví uživatelé začínají s hotovým nastavením: paleta Ash Gray / Dark Slate / Dark Sea Green, "
                 "úsporné řádky a tlačítka i pro malé obrazovky, terminály v záložce listeru."}},
    }},
    {"0.8.261", {
        {false, {"Copy / Move: “Overwrite all older” in the “File exists” question: only targets older than the "
                 "copied file are replaced.",
                 "Copy / Move: „Overwrite all older“ v otázce „File exists“: přepíšou se jen cíle starší než "
                 "kopírovaný soubor."}},
        {true, {"Buttons with their own commands (Create ZIP Recursive, TAR, 7z …) get the selected folders too; "
                "before, a selected folder alone said “Nothing to do”.",
                "Tlačítka s vlastním příkazem (Create ZIP Recursive, TAR, 7z …) dostanou i vybrané složky; dřív "
                "samotná vybraná složka hlásila „Nothing to do“."}},
    }},
    {"0.8.260", {
        {false, {"Torrents: the Ratio column (sent / downloaded) and “Seed ratio…” in the right-click menu: when the "
                 "selected torrents stop seeding (like Transmission, at a ratio, never).",
                 "Torrenty: sloupec Ratio (odesláno / staženo) a „Seed ratio…“ v menu pravého tlačítka: kdy vybrané "
                 "torrenty přestanou seedovat (jako Transmission, při poměru, nikdy)."}},
        {false, {"This window: a welcome for new users and what is new after every update (again any time: "
                 "Settings → About).",
                 "Toto okno: uvítání pro nové uživatele a co je nového po každé aktualizaci (kdykoli znovu: "
                 "Settings → About)."}},
        {false, {"Settings → Listers → Lists → “Coloured address line of the active lister”: the path line (or the head "
                 "of a module tab) of the active lister in the colour of the column titles.",
                 "Settings → Listers → Lists → „Coloured address line of the active lister“: řádek s cestou (nebo "
                 "hlavička záložky modulu) aktivního listeru v barvě nadpisů sloupců."}},
    }},
};

struct Page { const char *id; Text tab; };
const Page kPages[] = {
    {"welcome", {"Thank you", "Poděkování"}},
    {"news", {"What's new", "Co je nového"}},
    {"help", {"Help and ideas", "Pomoc a nápady"}},
};

// "0.8.260" against "0.8.259": < 0, 0, > 0
int vcmp(const std::string &a, const std::string &b) {
    const char *pa = a.c_str(), *pb = b.c_str();
    while (*pa || *pb) {
        long x = std::strtol(pa, const_cast<char **>(&pa), 10);
        long y = std::strtol(pb, const_cast<char **>(&pb), 10);
        if (x != y) return x < y ? -1 : 1;
        if (*pa == '.') ++pa;
        if (*pb == '.') ++pb;
        if ((*pa && (*pa < '0' || *pa > '9')) || (*pb && (*pb < '0' || *pb > '9'))) break;
    }
    return 0;
}

// ~/.config/opusfm/welcome.conf: [welcome] seen = the version whose window was shown, lang = cs / en
std::string conf_path() {
    gchar *p = g_build_filename(g_get_user_config_dir(), "opusfm", "welcome.conf", nullptr);
    std::string s = p;
    g_free(p);
    return s;
}

std::string conf_get(const char *key) {
    GKeyFile *kf = g_key_file_new();
    std::string v;
    if (g_key_file_load_from_file(kf, conf_path().c_str(), G_KEY_FILE_NONE, nullptr))
        if (gchar *s = g_key_file_get_string(kf, "welcome", key, nullptr)) {
            v = s;
            g_free(s);
        }
    g_key_file_free(kf);
    return v;
}

void conf_set(const char *key, const std::string &value) {
    GKeyFile *kf = g_key_file_new();
    g_key_file_load_from_file(kf, conf_path().c_str(), G_KEY_FILE_KEEP_COMMENTS, nullptr);
    g_key_file_set_string(kf, "welcome", key, value.c_str());
    gchar *dir = g_path_get_dirname(conf_path().c_str());
    g_mkdir_with_parents(dir, 0700);
    g_free(dir);
    g_key_file_save_to_file(kf, conf_path().c_str(), nullptr);
    g_key_file_free(kf);
}

// Czech first when the system speaks Czech (or when it was chosen in the window)
bool system_czech() {
    std::string l = conf_get("lang");
    if (!l.empty()) return l == "cs";
    const gchar *const *names = g_get_language_names();
    return names && names[0] && std::string(names[0]).rfind("cs", 0) == 0;
}

void ensure_css() {
    static bool done = false;
    if (done) return;
    done = true;
    GtkCssProvider *cp = gtk_css_provider_new();
    gtk_css_provider_load_from_string(cp,
        ".welcome-h1 { font-size: 15pt; font-weight: bold; }"
        // What's new: a card per version, a coloured word before each line (no block of colour)
        ".welcome-card { background: alpha(currentColor, 0.05); border: 1px solid alpha(currentColor, 0.12);"
        "  border-radius: 8px; padding: 12px 14px; }"
        ".welcome-ver { font-weight: bold; }"
        ".welcome-tag { font-weight: bold; font-size: 0.85em; }"
        ".welcome-new { color: #57e389; }"
        ".welcome-fix { color: #99c1f1; }"
        ".welcome-sig { font-style: italic; }"
        // real tabs: a line under the whole row (the gaps too), broken only under the chosen tab, which takes the
        // colour of the page below it and so joins it; the others solid and darker, behind
        ".welcome-tabs { padding: 0 20px;"
        "  background-image: linear-gradient(to top, alpha(currentColor, 0.18) 1px, transparent 1px); }"
        ".welcome-tabs button { min-width: 0; margin: 0 4px 0 0; padding: 6px 16px; border-radius: 7px 7px 0 0;"
        "  border: 1px solid alpha(currentColor, 0.18); border-bottom-width: 0; box-shadow: none; min-height: 0;"
        "  background: shade(@theme_bg_color, 0.72); color: alpha(@theme_fg_color, 0.75); border-color: alpha(white, 0.12); }"
        ".welcome-tabs button:last-child { margin-right: 0; }"
        ".welcome-tabs button:hover { background: shade(@theme_bg_color, 0.85); }"
        ".welcome-tabs button:checked { background: @theme_bg_color; color: @theme_fg_color; font-weight: bold; }"
        ".welcome-ver-foot { font-size: 0.9em; }");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(cp),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(cp);
}

struct Win {
    GtkWindow *win = nullptr;
    GtkWidget *stack = nullptr;
    GtkWidget *buttons = nullptr, *report = nullptr, *close = nullptr;   // the bottom row (page_changed)
    bool cs = false;
    std::string before;                            // the version seen before this one ("" = unknown: all the news)
    bool all_news = true;                          // opened on request: every version's lines
    Hooks hooks;
};

const char *tr(const Win *w, const Text &t) { return w->cs ? t.cs : t.en; }

GtkWidget *para(const std::string &markup, const char *css = nullptr) {
    GtkWidget *l = gtk_label_new(nullptr);
    gtk_label_set_markup(GTK_LABEL(l), markup.c_str());
    gtk_label_set_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
    gtk_label_set_max_width_chars(GTK_LABEL(l), 60);
    if (css) gtk_widget_add_css_class(l, css);
    return l;
}

GtkWidget *page_box() {
    GtkWidget *b = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    for (auto set : {gtk_widget_set_margin_top, gtk_widget_set_margin_bottom, gtk_widget_set_margin_start,
                     gtk_widget_set_margin_end})
        set(b, 20);
    gtk_widget_set_margin_top(b, 10);
    return b;
}

// a line with a dot: "<b>what</b> – the rest"
GtkWidget *bullet(const std::string &markup) {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *dot = gtk_label_new("•");
    gtk_widget_set_valign(dot, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(row), dot);
    GtkWidget *l = para(markup);
    gtk_widget_set_hexpand(l, TRUE);
    gtk_box_append(GTK_BOX(row), l);
    return row;
}

GtkWidget *page_welcome(Win *w) {
    GtkWidget *b = page_box();
    GtkWidget *h = para(tr(w, {"Thank you for downloading OpusFM!", "Děkuju, že sis stáhl OpusFM!"}), "welcome-h1");
    gtk_widget_set_margin_top(h, 6);
    gtk_box_append(GTK_BOX(b), h);
    gtk_box_append(GTK_BOX(b), para(tr(w, {
        "OpusFM is free and open source, and it stays so. It is made in spare time, and every idea, every reported "
        "bug, or just a line saying that you use it keeps it going.",
        "OpusFM je zdarma a open source a takový zůstane. Vzniká ve volném čase a každý nápad, nahlášená chyba "
        "nebo i jen věta, že ho používáš, mi dává chuť pokračovat."})));
    gtk_box_append(GTK_BOX(b), para(tr(w, {
        "I also thank Claude by Anthropic for an incredible lesson in C++ and GTK 4: for patiently explaining how "
        "everything works, and for helping OpusFM come to life.",
        "Děkuju také Claude od Anthropic za neskutečnou výuku C++ a GTK 4: za trpělivé vysvětlování, jak všechno "
        "funguje, a za pomoc, díky které OpusFM vznikl."})));
    gtk_box_append(GTK_BOX(b), para("— <a href=\"https://github.com/lotrando\">Miroslav Klika (lotrando)</a>", "welcome-sig"));
    return b;
}

GtkWidget *page_news(Win *w) {
    GtkWidget *b = page_box();
    gtk_widget_set_margin_top(b, 16);
    // shown at first: after an update the versions after the one seen, else (a new user, on request) the newest one;
    // the older ones wait behind "Earlier versions", so the window stays low
    size_t first = std::min<size_t>(1, kNews.size());
    if (!w->all_news && !w->before.empty()) {           // kNews is newest first
        first = 0;
        while (first < kNews.size() && vcmp(kNews[first].version, w->before) > 0) ++first;
    }
    auto card_of = [w](const Release &r) {
        GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
        gtk_widget_add_css_class(card, "welcome-card");
        GtkWidget *ver = para(r.version, "welcome-ver");
        gtk_box_append(GTK_BOX(card), ver);
        for (const Item &it : r.items) {
            GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
            GtkWidget *tag = gtk_label_new(it.fix ? (w->cs ? "OPRAVA" : "FIX") : (w->cs ? "NOVÉ" : "NEW"));
            gtk_widget_add_css_class(tag, "welcome-tag");
            gtk_widget_add_css_class(tag, it.fix ? "welcome-fix" : "welcome-new");
            gtk_label_set_xalign(GTK_LABEL(tag), 0.0f);
            gtk_label_set_width_chars(GTK_LABEL(tag), 7);          // the texts start in one column
            gtk_widget_set_valign(tag, GTK_ALIGN_BASELINE_FILL);
            gtk_box_append(GTK_BOX(row), tag);
            GtkWidget *l = para(tr(w, it.text));
            gtk_widget_set_valign(l, GTK_ALIGN_BASELINE_FILL);
            gtk_widget_set_hexpand(l, TRUE);
            gtk_box_append(GTK_BOX(row), l);
            gtk_box_append(GTK_BOX(card), row);
        }
        return card;
    };
    for (size_t i = 0; i < first; ++i) gtk_box_append(GTK_BOX(b), card_of(kNews[i]));
    if (first == 0) gtk_box_append(GTK_BOX(b), para(tr(w, {"Nothing written for this version yet.", "K této verzi zatím nic napsáno není."})));
    if (first < kNews.size()) {
        // one click puts all the older versions under it and the button goes away
        char *label = g_strdup_printf(w->cs ? "Starší verze (%zu) ▾" : "Earlier versions (%zu) ▾", kNews.size() - first);
        GtkWidget *more = gtk_button_new_with_label(label);
        g_free(label);
        gtk_widget_add_css_class(more, "flat");
        gtk_widget_set_halign(more, GTK_ALIGN_START);
        gtk_box_append(GTK_BOX(b), more);
        struct Older { std::function<GtkWidget *(const Release &)> card_of; GtkWidget *box; size_t from; };
        auto *o = new Older{card_of, b, first};
        g_object_set_data_full(G_OBJECT(more), "older", o, [](gpointer p) { delete static_cast<Older *>(p); });
        g_signal_connect(more, "clicked", G_CALLBACK(+[](GtkButton *btn, gpointer) {
            auto *o = static_cast<Older *>(g_object_get_data(G_OBJECT(btn), "older"));
            for (size_t i = o->from; i < kNews.size(); ++i) gtk_box_append(GTK_BOX(o->box), o->card_of(kNews[i]));
            gtk_box_remove(GTK_BOX(o->box), GTK_WIDGET(btn));      // frees o too: nothing after this line
        }), nullptr);
    }
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    // as tall as the news (the window fits its content, no scroll bar); only when every version is shown and they do
    // not fit on the screen any more, it scrolls from half the screen's height on
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
    int cap = 600;
    GListModel *mons = gdk_display_get_monitors(gdk_display_get_default());
    if (GdkMonitor *m = mons ? GDK_MONITOR(g_list_model_get_item(mons, 0)) : nullptr) {
        GdkRectangle g;
        gdk_monitor_get_geometry(m, &g);
        cap = std::max(300, g.height / 2);
        g_object_unref(m);
    }
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), cap);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), b);
    gtk_widget_set_vexpand(scroll, TRUE);
    return scroll;
}

GtkWidget *page_help(Win *w) {
    GtkWidget *b = page_box();
    gtk_widget_set_margin_top(b, 16);
    gtk_box_append(GTK_BOX(b), bullet(tr(w, {
        "<b>The manual</b> is on <a href=\"https://opusfm.works/\">opusfm.works</a>, <b>the videos</b> (one video = one function) on <a href=\"https://opusfm.works/videos/\">opusfm.works/videos</a>.",
        "<b>Návod</b> je na <a href=\"https://opusfm.works/cs/\">opusfm.works</a>, <b>videa</b> (jedno video = jedna funkce) na <a href=\"https://opusfm.works/cs/videa/\">opusfm.works/cs/videa</a>."})));
    gtk_box_append(GTK_BOX(b), bullet(tr(w, {
        "<b>F1</b> opens the documentation, <b>Ctrl+F1</b> lists every key of OpusFM.",
        "<b>F1</b> otevře dokumentaci, <b>Ctrl+F1</b> ukáže všechny klávesy OpusFM."})));
    gtk_box_append(GTK_BOX(b), bullet(tr(w, {
        "<b>Something does not work, or you have an idea?</b> Write it with Report a problem below: it goes straight to the "
        "developer (written or dictated, with a picture of the window).",
        "<b>Něco nefunguje, nebo tě něco napadlo?</b> Napiš to přes Nahlásit problém dole: dojde to rovnou autorovi "
        "(napsané nebo nadiktované, s obrázkem okna)."})));
    return b;
}

// The bottom row follows the page
void page_changed(Win *w) {
    const char *id = gtk_stack_get_visible_child_name(GTK_STACK(w->stack));
    std::string page = id ? id : "welcome";
    // the buttons of the page beside Close: Welcome → Buttons (Settings → Buttons), Help → Report a problem
    gtk_widget_set_visible(w->buttons, page == "welcome");
    gtk_widget_set_visible(w->report, page == "help");
}

// A button at the bottom that closes the window and opens something of OpusFM: Settings → Buttons, or Report a problem
GtkWidget *action_button(Win *w, const char *label, const char *tip, bool report) {
    GtkWidget *b = gtk_button_new_with_label(label);
    gtk_widget_set_tooltip_text(b, tip);
    g_object_set_data(G_OBJECT(b), "report", GINT_TO_POINTER(report));
    g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton *b, gpointer p) {
        auto *w = static_cast<Win *>(p);
        auto fn = g_object_get_data(G_OBJECT(b), "report") ? w->hooks.report : w->hooks.buttons;
        gtk_window_close(w->win);                  // w goes with the window
        if (fn) fn();
    }), w);
    return b;
}

// The logo of the web (opusfm.works), as wide as the window: "OpusFM" in heavy Inter, centred. Drawn at a big
// size and scaled to the width; the height follows.
struct Logo { PangoLayout *name; PangoRectangle ink; double scale, height; };

Logo measure_logo(GtkWidget *area, int width) {
    Logo l{};
    l.name = gtk_widget_create_pango_layout(area, "OpusFM");
    PangoFontDescription *fd = pango_font_description_from_string("Inter Black 100px");
    pango_font_description_set_weight(fd, PANGO_WEIGHT_ULTRAHEAVY);
    pango_layout_set_font_description(l.name, fd);
    PangoAttrList *at = pango_attr_list_new();
    pango_attr_list_insert(at, pango_attr_letter_spacing_new(-4 * PANGO_SCALE));   // -0.04 em, like the web
    pango_layout_set_attributes(l.name, at);
    pango_attr_list_unref(at);
    pango_font_description_free(fd);
    pango_layout_get_pixel_extents(l.name, &l.ink, nullptr);
    l.scale = l.ink.width > 0 ? static_cast<double>(width) / l.ink.width : 1.0;
    l.height = l.scale * l.ink.height;
    return l;
}

void free_logo(Logo &l) { g_object_unref(l.name); }

constexpr int kLogoWidth = 420;                    // the width of the logo
constexpr int kLogoRoom = 32;                      // the room round it: the same above, below, left and right

void rgba(cairo_t *cr, unsigned hex, double a) {
    cairo_set_source_rgba(cr, ((hex >> 16) & 255) / 255.0, ((hex >> 8) & 255) / 255.0, (hex & 255) / 255.0, a);
}

void blob(cairo_t *cr, double x, double y, double r, unsigned hex, double a) {
    cairo_pattern_t *p = cairo_pattern_create_radial(x, y, 0, x, y, r);
    cairo_pattern_add_color_stop_rgba(p, 0, ((hex >> 16) & 255) / 255.0, ((hex >> 8) & 255) / 255.0, (hex & 255) / 255.0, a);
    cairo_pattern_add_color_stop_rgba(p, 1, ((hex >> 16) & 255) / 255.0, ((hex >> 8) & 255) / 255.0, (hex & 255) / 255.0, 0);
    cairo_set_source(cr, p);
    cairo_paint(cr);
    cairo_pattern_destroy(p);
}

// The band behind the logo: the user's own buttons (labels and colours of the palette in use), small, in rows, a
// little faded; darker in the middle, so the logo stays readable.
void draw_band(cairo_t *cr, GtkWidget *area, const std::vector<Chip> &chips, double w, double h) {
    rgba(cr, 0x1d2129, 1);
    cairo_paint(cr);
    if (chips.empty()) return;
    PangoLayout *pl = gtk_widget_create_pango_layout(area, nullptr);
    PangoFontDescription *fd = pango_font_description_from_string("Roboto Condensed Medium 8px");
    pango_layout_set_font_description(pl, fd);
    pango_font_description_free(fd);
    pango_layout_set_width(pl, 52 * PANGO_SCALE);
    pango_layout_set_ellipsize(pl, PANGO_ELLIPSIZE_END);
    pango_layout_set_alignment(pl, PANGO_ALIGN_CENTER);
    const double cw = 58, ch = 17, gap = 4, r = 3;
    size_t i = 0;
    for (int row = 0; row * (ch + gap) < h; ++row) {
        double y = 4 + row * (ch + gap);
        for (double x = 4 - (row % 2) * (cw + gap) / 2; x < w; x += cw + gap, ++i) {
            const Chip &c = chips[i % chips.size()];
            GdkRGBA bg{0.23f, 0.24f, 0.27f, 1}, fg{0.82f, 0.83f, 0.85f, 1};
            if (!c.bg.empty()) gdk_rgba_parse(&bg, c.bg.c_str());
            if (!c.fg.empty()) gdk_rgba_parse(&fg, c.fg.c_str());
            cairo_new_sub_path(cr);
            cairo_arc(cr, x + cw - r, y + r, r, -G_PI / 2, 0);
            cairo_arc(cr, x + cw - r, y + ch - r, r, 0, G_PI / 2);
            cairo_arc(cr, x + r, y + ch - r, r, G_PI / 2, G_PI);
            cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
            cairo_set_source_rgba(cr, bg.red, bg.green, bg.blue, 0.75);
            cairo_fill(cr);
            // the label, centred, cut at the edge of the button
            pango_layout_set_text(pl, c.label.c_str(), -1);
            int tw = 0, th = 0;
            pango_layout_get_pixel_size(pl, &tw, &th);
            cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.75);
            cairo_move_to(cr, x + 3, y + (ch - th) / 2);
            pango_cairo_show_layout(cr, pl);
        }
    }
    g_object_unref(pl);
    rgba(cr, 0x000000, 0.45);                      // a dark veil over all of it
    cairo_paint(cr);
    blob(cr, w / 2, h / 2, w * 0.55, 0x15181e, 0.95);   // darker still round the logo
}

void draw_logo(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer p) {
    draw_band(cr, GTK_WIDGET(area), static_cast<const Win *>(p)->hooks.chips, width, height);
    Logo l = measure_logo(GTK_WIDGET(area), kLogoWidth);
    int tabs_h = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(area), "tabs-h"));   // the tabs over the bottom
    cairo_translate(cr, (width - kLogoWidth) / 2.0, (height - tabs_h - l.height) / 2.0);
    cairo_scale(cr, l.scale, l.scale);
    rgba(cr, 0xf6f5f4, 1);
    cairo_move_to(cr, -l.ink.x, -l.ink.y);
    pango_cairo_show_layout(cr, l.name);
    free_logo(l);
}

// The whole content in the language chosen (built again by the EN | CZ switch, on the same page)
void build(Win *w, const std::string &page) {
    dlgframe::set_title(w->win, tr(w, {"Welcome to OpusFM", "Vítej v OpusFM"}));
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    // the logo like on the web, centred on a band of its own across the window, the same room round it on every side
    GtkWidget *logo = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(logo), kLogoWidth + 2 * kLogoRoom);
    {
        Logo l = measure_logo(logo, kLogoWidth);
        gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(logo), static_cast<int>(l.height + 1) + 2 * kLogoRoom);
        free_logo(l);
    }
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(logo), draw_logo, w, nullptr);
    // the pages as tabs
    w->stack = gtk_stack_new();
    gtk_stack_set_transition_type(GTK_STACK(w->stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
    gtk_widget_set_vexpand(w->stack, TRUE);
    GtkWidget *(*makers[])(Win *) = {page_welcome, page_news, page_help};
    for (size_t i = 0; i < G_N_ELEMENTS(kPages); ++i)
        gtk_stack_add_titled(GTK_STACK(w->stack), makers[i](w), kPages[i].id, tr(w, kPages[i].tab));
    GtkWidget *sw = gtk_stack_switcher_new();
    gtk_stack_switcher_set_stack(GTK_STACK_SWITCHER(sw), GTK_STACK(w->stack));
    gtk_widget_remove_css_class(sw, "linked");                  // separate tabs, not one joined button
    // the tabs across the whole window, all three equally wide
    gtk_widget_set_hexpand(sw, TRUE);
    if (auto *bl = GTK_BOX_LAYOUT(gtk_widget_get_layout_manager(sw))) gtk_box_layout_set_homogeneous(bl, TRUE);
    for (GtkWidget *t = gtk_widget_get_first_child(sw); t; t = gtk_widget_get_next_sibling(t)) gtk_widget_set_hexpand(t, TRUE);
    GtkWidget *tabrow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(tabrow, "welcome-tabs");
    gtk_box_append(GTK_BOX(tabrow), sw);
    // the tabs stand on the bottom edge of the band (the band goes on behind them; the chosen tab joins the page)
    int tabs_h = 0;
    gtk_widget_measure(tabrow, GTK_ORIENTATION_VERTICAL, -1, nullptr, &tabs_h, nullptr, nullptr);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(logo), gtk_drawing_area_get_content_height(GTK_DRAWING_AREA(logo)) + tabs_h);
    g_object_set_data(G_OBJECT(logo), "tabs-h", GINT_TO_POINTER(tabs_h));
    gtk_widget_set_valign(tabrow, GTK_ALIGN_END);
    GtkWidget *band = gtk_overlay_new();
    gtk_overlay_set_child(GTK_OVERLAY(band), logo);
    gtk_overlay_add_overlay(GTK_OVERLAY(band), tabrow);
    gtk_box_append(GTK_BOX(box), band);
    gtk_box_append(GTK_BOX(box), w->stack);
    // the row at the bottom: the version on the left; the buttons of the page and Close on the right
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    for (auto set : {gtk_widget_set_margin_start, gtk_widget_set_margin_end}) set(row, 20);
    gtk_widget_set_margin_top(row, 8);
    gtk_widget_set_margin_bottom(row, 14);
    GtkWidget *ver = gtk_label_new((std::string("OpusFM ") + OPUSFM_VERSION).c_str());
    gtk_widget_add_css_class(ver, "dim-label");
    gtk_widget_add_css_class(ver, "welcome-ver-foot");
    gtk_box_append(GTK_BOX(row), ver);
    GtkWidget *gap = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_hexpand(gap, TRUE);
    gtk_box_append(GTK_BOX(row), gap);
    w->buttons = action_button(w, tr(w, {"Buttons", "Tlačítka"}), tr(w, {"Settings → Buttons: the button sets, change any button",
                                                     "Settings → Buttons: sady tlačítek, úprava kteréhokoli tlačítka"}),
                               false);
    w->report = action_button(w, tr(w, {"Report a problem…", "Nahlásit problém…"}), tr(w, {"Tell the developer what does not work, or your idea",
                                                              "Napiš autorovi, co nefunguje, nebo svůj nápad"}),
                              true);
    gtk_box_append(GTK_BOX(row), w->buttons);
    gtk_box_append(GTK_BOX(row), w->report);
    w->close = gtk_button_new_with_label(tr(w, {"Close", "Zavřít"}));
    gtk_widget_add_css_class(w->close, "suggested-action");
    g_signal_connect_swapped(w->close, "clicked", G_CALLBACK(gtk_window_close), w->win);
    gtk_box_append(GTK_BOX(row), w->close);
    gtk_box_append(GTK_BOX(box), row);
    gtk_window_set_child(w->win, box);
    gtk_stack_set_visible_child_name(GTK_STACK(w->stack), page.empty() ? "welcome" : page.c_str());
    g_signal_connect_swapped(w->stack, "notify::visible-child", G_CALLBACK(page_changed), w);
    page_changed(w);
    gtk_widget_grab_focus(w->close);
    // the window as wide as the logo with its room, or the tabs when they are wider (the texts wrap to that)
    int tabs = 0;
    gtk_widget_measure(tabrow, GTK_ORIENTATION_HORIZONTAL, -1, nullptr, &tabs, nullptr, nullptr);
    gtk_window_set_default_size(w->win, std::max(kLogoWidth + 2 * kLogoRoom, tabs), -1);
}

GtkWindow *g_open = nullptr;                       // one window at a time

void show(GtkWindow *parent, const std::string &page, const Hooks &hooks, const std::string &before, bool all_news) {
    if (g_open) {
        gtk_window_present(g_open);
        return;
    }
    ensure_css();
    auto *w = new Win;
    w->hooks = hooks;
    w->before = before;
    w->all_news = all_news;
    w->cs = system_czech();
    w->win = GTK_WINDOW(gtk_window_new());
    g_open = w->win;
    if (parent) gtk_window_set_transient_for(w->win, parent);
    gtk_window_set_modal(w->win, TRUE);
    dlgframe::header(w->win, "Welcome to OpusFM");
    // EN | CZ beside the ✕
    GtkWidget *lang = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(lang, "linked");
    gtk_widget_set_valign(lang, GTK_ALIGN_CENTER);
    GtkWidget *en = gtk_toggle_button_new_with_label("EN");
    GtkWidget *cz = gtk_toggle_button_new_with_label("CZ");
    gtk_toggle_button_set_group(GTK_TOGGLE_BUTTON(cz), GTK_TOGGLE_BUTTON(en));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(w->cs ? cz : en), TRUE);
    for (GtkWidget *t : {en, cz}) {
        gtk_widget_set_focusable(t, FALSE);
        gtk_box_append(GTK_BOX(lang), t);
    }
    g_signal_connect(cz, "toggled", G_CALLBACK(+[](GtkToggleButton *t, gpointer p) {
        auto *w = static_cast<Win *>(p);
        bool cs = gtk_toggle_button_get_active(t);
        if (cs == w->cs) return;
        w->cs = cs;
        conf_set("lang", cs ? "cs" : "en");
        const char *id = gtk_stack_get_visible_child_name(GTK_STACK(w->stack));
        build(w, id ? id : "welcome");
    }), w);
    if (GtkWidget *hb = gtk_window_get_titlebar(w->win)) gtk_header_bar_pack_end(GTK_HEADER_BAR(hb), lang);
    build(w, page);
    g_object_set_data_full(G_OBJECT(w->win), "welcome", w, [](gpointer p) { delete static_cast<Win *>(p); });
    g_signal_connect(w->win, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer) { g_open = nullptr; }), nullptr);
    gtk_window_present(w->win);
}

}  // namespace

void maybe_show(GtkWindow *parent, bool new_user, const Hooks &hooks) {
    std::string seen = conf_get("seen");
    if (!new_user && !seen.empty() && vcmp(seen, OPUSFM_VERSION) >= 0) return;   // this version was shown already
    conf_set("seen", OPUSFM_VERSION);
    // the first window ever (a new user, or OpusFM from before this window): Welcome first; later What's new
    if (new_user || seen.empty()) show(parent, "welcome", hooks, "", false);
    else show(parent, "news", hooks, seen, false);
}

void open(GtkWindow *parent, const std::string &page, const Hooks &hooks) { show(parent, page, hooks, "", true); }

}  // namespace welcome
