// Drawing pieces for the game-room screens (see room_screens.h). A port of
// the room mockups' common.py / oled.py helpers.

#include "room_screens.h"
#include "shop.h"
#include "ui_bits.h"
#include "menu_icons.h"
#include "economy.h"
#include "celebration_coin.h"

extern void drawTwinkle(SSD1306Wire &d, int x, int y, int size);   // satoshi_pet_heltec.ino
extern int petKindStateFrameCount(PetKind kind, int state);         // pet_blob.cpp

static const int FULL_W = 64, FULL_H = 80;   // shopCompositePet's box (as versus.cpp)

// ---------------------------------------------------------------------------
// Pet pictures
// ---------------------------------------------------------------------------

static inline bool picOn(const RoomPic &p, int x, int y) {
  return (p.bits[y * ((p.w + 7) >> 3) + (x >> 3)] >> (x & 7)) & 1;
}

static void picFree(RoomPic &p) {
  free(p.bits);
  p = RoomPic{};
}

// The full picture shrunk by k: a pixel is on if any in its block is (so thin
// lines survive, as versus.cpp's shrinkPic), packed 8 to a byte
static bool picShrink(const uint8_t *full, float k, RoomPic &out) {
  int w = (int)ceilf(FULL_W / k), h = (int)ceilf(FULL_H / k);
  int rb = (w + 7) >> 3;
  out.bits = (uint8_t *)calloc(rb * h, 1);
  if (!out.bits) return false;
  out.w = (uint8_t)w;
  out.h = (uint8_t)h;
  for (int y = 0; y < FULL_H; y++)
    for (int x = 0; x < FULL_W; x++)
      if (full[y * FULL_W + x]) {
        int sx = (int)(x / k), sy = (int)(y / k);
        out.bits[sy * rb + (sx >> 3)] |= (uint8_t)(1 << (sx & 7));
      }
  int l = w, r = -1, t = h, b = -1;
  for (int j = 0; j < h; j++)
    for (int i = 0; i < w; i++)
      if (picOn(out, i, j)) {
        if (i < l) l = i;
        if (i > r) r = i;
        if (j < t) t = j;
        if (j > b) b = j;
      }
  if (r < 0) l = r = t = b = 0;
  out.l = (int8_t)l; out.r = (int8_t)r; out.t = (int8_t)t; out.b = (int8_t)b;
  return true;
}

int roomPetFrameCount(PetKind kind, int state) { return petKindStateFrameCount(kind, state); }

void roomPetFree(RoomPet &p) {
  for (int i = 0; i < ROOM_PET_MAX_FRAMES; i++) picFree(p.f[i]);
  p.n = 0;
}

RoomPet::~RoomPet() { roomPetFree(*this); }

bool roomPetBuild(RoomPet &p, PetKind kind, const char *wearing, float k, int state, int frames, int referrals,
                  bool feather) {
  roomPetFree(p);
  if ((unsigned)kind >= (unsigned)PET_KIND_COUNT) kind = PET_CAT;
  int have = roomPetFrameCount(kind, state);
  if (frames > have) frames = have;
  if (frames > ROOM_PET_MAX_FRAMES) frames = ROOM_PET_MAX_FRAMES;
  if (frames < 1) frames = 1;
  uint8_t *full = (uint8_t *)malloc(FULL_W * FULL_H);
  if (!full) return false;
  for (int i = 0; i < frames; i++) {
    shopCompositePetFrame(kind, wearing, state, i, full, FULL_W, FULL_H, referrals, feather);
    if (!picShrink(full, k, p.f[i])) break;
    p.n = (uint8_t)(i + 1);
  }
  free(full);
  if (p.n < frames) {   // out of memory part way: none rather than half
    roomPetFree(p);
    return false;
  }
  return true;
}

int rsPut(SSD1306Wire &d, const RoomPic &p, int cx, int bottom, bool flip, int lift, bool masked) {
  if (!p.bits) return bottom;
  int x = cx - (p.l + p.r + 1) / 2;
  int y = bottom - p.b - lift;
  if (masked) {
    // Clear each row between its first and last pixel, so it covers what's behind
    d.setColor(BLACK);
    for (int j = p.t; j <= p.b; j++) {
      int a = -1, b = -1;
      for (int i = 0; i < p.w; i++)
        if (picOn(p, i, j)) { if (a < 0) a = i; b = i; }
      if (a < 0) continue;
      if (flip) { int t = p.w - 1 - b; b = p.w - 1 - a; a = t; }
      int py = y + j;
      if (py < 0 || py > 63) continue;
      int x0 = max(0, x + a), x1 = min(127, x + b);
      if (x1 >= x0) d.drawHorizontalLine(x0, py, x1 - x0 + 1);
    }
    d.setColor(WHITE);
  }
  for (int j = p.t; j <= p.b; j++) {
    int py = y + j;
    if (py < 0 || py > 63) continue;
    for (int i = p.l; i <= p.r; i++) {
      if (!picOn(p, i, j)) continue;
      int px = x + (flip ? p.w - 1 - i : i);
      if (px >= 0 && px < 128) d.setPixel(px, py);
    }
  }
  return y + p.t;
}

int rsPutMid(SSD1306Wire &d, const RoomPic &p, int cx, int mid, bool flip, int lift, bool masked) {
  return rsPut(d, p, cx, mid + (p.b - p.t) / 2, flip, lift, masked);
}

// ---------------------------------------------------------------------------
// Text
// ---------------------------------------------------------------------------

void rsText(SSD1306Wire &d, int x, int y, const String &s, const uint8_t *font, DISPLAY_TEXT_ALIGNMENT align) {
  // The display library drops a glyph's whole first byte row (its top 7-8 px)
  // when y < 0, so text never starts above the screen (a font's top row is
  // blank anyway)
  if (y < 0) y = 0;
  d.setFont(font);
  d.setTextAlignment(align);
  d.drawString(x, y, s);
}

int rsWidth(SSD1306Wire &d, const String &s, const uint8_t *font) {
  d.setFont(font);
  return d.getStringWidth(s);
}

void rsDotsText(SSD1306Wire &d, int x, int y, const String &s, unsigned long t, const uint8_t *font,
                DISPLAY_TEXT_ALIGNMENT align) {
  int full = rsWidth(d, s + "...", font);
  if (align == TEXT_ALIGN_CENTER) x -= full >> 1;
  else if (align == TEXT_ALIGN_RIGHT) x -= full;
  String out = s;
  for (int i = roomDotCount(t); i > 0; i--) out += '.';
  rsText(d, x, y, out, font, TEXT_ALIGN_LEFT);
}

struct WidthCtx { SSD1306Wire *d; };
static int widthOf(const char *s, void *ctx) { return ((WidthCtx *)ctx)->d->getStringWidth(s); }

String rsFit(SSD1306Wire &d, const String &s, int maxW, const uint8_t *font) {
  d.setFont(font);
  WidthCtx c{&d};
  char out[48];
  roomFitText(s.c_str(), maxW, widthOf, &c, out, sizeof(out));
  return String(out);
}

// ---------------------------------------------------------------------------
// Hints, pills, chips
// ---------------------------------------------------------------------------

void rsHoldHint(SSD1306Wire &d, int x, int y, const char *label, unsigned long t) {
  int fill = (int)((t % 1600) * 10 / 1600);
  d.drawRect(x, y + 3, 12, 6);
  d.fillRect(x + 1, y + 4, fill, 4);
  rsText(d, x + 16, y, label, ArialMT_Plain_10, TEXT_ALIGN_LEFT);
}

int rsHoldHintWidth(SSD1306Wire &d, const char *label) { return 16 + rsWidth(d, label, ArialMT_Plain_10); }

void rsTapHint(SSD1306Wire &d, int x, int y, const char *label) {
  d.fillCircle(x + 4, y + 6, 1);
  d.drawCircle(x + 4, y + 6, 3);
  rsText(d, x + 10, y, label, ArialMT_Plain_10, TEXT_ALIGN_LEFT);
}

int rsTapHintWidth(SSD1306Wire &d, const char *label) { return 10 + rsWidth(d, label, ArialMT_Plain_10); }

void rsPill(SSD1306Wire &d, int x, int y, int w, const char *label, bool selected) {
  const int h = 12;
  if (selected) {
    d.fillRect(x, y, w, h);
    d.setColor(BLACK);
    d.setPixel(x, y);
    d.setPixel(x + w - 1, y);
    d.setPixel(x, y + h - 1);
    d.setPixel(x + w - 1, y + h - 1);
    rsText(d, x + w / 2, y - 1, label, ArialMT_Plain_10, TEXT_ALIGN_CENTER);
    d.setColor(WHITE);
  } else {
    d.drawHorizontalLine(x + 1, y, w - 2);
    d.drawHorizontalLine(x + 1, y + h - 1, w - 2);
    d.drawVerticalLine(x, y + 1, h - 2);
    d.drawVerticalLine(x + w - 1, y + 1, h - 2);
    rsText(d, x + w / 2, y - 1, label, ArialMT_Plain_10, TEXT_ALIGN_CENTER);
  }
}

int rsChip(SSD1306Wire &d, int x, int y, const String &label) {
  uiCoin(d, x + 5, y + 6);
  rsText(d, x + 13, y, label, ArialMT_Plain_10, TEXT_ALIGN_LEFT);
  return rsChipWidth(d, label);
}

int rsChipWidth(SSD1306Wire &d, const String &label) { return 13 + rsWidth(d, label, ArialMT_Plain_10); }

// ---------------------------------------------------------------------------
// Rings, twinkles, waves
// ---------------------------------------------------------------------------

void rsRing(SSD1306Wire &d, int cx, int cy, int r, int step, int x0, int y0, int x1, int y1) {
  int n = max(8, (int)(2 * 3.14159265f * r / step));
  for (int i = 0; i < n; i++) {
    float a = i * 2 * 3.14159265f / n;
    int x = cx + (int)lroundf(r * cosf(a)), y = cy + (int)lroundf(r * sinf(a));
    if (x < x0 || x > x1 || y < y0 || y > y1) continue;
    d.setPixel(x, y);
  }
}

void rsPing(SSD1306Wire &d, int cx, int cy, unsigned long t, int r0, int span, int x0, int y0, int x1, int y1,
            unsigned long periodMs) {
  for (int i = 0; i < 3; i++) rsRing(d, cx, cy, roomPingRadius(t, i, 3, periodMs, r0, span), 3, x0, y0, x1, y1);
}

void rsTwinkles(SSD1306Wire &d, unsigned long t, const int8_t (*spots)[2], int n, unsigned long period) {
  for (int i = 0; i < n; i++) {
    int ph = (int)((t / period + i * 2) % 6);
    if (ph < 4) drawTwinkle(d, spots[i][0], spots[i][1], (ph < 2 ? ph + 1 : 4 - ph) + 1);
  }
}

void rsWaves(SSD1306Wire &d, int x, int y, unsigned long t, int n, bool flip, unsigned long period) {
  for (int i = 0; i < n; i++) {
    float ph = (float)(t % period) / period + (float)i / n;
    ph -= floorf(ph);
    if (ph > 0.85f) continue;
    int r = 3 + (int)(ph * 12);
    for (int a = -40; a <= 40; a += 8) {
      float rad = a * 0.0174533f;
      int px = x + (flip ? -1 : 1) * (int)lroundf(r * cosf(rad));
      int py = y + (int)lroundf(r * sinf(rad));
      d.setPixel(px, py);
    }
  }
}

void rsThought(SSD1306Wire &d, int x, int y, unsigned long t) {
  const int w = 19;
  d.drawRect(x, y, w, 9);
  d.setColor(BLACK);
  d.setPixel(x, y);
  d.setPixel(x + w - 1, y);
  d.setPixel(x, y + 8);
  d.setPixel(x + w - 1, y + 8);
  d.setColor(WHITE);
  int n = 1 + (int)((t / 300) % 3);
  for (int i = 0; i < n; i++) d.fillRect(x + 4 + i * 5, y + 4, 2, 2);
  d.setPixel(x + w - 4, y + 10);
  d.setPixel(x + w - 2, y + 12);
}

void rsCoinSpin(SSD1306Wire &d, int x, int y, unsigned long t, unsigned long period) {
  d.drawXbm(x, y, CELEB_COIN_SIZE, CELEB_COIN_SIZE, CELEB_COIN_SPIN[(t / period) % CELEB_COIN_SPIN_FRAMES]);
}

void rsCheck(SSD1306Wire &d, int cx, int cy) {
  for (int o = 0; o < 2; o++) {
    d.drawLine(cx - 3, cy + o, cx - 1, cy + 2 + o);
    d.drawLine(cx - 1, cy + 2 + o, cx + 3, cy - 2 + o);
  }
}

void rsPaddleIcon(SSD1306Wire &d, int x, int y, unsigned long t) {
  // A rounded face (a 2 px rim), a rectangular grip, the ball off its top
  const int hx = x + 3, hy = y + 4, hw = 17, hh = 16;
  d.drawHorizontalLine(hx + 2, hy, hw - 4);
  d.drawHorizontalLine(hx + 2, hy + hh - 1, hw - 4);
  d.drawVerticalLine(hx, hy + 2, hh - 4);
  d.drawVerticalLine(hx + hw - 1, hy + 2, hh - 4);
  d.drawRect(hx + 1, hy + 1, hw - 2, hh - 2);
  d.fillRect(hx + hw / 2 - 2, hy + hh, 5, 8);
  float p = (t % 800) / 800.0f;
  int lift = (int)(40.0f * p * (1 - p));
  d.fillCircle(x + 25, y + 10 - lift, 2);
}

void rsRobot(SSD1306Wire &d, int cx, unsigned long t) {
  int x = cx - 10;
  d.drawRect(x, 20, 20, 15);
  d.drawVerticalLine(x + 9, 16, 4);
  d.fillCircle(x + 9, 15, 1);
  if ((t % 2400) >= 150) {
    d.fillRect(x + 4, 25, 3, 3);
    d.fillRect(x + 13, 25, 3, 3);
  } else {
    d.drawHorizontalLine(x + 4, 27, 3);
    d.drawHorizontalLine(x + 13, 27, 3);
  }
  d.drawHorizontalLine(x + 6, 31, 8);
}

void rsGameIcon(SSD1306Wire &d, uint8_t game, int x, int y, unsigned long t) {
  uint8_t icon = game == GAME_PICKLEBALL ? MICON_PICKLEBALL : game == GAME_SATCATCHER ? MICON_CATCHER : MICON_FLAPPY;
  drawMenuIcon(d, icon, x, y, t);
}

void rsHourglass(SSD1306Wire &d, int x, int y) {
  d.drawHorizontalLine(x, y, 5);
  d.drawHorizontalLine(x, y + 8, 5);
  d.drawLine(x, y, x + 4, y + 8);
  d.drawLine(x + 4, y, x, y + 8);
}
