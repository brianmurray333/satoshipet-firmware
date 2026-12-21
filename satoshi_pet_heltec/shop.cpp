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
  return nullptr;
}

// ---- where things go on the pet, measured from its first idle frame ----

struct PetAnchors { int w, h, cx, top, eye, neck; };

static PetAnchors anchorsNow() {
  static const uint8_t *cachedFor = nullptr;
  static PetAnchors a;
  int w, h;
  const uint8_t *f = petStateFrame(0, 0, w, h);
  if (f == cachedFor) return a;
  cachedFor = f;
  int rb = (w + 7) >> 3;
  auto on = [&](int x, int y) { return (pgm_read_byte(f + y * rb + (x >> 3)) >> (x & 7)) & 1; };
  int minx = w, maxx = 0, maxy = 0;
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++)
      if (on(x, y)) { minx = min(minx, x); maxx = max(maxx, x); maxy = max(maxy, y); }
  int cx = (minx + maxx + 1) / 2;
  int top = h;  // top of the head over the middle (between the ears)
  for (int y = 0; y < h && top == h; y++)
    for (int x = cx - 3; x <= cx + 3; x++)
      if (x >= 0 && x < w && on(x, y)) { top = y; break; }
  float eyeAt = 0.40f;
  PetKind k = petKindNow();
  if (k == PET_OWL) eyeAt = 0.30f;
  else if (k == PET_BUNNY) eyeAt = 0.55f;
  else if (k == PET_DOG) eyeAt = 0.36f;
  else if (k == PET_FOX || k == PET_BEAR || k == PET_SQUIRREL) eyeAt = 0.42f;
  a.w = w;
  a.h = h;
  a.cx = cx;
  a.top = top;
  a.eye = top + (int)roundf((maxy - top) * eyeAt);
  // The owl has a body under its head: neck things go under the head
  a.neck = k == PET_OWL ? top + (int)roundf((maxy - top) * 0.55f) : maxy;
  return a;
}

// Clear the mask, then draw the item's pixels (it covers the pet behind it)
static void drawArt(SSD1306Wire &d, const ShopItemArt &art, int x, int y) {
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
}

static void artPosition(const ShopItemArt &art, const PetAnchors &a, int petX, int petY, int &x, int &y) {
  x = petX + a.cx - art.w / 2 + art.dx;
  if (art.wear == WEAR_HEAD) y = petY + a.top - art.h + 4;
  else if (art.wear == WEAR_EYES) y = petY + a.eye - 5;
  else y = petY + a.neck + art.dy;
}

void drawWornItem(SSD1306Wire &d, const String &itemId, int petX, int petY) {
  if (!itemId.length()) return;
  const ShopItemArt *art = artFor(itemId.c_str());
  if (!art) return;   // an item this firmware can't draw yet
  int x, y;
  artPosition(*art, anchorsNow(), petX, petY, x, y);
  drawArt(d, *art, x, y);
}

void drawShopIcon(SSD1306Wire &d, int cx, int cy) {
  const ShopItemArt *art = artFor("tophat");
  if (art) drawArt(d, *art, cx - art->w / 2, cy - art->h / 2);
}

// The pet wearing `id` in a 64x64 box at x0: as low as fits a hat on top
static void drawPetWearing(SSD1306Wire &d, const char *id, int x0, unsigned long t) {
  PetAnchors a = anchorsNow();
  const ShopItemArt *art = id ? artFor(id) : nullptr;
  int above = art && art->wear == WEAR_HEAD ? max(0, art->h - 4 - a.top) : 0;
  int petX = x0 + (64 - a.w) / 2;
  int petY = min(64 - a.h, above);
  int w, h;
  const uint8_t *f = petStateFrame(0, (t % 3200) > 3000 ? 3 : 0, w, h);   // a blink now and then
  d.drawXbm(petX, petY + a.h - h, w, h, f);
  if (art) {
    int x, y;
    artPosition(*art, a, petX, petY, x, y);
    drawArt(d, *art, x, y);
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
    ShopEntry &e = shopItems[shopCount++];
    strlcpy(e.id, id, sizeof(e.id));
    strlcpy(e.name, it["name"] | artFor(id)->name, sizeof(e.name));
    e.price = it["price"] | 0;
    e.owned = false;
  }
  for (JsonVariant o : doc["owned"].as<JsonArray>()) {
    const char *id = o | "";
    for (int i = 0; i < shopCount; i++)
      if (strcmp(shopItems[i].id, id) == 0) shopItems[i].owned = true;
  }
  shopWearing = doc["wearing"].is<const char *>() ? String(doc["wearing"].as<const char *>()) : String("");
  shopBalance = doc["balance"] | 0L;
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

static void drawItemCard(SSD1306Wire &d, const ShopEntry &e, unsigned long t) {
  d.clear();
  drawPetWearing(d, e.id, 0, t);
  d.setTextAlignment(TEXT_ALIGN_LEFT);
  d.setFont(ArialMT_Plain_10);
  d.drawString(66, 0, e.name);
  bool wearing = shopWearing == e.id;
  if (e.owned) {
    d.drawString(66, 13, wearing ? "Wearing" : "Yours");
  } else {
    uiCoin(d, 71, 20);
    d.drawString(79, 13, uiCommas(e.price));
  }
  sideHints(d, t, e.owned ? (wearing ? "Take off" : "Wear") : "Buy", "Next");
}

static void drawBackCard(SSD1306Wire &d, unsigned long t) {
  d.clear();
  drawPetWearing(d, shopWearing.c_str(), 0, t);
  d.setTextAlignment(TEXT_ALIGN_LEFT);
  d.setFont(ArialMT_Plain_16);
  d.drawString(66, 2, "Back");
  d.setFont(ArialMT_Plain_10);
  uiCoin(d, 71, 30);
  d.drawString(79, 23, uiCommas(shopBalance));
  sideHints(d, t, "Back", "Next");
}

// "Buy for 500? It goes to bitcoin developers": hold = yes, tap or 10 s = no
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
      d.drawString(66, 24, "To bitcoin devs");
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

static void celebrate(SSD1306Wire &d, const char *id) {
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
    d.drawString(96, 26, "Thanks for");
    d.drawString(96, 38, "helping bitcoin!");
    d.display();
    if (t > 800 && holdPressUpdate(anyButtonDown()) != PRESS_NONE) break;
  }
  holdPressSwallow();
}

static void buy(SSD1306Wire &d, ShopEntry &e) {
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
    // The server took the same amount off the pet's coins
    setLocalCoins(max(0, getLocalCoins() - e.price));
    celebrate(d, e.id);
  } else if (req.code == 402) {
    showFor(d, 3000, "Not yet!", "Need more sats", "Do a job first");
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

void runPetShop(SSD1306Wire &d) {
  if (!hasGameSecret()) {
    showFor(d, 3500, "Shop", "Ask a parent to", "link the pet again");
    return;
  }
  if (!wifiReady()) wifiEnsureConnected(20000);   // user-initiated: wait for the radio
  if (WiFi.status() != WL_CONNECTED) {
    showFor(d, 3000, "No Wi-Fi", "The shop needs", "the internet");
    return;
  }
  NetRequest req;
  shopRequest(req, "/api/device/shop", nullptr);
  netRunAndWait(req, 15000, waitIdle, &d);
  if (req.code != 200 || !parseShopState(req.response) || shopCount == 0) {
    showFor(d, 2500, "Oops!", "Shop is closed", "Try again soon");
    return;
  }

  holdPressSwallow();
  int sel = 0;
  unsigned long lastInput = millis(), shownAt = millis(), drawnAt = 0;
  while (millis() - lastInput < 30000) {
    esp_task_wdt_reset();
    soundUpdate();
    PressEvent ev = holdPressUpdate(anyButtonDown());
    if (holdPressActive()) lastInput = millis();
    if (millis() - drawnAt >= 60) {
      drawnAt = millis();
      if (sel < shopCount) drawItemCard(d, shopItems[sel], drawnAt - shownAt);
      else drawBackCard(d, drawnAt - shownAt);
      holdPressDrawBar(d, false);
      d.display();
    } else {
      holdPressDrawBar(d);
    }
    if (ev == PRESS_TAP) {
      lastInput = shownAt = millis();
      sel = (sel + 1) % (shopCount + 1);
      playButtonChirp();
    } else if (ev == PRESS_HOLD) {
      if (sel == shopCount) {
        playMenuSelectTone();
        return;
      }
      ShopEntry &e = shopItems[sel];
      if (e.owned) toggleWear(d, e);
      else buy(d, e);
      holdPressSwallow();
      lastInput = shownAt = millis();
    }
    delay(5);
  }
}
