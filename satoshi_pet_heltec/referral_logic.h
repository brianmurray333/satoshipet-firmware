#ifndef REFERRAL_LOGIC_H
#define REFERRAL_LOGIC_H

// Referrals (0.1.28), kept free of hardware calls so they build on a
// computer for tests (test/referral_test.py):
//  - the number on the Ambassador rosette: the kid's referral count drawn
//    in lit pixels, centred in an 11x5 window on the worn rosette (doubled
//    on the Shop picture), "99+" over 99
//  - the "Friend joined!" alert: config "referral" ({amount, new, count})
//    is there while rewards are unseen; once the alert has played (or a
//    press skipped it) the pet sends X-Referral-Seen: <count> with each
//    config request until the server stops sending the notice

#include <stdint.h>
#include <stdio.h>
#include <string.h>

// ---- the number on the rosette ----

// The rosette's shop id (shop_items.h): granted by the server, never sold
#ifndef SHOP_AMBASSADOR_ID
#define SHOP_AMBASSADOR_ID "ambassador"
#endif

// 3x5 glyphs, rows top to bottom, bit 2 = the leftmost pixel: 0-9, then '+'
static const uint8_t AMB_FONT[11][5] = {
  {7, 5, 5, 5, 7},  // 0
  {2, 6, 2, 2, 7},  // 1
  {7, 1, 7, 4, 7},  // 2
  {7, 1, 3, 1, 7},  // 3
  {5, 5, 7, 1, 1},  // 4
  {7, 4, 7, 1, 7},  // 5
  {7, 4, 7, 5, 7},  // 6
  {7, 1, 1, 2, 2},  // 7
  {7, 5, 7, 5, 7},  // 8
  {7, 5, 7, 1, 7},  // 9
  {0, 2, 7, 2, 0},  // +
};
static const int AMB_WIN_W = 11, AMB_WIN_H = 5;   // fits "99+": 3 glyphs and 2 gaps
static const int AMB_COUNT_MAX = 99;              // over it: "99+"

// The rosette's label: "1".."99", "99+" (0 or less: "0"). out holds 4 chars.
inline void ambCountLabel(int n, char out[4]) {
  if (n > AMB_COUNT_MAX) {
    strcpy(out, "99+");
    return;
  }
  if (n < 0) n = 0;
  snprintf(out, 4, "%d", n);
}

// Its width in px at scale 1: 3 per glyph and 1 between
inline int ambLabelWidth(const char *label) {
  int n = (int)strlen(label);
  return n ? n * 4 - 1 : 0;
}

// Where the label starts in the window: centred (an odd leftover pixel goes
// on the left, as in the art's design tool)
inline int ambLabelOffset(const char *label) {
  return (AMB_WIN_W - ambLabelWidth(label) + 1) / 2;
}

// Lights the label's pixels: put(x, y) for each, from (x0, y0) (the label's
// top-left), each font pixel scale x scale
template <typename Put>
inline void ambDrawLabel(const char *label, int x0, int y0, int scale, Put put) {
  for (int k = 0; label[k]; k++) {
    char c = label[k];
    int g = c == '+' ? 10 : (c >= '0' && c <= '9' ? c - '0' : -1);
    if (g < 0) continue;
    for (int r = 0; r < 5; r++)
      for (int col = 0; col < 3; col++)
        if ((AMB_FONT[g][r] >> (2 - col)) & 1)
          for (int sy = 0; sy < scale; sy++)
            for (int sx = 0; sx < scale; sx++) put(x0 + (k * 4 + col) * scale + sx, y0 + r * scale + sy);
  }
}

// The count on a rosette whose window's top-left is at (wx, wy)
template <typename Put>
inline void ambDrawCount(int n, int wx, int wy, Put put) {
  char label[4];
  ambCountLabel(n, label);
  ambDrawLabel(label, wx + ambLabelOffset(label), wy, 1, put);
}

// ---- the referral notice and its acknowledgement ----

struct ReferralNotice {
  bool present = false;   // config had a usable "referral"
  long amount = 0;        // sats (= coins) across the unseen rewards
  int fresh = 1;          // how many ("new")
  long count = 0;         // what to acknowledge (X-Referral-Seen)
};

// The fields as read from config (missing ones as the defaults below):
// unusable without a positive count
inline ReferralNotice referralNoticeFrom(bool isObject, long amount, long fresh, long count) {
  ReferralNotice n;
  if (!isObject || count <= 0) return n;
  n.present = true;
  n.amount = amount > 0 ? amount : 0;
  n.fresh = fresh < 1 ? 1 : (fresh > 99 ? 99 : (int)fresh);
  n.count = count;
  return n;
}

// What the pet keeps: the count it has acknowledged (sent as
// X-Referral-Seen while > 0; kept in flash, so a restart neither replays the
// alert nor forgets to say so) and the notice waiting to play
struct ReferralState {
  long acked = 0;
  bool alertWaiting = false;
  ReferralNotice waiting;
};

// A config response arrived. No notice: the server has nothing unseen (it
// took our acknowledgement): stop sending it. A notice we haven't
// acknowledged: the alert waits to play (replacing one still waiting, as the
// newest covers every unseen reward). Returns true when acked changed (to save).
inline bool referralOnConfig(ReferralState &s, const ReferralNotice &n) {
  if (!n.present) {
    s.alertWaiting = false;
    if (s.acked == 0) return false;
    s.acked = 0;
    return true;
  }
  if (n.count != s.acked) {
    s.alertWaiting = true;
    s.waiting = n;
  }
  return false;
}

// The alert started (a press may skip it; it counts as seen either way).
// Returns true when acked changed (to save).
inline bool referralOnShown(ReferralState &s) {
  if (!s.alertWaiting) return false;
  s.alertWaiting = false;
  if (s.acked == s.waiting.count) return false;
  s.acked = s.waiting.count;
  return true;
}

// X-Referral-Seen's value, or false for no header
inline bool referralAckHeader(const ReferralState &s, char out[24]) {
  if (s.acked <= 0) return false;
  snprintf(out, 24, "%ld", s.acked);
  return true;
}

// The alert's headline, on two lines: "Friend" / "joined!", or
// "3 friends" / "joined!" (out: 16)
inline void referralWho(int fresh, char out[16]) {
  if (fresh <= 1) strcpy(out, "Friend");
  else snprintf(out, 16, "%d friends", fresh > 99 ? 99 : fresh);
}
static const char REFERRAL_JOINED[] = "joined!";

// The rosette's number before the alert's tick (the new friends not yet
// counted) and after it: the kid's count, at least the new ones
inline int referralCountBefore(int count, int fresh) {
  int after = count > fresh ? count : fresh;
  return after - fresh;
}
inline int referralCountAfter(int count, int fresh) { return count > fresh ? count : fresh; }

// Payments listed in config "credits" with this kind are referral rewards:
// the referral alert shows them, so the "sats earned" one doesn't as well
inline bool creditIsReferral(const char *kind) {
  return kind && strcmp(kind, "referral") == 0;
}

#endif
