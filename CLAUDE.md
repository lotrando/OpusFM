# OpusFM – instructions for Claude

## Who you work with
- The author is **Miroslav Klika** (GitHub `lotrando`, his computer "Woody", Gentoo Linux, Hyprland / Wayland).
- **Always answer in Czech.** He does not speak English well. Code, comments, UI texts and README.md stay in English;
  README.cs.md is the Czech one.
- He does not program and does not read code: he gives tasks and tests the builds. Explain results in plain words,
  not in code.

## How he wants the work done
- Do **only what he asked**, point by point. Do not touch parts he did not mention (e.g. the look of the player).
  When something is unclear, **ask** instead of guessing.
- Several tasks and fixes **in one batch**, not piece by piece: repeated small fixes cost him time and tokens.
- **Never hand over a broken version.** Build and check before saying it is done.
- A new version (release) only when there are **5 or more changes**, when he says "vydej" / "build", or when you
  need him to test something.
- New dependencies are always **optional** (a meson feature + a USE flag in the ebuild).

## Build
```
meson setup builddir        # once (or: meson setup --reconfigure builddir)
ninja -C builddir           # build; fix every error and warning you caused
./builddir/opusfm           # run
```
Meson options (all features, default auto): sourceview, mpv, libsecret, tox, torrent, webkit, github.

## Release
1. Raise the version in `meson.build` (`version : '0.8.x'`).
2. Update README.md **and** README.cs.md when a function is new or changed.
3. Gentoo: copy the last ebuild to the new version in his overlay
   (`/var/db/repos/local/app-misc/OpusFM/`), adapt dependencies / USE flags if they changed,
   run `ebuild OpusFM-<ver>.ebuild manifest`. The template is `packaging/gentoo/app-misc/OpusFM/OpusFM-9999.ebuild`.
4. Commit with a short message (he uses git; ask before pushing).

## Code
- C++17, GTK 4, one binary `opusfm`. Sources in `src/`, data (desktop files, icons, helper scripts) in `data/`.
- Main parts: `main.cc` (window, functions, Settings), `filepanel.*` (a lister tab), `lister.*` (tabs),
  `buttonbar.*` / `buttoncfg.*` / `buttoned.cc` (button banks, buttons.conf, the editor), `fileops.*` (copy, move,
  delete, dialogs), `undo.*`, `shellcmd.*` (commands of buttons, `{F}` `{Rs{…}}` placeholders),
  `webview.*` (WebKitGTK), `torrentpane.*`, `githubpane.*`, `gitops.*`, `toxpane.*`, `termwin.*` (outside terminal).
- Pitfall: inside `G_CALLBACK(+[](…) { … })` no comma may stand outside parentheses (the macro would split it).
- UI texts are English; the user's own settings live in `~/.config/opusfm/` (buttons.conf, filetypes.conf).
- Optional parts compile without their library (`#ifdef HAVE_…` with stubs).

## Ideas waiting (do only when he asks)
- Position of the ◀ ▶ arrows by the path (left / right / around / hidden) as a setting.
- Emoji in the Tox chat (sending, showing, a picker).
- opusfm.works into README, About and the ebuild HOMEPAGE.
- Gentoo overlay `lotrando` on GitHub (tags, SRC_URI from GitHub archives).
- Check Fit, bookmarks, several Transmission servers, OpusFM-cli.
