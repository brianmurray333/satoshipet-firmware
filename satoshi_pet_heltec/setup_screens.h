#ifndef SETUP_SCREENS_H
#define SETUP_SCREENS_H

// First-time setup on the pet itself (setup_screens.cpp): the egg that says
// hi before the pet is set up, the QR codes a grown-up scans, sleeping while
// nobody is setting it up, and the egg hatching once the pet is paired.

#include <Arduino.h>
#include "HT_SSD1306Wire.h"

// How long a setup screen waits for a press (or a phone) before sleeping
const unsigned long SETUP_SLEEP_MS = 120000;
// The pairing screen waits longer: a grown-up may be making an account
const unsigned long SETUP_PAIR_SLEEP_MS = 600000;

// The egg says hi, then two cards: Hatch me / Play. Blocks until Hatch me is
// picked. Play runs one practice round (no coins, no scores). After
// SETUP_SLEEP_MS without a press the screen sleeps until a button wakes it.
void runSetupWelcome(SSD1306Wire &display);

// "Sleeping. Press me to wake" for 3 s, then the screen off and the CPU in
// light sleep until a button is pressed (then the screen comes back on,
// cleared). A press during the notice cancels it. The radio must already be
// off.
void setupSleepUntilPress(SSD1306Wire &display);
// Just the notice: false if a press cancelled it
bool setupSleepNotice(SSD1306Wire &display);

// Defined by the sketch: plugged in (setup_logic.h), so the setup screens
// and the setup network don't sleep
bool setupKeepAwake();

// The setup network as a Wi-Fi QR code ("Grown-up: scan me") with its name
// underneath; retry = the phone tried a home network and it didn't work
// (retryLine says how, "Didn't join." by default). Doesn't call display().
void drawWifiQrScreen(SSD1306Wire &display, const String &apName, bool retry, const char *retryLine = nullptr);

// The pairing code as a link to Ganamos (QR) with the code in small print.
// Doesn't call display().
void drawNoWifiPairingScreen(SSD1306Wire &display);
// On Wi-Fi but Ganamos never answers: "Can't reach Ganamos, hold to change Wi-Fi"
void drawNoInternetPairingScreen(SSD1306Wire &display);
void drawScannedEggScreen(SSD1306Wire &display, unsigned long t);
void drawPairingQrScreen(SSD1306Wire &display, const String &code);

// "I was unpaired. Ask a grown-up to scan me" (about 4.5 s, blocking)
void showUnpairedNotice(SSD1306Wire &display);

// The egg wobbles, cracks and its top pops off (about 2.8 s, blocking)
void playHatchAnimation(SSD1306Wire &display);

// The egg itself: centred at (cx, cy), half-width w, rocking by `tilt`;
// crack 0..3 grows a crack, lift raises the top above the crack by lift px
void drawSetupEgg(SSD1306Wire &display, int cx, int cy, int w, float tilt, int crack, int lift);

// A QR code for `text` with its top-left at (x, y), `scale` px a module,
// on a lit square (quiet zone of 2 px). Returns its side in px, 0 if it
// didn't encode.
int drawQrCode(SSD1306Wire &display, int x, int y, const char *text, int scale);

#endif
