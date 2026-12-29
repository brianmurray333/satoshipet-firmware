#ifndef SCREEN_ORIENTATION_LOGIC_H
#define SCREEN_ORIENTATION_LOGIC_H

// "Button on the right" (0.1.35): a right-handed case is the same case held
// the other way round, so the button is on the right and the screen is upside
// down. The pet then flips its picture 180 degrees in the screen chip (free:
// the SSD1306 does it in hardware). Coordinates and the button stay the same.
//
// The server sends `buttonRight` (a JSON boolean) in GET /api/device/config.
// Kept free of hardware calls so it builds on a computer for tests
// (test/screen_flip_test.py).

#include <stdint.h>

// What the check-in carried for buttonRight
enum ScreenFlipField : uint8_t {
  SF_MISSING = 0,  // left out (an older server): keep what's stored
  SF_FALSE,        // false
  SF_TRUE,         // true
  SF_OTHER,        // the wrong type ("true", 1, ...): keep what's stored (null counts as left out)
};

// The setting after a check-in: only a real boolean changes it
inline bool screenFlipFromField(ScreenFlipField f, bool stored) {
  if (f == SF_TRUE) return true;
  if (f == SF_FALSE) return false;
  return stored;
}

// Where it's kept, so the screen is the right way up from the first frame
// after a restart (the boot logo, setup and the portal), before any Wi-Fi
#define SCREEN_FLIP_NS "sp-screen"
#define SCREEN_FLIP_KEY "flip"

#endif
