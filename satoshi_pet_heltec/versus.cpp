// The versus screen before a multiplayer game (see versus.h). Each pet is
// drawn at full size wearing its item (shop.cpp), then shrunk by OR-ing
// blocks of pixels so thin lines survive: 1.5x smaller for 2 players, 2x for
// 3, 2.5x for 4.

#include "versus.h"
#include <esp_task_wdt.h>
#include "watchdog.h"
#include "hold_press.h"
#include "sound.h"
#include "ui_bits.h"
#include "shop.h"

extern bool anyButtonDown();

static const int VS_FULL_W = 64, VS_FULL_H = 80;
static const unsigned long VS_DUR = 4600;    // the countdown's GO! shows for its last 200 ms

struct VsPic { uint8_t *buf = nullptr; int w = 0, h = 0, l = 0, r = 0; };

// Shrinks a full-size picture by k: a pixel is on if any in its block is
static bool shrinkPic(const uint8_t *full, float k, VsPic &out) {
  out.w = (int)ceilf(VS_FULL_W / k);
  out.h = (int)ceilf(VS_FULL_H / k);
  out.buf = (uint8_t *)calloc(out.w * out.h, 1);
  if (!out.buf) return false;
  for (int y = 0; y < VS_FULL_H; y++)
    for (int x = 0; x < VS_FULL_W; x++)
      if (full[y * VS_FULL_W + x]) out.buf[(int)(y / k) * out.w + (int)(x / k)] = 1;
  out.l = out.w;
  out.r = 0;
  for (int j = 0; j < out.h; j++)
    for (int i = 0; i < out.w; i++)
      if (out.buf[j * out.w + i]) { out.l = min(out.l, i); out.r = max(out.r, i); }
  if (out.r < out.l) out.l = out.r = 0;
  return true;
}

static void blit(SSD1306Wire &d, const VsPic &m, int x, int y, bool flip) {
  for (int j = 0; j < m.h; j++) {
    int py = y + j;
    if (py < 0 || py > 63) continue;
    for (int i = 0; i < m.w; i++) {
      if (!m.buf[j * m.w + i]) continue;
      int px = x + (flip ? m.w - 1 - i : i);
      if (px >= 0 && px < 128) d.setPixel(px, py);
    }
  }
}

static float easeOut(float u) {
  u = constrain(u, 0.0f, 1.0f);
  return 1 - (1 - u) * (1 - u) * (1 - u);
}

// One line cut with ".." to fit maxW px (like pet_blob.cpp's fitLine)
static String fitName(SSD1306Wire &d, String text, int maxW) {
  text.trim();
  if (d.getStringWidth(text) <= maxW) return text;
  int cut = text.length();
  while (cut > 1 && d.getStringWidth(text.substring(0, cut) + "..") > maxW) cut--;
  String out = text.substring(0, cut);
  out.trim();
  return out + "..";
}

// A name centred on cx, cut to fit and kept between lo and hi
static void nameIn(SSD1306Wire &d, const char *name, int cx, int y, int lo, int hi) {
  d.setFont(ArialMT_Plain_10);
  d.setTextAlignment(TEXT_ALIGN_LEFT);
  String s = fitName(d, name, hi - lo);
  int w = d.getStringWidth(s);
  d.drawString(constrain(cx - w / 2, lo, hi - w), y, s);
}

static void drawText(SSD1306Wire &d, const String &s, int x, int y, const uint8_t *font, bool center) {
  d.setFont(font);
  d.setTextAlignment(center ? TEXT_ALIGN_CENTER : TEXT_ALIGN_LEFT);
  d.drawString(x, y, s);
}

// "VS" stamped in: a shake and a pop, then sparks for half a second
static void vsStamp(SSD1306Wire &d, unsigned long t, int x, int y, const uint8_t *font) {
  int shake = t < 180 ? (((t / 40) % 2) ? 1 : -1) : 0;
  drawText(d, "VS", x + shake, y - (t < 120 ? 2 : 0), font, true);
  if (t < 500) {
    static const int8_t S[4][2] = {{-16, -6}, {16, -6}, {-14, 10}, {14, 10}};
    for (int k = 0; k < 4; k++) uiSpark(d, x + S[k][0], y + S[k][1] + 8, (((t / 90) + k) % 2) + 1);
  }
}

static void countdown(SSD1306Wire &d, unsigned long t) {
  int n = 3 - (int)(t / 600);
  d.setColor(BLACK);
  if (n < 1) d.fillRect(44, 20, 40, 24);
  else d.fillRect(44, 18, 40, 28);   // as wide as "VS", so none of it shows beside the digit
  d.setColor(WHITE);
  drawText(d, n < 1 ? String("GO!") : String(n), 64, n < 1 ? 22 : 20, ArialMT_Plain_24, true);
}

// Your pet bounces once it's in place
static int hopFor(int i, unsigned long t, unsigned long T, unsigned long after) {
  return i == 0 && t > after ? (int)roundf(fabsf(sinf(T / 180.0f)) * 2) : 0;
}

static void draw2(SSD1306Wire &d, const VsPlayer *p, const VsPic *m, unsigned long t) {
  for (int i = 0; i < 2; i++) {
    float u = easeOut(((long)t - i * 150) / 450.0f);
    int x0 = i == 0 ? 2 - m[i].l : 126 - m[i].r;
    int from = i == 0 ? -60 : 60;
    int x = (int)roundf(x0 + from * (1 - u));
    int y = 52 - m[i].h - hopFor(i, t, t, 1200) + 2;
    blit(d, m[i], x, y, i == 1);
  }
  if (t > 650) vsStamp(d, t - 650, 64, 14, ArialMT_Plain_24);
  // Each name under its pet, at most 56 px
  if (t > 1100) {
    nameIn(d, p[0].name, 22, 53, 0, 56);
    nameIn(d, p[1].name, 106, 53, 72, 128);
  }
  if (t > 2600) countdown(d, t - 2600);
}

static void draw3(SSD1306Wire &d, const VsPlayer *p, const VsPic *m, unsigned long t) {
  static const int COLS[3] = {21, 64, 107};
  for (int i = 0; i < 3; i++) {
    float u = easeOut(((long)t - i * 220) / 380.0f);
    if (u <= 0) continue;
    int x = COLS[i] - (m[i].l + m[i].r + 1) / 2;
    int y = (int)roundf(50 - m[i].h - hopFor(i, t, t, 1300) - (1 - u) * 40);
    blit(d, m[i], x, y, i == 2);
  }
  // 40 px each, a 2 px gap between
  if (t > 1300)
    for (int i = 0; i < 3; i++) nameIn(d, p[i].name, COLS[i], 52, COLS[i] - 20 - (i == 0 ? 1 : 0), COLS[i] + 20 + (i == 2 ? 1 : 0));
  if (t > 800) {
    vsStamp(d, t - 800, 42, 12, ArialMT_Plain_10);
    if (t > 950) vsStamp(d, t - 950, 86, 12, ArialMT_Plain_10);
  }
  if (t > 2600) countdown(d, t - 2600);
}

static void draw4(SSD1306Wire &d, const VsPlayer *p, const VsPic *m, unsigned long t) {
  for (int i = 0; i < 4; i++) {
    int cx = i % 2, cy = i / 2;
    float u = easeOut(((long)t - i * 160) / 360.0f);
    int px = cx == 0 ? 2 - m[i].l : 126 - m[i].r;
    int py = cy == 0 ? 32 - m[i].h : 64 - m[i].h;
    int x = (int)roundf(px + (cx == 0 ? -40 : 40) * (1 - u));
    blit(d, m[i], x, py - hopFor(i, t, t, 1300), cx == 1);
    if (t > 1300) {
      // Beside the pet, toward the middle: cut to the space up to 2 px
      // short of the middle (the other corner's name, and the VS)
      d.setFont(ArialMT_Plain_10);
      d.setTextAlignment(TEXT_ALIGN_LEFT);
      int ny = cy == 0 ? 10 : 42;
      if (cx == 0) {
        int nx = px + m[i].r + 3;
        d.drawString(nx, ny, fitName(d, p[i].name, 62 - nx));
      } else {
        int end = px + m[i].l - 3;
        String s = fitName(d, p[i].name, end - 66);
        d.drawString(end - d.getStringWidth(s), ny, s);
      }
    }
  }
  if (t > 800) {
    d.setColor(BLACK);
    d.fillRect(50, 22, 28, 20);
    d.setColor(WHITE);
    vsStamp(d, t - 800, 64, 22, ArialMT_Plain_16);
  }
  if (t > 2600) countdown(d, t - 2600);
}

static const ToneNote VS_THUMP[] = {{110, 70}, {0, 20}, {82, 110}};
static const ToneNote VS_TICK[] = {{880, 60}};
static const ToneNote VS_GO[] = {{1319, 80}, {0, 20}, {1760, 160}};

void runVersusScreen(SSD1306Wire &d, const VsPlayer *players, int count) {
  count = min(count, 4);
  if (count < 2) return;
  // Your pet first (left, or top left)
  VsPlayer order[4];
  int n = 0;
  for (int i = 0; i < count; i++) if (players[i].isYou) order[n++] = players[i];
  for (int i = 0; i < count && n < 4; i++) if (!players[i].isYou) order[n++] = players[i];
  float k = n == 2 ? 1.5f : n == 3 ? 2.0f : 2.5f;

  VsPic pics[4];
  uint8_t *full = (uint8_t *)malloc(VS_FULL_W * VS_FULL_H);
  bool ok = full != nullptr;
  for (int i = 0; i < n && ok; i++) {
    shopCompositePet(order[i].kind, order[i].wearing, full, VS_FULL_W, VS_FULL_H, order[i].referrals,
                     order[i].isYou && shopFeatherOn());
    ok = shrinkPic(full, k, pics[i]);
  }
  free(full);

  if (ok) {
    holdPressSwallow();
    int lastCount = 99;
    bool thumped = false;
    unsigned long st = millis();
    while (true) {
      feedWatchdog();
      soundUpdate();
      unsigned long t = millis() - st;
      if (t >= VS_DUR) break;
      unsigned long vsAt = n == 2 ? 650 : 800;
      if (!thumped && t > vsAt) { soundPlay(VS_THUMP, 3, false); thumped = true; }
      if (t > 2600) {
        int c = 3 - (int)((t - 2600) / 600);
        if (c != lastCount) {
          lastCount = c;
          if (c >= 1) soundPlay(VS_TICK, 1, false);
          else soundPlay(VS_GO, 3, false);
        }
      }
      d.clear();
      if (n == 2) draw2(d, order, pics, t);
      else if (n == 3) draw3(d, order, pics, t);
      else draw4(d, order, pics, t);
      d.display();
      // A press skips ahead: to the countdown, or past it
      if (holdPressUpdate(anyButtonDown()) != PRESS_NONE) {
        if (t < 2600) st -= 2600 - t;
        else break;
      }
      delay(20);
    }
    holdPressSwallow();
  }
  for (int i = 0; i < 4; i++) free(pics[i].buf);
}
