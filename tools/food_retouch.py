#!/usr/bin/env python3
"""Retouched food art: the original milk bottle, celery and snail with their
missing pixels filled in (and a cow on the milk), plus two mice. Drawn with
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


def mouse_original():
    """The original mouse, redrawn whole: lying facing right, with a round ear,
    pointy nose and a curly tail."""
    from PIL import ImageChops, ImageFilter
    def outline(m):
        return ImageChops.subtract(m, m.filter(ImageFilter.MinFilter(3)))
    body = Image.new('L', (W, H), 0)
    b = ImageDraw.Draw(body)
    b.ellipse([7, 20, 37, 39], fill=255)                  # body
    b.ellipse([24, 19, 40, 35], fill=255)                 # head
    b.polygon([(36, 23), (45, 32), (36, 35)], fill=255)   # snout
    ear = Image.new('L', (W, H), 0)
    e = ImageDraw.Draw(ear)
    e.ellipse([21, 11, 33, 23], fill=255)
    out = ImageChops.add(ImageChops.subtract(outline(body), ear), outline(ear))
    im = out.point(lambda v: 1 if v > 127 else 0, mode='1')
    d = ImageDraw.Draw(im)
    d.ellipse([24, 14, 30, 20], outline=1)                # inner ear
    d.rectangle([35, 25, 36, 26], fill=1)                 # eye
    d.rectangle([44, 31, 45, 32], fill=1)                 # nose
    d.line([(39, 29), (46, 26)], fill=1)                  # whiskers
    d.line([(40, 31), (47, 30)], fill=1)
    d.line([(16, 38), (15, 41)], fill=1)                  # feet
    d.line([(29, 37), (30, 41)], fill=1)
    # tail: out from the rump and curling up
    d.line([(8, 33), (4, 37)], fill=1)
    d.arc([0, 32, 10, 44], 90, 300, fill=1)
    d.arc([3, 36, 9, 42], 300, 450, fill=1)
    return im


def mouse_face():
    """A new mouse: a round face from the front with big round ears."""
    im, d = canvas()
    for (x0, x1) in ((3, 21), (27, 45)):
        d.ellipse([x0, 5, x1, 23], outline=1)                     # ears
        d.ellipse([x0 + 5, 10, x1 - 5, 18], outline=1)            # inner ears
    d.ellipse([10, 13, 38, 41], fill=0)
    d.ellipse([10, 13, 38, 41], outline=1)                        # head
    d.ellipse([17, 23, 20, 27], fill=1)                           # eyes
    d.ellipse([28, 23, 31, 27], fill=1)
    pts(d, [(18, 24), (29, 24)])
    d.point([(18, 24)], fill=0)                                   # eye shine
    d.point([(29, 24)], fill=0)
    d.ellipse([22, 29, 26, 32], fill=1)                           # nose
    d.arc([19, 30, 24, 36], 20, 160, fill=1)                      # mouth
    d.arc([24, 30, 29, 36], 20, 160, fill=1)
    for y, dy in ((30, -2), (32, 0), (34, 2)):                    # whiskers
        d.line([(17, y), (5, y + dy)], fill=1)
        d.line([(31, y), (43, y + dy)], fill=1)
    pts(d, [(14, 33), (34, 33)])                                  # cheeks
    return im


def from_rows(text, top):
    im, d = canvas()
    for i, row in enumerate(text.strip('\n').split('\n')):
        for x, c in enumerate(row):
            if c == '#':
                im.putpixel((x, top + i), 1)
    return im


ART = [('milk', milk), ('celery', celery), ('snail', snail),
       ('mouse', mouse_original), ('mouse_face', mouse_face)]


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
