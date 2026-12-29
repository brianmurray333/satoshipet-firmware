// First-time setup on the pet: see setup_screens.h.
#include "setup_screens.h"
#include <math.h>
#include <esp_sleep.h>
#include <esp_task_wdt.h>
#include <driver/gpio.h>
#include "qrcodegen.h"
#include "hold_press.h"
#include "menu_icons.h"
#include "ui_bits.h"
#include "sound.h"
#include "button_handler.h"
#include "economy.h"  // the game ids
#include "screen_orientation.h"

extern bool anyButtonDown();
extern void playButtonChirp();
extern void playMenuSelectTone();
extern void playMenuSelectToneBlocking();
extern void VextON();
extern void VextOFF();
extern int playSetupPracticeGame(SSD1306Wire &display, uint8_t game);
extern bool setupKeepAwake();

// ---- The egg ----

// Half-width at v = -1 (top) .. 1 (bottom), as a fraction: round at the
// bottom, a little narrower at the top
static float eggHalf(float v) {
  float r = sqrtf(max(0.0f, 1 - v * v));
  return r * (v < 0 ? 0.86f + 0.14f * (1 + v) : 1.0f);
}

// Drawn row by row so the outline stays clean at this size. Rocking shears
// the rows about the bottom, so the egg tips on its base.
void drawSetupEgg(SSD1306Wire &d, int cx, int cy, int w, float tilt, int crack, int lift) {
  const int H = (int)roundf(w * 1.25f);  // half-height
  const int top = cy - H, bot = cy + H, crackY = cy - H / 5;
  auto shear = [&](int y) { return (int)roundf(tilt * (bot - y)); };
  auto rowY = [&](int y) { return (lift && y < crackY) ? y - lift : y; };
  int pl = 0, pr = 0;
  for (int y = top; y <= bot; y++) {
    float v = (y - cy) / (float)H;
    int hw = (int)roundf(w * eggHalf(v)), sx = shear(y);
    int l = cx - hw + sx, r = cx + hw + sx, yy = rowY(y);
    if (y == top) {
      d.drawHorizontalLine(l, yy, r - l + 1);
    } else {
      if (y == bot) d.drawHorizontalLine(l, yy, r - l + 1);
      // Join to the row above so the steep parts have no gaps (not across
      // the crack once the top has lifted)
      int pyy = rowY(y - 1);
      if (!(lift && y == crackY)) {
        if (l < pl) d.drawHorizontalLine(l, yy, pl - l);
        else if (l > pl) d.drawHorizontalLine(pl + 1, pyy, l - pl);
        if (r > pr) d.drawHorizontalLine(pr + 1, yy, r - pr);
        else if (r < pr) d.drawHorizontalLine(r + 1, pyy, pr - r);
      }
      d.setPixel(l, yy);
      d.setPixel(r, yy);
    }
    pl = l;
    pr = r;
  }
  // A zigzag band low on the shell: whole 3 px teeth, centred, so both ends
  // stop the same distance inside the shell
  {
    int by = cy + H / 3;
    int hw = (int)roundf(w * eggHalf((by - cy) / (float)H)) - 2, sx = shear(by);
    int span = ((2 * hw) / 6) * 6, x0 = -span / 2;
    for (int x = 0; x <= span; x++) {
      int ph = x % 6;
      d.setPixel(cx + x0 + x + sx, by - 1 + (ph < 3 ? ph : 6 - ph));
    }
  }
  // The crack: a zigzag across, growing from the left; once lifted, drawn
  // on both the bottom and the raised top
  if (crack > 0 || lift) {
    int hw = (int)roundf(w * eggHalf((crackY - cy) / (float)H)), sx = shear(crackY);
    int n = lift ? 2 * hw : min(2 * hw, crack * 2 * hw / 3);
    for (int pass = 0; pass < (lift ? 2 : 1); pass++)
      for (int x = -hw; x < -hw + n; x++) {
        int ph = (x + hw) % 8;
        d.setPixel(cx + x + sx, crackY - 2 + (ph < 4 ? ph : 8 - ph) - (pass ? lift : 0));
      }
  }
}

static void twinkles(SSD1306Wire &d, unsigned long t, const int8_t (*p)[2], int n) {
  for (int k = 0; k < n; k++)
    if (((t / 180) + k) % 3) uiSpark(d, p[k][0], p[k][1], 1 + ((t / 360) + k) % 2);
}

// ---- QR codes ----

int drawQrCode(SSD1306Wire &d, int x, int y, const char *text, int scale) {
  static uint8_t qr[qrcodegen_BUFFER_LEN_FOR_VERSION(4)];
  static uint8_t tmp[qrcodegen_BUFFER_LEN_FOR_VERSION(4)];
  if (!qrcodegen_encodeText(text, tmp, qr, qrcodegen_Ecc_LOW, 1, 4, qrcodegen_Mask_AUTO, true)) return 0;
  int n = qrcodegen_getSize(qr);
  // The lit border (quiet zone) as wide as the screen allows, up to the 4
  // modules phones expect: with only 1 the dark screen around it crowds the
  // corner squares and phones only read it at one exact distance
  int quiet = (64 - y - n * scale) / (2 * scale);
  quiet = quiet < 1 ? 1 : quiet > 4 ? 4 : quiet;
  int pad = quiet * scale, side = n * scale + 2 * pad;
  // Dark modules on a lit square, as phones expect
  d.setColor(WHITE);
  d.fillRect(x, y, side, side);
  d.setColor(BLACK);
  for (int r = 0; r < n; r++)
    for (int c = 0; c < n; c++)
      if (qrcodegen_getModule(qr, c, r)) d.fillRect(x + pad + c * scale, y + pad + r * scale, scale, scale);
  d.setColor(WHITE);
  return side;
}

// The setup network's name as text, under the words beside the QR code, so a
// grown-up can join it by hand when the camera says "Unable to join": the
// whole name if it fits, else its own last part (each pet's differs)
static void drawSetupNetName(SSD1306Wire &d, int x, int y, const String &apName) {
  int room = 128 - x;
  String tail = apName.substring(apName.lastIndexOf('-') + 1);
  const String tries[] = {"Wi-Fi: " + apName, "Join: ..." + apName.substring(apName.lastIndexOf('-')),
                          "Join:..." + apName.substring(apName.lastIndexOf('-')), "..." + tail};
  for (const String &t : tries) {
    if (d.getStringWidth(t) <= room) {
      d.drawString(x, y, t);
      return;
    }
  }
}

void drawWifiQrScreen(SSD1306Wire &d, const String &apName, bool retry, const char *retryLine) {
  d.clear();
  // Open network: phones offer to join it straight from the camera. No
  // "T:nopass" (no type means open): short enough for a smaller code, which
  // leaves room for a proper border
  String wifi = "WIFI:S:" + apName + ";;";
  int side = drawQrCode(d, 0, 1, wifi.c_str(), 2);
  int tx = side + 4;
  d.setTextAlignment(TEXT_ALIGN_LEFT);
  if (retry) {
    d.setFont(ArialMT_Plain_10);
    d.drawString(tx, 2, retryLine ? retryLine : "Didn't join.");
    d.drawString(tx, 14, "Grown-up:");
    d.drawString(tx, 26, "scan again");
  } else {
    d.setFont(ArialMT_Plain_16);
    d.drawString(tx, 0, "Grown-");
    d.drawString(tx, 16, "up:");
    d.setFont(ArialMT_Plain_10);
    d.drawString(tx, 31, "scan me with");
    d.drawString(tx, 42, "your camera");
  }
  d.setFont(ArialMT_Plain_10);
  drawSetupNetName(d, tx, 53, apName);
  if (!side) {  // couldn't make the code: the network by name, as before
    d.clear();
    d.setTextAlignment(TEXT_ALIGN_CENTER);
    d.setFont(ArialMT_Plain_10);
    d.drawString(64, 14, "On your phone, join");
    d.drawString(64, 32, apName);
  }
}

// The QR link has been opened: the egg rocks and slowly cracks while the
// grown-up finishes on the phone (it hatches once the pet is paired). A tap
// shows the QR code again (satoshi_pet_heltec.ino)
void drawScannedEggScreen(SSD1306Wire &d, unsigned long t) {
  d.clear();
  // Rocks for a moment every couple of seconds
  unsigned long ph = t % 2200;
  float tilt = ph < 700 ? 0.16f * sinf(ph / 70.0f) * (1.0f - ph / 700.0f) : 0;
  int crack = (int)min(3UL, t / 15000UL);
  drawSetupEgg(d, 26, 34, 15, tilt, crack, 0);
  d.setTextAlignment(TEXT_ALIGN_LEFT);
  d.setFont(ArialMT_Plain_16);
  d.drawString(52, 2, "Hatching!");
  d.setFont(ArialMT_Plain_10);
  d.drawString(52, 22, "Finish on");
  d.drawString(52, 33, "the phone");
  // A grown-up who backed out on the phone can get the code back
  d.drawString(52, 51, "Tap: show code");
}

// Unpaired and can't reach Wi-Fi: the QR code would lead nowhere (the pet
// must be online to pair), so this says what to do instead
void drawNoWifiPairingScreen(SSD1306Wire &d) {
  d.clear();
  // A Wi-Fi sign with a line through it
  const int wx = 22, wy = 40;
  d.fillCircle(wx, wy, 2);
  for (int a = 1; a <= 3; a++) d.drawCircleQuads(wx, wy, a * 7, 0x1 | 0x2);
  d.drawLine(wx - 18, wy - 24, wx + 18, wy + 4);
  d.setTextAlignment(TEXT_ALIGN_LEFT);
  d.setFont(ArialMT_Plain_16);
  d.drawString(48, 6, "No Wi-Fi");
  d.setFont(ArialMT_Plain_10);
  d.drawString(48, 28, "Hold the button");
  d.drawString(48, 40, "to set it up");
}

// Unpaired and on Wi-Fi, but the check-ins get no answer from Ganamos (a
// guest or filtered network): the code can't pair from here
void drawNoInternetPairingScreen(SSD1306Wire &d) {
  d.clear();
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  d.setFont(ArialMT_Plain_16);
  d.drawString(64, 12, "No internet");
  d.setFont(ArialMT_Plain_10);
  d.drawString(64, 38, "Hold: new Wi-Fi");
}

void drawPairingQrScreen(SSD1306Wire &d, const String &code) {
  d.clear();
  String url = "https://ganamos.earth/pet/" + code;
  int side = drawQrCode(d, 0, 1, url.c_str(), 2);
  d.setTextAlignment(TEXT_ALIGN_LEFT);
  if (!side) {
    d.setTextAlignment(TEXT_ALIGN_CENTER);
    d.setFont(ArialMT_Plain_16);
    d.drawString(64, 0, "Pairing code");
    d.setFont(ArialMT_Plain_24);
    d.drawString(64, 19, code);
    d.setFont(ArialMT_Plain_10);
    d.drawString(64, 51, "Enter in Ganamos app");
    return;
  }
  int tx = side + 3;
  d.setFont(ArialMT_Plain_16);
  d.drawString(tx, 0, "Almost!");
  d.setFont(ArialMT_Plain_10);
  d.drawString(tx, 19, "Grown-up:");
  d.drawString(tx, 30, "scan me");
  // The code, for typing in the app instead
  d.drawString(tx, 41, "Code:");
  d.drawString(tx, 52, code);
}

// ---- Sleep ----

bool setupSleepNotice(SSD1306Wire &d) {
  holdPressSwallow();
  for (unsigned long st = millis(); millis() - st < 3000;) {
    esp_task_wdt_reset();
    soundUpdate();
    unsigned long t = millis() - st;
    d.clear();
    d.setTextAlignment(TEXT_ALIGN_CENTER);
    d.setFont(ArialMT_Plain_16);
    d.drawString(64, 10, "Sleeping");
    d.setFont(ArialMT_Plain_10);
    d.drawString(64, 34, "Press to wake");
    // A little "z" floating up
    int zy = 8 - (int)((t / 150) % 8);
    d.drawString(100, zy, "z");
    d.display();
    if (holdPressUpdate(anyButtonDown()) != PRESS_NONE) {
      holdPressSwallow();
      return false;  // pressed: stay awake
    }
    delay(30);
  }
  return true;
}

void setupSleepUntilPress(SSD1306Wire &d) {
  if (!setupSleepNotice(d)) return;  // a press during the notice: still awake
  d.clear();
  d.display();
  VextOFF();
#ifndef WOKWI_SIMULATOR
  gpio_wakeup_enable((gpio_num_t)BUTTON_PIN_PRG, GPIO_INTR_LOW_LEVEL);
  gpio_wakeup_enable((gpio_num_t)BUTTON_PIN_EXTERNAL, GPIO_INTR_LOW_LEVEL);
  esp_sleep_enable_gpio_wakeup();
  // A long sleep would trip the task watchdog if this task is watched
  bool watched = esp_task_wdt_status(NULL) == ESP_OK;
  if (watched) esp_task_wdt_delete(NULL);
  while (!anyButtonDown()) {
    soundStop();
    esp_light_sleep_start();  // a button press wakes it
    delay(30);                // let the debouncer see the press
  }
  if (watched) esp_task_wdt_add(NULL);
#else
  while (!anyButtonDown()) delay(30);
#endif
  VextON();
  delay(100);
  d.init();
  applyScreenOrientation(d);
  d.clear();
  d.display();
  holdPressSwallow();  // the waking press isn't a tap
}

// ---- The welcome ----

// "Hi! I'm your pet!": the egg rocks now and then, twinkles around it
static void drawHello(SSD1306Wire &d, unsigned long t) {
  d.clear();
  float rock = ((t / 1400) % 2) ? 0.12f * sinf(t / 120.0f) : 0;
  drawSetupEgg(d, 24, 32, 15, rock, 0, 0);
  static const int8_t P[4][2] = {{6, 8}, {44, 10}, {42, 52}, {5, 50}};
  twinkles(d, t, P, 4);
  d.setTextAlignment(TEXT_ALIGN_LEFT);
  d.setFont(ArialMT_Plain_16);
  d.drawString(50, 6, "Hi! I'm");
  d.drawString(50, 24, "your pet!");
  d.setFont(ArialMT_Plain_10);
  d.drawString(50, 46, "Tap to say hi");
}

// The two cards, like the game menu, with what the button does underneath
static void drawWelcomeCard(SSD1306Wire &d, int sel, unsigned long t) {
  d.clear();
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  d.setFont(ArialMT_Plain_10);
  d.drawString(64, 0, "Hello!");
  d.drawRect(2, 13, 124, 36);
  d.setFont(ArialMT_Plain_16);
  if (sel == 0) {
    drawSetupEgg(d, 19, 31, 9, 0.12f * sinf(t / 150.0f), (int)((t / 600) % 4), 0);
    d.drawString(81, 21, "Hatch me");
  } else {
    drawMenuIcon(d, MICON_GAMES, 5, 17, t);
    d.drawString(81, 21, "Play");
  }
  drawPressHints(d, t, "Hold: go");
}

// After the practice round: the score, and why to hatch
struct PracticeResult { int score; };
static void practiceDoneFrame(SSD1306Wire &d, unsigned long t, void *ctx) {
  int score = ((PracticeResult *)ctx)->score;
  d.clear();
  drawSetupEgg(d, 20, 32, 13, 0.1f * sinf(t / 140.0f), 0, 0);
  d.setTextAlignment(TEXT_ALIGN_LEFT);
  d.setFont(ArialMT_Plain_16);
  d.drawString(44, 2, "Score " + String(score));
  d.setFont(ArialMT_Plain_10);
  d.drawString(44, 26, "Hatch me to");
  d.drawString(44, 37, "earn coins and");
  d.drawString(44, 48, "keep scores!");
  d.display();
}

void runSetupWelcome(SSD1306Wire &d) {
  // 0 = hello, 1 = cards
  int stage = 0, sel = 0;
  unsigned long shownAt = millis(), lastInput = millis(), drawnAt = 0;
  holdPressSwallow();
  while (true) {
    esp_task_wdt_reset();
    soundUpdate();
    unsigned long now = millis();
    if (now - lastInput > SETUP_SLEEP_MS) {
      if (setupKeepAwake()) {  // on USB: no need to sleep
        lastInput = now;
        continue;
      }
      setupSleepUntilPress(d);
      stage = 0;
      sel = 0;
      lastInput = shownAt = millis();
      drawnAt = 0;
      continue;
    }
    PressEvent ev = holdPressUpdate(anyButtonDown());
    if (holdPressActive()) lastInput = now;
    if (now - drawnAt >= 60) {
      drawnAt = now;
      if (stage == 0) drawHello(d, now - shownAt);
      else drawWelcomeCard(d, sel, now - shownAt);
      if (stage == 1) holdPressDrawBar(d, false);
      d.display();
    } else if (stage == 1) {
      holdPressDrawBar(d);
    }
    if (ev == PRESS_NONE) {
      delay(15);
      continue;
    }
    lastInput = millis();
    if (stage == 0) {  // any press says hi
      playButtonChirp();
      stage = 1;
      shownAt = millis();
      drawnAt = 0;
      continue;
    }
    if (ev == PRESS_TAP) {
      playButtonChirp();
      sel = (sel + 1) % 2;
      shownAt = millis();
      drawnAt = 0;
      continue;
    }
    // Hold
    if (sel == 0) {
      playMenuSelectTone();
      return;  // Hatch me: on to setup
    }
    // Play: pick a game (the same list as after hatching), one free round,
    // its game-over card, then a nudge to hatch
    playMenuSelectTone();
    static const char *const GAMES[] = {"Flappy Pet", "Pickleball", "Sat Catcher", "Back"};
    static const uint8_t IDS[] = {GAME_FLAPPY, GAME_PICKLEBALL, GAME_SATCATCHER};
    holdPressSwallow();
    int g = runListMenu("Choose game", GAMES, 4, 0);
    if (g >= 0) {
      playMenuSelectToneBlocking();
      PracticeResult r = {playSetupPracticeGame(d, IDS[g])};
      if (r.score >= 0) uiAnimate(d, 4000, practiceDoneFrame, &r, 1500);
    }
    holdPressSwallow();
    sel = 0;  // back on Hatch me
    lastInput = shownAt = millis();
    drawnAt = 0;
  }
}

// ---- Hatching ----

void playHatchAnimation(SSD1306Wire &d) {
  static const int8_t P[5][2] = {{36, 14}, {92, 12}, {30, 44}, {98, 46}, {64, 4}};
  static const ToneNote CRACK[] = {{1319, 40}};
  static const ToneNote POP[] = {{784, 70}, {1047, 70}, {1568, 160}};
  int lastCrack = 0;
  for (unsigned long st = millis(), t = 0; (t = millis() - st) < 2800; delay(30)) {
    esp_task_wdt_reset();
    soundUpdate();
    int crack = min(3, (int)(t / 500));
    if (crack != lastCrack && t < 2000) {
      soundPlay(CRACK, 1, false);
      lastCrack = crack;
    }
    float rock = t < 2000 ? 0.18f * sinf(t / 55.0f) * (t / 2000.0f) : 0;
    int lift = t < 2200 ? 0 : min(14, (int)((t - 2200) / 25));
    if (lift == 1) soundPlay(POP, 3, false);
    d.clear();
    drawSetupEgg(d, 64, 36, 15, rock, crack, lift);
    if (lift) twinkles(d, t, P, 5);
    d.display();
  }
}

// ---- Unpaired by the server ----

void showUnpairedNotice(SSD1306Wire &d) {
  static const ToneNote SAD[] = {{659, 160}, {523, 260}};
  soundPlay(SAD, 2);
  for (unsigned long st = millis(), t = 0; (t = millis() - st) < 4500; delay(30)) {
    esp_task_wdt_reset();
    soundUpdate();
    d.clear();
    drawSetupEgg(d, 20, 32, 13, ((t / 1400) % 2) ? 0.1f * sinf(t / 120.0f) : 0, 0, 0);
    d.setTextAlignment(TEXT_ALIGN_LEFT);
    d.setFont(ArialMT_Plain_16);
    d.drawString(42, 10, "Unpaired");
    d.setFont(ArialMT_Plain_10);
    d.drawString(42, 32, "Grown-up:");
    d.drawString(42, 43, "scan me");
    d.display();
  }
  holdPressSwallow();
}
