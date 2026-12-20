# Web views (WebKitGTK)

HTML pages shown live (the preview, the HTML viewer, the browser tab, YouTube), ad blocking with content filter lists, the recovery of a crashed or hung web process.

| | |
|---|---|
| Files | webview.cc / .hh |
| Meson option / USE flag | `webkit` (WebKitGTK 6, libsoup 3) |
| Tab key (`pk`) | `@web` (a web tab) |

## How a module plugs into OpusFM

A module is a special tab of a lister: `FilePanel::open_chat(pk)` asks `FilePanel::chat_factory_` (set in
`src/main.cc`) for its widget; the factory recognises the module by the prefix of `pk`. The widget fills the tab
instead of the list of files; `FilePanel::close_chat()` gives the tab its folder back. A module that has a head
makes it as high as the lister's path line (`FilePanel::path_row_height()`) and places it like the lister's rows
(`FilePanel::path_at_bottom_`, `status_at_bottom_`), so a module looks like a lister. A strip under the head in the
colour of the column titles (what runs, categories …) is made as high as those titles by
`FilePanel::size_like_column_titles(strip)`. `open_module()` in `main.cc`
keeps one tab per module (Settings → General → Modules).

Optional modules build without their libraries: the code is inside `#ifdef HAVE_…` with small stubs, and
`meson.build` defines `HAVE_…` only when the libraries are found (`meson setup -D<option>=disabled` to leave it out).
