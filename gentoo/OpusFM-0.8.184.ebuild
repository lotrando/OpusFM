# Copyright 2026 Gentoo Authors
# Distributed under the terms of the GNU General Public License v2

EAPI=8

inherit meson xdg

DESCRIPTION="Modern GTK dual-panel file manager inspired by Directory Opus"
HOMEPAGE="https://github.com/lotrando/OpusFM"
# Lokální zdroj: tarball si dej do /var/cache/distfiles/
SRC_URI="${P}.tar.gz"
S="${WORKDIR}/${PN}"

LICENSE="GPL-2+"
SLOT="0"
KEYWORDS="~amd64 ~arm64"
IUSE="+avfs avif +github heif jxl +libsecret +mpv +sourceview +svg +torrent tox webkit +webp +yt-dlp"
RESTRICT="fetch"

RDEPEND="
	>=gui-libs/gtk-4.12:4
	avfs? ( sys-fs/avfs )
	avif? ( media-libs/libavif[gdk-pixbuf] )
	heif? ( media-libs/libheif[gdk-pixbuf] )
	jxl? ( media-libs/libjxl[gdk-pixbuf] )
	libsecret? ( app-crypt/libsecret )
	mpv? ( media-video/mpv[libmpv(-)] )
	sourceview? ( gui-libs/gtksourceview:5 )
	svg? ( gnome-base/librsvg )
	tox? (
		net-libs/tox[av]
		>=media-video/pipewire-0.3.50
		net-libs/libsoup:3.0
		media-gfx/qrencode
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
	webkit? (
		net-libs/webkit-gtk:6[gstreamer]
		net-libs/libsoup:3.0
		media-libs/gst-plugins-good
	)
	webp? ( gui-libs/gdk-pixbuf-loader-webp )
	yt-dlp? ( net-misc/yt-dlp )
"
DEPEND="${RDEPEND}"
# emoji in Tox chats and in web pages (run time only)
RDEPEND+="
	tox? ( media-fonts/noto-emoji )
	webkit? ( media-fonts/noto-emoji )
"
BDEPEND="virtual/pkgconfig"

src_configure() {
	local emesonargs=( $(meson_feature libsecret) $(meson_feature mpv) $(meson_feature sourceview) $(meson_feature tox) $(meson_feature torrent) $(meson_feature github) $(meson_feature webkit) )
	meson_src_configure
}

pkg_nofetch() {
	einfo "Zkopiruj ${P}.tar.gz do ${DISTDIR}"
}

pkg_postinst() {
	xdg_pkg_postinst
}
