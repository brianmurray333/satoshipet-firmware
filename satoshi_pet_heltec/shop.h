#ifndef SHOP_H
#define SHOP_H

#include <Arduino.h>
#include "HT_SSD1306Wire.h"
#include "net_worker.h"
#include "pet_blob.h"

// The Shop menu sells food (pet_blob.cpp) and, after it, hats and
// accessories, all for pet coins; one accessory is worn at a time and a new
// one makes the pet happier. The server keeps what's owned and checks the
// coins and the price (ganamos lib/pet-shop).

// The worn item (a catalog id, "" for none) on the current pet, whose
// default-frame box has its top-left corner at (petX, petY). The Ambassador
// rosette shows a referral count: `referrals`, or the kid's own
// (ganamosConfig.referralCount) when it's -1.
// The feather (0.1.29) goes on top: feather -1 when the kid has it on
// (shopFeatherOn), 0 never, 1 always.
void drawWornItem(SSD1306Wire &d, const String &itemId, int petX, int petY, int referrals = -1, int feather = -1);
// "Feather in your cap" (feather_logic.h): the kid has it and has it on
bool shopFeatherOn();
// Where it goes (top-left) on the pet wearing itemId with its box at
// (petX, petY), and drawing it there (mask, then lit pixels)
void shopFeatherSpot(const String &itemId, int petX, int petY, int &fx, int &fy);
void shopDrawFeather(SSD1306Wire &d, int fx, int fy);
// How many px lower the pet stands so a tall hat fits on the screen (the
// pet's box at petX, petY; 0 for most items). Negative: how many px higher,
// so a long neck item (the Ambassador rosette) ends on the bottom row.
int shopWornDrop(const String &itemId, int petX, int petY);
// The pet in a 64x64 box at x0 on the bottom edge (state: a PetAnimationState;
// what it wears shows on the idle one); lift raises it. cx, cy: its middle.
// referrals: the rosette's number (-1: the kid's own)
// feather: as drawWornItem
void drawPetInBox(SSD1306Wire &d, int x0, int state, int frame, const String &wearing, int lift, int &cx, int &cy,
                  int referrals = -1, int feather = -1);

// Where the face is on the pet drawPetInBox(x0, ..., wearing, lift) draws:
// the head's middle, the eye row (the glasses' anchor), the top of the head,
// and whether it wears a hat or glasses
struct PetFace {
  int cx = 0, eye = 0, top = 0;
  bool hat = false, glasses = false;
};
PetFace shopFaceInBox(int x0, const String &wearing, int lift);
// How far that pet (lift 0) can be raised with it and its item all still on
// the screen
int shopHeadroom(const String &wearing);
// The same face in shopCompositePetFrame's picture (bw x bh) of `kind`
// wearing itemId
PetFace shopFaceInComposite(PetKind kind, const char *itemId, int bw, int bh);

// A pet of any kind wearing a shop item (or none), drawn into buf (bw x bh
// bytes, 1 = on): centred, standing on the bottom row (the versus screen;
// a long neck item lifts it so the item ends on the bottom row instead).
// referrals: the number on an Ambassador rosette (-1: not known, left blank)
// feather: with the feather on top (only ever the kid's own pet)
void shopCompositePet(PetKind kind, const char *itemId, uint8_t *buf, int bw, int bh, int referrals = -1,
                      bool feather = false);
// The same for frame `frame` of animation `state` (a PetAnimationState: 0 idle,
// 2 sad); the item stays where it sits on the first idle frame
void shopCompositePetFrame(PetKind kind, const char *itemId, int state, int frame, uint8_t *buf, int bw, int bh,
                           int referrals = -1, bool feather = false);

// The accessories in the Shop list (after the foods); first the Feather row
// once the kid has won it (a hold switches it on and off)
int shopItemCount();
const char *shopItemName(int i);
// The accessory's row on the right of the Shop list: its 48x48 picture
// (hop px up) and its price, or "Yours" / "On" once owned / worn
void drawShopItemPanel(SSD1306Wire &d, int i, int hop);
// Hold on an accessory: buy it (with a confirm), or put it on / take it off
void runShopItem(SSD1306Wire &d, int i);

// This month's new item (ganamosConfig.shopNew, from the check-in). Shop
// twinkles on the main menu until the Shop is opened (shopOpened(); kept in
// NVS), and a "New in the Shop!" alert plays once per item: shopNewArrived()
// from the check-in queues it, the main loop runs it when alerts may show.
void shopNewArrived(const String &id);
bool shopSparkleOnMenu();
void shopOpened();
bool shopAlertPending();
// The alert (about 5 s, chime and light); true when a press asked to open the Shop
bool runShopNewAlert(SSD1306Wire &d);

// Forget the kid's shop data kept on the pet (what's owned, the month's
// item seen, a revive waiting for its answer): factory reset, or the server
// unpaired the pet, so none of it carries over to whoever pairs it next
void shopClearLocal();

// Revive a fainted pet: the server takes 100 pet coins. Returns the HTTP
// status (0 = no answer: offline or timed out); on 200 coinsOut is the kid's
// coins after it. The revive id is kept until the server gives a final
// answer, so asking again after a lost reply can't charge twice.
int shopRevive(int &coinsOut, NetIdleFn idle, void *ctx);

#endif
