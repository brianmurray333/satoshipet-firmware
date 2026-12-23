#ifndef OTA_NOTICE_LOGIC_H
#define OTA_NOTICE_LOGIC_H

// The decisions around the "New me!" screen after an over-the-air update,
// kept free of hardware calls so they build on a computer for tests
// (test/ota_notice_test.py).

#include <string.h>

// Start quietly (no splash, screen left off, no sound): only the first start
// of a new firmware right after the pet restarted itself to install it.
//   pending: the new firmware hasn't proven itself yet (ota "pending")
//   triesThisBoot: starts of it so far, this one included (ota "tries")
//   restartedByFirmware: the reset reason is a software restart
// A brown-out, crash, watchdog or power-on (a plug pulled mid-restart) is a
// normal start with the splash, and so is any later start of the same
// firmware (a pet restarting again before it has synced).
inline bool otaBootIsQuiet(bool pending, unsigned triesThisBoot, bool restartedByFirmware) {
  return pending && triesThisBoot == 1 && restartedByFirmware;
}

// The notice saved in flash is for the firmware running now. One saved by
// another version (the pet rolled back, or was flashed over USB) is dropped.
inline bool otaNoticeIsFor(const char *saved, const char *running) {
  return saved && running && saved[0] && strcmp(saved, running) == 0;
}

// When "New me!" may play: the same rules as a new job, and never over
// anything else.
struct UpgradeNoticeGate {
  bool paired;        // a pet with an owner (not the pairing screen)
  bool setupOrIntro;  // first-time intro or setup still running
  bool inMenu;        // a menu is open (games and the shop run their own loops)
  bool otherAlert;    // a job, morning summary, payment or rejection showing or waiting
  bool screenBusy;    // a press, a warning, low battery or another notice on screen
  bool gapOver;       // the short pause after the last announcement has passed
  bool screenAsleep;  // display off or dimmed
  bool quietHours;
  bool clockSet;      // the pet knows the time (before then quiet hours can't be told)
};

inline bool upgradeNoticeMayShow(const UpgradeNoticeGate &g) {
  if (!g.paired || g.setupOrIntro || g.inMenu) return false;
  if (g.otherAlert || g.screenBusy || !g.gapOver) return false;
  // Asleep at night (or not knowing whether it's night yet): don't wake the
  // screen. It shows when someone wakes the pet.
  if (g.screenAsleep && (g.quietHours || !g.clockSet)) return false;
  return true;
}

#endif
