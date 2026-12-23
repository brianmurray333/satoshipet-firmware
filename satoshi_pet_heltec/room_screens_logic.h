#ifndef ROOM_SCREENS_LOGIC_H
#define ROOM_SCREENS_LOGIC_H

// The pure parts of the game-room screens (room_screens.cpp, game_rooms.cpp):
// reading the host's pet from a room listing, the podium, the lobby layout,
// short texts and the little animation curves. Display only: nothing here
// decides anything about a room or a bet. Kept free of hardware calls so it
// builds on a computer for tests (test/room_screens_test.py).

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

// ---- the host's pet in a room listing (hostPetType, hostWearing) ----

// A pet type from the server -> a PetKind (pet_blob.h order: cat, dog,
// squirrel, turtle, bunny, owl, panda, fox, bear), ignoring case; "rabbit" is
// the bunny. -1 when missing, empty, too long or unknown: the screen then
// shows the game's icon in place of the pet.
inline int roomPetKindFromType(const char *type) {
  static const char *const NAMES[] = {"cat", "dog", "squirrel", "turtle", "bunny", "owl", "panda", "fox", "bear"};
  if (!type || !type[0]) return -1;
  char low[12];
  size_t n = 0;
  for (; type[n]; n++) {
    if (n + 1 >= sizeof(low)) return -1;  // longer than any pet type
    char c = type[n];
    low[n] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
  }
  low[n] = 0;
  if (strcmp(low, "rabbit") == 0) return 4;
  for (int k = 0; k < (int)(sizeof(NAMES) / sizeof(NAMES[0])); k++)
    if (strcmp(low, NAMES[k]) == 0) return k;
  return -1;
}

// A bounded copy that always ends the string (nullptr reads as "")
inline void roomCopyBounded(char *dst, size_t len, const char *src) {
  if (!dst || !len) return;
  if (!src) src = "";
  size_t i = 0;
  for (; i + 1 < len && src[i]; i++) dst[i] = src[i];
  dst[i] = 0;
}

// ---- animation curves (the mockups' common.py) ----

inline float roomEase(float u) {
  if (u < 0) u = 0;
  if (u > 1) u = 1;
  return 1 - (1 - u) * (1 - u) * (1 - u);
}

// A hop of up to h px, once per period; 0 before t starts
inline int roomHop(long t, long period, int h) {
  if (t < 0 || period <= 0) return 0;
  float u = (float)(t % period) / (float)period;
  return (int)lroundf(fabsf(sinf(u * 3.14159265f)) * h);
}

// "Waiting for Chewy..." : 1, 2, 3 dots, a step every 350 ms
inline int roomDotCount(unsigned long t) { return 1 + (int)((t / 350) % 3); }

// One of the ping rings: its radius at time t (3 rings, a cycle every
// periodMs, from r0 out to r0 + span)
inline int roomPingRadius(unsigned long t, int ring, int rings, unsigned long periodMs, int r0, int span) {
  float ph = (float)(t % periodMs) / (float)periodMs + (float)ring / (float)rings;
  ph -= floorf(ph);
  return r0 + (int)(ph * span);
}

// ---- the lobby ----

enum : uint8_t { ROOM_LOBBY_ALONE = 0, ROOM_LOBBY_PAIR, ROOM_LOBBY_GUEST, ROOM_LOBBY_CROWD };

// Host alone ("Calling pals..."), host with one friend ("Derek's in!"), a
// guest with the host ("Waiting for Chewy..."), or 3 and more in a line-up
inline uint8_t roomLobbyLayout(bool youAreHost, int count) {
  if (count >= 3) return ROOM_LOBBY_CROWD;
  if (youAreHost) return count < 2 ? ROOM_LOBBY_ALONE : ROOM_LOBBY_PAIR;
  return ROOM_LOBBY_GUEST;
}

// The line-up has 4 columns. Pickleball with 3 pets: the CPU's robot takes
// the 4th. More than 4 pets (turn games take up to 6): 3 pets and "+N".
// Returns the pets drawn.
inline int roomCrowdSlots(int count, bool pickleball, bool &robot, int &extra) {
  robot = pickleball && count == 3;
  extra = 0;
  if (count <= 4) return count < 0 ? 0 : count;
  extra = count - 3;
  return 3;
}

// "4:32" (never negative)
inline void roomClockText(long secs, char *out, size_t len) {
  if (secs < 0) secs = 0;
  snprintf(out, len, "%ld:%02ld", secs / 60, secs % 60);
}

// ---- results ----

// The place of score i among n (equal scores share a place: 1, 1, 3)
inline int roomPlace(const int32_t *scores, int n, int i) {
  int place = 1;
  for (int k = 0; k < n; k++)
    if (scores[k] > scores[i]) place++;
  return place;
}

// The podium block's top row for a place (tied scores, same height)
inline int roomPodiumTop(int place) { return place <= 1 ? 38 : place == 2 ? 46 : 50; }

// The podium slot (x of the block, 38 px wide) for rank k: 1st in the middle,
// 2nd on the left, 3rd on the right
inline int roomPodiumX(int k) { return k == 0 ? 45 : k == 1 ? 5 : 85; }

// The Play again / Leave pills show after the result has had its moment, or
// at once after any press
inline bool roomPillsShown(unsigned long t, bool pressed) { return pressed || t >= 2600; }

// Why a room ended without a winner, in two short lines for the right column
inline void roomVoidLines(const char *reason, const char *&l1, const char *&l2) {
  l1 = "Game didn't";
  l2 = "finish";
  if (!reason) return;
  if (strcmp(reason, "expired") == 0) { l1 = "Nobody"; l2 = "started"; }
  else if (strcmp(reason, "host_left") == 0) { l1 = "The host"; l2 = "left"; }
  else if (strcmp(reason, "results_disagree") == 0) { l1 = "Results"; l2 = "didn't match"; }
}

// The turn dots while others play: 0 still to come, 1 played, 2 playing now
inline int roomTurnDot(bool played, bool current) { return played ? 1 : current ? 2 : 0; }

// Pickleball sides by seat: 0 left-top, 1 right-top, 2 right-bottom, 3 left-bottom
inline int roomPbSide(int seat) {
  static const uint8_t SIDE[4] = {0, 1, 1, 0};
  return seat >= 0 && seat < 4 ? SIDE[seat] : 0;
}

// ---- fitting text by width ----

typedef int (*RoomWidthFn)(const char *s, void *ctx);

// text cut with ".." to fit maxW (whole when it fits; ".." when nothing does)
inline void roomFitText(const char *text, int maxW, RoomWidthFn width, void *ctx, char *out, size_t len) {
  if (!out || !len) return;
  char buf[64];
  roomCopyBounded(buf, sizeof(buf) - 2, text);
  if (width(buf, ctx) <= maxW) { roomCopyBounded(out, len, buf); return; }
  for (size_t n = strlen(buf); n-- > 1;) {
    size_t m = n;
    while (m > 0 && buf[m - 1] == ' ') m--;
    char cand[64];
    memcpy(cand, buf, m);
    cand[m] = '.';
    cand[m + 1] = '.';
    cand[m + 2] = 0;
    if (m > 0 && width(cand, ctx) <= maxW) { roomCopyBounded(out, len, cand); return; }
  }
  roomCopyBounded(out, len, "..");
}

// text in up to two lines of maxW, broken at a space; the second cut with ".."
inline int roomWrap2(const char *text, int maxW, RoomWidthFn width, void *ctx, char *l1, char *l2, size_t len) {
  l1[0] = l2[0] = 0;
  if (!text || !text[0]) return 0;
  if (width(text, ctx) <= maxW) { roomCopyBounded(l1, len, text); return 1; }
  // the longest start that fits, ending before a space
  size_t n = strlen(text), best = 0;
  char buf[64];
  for (size_t i = 1; i < n && i < sizeof(buf); i++) {
    if (text[i] != ' ') continue;
    memcpy(buf, text, i);
    buf[i] = 0;
    if (width(buf, ctx) <= maxW) best = i;
    else break;
  }
  if (!best) {  // one long word
    roomFitText(text, maxW, width, ctx, l1, len);
    return 1;
  }
  size_t m = best < len - 1 ? best : len - 1;
  memcpy(l1, text, m);
  l1[m] = 0;
  const char *rest = text + best;
  while (*rest == ' ') rest++;
  roomFitText(rest, maxW, width, ctx, l2, len);
  return l2[0] ? 2 : 1;
}

#endif
