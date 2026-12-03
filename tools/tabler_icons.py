#!/usr/bin/env python3
# Tabler icons (tabler.io, outline: drawn with a stroke) → the symbolic icons of OpusFM (data/icons).
# GTK recolours only the fill of a symbolic icon, so a stroke shows as nothing (small boxes): Inkscape turns the
# strokes into outlines, this keeps only the filled shapes, filled #bebebe (the colour GTK replaces).
#
#   1. save the icon from tabler.io as data/icons_tabler/opusfm-<name>-symbolic.svg
#   2. python3 tools/tabler_icons.py            (all of data/icons_tabler)  or  … tools/tabler_icons.py <file.svg> …
#
# Needs inkscape (1.x).
import glob, os, subprocess, sys, tempfile
import xml.etree.ElementTree as ET

NS = '{http://www.w3.org/2000/svg}'
HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC, DST = os.path.join(HERE, 'data', 'icons_tabler'), os.path.join(HERE, 'data', 'icons')


def style_of(el):
    st = {}
    for part in (el.get('style') or '').split(';'):
        if ':' in part:
            k, v = part.split(':', 1)
            st[k.strip()] = v.strip()
    for k in ('fill', 'stroke', 'fill-rule', 'display'):
        if el.get(k) is not None and k not in st:
            st[k] = el.get(k)
    return st


def clean(src, dst):
    root = ET.parse(src).getroot()
    shapes = []

    def walk(el, fills):
        tag = el.tag.replace(NS, '')
        if tag in ('defs', 'metadata', 'title', 'desc'):
            return
        st = style_of(el)
        fill = st.get('fill', fills)
        if tag in ('path', 'circle', 'rect', 'ellipse', 'polygon') and fill != 'none' and st.get('display') != 'none':
            keep = ('d', 'cx', 'cy', 'r', 'rx', 'ry', 'x', 'y', 'width', 'height', 'points', 'transform')
            attrs = ' '.join(f'{k}="{v}"' for k, v in el.attrib.items() if k in keep)
            rule = f' fill-rule="{st["fill-rule"]}"' if st.get('fill-rule') else ''
            shapes.append(f'<{tag} fill="#bebebe"{rule} {attrs}/>')
        for c in el:
            walk(c, fill)

    walk(root, 'black')
    with open(dst, 'w') as f:
        f.write('<?xml version="1.0" encoding="UTF-8"?>\n<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" '
                'viewBox="0 0 24 24">' + ''.join(shapes) + '</svg>\n')
    return len(shapes)


def main():
    files = sys.argv[1:] or sorted(glob.glob(os.path.join(SRC, '*.svg')))
    with tempfile.TemporaryDirectory() as tmp:
        for f in files:
            out = os.path.join(tmp, os.path.basename(f))
            subprocess.run(['inkscape', '--actions=select-all:all;object-stroke-to-path', '--export-plain-svg',
                            f'--export-filename={out}', f], check=True, capture_output=True)
            n = clean(out, os.path.join(DST, os.path.basename(f)))
            print(f'{os.path.basename(f)}: {n} shapes')


if __name__ == '__main__':
    main()
