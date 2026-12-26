"""Host checks of the "close to your best" cues (0.1.31, pb_cues_logic.h).
Run: python3 test/pb_cues_test.py (requires clang++ or g++).

- `bests` from the check-in (every game) and from the score POST (one game):
  parsed from JSON text, unknown games and keys skipped, nulls, escapes,
  long names cut at a character boundary (with "..." remembered), a broken
  answer leaves the cache alone, a game left out keeps the pet's own best
- the pet's best is max(local, server): a stale check-in never lowers it, a
  game's end raises it at once
- no cues without a best (a pet's first game) or in Easy (Pickleball has no
  levels, so it always counts)
- "close": within max(3, 20%) of the best; Sat Fighter (100-4000 a match)
  within max(200, 15%)
- the next pet up from the ladder (a tie isn't a pass), exact ranks only when
  every pet above is listed with no ties, the 4th rung is the top-5 cutoff
- the announcer's exact words, and every line fits in 124 px (96 on the
  game-over card) in Arial 10, names cut by width with "..."
- the firmware wires it in: config filter and parsing, the score answers,
  every game with a leaderboard and a live score, resets, Easy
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
cfg, eco, pet = read('config.cpp'), read('economy.cpp'), read('pet_blob.cpp')
sf, pong, pb, ino = read('sat_fighter.cpp'), read('pong.cpp'), read('pickleball.cpp'), read('satoshi_pet_heltec.ino')
cues, ui, ver = read('pb_cues.cpp'), read('ui_bits.cpp'), read('version.h')

assert '"bests"' in block(cfg, 'static void configFilter(')
apply = block(cfg, 'static bool applyConfigDoc(JsonDocument &doc) {')
assert 'config["bests"].is<JsonObjectConst>()' in apply and 'pbBestsFromConfig(' in apply
parse = cfg[cfg.index('bool gameScoreParseResponse('):cfg.index('void gameScoreReadBests(')]
assert 'pbBestsFromScore(game,' in parse
assert 'gameScoreReadBests(r.response, scoreState.entries[i].game)' in eco
# The game ids match the server names the firmware already uses
api = block(eco, 'const char* petGameApiName(')
for i, gid in enumerate(['flappy', 'pickleball', 'satcatcher', 'pong', 'satfighter']):
    assert f'"{gid}"' in api
enum = re.search(r'enum PetGame : uint8_t \{([^}]*)\}', read('economy.h')).group(1)
assert 'GAME_FLAPPY = 0, GAME_PICKLEBALL = 1, GAME_SATCATCHER = 2, GAME_PONG = 3, GAME_SATFIGHTER = 4' in enum

# Every scored solo game starts a cue run; rooms and practice don't
assert 'pbCueBegin(GAME_FLAPPY);' in block(pet, 'int handleLightningGame(')
assert 'pbCueBegin(GAME_SATCATCHER);' in block(pet, 'int handleSatCatcherGame(')
assert 'pbCueBegin(' not in block(pet, 'int playFlappyRoomTurn(') + block(pet, 'int playSatCatcherRoomTurn(')
assert 'pbCueBegin(' not in block(pet, 'int playSetupPracticeGame(') + block(pet, 'int playFlappyPractice(')
assert 'pbCueBegin(GAME_PONG);' in block(pong, 'int handlePongGame(')
assert 'pbCueBegin(GAME_SATFIGHTER);' in block(sf, 'int handleSatFighterGame(')
assert 'if (finish) pbCueBegin(GAME_PICKLEBALL);' in pb
# In play: the score each frame, the twinkles and crown, the flash just before display()
for name, src, run in [('flappy', pet, 'static int flappyRun('), ('catcher', pet, 'static int satCatcherRun('),
                       ('pong', pong, 'static int pongRun(')]:
    body = block(src, run)
    assert 'pbCueScore(score);' in body, name
    assert 'pbCueSparkles(' in body and 'pbCueCrown(' in body, name
    assert body.index('pbCueFlash(') < body.index('display()', body.index('pbCueFlash(')), name
assert 'pbCueScore(streak);' in pb and 'pbCueFlash(display);' in pb
assert 'pbCueScore((int)s.points[0]);' in sf and 'pbCueFlash(d);' in block(sf, 'static void drawFrame(')
# Announcer at pauses: ready screens, Sat Fighter's round and match cards, game over
assert 'PB_PAUSE_READY' in block(pet, 'static int flappyRun(') and 'PB_PAUSE_READY' in block(pet, 'static int satCatcherRun(')
assert 'PB_PAUSE_READY' in block(pong, 'static int pongRun(') and 'PB_PAUSE_READY' in block(pb, 'static void pbReadyFrame(')
assert 'PB_PAUSE_READY' in block(sf, 'static int satFighterRun(')
assert 'PB_PAUSE_ROUND + s.round' in block(sf, 'static void drawFrame(')
assert 'PB_PAUSE_MATCH_CARD' in block(sf, 'static void scoreCard(')
fin = block(pet, 'int finishGameWithScore(')
assert 'pbCueLine(score, PB_PAUSE_GAME_OVER, display, 94)' in fin
assert fin.index('pbCueLine(') < fin.index('pbBestsNoteScore(game, score)')   # the line is against the old best
assert 'if (!practice) pbBestsNoteScore(game, score);' in fin and 'pbCueEnd();' in fin
# The crown stays off a hat: Sat Fighter compares with the plain pet
assert 'cue.hatOn = picBounds(*plain).top - cue.b.top >= 2' in sf and 'if (!cue.hatOn) pbCueCrown(' in sf
# Easy: the run asks the level; the fanfare respects quiet hours
assert 'pbCuesAllowed(game, gameDifficulty(), pb)' in cues
assert re.search(r'soundPlay\(PB_FANFARE, [^;]*, true\)', cues)
# Resets forget the last owner's bests
assert 'pbBestsClearLocal();' in block(ino, '  void forgetPreviousOwner() {')
assert 'pbBestsClearLocal();' in block(ino, '  void handleFactoryReset() {')
# The leaderboard's ellipsis helper (0.1.30) is the shared one
assert 'uiFitWithDots(display, line, room)' in pet and 'pbFitWithDots(' in ui
assert int(re.search(r'#define FIRMWARE_VERSION_CODE (\d+)', ver).group(1)) >= 131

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
// Width as the display draws it (non-ASCII bytes: the library's widest guess)
static int arial10(const char *s) {
  int w = 0;
  for (; *s; s++) {
    unsigned char c = (unsigned char)*s;
    if (c >= 32 && c < 127) w += W[c - 32];
    else if ((c & 0xC0) != 0x80) w += 7;
  }
  return w;
}
static std::string line(const PbGameBest &g, int pb, int score, bool shown, int maxW = 124) {
  char out[64];
  PbLine l = pbLineFor(g, pb, score, shown);
  pbLineText(g, l, maxW, arial10, out, sizeof out);
  assert(arial10(out) <= maxW);
  return out;
}

static const char *SAMPLE = R"({
  "flappy": {"pb": 12, "rank": 4, "ladder": [{"score": 15, "name": "Player A"}, {"score": 18, "name": "Player B"},
                                            {"score": 24, "name": "Player C"}]},
  "pong": {"pb": null, "rank": null, "ladder": []},
  "chess": {"pb": 99, "rank": 1, "ladder": [{"score": 100, "name": "X"}]},
  "satfighter": {"pb": 2400, "rank": 9, "extra": [1, {"a": [true, null]}],
                 "ladder": [{"name": "A very long pet name indeed", "score": 2550},
                            {"score": 2900.0, "name": "Pl\u00e5yer \"B\""},
                            {"score": 3300, "name": "Player C"}, {"score": 3600, "name": "Player D"},
                            {"score": 4000, "name": "Too many"}]},
  "satcatcher": {"pb": 7, "rank": 2, "ladder": [{"score": 9, "name": "Player A"}, {"score": 9, "name": "Tie"}]}
})";

static void parsing() {
  PbBests b; pbClear(b);
  assert(pbParseAllBests(SAMPLE, strlen(SAMPLE), b));
  const PbGameBest &f = b.g[0];
  assert(f.pb == 12 && f.rank == 4 && f.n == 3 && (f.flags & PB_EXACT) && !(f.flags & PB_CUTOFF));
  assert(f.rung[0].score == 15 && !strcmp(f.rung[0].name, "Player A") && !f.rung[0].cut);
  assert(f.rung[2].score == 24 && !strcmp(f.rung[2].name, "Player C"));
  assert(b.g[3].pb == 0 && b.g[3].n == 0 && b.g[3].rank == 0);   // pong: nulls
  assert(b.g[1].pb == 0 && b.g[1].n == 0);                       // pickleball: left out
  const PbGameBest &s = b.g[4];
  assert(s.pb == 2400 && s.rank == 9 && s.n == 4 && (s.flags & PB_CUTOFF) && !(s.flags & PB_EXACT));
  assert(s.rung[0].cut && strlen(s.rung[0].name) <= PB_NAME_BYTES - 1 && !strncmp(s.rung[0].name, "A very long", 11));
  assert(s.rung[1].score == 2900 && !strcmp(s.rung[1].name, "Pl\xc3\xa5yer \"B\"") && !s.rung[1].cut);
  assert(s.rung[3].score == 3600);                               // the 5th "Too many" dropped
  assert(b.g[2].n == 1);                                          // a repeated score kept once
  // The score POST: one game's entry
  const char *post = "{\"pb\":15,\"rank\":3,\"ladder\":[{\"score\":18,\"name\":\"Player B\"},{\"score\":24,\"name\":\"Player C\"}]}";
  assert(pbParseGameBest(post, strlen(post), 0, b));
  assert(b.g[0].pb == 15 && b.g[0].rank == 3 && b.g[0].n == 2 && (b.g[0].flags & PB_EXACT));
  // Broken text: false, nothing changed (the device keeps its copy)
  PbBests before = b;
  const char *bad[] = {"", "[]", "{\"flappy\":{\"pb\":3", "{\"flappy\":{\"pb\":3}", "nope", "{\"flappy\":{\"ladder\":[{]}}"};
  for (const char *t : bad) {
    PbBests c = b;
    assert(!pbParseAllBests(t, strlen(t), c));
  }
  assert(!pbParseAllBests("", 0, b) && !memcmp(&before, &b, sizeof b));
  assert(!pbParseGameBest("{\"pb\":", 6, 0, b) && !memcmp(&before, &b, sizeof b));
  assert(!pbParseGameBest(post, strlen(post), 9, b));             // a game this firmware hasn't got
  // Empty object: every ladder emptied, bests kept
  assert(pbParseAllBests("{}", 2, b) && b.g[0].pb == 15 && b.g[0].n == 0 && b.g[4].pb == 2400);
}

static void maxOfLocalAndServer() {
  PbBests b; pbClear(b);
  const char *s1 = "{\"flappy\":{\"pb\":20,\"rank\":5,\"ladder\":[{\"score\":22,\"name\":\"Player A\"}]}}";
  assert(pbParseAllBests(s1, strlen(s1), b) && b.g[0].pb == 20);
  // The game ends: a higher score is the best at once
  assert(pbNoteScore(b.g[0], 25) && b.g[0].pb == 25);
  assert(!pbNoteScore(b.g[0], 24) && b.g[0].pb == 25);
  // A check-in sent before the score arrived still says 20: kept at 25
  assert(pbParseAllBests(s1, strlen(s1), b) && b.g[0].pb == 25);
  // The ladder from it is still used, rungs at or below the best skipped
  assert(pbNextRung(b.g[0], 26) < 0);
  // The server catches up
  const char *s2 = "{\"flappy\":{\"pb\":30,\"rank\":2,\"ladder\":[{\"score\":31,\"name\":\"Player A\"}]}}";
  assert(pbParseAllBests(s2, strlen(s2), b) && b.g[0].pb == 30);
  // No best on the server yet (scores queued offline): the local one stays
  const char *s3 = "{\"pong\":{\"pb\":null,\"rank\":null,\"ladder\":[{\"score\":9,\"name\":\"Player A\"}]}}";
  pbNoteScore(b.g[3], 6);
  assert(pbParseAllBests(s3, strlen(s3), b) && b.g[3].pb == 6 && b.g[3].n == 1 && b.g[3].flags == 0);
  // Zero is never a best
  PbGameBest z = {}; assert(!pbNoteScore(z, 0) && z.pb == 0);
}

static void allowed() {
  for (int g = 0; g < PB_GAME_COUNT; g++) {
    assert(!pbCuesAllowed(g, 1, 0));            // first game: no best
    assert(pbCuesAllowed(g, 1, 5) && pbCuesAllowed(g, 2, 5));
    assert(pbCuesAllowed(g, 0, 5) == (g == PB_PICKLEBALL));   // Easy: never (Pickleball has no levels)
  }
  assert(!pbCuesAllowed(7, 1, 5));
}

static void closeness() {
  // Most games: 3, or 20%% of the best
  assert(pbCloseGap(0, 5) == 3 && pbCloseGap(0, 15) == 3 && pbCloseGap(0, 20) == 4 && pbCloseGap(0, 50) == 10);
  for (int g : {0, 1, 2, 3}) assert(pbTune(g).minGap == 3 && pbTune(g).pct == 20);
  assert(pbCueFor(0, 20, 15) == PB_CUE_NONE && pbCueFor(0, 20, 16) == PB_CUE_CLOSE);
  assert(pbCueFor(0, 20, 20) == PB_CUE_CLOSE && pbCueFor(0, 20, 21) == PB_CUE_BROKEN);
  assert(pbCueFor(2, 10, 7) == PB_CUE_CLOSE && pbCueFor(2, 10, 6) == PB_CUE_NONE);
  assert(pbCueFor(0, 3, 0) == PB_CUE_NONE && pbCueFor(0, 0, 9) == PB_CUE_NONE);
  // Sat Fighter: points come 100-1000 at a time
  assert(pbTune(PB_SATFIGHTER).minGap == 200 && pbTune(PB_SATFIGHTER).pct == 15);
  assert(pbCloseGap(PB_SATFIGHTER, 800) == 200 && pbCloseGap(PB_SATFIGHTER, 2400) == 360 && pbCloseGap(PB_SATFIGHTER, 4000) == 600);
  assert(pbCueFor(PB_SATFIGHTER, 2400, 2000) == PB_CUE_NONE && pbCueFor(PB_SATFIGHTER, 2400, 2040) == PB_CUE_CLOSE);
  assert(pbCueFor(PB_SATFIGHTER, 2400, 2401) == PB_CUE_BROKEN);
  // "3 points" alone would have made Sat Fighter's sparkle a single frame's luck
  assert(pbCueFor(PB_SATFIGHTER, 2400, 2300) == PB_CUE_CLOSE);
}

static void ladderAndLines() {
  PbBests b; pbClear(b);
  assert(pbParseAllBests(SAMPLE, strlen(SAMPLE), b));
  const PbGameBest &f = b.g[0];   // flappy: best 12, #4, 15 / 18 / 24 above, exact
  assert(pbNextRung(f, 13) == 0 && pbNextRung(f, 15) == 0 && pbNextRung(f, 16) == 1 && pbNextRung(f, 25) == -1);
  assert(line(f, 12, 0, false) == "Your best: 12");
  assert(line(f, 12, 10, false) == "3 to your best!");
  assert(line(f, 12, 12, false) == "1 more = new best!");
  assert(line(f, 12, 13, false) == "NEW BEST!");
  assert(line(f, 12, 13, true) == "#3 is 3 away");
  assert(line(f, 12, 15, true) == "#3 is 1 away");     // a tie isn't a pass
  assert(line(f, 12, 16, true) == "#2 is 3 away");
  assert(line(f, 12, 30, true) == "You're #1!");
  // Sat Fighter: best 2400, #9, names (not exact), the 4th rung is the 5th place
  const PbGameBest &s = b.g[4];
  assert(line(s, 2400, 2000, false) == "401 to your best!");
  assert(line(s, 2400, 2600, false) == "NEW BEST!");
  std::string l1 = line(s, 2400, 2500, true);
  assert(l1 == "51 to pass A very long p..." && l1.substr(l1.size() - 3) == "...");
  assert(line(s, 2400, 2700, true) == "201 to pass Pl\xc3\xa5yer \"B\"");
  assert(line(s, 2400, 3000, true) == "301 to pass Player C");
  assert(line(s, 2400, 3500, true) == "Top 5 is 101 away");
  assert(line(s, 2400, 3700, true) == "In the top 5!");
  // Passed every pet it knows of, place unknown
  const PbGameBest &c = b.g[2];   // satcatcher: best 7, #2, one rung (exact)
  assert(line(c, 7, 10, true) == "You're #1!");
  PbGameBest p = c; p.rank = 5; p.flags = pbLadderFlags(5, p.n);
  assert(!(p.flags & PB_EXACT) && line(p, 7, 10, true) == "Passed Player A!");
  // No best: nothing
  assert(line(b.g[3], 0, 5, false) == "");
  // Exactness: rank - 1 pets above, one rung each
  assert(pbLadderFlags(4, 3) == PB_EXACT && pbLadderFlags(3, 3) == 0 && pbLadderFlags(5, 3) == 0);
  assert(pbLadderFlags(2, 1) == PB_EXACT && pbLadderFlags(1, 0) == 0 && pbLadderFlags(9, 4) == PB_CUTOFF);
}

static void names() {
  char n[PB_NAME_BYTES];
  assert(!pbCopyName(n, sizeof n, "Player A", 8) && !strcmp(n, "Player A"));
  assert(pbCopyName(n, sizeof n, "Abcdefghijklmnop", 16) && !strcmp(n, "Abcdefghijklm"));
  // Never half a character: a 2-byte letter at the edge goes whole
  const char *u = "Abcdefghijkl\xc3\xa9z";
  assert(pbCopyName(n, sizeof n, u, strlen(u)) && !strcmp(n, "Abcdefghijkl"));
  // Spaces trimmed at both ends (a cut can end on one)
  assert(pbCopyName(n, sizeof n, "  Player A big name", 19) && !strcmp(n, "Player A big"));
  // By width: fits as it is, or cut with "..." (whole characters, no space before the dots)
  char t[32];
  strcpy(t, "Player A"); pbFitWithDots(t, 124, arial10); assert(!strcmp(t, "Player A"));
  strcpy(t, "Player Abcdef"); pbFitWithDots(t, 40, arial10); assert(arial10(t) <= 40 && !strcmp(t, "Player..."));
  strcpy(t, "Ab\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9"); pbFitWithDots(t, 30, arial10);
  assert(arial10(t) <= 30 && std::string(t).substr(std::string(t).size() - 3) == "...");
  for (size_t i = 0; t[i]; i++) assert((unsigned char)t[i] < 0x80 || (unsigned char)t[i] >= 0xC0 || i > 0);
  strcpy(t, "Wide name"); pbFitWithDots(t, 5, arial10); assert(!strcmp(t, ""));
  // Every line kind, with the longest names and numbers, fits the screen and the game-over card
  PbGameBest g = {};
  g.pb = 99999; g.rank = 9; g.n = 4;
  for (int k = 0; k < 4; k++) {
    g.rung[k].score = 100000 + k * 99999;
    strcpy(g.rung[k].name, "WWWWWWWWWWWWW"); g.rung[k].cut = 1;
  }
  g.flags = pbLadderFlags(g.rank, g.n);
  for (int maxW : {124, 116, 94}) {
    for (int score : {0, 1, 99990, 99999, 100000, 100001, 200000, 400000, 500000})
      for (bool shown : {false, true}) line(g, g.pb, score, shown, maxW);
  }
  assert(line(g, g.pb, 100001, true, 94).find("...") != std::string::npos);
}

int main() {
  parsing();
  maxOfLocalAndServer();
  allowed();
  closeness();
  ladderAndLines();
  names();
  puts("pb_cues ok");
  return 0;
}
''' % ', '.join(map(str, W))

cxx = shutil.which('clang++') or shutil.which('g++')
assert cxx, 'needs clang++ or g++'
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / 'pb_cues_test.cpp'
    exe = Path(tmp) / 'pb_cues_test'
    src.write_text(main)
    subprocess.run([cxx, '-std=c++17', '-Wall', '-Werror', '-I', str(root), str(src), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print('pb_cues_test: ok')
