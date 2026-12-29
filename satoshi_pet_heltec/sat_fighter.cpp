// Sat Fighter, solo against the computer (see new_games.h; the rules are in
// sat_fighter_logic.h).
//
// Your pet (wearing its shop item) stands on the left, the computer's pet on
// the right, facing each other. Tap: shoot a sat. Hold: jump. Best of 3
// rounds, 3 hearts each. One game coin a match; the score is the match's
// points (sat_fighter_logic.h: hits, jump sats and switching moves score
// more, bonuses for rounds won and for the match), shown big at the top.
// After two standing hits in a row the computer guards: jump and shoot.
//
// The pets are drawn at full size with what they wear (shop.cpp), then
// shrunk 2.5x by OR-ing blocks of pixels so thin lines survive (as on the
// versus screen), to SF_PET_W x SF_PET_H.

#include "new_games.h"
#include <esp_task_wdt.h>
#include <esp_random.h>
#include <new>
#include "sat_fighter_logic.h"
#include "button_handler.h"
#include "config.h"
#include "display_assets.h"
#include "economy.h"
#include "game_icons.h"
#include "pb_cues.h"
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
static const ToneNote SF_GUARD[] = {{523, 30}, {392, 50}};       // its guard stopped your sat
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

// Where the picture's lit pixels are: top row, left and right columns
struct SfBounds { int top = SF_PET_H, l = SF_PET_W, r = -1; };
static SfBounds picBounds(const SfPic &m) {
  SfBounds b;
  for (int j = 0; j < SF_PET_H; j++)
    for (int i = 0; i < SF_PET_W; i++)
      if (m.px[j * SF_PET_W + i]) {
        if (j < b.top) b.top = j;
        if (i < b.l) b.l = i;
        if (i > b.r) b.r = i;
      }
  if (b.r < 0) b = SfBounds{0, 0, SF_PET_W - 1};
  return b;
}

// "Close to your best" (pb_cues.h) on your pet: its picture's bounds, and
// whether it wears something on its head (its picture reaches higher than
// the plain pet's), so the crown goes under the score instead
struct SfCue { SfBounds b; bool hatOn = false; };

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

// Rounds won: a dot per round to win, filled once won, beside the hearts
static void roundDots(SSD1306Wire &d, int won, bool left) {
  for (int k = 0; k < SF_ROUNDS_TO_WIN; k++) {
    int x = left ? 30 + k * 6 : 94 - k * 6;
    if (k < won) d.fillRect(x, 2, 4, 4);
    else d.drawRect(x, 2, 4, 4);
  }
}

// The score: big digits on a black box at the top middle, drawn over
// anything passing behind it; it hops up a pixel when points come in.
// Never drawn above y = 0: the display library drops the top 8 rows of a
// glyph drawn at a negative y (why the old "0 - 0" at y = -1 showed only the
// bottoms of its digits).
static void scoreHud(SSD1306Wire &d, uint32_t points, bool justScored) {
  String num = String((unsigned long)points);
  d.setFont(ArialMT_Plain_16);
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  int w = d.getStringWidth(num);
  d.setColor(BLACK);
  d.fillRect(64 - w / 2 - 2, 0, w + 4, 17);
  d.setColor(WHITE);
  d.drawString(64, justScored ? 0 : 1, num);
}

// The computer's guard: a bracket in front of it
static void drawGuard(SSD1306Wire &d, int petX, int top) {
  int x = petX - 4;
  d.fillRect(x, top + 10, 2, 16);
  d.drawHorizontalLine(x, top + 10, 4);
  d.drawHorizontalLine(x, top + 25, 4);
}

// "Jump!": a blinking arrow over your pet while the guard is up
static void jumpHint(SSD1306Wire &d, int top) {
  int cx = (int)sfPetX(0) + SF_PET_W / 2, y = max(top - 9, 16);
  for (int k = 0; k < 4; k++) d.drawHorizontalLine(cx - k, y + k, 2 * k + 1);
  d.fillRect(cx - 1, y + 4, 3, 3);
}

// A banner across the middle on a dark box (round starts and ends), below
// the score. With `cue` (the announcer's line, at the end of a round) the box
// grows a second line in the small font under it.
static void banner(SSD1306Wire &d, const String &text, const String &cue = String()) {
  d.setFont(ArialMT_Plain_16);
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  int w = d.getStringWidth(text);
  int h = 20;
  if (cue.length()) {
    d.setFont(ArialMT_Plain_10);
    w = max(w, (int)d.getStringWidth(cue));
    h = 33;
  }
  w = min(w, 120);
  d.setColor(BLACK);
  d.fillRect(64 - w / 2 - 4, 19, w + 8, h);
  d.setColor(WHITE);
  d.drawRect(64 - w / 2 - 4, 19, w + 8, h);
  d.setFont(ArialMT_Plain_16);
  d.drawString(64, 20, text);
  if (cue.length()) {
    d.setFont(ArialMT_Plain_10);
    d.drawString(64, 38, cue);
  }
}

// A "+200" rising from the computer's pet after points come in
struct SfPop { bool on = false; unsigned long at = 0; uint16_t pts = 0; };

static void drawFrame(SSD1306Wire &d, const SfState &s, const SfPic pics[2], unsigned long now, const SfPop &pop,
                      const SfCue &cue, bool show = true) {
  d.clear();
  d.drawHorizontalLine(0, SF_GROUND, 128);
  // Your best beaten while your pet wears a hat: a small crown just under the
  // score (drawn first: anything flying past shows over it)
  if (cue.hatOn) pbCueCrown(d, 64, 21, true);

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
    if (p.guard) drawGuard(d, x, top);
    // The bolt: a small one over its head, flickering in its last 1.5 s
    if (p.bolt && !(p.bolt < 60 && (now / 100) % 2)) d.drawXbm(x + SF_PET_W / 2 - 5, max(top - 11, 10), SF_POWER_ICON, SF_POWER_ICON, SF_BOLT_ICON);
  }

  // Your pet feels it: twinkles round it when close to your best, and the
  // crown on its head once past it (below the hearts when it jumps high).
  // Twinkles stay above the row sats fly in.
  {
    int x = (int)sfPetX(0), top = (int)lroundf(sfPetTop(s, 0));
    int bx = x + cue.b.l, by = top + cue.b.top, bw = cue.b.r - cue.b.l + 1;
    pbCueSparkles(d, bx, by, bw, max(4, SF_SHOT_Y - 4 - cue.b.top), PB_AROUND, 8);
    if (!cue.hatOn) pbCueCrown(d, bx + bw / 2, max(by - 1, 12), false);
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

  if (s.phase == SF_FIGHT && s.pet[1].guard && !s.pet[0].inAir && (now / 250) % 2) jumpHint(d, (int)lroundf(sfPetTop(s, 0)));

  // Points just won, rising
  if (pop.on && now - pop.at < 700) {
    d.setFont(ArialMT_Plain_10);
    d.setTextAlignment(TEXT_ALIGN_CENTER);
    d.drawString(64, 30 - (int)((now - pop.at) * 10 / 700), "+" + String(pop.pts));
  }

  // On top: hearts in the corners, rounds won beside them, the score between
  hearts(d, s.pet[0].hearts, true);
  hearts(d, s.pet[1].hearts, false);
  roundDots(d, s.pet[0].rounds, true);
  roundDots(d, s.pet[1].rounds, false);
  scoreHud(d, s.points[0], pop.on && now - pop.at < 250);

  // Round banners (a round you won shows its bonus in its second half)
  // The announcer's line under them at the end of a round ("300 to your
  // best!", "NEW BEST!"): a pause, so it can sit over the pets
  if (s.phase == SF_ROUND_START) {
    if (s.phaseLeft > 14) banner(d, "Round " + String(s.round));
    else banner(d, "Fight!");
  } else if (s.phase == SF_ROUND_OVER) {
    String line = pbCueLine((int)s.points[0], PB_PAUSE_ROUND + s.round, d, 116);
    if (s.roundWinner == 0 && s.phaseLeft < SF_ROUND_END / 2) banner(d, "Bonus +" + String(s.bonus.total()), line);
    else banner(d, s.roundWinner == 0 ? String("Round won!") : s.roundWinner == 1 ? String("Round lost") : String("Draw"), line);
  }
  if (!show) return;   // the match is over: its result goes on top first
  pbCueFlash(d);
  d.display();
}

// The match's points after it; a press after half a second skips it. The
// announcer's line ("NEW BEST!", "120 to pass Player A") takes the place of
// "points" under the number when there's one.
static void scoreCard(SSD1306Wire &d, uint32_t points, const String &top, unsigned long ms) {
  d.clear();
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  d.setFont(ArialMT_Plain_10);
  d.drawString(64, 4, top);
  d.setFont(ArialMT_Plain_24);
  d.drawString(64, 18, String((unsigned long)points));
  if (!pbCueDrawLine(d, (int)points, PB_PAUSE_MATCH_CARD, 48)) {
    d.setFont(ArialMT_Plain_10);
    d.setTextAlignment(TEXT_ALIGN_CENTER);
    d.drawString(64, 48, "points");
  }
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

// Plays one match; returns your points
static uint32_t satFighterMatch(SSD1306Wire &d, const SfPic pics[2], const SfCue &cue) {
  SfState s;
  sfSetup(s, gameDifficulty(), esp_random());
  DebouncedButton bExt, bPrg;
  debounceInit(bExt, BUTTON_PIN_EXTERNAL);
  debounceInit(bPrg, BUTTON_PIN_PRG);
  bool armed = !(debounceIsDown(bExt) || debounceIsDown(bPrg));   // a press held from the menu doesn't count
  SfPress press;
  bool pendingShot = false, pendingJump = false;
  unsigned long lastFrame = millis();
  unsigned long overAt = 0;
  SfPop pop;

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
      else if (ev.guarded[1]) soundPlay(SF_GUARD, 2, false);
      else if (ev.caught >= 0) soundPlay(SF_POWER_UP, 3, false);
      else if (ev.cancel) soundPlay(SF_CANCEL, 2, false);
      else if (ev.fight) soundPlay(SF_GO, 3, false);
      else if (ev.shot[0]) soundPlay(SF_SHOOT, 2, false);
      if (s.phase == SF_ROUND_START && s.phaseLeft == SF_ROUND_INTRO - 1) soundPlay(SF_TICK, 1, false);   // "Round n"
      if (ev.points[0]) {
        pop.pts = (pop.on && now - pop.at < 700) ? pop.pts + ev.points[0] : ev.points[0];
        pop.on = true;
        pop.at = now;
      }
    }
    pbCueScore((int)s.points[0]);
    drawFrame(d, s, pics, now, pop, cue, s.phase != SF_MATCH_OVER);

    if (s.phase == SF_MATCH_OVER) {
      if (!overAt) overAt = now;
      // "You win!" / "You lose" over the last frame for a moment
      d.setColor(BLACK);
      d.fillRect(24, 19, 80, 24);
      d.setColor(WHITE);
      d.drawRect(24, 19, 80, 24);
      d.setFont(ArialMT_Plain_16);
      d.setTextAlignment(TEXT_ALIGN_CENTER);
      d.drawString(64, 22, s.matchWinner == 0 ? "You win!" : "You lose");
      pbCueFlash(d);   // the win bonus can be what beats the best
      d.display();
      if (now - overAt > 1800) break;
    }
  }

  while (soundBusy() || anyButtonDown()) {
    esp_task_wdt_reset();
    soundUpdate();
    delay(10);
  }
  Serial.printf("Sat Fighter match: rounds %d-%d, %lu points\n", s.pet[0].rounds, s.pet[1].rounds, (unsigned long)s.points[0]);
  scoreCard(d, s.points[0], s.matchWinner == 0 ? "You won! +" + String(SF_PTS_WIN) : String("Good try!"), 2200);
  return s.points[0];
}

// One match; returns its points
static int satFighterRun(SSD1306Wire &d) {
  Serial.println(F("Starting Sat Fighter"));
  // A top score to aim for first (pb_cues.h; a press skips it), then the tips
  pbTargetCard(d, "Get ready...");
  d.clear();
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  d.setFont(ArialMT_Plain_16);
  d.drawString(64, 4, "Sat Fighter");
  d.setFont(ArialMT_Plain_10);
  d.drawString(64, 26, "Tap: shoot   Hold: jump");
  d.drawString(64, 39, "Jump sats score more!");
  if (!pbTargetDrawTipsLine(d, 52)) pbCueDrawLine(d, 0, PB_PAUSE_READY, 52);
  d.display();

  // Your pet with what it wears; the computer's is another kind, plain
  static SfPic pics[2];
  PetKind mine = petKindNow();
  PetKind theirs = mine == PET_CAT ? PET_DOG : PET_CAT;
  bool ok = makePic(mine, ganamosConfig.wearing.c_str(), pics[0], shopFeatherOn()) && makePic(theirs, "", pics[1], false);
  // For the crown: where your pet is in its picture, and whether what it
  // wears sits on its head (reaches above the plain pet)
  SfCue cue;
  cue.b = picBounds(pics[0]);
  if (ok && pbCueActive()) {
    SfPic *plain = new (std::nothrow) SfPic;
    if (plain && makePic(mine, "", *plain, false)) cue.hatOn = picBounds(*plain).top - cue.b.top >= 2;
    delete plain;
  }
  for (unsigned long t = millis(); millis() - t < 2000;) {
    esp_task_wdt_reset();
    soundUpdate();
    delay(20);
  }
  if (!ok) {
    Serial.println(F("Sat Fighter: no memory for the pets"));
    return 0;
  }
  return (int)satFighterMatch(d, pics, cue);
}

int handleSatFighterGame(SSD1306Wire &display) {
  int localCoins = getLocalCoins();
  if (localCoins < ganamosConfig.gameCost) {
    renderInsufficientCoinsForGame(display, ganamosConfig.gameCost, localCoins);
    return 0;
  }
  if (!spendCoinsLocal(ganamosConfig.gameCost, "game")) return 0;
  pbCueBegin(GAME_SATFIGHTER);
  int score = satFighterRun(display);
  return finishGameWithScore(display, GAME_SATFIGHTER, score);
}
