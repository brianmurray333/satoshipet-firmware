// Hidden games and the "New game!" alert (see released_games.h).

#include "released_games.h"
#include <Preferences.h>
#include <esp_task_wdt.h>
#include "watchdog.h"
#include <math.h>
#include "config.h"
#include "economy.h"
#include "hold_press.h"
#include "menu_icons.h"
#include "pet_blob.h"
#include "shop.h"
#include "sound.h"
#include "ui_bits.h"

extern bool anyButtonDown();
extern GanamosConfig ganamosConfig;
extern int petStateFrameCount(int state);

static const char *NVS_NS = "sp-games";
static bool s_loaded = false;
static uint8_t s_released = 0;
static uint8_t s_announced = 0;
static bool s_sleptSinceLast = true;   // the first alert doesn't need a sleep first

static void load() {
  if (s_loaded) return;
  s_loaded = true;
  Preferences p;
  if (p.begin(NVS_NS, true)) {
    s_released = p.getUChar("released", 0) & RG_ALL;
    s_announced = p.getUChar("announced", 0) & RG_ALL;
    p.end();
  }
}

static void save(const char *key, uint8_t v) {
  Preferences p;
  if (p.begin(NVS_NS, false)) {
    p.putUChar(key, v);
    p.end();
  }
}

uint8_t releasedGamesMask() {
  load();
  return s_released;
}

void releasedGamesApply(uint8_t mask) {
  load();
  mask &= RG_ALL;
  if (mask == s_released) return;
  Serial.printf("Released games: 0x%02x -> 0x%02x\n", s_released, mask);
  s_released = mask;
  save("released", mask);
}

static uint8_t bitFor(uint8_t petGame) {
  switch (petGame) {
    case GAME_PONG: return RG_PONG;
    case GAME_SATFIGHTER: return RG_SATFIGHTER;
    default: return 0;
  }
}

bool gameReleased(uint8_t petGame) {
  uint8_t b = bitFor(petGame);
  return b == 0 || (releasedGamesMask() & b) != 0;
}

uint8_t newGameWaiting() {
  load();
  return nextGameToAnnounce(s_released, s_announced);
}

bool newGameSleptSinceLast(bool screenAsleep) {
  if (screenAsleep) s_sleptSinceLast = true;
  return s_sleptSinceLast;
}

void releasedGamesClearLocal() {
  Preferences p;
  if (p.begin(NVS_NS, false)) {
    p.clear();
    p.end();
  }
  s_loaded = true;
  s_released = 0;
  s_announced = 0;
  s_sleptSinceLast = true;
}

// ---- the alert ----
// The kid's pet (happy, with what it wears) hops on the left. "New" / "game!"
// pops in big on the right with twinkles, then gives way to the game's
// picture with its name under it.

static const unsigned long NG_ALERT_MS = 9000;   // long enough to look over after hearing it
static const unsigned long NG_NAME_AT = 1900;   // the words give way to the game
static const ToneNote NEW_GAME_TUNE[] = {
  {784, 80}, {0, 20}, {988, 80}, {0, 20}, {1175, 80}, {0, 20}, {1568, 160}, {0, 40}, {1319, 90}, {1568, 220}
};

static void alertFrame(SSD1306Wire &d, unsigned long t, uint8_t bit) {
  d.clear();
  // The pet: excited, little hops the whole time
  int lift = (int)lroundf(fabsf(sinf(t / 170.0f)) * 4);
  int frames = petStateFrameCount(0);
  int frame = frames > 1 ? (int)((t / 260) % frames) : 0;
  int cx, cy;
  drawPetInBox(d, -4, 0 /* idle, happy */, frame, ganamosConfig.wearing, lift, cx, cy);

  const int RX = 94;   // the middle of the right side (62 to 126)
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  if (t < NG_NAME_AT) {
    if (t > 250) {
      d.setFont(ArialMT_Plain_16);
      int pop = t < 400 ? 2 : 0;
      d.drawString(RX, 8 - pop, "New");
      d.drawString(RX, 28 - pop, "game!");
    }
  } else {
    // The game's picture drops in, its name under it
    unsigned long g = t - NG_NAME_AT;
    int drop = g < 300 ? (int)((300 - g) / 20) : 0;
    uint8_t icon = bit == RG_PONG ? MICON_PONG : MICON_SATFIGHTER;
    drawMenuIcon(d, icon, RX - 14, 2 - drop, t);
    const char *name = bit == RG_PONG ? "Pong" : "Sat Fighter";
    d.setFont(ArialMT_Plain_16);
    if (d.getStringWidth(name) > 64) d.setFont(ArialMT_Plain_10);
    if (g > 200) d.drawString(RX, 36, name);
  }
  // Twinkles round the words
  if (t > 400) {
    static const int8_t S[4][2] = {{66, 6}, {123, 10}, {64, 50}, {124, 54}};
    for (int k = 0; k < 4; k++) {
      int ph = (int)(((t / 170) + k) % 3);
      if (ph) uiSpark(d, S[k][0], S[k][1], ph);
    }
  }
  d.display();
}

void runNewGameAlert(SSD1306Wire &d) {
  load();
  uint8_t bit = nextGameToAnnounce(s_released, s_announced);
  if (!bit) return;
  s_announced |= bit;
  save("announced", s_announced);   // once only, even if a press skips it
  s_sleptSinceLast = false;
  Serial.printf("New game! %s\n", bit == RG_PONG ? "Pong" : "Sat Fighter");
  soundPlay(NEW_GAME_TUNE, sizeof(NEW_GAME_TUNE) / sizeof(NEW_GAME_TUNE[0]));
  holdPressSwallow();
  for (unsigned long st = millis(); millis() - st < NG_ALERT_MS;) {
    feedWatchdog();
    soundUpdate();
    unsigned long t = millis() - st;
    digitalWrite(RGB_LED, (t / 250) % 2 ? HIGH : LOW);
    alertFrame(d, t, bit);
    if (t > 600 && holdPressUpdate(anyButtonDown()) != PRESS_NONE) break;
    delay(30);
  }
  digitalWrite(RGB_LED, LOW);
  holdPressSwallow();
}
