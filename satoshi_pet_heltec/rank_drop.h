#ifndef RANK_DROP_H
#define RANK_DROP_H

// "<Rival> beat your score!" (0.1.32): when another pet's new best pushes
// this one down a game's leaderboard, the next check-in brings `rankDrop`
// (config.cpp; the rules and the timeline are in rank_drop_logic.h). It
// plays at a calm moment, by the same rules as the other announcements,
// after "Top earner!" and before "New in the Shop!" / "New game!"
// (pet_blob.cpp: rankDropAlertAllowed). Never a sad pet: it's a challenge.
//
//  - One pet passed (about 8 s): the rival slides in under "<Rival> beat
//    your score!" with the game's picture and its new best; a mini
//    leaderboard where this pet's row slides down and its rank ticks up;
//    then this pet with its "game on" face: "Game on!", "You're #4".
//  - Several (about 7 s): "3 pets passed you!", pets dashing past this one,
//    the rank bumping with each, then "Game on!".
//  - "Hold: play" opens that game (when it's in the menu here); "Tap: ok",
//    or any press, ends it. It counts as seen the moment it starts.

#include <Arduino.h>
#include "HT_SSD1306Wire.h"
#include "rank_drop_logic.h"
#include "room_screens.h"

// What one notice shows, built once before it plays (pet pictures are
// packed; a few hundred bytes each)
struct RankDropView {
  RankDropNotice n;
  uint8_t variant = RD_MAIN;
  bool playable = false;    // "Hold: play": the game is in the menu here
  PbGameBest best;          // this pet's cached standing in that game
  RdBoard board;            // the mini leaderboard (main)
  RoomPet rival;            // main: the rival, at 1.5x
  RoomPet runner[RD_RUNNERS_MAX];   // compact: the pets dashing past, at 2.5x
  RoomPet you;              // compact: this pet, at 2.5x, with what it wears
  int youBrowL = 0, youBrowR = 0, youEyeTop = 0;   // compact: its eyes in that picture
  int runners = 0;
  uint8_t chirped = 0;      // rank ticks already chirped
};

// Fills in v for notice n (the pictures from this pet's kind and its item)
void rankDropPrepare(RankDropView &v, const RankDropNotice &n, bool playable);
// One frame at t ms (doesn't call display())
void rankDropFrame(SSD1306Wire &d, const RankDropView &v, unsigned long t);
// The rank ticks due by t, counted in v (each gets the rising chirp)
int rankDropTicksBy(const RankDropView &v, unsigned long t);

// Plays it (blocks; the light blinks, a short tune and a chirp per rank
// tick, silent in quiet hours). Returns the game (PetGame) to open for
// "Hold: play", or -1; pressed: a press ended it (someone is looking).
int runRankDropNotice(SSD1306Wire &d, const RankDropNotice &n, bool &pressed);

#endif
