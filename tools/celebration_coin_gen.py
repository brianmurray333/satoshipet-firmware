"""Generate the celebration coin frames (1-bit, XBM) for the SatoshiPet.
A 30x30 coin: 2 px rim, 1 px gap, a lit inner disc with a dark B whose two
stem ticks stick out above and below the B (joined to it), clear of the rim.
Frames: spin (the coin turning edge-on and back) and shine (a light band
sweeping across the face). Writes coin_frames.h and a preview PNG."""
import sys
from PIL import Image, ImageDraw

OUT = sys.argv[1]
S = 40          # coin size (px)
R = S / 2


def face():
    """The full-width coin face as a 1-bit image (1 = lit)."""
    im = Image.new("1", (S, S), 0)
    d = ImageDraw.Draw(im)
    d.ellipse([0, 0, S - 1, S - 1], fill=1)          # rim (3 px)
    d.ellipse([3, 3, S - 4, S - 4], fill=0)          # gap (2 px)
    d.ellipse([5, 5, S - 6, S - 6], fill=1)          # inner disc (lit)
    # The B, dark on the lit disc: stem 4 px, bars 2-3 px
    x0, x1, top, mid, bot = 13, 26, 11, 19, 28
    d.rectangle([x0, top, x0 + 3, bot], fill=0)                       # stem
    d.rectangle([x0, top, x1 - 3, top + 2], fill=0)                   # top bar
    d.rectangle([x0, mid, x1 - 2, mid + 2], fill=0)                   # middle bar
    d.rectangle([x0, bot - 2, x1 - 2, bot], fill=0)                   # bottom bar
    d.rectangle([x1 - 4, top + 1, x1 - 1, mid + 1], fill=0)           # upper bowl
    d.rectangle([x1 - 3, mid + 1, x1, bot - 1], fill=0)               # lower bowl (a touch wider)
    d.rectangle([x1 - 7, top + 3, x1 - 5, mid - 1], fill=1)           # bowl openings
    d.rectangle([x1 - 6, mid + 3, x1 - 4, bot - 3], fill=1)
    for (px_, py_) in [(x1 - 1, top + 1), (x1, bot - 1)]:
        d.point((px_, py_), fill=1)                                   # round the bowl corners
    # the two ticks: joined to the B's top and bottom bars, ending 2 px inside the disc
    for tx in (x0 + 1, x0 + 6):
        d.rectangle([tx, top - 4, tx + 1, top - 1], fill=0)
        d.rectangle([tx, bot + 1, tx + 1, bot + 4], fill=0)
    return im


def squash(im, k):
    """The coin turned so it looks k (0..1) of its width wide, centred."""
    w = max(2, int(round(S * k)))
    small = im.resize((w, S), Image.NEAREST)
    out = Image.new("1", (S, S), 0)
    out.paste(small, ((S - w) // 2, 0))
    if k < 0.35:  # edge-on: just a solid sliver
        d = ImageDraw.Draw(out)
        d.rectangle([(S - w) // 2, 4, (S + w) // 2 - 1, S - 5], fill=1)
    return out


def shine(im, p):
    """A light band (2 px wide, slanted) at position p (0..1) across the inner disc, inverting it."""
    out = im.copy()
    px = out.load()
    for y in range(S):
        for x in range(S):
            if (x - R + .5) ** 2 + (y - R + .5) ** 2 > (R - 5) ** 2:
                continue
            u = x + (y - S) * 0.45 - (p * (S + 14) - 7)
            if 0 <= u < 2.5:
                px[x, y] = 0 if px[x, y] else 1
    return out


base = face()
spin = [squash(base, abs(__import__("math").cos(a))) for a in [i * 3.14159 / 8 for i in range(8)]]
shines = [shine(base, i / 7) for i in range(8)]
frames = [("coin_spin_%d" % i, f) for i, f in enumerate(spin)] + [("coin_shine_%d" % i, f) for i, f in enumerate(shines)]


def xbm(im):
    w, h = im.size
    px = im.load()
    out = []
    for y in range(h):
        for bx in range(0, w, 8):
            v = 0
            for b in range(8):
                x = bx + b
                if x < w and px[x, y]:
                    v |= 1 << b
            out.append(v)
    return out


with open(OUT + "/celebration_coin.h", "w") as f:
    f.write("#pragma once\n// Celebration coin frames (generated): 40x40, 1-bit XBM. A full ₿ coin\n")
    f.write("// turning edge-on and back (spin), and the full coin with a light band\n// sweeping across it (shine).\n")
    f.write("#include <Arduino.h>\n\n#define CELEB_COIN_SIZE %d\n\n" % S)
    for name, im in frames:
        data = xbm(im)
        f.write("static const unsigned char %s[] PROGMEM = {\n  %s\n};\n" % (name, ", ".join("0x%02x" % v for v in data)))
    f.write("\nstatic const unsigned char *const CELEB_COIN_SPIN[] = { %s };\n" % ", ".join(n for n, _ in frames[:8]))
    f.write("static const unsigned char *const CELEB_COIN_SHINE[] = { %s };\n" % ", ".join(n for n, _ in frames[8:]))
    f.write("#define CELEB_COIN_SPIN_FRAMES 8\n#define CELEB_COIN_SHINE_FRAMES 8\n")

# preview: base, some spin frames, some shine frames, scaled 8x in cyan
sc = 6
picks = [base, spin[2], spin[4], shines[2], shines[4]]
prev = Image.new("RGB", (len(picks) * (S * sc + 16) + 16, S * sc + 32), (0, 0, 0))
for i, im in enumerate(picks):
    big = im.convert("L").resize((S * sc, S * sc), Image.NEAREST)
    col = Image.new("RGB", big.size, (111, 224, 255))
    prev.paste(col, (16 + i * (S * sc + 16), 16), big)
prev.save(OUT + "/coin_preview.png")
print("ok", len(frames), "frames,", len(frames) * len(xbm(base)), "bytes")
