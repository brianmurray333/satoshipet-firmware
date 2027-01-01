#include "wifi_connected.h"
#include "ui_bits.h"

extern void drawTwinkle(SSD1306Wire &d, int x, int y, int size);   // satoshi_pet_heltec.ino

// The sign's middle, where the arcs and the ripple start
static const int SIGN_X = 64, SIGN_Y = 24;
// When each part starts (ms)
static const unsigned long ARC1_AT = 60, ARC2_AT = 200, ARC3_AT = 500;   // arcs light one by one
static const unsigned long RIPPLE_EVERY = 650;                          // a ripple goes out from ARC3_AT
static const unsigned long NAME_SPARKS_AT = 1000;                       // the two twinkles by the name

String wifiConnectedLine(SSD1306Wire &d, const String &ssid) {
  d.setFont(ArialMT_Plain_10);
  if (ssid.length() == 0) return String();
  return uiFitWithDots(d, "to " + ssid, 124);
}

// Twinkles at the given spots, each on its own beat
static void twinkles(SSD1306Wire &d, unsigned long t, const int8_t (*pts)[2], int n) {
  static const uint8_t SIZES[8] = {0, 1, 2, 3, 3, 2, 1, 0};
  for (int k = 0; k < n; k++) drawTwinkle(d, pts[k][0], pts[k][1], SIZES[((t / 90) + k * 3) % 8]);
}

void drawWifiConnectedFrame(SSD1306Wire &d, unsigned long t, const String &line) {
  d.clear();
  d.setColor(WHITE);
  // The sign: a dot, then its arcs fill one by one (each 2 px thick)
  d.fillCircle(SIGN_X, SIGN_Y, 2);
  int arcs = t >= ARC3_AT ? 3 : t >= ARC2_AT ? 2 : t >= ARC1_AT ? 1 : 0;
  for (int a = 1; a <= arcs; a++) {
    d.drawCircleQuads(SIGN_X, SIGN_Y, a * 6, 0x1 | 0x2);
    d.drawCircleQuads(SIGN_X, SIGN_Y, a * 6 + 1, 0x1 | 0x2);
  }
  if (t >= ARC3_AT) {
    // A ripple goes out past the third arc, again and again
    unsigned long g = (t - ARC3_AT) % RIPPLE_EVERY;
    d.drawCircleQuads(SIGN_X, SIGN_Y, 23 + (int)(g * 13 / RIPPLE_EVERY), 0x1 | 0x2);
    static const int8_t SPOTS[8][2] = {{14, 8}, {30, 20}, {8, 30}, {24, 4}, {114, 8}, {98, 20}, {120, 30}, {104, 4}};
    twinkles(d, t, SPOTS, 8);
  }
  // The text's half stays clear of the ripple and twinkles
  d.setColor(BLACK);
  d.fillRect(0, 28, 128, 36);
  d.setColor(WHITE);
  // "Connected!" pops in from a little above
  int pop = t < 120 ? 4 : t < 260 ? 2 : 0;
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  d.setFont(ArialMT_Plain_16);
  d.drawString(64, 28 - pop, "Connected!");
  if (t >= ARC3_AT && line.length()) {
    d.setFont(ArialMT_Plain_10);
    d.drawString(64, 48, line);
    // Two more twinkles either side of a short name
    if (t >= NAME_SPARKS_AT && d.getStringWidth(line) <= 80) {
      static const int8_t BY_NAME[2][2] = {{18, 54}, {110, 54}};
      twinkles(d, t, BY_NAME, 2);
    }
  }
  d.display();
}

static void connectedFrame(SSD1306Wire &d, unsigned long t, void *ctx) {
  drawWifiConnectedFrame(d, t, *(const String *)ctx);
}

void showWifiConnected(SSD1306Wire &d, const String &ssid) {
  String line = wifiConnectedLine(d, ssid);
  // uiAnimate draws a frame every 40 ms and feeds the watchdog and the sound
  // in its loop; a press after the arcs have filled skips the rest
  uiAnimate(d, WIFI_CONNECTED_MS, connectedFrame, &line, 600);
}
