#!/usr/bin/env python3
"""Draws the pets' foods as 48x48 one-pixel line drawings (the same style as
tools/panda_food_gen.py) and prints them as XBM arrays (1 bit, LSB first,
6 bytes a row) for satoshi_pet_heltec/food_bitmaps.h.

Each food is drawn as filled shapes on a mask; its outline is the mask minus
the mask shrunk by a pixel, so every edge is one clean pixel wide. Details
(veins, spots, shine) are then drawn on top as single lines and points.

Run: python3 tools/food_gen.py [preview.png]"""
import math, sys
from PIL import Image, ImageDraw, ImageChops, ImageFilter

W = H = 48


def outline(mask):
    inner = mask.filter(ImageFilter.MinFilter(3))
    return ImageChops.subtract(mask, inner)


def new():
    im = Image.new('L', (W, H), 0)
    return im, ImageDraw.Draw(im)


def finish(shapes, details=None):
    """shapes: list of masks, each outlined then stacked (later on top)."""
    out = Image.new('L', (W, H), 0)
    for m in shapes:
        # what's under a later shape is hidden by it
        out = ImageChops.subtract(out, m)
        out = ImageChops.add(out, outline(m))
    d = ImageDraw.Draw(out)
    if details:
        details(d)
    return out.point(lambda v: 255 if v > 127 else 0)


def bone():
    m, d = new()
    # a bone at a slight tilt: shaft plus two knobs at each end
    ang = math.radians(-20)
    cx, cy, half = 24, 24, 13
    dx, dy = math.cos(ang), math.sin(ang)
    px, py = -dy, dx
    a = (cx - dx * half, cy - dy * half)
    b = (cx + dx * half, cy + dy * half)
    w = 4.5
    d.polygon([(a[0] + px * w, a[1] + py * w), (b[0] + px * w, b[1] + py * w),
               (b[0] - px * w, b[1] - py * w), (a[0] - px * w, a[1] - py * w)], fill=255)
    for (ex, ey) in (a, b):
        for s in (1, -1):
            kx, ky = ex + px * 5 * s, ey + py * 5 * s
            d.ellipse([kx - 6, ky - 6, kx + 6, ky + 6], fill=255)

    def det(o):
        o.line([(cx - dx * 6 + px * 1, cy - dy * 6 + py * 1), (cx + dx * 6 + px * 1, cy + dy * 6 + py * 1)], fill=255)
    return finish([m], det)


def mouse():
    body, d = new()
    d.ellipse([10, 18, 40, 38], fill=255)                 # body
    d.polygon([(10, 28), (3, 26), (10, 22)], fill=255)    # snout
    ear, e = new()
    e.ellipse([12, 10, 24, 22], fill=255)

    def det(o):
        o.ellipse([15, 13, 21, 19], outline=255)          # inner ear
        o.ellipse([8, 24, 10, 26], fill=255)              # eye
        o.point([(3, 26), (4, 26)], fill=255)             # nose
        o.line([(6, 25), (2, 22)], fill=255)              # whiskers
        o.line([(6, 28), (2, 30)], fill=255)
        o.arc([34, 22, 46, 40], -90, 120, fill=255)       # tail curls up
        o.line([(16, 38), (16, 41)], fill=255)            # feet
        o.line([(30, 38), (30, 41)], fill=255)
    return finish([body, ear], det)


def milk():
    m, d = new()
    d.rectangle([14, 16, 34, 43], fill=255)               # carton
    d.polygon([(14, 16), (19, 7), (29, 7), (34, 16)], fill=255)   # gable top
    d.rectangle([20, 3, 28, 7], fill=255)                 # spout fin

    def det(o):
        o.line([(14, 16), (34, 16)], fill=255)
        o.line([(19, 7), (24, 16)], fill=255)
        o.line([(29, 7), (24, 16)], fill=255)
        # a big milk drop on the label
        o.ellipse([19, 27, 29, 37], outline=255)
        o.polygon([(20, 29), (24, 21), (28, 29)], outline=255)
        o.line([(21, 29), (27, 29)], fill=0)
        o.point([(22, 31), (22, 32)], fill=255)           # shine
    return finish([m], det)


def tuna():
    # an open tin with a fish on the label
    can, d = new()
    d.rectangle([7, 19, 41, 37], fill=255)
    d.ellipse([7, 32, 41, 42], fill=255)
    top, t = new()
    t.ellipse([7, 13, 41, 25], fill=255)
    lid, l = new()
    l.ellipse([22, 4, 44, 16], fill=255)                  # lid peeled back

    def det(o):
        o.ellipse([10, 15, 38, 23], outline=255)          # rim
        o.line([(8, 24), (40, 24)], fill=0)
        # fish on the label
        o.ellipse([15, 27, 29, 35], outline=255)
        o.polygon([(29, 31), (34, 27), (34, 35)], outline=255)
        o.point([(18, 30)], fill=255)
        o.arc([25, 6, 41, 14], 200, 340, fill=255)        # lid ridge
    return finish([can, top, lid], det)


def carrot():
    m, d = new()
    d.polygon([(30, 14), (38, 22), (10, 44), (8, 42)], fill=255)
    d.ellipse([27, 12, 40, 25], fill=255)

    def det(o):
        for (x, y, l) in ((28, 22, 5), (22, 28, 4), (17, 33, 4), (25, 27, 3)):
            o.line([(x, y), (x + l, y + l)], fill=255)    # ridges
        # three leafy fronds
        o.line([(34, 13), (31, 2)], fill=255)
        o.line([(32, 7), (29, 5)], fill=255)
        o.line([(36, 14), (42, 3)], fill=255)
        o.line([(39, 8), (42, 9)], fill=255)
        o.line([(38, 16), (46, 12)], fill=255)
        o.line([(42, 14), (44, 17)], fill=255)
    return finish([m], det)

def kibble():
    bowl, d = new()
    d.chord([6, 16, 42, 44], 0, 180, fill=255)
    d.rectangle([4, 28, 44, 31], fill=255)                # rim
    heap, h = new()
    for (cx, cy, r) in ((14, 26, 4), (21, 23, 4), (28, 24, 4), (35, 26, 4),
                        (17, 19, 4), (25, 17, 4), (32, 20, 4), (11, 27, 3), (38, 27, 3)):
        h.ellipse([cx - r, cy - r, cx + r, cy + r], fill=255)
    heap = ImageChops.subtract(heap, bowl)

    def det(o):
        for (cx, cy) in ((14, 26), (21, 23), (28, 24), (35, 26), (17, 19), (25, 17), (32, 20)):
            o.point([(cx, cy)], fill=255)                 # kibble holes
        o.line([(12, 37), (36, 37)], fill=255)
    return finish([heap, bowl], det)


def lettuce():
    # a head of lettuce: overlapping ruffled leaves, outer ones first
    shapes = []
    for (x0, y0, x1, y1) in ((4, 14, 26, 42), (22, 14, 44, 42), (10, 8, 38, 40), (15, 16, 33, 41)):
        m, d = new()
        d.ellipse([x0, y0, x1, y1], fill=255)
        # ruffled edge: little bumps round the top
        cx, cy, rx, ry = (x0 + x1) / 2, (y0 + y1) / 2, (x1 - x0) / 2, (y1 - y0) / 2
        for i in range(9):
            a = math.pi + i * math.pi / 8
            bx, by = cx + rx * math.cos(a), cy + ry * math.sin(a)
            d.ellipse([bx - 3, by - 3, bx + 3, by + 3], fill=255)
        shapes.append(m)

    def det(o):
        o.line([(24, 22), (24, 40)], fill=255)            # middle vein
        for y in (27, 32, 36):
            o.line([(24, y), (20, y - 4)], fill=255)
            o.line([(24, y), (28, y - 4)], fill=255)
        o.line([(10, 26), (13, 36)], fill=255)            # side leaf veins
        o.line([(38, 26), (35, 36)], fill=255)
    return finish(shapes, det)

def peanut():
    m, d = new()
    d.ellipse([7, 9, 27, 29], fill=255)
    d.ellipse([20, 20, 41, 41], fill=255)
    d.polygon([(16, 22), (22, 16), (32, 26), (26, 32)], fill=255)

    def det(o):
        # the shell's net texture
        for (x, y) in ((12, 15), (17, 13), (13, 21), (19, 19), (21, 25), (26, 22),
                       (27, 29), (32, 27), (26, 35), (33, 33), (36, 29), (30, 37)):
            o.point([(x, y), (x + 1, y)], fill=255)
    return finish([m], det)


def celery():
    # three stalks fanning out from a tied base, leafy tufts on top
    stalks = []
    for (top, bot) in (((10, 8), (21, 44)), ((24, 5), (24, 44)), ((38, 8), (27, 44))):
        m, d = new()
        tx, ty = top
        bx, by = bot
        d.polygon([(tx - 3, ty + 4), (tx + 3, ty + 4), (bx + 3, by), (bx - 3, by)], fill=255)
        stalks.append(m)
    tufts, t = new()
    for (cx, cy) in ((10, 8), (24, 5), (38, 8)):
        for (dx, dy) in ((-4, 0), (4, 0), (0, -3), (-2, 3), (2, 3)):
            t.ellipse([cx + dx - 3, cy + dy - 3, cx + dx + 3, cy + dy + 3], fill=255)
    band, b = new()
    b.rectangle([17, 34, 31, 37], fill=255)                # the tie

    def det(o):
        o.line([(12, 14), (20, 33)], fill=255)            # ribs
        o.line([(24, 12), (24, 33)], fill=255)
        o.line([(36, 14), (28, 33)], fill=255)
        o.line([(22, 38), (22, 43)], fill=255)
        o.line([(26, 38), (26, 43)], fill=255)
    return finish(stalks + [tufts, band], det)

def acorn():
    nut, d = new()
    d.ellipse([12, 16, 36, 40], fill=255)
    d.polygon([(18, 36), (24, 45), (30, 36)], fill=255)
    cap, c = new()
    c.chord([9, 9, 39, 29], 180, 360, fill=255)
    c.rectangle([9, 18, 39, 22], fill=255)
    stem, s = new()
    s.rectangle([22, 3, 26, 11], fill=255)

    def det(o):
        for y in (13, 17):                                # cap crosshatch
            for x in range(12, 38, 4):
                o.point([(x + (y // 4) % 2 * 2, y)], fill=255)
        for x in range(13, 37, 4):
            o.point([(x, 20)], fill=255)
        o.arc([16, 25, 26, 37], 110, 200, fill=255)       # shine
    return finish([nut, cap, stem], det)


def snail():
    body, d = new()
    d.rounded_rectangle([4, 33, 44, 41], radius=4, fill=255)
    d.polygon([(4, 38), (8, 26), (13, 26), (14, 36)], fill=255)    # head up
    shell, s = new()
    s.ellipse([16, 10, 42, 36], fill=255)

    def det(o):
        # spiral on the shell
        pts = []
        for i in range(0, 260):
            a = i * 0.07
            r = 11 - a * 0.95
            if r < 1:
                break
            pts.append((29 + r * math.cos(a), 23 + r * math.sin(a)))
        o.line(pts, fill=255)
        o.line([(9, 26), (6, 17)], fill=255)              # eye stalks
        o.line([(12, 26), (13, 17)], fill=255)
        o.ellipse([5, 15, 7, 17], fill=255)
        o.ellipse([12, 15, 14, 17], fill=255)
        o.point([(9, 31), (10, 32), (11, 32), (12, 31)], fill=255)   # smile
    return finish([body, shell], det)


def steak():
    # a cartoon steak: a meaty blob with a fat rim and a round bone
    m, d = new()
    d.ellipse([4, 10, 38, 38], fill=255)
    d.ellipse([20, 16, 45, 41], fill=255)
    d.ellipse([10, 6, 30, 22], fill=255)
    lean = m.filter(ImageFilter.MinFilter(7))           # the meat inside the fat
    bone, b = new()
    b.ellipse([26, 24, 38, 36], fill=255)

    def det(o):
        o.ellipse([29, 27, 35, 33], outline=255)          # marrow
        o.line([(10, 22), (16, 26)], fill=255)            # marbling
        o.line([(14, 30), (20, 31)], fill=255)
        o.line([(18, 14), (23, 17)], fill=255)
    return finish([m, lean, bone], det)

FOODS = [('bone', bone), ('mouse', mouse), ('milk', milk), ('tuna', tuna),
         ('carrot', carrot), ('kibble', kibble), ('lettuce', lettuce), ('peanut', peanut),
         ('celery', celery), ('acorn', acorn), ('snail', snail), ('steak', steak)]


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
    return "// '%s48', 48x48px (tools/food_gen.py)\nconst unsigned char %s_bitmap [] PROGMEM = {\n%s\n};\n" % (
        name, name, ',\n'.join(rows))


if __name__ == '__main__':
    ims = [(n, f()) for n, f in FOODS]
    for n, im in ims:
        print(xbm(n, im))
    if len(sys.argv) > 1:
        S = 5
        sheet = Image.new('RGB', (4 * (W * S + 16) + 16, 3 * (H * S + 16) + 16), (28, 28, 32))
        for i, (n, im) in enumerate(ims):
            big = im.convert('RGB').resize((W * S, H * S), Image.NEAREST)
            sheet.paste(big, (16 + (i % 4) * (W * S + 16), 16 + (i // 4) * (H * S + 16)))
        sheet.save(sys.argv[1])
