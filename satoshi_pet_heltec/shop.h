#ifndef SHOP_H
#define SHOP_H

#include <Arduino.h>
#include "HT_SSD1306Wire.h"

// "Hats & more": hats and accessories bought with the kid's sats, one worn at
// a time. Every purchase is a donation to bitcoin developers (the server
// records it; ganamos lib/pet-shop). The server owns the list and prices.

// The worn item (a catalog id, "" for none) on the current pet, whose
// default-frame box has its top-left corner at (petX, petY)
void drawWornItem(SSD1306Wire &d, const String &itemId, int petX, int petY);

// A small top hat for the shop's card in the food list, centred on (cx, cy)
void drawShopIcon(SSD1306Wire &d, int cx, int cy);

// The shop: fetches the list, tap = next item, hold = buy / wear / take off.
// Blocks until Back or 30 s without a press.
void runPetShop(SSD1306Wire &d);

#endif
