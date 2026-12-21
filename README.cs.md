# OpusFM

*English documentation: [README.md](README.md).*

Moderní dvoupanelový správce souborů pro Linux v GTK4 (C++17), inspirovaný **Directory Opus 4.17**
na Amize. Pracuje se dvěma listery vedle sebe, každý má záložky; lišta
s tlačítky se dá celá nastavit. K tomu má vestavěný prohlížeč a editor textu, prohlížeč obrázků,
přehrávač (mpv), Markdown viewer, náhledové okno, terminál, připojení k serverům (SFTP, FTP, SMB,
WebDAV) a hromadné přejmenování.

> *OpusFM je symfonie dirigenta, který neovládá žádný nástroj, ale dokonale řídí filharmonii svobodných programů, které své nástroje ovládají skvěle.*

![Dva listery, řádek cesty, stavové řádky a banka barevných tlačítek](docs/screenshots/lists.webp)

| | |
|---|---|
| ![Tentýž OpusFM v jiné paletě](docs/screenshots/palette-2.webp) | ![Tentýž OpusFM v další paletě](docs/screenshots/palette-3.webp) |
| Totéž okno v jiné paletě | …a v další |
| ![Editor textu s barevnou syntaxí](docs/screenshots/editor.webp) | ![Vestavěný přehrávač videa](docs/screenshots/player.webp) |
| Editor: barevná syntaxe, hledání, záložky | Vestavěný přehrávač (libmpv) |
| ![Živý náhled HTML stránky](docs/screenshots/html.webp) | ![Dialog kopírování](docs/screenshots/copy.webp) |
| Živý náhled HTML: obnoví se při uložení | Kopírování: než začne, vidíš, co jde a kam |

> Dokumentace odpovídá verzi 0.8.x. Verzi zjistíš příkazem `opusfm --version`. V programu ji otevře
> funkce *Documentation* (klávesa F1); soubor se instaluje do `/usr/share/opusfm/README.md`.


> **Uživatelská příručka** (anglicky): **[docs/MANUAL.md](docs/MANUAL.md)**: jak OpusFM ovládat krok za krokem,
> tahák kláves a všechny funkce pro tlačítka (nainstaluje se jako `/usr/share/opusfm/MANUAL.md`).

## Obsah

1. [Instalace](#instalace)
2. [Spuštění](#spuštění)
3. [Panely a ovládání](#panely-a-ovládání)
4. [Operace se soubory](#operace-se-soubory)
5. [Archivy (AVFS)](#archivy-avfs)
6. [Servery: SFTP, FTP, SMB, WebDAV](#servery-sftp-ftp-smb-webdav)
7. [Vestavěné nástroje](#vestavěné-nástroje)
8. [Terminál, příkazová řádka, SSH](#terminál-příkazová-řádka-ssh)
9. [Hromadné přejmenování](#hromadné-přejmenování)
10. [Tlačítková lišta](#tlačítková-lišta)
11. [Typy souborů](#typy-souborů)
12. [Disky a média](#disky-a-média)
13. [Spuštění jako root](#spuštění-jako-root)
14. [Konfigurační soubory a proměnné](#konfigurační-soubory-a-proměnné)
15. [Architektura](#architektura)
16. [Řešení potíží](#řešení-potíží)
17. [Stav a plán](#stav-a-plán)

## Instalace

### Gentoo (overlay `::local`)

Ebuild `app-misc/OpusFM` je v lokálním overlayi. Zdrojový balík (`OpusFM-X.Y.Z.tar.gz`) se zkopíruje do
`/var/cache/distfiles/`, pak:

    sudo ebuild /var/db/repos/local/app-misc/OpusFM/OpusFM-X.Y.Z.ebuild manifest
    sudo emerge app-misc/OpusFM

USE flagy:

| Flag | Výchozí | Co přináší | Závislost |
|---|---|---|---|
| `avfs` | zapnuto | otevírání archivů jako složek | `sys-fs/avfs` |
| `mpv` | zapnuto | vestavěný přehrávač (libmpv) | `media-video/mpv[libmpv]` |
| `sourceview` | zapnuto | zvýrazňování syntaxe ve vieweru a editoru | `gui-libs/gtksourceview:5` |
| `github` | zapnuto | záložka GitHub (repozitáře, klonování) | `net-libs/libsoup:3.0`, `dev-libs/json-glib`, `dev-vcs/git` |
| `torrent` | zapnuto | záložka Torrents (Transmission přes RPC) | `net-libs/libsoup:3.0`, `dev-libs/json-glib` |
| `claude` | vypnuto | záložka Claude (asistent pracující ve složce) | `dev-libs/json-glib`; program `claude` (Claude Code) |
| `vte` | zapnuto | terminály v záložce listeru | `gui-libs/vte:2.91-gtk4` |
| `webkit` | vypnuto | HTML stránky živě v náhledu a v HTML vieweru | `net-libs/webkit-gtk:6` |
| `taglib` | zapnuto | Edit Tags: tagy a obaly hudby | `>=media-libs/taglib-2` |
| `lto` | zapnuto | menší program (optimalizace při linkování), sestavení chce víc paměti | – |
| `keyring` | zapnuto | hesla a tokeny v systémové klíčence | `app-crypt/libsecret` |
| `whisper` | vypnuto | diktování mikrofonem, tlačítka Audio to Text / SRT | `app-accessibility/whisper-cpp` (GURU), `media-video/pipewire`, `net-misc/curl` |
| `jpegxl` | vypnuto | obrázky JPEG XL | `media-libs/libjxl[gdk-pixbuf]` |

Pro SFTP, FTP a SMB je potřeba `gnome-base/gvfs` s `USE=fuse` (a `sftp`, resp. `samba`).

### Knihovny a externí programy

Jejich verze (a které programy v systému chybějí) ukazuje Settings → About.

| Knihovna | K čemu |
|---|---|
| GTK 4 | okna, seznamy, tlačítka |
| GLib / GIO | soubory, sítě (gvfs), D-Bus (tray ikona) |
| Pango | text |
| Cairo | kreslení |
| gdk-pixbuf | obrázky, obaly alb (i v tray ikoně) |
| libmpv (volitelně) | vestavěný přehrávač |
| GtkSourceView 5 (volitelně) | barvy syntaxe v editoru |
| libsecret (volitelně) | hesla serverů v klíčence |

| Externí program | K čemu |
|---|---|
| `mpv` | přehrávač mimo OpusFM (bez libmpv) |
| `yt-dlp` | YouTube (hledání, přehrávání, stahování) |
| `whisper-cli` (whisper.cpp), `curl` | diktování a Audio to Text / SRT; stažení modelu (Nastavení → Services → Speech) |
| `avfsd` | archivy jako složky (AVFS) |
| `kitty` (nebo foot, alacritty, …) | terminál |
| `ssh` | SSH, SFTP |
| `sudo` | OpusFM jako root, připojení SMB přes CIFS |
| `mount.cifs` (`net-fs/cifs-utils`) | SMB přes jádro (CIFS) |
| `udisksctl` | připojování disků a USB flashek |
| `xdg-open` | výchozí programy systému |
| `qfile` (`app-portage/portage-utils`) | Version: ke kterému balíčku Gentoo soubor patří a jeho verze |
| `7z`, `zip`, `rar`, `tar`, `xz`, `zstd`, `lha` | tlačítka pro balení a rozbalování archivů |

### Ze zdrojů

    meson setup build && ninja -C build
    ./build/opusfm [levý_adresář] [pravý_adresář]

Potřebuje GTK >= 4.12. Volitelné části (`sourceview`, `mpv`) se zapínají přepínači meson
(`-Dmpv=disabled` apod.); bez nich program funguje dál, jen s menší výbavou.

## Spuštění

    opusfm [levý_adresář] [pravý_adresář]
    opusfm --version
    opusfm --askpass [dotaz]      # grafické okno pro heslo (používá se pro "jako root")

Zadaný adresář přebije uložené záložky příslušného listeru.

OpusFM je **tmavý** i na světlém desktopu (XFCE, KDE…): téma GTK Adwaita v tmavé variantě. Vypnutím
Settings → General → Behavior → *Always dark* se použije téma desktopu.

## Panely a ovládání

**Ctrl+?** (nebo Ctrl+F1, funkce `shortcuts`) otevře okno se všemi klávesami OpusFM: listery, okno a záložky,
hudební přehrávač (jeho klávesy, jak je máš nastavené), záložky, ostatní okna a zkratky tvých vlastních
tlačítek. Bubliny tlačítek klávesy ukazují taky. F1 otevře tuhle dokumentaci. Na učení kláves:
Settings → General → Behavior → *Show the keys pressed*: malé okénko kousek nad tlačítky na chvilku ukáže každou
použitou zkratku („Ctrl+T  New tab“), i klávesy panelu (Backspace, Alt+←, Ctrl+H …), jako ve videonávodech.

**Příkazová paleta** (**Ctrl+Shift+P**, funkce `palette`): okénko uprostřed aktivního listeru (lister pod ním ztmavne)
se všemi funkcemi OpusFM, tvými vlastními tlačítky, složkami ze sloupce cest, připojenými disky (Enter disk otevře,
nepřipojený připojí) a uloženými servery z Connections (Enter se připojí; seznam se načítá z klíčenky na pozadí, nikdy
s oknem na heslo). Seznam je pod nadpisy: *Recently used*, *Mounted disks*, *Servers*, *Folders*, *Functions*
(Settings → Listers → Lists → *Command palette: sorted into groups*, `palette_groups=0` v `[ui]` = jeden seznam A–Z). Píšeš a seznam se zužuje (slova
v libovolném pořadí, hledá se i v celém popisu, který je v bublině řádku); ↑ ↓ (nebo Tab) vybírají, **Enter** nebo klik
funkci spustí přesně jako její tlačítko, **Esc** nebo klik vedle okénko zavře. Před každým řádkem stojí tlačítko tvé
lišty, které tu funkci má, stejně velké jako na liště, s jeho popiskem a barvami (tlačítko se dvěma funkcemi má řádek
pro každý klik); klávesová zkratka je vpravo jako klávesa. Naposledy použité funkce jsou nahoře
(`~/.config/opusfm/palette-recent`). Tlačítka jde vypnout: Settings → Listers → Lists → *Command palette: show the
buttons* (`palette_chips=0` v `[ui]`).

**Moduly v záložkách** (Tox, Torrents, GitHub, Apps, Claude): každý je jen v jedné záložce; když ho otevřeš
znovu, OpusFM přepne na jeho záložku (Claude jednou pro každou složku). Složka otevřená nad modulem (tlačítko
cesty, disk…) se otevře v nové záložce a modul zůstane. Obojí se dá změnit v Settings → General → Modules.

| Klávesa / akce | Co dělá |
|---|---|
| Tab | přepne aktivní panel |
| Enter, dvojklik | vstoupí do složky, nebo otevře soubor podle [typů souborů](#typy-souborů) |
| šipka doleva | o složku výš |
| šipka doprava | vstoupí do složky (nebo archivu) pod kurzorem |
| Backspace, Alt+Up | o složku výš, označí tu, ze které jsi přišel |
| Insert, mezerník | označí řádek pod kurzorem (Insert jde o řádek níž; mezerník a označování pravým tlačítkem i změří velikost složek, několik najednou); potom šipky, PgUp / PgDn, Home / End jen posouvají kurzor a označení zůstává |
| Esc | zruší označení (označování klávesnicí ukončí i klik levým tlačítkem nebo jiná složka) |
| řádek `..` | o složku výš (je vždy první v seznamu) |
| Ctrl+H | zobrazí / skryje skryté soubory |
| ▾ vedle šipek ◀ ▶ (na konci adresního řádku, když jsou skryté), nebo klávesa pod Esc (vlevo od 1) | poslední složky této záložky (nejnovější nahoře, až 200; vidět je 10, zbytek se roluje): klik tam skočí, klik jinam seznam zavře |
| Ctrl+L | pole s cestou; Enter = přejít (`~` funguje, také adresy serverů) |
| klik na hlavičku sloupce | řazení (složky zůstávají nahoře) |
| Ctrl+T / Ctrl+W | nová / zavřená záložka |
| Ctrl+PgDn / Ctrl+PgUp | další / předchozí záložka |
| Ctrl+, | okno nastavení |
| Ctrl+Shift+P | příkazová paleta: najdi kteroukoli funkci psaním a spusť ji |
| F1 | tato dokumentace (funkce *Documentation*) |

**Záložky:** každý lister má vlastní, všechny mají stejnou šířku (dlouhý název se zkrátí), `+` za poslední záložkou přidává novou, `×` zavírá. Záložky se ukládají. Tažením se mění jejich pořadí.
**Ctrl + tažení záložky** na druhý lister (nebo na ten samý) vytvoří **kopii záložky** se stejnou složkou.

**Kopie celého listeru:** funkce *Copy this lister (all tabs) to the other side* (**Ctrl+Shift+D**) udělá z druhého listeru
kopii aktivního: stejné záložky, složky a skryté soubory. Funkce *Copy the other lister here* to udělá opačně.
Dají se přidat na tlačítko (Settings → Buttons → Internal command).

**Okraje listeru:** úzký pruh vedle seznamu je jako parent gadget z Directory Opus: levý klik = o složku
výš, pravý klik = zpět do předchozí složky.

**Výběr:** kurzor je oddělený od výběru. Pravé tlačítko myši:
stisknout a táhnout označuje řádky, nebo je odznačuje, pokud první řádek už označený byl. Prostý pravý klik
přepíná jeden řádek. Funkce Select all / none / invert existují pro aktivní i druhý panel.

**Stavový řádek listeru** (nad seznamem souborů): počet složek a souborů s jejich celkovou velikostí, počet označených
položek s velikostí, volné místo na disku a počet skrytých položek (když jsou skryté).

**Spodní lišta:** datum a čas, volné místo na disku, RAM, zatížení CPU a verze jádra. Ukazuje také **běžící příkazy**
spuštěné tlačítky (např. `Running: zip`); po jejich skončení se oba panely samy obnoví. Klik přepíná banky lišty.
Barvu pozadí a textu jde nastavit jako u tlačítka (Settings → Colors → Bottom bar).

## Operace se soubory

| Klávesa | Akce |
|---|---|
| F5 | kopírovat výběr do druhého panelu |
| F6 | přesunout výběr do druhého panelu |
| F2 | přejmenovat: označený je název (bez přípony); **Tab** označí příponu, pak celé jméno, pak zase název (Shift+Tab zpět); **abc / ABC / Abc** změní velikost písmen označené části, **a_b** změní mezery na podtržítka, **_ ↔ -** prohodí podtržítka a pomlčky, **Clean** odstraní diakritiku (č → c) a divné znaky a zdvojené mezery / podtržítka / tečky udělá jednou, **↺** vrátí jméno, jak bylo; Settings → General → *Underscores in names* mění mezery na podtržítka samo (nový soubor, složka, přejmenování, Copy / Move as); **Alt+1 … Alt+7** je stisknou v jejich pořadí bez myši (i v Move as / Copy as); u `archiv.tar.gz` se za příponu bere `tar.gz`. **Víc označených souborů:** postupně po jednom („Rename (2 of 3)“): Enter přejmenuje a jde na další (beze změny = soubor zůstane), stisknuté tlačítko (abc, Abc, Clean …) zůstane zvýrazněné a upraví i další jména, druhé kliknutí ho vypne (i v Copy / Move as); Cancel řadu ukončí. Přejmenovaná složka otevřená v jiném listeru nebo záložce se tam přepne taky (cesta i název záložky) |
| Shift+F6 | [hromadné přejmenování](#hromadné-přejmenování) |
| F7 | nová složka |
| F8, Shift+Delete | smazat natrvalo (vždy se ptá) |
| Delete | do koše (ptá se) |

Operace běží na pozadí, s oknem průběhu a tlačítkem Cancel. Tlačítko **Minimize** okno schová do lišty v hlavním
okně (tam, kde je zadokovaný přehrávač): malý čip s názvem, proužkem a procenty; čipy se dělí o šířku rovným
dílem (jeden: levá polovina, dva: každý polovina), název dostane tolik místa, kolik potřebuje, proužek zbytek; klik
na čip okno vrátí. Nejmenší šířku čipu nastavíš v Settings → Button bar (`chip_width=`). Rychlost a zbývající čas
jsou vyhlazené a mění se dvakrát za sekundu. Když se kopírování na něco ptá (přepsat?), okno se vrátí samo; po skončení čip zmizí. Při konfliktu se program zeptá
(Overwrite / Skip / Overwrite all / Overwrite all older / Skip all / Cancel; *older* přepíše jen cíle starší
než kopírovaný soubor). Složky se kopírují rekurzivně, symlinky zůstávají
symlinky, atributy se zachovají. Po dokončení se oba panely hned znovu načtou a kurzor zůstane, kde byl.
Pravý klik na tlačítko operace dělá opačný směr (druhý panel → aktivní).

## Náhledy obrázků a Git

**Náhledy:** Settings → Listers → Thumbnails:
- *Mini thumbnails of pictures in the list* – v seznamu se místo ikony obrázku ukáže mini náhled velikosti ikony (16 px),
- funkce **`view_grid`** (tlačítko *Grid / List*) přepne aktivní lister na **mřížku náhledů** a zpět; stav každého
  listeru se pamatuje. Velikost dlaždic (Small / Medium / Large) se přepíná přímo v listeru: tlačítko s obrázkem na
  konci řádku s cestou (vidět jen v mřížce) nebo **Ctrl + kolečko myši** nad mřížkou, plynule po 16 px od 64 do 320 px (i v Settings →
  Listers → Thumbnails). Výběr, kurzor, Enter, F5 …
  fungují v mřížce stejně jako v seznamu.

Náhledy se dělají na pozadí a ukládají do sdílené cache `~/.cache/thumbnails` (tu používá i Nautilus, Dolphin,
Thunar …), takže podruhé jsou hned. Fotky z mobilu se otočí podle EXIF.

**Git:** sloupec **Git status** (Settings → Columns, zvlášť pro levý a pravý lister) ukazuje u souborů v repozitáři
stav: **M** změněný, **A** přidaný, **D** smazaný, **R** přejmenovaný, **U** konflikt, **?** nesledovaný,
**!** ignorovaný (barevně). Složka má písmeno podle toho nejdůležitějšího uvnitř. Obnoví se sám chvíli po změně
souboru; klik na záhlaví seřadí změněné soubory k sobě. Mimo repozitář je prázdný. Potřebuje program `git`.

## Porovnání složek a souborů

**`compare`** porovná složky obou listerů **včetně podsložek** (běží na pozadí, dole je vidět `Running: compare`)
podle jména, času a velikosti, ne podle obsahu. V obou listerech pak označí, co je na té straně **navíc nebo novější**:
soubor, nebo složku, ve které je něco nového. Copy (F5) pak druhou stranu srovná. Stejný čas a jiná velikost =
označené na obou stranách.

**`diff`** ukáže **rozdíly dvou textových souborů** (`diff -u`): přidané řádky zeleně, odebrané červeně, místa změn
modře, nahoře souhrn „+N / −M řádků“. Které soubory: dva označené v aktivním listeru, nebo jeden tady a jeden
označený ve druhém listeru, nebo soubor stejného jména ve složce druhého listeru.

## Archivy (AVFS)

Enter na archivu (tar, tar.gz, tar.bz2, tar.xz, zip, rar, 7z, deb, rpm a další) ho otevře jako složku.
Cesta se ukazuje jako `/cesta/soubor.tar.gz#/složka` a pole s cestou má oranžový rámeček. `..` z kořene
archivu vrátí do skutečné složky a označí archiv. **Z archivu se dá kopírovat ven, zápis dovnitř
(přesun, mazání, přejmenování, nová složka) je zakázaný.**

Program sám připojí FUSE démona `avfsd` na `~/.avfs`, pokud je v PATH (jinak spusť `mountavfs`). Mountpoint
mění `OPUSFM_AVFS`, program `OPUSFM_AVFSD`; odpojení: `fusermount -u ~/.avfs`. Potřebuješ přístup k `/dev/fuse`.

## Tagy hudby

**Edit Tags** (funkce `tags`, tlačítko v druhé bance): tagy označených hudebních souborů, nebo hudby v označených složkách:
MP3, FLAC, M4A, OGG, Opus, WAV … Název, interpret, album, rok, žánr, skladba, disk, komentář a obal. Na začátku jsou označené
všechny soubory: rok, žánr nebo interpret napsaný vlevo platí pro všechny; kliknutím na soubor (Ctrl, Shift = víc) změníš jen
ten. *From File Names* doplní číslo a název z názvů jako `01 - Název.mp3`, *Number Tracks* skladby očísluje. Změny jsou tučně,
dokud nedáš **Save**; samotný zvuk se nemění. Potřebuje TagLib 2 (USE `taglib`).

## Zvukové CD

Zvukové CD je v sloupci cest tlačítko **CD Audio**. Skladby dostanou názvy z [MusicBrainz](https://musicbrainz.org)
(obdoba CDDB; posílají se jen délky skladeb; potřebuje `curl`). **F5 (Copy)** převede označené skladby rovnou do složky
druhého listeru: FLAC, MP3 (128 - 320 kbit/s nebo variabilní), Opus, M4A, OGG nebo WAV, s názvem, interpretem a albem
v souborech, do nové složky *Interpret - Album* i s předním obalem jako `cover.jpg`, a pokud ho někdo naskenoval, s bukletem ve složce `Booklet` (potřebuje `ffmpeg`, obal `curl`). Tlačítko Convert Audio otevře stejné okno. S nainstalovaným `cdparanoia` se poškozená místa čtou znovu a `rip.log` řekne, jak se která skladba přečetla. Přetažení myší kopíruje obyčejné WAV.

## Servery: SFTP, FTP, SMB, WebDAV

Připojení jde přes GVfs, tedy stejně jako ve správcích souborů GNOME. Server se připojí jako složka přes
GVfs FUSE, takže kopírování, mazání, prohlížeč, editor i přehrávač fungují jako na místním disku.

**Do pole cesty** (Ctrl+L) napiš adresu a stiskni Enter:

    sftp://uzivatel@server/adresar
    sftp://uzivatel@server:2222/adresar      (jiný port)
    ssh://uzivatel@server/                   (totéž co sftp)
    ftp://server/
    smb://server/sdileni
    dav://server/cesta   davs://server/cesta

Otevře se okno GTK, které se zeptá na heslo (SFTP používá i tvůj SSH klíč a agenta). Po připojení se panel
přepne na složku serveru a server se objeví i ve sloupci médií (tlačítko ⏏ = odpojit).

**Správce spojení:** tlačítko *Connections* (`connect`, Ctrl+Shift+K) otevře okno se seznamem serverů.
U každého nastavíš název, **skupinu** (servery se stejnou skupinou se v seznamu řadí pod společný nadpis),
protokol, host, port, uživatele, výchozí složku a **heslo**. Dvojklik nebo *Connect* server připojí.
Seznam je v `~/.config/opusfm/connections.conf`.

- **Hesla** se ukládají jen do systémové klíčenky (libsecret; USE flag `keyring`, potřebuje běžící službu
  klíčenky, např. gnome-keyring nebo KeePassXC), která je šifruje. Do `connections.conf` se nikdy nezapisují.
- Server se nikdy neuloží přes jiný se stejným jménem a seznam z klíčenky se nikdy nezapíše zpátky jako čitelný
  text; když klíčenka něco nevezme, okno to napíše.
- **Seznam serverů** (adresy, jména, porty, složky) je v klíčence taky, zašifrovaný jako položka „OpusFM: saved servers“.
  V `connections.conf` je pak jen poznámka, že seznam je v klíčence; bez klíčenky tohoto uživatele ho nikdo nepřečte.
  Starý nešifrovaný soubor se do klíčenky přesune sám při prvním otevření. Bez libsecret zůstane soubor čitelný
  jen pro tvůj účet (práva 0600). Zamčená klíčenka: okno Connections nic nezmění, dokud ji neodemkneš.
  Zaškrtni *Save the password in the keyring*. Bez uloženého hesla se zeptá GVfs jako dřív. Pokud server heslo
  odmítne, objeví se běžný dotaz.
- **SSH klíče:** tlačítko *Import ssh config* vytvoří z `~/.ssh/config` položky SFTP (skupina „SSH config“).
  Jako host se použije alias a `ssh` si sám vezme IdentityFile, port, uživatele i ProxyJump z konfigurace,
  takže přihlášení klíčem funguje bez čehokoli uloženého zde. Klíč se zadává v `~/.ssh/config`, GVfs jinou cestu nemá.
- Adresu bez ukládání zadáš do cestového pole panelu, např. `sftp://uzivatel@host/`.

Pokud se po připojení soubory neukážou, chybí `gvfs` s `USE=fuse` nebo neběží `gvfsd-fuse`.

### Jen editor: `opusfm --edit SOUBOR…`

Otevře soubory v editoru OpusFM (F4) bez správce souborů, s tvým písmem editoru a zalamováním; soubory roota uloží přes
sudo s oknem pro heslo. Nastavení Portage ve FUGIS (fugis-portage) s ním upravuje `/etc/portage`.

### Sdílet složku přes web

Malý souborový server přímo v OpusFM: nasdílíš složku po síti – do mobilu, na jiný počítač nebo do virtuálky – jedním
kliknutím, bez instalování čehokoli.

Funkce **share_web** (Network and services) nasdílí složku listeru přes HTTP přímo z OpusFM, bez webového serveru:
stránka s ikonami podle typu, náhledy obrázků, velikostmi a daty, **řazením kliknutím na záhlaví sloupce** (jméno,
velikost, změněno, typ; znovu = obráceně), polem na filtrování, ikonou stažení u každého souboru a přepínačem světlá
/ tmavá / podle systému. **Obrázky, filmy a hudba se otevřou v okně nad stránkou** (žádná nová stránka): ← → nebo
přejetí prstem přepne na další stejného druhu, Esc / ✕ / klik vedle ho zavře, tlačítko Zpět v mobilu taky; hudba hraje
dál jako playlist složky; ve filmech jde přetáčet (server posílá i části souboru). **Celá složka jako jeden ZIP**:
*ZIP* nahoře (zobrazená složka) nebo ikona u každé složky; balí se za běhu (nic se neukládá, ZIP64 pro velké soubory),
prohlížeč ukazuje, kolik zbývá. Ikony (Tabler) mají barvy tvých typů souborů, zvýraznění barvu OpusFM a otevřená stránka se
přebarví sama, když přepneš paletu. Okno ukáže složku a kolik se sdílí, adresy po řádcích s ikonou kopírování (tento
počítač, virtuální počítač jako `http://10.0.2.2:port`, místní síť), **QR kód** pro mobil, *Stop automatically*
(nikdy, 15 minut, 1 hodina, 4 hodiny) a jak dlouho běží; *Stop sharing* vlevo, *Minimize* a *Open in the browser*
vpravo. **Víc složek najednou**, každá na svém portu (obsazený port: další volný); tlačítko znovu ve sdílené složce
vrátí její okno. Minimalizované sdílení je čip jako u kopírování, pod tlačítky (nad spodní lištou): cesta ke složce, adresa, jak
dlouho běží, kolik zbývá.
Jen čtení, jen ta složka a co je pod ní; skryté soubory a odkazy ven z ní vynechá. Výchozí je jen tento počítač (a jeho
virtuální počítače); *Also for the local network* pustí i jiné počítače a mobily. Zavření okna to sdílení ukončí.
Parametr tlačítka: první port a `lan`, např. `8000 lan` (prázdný = 8000, jen tento počítač). Volba mesonu / USE flag
`share` (libsoup).

## Vestavěné nástroje

### Prohlížeč a editor textu

Funkce *View* (jen čtení, F3) a *Edit* (F4) otevírají soubory do **záložek**: jedno okno prohlížeče a jedno
editoru, každý soubor v jedné záložce (už otevřený soubor jen přepne na svou záložku). Záložka ukazuje jméno
(● = neuložené změny) a ✕, po najetí myší celou cestu; prostřední tlačítko ji zavře, záložky jde přetahovat.
Ctrl+Tab / Ctrl+Shift+Tab (nebo Ctrl+PgUp / PgDn) přepínají, Esc / Ctrl+W / Close zavřou záložku (poslední zavře
okno). Zavření okna s neuloženými soubory se zeptá jednou za všechny. S GtkSourceView 5 se zvýrazňuje syntaxe;
jazyk se pozná podle přípony, typu obsahu a řádku `#!`. **Hledání** (Ctrl+F, F3 / Shift+F3) podbarví všechny
nalezené výskyty jemně žlutě a ten aktuální oranžově. Barva textového kurzoru: Settings → Colors → Text cursor. Soubor, který nesmíš zapsat (třeba v `/etc`), se otevře i uloží přes sudo: heslo se zeptá okénko OpusFM, v titulku je **(root)**. Ve file types je lze nastavit jako `@view` a `@edit`.

### Prohlížeč obrázků

Funkce *View picture* (`@image`). Zoom, posun myší, otáčení, celá obrazovka, tlačítka pro předchozí a další
obrázek ve složce (klávesy fungují také). Obrázek se otevře ve skutečné velikosti (1:1), větší se zmenší na
okno. Zoom tlačítky + / −, klávesami nebo kolečkem myši; v Nastavení → *Image viewer* může kolečko místo
toho listovat na předchozí / další obrázek (zoom je pak Ctrl + kolečko). Velký obrázek se posouvá tažením myší. Delete přesune obrázek do koše (ptá se). Obrázky se ve výchozím
stavu při dvojkliku otevírají tady.

### Přehrávač (mpv)

Funkce *Play* (`@play`). Používá **libmpv** v okně OpusFM a bere tvoji konfiguraci z `~/.config/mpv`
(`mpv.conf`, `input.conf`, skripty). Volby, které by otevřely vlastní okno (`vo`, `fullscreen`, `geometry`…),
se ignorují. Video a hudba se při dvojkliku otevírají tady.

- Ovládání se nahoře i dole **samo skrývá** po chvíli bez pohybu myši, i na celé obrazovce.
- Horní lišta ukazuje číslo skladby a název (u videa), seznam souborů ve složce tvoří playlist.
- **Esc** zavře okno (na celé obrazovce nejdřív ji opustí). Ostatní klávesy jdou do mpv podle tvého `input.conf`.
- **Audio** se otevře v malém okně: lišta s názvem a ovládání. Pokud je ve složce `cover`, `folder` nebo
  `front` s příponou jpg / jpeg / png / webp, ukáže se obal. Tlačítko vpravo otevře **seznam skladeb**.
- Vedle názvu a v náhledu (F9) je formát a datový tok, např. *MP3 320 kbit/s*, *MP3 variable ~245 kbit/s*,
  *FLAC lossless 16 bit / 44.1 kHz* (potřebuje `ffprobe` z ffmpeg).
- **Dock / Undock:** tlačítko se šipkou dolů (**Dock**) sklopí audio přehrávač do dolní části hlavního okna jako
  proužek: miniatura obalu 32 × 32, název skladby, ovládání, seznam skladeb a tlačítko **Undock**, které přehrávač vrátí jako okno.
  Hudba hraje dál a správce souborů se používá normálně. Kam se dokuje, spolu s pruhem hovoru v Toxu (vždy oba
  na jednom místě): Settings → Player & YouTube → *Docked player and Tox call*: úplně dole (jeden pruh se spodní lištou),
  nebo nad tlačítky. Klik na miniaturu nebo název také udělá Undock (velký obal se ukazuje jen u přehrávače v okně), ✕ přehrávání zastaví.
  Totéž udělá **Ctrl+Esc** v hlavním okně (a funkce `player_stop` na tlačítku).
- **Přehrávač z klávesnice** (když hraje hudba, v hlavním okně i v okně přehrávače). Klávesy jde změnit
  v **Settings → Player & YouTube → Keys** (klik do pole a stisk klávesy; Backspace = výchozí, Delete = vypnout).
  Bez hudby dělají klávesy to, co dřív (Ctrl+P: náhledové okno). Multimediální klávesy klávesnice jdou přes
  systém (MPRIS) a fungují vždycky; v textových polích (cesta, hledání) klávesy patří textu.
- Přehrávač ve vlastním okně: **pravé tlačítko** na obalu ukáže informace o písničce, tlačítko seznamu skladby, obojí přes obal.
  Barvy má (stejně jako okno videa) ze systému, nebo z OpusFM (Settings → Player & YouTube → *Player window colors*).

  | Klávesa (výchozí) | Udělá |
  |---|---|
  | Ctrl+Esc | zastaví a zavře hudební přehrávač |
  | Ctrl+← / Ctrl+→ | předchozí / další skladba |
  | Ctrl+mezerník | pauza / přehrávání |
  | Ctrl+U | sklopí přehrávač do spodní lišty / vrátí ho do vlastního okna (U = undock) |
  | Ctrl+P | otevře / schová seznam skladeb, playlist (šipky a Enter vyberou skladbu, zavře ho i Esc) |
  Nová audio skladba nahradí tu, která hraje, a otevře se ve stejné podobě (okno nebo dock).

### Markdown viewer

Soubory `.md` a `.markdown` se při dvojkliku otevřou naformátované (také funkce *Markdown viewer* a `@markdown`).
Umí nadpisy, tučné písmo, kurzívu, přeškrtnutí, kód v řádku i v blocích, odrážky, číslované a zaškrtávací
seznamy, citace, vodorovné čáry, klikací odkazy a tabulky (se zarovnáním podle `:---:`). Obrázky se
ukážou jako `[image: popis]`. Tabulky, bloky kódu a citace jsou v rámečcích s odsazením.

**Odkazy:** webové adresy a `mailto:` se otevřou v systému, odkazy na nadpisy (`#nazev-nadpisu`, třeba obsah
na začátku) posunou text a odkazy na soubory se hledají vedle otevřeného souboru (další `.md` se otevře
v novém okně). Okno se otevírá na 70 % šířky a 85 % výšky monitoru. Esc okno zavře.

### HTML viewer

S WebKitGTK (USE `webkit`) se HTML stránky ukazují živě, i s CSS, JavaScriptem a obrázky: v náhledu (sleduje
kurzor) a ve vlastním okně (funkce *HTML page viewer*, `@html` v typu souboru). Odkazy na další místní soubory
se otevřou přímo v okně, webové odkazy ve tvém prohlížeči. Stránka se **sama znovu načte**, když ji uložíš, nebo když uložíš
soubor v její složce či ve složkách přímo pod ní (CSS, skripty, obrázky). Esc okno zavře, F5 stránku znovu načte,
Ctrl + / Ctrl − / Ctrl 0 mění zvětšení. Dvojklik na `.html` dál otevírá prohlížeč, pokud typ souboru nemá `@html`.

**WebKit se hlídá sám:** stránka, jejíž proces spadl, se sama znovu načte (po třech pádech za minutu se ukáže
stránka s důvodem a odkazem Reload). Po probuzení z uspání a jednou za minutu OpusFM zkontroluje, že každé okno
prohlížeče odpovídá; zamrzlé ukončí a stránku načte znovu. Když WebKit spadne a žádné okno prohlížeče už není
otevřené, další okno založí čerstvé sezení WebKitu (přihlášení zůstanou). Vše se zapisuje do `debug.log`.

**Webové stránky v záložce:** funkce *Web page in a new tab* (`web`) otevře v listeru malý prohlížeč jako
záložku, s řádkem adresy a tlačítky Zpět, Vpřed a Obnovit. Parametr je adresa, která se otevře (např.
`https://klikadesigns.cz`); když je prázdný, adresu napíšeš v záložce. Slova bez tečky se hledají přes DuckDuckGo.
Ctrl+L = řádek adresy, Ctrl+R = obnovit, Alt+← / Alt+→ = zpět / vpřed, Ctrl + / − / 0 = zvětšení.
Cookies (přihlášení) vydrží i po restartu, odděleně od tvého prohlížeče (`~/.local/share/opusfm/web`); funkce
*Clear web data* (`web_clear`) je smaže i s cache. **Reklamy a sledovače se blokují** seznamy pro WebKit, stejně
jako v GNOME Web (výchozí EasyList, stahuje se jednou denně; Settings → Services → Web pages, kde jde blokování
vypnout nebo přidat další seznamy ve formátu JSON pro WebKit / Safari). Stránky se řídí tmavým režimem systému
(`color-scheme` 'prefer-dark' nebo tmavé téma); volba *Force dark pages* na stejném místě udělá tmavou každou
stránku (barvy se převrátí, obrázky zůstanou).

### Náhledové okno

*Preview window* (Alt+P, nebo Ctrl+P, když nehraje hudba) otevře okno, které **sleduje kurzor** v aktivním panelu: ukáže obrázek, začátek
textu, obsah složky nebo informace o souboru. Obrázky (i WebP) ukazuje 1:1, jen větší zmenší, nikdy neroztáhne. Otevře se jako **záložka druhého listeru** (nebo v okně, podle
nastavení); znovu stejná klávesa nebo zavření záložky ho ukončí. Klávesnice zůstává v hlavním okně.

### Kalkulačka

Funkce **`calculator`** otevře kalkulačku: běžná tlačítka a s přepínačem *Scientific* i sin / cos / tan a inverzní
funkce, ln, log, √, mocniny, n!, π, e, závorky, stupně nebo radiány (*DEG | RAD* v hlavičce, svítí jako *Scientific*).
Displej je jako kalkulačka v mobilu: velké číslo, které píšeš, nebo výsledek, nad ním malým písmem příklad
(`2 + 3 +` ukáže 5).
Enter nebo `=` výsledek potvrdí; číslo napsané potom začne znovu, operace pokračuje s výsledkem. Esc smaže (a když je
prázdno, zavře ji), *Copy* (v hlavičce, u zadokované malé čtvercové tlačítko před displejem) dá výsledek do schránky a blikne barvou zvýraznění palety. Číslice displeje mají světlý odstín barvy palety,
tlačítka písmo tlačítek (Settings → Fonts → Buttons). Píše se i
z klávesnice (`,` i `.` je desetinná čárka; funguje i `2π`, `3(4+1)`, `200*15%`). Displej může mít **digitální
písmo** jako opravdová kalkulačka: Settings → Look → *Calculator display* → Digital (písmo DSEG, `media-fonts/dseg`
z GURU; nainstaluje ho USE flag `dseg`). Digitální displej svítí jako LCD, za číslicemi slabě prosvítají zhasnuté
segmenty, a to v jedné ze čtyř barev: Settings → Look → *Digital display color* (zelená, žlutá, červená, modrá).
**Minimize** v hlavičce kalkulačku ukotví jako přehrávač: přes pruh nad tlačítky, zarovnanou s nimi (displej nad
sloupcem cest, dvě tlačítka nad každým tlačítkem pod nimi), a počítá se dál tam; šipka **↑** ji vrátí do okna,
**✕** zavře. Otevře se tak, jak byla naposled (ukotvená nebo okno). Za hlavičku se nepřesouvá.

### Zápisník (Notes)

**Notes** (funkce `notes`, Ctrl+Alt+N) je tvůj zápisník, v okně podobném hlášení chyb. Vlevo seznam poznámek
s hledáním (v názvu i textu), řazením (naposledy změněné, vytvořené, název) a připnutými nahoře; vpravo poznámka:
název (prázdný = její první řádek), text (napiš ho, nebo klikni na mikrofon v rohu a nadiktuj) a data. Vše se
**ukládá samo** chvilku po tom, co přestaneš psát. Nástroje: **📌 Pin** (připnout), **🔒 Secret** (text se zašifrovaný
uloží do systémové klíčenky, v souboru zůstane jen název a data), **Date** (Ctrl+D, vloží datum a čas), **OpusFM**
(obrázek okna OpusFM do poznámky), **Picture…** (obrázek ze souboru); obrázky jsou pod textem, klik je otevře,
✕ je odebere. Kopírovat, uložit jako textový soubor, smazat. Ctrl+N nová poznámka, Ctrl+F hledání, Esc zavře.
Nová poznámka, která zůstane prázdná, se neuloží. Poznámky jsou v `~/.config/opusfm/notes/`.

### Magnet linky

Tlačítko **+** v záložce Torrents přidá magnet link (ten ze schránky je už v poli). Magnet, na který klikneš na
webové stránce v OpusFM, jde do Transmission také. Volba *Open magnet links and .torrent files with OpusFM*
(Settings → Services → Torrents) udělá z OpusFM program systému pro magnet linky i soubory .torrent: kliknutý ve
Firefoxu, v Toxu … se přidá do Transmission (otevře se jen okno s jeho soubory, viz *Torrenty*) a upozornění na ploše řekne, co se stalo („Torrent added:
název“). Ve Firefoxu: Nastavení → Aplikace → *BitTorrent seed file* → *Použít výchozí aplikaci systému* (nebo
OpusFM), jinak Firefox soubor .torrent jen stáhne.

## Undo (zpět)

**Ctrl+Z** (nebo funkce *Undo*, `undo`) vrátí poslední operaci se soubory; OpusFM si pamatuje poslední 3, dokud
běží. Vždy se nejdřív zeptá. Kopírování: nové kopie jdou do koše; přesun a přejmenování: zpět, kde a jak byly;
koš: položky se vrátí z koše; nová složka nebo soubor: odstraní se, pokud jsou pořád prázdné. Vrátit jde jen to,
co vzniklo nově (přepsaný soubor je pryč), Undo nikdy nic nepřepíše a trvalé smazání (Shift+Delete) vrátit nejde:
Undo to řekne.

## Terminál, příkazová řádka, SSH

**Run Script** (`script` bez parametru) spustí označený soubor, **Run as root** (`script_sudo`) ho spustí přes sudo;
obě se nejdřív zeptají na parametry (posledních 8 si pamatují pro každý skript: ↑ ↓ nebo ▾). Skript běží ve tvém
terminálu, spuštěném stejně jako *Terminal Here* (`$TERMINAL`, konsole, kitty, foot …; kitty / alacritty s třídou
`opusfm-terminal`, foot s app-id `opusfm-terminal`, pro pravidla oken tvého kompozitoru); terminál po skončení
zůstane otevřený, aby šel přečíst výpis.

| Funkce | Klávesa | Co dělá |
|---|---|---|
| Terminal in the current folder | Ctrl+Shift+T | terminál ve složce aktivního panelu (tvůj `$SHELL`, např. zsh) |
| Command line | Ctrl+Shift+C | zeptá se na příkaz, spustí ho ve tvém shellu v aktuální složce a okno nechá otevřené |
| SSH session | | okno SSH, pak `ssh …` v okně terminálu |

**Okno SSH** (`ssh`): účet, adresa a port (22, dokud ho nezměníš; ↺ 22 ho vrátí) v samostatných polích; zaškrtávátka
pro grafické programy (`-X`), kompresi (`-C`), podrobný výpis (`-v`) a soubor s klíčem (`-i`), pole pro další volby.
Nahoře je vidět příkaz, který se z nich poskládá (⧉ ho zkopíruje). **Keep running after disconnect** spustí sezení na
serveru v **tmux** (jinak ve **screen**) pod jménem: co v něm běží, pokračuje i po zavření okna nebo výpadku spojení
a připojení se stejným jménem se do něj vrátí. **Sessions…** ukáže sezení běžící na serveru (tmux i screen)
s tlačítky *Connect* a *End* (ptá se bez hesla, potřebuje přihlášení klíčem). Poslední spojení si pamatuje (▾ u adresy).

**Terminály v záložce** (Settings → Services → Terminal, USE `vte`): terminál se otevře v záložce listeru a nahoře má
lištu: kopírovat, vložit, hledat, menší / větší písmo, vyčistit, nový terminál a složka: záložka
ukáže zase soubory, a to ve složce, kde je terminál (když v něm něco běží, otevře se v nové záložce). **F5** vloží do
příkazové řádky celé cesty označených souborů. **Terminal Here** (Ctrl+Shift+T) otevře terminál přímo v téže záložce
místo seznamu, jako Ctrl+O v Midnight Commanderu: když shell skončí (`exit`, Ctrl+D), vrátí se seznam, a to ve složce,
kde byl shell naposledy.
Pravé tlačítko otevře nabídku, Ctrl+klik otevře odkaz, přetažené soubory napíšou svá jména. Všechny klávesy patří
programu v terminálu (Tab, Esc, F-klávesy; F5 jen když v něm něco běží) kromě Ctrl+Shift+C / V / A / F / K / T / L / W, Ctrl+Page Up / Down (záložky), Ctrl+Tab (druhý
lister) a Ctrl + kolečko. Barvy a písmo má z kitty. Zavřením OpusFM skončí i to, co v terminálech běží.

Modrý řádek pod lištou ukazuje, co v terminálu právě běží a jak dlouho (u `emerge` i který balíček a kolikátý).

Není to kitty, ale **VTE**, stejný terminál, jaký má v sobě GNOME Terminal: kitty se do cizího okna vložit nedá. Barvy
a písmo si čte z `~/.config/kitty/kitty.conf`, takže vypadá skoro stejně a mění se s ním (bez kitty má vlastní).

| | Záložka v OpusFM | Kitty (vlastní okno) |
|---|---|---|
| Hodí se na | drobnosti, rychlé spuštění něčeho ve složce | dlouhé věci (kompilace, stavba ISO) |
| Po zavření OpusFM | skončí i to, co v něm běží | běží dál |
| Soubory z listeru | F5 vloží celé cesty | ne |
| Obrázky v terminálu | ne | ano |
| Velké výpisy | pomalejší | rychlejší |

Když je volba vypnutá, je terminál externí a spustí se ve správné složce: `$TERMINAL`, `x-terminal-emulator`, konsole,
gnome-terminal, xfce4-terminal, kitty, alacritty, foot, wezterm, lxterminal nebo xterm.
Terminály kitty, alacritty a foot dostanou třídu okna **`opusfm-terminal`**, takže v tilingovém správci oken jde pro ně nastavit
plovoucí okno. V Hyprlandu (`hyprland.conf`):

    windowrule = float on, match:class ^(opusfm-terminal)$
    windowrule = size 1000 600, match:class ^(opusfm-terminal)$
    windowrule = center on, match:class ^(opusfm-terminal)$

(zápis pro novější Hyprland; starší verze používají `windowrulev2 = float, class:^(opusfm-terminal)$` a podobně).

Který terminál se použije, určuje `$TERMINAL` (např. `export TERMINAL=kitty`).

## Aplikace (záložka Apps)

Funkce **`apps`** otevře v aktivním listeru záložku s **nainstalovanými aplikacemi** (ze stejných `.desktop` souborů
jako menu prostředí): nahoře **kategorie** v liště přes celou šířku, která vypadá jako nadpisy sloupců listeru
(All, Graphics, Internet, Multimedia, Office …; klik kategorii přepne), pod nimi aplikace abecedně. Psaním skočíš na aplikaci („gim“ → GIMP), **Enter / dvojklik** ji spustí, BackSpace vrátí z kategorie.
**Stavová lišta** (jako v listeru) ukazuje vybranou aplikaci a její program; celý příkaz a `.desktop` soubor jsou
v bublině po najetí myší.
**Ctrl + kolečko** ikony plynule zvětší / zmenší (velikost se pamatuje; `apps_icon=` v `[ui]`).

**F5 do záložky Apps** otevře soubory vybrané ve druhém listeru **v aplikaci pod kurzorem** – vybereš fotky, kurzor
v Apps stojí na GIMPu, F5 a fotky se otevřou v GIMPu. Velikost ikon se řídí volbou *Size of the grid*.

**Pravý klik** na aplikaci → **Hide**: aplikace se přestane ukazovat (nic se neodinstaluje; uloženo v
`~/.config/opusfm/apps-hidden`). **Hidden (n)** v hlavičce ukáže skryté zešedle; pravý klik → **Show again** ji vrátí.

## Torrenty (záložka Torrents)

Funkce **`torrents`** otevře v aktivním listeru záložku s torrenty **Transmission**: běžícího `transmission-daemon`,
nebo transmission-qt / -gtk se zapnutým vzdáleným přístupem (*Preferences → Remote → Allow remote access*).
OpusFM nic nestahuje sám, jen ukazuje a ovládá to, co dělá Transmission (jeho RPC přes HTTP).

- Každé 2 s se obnoví seznam: název, průběh, velikost, rychlost ↓ ↑, zbývající čas a stav. **Sloupce** jako
  v listeru: Name (před jménem prstenec, jako ikona souboru), Speed (↓ ↑ a zbývající čas), Added (datum přidání), Progress (% z velikosti), Priority a Status; každá hodnota stojí pod svým nadpisem. Sloupce za Name jde **roztáhnout / zúžit** tažením za okraj
  nadpisu a **Fit Columns** je přizpůsobí nejdelšímu textu (*Columns: reset* = výchozí šířky); šířky se pamatují.
  V hlavičce: **Find a torrent** (text ve jménech), seznam **trackerů** (stránka, odkud torrent je; *All trackers*
  ukáže všechny) a **slimák** (zpomalení): náhradní (pomalé) limity rychlosti celé Transmission zapnout / vypnout; když je
  zapnutý, tlačítko je oranžové a stavový řádek píše „🐌 slowed: ↓ … ↑ …“; pravé tlačítko na něm nastaví její
  rychlosti. Vlastní limit jednoho torrentu: pravé tlačítko → **Speed limit…** (0 = bez limitu; stavový řádek
  vybraného torrentu ho ukáže). Klik na nadpis řadí podle sloupce, druhý klik obráceně (šipka
  ukazuje směr); zapamatuje se. **Stavový řádek** jako u listeru (na stejném místě): počet torrentů,
  celková velikost, kolik se stahuje / seeduje / stojí a rychlosti ↓ ↑; vybraný torrent ukáže své údaje,
  víc vybraných jejich počet, velikost a rychlosti; klik do prázdného místa pod
  torrenty, Esc nebo odchod ze záložky výběr zruší (zase součty všech). Záložka lícuje s listerem naproti (řádek cesty, záhlaví,
  řádky, stavový řádek). **Průběh** (Settings → Services → Torrents): pruh pod názvem
  (dva řádky), malý prstenec před názvem, jehož čára se podle průběhu
  vyplňuje dokola, nebo nic; poslední dvě dávají jeden řádek
  na torrent, vysoký stejně jako řádek listeru (Row spacing). Prstenec, pruh i texty řádku jsou **zelené**, když je
  torrent stažený, **oranžové** při stahování a **červené** při chybě.
- **Výběr, co stáhnout:** přidávaný torrent ukáže své soubory a složky se zaškrtávátky (mezerník nebo klik; složka
  přepne všechny své soubory; *All* / *None*). Složky jsou nejdřív sbalené, klik na šipku nebo na název (nebo → / ←) je
  rozbalí a sbalí. **Download** stáhne jen zaškrtnuté, **Cancel** torrent zase odebere.
  Magnet si seznam souborů nejdřív hledá (*Download all* na něj nečeká). Torrent s jedním souborem se spustí hned.
  Později: pravé tlačítko → **Choose files…**
- **Pravé tlačítko** na torrentu: menu Resume, Pause, **Choose files…**, **Verify local data** (Transmission znovu přečte soubory
  a porovná je s torrentem; poškozené nebo chybějící části se stáhnou znovu, řádek ukazuje „Checking … %“),
  **Priority: High / Normal / Low** (vyšší dostanou víc z rychlosti linky), **Seed ratio…** (kdy vybrané torrenty
  přestanou seedovat: podle nastavení Transmission, při zadaném poměru, nebo nikdy), Open folder a Remove. Sloupec
  **Ratio** (za Size) ukazuje odesláno / staženo; u jednoho vybraného torrentu řekne stavový řádek jeho poměr a kdy
  přestane.
- **Mezerník** pozastaví / spustí vybrané, **Delete** je odebere (s daty, nebo bez nich), **Enter / dvojklik** otevře
  složku torrentu ve druhém listeru (torrent s jedním souborem ukáže v jeho složce; v Settings → Services jde
  přepnout na „jen ukázat“). Tlačítka v hlavičce dělají totéž, **+** přidá magnet odkaz.
- **F5 do záložky Torrents** přidá `.torrent` soubory vybrané ve druhém listeru.

Adresa, jméno a heslo jsou v **Settings → Services**. Výchozí adresa je `http://localhost:9091` (cesta
`/transmission/rpc` se doplní sama). Heslo se ukládá do systémové klíčenky; bez libsecret do `buttons.conf`.
Když se OpusFM nepřipojí, záložka napíše proč (nedostupná adresa, 401 = špatné heslo, 403 = adresa
není v `rpc-whitelist`).

## Git a GitHub

**Sloupec Git** ukazuje stav souborů (M, A, D, ?, !) a **stavový řádek** listeru větev repozitáře se šipkami
↑ (commity napřed) a ↓ (pozadu), např. `⎇ main ↑2`. Obojí běží, když je sloupec Git zapnutý.

Funkce na tlačítka pracují s repozitářem složky v aktivním listeru:

| Funkce | Co dělá |
|---|---|
| `git_pull` | `git pull --ff-only` |
| `git_push` | `git push` |
| `git_commit` | zeptá se na zprávu a commitne **vybrané soubory**, nebo **soubor pod kurzorem**; s kurzorem na `..` (nic nevybráno) commitne **celou složku**: všechny změny včetně nových a smazaných souborů |
| `git_log` | historie (graf, větve, autoři) v okně |
| `git_status` | stav repozitáře (větev, změněné, připravené a nesledované soubory celého repozitáře, ať je označené cokoli) v okně, sloupec Git se načte znovu |
| `git_diff` | změny vybraných souborů (nebo celé složky) proti poslednímu commitu, barevně |
| `git_publish` | složku dá na GitHub: `git init`, vše přidá, první commit, založí repozitář se jménem složky (zeptá se private / public), nastaví `origin` a pushne |

Heslo k SSH klíči se zeptá okénkem (`opusfm-askpass`), když klíč nedrží ssh-agent.

**Záložka GitHub** (funkce **`github`**, USE flag `github`) ukáže tvoje repozitáře jako lister: jeden řádek na
repozitář (**název – popis**) a sloupce Language, Stars, Updated a Visibility; kliknutím na nadpis sloupce se řadí
(znovu = obráceně), tažením za jeho okraj se sloupec rozšíří nebo zúží (šířky se pamatují). Před každým repozitářem
je malá značka GitHubu; tlačítko **≡** v hlavičce skryje popisy (jen názvy) nebo je zase ukáže. Hlavička je vysoká jako řádek s cestou, stavový řádek ukáže počty nebo vybraný repozitář; obojí
stojí tam, kde je má lister (Settings). Psaním se filtruje, **Enter** repozitář **naklonuje do složky druhého listeru** (přes SSH
tvým klíčem, nebo HTTPS) a otevře ho; když už tam je, jen ho otevře. Jméno a token jsou v **Settings → Services**:
bez tokenu jsou vidět veřejné repozitáře, s tokenem (github.com → Settings → Developer settings → Personal access
tokens) i soukromé. Token se ukládá do systémové klíčenky.

Tlačítko **+** v záložce založí **nový repozitář** na GitHubu (název, popis, private / public) a hned ho naklonuje do
druhého listeru. **F2** změní popis repozitáře. **F8 / Delete** na repozitáři ho na GitHubu **smaže** – napřed je ale nutné opsat jeho celý název
(`lotrando/projekt`), jako na webu; lokální klon zůstane. Obojí potřebuje token s právem zakládat / mazat
(classic: scope `repo` a `delete_repo`; fine-grained: *Administration: Read and write*).

Klonování ukazuje **průběh** (procenta, rychlost) a jde **zrušit** (Cancel – napůl stažená složka se smaže). Když
GitHub odmítne SSH klíč a token je zadaný, naklonuje se to samo znovu **přes HTTPS s tokenem** (token se do
`.git/config` neukládá). Když klonování selže, je vidět celá zpráva Gitu.

Přepínač **Mine / All of GitHub** v hlavičce záložky hledá v **celém GitHubu**: napiš dotaz (třeba
`file manager language:c++ stars:>100`), Enter, a ukáže se 50 výsledků s nejvíc hvězdičkami (`vlastník/název`).
Enter na výsledku ho naklonuje (cizí repozitáře přes HTTPS) do druhého listeru. Bez tokenu dovolí GitHub jen pár
hledání za minutu, s tokenem víc.

## Claude (záložka Claude)

Funkce **`claude`** otevře v aktivním listeru záložku s **Claudem** (Claude Code), který pracuje ve složce, kde jsi
byl. Píšeš mu a on odpovídá průběžně (formátovaný Markdown), jako na claude.ai: tvoje zpráva v šedé bublině vpravo
(soubory z OpusFM jako malé obrázky nebo 📎 jména), odpověď jako prostý text vedle Claudovy oranžové značky; co dělá
(čte soubor, spouští příkaz), se sbalí do jednoho řádku, např. *Read 2 files, ran 1 command*, s výstupem k rozkliknutí. Než cokoli změní, zeptá se v záložce: **Allow** (povolit), **Always … in this
tab** (vždy v této záložce) nebo **Do not allow** (nepovolit). **Copy (F5)** souborů v druhém listeru je přidá
k příští zprávě. Kód v odpovědi je v zaobleném rámečku s barvami editoru (Settings → *Syntax colors*), obarvený už
při psaní; dvě tlačítka na každém bloku ho **zkopírují** nebo **uloží** jako soubor do složky záložky (zeptá se na
jméno, přípona podle jazyka je předvyplněná). Enter odešle, Shift+Enter nový řádek, Esc (nebo tlačítko pauzy) zastaví.
Psát můžeš, i když Claude pracuje: **Enter** dá zprávu do fronty (odešle se, až Claude skončí; klik na její řádek nad
polem ji vrátí), **Ctrl+Enter** ji pošle hned: Claude si ji přečte po kroku, který právě dělá, nebo po odpovědi, kterou
právě píše. Esc vrátí do pole, co ještě nebylo přečtené. Stavový řádek ukazuje, kolik Claudovy paměti rozhovor zabírá, jako ve VS Code
(`Context 68k / 1000k (7 %)`, v tisících tokenů). Hlavička záložky (vysoká jako řádek cesty v listeru, jako u Toxu a torrentů) má hodiny s dřívějšími konverzacemi, model záložky (štítek jako `Opus 5.5 · High`: seznam modelů s tím, na co se hodí, a **effort**, jak moc Claude
přemýšlí: výchozí / low / medium / high / extra high / max) a povolení (ptát se před změnami / upravovat soubory
volně / jen plánovat); co tam zvolíš, zůstane v nastavení (Nastavení → Služby → Claude: Model, Effort, Permissions)
pro nové záložky. Pod konverzací je jen pole na psaní (jeden řádek, s textem roste, jako u Toxu) se smajlíkem
a mikrofonem uvnitř a tlačítkem Odeslat vedle. Hlavička záložky ukazuje i limity předplatného jako dva malé proužky, 5 h a týden: výplň je, kolik je
vyčerpáno, svislá čárka, kolik času z období uběhlo (procenta a časy obnovení v bublině; limit od 85 % je oranžový),
aktualizují se s každou odpovědí. Tlačítko s hodinami přepne záložku na seznam dřívějších konverzací v této
složce, jako složku v listeru (s názvy, jak je Claude Code ukládá do `~/.claude/projects/`, i ty z terminálu a z VS Code;
sloupce Conversation, Messages, Changed, řazení klikem na titulek): **Enter** otevře vybranou i se zprávami a další zpráva
v ní pokračuje (konverzace otevřená v jiné záložce se podruhé neotevře; Claude běží jen v jednom OpusFM, druhý spuštěný to v záložce napíše), **Delete** ji dá do koše systému (zeptá se), **Esc** nebo hodiny znovu vrátí chat.

**Settings → Services → Claude**: e-mail účtu (Log in otevře přihlašovací stránku s předvyplněným e-mailem), Log out,
Check (kdo je přihlášený a do kdy), **Usage** (kolik je vyčerpáno z 5hodinového a týdenního limitu předplatného
a kdy se obnoví; zeptá se Haiku jedním slovem), výchozí model a povolení (ptát se před každou změnou / upravovat soubory bez
ptaní / jen plánovat). Program `claude` se najde sám v PATH, `~/.local/bin`, `~/.claude/local` nebo v rozšíření
Claude Code pro VS Code; jiný se dá nastavit. Používá se tvůj Claude účet, stejně jako v terminálu.

**Diktování**: mikrofon vedle tlačítka Odeslat (nebo Ctrl+M) tě nahrává; každá věta se po pauze zapíše do pole (Nastavení → Services → Speech: *Writes it down* po každé větě / vše najednou na konci a jak dlouhá je pauza), druhé kliknutí skončí; přepisuje
**whisper.cpp** (`whisper-cli`, přímo na tomto počítači, s Vulkanem i na grafice), v jazyce systému nebo v jazyce
z nastavení. Potřebuje `app-accessibility/whisper-cpp` (Gentoo: USE flag `whisper`) a ggml model
v `~/.local/share/whisper`: **Nastavení → Services → Speech** ho stáhne (pro češtinu nejlepší Large v3 turbo), ukáže,
co chybí, a diktování zapíná / vypíná. Dokud není vše, mikrofony se neukážou (Claude, poznámky, hlášení, Tox). Tichá
nahrávka se nepřepisuje a věty, které si Whisper v tichu vymýšlí („Titulky vytvořil …“), se vynechají.

Lokální model (Ollama s Open WebUI …) žádný kód nepotřebuje: tlačítko s funkcí **Web page in a new tab** a jeho
adresou (např. `http://localhost:8080`).

## Tox chat

Když je OpusFM sestavený s Tox (USE flag `tox`, závislosti `net-libs/tox[av]`, PipeWire, libsoup 3 a qrencode), funkce **`tox`**
(dej si ji na tlačítko) otevře v aktivním listeru novou záložku se **seznamem kontaktů**. Klik na kontakt otevře
v té záložce **konverzaci**. Kontakty vypadají jako lister (a lícují s tím naproti): hlavička vysoká jako řádek
cesty (tvůj hranatý avatar, jméno a stav, tlačítka), lišta s řazením **Name · Status · Last message**, jeden řádek
na kontakt („**Jméno** – stavová zpráva“, malý avatar s tečkou stavu) a stavový řádek s počtem kontaktů online
a poslední zprávou. **Pravé tlačítko na kontaktu**: Open chat, **Rename…** (tvoje vlastní jméno pro kontakt, vidíš
ho jen ty), **Copy public key**, **Contact info…** (jméno, stav, stavová zpráva, počet zpráv, veřejný klíč),
**Clear history…**, **Remove contact…** (i klávesa Delete; s historií, nebo bez ní).

- **Zprávy:** pole dole, Enter odešle. ✓ = doručeno (Tox potvrzuje doručení, ne přečtení). Je vidět, když druhá strana píše.
  Mikrofon v poli zprávu nadiktuje (whisper.cpp, stejně jako v záložce Claude; jen když je nainstalovaný); smajlík
  vedle něj otevře **emoji** (naposledy použité, hledání, všechny skupiny).
- **Posílání souborů:** vyber soubory ve druhém listeru a dej **Copy (F5)** do záložky s chatem.
- **Settings → Services → Tox** (nebo klik na svůj avatar či jméno v hlavičce kontaktů): tvůj **profil** (jméno, stavová zpráva, stav Online / Away / Busy, avatar;
  Tox musí běžet) a kam se ukládají **přijaté soubory**: prázdné = do profilu Toxu, nebo tvoje složka, volitelně
  se **složkou pro každý kontakt** (podle jeho jména); soubory si nechají své (očištěné) jméno a nikdy nepřepíšou
  jiný.
  Složky se neposílají (zabal je tlačítkem pro archiv). Limit je 64 MB na soubor.
- **Přijaté soubory** se ukládají do složky příloh profilu; tlačítko *Show in the lister* je ukáže ve druhém listeru.
- **Obrázky** (jpg, png, gif, webp) jsou v chatu vidět jako náhled (nejvýš 320 px); klik je otevře v prohlížeči obrázků OpusFM.
- **Odkazy** ve zprávách jdou kliknout (otevřou se v prohlížeči). Volba **Link previews** v seznamu kontaktů k nim
  ukáže kartu s titulkem, popisem a obrázkem stránky (OpenGraph). Ve výchozím stavu je
  vypnutá: stránka při stažení náhledu vidí tvoji IP adresu. Adresy do lokální sítě se nestahují nikdy.
- **Hovor:** tlačítko 📞 *Call* v hlavičce chatu. Probíhající hovor je proužek nad lištou tlačítek
  (Zvednout / Odmítnout, Ztlumit, Zavěsit) a funguje, i když chat zavřeš nebo přepneš záložku.
  Pruh pod hlavičkou konverzace (jako záhlaví sloupců listeru) ukazuje hovor s tím kontaktem: zeleně s časem
  při hovoru, oranžově, když zvoní, a vpravo na něm tlačítka hovoru (Answer / Decline, Mute / Hang up); jinak
  nápovědu k posílání souborů. Pruh hovoru u přehrávače se dá vypnout: Settings → Services → Tox.
- **Kontakty** mají avatary (obrázek kontaktu, jinak barevná iniciála) s tečkou stavu. *Add contact* (Tox ID), *Copy my Tox ID*,
  **QR kód** mého Tox ID (naskenuje ho mobil), žádosti o přátelství se přijímají nahoře v seznamu.
- **← Contacts** vrátí seznam kontaktů, **📁 Folder** udělá ze záložky zase obyčejnou složku.
  Záložka s chatem se pamatuje jako ostatní záložky.

**Profil** (tvoje Tox ID, kontakty, historie) je v `~/.local/share/opusfm/tox`; založí se při prvním otevření
záložky. Když mají profil jiné Tox programy (qTox, uTox, toxic), záložka nejdřív nabídne jeden převzít (kopie: stejné
Tox ID a kontakty, profil s heslem se na heslo zeptá; historie zůstane v tom programu), nebo založit nový. Kdo
používá toxchat-gtk, tomu zůstane jeho profil (`~/.local/share/toxchat-gtk`): OpusFM vezme ten. Jeden profil
**nesmí být online ve dvou programech zároveň** (braly by si Tox ID): dokud běží program, odkud profil je (qTox,
toxchat-gtk …), OpusFM Tox nespustí a v záložce napíše proč. Profil zamčený heslem se odemkne oknem s heslem.
Tox běží, dokud běží OpusFM (i schovaný v tray), takže zprávy a hovory chodí s upozorněním.

## Hromadné přejmenování

Označ soubory a stiskni **Shift+F6** (nebo jeho tlačítko). Funguje jako
Multi-Rename Tool z Total Commanderu: **maska jména** a **maska přípony** se značkami v hranatých závorkách, pak
**hledat / nahradit**, nakonec velikost písmen. Tlačítko **?** ukáže všechny značky, klik značku vloží do masky.

| Značka | Dá | pro `IMG_20250714_holiday.jpg` |
|---|---|---|
| `[N]` | jméno bez přípony | `IMG_20250714_holiday` |
| `[N5-]` | od 5. znaku (4 zleva pryč) | `20250714_holiday` |
| `[N1--4]` | po 4. znak od konce (3 zprava pryč) | `IMG_20250714_holi` |
| `[N5,8]` | 8 znaků od 5. znaku | `20250714` |
| `[N2-5]`, `[N-7-]`, `[N1]` | 2. až 5., posledních 7, 1. znak | |
| `[E]` | přípona (u `archiv.tar.gz` celé `tar.gz`) | `jpg` |
| `[C]` | počítadlo (začátek, krok a číslice dole) | `1` |
| `[C1+1:2]` | vlastní počítadlo: od 1, krok 1, 2 číslice | `01`, `02` … |
| `[P]`, `[G]` | složka souboru, složka nad ní | `Dovolena` |
| `[Y]` `[M]` `[D]` `[h]` `[m]` `[s]` | datum a čas poslední změny | `2025` `07` `14` |

Příklad: `[P] [C1+1:2] - [N5-]` udělá `Dovolena 01 - 20250714_holiday.jpg`. Staré `{name}` a `{n}` fungují dál.
**Search for** bere obyčejný text, `*` (libovolné znaky) a `?` (jeden znak), třeba `IMG_*_`, nebo regulární výraz.
**Náhled** ukazuje jména **před a po vedle sebe ve dvou sloupcích**: nová zeleně, beze změny šedě, problémy červeně
(`invalid name`, `duplicate`, `already exists`). Přejmenování jde ve dvou krocích přes dočasná jména, takže
funguje i na prohazování jmen.

## Tlačítková lišta

Lišta pod listery je mřížka tlačítek (řádky × sloupce). Může mít víc **bank**: stránek tlačítek, mezi kterými
se přepíná klikem do spodní lišty nebo funkcemi *Next / Previous bank*. Vedle mřížky je **sloupec cest**
(HOME, DOWNLOADS…, nahoře připojené disky); jeho stranu a šířku nastavíš v Settings → Tabs & Window → Path column.
Tlačítka složek mohou místo svých popisků ukazovat **skutečné názvy složek** tak, jak jsou na disku (`Documents`,
`Downloads`, název domovské složky): přepíná se **prostředním tlačítkem myši** (stisk kolečka) kdekoli na sloupci;
také zaškrtávátkem tamtéž, nebo funkcí `path_names` na tlačítku.
Při **prvním spuštění** (ještě bez `buttons.conf`) si tlačítka cest vezmou skutečné složky uživatele
z `~/.config/user-dirs.dirs`: na českém systému *Dokumenty*, *Stažené*… s popisky DOKUMENTY, STAŽENÉ…;
od té chvíle platí tvoje konfigurace a nic se znovu nenačítá. Tlačítko, jehož složka neexistuje (nastavené pro
jiný počítač, přejmenovaná složka), to řekne i kde cestu změnit, místo aby ukázalo prázdný seznam.
Levé tlačítko myši otevře složku v levém listeru, pravé v pravém; po vypnutí *Right click opens in the right lister*
(Settings → Path column) otevře klik složku jen v aktivním listeru. Tlačítko složky, disku nebo připojení otevře
místo v **nové záložce**, takže otevřená složka se nikdy nepřepíše; když už je místo v některé záložce otevřené,
jen se na ni přepne (*Open places in a new tab* vypnuto: v aktuální záložce). Dialog práv má předvolby 600 … 775,
666 a 777.

### Jak tlačítko funguje

- **Každé tlačítko má dvě funkce:** jednu na **levý klik** a druhou na **pravý klik**.
- Tlačítko s druhou funkcí má v pravém horním rohu **ohnutý roh** v barvě té druhé funkce.
- Pravá funkce se spustí **až při uvolnění** myši. Dokud tlačítko držíš, ukazuje popisek a barvy pravé funkce,
  takže vidíš, co se stane.
- Funkce pracují s **aktivním listerem** (ten s barevným rámečkem) a s **druhým listerem** jako cílem.
  Příklad: *F5 – Copy* zkopíruje vybrané soubory z aktivního listeru do složky druhého.
- Když nic vybraného není, většina funkcí vezme soubor **pod kurzorem**, pokud jsi na něj kurzorem sám najel (hned
  po otevření složky F5 / F6 / Delete nevezmou nic); Copy Back / Move Back berou jen to, co je ve druhém listeru označené.
- Každá funkce může mít **klávesovou zkratku**. Zkratka u tlačítka má přednost před vestavěnou klávesou
  (zkratka F6 dána tlačítku *Rename* znamená, že F6 už nespouští Move).

### Úpravy: Settings → Buttons

- Klikni na tlačítko v náhledu lišty a vpravo uprav **levou** a **pravou** funkci: popisek, barva textu
  a pozadí, funkce, zkratka (klikni do pole *Shortcut* a stiskni klávesu; Delete ji smaže).
- Pravá funkce bez popisku má popisek levé.
- **Přetažení** tlačítka na jiné místo je prohodí, **s Ctrl** se tlačítko zkopíruje.
- Nahoře se nastaví počet **řádků, sloupců a bank**.
- **Button set** (sada tlačítek, horní řádek) přepíná hotové sady: *Simple* (jedna banka 4 × 8, sada nového
  uživatele), *By Author* (autorovy vlastní banky, 7 × 10) a *Custom* (vlastní).
  Vlastní banky se před výběrem jiné sady uloží do `buttons-mine.conf`, takže *Custom* je vrátí; úprava tlačítka
  hotové sady z ní udělá Custom. Sada s sebou přinese i písma: *Simple* i *By Author* úzké (Roboto
  Condensed pro seznamy, tlačítka, záložky a spodní lištu, JetBrains Mono pro editor; *Simple* 11 px, *By Author* 12 px; USE flag `fonts`, zapnutý ve výchozím stavu; nenainstalované
  písmo nahradí systémové), *Custom* ta uložená s ní. Settings → Look → *All fonts at once*
  nastaví jedno písmo pro seznamy, tlačítka, záložky a spodní lištu najednou (neproporcionální písmo editoru zůstane).
- Funkce `buttons_editor` otevře tuhle stránku z tlačítka ve vlastním okně (parametr: velikost, např. `1400x1000`; prázdný = 2100x1310, na menší obrazovce menší).
- **Find** (v horním řádku vedle bank): hledá popisek nebo funkci ve všech bankách i ve sloupci cest. Nalezená tlačítka mají zelený
  rámeček, seznam pod polem ukazuje, kde jsou (klik tam skočí).
- **Duplicates**: červeně orámuje tlačítka se stejnou funkcí jako jiné tlačítko (popisky a barvy se můžou
  lišit) a vypíše, kde jsou.
- *Restore original* vrátí tlačítko do výchozího stavu.
- Všechno se ukládá samo: přetažení, banky a velikost mřížky hned, oba formuláře vybraného tlačítka (levý i pravý
  klik), jakmile ho opustíš (jiné tlačítko, jiná banka, zavření okna; Ctrl+S je uloží hned). **Undo** (Ctrl+Z) vrací změny krok po kroku (až 50), **Redo** (Ctrl+Shift+Z) je udělá znovu.

### Typy funkcí

| Typ | Co dělá | Příklad |
|---|---|---|
| **Internal command** | vestavěná funkce OpusFM (tabulka níže); v seznamu jsou rozdělené do skupin s nadpisem (Files, Selection, Navigation, Git and GitHub …), ve skupině podle abecedy | `copy`, `view`, `checksum` |
| **Custom command** | příkaz pro shell s placeholdery | `xdg-open {F}` |
| **Shell script (sh)** | spustí sh skript s parametry | `~/bin/pack.sh {A}` |

Cesty mají vlastní funkce: `goto ~/Downloads` otevře složku v aktivním listeru, `goto_other ~/Downloads`
ve druhém. Na tlačítcích cest bývá `goto` vlevo a `goto_other` vpravo.

### Placeholdery v příkazech

OpusFM je nahradí skutečnými hodnotami. Jména se samy dají do uvozovek, takže mezery a diakritika nevadí.

| Placeholder | Hodnota |
|---|---|
| `{f}` / `{F}` | jméno / celá cesta prvního vybraného souboru |
| `{a}` / `{A}` | jména / celé cesty **všech** vybraných souborů a složek |
| `{p}` | složka aktivního listeru |
| `{op}` | složka **druhého** listeru (cíl) |
| `{lp}` / `{rp}` | složka levého / pravého listeru |
| `{of}`, `{oF}`, `{oa}`, `{oA}` | totéž, ale výběr **druhého** listeru (předpona `o`) |
| `{fE}`, `{aE}` … | bez přípony (přípona `E`) |
| `{uf}`, `{ua}` … | výběr po příkazu **zůstane** (předpona `u`; jinak se zruší) |
| `{vHOME}` | proměnná prostředí (`v` + jméno) |
| `{Rs{otázka}{výchozí}}` | před spuštěním se **zeptá** na text; vkládá se doslova, dej ho do apostrofů |
| `{Rc{otázka}{Popis=hodnota\|Popis=hodnota}{tlačítko}}` | nabídne **výběr** (rozbalovací seznam); všechny výběry tlačítka jsou v jednom okně, ukazuje se popis, do příkazu jde hodnota; poslední volba se pamatuje; `{tlačítko}` (nepovinné) pojmenuje potvrzovací tlačítko |

**Předpony příkazu** (na začátku pole):

- `progress:` – běží na pozadí s malým oknem a ukazatelem procent (pro `yt-dlp`, `rsync --info=progress2`, `ffmpeg`…),
- `terminalwait:` (nebo `terminal:`) – spustí příkaz v okně terminálu, aby byl vidět výstup.

Bez předpony příkaz běží tiše na pozadí, ve spodní liště je vidět `Running: …` a po skončení se oba listery obnoví.

**Příklady z výchozí sady:**

```
Unpack            shell for f in {a}; do 7z x "$f" -o{op}; done
Create ZIP        shell zip -r {op}/{Rs{Name of the archive}{archive}}.zip {a}
YT Opus Audio     shell progress: yt-dlp -f bestaudio --extract-audio --audio-format opus '{Rs{YouTube URL (audio)}{}}'
```

### Zápis v buttons.conf

Všechno z Settings → Buttons se ukládá do `~/.config/opusfm/buttons.conf`. Dá se upravit i ručně:

```
[layout]
rows=6            # řádky lišty
cols=8            # sloupce
banks=1           # počet bank

[b0.2]            # banka 0, tlačítko 2 (počítá se po řádcích zleva)
key=F5            # zkratka levé funkce
label=F5 - Copy
fg=rgb(0,0,0)     # barva textu
bg=rgb(246,211,45)
left=copy         # funkce levého kliku
right_label=Copy As
right_bg=rgb(94,92,100)
right=copy_as     # funkce pravého kliku (right_key = její zkratka)

[b1000.0]         # 1000 = sloupec cest (v paths.conf)
label=HOME
left=goto ~
right=goto_other ~
```

**Sloupec cest** (tlačítka složek, barvy médií a systémových složek) má vlastní soubor
`~/.config/opusfm/paths.conf`. **Když ho smažeš**, OpusFM ho při dalším spuštění zapíše znovu, s tvými skutečnými
složkami (`~/.config/user-dirs.dirs`: na českém systému *Dokumenty*, *Stažené*…); zbytek `buttons.conf` zůstane.
Starší `buttons.conf`, který sloupec ještě obsahuje, ho tam přestěhuje sám.

### Vestavěné funkce

| Oblast | Funkce |
|---|---|
| Soubory | Copy / Move (oběma směry), Delete, Move to trash, Make directory, Rename, **Batch rename** |
| Navigace | Parent directory, Go to directory, Edit the path, Mirror, Swap, Reload, Hidden files, **Copy lister** (oběma směry) |
| Výběr | Select all / none / invert (pro oba panely) |
| Záložky a banky | New / Close / Next / Previous tab, Switch to the other lister, Next / Previous bank |
| Nástroje | View, **Markdown viewer**, Edit, Image viewer, Play, **Preview window** |
| Terminál a servery | **Terminal**, **Command line**, **SSH**, **Connect to a server**, **Saved servers** |
| Soubory navíc | **Version** (`version`), **Edit comment** (`comment`), **Checksum** (`checksum`), **Write image to a USB stick, CD, DVD or Blu-ray** (`write_image`: ISO / IMG na USB flešku nebo kartu přes `dd`, nebo vypálení na CD / DVD / BD v interní i USB vypalovačce přes `xorriso` (USE `cdr`); vybereš v okně, běží jako root s průběhem a tlačítkem Stop, systémové disky se nenabízejí), **Compare folders** (`compare`), **Differences** (`diff`), **Grid of thumbnails** (`view_grid`), **Applications** (`apps`) |
| Ostatní | Run a command, Run an sh script, **Documentation**, Settings, Open OpusFM as root, Quit |

Zkratky nastavené u tlačítka mají přednost před vestavěnými. Výchozí klávesy mají jen operace
F1, F2, F5–F8, Delete, Shift+F6, Ctrl+P / Alt+P, Ctrl+Shift+T / C / D / K, Ctrl+, a záložky; přehrávač
Ctrl+Esc, Ctrl+← / →, Ctrl+mezerník, Ctrl+U a Ctrl+P, když hraje hudba (Settings → Player & YouTube → Keys).

## Typy souborů

**Settings → Edit file types…** je seznam pravidel; první shoda vyhrává. Pravidlo pozná adresář, soubor,
spustitelný soubor, symlink, skrytou položku, příponu (`jpg png webp`), masku jména (`*.log`) nebo
MIME typ (`video/*`). Nastavuje **barvu textu a pozadí celého řádku** a to, **čím se soubor otevře**.
Výchozí sada má 42 krátkých pravidel: zdrojový kód, skripty, web, data a konfigurace, texty, soubory pro sestavení
(Makefile, meson.build, Dockerfile …) a tečkové soubory (`.bashrc`, `.gitignore` …) se otevřou ve vestavěném editoru.
**Apply** seřadí přípony pravidla podle abecedy a zdvojenou nechá jen jednou, takže nově přidaná najde své místo. **Open with** je nabízí jménem (OpusFM editor, image viewer, player …); do souboru se
uloží jako:

| Hodnota `open` | Otevře |
|---|---|
| (prázdné) | výchozí program systému (obrázky, video, audio a Markdown mají vlastní vestavěný) |
| `@view` / `@edit` | vestavěný prohlížeč / editor textu |
| `@image` | prohlížeč obrázků |
| `@play` | přehrávač mpv |
| `@markdown` | Markdown viewer |
| `@html` | HTML viewer (WebKitGTK) |
| jiný příkaz | tvůj příkaz, např. `mpv {F}` |

## Disky a média

Připojené disky, flashky a servery se samy objeví **na začátku sloupce cest** a po odpojení zmizí (médium odpojené přes ⏏ ale zůstane jako ztlumené tlačítko: levým klikem se připojí znovu, pravým se zapomene)
Tlačítko média je rozdělené: název (dvě třetiny) otevře médium v aktivním listeru a třetina **⏏** ho odpojí.
Tlačítka cest (HOME, `/`, `/tmp`…) jsou jedno tlačítko: **levý klik** otevře cestu v levém listeru, **pravý klik** v pravém. V **Settings → Disks and media** se nastaví jejich barvy, odebírají se cesty,
přesouvají se a přidávají vlastní složky. V jeho seznamech jsou názvy zarovnané podle **nejdelšího názvu**
(useknuté jméno ukáže celé bublina po najetí myší).

## Spuštění jako root

Funkce *Open OpusFM as root* (nebo zástupce `opusfm-root`) spustí druhou instanci přes `sudo`. Heslo
se zeptá **grafické okno** (`opusfm --askpass`) a pamatuje si ho pro celou relaci. Root instance má
**tmavý režim** a v titulku je to poznat. Při prvním spuštění si **převezme nastavení uživatele**,
potom má svoji kopii v konfiguraci roota. Písmo oken a dialogů, ikony a kurzor myši si při každém startu vezme
z nastavení GTK uživatele (`~/.config/gtk-4.0/settings.ini`), aby nebylo malé výchozí písmo.

## Konfigurační soubory a proměnné

Vše je v `~/.config/opusfm/` (respektuje se `$XDG_CONFIG_HOME`). **Všechny volby všech souborů** i s hodnotami
a výchozím stavem jsou sepsané v [docs/CONFIG.md](docs/CONFIG.md) (anglicky; nainstaluje se jako
`/usr/share/opusfm/CONFIG.md`).

| Soubor | Obsah | Přepíše proměnná |
|---|---|---|
| `state.conf` | okno, záložky, šířky sloupců, skryté soubory, aktivní lister a banka | `OPUSFM_STATE` |
| `buttons.conf` | tvoje změny tlačítek, layout, barvy médií, zkratky | `OPUSFM_BUTTONS` |
| `buttons-mine.conf` | tvoje vlastní banky, schované, když je vybraná hotová sada | (vedle `buttons.conf`) |
| `filetypes.conf` | pravidla typů souborů | `OPUSFM_FILETYPES` |
| `connections.conf` | uložené servery (hesla jen v klíčence) | |
| `debug.log` | ladicí záznam | `OPUSFM_DEBUG=0` ho vypne |

**Tlačítko „.." (nadřazená složka)** (Settings → General): buď segment na každém řádku (výchozí), nebo **jeden pruh** podél
celého seznamu, nebo vypnuté. Ikony složek a souborů v seznamech se dají zvlášť skrýt. Obojí se ukládá do `buttons.conf`
v sekci `[ui]` jako `up_mode` (`rows` / `strip` / `off`), `up_width` (šířka tlačítka `..` v px, 16–160, výchozí 36), `icons_dirs` a `icons_files` (`0` = skryté).
Sloupce **Owner** a **Group** (vlastník a skupina souboru, za sloupcem Mode) jsou výchozně skryté; zapnou se v Settings → Listers → Columns
nebo v `[ui]` jako `col_owner` a `col_group` (`1` = zobrazit). Dají se podle nich i řadit.

**Settings** má stránky General (chování, moduly, spodní lišta), Listers (seznamy, startovní složky, sloupce,
náhledy), Look (písma, barvy), Tabs & Window (záložky, *3D buttons* = vystouplá tlačítka na záložkách a u cesty místo plochých, lišta tlačítek, sloupec cest, velikosti oken), Player & YouTube,
Buttons, File types, Disks and media, Services a About. Karty jsou pod sebou a vedle každé je kartička **About**:
k čemu karta je a nápověda ke každé její volbě (tučně název, pod ním co dělá); stejná nápověda se ukáže i po najetí
myší na volbu. Obojí se dá vypnout v General → Behavior (*Descriptions of options*, *Help on hover*). Volba **Settings in a tab** (General → Behavior) otevře Settings místo okna v záložce
listeru: stránky jsou vlevo v seznamu, karty pod sebou a změnu hned vidíš ve druhém listeru. File types jsou
i Buttons jsou přímo v záložce (stránka širší než lister se posouvá do strany); **Open in a window** vedle Close
přesune editor tlačítek do vlastního okna. Lister se záložkou Settings má po dobu jejího zobrazení 70 % šířky; po zavření
(nebo přepnutí na jinou záložku) se šířky listerů vrátí, jak byly. Záložka Settings je jen jedna a po restartu se
neobnoví. Okno Settings i okno Buttons si pamatují velikost, ve které je zavřeš.

**Palety** (Settings → Look → Palette): celý vzhled v pěti barvách jedné z 21 vestavěných palet.
Tvoje barvy se na ni převedou: rozdělí se podle tónu (oranžové spolu, zelené spolu …) a každá skupina dostane jednu
barvu palety, uvnitř skupiny o kousek světlejší nebo tmavší, takže co se lišilo, liší se dál. Přebarví tlačítka všech
bank, sloupec cest, disky a systémové složky, barvy typů souborů, výběr, kurzor, rámeček aktivního listeru, spodní
lištu i zvýrazňovací barvu GTK (zaškrtávátka, přepínače, záložky, modrá tlačítka; jen jejich barvy, velikosti a ploché
tlačítka zůstanou, jak jsou). Text na barevném tlačítku je černý
nebo bílý podle toho, co je lépe čitelné. Barvy se zapíšou do nastavení, takže každou jde potom ručně doladit; tvoje
vlastní barvy se uloží stranou (`palette-original.conf`), jiná paleta se počítá vždy z nich a **My colors** je vrátí
přesně tak, jak byly.

**Písma** (Settings → Look → Fonts): zvlášť pro seznamy souborů a pole cest, tlačítka, záložky a spodní lištu.
Ukládají se do `buttons.conf` v sekci `[ui]` jako `font_list`, `font_buttons`, `font_tabs` a `font_status`
(zápis jako `Noto Sans Bold 11`; prázdné = písmo motivu). Změna se projeví hned, šířky sloupců seznamu se přeměří
vždy při startu.

Staré soubory `*.ini` se při prvním spuštění přejmenují na `*.conf`. Ukládání stavu se dá vypnout
v **Settings → General** (je tam i *Save now*).

Další proměnné: `OPUSFM_AVFS`, `OPUSFM_AVFSD` (archivy), `OPUSFM_DOC` (soubor dokumentace).

**Příkazy v buttons.conf** (`left = shell …`): odpověď na dotaz `{Rs{text}{výchozí}}` se vkládá **doslova**, proto ji v příkazu dej
do apostrofů: `yt-dlp -x '{Rs{URL}{}}'`. Předpona `progress:` spustí příkaz na pozadí a uprostřed okna ukáže malé okno s ukazatelem procent (čte je z výstupu programu, hodí se pro `yt-dlp`, `rsync --info=progress2`, `ffmpeg`...) a tlačítkem Cancel; po chybě ukáže poslední řádky výstupu. Předpona `terminalwait:` (nebo `terminal:`) spustí příkaz v okně terminálu,
aby byl vidět průběh: `left = shell terminalwait: yt-dlp -x '{Rs{URL}{}}'`.

**YouTube** (*YouTube: search, play, download*, `Ctrl+Alt+Y`, funkce tlačítka `youtube`): okno s polem pro hledání (nebo adresa videa, playlistu
či kanálu), seznamem výsledků (název, kanál, délka) a tlačítky **Play** (vestavěný přehrávač nad seznamem nebo vedle něj, dvojklik; jeho černé místo je vidět hned od otevření
okna; vedle seznamu je sloupec s hledáním široký jako řada tlačítek a video dostane zbytek; nad seznamem je video
vysoké přesně podle své šířky (16:9, bez černých pruhů) a zbytek dostane hledání se seznamem; další video ho znovu použije; místo přepíná tlačítko **Player: above / beside**, volba i velikost okna (zvlášť pro obě rozložení) se pamatují v `[ui]` jako `yt_layout = top` nebo `side`, `yt_size_top` a `yt_size_side`, např. `760x800`), **Download audio** (výchozí je **opus**, což je zvuk, který YouTube stejně dává; jiný formát se nastaví v Settings → Player & YouTube → *Audio format*, nebo v `[ui]` souboru
`buttons.conf` jako `yt_audio = mp3`, `m4a`, `flac` …) a **Download video** (mkv). Stahování jde do složky aktivního listeru a ukazuje okno s průběhem (tlustý pruh s procenty uvnitř jako u kopírování,
titulek okna i čip v liště nesou název videa; **Minimize** nebo Esc ho schová do lišty
v hlavním okně, klik na čip ho vrátí); vybrat jich jde víc najednou
(Ctrl / Shift klik). Hledání dělá `yt-dlp` bez API klíče a bez účtu; potřebuješ ho nainstalovaný (v Gentoo USE flag `yt-dlp`,
pro převod zvuku a spojení videa se zvukem i `ffmpeg`).

**Hledání souborů** (*Find files*, `Ctrl+F`, funkce tlačítka `find`): maska jména (`*.jpg; *.png`, víc masek oddělených `;` nebo `,`),
volitelně text uvnitř souborů, složka, ve které se začne, a volby *Subfolders*, *Case sensitive* a *Hidden items*. Hledá se na pozadí
(tlačítko se změní na *Stop*), výsledky se plní do seznamu (nejvýš 5000) a dvojklik ukáže soubor v aktivním listeru.
Výsledky se dají vybírat (Ctrl / Shift klik) a tlačítky pod seznamem (jeden řádek i se *Close*) **zobrazit v listeru, prohlédnout (F3), upravit v editoru (F4), kopírovat nebo přesunout do druhého listeru** a **smazat (do koše)**.
Hledání textu v souborech rozlišuje velká a malá písmena jen u ASCII.

**Práva a vlastník** (*Permissions and owner*, `Alt+Enter`, funkce tlačítka `perms`): políčka čtení / zápis / spuštění pro vlastníka,
skupinu a ostatní, bity set user ID / set group ID / sticky, osmičkový zápis, změna vlastníka a skupiny (potřebuje root) a volba
*Include everything inside folders*. Odkazy se nemění. Platí pro vybrané položky aktivního listeru (ne v archivu).

**Přehrávač (dock):** zda byl zvukový přehrávač zadokovaný na spodní liště, si OpusFM pamatuje i po restartu (`player_docked` v `[ui]` souboru
`buttons.conf`); další přehrávač pak začne tak, jak jsi ho naposled nechal.

**Přehrávač:** ve videu jsou v ovládací liště dvě tlačítka, **Audio track** a **Subtitles**: otevřou seznam stop (jazyk, název, kodek) a kliknutí stopu přepne, titulky jdou vypnout volbou *Off*. V Settings → General je *Video decoding*: výchozí je dekódování na GPU, kde to jde (`hwdec=auto-safe`; když
karta nebo ovladač nestačí, mpv samo přejde na procesor), případně jen procesor. Ukládá se jako `mpv_hwdec` (`auto-safe` / `no`)
v `[ui]` souboru `buttons.conf`; vlastní `hwdec` v `~/.config/mpv/mpv.conf` má přednost. Funkce tlačítka **Play a web address**
(`left = play_url`) se zeptá na adresu a pustí ji v přehrávači (YouTube a další přes `yt-dlp`, který mpv použije samo,
je-li nainstalovaný; v Gentoo USE flag `yt-dlp`).

## Architektura

    GtkDirectoryList (async, monitorovaný)
      → GtkFilterListModel (skryté soubory)
      → GtkSortListModel (složky první + sloupec)
      → GtkFlattenListModel [řádek ".." + seznam]
      → GtkMultiSelection → GtkColumnView

Model je líný, takže seznam zůstane plynulý i u velkých složek. Binárka má jen kód OpusFM (~10 000 řádků
C++); GTK4, libmpv, GtkSourceView a GVfs se berou jako dynamické knihovny.

Zdroje jsou rozdělené podle toho, co jsou (`meson.build` je řadí stejně; každá složka modulu má svůj README):

| Složka | Úloha |
|---|---|
| `src/main.cc` | aplikace: okno, funkce tlačítek, klávesy, Settings, spodní lišta |
| `src/core/` | jádro správce souborů: lister (`filepanel`), jeho záložky (`lister`), kopírování / přesun / mazání (`fileops`), undo, soubory nastavení (`buttoncfg`, `filetypes`, `state`), archivy (`avfs`), servery (`connections`), příkazy tlačítek (`shellcmd`), náhledy, Git, palety, lišta minimalizovaných oken (`taskbar`), hlášení chyb, log, tray |
| `src/ui/` | společné části vzhledu: lišta tlačítek a její editor, editor typů souborů, dialogy, karty Settings |
| `src/tools/` | vestavěné nástroje: editor / prohlížeč textu, obrázky, Markdown, přehrávač (mpv), náhled, Find files, porovnání, kontrolní součty, hromadné přejmenování, práva, kalkulačka, terminál, YouTube, zápisník, diktování |
| `src/modules/` | volitelné záložky, každá zapnutá svým USE flagem: `apps`, `claude`, `github`, `torrent`, `web` (WebKit), `tox` (s vrstvou Toxu v `tox/lib`) |

## Stav a plán

**Hotovo (výběr):** dva listery se záložkami (stejně široké, záložka „+“), vestavěný prohlížeč, editor, obrázky, Markdown,
přehrávač mpv (dock na spodní liště, YouTube adresa, přepínač zvuku a titulků, GPU dekódování), servery přes GVFS,
archivy přes AVFS, hromadné přejmenování, hledání souborů, práva a vlastník, tlačítková lišta
s editorem (druhá funkce na pravém kliku, zalomený roh), sloupec cest a médií (odpojené médium jde znovu připojit),
příkazy s dotazy `{Rs{…}{…}}`, okno s průběhem (`progress:`), stavový řádek nad seznamem se součty a volným místem,
YouTube Viewer s přehrávačem nad seznamem nebo vedle něj, potvrzovací dialogy a okno kopírování s průběhem souboru i celé úlohy
(rychlost, zbývající čas), tlačítko **Close** ve vieweru, editoru a přehrávači, výchozí `buttons.conf` a typy souborů při prvním startu.
Terminál je vždy externí (vestavěný VTE byl odstraněn).
Dále **Dirsize** (`dirsize`: velikosti složek přímo ve sloupci Size, rostou během výpočtu; vybrané složky, jinak všechny; virtuální souborové systémy a jiné disky se přeskakují), **Copy as** / **Move as** (`copy_as`, `move_as`: kopie nebo přesun pod novým jménem
do druhého panelu), **Fit columns** (`columns_fit` / `columns_reset`: sloupce na nejdelší text, nebo výchozí šířky; co se sloupci stane při otevření složky nebo nové záložky, se volí v Settings → Listers → Columns → *When another folder opens in a tab*: přizpůsobí se textům (výchozí), vrátí se na výchozí šířky (`fit_auto=reset`), **moje uložené šířky** (`fit_auto=3`: šířky, které si nastavíš, uložené pravým klikem na záhlaví sloupců → *Save these widths for every folder* nebo tažením, když je tohle zvolené; každé okno se otevře s nimi; drží se v `columns.conf`), nebo zůstanou, jak jsou (`fit_auto=0`); **Fit Columns** udělá každý sloupec přesně tak široký jako jeho obsah (jako dvojklik na okraj sloupce), **Columns: reset** rozloží sloupce na celou šířku; šířky upravené myší zůstanou ve své složce (i po restartu), dokud se v záložce neotevře jiná, a platí pro každou později otevřenou záložku; stejně tak řazení zvolené kliknutím na nadpis sloupce (obojí i po restartu); Fit nikdy nevytlačí sloupce z okna: dlouhé jméno se zkrátí „…“, ať Type, Git … zůstanou vidět), **sloupce pro jednu záložku** (pravý klik na záhlaví sloupců: seznam všech sloupců se zaškrtávátky, změna platí jen pro tuhle záložku; *As in Settings* ji vrátí na Settings → Listers → Columns; záložka si své sloupce drží, dokud ji nezavřeš, i po restartu, a pozdější změna v Settings ji nepřepíše), pamatované
zalamování řádků (`text_wrap`) ve vieweru a editoru. **Adresní řádek** panelu je ve výchozím stavu **pod seznamem**, těsně nad
tlačítky; přepíná se v Settings → Listers (*Address line*), případně v `[ui]` souboru `buttons.conf` řádkem `path_pos=top` nebo `bottom`. **Stavový řádek** (počty souborů, výběr, volné místo) je ve výchozím stavu **pod seznamem, těsně nad adresním řádkem**; nahoru nad seznam ho vrátí Settings → Listers (*Status line*) nebo `status_pos=top`. **Výška tlačítek** lišty (Settings → Tabs & Window → Button bar: −6 … +10 px, 0 = podle tématu; `button_height=`
v `[ui]`): nižší tlačítka nechají víc místa listerům. **Barevný adresní řádek aktivního listeru** (Settings → Listers → Lists → *Coloured address line of the active lister*, `active_bar=1` v `[ui]`, výchozí vypnuto): řádek s cestou aktivního listeru nebo hlavička záložky modulu (Claude, Torrents, Tox …) dostane barvu nadpisů sloupců, takže je hned vidět, který lister je aktivní; po zapnutí se nic neposune. **Rozestup řádků** listeru (Settings → Listers → *Row spacing*: Normal, Compact, Very
compact; `row_spacing=` v `[ui]`): hustší řádky ukážou víc souborů najednou; „..“ segmenty vždy vyplní celou výšku řádku. **Šipky ◀ ▶** u adresního řádku (zpět / vpřed po složkách záložky, také Alt+← / Alt+→) můžou stát vlevo od cesty, vpravo od ní, kolem ní (◀ vlevo, ▶ vpravo), nebo být skryté; nastavuje se to **pro každý lister zvlášť** v Settings → General (*History arrows, left / right lister*), případně `nav_left=` / `nav_right=` (`left`, `right`, `around`, `hidden`) v `[ui]`. Změřené velikosti složek
se pamatují (společně pro všechny záložky), dokud se složka nezmění.

**Nápady, které přijdou na řadu:**
- Procházení YouTube (vyhledávání, kanál, playlist) jako virtuální seznam v listeru: Enter přehraje, klávesa stáhne.
- Fronta úloh s průběhem (kopírování a mazání vedle sebe, pozastavit / zrušit) a volitelné kopírování přes `rsync`.
- Dialogy: barvy tlačítek podle akce (jako v liště), v „File exists“ starý a nový soubor vedle sebe (velikost, datum);
  okno průběhu až po 300 ms, aby krátké úlohy neblikaly.
- Záložky složek a synchronizace složek, vrácení poslední operace (undo).
- **Check Fit** (jako v Directory Opus na Amize): spočítá, jestli se vybrané soubory vejdou do cíle v druhém listeru
  (volné místo cílového disku), dřív než začne kopírování.
- Torrenty z více strojů najednou: seznam serverů Transmission v Settings → Services (jako Connections), každá záložka
  Torrents patří jednomu (`@torrents/raspi` …).
- Přetahování záložek bez Ctrl a textové soubory ve výchozím nastavení ve vestavěném prohlížeči.

**Známé a otevřené:**
- AV1 se dekóduje programově, pokud ho grafická karta hardwarově neumí (H.264 a HEVC jdou přes GPU).
- Změny jsou psané bez možnosti kompilace v prostředí, kde vznikají; ověřují se při `emerge`, takže se čas od času objeví
  překlep, který se opraví v další verzi.

## Řešení potíží

- **Server se nepřipojí / soubory nejsou vidět:** zkontroluj `gnome-base/gvfs[fuse]` a zkus
  `gio mount sftp://uzivatel@server/`.
- **Archiv nejde otevřít:** potřebuješ `sys-fs/avfs` a přístup k `/dev/fuse`.
- **WebP obrázky se neotevřou:** chybí loader pro gdk-pixbuf (`gui-libs/gdk-pixbuf-loader-webp`) a po jeho instalaci restart programu.
- **Video se otevírá v externím mpv:** OpusFM je bez USE `mpv` nebo chybí `media-video/mpv[libmpv]`.
- **Zvýrazňování syntaxe chybí:** chybí USE `sourceview` nebo `gui-libs/gtksourceview:5`.
- **Uvítání a co je nového:** první spuštění otevře uvítací okno (poděkování, pomoc, odkazy); po každé aktualizaci
  jednou ukáže, co je v té verzi nového (`welcome.conf` si pamatuje verzi a jazyk EN / CZ); starší verze rozbalí
  *Earlier versions*. Kdykoli znovu:
  Settings → About → *Welcome and what's new…* nebo funkce `welcome`.
- **Něco nefunguje, nebo OpusFM spadl:** **Report a problem** (funkce `report`, tlačítko v Settings → About; po
  pádu ho OpusFM nabídne sám při dalším spuštění). Napiš nebo nadiktuj, co jsi dělal; s hlášením odejde verze,
  konec záznamu a obrázek okna OpusFM (jen okna) vývojáři na opusfm.works, kde dostane číslo (#42), které pak
  popis verze uvede, až bude chyba opravená. Dialog ukáže všechno, co odejde; bez tlačítka Send se nic neodešle.
  Bez připojení hlášení počká a odejde při dalším spuštění. Formát: [docs/report-api.md](docs/report-api.md).
  Nic z hlášení není veřejné. Hlášení čte **Claude** (Claude Opus), AI model od společnosti Anthropic: třídí
  duplikáty, najde příčinu v kódu a napíše opravu. **Miroslav Klika**, autor OpusFM, rozhoduje, co se opraví
  nejdřív, a každou opravu před vydáním důkladně vyzkouší. Krok za krokem: [návod](docs/MANUAL.md#reporting-a-problem).
- **Záznam:** `~/.config/opusfm/debug.log` (předchozí spuštění: `debug.1.log`) zaznamenává, co program dělá,
  se skutečným časem, varováními GTK a po pádu i s místem v kódu, kde se to stalo.
- **GIF obrázky se neukazují:** gdk-pixbuf bez načítání GIF (`x11-libs/gdk-pixbuf[gif]`; USE flag `gif`
  OpusFM ho vyžaduje).

## Autoři

Program navrhl, vede a testuje **Klika Miroslav**: rozhoduje, co se postaví, jak se to má chovat,
a každou verzi zkouší na skutečném systému (Gentoo, Hyprland).
Kód napsal **Claude** (AI od Anthropicu) podle jeho zadání.

---

*OpusFM je nezávislý projekt a nevychází z kódu Directory Opus.*
