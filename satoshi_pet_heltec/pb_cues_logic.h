#ifndef PB_CUES_LOGIC_H
#define PB_CUES_LOGIC_H

// "Close to your best" cues (0.1.31): the rules, kept free of hardware calls
// so they build on a computer for tests (test/pb_cues_test.py). The drawing,
// sound, flash storage and the game hooks are in pb_cues.cpp.
//
// The server sends `bests` (ganamos lib/game-bests.ts):
//   GET /api/device/config:      bests: { <game>: { pb, rank, ladder }, ... }
//   POST /api/device/game-score: bests: { pb, rank, ladder }   (the game just played)
// pb: this pet's best (null: none yet); rank: its place among pets (null
// without a best); ladder: up to 3 pets above the best, closest first, one per
// distinct score, then the 5th place score (the top-5 cutoff) if the pet is
// below it: [ { score, name }, ... ]. Names come uncut.
//
// Kept small: one entry per game this firmware has, integer scores, names cut
// to PB_NAME_BYTES - 1 bytes (whole UTF-8 characters; `cut` remembers it, so
// the screen adds "..."). The pet's best is always the higher of its own
// (raised the moment a game ends) and the server's (a check-in sent between a
// game's end and its score can still have the old one).
//
// Cues only on a pet that has a best in that game, and never in Easy (it
// stays off the leaderboard; Pickleball has no levels).
//
// 0.1.34: each game's entry also has `top`: { score, name } (the game's #1
// pet on the best-per-pet leaderboard), null when nobody has a score, left
// out when the server didn't look it up (older servers, unreleased games, a
// failed lookup: the pet keeps the one it had). It drives the pre-game
// "Beat <name>" card (pbTargetFor below), never shown in Easy.

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>

#define PB_GAME_COUNT 5     // PetGame (economy.h): flappy, pickleball, satcatcher, pong, satfighter
#define PB_LADDER_MAX 4     // 3 steps + the top-5 cutoff
#define PB_NAME_BYTES 14    // 13 bytes of name + NUL: more than fits beside "1234 to pass "
#define PB_PICKLEBALL 1     // GAME_PICKLEBALL
#define PB_SATFIGHTER 4     // GAME_SATFIGHTER

// The server's id for each game, in PetGame order
static const char *const PB_GAME_IDS[PB_GAME_COUNT] = {"flappy", "pickleball", "satcatcher", "pong", "satfighter"};

struct PbRung {
  int32_t score;
  char name[PB_NAME_BYTES];
  uint8_t cut;    // the name was longer than name[] holds
  uint8_t pad;
};

enum : uint8_t {
  PB_EXACT = 0x01,    // every pet above the server's best is on the ladder, no ties: rung k is #(rank-1-k)
  PB_CUTOFF = 0x02,   // the last rung is the 5th place score (passing it = top 5)
};

struct PbGameBest {
  int32_t pb;         // the best known, 0 for none (a 0 is never a best)
  int16_t rank;       // the server's place for its best, 0 unknown
  uint8_t n;          // rungs on the ladder
  uint8_t flags;      // PB_EXACT, PB_CUTOFF
  PbRung rung[PB_LADDER_MAX];
  PbRung top;         // the game's #1 (0.1.34); score 0: none known
};

// Version 2 (0.1.34) added `top`; version 1 is read and kept (pbLoadStore)
#define PB_STORE_VERSION 2
struct PbBests {
  uint8_t version;
  uint8_t pad[3];
  PbGameBest g[PB_GAME_COUNT];
};

// The version 1 layout (0.1.31 - 0.1.33), to carry its bests over
struct PbGameBestV1 {
  int32_t pb;
  int16_t rank;
  uint8_t n;
  uint8_t flags;
  PbRung rung[PB_LADDER_MAX];
};
struct PbBestsV1 {
  uint8_t version;
  uint8_t pad[3];
  PbGameBestV1 g[PB_GAME_COUNT];
};

inline void pbClear(PbBests &b) {
  memset(&b, 0, sizeof(b));
  b.version = PB_STORE_VERSION;
}

// What flash held (len bytes) into b: the current version as it is, version 1
// with no tops yet. False (b cleared) for anything else.
inline bool pbLoadStore(const void *data, size_t len, PbBests &b) {
  pbClear(b);
  if (!data || len < 1) return false;
  uint8_t v = *(const uint8_t *)data;
  if (v == PB_STORE_VERSION && len == sizeof(PbBests)) {
    memcpy(&b, data, sizeof(b));
  } else if (v == 1 && len == sizeof(PbBestsV1)) {
    PbBestsV1 old;
    memcpy(&old, data, sizeof(old));
    for (int g = 0; g < PB_GAME_COUNT; g++) {
      b.g[g].pb = old.g[g].pb;
      b.g[g].rank = old.g[g].rank;
      b.g[g].n = old.g[g].n;
      b.g[g].flags = old.g[g].flags;
      memcpy(b.g[g].rung, old.g[g].rung, sizeof(b.g[g].rung));
    }
  } else {
    return false;
  }
  b.version = PB_STORE_VERSION;
  // Names were stored with their NUL; make sure of it
  for (auto &g : b.g) {
    if (g.n > PB_LADDER_MAX) g.n = PB_LADDER_MAX;
    for (auto &r : g.rung) r.name[PB_NAME_BYTES - 1] = 0;
    g.top.name[PB_NAME_BYTES - 1] = 0;
  }
  return true;
}

// The game (PetGame) for a server id, -1 for one this firmware doesn't have
inline int pbGameForId(const char *id, size_t len) {
  for (int g = 0; g < PB_GAME_COUNT; g++)
    if (strlen(PB_GAME_IDS[g]) == len && memcmp(PB_GAME_IDS[g], id, len) == 0) return g;
  return -1;
}

// ---------------------------------------------------------------------------
// Names: cut to fit in `cap` bytes (with the NUL) at a character boundary.
// Returns whether anything was cut off.
// ---------------------------------------------------------------------------
inline bool pbCopyName(char *dst, size_t cap, const char *src, size_t len) {
  if (cap == 0) return len > 0;
  // Leading spaces off
  while (len > 0 && (*src == ' ' || *src == '\t')) { src++; len--; }
  size_t n = len < cap - 1 ? len : cap - 1;
  bool cut = n < len;
  if (cut) {
    // Back to the first byte of the character that didn't fit whole
    while (n > 0 && ((uint8_t)src[n] & 0xC0) == 0x80) n--;
  }
  memcpy(dst, src, n);
  dst[n] = 0;
  // Trailing spaces off (a cut can end on one)
  while (n > 0 && (dst[n - 1] == ' ' || dst[n - 1] == '\t')) dst[--n] = 0;
  return cut;
}

// `text` cut by its width so it fits in maxW px, with "..." on the end
// (whole UTF-8 characters, spaces before the dots trimmed); as it is if it
// fits. widthOf(const char *) gives a string's width in px. The leaderboard's
// rows (0.1.30) and the announcer line share it (uiFitWithDots).
template <typename WidthOf>
inline void pbFitWithDots(char *text, int maxW, WidthOf widthOf) {
  if (widthOf(text) <= maxW) return;
  size_t len = strlen(text);
  char buf[96];
  while (len > 0) {
    size_t i = len - 1;
    while (i > 0 && ((uint8_t)text[i] & 0xC0) == 0x80) i--;   // back to the character's first byte
    len = i;
    size_t t = len;
    while (t > 0 && (text[t - 1] == ' ' || text[t - 1] == '\t')) t--;
    size_t keep = t < sizeof(buf) - 4 ? t : sizeof(buf) - 4;
    memcpy(buf, text, keep);
    memcpy(buf + keep, "...", 4);
    if (widthOf(buf) <= maxW) {
      memcpy(text, buf, keep + 4);
      return;
    }
  }
  text[0] = 0;
  if (widthOf("...") <= maxW) memcpy(text, "...", 4);
}

// ---------------------------------------------------------------------------
// Merging the server's answer
// ---------------------------------------------------------------------------

// One game's entry as the server sent it (names already cut)
enum : uint8_t { PB_TOP_MISSING = 0, PB_TOP_NULL = 1, PB_TOP_SET = 2 };
struct PbServerBest {
  int32_t pb;         // 0: null
  int32_t rank;       // 0: null
  uint8_t n;
  PbRung rung[PB_LADDER_MAX];
  uint8_t topState;   // PB_TOP_*: left out (keep the last), null (clear) or sent
  PbRung top;
};

// The ladder's flags for a best at `rank` with n rungs
inline uint8_t pbLadderFlags(int32_t rank, uint8_t n) {
  uint8_t f = 0;
  // Exactly rank-1 pets above and one rung per distinct score: no ties, every
  // pet above is listed (at most 3, so rank <= 4)
  if (rank >= 2 && n == rank - 1 && n <= 3) f |= PB_EXACT;
  // 3 steps, then the cutoff appended: the 4th is always the 5th place score
  if (n == PB_LADDER_MAX) f |= PB_CUTOFF;
  return f;
}

// The server's entry for a game replaces the ladder and rank; the best is
// the higher of the two
inline void pbMergeServer(PbGameBest &g, const PbServerBest &s) {
  int32_t pb = s.pb > g.pb ? s.pb : g.pb;
  PbRung top = g.top;
  if (s.topState == PB_TOP_SET && s.top.score > 0) top = s.top;
  else if (s.topState != PB_TOP_MISSING) memset(&top, 0, sizeof(top));
  memset(&g, 0, sizeof(g));
  g.top = top;
  g.pb = pb > 0 ? pb : 0;
  g.rank = (int16_t)(s.rank > 0 && s.rank < 32767 ? s.rank : 0);
  // Rungs in score order, above 0, at most PB_LADDER_MAX (the server sends
  // them so; kept safe if it didn't)
  for (uint8_t i = 0; i < s.n && i < PB_LADDER_MAX; i++) {
    const PbRung &r = s.rung[i];
    if (r.score <= 0) continue;
    if (g.n > 0 && r.score <= g.rung[g.n - 1].score) continue;
    g.rung[g.n++] = r;
  }
  g.flags = s.pb > 0 ? pbLadderFlags(g.rank, g.n) : 0;
}

// A game just ended: a higher score is the new best at once, before the
// server answers (or with no network at all). Returns whether it changed.
inline bool pbNoteScore(PbGameBest &g, int32_t score) {
  if (score <= g.pb) return false;
  g.pb = score;
  return true;
}

// ---------------------------------------------------------------------------
// Parsing `bests` (JSON text). Unknown keys and games are skipped; a value of
// the wrong type counts as missing. Returns false for text that isn't a JSON
// object (the cache is then left as it was).
// ---------------------------------------------------------------------------
struct PbJson {
  const char *p, *end;
  bool bad;
};

inline void pbjWs(PbJson &j) {
  while (j.p < j.end && (*j.p == ' ' || *j.p == '\t' || *j.p == '\n' || *j.p == '\r')) j.p++;
}
inline bool pbjEat(PbJson &j, char c) {
  pbjWs(j);
  if (j.p < j.end && *j.p == c) { j.p++; return true; }
  return false;
}
inline int pbjHex(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}
// A string into out (cap bytes with the NUL; nullptr: skipped); *len gets
// its full decoded length in bytes
inline bool pbjString(PbJson &j, char *out, size_t cap, size_t *len) {
  pbjWs(j);
  if (j.p >= j.end || *j.p != '"') { j.bad = true; return false; }
  j.p++;
  size_t n = 0;
  auto put = [&](uint8_t c) { if (out && n + 1 < cap) out[n] = (char)c; n++; };
  while (j.p < j.end && *j.p != '"') {
    char c = *j.p++;
    if (c != '\\') { put((uint8_t)c); continue; }
    if (j.p >= j.end) break;
    char e = *j.p++;
    switch (e) {
      case 'b': put('\b'); break;
      case 'f': put('\f'); break;
      case 'n': put('\n'); break;
      case 'r': put('\r'); break;
      case 't': put('\t'); break;
      case 'u': {
        uint32_t cp = 0;
        for (int k = 0; k < 4; k++) {
          int h = j.p < j.end ? pbjHex(*j.p++) : -1;
          if (h < 0) { j.bad = true; return false; }
          cp = cp * 16 + (uint32_t)h;
        }
        // A surrogate pair: one character
        if (cp >= 0xD800 && cp < 0xDC00 && j.end - j.p >= 6 && j.p[0] == '\\' && j.p[1] == 'u') {
          uint32_t lo = 0;
          bool ok = true;
          for (int k = 0; k < 4; k++) {
            int h = pbjHex(j.p[2 + k]);
            if (h < 0) ok = false;
            lo = lo * 16 + (uint32_t)(h < 0 ? 0 : h);
          }
          if (ok && lo >= 0xDC00 && lo < 0xE000) {
            j.p += 6;
            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
          }
        }
        if (cp >= 0xD800 && cp < 0xE000) cp = '?';
        if (cp < 0x80) put((uint8_t)cp);
        else if (cp < 0x800) { put(0xC0 | (cp >> 6)); put(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { put(0xE0 | (cp >> 12)); put(0x80 | ((cp >> 6) & 0x3F)); put(0x80 | (cp & 0x3F)); }
        else { put(0xF0 | (cp >> 18)); put(0x80 | ((cp >> 12) & 0x3F)); put(0x80 | ((cp >> 6) & 0x3F)); put(0x80 | (cp & 0x3F)); }
        break;
      }
      default: put((uint8_t)e); break;   // \" \\ \/
    }
  }
  if (j.p >= j.end) { j.bad = true; return false; }
  j.p++;   // the closing quote
  if (out && cap) out[n < cap ? n : cap - 1] = 0;
  if (len) *len = n;
  return true;
}
// A number, truncated to an integer (a fraction or exponent is read and dropped)
inline bool pbjNumber(PbJson &j, int32_t &v) {
  pbjWs(j);
  bool neg = false;
  if (j.p < j.end && *j.p == '-') { neg = true; j.p++; }
  if (j.p >= j.end || *j.p < '0' || *j.p > '9') { j.bad = true; return false; }
  int64_t x = 0;
  while (j.p < j.end && *j.p >= '0' && *j.p <= '9') {
    if (x < 1000000000000LL) x = x * 10 + (*j.p - '0');
    j.p++;
  }
  if (j.p < j.end && *j.p == '.') { j.p++; while (j.p < j.end && *j.p >= '0' && *j.p <= '9') j.p++; }
  if (j.p < j.end && (*j.p == 'e' || *j.p == 'E')) {
    // 1e3: rare from a server; read as its integer part only when it's small
    j.p++;
    if (j.p < j.end && (*j.p == '+' || *j.p == '-')) j.p++;
    while (j.p < j.end && *j.p >= '0' && *j.p <= '9') j.p++;
  }
  if (x > 2000000000LL) x = 2000000000LL;
  v = (int32_t)(neg ? -x : x);
  return true;
}
inline bool pbjLiteral(PbJson &j, const char *word) {
  pbjWs(j);
  size_t n = strlen(word);
  if ((size_t)(j.end - j.p) >= n && memcmp(j.p, word, n) == 0) { j.p += n; return true; }
  return false;
}
// Skips any value (nesting kept shallow: the device's answer is small)
inline void pbjSkip(PbJson &j, int depth = 0) {
  pbjWs(j);
  if (j.p >= j.end || depth > 8) { j.bad = true; return; }
  char c = *j.p;
  if (c == '"') { pbjString(j, nullptr, 0, nullptr); return; }
  if (c == '{' || c == '[') {
    char close = c == '{' ? '}' : ']';
    j.p++;
    if (pbjEat(j, close)) return;
    while (!j.bad) {
      if (c == '{') {
        pbjString(j, nullptr, 0, nullptr);
        if (!pbjEat(j, ':')) { j.bad = true; return; }
      }
      pbjSkip(j, depth + 1);
      if (pbjEat(j, ',')) continue;
      if (pbjEat(j, close)) return;
      j.bad = true;
    }
    return;
  }
  if (c == '-' || (c >= '0' && c <= '9')) { int32_t v; pbjNumber(j, v); return; }
  if (pbjLiteral(j, "true") || pbjLiteral(j, "false") || pbjLiteral(j, "null")) return;
  j.bad = true;
}
// A number or null (0); anything else skipped as 0
inline int32_t pbjIntOrNull(PbJson &j) {
  pbjWs(j);
  if (j.p < j.end && (*j.p == '-' || (*j.p >= '0' && *j.p <= '9'))) {
    int32_t v = 0;
    pbjNumber(j, v);
    return v > 0 ? v : 0;
  }
  pbjSkip(j);
  return 0;
}

// One rung: { "score": 18, "name": "Player A" }
inline bool pbjRung(PbJson &j, PbRung &r) {
  memset(&r, 0, sizeof(r));
  bool haveScore = false;
  if (!pbjEat(j, '{')) { pbjSkip(j); return false; }
  if (pbjEat(j, '}')) return false;
  while (!j.bad) {
    char key[8];
    size_t klen = 0;
    if (!pbjString(j, key, sizeof(key), &klen) || !pbjEat(j, ':')) { j.bad = true; return false; }
    if (klen == 5 && !memcmp(key, "score", 5)) {
      pbjWs(j);
      if (j.p < j.end && (*j.p == '-' || (*j.p >= '0' && *j.p <= '9'))) haveScore = pbjNumber(j, r.score);
      else pbjSkip(j);
    } else if (klen == 4 && !memcmp(key, "name", 4)) {
      pbjWs(j);
      if (j.p < j.end && *j.p == '"') {
        char full[64];
        size_t n = 0;
        pbjString(j, full, sizeof(full), &n);
        size_t have = n < sizeof(full) - 1 ? n : sizeof(full) - 1;
        r.cut = pbCopyName(r.name, sizeof(r.name), full, have) || n > have;
      } else {
        pbjSkip(j);
      }
    } else {
      pbjSkip(j);
    }
    if (pbjEat(j, ',')) continue;
    if (pbjEat(j, '}')) break;
    j.bad = true;
  }
  if (!r.name[0]) strcpy(r.name, "a pet");   // the server always names them; just in case
  return haveScore && !j.bad;
}

// One game's entry: { "pb": 12, "rank": 4, "ladder": [ ... ], "top": { ... } | null }
inline bool pbjGame(PbJson &j, PbServerBest &s) {
  memset(&s, 0, sizeof(s));
  if (!pbjEat(j, '{')) { pbjSkip(j); return false; }
  if (pbjEat(j, '}')) return true;
  while (!j.bad) {
    char key[8];
    size_t klen = 0;
    if (!pbjString(j, key, sizeof(key), &klen) || !pbjEat(j, ':')) { j.bad = true; return false; }
    if (klen == 2 && !memcmp(key, "pb", 2)) {
      s.pb = pbjIntOrNull(j);
    } else if (klen == 4 && !memcmp(key, "rank", 4)) {
      s.rank = pbjIntOrNull(j);
    } else if (klen == 3 && !memcmp(key, "top", 3)) {
      pbjWs(j);
      if (j.p < j.end && *j.p == '{') {
        PbRung r;
        bool ok = pbjRung(j, r);
        if (j.bad) return false;
        if (ok && r.score > 0) { s.top = r; s.topState = PB_TOP_SET; }
        else s.topState = PB_TOP_NULL;   // no score: nobody to beat
      } else if (pbjLiteral(j, "null")) {
        s.topState = PB_TOP_NULL;
      } else {
        pbjSkip(j);   // the wrong type: as if left out
      }
    } else if (klen == 6 && !memcmp(key, "ladder", 6)) {
      if (pbjEat(j, '[')) {
        if (!pbjEat(j, ']')) {
          while (!j.bad) {
            PbRung r;
            if (pbjRung(j, r) && s.n < PB_LADDER_MAX) s.rung[s.n++] = r;
            if (pbjEat(j, ',')) continue;
            if (pbjEat(j, ']')) break;
            j.bad = true;
          }
        }
      } else {
        pbjSkip(j);
      }
    } else {
      pbjSkip(j);
    }
    if (pbjEat(j, ',')) continue;
    if (pbjEat(j, '}')) break;
    j.bad = true;
  }
  return !j.bad;
}

// The check-in's `bests`: every game. A game it leaves out has no scores on
// the server: its ladder and top are emptied, the pet's own best is kept. Returns
// false (nothing changed) for text that isn't a whole object.
inline bool pbParseAllBests(const char *json, size_t len, PbBests &b) {
  PbJson j = {json, json + len, false};
  PbServerBest got[PB_GAME_COUNT];
  bool seen[PB_GAME_COUNT] = {false};
  memset(got, 0, sizeof(got));
  if (!pbjEat(j, '{')) return false;
  if (!pbjEat(j, '}')) {
    while (!j.bad) {
      char id[16];
      size_t n = 0;
      if (!pbjString(j, id, sizeof(id), &n) || !pbjEat(j, ':')) return false;
      int g = n < sizeof(id) ? pbGameForId(id, n) : -1;
      if (g >= 0) {
        PbServerBest s;
        if (pbjGame(j, s)) { got[g] = s; seen[g] = true; }
      } else {
        pbjSkip(j);
      }
      if (pbjEat(j, ',')) continue;
      if (pbjEat(j, '}')) break;
      return false;
    }
  }
  if (j.bad) return false;
  for (int g = 0; g < PB_GAME_COUNT; g++) {
    if (!seen[g]) got[g].topState = PB_TOP_NULL;   // unseen: all zero, nobody on top
    pbMergeServer(b.g[g], got[g]);
  }
  return true;
}

// The score POST's `bests`: one game's entry
inline bool pbParseGameBest(const char *json, size_t len, uint8_t game, PbBests &b) {
  if (game >= PB_GAME_COUNT) return false;
  PbJson j = {json, json + len, false};
  PbServerBest s;
  if (!pbjGame(j, s) || j.bad) return false;
  pbMergeServer(b.g[game], s);
  return true;
}

// ---------------------------------------------------------------------------
// During play
// ---------------------------------------------------------------------------

// Whether a run gets cues at all: a best to chase, and not Easy (practice:
// off the leaderboard; Pickleball has no levels, so a level left at Easy by
// another game doesn't count)
inline bool pbCuesAllowed(uint8_t game, uint8_t difficulty, int32_t pb) {
  if (game >= PB_GAME_COUNT || pb <= 0) return false;
  if (difficulty == 0 && game != PB_PICKLEBALL) return false;
  return true;
}

// "Close": within max(minGap, pct% of the best) below it. Most games score 1
// (or 3) at a time, so 3 or 20%. Sat Fighter scores 100-300 a hit and
// 300-1000 at once for a round or the match (a match is about 100-4000), so
// "3 points" means nothing there: 200 (one or two hits) or 15%.
struct PbTune { int32_t minGap; uint8_t pct; };
inline PbTune pbTune(uint8_t game) {
  if (game == PB_SATFIGHTER) return {200, 15};
  return {3, 20};
}
inline int32_t pbCloseGap(uint8_t game, int32_t pb) {
  PbTune t = pbTune(game);
  int32_t p = (int32_t)((int64_t)pb * t.pct / 100);
  return p > t.minGap ? p : t.minGap;
}

enum : uint8_t { PB_CUE_NONE = 0, PB_CUE_CLOSE = 1, PB_CUE_BROKEN = 2 };
// What the live score earns: twinkles when close, the crown once past the best
inline uint8_t pbCueFor(uint8_t game, int32_t pb, int32_t score) {
  if (pb <= 0 || score <= 0) return PB_CUE_NONE;
  if (score > pb) return PB_CUE_BROKEN;
  return pb - score <= pbCloseGap(game, pb) ? PB_CUE_CLOSE : PB_CUE_NONE;
}

// The next pet to pass with `score`: the first rung at or above it (a tie
// isn't a pass), -1 when every rung is passed
inline int pbNextRung(const PbGameBest &g, int32_t score) {
  for (int k = 0; k < g.n; k++)
    if (g.rung[k].score >= score) return k;
  return -1;
}

// ---------------------------------------------------------------------------
// The announcer line (at pauses: ready, round and game-over cards)
// ---------------------------------------------------------------------------
enum : uint8_t {
  PB_LINE_NONE = 0,
  PB_LINE_BEST_IS,    // "Your best: 24"          (before the first point)
  PB_LINE_TO_BEST,    // "3 to your best!"        (n more makes a new best)
  PB_LINE_ONE_MORE,   // "1 more = new best!"
  PB_LINE_NEW_BEST,   // "NEW BEST!"              (the first pause after it broke)
  PB_LINE_TO_PASS,    // "120 to pass Player A"   (then the next pet up)
  PB_LINE_RANK_AWAY,  // "#3 is 1 away"           (its place is certain)
  PB_LINE_TOP5_AWAY,  // "Top 5 is 4 away"        (the 5th place score)
  PB_LINE_TOP,        // "You're #1!"             (passed everyone)
  PB_LINE_TOP5,       // "In the top 5!"          (passed the 5th place score)
  PB_LINE_PASSED,     // "Passed Player C!"       (passed every pet it knows of)
};

struct PbLine {
  uint8_t kind;
  int32_t n;      // points needed (strictly more: a tie isn't enough)
  int16_t rank;   // PB_LINE_RANK_AWAY
  int8_t rung;    // PB_LINE_TO_PASS: which rung's name
};

// pb: the best when the run began; newBestShown: "NEW BEST!" already showed
// at an earlier pause of this run
inline PbLine pbLineFor(const PbGameBest &g, int32_t pb, int32_t score, bool newBestShown) {
  PbLine l = {PB_LINE_NONE, 0, 0, -1};
  if (pb <= 0) return l;
  if (score <= 0) {
    l.kind = PB_LINE_BEST_IS;
    l.n = pb;
    return l;
  }
  if (score <= pb) {
    l.n = pb + 1 - score;
    l.kind = l.n == 1 ? PB_LINE_ONE_MORE : PB_LINE_TO_BEST;
    return l;
  }
  if (!newBestShown) {
    l.kind = PB_LINE_NEW_BEST;
    return l;
  }
  int k = pbNextRung(g, score);
  if (k < 0) {
    // Everyone listed is passed: #1 only when the ladder was the whole board;
    // past the 5th place score, the top 5; else the last pet it knows of
    if (g.flags & PB_EXACT) l.kind = PB_LINE_TOP;
    else if (g.flags & PB_CUTOFF) l.kind = PB_LINE_TOP5;
    else if (g.n > 0) { l.kind = PB_LINE_PASSED; l.rung = (int8_t)(g.n - 1); }
    else l.kind = PB_LINE_NEW_BEST;
    return l;
  }
  l.n = g.rung[k].score + 1 - score;
  if (g.flags & PB_EXACT) {
    l.kind = PB_LINE_RANK_AWAY;
    l.rank = (int16_t)(g.rank - 1 - k);
  } else if ((g.flags & PB_CUTOFF) && k == g.n - 1) {
    l.kind = PB_LINE_TOP5_AWAY;
  } else {
    l.kind = PB_LINE_TO_PASS;
    l.rung = (int8_t)k;
  }
  return l;
}

// The words, with `name` for PB_LINE_TO_PASS / PB_LINE_PASSED (already cut to fit). Returns
// the length written.
inline int pbFormatLine(const PbLine &l, const char *name, char *out, size_t cap) {
  if (!cap) return 0;
  out[0] = 0;
  long n = (long)l.n;
  switch (l.kind) {
    case PB_LINE_BEST_IS: return snprintf(out, cap, "Your best: %ld", n);
    case PB_LINE_TO_BEST: return snprintf(out, cap, "%ld to your best!", n);
    case PB_LINE_ONE_MORE: return snprintf(out, cap, "1 more = new best!");
    case PB_LINE_NEW_BEST: return snprintf(out, cap, "NEW BEST!");
    case PB_LINE_TO_PASS: return snprintf(out, cap, "%ld to pass %s", n, name ? name : "");
    case PB_LINE_RANK_AWAY: return snprintf(out, cap, "#%d is %ld away", (int)l.rank, n);
    case PB_LINE_TOP5_AWAY: return snprintf(out, cap, "Top 5 is %ld away", n);
    case PB_LINE_TOP: return snprintf(out, cap, "You're #1!");
    case PB_LINE_TOP5: return snprintf(out, cap, "In the top 5!");
    case PB_LINE_PASSED: return snprintf(out, cap, "Passed %s!", name ? name : "");
    default: return 0;
  }
}

// The whole line in maxW px: the name (with "..." if it was cut when stored)
// is cut by width to leave room for the rest. widthOf as pbFitWithDots.
template <typename WidthOf>
inline void pbLineText(const PbGameBest &g, const PbLine &l, int maxW, WidthOf widthOf, char *out, size_t cap) {
  bool named = l.kind == PB_LINE_TO_PASS || l.kind == PB_LINE_PASSED;
  if (!named || l.rung < 0 || l.rung >= g.n) {
    pbFormatLine(l, "a pet", out, cap);
    return;
  }
  const PbRung &r = g.rung[l.rung];
  char rest[24];
  pbFormatLine(l, "", rest, sizeof(rest));   // "120 to pass " / "Passed !"
  char name[PB_NAME_BYTES + 4];
  snprintf(name, sizeof(name), "%s%s", r.name, r.cut ? "..." : "");
  pbFitWithDots(name, maxW - widthOf(rest), widthOf);
  pbFormatLine(l, name, out, cap);
}

// ---------------------------------------------------------------------------
// The pre-game target card (0.1.34): "Beat <name>", the #1 score big, the
// pet's own best below. Pickleball and Flappy show it as their ready screen;
// Sat Catcher, Pong and Sat Fighter for about 1.4 s (a press skips it) before
// their tips, whose last line then reads "Best N · Top M".
// ---------------------------------------------------------------------------

// v with a comma every three digits ("2,550"); returns the length written
inline int pbFormatThousands(int32_t v, char *out, size_t cap) {
  if (!cap) return 0;
  char digits[16];
  bool neg = v < 0;
  uint32_t u = neg ? (uint32_t)(-(int64_t)v) : (uint32_t)v;
  int n = 0;
  do { digits[n++] = (char)('0' + u % 10); u /= 10; } while (u && n < 15);
  size_t k = 0;
  auto put = [&](char c) { if (k + 1 < cap) out[k] = c; k++; };
  if (neg) put('-');
  for (int i = n - 1; i >= 0; i--) {
    put(digits[i]);
    if (i > 0 && i % 3 == 0) put(',');
  }
  out[k < cap ? k : cap - 1] = 0;
  return (int)k;
}

enum : uint8_t {
  PB_TARGET_NONE = 0,   // no card: today's screens (no top known, offline with none stored, Easy)
  PB_TARGET_CHASE,      // "Beat Chewy" / 2,550 / "Your best: 18 · #12"
  PB_TARGET_ME,         // "You're #1!" / my best / "Beat your own best"
  PB_TARGET_FIRST,      // "Beat Chewy" / 2,550 / "Set your first score!"
};

// Which card a run gets. Never in Easy (off the leaderboard; Pickleball has
// no levels). #1: the server ranks the pet first, or its best (maybe raised
// since, offline) reaches the top score.
inline uint8_t pbTargetFor(uint8_t game, uint8_t difficulty, const PbGameBest &g) {
  if (game >= PB_GAME_COUNT || g.top.score <= 0) return PB_TARGET_NONE;
  if (difficulty == 0 && game != PB_PICKLEBALL) return PB_TARGET_NONE;
  if (g.pb <= 0) return PB_TARGET_FIRST;
  if (g.rank == 1 || g.pb >= g.top.score) return PB_TARGET_ME;
  return PB_TARGET_CHASE;
}

// The card's words. heading: "Beat <name>" (the name cut by width so the
// heading fits headW px, the crown beside it) or "You're #1!"; big: the score
// to beat; sub: the line under it. widthOf as pbFitWithDots (Arial 10).
#define PB_MIDDOT "\xC2\xB7"   // · in UTF-8 (the display maps it to the font's 0xB7)
struct PbTargetText {
  char heading[48];
  char big[16];
  char sub[40];
};
template <typename WidthOf>
inline void pbTargetText(uint8_t state, const PbGameBest &g, int headW, WidthOf widthOf, PbTargetText &t) {
  memset(&t, 0, sizeof(t));
  if (state == PB_TARGET_NONE) return;
  char num[16];
  if (state == PB_TARGET_ME) {
    snprintf(t.heading, sizeof(t.heading), "You're #1!");
    pbFormatThousands(g.pb > g.top.score ? g.pb : g.top.score, t.big, sizeof(t.big));
    snprintf(t.sub, sizeof(t.sub), "Beat your own best");
    return;
  }
  char name[PB_NAME_BYTES + 4];
  snprintf(name, sizeof(name), "%s%s", g.top.name, g.top.cut ? "..." : "");
  pbFitWithDots(name, headW - widthOf("Beat "), widthOf);
  snprintf(t.heading, sizeof(t.heading), "Beat %s", name);
  pbFormatThousands(g.top.score, t.big, sizeof(t.big));
  if (state == PB_TARGET_FIRST) {
    snprintf(t.sub, sizeof(t.sub), "Set your first score!");
    return;
  }
  pbFormatThousands(g.pb, num, sizeof(num));
  if (g.rank > 0) snprintf(t.sub, sizeof(t.sub), "Your best: %s " PB_MIDDOT " #%d", num, (int)g.rank);
  else snprintf(t.sub, sizeof(t.sub), "Your best: %s", num);
}

// The tips screen's last line for a run with a card: "Best 9 · Top 41", or
// "Top 41" before a first score. "" for none (the screen keeps its old line).
inline void pbTargetTipsLine(uint8_t state, const PbGameBest &g, char *out, size_t cap) {
  if (!cap) return;
  out[0] = 0;
  if (state == PB_TARGET_NONE) return;
  char best[16], top[16];
  pbFormatThousands(g.top.score, top, sizeof(top));
  if (g.pb <= 0) { snprintf(out, cap, "Top %s", top); return; }
  pbFormatThousands(g.pb, best, sizeof(best));
  snprintf(out, cap, "Best %s " PB_MIDDOT " Top %s", best, top);
}

// The timed card (Sat Catcher, Pong, Sat Fighter): shown for showMs, a fresh
// press skips it (one held from the menu doesn't: it must be let go first;
// and not in the first minMs, so the press that started the game can't).
struct PbCardTimer {
  bool armed;
};
inline void pbCardStart(PbCardTimer &c, bool downNow) { c.armed = !downNow; }
// t: ms since the card went up. True when it's done.
inline bool pbCardDone(PbCardTimer &c, unsigned long t, bool down, unsigned long showMs = 1400, unsigned long minMs = 200) {
  if (t >= showMs) return true;
  if (!down) { c.armed = true; return false; }
  return c.armed && t >= minMs;
}

#endif
