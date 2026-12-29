// "Button on the right": the flipped screen (see screen_orientation.h).

#include "screen_orientation.h"
#include <Preferences.h>

static bool s_loaded = false;
static bool s_flipped = false;

static void load() {
  if (s_loaded) return;
  s_loaded = true;
  Preferences p;
  if (p.begin(SCREEN_FLIP_NS, true)) {
    s_flipped = p.getBool(SCREEN_FLIP_KEY, false);
    p.end();
  }
}

bool screenFlipped() {
  load();
  return s_flipped;
}

bool screenFlipSet(bool flipped) {
  load();
  if (flipped == s_flipped) return false;
  s_flipped = flipped;
  Preferences p;
  if (p.begin(SCREEN_FLIP_NS, false)) {
    p.putBool(SCREEN_FLIP_KEY, flipped);
    p.end();
  }
  return true;
}

void applyScreenOrientation(SSD1306Wire &d) {
  // Both directions are sent: init() resets the chip but not the library's
  // own note of the angle, so never rely on either being in step
  if (screenFlipped()) d.flipScreenVertically();
  else d.resetOrientation();
}
