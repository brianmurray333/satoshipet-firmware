#!/usr/bin/env python3
"""The Ambassador rosette (the referral reward, never sold): the version worn
on the pet (an outline to draw plus a mask to clear first, like
shop_items.h) and a 48x48 picture for the Shop list. Each has a blank window
in the middle where the firmware draws the kid's referral count in lit
pixels (referral_logic.h: the 3x5 font, 1 px gaps, "99+" over 99; doubled on
the Shop picture).

Run: python3 tools/ambassador_gen.py > /tmp/amb.h, then copy the arrays into
shop_items.h (worn) and shop_icons.h (picture). With --check it only prints
the art as text."""
import math as m
import sys


def fill_poly(pts, w, h):
    """pixel centres inside a polygon"""
    out = set()
    for y in range(h):
        for x in range(w):
            px, py = x + 0.5, y + 0.5
            inside = False
            j = len(pts) - 1
            for i in range(len(pts)):
                xi, yi = pts[i]
                xj, yj = pts[j]
                if (yi > py) != (yj > py) and px < (xj - xi) * (py - yi) / (yj - yi) + xi:
                    inside = not inside
                j = i
            if inside:
                out.add((x, y))
    return out


def edge(region):
    return {(x, y) for (x, y) in region
            if any((x + dx, y + dy) not in region for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)))}


def rosette(W, H, cx, cy, petal_at, petal_r, disc_r, ring, tail_top, tail_w, tail_x, tail_lean, notch):
    """A scalloped award rosette: 12 petals round a disc with an inner ring,
    and two ribbon tails with V-cut ends. Returns on, mask (rows of 0/1)."""
    on = [[0] * W for _ in range(H)]
    mask = [[0] * W for _ in range(H)]

    def put(x, y, lit):
        if 0 <= y < H and 0 <= x < W:
            mask[y][x] = 1
            on[y][x] = 1 if lit else 0

    for x0, lean in ((tail_x[0], -1), (tail_x[1], 1)):
        poly = [(x0, tail_top), (x0 + tail_w, tail_top), (x0 + tail_w + lean * tail_lean, H),
                (x0 + tail_w / 2 + lean * tail_lean, H - notch), (x0 + lean * tail_lean, H)]
        reg = fill_poly(poly, W, H)
        e = edge(reg)
        for (x, y) in reg:
            put(x, y, (x, y) in e or (x - x0 - lean * (y - tail_top) * tail_lean // (H - tail_top)) == tail_w // 2)
    petals = set()
    for k in range(12):
        a = 2 * m.pi * k / 12
        px, py = cx + petal_at * m.cos(a), cy + petal_at * m.sin(a)
        for y in range(H):
            for x in range(W):
                if m.hypot(x - px, y - py) <= petal_r:
                    petals.add((x, y))
    disc = {(x, y) for y in range(H) for x in range(W) if m.hypot(x - cx, y - cy) <= disc_r}
    reg = petals | disc
    e = edge(reg)
    for (x, y) in reg:
        d = m.hypot(x - cx, y - cy)
        put(x, y, (x, y) in e or ring[0] < d <= ring[1])
    return on, mask


# Worn: 23x27, the number window (11x5) at (6, 8)
WORN = dict(W=23, H=27, cx=11, cy=10.5, petal_at=8.3, petal_r=2.6, disc_r=8.4, ring=(6.4, 7.4),
            tail_top=15, tail_w=4, tail_x=(7, 12), tail_lean=2, notch=3)
WORN_WIN = (6, 8)
# The Shop picture: 48x48, the doubled number (up to 22x10) centred on (24, 20)
ICON = dict(W=48, H=48, cx=23.5, cy=19.5, petal_at=15.6, petal_r=4.4, disc_r=15.8, ring=(12.4, 13.4),
            tail_top=30, tail_w=8, tail_x=(14, 25), tail_lean=3, notch=5)
ICON_TEXT_CENTRE = (24, 20)


def xbm(rows):
    w = len(rows[0])
    out = []
    for r in rows:
        for b in range(0, w, 8):
            v = 0
            for i in range(8):
                if b + i < w and r[b + i]:
                    v |= 1 << i
            out.append(v)
    return out


def arr(name, data, per_line=0):
    s = ', '.join('0x%02x' % v for v in data)
    return 'static const uint8_t %s[] PROGMEM = {%s};' % (name, s)


def show(on, mask):
    for y in range(len(on)):
        print(''.join('#' if on[y][x] else ('.' if mask[y][x] else ' ') for x in range(len(on[0]))))


if __name__ == '__main__':
    won, wmask = rosette(**WORN)
    ion, imask = rosette(**ICON)
    if '--check' in sys.argv:
        show(won, wmask)
        print()
        show(ion, imask)
        sys.exit()
    print(arr('SHOP_AMBASSADOR_ON', xbm(won)))
    print(arr('SHOP_AMBASSADOR_MASK', xbm(wmask)))
    # The picture is drawn with drawXbm (lit pixels only): its outline and ring
    print(arr('shop_icon_ambassador', xbm(ion)).replace('uint8_t', 'unsigned char'))
