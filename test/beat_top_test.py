"""Host checks of the pre-game target card (0.1.34, pb_cues_logic.h).
Run: python3 test/beat_top_test.py (requires clang++ or g++).

- `top` in `bests` (check-in and score POST): sent, null, left out (the last
  one kept), the wrong type, a long name cut, a game left out of the check-in
- flash: the version 1 store (0.1.31-0.1.33) is carried over with no tops,
  version 2 read as is, anything else dropped
- the thousands formatter ("2,550")
- which card: none without a top or in Easy (Pickleball has no levels), a
  first score, #1 (rank 1 or a best at/above the top), chasing; the words,
  and the heading fits beside the crown with long names
- the tips line "Best 9 · Top 41" / "Top 41"
- the timed card: a press skips it, one held from the menu doesn't
- the firmware wires it in: Pickleball's and Flappy's ready screens, a timed
  card before Sat Catcher's, Pong's and Sat Fighter's tips
"""
from pathlib import Path
import re, shutil, subprocess, tempfile

root = Path(__file__).resolve().parents[1] / 'satoshi_pet_heltec'
read = lambda n: (root / n).read_text()


def block(src, marker):
    a = src.index(marker)
    i = src.index('{', a)
    depth, j = 1, i + 1
    while depth:
        depth += (src[j] == '{') - (src[j] == '}')
        j += 1
    return src[a:j]


# ---- the firmware wires it in (source checks) ----
pet, pb, pong, sf = read('pet_blob.cpp'), read('pickleball.cpp'), read('pong.cpp'), read('sat_fighter.cpp')
cues, logic, ver = read('pb_cues.cpp'), read('pb_cues_logic.h'), read('version.h')

assert int(re.search(r'#define FIRMWARE_VERSION_CODE (\d+)', ver).group(1)) >= 134
assert '#define PB_STORE_VERSION 2' in logic
assert 'pbLoadStore(raw, len, s_b)' in block(cues, 'static void load() {')
assert 'len == sizeof(PbBests) || len == sizeof(PbBestsV1)' in cues
# Easy is asked when the run begins and again when drawn
assert 'pbTargetFor(game, gameDifficulty(), s_b.g[game])' in block(cues, 'void pbCueBegin(')
assert 'gameDifficulty()' in block(cues, 'uint8_t pbTargetState() {')
# Pickleball: the ready frame is the card, with the blinking prompt; old frame otherwise
ready = block(pb, 'static void pbReadyFrame(')
assert 'pbTargetDraw(display, "Press to start", (t / 500) % 2 == 0)' in ready
assert ready.index('pbTargetDraw(') < ready.index('"Ready to play?"')
# Flappy: the card replaces "Ready?", same wait as the "Your best" line
fl = block(pet, 'static int flappyRun(')
assert 'pbTargetDraw(display, "Press to flap!", true)' in fl
assert 'delay(cueShown ? 1400 : 800);' in fl
# Timed games: the card first, then the tips with "Best N · Top M" (else the old line)
for name, src, run, dv in [('catcher', pet, 'static int satCatcherRun(', 'display'), ('pong', pong, 'static int pongRun(', 'd'),
                           ('fighter', sf, 'static int satFighterRun(', 'd')]:
    body = block(src, run)
    card = body.index(f'pbTargetCard({dv}, "Get ready...");')
    tips = body.index(f'if (!pbTargetDrawTipsLine({dv}, 52)) pbCueDrawLine({dv}, 0, PB_PAUSE_READY, 52);')
    assert card < tips, name
# The card is only for runs pbCueBegin started (rooms and practice don't)
assert 'pbCueBegin(' not in block(pet, 'int playSatCatcherRoomTurn(') + block(pet, 'int playSetupPracticeGame(')
assert 'if (!s_run.target) return PB_TARGET_NONE;' in cues

# ---- the rules (host build) ----
# Arial 10 widths (ArialMT_Plain_10's jump table, ' ' to '~')
W = [3, 3, 4, 6, 6, 9, 7, 2, 3, 3, 4, 6, 3, 3, 3, 3, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 3, 3, 6, 6, 6, 6, 10, 7, 7, 7, 7, 7,
     6, 8, 7, 3, 5, 7, 6, 8, 7, 8, 7, 8, 7, 7, 6, 7, 7, 9, 7, 7, 6, 3, 3, 3, 5, 6, 3, 6, 6, 5, 6, 6, 3, 6, 6, 2, 2, 5,
     2, 8, 6, 6, 6, 6, 3, 5, 3, 6, 5, 7, 5, 5, 5, 3, 3, 3, 6]

main = r'''
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include "pb_cues_logic.h"

static const int W[95] = {%s};
static int arial10(const char *s) {
  int w = 0;
  for (; *s; s++) {
    unsigned char c = (unsigned char)*s;
    if (c >= 32 && c < 127) w += W[c - 32];
    else if ((c & 0xC0) != 0x80) w += 7;
  }
  return w;
}
static bool all(const char *json, PbBests &b) { return pbParseAllBests(json, strlen(json), b); }
static bool one(const char *json, uint8_t game, PbBests &b) { return pbParseGameBest(json, strlen(json), game, b); }
static std::string fmt(int32_t v) { char o[16]; pbFormatThousands(v, o, sizeof(o)); return o; }

static void parsing() {
  PbBests b; pbClear(b);
  // Sent with a best and without one
  assert(all("{\"flappy\":{\"pb\":12,\"rank\":4,\"ladder\":[{\"score\":15,\"name\":\"Bolt\"}],"
             "\"top\":{\"score\":2550,\"name\":\"Chewy\"}},"
             "\"pickleball\":{\"pb\":null,\"rank\":null,\"ladder\":[],\"top\":{\"name\":\"Mochi\",\"score\":87}}}", b));
  assert(b.g[0].top.score == 2550 && !strcmp(b.g[0].top.name, "Chewy") && !b.g[0].top.cut);
  assert(b.g[0].pb == 12 && b.g[0].n == 1);   // the rest as before
  assert(b.g[1].top.score == 87 && !strcmp(b.g[1].top.name, "Mochi") && b.g[1].pb == 0);
  // Left out (older server, unreleased game, failed lookup): the last one kept
  assert(all("{\"flappy\":{\"pb\":13,\"rank\":4,\"ladder\":[]},\"pickleball\":{\"pb\":null,\"rank\":null,\"ladder\":[]}}", b));
  assert(b.g[0].top.score == 2550 && b.g[1].top.score == 87 && b.g[0].pb == 13);
  // The wrong type counts as left out
  assert(all("{\"flappy\":{\"pb\":13,\"top\":\"x\"},\"pickleball\":{\"top\":[1,2]}}", b));
  assert(b.g[0].top.score == 2550 && b.g[1].top.score == 87);
  // null: nobody to beat
  assert(all("{\"flappy\":{\"pb\":13,\"top\":null},\"pickleball\":{\"top\":{\"score\":0,\"name\":\"Z\"}}}", b));
  assert(b.g[0].top.score == 0 && b.g[1].top.score == 0);
  // A game left out of the check-in has no scores on the server: no top
  assert(all("{\"pong\":{\"pb\":3,\"top\":{\"score\":41,\"name\":\"Biscuit\"}}}", b));
  assert(b.g[3].top.score == 41);
  assert(all("{\"flappy\":{\"pb\":13}}", b));
  assert(b.g[3].top.score == 0 && b.g[3].pb == 3);
  // A long name: cut at a character boundary, the cut remembered
  assert(all("{\"satcatcher\":{\"top\":{\"score\":26,\"name\":\"Sir Biscuit the Third\"}}}", b));
  assert(!strcmp(b.g[2].top.name, "Sir Biscuit t") && b.g[2].top.cut);
  assert(all("{\"satcatcher\":{\"top\":{\"score\":26,\"name\":\"Ab\\u00e9\\u00e9\\u00e9\\u00e9\\u00e9\\u00e9\"}}}", b));
  assert(!strcmp(b.g[2].top.name, "Ab\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9") && b.g[2].top.cut);
  // A broken top breaks the answer: nothing changes
  PbBests before = b;
  assert(!all("{\"satcatcher\":{\"top\":{\"score\":26,\"name\":\"X\"}", b));
  assert(!memcmp(&before, &b, sizeof(b)));
  // The score POST: one game's entry, top the same way
  assert(one("{\"pb\":30,\"rank\":1,\"ladder\":[],\"top\":{\"score\":30,\"name\":\"Me\"}}", 4, b));
  assert(b.g[4].top.score == 30 && b.g[4].pb == 30 && b.g[4].rank == 1);
  assert(one("{\"pb\":31,\"rank\":1,\"ladder\":[]}", 4, b));
  assert(b.g[4].top.score == 30 && b.g[4].pb == 31);   // left out: kept
  assert(one("{\"pb\":31,\"rank\":1,\"ladder\":[],\"top\":null}", 4, b));
  assert(b.g[4].top.score == 0);
}

static void store() {
  // 0.1.33's flash: bests kept, no tops, now version 2
  PbBestsV1 old; memset(&old, 0, sizeof(old));
  old.version = 1;
  old.g[0].pb = 24; old.g[0].rank = 6; old.g[0].n = 1; old.g[0].flags = PB_EXACT;
  old.g[0].rung[0].score = 30; strcpy(old.g[0].rung[0].name, "Bolt");
  old.g[4].pb = 2100;
  PbBests b;
  assert(pbLoadStore(&old, sizeof(old), b));
  assert(b.version == PB_STORE_VERSION && PB_STORE_VERSION == 2);
  assert(b.g[0].pb == 24 && b.g[0].rank == 6 && b.g[0].n == 1 && b.g[0].flags == PB_EXACT);
  assert(b.g[0].rung[0].score == 30 && !strcmp(b.g[0].rung[0].name, "Bolt") && b.g[4].pb == 2100);
  for (auto &g : b.g) assert(g.top.score == 0 && g.top.name[0] == 0);
  // Version 2 as it is
  b.g[1].top.score = 87; strcpy(b.g[1].top.name, "Mochi");
  PbBests again;
  assert(pbLoadStore(&b, sizeof(b), again) && !memcmp(&b, &again, sizeof(b)));
  // A name stored without its NUL is closed
  memset(b.g[1].top.name, 'A', PB_NAME_BYTES);
  assert(pbLoadStore(&b, sizeof(b), again) && strlen(again.g[1].top.name) == PB_NAME_BYTES - 1);
  // Anything else: dropped (cleared)
  assert(sizeof(PbBests) != sizeof(PbBestsV1));
  old.version = 2; assert(!pbLoadStore(&old, sizeof(old), b) && b.g[0].pb == 0 && b.version == PB_STORE_VERSION);
  b.version = 1; again = b; assert(!pbLoadStore(&again, sizeof(again), b));
  assert(!pbLoadStore(&old, 10, b) && !pbLoadStore(nullptr, 0, b));
}

static void thousands() {
  assert(fmt(0) == "0" && fmt(7) == "7" && fmt(999) == "999");
  assert(fmt(1000) == "1,000" && fmt(2550) == "2,550" && fmt(99999) == "99,999");
  assert(fmt(100000) == "100,000" && fmt(1234567) == "1,234,567" && fmt(2000000000) == "2,000,000,000");
  assert(fmt(-1234) == "-1,234");
  char small[4]; assert(pbFormatThousands(2550, small, sizeof(small)) == 5 && !strcmp(small, "2,5"));
}

static PbGameBest game(int pb, int rank, int top, const char *name, bool cut = false) {
  PbGameBest g = {};
  g.pb = pb; g.rank = (int16_t)rank;
  g.top.score = top; strcpy(g.top.name, name); g.top.cut = cut;
  return g;
}
static std::string text(uint8_t st, const PbGameBest &g, std::string *big = nullptr, std::string *sub = nullptr) {
  PbTargetText t;
  pbTargetText(st, g, 112, arial10, t);
  if (big) *big = t.big;
  if (sub) *sub = t.sub;
  assert(arial10(t.heading) <= 112);
  assert(arial10(t.sub) <= 124);
  return t.heading;
}

static void states() {
  const uint8_t FLAPPY = 0, PICKLE = 1, CATCHER = 2, PONG = 3, FIGHTER = 4, EASY = 0, NORMAL = 1, HARD = 2;
  // No top known (no data, old server, offline with none stored): today's screen
  assert(pbTargetFor(FLAPPY, NORMAL, game(12, 4, 0, "")) == PB_TARGET_NONE);
  assert(pbTargetFor(FLAPPY, NORMAL, game(0, 0, 0, "")) == PB_TARGET_NONE);
  assert(pbTargetFor(9, NORMAL, game(12, 4, 30, "A")) == PB_TARGET_NONE);
  // Never in Easy; Pickleball has no levels (a level left at Easy doesn't count)
  for (uint8_t gm : {FLAPPY, CATCHER, PONG, FIGHTER}) {
    assert(pbTargetFor(gm, EASY, game(12, 4, 30, "A")) == PB_TARGET_NONE);
    assert(pbTargetFor(gm, EASY, game(0, 0, 30, "A")) == PB_TARGET_NONE);
    assert(pbTargetFor(gm, HARD, game(12, 4, 30, "A")) == PB_TARGET_CHASE);
  }
  assert(pbTargetFor(PICKLE, EASY, game(18, 12, 2550, "Chewy")) == PB_TARGET_CHASE);
  // No score yet
  assert(pbTargetFor(FLAPPY, NORMAL, game(0, 0, 87, "Mochi")) == PB_TARGET_FIRST);
  // #1: rank 1, or a best at or above the top (a tie, or raised offline since)
  assert(pbTargetFor(FLAPPY, NORMAL, game(30, 1, 30, "Me")) == PB_TARGET_ME);
  assert(pbTargetFor(FLAPPY, NORMAL, game(30, 2, 30, "Bolt")) == PB_TARGET_ME);
  assert(pbTargetFor(FLAPPY, NORMAL, game(35, 3, 30, "Bolt")) == PB_TARGET_ME);
  assert(pbTargetFor(FLAPPY, NORMAL, game(29, 2, 30, "Bolt")) == PB_TARGET_CHASE);
  assert(pbTargetFor(FLAPPY, NORMAL, game(29, 0, 30, "Bolt")) == PB_TARGET_CHASE);

  // The words
  std::string big, sub;
  PbGameBest g = game(18, 12, 2550, "Chewy");
  assert(text(PB_TARGET_CHASE, g, &big, &sub) == "Beat Chewy" && big == "2,550" && sub == "Your best: 18 \xC2\xB7 #12");
  g = game(1234, 0, 2550, "Chewy");
  text(PB_TARGET_CHASE, g, &big, &sub); assert(sub == "Your best: 1,234");   // rank unknown
  g = game(2550, 1, 2550, "Me");
  assert(text(PB_TARGET_ME, g, &big, &sub) == "You're #1!" && big == "2,550" && sub == "Beat your own best");
  g = game(2700, 3, 2550, "Chewy");   // above the top (offline): its own best is the number
  text(PB_TARGET_ME, g, &big, &sub); assert(big == "2,700");
  g = game(0, 0, 2550, "Sir Biscuit t", true);
  std::string h = text(PB_TARGET_FIRST, g, &big, &sub);
  assert(big == "2,550" && sub == "Set your first score!");
  assert(h.rfind("Beat Sir Biscuit", 0) == 0 && h.substr(h.size() - 3) == "...");
  // The widest names still fit beside the crown
  g = game(99999, 999, 100000, "WWWWWWWWWWWWW", true);
  h = text(PB_TARGET_CHASE, g, &big, &sub);
  assert(h.substr(h.size() - 3) == "..." && big == "100,000" && sub == "Your best: 99,999 \xC2\xB7 #999");
  assert(text(PB_TARGET_NONE, g, &big, &sub) == "" && big == "" && sub == "");

  // The tips line
  char line[48];
  pbTargetTipsLine(PB_TARGET_CHASE, game(9, 23, 41, "Biscuit"), line, sizeof(line));
  assert(!strcmp(line, "Best 9 \xC2\xB7 Top 41"));
  pbTargetTipsLine(PB_TARGET_ME, game(4100, 1, 4100, "Me"), line, sizeof(line));
  assert(!strcmp(line, "Best 4,100 \xC2\xB7 Top 4,100") && arial10(line) <= 124);
  pbTargetTipsLine(PB_TARGET_FIRST, game(0, 0, 41, "Biscuit"), line, sizeof(line));
  assert(!strcmp(line, "Top 41"));
  pbTargetTipsLine(PB_TARGET_NONE, game(9, 23, 41, "Biscuit"), line, sizeof(line));
  assert(!strcmp(line, ""));
}

static void cardTimer() {
  PbCardTimer c;
  // Nobody presses: up for 1.4 s
  pbCardStart(c, false);
  for (unsigned long t = 0; t < 1400; t += 10) assert(!pbCardDone(c, t, false));
  assert(pbCardDone(c, 1400, false));
  // A fresh press skips it (not in the first 200 ms: a bounce of the press that started the game)
  pbCardStart(c, false);
  assert(!pbCardDone(c, 0, false) && !pbCardDone(c, 100, true) && pbCardDone(c, 200, true));
  pbCardStart(c, false);
  assert(!pbCardDone(c, 300, false) && pbCardDone(c, 310, true));
  // Held from the menu: doesn't skip until it's let go and pressed again
  pbCardStart(c, true);
  assert(!pbCardDone(c, 0, true) && !pbCardDone(c, 500, true) && !pbCardDone(c, 900, true));
  assert(!pbCardDone(c, 950, false) && pbCardDone(c, 960, true));
  // Held the whole time: it still ends on time
  pbCardStart(c, true);
  assert(!pbCardDone(c, 1390, true) && pbCardDone(c, 1400, true));
}

int main() {
  parsing();
  store();
  thousands();
  states();
  cardTimer();
  puts("beat_top ok");
  return 0;
}
''' % ', '.join(map(str, W))

cxx = shutil.which('clang++') or shutil.which('g++')
assert cxx, 'needs clang++ or g++'
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / 'beat_top_test.cpp'
    exe = Path(tmp) / 'beat_top_test'
    src.write_text(main)
    subprocess.run([cxx, '-std=c++17', '-Wall', '-Werror', '-I', str(root), str(src), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print('beat_top_test: ok')
