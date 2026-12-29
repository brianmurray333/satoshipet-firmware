#ifndef SCREEN_ORIENTATION_H
#define SCREEN_ORIENTATION_H

// "Button on the right": the screen flipped 180 degrees for a right-handed
// case (rules in screen_orientation_logic.h).
//
// The screen chip forgets the flip whenever it is set up again: display.init()
// (every power-up of the screen: boot, waking from sleep, after the screen was
// switched off) sends the normal orientation. So applyScreenOrientation() must
// follow every init(); test/screen_flip_test.py checks each call site.

#include "HT_SSD1306Wire.h"
#include "screen_orientation_logic.h"

// The stored setting, read from flash on first use (false if never set)
bool screenFlipped();
// From the check-in: saved to flash when it changed. Returns whether it
// changed (the caller then applies it to the screen at once).
bool screenFlipSet(bool flipped);
// Send the stored orientation to the screen chip. Call right after every
// display init().
void applyScreenOrientation(SSD1306Wire &d);

#endif
