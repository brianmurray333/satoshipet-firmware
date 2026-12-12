#!/usr/bin/env python3
"""Draws the panda's foods (berries, fish, bamboo) as 48x48 one-pixel line
drawings in the style of the other foods, and prints them as XBM arrays
(1 bit, LSB first, 6 bytes a row) for satoshi_pet_heltec/food_bitmaps.h.
Run: python3 tools/panda_food_gen.py [preview.png]"""
import sys
from PIL import Image, ImageDraw

W = H = 48

def berries(d):
    # Three round berries in a cluster, each with a shine, on a leafy stem
    for cx, cy, r in ((16, 31, 8), (31, 31, 8), (24, 21, 8)):
        d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=0, outline=1)
        d.point([(cx - 3, cy - 4), (cx - 4, cy - 3), (cx - 3, cy - 3)], fill=1)  # shine
        d.point([(cx + 2, cy + 3)], fill=1)                                       # seed
    d.line([(24, 13), (25, 8)], fill=1)                 # stem
    d.polygon([(25, 9), (31, 4), (37, 6), (31, 10)], outline=1)   # leaf right
    d.line([(26, 9), (34, 6)], fill=1)                  # its vein
    d.polygon([(24, 9), (18, 5), (13, 7), (18, 11)], outline=1)   # leaf left
    d.line([(23, 9), (15, 7)], fill=1)

def fish(d):
    # A fish facing left: body, tail, fins, eye, gill and a few scales
    d.ellipse([6, 15, 34, 33], outline=1)
    d.polygon([(33, 24), (43, 15), (40, 24), (43, 33)], outline=1)   # tail
    d.polygon([(17, 16), (22, 10), (27, 16)], outline=1)             # top fin
    d.line([(20, 32), (23, 36), (26, 32)], fill=1)                   # bottom fin
    d.ellipse([11, 20, 14, 23], fill=1)                              # eye
    d.arc([12, 17, 22, 31], -60, 60, fill=1)                         # gill
    for x in (24, 29):
        d.arc([x - 3, 20, x + 1, 25], -70, 70, fill=1)               # scales
        d.arc([x - 3, 24, x + 1, 29], -70, 70, fill=1)
    d.line([(7, 25), (9, 26)], fill=1)                               # smile

def bamboo(d):
    # Two stalks with joints, and leaves sprouting from the joints
    for x0, top, joints in ((13, 5, (14, 26, 38)), (26, 11, (20, 32))):
        d.rectangle([x0, top, x0 + 6, 43], outline=1)
        for j in joints:
            d.line([(x0 - 1, j), (x0 + 7, j)], fill=1)
            d.line([(x0 - 1, j + 1), (x0 + 7, j + 1)], fill=1)
    # leaves: long thin points from the joints
    d.polygon([(19, 14), (25, 6), (35, 3), (27, 11)], outline=1)
    d.line([(20, 13), (33, 4)], fill=1)
    d.polygon([(33, 20), (38, 14), (45, 12), (40, 19)], outline=1)
    d.line([(34, 19), (44, 13)], fill=1)
    d.polygon([(13, 26), (8, 20), (2, 18), (6, 24)], outline=1)
    d.line([(12, 25), (3, 19)], fill=1)

FOODS = [('berries', berries), ('fish', fish), ('bamboo', bamboo)]

def draw(fn):
    im = Image.new('1', (W, H), 0)
    fn(ImageDraw.Draw(im))
    return im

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
    rows = []
    for i in range(0, len(out), 16):
        rows.append('\t' + ', '.join('0x%02x' % v for v in out[i:i + 16]) + ', ')
    return "// '%s48', 48x48px (tools/panda_food_gen.py)\nconst unsigned char %s_bitmap [] PROGMEM = {\n%s\n};\n" % (
        name, name, '\n'.join(rows).rstrip(', '))

if __name__ == '__main__':
    ims = [(n, draw(f)) for n, f in FOODS]
    for n, im in ims:
        print(xbm(n, im))
    if len(sys.argv) > 1:
        S = 6
        sheet = Image.new('RGB', (len(ims) * (W * S + 20), H * S + 20), (28, 28, 32))
        for i, (n, im) in enumerate(ims):
            big = im.convert('RGB').resize((W * S, H * S), Image.NEAREST)
            sheet.paste(big, (10 + i * (W * S + 20), 10))
        sheet.save(sys.argv[1])
