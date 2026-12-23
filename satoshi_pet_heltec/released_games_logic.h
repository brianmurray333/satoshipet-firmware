#ifndef RELEASED_GAMES_LOGIC_H
#define RELEASED_GAMES_LOGIC_H

// Games that ship in the firmware but stay hidden until the server releases
// them, and the one-time "New game!" alert. Kept free of hardware calls so it
// builds on a computer for tests (test/released_games_test.py).
//
// The server sends `releasedGames` in GET /api/device/config: a JSON array of
// game ids, e.g. ["pong","satfighter"]. A missing field (or anything that
// isn't an array or a string) means none released. The pet keeps the last
// list it got in flash, so a released game stays playable offline.

#include <stdint.h>
#include <string.h>

// One bit per game that waits for a release. The order is the menu order.
enum : uint8_t { RG_PONG = 0x01, RG_SATFIGHTER = 0x02 };
#define RG_ALL (RG_PONG | RG_SATFIGHTER)
#define RG_COUNT 2

// The server's id for each bit, in bit order
static const char *const RG_IDS[RG_COUNT] = {"pong", "satfighter"};

// The bit for one id: ignores case and spaces around it; 0 for an id this
// firmware doesn't have (a game for a newer firmware)
inline uint8_t releasedBitForId(const char *id, size_t len) {
  if (!id) return 0;
  while (len > 0 && (*id == ' ' || *id == '\t' || *id == '"')) { id++; len--; }
  while (len > 0 && (id[len - 1] == ' ' || id[len - 1] == '\t' || id[len - 1] == '"')) len--;
  for (int b = 0; b < RG_COUNT; b++) {
    const char *want = RG_IDS[b];
    if (strlen(want) != len) continue;
    bool same = true;
    for (size_t i = 0; i < len && same; i++) {
      char c = id[i];
      if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
      same = c == want[i];
    }
    if (same) return (uint8_t)(1u << b);
  }
  return 0;
}
inline uint8_t releasedBitForId(const char *id) { return id ? releasedBitForId(id, strlen(id)) : 0; }

// A list of ids (the JSON array's strings); null entries are skipped
inline uint8_t releasedMaskFromIds(const char *const *ids, int n) {
  uint8_t m = 0;
  for (int i = 0; ids && i < n; i++) m |= releasedBitForId(ids[i]);
  return m;
}

// Tolerance for a server that sends one string instead of an array:
// "pong", "pong,satfighter" or "pong satfighter"
inline uint8_t releasedMaskFromText(const char *s) {
  uint8_t m = 0;
  if (!s) return 0;
  while (*s) {
    while (*s == ',' || *s == ' ' || *s == ';') s++;
    const char *a = s;
    while (*s && *s != ',' && *s != ' ' && *s != ';') s++;
    if (s > a) m |= releasedBitForId(a, (size_t)(s - a));
  }
  return m;
}

// Released games not announced yet on this pet
inline uint8_t gamesToAnnounce(uint8_t released, uint8_t announced) {
  return (uint8_t)(released & ~announced & RG_ALL);
}

// The one to announce next (the lowest bit), 0 for none. One at a time: two
// games released together get one alert each, on separate wakes.
inline uint8_t nextGameToAnnounce(uint8_t released, uint8_t announced) {
  uint8_t p = gamesToAnnounce(released, announced);
  return (uint8_t)(p & (uint8_t)(-(int8_t)p));
}

// When "New game!" may show. It never interrupts: not over setup, a menu, a
// game (they run their own loops) or another alert, and it never wakes the
// screen itself: it waits until someone wakes the pet, and not in quiet
// hours (it waits for the morning). One per wake: after one has shown the
// screen must have slept before the next.
struct NewGameAlertGate {
  bool paired;          // a pet with an owner (not pairing or the egg)
  bool setupOrIntro;    // first-time intro or setup still running
  bool inMenu;          // a menu is open
  bool otherAlert;      // a job, summary, payment, shop item or "New me!" showing or waiting
  bool screenBusy;      // a press, a warning, low battery or another notice on screen
  bool gapOver;         // the short pause after the last announcement has passed
  bool screenAsleep;    // display off or dimmed
  bool quietHours;
  bool clockSet;        // the pet knows the time (before then quiet hours can't be told)
  bool sleptSinceLast;  // the screen slept since the last "New game!" (true at start)
};

inline bool newGameAlertMayShow(const NewGameAlertGate &g) {
  if (!g.paired || g.setupOrIntro || g.inMenu) return false;
  if (g.otherAlert || g.screenBusy || !g.gapOver) return false;
  if (g.screenAsleep || !g.sleptSinceLast) return false;
  if (g.quietHours || !g.clockSet) return false;
  return true;
}

#endif
