#include "ui_bits.h"
#include "sound.h"
#include "pb_cues_logic.h"
#include <esp_task_wdt.h>
#include "watchdog.h"

extern bool anyButtonDown();

static void drawMap(SSD1306Wire &d, int x, int y, const char *const *rows, int h) {
  for (int r = 0; r < h; r++)
    for (int c = 0; rows[r][c]; c++)
      if (rows[r][c] == '#') d.setPixel(x + c, y + r);
}

void uiCoin(SSD1306Wire &d, int cx, int cy) {
  static const char *const C[11] = {
    "...#####...", ".#########.", ".###.#.###.", "###.....###", "###.###..##", "###.....###",
    "###.###..##", "###.....###", ".###.#.###.", ".#########.", "...#####..."};
  drawMap(d, cx - 5, cy - 5, C, 11);
}

void uiBall(SSD1306Wire &d, int cx, int cy, bool filled) {
  static const char *const F[9] = {"..#####..", ".#######.", "#########", "#########", "#########",
                                   "#########", "#########", ".#######.", "..#####.."};
  static const char *const O[9] = {"..#####..", ".#.....#.", "#.......#", "#.......#", "#.......#",
                                   "#.......#", "#.......#", ".#.....#.", "..#####.."};
  drawMap(d, cx - 4, cy - 4, filled ? F : O, 9);
}

void uiDot(SSD1306Wire &d, int cx, int cy) {
  d.fillRect(cx - 1, cy - 2, 3, 5);
  d.fillRect(cx - 2, cy - 1, 5, 3);
}

void uiHeart(SSD1306Wire &d, int x, int y) {
  static const char *const H[6] = {".##.##.", "#######", "#######", ".#####.", "..###..", "...#..."};
  drawMap(d, x, y, H, 6);
}

void uiSpark(SSD1306Wire &d, int x, int y, int r) {
  d.drawHorizontalLine(x - r, y, 2 * r + 1);
  d.drawVerticalLine(x, y - r, 2 * r + 1);
}

String uiFitWithDots(SSD1306Wire &d, const String &line, int maxW) {
  if (d.getStringWidth(line) <= maxW) return line;
  size_t n = line.length();
  char *buf = (char *)malloc(n + 4);
  if (!buf) return line;
  memcpy(buf, line.c_str(), n + 1);
  pbFitWithDots(buf, maxW, [&](const char *s) { return (int)d.getStringWidth(String(s)); });
  String out(buf);
  free(buf);
  return out;
}

void uiBar(SSD1306Wire &d, int x, int y, int w, int h, float frac) {
  if (frac < 0) frac = 0;
  if (frac > 1) frac = 1;
  d.drawRect(x, y, w, h);
  int fw = (int)((w - 4) * frac + 0.5f);
  if (fw > 0) d.fillRect(x + 2, y + 2, fw, h - 4);
}

void uiTrophy(SSD1306Wire &d, int x, int y, bool solid) {
  // handles
  static const char *const L[9] = {"..###", ".#...", "#....", "#....", "#....", ".#...", "..#..", "...##", "....."};
  static const char *const R[9] = {"###..", "...#.", "....#", "....#", "....#", "...#.", "..#..", "##...", "....."};
  drawMap(d, x, y + 1, L, 9);
  drawMap(d, x + 30, y + 1, R, 9);
  // cup
  for (int r = 0; r <= 16; r++) {
    int inset = r < 10 ? 0 : (r - 10) / 2;
    int x0 = x + 5 + inset, x1 = x + 29 - inset;
    if (solid || r == 0 || r == 16) d.drawHorizontalLine(x0, y + r, x1 - x0 + 1);
    else { d.setPixel(x0, y + r); d.setPixel(x1, y + r); }
  }
  d.fillRect(x + 15, y + 17, 5, 6);   // stem
  d.fillRect(x + 9, y + 23, 17, 5);   // base
  if (solid) {                         // a shine on the cup
    d.setColor(BLACK);
    d.drawVerticalLine(x + 10, y + 3, 7);
    d.setColor(WHITE);
  }
}

void uiCoinJar(SSD1306Wire &d, int x, int y, int coins) {
  const int w = 28, h = 36;
  d.drawRect(x + 7, y - 3, w - 14, 4);                       // lid
  d.drawLine(x + 2, y + 1, x + w - 3, y + 1);
  d.drawVerticalLine(x, y + 4, h - 4);
  d.drawVerticalLine(x + w - 1, y + 4, h - 4);
  d.drawLine(x, y + 4, x + 2, y + 1);
  d.drawLine(x + w - 1, y + 4, x + w - 3, y + 1);
  d.drawHorizontalLine(x, y + h, w);
  for (int k = 0; k < coins && k < 4; k++) uiBall(d, x + 8 + (k % 2) * 11, y + h - 6 - (k / 2) * 10, true);
}

void uiFace(SSD1306Wire &d, int cx, int cy, int r, bool smile) {
  d.drawCircle(cx, cy, r);
  d.drawCircle(cx, cy, r - 1);
  int ex = r / 3 + 1;
  d.fillRect(cx - ex - 1, cy - r / 3 - 1, 3, 3);
  d.fillRect(cx + ex - 1, cy - r / 3 - 1, 3, 3);
  int m = r / 2;
  for (int i = -m; i <= m; i++) {
    int dy = (m * m - i * i) * 3 / (m * m + 1);
    int y = smile ? cy + r / 4 + dy : cy + r / 3 + 1 - dy;
    d.setPixel(cx + i, y);
    d.setPixel(cx + i, y + 1);
  }
}

void uiXbmScaled(SSD1306Wire &d, int x, int y, const unsigned char *bmp, int w, int h, float scale) {
  int W = (int)(w * scale), H = (int)(h * scale), bw = (w + 7) / 8;
  for (int yy = 0; yy < H; yy++)
    for (int xx = 0; xx < W; xx++) {
      int sx = (int)(xx / scale), sy = (int)(yy / scale);
      if (pgm_read_byte(&bmp[sy * bw + sx / 8]) >> (sx % 8) & 1) d.setPixel(x + xx, y + yy);
    }
}

String uiCommas(long v) {
  String digits = String(v < 0 ? 0 : v), out;
  for (int i = 0; i < (int)digits.length(); i++) {
    if (i > 0 && (digits.length() - i) % 3 == 0) out += ',';
    out += digits[i];
  }
  return out;
}

void uiAnimate(SSD1306Wire &d, unsigned long ms, void (*frame)(SSD1306Wire &, unsigned long, void *),
               void *ctx, unsigned long minMs) {
  unsigned long start = millis();
  bool armed = !anyButtonDown();
  long lastStep = -1;
  while (true) {
    unsigned long t = millis() - start;
    if (t >= ms) break;
    bool down = anyButtonDown();
    if (!down) armed = true;
    else if (armed && t >= minMs) {
      while (anyButtonDown()) { feedWatchdog(); soundUpdate(); delay(10); }
      break;
    }
    long step = (long)(t / 40);
    if (step != lastStep) {
      lastStep = step;
      frame(d, t, ctx);
    }
    soundUpdate();
    feedWatchdog();
    delay(5);
  }
}
