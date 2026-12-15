#ifndef GAME_TIME_H
#define GAME_TIME_H

// Game time: a family-wide daily limit on games, set by a parent in the
// Ganamos app. Only the Games menu is limited; feeding, jobs and the pet
// itself never are, and a round in progress is never cut off: the limit is
// checked when Games opens and before "Play again".
//
// The pet counts time spent in games for its local day, keeps the total in
// flash (a reboot doesn't reset it) and reports it to Ganamos after each
// session; the server keeps the highest total, so a reset pet gets it back.

#include <Arduino.h>
#include "HT_SSD1306Wire.h"
#include "net_worker.h"

void gameTimeBegin();  // load today's total from flash (call once at boot)

// From the config sync: the family's limit (0 = none), today's "+15 min"
// minutes, and the server's total for `day` (-1 if it sent none)
void gameTimeApplyServer(int limitMin, int bonusMin, long serverSeconds, const String &day);

String gameTimeDay();       // local "YYYY-MM-DD", or "" until the clock is set
bool gameTimeLimited();     // a parent has set a limit
long gameTimeRemaining();   // seconds left today, counting a session in progress
bool gameTimeUp();          // limited and nothing left

void gameTimeSessionStart();  // entering a game (or a room)
void gameTimeSessionEnd();    // back at the menus: add it up, save, report

// At the Games menu: shows "time's up" and returns false when games are
// over for today; shows the 5-minute warning first when it's close
bool gameTimeGate(SSD1306Wire &display);
// After a session that used up the last of today's time
void gameTimeAfterSession(SSD1306Wire &display);
// "12 min left" for the game list's title, or "" without a limit
String gameTimeLeftLabel();

// Background sync (net_worker.h): adds today's report to the batch when one
// is due (false if none), and applies the server's answer to it afterwards
bool gameTimeAddReport(NetBatch &batch);
void gameTimeApplyReport(const NetBatch &batch);

#endif
