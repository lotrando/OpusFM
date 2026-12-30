# OpusFM

![OpusFM](docs/screenshots/logo.webp)

[![Web](https://img.shields.io/badge/web-opusfm.works-3584e4)](https://opusfm.works/cs/)
[![Verze](https://img.shields.io/badge/verze-0.8.281-2ea44f)](https://opusfm.works/cs/)
[![Licence](https://img.shields.io/badge/licence-GPL--2.0-blue)](LICENSE)
[![GTK 4](https://img.shields.io/badge/GTK-4-4a86cf?logo=gtk&logoColor=white)](https://gtk.org/)
[![C++17](https://img.shields.io/badge/C%2B%2B-17-00599c?logo=cplusplus&logoColor=white)](https://en.cppreference.com/w/cpp/17)
[![Linux](https://img.shields.io/badge/Linux-Wayland%20%7C%20X11-f0c419?logo=linux&logoColor=black)](#instalace)
[![Gentoo](https://img.shields.io/badge/Gentoo-overlay%20lotrando-54487a?logo=gentoo&logoColor=white)](#gentoo)

**Web: [opusfm.works](https://opusfm.works/cs/)**: obrázky, videa a instalace.

Moderní dvoupanelový správce souborů pro Linux v GTK 4 a C++17, inspirovaný **Directory Opus 4.12 na Amize**.
Dva listery vedle sebe, každý se záložkami, a lišta tlačítek, kterou si nastavíš úplně celou. Vestavěné: prohlížeč
a editor textu, prohlížeč obrázků, přehrávač videa a hudby (mpv), Markdown viewer, náhledové okno, archivy jako
složky, servery (SFTP, FTP, SMB, WebDAV), hromadné přejmenování, Git a GitHub, torrenty přes Transmission, Tox chat
a spouštěč aplikací.

> *OpusFM je symfonie dirigenta, který neovládá žádný nástroj, ale dokonale řídí filharmonii svobodných programů, které své nástroje ovládají skvěle.*

![OpusFM: dva listery, sloupec cest a lišta tlačítek](docs/screenshots/opusfm.webp)

*English documentation: [README.md](README.md).*

> Dokumentace odpovídá verzi 0.8.x (`opusfm --version`). V programu ji otevře funkce *Documentation* (F1);
> soubor se instaluje do `/usr/share/opusfm/README.md`.

> **Jsi v OpusFM nový?** Přečti si **[uživatelskou příručku](docs/MANUAL.md)** (anglicky): jak ho používat úkol po
> úkolu, tahák kláves a všechny funkce pro tlačítka (instaluje se jako `/usr/share/opusfm/MANUAL.md`).

## Obsah

1. [Instalace](#instalace)
2. [Spuštění](#spuštění)
3. [Listery a klávesy](#listery-a-klávesy)
4. [Operace se soubory](#operace-se-soubory)
5. [Náhledy a stav Gitu](#náhledy-a-stav-gitu)
6. [Porovnání složek a souborů](#porovnání-složek-a-souborů)
7. [Archivy (AVFS)](#archivy-avfs)
8. [Tagy hudby](#tagy-hudby)
9. [Zvukové CD](#zvukové-cd)
10. [Servery: SFTP, FTP, SMB, WebDAV](#servery-sftp-ftp-smb-webdav)
11. [Sdílení složky přes web](#sdílení-složky-přes-web)
12. [Vestavěné nástroje](#vestavěné-nástroje)
13. [Undo (zpět)](#undo-zpět)
14. [Terminál, příkazová řádka, SSH](#terminál-příkazová-řádka-ssh)
15. [Aplikace (záložka Apps)](#aplikace-záložka-apps)
16. [Torrenty (záložka Torrents)](#torrenty-záložka-torrents)
17. [Git a GitHub](#git-a-github)
18. [Claude (záložka Claude)](#claude-záložka-claude)
19. [Tox chat](#tox-chat)
20. [Hromadné přejmenování](#hromadné-přejmenování)
21. [Lišta tlačítek](#lišta-tlačítek)
22. [Typy souborů](#typy-souborů)
23. [Disky a média](#disky-a-média)
24. [Spuštění jako root](#spuštění-jako-root)
25. [Konfigurační soubory a proměnné](#konfigurační-soubory-a-proměnné)
26. [Architektura](#architektura)
27. [Řešení potíží](#řešení-potíží)
28. [Autoři](#autoři)
29. [Licence](#licence)

## Instalace

### Ze zdrojů

```
meson setup build && ninja -C build
sudo ninja -C build install
```

Potřebuje **GTK ≥ 4.12** a meson. Každá volitelná část je volba mesonu (výchozí `auto`: sestaví se, když se najdou
její knihovny); vypneš ji např. `-Dmpv=disabled`. Bez nich OpusFM funguje, jen umí míň.

| Volba mesonu | Co přináší | Potřebuje |
|---|---|---|
| `mpv` | vestavěný přehrávač | libmpv |
| `sourceview` | barevná syntaxe v prohlížeči a editoru | GtkSourceView 5 |
| `taglib` | Edit Tags: tagy a obaly hudebních souborů | TagLib 2 |
| `libsecret` | hesla a tokeny v systémové klíčence | libsecret |
| `github` | záložka GitHub (tvoje repozitáře, hledání, klonování) | libsoup 3, json-glib ≥ 1.6, git |
| `torrent` | záložka Torrents (Transmission přes RPC) | libsoup 3, json-glib ≥ 1.6 |
| `claude` | záložka Claude (asistent pracující ve složce) | json-glib ≥ 1.6; program `claude` (Claude Code) |
| `ollama` | záložky Ollama a Radiance (místní model AI) | libsoup 3, json-glib ≥ 1.6; běžící server Ollama nebo server s OpenAI API |
| `vte` | terminály v záložce listeru | VTE pro GTK 4 (`vte-2.91-gtk4`) |
| `webkit` | HTML stránky živě v náhledu a v HTML vieweru | WebKitGTK 6 (`webkitgtk-6.0`) |
| `tox` | Tox chat s posíláním souborů a hovory | toxcore (s toxav), PipeWire, libsoup 3, qrencode |
| `share` | sdílení složky přes web | libsoup 3 (qrencode pro QR kód) |

### Gentoo

Ebuild `app-misc/OpusFM` je v overlayi **lotrando** (na opusfm.works). Jednou overlay přidáš; pak se OpusFM
aktualizuje s ostatními balíčky:

```sh
sudo curl -o /etc/portage/repos.conf/lotrando.conf https://opusfm.works/lotrando.conf
sudo emaint sync -r lotrando
sudo emerge --ask app-misc/OpusFM
```

USE flagy zapnuté ve výchozím stavu: `avfs`, `fonts`, `gif`,
`github`, `keyring`, `lto` (menší program), `mpv`, `share`, `sourceview`, `svg`, `taglib`, `torrent`, `vte`, `webp`,
`yt-dlp`; vypnuté: `avif`, `cdda` (zvukové CD s cdparanoia), `cdr` (vypalování disků), `claude`, `dseg` (digitální
písmo kalkulačky), `heif`, `jpegxl`, `ollama` (záložka Ollama), `tox`, `webkit`, `whisper` (diktování).

Pro SFTP, FTP a SMB je potřeba `gnome-base/gvfs` s `USE=fuse` (a `sftp` / `samba`).

### Knihovny a externí programy

Jejich verze a programy, které chybějí, ukáže Settings → About.

| Knihovna | K čemu |
|---|---|
| GTK 4, GLib / GIO, Pango, Cairo, gdk-pixbuf | okna, seznamy, soubory, sítě (GVfs), D-Bus (tray ikona), obrázky |
| libmpv (volitelně) | vestavěný přehrávač |
| GtkSourceView 5 (volitelně) | barevná syntaxe v editoru |
| libsecret (volitelně) | hesla serverů a tokeny v klíčence |
| libsoup 3, json-glib (volitelně) | záložky GitHub a Torrents |
| WebKitGTK 6 (volitelně) | HTML stránky živě v náhledu a v HTML vieweru |
| toxcore, PipeWire, qrencode (volitelně) | Tox chat, jeho hovory a QR kód tvého Tox ID |
| TagLib 2 (volitelně) | Edit Tags, tagy ripovaných CD |
| VTE pro GTK 4 (volitelně) | terminály v záložce |

| Externí program | K čemu |
|---|---|
| `mpv` | přehrávač mimo OpusFM (bez libmpv) |
| `yt-dlp` | YouTube (hledání, přehrávání, stahování) |
| `whisper-cli` (whisper.cpp), `curl` | diktování a Audio to Text / SRT; stažení modelu (Settings → Services → Speech) |
| `avfsd` | archivy jako složky (AVFS) |
| `kitty` (nebo foot, alacritty, …) | terminál |
| `ssh`, `git` | SSH, SFTP; funkce Gitu a klonování |
| `sudo` | OpusFM jako root, připojení SMB přes CIFS |
| `mount.cifs` | SMB přes jádro (CIFS) |
| `udisksctl` | připojování disků a USB flashek |
| `xdg-open` | výchozí programy systému |
| `qfile` (Gentoo `portage-utils`) | *Version*: ke kterému balíčku soubor patří |
| `7z`, `zip`, `rar`, `tar`, `xz`, `zstd`, `lha` | tlačítka pro balení a rozbalování archivů |
| `transmission-daemon` / `-qt` / `-gtk` | záložka Torrents |
| `ffmpeg` (`ffprobe`) | Zvukové CD, Convert Audio / Video, datový tok v přehrávači |
| `cdparanoia` | opakované čtení poškozených zvukových CD |
| `xorriso` (libisoburn) | vypálení obrazu na CD, DVD nebo Blu-ray |

## Spuštění

```
opusfm [levá_složka] [pravá_složka]
opusfm --version
opusfm --edit SOUBOR…  (-e …)     # jen editor
opusfm --view SOUBOR…  (-v …)     # jen prohlížeč (obrázky, Markdown, video, text)
opusfm --askpass [dotaz]         # grafické okno pro heslo (sudo -A, SSH_ASKPASS)
```

Složka zadaná na příkazové řádce má přednost před uloženými záložkami toho listeru. Systém OpusFM nabízí jako
program pro otevírání složek, takže ho jde zvolit jako výchozí.

**Jen editor:** `opusfm --edit SOUBOR…` (zkráceně `opusfm -e SOUBOR…`) otevře soubory v editoru OpusFM (F4) bez správce
souborů; soubor, který ještě neexistuje, otevře prázdný a Uložit ho vytvoří; s tvým písmem
editoru a zalamováním; soubory roota uloží přes sudo s oknem pro heslo. Nastavení Portage ve FUGIS (fugis-portage)
s ním upravuje `/etc/portage`.

**Jen prohlížeč:** `opusfm --view SOUBOR…` (zkráceně `opusfm -v SOUBOR…`) otevře to, co pro ten soubor otevírá
samotný OpusFM, bez správce souborů: obrázky v prohlížeči obrázků (s ostatními obrázky složky), Markdown v prohlížeči
Markdownu, video a hudbu v přehrávači, cokoli jiného v prohlížeči textu. Systém nabízí OpusFM jako program pro
obrázky, Markdown a textové soubory („Prohlížeč OpusFM“). Aby je jiné programy (Firefox, Tox …) otevíraly v OpusFM
bez ptaní, zaškrtni **Settings → File types → Other programs open in OpusFM: Pictures, Markdown, Text files** (jen pro
tebe; po odškrtnutí platí zase to, co měl systém předtím).

**Uvítání a co je nového:** první spuštění otevře uvítací okno (poděkování, pomoc, odkazy); po každé aktualizaci
jednou ukáže, co je v té verzi nového (`welcome.conf` si pamatuje verzi a jazyk EN / CZ); starší verze rozbalí
*Earlier versions*. Kdykoli znovu: Settings → About → *Welcome and what's new…* nebo funkce `welcome`.

OpusFM je **tmavý** i na světlém desktopu (XFCE, KDE …): téma GTK Adwaita v tmavé variantě. Settings → General →
Behavior → *Always dark* vypnuté: vlastní téma desktopu.

## Listery a klávesy

**Ctrl+?** (nebo Ctrl+F1, funkce `shortcuts`) otevře okno se všemi klávesami OpusFM: listery, okno a záložky,
hudební přehrávač (jeho klávesy, jak jsou nastavené), záložky, ostatní okna a zkratky tvých vlastních tlačítek.
Klávesy ukazují i bubliny tlačítek. F1 otevře tuhle dokumentaci. Na učení kláves: Settings → General → Behavior →
*Show the keys pressed*: malé okénko těsně nad tlačítky na chvilku ukáže každou použitou zkratku („Ctrl+T  New
tab“), i klávesy listeru (Backspace, Alt+←, Ctrl+H …), jako ve videonávodech.

**Příkazová paleta** (**Ctrl+Shift+P**, funkce `palette`): okénko uprostřed aktivního listeru (lister pod ním ztmavne)
se všemi funkcemi OpusFM, tvými vlastními tlačítky, složkami ze sloupce cest, připojenými disky (Enter disk otevře;
nepřipojený připojí) a uloženými servery z Connections (Enter se připojí; seznam se čte z klíčenky na pozadí, nikdy
s oknem na heslo). Seznam je pod nadpisy: *Recently used*, *Mounted disks*, *Servers*, *Folders*, *Functions*
(Settings → Listers → Lists → *Command palette: sorted into groups*, `palette_groups=0` v `[ui]` = jeden seznam A–Z).
Píšeš a seznam se zužuje (slova v libovolném pořadí, hledá se i v celém popisu, který je v bublině řádku); ↑ ↓ (nebo
Tab) vybírají, **Enter** nebo klik funkci spustí přesně jako její tlačítko, **Esc** nebo klik vedle okénko zavře. Před
každým řádkem stojí tlačítko tvé lišty, které tu funkci má, stejně velké jako na liště, s jeho popiskem a barvami
(tlačítko se dvěma funkcemi má řádek pro každý klik); klávesová zkratka stojí vpravo jako klávesa. Naposledy použité
funkce jsou nahoře (`~/.config/opusfm/palette-recent`). Tlačítka jde vypnout: Settings → Listers → Lists → *Command
palette: show the buttons* (`palette_chips=0` v `[ui]`).

**Moduly v záložkách** (Tox, Torrents, GitHub, Apps, Claude, Ollama, Radiance): každý je jen v jedné záložce; když ho otevřeš znovu,
ukáže se jeho záložka v kterémkoli listeru (Claude, Ollama, Radiance: jedna záložka pro každou složku). Složka
otevřená nad modulem (tlačítko cesty, disk …) se otevře v nové záložce a modul zůstane. Obojí jde změnit v Settings
→ General → Modules (*One tab per module*, *Folders open beside a module*). Co modul ukáže v druhém listeru (soubory
torrentu, soubor přijatý v Toxu, naklonovaný repozitář, složku terminálu), nikdy nenahradí složku, která je tam
otevřená: vybere se záložka, která tu složku už ukazuje, jinak se otevře nová. Settings jsou vždy jen v jedné záložce;
webová stránka otevře pokaždé novou záložku; *Terminal Here* se otevře přes seznam téže záložky (viz
[Terminál](#terminál-příkazová-řádka-ssh)), ostatní terminály v nové záložce.

| Klávesa / akce | Co dělá |
|---|---|
| Tab | přepne aktivní lister |
| Enter, dvojklik | vstoupí do složky, nebo otevře soubor podle [typů souborů](#typy-souborů) |
| šipka doleva | o složku výš |
| šipka doprava | vstoupí do složky (nebo archivu) pod kurzorem |
| Backspace, Alt+Up | o složku výš, kurzor na složce, ze které jsi přišel |
| řádek `..` | o složku výš (vždy první řádek) |
| psaní | skočí na první jméno, které začíná tím, co píšeš (písmena napsaná do 2 s tvoří jedno jméno) |
| Insert, mezerník | označí řádek pod kurzorem (Insert jde dál; mezerník a označování pravým tlačítkem i změří velikost složek, několik vedle sebe); potom šipky, PgUp / PgDn, Home / End jen posouvají kurzor a označení zůstává |
| Esc | zruší označení (označování klávesnicí ukončí i klik levým tlačítkem nebo jiná složka) |
| Ctrl+H | ukáže / skryje skryté soubory |
| Ctrl+L | pole s cestou; Enter tam přejde (`~` funguje, adresy serverů taky) |
| ▾ vedle ◀ ▶ (na konci pole s cestou, když jsou skryté), nebo klávesa pod Esc (vlevo od 1) | poslední složky této záložky (nejnovější nahoře, až 200; vidět je 10, zbytek se roluje): klik tam přejde, klik jinam seznam zavře |
| ◀ ▶ u cesty, Alt+Left / Alt+Right | zpět / vpřed po složkách záložky; kde šipky stojí (vlevo od cesty, vpravo od ní, kolem ní, skryté), se nastavuje pro každý lister v Settings → Listers → Lists → *History arrows* (`nav_left` / `nav_right` v `[ui]`) |
| klik na nadpis sloupce | řazení (složky zůstávají nahoře) |
| pravý klik na nadpis sloupce | sloupce **této záložky**: každý sloupec se zaškrtávátkem; *As in Settings* se vrátí na Settings → Listers → Columns. Záložka si své sloupce drží, dokud ji nezavřeš, i po restartu; pozdější změna v Settings ji nechá, jak je |
| otevření složky | Settings → Listers → Columns → *When another folder opens in a tab*: sloupce se přizpůsobí nejdelším textům (jako Fit Columns, výchozí), výchozí šířky (jako Columns: reset, `fit_auto=reset`), **moje uložené šířky** (`fit_auto=saved`: šířky, které si nastavíš, uložené pravým klikem na nadpisy sloupců → *Save these widths for every folder*, nebo tažením, když je tohle zvolené; každé okno se s nimi otevře; drží se v `columns.conf`), nebo zůstanou, jak jsou (`fit_auto=0`). **Fit Columns** udělá každý sloupec přesně tak široký jako jeho obsah (jako dvojklik na okraj sloupce), **Columns: reset** rozloží sloupce na celou šířku. Šířky upravené myší zůstanou ve své složce (i po restartu), dokud se v té záložce neotevře jiná složka, a stanou se šířkami každé později otevřené záložky; stejně tak řazení zvolené klikem na nadpis sloupce (obojí i po restartu). Fit nikdy nevytlačí sloupce z dohledu: dlouhé jméno se zkrátí („…“), aby Type, Git … zůstaly v listeru |
| Ctrl+T / Ctrl+W | nová / zavřít záložku |
| Ctrl+PgDn / Ctrl+PgUp | další / předchozí záložka |
| Ctrl+, | nastavení |
| Ctrl+Shift+P | příkazová paleta: najdi kteroukoli funkci psaním a spusť ji |
| F1 | tato dokumentace |

**Záložky:** každý lister má vlastní; všechny mají stejnou šířku, `+` přidá novou, `×` zavře (v jediné záložce
listeru `×` zavře modul a vrátí se jeho složka). Záložky se pamatují a tažením se mění jejich pořadí. **Ctrl +
tažení** záložky na lister udělá její **kopii**. **Prostřední tlačítko myši** (kolečko) na složce ji otevře v nové
záložce. **Žádná složka se neotevře dvakrát:** místo, napsaná cesta nebo nová záložka složky, která už je v tomto
listeru otevřená, přepne na její záložku.

**Kopie celého listeru:** *Copy Lister* (`lister_copy`, **Ctrl+Shift+D**) udělá z druhého listeru kopii aktivního
(záložky, složky, skryté soubory); *Copy Lister Back* (`lister_copy_back`) udělá opak.

**Pruh nadřazené složky:** úzký pruh vedle seznamu funguje jako parent gadget z Directory Opus: levý klik = o složku
výš, pravý klik = zpět do předchozí složky.

**Výběr** je oddělený od kurzoru. Pravým tlačítkem myši: stisk a tažení označí řádky (nebo je odznačí, když první
z nich označený byl); prostý pravý klik přepne jeden řádek. *Select all / none / invert* existují pro aktivní i druhý
lister.

**Stavový řádek** listeru: počet složek a souborů s jejich celkovou velikostí, výběr a jeho velikost, volné místo na
disku, skryté položky a v repozitáři Gitu větev (`⎇ main ↑2 ↓1`).

**Spodní lišta:** datum a čas, volné místo na disku, RAM, zatížení CPU a jádro. Ukazuje i **běžící příkazy**
z tlačítek (`Running: zip`); když skončí, oba listery se znovu načtou. Barvu jejího pozadí a textu jde nastavit jako
u tlačítka (Settings → Look → Colors → *Bottom bar background* / *Bottom bar text*).

## Operace se soubory

| Klávesa | Akce |
|---|---|
| F5 | kopírovat výběr do druhého listeru |
| F6 | přesunout výběr do druhého listeru |
| F2 | přejmenovat: jméno je vybrané (bez přípony); **Tab** vybere příponu, pak celé jméno, pak zase jméno (Shift+Tab zpět); **abc / ABC / Abc** změní písmena vybrané části, **a_b** udělá z mezer podtržítka, **_ ↔ -** prohodí podtržítka a pomlčky, **Clean** odstraní diakritiku (č → c) a divné znaky a zdvojené mezery / podtržítka / tečky udělá jednou, **↺** vrátí jméno, jak bylo; Settings → General → *Underscores in names* dělá z mezer podtržítka samo (nový soubor, nová složka, přejmenování, kopie / přesun pod jménem); **Alt+1 … Alt+7** je zmáčknou v jejich pořadí bez myši (i v Move as / Copy as); `archive.tar.gz` bere `tar.gz` jako příponu. **Víc vybraných souborů:** jeden po druhém („Rename (2 of 3)“): Enter přejmenuje a jde dál (beze změny = nechá, jak je), kliknuté tlačítko (abc, Abc, Clean …) zůstane zvýrazněné a mění i další jména, druhý klik ho vypne (i v Copy / Move as); Cancel skončí. Přejmenovanou složku otevřenou v jiném listeru nebo záložce OpusFM sleduje i tam (její cestu a jméno záložky) |
| Shift+F6 | [hromadné přejmenování](#hromadné-přejmenování) |
| F7 | nová složka (funkce `new_file` / `new_file_edit` udělají nový soubor) |
| F8, Shift+Delete | smazat natrvalo (vždy se zeptá) |
| Delete | přesunout do koše (zeptá se); `empty_trash` ho vysype |

Operace běží na pozadí s oknem průběhu a tlačítkem Cancel; několik kopírování čeká ve frontě. **Minimize** dá okno do
pruhu hlavního okna (tam, kde je ukotvený přehrávač): malý čip se jménem, malým ukazatelem a procenty; víc čipů se
o šířku dělí rovným dílem (jeden: levá polovina, dva: každý polovinu), jméno dostane tolik místa, kolik potřebuje,
ukazatel zbytek; klik na čip vrátí jeho okno. Jejich nejmenší šířka: Settings → Tabs & Window → Button bar → *Minimized window: minimal width* (`chip_width=`). Dotaz
(přepsat?) vrátí okno samo; když úloha skončí, její čip zmizí. Rychlost a zbývající čas jsou vyhlazené a mění se
dvakrát za sekundu. Při konfliktu se OpusFM zeptá (Overwrite / Skip / Overwrite all / Overwrite all older / Skip all
/ Cancel; *older* přepíše jen cíle starší než kopírovaný soubor). Složky se kopírují i s podsložkami, symbolické
odkazy zůstanou odkazy, atributy se zachovají. Potom listery znovu načtou své složky a kurzor zůstane, kde byl. Pravý
klik na tlačítko operace udělá opačný směr.

## Náhledy a stav Gitu

**Náhledy** (Settings → Listers → Thumbnails):
- *Thumbnails in the list*: malý náhled (velký jako ikona) místo ikony,
- **`view_grid`** (tlačítko *Grid / List*) přepne aktivní lister na **mřížku náhledů** a zpět (pamatuje se pro každý
  lister). Velikost: *Small / Medium / Large*, přímo v listeru: tlačítko s obrázkem na konci řádku cesty (v mřížce)
  nebo **Ctrl + kolečko myši** nad mřížkou, plynule po 16 px od 64 do 320 px (také Settings → Listers → Thumbnails).
  Výběr, kurzor, Enter, F5 … fungují jako v seznamu.

Náhledy se dělají na pozadí a ukládají do společné mezipaměti `~/.cache/thumbnails` (používá ji i Nautilus, Dolphin,
Thunar …), takže příště jsou hned. Fotky z mobilu se otočí podle údajů EXIF. Fungují i uvnitř archivů.

**Sloupec Git** (*Git status*, zvlášť pro levý a pravý lister): **M** změněný, **A** přidaný, **D** smazaný,
**R** přejmenovaný, **U** konflikt, **?** nesledovaný, **!** ignorovaný (barevně). Složka ukáže nejdůležitější
písmeno svého obsahu. Obnoví se chvilku po změně; mimo repozitář je prázdný.

## Porovnání složek a souborů

**`compare`** porovná složky obou listerů **včetně podsložek** (na pozadí) podle jména, času a velikosti, ne obsahu.
Potom v obou listerech označí, co je **jen na té straně nebo novější**; Copy (F5) je pak srovná. Stejný čas s jinou
velikostí: označené na obou stranách.

**`diff`** ukáže **rozdíly dvou textových souborů** (`diff -u`): přidané řádky zeleně, odebrané červeně, bloky
modře, nahoře shrnutí. Které soubory: dva označené v aktivním listeru, jeden tady a jeden označený ve druhém
listeru, nebo soubor stejného jména ve složce druhého listeru.

**`checksum`**: MD5, SHA-1, SHA-256 a SHA-512 vybraných souborů, s polem pro porovnání se zadaným součtem.

**`write_image`** zapíše obraz disku (.iso, .img …) na **USB flashku nebo paměťovou kartu**, nebo ho vypálí na **CD,
DVD či Blu-ray** (vnitřní nebo USB vypalovačka): dej kurzor na obraz, zmáčkni tlačítko, v okně vyber flashku nebo
vypalovačku a potvrď. Nabídnou se jen USB / vyměnitelné disky a vypalovačky, nikdy disk běžícího systému; flashka
menší než obraz je zašedlá. Flashka se odpojí a zapíše přes `dd`, disk se vypálí přes `xorriso` (přepisovatelný se
nejdřív smaže, na konci se disk vysune; USE `cdr`, dev-libs/libisoburn), obojí jako root (zeptá se okno OpusFM na
heslo), s ukazatelem průběhu a tlačítkem Stop.

## Archivy (AVFS)

Enter na archivu (tar, tar.gz, tar.bz2, tar.xz, zip, rar, 7z, deb, rpm …) ho otevře jako složku. Cesta zní
`/cesta/soubor.tar.gz#/složka` a pole s cestou dostane oranžový rámeček; `..` z kořene archivu se vrátí do skutečné
složky. **Kopírování ven funguje; zápis dovnitř (přesun, mazání, přejmenování, nová složka) je zablokovaný.**

OpusFM si sám připojí FUSE démona `avfsd` na `~/.avfs`, když je v `PATH` (jinak spusť `mountavfs`). `OPUSFM_AVFS`
změní místo připojení, `OPUSFM_AVFSD` program; odpojíš ho `fusermount -u ~/.avfs`.

## Tagy hudby

**Edit Tags** (funkce `tags`, tlačítko druhé banky): tagy vybraných hudebních souborů nebo hudby ve vybraných
složkách: MP3, FLAC, M4A, OGG, Opus, WAV … Název, interpret, album, rok, žánr, stopa, disk, komentář a obal. Na
začátku jsou vybrané všechny soubory: rok, žánr nebo interpret napsaný vlevo jde do všech; klikni na soubor (Ctrl,
Shift = víc) a změníš jen ten. *From File Names* vyplní stopu a název ze jmen jako `01 - Název.mp3`, *Number Tracks*
je očísluje. Změny jsou tučně až do **Save**; samotný zvuk se nikdy nemění. Potřebuje TagLib 2 (USE `taglib`).

## Zvukové CD

Zvukové CD je tlačítko **CD Audio** ve sloupci cest. Jeho stopy dostanou jména písní z
[MusicBrainz](https://musicbrainz.org) (jako CDDB; posílají se jen délky stop; potřebuje `curl`). **F5 (Copy)**
převede vybrané stopy rovnou do složky druhého listeru: FLAC, MP3 (128–320 kbit/s nebo proměnný), Opus, M4A, OGG
nebo WAV, s písní, interpretem a albem zapsanými do souborů, do nové složky *Interpret - Album* s předním obalem
jako `cover.jpg` a, když ho někdo naskenoval, s bookletem ve složce `Booklet` (potřebuje `ffmpeg`, obal `curl`).
Tlačítko Convert Audio otevře stejné okno. S nainstalovaným `cdparanoia` se poškozená místa čtou znovu a `rip.log`
říká, jak se která stopa přečetla. Tažení myší kopíruje obyčejné soubory WAV.

## Servery: SFTP, FTP, SMB, WebDAV

Servery jdou přes GVfs jako ve správcích souborů GNOME, připojené jako složky přes GVfs FUSE, takže kopírování,
mazání, prohlížeč, editor i přehrávač fungují jako na místním disku.

**Do pole s cestou** (Ctrl+L) napiš adresu a dej Enter:

```
sftp://uzivatel@server/slozka
sftp://uzivatel@server:2222/slozka   (jiný port)
ssh://uzivatel@server/               (totéž co sftp)
ftp://server/
smb://server/sdileni
dav://server/cesta   davs://server/cesta
```

O heslo se zeptá okno GTK (SFTP použije i tvůj SSH klíč a agenta). Server se pak ukáže ve sloupci médií (pravý klik na jeho tlačítko ho odpojí; zavřou se všechny záložky na tom serveru, jediná záložka listeru přejde
domů).

**Connections** (`connect`, Ctrl+Shift+K) je seznam uložených serverů: jméno, **skupina**, protokol, host, port,
uživatel, počáteční složka a **heslo**.
- **Hesla** jdou jen do systémové klíčenky (libsecret; potřebuje běžící službu klíčenky, např. gnome-keyring nebo
  KeePassXC), nikdy do souboru.
- Server se nikdy neuloží přes jiný stejného jména a seznam držený v klíčence se nikdy nezapíše zpátky jako prostý
  text; když klíčenka něco nevezme, okno to řekne.
- **Seznam serverů** je taky v klíčence, šifrovaný („OpusFM: saved servers“); `connections.conf` jen říká, že tam je.
  Bez libsecret zůstane soubor čitelný jen pro tebe (0600).
- **SSH klíče:** *Import ssh config* udělá z `~/.ssh/config` položky SFTP; `ssh` si vezme klíč, port, uživatele
  i ProxyJump z konfigurace.

## Sdílení složky přes web

Malý souborový server v OpusFM: nasdílíš složku po síti – do mobilu, na jiný počítač nebo do virtuálního počítače –
jedním kliknutím, bez instalování čehokoli.

Funkce **share_web** (Network and services) nasdílí složku listeru přes HTTP přímo z OpusFM, bez webového serveru:
stránka s ikonami podle typu, náhledy obrázků, velikostmi a daty, **řazením klikem na nadpis sloupce** (jméno,
velikost, změněno, typ; znovu = obráceně), polem na filtrování, ikonou stažení u každého souboru a přepínačem světlá /
tmavá / podle systému. **Obrázky, filmy a hudba se otevřou v okně nad stránkou** (žádná nová stránka): ← → nebo
přejetí prstem přepne na další stejného druhu, Esc / ✕ / klik vedle ho zavře, tlačítko Zpět v mobilu taky; hudba hraje
dál jako playlist složky; ve filmech jde přetáčet (server posílá i části souboru). **Celá složka jako jeden ZIP**:
*ZIP* nahoře (zobrazená složka) nebo ikona u každé složky; balí se za běhu (nic se neukládá, ZIP64 pro velké
soubory), prohlížeč ukazuje, kolik zbývá. Ikony (Tabler) mají barvy tvých typů souborů, zvýraznění barvu OpusFM
a otevřená stránka se přebarví sama, když přepneš paletu. Okno ukáže složku a kolik se sdílí, adresy po řádcích
s tlačítkem kopírování (tento počítač, virtuální počítač jako `http://10.0.2.2:port`, místní síť), **QR kód** pro
mobil, *Stop automatically* (nikdy, 15 minut, 1 hodina, 4 hodiny) a jak dlouho běží; *Stop sharing* vlevo,
*Minimize* a *Open in the browser* vpravo. **Víc složek najednou**, každá na svém portu (obsazený port: další
volný); tlačítko znovu ve sdílené složce vrátí její okno. Minimalizované sdílení je čip jako u kopírování, pod
tlačítky (nad spodní lištou): cesta ke složce, adresa, jak dlouho běží, kolik zbývá.
Jen čtení, jen ta složka a co je pod ní; skryté soubory a odkazy ven z ní vynechá. Ve výchozím stavu ji otevře jen
tento počítač (a jeho virtuální počítače); *Also for the local network* pustí i jiné počítače a mobily. Zavření okna
to sdílení ukončí. Parametr tlačítka: první port a `lan`, např. `8000 lan` (prázdný = 8000, jen tento počítač).
Volba mesonu / USE flag `share` (libsoup).

## Vestavěné nástroje

### Prohlížeč a editor textu

*View* (jen čtení, F3) a *Edit* (F4) otevírají soubory v **záložkách**: jedno okno prohlížeče a jedno editoru,
záložka pro každý soubor (soubor už otevřený: jeho záložka přijde dopředu). Záložka ukazuje jméno (● = neuložené
změny) a ✕, celou cestu po najetí myší; prostřední klik ji zavře, záložky jde přetahovat. Ctrl+Tab / Ctrl+Shift+Tab
(nebo Ctrl+PgUp / PgDn) je přepínají, Esc / Ctrl+W / Close zavřou záložku (poslední: okno). Zavření okna
s neuloženými soubory se zeptá jednou na všechny. S GtkSourceView 5 je syntaxe barevná (jazyk podle přípony, typu
obsahu a řádku `#!`), v tématu One Dark nebo v barvách tvého terminálu (Settings → Look). Písmo kódu (`font_code`)
se používá všude, kde se ukazuje kód. Zalamování řádků je přepínací tlačítko a pamatuje se. Uložení obnoví lister,
který soubor ukazuje. **Hledání** (Ctrl+F, F3 / Shift+F3) obarví každý nález jemně žlutě a aktuální oranžově. Barva
textového kurzoru: Settings → Look → Colors → *Text cursor*. Soubor, do kterého nesmíš psát (např. v `/etc`), se otevře
a uloží přes sudo: okno OpusFM se jednou zeptá na heslo, titulek ukáže **(root)**.

### Prohlížeč obrázků

*View picture* (`@image`): zvětšení, posun tažením, otočení, celá obrazovka, předchozí / další obrázek složky. Delete
přesune obrázek do koše (zeptá se). Obrázek se otevře ve skutečné velikosti (1:1); větší se zmenší, aby se vešel do
okna. Zvětšuje se tlačítky + / −, klávesami nebo kolečkem myši; v Settings → Player & YouTube → *Image viewer* může kolečko místo toho
přepínat na předchozí / další obrázek (pak zvětšuje Ctrl + kolečko). Velký obrázek se posouvá tažením.

### Přehrávač (mpv)

*Play* (`@play`) používá **libmpv** uvnitř OpusFM s tvým `~/.config/mpv` (`mpv.conf`, `input.conf`, skripty).
- Ovládání se po chvilce bez myši samo schová, i na celé obrazovce.
- Soubory složky tvoří playlist. **Esc** zavře (nejdřív opustí celou obrazovku).
- **Hlasitost** se pamatuje, hudba a video každé svou: nový přehrávač začne tak hlasitě, jak ten poslední skončil
  (přednost před `volume=` z `mpv.conf`; uložená v `~/.config/opusfm/player.conf`).
- Když hraje video nebo hudba (ne v pauze), plocha se nezamkne, nevypne monitory ani neuspí (OpusFM o to požádá přes
  `org.freedesktop.ScreenSaver`, který poslouchá hypridle, KDE, Xfce i GNOME).
- **Hlasitost** si přehrávač pamatuje, hudba a video každé zvlášť: nový přehrávač začne tak nahlas, jak byl ten
  poslední (má přednost před `volume=` v `mpv.conf`; drží se v `~/.config/opusfm/player.conf`).
- **Zvuk** se otevře v malém okně s obalem (`cover`, `folder` nebo `front` .jpg / .png / .webp ve složce).
- Vedle názvu a v náhledu (F9): formát a datový tok, např. *MP3 320 kbit/s*, *MP3 variable ~245 kbit/s*,
  *FLAC lossless 16 bit / 44.1 kHz* (potřebuje `ffprobe` z ffmpeg).
- **Dock / Undock:** zvukový přehrávač se sklopí do pruhu dole v hlavním okně (obal, název, ovládání, playlist)
  a hudba hraje dál. Fungují multimediální klávesy i MPRIS. Kde se ukotví, spolu s lištou hovoru Tox (vždy obojí na
  jednom místě): Settings → Player & YouTube → *Docked player and Tox call*: úplně dole (jeden pruh se spodní lištou)
  nebo nad tlačítky. **Ctrl+Esc** v hlavním okně zastaví a zavře hudební přehrávač (také funkce `player_stop` na
  tlačítku).
- **Přehrávač z klávesnice** (když hraje hudba, v hlavním okně i v okně přehrávače). Klávesy jde změnit v **Settings →
  Player & YouTube → Keys** (klikni do pole a zmáčkni klávesu; Backspace = výchozí, Delete = vypnuto). Bez hudby
  klávesy dělají, co dělaly předtím (Ctrl+P: okno náhledu). Multimediální klávesy klávesnice jdou přes systém (MPRIS)
  a fungují vždy; v textových polích (cesta, hledání) klávesy patří textu.
- Přehrávač ve vlastním okně: **pravé tlačítko** na obalu ukáže, co je o písni známo, tlačítko seznamu stopy, obojí
  přes obal. Jeho barvy (i barvy okna videa) jsou ze systému, nebo z OpusFM (Settings → Player & YouTube → *Player
  window colors*).

  | Klávesa (výchozí) | Dělá |
  |---|---|
  | Ctrl+Esc | zastaví a zavře hudební přehrávač |
  | Ctrl+← / Ctrl+→ | předchozí / další stopa |
  | Ctrl+Space | pauza / přehrávat |
  | Ctrl+U | ukotví přehrávač do spodní lišty / vrátí ho do vlastního okna (U = undock) |
  | Ctrl+P | otevře / schová seznam stop, playlist (šipky a Enter vyberou stopu, zavře ho i Esc) |
- **Audioknihy s titulky:** když vedle hudebního souboru leží `.srt` (stejné jméno), přehrávač ukazuje právě čtenou
  větu: dole na obalu, nebo bez obalu uprostřed prázdné plochy se dvěma předchozími větami slaběji nad ní. **V** je
  schová / ukáže.
- Ve videích: seznamy **Audio track** a **Subtitles**. Dekódování na GPU, kde to jde (`hwdec=auto-safe`).

### Markdown viewer

Soubory `.md` se otevřou naformátované (*Markdown viewer*, `@markdown`): nadpisy, tučné, kurzíva, přeškrtnutí, kód
(v písmu kódu), seznamy a zaškrtávací seznamy, citace, čáry, odkazy a tabulky. Odkazy na nadpisy posunou stránku,
odkazy na soubory se otevřou vedle zobrazeného souboru, webové odkazy v prohlížeči.

### HTML viewer

S WebKitGTK (`webkit`) se HTML stránky ukazují živě, s jejich CSS, JavaScriptem a obrázky: v náhledu (sleduje kurzor)
a ve vlastním okně (*HTML page viewer*, `@html` v typu souboru). Odkazy na jiné místní soubory se otevřou na místě,
webové odkazy ve tvém prohlížeči. Stránka se **sama znovu načte**, když ji uložíš, nebo soubor v její složce či ve
složkách přímo pod ní (CSS, skripty, obrázky). Esc zavře okno, F5 stránku znovu načte, Ctrl + / Ctrl − / Ctrl 0
zvětšují. Dvojklik na `.html` dál otevře tvůj prohlížeč, pokud jeho typ souboru neříká `@html`.

**WebKit se drží naživu:** stránka, jejíž webový proces spadl, se sama znovu načte (po třech pádech za minutu se
ukáže stránka s důvodem a tlačítkem Reload). Po uspání a jednou za minutu OpusFM kontroluje, že každý webový pohled
odpovídá; ten, který visí, se ukončí a jeho stránka se načte znovu. Když se WebKit rozbil a nezbylo žádné webové
okno, další začne čerstvou relaci WebKitu (přihlášení zůstanou). Všechno se zapisuje do `debug.log`.

**Webové stránky v záložce:** funkce *Web page in a new tab* (`web`) otevře malý prohlížeč jako záložku listeru,
s adresním řádkem, Zpět, Vpřed a Reload. Její argument je adresa, která se otevře (např. `https://klikadesigns.cz`);
prázdný: napíšeš ji v záložce. Slova bez tečky se hledají přes DuckDuckGo. Ctrl+L = adresní řádek, Ctrl+R = znovu
načíst, Alt+Left / Alt+Right = zpět / vpřed, Ctrl + / − / 0 = zvětšení. Cookies (přihlášení) zůstanou i po restartu,
oddělené od tvého prohlížeče (`~/.local/share/opusfm/web`); funkce *Clear web data* (`web_clear`) je smaže
i s mezipamětí. **Reklamy a sledovače jsou blokované** seznamy pro blokování obsahu WebKitu, jako v GNOME Web
(výchozí EasyList, stahuje se jednou denně; Settings → Services → Web pages, kde to jde vypnout nebo přidat jiné
seznamy ve formátu JSON WebKitu / Safari). Stránky se řídí tmavým režimem systému (`color-scheme` 'prefer-dark' nebo
tmavé téma); *Force dark pages* na stejném místě udělá tmavou každou stránku (barvy převrácené, obrázky zachované).

### Náhledové okno

*Preview window* (Alt+P, nebo Ctrl+P, když nehraje hudba) sleduje kurzor aktivního listeru: obrázek, začátek textu,
obsah složky nebo údaje o souboru. Obrázky (i WebP) se ukazují 1:1, jen větší se zmenší, aby se vešly, nikdy se
neroztahují. Otevře se jako **záložka druhého listeru** (nebo v okně: Settings → Listers → Lists → *Preview*); znovu stejná klávesa nebo
zavření záložky ho ukončí.

### Další

**Hledání souborů** (Ctrl+F; výsledky jde ukázat, prohlédnout, upravit, kopírovat, přesunout nebo dát do koše),
**Práva a vlastník** (Alt+Enter), **Version** (balíček / `$VER:` / knihovna / `--version`), **Comment** (poznámka
k souboru jako na Amize, uložená jako rozšířený atribut), **Velikosti složek**, **YouTube viewer** (hledání,
přehrávání, stahování zvuku / videa přes `yt-dlp`, bez účtu). Černé místo přehrávače je tam od začátku; vedle
seznamu je sloupec hledání široký jako jeho tlačítka a video dostane zbytek; nad seznamem je video vysoké přesně
podle své šířky (16:9, bez černých pruhů) a hledání se seznamem dostanou zbytek.

**Kalkulačka** (funkce `calculator`): běžné klávesy a se *Scientific* sin / cos / tan a jejich inverzní funkce, ln,
log, √, mocniny, n!, π, e, závorky, stupně nebo radiány (*DEG | RAD* v hlavičce, svítí jako *Scientific*). Displej
je jako u kapesní kalkulačky: číslo, které píšeš, nebo výsledek velký, výraz malý nad ním (`2 + 3 +` ukáže 5). Enter
nebo `=` vezme výsledek; číslo napsané potom začne znovu, operátor pokračuje s ním. Esc smaže (a když je prázdno,
zavře), *Copy* (v hlavičce, u ukotvené malé čtvercové tlačítko před displejem) dá výsledek do schránky a blikne
barvou zvýraznění palety. Číslice displeje jsou ve světlém odstínu barvy palety, klávesy v písmu tlačítek (Settings
→ Look → Fonts and code colors → *Buttons*). Klávesnice funguje stejně jako klávesy (`,` i `.` jsou desetinná čárka; `2π`, `3(4+1)`,
`200*15%` fungují taky). Displej může mít **digitální písmo** jako skutečná kalkulačka: Settings → Look →
*Calculator display* → Digital (písmo DSEG, `media-fonts/dseg` z GURU; nainstaluje ho USE flag `dseg`). Digitální
displej svítí jako LCD, za číslicemi slabě prosvítají zhasnuté segmenty, a to v jedné ze čtyř barev: Settings → Look
→ *Digital display color* (zelená, žlutá, červená, modrá). **Minimize** v hlavičce ukotví kalkulačku jako
přehrávač: přes pruh nad tlačítky, zarovnanou s nimi (displej nad sloupcem cest, dvě klávesy nad každým tlačítkem
pod ní), a počítáš dál tam; šipka **↑** ji vrátí do okna, **✕** zavře. Kalkulačka se otevře tak, jak byla naposled
(ukotvená nebo okno).

### Zápisník (Notes)

**Notes** (funkce `notes`, Ctrl+Alt+N) je tvůj zápisník, v okně jako hlášení chyby. Vlevo poznámky s hledáním
(název i text), řazením (naposledy změněné, vytvořené, název) a připnutými nahoře; vpravo poznámka: název (prázdný
= její první řádek), text (napiš ho, nebo klikni na mikrofon v rohu a řekni ho), data. Všechno se **ukládá samo**
chvilku poté, co přestaneš psát. Nástroje: **Pin**, **Secret** (text jde šifrovaně do systémové klíčenky, soubor
drží jen název a data), **Date** (Ctrl+D), **OpusFM** (obrázek okna OpusFM do poznámky), **Picture…** (ze souboru);
obrázky stojí pod textem, klik je otevře, ✕ je odebere. Kopírovat, uložit jako textový soubor, smazat. Ctrl+N nová
poznámka, Ctrl+F hledání, Esc zavře. Nová poznámka, která zůstane prázdná, se neuchová. Poznámky jsou
v `~/.config/opusfm/notes/`.

### Magnet odkazy

**+** záložky Torrents přidá magnet odkaz (ten ze schránky už je v poli). Magnet kliknutý na webové stránce
v OpusFM jde taky do Transmission. *Open magnet links* (Settings → Services →
Torrents) udělá z OpusFM program systému pro magnet odkazy a soubory .torrent: kliknutý ve Firefoxu, Toxu … se
přidá do Transmission (otevře se jen okno s jeho soubory, viz *Torrenty*) a oznámení na ploše řekne, co se stalo
(„Torrent added: jméno“). Ve Firefoxu: Nastavení → Aplikace → *BitTorrent seed file* → *Použít výchozí systémovou*
(nebo OpusFM), jinak Firefox soubor .torrent jen stáhne.

## Undo (zpět)

**Ctrl+Z** (nebo funkce *Undo*, `undo`) vrátí poslední operaci se soubory; OpusFM si pamatuje poslední 3, dokud
běží. Nejdřív se zeptá. Kopírování: nové kopie jdou do koše; přesun a přejmenování: zpátky, kde a jak byly; koš:
položky se vrátí z koše; nová složka nebo soubor: odstraní se, dokud jsou prázdné. Vrátit jde jen to, co vzniklo
nově (přepsaný soubor je pryč), Undo nikdy nic nepřepíše a trvalé smazání (Shift+Delete) vrátit nejde: Undo to řekne.

## Terminál, příkazová řádka, SSH

**Run Script** (`script` bez parametru) spustí vybraný soubor, **Run as root** (`script_sudo`) ho spustí přes sudo;
obě se nejdřív zeptají na jeho parametry (posledních 8 se pamatuje pro každý skript: ↑ ↓ nebo ▾). Skript běží ve
tvém terminálu, spuštěném jako *Terminal Here* (`$TERMINAL`, konsole, kitty, foot …; kitty / alacritty s třídou
`opusfm-terminal`, foot s app-id `opusfm-terminal`, pro pravidla oken tvého kompozitoru), který na konci zůstane
otevřený, aby šel výstup přečíst.

| Funkce | Klávesa | Co dělá |
|---|---|---|
| Terminál v aktuální složce | Ctrl+Shift+T | terminál ve složce aktivního listeru (tvůj `$SHELL`) |
| Příkazová řádka | Ctrl+Shift+C | zeptá se na příkaz, spustí ho ve tvém shellu v aktuální složce |
| SSH relace | | okno SSH, pak `ssh …` v okně terminálu |

**Okno SSH** (`ssh`): účet, adresa a port (22, pokud ho nezměníš; ↺ 22 ho vrátí) ve vlastních polích; přepínače pro
grafické programy (`-X`), kompresi (`-C`), podrobnosti (`-v`) a soubor s klíčem (`-i`), pole pro další volby.
Příkaz, který z nich vznikne, je ukázaný nad nimi (tlačítko kopírování vedle něj ho zkopíruje). **Keep running after disconnect** spustí relaci
na serveru v **tmux** (jinak **screen**) pod jménem: co tam běží, jede dál, když zavřeš okno nebo spadne spojení,
a připojení se stejným jménem se k tomu vrátí. **Sessions…** vypíše uchované relace běžící na serveru (tmux
i screen) s *Connect* a *End* (ptá se bez hesla: potřebuje přihlášení klíčem). Poslední spojení se pamatují (▾ vedle
adresy).

**Terminály v záložce** (Settings → Services → Terminal, potřebuje `vte`): terminály se otevírají v záložce listeru,
s lištou nahoře: kopírovat, vložit, hledat, menší / větší text, vyčistit, nový terminál a složka: záložka zase ukáže
soubory, ve složce, kde terminál je (když tam běží program, v nové záložce). **F5** napíše na příkazovou řádku celé
cesty vybraných souborů. **Terminal Here** (Ctrl+Shift+T) otevře terminál ve stejné záložce přes její seznam, jako
Ctrl+O v Midnight Commanderu: když shell skončí (`exit`, Ctrl+D), seznam se vrátí, ve složce, kde shell byl naposled.
Pravé tlačítko otevře menu, Ctrl+klik otevře odkaz, upuštěné soubory napíšou svá jména. Všechny klávesy patří
programu v terminálu (Tab, Esc, F-klávesy; F5, když běží program) kromě Ctrl+Shift+C / V / A / F / K / T / L / W,
Ctrl+Page Up / Down (záložky), Ctrl+Tab (druhý lister) a Ctrl + kolečka. Ukončení OpusFM ukončí i to, co tam běží.

Pruh pod lištou ukazuje, co v terminálu běží a jak dlouho (u `emerge` i který balíček a kolikátý).

Není to kitty, ale **VTE**, terminál uvnitř GNOME Terminalu: kitty se do okna jiného programu vložit nedá. Barvy
a písmo se čtou z `~/.config/kitty/kitty.conf`, takže vypadá skoro stejně a řídí se jeho změnami (bez kitty má
vlastní).

| | Záložka v OpusFM | Kitty (vlastní okno) |
|---|---|---|
| Hodí se na | drobnosti, spuštění něčeho ve složce | dlouhé úlohy (kompilace …) |
| Po ukončení OpusFM | co tam běží, skončí | běží dál |
| Soubory listeru | F5 napíše jejich celé cesty | ne |
| Obrázky v terminálu | ne | ano |
| Velké výstupy | pomalejší | rychlejší |

S vypnutou volbou je terminál vnější: `$TERMINAL`, `x-terminal-emulator`, konsole, gnome-terminal, xfce4-terminal,
kitty, alacritty, foot, wezterm, lxterminal nebo xterm. kitty, alacritty a foot dostanou třídu okna
**`opusfm-terminal`**, takže je dlaždicový správce oken může nechat plovoucí. Hyprland:

```
windowrule = float on, match:class ^(opusfm-terminal)$
windowrule = size 1000 600, match:class ^(opusfm-terminal)$
windowrule = center on, match:class ^(opusfm-terminal)$
```

## Aplikace (záložka Apps)

**`apps`** otevře záložku s **nainstalovanými aplikacemi** (ze stejných souborů `.desktop` jako tvoje menu):
kategorie v pruhu nahoře, přes celou šířku a vypadající jako nadpisy sloupců listeru (All, Accessories, Development …;
klik ukáže jednu), aplikace pod ním. Psaní skáče, **Enter** aplikaci spustí. **Stavový řádek** (jako v listeru)
ukazuje vybranou aplikaci a její program; celý příkaz a její soubor `.desktop` jsou v bublině. **Ctrl + kolečko**
zvětší nebo zmenší ikony (velikost se pamatuje; `apps_icon=` v `[ui]`).

**F5 do záložky Apps** otevře soubory vybrané ve druhém listeru **v aplikaci pod kurzorem**: vyber fotky, dej kurzor
na GIMP, F5, a otevřou se v GIMPu.

**Pravý klik** na aplikaci → **Hide**: přestane se ukazovat (nic se neodinstaluje; uloženo
v `~/.config/opusfm/apps-hidden`). **Hidden (n)** v hlavičce ukáže skryté zešedle; pravý klik → **Show again**.

## Torrenty (záložka Torrents)

**`torrents`** otevře záložku s torrenty **Transmission**: `transmission-daemon`, nebo transmission-qt / -gtk se
zapnutým vzdáleným přístupem (*Preferences → Remote → Allow remote access*). OpusFM sám nic nestahuje; ukazuje
a řídí, co dělá Transmission (jeho RPC přes HTTP).

- Seznam se obnovuje každé 2 s: jméno, průběh, velikost, rychlost ↓ ↑, zbývající čas a stav. **Sloupce** jako
  v listeru: Name (kroužek před ním, jako ikona souboru), Speed (↓ ↑ a zbývající čas), Added (datum), Progress (%),
  Size, Ratio, Priority a Status; každá hodnota stojí pod svým nadpisem. Sloupce za Name jde **táhnout širší / užší** za
  okraj jejich nadpisu a **Fit Columns** je přizpůsobí nejdelšímu textu (*Columns: reset* = výchozí šířky); šířky se
  pamatují. V hlavičce: **Find a torrent** (text ve jménech), seznam **trackerů** (stránka, odkud torrent přišel;
  *All trackers* ukáže všechny) a **šnek** (pomalý režim): náhradní (pomalé) limity rychlosti celé Transmission
  zapnout / vypnout; když je zapnutý, tlačítko je oranžové a stavový řádek říká „🐌 slowed: ↓ … ↑ …“; pravý klik na něj
  nastaví jeho rychlosti. Vlastní limit jednoho torrentu: pravý klik → **Speed limit…** (0 = bez limitu; stavový
  řádek vybraného torrentu ho ukazuje). Klik na nadpis podle něj seřadí, další klik obráceně (šipka ukazuje jak);
  pamatuje se to. **Stavový řádek** jako v listeru (na stejném místě): kolik torrentů, jejich velikost, kolik se
  stahuje / seeduje / stojí a rychlosti ↓ ↑; jeden vybraný torrent ukáže své podrobnosti, víc vybraných jejich počet,
  velikost a rychlosti; klik do prázdného místa pod torrenty, Esc nebo odchod ze záložky výběr zruší (zase součty
  všech). Záložka lícuje s listerem naproti (řádek cesty, záhlaví, řádky, stavový řádek).
  **Průběh** (Settings → Services → Torrents): pruh pod jménem (dva řádky), malý kroužek před jménem, jehož čára jde
  dokola s průběhem, nebo nic; poslední dvě dávají jeden řádek na torrent, vysoký jako řádek listeru (Row spacing).
  Kroužek, pruh i texty řádku jsou **zelené**, když je hotovo, **oranžové** při stahování a **červené** při chybě.
- **Výběr, co stáhnout:** přidávaný torrent ukáže své soubory a složky se zaškrtávátky (mezerník nebo klik; složka
  přepne všechny své soubory; *All* / *None*); složky jsou na začátku zavřené, klik na šipku nebo jméno (nebo → / ←)
  je otevírá a zavírá; **Download** spustí jen zaškrtnuté, **Cancel** torrent zase odebere. Magnet odkaz nejdřív
  hledá svůj seznam souborů (*Download all* na něj nečeká). Torrent s jedním souborem začne hned. Později: pravý klik
  → **Choose files…**
- **Pravý klik** na torrent: menu s Resume, Pause, **Choose files…**, **Verify local data** (Transmission znovu
  přečte soubory a porovná je s torrentem; poškozené nebo chybějící části se stáhnou znovu, řádek ukazuje „Checking …
  %“), **Priority: High / Normal / Low** (vyšší dostanou víc linky), **Seed ratio…** (kdy vybrané torrenty přestanou
  seedovat: jako vlastní nastavení Transmission, při poměru, který napíšeš, nebo nikdy), Open folder a Remove. Sloupec
  **Ratio** (za Size) ukazuje odesláno / staženo; s jedním vybraným torrentem stavový řádek řekne jeho poměr a kdy
  přestane.
- **Mezerník** pozastaví / obnoví, **Delete / F8** odebere (s daty nebo bez), **Enter** otevře složku torrentu ve
  druhém listeru. **+** přidá magnet odkaz.
- **F5 do záložky Torrents** přidá soubory `.torrent` vybrané ve druhém listeru (i do démona na jiném počítači:
  soubor se pošle po síti).

Adresa, uživatel a heslo: **Settings → Services** (výchozí `http://localhost:9091`; heslo jde do klíčenky). Když se
OpusFM nemůže připojit, záložka řekne proč (adresa, 401 = špatné heslo, 403 = `rpc-whitelist`).

## Git a GitHub

**Sloupec Git** ukazuje stav souborů a **stavový řádek** větev s ↑ (commity napřed) a ↓ (pozadu). Funkce pro
tlačítka, pracují s repozitářem aktivního listeru:

| Funkce | Co dělá |
|---|---|
| `git_pull` | `git pull --ff-only` |
| `git_push` | `git push` (všechny commity, které ještě nejsou na serveru) |
| `git_commit` | zeptá se na zprávu a commitne **vybrané soubory**, nebo **soubor pod kurzorem**; s kurzorem na `..` (nic nevybráno) commitne **celou složku**: všechny změny, i nové a smazané soubory |
| `git_log` | historie (graf, větve, autoři) v okně |
| `git_status` | stav repozitáře (větev, změněné, připravené a nesledované soubory celého repozitáře, ať je vybráno cokoli) v okně; sloupec Git se znovu načte |
| `git_diff` | změny vybraných souborů (nebo složky) proti poslednímu commitu, barevně |
| `git_publish` | dá složku na GitHub: `git init`, všechno přidá, první commit, nový repozitář se jménem složky (soukromý / veřejný se zeptá), `origin`, push |

Na heslo k SSH klíči se zeptá okno (`opusfm-askpass`), když klíč nedrží ssh-agent; server viděný poprvé se přijme
(`StrictHostKeyChecking=accept-new`).

**Záložka GitHub** (`github`): uspořádaná jako lister. Jeden řádek na repozitář (**jméno – popis**) se sloupci
Language, Stars, Updated a Visibility; klik na nadpis sloupce řadí (znovu = obráceně), tažením jeho okraje ho
rozšíříš nebo zúžíš (šířky se pamatují). Před každým repozitářem stojí malá značka GitHubu; tlačítko **s řádky** v hlavičce (popisek *Descriptions after the names*)
skryje popisy (jen jména) nebo je zase ukáže. Hlavička je vysoká jako řádek s cestou, stavový řádek ukazuje počty
nebo vybraný repozitář; obojí stojí tam, kde je má lister (Settings). Psaní filtruje; **Enter naklonuje repozitář do
složky druhého listeru** (přes SSH s tvým klíčem, nebo HTTPS) s ukazatelem průběhu a Cancel a otevře ho; už
naklonovaný = jen otevře. **Mine / All of GitHub** hledá v celém GitHubu (`file manager language:c++ stars:>100`).
**+** vytvoří nový repozitář (jméno, popis, soukromý / veřejný; s README) a naklonuje ho; **F2** změní popis
repozitáře; **F8 / Delete** smaže repozitář na GitHubu, až napíšeš jeho celé jméno (`uživatel/jméno`), jako na webu.

Uživatel a token: **Settings → Services**. Bez tokenu vidíš veřejné repozitáře; token (github.com → Settings →
Developer settings → Personal access tokens) ukáže i soukromé a dovolí vytvářet a mazat (classic: oprávnění `repo`,
`delete_repo`; fine-grained: *Administration: Read and write*). Token jde do klíčenky. Když GitHub odmítne tvůj SSH
klíč, klonování se zopakuje přes HTTPS s tokenem (nezapíše se do `.git/config`).

## Claude (záložka Claude)

**`claude`** otevře v aktivním listeru záložku s **Claudem** (Claude Code), který pracuje ve složce **druhého**
listeru (jako F5: složka tam zůstane na očích, s písmeny Gitu a změněnými soubory; když druhý lister ukazuje modul,
pak ve složce tohoto). Píšeš, Claude
odpovídá průběžně, jak píše (formátovaný Markdown), jako na claude.ai: tvoje zpráva v šedé bublině vpravo (soubory
z OpusFM jako malé obrázky nebo 📎 jména), odpověď jako prostý text vedle Claudovy oranžové značky; co dělá (čte
soubor, spouští příkaz), je sbalené do jednoho řádku, např. *Read 2 files, ran 1 command*, s výstupem k rozbalení.
Než cokoli změní, zeptá se v záložce: **Allow**, **Always … in this tab** nebo **Do not allow**. **Copy (F5)**
souborů ve druhém listeru je přidá k další zprávě. Kód v odpovědi je v zaobleném rámečku v barvách editoru (Settings
→ Look → Fonts and code colors → *Syntax colors*), barevný už ve chvíli, kdy ho Claude píše; dvě tlačítka u každého bloku ho **zkopírují** nebo
**uloží** jako soubor do složky záložky (jméno se zeptá, přípona jeho jazyka je doplněná). Enter odešle, Shift+Enter
začne nový řádek, Esc (nebo tlačítko pauzy) ho zastaví. Psát můžeš i ve chvíli, kdy Claude pracuje: **Enter** dá
zprávu do fronty (odejde, až Claude skončí; klik na její řádek nad polem ji vezme zpět), **Ctrl+Enter** ji pošle
hned: Claude ji přečte po kroku, na kterém je, nebo po odpovědi, kterou právě píše. Esc vrátí, co ještě nepřečetl,
zpátky do pole. Stavový řádek ukazuje, kolik Claudovy paměti konverzace zabírá, jako ve VS Code (`Context 68k / 1000k
(7 %)`, v tisících tokenů). Hlavička záložky (vysoká jako řádek cesty listeru, jako u záložek Tox a Torrents) má
hodiny, které vypíšou dřívější konverzace, model záložky (čip jako `Opus 5.5 · High`: seznam modelů s tím, na co se
který hodí, a **effort**, jak moc Claude přemýšlí: default / low / medium / high / extra high / max) a oprávnění (ptát
se před změnami / upravovat soubory volně / jen plánovat); co tam zvolíš, se drží v nastavení (Settings → Services →
Claude: Model, Effort, Permissions) pro nové záložky. Pod konverzací je jen pole na psaní (jeden řádek, roste
s textem, jako v Tox chatu) s emoji a mikrofonem uvnitř a tlačítkem Odeslat vedle. Hlavička záložky ukazuje limity
předplatného jako dva malé proužky, 5 h a týden: výplň je, kolik je vyčerpáno, čárka přes ni, kolik času z období
uběhlo (procenta a časy obnovení v bublině; limit od 85 % je oranžový); načtou se při otevření záložky a po každé
odpovědi. Hodiny přepnou záložku na seznam dřívějších konverzací ve složce, jako složka v listeru (jejich jména, jak
je Claude Code drží v `~/.claude/projects/`, i konverzace z terminálu a z VS Code; sloupce Conversation, Messages,
Changed, řazené klikem na nadpis): **Enter** jednu otevře s jejími zprávami a další zpráva v ní pokračuje (ta, která
je otevřená v jiné záložce, se dvakrát neotevře). Claude běží jen v jednom OpusFM: druhý běžící OpusFM to řekne ve
své záložce Claude. **Delete** ji dá do koše (nejdřív se zeptá), **Esc** nebo znovu hodiny se vrátí ke konverzaci.

**Settings → Services → Claude**: e-mail účtu (Log in otevře přihlašovací stránku s ním vyplněným), Log out, Check
(kdo je přihlášený, do kdy), **Usage** (kolik z pětihodinového a týdenního limitu předplatného je vyčerpáno a kdy se
obnoví; zeptá se Haiku na jedno slovo), výchozí model a oprávnění (ptát se před každou změnou / upravovat soubory bez
ptaní / jen plánovat). Program `claude` se hledá v PATH, `~/.local/bin`, `~/.claude/local` nebo v rozšíření Claude
Code pro VS Code; jiný jde nastavit tam. Používá se tvůj účet Claude, jako v terminálu.

**Diktování**: mikrofon vedle Odeslat (nebo Ctrl+M) tě nahrává; každá věta se po pauze zapíše do pole (Settings →
Services → Speech: *Writes it down* po každé větě / všechno najednou na konci, a jak dlouhá je pauza), druhý klik
skončí; přepisuje ho **whisper.cpp** (`whisper-cli`, na tomto počítači, i na GPU přes Vulkan), v jazyce systému nebo
v tom, který je nastavený. Potřebuje `app-accessibility/whisper-cpp` (Gentoo: USE flag `whisper`) a ggml model
v `~/.local/share/whisper`: **Settings → Services → Speech** ho stáhne (Large v3 turbo je nejlepší pro češtinu),
ukáže, co chybí, a diktování zapne / vypne. Dokud tam všechno není, mikrofon se neukáže (Claude, poznámky, hlášení,
Tox). Tichá nahrávka se nepřepíše a věty, které si Whisper v tichu vymyslí („Titulky vytvořil …“), se vynechají.

### Záložka Ollama (místní model)

**`ollama`** otevře v aktivním listeru záložku s **místním modelem AI** (Ollama), pojmenovanou podle složky druhého
listeru, stejně jako záložka Claude (jedna záložka pro každou složku). Model běží na tomto počítači: nic z toho, co
napíšeš, z něj neodejde. Záložka vypadá jako záložka Claude: tvoje zpráva v šedé bublině vpravo, odpověď průběžně, jak
se píše (formátovaný Markdown, bloky kódu barevně s tlačítky kopírovat a uložit), vedle kulaté značky v barvě motivu.
Přemýšlení přemýšlivých modelů (qwen3, deepseek-r1 …) je sbalené pod řádkem *Thought for N s*. Enter odešle,
Shift+Enter začne nový řádek, Esc (nebo tlačítko pauzy) odpověď zastaví, **+** začne novou konverzaci (drží se jen,
dokud je záložka otevřená). **Model** se vybírá v hlavičce: modely, které Ollama má, s velikostí a kvantizací (nové:
`ollama pull JMÉNO`); výběr platí i pro nové záložky. **Download a model** dole v tom výběru stáhne nový s ukazatelem
průběhu (Cancel ho zastaví): model z knihovny Ollamy (`qwen3`, `gemma3:12b` …) nebo GGUF model z **Hugging Face**
(`hf.co/UŽIVATEL/REPO:Q4_K_M`, nebo prostě adresa jeho stránky či jeho souboru `.gguf`: kvantizace se vezme ze jména
souboru); jakmile je stažený, stane se modelem záložky. Obyčejná slova tam (`qwen`, `gemma coder` …) **hledají na
Hugging Face** (Search, nebo Enter): karta v záložce vypíše jeho GGUF modely, nejstahovanější první; klik na model
ukáže jeho kvantizace s velikostmi (Q4_K_M · 4.9 GB …), klik na jednu z nich ji stáhne. **F5** souborů z druhého listeru je vloží do další zprávy:
textové soubory (do 256 KB) jejich obsahem, obrázky (JPEG, PNG, WebP, GIF, BMP) jako obrázky pro modely, které vidí;
klik na soubor nad polem ho vynechá. Model sám soubory neotevírá a nic nespouští. Stavový řádek ukazuje rychlost
poslední odpovědi (tokeny/s) a kolik kontextu zabrala. Mikrofon (Ctrl+M) diktuje jako v záložce Claude.

**Settings → Services → Ollama**: adresa serveru (prázdná = `http://127.0.0.1:11434`), Save a Check (která verze
Ollamy tam odpovídá).

**`radiance`** otevře stejnou záložku pro server s **OpenAI API** (`/v1/chat/completions`, `/v1/models`):
[radiance](https://codeberg.org/StillDeadcode/radiance) (grafiky AMD a CPU), `llama-server` z llama.cpp, LM Studio,
vLLM … (umí ho i Ollama, na `…:11434/v1`). Všechno funguje jako v záložce Ollama (modely serveru v hlavičce, F5,
obrázky, přemýšlení, diktování); modely takového serveru se nastavují v jeho vlastní konfiguraci (radiance:
`model: ORG/REPO` v `radiance.yaml` ho stáhne z Hugging Face). **Settings → Services → Radiance (OpenAI API)**:
adresa (prázdná = `http://127.0.0.1:8000`; `/v1` na konci se vynechá) a API klíč, když ho server chce
(`RADIANCE_API_KEY`; posílá se jako `Authorization: Bearer`, uložený v buttons.conf).

**Tools** (přepínač v hlavičce záložky Radiance, výchozí zapnuto) z modelu udělají agenta: sám se dívá do souborů, ve
složce záložky i kamkoli ho pošleš. Čtení souboru, hledání v souborech, hledání souborů podle jména a výpis složky
proběhnou hned; zápis souboru, jeho úprava (barevný diff) a spuštění příkazu nejdřív ukážou, co by udělaly, s tlačítky
**Yes / No / Always** (Always: bez ptaní až do nové konverzace). Každé volání je řádek v odpovědi
(`→ read_file(path=main.cc)  ·  …`); kliknutím uvidíš, co nástroj modelu vrátil. Stop (Esc) to ukončí v kterémkoli
kroku; po 30 krocích se zastaví sám. Model musí umět volat nástroje (radiance: `capabilities.tools`); vypnuté = záložka
je jen rozhovor.

## Tox chat

S vestavěným Toxem (meson `-Dtox=enabled`) otevře **`tox`** záložku s tvými **kontakty**; klik otevře **konverzaci**.
Kontakty vypadají jako lister (a lícují s tím naproti): hlavička vysoká jako řádek cesty (tvůj čtvercový avatar, jméno
a stav, tlačítka), pruh řazení **Name · Status · Last message**, jeden řádek na kontakt („**Jméno** – stavová
zpráva“, malý avatar s tečkou jeho stavu) a stavový řádek s počtem kontaktů online a poslední zprávou. **Pravý klik
na kontakt**: Open chat, **Rename…** (tvoje vlastní jméno pro něj, vidíš ho jen ty), **Copy public key**, **Contact
info…** (jméno, stav, stavová zpráva, zprávy, veřejný klíč), **Clear history…**, **Remove contact…** (také Delete;
s historií nebo bez).
- **Zprávy:** Enter odešle; ✓ = doručeno (Tox potvrzuje doručení, ne přečtení); psaní druhé strany je vidět. Mikrofon
  v poli zprávu nadiktuje (whisper.cpp, jako v záložce Claude; jen když je nainstalovaný); smajlík vedle otevře
  **emoji** (nedávné, hledání, všechny skupiny).
- **Posílání souborů:** vyber je ve druhém listeru a **Copy (F5)** do záložky chatu.
- **Settings → Services → Tox** (také klik na svůj avatar nebo jméno v hlavičce kontaktů): tvůj **profil** (jméno,
  stavová zpráva, stav Online / Away / Busy, avatar; Tox musí běžet) a kam jdou **přijaté soubory**: prázdné = do
  profilu Tox, nebo tvoje složka, volitelně se **složkou pro každý kontakt** (pojmenovanou po něm); soubory si
  ponechají (vyčištěná) jména a nikdy jeden nepřepíšou.
- **Obrázky** se ukazují jako náhledy; **odkazy** jde kliknout, volitelné náhledy odkazů (výchozí vypnuto: stránka
  by viděla tvou IP adresu).
- **Hovory** (hlasové, přes PipeWire), s lištou hovoru, která zůstane, zatímco pracuješ. Pruh pod hlavičkou
  konverzace (jako nadpisy sloupců listeru) ukazuje hovor s tím kontaktem: zeleně s jeho časem, když mluvíte, žlutě,
  když zvoní, s tlačítky hovoru na pravém konci (Answer / Decline, Mute / Hang up); jinak radu, jak poslat soubory.
  Lištu hovoru u přehrávače jde vypnout: Settings → Services → Tox.
- Avatary, přítomnost, *Add contact*, *Copy my Tox ID* a **QR kód** tvého Tox ID pro mobil.

Profil (tvoje Tox ID, kontakty, historie) je v `~/.local/share/opusfm/tox`; vytvoří se, když se záložka poprvé
otevře. Když mají profily jiné programy Toxu (qTox, uTox, toxic), záložka nejdřív nabídne jeden převzít (kopie:
stejné Tox ID a kontakty, na heslo se zeptá, když ho má; historie zůstane v tom programu) nebo udělat nový. Kdo
používá toxchat-gtk, ponechá si jeho profil (`~/.local/share/toxchat-gtk`): OpusFM vezme ten. Profil nesmí být
nikdy online ve dvou programech najednou: dokud program, ze kterého pochází, běží (qTox, toxchat-gtk …), OpusFM Tox
nespustí a řekne proč.

## Hromadné přejmenování

Vyber soubory a zmáčkni **Shift+F6** (nebo jeho tlačítko). Funguje jako Multi-Rename Tool v Total Commanderu:
**maska jména** a **maska přípony** se značkami v hranatých závorkách, pak **hledat / nahradit**, pak velikost
písmen. Tlačítko **?** vypíše značky; klik jednu vloží do masky.

| Značka | Dá | pro `IMG_20250714_dovolena.jpg` |
|---|---|---|
| `[N]` | jméno bez přípony | `IMG_20250714_dovolena` |
| `[N5-]` | od 5. znaku (4 zleva pryč) | `20250714_dovolena` |
| `[N1--4]` | do 4. od konce (3 zprava pryč) | `IMG_20250714_dovol` |
| `[N5,8]` | 8 znaků od 5. | `20250714` |
| `[N2-5]`, `[N-7-]`, `[N1]` | 2. až 5., posledních 7, 1. znak | |
| `[E]` | přípona (`archiv.tar.gz`: `tar.gz`) | `jpg` |
| `[C]` | počítadlo (začátek, krok, číslice níže) | `1` |
| `[C1+1:2]` | vlastní počítadlo: od 1, krok 1, 2 číslice | `01`, `02` … |
| `[P]`, `[G]` | složka souboru, ta nad ní | `Dovolena` |
| `[Y]` `[M]` `[D]` `[h]` `[m]` `[s]` | datum a čas poslední změny | `2025` `07` `14` |

Příklad: `[P] [C1+1:2] - [N5-]` udělá `Dovolena 01 - 20250714_dovolena.jpg`. Staré `{name}` a `{n}` fungují dál.
**Search for** bere prostý text, `*` (libovolné znaky) a `?` (jeden znak), např. `IMG_*_`, nebo regulární výraz.
**Náhled** ukazuje jména **před a po vedle sebe**: nová zeleně, nezměněná šedě, problémy červeně (`invalid name`,
`duplicate`, `already exists`); jména se bezpečně prohodí ve dvou krocích.

## Lišta tlačítek

Pod listery je mřížka tlačítek (řádky × sloupce), s několika **bankami** (stránkami). Vedle ní je **sloupec cest**:
HOME, DOWNLOADS …, nahoře připojené disky, volitelně systémové složky (`/boot`, `/etc` …). Tlačítka složek můžou
místo svých popisků ukazovat **vlastní jména složek**, jak jsou na disku (`Dokumenty`, `Stažené`, jméno domovské
složky): **prostřední tlačítko myši** (stisk kolečka) kdekoli na sloupci přepíná mezi obojím; také Settings → Tabs &
Window → Path column, nebo funkce `path_names` na tlačítku. Při **prvním spuštění** (ještě žádný `buttons.conf`)
vezmou tlačítka cest uživatelovy složky z `~/.config/user-dirs.dirs`: na českém systému *Dokumenty*, *Stažené* …
s popisky DOKUMENTY, STAŽENÉ …; od té doby je nastavení tvoje a nic se znovu nečte. Tlačítko, jehož složka
neexistuje (nastavené pro jiný počítač, přejmenovaná složka), to řekne a kde to změnit, místo prázdného seznamu.
Každé tlačítko cesty má na každé straně **ikonu listeru**: levá otevře složku v levém listeru, pravá v pravém; samotné
jméno dělá totéž levým / pravým tlačítkem myši (Settings → Tabs & Window → Path column → *Right click opens in the right lister*
vypnuté: klik otevře jen v aktivním listeru). Tlačítko složky, disku nebo spojení otevře své místo v **nové
záložce**, takže složka otevřená teď se nikdy nenahradí; když už je to místo otevřené v záložce, ukáže se ta záložka
(*Open places in a new tab* vypnuté: aktuální záložka). Dialog Permissions má předvolby 600 … 775, 666 a 777.

### Jak tlačítko funguje

- **Každé tlačítko má dvě funkce**: jednu na **levý klik**, jednu na **pravý klik**. Tlačítko s druhou funkcí má
  **ohnutý roh** v barvě té funkce; dokud držíš pravé tlačítko, ukazuje tlačítko popisek a barvy pravé funkce.
- Funkce pracují s **aktivním listerem** (ten s barevným rámečkem), cílem je **druhý lister**.
- Když není nic vybráno, většina funkcí vezme soubor **pod kurzorem**, jakmile jsi tam kurzor posunul (hned po
  otevření složky F5 / F6 / Delete neberou nic); Copy Back / Move Back berou jen to, co je tam vybrané.
- Každá funkce může mít **zkratku**, která má přednost před vestavěnými klávesami.

### Settings → Buttons

Klikni na tlačítko v náhledu a uprav jeho **levou** a **pravou** funkci: popisek, barvu textu a pozadí, funkci,
zkratku. Tažením tlačítka dvě prohodíš, **s Ctrl** ho zkopíruješ. Nahoře řádky, sloupce a banky; *Restore original*
vrátí tlačítko do původního stavu. **Button set** (horní řádek) přepíná mezi hotovými sadami: *Simple* (jedna banka
4 × 8, sada nového uživatele), *By Author* (autorovy vlastní banky, 7 × 10) a *Custom*. Tvoje vlastní banky se před
volbou jiné sady uloží do `buttons-mine.conf`, takže je *Custom* vrátí; úprava tlačítka hotové sady z ní udělá
Custom. Sada s sebou přinese i písma: *Simple* a *By Author* úzká (Roboto Condensed pro seznamy, tlačítka, záložky
a spodní lištu, JetBrains Mono pro editor; *Simple* 11 px, *By Author* 12 px; USE flag `fonts`, výchozí zapnutý;
nenainstalované písmo se nahradí systémovým), *Custom* ta, která má uložená. Settings → Look → *All fonts at once*
nastaví jedno písmo pro seznamy, tlačítka, záložky a spodní lištu (neproporcionální písmo editoru zůstane). Funkce
`buttons_editor` otevře tuhle stránku z tlačítka ve vlastním okně (parametr: jeho velikost, např. `1400x1000`;
prázdný = 2100x1310, na malé obrazovce menší). **Find** (v horním řádku, vedle bank) hledá popisek nebo funkci ve
všech bankách a ve sloupci cest: nalezená tlačítka orámuje zeleně, seznam pod tím ukáže kde (klik tam přejde).
**Duplicates** orámuje červeně tlačítka, která mají stejnou funkci jako jiné (popisky a barvy se můžou lišit),
a vypíše je. Všechno se ukládá samo: tažení, banky a velikost mřížky hned, formuláře vybraného tlačítka (levý a pravý
klik), když ho opustíš (jiné tlačítko, jiná banka, zavření okna; Ctrl+S je uloží hned). **Undo** (Ctrl+Z) vrací
změny po jedné (až 50), **Redo** (Ctrl+Shift+Z) je udělá znovu.

| Typ funkce | Co dělá | Příklad |
|---|---|---|
| **Internal command** | vestavěná funkce; seznam má nadpis nad každou skupinou (Files, Selection, Navigation, Git and GitHub …), uvnitř skupiny podle abecedy | `copy`, `view`, `checksum`, `git_commit` |
| **Custom command** | příkaz shellu s placeholdery | `xdg-open {F}` |
| **Shell script (sh)** | spustí skript sh s argumenty | `~/bin/pack.sh {A}` |

### Placeholdery

Jména se dávají do uvozovek samy, takže mezery a diakritika nevadí.

| Placeholder | Hodnota |
|---|---|
| `{f}` / `{F}` | jméno / celá cesta prvního vybraného souboru |
| `{a}` / `{A}` | jména / celé cesty **všech** vybraných souborů a složek |
| `{p}` | složka aktivního listeru |
| `{op}` | složka **druhého** listeru (cíl) |
| `{lp}` / `{rp}` | složka levého / pravého listeru |
| `{of}`, `{oF}`, `{oa}`, `{oA}` | totéž pro výběr **druhého** listeru |
| `{fE}`, `{aE}` … | bez přípony |
| `{uf}`, `{ua}` … | výběr po příkazu **zůstane** |
| `{vHOME}` | proměnná prostředí |
| `{Rs{otázka}{výchozí}}` | před spuštěním se **zeptá** na text (vloží se, jak je napsaný: dej ho do apostrofů) |
| `{Rc{otázka}{Popisek=hodnota\|Popisek=hodnota}{tlačítko}}` | nabídne **volbu** (rozbalovací seznam); všechny volby tlačítka jsou v jednom okně, ukazuje se popisek, do příkazu jde hodnota; poslední volba se pamatuje; `{tlačítko}` (volitelné) pojmenuje tlačítko OK |

**Předpony:** `progress:` běží na pozadí s malým oknem průběhu (`yt-dlp`, `rsync --info=progress2`, `ffmpeg` …;
vysoký pruh s procenty uvnitř, jako u kopírování; stahování z YouTube pojmenuje okno a jeho čip po videu; **Minimize**
nebo Esc ho dá do pruhu hlavního okna, jako kopírování); `terminalwait:` (nebo `terminal:`) běží v okně terminálu.

```
Unpack        shell for f in {a}; do 7z x "$f" -o{op}; done
Create ZIP    shell zip -r {op}/{Rs{Name of the archive}{archive}}.zip {a}
Audio to Text shell progress:ffmpeg -y -i {F} -ar 16000 -ac 1 /tmp/a.wav && whisper-cli -m ~/.local/share/whisper/ggml-large-v3-turbo-q5_0.bin {Rc{What to make}{Text=-otxt|Subtitles=-osrt}} -l {Rc{Language}{Czech=cs|Detect=auto|English=en}{Create}} -f /tmp/a.wav -of {FE}
```

Všechno je uložené v `~/.config/opusfm/buttons.conf`, který jde upravit i ručně:

```
[layout]
rows=7
cols=8
banks=1

[b0.2]            # banka 0, tlačítko 2 (počítáno po řádcích zleva)
key=F5
label=F5 - Copy
fg=rgb(0,0,0)
bg=rgb(246,211,45)
left=copy
right_label=Copy As
right=copy_as

[b1000.0]         # 1000 = sloupec cest (v paths.conf)
label=HOME
left=goto ~
right=goto_other ~
```

**Sloupec cest** (jeho tlačítka složek, barvy médií a systémových složek) je ve vlastním souboru
`~/.config/opusfm/paths.conf`. **Smaž ho** a OpusFM ho při dalším spuštění zapíše znovu, s tvými vlastními složkami
(`~/.config/user-dirs.dirs`: *Dokumenty*, *Stažené* … na českém systému); zbytek `buttons.conf` zůstane. Starší
`buttons.conf` se sloupcem uvnitř ho tam přesune sám.

## Typy souborů

**Settings → File types** je seznam pravidel; platí první, které sedí. Pravidlo sedí na složku, soubor, spustitelný
soubor, symbolický odkaz, skrytou položku, přípony (`jpg png webp`), masku jména (`*.log`) nebo typ MIME (`video/*`).
Nastavuje **barvu textu a pozadí** řádku a **čím se soubor otevře**. Výchozí sada má 42 krátkých pravidel: zdrojový
kód, skripty, web, data a konfigurační soubory, texty, soubory pro sestavení (Makefile, meson.build, Dockerfile …)
a tečkové soubory (`.bashrc`, `.gitignore` …) se otevřou ve vestavěném editoru. **Apply** seřadí přípony pravidla
podle abecedy a zdvojenou nechá jednou, takže nově přidaná najde své místo. **Open with** nabízí tyhle možnosti
jménem (OpusFM editor, image viewer, player …); v souboru se ukládají jako:

| `open` | Otevře |
|---|---|
| (prázdné) | výchozí aplikaci systému (obrázky, video, zvuk a Markdown mají vestavěné) |
| `@view` / `@edit` | vestavěný prohlížeč / editor textu |
| `@image` | prohlížeč obrázků |
| `@play` | přehrávač |
| `@markdown` | Markdown viewer |
| `@html` | HTML viewer (WebKitGTK) |
| jakýkoli jiný text | tvůj příkaz, např. `mpv {F}` |

## Disky a média

Připojené disky, USB flashky a servery se objeví **nahoře ve sloupci cest** a po odpojení zmizí. **Levý klik** na
tlačítko média ho otevře, **pravý klik** ho odpojí (server: odpojí spojení). **Settings → Disks and media** nastavuje jejich barvy, přesouvá
a odebírá tlačítka cest, přidává tvoje složky a nabízí k zaškrtnutí **systémové složky** (`/boot`, `/etc`, `/var` …,
ukázané velkými písmeny s jednou vlastní barvou). V jejích seznamech jsou jména široká jako to nejdelší (zkrácené
jméno ukáže bublina).

## Spuštění jako root

*Open OpusFM as root* (nebo `opusfm-root`) spustí druhou instanci přes `sudo`, s **grafickým oknem pro heslo**. Má
vlastní barvy (červený výběr a rámeček) a při prvním spuštění převezme nastavení uživatele. Písmo oken a dialogů,
ikony a kurzor myši se při každém spuštění vezmou z GTK nastavení uživatele (`~/.config/gtk-4.0/settings.ini`), takže
root nedostane malinké výchozí písmo GTK. Dostane jen socket Waylandu, ne běhovou složku ani sběrnici relace
uživatele, takže nastavení jeho plochy změnit nemůže.

## Konfigurační soubory a proměnné

Všechno je v `~/.config/opusfm/` (respektuje se `$XDG_CONFIG_HOME`). **Všechny volby všech souborů**, s jejich
hodnotami a výchozím stavem, jsou sepsané v [docs/CONFIG.md](docs/CONFIG.md) (anglicky; instaluje se jako
`/usr/share/opusfm/CONFIG.md`).

| Soubor | Obsah | Proměnná |
|---|---|---|
| `state.conf` | okno, záložky, šířky sloupců, skryté soubory, aktivní lister a banka | `OPUSFM_STATE` |
| `buttons.conf` | tlačítka, rozložení, barvy, písma a volby z Settings (`[ui]`) | `OPUSFM_BUTTONS` |
| `buttons-mine.conf` | tvoje vlastní banky, uchované, když je zvolená hotová sada tlačítek | (vedle `buttons.conf`) |
| `filetypes.conf` | pravidla typů souborů | `OPUSFM_FILETYPES` |
| `paths.conf` | sloupec cest (jeho složky, barvy médií a systémových složek) | |
| `columns.conf` | šířky sloupců pro *My saved widths* | |
| `player.conf` | poslední hlasitost přehrávače, hudba a video | |
| `connections.conf` | uložené servery (v klíčence, když to jde) | |
| `welcome.conf` | poslední verze viděná v *What's new*, její jazyk | |
| `notes/` | poznámky | |
| `debug.log` | ladicí záznam | `OPUSFM_DEBUG=0` ho vypne |

**Výška tlačítek** lišty (Settings → Tabs & Window → Button bar: −6 … +10 px, 0 = podle tématu; `button_height=`
v `[ui]`): nižší tlačítka nechají víc místa listerům.

**Rozestup řádků** listerů (Settings → Listers → Lists: Normal, Compact, Very compact; `row_spacing=` v `[ui]`):
hustší řádky ukážou víc souborů najednou. Segmenty „..“ vždy vyplní celou výšku svého řádku.

**Barevný adresní řádek aktivního listeru** (Settings → Listers → Lists, `active_bar=1` v `[ui]`, výchozí zapnuto):
řádek s cestou aktivního listeru, nebo hlavička záložky modulu (Claude, Torrents, Tox …), dostane barvu nadpisů
sloupců, takže je aktivní lister vidět hned. Po zapnutí se nic neposune.

**Command palette: show the buttons** (Settings → Listers → Lists, `palette_chips=0` v `[ui]` ho vypne): tlačítko
tvé lišty před každým řádkem příkazové palety (Ctrl+Shift+P).

**Settings** má stránky General (chování, moduly, spodní lišta), Listers (seznamy, startovní složky, sloupce,
náhledy), Look (písma, barvy), Tabs & Window (záložky, *3D buttons* záložek a cesty nebo ploché, lišta tlačítek,
sloupec cest, velikosti oken), Player & YouTube, Buttons, File types, Disks and media, Services a About. Karty stojí
pod sebou; vedle každé je karta **About** s tím, k čemu karta je, a nápovědou ke každé její volbě (tučně název, pod
ním co dělá); stejná nápověda se ukáže, když myš zůstane na volbě. Obojí jde vypnout v General → Behavior
(*Descriptions of options*, *Help on hover*). **Settings in a tab** (General → Behavior) je otevře v záložce listeru
místo okna: stránky jsou vypsané vlevo, karty stojí pod sebou a změnu hned vidíš ve druhém listeru. Jeho lister
zabírá 70 % šířky, dokud je záložka Settings ukázaná; po zavření (nebo volbě jiné záložky) dostanou listery zpět
šířky, které měly. File types a Buttons jsou přímo v záložce (stránka širší než lister se posouvá do strany); **Open
in a window** vedle Close přesune editor tlačítek do vlastního okna. Záložka Settings je jen jedna a pro další
spuštění se neuchová. Okno Settings i okno Buttons si pamatují velikost, ve které je necháš.

**Palety** (Settings → Look → Palette): celý vzhled v pěti barvách jedné z 21 vestavěných palet. Tvoje barvy se na ni
převedou: seskupí se podle tónu (oranžové spolu, zelené …), každá skupina dostane jednu barvu palety, uvnitř
skupiny o kousek světlejší nebo tmavší, takže co se lišilo, liší se dál. Přebarví tlačítka všech bank, sloupec cest,
disky a systémové složky, barvy typů souborů, výběr, kurzor, rámeček aktivního listeru, spodní lištu i vlastní barvu
zvýraznění GTK (zaškrtávátka, přepínače, záložky, navrhovaná tlačítka; jen jejich barvy: velikosti a plochá tlačítka
zůstanou, jak jsou). Text na barevném tlačítku je černý nebo bílý, podle toho, co se líp čte. Barvy se zapíšou do
nastavení, takže každou jde dál měnit ručně. Barvy, které jsi měl **před první paletou** (u nového uživatele výchozí
barvy OpusFM), se uloží stranou (`palette-original.conf`): každá paleta se počítá z nich, takže barva změněná ručně,
zatímco je paleta zapnutá, se po volbě jiné palety neuchová. **Original colors (before any palette)**, první položka
seznamu, je vrátí přesně. Vlastní paleta z tvých barev je v plánu.

**Výběr barvy** (tlačítka, typy souborů, Settings → Look → Colors, disky): klik na barvu otevře hned pod ní malé
okénko: barvy palety v použití (každá světlejší / jak je / tmavší), 8 naposledy použitých barev (`colors-recent`), kód
barvy (`#4f5c64`, `79,92,100` nebo jakákoli barva CSS) a posuvníky R / G / B. Každá změna se ukáže hned; klik vedle
okénko zavře, **Esc** vrátí původní barvu. Settings → Look → Colors → *Recently used colors* → **Clear** vymaže
naposledy použité barvy.

Další proměnné: `OPUSFM_AVFS`, `OPUSFM_AVFSD` (archivy), `OPUSFM_DOC` (soubor dokumentace).

## Architektura

```
GtkDirectoryList (asynchronní, sledovaný)
  → GtkFilterListModel (skryté soubory)
  → GtkSortListModel (složky první + sloupec)
  → GtkFlattenListModel [řádek ".." + seznam]
  → GtkMultiSelection → GtkColumnView (nebo GtkGridView pro náhledy)
```

Model je líný, takže velké složky zůstanou plynulé. Všechno je řízené událostmi: nečinný OpusFM nebere žádné CPU.
Binárka obsahuje jen vlastní kód OpusFM (asi 4 MB se všemi částmi); GTK, libmpv, GtkSourceView, GVfs a ostatní jsou sdílené
knihovny.

Zdroje jsou rozdělené podle toho, co jsou (`meson.build` je řadí stejně; každá složka modulu má README):

| Složka | Úloha |
|---|---|
| `src/main.cc` | aplikace: okno, funkce tlačítek, klávesy, Settings, spodní lišta |
| `src/core/` | samotný správce souborů: lister (`filepanel`), jeho záložky (`lister`), kopírování / přesun / mazání (`fileops`), undo, soubory nastavení (`buttoncfg`, `filetypes`, `state`), archivy (`avfs`), servery (`connections`), příkazy tlačítek (`shellcmd`), náhledy, Git, palety, pruh minimalizovaných oken (`taskbar`), hlášení chyb, záznam, tray |
| `src/ui/` | společné části vzhledu: lišta tlačítek a její editor, editor typů souborů, dialogy, karty Settings |
| `src/tools/` | vestavěné nástroje: editor / prohlížeč textu, obrázky, Markdown, přehrávač (mpv), náhled, Find files, porovnání, kontrolní součty, hromadné přejmenování, práva, kalkulačka, okna vnějšího terminálu a SSH, YouTube, poznámky, diktování, Edit Tags, Audio CD, Write image, sdílení přes web |
| `src/modules/` | volitelné záložky, každá zapnutá svým USE flagem: `apps`, `claude`, `github`, `terminal` (VTE), `torrent`, `web` (WebKit), `tox` (s vrstvou Toxu v `tox/lib`) |

## Řešení potíží

- **Server se nepřipojí / žádné soubory:** zkontroluj `gvfs` s FUSE a zkus `gio mount sftp://uzivatel@server/`.
- **Archiv se neotevře:** potřebuješ `avfs` a přístup k `/dev/fuse`.
- **Obrázky WebP se neotevřou:** chybí loader WebP pro gdk-pixbuf (po jeho instalaci OpusFM restartuj).
- **Videa se otevírají v externím mpv:** OpusFM je sestavený bez libmpv.
- **Chybí barevná syntaxe:** sestavený bez GtkSourceView 5.
- **Něco nefunguje, nebo OpusFM spadl:** **Report a problem** (funkce `report`, tlačítko v Settings → About; po pádu
  ho OpusFM nabídne sám při dalším spuštění). Napiš nebo nadiktuj, co jsi dělal; s hlášením odejde verze, konec
  záznamu a obrázek okna OpusFM (jen okna) vývojáři na opusfm.works, kde dostane číslo (#42), které pak popis verze
  uvede, až bude chyba opravená. Dialog ukáže všechno, než to odejde; bez tlačítka Send se nic neodešle. Bez
  připojení hlášení počká a odejde při dalším spuštění. Formát: [docs/report-api.md](docs/report-api.md). Nic
  z hlášení se nezveřejňuje. Hlášení čte **Claude** (Claude Opus), AI model od společnosti Anthropic: třídí duplikáty,
  najde příčinu v kódu a napíše opravu. **Miroslav Klika**, autor OpusFM, rozhoduje, co se opraví dřív, a každou
  opravu před vydáním důkladně vyzkouší. Krok za krokem: [uživatelská příručka](docs/MANUAL.md#reporting-a-problem).
- **Záznam:** `~/.config/opusfm/debug.log` (předchozí běh: `debug.1.log`) zapisuje, co program dělá, s denním časem,
  varováními GTK a po pádu s místem v kódu, kde se to stalo.
- **Obrázky GIF se neukazují:** gdk-pixbuf bez loaderu gif (`x11-libs/gdk-pixbuf[gif]`; vyžádá si ho USE flag `gif`
  OpusFM).

## Autoři

OpusFM navrhl, vede a testuje **Miroslav Klika** ([lotrando](https://github.com/lotrando) na GitHubu), který rozhoduje, co se postaví a jak se to má chovat, a každou verzi
zkouší na skutečném systému (Gentoo, Hyprland). Kód napsal **Claude** (AI od společnosti Anthropic) podle jeho
pokynů. *Opus napsaný Opusem.*

Ikony: [Tabler Icons](https://tabler.io/icons) (MIT). Barevné téma kódu podle One Dark.

## Licence

GNU General Public License, verze 2 nebo (podle tvé volby) kterákoli pozdější. Viz [LICENSE](LICENSE).

---

*OpusFM je nezávislý projekt a nepoužívá žádný kód Directory Opus.*
