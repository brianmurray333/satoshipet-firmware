#ifndef OTA_UPDATE_H
#define OTA_UPDATE_H

// Over-the-air firmware updates, signed on the owner's computer.
//
//   1. The config sync reports this firmware's version; Ganamos answers with
//      an offer when a newer release exists for this pet (otaOffer).
//   2. While the pet sleeps (display off) and the battery is reasonable, a
//      background task downloads it into the spare app slot, hashing as it
//      goes, and checks the owner's signature over
//      "satoshipet-fw|<version>|<code>|<size>|<sha256>" with the public key
//      built in (ota_pubkey.h). Anything that doesn't match is thrown away.
//   3. Once the pet has been idle with the display off for a few minutes
//      (and it isn't quiet hours) it switches to the new slot and restarts.
//      That start is quiet (no splash, the screen stays off); "New me!"
//      shows later, like a new job (pet_blob.cpp, serviceUpgradeNotice).
//   4. The new firmware has to prove itself: a successful server sync marks
//      it good. If it restarts 3 times before that (or can't sync for 30
//      minutes), the pet goes back to the old firmware and never takes that
//      version again.
//
// Waking the pet, a game's radio or turning the radio off stops a download;
// it starts over at the next chance.

#include <Arduino.h>
#include <ArduinoJson.h>

void otaBegin();                      // early in setup(): the roll-back check
void otaOffer(JsonObjectConst fw);    // from the config response ("firmware")
void otaMarkHealthy();                // a server sync worked: this firmware is good
// Each loop pass. displayOff: the screen is off; idleMs: since the last press
void otaService(bool displayOff, unsigned long idleMs, bool quietHours, int batteryPct, bool charging);
bool otaBusy();                       // a download is running (keep the radio on)
void otaCancel();                     // stop a download (it's retried later)
// The first start after installing an update (the pet restarted itself):
// start without the splash and leave the screen off
bool otaQuietBoot();
// "New me!" is still to show for this firmware (version: e.g. "0.1.18"). Kept
// in flash until otaUpgradeNoticeShown(), so a restart doesn't lose it.
bool otaUpgradeNotice(String &version);
void otaUpgradeNoticeShown();

#endif
