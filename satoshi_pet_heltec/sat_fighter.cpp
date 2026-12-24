// Sat Fighter, solo against the computer (see new_games.h; the rules are in
// sat_fighter_logic.h).
//
// Your pet (wearing its shop item) stands on the left, the computer's pet on
// the right, facing each other. Tap: shoot a sat. Hold: jump. Best of 3
// rounds, 3 hearts each. A run is matches one after another: the score is
// the win streak (matches won in a row); the first match lost ends the run.
// One game coin a run. The computer gets a little sharper with each match won.
//
// The pets are drawn at full size with what they wear (shop.cpp), then
// shrunk 2.5x by OR-ing blocks of pixels so thin lines survive (as on the
// versus screen), to SF_PET_W x SF_PET_H.

#include "new_games.h"
#include <esp_task_wdt.h>
#include <esp_random.h>
#include "sat_fighter_logic.h"
#include "button_handler.h"
#include "config.h"
#include "display_assets.h"
#include "economy.h"
#include "game_icons.h"
#include "pet_blob.h"
#include "shop.h"
#include "sound.h"
#include "ui_bits.h"

extern GanamosConfig ganamosConfig;
extern uint8_t gameDifficulty();
extern void renderInsufficientCoinsForGame(SSD1306Wire &display, int required, int available);
extern int getLocalCoins();
extern bool spendCoinsLocal(int amount, const char *action);
extern PetKind petKindNow();
extern bool anyButtonDown();

static const ToneNote SF_SHOOT[] = {{1760, 25}, {2349, 30}};
static const ToneNote SF_OUCH[] = {{196, 90}, {147, 140}};
static const ToneNote SF_BONK[] = {{1319, 40}, {1047, 50}};       // you hit the computer
static const ToneNote SF_BLOCK[] = {{880, 40}, {660, 60}};
static const ToneNote SF_CANCEL[] = {{1200, 20}, {600, 30}};
static const ToneNote SF_POWER_UP[] = {{1047, 60}, {1319, 60}, {1568, 90}};
static const ToneNote SF_TICK[] = {{880, 60}};
static const ToneNote SF_GO[] = {{1319, 80}, {0, 20}, {1760, 160}};
static const ToneNote SF_WIN[] = {{988, 110}, {1175, 110}, {1319, 110}, {1568, 260}};
static const ToneNote SF_LOSE[] = {{392, 200}, {0, 60}, {330, 220}, {0, 60}, {262, 300}};

static const int FULL_W = 64, FULL_H = 80;   // shopCompositePet's box
static const float SHRINK = 2.5f;

struct SfPic { uint8_t px[SF_PET_W * SF_PET_H]; int l = 0, r = 0; };

// The pet wearing `item`, shrunk into SF_PET_W x SF_PET_H, feet on the bottom
static bool makePic(PetKind kind, const char *item, SfPic &out, bool feather) {
  uint8_t *full = (uint8_t *)malloc(FULL_W * FULL_H);
  if (!full) return false;
  shopCompositePet(kind, item, full, FULL_W, FULL_H, ganamosConfig.referralCount, feather);   // only yours wears things
  memset(out.px, 0, sizeof(out.px));
  int w = (int)ceilf(FULL_W / SHRINK), h = (int)ceilf(FULL_H / SHRINK);   // 26 x 32
  int ox = (SF_PET_W - w) / 2, oy = SF_PET_H - h;
  for (int y = 0; y < FULL_H; y++)
    for (int x = 0; x < FULL_W; x++) {
      if (!full[y * FULL_W + x]) continue;
      int sx = ox + (int)(x / SHRINK), sy = oy + (int)(y / SHRINK);
      if (sx >= 0 && sx < SF_PET_W && sy >= 0 && sy < SF_PET_H) out.px[sy * SF_PET_W + sx] = 1;
    }
  free(full);
  return true;
}

static void blitPic(SSD1306Wire &d, const SfPic &m, int x, int y, bool flip) {
  for (int j = 0; j < SF_PET_H; j++) {
    int py = y + j;
    if (py < 0 || py > 63) continue;
    for (int i = 0; i < SF_PET_W; i++) {
      if (!m.px[j * SF_PET_W + i]) continue;
      int px = x + (flip ? SF_PET_W - 1 - i : i);
      if (px >= 0 && px < 128) d.setPixel(px, py);
    }
  }
}

// The shield: a curved line in front of the pet
static void drawShield(SSD1306Wire &d, int petX, int top, bool facingRight, unsigned long t) {
  int bx = facingRight ? petX + SF_PET_W - 1 : petX;
  int bulge = (t / 200) % 2 ? 3 : 2;
  for (int j = 0; j <= 24; j++) {
    int off = (int)lroundf(bulge * sinf(3.14159f * j / 24.0f));
    int x = facingRight ? bx + off : bx - off;
    d.setPixel(x, top + 6 + j);
  }
}

static void hearts(SSD1306Wire &d, int n, bool left) {
  for (int k = 0; k < n; k++) uiHeart(d, left ? 1 + k * 9 : 120 - k * 9, 1);
}

// A banner across the middle on a dark box (round starts and ends)
static void banner(SSD1306Wire &d, const String &text) {
  d.setFont(ArialMT_Plain_16);
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  int w = d.getStringWidth(text);
  d.setColor(BLACK);
  d.fillRect(64 - w / 2 - 4, 12, w + 8, 20);
  d.setColor(WHITE);
  d.drawRect(64 - w / 2 - 4, 12, w + 8, 20);
  d.drawString(64, 13, text);
}

static void drawFrame(SSD1306Wire &d, const SfState &s, const SfPic pics[2], unsigned long now) {
  d.clear();
  d.drawHorizontalLine(0, SF_GROUND, 128);
  // Hearts in the top corners, the rounds won in the middle
  hearts(d, s.pet[0].hearts, true);
  hearts(d, s.pet[1].hearts, false);
  d.setFont(ArialMT_Plain_10);
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  d.drawString(64, -1, String(s.pet[0].rounds) + " - " + String(s.pet[1].rounds));

  // The power-up (blinks in its last second)
  if (s.power.on) {
    bool show = !(s.power.age > SF_POWER_DRIFT + SF_POWER_HOVER - 40 && (now / 120) % 2);
    if (show) {
      const unsigned char *icon = s.power.kind == SF_POWER_BOLT ? SF_BOLT_ICON : SF_SHIELD_ICON;
      d.drawXbm((int)lroundf(s.power.x), (int)lroundf(s.power.y), SF_POWER_ICON, SF_POWER_ICON, icon);
    }
  }

  // The pets, facing each other; one that was hit blinks
  for (uint8_t i = 0; i < 2; i++) {
    const SfPet &p = s.pet[i];
    int x = (int)sfPetX(i), top = (int)lroundf(sfPetTop(s, i));
    bool visible = p.hurt == 0 || (now / 80) % 2;
    if (visible) blitPic(d, pics[i], x, top, i == 1);
    if (p.shield) drawShield(d, x, top, i == 0, now);
    // The bolt: a small one over its head, flickering in its last 1.5 s
    if (p.bolt && !(p.bolt < 60 && (now / 100) % 2)) d.drawXbm(x + SF_PET_W / 2 - 5, max(top - 11, 10), SF_POWER_ICON, SF_POWER_ICON, SF_BOLT_ICON);
  }

  // Sats in flight: a spinning coin, a big ₿ coin with the bolt
  for (int k = 0; k < 2 * SF_MAX_SHOTS; k++) {
    const SfShot &sh = s.shots[k];
    if (!sh.on) continue;
    int x = (int)lroundf(sh.x), y = (int)lroundf(sh.y);
    if (sh.big) {
      uiCoin(d, x + SF_SHOT_BIG / 2, y + SF_SHOT_BIG / 2);
    } else {
      d.drawXbm(x, y, 8, 8, bitcoin_spin_frames[(now / 90 + k) % 4]);
    }
    // A little trail behind it
    int tx = sh.vx > 0 ? x - 3 : x + (sh.big ? SF_SHOT_BIG : SF_SHOT) + 1;
    d.drawHorizontalLine(tx, y + (sh.big ? 6 : 4), 2);
  }

  // Round banners
  if (s.phase == SF_ROUND_START) {
    if (s.phaseLeft > 14) banner(d, "Round " + String(s.round));
    else banner(d, "Fight!");
  } else if (s.phase == SF_ROUND_OVER) {
    banner(d, s.roundWinner == 0 ? String("Round won!") : s.roundWinner == 1 ? String("Round lost") : String("Draw"));
  }
  d.display();
}

// A short card between matches ("Streak: 2") and after the last one; a
// press after half a second skips it
static void streakCard(SSD1306Wire &d, int streak, const char *top, unsigned long ms) {
  d.clear();
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  d.setFont(ArialMT_Plain_10);
  d.drawString(64, 6, top);
  d.setFont(ArialMT_Plain_24);
  d.drawString(64, 22, "Streak: " + String(streak));
  d.display();
  bool armed = !anyButtonDown();
  for (unsigned long st = millis(); millis() - st < ms;) {
    esp_task_wdt_reset();
    soundUpdate();
    bool down = anyButtonDown();
    if (!down) armed = true;
    else if (armed && millis() - st > 500) break;
    delay(20);
  }
  while (anyButtonDown()) { esp_task_wdt_reset(); soundUpdate(); delay(10); }
}

// Plays one match; true if you won it
static bool satFighterMatch(SSD1306Wire &d, const SfPic pics[2], uint16_t streak) {
  SfState s;
  sfSetupSkill(s, sfSkillForRun(gameDifficulty(), streak), esp_random());   // sharper with each win
  DebouncedButton bExt, bPrg;
  debounceInit(bExt, BUTTON_PIN_EXTERNAL);
  debounceInit(bPrg, BUTTON_PIN_PRG);
  bool armed = !(debounceIsDown(bExt) || debounceIsDown(bPrg));   // a press held from the menu doesn't count
  SfPress press;
  bool pendingShot = false, pendingJump = false;
  unsigned long lastFrame = millis();
  unsigned long overAt = 0;

  while (true) {
    unsigned long now = millis();
    // Buttons are read every pass, between frames too, so a quick tap is never missed
    debounceUpdate(bExt, now);
    debounceUpdate(bPrg, now);
    bool down = debounceIsDown(bExt) || debounceIsDown(bPrg);
    if (!down) armed = true;
    if (armed) {
      uint8_t ev = sfPressUpdate(press, down, (uint32_t)now);
      if (ev == SF_PRESS_TAP) pendingShot = true;
      if (ev == SF_PRESS_HOLD) pendingJump = true;
    }
    if (now - lastFrame < SF_FRAME_MS) {
      soundUpdate();
      delay(2);
      continue;
    }
    int steps = (now - lastFrame) >= 2 * SF_FRAME_MS ? 2 : 1;
    lastFrame = now;
    esp_task_wdt_reset();
    soundUpdate();

    for (int k = 0; k < steps; k++) {
      SfInput in;
      in.shoot[0] = pendingShot;
      in.jump[0] = pendingJump;
      pendingShot = pendingJump = false;
      sfCpuThink(s, 1, in);
      SfEvents ev = sfStep(s, in);
      // Sounds: the most important one this frame
      if (ev.matchOver) soundPlay(s.matchWinner == 0 ? SF_WIN : SF_LOSE, s.matchWinner == 0 ? 4 : 5, false);
      else if (ev.hit[0]) soundPlay(SF_OUCH, 2, false);
      else if (ev.hit[1]) soundPlay(SF_BONK, 2, false);
      else if (ev.blocked[0] || ev.blocked[1]) soundPlay(SF_BLOCK, 2, false);
      else if (ev.caught >= 0) soundPlay(SF_POWER_UP, 3, false);
      else if (ev.cancel) soundPlay(SF_CANCEL, 2, false);
      else if (ev.fight) soundPlay(SF_GO, 3, false);
      else if (ev.shot[0]) soundPlay(SF_SHOOT, 2, false);
      if (s.phase == SF_ROUND_START && s.phaseLeft == SF_ROUND_INTRO - 1) soundPlay(SF_TICK, 1, false);   // "Round n"
    }
    drawFrame(d, s, pics, now);

    if (s.phase == SF_MATCH_OVER) {
      if (!overAt) overAt = now;
      // "You win!" / "You lose" over the last frame for a moment
      d.setColor(BLACK);
      d.fillRect(24, 14, 80, 24);
      d.setColor(WHITE);
      d.drawRect(24, 14, 80, 24);
      d.setFont(ArialMT_Plain_16);
      d.setTextAlignment(TEXT_ALIGN_CENTER);
      d.drawString(64, 17, s.matchWinner == 0 ? "You win!" : "You lose");
      d.display();
      if (now - overAt > 1800) break;
    }
  }

  while (soundBusy() || anyButtonDown()) {
    esp_task_wdt_reset();
    soundUpdate();
    delay(10);
  }
  Serial.printf("Sat Fighter match: rounds %d-%d\n", s.pet[0].rounds, s.pet[1].rounds);
  return s.matchWinner == 0;
}

// One run: matches until one is lost; returns the streak
static int satFighterRun(SSD1306Wire &d) {
  Serial.println(F("Starting Sat Fighter"));
  d.clear();
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  d.setFont(ArialMT_Plain_16);
  d.drawString(64, 4, "Sat Fighter");
  d.setFont(ArialMT_Plain_10);
  d.drawString(64, 26, "Tap: shoot   Hold: jump");
  d.drawString(64, 39, "Win in a row!");
  d.display();

  // Your pet with what it wears; the computer's is another kind, plain
  static SfPic pics[2];
  PetKind mine = petKindNow();
  PetKind theirs = mine == PET_CAT ? PET_DOG : PET_CAT;
  bool ok = makePic(mine, ganamosConfig.wearing.c_str(), pics[0], shopFeatherOn()) && makePic(theirs, "", pics[1], false);
  for (unsigned long t = millis(); millis() - t < 2000;) {
    esp_task_wdt_reset();
    soundUpdate();
    delay(20);
  }
  if (!ok) {
    Serial.println(F("Sat Fighter: no memory for the pets"));
    return 0;
  }
  SfRun run;
  while (!run.over) {
    sfRunNoteMatch(run, satFighterMatch(d, pics, run.streak));
    if (!run.over) streakCard(d, run.streak, "Next match!", 2200);
  }
  streakCard(d, run.streak, "Run over", 1800);
  Serial.printf("Sat Fighter run over: streak %d\n", run.streak);
  return run.streak;
}

int handleSatFighterGame(SSD1306Wire &display) {
  int localCoins = getLocalCoins();
  if (localCoins < ganamosConfig.gameCost) {
    renderInsufficientCoinsForGame(display, ganamosConfig.gameCost, localCoins);
    return 0;
  }
  if (!spendCoinsLocal(ganamosConfig.gameCost, "game")) return 0;
  int score = satFighterRun(display);
  return finishGameWithScore(display, GAME_SATFIGHTER, score);
}
