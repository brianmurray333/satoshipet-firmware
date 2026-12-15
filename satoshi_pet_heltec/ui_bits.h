#pragma once
// Small drawings shared by the screens: a round ₿ coin, round balls, hearts,
// twinkles, a progress bar, a trophy, a coin jar and two faces. Small circles
// are drawn from pixel maps: the display library's drawCircle comes out
// diamond-shaped at these sizes.
#include <Arduino.h>
#include "HT_SSD1306Wire.h"

void uiCoin(SSD1306Wire &d, int cx, int cy);                 // 11x11 ₿ coin, centred
void uiBall(SSD1306Wire &d, int cx, int cy, bool filled);    // 9x9 ball, centred
void uiDot(SSD1306Wire &d, int cx, int cy);                  // 5x5 round dot
void uiHeart(SSD1306Wire &d, int x, int y);                  // 7x6, top left
void uiSpark(SSD1306Wire &d, int x, int y, int r);           // a twinkle (+)
void uiBar(SSD1306Wire &d, int x, int y, int w, int h, float frac);
void uiTrophy(SSD1306Wire &d, int x, int y, bool solid);     // about 35x29, top left
void uiCoinJar(SSD1306Wire &d, int x, int y, int coins);     // 28x36 jar, top left
void uiFace(SSD1306Wire &d, int cx, int cy, int r, bool smile);
// The food's 48x48 bitmap scaled down (0..1), top left
void uiXbmScaled(SSD1306Wire &d, int x, int y, const unsigned char *bmp, int w, int h, float scale);
// 1234567 -> "1,234,567"
String uiCommas(long v);
// Waits up to ms (sound and watchdog serviced) calling frame(t) about every
// 40 ms; a press after minMs ends it early. A press already down must be let
// go first.
void uiAnimate(SSD1306Wire &d, unsigned long ms, void (*frame)(SSD1306Wire &, unsigned long, void *),
               void *ctx, unsigned long minMs = 500);
