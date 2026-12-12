#!/usr/bin/env python3
"""Retouched food art: the original milk bottle, celery and snail with their
missing pixels filled in (and a cow on the milk), plus a new side-view mouse. Drawn with
1-pixel lines at 48x48 and printed as XBM arrays (1 bit, LSB first,
6 bytes a row) for satoshi_pet_heltec/food_bitmaps.h.

Run: python3 tools/food_retouch.py [preview.png]"""
import math, sys
from PIL import Image, ImageDraw

W = H = 48


def canvas():
    im = Image.new('1', (W, H), 0)
    return im, ImageDraw.Draw(im)


def pts(d, xs):
    d.point(xs, fill=1)


def milk():
    """The original bottle, outline completed, with a cow on the front."""
    im, d = canvas()
    # cap
    d.line([(19, 5), (28, 5)], fill=1)
    pts(d, [(18, 6), (29, 6)])
    d.line([(17, 7), (17, 9)], fill=1)
    d.line([(30, 7), (30, 9)], fill=1)
    d.line([(17, 9), (30, 9)], fill=1)
    # neck and shoulders, mirrored
    for (y0, y1, xl) in ((10, 12, 18), (13, 15, 17), (16, 17, 16), (18, 19, 15), (20, 39, 14)):
        d.line([(xl, y0), (xl, y1)], fill=1)
        d.line([(47 - xl, y0), (47 - xl, y1)], fill=1)
    pts(d, [(18, 13), (29, 13)])
    pts(d, [(15, 40), (32, 40), (16, 41), (31, 41)])
    d.line([(17, 42), (30, 42)], fill=1)
    # the cow's face
    d.line([(19, 24), (17, 21)], fill=1)          # horns
    d.line([(28, 24), (30, 21)], fill=1)
    d.ellipse([15, 25, 19, 28], outline=1)        # ears
    d.ellipse([28, 25, 32, 28], outline=1)
    d.rectangle([19, 23, 28, 32], fill=0)
    d.rounded_rectangle([19, 23, 28, 33], radius=3, outline=1)    # head
    pts(d, [(21, 27), (26, 27)])                  # eyes
    d.rectangle([22, 24, 24, 25], fill=1)         # a spot on the forehead
    d.rectangle([18, 31, 29, 38], fill=0)
    d.rounded_rectangle([18, 31, 29, 38], radius=3, outline=1)    # snout
    pts(d, [(21, 34), (21, 35), (26, 34), (26, 35)])              # nostrils
    return im


def celery():
    """The original bunch: leafy top, grooved stalks, outline completed."""
    rows = """
.......................##.......................
......................#..#......................
....................#.#..#.#....................
...............##...###..###...##...............
...............#.####.......###.#...............
...............#..#.#......#.#..#...............
..............##....#......#....##..............
..............#.....##....##.....#..............
..............#......##...#......#..............
...............#....#.#..#.#....#...............
................#...#....#.#...#................
.................#.#.....#..#.#.................
..................#......#...#..................
..................##.##..##.##..................
...................#..#..#..#...................
...................#..#..#..#...................
...................#..#..#..#...................
...................#..#..#..#...................
...................#..#..#..#...................
...................#..#..#..#...................
...................#..#..#..#...................
...................#..#..#..#...................
...................#..#..#..#...................
..................#...#..#...#..................
..................#...#..#...#..................
..................#...#..#...#..................
..................#...#..#...#..................
..................#...#..#...#..................
..................#...#..#...#..................
..................#...#..#...#..................
..................#...#..#...#..................
..................#...#..#...#..................
..................#...#..#...#..................
...................#..#..#..#...................
....................#.#..#.#....................
.....................######.....................
.....................#....#.....................
......................####......................
"""
    return from_rows(rows, 5)


def snail():
    """The original snail: round shell with a spiral, head and feelers up,
    outline completed."""
    im, d = canvas()
    # shell
    d.arc([7, 11, 37, 41], 150, 390, fill=1)      # outer edge, open at the bottom left
    # spiral inside
    p = []
    for i in range(0, 400):
        a = math.radians(-90 + i * 2.0)
        r = 11 - i * 0.026
        if r < 1.5:
            break
        p.append((22 + r * math.cos(a), 26 + r * math.sin(a)))
    d.line(p, fill=1)
    # body: along the bottom, up into the head on the right
    d.line([(13, 37), (31, 37)], fill=1)          # foot
    d.line([(31, 37), (35, 33)], fill=1)
    d.line([(35, 33), (40, 27)], fill=1)          # neck front
    d.arc([36, 17, 44, 27], 270, 450, fill=1)     # head
    d.line([(36, 22), (33, 26)], fill=1)          # back of the head into the shell
    d.line([(5, 37), (13, 37)], fill=1)           # tail
    d.line([(5, 37), (4, 35)], fill=1)
    d.line([(4, 35), (8, 34)], fill=1)
    # feelers with dots
    d.line([(38, 18), (35, 11)], fill=1)
    d.line([(42, 18), (43, 11)], fill=1)
    d.ellipse([33, 9, 35, 11], fill=1)
    d.ellipse([42, 9, 44, 11], fill=1)
    d.point([(41, 21)], fill=1)                   # eye
    d.line([(40, 24), (42, 24)], fill=1)          # smile
    return im


# ---- the mouse: side view, walking right ----
from PIL import ImageChops, ImageFilter

def mask():
    m = Image.new('L', (W, H), 0); return m, ImageDraw.Draw(m)
def outline(m):
    return ImageChops.subtract(m, m.filter(ImageFilter.MinFilter(3)))
def stack(masks):
    out = Image.new('L', (W, H), 0)
    for m in masks:
        out = ImageChops.subtract(out, m)
        out = ImageChops.add(out, outline(m))
    return out
def to1(out):
    im = out.point(lambda v: 255 if v > 127 else 0).convert('1')
    return im, ImageDraw.Draw(im)
def curve(d, pts, steps=60):
    # quadratic/cubic bezier through control points
    n = len(pts) - 1
    line = []
    for i in range(steps + 1):
        t = i / steps
        x = y = 0
        for k, (px, py) in enumerate(pts):
            c = math.comb(n, k) * (1 - t) ** (n - k) * t ** k
            x += c * px; y += c * py
        line.append((round(x), round(y)))
    d.line(line, fill=1)

def mouse():
    """1. Walking right: round body, round head with a pointy nose, big ear, long tail."""
    b, d = mask()
    d.ellipse([6, 21, 34, 39], fill=255)                    # body
    d.ellipse([24, 18, 40, 34], fill=255)                   # head
    d.polygon([(34, 20), (46, 30), (46, 31), (36, 34)], fill=255)   # snout
    e, de = mask()
    de.ellipse([21, 9, 33, 21], fill=255)                   # ear
    im, o = to1(stack([b, e]))
    o.arc([24, 12, 30, 18], 120, 300, fill=1)               # inner ear
    o.rectangle([34, 24, 35, 25], fill=1)                   # eye
    o.line([(46, 27), (48, 25)], fill=1); o.line([(46, 33), (48, 35)], fill=1)  # whiskers
    o.line([(16, 38), (15, 41)], fill=1); o.line([(15, 41), (17, 41)], fill=1)  # feet
    o.line([(29, 36), (30, 41)], fill=1); o.line([(30, 41), (32, 41)], fill=1)
    curve(o, [(7, 30), (-3, 30), (1, 46), (12, 43)])        # tail
    return im


def from_rows(text, top):
    im, d = canvas()
    for i, row in enumerate(text.strip('\n').split('\n')):
        for x, c in enumerate(row):
            if c == '#':
                im.putpixel((x, top + i), 1)
    return im


ART = [('milk', milk), ('celery', celery), ('snail', snail), ('mouse', mouse)]


def xbm(name, im):
    px = im.load()
    out = []
    for y in range(H):
        for bx in range(0, W, 8):
            v = 0
            for b in range(8):
                if px[bx + b, y]:
                    v |= 1 << b
            out.append(v)
    rows = ['\t' + ', '.join('0x%02x' % v for v in out[i:i + 16]) for i in range(0, len(out), 16)]
    return "// '%s48', 48x48px (tools/food_retouch.py)\nconst unsigned char %s_bitmap [] PROGMEM = {\n%s\n};\n" % (
        name, name, ',\n'.join(rows))


if __name__ == '__main__':
    ims = [(n, f()) for n, f in ART]
    for n, im in ims:
        print(xbm(n, im))
    if len(sys.argv) > 1:
        S = 6
        sheet = Image.new('RGB', (len(ims) * (W * S + 12) + 12, H * S + 24), (28, 28, 32))
        for i, (n, im) in enumerate(ims):
            big = im.convert('RGB').resize((W * S, H * S), Image.NEAREST)
            sheet.paste(big, (12 + i * (W * S + 12), 12))
        sheet.save(sys.argv[1])
