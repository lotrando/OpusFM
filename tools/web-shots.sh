#!/bin/sh
# web-shots.sh – turns the screenshots for opusfm.works into web pictures (web/img/shots/, WebP 800/1600/2560 px).
#     tools/web-shots.sh data/naweb
# A screenshot is found by a word in its file name (the number in front does not matter), so a new one with the
# same word replaces the old one:
#   listers-1, listers-2, listers-3  → the big cross-fading picture at the top (the same screen in three colours)
#   editor, video, audio, webpreview, copy, delete, git, torrent, tox, claude → the 10 pictures of "In action"
# A missing one keeps its coloured placeholder on the page. Needs cwebp and ImageMagick.

src=${1:?usage: web-shots.sh <folder with the screenshots>}
out="$(dirname "$0")/../web/img/shots"
mkdir -p "$out"
for pair in listers-1:top-1 listers-2:top-2 listers-3:top-3 editor:01 video:02 audio:03 webpreview:04 \
            copy:05 delete:06 git:07 torrent:08 tox:09 claude:10; do
    word=${pair%%:*} slot=${pair#*:}
    f=$(ls "$src"/*"$word"*.png "$src"/*"$word"*.jpg 2>/dev/null | head -1)
    [ -n "$f" ] || { echo "$slot ($word): no picture, the placeholder stays"; continue; }
    for w in 800 1600 2560; do
        magick "$f" -resize "${w}x>" -strip png:- | cwebp -quiet -q 82 -o "$out/$slot-$w.webp" -- -
    done
    echo "$slot ($word): $f"
done
