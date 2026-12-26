#ifndef RANK_DROP_LOGIC_H
#define RANK_DROP_LOGIC_H

// "<Rival> beat your score!" (0.1.32): another pet's new best pushed this pet
// down a game's leaderboard. The rules, kept free of hardware calls so they
// build on a computer for tests (test/rank_drop_test.py). The screens are in
// rank_drop.cpp; the gate is serviced from loop() (pet_blob.cpp).
//
// The server (ganamos lib/rank-drops.ts) adds to GET /api/device/config:
//   rankDrop: { game: "flappy",   the game whose board it was
//               name: "Bolt",     the latest pet to pass this one (not cut)
//               score: 27,        that pet's new best
//               rank: 4,          this pet's rank now
//               n: 1,             how many times it was passed since the notice began
//               at: "2026-12-26T19:16:44.966Z" }   the latest drop
// only while unseen (up to 3 days old), the newest one. Once the notice has
// started playing (a press may skip it; it counts as seen) the pet sends
// X-RankDrop-Seen: <at>, the exact string it got, with each config request
// until the server stops sending that notice, as X-Feather-Seen
// (feather_logic.h). The acknowledged `at` is kept in flash, so a restart
// neither replays the notice nor stops the header.

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "ota_notice_logic.h"
#include "pb_cues_logic.h"

#define RD_AT_MAX 40       // the longest `at` sent back (the server reads up to 40)
#define RD_NAME_BYTES 64   // the rival's name as sent (cut by width when drawn)
#define RD_RUNNERS_MAX 3   // pets dashing past in the compact notice

// A usable `at`: 1..40 characters of an ISO instant (digits, letters, ':',
// '.', '+', '-'), nothing that could break a header
inline bool rankDropAtValid(const char *at) {
  if (!at) return false;
  size_t n = strlen(at);
  if (n == 0 || n > RD_AT_MAX) return false;
  for (size_t i = 0; i < n; i++) {
    char c = at[i];
    bool ok = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == ':' || c == '.' ||
              c == '+' || c == '-';
    if (!ok) return false;
  }
  return true;
}

struct RankDropNotice {
  bool present = false;           // config had a usable "rankDrop"
  int8_t game = -1;               // PetGame (economy.h), -1 for a game this firmware doesn't have
  char name[RD_NAME_BYTES] = "";  // whole UTF-8 characters; "" if none was sent
  int32_t score = 0;              // the rival's new best
  int32_t rank = 0;               // this pet's rank now (2 or more)
  int32_t n = 1;                  // times passed (1: the main notice, more: the compact one)
  char at[RD_AT_MAX + 1] = "";
};

// Config "rankDrop" as read: isObject false (or a missing/odd `at`) is no
// notice. Numbers are clamped: the rank to 2..9999 (a pet that was passed is
// never #1), n to 1..99, the score to 0 or more.
inline RankDropNotice rankDropNoticeFrom(bool isObject, const char *game, const char *name, long score, long rank,
                                         long n, const char *at) {
  RankDropNotice r;
  if (!isObject || !rankDropAtValid(at)) return r;
  r.present = true;
  r.game = (int8_t)(game ? pbGameForId(game, strlen(game)) : -1);
  if (name) pbCopyName(r.name, sizeof(r.name), name, strlen(name));
  r.score = score > 0 ? (score > 2000000000L ? 2000000000L : (int32_t)score) : 0;
  r.rank = rank < 2 ? 2 : rank > 9999 ? 9999 : (int32_t)rank;
  r.n = n < 1 ? 1 : n > 99 ? 99 : (int32_t)n;
  strcpy(r.at, at);
  return r;
}

// The `at` acknowledged (X-RankDrop-Seen while set; kept in flash) and the
// notice waiting to play
struct RankDropState {
  char acked[RD_AT_MAX + 1] = "";
  bool alertWaiting = false;
  RankDropNotice waiting;
};

// A config response arrived. No notice: the server took our acknowledgement:
// stop sending it. One we haven't acknowledged: it waits to play, unless it's
// for a game this firmware doesn't have (it can't be shown or played): then
// it's acknowledged at once, so the server stops sending it. Returns true
// when acked changed (to save).
inline bool rankDropOnConfig(RankDropState &s, const RankDropNotice &n) {
  if (!n.present) {
    s.alertWaiting = false;
    if (!s.acked[0]) return false;
    s.acked[0] = 0;
    return true;
  }
  if (strcmp(n.at, s.acked) == 0) return false;
  if (n.game < 0) {
    s.alertWaiting = false;
    strcpy(s.acked, n.at);
    return true;
  }
  s.alertWaiting = true;
  s.waiting = n;
  return false;
}

// The notice started (a press may skip it; it counts as seen either way).
// Returns true when acked changed (to save).
inline bool rankDropOnShown(RankDropState &s) {
  if (!s.alertWaiting) return false;
  s.alertWaiting = false;
  if (strcmp(s.acked, s.waiting.at) == 0) return false;
  strcpy(s.acked, s.waiting.at);
  return true;
}

// X-RankDrop-Seen's value, or false for no header
inline bool rankDropAckHeader(const RankDropState &s, char out[RD_AT_MAX + 1]) {
  if (!rankDropAtValid(s.acked)) return false;
  strcpy(out, s.acked);
  return true;
}

// ---- the title ----
// "<Rival> beat your score!" across the top (128 px; widthOf(const char *)
// gives a string's width in the title's font): the name cut by width with
// "..." (pbFitWithDots, as the leaderboard), the words after it always whole.
// No name: "A pet".
static const char RD_TITLE_TAIL[] = " beat your score!";
template <typename WidthOf>
inline void rankDropTitle(const char *name, WidthOf widthOf, char *out, size_t cap, int maxW = 128) {
  char who[RD_NAME_BYTES + 4];
  const char *src = name && name[0] ? name : "A pet";
  size_t n = strlen(src);
  if (n > RD_NAME_BYTES - 1) n = RD_NAME_BYTES - 1;
  memcpy(who, src, n);
  who[n] = 0;
  pbFitWithDots(who, maxW - widthOf(RD_TITLE_TAIL), widthOf);
  snprintf(out, cap, "%s%s", who, RD_TITLE_TAIL);
}

// ---- the rival's score ----
// The word under the rival's new best: the one the pet already uses for that
// game's score, else none (the bare number). Only Sat Fighter names its unit
// on screen (its match card: "points"). Pickleball's card says "Rally over:
// 12", Flappy and Sat Catcher say "Score: 12", Pong and every leaderboard
// show the bare number.
inline const char *rankDropScoreUnit(int game) {
  return game == PB_SATFIGHTER ? "points" : "";
}

// ---- when it may play ----
// The same gate as "New me!", "Friend joined!" and "Top earner!"
// (ota_notice_logic.h: paired, not in setup or a menu, nothing else showing
// or waiting, the gap after the last one, never waking the screen in quiet
// hours), and also:
//  - never while the games are open (a game, its menus or a room: they run
//    their own loops, and this would end a run)
//  - one per wake: after one has played the screen must have slept first
struct RankDropGate {
  UpgradeNoticeGate base;
  bool gamesOpen;        // the games menu, a game or a room is running
  bool sleptSinceLast;   // the screen slept since the last one (true at start)
};

inline bool rankDropMayShow(const RankDropGate &g) {
  if (g.gamesOpen || !g.sleptSinceLast) return false;
  return upgradeNoticeMayShow(g.base);
}

// One per wake: noteScreen every loop; shown when one starts
struct RankDropWake {
  bool sleptSinceLast = true;   // the first one doesn't need a sleep first
  bool noteScreen(bool asleep) {
    if (asleep) sleptSinceLast = true;
    return sleptSinceLast;
  }
  void shown() { sleptSinceLast = false; }
};

// ---- what it shows ----
enum : uint8_t { RD_MAIN = 0, RD_COMPACT = 1 };

// One pet passed: the rival, the board and "Game on!". Several: "N pets
// passed you!" with them dashing past.
inline uint8_t rankDropVariant(const RankDropNotice &n) { return n.n > 1 ? RD_COMPACT : RD_MAIN; }

// The rank before the drops (never above #1)
inline int32_t rankDropRankBefore(const RankDropNotice &n) {
  int32_t r = n.rank - n.n;
  return r < 1 ? 1 : r;
}

// The compact notice: how many pets dash past, and the rank shown once k of
// them have (0..runners), ending on the rank now
inline int rankDropRunners(const RankDropNotice &n) { return n.n < RD_RUNNERS_MAX ? (int)n.n : RD_RUNNERS_MAX; }
inline int32_t rankDropRankAfter(const RankDropNotice &n, int k) {
  int m = rankDropRunners(n);
  if (k <= 0) return rankDropRankBefore(n);
  if (k >= m) return n.rank;
  int32_t from = rankDropRankBefore(n);
  return from + (int32_t)(((long)(n.rank - from) * k + m / 2) / m);
}

// The rival's picture: the server doesn't send its kind, so one that isn't
// this pet's (the same rival is always the same animal). kinds: how many
// there are; own: this pet's.
inline int rankDropRivalKind(const char *name, int kinds, int own) {
  if (kinds < 2) return 0;
  uint32_t h = 2166136261u;   // FNV-1a
  for (const char *p = name ? name : ""; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
  int k = (int)(h % (uint32_t)(kinds - 1));
  if (own >= 0 && own < kinds && k >= own) k++;   // skips this pet's own kind
  return k;
}

// The runner after `kind` (the compact notice's other pets): the next one
// round that isn't this pet's
inline int rankDropNextKind(int kind, int kinds, int own) {
  if (kinds < 2) return 0;
  do kind = (kind + 1) % kinds;
  while (kind == own);
  return kind;
}

// ---- the mini leaderboard ----
// The rows it shows after the drop, top to bottom; the rival's row sweeps in
// and the rows under it slide down one place. From the pet's cached `bests`
// ladder (pb_cues_logic.h) only when it is certain: the check-in that brought
// the notice says this pet is #rank, every pet above it is on the ladder with
// no ties (PB_EXACT), and the rival's score is on it. Then the whole top of
// the board is known (up to 3 pets above, so #4 at most) and every row has its
// rank. Otherwise just two rows, the rival (with no rank: it could be higher
// than #rank-1) and this pet. Names are never made up.
#define RD_ROWS_MAX (PB_LADDER_MAX + 1)
struct RdRow {
  int32_t rank;       // after the drop, 0 when not known
  int32_t score;
  const char *name;   // the rung's name or the rival's ("" for this pet)
  bool cut;           // the name was cut short when it was stored ("..." after it)
  bool rival, you;
};

struct RdBoard {
  RdRow row[RD_ROWS_MAX];
  int n = 0;
  int rival = 0;   // its row
  int you = 0;
};

inline RdBoard rankDropBoard(const RankDropNotice &nt, const PbGameBest *g, int32_t yourScore) {
  RdBoard b;
  int ri = -1;
  if (g && g->rank == nt.rank && (g->flags & PB_EXACT) && g->n == nt.rank - 1) {
    for (int k = 0; k < g->n; k++)
      if (g->rung[k].score == nt.score) ri = k;
  }
  if (ri >= 0) {
    // Rung k is #(rank - 1 - k): the board from #1 down
    for (int k = g->n - 1; k >= 0; k--) {
      RdRow &r = b.row[b.n];
      r.rank = nt.rank - 1 - k;
      r.score = g->rung[k].score;
      r.rival = k == ri;
      r.you = false;
      r.name = r.rival && nt.name[0] ? nt.name : g->rung[k].name;
      r.cut = !(r.rival && nt.name[0]) && g->rung[k].cut;
      if (r.rival) b.rival = b.n;
      b.n++;
    }
  } else {
    RdRow &r = b.row[b.n];
    r.rank = 0;
    r.score = nt.score;
    r.name = nt.name;
    r.cut = false;
    r.rival = true;
    r.you = false;
    b.rival = b.n++;
  }
  RdRow &y = b.row[b.n];
  y.rank = nt.rank;
  y.score = yourScore > 0 ? yourScore : 0;
  y.name = "";
  y.cut = false;
  y.rival = false;
  y.you = true;
  b.you = b.n++;
  return b;
}

// A row's rank before the drop: the rival's row isn't there yet; the rows
// under it were one place higher
inline int32_t rankDropRowRankBefore(const RdBoard &b, int i) {
  const RdRow &r = b.row[i];
  if (r.rank <= 0 || i < b.rival) return r.rank;
  return r.rank - 1;
}

// ---- the timeline ----
// Main (n == 1), about 8 s:
//   0-1.9 s   the rival slides in from the right under "<Rival> beat your
//             score!", the game's picture on the left, its new best on the
//             right, "in <Game>" under it
//   1.9-3.9 s the mini leaderboard: this pet's row slides down as the rival's
//             sweeps in, its rank ticks up (a rising chirp, a little shake)
//   3.9-8 s   this pet with its "game on" face (brows, a hop, twinkles, a
//             blinking bolt): "Game on!", "You're #4", then the hints
static const unsigned long RD_MAIN_MS = 8000;
static const unsigned long RD_BOARD_AT = 1900, RD_GAMEON_AT = 3900;
static const unsigned long RD_MOVE_AT = 500, RD_MOVE_MS = 450, RD_TICK_AT = 1000;   // within the board
static const unsigned long RD_HINT_AT = 1000;                                       // within "Game on!"
// Compact (n > 1), about 7 s: "N pets passed you!", up to 3 pets dash past
// this one, the rank bumping with each; "Game on!" at 2.1 s, hints at 2.9 s
static const unsigned long RD_COMPACT_MS = 7000;
static const unsigned long RD_C_RUN_AT = 350, RD_C_RUN_MS = 500, RD_C_DET_AT = 2100, RD_C_HINT_AT = 2900;
// When runner k (of m) starts: 850 ms apart for two, 600 for three, so the
// last is past before "Game on!"
inline unsigned long rankDropRunnerAt(int m, int k) { return RD_C_RUN_AT + (unsigned long)k * (m >= 3 ? 600 : 850); }
// A press ends it after this (a press already down must be let go first)
static const unsigned long RD_PRESS_AFTER = 600;

#endif
