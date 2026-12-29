// Pong, solo (see new_games.h; the rules are in pong_logic.h).
//
// Your paddle is on the left and slides up and down by itself; a tap turns
// it around. The computer plays the right; the top and bottom are walls.
// Score: 1 for every return you make, 3 each time the computer misses. You
// have 3 balls; the game ends when you've let 3 past.

#include "new_games.h"
#include <esp_task_wdt.h>
#include "watchdog.h"
#include <esp_random.h>
#include "pong_logic.h"
#include "pb_cues.h"
#include "button_handler.h"
#include "config.h"
#include "economy.h"
#include "pet_blob.h"
#include "sound.h"
#include "ui_bits.h"

extern GanamosConfig ganamosConfig;
extern uint8_t gameDifficulty();
extern void renderInsufficientCoinsForGame(SSD1306Wire &display, int required, int available);
extern int getLocalCoins();
extern bool spendCoinsLocal(int amount, const char *action);

static const ToneNote PONG_HIT[] = {{1319, 30}};
static const ToneNote PONG_CPU_HIT[] = {{988, 30}};
static const ToneNote PONG_WALL[] = {{660, 18}};
static const ToneNote PONG_MISS[] = {{196, 90}, {147, 140}};
static const ToneNote PONG_POINT[] = {{1568, 45}, {2093, 70}};

static void drawPaddle(SSD1306Wire &d, const PongState &s, uint8_t sd) {
  const PongSide &p = s.side[sd];
  int pos = (int)lroundf(p.pos);
  if (p.kind == PONG_KIND_WALL) {
    // A wall: the edge row or column
    switch (sd) {
      case PONG_LEFT: d.drawVerticalLine(0, 0, PONG_H); break;
      case PONG_RIGHT: d.drawVerticalLine(PONG_W - 1, 0, PONG_H); break;
      case PONG_TOP: d.drawHorizontalLine(0, 0, PONG_W); break;
      default: d.drawHorizontalLine(0, PONG_H - 1, PONG_W); break;
    }
    return;
  }
  switch (sd) {
    case PONG_LEFT: d.fillRect(1, pos, PONG_PADDLE_T, p.len); break;
    case PONG_RIGHT: d.fillRect(PONG_W - 1 - PONG_PADDLE_T, pos, PONG_PADDLE_T, p.len); break;
    case PONG_TOP: d.fillRect(pos, 1, p.len, PONG_PADDLE_T); break;
    default: d.fillRect(pos, PONG_H - 1 - PONG_PADDLE_T, p.len, PONG_PADDLE_T); break;
  }
}

// Plays one game; returns the score
static int pongRun(SSD1306Wire &d) {
  Serial.println(F("Starting Pong"));
  DebouncedButton bExt, bPrg;

  // A top score to aim for first (pb_cues.h; a press skips it), then the tips
  pbTargetCard(d, "Get ready...");
  d.clear();
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  d.setFont(ArialMT_Plain_16);
  d.drawString(64, 4, "Pong");
  d.setFont(ArialMT_Plain_10);
  d.drawString(64, 26, "Tap to turn around");
  d.drawString(64, 39, "Get it past the CPU");
  if (!pbTargetDrawTipsLine(d, 52)) pbCueDrawLine(d, 0, PB_PAUSE_READY, 52);
  d.display();
  for (unsigned long t = millis(); millis() - t < 1800;) {
    feedWatchdog();
    soundUpdate();
    delay(20);
  }
  // A press held from the menu doesn't count as the first tap
  debounceInit(bExt, BUTTON_PIN_EXTERNAL);
  debounceInit(bPrg, BUTTON_PIN_PRG);

  PongState s;
  pongSetupSolo(s, gameDifficulty(), esp_random());
  int score = 0;
  int balls = PONG_SOLO_BALLS;
  int8_t missed = -1;
  // "+1" / "+3" floats up for a moment
  struct Pop { int x, y; unsigned long at; uint8_t pts; bool on; };
  Pop pop = {0, 0, 0, 0, false};
  unsigned long scoredAt = 0;
  unsigned long lastFrame = millis();

  while (true) {
    unsigned long now = millis();
    if (now - lastFrame < PONG_FRAME_MS) {
      soundUpdate();
      delay(2);
      continue;
    }
    // At most two steps to catch up after a slow frame
    int steps = (now - lastFrame) >= 2 * PONG_FRAME_MS ? 2 : 1;
    lastFrame = now;
    feedWatchdog();
    soundUpdate();

    PongInput in;
    bool pressed = (debounceUpdate(bExt, now) == 1) | (debounceUpdate(bPrg, now) == 1);
    if (pressed) in.tap = 1 << PONG_LEFT;
    for (int k = 0; k < steps; k++) {
      PongEvents ev = pongStep(s, in);
      in.tap = 0;
      if (ev.paddle == PONG_LEFT) {
        score++;
        scoredAt = now;
        pop = {12, constrain((int)s.by, 26, 56), now, 1, true};   // its "+1" rises 26 px: never above y 0
        soundPlay(PONG_HIT, 1, false);
      } else if (ev.paddle >= 0) {
        soundPlay(PONG_CPU_HIT, 1, false);
      } else if (ev.wall) {
        soundPlay(PONG_WALL, 1, false);
      }
      if (ev.missed == PONG_LEFT) {
        balls--;
        missed = ev.missed;
        soundPlay(PONG_MISS, 2, false);
      } else if (ev.missed >= 0) {
        score += PONG_CPU_MISS_POINTS;
        scoredAt = now;
        missed = ev.missed;
        pop = {104, constrain((int)s.by, 26, 56), now, PONG_CPU_MISS_POINTS, true};
        soundPlay(PONG_POINT, 2, false);
      }
    }
    // After a miss: once the ball is off the screen, serve again (to the
    // side that missed), or the game's over
    if (s.phase == PONG_OUT && pongBallGone(s)) {
      if (balls <= 0) break;
      pongServe(s, (uint8_t)(missed >= 0 ? missed : PONG_LEFT));
      missed = -1;
    }

    // Draw
    d.clear();
    for (int y = 2; y < PONG_H - 2; y += 4) d.drawVerticalLine(63, y, 2);   // the net
    // Score in the middle at the top, the balls left top left
    d.setFont(ArialMT_Plain_10);
    d.setTextAlignment(TEXT_ALIGN_CENTER);
    String num = String(score);
    int w = d.getStringWidth(num);
    d.setColor(BLACK);
    d.fillRect(64 - w / 2 - 2, 2, w + 4, 12);
    d.setColor(WHITE);
    bool justScored = scoredAt && now - scoredAt < 250;
    d.drawString(64, justScored ? 1 : 2, num);
    for (int b = 0; b < balls; b++) uiDot(d, 10 + b * 7, 7);
    // No pet here: twinkles right of the score when close to the best, a
    // small crown left of it once past it
    pbCueScore(score);
    pbCueSparkles(d, 64 - w / 2 - 2, 2, w + 4, 12, PB_RIGHT);
    pbCueCrown(d, 64 - w / 2 - 8, 10, true);
    if (pop.on) {
      unsigned long age = now - pop.at;
      if (age >= 650) pop.on = false;
      else d.drawString(pop.x + 8, pop.y - 12 - (int)(age * 14 / 650), "+" + String(pop.pts));
    }
    for (uint8_t sd = 0; sd < 4; sd++) drawPaddle(d, s, sd);
    // The ball (blinking while it waits to be served)
    if (s.phase != PONG_SERVE || (s.serveLeft / 4) % 2 == 0) {
      d.fillRect((int)lroundf(s.bx - 1.5f), (int)lroundf(s.by - 1.5f), PONG_BALL, PONG_BALL);
    }
    pbCueFlash(d);
    d.display();
  }

  // Let the last sound finish, and don't carry a held press onward
  extern bool anyButtonDown();
  while (soundBusy() || anyButtonDown()) {
    feedWatchdog();
    soundUpdate();
    delay(10);
  }
  Serial.printf("Pong over: %d\n", score);
  return score;
}

int handlePongGame(SSD1306Wire &display) {
  int localCoins = getLocalCoins();
  if (localCoins < ganamosConfig.gameCost) {
    renderInsufficientCoinsForGame(display, ganamosConfig.gameCost, localCoins);
    return 0;
  }
  if (!spendCoinsLocal(ganamosConfig.gameCost, "game")) return 0;
  pbCueBegin(GAME_PONG);
  int score = pongRun(display);
  return finishGameWithScore(display, GAME_PONG, score);
}
