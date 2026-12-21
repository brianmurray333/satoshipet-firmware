#!/usr/bin/env python3
"""The shop's monthly items, drawn once at any size: a 48x48 picture for the
Shop list (the same one-pixel line style as the foods, tools/food_gen.py) and
a smaller version worn on the pet (an outline to draw plus a mask to clear
first, like shop_items.h). Each item is filled shapes outlined one pixel wide,
details drawn as single lines and points on top, in 48x48 coordinates scaled
by s.

Run: python3 tools/monthly_gen.py [preview.png] > satoshi_pet_heltec/shop_monthly.h"""
import math, sys
from PIL import Image, ImageDraw, ImageChops, ImageFilter


class SD:
    """ImageDraw with every coordinate multiplied by s"""
    def __init__(self, im, s):
        self.d, self.s = ImageDraw.Draw(im), s

    def _xy(self, pts):
        return [(x * self.s, y * self.s) for (x, y) in pts]

    def _box(self, b):
        x0, y0, x1, y1 = b
        return [x0 * self.s, y0 * self.s, x1 * self.s, y1 * self.s]

    def ellipse(self, b, **k): self.d.ellipse(self._box(b), **k)
    def rectangle(self, b, **k): self.d.rectangle(self._box(b), **k)
    def rrect(self, b, r): self.d.rounded_rectangle(self._box(b), radius=max(1, r * self.s), fill=255)
    def polygon(self, pts, **k): self.d.polygon(self._xy(pts), **k)
    def line(self, pts, **k): self.d.line(self._xy(pts), **k)
    def point(self, p, **k): self.d.point(self._xy([p]), **k)
    def arc(self, b, a0, a1, **k): self.d.arc(self._box(b), a0, a1, **k)
    def circle(self, c, r, **k): self.ellipse([c[0] - r, c[1] - r, c[0] + r, c[1] + r], **k)


def outline(mask):
    return ImageChops.subtract(mask, mask.filter(ImageFilter.MinFilter(3)))


class Item:
    def __init__(self, s):
        self.s, self.n = s, max(8, int(round(48 * s)))
        self.shapes = []

    def shape(self):
        im = Image.new('L', (self.n, self.n), 0)
        self.shapes.append(im)
        return SD(im, self.s)

    def done(self, details=None):
        out = Image.new('L', (self.n, self.n), 0)
        mask = Image.new('L', (self.n, self.n), 0)
        for m in self.shapes:
            out = ImageChops.add(ImageChops.subtract(out, m), outline(m))
            mask = ImageChops.lighter(mask, m)
        if details:
            details(SD(out, self.s))
        th = lambda v: 255 if v > 127 else 0
        return out.point(th), mask.point(th)


def star(d, cx, cy, r, **k):
    pts = []
    for i in range(10):
        a = -math.pi / 2 + i * math.pi / 5
        rr = r if i % 2 == 0 else r * 0.45
        pts.append((cx + rr * math.cos(a), cy + rr * math.sin(a)))
    d.polygon(pts, **k)


def santa(s):
    it = Item(s)
    it.shape().polygon([(9, 33), (15, 15), (23, 8), (32, 8), (38, 14), (41, 24), (36, 22), (30, 17), (36, 33)], fill=255)
    it.shape().rrect([5, 30, 41, 39], 4)
    it.shape().circle((40, 27), 5, fill=255)

    def det(o):
        for x in range(9, 40, 5):
            o.point((x, 34), fill=255)
            o.point((x + 2, 36), fill=255)
        o.line([(18, 18), (15, 25)], fill=255)
    return it.done(det)


def newyear(s):
    it = Item(s)
    it.shape().polygon([(24, 11), (12, 40), (36, 40)], fill=255)
    it.shape().rrect([9, 36, 39, 42], 2)
    star(it.shape(), 24, 8, 6, fill=255)

    def det(o):
        o.line([(19, 30), (29, 22)], fill=255)          # glitter stripes
        o.line([(16, 36), (32, 28)], fill=255)
        for (x, y) in ((22, 20), (27, 33), (18, 33), (25, 26)):
            o.point((x, y), fill=255)
        o.line([(13, 39), (6, 45)], fill=255)           # streamers
        o.line([(35, 39), (42, 45)], fill=255)
        for (x, y) in ((8, 30), (40, 30), (6, 38), (42, 37)):
            o.point((x, y), fill=255)
    return it.done(det)


def rose(s):
    it = Item(s)
    it.shape().polygon([(23, 44), (25, 44), (27, 22), (25, 22)], fill=255)        # stem
    it.shape().polygon([(26, 34), (36, 28), (34, 34), (27, 37)], fill=255)       # leaf
    it.shape().polygon([(15, 10), (20, 5), (28, 4), (34, 9), (35, 18), (30, 24), (20, 24), (14, 18)], fill=255)

    def det(o):
        o.arc([19, 8, 31, 20], 200, 520, fill=255)       # the spiral of petals
        o.arc([22, 11, 28, 17], 0, 300, fill=255)
        o.line([(15, 13), (20, 16)], fill=255)
        o.line([(34, 13), (30, 16)], fill=255)
        o.line([(28, 31), (33, 30)], fill=255)
    return it.done(det)


def shamrock_leaf(d, cx, cy, r):
    for (dx, dy) in ((0, -r), (-r, r * 0.4), (r, r * 0.4)):
        d.circle((cx + dx * 0.8, cy + dy * 0.8), r * 0.8, fill=255)


def shamrock(s):
    it = Item(s)
    it.shape().ellipse([3, 32, 45, 42], fill=255)       # brim
    it.shape().polygon([(13, 37), (15, 9), (33, 9), (35, 37)], fill=255)
    it.shape().rectangle([14, 27, 34, 32], fill=255)     # band
    it.shape().rectangle([20, 26, 27, 33], fill=255)     # buckle
    shamrock_leaf(it.shape(), 30, 17, 3.5)

    def det(o):
        o.rectangle([22, 28, 25, 31], fill=0)
        o.line([(30, 20), (31, 24)], fill=255)
        o.line([(17, 12), (17, 22)], fill=255)
    return it.done(det)


def bunnyears(s):
    it = Item(s)
    it.shape().ellipse([8, 2, 20, 34], fill=255)
    it.shape().ellipse([28, 2, 40, 34], fill=255)
    it.shape().rrect([4, 30, 44, 38], 4)                 # headband

    def det(o):
        o.ellipse([11, 7, 17, 28], outline=255)
        o.ellipse([31, 7, 37, 28], outline=255)
    return it.done(det)


def flowercrown(s):
    it = Item(s)
    it.shape().arc([4, 18, 44, 44], 200, 340, fill=255, width=max(1, int(round(3 * s))))
    for (cx, cy) in ((8, 30), (16, 23), (24, 21), (32, 23), (40, 30)):
        d = it.shape()
        for k in range(5):
            a = k * 2 * math.pi / 5 - math.pi / 2
            d.circle((cx + 3 * math.cos(a), cy + 3 * math.sin(a)), 2.4, fill=255)

    def det(o):
        for (cx, cy) in ((8, 30), (16, 23), (24, 21), (32, 23), (40, 30)):
            o.point((cx, cy), fill=255)
    return it.done(det)


def sunhat(s):
    it = Item(s)
    it.shape().ellipse([1, 26, 47, 40], fill=255)
    it.shape().ellipse([13, 12, 35, 36], fill=255)
    it.shape().rectangle([13, 26, 35, 31], fill=255)     # ribbon
    it.shape().polygon([(34, 27), (41, 23), (41, 33)], fill=255)  # bow tails

    def det(o):
        o.arc([4, 30, 44, 42], 20, 160, fill=255)
        o.line([(18, 16), (16, 22)], fill=255)
    return it.done(det)


def starglasses(s):
    it = Item(s)
    star(it.shape(), 12, 22, 11, fill=255)
    star(it.shape(), 36, 22, 11, fill=255)
    it.shape().rectangle([20, 19, 28, 21], fill=255)

    def det(o):
        o.line([(9, 21), (12, 17)], fill=255)
        o.line([(33, 21), (36, 17)], fill=255)
        o.line([(0, 19), (2, 19)], fill=255)
        o.line([(46, 19), (47, 19)], fill=255)
    return it.done(det)


def snorkel(s):
    it = Item(s)
    it.shape().rrect([38, 2, 44, 30], 3)                 # the tube, up the side
    it.shape().rrect([4, 18, 42, 34], 7)                 # the mask

    def det(o):
        o.rrect([8, 21, 38, 31], 5)
        o.d.rounded_rectangle(o._box([9, 22, 37, 30]), radius=max(1, 4 * o.s), fill=0)
        o.line([(12, 29), (17, 23)], fill=255)          # shine
        o.line([(0, 25), (4, 25)], fill=255)            # strap
        o.line([(38, 6), (44, 6)], fill=255)            # mouthpiece band
    return it.done(det)


def schoolcap(s):
    it = Item(s)
    it.shape().polygon([(26, 30), (46, 30), (46, 35), (28, 35)], fill=255)   # the bill, to the side
    it.shape().ellipse([4, 10, 32, 44], fill=255)
    it.shape().rectangle([4, 28, 32, 36], fill=255)

    def det(o):
        o.line([(18, 11), (18, 28)], fill=255)          # panel seams
        o.arc([8, 12, 28, 40], 200, 250, fill=255)
        o.circle((18, 11), 1.5, fill=255)                # the button
        o.line([(5, 32), (31, 32)], fill=255)
    return it.done(det)


def witch(s):
    it = Item(s)
    it.shape().ellipse([2, 34, 46, 43], fill=255)
    it.shape().polygon([(12, 38), (20, 18), (26, 6), (33, 2), (29, 9), (36, 38)], fill=255)
    it.shape().rectangle([14, 30, 34, 35], fill=255)     # band
    it.shape().rectangle([21, 29, 27, 36], fill=255)     # buckle

    def det(o):
        o.rectangle([23, 31, 25, 34], fill=0)
        o.arc([10, 34, 38, 41], 200, 340, fill=255)
    return it.done(det)


def leafscarf(s):
    it = Item(s)
    it.shape().rrect([6, 10, 42, 22], 5)
    it.shape().polygon([(27, 18), (37, 18), (39, 40), (29, 40)], fill=255)

    def det(o):
        for cx in (12, 20, 28, 36):                      # little leaves
            o.ellipse([cx - 2, 13, cx + 2, 19], outline=255)
            o.line([(cx, 13), (cx, 19)], fill=255)
        o.ellipse([31, 25, 35, 32], outline=255)
        for x in range(30, 40, 2):
            o.line([(x, 41), (x, 44)], fill=255)
    return it.done(det)


# id, name on the pet, wear, worn scale, dx, dy (as in shop_items.h)
ITEMS = [
    ("santa", "Santa hat", "WEAR_HEAD", 0.72, 0, 0, santa),
    ("newyear", "New Year", "WEAR_HEAD", 0.62, 0, 0, newyear),
    ("rose", "Rose", "WEAR_HEAD", 0.42, 11, 0, rose),
    ("shamrock", "Shamrock", "WEAR_HEAD", 0.64, 0, 0, shamrock),
    ("bunnyears", "Bunny ears", "WEAR_HEAD", 0.62, 0, 0, bunnyears),
    ("flowercrown", "Flowers", "WEAR_HEAD", 0.66, 0, 0, flowercrown),
    ("sunhat", "Sun hat", "WEAR_HEAD", 0.70, 0, 0, sunhat),
    ("starglasses", "Stars", "WEAR_EYES", 0.74, 0, -3, starglasses),
    ("snorkel", "Snorkel", "WEAR_EYES", 0.70, 0, -12, snorkel),
    ("schoolcap", "School cap", "WEAR_HEAD", 0.66, 2, 0, schoolcap),
    ("witch", "Witch hat", "WEAR_HEAD", 0.70, 0, 0, witch),
    ("leafscarf", "Leaf scarf", "WEAR_NECK", 0.80, 4, -6, leafscarf),
]


def bits(img):
    w, h = img.size
    rb = (w + 7) // 8
    out = []
    for y in range(h):
        for bx in range(rb):
            v = 0
            for i in range(8):
                x = bx * 8 + i
                if x < w and img.getpixel((x, y)):
                    v |= 1 << i
            out.append(v)
    return out


def crop(on, mask):
    box = mask.getbbox() or (0, 0, 1, 1)
    return on.crop(box), mask.crop(box)


def arr(name, b):
    rows = ",\n".join("\t" + ", ".join("0x%02x" % x for x in b[i:i + 16]) for i in range(0, len(b), 16))
    return f"static const uint8_t {name}[] PROGMEM = {{\n{rows}\n}};\n"


def main():
    icons = [(i[0], i[-1](1.0)[0]) for i in ITEMS]
    worn = []
    for (iid, name, wear, ws, dx, dy, f) in ITEMS:
        on, mask = crop(*f(ws))
        worn.append((iid, name, wear, dx, dy, on, mask))
    if len(sys.argv) > 1:
        S = 4
        sheet = Image.new('L', (len(ITEMS) * 52 * S, 2 * 52 * S), 40)
        for k, (_, im) in enumerate(icons):
            sheet.paste(im.resize((48 * S, 48 * S), Image.NEAREST), (k * 52 * S, 0))
        for k, (_, _, _, _, _, on, mask) in enumerate(worn):
            g = Image.new('L', mask.size, 0)
            g.paste(90, mask=mask)
            g.paste(255, mask=on)
            sheet.paste(g.resize((g.width * S, g.height * S), Image.NEAREST), (k * 52 * S, 52 * S))
        sheet.save(sys.argv[1])
    print("// The shop's monthly items (tools/monthly_gen.py): a 48x48 picture for the")
    print("// Shop list and a worn version (outline + mask, like shop_items.h).")
    print("#ifndef SHOP_MONTHLY_H\n#define SHOP_MONTHLY_H\n\n#include <Arduino.h>\n#include \"shop_items.h\"\n#include \"shop_icons.h\"\n")
    for iid, im in icons:
        print(arr(f"shop_icon_{iid}", bits(im)).replace("static const uint8_t", "static const unsigned char"))
    for (iid, _, _, _, _, on, mask) in worn:
        print(arr(f"SHOP_{iid.upper()}_ON", bits(on)))
        print(arr(f"SHOP_{iid.upper()}_MASK", bits(mask)))
    print("static const ShopIcon MONTHLY_ICONS[] = {")
    for iid, _ in icons:
        print(f'  {{"{iid}", shop_icon_{iid}}},')
    print("};")
    print("static const ShopItemArt MONTHLY_ART[] = {")
    for (iid, name, wear, dx, dy, on, mask) in worn:
        print(f'  {{"{iid}", "{name}", {on.width}, {on.height}, {wear}, {dx}, {dy}, SHOP_{iid.upper()}_ON, SHOP_{iid.upper()}_MASK}},')
    print("};")
    print("static const int MONTHLY_COUNT = sizeof(MONTHLY_ART) / sizeof(MONTHLY_ART[0]);\n\n#endif")


if __name__ == "__main__":
    main()
