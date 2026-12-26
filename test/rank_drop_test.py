"""Host checks of "<Rival> beat your score!" (0.1.32, rank_drop_logic.h).
Run: python3 test/rank_drop_test.py (requires clang++ or g++).

- Config "rankDrop" {game, name, score, rank, n, at}: read into a notice;
  no object or a bad `at` (empty, too long, anything that could break a
  header) is none; numbers clamped; a game this firmware doesn't have is
  acknowledged at once without playing
- X-RankDrop-Seen: <at> (the exact string) once the notice has started, on
  every config request until the server stops sending it; the acked `at` is
  kept in NVS ("rankDropSeen" in "satoshi-pet", as X-Feather-Seen), so a
  restart neither replays it nor stops the header; forgotten on unpairing
- One pet passed: the main notice (rival, board, "Game on!"); more: the
  compact one ("N pets passed you!"), up to 3 runners, the rank ending on
  the rank now
- The title: the name cut by width with "..." so "<name> beat your score!"
  fits 128 px in Arial 10
- The gate: the same as "New me!" / "Friend joined!" / "Top earner!", never
  while the games are open (mid-game), one per wake; after "Top earner!",
  before "New in the Shop!" / "New game!"
- The board: rows from the cached ladder only when certain, else two rows;
  names never made up
- "Hold: play" opens that game when it's in the menu; otherwise a hold just
  ends it
"""
from pathlib import Path
import re, shutil, subprocess, tempfile

root = Path(__file__).resolve().parents[1] / 'satoshi_pet_heltec'
read = lambda n: (root / n).read_text()
cfg, pet, ino, rd = read('config.cpp'), read('pet_blob.cpp'), read('satoshi_pet_heltec.ino'), read('rank_drop.cpp')
shop, ver, petH = read('shop.cpp'), read('version.h'), read('pet_blob.h')


def block(src, marker):
    a = src.index(marker)
    i = src.index('{', a)
    depth, j = 1, i + 1
    while depth:
        depth += (src[j] == '{') - (src[j] == '}')
        j += 1
    return src[a:j]


# ---- config: the notice, the header, NVS (as the feather's) ----
assert '"rankDrop"' in block(cfg, 'static void configFilter(')
apply = block(cfg, 'static bool applyConfigDoc(JsonDocument &doc) {')
assert ('rankDropNoticeFrom(r.is<JsonObjectConst>(), r["game"] | "", r["name"] | "", r["score"] | 0L,\n'
        '                                          r["rank"] | 0L, r["n"] | 1L, r["at"] | "")') in apply
assert 'if (rankDropOnConfig(rankDropStateNow(), n)) saveRankDropAck();' in apply
hdr = block(cfg, 'static void configRequestHeaders(')
assert 'if (rankDropAckHeader(rankDropStateNow(), rankDropSeen)) add("X-RankDrop-Seen", String(rankDropSeen));' in hdr
assert 'p.begin("satoshi-pet", true)' in block(cfg, 'static RankDropState &rankDropStateNow()')
assert 'p.getString("rankDropSeen", "")' in block(cfg, 'static RankDropState &rankDropStateNow()')
save = block(cfg, 'static void saveRankDropAck()')
assert 'p.putString("rankDropSeen", rankDropState.acked)' in save and 'p.remove("rankDropSeen")' in save
assert len('rankDropSeen') <= 15   # an NVS key
assert 'if (rankDropOnShown(rankDropStateNow())) saveRankDropAck();' in block(cfg, 'void rankDropAlertShown()')
clear = block(cfg, 'void clearDeviceConfig()')
assert 'rankDropState = RankDropState();' in clear and 'rankDropLoaded = true;' in clear

# ---- the gate and the order ----
allowed = block(pet, 'bool rankDropAlertAllowed(bool screenBusy)')
assert 'rankDropMayShow(g)' in allowed and 'g.gamesOpen = gamesMenuOpen;' in allowed
for other in ['upgradeWaiting', 'referralAlertWaiting(r)', 'featherAlertWaiting(f)', 'jobQueueCount > 0',
              'morningPending', 'creditQueueCount > 0', 'showNewJobNotification', 'showRejection']:
    assert other in allowed, other
# noteScreen runs every loop, before anything returns (one per wake needs to see every sleep)
assert allowed.index('rankDropWake.noteScreen(asleep)') < allowed.index('return')
play = block(pet, 'int playRankDropAlert(SSD1306Wire &display, bool &pressed)')
assert play.index('rankDropAlertShown();') < play.index('runRankDropNotice(display, n, pressed)')   # seen as it starts
assert play.index('rankDropWake.shown();') < play.index('runRankDropNotice(display, n, pressed)')
assert 'wakeForNotification();' in play
assert 'if (rankDropAlertDue()) return false;' in block(pet, 'bool shopAlertAllowed()')
assert 'rankDropAlertDue()' in block(pet, 'bool newGameAlertAllowed(')
loop = block(ino, 'void loop()')
assert (loop.index('serviceFeatherNotice(') < loop.index('rankDropAlertAllowed(') < loop.index('shopAlertPending()')
        < loop.index('newGameWaiting()'))
assert 'runGamesMenu(game);' in loop and 'consumeButtonUntilRelease = true;' in block(loop, 'if (rankDropAlertAllowed(')
# Only loop() plays it: never from a game, a menu or the shop
for f in sorted(root.glob('*.cpp')) + [root / 'satoshi_pet_heltec.ino']:
    src = f.read_text()
    n = src.count('playRankDropAlert(')
    if f.name == 'satoshi_pet_heltec.ino':
        assert n == 1 and loop.count('playRankDropAlert(') == 1, f.name
    elif f.name == 'pet_blob.cpp':
        assert n == 1, f.name   # its definition
    else:
        assert n == 0, f.name
# The games menu marks itself open, and "Hold: play" jumps to the game in the list
games = block(ino, 'void runGamesMenu(int jumpTo)')
assert games.index('gamesMenuOpen = true;') < games.index('while (!goHome)') < games.index('gamesMenuOpen = false;')
assert not re.search(r'\breturn\b', re.sub(r'//[^\n]*', '', games))   # every way out goes past gamesMenuOpen = false
assert 'if (gameIds[i] == (uint8_t)jumpTo) jumped = i;' in games and 'jumpTo = -1;' in games
assert 'gameReleased(ALL_GAME_IDS[i])' in games   # unreleased games aren't in the list, so never jumped to
assert 'runGamesMenu(-1);' in ino

# ---- the screen ----
run = block(rd, 'int runRankDropNotice(SSD1306Wire &d, const RankDropNotice &n, bool &pressed)')
assert 'rankDropPrepare(*v, n, n.game >= 0 && gameReleased((uint8_t)n.game));' in run
assert 'if (e == PRESS_HOLD && v->playable) open = v->n.game;' in run and 'break;' in run
assert 'esp_task_wdt_reset();' in run and 'digitalWrite(RGB_LED' in run and 'soundPlay(RD_TUNE' in run
assert 'soundPlay(RD_TICK' in run and 'delete v;' in run
# Every sound keeps soundPlay's quiet-hours rule (no third argument): silent at night
plays = re.findall(r'soundPlay\(([^;]*)\);', rd)
assert len(plays) == 2 and all(p.count(',') == 1 for p in plays), plays
for words in ['"Game"', '"on!"', '"You\'re #"', '" pets passed you!"', '"Hold: play"', '"Tap: ok"', '"now"', '"in "']:
    assert words in rd, words
# The score's unit word comes from rankDropScoreUnit only, never a fixed "points"
assert '"points"' not in rd and 'rankDropScoreUnit(v.n.game)' in block(rd, 'static void sceneRival(')
# ... and it is the word each game already shows with its score: Sat Fighter's
# match card says "points"; Pickleball "Rally over: N", Flappy and Sat Catcher
# "Score: N", Pong and the leaderboard the bare number
assert 'd.drawString(64, 48, "points");' in block(read('sat_fighter.cpp'), 'static void scoreCard(')
assert 'snprintf(title, sizeof(title), "Rally over: %d", streak);' in ino
assert '"Score: " + String(score)' in pet
assert '"points"' not in read('pong.cpp') and '"points"' not in pet and '"points"' not in read('pickleball.cpp')
assert 'rankDropTitle(name,' in block(rd, 'static void titleBar(')
assert 'uiFitWithDots(d, line, room)' in block(rd, 'static void boardRow(')
hints = block(rd, 'static void hints(')
assert hints.index('if (v.playable)') < hints.index('"Hold: play"')
assert 'shopFaceInBox(' in shop and 'shopFaceInComposite(' in shop
assert 'X-RankDrop-Seen' in read('rank_drop_logic.h')
assert int(re.search(r'#define FIRMWARE_VERSION_CODE (\d+)', ver).group(1)) >= 132
assert 'int playRankDropAlert(SSD1306Wire &display, bool &pressed);' in petH
assert 'if (pressed) notificationActive = notificationReturnToSleep = false;' in block(loop, 'if (rankDropAlertAllowed(')

# ---- the rules (host build) ----
W = [3, 3, 4, 6, 6, 9, 7, 2, 3, 3, 4, 6, 3, 3, 3, 3, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 3, 3, 6, 6, 6, 6, 10, 7, 7, 7, 7, 7,
     6, 8, 7, 3, 5, 7, 6, 8, 7, 8, 7, 8, 7, 7, 6, 7, 7, 9, 7, 7, 6, 3, 3, 3, 5, 6, 3, 6, 6, 5, 6, 6, 3, 6, 6, 2, 2, 5,
     2, 8, 6, 6, 6, 6, 3, 5, 3, 6, 5, 7, 5, 5, 5, 3, 3, 3, 6]

main = r'''
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <initializer_list>
#include "rank_drop_logic.h"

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
static const char *AT = "2026-12-26T19:16:44.966Z";
static RankDropNotice note(const char *game, const char *name, long score, long rank, long n, const char *at = AT) {
  return rankDropNoticeFrom(true, game, name, score, rank, n, at);
}

static void parsing() {
  RankDropNotice n = note("flappy", "Player A", 27, 4, 1);
  assert(n.present && n.game == 0 && !strcmp(n.name, "Player A") && n.score == 27 && n.rank == 4 && n.n == 1);
  assert(!strcmp(n.at, AT));
  assert(note("satfighter", "Player B", 2550, 7, 1).game == 4);
  assert(note("pickleball", "x", 1, 2, 1).game == 1 && note("satcatcher", "x", 1, 2, 1).game == 2);
  assert(note("pong", "x", 1, 2, 1).game == 3);
  // Not an object, or no usable `at`: no notice
  assert(!rankDropNoticeFrom(false, "flappy", "Player A", 27, 4, 1, AT).present);
  for (const char *bad : {"", "2026-12-26T19:16:44.966Z\r\nX-Evil: 1", "2026-12-26 19:16:44", "a\"b",
                          "0123456789012345678901234567890123456789X", (const char *)nullptr})
    assert(!note("flappy", "Player A", 27, 4, 1, bad).present);
  assert(note("flappy", "Player A", 27, 4, 1, "2026-12-26T19:16:44.966123+00:00").present);   // 32 chars, offset form
  assert(note("flappy", "Player A", 27, 4, 1, "0123456789012345678901234567890123456789").present);   // 40: the most
  // An unknown game is still a notice (to acknowledge), with no game here
  RankDropNotice u = note("chess", "Player A", 5, 3, 1);
  assert(u.present && u.game == -1);
  assert(note("", "Player A", 5, 3, 1).game == -1 && note(nullptr, "Player A", 5, 3, 1).game == -1);
  assert(note("FLAPPY", "Player A", 5, 3, 1).game == -1);   // ids are exact
  // Clamped: rank 2..9999 (a pet that was passed is never #1), n 1..99, score >= 0
  RankDropNotice c = note("flappy", "Player A", -5, 1, 0);
  assert(c.score == 0 && c.rank == 2 && c.n == 1);
  c = note("flappy", "Player A", 3000000000L, 123456, 500);
  assert(c.score == 2000000000 && c.rank == 9999 && c.n == 99);
  // No name: kept empty (the title says "A pet")
  assert(note("flappy", nullptr, 1, 2, 1).name[0] == 0);
  // A long name is kept whole up to 63 bytes, cut at a character boundary
  std::string longName(70, 'W');
  RankDropNotice l = note("flappy", longName.c_str(), 1, 2, 1);
  assert(strlen(l.name) == RD_NAME_BYTES - 1);
  std::string utf(62, 'a');
  utf += "\xc3\xa9z";   // a 2-byte letter across the edge goes whole
  assert(!strcmp(note("flappy", utf.c_str(), 1, 2, 1).name, std::string(62, 'a').c_str()));
}

static void seenAndAck() {
  RankDropState s;
  char hdr[RD_AT_MAX + 1];
  RankDropNotice n = note("flappy", "Player A", 27, 4, 1);
  assert(!rankDropAckHeader(s, hdr));
  assert(!rankDropOnConfig(s, n) && s.alertWaiting);       // waits to play
  assert(!rankDropAckHeader(s, hdr));                       // not shown yet: no header
  assert(!rankDropOnConfig(s, n) && s.alertWaiting);       // the same notice again: still one
  assert(rankDropOnShown(s) && !s.alertWaiting);           // started (or skipped): acked, save
  assert(rankDropAckHeader(s, hdr) && !strcmp(hdr, AT));    // the exact string
  assert(!rankDropOnShown(s));                              // once
  assert(!rankDropOnConfig(s, n) && !s.alertWaiting);      // the server hasn't caught up: no replay
  assert(rankDropAckHeader(s, hdr));                        // keep saying so
  // A restart: the acked `at` comes back from flash
  RankDropState r;
  strcpy(r.acked, s.acked);
  assert(!rankDropOnConfig(r, n) && !r.alertWaiting && rankDropAckHeader(r, hdr));
  // The server took it: the notice stops, so does the header (save)
  assert(rankDropOnConfig(s, RankDropNotice()) && !rankDropAckHeader(s, hdr) && !s.alertWaiting);
  assert(!rankDropOnConfig(s, RankDropNotice()));
  // A newer drop plays again
  RankDropNotice n2 = note("pong", "Player B", 50, 5, 1, "2026-12-27T08:00:00.000Z");
  assert(!rankDropOnConfig(s, n2) && s.alertWaiting);
  assert(rankDropOnShown(s) && !strcmp(s.acked, "2026-12-27T08:00:00.000Z"));
  // A newer one arriving while the old is still acked (the server sent the
  // next in the reply that took our ack, or merged another pass): it plays
  RankDropState q;
  strcpy(q.acked, AT);
  RankDropNotice merged = note("flappy", "Player C", 31, 5, 2, "2026-12-26T20:00:00.000Z");
  assert(!rankDropOnConfig(q, merged) && q.alertWaiting && q.waiting.n == 2);
  assert(rankDropAckHeader(q, hdr) && !strcmp(hdr, AT));    // the old ack until the new one has played
  // The notice vanishing before it played: nothing waits any more
  RankDropState v;
  rankDropOnConfig(v, n);
  assert(!rankDropOnConfig(v, RankDropNotice()) && !v.alertWaiting && !rankDropOnShown(v));
  // An unknown game: acknowledged at once (saved), never waits
  RankDropState w;
  RankDropNotice u = note("chess", "Player A", 5, 3, 1, "2026-12-26T21:00:00Z");
  assert(rankDropOnConfig(w, u) && !w.alertWaiting && rankDropAckHeader(w, hdr) && !strcmp(hdr, "2026-12-26T21:00:00Z"));
  assert(!rankDropOnConfig(w, u) && !w.alertWaiting);       // again: nothing new
  // ... and it doesn't drop one that was waiting for a game we have? (the
  // server only ever sends the newest: the unknown one replaces it)
  RankDropState x;
  rankDropOnConfig(x, n);
  assert(rankDropOnConfig(x, u) && !x.alertWaiting);
  // A corrupt value from flash is never sent
  RankDropState y;
  strcpy(y.acked, "bad value\r\n");
  assert(!rankDropAckHeader(y, hdr));
}

static void variants() {
  RankDropNotice one = note("flappy", "Player A", 27, 4, 1);
  assert(rankDropVariant(one) == RD_MAIN && rankDropRankBefore(one) == 3);
  RankDropNotice two = note("pickleball", "Player B", 40, 6, 2);
  assert(rankDropVariant(two) == RD_COMPACT && rankDropRankBefore(two) == 4 && rankDropRunners(two) == 2);
  assert(rankDropRankAfter(two, 0) == 4 && rankDropRankAfter(two, 1) == 5 && rankDropRankAfter(two, 2) == 6);
  RankDropNotice three = note("pong", "Player C", 40, 9, 3);
  assert(rankDropRunners(three) == 3);
  for (int k = 0; k <= 3; k++) assert(rankDropRankAfter(three, k) == 6 + k);
  // More than 3: 3 runners, the rank still ends on the rank now, never going back
  RankDropNotice many = note("flappy", "Player D", 40, 12, 7);
  assert(rankDropRunners(many) == 3 && rankDropRankAfter(many, 0) == 5 && rankDropRankAfter(many, 3) == 12);
  for (int k = 1; k <= 3; k++) assert(rankDropRankAfter(many, k) > rankDropRankAfter(many, k - 1));
  // Never above #1 before
  RankDropNotice odd = note("flappy", "Player D", 40, 3, 5);
  assert(rankDropRankBefore(odd) == 1 && rankDropRankAfter(odd, rankDropRunners(odd)) == 3);
  // The compact timeline: every runner is past before "Game on!"
  for (int m : {2, 3}) assert(rankDropRunnerAt(m, m - 1) + RD_C_RUN_MS <= RD_C_DET_AT);
  assert(RD_BOARD_AT < RD_GAMEON_AT && RD_GAMEON_AT + RD_HINT_AT < RD_MAIN_MS && RD_MAIN_MS == 8000);
  assert(RD_C_DET_AT < RD_C_HINT_AT && RD_C_HINT_AT < RD_COMPACT_MS);
  assert(RD_MOVE_AT + RD_MOVE_MS <= RD_TICK_AT && RD_BOARD_AT + RD_TICK_AT + 900 <= RD_GAMEON_AT);
}

static void title() {
  char out[128];
  rankDropTitle("Player A", arial10, out, sizeof out);
  assert(!strcmp(out, "Player A beat your score!") && arial10(out) <= 128);
  rankDropTitle("", arial10, out, sizeof out);
  assert(!strcmp(out, "A pet beat your score!"));
  rankDropTitle(nullptr, arial10, out, sizeof out);
  assert(!strcmp(out, "A pet beat your score!"));
  // Too long: the name is cut with "...", the words after it stay whole
  rankDropTitle("Player ABCDEFGHIJ", arial10, out, sizeof out);
  std::string s(out);
  assert(arial10(out) <= 128 && s.find("...") != std::string::npos && s.find(" beat your score!") == s.size() - 17);
  assert(s.rfind("Player A", 0) == 0);
  std::string wide(63, 'W');
  rankDropTitle(wide.c_str(), arial10, out, sizeof out);
  assert(arial10(out) <= 128 && std::string(out).find("W...") != std::string::npos);
  // A cut never leaves half a UTF-8 character
  std::string u = "Pl";
  for (int i = 0; i < 20; i++) u += "\xc3\xa9";
  rankDropTitle(u.c_str(), arial10, out, sizeof out);
  assert(arial10(out) <= 128);
  for (const char *p = out; *p; p++)
    if (((unsigned char)*p & 0xC0) == 0xC0) assert(((unsigned char)p[1] & 0xC0) == 0x80);
}

static UpgradeNoticeGate calm() {
  UpgradeNoticeGate g;
  g.paired = true; g.setupOrIntro = false; g.inMenu = false; g.otherAlert = false; g.screenBusy = false;
  g.gapOver = true; g.screenAsleep = false; g.quietHours = false; g.clockSet = true;
  return g;
}

static void gate() {
  RankDropGate g;
  g.base = calm(); g.gamesOpen = false; g.sleptSinceLast = true;
  assert(rankDropMayShow(g));
  RankDropGate h = g; h.gamesOpen = true; assert(!rankDropMayShow(h));         // mid-game (or in the games' menus)
  h = g; h.base.inMenu = true; assert(!rankDropMayShow(h));
  h = g; h.base.setupOrIntro = true; assert(!rankDropMayShow(h));
  h = g; h.base.paired = false; assert(!rankDropMayShow(h));
  h = g; h.base.otherAlert = true; assert(!rankDropMayShow(h));                // another notice showing or queued
  h = g; h.base.screenBusy = true; assert(!rankDropMayShow(h));                // a press, a warning
  h = g; h.base.gapOver = false; assert(!rankDropMayShow(h));                  // the gap between announcements
  h = g; h.sleptSinceLast = false; assert(!rankDropMayShow(h));                // one per wake
  // Asleep: wakes the screen by day, never at night (or before the clock is set)
  h = g; h.base.screenAsleep = true; assert(rankDropMayShow(h));
  h.base.quietHours = true; assert(!rankDropMayShow(h));
  h.base.quietHours = false; h.base.clockSet = false; assert(!rankDropMayShow(h));
  // Awake in quiet hours: shows (silently: soundPlay respects quiet hours)
  h = g; h.base.quietHours = true; assert(rankDropMayShow(h));
  // One per wake
  RankDropWake w;
  assert(w.noteScreen(false));   // the first needs no sleep
  w.shown();
  assert(!w.noteScreen(false) && !w.noteScreen(false));
  assert(w.noteScreen(true) && w.noteScreen(false));   // slept: the next may play
}

static void kinds() {
  const int KINDS = 9;
  for (int own = 0; own < KINDS; own++) {
    for (const char *name : {"Player A", "Player B", "", "Z", "Player with a long name"}) {
      int k = rankDropRivalKind(name, KINDS, own);
      assert(k >= 0 && k < KINDS && k != own);
      assert(k == rankDropRivalKind(name, KINDS, own));   // the same rival, the same animal
      int a = rankDropNextKind(k, KINDS, own), b = rankDropNextKind(a, KINDS, own);
      assert(a != own && b != own && a != k && b != k && a != b);
    }
  }
  assert(rankDropRivalKind(nullptr, KINDS, 0) != 0);
}

static void board() {
  // No cache (or not certain): just the rival (no rank: it may be higher) and this pet
  RankDropNotice n = note("flappy", "Player A", 27, 4, 1);
  RdBoard b = rankDropBoard(n, nullptr, 24);
  assert(b.n == 2 && b.rival == 0 && b.you == 1);
  assert(b.row[0].rival && b.row[0].rank == 0 && b.row[0].score == 27 && !strcmp(b.row[0].name, "Player A"));
  assert(b.row[1].you && b.row[1].rank == 4 && b.row[1].score == 24);
  assert(rankDropRowRankBefore(b, 1) == 3);   // this pet's row ticks 3 -> 4
  // The check-in's ladder: this pet #4, every pet above listed, no ties
  PbGameBest g = {};
  g.pb = 24; g.rank = 4; g.n = 3;
  g.rung[0].score = 27; strcpy(g.rung[0].name, "Player A");
  g.rung[1].score = 31; strcpy(g.rung[1].name, "Player B");
  g.rung[2].score = 40; strcpy(g.rung[2].name, "Player Cabcdefg"); g.rung[2].cut = 1;
  g.flags = pbLadderFlags(g.rank, g.n);
  assert(g.flags & PB_EXACT);
  b = rankDropBoard(n, &g, 24);
  assert(b.n == 4 && b.rival == 2 && b.you == 3);
  assert(b.row[0].rank == 1 && b.row[0].score == 40 && b.row[0].cut);
  assert(b.row[1].rank == 2 && !strcmp(b.row[1].name, "Player B"));
  assert(b.row[2].rank == 3 && b.row[2].rival && b.row[2].score == 27);
  assert(b.row[3].rank == 4 && b.row[3].you);
  assert(rankDropRowRankBefore(b, 0) == 1 && rankDropRowRankBefore(b, 1) == 2 && rankDropRowRankBefore(b, 3) == 3);
  // The rival jumped higher (to #1): the rows it passed tick down too
  RankDropNotice top = note("flappy", "Player C", 40, 4, 1);
  b = rankDropBoard(top, &g, 24);
  assert(b.rival == 0 && b.row[0].rank == 1 && !strcmp(b.row[0].name, "Player C") && !b.row[0].cut);   // its full name
  assert(rankDropRowRankBefore(b, 1) == 1 && b.row[1].rank == 2 && rankDropRowRankBefore(b, 2) == 2);
  // Not certain: a stale cache (another rank), ties (not exact), or no rung with the rival's score
  PbGameBest stale = g; stale.rank = 3; stale.n = 2; stale.flags = pbLadderFlags(3, 2);
  assert(rankDropBoard(n, &stale, 24).n == 2);
  PbGameBest ties = g; ties.rank = 6; ties.flags = pbLadderFlags(6, 3);
  RankDropNotice n6 = note("flappy", "Player A", 27, 6, 1);
  assert(!(ties.flags & PB_EXACT) && rankDropBoard(n6, &ties, 24).n == 2);
  RankDropNotice other = note("flappy", "Player A", 29, 4, 1);
  assert(rankDropBoard(other, &g, 24).n == 2);
  // Never more rows than fit (3 above + this pet), and nothing invented
  for (int i = 0; i < b.n; i++) assert(b.row[i].you || b.row[i].name != nullptr);
}

static void units() {
  assert(!strcmp(rankDropScoreUnit(4), "points"));   // Sat Fighter
  for (int g : {0, 1, 2, 3, -1, 5, 99}) assert(!strcmp(rankDropScoreUnit(g), ""));   // the bare number
  assert(PB_SATFIGHTER == 4 && !strcmp(PB_GAME_IDS[4], "satfighter"));
  assert(!strcmp(rankDropScoreUnit(note("satfighter", "x", 1, 2, 1).game), "points"));
  for (const char *id : {"flappy", "pickleball", "satcatcher", "pong", "chess"})
    assert(!strcmp(rankDropScoreUnit(note(id, "x", 1, 2, 1).game), ""));
}

int main() {
  units();
  parsing();
  seenAndAck();
  variants();
  title();
  gate();
  kinds();
  board();
  puts("rank_drop ok");
  return 0;
}
''' % ', '.join(map(str, W))

cxx = shutil.which('clang++') or shutil.which('g++')
assert cxx, 'needs clang++ or g++'
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / 'rank_drop_test.cpp'
    exe = Path(tmp) / 'rank_drop_test'
    src.write_text(main)
    subprocess.run([cxx, '-std=c++17', '-Wall', '-Werror', '-I', str(root), str(src), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print('rank_drop_test: ok')
