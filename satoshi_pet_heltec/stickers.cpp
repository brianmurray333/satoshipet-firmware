// Pet stickers for "Ask for more jobs" (see stickers.h). The same scenes are
// drawn by the server for the parent's email (ganamos lib/pet-stickers/render.ts),
// so a change here should be made there too.

#include "stickers.h"
#include <esp_task_wdt.h>
#include "watchdog.h"
#include "hold_press.h"
#include "menu_icons.h"
#include "sound.h"

extern bool anyButtonDown();
extern void playMenuSelectTone();
// pet_blob.cpp: the current pet's frames (state: 0 default, 1 eat, 2 sad, 3 die)
extern const uint8_t *petStateFrame(int state, int index, int &w, int &h);
extern int petStateFrameCount(int state);

enum { ST_DEFAULT = 0, ST_EAT = 1, ST_SAD = 2, ST_DIE = 3 };

static const char *const STICKER_IDS[STICKER_COUNT] = {"ma", "please", "bored", "sats", "sign", "coach", "nojobs"};

const char *stickerApiId(int sticker) {
  return (sticker >= 0 && sticker < STICKER_COUNT) ? STICKER_IDS[sticker] : nullptr;
}

static const unsigned char STK_COIN[4][8] PROGMEM = {
  {0x3c, 0x42, 0x99, 0xa5, 0xa5, 0x99, 0x42, 0x3c},
  {0x3c, 0x42, 0x95, 0xa9, 0xa9, 0x95, 0x42, 0x3c},
  {0x3c, 0x42, 0xa5, 0x99, 0x99, 0xa5, 0x42, 0x3c},
  {0x3c, 0x42, 0xa9, 0x95, 0x95, 0xa9, 0x42, 0x3c},
};
static const unsigned char STK_HEART[] PROGMEM = {0x36, 0x7F, 0x7F, 0x3E, 0x1C, 0x08};

// XBM at (x, y), optionally mirrored; pixels off the screen are skipped
static void xbm(SSD1306Wire &d, int x, int y, int w, int h, const uint8_t *bits, bool flip = false) {
  int rb = (w + 7) >> 3;
  for (int j = 0; j < h; j++) {
    int py = y + j;
    if (py < 0 || py > 63) continue;
    for (int i = 0; i < w; i++) {
      if (!((pgm_read_byte(bits + j * rb + (i >> 3)) >> (i & 7)) & 1)) continue;
      int px = x + (flip ? w - 1 - i : i);
      if (px >= 0 && px < 128) d.setPixel(px, py);
    }
  }
}

// The pet's frame, bottom-aligned and centered in a 60x51 box at (x, y)
static void pet(SSD1306Wire &d, int state, int index, int x, int y, bool flip = false) {
  int w, h;
  const uint8_t *f = petStateFrame(state, index, w, h);
  xbm(d, x + (60 - w) / 2, y + 51 - h, w, h, f, flip);
}

static void text(SSD1306Wire &d, int x, int y, const char *s, int size) {
  d.setFont(size == 24 ? ArialMT_Plain_24 : size == 16 ? ArialMT_Plain_16 : ArialMT_Plain_10);
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  d.drawString(x, y, s);
}

void drawSticker(SSD1306Wire &d, int sticker, unsigned long t, int top, int h) {
  const int y0 = top + (h - 51);
  const int cy = top + (h + 1) / 2;
  switch (sticker) {
    case STICKER_MA: {
      int hop = (int)roundf(fabsf(sinf(t / 140.0f)) * 5);
      int y = y0 - hop;
      pet(d, ST_DEFAULT, (t / 280) % 2 ? 4 : 1, 0, y);
      if ((t / 140) % 2 == 0) {   // shouting
        d.drawLine(57, y + 30, 62, y + 27);
        d.drawLine(58, y + 35, 64, y + 35);
        d.drawLine(57, y + 40, 62, y + 43);
      }
      int shake = (t / 60) % 2;
      if (t % 2400 < 900) text(d, 96 + shake, cy - 14, "MA!", 24);
      else {
        text(d, 96, cy - 20 + shake, "MORE", 16);
        text(d, 96 - shake, cy, "JOBS!", 16);
      }
      break;
    }
    case STICKER_PLEASE: {
      pet(d, ST_SAD, t % 3000 > 2800 ? 1 : 0, 0, y0);
      for (int k = 0; k < 3; k++) {   // hearts floating up
        float u = fmodf(t / 2200.0f + k / 3.0f, 1.0f);
        int hx = 46 + (int)roundf(sinf(u * 6.28f + k) * 4) + k * 3;
        int hy = y0 + 34 - (int)roundf(u * 34);
        if (hy >= top && u < 0.92f) xbm(d, hx, hy, 7, 6, STK_HEART);
      }
      text(d, 94, cy - 18, "Pretty", 16);
      text(d, 94, cy + 1, "please?", 16);
      break;
    }
    case STICKER_BORED: {
      static const uint8_t SEQ[] = {0, 1, 2, 3, 3, 4, 5, 6, 7, 6, 5, 4};
      int i = min((int)((t % 6000) / 260), (int)sizeof(SEQ) - 1);
      pet(d, ST_DIE, SEQ[i], -2, y0);   // melting into a puddle
      text(d, 96, cy - 24, "I'm", 10);
      text(d, 96, cy - 14, "SO", 24);
      text(d, 96, cy + 10, "bored", 10);
      break;
    }
    case STICKER_SATS: {
      pet(d, ST_EAT, (t / 180) % petStateFrameCount(ST_EAT), 0, y0);
      for (int k = 0; k < 3; k++) {   // coins raining down
        float u = fmodf(t / 1400.0f + k / 3.0f, 1.0f);
        xbm(d, 66 + k * 20, top - 8 + (int)roundf(u * (h - 10)), 8, 8, STK_COIN[(t / 120 + k) % 4]);
      }
      int by = cy - 13;
      d.setColor(BLACK);   // the coins pass behind the caption
      d.fillRect(62, by, 66, 27);
      d.setColor(WHITE);
      text(d, 95, by + 1, "Show me", 10);
      text(d, 95, by + 11, "the sats!", 16);
      break;
    }
    case STICKER_SIGN: {
      static const uint8_t SEQ[] = {0, 1, 0, 3, 4, 0};
      pet(d, ST_DEFAULT, SEQ[(t / 400) % sizeof(SEQ)], -8, y0);
      int bob = (t / 500) % 2;
      int sx = 54, sy = top + 4 + bob, sw = 74, sh = min(30, h - 14);
      d.fillRect(sx + sw / 2 - 1, sy + sh, 3, top + h - sy - sh);   // the stick
      d.drawRect(sx, sy, sw, sh);
      d.drawRect(sx + 1, sy + 1, sw - 2, sh - 2);
      text(d, sx + sw / 2, sy + (sh >= 30 ? 4 : 2), "WILL WORK", 10);
      text(d, sx + sw / 2, sy + (sh >= 30 ? 15 : 12), "FOR SATS", 10);
      break;
    }
    case STICKER_COACH: {
      int side = (t / 600) % 2;
      int hop = (int)roundf(sinf((t % 600) / 600.0f * PI) * 6);
      int x = side ? 4 : 0, y = y0 - hop;
      pet(d, ST_DEFAULT, 4, x, y, side);   // hopping side to side
      if (hop > 3) {
        d.drawLine(x - 1 + (side ? 62 : -2), y + 20, x + (side ? 66 : -6), y + 20);
        d.drawLine(x + (side ? 62 : -2), y + 28, x + (side ? 68 : -8), y + 28);
      }
      text(d, 95, cy - 18, "Put me in,", 10);
      text(d, 95, cy - 5, "COACH!", 16);
      break;
    }
    case STICKER_NOJOBS: {
      int i = min((int)((t % 7000) / 500), 7);
      pet(d, ST_SAD, i, 0, y0);   // slowly sadder
      if (i >= 6) {
        int dd = (t % 700) / 70;
        d.setPixel(38, y0 + 30 + dd);
        d.setPixel(38, y0 + 31 + dd);
      }
      text(d, 95, cy - 20, "No", 16);
      text(d, 95, cy, "jobs?", 16);
      break;
    }
    default: {   // the pet on its own, blinking now and then
      static const uint8_t SEQ[] = {0, 0, 0, 3, 0};
      pet(d, ST_DEFAULT, SEQ[(t / 500) % sizeof(SEQ)], 34, y0);
    }
  }
}

int runStickerPicker(SSD1306Wire &d) {
  holdPressSwallow();   // the hold that opened the picker doesn't send
  int sel = 0;
  unsigned long lastInput = millis(), shownAt = millis(), drawnAt = 0;
  while (millis() - lastInput < 30000) {
    feedWatchdog();
    soundUpdate();
    PressEvent ev = holdPressUpdate(anyButtonDown());
    if (holdPressActive()) lastInput = millis();
    if (millis() - drawnAt >= 60) {
      drawnAt = millis();
      d.clear();
      drawSticker(d, sel, drawnAt - shownAt, 0, 51);
      drawPressHints(d, drawnAt, "Send");
      holdPressDrawBar(d, false);
      d.display();
    } else {
      holdPressDrawBar(d);
    }
    if (ev == PRESS_TAP) {
      lastInput = shownAt = millis();
      sel = (sel + 1) % (STICKER_COUNT + 1);   // the last choice: no sticker
      playMenuSelectTone();
    } else if (ev == PRESS_HOLD) {
      return sel;
    }
    delay(5);
  }
  return STICKER_CANCEL;
}
