#ifndef SHOP_H
#define SHOP_H

#include <Arduino.h>
#include "HT_SSD1306Wire.h"

// The Shop menu sells food (pet_blob.cpp) and, after it, hats and
// accessories bought with the kid's sats, one worn at a time. Every
// accessory purchase is a donation to bitcoin developers (the server records
// it; ganamos lib/pet-shop). The server owns prices and balances.

// The worn item (a catalog id, "" for none) on the current pet, whose
// default-frame box has its top-left corner at (petX, petY)
void drawWornItem(SSD1306Wire &d, const String &itemId, int petX, int petY);

// The accessories in the Shop list (after the foods)
int shopItemCount();
const char *shopItemName(int i);
// The accessory's row on the right of the Shop list: its 48x48 picture
// (hop px up) and its price, or "Yours" / "On" once owned / worn
void drawShopItemPanel(SSD1306Wire &d, int i, int hop);
// Hold on an accessory: buy it (with a confirm), or put it on / take it off
void runShopItem(SSD1306Wire &d, int i);

#endif
