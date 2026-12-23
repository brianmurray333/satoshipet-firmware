#ifndef RELEASED_GAMES_H
#define RELEASED_GAMES_H

// Games that ship hidden and appear once the server releases them (Pong and
// Sat Fighter), and the one-time "New game!" alert for each. The rules are in
// released_games_logic.h.
//
// The check-in (GET /api/device/config) carries `releasedGames`, an array of
// game ids such as ["pong","satfighter"]; config.cpp turns it into a bit
// mask and calls releasedGamesApply(). The last mask is kept in flash, so the
// games stay in the menu offline and after a restart. The ids already
// announced are kept in flash too, so each game is announced once.

#include <Arduino.h>
#include "HT_SSD1306Wire.h"
#include "released_games_logic.h"

// The released games (RG_* bits), loaded from flash on first use
uint8_t releasedGamesMask();
// From the check-in: saved to flash when it changed. A game the server takes
// back disappears from the menu again (its announcement stays done).
void releasedGamesApply(uint8_t mask);
// Whether a game (PetGame) is in the menu: the first three always are
bool gameReleased(uint8_t petGame);

// The next game to announce (an RG_* bit), 0 for none
uint8_t newGameWaiting();
// Called every loop with whether the screen is asleep: after one "New game!"
// the next waits for the screen to have slept (one per wake)
bool newGameSleptSinceLast(bool screenAsleep);
// The alert for the next game (about 5 s, chime and light; a press ends it).
// Marks it announced before it plays, so it shows once even if skipped.
void runNewGameAlert(SSD1306Wire &d);

// Forget both lists (factory reset, or the server unpaired the pet): the
// next owner gets the alerts again
void releasedGamesClearLocal();

#endif
