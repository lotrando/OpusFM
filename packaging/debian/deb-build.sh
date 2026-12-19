#!/bin/bash
# Builds the Debian package opusfm_<version>_amd64.deb in a Debian 13 (trixie) Docker container.
# Nothing is installed on this computer; the container is thrown away after the build.
#   packaging/debian/deb-build.sh            the last commit (HEAD; uncommitted changes are left out)
#   packaging/debian/deb-build.sh v0.8.248   any git commit / tag
# The result goes to ~/FUGIS/overlay/OpusFM-overlay-web/deb (upload to opusfm.works/deb/), or $OUT.
set -euo pipefail

REF=${1:-HEAD}
SRC=$(cd "$(dirname "$0")/../.." && pwd)
OUT=${OUT:-$HOME/FUGIS/overlay/OpusFM-overlay-web/deb}
IMAGE=opusfm-deb-builder          # debian:trixie + the build dependencies (made once, then reused)

VER=$(git -C "$SRC" show "$REF:meson.build" | sed -n "s/^ *version : '\([^']*\)'.*/\1/p" | head -1)
[ -n "$VER" ] || { echo "No version in meson.build of $REF"; exit 1; }
DEBVER=${DEBVER:-$VER}            # DEBVER=0.8.261.1: the same OpusFM again with a higher package number (GNOME Software
                                  # will not install a package whose number is already installed)
echo "OpusFM $VER ($REF) as package $DEBVER → $OUT"

WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$WORK/opusfm-$VER" "$OUT"
git -C "$SRC" archive "$REF" | tar -x -C "$WORK/opusfm-$VER"
cp -r "$SRC/packaging/debian/debian" "$WORK/opusfm-$VER/"
cat > "$WORK/opusfm-$VER/debian/changelog" <<EOF
opusfm ($DEBVER) trixie; urgency=medium

  * OpusFM $VER, see https://opusfm.works

 -- Miroslav Klika (lotrando) <miroslav.klika@seznam.cz>  $(date -R)
EOF

# The image with the build dependencies; made again when debian/control changes
CTRL_SUM=$(sha256sum "$SRC/packaging/debian/debian/control" | cut -c1-12)
if [ "$(docker image inspect -f '{{index .Config.Labels "control"}}' $IMAGE 2>/dev/null)" != "$CTRL_SUM" ]; then
  echo "Preparing the Debian build image…"
  mkdir -p "$WORK/img"
  cp "$SRC/packaging/debian/debian/control" "$WORK/img/"
  cat > "$WORK/img/Dockerfile" <<'EOF'
FROM debian:trixie
COPY control /tmp/debian/control
RUN apt-get update && apt-get install -y --no-install-recommends build-essential devscripts equivs \
 && mk-build-deps -i -r -t 'apt-get -y --no-install-recommends' /tmp/debian/control \
 && rm -rf /var/lib/apt/lists/* /tmp/debian
EOF
  docker build -q --pull --label control="$CTRL_SUM" -t $IMAGE "$WORK/img"
fi

docker run --rm -v "$WORK:/build" -w "/build/opusfm-$VER" $IMAGE \
  bash -c "dpkg-buildpackage -b -us -uc && chown -R $(id -u):$(id -g) /build"

find "$OUT" -maxdepth 1 -name 'opusfm_*_amd64.deb' ! -name "opusfm_${DEBVER}_amd64.deb" -delete   # only one version there
cp "$WORK/opusfm_${DEBVER}_amd64.deb" "$OUT/"
echo "Done: $OUT/opusfm_${DEBVER}_amd64.deb"
