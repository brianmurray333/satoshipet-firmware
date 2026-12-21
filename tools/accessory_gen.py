#!/usr/bin/env python3
"""Draws the shop's hats and accessories as 48x48 one-pixel line drawings in
the same style as the foods (tools/food_gen.py: filled shapes outlined one
pixel wide, details as single lines and points), and prints them as XBM
arrays for satoshi_pet_heltec/shop_icons.h. The smaller versions worn on the
pet are in shop_items.h.

Run: python3 tools/accessory_gen.py [preview.png] > satoshi_pet_heltec/shop_icons.h"""
import math, sys, os
sys.path.insert(0, os.path.dirname(__file__))
from food_gen import new, finish, W, H  # noqa: E402
from PIL import Image, ImageDraw


def rrect(d, box, r):
    d.rounded_rectangle(box, radius=r, fill=255)


def tophat():
    crown, d = new()
    d.rectangle([14, 7, 33, 33], fill=255)
    brim, b = new()
    b.ellipse([4, 30, 43, 40], fill=255)

    def det(o):
        o.line([(15, 26), (32, 26)], fill=255)
        o.line([(15, 29), (32, 29)], fill=255)
        o.line([(17, 10), (17, 22)], fill=255)   # shine
    return finish([brim, crown], det)


def crown():
    m, d = new()
    d.polygon([(7, 37), (7, 14), (16, 24), (24, 9), (32, 24), (41, 14), (41, 37)], fill=255)
    tips, t = new()
    for (x, y) in ((7, 13), (24, 8), (41, 13)):
        t.ellipse([x - 3, y - 3, x + 3, y + 3], fill=255)

    def det(o):
        o.line([(8, 31), (40, 31)], fill=255)
        for x in (15, 24, 33):
            o.ellipse([x - 2, 25, x + 2, 29], outline=255)
    return finish([m, tips], det)


def party():
    m, d = new()
    d.polygon([(24, 8), (9, 41), (39, 41)], fill=255)
    pom, p = new()
    p.ellipse([20, 3, 28, 11], fill=255)

    def det(o):
        for k in range(3):   # stripes up the cone
            y = 17 + k * 8
            o.line([(24 - (y - 8) * 0.45 + 2, y + 4), (24 + (y - 8) * 0.45 - 1, y - 1)], fill=255)
        for (x, y) in ((19, 36), (29, 32), (24, 26)):
            o.point((x, y), fill=255)
    return finish([m, pom], det)


def beanie():
    dome, d = new()
    d.ellipse([8, 9, 40, 37], fill=255)
    cuff, c = new()
    rrect(c, [6, 29, 42, 39], 3)
    pom, p = new()
    p.ellipse([19, 3, 29, 13], fill=255)

    def det(o):
        for x in range(10, 40, 4):
            o.line([(x, 31), (x, 37)], fill=255)
        o.line([(16, 15), (13, 22)], fill=255)   # shine
    return finish([dome, cuff, pom], det)


def cowboy():
    brim, b = new()
    b.ellipse([2, 24, 45, 38], fill=255)
    crown, c = new()
    c.polygon([(12, 31), (13, 14), (18, 9), (24, 13), (30, 9), (35, 14), (36, 31)], fill=255)

    def det(o):
        o.line([(13, 26), (35, 26)], fill=255)   # band
        o.line([(13, 28), (35, 28)], fill=255)
        o.line([(24, 14), (24, 20)], fill=255)   # dent
        o.arc([4, 28, 43, 40], 20, 160, fill=255)  # brim curl
    return finish([brim, crown], det)


def wizard():
    brim, b = new()
    b.ellipse([3, 33, 44, 42], fill=255)
    cone, c = new()
    c.polygon([(12, 37), (21, 14), (26, 5), (34, 3), (29, 9), (36, 37)], fill=255)

    def det(o):
        for (x, y, r) in ((22, 26, 2), (29, 18, 1), (27, 32, 1)):
            o.line([(x - r - 1, y), (x + r + 1, y)], fill=255)
            o.line([(x, y - r - 1), (x, y + r + 1)], fill=255)
        o.arc([12, 30, 36, 40], 200, 340, fill=255)
    return finish([brim, cone], det)


def shades():
    m, d = new()
    for x0 in (4, 26):
        d.polygon([(x0, 16), (x0 + 18, 16), (x0 + 17, 26), (x0 + 13, 31), (x0 + 5, 31), (x0 + 1, 26)], fill=255)
    bridge, b = new()
    b.rectangle([20, 16, 28, 19], fill=255)

    def det(o):
        for x0 in (4, 26):
            o.line([(x0 + 4, 27), (x0 + 9, 19)], fill=255)   # shine
            o.line([(x0 + 7, 28), (x0 + 11, 22)], fill=255)
        o.line([(1, 17), (4, 17)], fill=255)    # arms
        o.line([(44, 17), (47, 17)], fill=255)
    return finish([m, bridge], det)


def heart_shape(d, cx, cy, s):
    d.ellipse([cx - s, cy - s * 0.6, cx, cy + s * 0.4], fill=255)
    d.ellipse([cx, cy - s * 0.6, cx + s, cy + s * 0.4], fill=255)
    d.polygon([(cx - s + 0.5, cy), (cx + s - 0.5, cy), (cx, cy + s * 1.05)], fill=255)


def heartglasses():
    m, d = new()
    heart_shape(d, 13, 21, 10)
    heart_shape(d, 35, 21, 10)
    bridge, b = new()
    b.rectangle([22, 17, 26, 19], fill=255)

    def det(o):
        for cx in (13, 35):
            o.line([(cx - 6, 18), (cx - 4, 15)], fill=255)   # shine
        o.line([(0, 17), (3, 17)], fill=255)
        o.line([(45, 17), (47, 17)], fill=255)
    return finish([m, bridge], det)


def bowtie():
    m, d = new()
    d.polygon([(4, 12), (22, 20), (22, 28), (4, 36)], fill=255)
    d.polygon([(44, 12), (26, 20), (26, 28), (44, 36)], fill=255)
    knot, k = new()
    rrect(k, [19, 17, 29, 31], 2)

    def det(o):
        o.line([(9, 18), (17, 22)], fill=255)    # folds
        o.line([(9, 30), (17, 26)], fill=255)
        o.line([(39, 18), (31, 22)], fill=255)
        o.line([(39, 30), (31, 26)], fill=255)
    return finish([m, knot], det)


def scarf():
    wrap, w = new()
    rrect(w, [6, 10, 42, 22], 5)
    tail, t = new()
    t.polygon([(27, 18), (37, 18), (39, 40), (29, 40)], fill=255)

    def det(o):
        for x in range(12, 40, 6):   # stripes
            o.line([(x, 11), (x - 3, 21)], fill=255)
        o.line([(28, 27), (37, 27)], fill=255)
        o.line([(29, 33), (38, 33)], fill=255)
        for x in range(29, 40, 2):   # fringe
            o.line([(x, 41), (x, 44)], fill=255)
    return finish([wrap, tail], det)


def santa():
    cone, c = new()
    c.polygon([(9, 33), (15, 15), (23, 8), (32, 8), (38, 14), (41, 24), (36, 22), (30, 17), (36, 33)], fill=255)
    fur, f = new()
    rrect(f, [5, 30, 41, 39], 4)
    pom, p = new()
    p.circle((40, 27), 5, fill=255)

    def det(o):
        for x in range(9, 40, 5):
            o.point((x, 34), fill=255)
            o.point((x + 2, 36), fill=255)
        o.line([(18, 18), (15, 25)], fill=255)   # shine
    return finish([cone, fur, pom], det)


ITEMS = [("tophat", tophat), ("crown", crown), ("party", party), ("beanie", beanie),
         ("cowboy", cowboy), ("wizard", wizard), ("shades", shades),
         ("heartglasses", heartglasses), ("bowtie", bowtie), ("scarf", scarf)]
# Monthly items (only in the shop in their month)
MONTHLY = [("santa", santa)]


def xbm(img):
    out = []
    for y in range(H):
        for bx in range(W // 8):
            v = 0
            for i in range(8):
                if img.getpixel((bx * 8 + i, y)):
                    v |= 1 << i
            out.append(v)
    return out


def main():
    imgs = [(n, f()) for n, f in ITEMS]
    if len(sys.argv) > 1:
        S = 4
        sheet = Image.new('L', (len(imgs) * 52 * S, 52 * S), 40)
        for k, (_, im) in enumerate(imgs):
            sheet.paste(im.resize((W * S, H * S), Image.NEAREST), (k * 52 * S, 0))
        sheet.save(sys.argv[1])
    print("#ifndef SHOP_ICONS_H\n#define SHOP_ICONS_H\n\n#include <Arduino.h>\n")
    print("// The shop's hats and accessories as 48x48 pictures, drawn like the foods")
    print("// (tools/accessory_gen.py). XBM rows, LSB = leftmost pixel.\n")
    for n, im in imgs:
        b = xbm(im)
        rows = ",\n".join("\t" + ", ".join("0x%02x" % x for x in b[i:i + 16]) for i in range(0, len(b), 16))
        print(f"static const unsigned char shop_icon_{n} [] PROGMEM = {{\n{rows}\n}};\n")
    print("struct ShopIcon { const char *id; const unsigned char *bits; };")
    print("static const ShopIcon SHOP_ICONS[] = {")
    for n, _ in imgs:
        print(f'  {{"{n}", shop_icon_{n}}},')
    print("};\nstatic const int SHOP_ICON_COUNT = sizeof(SHOP_ICONS) / sizeof(SHOP_ICONS[0]);\n\n#endif")


if __name__ == "__main__":
    main()
