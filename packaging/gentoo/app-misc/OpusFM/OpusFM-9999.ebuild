# Copyright 2026 Klika Miroslav
# The live ebuild: always the newest commit of github.com/lotrando/OpusFM (emerge =app-misc/OpusFM-9999)
# Distributed under the terms of the GNU General Public License v2

EAPI=8

inherit git-r3 meson xdg

DESCRIPTION="Modern GTK dual-panel file manager inspired by Directory Opus"
HOMEPAGE="https://github.com/lotrando/OpusFM"
EGIT_REPO_URI="https://github.com/lotrando/OpusFM.git"

LICENSE="GPL-2+"
SLOT="0"
KEYWORDS=""
IUSE="+avfs avif cdda cdr claude dseg +fonts +gif +github heif jpegxl +keyring +lto +mpv ollama +share +sourceview +svg +taglib +torrent tox +vte webkit +webp whisper +yt-dlp"

RDEPEND="
	>=gui-libs/gtk-4.12:4
	avfs? ( sys-fs/avfs )
	gif? ( x11-libs/gdk-pixbuf[gif] )
	avif? ( media-libs/libavif[gdk-pixbuf] )
	heif? ( media-libs/libheif[gdk-pixbuf] )
	jpegxl? ( media-libs/libjxl[gdk-pixbuf] )
	keyring? ( app-crypt/libsecret )
	mpv? ( media-video/mpv[libmpv(-)] )
	share? ( net-libs/libsoup:3.0 )
	sourceview? ( gui-libs/gtksourceview:5 )
	svg? ( gnome-base/librsvg )
	taglib? ( >=media-libs/taglib-2:= )
	tox? (
		net-libs/tox[av]
		>=media-video/pipewire-0.3.50
		net-libs/libsoup:3.0
		media-gfx/qrencode
	)
	claude? ( >=dev-libs/json-glib-1.6 )
	ollama? (
		net-libs/libsoup:3.0
		>=dev-libs/json-glib-1.6
	)
	github? (
		net-libs/libsoup:3.0
		>=dev-libs/json-glib-1.6
		dev-vcs/git
	)
	torrent? (
		net-libs/libsoup:3.0
		>=dev-libs/json-glib-1.6
	)
	vte? ( gui-libs/vte:2.91-gtk4 )
	webkit? (
		net-libs/webkit-gtk:6[gstreamer]
		net-libs/libsoup:3.0
		media-libs/gst-plugins-good
	)
	webp? ( gui-libs/gdk-pixbuf-loader-webp )
	yt-dlp? ( net-misc/yt-dlp )
"
DEPEND="${RDEPEND}"
# emoji in Tox chats and in web pages; the digital font of the calculator; dictation (run time only; dseg and
# whisper-cpp are in GURU; the speech model is downloaded in Settings → Services → Speech)
RDEPEND+="
	cdda? (
		gnome-base/gvfs[cdda]
		media-video/ffmpeg
		net-misc/curl
		|| ( dev-libs/libcdio-paranoia media-sound/cdparanoia )
	)
	cdr? ( dev-libs/libisoburn )
	tox? ( media-fonts/noto-emoji )
	webkit? ( media-fonts/noto-emoji )
	dseg? ( media-fonts/dseg )
	fonts? (
		media-fonts/roboto
		media-fonts/jetbrains-mono
	)
	whisper? (
		app-accessibility/whisper-cpp
		media-video/pipewire
		net-misc/curl
	)
"
BDEPEND="virtual/pkgconfig"

src_configure() {
	local emesonargs=( $(meson_feature keyring libsecret) $(meson_feature mpv) $(meson_feature share) $(meson_feature sourceview) $(meson_feature taglib) $(meson_feature tox) $(meson_feature torrent) $(meson_feature github) $(meson_feature claude) $(meson_feature ollama) $(meson_feature webkit) $(meson_feature vte) $(meson_use lto b_lto) )
	meson_src_configure
}

pkg_postinst() {
	xdg_pkg_postinst
}
