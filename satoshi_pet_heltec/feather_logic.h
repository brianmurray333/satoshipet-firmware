#ifndef FEATHER_LOGIC_H
#define FEATHER_LOGIC_H

// "Feather in your cap" (0.1.29), kept free of hardware calls so it builds
// on a computer for tests (test/feather_test.py):
//  - the feather: an extra 9x16 layer drawn after the worn item, tucked into
//    a head item's band on the right, or sticking up from the top of the
//    head with no hat; shown when the kid has it and has it switched on
//    (config "feather": {"owned", "on"}); a Shop row switches it
//  - the weekly award: config "featherAward" ({week, sats}) is there while
//    unseen; once the "Top earner!" alert has played (or a press skipped it)
//    the pet sends X-Feather-Seen: <week> with each config request until the
//    server stops sending the notice (as the referral notice, referral_logic.h)

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifndef PROGMEM
#define PROGMEM
#endif

// ---- the feather ----

static const int FEATHER_W = 9, FEATHER_H = 16;
// A quill leaning right: a solid vane with dark notches for the barbs, a
// curved shaft and a bare quill end, outlined in black so it shows over a hat.
// XBM rows, LSB = leftmost pixel; mask pixels are cleared first.
static const uint8_t FEATHER_ON[] PROGMEM = {0xc0, 0x00, 0xe0, 0x00, 0xf0, 0x00, 0xd0, 0x00, 0x78, 0x00, 0x58, 0x00, 0x3c, 0x00, 0x34, 0x00, 0x3c, 0x00, 0x16, 0x00, 0x1e, 0x00, 0x0e, 0x00, 0x0a, 0x00, 0x02, 0x00, 0x02, 0x00, 0x01, 0x00};
static const uint8_t FEATHER_MASK[] PROGMEM = {0xe0, 0x01, 0xf0, 0x01, 0xf8, 0x01, 0xf8, 0x01, 0xfc, 0x00, 0xfc, 0x00, 0x7e, 0x00, 0x7e, 0x00, 0x7e, 0x00, 0x3f, 0x00, 0x3f, 0x00, 0x1f, 0x00, 0x1f, 0x00, 0x0f, 0x00, 0x07, 0x00, 0x03, 0x00};

// The shop list's "Feather" row (not a catalog item)
static const char FEATHER_ROW_ID[] = "feather";

// Where the feather's top-left goes.
//  - wearing a head item drawn at (itemX, itemY), itemW x itemH (after its
//    keep-on-screen rule): the quill end 5 rows above the item's bottom
//    (itemY + itemH - 5), the left edge three quarters across it (itemX + 3w/4 - 1)
//  - no head item (or only eye, ear and neck items): the quill end 3 rows into
//    the top of the head (petY + top + 3), the left edge 6 px right of the
//    head's middle (petX + cx + 6)
// Then kept in the picture: top at least row 0, right edge at most maxX.
inline void featherPlace(bool headItem, int itemX, int itemY, int itemW, int itemH, int petX, int petY, int top,
                         int cx, int maxX, int &fx, int &fy) {
  int bottom;
  if (headItem) {
    bottom = itemY + itemH - 5;
    fx = itemX + (itemW * 3) / 4 - 1;
  } else {
    bottom = petY + top + 3;
    fx = petX + cx + 6;
  }
  fy = bottom - FEATHER_H + 1;
  if (fy < 0) fy = 0;
  if (fx > maxX - FEATHER_W + 1) fx = maxX - FEATHER_W + 1;
}

// What the pet keeps: does the kid have it, is it switched on (config
// "feather"; kept in flash). Drawn only when both.
struct FeatherLook {
  bool owned = false;
  bool on = false;
};
inline bool featherShown(const FeatherLook &f) { return f.owned && f.on; }

// Config "feather" arrived: present (an object) sets both (missing fields
// false); absent (older servers) keeps what we have. Returns true on a change.
inline bool featherLookOnConfig(FeatherLook &f, bool isObject, bool owned, bool on) {
  if (!isObject) return false;
  if (f.owned == owned && f.on == on) return false;
  f.owned = owned;
  f.on = on;
  return true;
}

// Switching it from the Shop: the new value shows right away (optimistic);
// on a failed request it goes back. featherToggleStart returns the value to
// send ("on"), or false with nothing to do (not owned).
inline bool featherToggleStart(FeatherLook &f, bool &before, bool &want) {
  if (!f.owned) return false;
  before = f.on;
  want = !f.on;
  f.on = want;
  return true;
}
inline void featherToggleDone(FeatherLook &f, bool ok, bool before) {
  if (!ok) f.on = before;
}

// ---- the weekly award notice and its acknowledgement ----

static const int FEATHER_WEEK_LEN = 10;   // "2026-12-21"

// A usable week: YYYY-MM-DD (digits and dashes, nothing else: it goes back
// in a header)
inline bool featherWeekValid(const char *w) {
  if (!w || strlen(w) != (size_t)FEATHER_WEEK_LEN) return false;
  for (int i = 0; i < FEATHER_WEEK_LEN; i++) {
    bool dash = i == 4 || i == 7;
    if (dash ? w[i] != '-' : (w[i] < '0' || w[i] > '9')) return false;
  }
  return true;
}

struct FeatherNotice {
  bool present = false;               // config had a usable "featherAward"
  char week[FEATHER_WEEK_LEN + 1] = "";
  long sats = 0;                      // what the kid earned that week
};

inline FeatherNotice featherNoticeFrom(bool isObject, const char *week, long sats) {
  FeatherNotice n;
  if (!isObject || !featherWeekValid(week)) return n;
  n.present = true;
  strcpy(n.week, week);
  n.sats = sats > 0 ? sats : 0;
  return n;
}

// The week acknowledged (sent as X-Feather-Seen while set; kept in flash, so
// a restart neither replays the alert nor stops the header) and the notice
// waiting to play
struct FeatherState {
  char acked[FEATHER_WEEK_LEN + 1] = "";
  bool alertWaiting = false;
  FeatherNotice waiting;
};

// A config response arrived. No notice: the server took our acknowledgement:
// stop sending it. A week we haven't acknowledged: the alert waits to play.
// Returns true when acked changed (to save).
inline bool featherOnConfig(FeatherState &s, const FeatherNotice &n) {
  if (!n.present) {
    s.alertWaiting = false;
    if (!s.acked[0]) return false;
    s.acked[0] = 0;
    return true;
  }
  if (strcmp(n.week, s.acked) != 0) {
    s.alertWaiting = true;
    s.waiting = n;
  }
  return false;
}

// The alert started (a press may skip it; it counts as seen either way).
// Returns true when acked changed (to save).
inline bool featherOnShown(FeatherState &s) {
  if (!s.alertWaiting) return false;
  s.alertWaiting = false;
  if (strcmp(s.acked, s.waiting.week) == 0) return false;
  strcpy(s.acked, s.waiting.week);
  return true;
}

// X-Feather-Seen's value, or false for no header
inline bool featherAckHeader(const FeatherState &s, char out[FEATHER_WEEK_LEN + 1]) {
  if (!featherWeekValid(s.acked)) return false;
  strcpy(out, s.acked);
  return true;
}

// ---- the alert's timeline (about 8 s) ----
//   0-0.4 s   the pet on the left, happy, in its hat
//   0.4 s     "Top" / "earner!" pops in on the right
//   1.0-3.6 s the feather floats down from the top, swaying less and less
//   3.6 s     it lands in the cap: a burst of sparkles, the pet hops and runs
//             its happy frames, the happy tune
//   4.0-8 s   "Top earner!" / "A feather" / "in your cap!", twinkles
static const unsigned long FEATHER_ALERT_MS = 8000;
static const unsigned long FEATHER_WORDS_AT = 400, FEATHER_FALL_AT = 1000, FEATHER_LAND_AT = 3600,
                           FEATHER_TEXT2_AT = 4000;

#endif
