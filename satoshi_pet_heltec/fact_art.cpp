// Little animations for the Bitcoin facts screen: one per kind of fact, drawn
// in a 40 x 40 box on the left (the fact's text sits to the right). Each is a
// short loop, drawn from the time alone, about 8 frames a second.
#include "fact_art.h"
#include <math.h>
#include "celebration_coin.h"

// Which animation goes with each fact in bitcoin_facts[] (display_assets.h)
static const uint8_t FACT_ART[] = {
  ART_COIN,     // digital money you can send to anyone, anywhere
  ART_SATOSHI,  // created by Satoshi Nakamoto
  ART_PAPER,    // the whitepaper
  ART_BLOCKS,   // the first block
  ART_JAR,      // 21 million
  ART_PICKAXE,  // miners are rewarded
  ART_PICKAXE,  // mining solves puzzles
  ART_BLOCKS,   // transactions on the blockchain
  ART_NETWORK,  // no one controls it
  ART_PLANE,    // send without permission
  ART_WALLET,   // a wallet instead of a bank
  ART_PIZZA,    // two pizzas
  ART_SPLIT,    // tiny pieces called satoshis
  ART_SPLIT,    // 100 million satoshis
  ART_JAR,      // the supply is fixed
  ART_GLOBE,    // computers around the world
  ART_CLOCK,    // all day, every day
  ART_GLOBE,    // anyone with internet access
  ART_BULB,     // kids can learn
};

uint8_t factArtFor(int factIndex) {
  if (factIndex < 0 || factIndex >= (int)(sizeof(FACT_ART) / sizeof(FACT_ART[0]))) return ART_COIN;
  return FACT_ART[factIndex];
}

static void ellipse(SSD1306Wire &d, int cx, int cy, float rx, float ry) {
  int px = 0, py = 0;
  for (int a = 0; a <= 360; a += 15) {
    float r = a * 0.0174533f;
    int x = cx + (int)lroundf(rx * cosf(r)), y = cy + (int)lroundf(ry * sinf(r));
    if (a) d.drawLine(px, py, x, y);
    px = x; py = y;
  }
}

static void miniCoin(SSD1306Wire &d, int x, int y, int r) {
  d.fillCircle(x, y, r);
  d.setColor(BLACK);
  d.drawVerticalLine(x - 1, y - r + 2, 2 * r - 3);
  d.drawLine(x - 1, y - r + 2, x + 1, y - r + 3);
  d.drawLine(x - 1, y, x + 1, y);
  d.drawLine(x - 1, y + r - 2, x + 1, y + r - 3);
  d.setColor(WHITE);
}

void drawFactArt(SSD1306Wire &d, uint8_t kind, int bx, int by, unsigned long t) {
  const int cx = bx + 20, cy = by + 20;
  switch (kind) {
    case ART_COIN: {  // the ₿ coin spinning, a shine now and then
      unsigned long c = t % 3200;
      const unsigned char *f = c < 1600 ? CELEB_COIN_SPIN[(c / 100) % CELEB_COIN_SPIN_FRAMES]
                                        : CELEB_COIN_SHINE[((c - 1600) * CELEB_COIN_SHINE_FRAMES / 1600) % CELEB_COIN_SHINE_FRAMES];
      d.drawXbm(bx, by, CELEB_COIN_SIZE, CELEB_COIN_SIZE, f);
      break;
    }
    case ART_GLOBE: {  // a globe turning
      d.drawCircle(cx, cy, 17);
      d.drawHorizontalLine(cx - 17, cy, 35);
      ellipse(d, cx, cy - 8, 15, 1);
      ellipse(d, cx, cy + 8, 15, 1);
      for (int k = 0; k < 3; k++) {
        float ph = fmodf(t / 2400.0f + k / 3.0f, 1.0f);
        float rx = 17.0f * cosf(ph * 3.14159f);
        if (fabsf(rx) > 1.5f) ellipse(d, cx, cy, fabsf(rx), 17);
        else d.drawVerticalLine(cx, cy - 17, 35);
      }
      break;
    }
    case ART_SATOSHI: {  // a hooded figure, a "?" bobbing above
      d.fillCircle(cx - 2, cy - 4, 11);
      d.fillRect(cx - 14, cy + 4, 24, 15);
      d.fillCircle(cx - 14 + 4, cy + 8, 4);
      d.fillCircle(cx + 10 - 4, cy + 8, 4);
      d.setColor(BLACK);
      d.fillCircle(cx - 2, cy - 2, 6);
      d.setColor(WHITE);
      if ((t / 1800) % 4 != 3) {  // eyes, blinking now and then
        d.setPixel(cx - 4, cy - 3); d.setPixel(cx, cy - 3);
      }
      int bob = (int)(2 * sinf(t / 300.0f));
      d.setFont(ArialMT_Plain_16);
      d.setTextAlignment(TEXT_ALIGN_LEFT);
      d.drawString(cx + 10, by - 2 + bob, "?");
      break;
    }
    case ART_PAPER: {  // the whitepaper, lines typing out
      int x = bx + 7, y = by + 3, w = 26, h = 34;
      d.drawLine(x, y, x + w - 8, y);
      d.drawLine(x + w - 8, y, x + w, y + 8);
      d.drawLine(x + w, y + 8, x + w, y + h);
      d.drawLine(x, y + h, x + w, y + h);
      d.drawVerticalLine(x, y, h + 1);
      d.drawLine(x + w - 8, y, x + w - 8, y + 8);
      d.drawLine(x + w - 8, y + 8, x + w, y + 8);
      d.fillRect(x + 4, y + 5, 10, 2);  // title
      int shown = (t % 3600) / 220;      // lines typed so far
      for (int i = 0; i < 6; i++) {
        int lw = (i % 3 == 2) ? 12 : 18;
        int full = shown - i * 2;
        if (full <= 0) break;
        d.drawHorizontalLine(x + 4, y + 12 + i * 4, min(lw, full * 6));
      }
      break;
    }
    case ART_BLOCKS: {  // blocks chained together, sliding down a column
      // Kept inside the 40 px art box (the fact's text starts just right of
      // it): blocks slide in at the top and out at the bottom
      int off = (int)((t / 50) % 18);
      int x = cx - 8;
      for (int i = -1; i < 3; i++) {
        int y = by - 4 + i * 18 + off;
        d.drawRect(x, y, 12, 12);
        d.drawLine(x, y, x + 3, y - 3); d.drawLine(x + 12, y, x + 15, y - 3);
        d.drawHorizontalLine(x + 3, y - 3, 13); d.drawLine(x + 15, y - 3, x + 15, y + 9);
        d.drawLine(x + 12, y + 12, x + 15, y + 9);
        d.drawRect(x + 4, y + 4, 4, 4);
        d.drawVerticalLine(x + 6, y + 12, 6);   // the link to the next block
      }
      d.setColor(BLACK);
      d.fillRect(x - 1, 0, 18, by);
      d.fillRect(x - 1, by + 41, 18, 64 - (by + 41));
      d.setColor(WHITE);
      break;
    }
    case ART_JAR: {  // a jar filling with coins to 21M
      int x = bx + 7, y = by + 6, w = 26, h = 32;
      d.drawRect(x + 6, y - 3, w - 12, 4);           // lid
      d.drawLine(x + 2, y + 1, x + w - 3, y + 1);
      d.drawVerticalLine(x, y + 4, h - 4); d.drawVerticalLine(x + w - 1, y + 4, h - 4);
      d.drawLine(x, y + 4, x + 2, y + 1); d.drawLine(x + w - 1, y + 4, x + w - 3, y + 1);
      d.drawHorizontalLine(x, y + h, w);
      unsigned long c = t % 4200;
      int level = c < 3000 ? (int)((h - 6) * c / 3000) : h - 6;
      for (int row = 0; row * 4 < level; row++)
        for (int col = 0; col < 5; col++) d.fillCircle(x + 4 + col * 4 + (row % 2) * 2, y + h - 3 - row * 4, 1);
      if (c >= 3000 && (c / 200) % 2 == 0) {
        d.setColor(BLACK); d.fillRect(x + 4, y + 12, w - 8, 11); d.setColor(WHITE);
        d.setFont(ArialMT_Plain_10); d.setTextAlignment(TEXT_ALIGN_CENTER);
        d.drawString(x + w / 2, y + 11, "21M");
      }
      break;
    }
    case ART_PICKAXE: {  // a pickaxe chipping at a block, sparks and a coin
      int rx = bx + 22, ry = by + 26;
      d.drawRect(rx, ry, 16, 12);
      d.drawLine(rx + 4, ry + 3, rx + 8, ry + 7); d.drawLine(rx + 10, ry + 2, rx + 12, ry + 9);
      unsigned long c = t % 900;
      float ang = c < 450 ? -1.1f + c / 450.0f * 1.1f : -(c - 450) / 450.0f * 1.1f;  // swing down, lift
      int px = bx + 10, py = by + 32;  // handle end
      int hx = px + (int)(20 * cosf(-0.9f + ang)), hy = py + (int)(20 * sinf(-0.9f + ang));
      d.drawLine(px, py, hx, hy); d.drawLine(px + 1, py, hx + 1, hy);
      float hd = -0.9f + ang + 1.5708f;
      d.drawLine(hx - (int)(8 * cosf(hd)), hy - (int)(8 * sinf(hd)), hx + (int)(8 * cosf(hd)), hy + (int)(8 * sinf(hd)));
      if (c >= 420 && c < 600) {  // hit: sparks
        for (int k = 0; k < 5; k++) {
          float a = -2.6f + k * 0.45f; int r = 4 + (int)((c - 420) / 30);
          d.setPixel(rx + 2 + (int)(r * cosf(a)), ry - 1 + (int)(r * sinf(a)));
        }
      }
      if ((t / 900) % 3 == 2) {  // every third hit a coin pops out
        int cy2 = ry - 4 - (int)(c / 60);
        if (cy2 > by + 2) miniCoin(d, rx + 10, cy2, 4);
      }
      break;
    }
    case ART_NETWORK: {  // nodes linked with no centre, a pulse hopping between them
      int nx[6], ny[6];
      for (int i = 0; i < 6; i++) { nx[i] = cx + (int)(15 * cosf(i * 1.0472f)); ny[i] = cy + (int)(15 * sinf(i * 1.0472f)); }
      static const uint8_t E[9][2] = {{0,1},{1,2},{2,3},{3,4},{4,5},{5,0},{0,3},{1,4},{2,5}};
      for (auto &e : E) d.drawLine(nx[e[0]], ny[e[0]], nx[e[1]], ny[e[1]]);
      for (int i = 0; i < 6; i++) {
        bool lit = (t / 400 + i) % 6 == 0;
        d.fillCircle(nx[i], ny[i], lit ? 4 : 3);
        if (!lit) { d.setColor(BLACK); d.fillCircle(nx[i], ny[i], 1); d.setColor(WHITE); }
      }
      int e = (t / 400) % 9; float u = (t % 400) / 400.0f;
      d.fillCircle(nx[E[e][0]] + (int)((nx[E[e][1]] - nx[E[e][0]]) * u), ny[E[e][0]] + (int)((ny[E[e][1]] - ny[E[e][0]]) * u), 2);
      break;
    }
    case ART_PLANE: {  // a paper plane looping, a dotted trail behind
      float a = t / 700.0f;
      for (int k = 1; k <= 6; k++) {
        float b = a - k * 0.25f;
        d.setPixel(cx + (int)(14 * cosf(b)), cy + (int)(9 * sinf(2 * b) / 1.4f));
      }
      int x = cx + (int)(14 * cosf(a)), y = cy + (int)(9 * sinf(2 * a) / 1.4f);
      float dx = -14 * sinf(a), dy = 9 * 2 * cosf(2 * a) / 1.4f, n = sqrtf(dx * dx + dy * dy);
      dx /= n; dy /= n;
      int tx = x + (int)(7 * dx), ty = y + (int)(7 * dy);
      int lx = x - (int)(5 * dx) + (int)(5 * dy), ly = y - (int)(5 * dy) - (int)(5 * dx);
      int rx2 = x - (int)(5 * dx) - (int)(5 * dy), ry2 = y - (int)(5 * dy) + (int)(5 * dx);
      d.drawLine(tx, ty, lx, ly); d.drawLine(tx, ty, rx2, ry2); d.drawLine(lx, ly, x, y); d.drawLine(rx2, ry2, x, y);
      d.drawLine(tx, ty, x - (int)(4 * dx), y - (int)(4 * dy));
      break;
    }
    case ART_WALLET: {  // a coin drops into a wallet, which bounces
      unsigned long c = t % 1800;
      int bounce = (c > 900 && c < 1100) ? 2 : 0;
      int wx = bx + 5, wy = by + 20 + bounce;
      d.drawRect(wx, wy, 30, 18);
      d.drawLine(wx + 3, wy, wx + 24, wy - 5); d.drawLine(wx + 24, wy - 5, wx + 26, wy);
      d.drawRect(wx + 20, wy + 6, 10, 6); d.fillCircle(wx + 24, wy + 9, 1);
      if (c < 900) {
        int y = by - 4 + (int)(26 * (c / 900.0f) * (c / 900.0f));
        if (y < wy - 4) miniCoin(d, wx + 12, y, 5);
      }
      if (c > 900 && c < 1300) { d.drawLine(wx + 6, wy - 6, wx + 4, wy - 9); d.drawLine(wx + 18, wy - 6, wx + 20, wy - 9); }
      break;
    }
    case ART_PIZZA: {  // a pizza turning, pepperoni and all
      d.drawCircle(cx, cy, 17); d.drawCircle(cx, cy, 14);
      float rot = t / 900.0f;
      for (int k = 0; k < 6; k++) {
        float a = rot + k * 1.0472f;
        d.drawLine(cx, cy, cx + (int)(14 * cosf(a)), cy + (int)(14 * sinf(a)));
        float b = a + 0.52f;
        d.fillCircle(cx + (int)(9 * cosf(b)), cy + (int)(9 * sinf(b)), 2);
      }
      break;
    }
    case ART_SPLIT: {  // a coin bursts into tiny sats and gathers again
      unsigned long c = t % 3000;
      float spread = c < 600 ? 0 : c < 1500 ? (c - 600) / 900.0f : c < 2200 ? 1 : 1 - (c - 2200) / 800.0f;
      if (spread < 0.05f) { miniCoin(d, cx, cy, 11); break; }
      for (int i = 0; i < 24; i++) {
        float a = i * 0.2618f + (i % 2) * 0.13f;
        float r = (5 + (i % 3) * 5) * spread + 2;
        d.fillRect(cx + (int)(r * cosf(a)), cy + (int)(r * sinf(a)), 2, 2);
      }
      if (spread < 0.4f) d.drawCircle(cx, cy, (int)(11 * (1 - spread)));
      break;
    }
    case ART_CLOCK: {  // a clock whose hands race round
      d.drawCircle(cx, cy, 17);
      for (int k = 0; k < 12; k++) {
        float a = k * 0.5236f;
        d.drawLine(cx + (int)(14 * cosf(a)), cy + (int)(14 * sinf(a)), cx + (int)(16 * cosf(a)), cy + (int)(16 * sinf(a)));
      }
      float m = t / 600.0f * 6.2832f / 12, h = m / 12;
      d.drawLine(cx, cy, cx + (int)(13 * cosf(m - 1.5708f)), cy + (int)(13 * sinf(m - 1.5708f)));
      d.drawLine(cx, cy, cx + (int)(8 * cosf(h - 1.5708f)), cy + (int)(8 * sinf(h - 1.5708f)));
      d.drawLine(cx + 1, cy, cx + 1 + (int)(8 * cosf(h - 1.5708f)), cy + (int)(8 * sinf(h - 1.5708f)));
      d.fillCircle(cx, cy, 2);
      break;
    }
    case ART_BULB: {  // a light bulb glowing, rays pulsing out
      d.drawCircle(cx, cy - 4, 10);
      d.setColor(BLACK); d.fillRect(cx - 5, cy + 4, 11, 4); d.setColor(WHITE);
      d.drawLine(cx - 5, cy + 3, cx - 4, cy + 8); d.drawLine(cx + 5, cy + 3, cx + 4, cy + 8);
      d.drawRect(cx - 4, cy + 8, 9, 3); d.drawRect(cx - 3, cy + 11, 7, 3);
      d.drawLine(cx - 2, cy - 2, cx, cy + 2); d.drawLine(cx, cy + 2, cx + 2, cy - 2);  // filament
      int pulse = (t / 250) % 3;
      for (int k = 0; k < 7; k++) {
        float a = -3.1416f + k * 0.5236f;
        int r1 = 13 + pulse, r2 = 16 + pulse;
        d.drawLine(cx + (int)(r1 * cosf(a)), cy - 4 + (int)(r1 * sinf(a)), cx + (int)(r2 * cosf(a)), cy - 4 + (int)(r2 * sinf(a)));
      }
      break;
    }
  }
}
