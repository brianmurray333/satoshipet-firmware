#ifndef VERSUS_H
#define VERSUS_H

#include <Arduino.h>
#include "HT_SSD1306Wire.h"
#include "pet_blob.h"

// The versus screen, on every player's pet right before a multiplayer game:
// the pets slide in wearing their shop items (your pet on the left, or top
// left, bouncing), "VS" stamps in with a shake, sparks and a thump, the names
// appear (each cut with ".." to its space, by width), then 3-2-1-GO. About
// 4.6 s; a press skips to the countdown, a second press past it.
// 2 players face to face, 3 in a line-up, 4 in the corners.
struct VsPlayer {
  PetKind kind = PET_CAT;
  char wearing[16] = "";
  int16_t referrals = -1;   // the number on an Ambassador rosette (-1: not known)
  char name[13] = "";
  bool isYou = false;
};

void runVersusScreen(SSD1306Wire &d, const VsPlayer *players, int count);

#endif
