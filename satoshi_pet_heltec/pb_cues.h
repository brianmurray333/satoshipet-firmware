#ifndef PB_CUES_H
#define PB_CUES_H

// "Close to your best" (0.1.31), in every game with a leaderboard and a live
// score (Flappy, Pickleball solo, Sat Catcher, Pong, Sat Fighter):
//
// - During play, no numbers ("Pet feels it"): twinkles by the pet (or by the
//   score in games without one) when the score is close to the pet's best;
//   the moment it's beaten, a crown on the pet for the rest of the run (by
//   the score instead if the pet wears a hat), one inverted frame, a blink of
//   the light and a short fanfare. Nothing waits: each is drawn in the
//   game's own frame.
// - At pauses only (ready, round and game-over cards), one short line ("the
//   announcer"): "3 to your best!" / "1 more = new best!", "NEW BEST!", then
//   the next pet up from the server's ladder: "120 to pass Player A",
//   "#3 is 1 away", "Top 5 is 4 away".
//
// The data is the server's `bests` (pb_cues_logic.h has the shape and the
// rules), from the check-in and the score POST, kept in RAM and in flash
// (works offline). No cues on a pet's first game in a game (no best yet), in
// Easy, in room turns or in the practice round before setup.

#include <Arduino.h>
#include "HT_SSD1306Wire.h"
#include "pb_cues_logic.h"

// ---- the data ----
// The check-in's `bests` object (JSON text): every game
void pbBestsFromConfig(const char *json, size_t len);
// The score POST's `bests` (JSON text): the game just played
void pbBestsFromScore(uint8_t game, const char *json, size_t len);
// A game ended with this score (not Easy): a new best is kept at once
void pbBestsNoteScore(uint8_t game, int score);
// The pet's best in a game (0: none)
int32_t pbBestFor(uint8_t game);
// A game's whole entry (best, rank, ladder) as kept; false for no such game
bool pbBestsGame(uint8_t game, PbGameBest &out);
// Forget it all (factory reset, or the server unpaired the pet)
void pbBestsClearLocal();

// ---- one run ----
// A solo game that goes to the leaderboard starts (after its coin is spent):
// cues if the pet has a best there and the level isn't Easy. Room turns and
// practice rounds don't call it, so they get none.
void pbCueBegin(uint8_t game);
// After its last screen (finishGameWithScore calls it)
void pbCueEnd();
bool pbCueActive();
// Every frame with the live score: the moment it passes the best, the fanfare
// and the light (both non-blocking); the crown and the flash show from the
// next draw
void pbCueScore(int score);

// Drawn in the game's frame, before display(). Each does nothing without an
// active run, so the run functions call them whatever kind of turn it is.
enum : uint8_t { PB_AROUND = 0, PB_RIGHT = 1 };
// Twinkles beside a box when the score is close to the best, and a burst for
// a moment after it's beaten. PB_AROUND: a pet's box (x, y top, w, h): left,
// right and above it. PB_RIGHT: a score's box: two to its right. Kept at or
// below row minY and on the screen.
void pbCueSparkles(SSD1306Wire &d, int x, int y, int w, int h, uint8_t where, int minY = 0);
// The crown once the best is beaten: centred on cx with its bottom row at
// `bottom` (on the pet's head: its top row - 1), or the small one (by a score)
void pbCueCrown(SSD1306Wire &d, int cx, int bottom, bool small);
// Whether the crown is showing (a game moves its score over to make room)
bool pbCueCrownOn();
// Call last, just before display(): inverts that one frame when the best has
// just been beaten
void pbCueFlash(SSD1306Wire &d);

// ---- the announcer ----
// The line for a pause, in Arial 10 within maxW px ("" for none). pause:
// which pause it is (any number, the same for every frame of one pause):
// "NEW BEST!" shows for the whole of the first pause after the best broke,
// the next pet up at later ones.
String pbCueLine(int score, uint8_t pause, SSD1306Wire &d, int maxW = 124);
// Draws it centred at y (leaves the font at Arial 10, centred). Returns
// whether there was a line.
bool pbCueDrawLine(SSD1306Wire &d, int score, uint8_t pause, int y, int maxW = 124);

// ---- the target card (0.1.34) ----
// Before a leaderboard game outside Easy, when the server has told the pet
// that game's top score: "Beat <name>" with a crown, the score to beat big,
// "Your best: 18 · #12" (or "You're #1!" / "Beat your own best", or "Set
// your first score!" before a first score). No top known (old server,
// offline with none stored): nothing, and each game shows its old screen.
// Valid between pbCueBegin and pbCueEnd; PB_TARGET_NONE otherwise.
uint8_t pbTargetState();
// The card's content (no clear, no display()): the prompt ("Press to start")
// at the bottom when promptOn (blinking is the caller's). False for no card.
bool pbTargetDraw(SSD1306Wire &d, const char *prompt, bool promptOn);
// Sat Catcher, Pong, Sat Fighter: the card for showMs before the tips; a
// fresh press skips it. False (at once) for no card.
bool pbTargetCard(SSD1306Wire &d, const char *prompt, unsigned long showMs = 1400);
// The tips screen's last line, "Best 9 · Top 41", centred at y. False for
// none (draw the old line instead).
bool pbTargetDrawTipsLine(SSD1306Wire &d, int y);

// Pause ids
enum : uint8_t { PB_PAUSE_READY = 1, PB_PAUSE_GAME_OVER = 2, PB_PAUSE_MATCH_CARD = 3, PB_PAUSE_ROUND = 10 };

#endif
