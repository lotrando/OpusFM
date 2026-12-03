project('OpusFM', 'cpp',
  version : '0.8.224',
  license : 'GPL-2.0-or-later',
  default_options : ['cpp_std=c++17', 'warning_level=2'])

# gdk-pixbuf animations and a few GTK calls are deprecated but work; they are not worth a page of warnings
add_project_arguments('-Wno-deprecated-declarations', language : 'cpp')

add_project_arguments('-DOPUSFM_VERSION="' + meson.project_version() + '"', language : 'cpp')
# The documentation (README.md) is installed here and shown by the Documentation button.
# The source tree: a build run straight from builddir takes the newest icons from data/icons (not the installed ones).
# Only in a developer's build (buildtype debug): packages (Gentoo, Arch: buildtype plain) keep no path of the sources.
if get_option('buildtype').startswith('debug')
  add_project_arguments('-DOPUSFM_SRCDIR="' + meson.current_source_dir() + '"', language : 'cpp')
endif
add_project_arguments('-DOPUSFM_DOCDIR="' + (get_option('prefix') / get_option('datadir') / 'opusfm') + '"', language : 'cpp')

gtk4 = dependency('gtk4', version : '>=4.12')
threads = dependency('threads')
# Embedded mpv player (optional): libmpv render API in a GtkGLArea.
libmpv = dependency('mpv', required : get_option('mpv'))
if libmpv.found()
  add_project_arguments('-DHAVE_LIBMPV=1', language : 'cpp')
  add_project_arguments('-DOPUSFM_LIBMPV_VERSION="' + libmpv.version() + '"', language : 'cpp')
endif
# Passwords of saved servers in the system keyring (optional).
libsecret = dependency('libsecret-1', required : get_option('libsecret'))
if libsecret.found()
  add_project_arguments('-DHAVE_LIBSECRET=1', language : 'cpp')
  add_project_arguments('-DOPUSFM_LIBSECRET_VERSION="' + libsecret.version() + '"', language : 'cpp')
endif
dl = meson.get_compiler('cpp').find_library('dl', required : false)

# Syntax highlighting in the built-in viewer / editor (optional).
sourceview = dependency('gtksourceview-5', required : get_option('sourceview'))
if sourceview.found()
  add_project_arguments('-DHAVE_GTKSOURCEVIEW=1', language : 'cpp')
  add_project_arguments('-DOPUSFM_SOURCEVIEW_VERSION="' + sourceview.version() + '"', language : 'cpp')
endif

# Tox chat in lister tabs (optional): the Tox layer of toxchat-gtk (src/tox/) + toxcore, calls through PipeWire.
toxcore = dependency('toxcore', required : get_option('tox'))
pipewire = dependency('libpipewire-0.3', version : '>=0.3.50', required : get_option('tox'))
soup = dependency('libsoup-3.0', required : get_option('tox'))     # previews of links in the chat
qrencode = dependency('libqrencode', required : get_option('tox'))   # the QR code of the own Tox ID
tox_src = []
if toxcore.found() and pipewire.found() and soup.found() and qrencode.found()
  add_project_arguments('-DHAVE_TOX=1', language : 'cpp')
  add_project_arguments('-DOPUSFM_TOXCORE_VERSION="' + toxcore.version() + '"', language : 'cpp')
  add_project_arguments('-DOPUSFM_PIPEWIRE_VERSION="' + pipewire.version() + '"', language : 'cpp')
  add_project_arguments('-DOPUSFM_QRENCODE_VERSION="' + qrencode.version() + '"', language : 'cpp')
  tox_src = ['src/tox/core.cpp', 'src/tox/audio.cpp', 'src/tox/linkparse.cpp', 'src/tox/linkfetch.cpp']
endif

# Torrents of a Transmission daemon in a lister tab (optional): its RPC over HTTP (libsoup) with JSON (json-glib).
soup_t = dependency('libsoup-3.0', required : get_option('torrent'))
jsonglib = dependency('json-glib-1.0', version : '>=1.6', required : get_option('torrent'))
if soup_t.found() and jsonglib.found()
  add_project_arguments('-DHAVE_TORRENT=1', language : 'cpp')
  add_project_arguments('-DOPUSFM_LIBSOUP_VERSION="' + soup_t.version() + '"', language : 'cpp')
  add_project_arguments('-DOPUSFM_JSONGLIB_VERSION="' + jsonglib.version() + '"', language : 'cpp')
endif

# Your GitHub repositories in a lister tab (optional): the GitHub REST API (libsoup, json-glib); clones with git.
soup_g = dependency('libsoup-3.0', required : get_option('github'))
jsonglib_g = dependency('json-glib-1.0', version : '>=1.6', required : get_option('github'))
if soup_g.found() and jsonglib_g.found()
  add_project_arguments('-DHAVE_GITHUB=1', language : 'cpp')
endif

# Claude (Claude Code) in a lister tab (optional): the claude program speaks JSON lines (json-glib).
jsonglib_c = dependency('json-glib-1.0', version : '>=1.6', required : get_option('claude'))
if jsonglib_c.found()
  add_project_arguments('-DHAVE_CLAUDE=1', language : 'cpp')
endif

webkit = dependency('webkitgtk-6.0', required : get_option('webkit'))
soup_w = dependency('libsoup-3.0', required : get_option('webkit'))     # downloads of the ad blocking lists
if webkit.found() and soup_w.found()
  add_project_arguments('-DHAVE_WEBKIT=1', language : 'cpp')
  add_project_arguments('-DOPUSFM_WEBKIT_VERSION="' + webkit.version() + '"', language : 'cpp')
endif

executable('opusfm',
  ['src/main.cc', 'src/filepanel.cc', 'src/buttonbar.cc', 'src/fileops.cc', 'src/avfs.cc', 'src/lister.cc', 'src/shellcmd.cc', 'src/state.cc', 'src/buttoncfg.cc', 'src/buttoned.cc', 'src/filetypes.cc', 'src/ftedit.cc', 'src/textedit.cc', 'src/imageview.cc', 'src/mpvview.cc', 'src/termwin.cc', 'src/preview.cc', 'src/batchrename.cc','src/perms.cc','src/ytview.cc','src/dirsize.cc','src/findfiles.cc','src/connections.cc','src/mdview.cc','src/tray.cc','src/version.cc','src/mpris.cc','src/checksum.cc','src/toxpane.cc','src/dircompare.cc','src/diffview.cc','src/thumbs.cc','src/appspane.cc','src/syntaxtheme.cc','src/torrentpane.cc','src/githubpane.cc','src/gitops.cc','src/webview.cc','src/undo.cc','src/claudepane.cc','src/debuglog.cc','src/report.cc','src/voice.cc','src/calc.cc','src/taskbar.cc','src/notes.cc','src/palette.cc'] + tox_src,
  dependencies : [gtk4, threads, sourceview, libmpv, libsecret, dl, toxcore, pipewire, soup, qrencode, soup_t, jsonglib, soup_g, jsonglib_g, jsonglib_c, webkit, soup_w],
  link_args : ['-rdynamic'],          # the names of the functions in the backtrace of a crash (debug.log)
  install : true)

# Launcher + icon. The desktop file is named after the GApplication id
# (org.example.OpusFM) so that Wayland compositors match window and launcher.
datadir = get_option('datadir')
install_data('data/org.example.OpusFM.desktop', install_dir : datadir / 'applications')
install_data('data/opusfm-root', install_dir : get_option('bindir'), install_mode : 'rwxr-xr-x')
install_data('data/opusfm-askpass', install_dir : get_option('bindir'), install_mode : 'rwxr-xr-x')
install_data('data/opusfm-root.desktop', install_dir : datadir / 'applications')
install_data('data/opusfm-magnet.desktop', install_dir : datadir / 'applications')   # magnet links → Transmission
install_data('README.md', 'README.cs.md', 'docs/CONFIG.md', install_dir : datadir / 'opusfm')
# Icons of the Tox chat (Tabler Icons, MIT; outlines from tools/gen_icons.py of toxchat-gtk), as symbolic icons.
install_subdir('data/icons', install_dir : datadir / 'opusfm')
install_subdir('data/styles', install_dir : datadir / 'opusfm')   # One Dark for the code views
install_data('data/opusfm.svg', install_dir : datadir / 'icons' / 'hicolor' / 'scalable' / 'apps')

desktop_validate = find_program('desktop-file-validate', required : false)
if desktop_validate.found()
  test('desktop-file', desktop_validate, args : [files('data/org.example.OpusFM.desktop')])
  test('desktop-file-root', desktop_validate, args : [files('data/opusfm-root.desktop')])
  test('desktop-file-magnet', desktop_validate, args : [files('data/opusfm-magnet.desktop')])
endif
