#ifndef NEW_GAMES_H
#define NEW_GAMES_H

// Pong (pong.cpp) and Sat Fighter (sat_fighter.cpp), solo against the
// computer (Sat Fighter: matches in a row, scored by the win streak). Both
// are hidden from the games menu until the server releases
// them (released_games.h). Each costs a game coin like the others, plays at
// the difficulty picked before it (Easy is practice: no leaderboard), ends on
// the shared game-over card (finishGameWithScore) and returns the happiness
// it gave, 0 if it wasn't played (not enough coins). The rules live in
// pong_logic.h and sat_fighter_logic.h, apart from the drawing and buttons,
// so a multiplayer version can reuse them.

#include <Arduino.h>
#include "HT_SSD1306Wire.h"

int handlePongGame(SSD1306Wire &display);
int handleSatFighterGame(SSD1306Wire &display);

#endif
