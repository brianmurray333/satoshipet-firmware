#ifndef STICKERS_H
#define STICKERS_H

#include <Arduino.h>
#include "HT_SSD1306Wire.h"

// Stickers a kid can send with "Ask for more jobs": the kid's own pet (its
// usual frames) plus a caption. The server (ganamos lib/pet-stickers) keeps
// only these ids, so keep the two lists in step.
enum StickerId : int8_t {
  STICKER_MA = 0,      // "MA! MORE JOBS!"
  STICKER_PLEASE,      // "Pretty please?"
  STICKER_BORED,       // "I'm SO bored"
  STICKER_SATS,        // "Show me the sats!"
  STICKER_SIGN,        // "Will work for sats"
  STICKER_COACH,       // "Put me in, coach!"
  STICKER_NOJOBS,      // "No jobs?"
  STICKER_COUNT,
  STICKER_PLAIN = STICKER_COUNT,  // the pet on its own: no sticker
  STICKER_CANCEL = -1             // nothing picked (30 s without a press)
};

// Server id ("ma", ...), or nullptr for STICKER_PLAIN / anything else
const char *stickerApiId(int sticker);

// One frame at t ms in rows [top, top + h): h = 51 leaves the hint row free
void drawSticker(SSD1306Wire &d, int sticker, unsigned long t, int top = 0, int h = 64);

// Tap = next sticker (the last choice is the plain pet), hold = send it.
// Returns the pick, or STICKER_CANCEL after 30 s without a press.
int runStickerPicker(SSD1306Wire &d);

#endif
