#ifndef ROOM_SCREENS_H
#define ROOM_SCREENS_H

// Drawing pieces for the game-room screens (game_rooms.cpp): pet pictures
// wearing their shop items, shrunk like the versus screen's, and the small
// shared drawings of the room mockups (ping rings, hold / tap hints, pills,
// the coin chip, twinkles...). Display only.
//
// Pet pictures are built once per screen (or when the player list changes),
// never per frame: each build takes a 5 KB buffer for a moment and keeps a
// packed picture of a few hundred bytes. RoomPet frees itself.

#include <Arduino.h>
#include "HT_SSD1306Wire.h"
#include "pet_blob.h"
#include "room_screens_logic.h"

struct RoomPic {
  uint8_t *bits = nullptr;   // packed rows, (w + 7) / 8 bytes each
  uint8_t w = 0, h = 0;
  int8_t l = 0, r = 0, t = 0, b = 0;   // the drawn pixels' box
};

#define ROOM_PET_MAX_FRAMES 8

// A pet (kind and worn item) at one size: frames of one animation state
struct RoomPet {
  RoomPic f[ROOM_PET_MAX_FRAMES];
  uint8_t n = 0;
  RoomPet() {}
  ~RoomPet();
  RoomPet(const RoomPet &) = delete;
  RoomPet &operator=(const RoomPet &) = delete;
  bool ok() const { return n > 0; }
  const RoomPic &frame(unsigned long i) const { return f[n ? i % n : 0]; }
};

// state: 0 idle, 2 sad (PetAnimationState); frames: how many of its frames
// to keep (at most ROOM_PET_MAX_FRAMES). Frees what was there. k: 1.5, 2, 2.5
// referrals: the number on an Ambassador rosette (-1: not known, left blank);
// feather: the feather on top (the kid's own pet, when it's on)
bool roomPetBuild(RoomPet &p, PetKind kind, const char *wearing, float k, int state = 0, int frames = 1,
                  int referrals = -1, bool feather = false);
void roomPetFree(RoomPet &p);
int roomPetFrameCount(PetKind kind, int state);

// Draws the picture with its drawn middle at (cx, its bottom row on `bottom`);
// lift raises it, flip mirrors it, masked clears behind it first. Returns the
// top row drawn (for things over its head).
int rsPut(SSD1306Wire &d, const RoomPic &p, int cx, int bottom, bool flip = false, int lift = 0, bool masked = false);
// The same with its drawn middle on row mid (pets never sit on the bottom)
int rsPutMid(SSD1306Wire &d, const RoomPic &p, int cx, int mid, bool flip = false, int lift = 0, bool masked = false);
// The height of the drawn part
inline int rsPicHeight(const RoomPic &p) { return p.b - p.t + 1; }

// Text (font: ArialMT_Plain_10 / 16 / 24)
void rsText(SSD1306Wire &d, int x, int y, const String &s, const uint8_t *font, DISPLAY_TEXT_ALIGNMENT align);
int rsWidth(SSD1306Wire &d, const String &s, const uint8_t *font);
// Words with animated dots: the words never move, the dots grow to their right
void rsDotsText(SSD1306Wire &d, int x, int y, const String &s, unsigned long t, const uint8_t *font,
                DISPLAY_TEXT_ALIGNMENT align);
// s cut with ".." to maxW
String rsFit(SSD1306Wire &d, const String &s, int maxW, const uint8_t *font);

// The hold glyph (a bar that keeps filling) and its label; width of both
void rsHoldHint(SSD1306Wire &d, int x, int y, const char *label, unsigned long t);
int rsHoldHintWidth(SSD1306Wire &d, const char *label);
// The tap glyph (a dot in a ring) and its label
void rsTapHint(SSD1306Wire &d, int x, int y, const char *label);
int rsTapHintWidth(SSD1306Wire &d, const char *label);
// A rounded button, 12 px high; the selected one filled
void rsPill(SSD1306Wire &d, int x, int y, int w, const char *label, bool selected);
// The coin and an amount; returns the width
int rsChip(SSD1306Wire &d, int x, int y, const String &label);
int rsChipWidth(SSD1306Wire &d, const String &label);
// A dotted circle, kept inside the box (x0, y0)-(x1, y1)
void rsRing(SSD1306Wire &d, int cx, int cy, int r, int step, int x0 = 0, int y0 = 0, int x1 = 127, int y1 = 63);
// Three rings pinging out from (cx, cy): r0 out to r0 + span every periodMs
void rsPing(SSD1306Wire &d, int cx, int cy, unsigned long t, int r0, int span, int x0, int y0, int x1, int y1,
            unsigned long periodMs = 1500);
// Twinkles at spots, each on its own beat
void rsTwinkles(SSD1306Wire &d, unsigned long t, const int8_t (*spots)[2], int n, unsigned long period = 160);
// Radio waves going out from (x, y)
void rsWaves(SSD1306Wire &d, int x, int y, unsigned long t, int n, bool flip, unsigned long period);
// A thought bubble with waiting dots (19 x 13), top left at (x, y)
void rsThought(SSD1306Wire &d, int x, int y, unsigned long t);
// The 40 x 40 celebration coin, turning
void rsCoinSpin(SSD1306Wire &d, int x, int y, unsigned long t, unsigned long period);
// A check mark (7 x 6) centred on (cx, cy)
void rsCheck(SSD1306Wire &d, int cx, int cy);
// A pickleball paddle with a rectangular grip and the ball bouncing, 28 x 28
void rsPaddleIcon(SSD1306Wire &d, int x, int y, unsigned long t);
// The CPU's seat: a little robot head that blinks, in the column at cx
void rsRobot(SSD1306Wire &d, int cx, unsigned long t);
// The game's menu picture (28 x 28 box at x, y); game: a PetGame
void rsGameIcon(SSD1306Wire &d, uint8_t game, int x, int y, unsigned long t);
// An hourglass, 5 x 9, top left
void rsHourglass(SSD1306Wire &d, int x, int y);

#endif
