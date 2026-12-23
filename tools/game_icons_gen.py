#!/usr/bin/env python3
"""Draws the menu icons for Pong and Sat Fighter (28x28, the same box as the
other menu pictures) and Sat Fighter's power-ups (10x10), and writes
satoshi_pet_heltec/game_icons.h (XBM: 1 bit a pixel, LSB = leftmost pixel,
rows padded to whole bytes). Every frame is also written there as ASCII art
in a comment ('#' = lit), so the website can copy the pixels.

  Pong:        a court with a wall top and bottom, a dotted net, a paddle
               each side and the ball going back and forth (8 frames)
  Sat Fighter: a pet shooting a sat to the right, a lightning bolt above
               (6 frames). A placeholder until a pet-style design is picked:
               replace fighter_frame() (any frame count, 28x28) and rerun;
               the firmware only uses SATFIGHTER_ICON / SATFIGHTER_ICON_FRAMES.
  Power-ups:   a lightning bolt and a shield

Run: python3 tools/game_icons_gen.py [preview.png]"""
import os, sys

W = H = 28

# The 16x16 game pet (pet_sprites_simple.h, game_character_bitmap)
PET = [
    "................",
    "................",
    "................",
    "........########",
    ".##......######.",
    ".#.......######.",
    "##......########",
    ".#......#######.",
    ".##.###########.",
    "...##########...",
    "...##########...",
    "...##########...",
    "...####..#..#...",
    "...#..#..#..#...",
    "...#..#..#..#...",
    "................",
]

# An 8x8 sat (display_assets.h, bitcoin_spin_frames[0])
SAT = [0x3c, 0x42, 0x99, 0xa5, 0xa5, 0x99, 0x42, 0x3c]

BOLT = [
    "....###.",
    "...###..",
    "..###...",
    ".######.",
    "...###..",
    "..###...",
    ".##.....",
    "#.......",
]

POWER_BOLT = [
    "......##..",
    ".....##...",
    "....##....",
    "...##.....",
    "..#######.",
    ".#######..",
    ".....##...",
    "....##....",
    "...##.....",
    "..##......",
]

POWER_SHIELD = [
    "..######..",
    ".#......#.",
    "#..####..#",
    "#.#....#.#",
    "#.#....#.#",
    "#..#..#..#",
    ".#..##..#.",
    ".#......#.",
    "..#....#..",
    "...####...",
]


def blank(w=W, h=H):
    return [[0] * w for _ in range(h)]


def put(g, x, y):
    if 0 <= y < len(g) and 0 <= x < len(g[0]):
        g[y][x] = 1


def rect(g, x, y, w, h):
    for j in range(h):
        for i in range(w):
            put(g, x + i, y + j)


def art(g, rows, x, y):
    for j, r in enumerate(rows):
        for i, c in enumerate(r):
            if c == '#':
                put(g, x + i, y + j)


def pong_frame(k):
    g = blank()
    for x in range(1, 27):          # walls
        put(g, x, 3)
        put(g, x, 24)
    for y in range(6, 23, 4):       # the net
        put(g, 13, y)
        put(g, 13, y + 1)
        put(g, 14, y)
        put(g, 14, y + 1)
    bx = [5, 9, 13, 17, 20, 16, 12, 8][k]
    by = [12, 8, 5, 8, 12, 16, 20, 16][k]
    lc = [13, 12, 11, 10, 10, 11, 12, 13][k]   # paddle middles (the ball's at 13 when hit)
    rc = [11, 11, 12, 12, 13, 13, 12, 12][k]
    rect(g, 2, lc - 4, 2, 8)
    rect(g, 24, rc - 4, 2, 8)
    # the net doesn't show through the ball
    for j in range(3):
        for i in range(3):
            put(g, bx + i, by + j)
    return g


def fighter_frame(k):
    g = blank()
    for x in range(0, 28):          # ground
        put(g, x, 27)
    recoil = 1 if k == 0 else 0
    art(g, PET, -recoil, 12)
    art(g, BOLT, 20, 1 if k % 2 == 0 else 2)
    if k < 5:
        cx = 16 + k
        for j, row in enumerate(SAT):
            for i in range(8):
                if (row >> i) & 1:
                    put(g, cx + i, 16 + j)
        # a speed line behind it, clear of the pet
        for i in range(k + 1):
            put(g, cx - 2 - i, 19)
            put(g, cx - 2 - i, 20)
    else:
        # it hit something off to the right: a little burst
        for (dx, dy) in ((0, 0), (-2, -2), (2, -2), (-2, 2), (2, 2), (0, -3), (0, 3), (-3, 0), (3, 0)):
            put(g, 24 + dx, 20 + dy)
    return g


def xbm(g):
    w, h = len(g[0]), len(g)
    out = []
    for y in range(h):
        for bx in range(0, (w + 7) // 8 * 8, 8):
            v = 0
            for k in range(8):
                if bx + k < w and g[y][bx + k]:
                    v |= 1 << k
            out.append(v)
    return out


def ascii(g, indent='//   '):
    return '\n'.join(indent + ''.join('#' if c else '.' for c in row) for row in g)


def carray(name, frames, w, h):
    n = len(xbm(frames[0]))
    s = f'static const unsigned char {name}[{len(frames)}][{n}] PROGMEM = {{\n'
    for f in frames:
        s += '  {' + ', '.join(f'0x{v:02x}' for v in xbm(f)) + '},\n'
    return s + '};\n'


if __name__ == '__main__':
    pong = [pong_frame(k) for k in range(8)]
    fighter = [fighter_frame(k) for k in range(6)]
    bolt, shield = blank(10, 10), blank(10, 10)
    art(bolt, POWER_BOLT, 0, 0)
    art(shield, POWER_SHIELD, 0, 0)
    here = os.path.dirname(os.path.abspath(__file__))
    path = os.path.join(here, '..', 'satoshi_pet_heltec', 'game_icons.h')
    with open(path, 'w') as f:
        f.write('// Generated by tools/game_icons_gen.py: the menu pictures for Pong and\n')
        f.write('// Sat Fighter (28x28, like the others in menu_icons.cpp) and Sat\n')
        f.write("// Fighter's power-ups (10x10). XBM: 1 bit a pixel, LSB = leftmost\n")
        f.write('// pixel, rows padded to whole bytes. Each frame is also below as ASCII\n')
        f.write("// art ('#' = lit) for copying the pixels elsewhere (the website).\n")
        f.write('#pragma once\n#include <Arduino.h>\n\n')
        f.write('#define GAME_ICON_W 28\n#define GAME_ICON_H 28\n#define SF_POWER_ICON 10\n\n')
        f.write(f'// Pong: {len(pong)} frames, ~120 ms each. Frame 0:\n{ascii(pong[0])}\n')
        f.write('#define PONG_ICON_FRAMES 8\n')
        f.write(carray('PONG_ICON', pong, W, H) + '\n')
        f.write(f'// Sat Fighter (placeholder design): {len(fighter)} frames, ~110 ms each. Frame 2:\n{ascii(fighter[2])}\n')
        f.write(f'#define SATFIGHTER_ICON_FRAMES {len(fighter)}\n')
        f.write(carray('SATFIGHTER_ICON', fighter, W, H) + '\n')
        f.write(f'// Lightning bolt power-up:\n{ascii(bolt)}\n')
        f.write('static const unsigned char SF_BOLT_ICON[] PROGMEM = {' + ', '.join(f'0x{v:02x}' for v in xbm(bolt)) + '};\n')
        f.write(f'// Shield power-up:\n{ascii(shield)}\n')
        f.write('static const unsigned char SF_SHIELD_ICON[] PROGMEM = {' + ', '.join(f'0x{v:02x}' for v in xbm(shield)) + '};\n')
    print('wrote', os.path.normpath(path))
    if len(sys.argv) > 1:
        from PIL import Image
        frames = pong + fighter
        im = Image.new('1', (len(frames) * (W + 2), H), 0)
        for n, g in enumerate(frames):
            for y in range(H):
                for x in range(W):
                    if g[y][x]:
                        im.putpixel((n * (W + 2) + x, y), 1)
        im.resize((im.width * 6, im.height * 6), Image.NEAREST).save(sys.argv[1])
