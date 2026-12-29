// "<Rival> beat your score!" (see rank_drop.h; the rules and the timeline
// are in rank_drop_logic.h). A port of the approved mockup's frames.

#include "rank_drop.h"
#include <esp_task_wdt.h>
#include "watchdog.h"
#include <math.h>
#include <new>
#include "config.h"
#include "economy.h"
#include "game_icons.h"
#include "hold_press.h"
#include "menu_icons.h"
#include "pb_cues.h"
#include "pet_blob.h"
#include "shop.h"
#include "sound.h"
#include "ui_bits.h"

extern bool anyButtonDown();
extern void drawTwinkle(SSD1306Wire &d, int x, int y, int size);   // satoshi_pet_heltec.ino
extern PetKind petKindNow();                                       // pet_blob.cpp
extern int petStateFrameCount(int state);
extern GanamosConfig ganamosConfig;

// The menu's names and pictures, in PetGame order
static const char *const RD_GAME_NAMES[PB_GAME_COUNT] = {"Flappy Pet", "Pickleball", "Sat Catcher", "Pong", "Sat Fighter"};
static const uint8_t RD_GAME_ICONS[PB_GAME_COUNT] = {MICON_FLAPPY, MICON_PICKLEBALL, MICON_CATCHER, MICON_PONG,
                                                     MICON_SATFIGHTER};

// A challenge, not a loss: up and bright. Then a short rising chirp each
// time the rank ticks.
static const ToneNote RD_TUNE[] = {{659, 70}, {0, 20}, {784, 70}, {0, 20}, {988, 90}, {0, 30}, {1319, 170}};
static const ToneNote RD_TICK[] = {{1175, 35}, {1568, 35}, {2093, 70}};

// The fonts from pet_blob.cpp's copies (petFont): naming ArialMT_Plain_* here
// would add 17 KB of copies to the firmware
#define FONT_10 petFont(10)
#define FONT_16 petFont(16)
#define FONT_24 petFont(24)

static const float RD_RIVAL_K = 1.5f, RD_SMALL_K = 2.5f;   // the invite's size, Sat Fighter's
static const int RD_SMALL_W = 64, RD_SMALL_H = 80;           // shopCompositePet's box (room_screens.cpp)

// ---- small helpers (the mockup's) ----
static float ease(float u) {   // ease out
  u = u < 0 ? 0 : u > 1 ? 1 : u;
  return 1 - (1 - u) * (1 - u) * (1 - u);
}
static int hop(long t, long period, int h) {
  if (t < 0) return 0;
  float p = (float)(t % period) / period;
  return (int)lroundf(h * sinf(p * PI));
}
static int popUp(unsigned long t, unsigned long at) {   // pops in a touch high
  return t < at + 200 ? (int)(at + 200 - t) / 70 : 0;
}
static void bolt(SSD1306Wire &d, int x, int y) { d.drawXbm(x, y, SF_POWER_ICON, SF_POWER_ICON, SF_BOLT_ICON); }
static void blackBand(SSD1306Wire &d, int y, int h) {
  d.setColor(BLACK);
  d.fillRect(0, y, 128, h);
  d.setColor(WHITE);
}
static const char *gameName(const RankDropView &v) { return v.n.game >= 0 ? RD_GAME_NAMES[v.n.game] : ""; }

// The title across the top: "<Rival> beat your score!", the name cut to fit
static void titleBar(SSD1306Wire &d, const char *name, unsigned long t, unsigned long at) {
  blackBand(d, 0, 11);
  if (t < at) return;
  d.setFont(FONT_10);
  char title[RD_NAME_BYTES + sizeof(RD_TITLE_TAIL) + 4];
  rankDropTitle(name, [&](const char *s) { return (int)d.getStringWidth(String(s)); }, title, sizeof(title));
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  d.drawString(64, 0 - popUp(t, at), title);
}

// ---- main, part 1: the rival ----
static void sceneRival(SSD1306Wire &d, const RankDropView &v, unsigned long t) {
  // It slides in from the right and lands in the middle, then hops (the
  // "Ping" invite's entrance, sideways)
  float u = ease(t / 450.0f);
  int cx = 64 + (int)((1 - u) * 90);
  int lift = t > 450 ? hop((long)t - 450, 700, 3) : 0;
  if (v.rival.ok()) {
    bool happy = t > 450 && (t / 260) % 4 == 3 && v.rival.n > 1;
    rsPut(d, v.rival.frame(happy ? 1 : 0), cx, 49, false, lift);
  }
  if (t < 450) {   // speed lines behind it
    for (int k = 0; k < 3; k++) d.drawHorizontalLine(cx + 22 + k * 3, 24 + k * 7, 8 + 4 * k);
  }
  // The game's picture on the left, the rival's new best on the right
  if (t >= 600 && v.n.game >= 0) drawMenuIcon(d, RD_GAME_ICONS[v.n.game], 2, 16 - popUp(t, 600), t);
  if (t >= 750) {
    int p = popUp(t, 750);
    String num = uiCommas(v.n.score);
    d.setTextAlignment(TEXT_ALIGN_CENTER);
    // As big as fits right of the rival (86 to 127): 24 px, else 16, else 10;
    // the game's unit word under it (none: the number a little lower, in
    // the middle of the space)
    const char *unit = rankDropScoreUnit(v.n.game);
    int low = unit[0] ? 0 : 6;
    d.setFont(FONT_24);
    int y = 15, x = 110;
    if (d.getStringWidth(num) > 34) {
      d.setFont(FONT_16);
      y = 20;
      x = 107;
      if (d.getStringWidth(num) > 41) {
        d.setFont(FONT_10);
        y = 24;
      }
    }
    d.drawString(x, y + low - p, num);
    if (unit[0]) {
      d.setFont(FONT_10);
      d.drawString(x, 38 - p, unit);
    }
  }
  titleBar(d, v.n.name, t, 250);
  blackBand(d, 52, 12);
  if (t >= 900) {
    d.setFont(FONT_10);
    d.setTextAlignment(TEXT_ALIGN_CENTER);
    d.drawString(64, 51, String("in ") + gameName(v));
  }
  // Twinkles round it once it has landed
  if (t >= 500) {
    static const int8_t SPOTS[4][2] = {{40, 16}, {87, 13}, {36, 40}, {87, 46}};
    rsTwinkles(d, t, SPOTS, 4);
  }
}

// ---- main, part 2: the mini leaderboard ----
// A row of the board ("Top Scores" layout): rank and name on the left, cut
// with "..." to leave room for the score; this pet's row inverted
static void boardRow(SSD1306Wire &d, int y, int32_t rank, const RdRow &r, int xoff, bool mark) {
  d.setFont(FONT_10);
  if (r.you) {
    d.fillRect(xoff, y + 1, 128, 11);
    d.setColor(BLACK);
  }
  String num = uiCommas(r.score);
  int numW = d.getStringWidth(num);
  int room = 124 - numW - 5 - 4 - (mark ? 13 : 0);
  String name = r.you ? String("You") : String(r.name) + (r.cut ? "..." : "");
  String line = rank > 0 ? String((long)rank) + ". " + name : name;
  d.setTextAlignment(TEXT_ALIGN_LEFT);
  d.drawString(4 + xoff, y, uiFitWithDots(d, line, room));
  d.setTextAlignment(TEXT_ALIGN_RIGHT);
  d.drawString(124 + xoff, y, num);
  d.setColor(WHITE);
  if (mark) bolt(d, 124 + xoff - numW - 13, y + 2);   // a little bolt by the new row's score
}

static void sceneBoard(SSD1306Wire &d, const RankDropView &v, unsigned long t) {
  const RdBoard &b = v.board;
  // The game's name between two bolts, over a line
  d.setFont(FONT_10);
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  d.drawString(64, 0, gameName(v));
  int hw = d.getStringWidth(gameName(v)) / 2;
  d.drawHorizontalLine(0, 13, 128);
  bolt(d, 64 - hw - 16, 2);
  bolt(d, 64 + hw + 6, 2);

  float m = t >= RD_MOVE_AT ? ease((t - RD_MOVE_AT) / (float)RD_MOVE_MS) : 0;
  int drop = (int)lroundf(10 * m);
  int y0 = 13 + (4 - b.n) * 5;   // right under the line with 4 rows, a little lower with 2
  bool ticked = t >= RD_TICK_AT;
  int slotY = y0 + b.rival * 10;
  // The rival's row sweeps in from the right into the gap opening under the
  // rows above it: drawn first, then everything outside the gap cleared
  if (drop > 0) {
    int xo = (int)((1 - m) * 128);
    boardRow(d, slotY, b.row[b.rival].rank, b.row[b.rival], xo, true);
    d.setColor(BLACK);
    d.fillRect(0, slotY, 128, 1);
    d.fillRect(0, slotY + drop + 1, 128, 13 - drop);
    d.setColor(WHITE);
  }
  for (int i = 0; i < b.n; i++) {
    if (i == b.rival) continue;
    const RdRow &r = b.row[i];
    int y = i < b.rival ? y0 + i * 10 : y0 + (i - 1) * 10 + drop;
    if (y > 63) continue;
    int shake = 0;
    if (r.you && ticked && t < RD_TICK_AT + 240) {
      static const int8_t SHAKE[4] = {1, -1, 1, 0};
      shake = SHAKE[(t - RD_TICK_AT) / 60];
    }
    boardRow(d, y, ticked ? r.rank : rankDropRowRankBefore(b, i), r, shake, false);
    // A little down arrow by this pet's rank as it changes (black on its row)
    if (r.you && ticked && t < RD_TICK_AT + 900) {
      String lead = String((long)r.rank) + ". You";
      int ax = 4 + d.getStringWidth(lead) + 6;
      d.setColor(BLACK);
      d.drawVerticalLine(ax, y + 3, 4);
      for (int k = 0; k < 3; k++) d.drawHorizontalLine(ax - 2 + k, y + 5 + k, 5 - 2 * k);
      d.setColor(WHITE);
    }
  }
}

// ---- main, part 3 (and the compact one's end): "Game on!" ----
// Determined brows over the eyes, slanting down toward the nose. Where the
// eyes are on each pet (measured from its idle sprite): the top of the eyes,
// in rows from the eye anchor (shop.cpp: where glasses go), and the middle of
// each eye from the head's middle; how wide a brow fits; and whether the
// bolt fits between its ears (else it flashes beside the pet)
struct RdBrow { int8_t eyeTop, left, right, w, boltOver; };
static const RdBrow RD_BROWS[PET_KIND_COUNT] = {
  {2, -9, 9, 7, 1},     // cat
  {1, -9, 8, 7, 0},     // dog
  {3, -9, 9, 7, 0},     // squirrel
  {6, -8, 8, 5, 0},     // turtle (its eyes sit low, under the shell)
  {-2, -7, 5, 5, 0},    // bunny
  {-4, -7, 8, 5, 0},    // owl
  {-3, -10, 10, 7, 0},  // panda (over its eye patches)
  {-4, -9, 9, 7, 0},    // fox
  {-4, -10, 9, 7, 0},   // bear
};
static const RdBrow &browFor(PetKind k) { return RD_BROWS[(unsigned)k < (unsigned)PET_KIND_COUNT ? k : 0]; }

// The full-size pet: 2 px thick, the outer ends 2 rows higher, a row clear
// of the eyes (of the glasses' top when it wears them)
static void browsFull(SSD1306Wire &d, const PetFace &f, PetKind k) {
  const RdBrow &b = browFor(k);
  int eyeTop = f.glasses ? f.eye - 5 : f.eye + b.eyeTop;
  int y0 = eyeTop - 5, h = b.w / 2;
  for (int i = 0; i < b.w; i++) {
    int y = y0 + (i * 3) / b.w;
    for (int j = 0; j < 2; j++) {
      d.setPixel(f.cx + b.left - h + i, y + j);
      d.setPixel(f.cx + b.right + h - i, y + j);
    }
  }
}
// The small pet (2.5x smaller): 4 px, 1 thick. x, eyeTop: its eyes' middle
// and top in the small picture
static void browsSmall(SSD1306Wire &d, int left, int right, int eyeTop) {
  static const int8_t B[4][2] = {{-2, -3}, {-1, -3}, {0, -2}, {1, -2}};
  for (int i = 0; i < 4; i++) {
    d.setPixel(left + B[i][0], eyeTop + B[i][1]);
    d.setPixel(right - B[i][0], eyeTop + B[i][1]);
  }
}

static void hints(SSD1306Wire &d, const RankDropView &v, unsigned long t) {
  blackBand(d, 51, 13);
  if (v.playable) {
    rsHoldHint(d, 0, 51, "Hold: play", t);
    rsTapHint(d, 73, 51, "Tap: ok");
  } else {   // nothing to open here: any press just ends it
    rsTapHint(d, 64 - rsTapHintWidth(d, "Tap: ok") / 2, 51, "Tap: ok");
  }
}

static void sceneGameOn(SSD1306Wire &d, const RankDropView &v, unsigned long t) {
  // This pet standing tall: a hop and a burst as the brows drop, a second
  // little bounce, a blink, a bolt flashing over it like it's charged up
  // Standing near the top, as high as fits with what it wears (over the hints)
  int lift = min(shopHeadroom(ganamosConfig.wearing), 14);
  lift += (t >= 120 && t < 420) ? hop((long)t - 120, 300, 4) : 0;
  lift += (t >= 1500 && t < 1800) ? hop((long)t - 1500, 300, 2) : 0;
  int frames = petStateFrameCount(0);
  int frame = (t >= 2300 && t < 2420 && frames > 3) ? 3 : 0;
  int cx, cy;
  drawPetInBox(d, -4, 0, frame, ganamosConfig.wearing, lift, cx, cy);
  PetFace face = shopFaceInBox(-4, ganamosConfig.wearing, lift);
  if (t >= 120) browsFull(d, face, petKindNow());
  if (t >= 250 && (t / 200) % 2 == 0) {
    // Over the head when there's room (and no hat), else beside it
    int hopped = lift - min(shopHeadroom(ganamosConfig.wearing), 14);
    if (!face.hat && browFor(petKindNow()).boltOver && face.top + hopped >= 11) bolt(d, face.cx - 5, face.top - 11);
    else bolt(d, 58, 3 - hopped);
  }
  if (t >= 120 && t < 720) {
    float g = (t - 120) / 600.0f;
    for (int k = 0; k < 8; k++) {
      float a = k * PI / 4 + PI / 8, r = 24 + 12 * g;
      drawTwinkle(d, (int)(cx + r * cosf(a)), (int)(cy + r * sinf(a) * 0.8f), g < 0.6f ? 3 : 2);
    }
  }
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  if (t >= 200) {
    int p = popUp(t, 200);
    d.setFont(FONT_16);
    d.drawString(95, 1 - p, "Game");
    d.drawString(95, 17 - p, "on!");
  }
  if (t >= 700) {
    d.setFont(FONT_10);
    d.drawString(95, 36 - popUp(t, 700), "You're #" + String((long)v.n.rank));
  }
  if (t >= RD_HINT_AT) hints(d, v, t - RD_HINT_AT);
}

// ---- compact: "N pets passed you!" ----
static const int RD_C_YOU_X = 2, RD_C_TOP = 18;   // this pet's picture (26 x 32), top left
static int runnerStop(int m, int k) { return m >= 3 ? 24 + 20 * k : 30 + 26 * k; }
// When runner k passes this pet (its left edge past RD_C_YOU_X + 10)
static unsigned long runnerPassesAt(int m, int k) {
  float target = (RD_C_YOU_X + 10 + 28) / (float)(runnerStop(m, k) + 28);
  float p = 1 - cbrtf(1 - target);
  return rankDropRunnerAt(m, k) + (unsigned long)(RD_C_RUN_MS * p);
}

static void sceneCompact(SSD1306Wire &d, const RankDropView &v, unsigned long t) {
  const int bottom = RD_C_TOP + 31;
  bool det = t >= RD_C_DET_AT;
  int lift = (det && t < RD_C_DET_AT + 300) ? hop((long)t - RD_C_DET_AT, 300, 3) : 0;
  // This pet, small, at the back
  if (v.you.ok()) {
    const RoomPic &p = v.you.frame(0);
    int x = RD_C_YOU_X + 13 - (p.l + p.r + 1) / 2;   // as rsPut places it
    rsPut(d, p, RD_C_YOU_X + 13, bottom, false, lift);
    int y = bottom - p.b - lift;
    if (det) browsSmall(d, x + v.youBrowL, x + v.youBrowR, y + v.youEyeTop);
  }
  // The others dash in from behind (the left) and past it, dust behind them
  int passed = 0;
  for (int k = 0; k < v.runners; k++) {
    unsigned long at = rankDropRunnerAt(v.runners, k);
    if (t < at) continue;
    float u = ease((t - at) / (float)RD_C_RUN_MS);
    int stop = runnerStop(v.runners, k);
    int x = -28 + (int)((stop + 28) * u);
    int bob = u < 1 ? hop((long)(t - at), 160, 2) : 0;
    if (v.runner[k].ok()) rsPut(d, v.runner[k].frame(0), x + 13, bottom, false, bob, true);
    if (u < 1)
      for (int j = 0; j < 3; j++) d.drawHorizontalLine(x - 6 - 3 * j, RD_C_TOP + 14 + 6 * j, 4 + 2 * j);
    if (t >= runnerPassesAt(v.runners, k)) passed++;
  }
  // The rank on the right: "now" over a big number that bumps with each pass
  int bump = 0;
  for (int k = 0; k < v.runners; k++) {
    unsigned long tc = runnerPassesAt(v.runners, k);
    if (t >= tc && t < tc + 200) bump = 2 - (int)((t - tc) / 100);
  }
  int rx = v.runners >= 3 ? 110 : 107;   // clear of the third runner
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  d.setFont(FONT_10);
  d.drawString(rx, 13, "now");
  String rank = "#" + String((long)rankDropRankAfter(v.n, passed));
  d.setFont(FONT_24);
  int ry = 24;
  if (d.getStringWidth(rank) > 40) d.setFont(FONT_16), ry = 28;
  d.drawString(rx, ry - bump, rank);
  if (det && (t / 200) % 2 == 0) bolt(d, 22, 15 - lift);
  // The title on top, the game along the bottom, then the hints
  String title = String((long)v.n.n) + " pets passed you!";
  blackBand(d, 0, 11);
  if (t >= 150) {
    d.setFont(FONT_10);
    d.setTextAlignment(TEXT_ALIGN_CENTER);
    d.drawString(64, 0 - popUp(t, 150), title);
  }
  blackBand(d, 51, 13);
  if (t >= 300 && t < RD_C_HINT_AT) {
    d.setFont(FONT_10);
    d.setTextAlignment(TEXT_ALIGN_CENTER);
    String line = String("in ") + gameName(v);
    if (det) {
      String both = line + "  -  Game on!";
      line = d.getStringWidth(both) <= 126 ? both : String("Game on!");
    }
    d.drawString(64, 51, line);
  } else if (t >= RD_C_HINT_AT) {
    hints(d, v, t - RD_C_HINT_AT);
  }
}

// ---- building it, drawing it, playing it ----
void rankDropPrepare(RankDropView &v, const RankDropNotice &n, bool playable) {
  v.n = n;
  v.variant = rankDropVariant(n);
  v.playable = playable && n.game >= 0;
  v.chirped = 0;
  PetKind own = petKindNow();
  int kind = rankDropRivalKind(n.name, PET_KIND_COUNT, own);
  if (v.variant == RD_MAIN) {
    bool have = n.game >= 0 && pbBestsGame((uint8_t)n.game, v.best);
    v.board = rankDropBoard(v.n, have ? &v.best : nullptr, have ? v.best.pb : 0);
    roomPetBuild(v.rival, (PetKind)kind, "", RD_RIVAL_K, 0, 2);
  } else {
    const char *wearing = ganamosConfig.wearing.c_str();
    roomPetBuild(v.you, own, wearing, RD_SMALL_K, 0, 1, ganamosConfig.referralCount, shopFeatherOn());
    PetFace f = shopFaceInComposite(own, wearing, RD_SMALL_W, RD_SMALL_H);
    const RdBrow &b = browFor(own);
    v.youBrowL = (int)((f.cx + b.left) / RD_SMALL_K);
    v.youBrowR = (int)((f.cx + b.right) / RD_SMALL_K);
    v.youEyeTop = (int)((f.glasses ? f.eye - 5 : f.eye + b.eyeTop) / RD_SMALL_K);
    v.runners = rankDropRunners(n);
    for (int k = 0; k < v.runners; k++) {
      roomPetBuild(v.runner[k], (PetKind)kind, "", RD_SMALL_K);
      kind = rankDropNextKind(kind, PET_KIND_COUNT, own);
    }
  }
}

void rankDropFrame(SSD1306Wire &d, const RankDropView &v, unsigned long t) {
  d.clear();
  d.setColor(WHITE);
  if (v.variant == RD_COMPACT) sceneCompact(d, v, t);
  else if (t < RD_BOARD_AT) sceneRival(d, v, t);
  else if (t < RD_GAMEON_AT) sceneBoard(d, v, t - RD_BOARD_AT);
  else sceneGameOn(d, v, t - RD_GAMEON_AT);
}

int rankDropTicksBy(const RankDropView &v, unsigned long t) {
  if (v.variant == RD_MAIN) return t >= RD_BOARD_AT + RD_TICK_AT ? 1 : 0;
  int k = 0;
  while (k < v.runners && t >= runnerPassesAt(v.runners, k)) k++;
  return k;
}

int runRankDropNotice(SSD1306Wire &d, const RankDropNotice &n, bool &pressed) {
  pressed = false;
  RankDropView *v = new (std::nothrow) RankDropView();
  if (!v) return -1;
  extern bool gameReleased(uint8_t petGame);
  rankDropPrepare(*v, n, n.game >= 0 && gameReleased((uint8_t)n.game));
  Serial.printf("Rank drop: %s, %s notice, #%ld\n", v->n.name, v->variant == RD_MAIN ? "main" : "compact",
                (long)v->n.rank);
  unsigned long len = v->variant == RD_MAIN ? RD_MAIN_MS : RD_COMPACT_MS;
  int open = -1;
  soundPlay(RD_TUNE, sizeof(RD_TUNE) / sizeof(RD_TUNE[0]));   // muted in quiet hours
  holdPressSwallow();
  for (unsigned long st = millis(); millis() - st < len;) {
    feedWatchdog();
    soundUpdate();
    unsigned long t = millis() - st;
    digitalWrite(RGB_LED, (t / 250) % 2 ? HIGH : LOW);   // blinks like the other notices
    int ticks = rankDropTicksBy(*v, t);
    if (ticks > v->chirped) {
      v->chirped = (uint8_t)ticks;
      soundPlay(RD_TICK, sizeof(RD_TICK) / sizeof(RD_TICK[0]));
    }
    rankDropFrame(d, *v, t);
    holdPressDrawBar(d, false);
    d.display();
    if (t > RD_PRESS_AFTER) {
      PressEvent e = holdPressUpdate(anyButtonDown());
      if (e != PRESS_NONE) {
        pressed = true;
        if (e == PRESS_HOLD && v->playable) open = v->n.game;
        break;
      }
    }
    delay(30);
  }
  digitalWrite(RGB_LED, LOW);
  holdPressSwallow();
  delete v;
  return open;
}
