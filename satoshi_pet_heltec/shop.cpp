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

struct PetAnchors { int w, h, cx, top, eye, neck, bottom, first; };   // first: the pet's top drawn row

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
  else if (k == PET_BUNNY) eyeAt = 0.55f;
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
  x = petX + a.cx - art.w / 2 + art.dx;
  if (art.wear == WEAR_HEAD) y = petY + a.top - art.h + 4;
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

void shopCompositePet(PetKind kind, const char *itemId, uint8_t *buf, int bw, int bh, int referrals) {
  shopCompositePetFrame(kind, itemId, 0, 0, buf, bw, bh, referrals);
}

void shopCompositePetFrame(PetKind kind, const char *itemId, int state, int frame, uint8_t *buf, int bw, int bh,
                           int referrals) {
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
  if (!art) return;   // none, or an item this firmware can't draw: nothing
  int x, y;
  artPosition(*art, a0, (bw - w0) / 2, bh - h0 - lift, x, y);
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

void drawWornItem(SSD1306Wire &d, const String &itemId, int petX, int petY, int referrals) {
  if (!itemId.length()) return;
  const ShopItemArt *art = artFor(itemId.c_str());
  if (!art) return;   // an item this firmware can't draw yet
  int x, y;
  artPosition(*art, anchorsNow(), petX, petY, x, y);
  y = max(y, -artFirstRow(*art));   // never above the screen: lower on the head
  drawArt(d, *art, x, y, referrals < 0 ? ownReferrals() : referrals);
}


// The pet in a 64x64 box at x0, standing on the bottom edge as on the home
// screen (for "New me!"): animation `state` frame `frame`, wearing `wearing`
// when it's the idle animation (home doesn't draw it on the sad face either).
// lift raises it (a little hop). Gives back the pet's middle (cx, cy).
void drawPetInBox(SSD1306Wire &d, int x0, int state, int frame, const String &wearing, int lift, int &cx, int &cy,
                  int referrals) {
  PetAnchors a = anchorsNow();
  int petX = x0 + (64 - a.w) / 2;
  int petY = 64 - a.h + shopWornDrop(wearing, petX, 64 - a.h) - lift;
  int w, h;
  const uint8_t *f = petStateFrame(state, frame, w, h);
  d.drawXbm(petX + (a.w - w) / 2, petY + a.h - h, w, h, f);   // sad sprites can be a little bigger
  if (state == 0) drawWornItem(d, wearing, petX, petY, referrals);
  cx = petX + a.cx;
  cy = petY + (a.top + a.h) / 2;
}

// The pet wearing `id` in a 64x64 box at x0: as low as fits a hat on top (a
// hat too tall even then: lower still, as on the home screen)
static void drawPetWearing(SSD1306Wire &d, const char *id, int x0, unsigned long t) {
  PetAnchors a = anchorsNow();
  const ShopItemArt *art = id ? artFor(id) : nullptr;
  int above = art && art->wear == WEAR_HEAD ? max(0, art->h - 4 - a.top) : 0;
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
}

// ---- the list, from the server ----

static const int SHOP_MAX_ITEMS = 16;
struct ShopEntry { char id[16]; char name[20]; int price; bool owned; };
static ShopEntry shopItems[SHOP_MAX_ITEMS];
static int shopCount = 0;
static String shopWearing;
static long shopBalance = 0;

// Fills the list from a shop response ({items, owned, wearing, balance})
static bool parseShopState(const String &body) {
  JsonDocument doc;
  if (deserializeJson(doc, body) || !(doc["success"] | false)) return false;
  shopCount = 0;
  for (JsonObject it : doc["items"].as<JsonArray>()) {
    const char *id = it["id"] | "";
    if (!artFor(id) || shopCount >= SHOP_MAX_ITEMS) continue;   // only what this firmware can draw
    if (isAmbassador(id)) continue;   // never sold: only ever in "owned" (a referral earns it)
    ShopEntry &e = shopItems[shopCount++];
    strlcpy(e.id, id, sizeof(e.id));
    strlcpy(e.name, it["name"] | artFor(id)->name, sizeof(e.name));
    e.price = it["price"] | 0;
    e.owned = false;
  }
  for (JsonVariant o : doc["owned"].as<JsonArray>()) {
    const char *id = o | "";
    bool listed = false;
    for (int i = 0; i < shopCount; i++)
      if (strcmp(shopItems[i].id, id) == 0) shopItems[i].owned = listed = true;
    // Owned but no longer sold (retired, or a monthly item past its window):
    // still the kid's, to wear
    if (!listed && artFor(id) && shopCount < SHOP_MAX_ITEMS) {
      ShopEntry &e = shopItems[shopCount++];
      strlcpy(e.id, id, sizeof(e.id));
      strlcpy(e.name, artFor(id)->name, sizeof(e.name));
      e.price = 0;
      e.owned = true;
    }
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
  req.maxResponse = 4096;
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
  for (int i = 0; i < MONTHLY_COUNT; i++) if (strcmp(MONTHLY_ART[i].id, id) == 0) return 800;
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
static int serverPrice(const char *id) {
  for (int i = 0; i < shopCount; i++) if (strcmp(shopItems[i].id, id) == 0) return shopItems[i].price;
  return defaultPrice(id);
}

// What an item costs, for putting the list in order: the server's price, or
// the built-in one (an owned item no longer sold comes back without a price)
static int listPrice(const char *id) {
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
static const char *listIds[SHOP_ICON_COUNT + MONTHLY_COUNT];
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

void drawShopItemPanel(SSD1306Wire &d, int i, int hop) {
  if (i < 0 || i >= listCount) return;
  const char *id = listIds[i];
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

static const ToneNote SHOP_CHIME[] = {{1047, 90}, {0, 30}, {1319, 90}, {0, 30}, {1568, 90}, {0, 30}, {2093, 200}};

bool runShopNewAlert(SSD1306Wire &d) {
  alertPending = false;
  shopNvsPut("alerted", ganamosConfig.shopNew);
  soundPlay(SHOP_CHIME, sizeof(SHOP_CHIME) / sizeof(SHOP_CHIME[0]));
  holdPressSwallow();
  bool pressed = false;
  for (unsigned long st = millis(); millis() - st < 5200;) {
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
