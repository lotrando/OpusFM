project('OpusFM', 'cpp',
  version : '0.8.281',
  license : 'GPL-2.0-or-later',
  default_options : ['cpp_std=c++17', 'warning_level=2', 'b_lto=true'])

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
giounix = dependency('gio-unix-2.0')   # the desktop files of the applications (Apps tab, "Open with")
threads = dependency('threads')
# Embedded mpv player (optional): libmpv render API in a GtkGLArea.
libmpv = dependency('mpv', required : get_option('mpv'))
if libmpv.found()
  add_project_arguments('-DHAVE_LIBMPV=1', language : 'cpp')
  add_project_arguments('-DOPUSFM_LIBMPV_VERSION="' + libmpv.version() + '"', language : 'cpp')
endif
# Passwords of saved servers in the system keyring (optional).
# Edit Tags: the tags and covers of music files (optional)
taglib = dependency('taglib', version : '>=2.0', required : get_option('taglib'))
zlib = dependency('zlib', required : false)
if taglib.found()
  add_project_arguments('-DHAVE_TAGLIB=1', language : 'cpp')
  add_project_arguments('-DOPUSFM_TAGLIB_VERSION="' + taglib.version() + '"', language : 'cpp')
endif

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

# Tox chat in lister tabs (optional): the Tox layer of toxchat-gtk (src/modules/tox/lib/) + toxcore, calls through PipeWire.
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
  tox_src = ['src/modules/tox/lib/core.cpp', 'src/modules/tox/lib/audio.cpp', 'src/modules/tox/lib/linkparse.cpp', 'src/modules/tox/lib/linkfetch.cpp']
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

# A local AI model (Ollama) in a lister tab (optional): its HTTP API (libsoup) with JSON lines (json-glib).
soup_o = dependency('libsoup-3.0', required : get_option('ollama'))
jsonglib_o = dependency('json-glib-1.0', version : '>=1.6', required : get_option('ollama'))
if soup_o.found() and jsonglib_o.found()
  add_project_arguments('-DHAVE_OLLAMA=1', language : 'cpp')
endif

webkit = dependency('webkitgtk-6.0', required : get_option('webkit'))
soup_w = dependency('libsoup-3.0', required : get_option('webkit'))     # downloads of the ad blocking lists
if webkit.found() and soup_w.found()
  add_project_arguments('-DHAVE_WEBKIT=1', language : 'cpp')
  add_project_arguments('-DOPUSFM_WEBKIT_VERSION="' + webkit.version() + '"', language : 'cpp')
endif

# Sharing a folder over the web (optional): a small HTTP server in OpusFM (libsoup); the QR code of the address if
# libqrencode is there (it is for Tox anyway)
soup_s = dependency('libsoup-3.0', required : get_option('share'))
qrencode_s = dependency('libqrencode', required : false)
if soup_s.found()
  add_project_arguments('-DHAVE_SHARE=1', language : 'cpp')
  if qrencode_s.found()
    add_project_arguments('-DHAVE_QRENCODE=1', language : 'cpp')
  endif
endif

# The terminal as a tab of a lister (optional)
vte = dependency('vte-2.91-gtk4', version : '>=0.76', required : get_option('vte'))
if vte.found()
  add_project_arguments('-DHAVE_VTE=1', language : 'cpp')
  add_project_arguments('-DOPUSFM_VTE_VERSION="' + vte.version() + '"', language : 'cpp')
endif

executable('opusfm',
  ['src/main.cc',
   # src/core/: the file manager itself
   'src/core/askpass.cc', 'src/core/avfs.cc', 'src/core/buttoncfg.cc', 'src/core/connections.cc', 'src/core/debuglog.cc',
   'src/core/fileops.cc', 'src/core/filepanel.cc', 'src/core/filetypes.cc', 'src/core/gitops.cc',
   'src/core/lister.cc', 'src/core/mpris.cc', 'src/core/palette.cc', 'src/core/report.cc', 'src/core/shellcmd.cc',
   'src/core/state.cc', 'src/core/taskbar.cc', 'src/core/thumbs.cc', 'src/core/tray.cc', 'src/core/undo.cc',
   'src/core/version.cc',
   # src/ui/: shared parts of the look
   'src/ui/buttonbar.cc', 'src/ui/colorpick.cc', 'src/ui/buttoned.cc', 'src/ui/cmdpalette.cc', 'src/ui/ftedit.cc', 'src/ui/welcome.cc',
   # src/tools/: built-in tools
   'src/tools/audiocd.cc', 'src/tools/audioinfo.cc', 'src/tools/batchrename.cc', 'src/tools/calc.cc', 'src/tools/checksum.cc', 'src/tools/diffview.cc',
   'src/tools/dircompare.cc', 'src/tools/dirsize.cc', 'src/tools/findfiles.cc', 'src/tools/imageview.cc',
   'src/tools/mdview.cc', 'src/tools/mpvview.cc', 'src/tools/notes.cc', 'src/tools/perms.cc', 'src/tools/playercolors.cc', 'src/tools/preview.cc',
   'src/tools/syntaxtheme.cc', 'src/tools/tagedit.cc', 'src/tools/termwin.cc', 'src/tools/textedit.cc', 'src/tools/voice.cc', 'src/tools/listen.cc', 'src/tools/speech.cc', 'src/tools/sshwin.cc',
   'src/tools/webshare.cc', 'src/tools/writeimage.cc', 'src/tools/ytview.cc',
   # src/modules/: the optional tabs (each switched by its USE flag)
   'src/modules/apps/appspane.cc', 'src/modules/claude/claudepane.cc', 'src/modules/github/githubpane.cc',
   'src/modules/ollama/ollamapane.cc', 'src/modules/ollama/agenttools.cc', 'src/modules/terminal/termpane.cc', 'src/modules/torrent/torrentpane.cc', 'src/modules/tox/toxpane.cc', 'src/modules/web/webview.cc'
  ] + tox_src,
  dependencies : [gtk4, giounix, threads, sourceview, libmpv, libsecret, taglib, zlib, dl, toxcore, pipewire, soup, qrencode, soup_t, jsonglib, soup_g, jsonglib_g, jsonglib_c, soup_o, jsonglib_o, webkit, soup_w, vte, soup_s, qrencode_s],
  # the sources: src/core (the file manager itself), src/ui (shared parts of the look), src/tools (built-in tools),
  # src/modules/* (the optional tabs: apps, claude, github, ollama, torrent, web, tox); headers are included by their name
  include_directories : include_directories('src', 'src/core', 'src/ui', 'src/tools', 'src/modules/apps',
                                            'src/modules/claude', 'src/modules/github', 'src/modules/ollama', 'src/modules/torrent',
                                            'src/modules/web', 'src/modules/tox', 'src/modules/terminal'),
  link_args : ['-rdynamic'],          # the names of the functions in the backtrace of a crash (debug.log)
  install : true)

# Launcher + icon. The desktop file is named after the GApplication id
# (org.example.OpusFM) so that Wayland compositors match window and launcher.
datadir = get_option('datadir')
install_data('data/org.example.OpusFM.desktop', install_dir : datadir / 'applications')
install_data('data/opusfm-root', install_dir : get_option('bindir'), install_mode : 'rwxr-xr-x')
install_data('data/opusfm-askpass', install_dir : get_option('bindir'), install_mode : 'rwxr-xr-x')
install_data('data/org.example.OpusFM.root.desktop', install_dir : datadir / 'applications')
install_data('data/org.example.OpusFM.magnet.desktop', install_dir : datadir / 'applications')   # magnet links → Transmission
install_data('data/org.example.OpusFM.viewer.desktop', install_dir : datadir / 'applications')   # pictures: opusfm --view (the system's image viewer)
install_data('README.md', 'README.cs.md', 'docs/MANUAL.md', 'docs/CONFIG.md', install_dir : datadir / 'opusfm')
# OpusFM's own symbolic icons (Tabler Icons, MIT; the strokes turned into filled shapes).
install_subdir('data/icons', install_dir : datadir / 'opusfm')
install_subdir('data/styles', install_dir : datadir / 'opusfm')   # One Dark for the code views
install_data('data/opusfm.svg', install_dir : datadir / 'icons' / 'hicolor' / 'scalable' / 'apps')
# icon, name and text for software installers (GNOME Software, KDE Discover …)
install_data('data/org.example.OpusFM.metainfo.xml', install_dir : datadir / 'metainfo')

desktop_validate = find_program('desktop-file-validate', required : false)
if desktop_validate.found()
  test('desktop-file', desktop_validate, args : [files('data/org.example.OpusFM.desktop')])
  test('desktop-file-root', desktop_validate, args : [files('data/org.example.OpusFM.root.desktop')])
  test('desktop-file-magnet', desktop_validate, args : [files('data/org.example.OpusFM.magnet.desktop')])
  test('desktop-file-viewer', desktop_validate, args : [files('data/org.example.OpusFM.viewer.desktop')])
endif
