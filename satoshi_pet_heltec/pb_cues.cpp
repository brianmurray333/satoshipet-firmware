// "Close to your best" cues (see pb_cues.h; the rules are in pb_cues_logic.h).

#include "pb_cues.h"
#include <Preferences.h>
#include <esp_task_wdt.h>
#include "watchdog.h"
#include "pet_blob.h"
#include "sound.h"
#include "ui_bits.h"

extern uint8_t gameDifficulty();
extern bool anyButtonDown();

// ---- the data: RAM copy of what's in flash ----
static const char *NVS_NS = "sp-bests";
static const char *NVS_KEY = "b";
static PbBests s_b;
static bool s_loaded = false;

static void load() {
  if (s_loaded) return;
  s_loaded = true;
  pbClear(s_b);
  Preferences p;
  if (p.begin(NVS_NS, true)) {
    // This version's layout, or 0.1.31-0.1.33's (no tops yet): kept either way
    size_t len = p.getBytesLength(NVS_KEY);
    if (len == sizeof(PbBests) || len == sizeof(PbBestsV1)) {
      uint8_t *raw = (uint8_t *)malloc(len);
      if (raw && p.getBytes(NVS_KEY, raw, len) == len) pbLoadStore(raw, len, s_b);
      free(raw);
    }
    p.end();
  }
}

// Written only when something changed (check-ins come every minute or so)
static void saveIfChanged(const PbBests &before) {
  if (memcmp(&before, &s_b, sizeof(s_b)) == 0) return;
  Preferences p;
  if (p.begin(NVS_NS, false)) {
    p.putBytes(NVS_KEY, &s_b, sizeof(s_b));
    p.end();
  }
}

void pbBestsFromConfig(const char *json, size_t len) {
  load();
  PbBests before = s_b;
  if (!pbParseAllBests(json, len, s_b)) {
    s_b = before;
    Serial.println(F("Bests: unreadable, kept the last"));
    return;
  }
  saveIfChanged(before);
}

void pbBestsFromScore(uint8_t game, const char *json, size_t len) {
  load();
  PbBests before = s_b;
  if (!pbParseGameBest(json, len, game, s_b)) {
    s_b = before;
    return;
  }
  Serial.printf("Bests: %s best %ld, rank %d, %d above\n", PB_GAME_IDS[game], (long)s_b.g[game].pb,
                s_b.g[game].rank, s_b.g[game].n);
  saveIfChanged(before);
}

void pbBestsNoteScore(uint8_t game, int score) {
  if (game >= PB_GAME_COUNT) return;
  load();
  PbBests before = s_b;
  if (pbNoteScore(s_b.g[game], score)) saveIfChanged(before);
}

int32_t pbBestFor(uint8_t game) {
  load();
  return game < PB_GAME_COUNT ? s_b.g[game].pb : 0;
}

bool pbBestsGame(uint8_t game, PbGameBest &out) {
  load();
  if (game >= PB_GAME_COUNT) return false;
  out = s_b.g[game];
  return true;
}

void pbBestsClearLocal() {
  pbClear(s_b);
  s_loaded = true;
  Preferences p;
  if (p.begin(NVS_NS, false)) {
    p.clear();
    p.end();
  }
}

// ---- one run ----
struct PbRun {
  bool on = false;
  uint8_t game = 0;
  int32_t pb = 0;            // the best when the run began
  int32_t score = 0;
  bool broken = false;
  unsigned long brokenAt = 0;
  bool flash = false;        // invert the next frame
  bool led = false;
  uint8_t newBestPause = 0;  // the pause that showed "NEW BEST!"
  bool target = false;       // a leaderboard run outside Easy: may get the target card
  uint8_t targetGame = 0;
};
static PbRun s_run;

// A short rising fanfare (about half a second). Quiet hours silence it,
// unlike the game's own sounds: it's a cheer, not feedback for a press.
static const ToneNote PB_FANFARE[] = {{1047, 60}, {0, 15}, {1319, 60}, {0, 15}, {1568, 60}, {0, 15}, {2093, 200}};
static const unsigned long PB_BURST_MS = 1500;   // twinkles after the best breaks
static const unsigned long PB_LED_MS = 360;      // two blinks

void pbCueBegin(uint8_t game) {
  load();
  s_run = PbRun();
  if (game >= PB_GAME_COUNT) return;
  // The target card wants a top score, not a best of the pet's own
  s_run.target = pbTargetFor(game, gameDifficulty(), s_b.g[game]) != PB_TARGET_NONE;
  s_run.targetGame = game;
  int32_t pb = s_b.g[game].pb;
  if (!pbCuesAllowed(game, gameDifficulty(), pb)) return;
  s_run.on = true;
  s_run.game = game;
  s_run.pb = pb;
}

void pbCueEnd() {
  if (s_run.led) digitalWrite(RGB_LED, LOW);
  s_run = PbRun();
}

bool pbCueActive() { return s_run.on; }

void pbCueScore(int score) {
  if (!s_run.on) return;
  unsigned long now = millis();
  s_run.score = score;
  if (!s_run.broken && score > s_run.pb) {
    s_run.broken = true;
    s_run.brokenAt = now;
    s_run.flash = true;
    s_run.led = true;
    digitalWrite(RGB_LED, HIGH);
    soundPlay(PB_FANFARE, (uint8_t)(sizeof(PB_FANFARE) / sizeof(PB_FANFARE[0])), true);
  }
  if (s_run.led) {
    unsigned long t = now - s_run.brokenAt;
    bool on = t < PB_LED_MS && (t / 90) % 2 == 0;
    digitalWrite(RGB_LED, on ? HIGH : LOW);
    if (t >= PB_LED_MS) s_run.led = false;
  }
}

// ---- drawing ----

// The crown: 9 x 4 (on a pet) or 7 x 4 (by a score), on a black edge so it
// reads over anything
static void crownBits(SSD1306Wire &d, int x, int y, bool small) {
  static const char *const BIG[4] = {"#...#...#", "##.###.##", "#########", "#########"};
  static const char *const SMALL[4] = {"#..#..#", "##.#.##", "#######", "#######"};
  const char *const *rows = small ? SMALL : BIG;
  int w = small ? 7 : 9;
  d.setColor(BLACK);
  for (int r = 0; r < 4; r++)
    for (int c = 0; c < w; c++)
      if (rows[r][c] == '#')
        for (int dy = -1; dy <= 1; dy++)
          for (int dx = -1; dx <= 1; dx++) {
            int px = x + c + dx, py = y + r + dy;
            if (px >= 0 && px < 128 && py >= 0 && py < 64) d.setPixel(px, py);
          }
  d.setColor(WHITE);
  for (int r = 0; r < 4; r++)
    for (int c = 0; c < w; c++)
      if (rows[r][c] == '#' && x + c >= 0 && x + c < 128 && y + r >= 0 && y + r < 64) d.setPixel(x + c, y + r);
}

bool pbCueCrownOn() { return s_run.on && s_run.broken; }

void pbCueCrown(SSD1306Wire &d, int cx, int bottom, bool small) {
  if (!pbCueCrownOn()) return;
  int w = small ? 7 : 9;
  crownBits(d, cx - w / 2, bottom - 3, small);
}

// One twinkle: grows and shrinks (sizes 0..2), each out of step with the others
static void twinkle(SSD1306Wire &d, int x, int y, unsigned long now, int phase, int minY) {
  static const uint8_t SIZES[6] = {0, 1, 2, 2, 1, 0};
  int r = SIZES[(now / 90 + phase) % 6];
  if (r == 0) return;
  x = constrain(x, 2, 125);
  y = constrain(y, minY + 2, 61);
  uiSpark(d, x, y, r);
}

void pbCueSparkles(SSD1306Wire &d, int x, int y, int w, int h, uint8_t where, int minY) {
  if (!s_run.on) return;
  unsigned long now = millis();
  uint8_t cue = pbCueFor(s_run.game, s_run.pb, s_run.score);
  bool burst = s_run.broken && now - s_run.brokenAt < PB_BURST_MS;
  if (!(cue == PB_CUE_CLOSE || burst)) return;
  if (where == PB_RIGHT) {
    twinkle(d, x + w + 3, y + 2, now, 0, minY);
    twinkle(d, x + w + 7, y + h - 3, now, 3, minY);
    return;
  }
  // Beside it and above it, clear of where the crown sits (its top 5 rows)
  twinkle(d, x - 3, y + h / 3, now, 0, minY);
  twinkle(d, x + w + 2, y + h / 5, now, 2, minY);
  twinkle(d, x + w + 1, y - 7, now, 4, minY);
  if (burst) twinkle(d, x - 2, y - 6, now, 1, minY);
}

void pbCueFlash(SSD1306Wire &d) {
  if (!s_run.on || !s_run.flash) return;
  s_run.flash = false;
  for (int i = 0; i < 1024; i++) d.buffer[i] = ~d.buffer[i];
}

// ---- the announcer ----

String pbCueLine(int score, uint8_t pause, SSD1306Wire &d, int maxW) {
  if (!s_run.on) return String();
  const PbGameBest &g = s_b.g[s_run.game];
  bool shown = s_run.newBestPause != 0 && s_run.newBestPause != pause;
  PbLine l = pbLineFor(g, s_run.pb, score, shown);
  if (l.kind == PB_LINE_NONE) return String();
  if (l.kind == PB_LINE_NEW_BEST && !shown) s_run.newBestPause = pause;
  d.setFont(ArialMT_Plain_10);
  char out[48];
  pbLineText(g, l, maxW, [&](const char *s) { return (int)d.getStringWidth(String(s)); }, out, sizeof(out));
  return String(out);
}

bool pbCueDrawLine(SSD1306Wire &d, int score, uint8_t pause, int y, int maxW) {
  String line = pbCueLine(score, pause, d, maxW);
  if (!line.length()) return false;
  d.setFont(ArialMT_Plain_10);
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  d.drawString(64, y, line);
  return true;
}

// ---- the target card (0.1.34) ----

uint8_t pbTargetState() {
  if (!s_run.target) return PB_TARGET_NONE;
  return pbTargetFor(s_run.targetGame, gameDifficulty(), s_b.g[s_run.targetGame]);
}

// The heading's crown: 11 x 6, a bigger cut of crownBits' shape
static void crownHeading(SSD1306Wire &d, int x, int y) {
  static const char *const ROWS[6] = {"#....#....#", "##..###..##", "###.###.###",
                                      "###########", "###########", "###########"};
  for (int r = 0; r < 6; r++)
    for (int c = 0; c < 11; c++)
      if (ROWS[r][c] == '#') d.setPixel(x + c, y + r);
}

bool pbTargetDraw(SSD1306Wire &d, const char *prompt, bool promptOn) {
  uint8_t state = pbTargetState();
  if (state == PB_TARGET_NONE) return false;
  d.setFont(ArialMT_Plain_10);
  PbTargetText t;
  pbTargetText(state, s_b.g[s_run.targetGame], 128 - 16,
               [&](const char *s) { return (int)d.getStringWidth(String(s)); }, t);
  // Crown + heading, centred together: crown 11 px, a 4 px gap
  int w = 11 + 4 + (int)d.getStringWidth(String(t.heading));
  int x = 64 - w / 2;
  crownHeading(d, x, 3);
  d.setTextAlignment(TEXT_ALIGN_LEFT);
  d.drawString(x + 15, 0, t.heading);
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  d.setFont(ArialMT_Plain_24);
  // A number too wide for Arial 24 (past about 9 digits) drops to 16
  if (d.getStringWidth(String(t.big)) > 128) {
    d.setFont(ArialMT_Plain_16);
    d.drawString(64, 13, t.big);
  } else {
    d.drawString(64, 9, t.big);
  }
  d.setFont(ArialMT_Plain_10);
  d.drawString(64, 38, uiFitWithDots(d, String(t.sub), 128));
  if (promptOn && prompt) d.drawString(64, 51, prompt);
  return true;
}

bool pbTargetCard(SSD1306Wire &d, const char *prompt, unsigned long showMs) {
  if (pbTargetState() == PB_TARGET_NONE) return false;
  PbCardTimer c;
  pbCardStart(c, anyButtonDown());
  unsigned long start = millis();
  long lastStep = -1;
  for (;;) {
    unsigned long t = millis() - start;
    if (pbCardDone(c, t, anyButtonDown(), showMs)) break;
    long step = (long)(t / 50);
    if (step != lastStep) {
      lastStep = step;
      d.clear();
      pbTargetDraw(d, prompt, true);
      d.display();
    }
    feedWatchdog();
    soundUpdate();
    delay(10);
  }
  return true;
}

bool pbTargetDrawTipsLine(SSD1306Wire &d, int y) {
  uint8_t state = pbTargetState();
  if (state == PB_TARGET_NONE) return false;
  char line[48];
  pbTargetTipsLine(state, s_b.g[s_run.targetGame], line, sizeof(line));
  if (!line[0]) return false;
  d.setFont(ArialMT_Plain_10);
  String text = uiFitWithDots(d, String(line), 124);
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  d.drawString(64, y, text);
  return true;
}
