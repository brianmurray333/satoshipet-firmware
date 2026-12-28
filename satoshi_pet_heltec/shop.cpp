// The pet shop (see shop.h). Talks to /api/device/shop, /buy and /wear with
// the device secret; the server checks every price and balance.

#include "shop.h"
#include <ArduinoJson.h>
#include <WiFi.h>
#include <esp_task_wdt.h>
#include "config.h"
#include "net_worker.h"
#include "hold_press.h"
#include "sound.h"
#include "ui_bits.h"
#include "pet_blob.h"
#include "shop_items.h"
#include "shop_icons.h"
#include "shop_monthly.h"
#include "referral_logic.h"
#include "feather_logic.h"
#include <Preferences.h>
#include <utility>

extern bool anyButtonDown();
extern void playMenuSelectTone();
extern void playButtonChirp();
extern bool wifiReady();
extern int getLocalCoins();
extern void setLocalCoins(int coins);
extern const uint8_t *petStateFrame(int state, int index, int &w, int &h);
extern PetKind petKindNow();

static const ShopItemArt *artFor(const char *id) {
  for (int i = 0; i < SHOP_ITEM_ART_COUNT; i++)
    if (strcmp(SHOP_ITEM_ART[i].id, id) == 0) return &SHOP_ITEM_ART[i];
  for (int i = 0; i < MONTHLY_COUNT; i++)
    if (strcmp(MONTHLY_ART[i].id, id) == 0) return &MONTHLY_ART[i];
  return nullptr;
}

static const unsigned char *iconFor(const char *id) {
  for (int i = 0; i < SHOP_ICON_COUNT; i++)
    if (strcmp(SHOP_ICONS[i].id, id) == 0) return SHOP_ICONS[i].bits;
  for (int i = 0; i < MONTHLY_COUNT; i++)
    if (strcmp(MONTHLY_ICONS[i].id, id) == 0) return MONTHLY_ICONS[i].bits;
  return nullptr;
}

// The starters, always in the Shop (ganamos lib/pet-shop/catalog.ts
// STARTER_ITEMS). Other items in shop_icons.h are retired: listed only for a
// kid who owns one, so it can still be worn.
static const char *const STARTERS[] = {"party", "bowtie", "shades", "wizard", "crown"};
static const int MONTHLY_WINDOW = 6;

// ---- where things go on the pet, measured from its first idle frame ----

// first: the pet's top drawn row; earX, earY: the tip of its right ear (WEAR_EAR)
struct PetAnchors { int w, h, cx, top, eye, neck, bottom, first, earX, earY; };

static PetAnchors measureAnchors(const uint8_t *f, int w, int h, PetKind k) {
  PetAnchors a;
  int rb = (w + 7) >> 3;
  auto on = [&](int x, int y) { return (pgm_read_byte(f + y * rb + (x >> 3)) >> (x & 7)) & 1; };
  int minx = w, maxx = 0, maxy = 0, miny = h;
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++)
      if (on(x, y)) { minx = min(minx, x); maxx = max(maxx, x); maxy = max(maxy, y); miny = min(miny, y); }
  int cx = (minx + maxx + 1) / 2;
  int top = h;  // top of the head over the middle (between the ears)
  for (int y = 0; y < h && top == h; y++)
    for (int x = cx - 3; x <= cx + 3; x++)
      if (x >= 0 && x < w && on(x, y)) { top = y; break; }
  float eyeAt = 0.40f;
  if (k == PET_OWL) eyeAt = 0.30f;
  else if (k == PET_BUNNY) eyeAt = 0.42f;   // 0.55 put glasses below its eyes (0.1.29)
  else if (k == PET_DOG) eyeAt = 0.36f;
  else if (k == PET_FOX || k == PET_BEAR || k == PET_SQUIRREL) eyeAt = 0.42f;
  a.w = w;
  a.h = h;
  a.cx = cx;
  a.top = top;
  a.bottom = maxy;   // the lowest drawn row (rows under it are blank)
  a.first = miny;    // the highest (an ear tip)
  a.eye = top + (int)roundf((maxy - top) * eyeAt);
  // The owl has a body under its head: neck things go under the head
  a.neck = k == PET_OWL ? top + (int)roundf((maxy - top) * 0.55f) : maxy;
  // The right ear (0.1.29, WEAR_EAR): the first row with anything from
  // cx + 6 rightwards, and the middle of what's there. No ears (the turtle):
  // the top right of the head.
  a.earX = cx + 12;
  a.earY = top;
  for (int y = 0; y < h; y++) {
    int l = w, r = -1;
    for (int x = cx + 6; x < w; x++)
      if (x >= 0 && on(x, y)) { l = min(l, x); r = max(r, x); }
    if (r >= 0) {
      a.earX = (l + r + 1) / 2;
      a.earY = y;
      break;
    }
  }
  return a;
}

static PetAnchors anchorsNow() {
  static const uint8_t *cachedFor = nullptr;
  static PetAnchors a;
  int w, h;
  const uint8_t *f = petStateFrame(0, 0, w, h);
  if (f == cachedFor) return a;
  cachedFor = f;
  a = measureAnchors(f, w, h, petKindNow());
  return a;
}

static bool isAmbassador(const char *id) { return id && strcmp(id, SHOP_AMBASSADOR_ID) == 0; }

// The kid's referral count, on their rosette (config referralCount)
static int ownReferrals() { return max(0, ganamosConfig.referralCount); }

// Clear the mask, then draw the item's pixels (it covers the pet behind it).
// The Ambassador rosette then gets its number (referrals < 0: left blank,
// for a pet whose count isn't known)
static void drawArt(SSD1306Wire &d, const ShopItemArt &art, int x, int y, int referrals) {
  int rb = (art.w + 7) >> 3;
  for (int pass = 0; pass < 2; pass++) {
    const uint8_t *bits = pass == 0 ? art.mask : art.on;
    d.setColor(pass == 0 ? BLACK : WHITE);
    for (int j = 0; j < art.h; j++) {
      int py = y + j;
      if (py < 0 || py > 63) continue;
      for (int i = 0; i < art.w; i++) {
        int px = x + i;
        if (px < 0 || px > 127) continue;
        if ((pgm_read_byte(bits + j * rb + (i >> 3)) >> (i & 7)) & 1) d.setPixel(px, py);
      }
    }
  }
  d.setColor(WHITE);
  if (isAmbassador(art.id) && referrals >= 0)
    ambDrawCount(referrals, x + AMB_WIN_X, y + AMB_WIN_Y, [&](int px, int py) {
      if (px >= 0 && px <= 127 && py >= 0 && py <= 63) d.setPixel(px, py);
    });
}

static void artPosition(const ShopItemArt &art, const PetAnchors &a, int petX, int petY, int &x, int &y) {
  if (art.wear == WEAR_EAR) {   // at the base of the right ear, where it meets the head
    x = petX + a.earX - 3 - art.w / 2 + art.dx;
    y = petY + a.top + 1 - art.h / 2 + art.dy;
    return;
  }
  x = petX + a.cx - art.w / 2 + art.dx;
  if (art.wear == WEAR_HEAD) y = petY + a.top - art.h + 4 + art.dy;   // dy: 0.1.29 (all older ones 0)
  else if (art.wear == WEAR_EYES) y = petY + a.eye - 5 + art.dy;
  else y = petY + a.neck + art.dy;
}

// The item's first row with anything in it (a hat's tip)
static int artFirstRow(const ShopItemArt &art) {
  int rb = (art.w + 7) >> 3;
  for (int j = 0; j < art.h; j++)
    for (int i = 0; i < art.w; i++)
      if ((pgm_read_byte(art.mask + j * rb + (i >> 3)) >> (i & 7)) & 1) return j;
  return art.h;
}

// The item's last row with anything in it (a ribbon's end)
static int artLastRow(const ShopItemArt &art) {
  int rb = (art.w + 7) >> 3;
  for (int j = art.h - 1; j >= 0; j--)
    for (int i = 0; i < art.w; i++)
      if ((pgm_read_byte(art.mask + j * rb + (i >> 3)) >> (i & 7)) & 1) return j;
  return -1;
}

// A tall hat on a tall pet would reach above the screen (the party hat's
// pom-pom was cut off). The pet then stands lower: into the blank rows under
// it, and at most 2 px of its feet. Whatever is still too tall sits lower on
// the head (drawWornItem), so the whole item always shows.
// A long neck item (liftsPet: the Ambassador rosette) that would hang below
// the bottom row (floorY: 63 on the screen) lifts the pet instead (a
// negative drop): just enough, and never so far that the top of the pet (an
// ear tip) goes above row 0.
static const int SHOP_FEET_HIDDEN_MAX = 2;
static int wornDrop(const ShopItemArt &art, const PetAnchors &a, int petX, int petY, int floorY = 63) {
  int x, y;
  artPosition(art, a, petX, petY, x, y);
  int over = -(y + artFirstRow(art));
  if (over > 0) return min(over, a.h - 1 - a.bottom + SHOP_FEET_HIDDEN_MAX);
  if (art.wear != WEAR_NECK || !art.liftsPet) return 0;
  int under = y + artLastRow(art) - floorY;
  if (under <= 0) return 0;
  return -min(under, max(0, petY + a.first));
}

int shopWornDrop(const String &itemId, int petX, int petY) {
  if (!itemId.length()) return 0;
  const ShopItemArt *art = artFor(itemId.c_str());
  return art ? wornDrop(*art, anchorsNow(), petX, petY) : 0;
}

// ---- the feather (0.1.29, feather_logic.h): a layer after the worn item ----

bool shopFeatherOn() { return featherShown(ganamosConfig.feather); }

// Where the feather goes on the pet wearing `art` (or nothing) with its box
// at (petX, petY), in a picture maxX wide. clampItem: the item was kept on
// the screen (drawWornItem's rule), so the feather follows it there.
static void featherSpot(const ShopItemArt *art, const PetAnchors &a, int petX, int petY, int maxX, bool clampItem,
                        int &fx, int &fy) {
  bool head = art && art->wear == WEAR_HEAD;
  int x = 0, y = 0;
  if (head) {
    artPosition(*art, a, petX, petY, x, y);
    if (clampItem) y = max(y, -artFirstRow(*art));
  }
  featherPlace(head, x, y, head ? art->w : 0, head ? art->h : 0, petX, petY, a.top, a.cx, maxX, fx, fy);
}

// Mask first, then the lit pixels, like every worn item: put(x, y, on)
template <typename Put>
static void featherPixels(int fx, int fy, Put put) {
  const int rb = (FEATHER_W + 7) >> 3;
  for (int pass = 0; pass < 2; pass++) {
    const uint8_t *bits = pass == 0 ? FEATHER_MASK : FEATHER_ON;
    for (int j = 0; j < FEATHER_H; j++)
      for (int i = 0; i < FEATHER_W; i++)
        if ((pgm_read_byte(bits + j * rb + (i >> 3)) >> (i & 7)) & 1) put(fx + i, fy + j, pass);
  }
}

void shopDrawFeather(SSD1306Wire &d, int fx, int fy) {
  featherPixels(fx, fy, [&](int x, int y, int on) {
    if (x < 0 || x > 127 || y < 0 || y > 63) return;
    d.setColor(on ? WHITE : BLACK);
    d.setPixel(x, y);
  });
  d.setColor(WHITE);
}

void shopFeatherSpot(const String &itemId, int petX, int petY, int &fx, int &fy) {
  const ShopItemArt *art = itemId.length() ? artFor(itemId.c_str()) : nullptr;
  featherSpot(art, anchorsNow(), petX, petY, 127, true, fx, fy);
}

void shopCompositePet(PetKind kind, const char *itemId, uint8_t *buf, int bw, int bh, int referrals, bool feather) {
  shopCompositePetFrame(kind, itemId, 0, 0, buf, bw, bh, referrals, feather);
}

void shopCompositePetFrame(PetKind kind, const char *itemId, int state, int frame, uint8_t *buf, int bw, int bh,
                           int referrals, bool feather) {
  extern const uint8_t *petKindFrame(PetKind kind, int index, int &w, int &h);
  extern const uint8_t *petKindStateFrame(PetKind kind, int state, int index, int &w, int &h);
  memset(buf, 0, bw * bh);
  auto put = [&](int x, int y, uint8_t v) { if (x >= 0 && x < bw && y >= 0 && y < bh) buf[y * bw + x] = v; };
  // The item sits where it does on the first idle frame (so it doesn't jump
  // between frames); the frame itself stands on the bottom row, centred
  int w0, h0;
  const uint8_t *f0 = petKindFrame(kind, 0, w0, h0);
  int w, h;
  const uint8_t *f = petKindStateFrame(kind, state, frame, w, h);
  const ShopItemArt *art = itemId && itemId[0] ? artFor(itemId) : nullptr;
  PetAnchors a0 = measureAnchors(f0, w0, h0, kind);
  // A long neck item (the rosette) lifts the pet so it ends on the bottom row
  int lift = art ? -min(0, wornDrop(*art, a0, (bw - w0) / 2, bh - h0, bh - 1)) : 0;
  int rb = (w + 7) >> 3, px = (bw - w) / 2, py = bh - h - lift;
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++)
      if ((pgm_read_byte(f + y * rb + (x >> 3)) >> (x & 7)) & 1) put(px + x, py + y, 1);
  int boxX = (bw - w0) / 2, boxY = bh - h0 - lift;
  if (art) {   // none, or an item this firmware can't draw: nothing
    int x, y;
    artPosition(*art, a0, boxX, boxY, x, y);
    int irb = (art->w + 7) >> 3;
    for (int pass = 0; pass < 2; pass++) {
      const uint8_t *bits = pass == 0 ? art->mask : art->on;
      for (int j = 0; j < art->h; j++)
        for (int i = 0; i < art->w; i++)
          if ((pgm_read_byte(bits + j * irb + (i >> 3)) >> (i & 7)) & 1) put(x + i, y + j, pass);
    }
    if (isAmbassador(art->id) && referrals >= 0)
      ambDrawCount(referrals, x + AMB_WIN_X, y + AMB_WIN_Y, [&](int cx, int cy) { put(cx, cy, 1); });
  }
  if (feather) {
    int fx, fy;
    featherSpot(art, a0, boxX, boxY, bw - 1, false, fx, fy);
    featherPixels(fx, fy, [&](int x, int y, int on) { put(x, y, on); });
  }
}

void drawWornItem(SSD1306Wire &d, const String &itemId, int petX, int petY, int referrals, int feather) {
  const ShopItemArt *art = itemId.length() ? artFor(itemId.c_str()) : nullptr;   // null: none, or one this firmware can't draw
  PetAnchors a = anchorsNow();
  if (art) {
    int x, y;
    artPosition(*art, a, petX, petY, x, y);
    y = max(y, -artFirstRow(*art));   // never above the screen: lower on the head
    drawArt(d, *art, x, y, referrals < 0 ? ownReferrals() : referrals);
  }
  if (feather < 0 ? shopFeatherOn() : feather > 0) {
    int fx, fy;
    featherSpot(art, a, petX, petY, 127, true, fx, fy);
    shopDrawFeather(d, fx, fy);
  }
}


// The pet in a 64x64 box at x0, standing on the bottom edge as on the home
// screen (for "New me!"): animation `state` frame `frame`, wearing `wearing`
// when it's the idle animation (home doesn't draw it on the sad face either).
// lift raises it (a little hop). Gives back the pet's middle (cx, cy).
void drawPetInBox(SSD1306Wire &d, int x0, int state, int frame, const String &wearing, int lift, int &cx, int &cy,
                  int referrals, int feather) {
  PetAnchors a = anchorsNow();
  int petX = x0 + (64 - a.w) / 2;
  int petY = 64 - a.h + shopWornDrop(wearing, petX, 64 - a.h) - lift;
  int w, h;
  const uint8_t *f = petStateFrame(state, frame, w, h);
  d.drawXbm(petX + (a.w - w) / 2, petY + a.h - h, w, h, f);   // sad sprites can be a little bigger
  if (state == 0) drawWornItem(d, wearing, petX, petY, referrals, feather);
  cx = petX + a.cx;
  cy = petY + (a.top + a.h) / 2;
}

// Where the pet's face is (0.1.32, the "game on" brows of rank_drop.cpp), as
// drawPetInBox places it
PetFace shopFaceInBox(int x0, const String &wearing, int lift) {
  PetAnchors a = anchorsNow();
  int petX = x0 + (64 - a.w) / 2;
  int petY = 64 - a.h + shopWornDrop(wearing, petX, 64 - a.h) - lift;
  const ShopItemArt *art = wearing.length() ? artFor(wearing.c_str()) : nullptr;
  PetFace f;
  f.cx = petX + a.cx;
  f.eye = petY + a.eye;
  f.top = petY + a.top;
  f.hat = art && art->wear == WEAR_HEAD;
  f.glasses = art && art->wear == WEAR_EYES;
  return f;
}

// How far drawPetInBox's pet (lift 0) can be raised with all of it and its
// item still on the screen (a "lift" that puts its top on row 0)
int shopHeadroom(const String &wearing) {
  PetAnchors a = anchorsNow();
  int petX = (64 - a.w) / 2;
  int petY = 64 - a.h + shopWornDrop(wearing, petX, 64 - a.h);
  int top = petY + a.first;
  const ShopItemArt *art = wearing.length() ? artFor(wearing.c_str()) : nullptr;
  if (art) {
    int x, y;
    artPosition(*art, a, petX, petY, x, y);
    top = min(top, y + artFirstRow(*art));
  }
  return max(0, top);
}

// The same in shopCompositePetFrame's picture (bw x bh)
PetFace shopFaceInComposite(PetKind kind, const char *itemId, int bw, int bh) {
  extern const uint8_t *petKindFrame(PetKind kind, int index, int &w, int &h);
  int w0, h0;
  const uint8_t *f0 = petKindFrame(kind, 0, w0, h0);
  PetAnchors a0 = measureAnchors(f0, w0, h0, kind);
  const ShopItemArt *art = itemId && itemId[0] ? artFor(itemId) : nullptr;
  int lift = art ? -min(0, wornDrop(*art, a0, (bw - w0) / 2, bh - h0, bh - 1)) : 0;
  int boxY = bh - h0 - lift;
  PetFace f;
  f.cx = (bw - w0) / 2 + a0.cx;
  f.eye = boxY + a0.eye;
  f.top = boxY + a0.top;
  f.hat = art && art->wear == WEAR_HEAD;
  f.glasses = art && art->wear == WEAR_EYES;
  return f;
}

// How far down the pet must stand (in its box at petY 0) so the item's top
// shows: a hat (with its dy) on the head, a bow on the ear
static int roomAbove(const ShopItemArt *art, const PetAnchors &a) {
  if (!art) return 0;
  if (art->wear == WEAR_HEAD) return max(0, art->h - 4 - art->dy - a.top);
  if (art->wear == WEAR_EAR) {
    int x, y;
    artPosition(*art, a, 0, 0, x, y);
    return max(0, -(y + artFirstRow(*art)));
  }
  return 0;
}

// The pet wearing `id` in a 64x64 box at x0: as low as fits a hat on top (a
// hat too tall even then: lower still, as on the home screen); the feather
// too when it's on
static void drawPetWearing(SSD1306Wire &d, const char *id, int x0, unsigned long t) {
  PetAnchors a = anchorsNow();
  const ShopItemArt *art = id && id[0] ? artFor(id) : nullptr;
  int above = roomAbove(art, a);
  int petX = x0 + (64 - a.w) / 2;
  int petY = min(64 - a.h, above);
  if (art && above > 64 - a.h) petY = 64 - a.h + wornDrop(*art, a, petX, 64 - a.h);
  if (art && art->liftsPet) petY += min(0, wornDrop(*art, a, petX, petY));   // a long neck item: higher
  int w, h;
  const uint8_t *f = petStateFrame(0, (t % 3200) > 3000 ? 3 : 0, w, h);   // a blink now and then
  d.drawXbm(petX, petY + a.h - h, w, h, f);
  if (art) {
    int x, y;
    artPosition(*art, a, petX, petY, x, y);
    y = max(y, -artFirstRow(*art));
    drawArt(d, *art, x, y, ownReferrals());
  }
  if (shopFeatherOn()) {
    int fx, fy;
    featherSpot(art, a, petX, petY, 127, true, fx, fy);
    shopDrawFeather(d, fx, fy);
  }
}

// ---- the list, from the server ----

// Room for everything a kid could own (every item this firmware draws) as
// well as what's for sale (0.1.29: about 11 at once, weekly items and the
// starters). If a server ever sends more than fits, owned items come first:
// a kid never loses one from the list. 24 bytes each.
static const int SHOP_MAX_ITEMS = 80;
static const int SHOP_RESPONSE_MAX = 8192;   // the shop's answer with all of them
struct ShopEntry { char id[16]; int price; bool owned; };
static ShopEntry shopItems[SHOP_MAX_ITEMS];
static int shopCount = 0;
static String shopWearing;
static long shopBalance = 0;
static String saleIds;   // what the server sells now, ",id:price,", for the list (kept in NVS)
static void saveSale();

// Fills the list from a shop response ({items, owned, wearing, balance}):
// first every owned item this firmware can draw (with its price when it's
// for sale), then the rest of what's for sale while there's room
static bool parseShopState(const String &body) {
  JsonDocument doc;
  if (deserializeJson(doc, body) || !(doc["success"] | false)) return false;
  shopCount = 0;
  auto find = [](const char *id) {
    for (int i = 0; i < shopCount; i++)
      if (strcmp(shopItems[i].id, id) == 0) return i;
    return -1;
  };
  auto add = [&](const char *id, int price, bool owned) {
    if (shopCount >= SHOP_MAX_ITEMS || strlen(id) >= sizeof(shopItems[0].id)) return;
    ShopEntry &e = shopItems[shopCount++];
    strlcpy(e.id, id, sizeof(e.id));
    e.price = price;
    e.owned = owned;
  };
  JsonArrayConst items = doc["items"].as<JsonArrayConst>();
  auto saleprice = [&](const char *id) {
    for (JsonObjectConst it : items)
      if (strcmp(it["id"] | "", id) == 0) return (int)(it["price"] | 0);
    return 0;   // owned but no longer sold (retired, or past its window): still the kid's, to wear
  };
  for (JsonVariantConst o : doc["owned"].as<JsonArrayConst>()) {
    const char *id = o | "";
    if (artFor(id) && find(id) < 0) add(id, saleprice(id), true);
  }
  String sale = ",";
  for (JsonObjectConst it : items) {
    const char *id = it["id"] | "";
    if (!artFor(id)) continue;           // only what this firmware can draw
    if (isAmbassador(id)) continue;      // never sold: only ever in "owned" (a referral earns it)
    int price = it["price"] | 0;
    sale += String(id) + ":" + String(price) + ",";
    if (find(id) < 0) add(id, price, false);
  }
  if (sale != saleIds) {
    saleIds = sale;
    saveSale();
  }
  shopWearing = doc["wearing"].is<const char *>() ? String(doc["wearing"].as<const char *>()) : String("");
  shopBalance = doc["coins"] | 0L;
  ganamosConfig.wearing = shopWearing;   // the home screen draws it right away
  return true;
}

static void shopRequest(NetRequest &req, const char *path, const String *body) {
  req.path = String(path) + "?deviceId=" + ganamosConfig.deviceId;
  req.post = body != nullptr;
  if (body) req.body = *body;
  req.tag = NET_TAG_OTHER;
  req.timeoutMs = 10000;
  req.maxResponse = SHOP_RESPONSE_MAX;
  req.freshConnection = true;   // never retried: a buy must not go twice
  netAddIdentity(req);
  req.header("X-Device-Secret", gameSecret());
}

// ---- screens ----

static void message(SSD1306Wire &d, const char *title, const char *line1, const char *line2, unsigned long t) {
  d.clear();
  drawPetWearing(d, shopWearing.c_str(), 0, t);
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  d.setFont(ArialMT_Plain_16);
  d.drawString(96, 4, title);
  d.setFont(ArialMT_Plain_10);
  if (line1) d.drawString(96, 28, line1);
  if (line2) d.drawString(96, 40, line2);
  d.display();
}

static void showFor(SSD1306Wire &d, unsigned long ms, const char *title, const char *line1, const char *line2) {
  holdPressSwallow();
  for (unsigned long st = millis(); millis() - st < ms;) {
    esp_task_wdt_reset();
    soundUpdate();
    message(d, title, line1, line2, millis());
    if (holdPressUpdate(anyButtonDown()) != PRESS_NONE) break;   // a press skips it
    delay(40);
  }
  holdPressSwallow();
}

static bool waitIdle(void *ctx, unsigned long t) {
  static unsigned long drawnAt = 0;
  if (t < drawnAt || t - drawnAt >= 60) {
    drawnAt = t;
    SSD1306Wire &d = *(SSD1306Wire *)ctx;
    d.clear();
    d.setTextAlignment(TEXT_ALIGN_CENTER);
    d.setFont(ArialMT_Plain_16);
    d.drawString(64, 16, "Shop");
    for (int k = 0; k < 3; k++)
      if ((t / 250) % 4 > (unsigned)k) d.fillCircle(52 + k * 12, 44, 2);
    d.display();
  }
  soundUpdate();
  return true;
}

// Bottom-right hints in the 62 px beside the pet: a hold bar and a tap dot
static void sideHints(SSD1306Wire &d, unsigned long t, const char *hold, const char *tap) {
  d.setFont(ArialMT_Plain_10);
  d.setTextAlignment(TEXT_ALIGN_LEFT);
  int fill = (int)((t % 1600) * 10 / 1600);
  d.drawRect(66, 41, 12, 6);
  d.fillRect(67, 42, fill, 4);
  d.drawString(81, 38, hold);
  d.fillCircle(72, 57, 2);
  d.drawCircle(72, 57, 4);
  d.drawString(81, 51, tap);
}

// How much happier a new accessory makes the pet: more for the dearer ones
static int happinessFor(int price) { return min(30, 10 + price / 100); }

// "Buy for 500 coins? +15 happy": hold = yes, tap or 10 s = no
static bool confirmBuy(SSD1306Wire &d, const ShopEntry &e) {
  holdPressSwallow();
  unsigned long opened = millis(), drawnAt = 0;
  while (millis() - opened < 10000) {
    esp_task_wdt_reset();
    soundUpdate();
    PressEvent ev = holdPressUpdate(anyButtonDown());
    if (ev == PRESS_HOLD) return true;
    if (ev == PRESS_TAP) return false;
    if (millis() - drawnAt >= 60) {
      drawnAt = millis();
      unsigned long t = drawnAt - opened;
      d.clear();
      drawPetWearing(d, e.id, 0, t);
      d.setTextAlignment(TEXT_ALIGN_LEFT);
      d.setFont(ArialMT_Plain_10);
      d.drawString(66, 0, "Buy for");
      uiCoin(d, 71, 19);
      d.drawString(79, 12, uiCommas(e.price) + "?");
      d.drawString(66, 24, "+" + String(happinessFor(e.price)) + " happy");
      sideHints(d, t, "Yes", "No");
      holdPressDrawBar(d, false);
      d.display();
    } else {
      holdPressDrawBar(d);
    }
    delay(5);
  }
  return false;
}

static void newPurchaseId(char out[37]) {
  uint8_t id[16];
  for (int i = 0; i < 16; i += 4) {
    uint32_t r = esp_random();
    memcpy(id + i, &r, 4);
  }
  id[6] = (id[6] & 0x0F) | 0x40;
  id[8] = (id[8] & 0x3F) | 0x80;
  static const char hex[] = "0123456789abcdef";
  int p = 0;
  for (int i = 0; i < 16; i++) {
    if (i == 4 || i == 6 || i == 8 || i == 10) out[p++] = '-';
    out[p++] = hex[id[i] >> 4];
    out[p++] = hex[id[i] & 0x0F];
  }
  out[p] = 0;
}

static void celebrate(SSD1306Wire &d, const char *id, int happy) {
  extern void playSatsEarnedSound();
  playSatsEarnedSound();
  holdPressSwallow();
  for (unsigned long st = millis(), t = 0; (t = millis() - st) < 3200; delay(40)) {
    esp_task_wdt_reset();
    soundUpdate();
    d.clear();
    drawPetWearing(d, id, 0, t);
    static const int8_t SX[4] = {4, 56, 8, 58}, SY[4] = {8, 12, 44, 46};
    for (int k = 0; k < 4; k++)
      if (((t / 150) + k) % 3) uiSpark(d, SX[k], SY[k], 1 + ((t / 300) + k) % 2);
    d.setTextAlignment(TEXT_ALIGN_CENTER);
    d.setFont(ArialMT_Plain_16);
    d.drawString(96, 2, "Yours!");
    d.setFont(ArialMT_Plain_10);
    d.drawString(96, 26, "Looking good!");
    d.drawString(96, 38, "+" + String(happy) + " happy");
    d.display();
    if (t > 800 && holdPressUpdate(anyButtonDown()) != PRESS_NONE) break;
  }
  holdPressSwallow();
}

static void buy(SSD1306Wire &d, ShopEntry &e) {
  if (isAmbassador(e.id)) return;   // never sold (parseShopState leaves it out of the items)
  // A fainted pet only comes back with a revive (an item would cheer it up)
  if (petFainted()) {
    showFor(d, 3000, "Fainted!", "Revive it first", nullptr);
    return;
  }
  // Coins, like food: say so before asking the server
  if (getLocalCoins() < e.price) {
    showNotEnoughCoins(d, e.price, getLocalCoins());
    holdPressSwallow();
    return;
  }
  if (!confirmBuy(d, e)) return;
  playMenuSelectTone();
  char purchaseId[37];
  newPurchaseId(purchaseId);
  JsonDocument doc;
  doc["itemId"] = e.id;
  doc["purchaseId"] = purchaseId;
  String body;
  serializeJson(doc, body);
  NetRequest req;
  shopRequest(req, "/api/device/shop/buy", &body);
  netRunAndWait(req, 20000, waitIdle, &d);
  if (req.code == 200 && parseShopState(req.response)) {
    // The server took the coins; take them here too (the next sync agrees)
    setLocalCoins(max(0, getLocalCoins() - e.price));
    int happy = happinessFor(e.price);
    petStats.happiness = min(100, petStats.happiness + happy);
    savePetStats();
    celebrate(d, e.id, happy);
  } else if (req.code == 402) {
    showFor(d, 3000, "Not yet!", "Need more coins", "Do a job first");
  } else if (req.code == 409) {
    showFor(d, 2500, "Already", "yours!", nullptr);
  } else {
    showFor(d, 2500, "Oops!", "Couldn't buy", "Try again soon");
  }
}

static void toggleWear(SSD1306Wire &d, const ShopEntry &e) {
  bool takeOff = shopWearing == e.id;
  JsonDocument doc;
  if (takeOff) doc["itemId"] = nullptr;
  else doc["itemId"] = e.id;
  String body;
  serializeJson(doc, body);
  NetRequest req;
  shopRequest(req, "/api/device/shop/wear", &body);
  netRunAndWait(req, 15000, waitIdle, &d);
  if (req.code != 200 || !parseShopState(req.response)) showFor(d, 2500, "Oops!", "Couldn't change", "Try again soon");
  else playMenuSelectTone();
}

// ---- reviving a fainted pet ----

// Kept until the server answers for good (200, or a refusal), in case the
// reply to a revive that went through is lost
static char pendingId[37] = "";

int shopRevive(int &coinsOut, NetIdleFn idle, void *ctx) {
  coinsOut = getLocalCoins();
  if (WiFi.status() != WL_CONNECTED) return 0;
  if (!pendingId[0]) newPurchaseId(pendingId);
  JsonDocument doc;
  doc["reviveId"] = pendingId;
  String body;
  serializeJson(doc, body);
  NetRequest req;
  shopRequest(req, "/api/device/pet/revive", &body);
  netRunAndWait(req, 20000, idle, ctx);
  int code = req.code;
  if (code == 200 || code == 402) {
    JsonDocument res;
    if (!deserializeJson(res, req.response) && res["coins"].is<int>()) coinsOut = max(0, res["coins"].as<int>());
  }
  if (code >= 200 && code < 500 && code != 429 && code != 408) pendingId[0] = 0;   // a final answer
  return code > 0 ? code : 0;
}

// ---- the list in the Shop menu ----

// Prices shown before the server has been asked (the server's list wins;
// keep in step with ganamos lib/pet-shop/catalog.ts)
static int defaultPrice(const char *id) {
  static const struct { const char *id; int price; } P[] = {
    {"tophat", 500}, {"crown", 2000}, {"party", 300}, {"beanie", 400}, {"cowboy", 700},
    {"wizard", 800}, {"shades", 600}, {"heartglasses", 600}, {"bowtie", 350}, {"scarf", 450},
  };
  for (auto &p : P) if (strcmp(p.id, id) == 0) return p.price;
  // Monthly items, and the weekly ones (0.1.29) until the server says
  if (artFor(id)) return 800;
  return 0;
}

// What the kid owns, from the last shop answer (kept in NVS for the list)
static bool ownedLoaded = false;
static String ownedIds;   // ",tophat,crown,"
static void loadOwned() {
  if (ownedLoaded) return;
  ownedLoaded = true;
  Preferences p;
  p.begin("sp-shop", true);
  ownedIds = p.getString("owned", "");
  p.end();
}
static void saveOwned() {
  String ids = ",";
  for (int i = 0; i < shopCount; i++) if (shopItems[i].owned) ids += String(shopItems[i].id) + ",";
  if (ids == ownedIds) return;
  ownedIds = ids;
  Preferences p;
  p.begin("sp-shop", false);
  p.putString("owned", ownedIds);
  p.end();
}
static bool isOwned(const char *id) {
  loadOwned();
  if (ownedIds.indexOf(String(",") + id + ",") >= 0) return true;
  // The rosette comes with the first referral: listed (to wear) as soon as
  // the check-in counts one, before the Shop has been asked
  return isAmbassador(id) && ganamosConfig.referralCount > 0;
}
// What the server sold last time it was asked (",id:price,", kept in NVS):
// the weekly items are listed from it before the Shop is asked again
static bool saleLoaded = false;
static void loadSale() {
  if (saleLoaded) return;
  saleLoaded = true;
  Preferences p;
  p.begin("sp-shop", true);
  saleIds = p.getString("sale", "");
  p.end();
}
static void saveSale() {
  saleLoaded = true;
  Preferences p;
  p.begin("sp-shop", false);
  p.putString("sale", saleIds);
  p.end();
}
// Its price there, or -1 when it isn't for sale
static int salePrice(const char *id) {
  loadSale();
  int at = saleIds.indexOf(String(",") + id + ":");
  if (at < 0) return -1;
  return saleIds.substring(at + strlen(id) + 2).toInt();
}

static int serverPrice(const char *id) {
  for (int i = 0; i < shopCount; i++) if (strcmp(shopItems[i].id, id) == 0) return shopItems[i].price;
  int p = salePrice(id);
  return p > 0 ? p : defaultPrice(id);
}

// What an item costs, for putting the list in order: the server's price, or
// the built-in one (an owned item no longer sold comes back without a price).
// The Feather row (not sold) comes first.
static int listPrice(const char *id) {
  if (strcmp(id, FEATHER_ROW_ID) == 0) return 0;
  int p = serverPrice(id);
  return p > 0 ? p : defaultPrice(id);
}

// Cheapest first; items at the same price keep their order (insertion sort)
static void sortByPrice(const char **ids, int n, int (*price)(const char *)) {
  for (int i = 1; i < n; i++)
    for (int j = i; j > 0 && price(ids[j]) < price(ids[j - 1]); j--) std::swap(ids[j], ids[j - 1]);
}

// ---- the accessories in the Shop list ----
// This window's monthly items, newest first (this month's, from the check-in,
// and the five before it), then the starters, then other items the kid owns;
// then put cheapest first (after the foods, which are cheapest first too).
static const char *listIds[SHOP_ICON_COUNT + MONTHLY_COUNT + 1];   // + the Feather row
static int listCount = 0;

static void buildList() {
  listCount = 0;
  auto has = [](const char *id) {
    for (int k = 0; k < listCount; k++) if (strcmp(listIds[k], id) == 0) return true;
    return false;
  };
  int now = -1;
  for (int i = 0; i < MONTHLY_COUNT; i++)
    if (ganamosConfig.shopNew == MONTHLY_ART[i].id) now = i;
  for (int i = now; i >= 0 && i > now - MONTHLY_WINDOW; i--) listIds[listCount++] = MONTHLY_ART[i].id;
  for (const char *id : STARTERS) if (iconFor(id) && !has(id)) listIds[listCount++] = id;
  // The weekly items (0.1.29): the new one from the check-in, and what the
  // server sold last time it was asked
  for (int i = 0; i < SHOP_ICON_COUNT; i++) {
    const char *id = SHOP_ICONS[i].id;
    if (has(id) || isAmbassador(id)) continue;
    if (ganamosConfig.shopNew == id || salePrice(id) >= 0) listIds[listCount++] = id;
  }
  // The feather, once won: a row to switch it on and off
  if (ganamosConfig.feather.owned) listIds[listCount++] = FEATHER_ROW_ID;
  loadOwned();
  for (int i = 0; i < SHOP_ICON_COUNT; i++)
    if (!has(SHOP_ICONS[i].id) && isOwned(SHOP_ICONS[i].id)) listIds[listCount++] = SHOP_ICONS[i].id;
  for (int i = 0; i < MONTHLY_COUNT; i++)
    if (!has(MONTHLY_ART[i].id) && isOwned(MONTHLY_ART[i].id)) listIds[listCount++] = MONTHLY_ART[i].id;
  sortByPrice(listIds, listCount, listPrice);
}

int shopItemCount() {
  buildList();
  return listCount;
}

const char *shopItemName(int i) {
  if (i < 0 || i >= listCount) return "";
  if (strcmp(listIds[i], FEATHER_ROW_ID) == 0) return "Feather";
  if (isAmbassador(listIds[i])) return "Ambassador";   // the full name is too wide for the list
  const ShopItemArt *art = artFor(listIds[i]);
  return art ? art->name : listIds[i];
}

// Two twinkles at the top corners of a picture at (x0, y0)
static void twinkles(SSD1306Wire &d, int x0, int y0, unsigned long t) {
  static const int8_t P[2][2] = {{5, 12}, {40, 10}};
  for (int k = 0; k < 2; k++) {
    int ph = ((t / 260) + k * 2) % 4;
    if (ph < 3) uiSpark(d, x0 + P[k][0], y0 + P[k][1], ph == 1 ? 2 : 1);
  }
}

// The Feather row: the feather three times its size, and whether it's on;
// a hold switches it (runShopItem)
static void drawFeatherPanel(SSD1306Wire &d, int hop) {
  const int rb = (FEATHER_W + 7) >> 3;
  for (int j = 0; j < FEATHER_H; j++)
    for (int k = 0; k < FEATHER_W; k++)
      if ((pgm_read_byte(FEATHER_ON + j * rb + (k >> 3)) >> (k & 7)) & 1) d.fillRect(82 + k * 3, hop + j * 3, 3, 3);
  bool on = ganamosConfig.feather.on;
  if (on) twinkles(d, 72, 0, millis());
  d.setFont(ArialMT_Plain_10);
  d.setTextAlignment(TEXT_ALIGN_LEFT);
  if ((millis() / 1500) % 2) d.drawString(66, 51, on ? "Hold: take off" : "Hold: put on");
  else d.drawString(74, 51, on ? "Wearing" : "Off");
}

void drawShopItemPanel(SSD1306Wire &d, int i, int hop) {
  if (i < 0 || i >= listCount) return;
  const char *id = listIds[i];
  if (strcmp(id, FEATHER_ROW_ID) == 0) {
    drawFeatherPanel(d, hop);
    return;
  }
  const unsigned char *icon = iconFor(id);
  if (icon) d.drawXbm(72, hop, 48, 48, icon);
  // The rosette's picture: the kid's count in the middle, doubled
  if (isAmbassador(id)) {
    char label[4];
    ambCountLabel(ownReferrals(), label);
    ambDrawLabel(label, 72 + 24 - ambLabelWidth(label), hop + 20 - 5, 2, [&](int x, int y) {
      if (y >= 0 && y <= 63) d.setPixel(x, y);
    });
  }
  // This month's item twinkles
  if (ganamosConfig.shopNew == id) twinkles(d, 72, 0, millis());
  d.setFont(ArialMT_Plain_10);
  d.setTextAlignment(TEXT_ALIGN_LEFT);
  if (ganamosConfig.wearing == id) {
    // Worn: a hold takes it off (runShopItem), so say so every other moment
    d.drawString(66, 51, (millis() / 1500) % 2 ? "Hold: take off" : "Wearing");
  } else if (isOwned(id)) {
    d.drawString(74, 51, "Yours");
  } else {
    uiCoin(d, 74, 57);
    d.drawString(81, 51, uiCommas(serverPrice(id)));
  }
}

// ---- this month's new item: the menu sparkle and the alert ----

static String shopNvs(const char *key) {
  Preferences p;
  p.begin("sp-shop", true);
  String v = p.getString(key, "");
  p.end();
  return v;
}
static void shopNvsPut(const char *key, const String &v) {
  Preferences p;
  p.begin("sp-shop", false);
  p.putString(key, v);
  p.end();
}

static bool alertPending = false;
static String seenNew;   // the month's item the Shop was opened with
static bool seenLoaded = false;

void shopNewArrived(const String &id) {
  if (!artFor(id.c_str())) return;   // this firmware can't draw it
  if (shopNvs("alerted") != id) alertPending = true;
}

bool shopSparkleOnMenu() {
  if (!ganamosConfig.shopNew.length() || !artFor(ganamosConfig.shopNew.c_str())) return false;
  if (!seenLoaded) { seenNew = shopNvs("seen"); seenLoaded = true; }
  return seenNew != ganamosConfig.shopNew;
}

void shopOpened() {
  if (!ganamosConfig.shopNew.length() || seenNew == ganamosConfig.shopNew) return;
  seenNew = ganamosConfig.shopNew;
  seenLoaded = true;
  shopNvsPut("seen", seenNew);
  alertPending = false;   // seen it already
  shopNvsPut("alerted", seenNew);
}

bool shopAlertPending() { return alertPending; }

void shopClearLocal() {
  Preferences p;
  if (p.begin("sp-shop", false)) {
    p.clear();
    p.end();
  }
  shopCount = 0;
  shopWearing = "";
  shopBalance = 0;
  ownedIds = "";
  ownedLoaded = true;   // nothing owned, nothing to load
  saleIds = "";
  saleLoaded = false;
  seenNew = "";
  seenLoaded = false;
  alertPending = false;
  pendingId[0] = 0;     // a revive still waiting for its answer
  Serial.println(F("Shop: local data cleared"));
}

// "New in the Shop!": the item drops in and bounces, sparkles around it, and
// its name under the words
static void alertFrame(SSD1306Wire &d, unsigned long c) {
  const char *id = ganamosConfig.shopNew.c_str();
  const unsigned char *icon = iconFor(id);
  d.clear();
  int y = 0;
  if (c < 500) y = -48 + (int)roundf(48 * (c / 500.0f) * (c / 500.0f));
  else if (c < 800) y = -(int)roundf(6 * sinf((c - 500) / 300.0f * 3.1416f));
  if (icon) d.drawXbm(2, y + 8, 48, 48, icon);
  if (c > 800) {
    static const int8_t S[4][2] = {{4, 6}, {50, 8}, {3, 46}, {52, 44}};
    for (int k = 0; k < 4; k++) {
      int ph = ((c / 180) + k) % 3;
      if (ph) uiSpark(d, S[k][0], S[k][1], ph);
    }
  }
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  if (c > 500) {
    d.setFont(ArialMT_Plain_16);
    d.drawString(92, 4, "New in");
    d.drawString(92, 22, "the Shop!");
  }
  if (c > 1000) {
    d.setFont(ArialMT_Plain_10);
    const ShopItemArt *art = artFor(id);
    d.drawString(92, 46, art ? art->name : id);
  }
  d.display();
}

// "New in the Shop!" stays up long enough to look over after hearing it
static const unsigned long SHOP_ALERT_MS = 9000;

static const ToneNote SHOP_CHIME[] = {{1047, 90}, {0, 30}, {1319, 90}, {0, 30}, {1568, 90}, {0, 30}, {2093, 200}};

bool runShopNewAlert(SSD1306Wire &d) {
  alertPending = false;
  shopNvsPut("alerted", ganamosConfig.shopNew);
  soundPlay(SHOP_CHIME, sizeof(SHOP_CHIME) / sizeof(SHOP_CHIME[0]));
  holdPressSwallow();
  bool pressed = false;
  for (unsigned long st = millis(); millis() - st < SHOP_ALERT_MS;) {
    esp_task_wdt_reset();
    soundUpdate();
    unsigned long c = millis() - st;
    digitalWrite(RGB_LED, (c / 250) % 2 ? HIGH : LOW);   // blinks like the job alert
    alertFrame(d, c);
    if (holdPressUpdate(anyButtonDown()) != PRESS_NONE) { pressed = true; break; }
    delay(30);
  }
  digitalWrite(RGB_LED, LOW);
  holdPressSwallow();
  return pressed;
}

// The feather on or off (POST /api/device/shop/feather {"on"}): it changes
// on the pet right away and goes back if the server says no
static void toggleFeather(SSD1306Wire &d) {
  bool before, want;
  if (!featherToggleStart(ganamosConfig.feather, before, want)) return;
  JsonDocument doc;
  doc["on"] = want;
  String body;
  serializeJson(doc, body);
  NetRequest req;
  shopRequest(req, "/api/device/shop/feather", &body);
  netRunAndWait(req, 15000, waitIdle, &d);
  bool ok = req.code == 200;
  if (ok) {   // the server's word, when it gives one
    JsonDocument res;
    if (!deserializeJson(res, req.response) && res["feather"].is<JsonObjectConst>()) {
      JsonObjectConst f = res["feather"].as<JsonObjectConst>();
      featherLookOnConfig(ganamosConfig.feather, true, f["owned"] | true, f["on"] | want);
    }
  }
  featherToggleDone(ganamosConfig.feather, ok, before);
  saveFeatherLook();
  if (!ok) showFor(d, 2500, "Oops!", "Couldn't change", "Try again soon");
  else playMenuSelectTone();
}

void runShopItem(SSD1306Wire &d, int i) {
  if (i < 0 || i >= listCount) return;
  const char *id = listIds[i];
  if (!hasGameSecret()) {
    showFor(d, 3500, "Shop", "Ask a parent to", "link the pet again");
    return;
  }
  if (!wifiReady()) wifiEnsureConnected(20000);   // user-initiated: wait for the radio
  if (WiFi.status() != WL_CONNECTED) {
    showFor(d, 3000, "No Wi-Fi", "Hats need", "the internet");
    return;
  }
  if (strcmp(id, FEATHER_ROW_ID) == 0) {
    toggleFeather(d);
    holdPressSwallow();
    return;
  }
  // Ask the server first: what's owned and the real price
  NetRequest req;
  shopRequest(req, "/api/device/shop", nullptr);
  netRunAndWait(req, 15000, waitIdle, &d);
  if (req.code != 200 || !parseShopState(req.response)) {
    showFor(d, 2500, "Oops!", "Shop is closed", "Try again soon");
    return;
  }
  saveOwned();
  for (int k = 0; k < shopCount; k++) {
    if (strcmp(shopItems[k].id, id) != 0) continue;
    if (shopItems[k].owned) toggleWear(d, shopItems[k]);
    else buy(d, shopItems[k]);
    saveOwned();
    holdPressSwallow();
    return;
  }
  if (isAmbassador(id)) showFor(d, 3000, "Ambassador", "Invite a friend", "to earn it");
  else showFor(d, 2500, "Sold out", "Not in the", "shop right now");
}
