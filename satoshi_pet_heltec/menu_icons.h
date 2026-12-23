#ifndef MENU_ICONS_H
#define MENU_ICONS_H

#include <Arduino.h>
#include "HT_SSD1306Wire.h"

// Pictures for the menu cards (runListMenu, menu_icons.cpp)
enum MenuIcon : uint8_t {
  MICON_NONE, MICON_FLAPPY, MICON_PICKLEBALL, MICON_CATCHER, MICON_SOLO, MICON_FRIENDS,
  MICON_JOIN, MICON_START, MICON_REPLAY, MICON_HOME, MICON_BACK, MICON_GAMES,
  MICON_EASY, MICON_MEDIUM, MICON_HARD, MICON_PONG, MICON_SATFIGHTER
};

// The picture for a menu label ("Solo", "Pickleball", "Back"...), or MICON_NONE
uint8_t menuIconFor(const char *label);
// Draws `icon` at time t (ms) in the 28 x 28 box at (x, y)
void drawMenuIcon(SSD1306Wire &display, uint8_t icon, int x, int y, unsigned long t);
// The whole menu screen with `selected` on the card (doesn't call display())
void drawMenuCard(SSD1306Wire &display, const char *title, const char *const *options, int count,
                  int selected, unsigned long t);
// The bottom row "Tap: next / Hold: ..." with a filling hold bar (doesn't
// call display())
void drawPressHints(SSD1306Wire &display, unsigned long t, const char *holdLabel);

#endif
