"""Draw the owl, panda, fox and bear pet sprites (60x51, 1-bit) in the style of the
existing cat and dog: a bold 2-3 px outline, face forward, simple face.
Writes satoshi_pet_heltec/new_pet_sprites.h (XBM, PROGMEM, LSB first) and,
with --preview DIR, a PNG sheet of every frame.

  python3 tools/new_pets_gen.py [--preview DIR]
"""
import os, sys
from PIL import Image, ImageDraw, ImageOps

W, H = 60, 51
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "satoshi_pet_heltec", "new_pet_sprites.h")


def canvas():
    im = Image.new("1", (W, H), 0)
    return im, ImageDraw.Draw(im)


# ---- shared faces --------------------------------------------------------
def eyes_on_white(d, frame, lx, rx, ey):
    """Eyes drawn in white on black (fox, bear)."""
    if frame == "blink":
        for x in (lx, rx): d.line([x - 3, ey, x + 3, ey], fill=1, width=2)
    elif frame == "happy":
        for x in (lx, rx): d.line([x - 3, ey + 1, x, ey - 2, x + 3, ey + 1], fill=1, width=2)
    elif frame in ("sad", "sad2"):
        d.ellipse([lx - 2, ey, lx + 2, ey + 4], fill=1); d.ellipse([rx - 2, ey, rx + 2, ey + 4], fill=1)
        d.line([lx - 5, ey - 2, lx + 3, ey - 4], fill=1, width=2); d.line([rx - 3, ey - 4, rx + 5, ey - 2], fill=1, width=2)
        ty = ey + (7 if frame == "sad" else 11)
        d.ellipse([lx - 4, ty, lx - 2, ty + 4], fill=1)
    elif frame == "dead":
        for x in (lx, rx):
            d.line([x - 3, ey - 3, x + 3, ey + 3], fill=1, width=2); d.line([x - 3, ey + 3, x + 3, ey - 3], fill=1, width=2)
    else:
        d.ellipse([lx - 2, ey - 3, lx + 2, ey + 3], fill=1); d.ellipse([rx - 2, ey - 3, rx + 2, ey + 3], fill=1)


def mouth(d, frame, cx, y):
    if frame in ("eat1", "eat2"):
        h = 5 if frame == "eat1" else 3
        d.ellipse([cx - 4, y, cx + 4, y + h + 1], fill=1); d.ellipse([cx - 2, y + 1, cx + 2, y + h], fill=0)
    elif frame in ("sad", "sad2"):
        d.arc([cx - 5, y + 1, cx + 5, y + 7], 200, 340, fill=1, width=2)
    elif frame == "dead":
        d.line([cx - 4, y + 3, cx + 4, y + 3], fill=1, width=2)
    else:
        d.arc([cx - 4, y - 3, cx + 4, y + 4], 30, 150, fill=1, width=2)


def round_head_with_ears(d):
    d.ellipse([7, 5, 21, 19], fill=1)
    d.ellipse([39, 5, 53, 19], fill=1)
    d.ellipse([6, 9, 54, 50], fill=0)
    d.ellipse([6, 9, 54, 50], outline=1, width=3)


# ---- pets ----------------------------------------------------------------
def panda(frame):
    im, d = canvas()
    round_head_with_ears(d)
    # eye patches (solid), eyes punched out in black
    d.ellipse([15, 22, 26, 34], fill=1)
    d.ellipse([34, 22, 45, 34], fill=1)
    if frame == "blink":
        d.line([18, 28, 23, 28], fill=0, width=2); d.line([37, 28, 42, 28], fill=0, width=2)
    elif frame == "happy":
        d.line([17, 29, 20, 26, 23, 29], fill=0, width=2); d.line([37, 29, 40, 26, 43, 29], fill=0, width=2)
    elif frame in ("sad", "sad2"):
        d.ellipse([19, 28, 23, 32], fill=0); d.ellipse([37, 28, 41, 32], fill=0)
        d.line([14, 21, 22, 19], fill=1, width=2); d.line([38, 19, 46, 21], fill=1, width=2)
        ty = 36 if frame == "sad" else 40
        d.ellipse([16, ty, 18, ty + 4], fill=1)
    elif frame == "dead":
        for x in (21, 39):
            d.line([x - 3, 25, x + 3, 31], fill=0, width=2); d.line([x - 3, 31, x + 3, 25], fill=0, width=2)
    else:
        d.ellipse([19, 25, 23, 29], fill=0); d.ellipse([37, 25, 41, 29], fill=0)
    d.ellipse([27, 35, 33, 39], fill=1)  # nose
    if frame in ("idle", "blink", "happy"):
        d.line([30, 39, 30, 42], fill=1, width=1)
        d.line([25, 42, 27, 44, 30, 42, 33, 44, 35, 42], fill=1, width=2)
    else:
        mouth(d, frame, 30, 41)
    return im


def fox(frame):
    im, d = canvas()
    d.polygon([(8, 24), (12, 2), (26, 14)], fill=0, outline=1, width=3)
    d.polygon([(52, 24), (48, 2), (34, 14)], fill=0, outline=1, width=3)
    d.polygon([(11, 4), (13, 1), (16, 8)], fill=1)
    d.polygon([(49, 4), (47, 1), (44, 8)], fill=1)
    d.line([12, 9, 15, 19], fill=1, width=1); d.line([48, 9, 45, 19], fill=1, width=1)
    head = [(9, 22), (18, 13), (30, 11), (42, 13), (51, 22), (56, 33), (48, 37), (38, 46), (30, 49), (22, 46), (12, 37), (4, 33)]
    d.polygon(head, fill=0, outline=1, width=3)
    d.line([6, 32, 15, 33, 25, 37], fill=1, width=2)   # cheek mask, meeting at the nose
    d.line([54, 32, 45, 33, 35, 37], fill=1, width=2)
    eyes_on_white(d, frame, 21, 39, 24)
    d.ellipse([27, 37, 33, 41], fill=1)  # nose
    mouth(d, frame, 30, 42)
    return im


def bear(frame):
    im, d = canvas()
    round_head_with_ears(d)
    # inner ears
    d.ellipse([11, 9, 17, 15], fill=0)
    d.ellipse([43, 9, 49, 15], fill=0)
    eyes_on_white(d, frame, 20, 40, 25)
    # muzzle: an oval with the nose at its top
    d.ellipse([20, 31, 40, 47], outline=1, width=2)
    d.ellipse([26, 33, 34, 38], fill=1)
    if frame in ("idle", "blink", "happy"):
        d.line([30, 38, 30, 40], fill=1, width=1)
        d.arc([25, 36, 35, 44], 30, 150, fill=1, width=2)
    else:
        mouth(d, frame, 30, 39)
    return im


def owl(frame):
    im,d=canvas()
    # body: wide rounded shape with ear tufts
    d.polygon([(10,4),(21,12),(14,15)],fill=1)          # left tuft
    d.polygon([(50,4),(39,12),(46,15)],fill=1)         # right tuft
    d.ellipse([7,8,53,50],fill=0)
    d.ellipse([7,8,53,50],outline=1,width=3)
    # wings: arcs down each side
    # eye rings
    for cx in (21,39):
        d.ellipse([cx-8,15,cx+8,31],outline=1,width=2)
    ey=23
    for cx in (21,39):
        if frame=="blink": d.line([cx-5,ey,cx+5,ey],fill=1,width=2)
        elif frame=="happy": d.line([cx-5,ey+2,cx,ey-3,cx+5,ey+2],fill=1,width=2)
        elif frame in("sad","sad2"):
            d.ellipse([cx-3,ey,cx+3,ey+6],fill=1)
        elif frame=="dead":
            d.line([cx-4,ey-4,cx+4,ey+4],fill=1,width=2); d.line([cx-4,ey+4,cx+4,ey-4],fill=1,width=2)
        else: d.ellipse([cx-3,ey-3,cx+3,ey+3],fill=1)
    if frame in("sad","sad2"):
        d.line([14,19,27,22],fill=1,width=2); d.line([46,19,33,22],fill=1,width=2)
        ty=33 if frame=="sad" else 38
        d.ellipse([13,ty,15,ty+4],fill=1)
    # beak
    if frame in("eat1","eat2"):
        gap=4 if frame=="eat1" else 2
        d.polygon([(26,30),(34,30),(30,33)],fill=1)
        d.polygon([(27,33+gap),(33,33+gap),(30,37+gap)],fill=1)
    else:
        d.polygon([(26,30),(34,30),(30,38)],fill=1)
    # chest feathers
    if frame!="dead":
        for x in (25,30,35): d.arc([x-2,41,x+2,45],0,180,fill=1,width=1)
    return im


def bob(im, dy):
    out = Image.new("1", (W, H), 0)
    out.paste(im, (0, dy))
    return out


def frames_for(fn):
    f = {}
    f["idle"] = fn("idle")
    f["idle_down"] = bob(fn("idle"), 1)
    f["blink"] = fn("blink")
    f["happy"] = fn("happy")
    f["eat1"] = fn("eat1")
    f["eat2"] = fn("eat2")
    f["sad"] = fn("sad")
    f["sad2"] = fn("sad2")
    f["sad_down"] = bob(fn("sad2"), 1)
    f["dead"] = fn("dead")
    f["dead_down"] = bob(fn("dead"), 2)
    f["dead_flip"] = bob(ImageOps.flip(fn("dead")), 0)  # belly-up, like the cat's last frame
    return f


# Animation tables, like the cat's: default 6, eat 8, sad 8, die 8 frames
TABLES = {
    "DEFAULT": ["idle", "idle_down", "idle", "blink", "idle_down", "happy"],
    "EAT": ["idle", "eat1", "eat2", "eat1", "eat2", "eat1", "eat2", "idle"],
    "SAD": ["sad", "sad", "sad2", "sad_down", "sad", "sad2", "sad_down", "sad"],
    "DIE": ["sad", "dead", "dead", "dead_down", "dead", "dead_flip", "dead_flip", "dead_flip"],
}
PETS = (("owl", owl), ("panda", panda), ("fox", fox), ("bear", bear))


def xbm(im):
    px = im.load(); out = []
    for y in range(H):
        for bx in range(0, W, 8):
            b = 0
            for i in range(8):
                x = bx + i
                if x < W and px[x, y]: b |= 1 << i
            out.append(b)
    return out


def main():
    lines = ["// Generated by tools/new_pets_gen.py: owl, panda, fox and bear, 60x51 XBM.",
             "// Edit the generator, not this file.", "#pragma once", "#include <Arduino.h>", ""]
    for name, fn in PETS:
        fr = frames_for(fn)
        used = sorted({k for t in TABLES.values() for k in t})
        for k in used:
            data = xbm(fr[k])
            lines.append(f"static const unsigned char epd_bitmap_{name}_{k} [] PROGMEM = {{")
            for i in range(0, len(data), 16):
                lines.append("  " + ", ".join(f"0x{b:02x}" for b in data[i:i + 16]) + ",")
            lines.append("};")
        for t, keys in TABLES.items():
            lines.append(f"static const uint8_t* const {name.upper()}_{t}_FRAME_TABLE[] = {{")
            lines.append("  " + ", ".join(f"epd_bitmap_{name}_{k}" for k in keys))
            lines.append("};")
        lines.append("")
    open(OUT, "w").write("\n".join(lines) + "\n")
    print("wrote", OUT)
    if "--preview" in sys.argv:
        d = sys.argv[sys.argv.index("--preview") + 1]
        keys = ["idle", "blink", "happy", "eat1", "eat2", "sad", "sad2", "dead", "dead_flip"]
        sheet = Image.new("RGB", ((W + 4) * len(keys) * 4, (H + 4) * len(PETS) * 4), (10, 10, 10))
        for r, (name, fn) in enumerate(PETS):
            fr = frames_for(fn)
            for c, k in enumerate(keys):
                im = fr[k].convert("RGB").point(lambda v: 255 if v else 0)
                im = Image.composite(Image.new("RGB", (W, H), (110, 224, 255)), Image.new("RGB", (W, H), (0, 0, 0)), fr[k].convert("L"))
                sheet.paste(im.resize((W * 4, H * 4), Image.NEAREST), (c * (W + 4) * 4, r * (H + 4) * 4))
        sheet.save(os.path.join(d, "new_pets_sheet.png"))


if __name__ == "__main__":
    main()
