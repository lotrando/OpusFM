# OpusFM – seznam videí

Jedno video = jedna funkce (10–30 s) + titulek (cs + en) + krátký text (3–5 vět) do manuálu na webu.
Natáčí se na čisté ploše s ukázkovými soubory, skript předvádí sám, nahrává se v OBS.
Škrtni (~~takto~~ nebo smaž řádek), co nechceš; pořadí se dá přeházet.
V závorce: funkce tlačítek / klávesy, které video ukazuje.

Soubory: ~/Videa/OpusFM/NN-nazev.mp4 + NN-nazev.md (text cs + en); natáčí ~/Videa/OpusFM/skripty/natoc.py NN.
Natočeno (s titulky): 01–35, 37, 39–52, 54, 56–63, 65–72, 74, 75 (přetočeno 2026-12-19: 59, 62, 66; odloženo 38; čekají 36, 64; GitHub 53 a 55 se netočí, jen text u 54).

## A. Úvod
1. Trailer – OpusFM za minutu (výběr toho nejlepšího)
2. První pohled – dva panely, tlačítka, záložky, stavový řádek

## B. Pohyb po složkách
3. Klávesnice – šipky, Enter, Backspace, skok na jméno psaním písmen
4. Myš – dvojklik, tlačítka cesty, kolečko
5. Nadřazená složka (up, up_other; Alt+↑)
6. Jdi do složky a úprava cesty (goto, enter_path; Ctrl+L)
7. Zpět / vpřed a nedávné složky (Alt+← / →, klávesa pod Esc)
8. Zrcadlo – druhý panel otevře tuto složku a naopak (mirror, mirror_back)
9. Prohodit panely (swap)
10. Skryté soubory a obnovení (hidden, reload; Ctrl+H)

## C. Záložky a panely
11. Záložky – nová, zavřít, další / předchozí (tab_*; Ctrl+T, Ctrl+W, Ctrl+PgUp/PgDn)
12. Přepnutí panelu (switch_lister; Tab)
13. Kopie panelu se všemi záložkami (lister_copy, lister_copy_back; Ctrl+Shift+D)
14. Sloupce – podle nejdelšího textu / výchozí šířky (columns_fit, columns_reset)
15. Seznam / mřížka náhledů, velikost Ctrl + kolečko (view_grid)
16. Tlačítka cesty – jména na disku / vlastní popisky (path_names)
17. Náhled (preview; Alt+P)
18. Banky tlačítek (bank_next, bank_prev)

## D. Výběr
19. Označování – mezera, Insert, myš, Esc
20. Vybrat vše / nic / obrátit, i v druhém panelu (select_*)

## E. Práce se soubory
21. Kopírovat a přesunout (copy, move; F5, F6)
22. Kopírovat / přesunout zpět – z druhého panelu sem (copy_back, move_back)
23. Kopírovat / přesunout s novým jménem (copy_as, move_as)
24. Do koše, smazat, vysypat koš (trash, delete, empty_trash; Delete, F8)
25. Vrátit zpět (undo; Ctrl+Z)
26. Nová složka a nový soubor (mkdir, new_file, new_file_edit; F7)
27. Symbolický odkaz (symlink)
28. Práva a vlastník (perms; Alt+Enter)

## F. Přejmenování
29. Přejmenovat jeden soubor, Tab jméno → přípona → vše (rename; F2)
30. Několik souborů po sobě, Enter = další (F2)
31. Tlačítka písmen – abc / ABC / Abc, a_b, _ ↔ -, Clean, ↺
    31b. Tab a Clean – tlačítka jen na označenou část (jméno / přípona / vše)
32. Hromadně podle vzoru (batch_rename; Shift+F6)

## G. Archivy, servery, disky
33. Archivy – vstoupit jako do složky, kopírovat ven i dovnitř
34. Připojení k serveru – SFTP, FTP, SMB, WebDAV (connect, connections; Ctrl+Shift+K)
35. SSH okno (ssh)
36. Disky a USB flešky
37. Zápis obrazu na flešku / CD / DVD (write_image)
38. Audio CD – názvy z MusicBrainz, převod do FLAC / MP3

## H. Prohlížení a přehrávání
39. Prohlížeč a editor textu (view, edit; F3, F4)
40. Markdown a HTML (markdown, html)
41. Obrázky – 1:1, zoom, kolečko (image)
42. Přehrávač – hudba, ovládání klávesami, ukotvení (play, player_stop; Ctrl+Space, Ctrl+U …)
43. Video v okně přehrávače (play)
44. YouTube – hledat, přehrát, stáhnout (youtube, play_url; Ctrl+Alt+Y)

## I. Hledání a porovnání
45. Najít soubory – jméno, text uvnitř (find; Ctrl+F)
46. Porovnat složky (compare)
47. Rozdíly dvou textů (diff)
48. Kontrolní součty (checksum)
49. Velikosti složek (dirsize)
50. Verze a komentář souboru (version, comment)

## J. Moduly (záložky, které nejsou složky)
51. Aplikace (apps)
52. Torrenty (torrents)
54. Git tlačítka – pull, push, commit, log, status, diff (git_*)
56. Claude – asistent ve složce (claude)
57. Tox – chat, soubory, hovory (tox)
58. Web (web, web_clear)
59. Terminál v záložce

## K. Nástroje
60. Terminál a terminál jako root (terminal, terminal_root; Ctrl+Shift+T)
61. Příkazový řádek a skripty (cmdline, shell, script, script_sudo; Ctrl+Shift+C)
62. Kalkulačka (calculator)
63. Poznámky (notes; Ctrl+Alt+N)
64. OpusFM jako root (as_root)

## L. Tlačítka a nastavení
65. Jak funguje tlačítko (levé / pravé / prostřední)
66. Editor tlačítek – nové tlačítko s vlastním příkazem
67. Nastavení – Obecné a Panely
68. Nastavení – Vzhled, palety barev
69. Nastavení – Záložky a okno
70. Nastavení – Typy souborů
71. Nastavení – Služby (Claude, GitHub, torrenty, řeč)
72. Klávesové zkratky a dokumentace (shortcuts, documentation; Ctrl+?, F1)
74. Uvítání a novinky (welcome; Nastavení → About)
75. Sdílení složky přes web (share_web: okno, QR kód, proužek, stránka)
76. Příkazová paleta (Ctrl+Shift+P: psaní zúží seznam, tlačítka v barvách lišty, klávesy, Enter spustí; vypnutí tlačítek v Nastavení)

## M. Když se něco pokazí
73. Nahlásit problém – napsat nebo nadiktovat (report)
