#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Generates espux's CP437 fonts (lib/font8x*.c) from the Linux console
# fonts of console-setup (public domain), looking each CP437 character up
# by its Unicode in ../lib/cp437.c, in the fonts given in order. A
# glyph is only taken for the first character it is listed for, the next
# ones being approximations (e.g. double lines drawn as single ones).
#
#   python3 tools/mkfont.py 8 >lib/font8x8.c
#   python3 tools/mkfont.py 16 >lib/font8x16.c
#
# The fonts are taken from /usr/share/consolefonts unless other files are
# given after the height. In the 8x8 font, the glyphs the fonts lack or
# draw wrong are drawn here, and the box drawing characters mixing single
# and double lines are made from their strokes.
import gzip, os, re, sys

here = os.path.dirname(os.path.abspath(__file__))
src = open(os.path.join(here, '../lib/cp437.c')).read()
tab = lambda name: [int(x, 16) for x in
                    re.findall(r'0x([0-9a-f]{4})', src.split(name + ' = {')[1].split('};')[0])]
lo, hi = tab('cp_lo[32]'), tab('cp_hi[128]')

def ucs(c):
    return lo[c] if c < 32 else 0x2302 if c == 0x7f else c if c < 0x80 else hi[c - 0x80]

fonts = {
    8: ['Uni2-VGA8.psf.gz', 'FullGreek-VGA8.psf.gz'],
    16: ['FullGreek-VGA16.psf.gz', 'Uni2-VGA16.psf.gz'],
}
# alternatives for glyphs found under another code point
alt = {0x25ba: 0x25b6, 0x25c4: 0x25c0}
# drawn glyphs, rows from the top, bit 7 on the left: those the fonts lack,
# the Greek row whose 8x8 bitmaps are wrong in the fonts above, and a few
# symbols they draw with thinner lines than the other characters
drawn = {
    0x9e: [0xf8, 0xcc, 0xcc, 0xfa, 0xc6, 0xcf, 0xc6, 0xc7],   # peseta
    0xa9: [0x00, 0x00, 0x00, 0xfc, 0xc0, 0xc0, 0x00, 0x00],   # reversed not
    0xe0: [0x00, 0x00, 0x76, 0xdc, 0xc8, 0xdc, 0x76, 0x00],   # alpha
    0xe1: [0x78, 0xcc, 0xcc, 0xf8, 0xcc, 0xf8, 0xc0, 0xc0],   # sharp s
    0xe2: [0xfc, 0xcc, 0xc0, 0xc0, 0xc0, 0xc0, 0xc0, 0x00],   # Gamma
    0xe3: [0x00, 0xfe, 0x6c, 0x6c, 0x6c, 0x6c, 0x6c, 0x00],   # pi
    0xe4: [0xfc, 0xcc, 0x60, 0x30, 0x60, 0xcc, 0xfc, 0x00],   # Sigma
    0xe5: [0x00, 0x00, 0x7e, 0xd8, 0xd8, 0xd8, 0x70, 0x00],   # sigma
    0xe6: [0x00, 0x66, 0x66, 0x66, 0x66, 0x7c, 0x60, 0xc0],   # mu
    0xe7: [0x00, 0x76, 0xdc, 0x18, 0x18, 0x18, 0x18, 0x00],   # tau
    0xe8: [0xfc, 0x30, 0x78, 0xcc, 0xcc, 0x78, 0x30, 0xfc],   # Phi
    0xe9: [0x38, 0x6c, 0xc6, 0xfe, 0xc6, 0x6c, 0x38, 0x00],   # Theta
    0xea: [0x38, 0x6c, 0xc6, 0xc6, 0x6c, 0x6c, 0xee, 0x00],   # Omega
    0xeb: [0x1c, 0x30, 0x18, 0x7c, 0xcc, 0xcc, 0x78, 0x00],   # delta
    0xec: [0x00, 0x00, 0x7e, 0xdb, 0xdb, 0x7e, 0x00, 0x00],   # infinity
    0xed: [0x06, 0x0c, 0x7e, 0xdb, 0xdb, 0x7e, 0x60, 0xc0],   # phi
    0xee: [0x38, 0x60, 0xc0, 0xf8, 0xc0, 0x60, 0x38, 0x00],   # epsilon
    0xef: [0x78, 0xcc, 0xcc, 0xcc, 0xcc, 0xcc, 0xcc, 0x00],   # intersection
    0xf0: [0x00, 0xfc, 0x00, 0xfc, 0x00, 0xfc, 0x00, 0x00],   # identical to
    0xf4: [0x0e, 0x1b, 0x1b, 0x18, 0x18, 0x18, 0x18, 0x18],   # top half integral
    0xf5: [0x18, 0x18, 0x18, 0x18, 0x18, 0xd8, 0xd8, 0x70],   # bottom half integral
    0xf7: [0x00, 0x76, 0xdc, 0x00, 0x76, 0xdc, 0x00, 0x00],   # almost equal
    0xfb: [0x0f, 0x0c, 0x0c, 0x0c, 0xec, 0x6c, 0x3c, 0x1c],   # square root
    0xfc: [0x78, 0x6c, 0x6c, 0x6c, 0x6c, 0x00, 0x00, 0x00],   # superscript n
}

# 8x8 box drawing characters mixing single and double lines, which the
# fonts above draw with thinner lines than the others: (up, down, left,
# right), 1 for a single line, 2 for a double one
mixed = {
    0xb5: (1, 1, 2, 0), 0xb6: (2, 2, 1, 0), 0xb7: (0, 2, 1, 0),
    0xb8: (0, 1, 2, 0), 0xbd: (2, 0, 1, 0), 0xbe: (1, 0, 2, 0),
    0xc6: (1, 1, 0, 2), 0xc7: (2, 2, 0, 1), 0xcf: (1, 0, 2, 2),
    0xd0: (2, 0, 1, 1), 0xd1: (0, 1, 2, 2), 0xd2: (0, 2, 1, 1),
    0xd3: (2, 0, 0, 1), 0xd4: (1, 0, 0, 2), 0xd5: (0, 1, 0, 2),
    0xd6: (0, 2, 0, 1), 0xd7: (2, 2, 1, 1), 0xd8: (1, 1, 2, 2),
}

def box8(up, down, left, right):
    """the strokes of a box drawing character, with the geometry of the
    other 8x8 ones: vertical lines on columns 3-4 (single) or 2-3 and 5-6
    (double), horizontal ones on row 4 (single) or rows 2 and 4 (double).
    A single line crossing the cell goes through. Otherwise an arm stops
    at the nearest line of a stroke crossing the cell, and joins all the
    lines of one ending there (corners).
    """
    vlines = {0: [], 1: [[3, 4]], 2: [[2, 3], [5, 6]]}
    hlines = {0: [], 1: [[4]], 2: [[2], [4]]}
    v, h = vlines[max(up, down)], hlines[max(left, right)]
    rows = [0] * 8

    def extent(w, through, cross_through, cross, near, far):
        """[start, end] of an arm from the edge (near = first line met)"""
        if not cross or (w == 1 and through):
            return far
        return near if cross_through else far

    for w, edge in ((up, 0), (down, 7)):
        if not w:
            continue
        hl = [y for l in h for y in l]
        if edge == 0:
            span = extent(w, up and down, left and right, h,
                          max(h[0]) if h else 7, max(hl) if hl else 7)
            ys = range(0, span + 1)
        else:
            span = extent(w, up and down, left and right, h,
                          min(h[-1]) if h else 0, min(hl) if hl else 0)
            ys = range(span, 8)
        if not h:
            ys = range(8)
        for y in ys:
            for l in vlines[w]:
                for x in l:
                    rows[y] |= 128 >> x
    for w, edge in ((left, 0), (right, 7)):
        if not w:
            continue
        vl = [x for l in v for x in l]
        if edge == 0:
            span = extent(w, left and right, up and down, v,
                          max(v[0]) if v else 7, max(vl) if vl else 7)
            xs = range(0, span + 1)
        else:
            span = extent(w, left and right, up and down, v,
                          min(v[-1]) if v else 0, min(vl) if vl else 0)
            xs = range(span, 8)
        if not v:
            xs = range(8)
        for l in hlines[w]:
            for y in l:
                for x in xs:
                    rows[y] |= 128 >> x
    return rows

def load_psf1(fn, height):
    d = gzip.open(fn).read()
    if d[:2] != b'\x36\x04' or d[3] != height:
        sys.exit('%s: not an 8x%d PSF1 font' % (fn, height))
    n = 512 if d[2] & 1 else 256
    glyphs = [d[4 + i * height:4 + (i + 1) * height] for i in range(n)]
    t, m, g, i, first = d[4 + n * height:], {}, 0, 0, True
    while g < n and i + 1 < len(t):
        u = t[i] | t[i + 1] << 8
        i += 2
        if u == 0xffff:
            g += 1
            first = True
        elif u == 0xfffe:
            first = False
        elif first:
            m.setdefault(u, glyphs[g])
            first = False
    return m

def glyph(c, maps, height):
    if c == 0:
        return [0] * height
    if height == 8 and c in drawn:
        return drawn[c]
    if height == 8 and c in mixed:
        return box8(*mixed[c])
    for m in maps:
        for u in (ucs(c), alt.get(ucs(c))):
            if u in m:
                return list(m[u])
    sys.exit('no glyph for 0x%02x' % c)

height = int(sys.argv[1]) if len(sys.argv) > 1 else 8
if height not in fonts:
    sys.exit('usage: mkfont.py 8|16 [font.psf.gz...]')
files = sys.argv[2:] or ['/usr/share/consolefonts/' + f for f in fonts[height]]
maps = [load_psf1(f, height) for f in files]
out = [glyph(c, maps, height) for c in range(256)]
# no two characters may look the same, but the blank ones
seen = {}
for c in range(256):
    if any(out[c]) and seen.setdefault(tuple(out[c]), c) != c:
        sys.exit('0x%02x looks like 0x%02x' % (c, seen[tuple(out[c])]))
print('/* SPDX-License-Identifier: MIT */')
print('/* CP437 8x%d font of espux, generated by tools/mkfont.py from the'
      % height)
print(' * Linux console fonts %s (public domain).' %
      ', '.join(os.path.basename(f).split('.')[0] for f in files))
print(' * %d bytes per character, from the top row, bit 7 on the left.' % height)
print(' */')
print('#include "espux_font.h"')
print('')
print('const uint8_t ux_font8x%d[256 * %d] = {' % (height, height))
for c in range(256):
    rows = out[c]
    for i in range(0, height, 8):
        print('\t' + ', '.join('0x%02x' % r for r in rows[i:i + 8]) + ',' +
              ('  /* %02x */' % c if i == 0 else ''))
print('};')
