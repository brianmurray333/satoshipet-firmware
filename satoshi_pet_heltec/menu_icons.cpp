// Little animated pictures for the menu cards (runListMenu): one per kind of
// choice, drawn in a 28 x 28 box from the time alone.
#include "menu_icons.h"
#include "flappy_icon.h"
#include "game_icons.h"   // Pong and Sat Fighter (tools/game_icons_gen.py)
#include "hold_press.h"
#include <string.h>
#include <math.h>

uint8_t menuIconFor(const char *label) {
  if (!label) return MICON_NONE;
  if (strcmp(label, "Back") == 0) return MICON_BACK;
  if (strcmp(label, "Solo") == 0) return MICON_SOLO;
  if (strcmp(label, "Multiplayer") == 0) return MICON_FRIENDS;
  if (strcmp(label, "Flappy Pet") == 0) return MICON_FLAPPY;
  if (strcmp(label, "Pickleball") == 0) return MICON_PICKLEBALL;
  if (strcmp(label, "Sat Catcher") == 0) return MICON_CATCHER;
  if (strcmp(label, "Pong") == 0) return MICON_PONG;
  if (strcmp(label, "Sat Fighter") == 0) return MICON_SATFIGHTER;
  if (strcmp(label, "Play again") == 0) return MICON_REPLAY;
  if (strcmp(label, "Menu") == 0) return MICON_HOME;
  if (strcmp(label, "All games") == 0) return MICON_GAMES;
  if (strcmp(label, "Easy") == 0) return MICON_EASY;
  if (strcmp(label, "Medium") == 0) return MICON_MEDIUM;
  if (strcmp(label, "Hard") == 0) return MICON_HARD;
  if (strncmp(label, "Join", 4) == 0) return MICON_JOIN;
  if (strncmp(label, "Start", 5) == 0) return MICON_START;
  return MICON_NONE;
}

static void face(SSD1306Wire &d, int cx, int cy, int r, bool blink) {
  d.drawCircle(cx, cy, r);
  int ex = r / 2 - (r > 7 ? 0 : 1);
  if (blink) {
    d.drawHorizontalLine(cx - ex - 1, cy - 2, 3);
    d.drawHorizontalLine(cx + ex - 1, cy - 2, 3);
  } else {
    d.fillCircle(cx - ex, cy - 2, 1);
    d.fillCircle(cx + ex, cy - 2, 1);
  }
  d.drawLine(cx - ex, cy + r / 2, cx, cy + r / 2 + 1);
  d.drawLine(cx, cy + r / 2 + 1, cx + ex, cy + r / 2);
}

void drawMenuIcon(SSD1306Wire &d, uint8_t icon, int x, int y, unsigned long t) {
  const int cx = x + 14, cy = y + 14;
  switch (icon) {
    case MICON_FLAPPY:
      // The round bird flapping: wing up, level, down, level (flappy_icon.h)
      d.drawXbm(x, y + 2, FLAPPY_ICON_W, FLAPPY_ICON_H, FLAPPY_ICON[(t / 110) % 4]);
      break;
    case MICON_PONG:
      // A court, a paddle each side and the ball going back and forth
      d.drawXbm(x, y, GAME_ICON_W, GAME_ICON_H, PONG_ICON[(t / 120) % PONG_ICON_FRAMES]);
      break;
    case MICON_SATFIGHTER:
      // The dog in a karate headband
      d.drawXbm(x, y, GAME_ICON_W, GAME_ICON_H, SATFIGHTER_ICON[(t / 110) % SATFIGHTER_ICON_FRAMES]);
      break;
    case MICON_PICKLEBALL: {
      // A paddle and a ball bouncing off it
      d.fillCircle(cx - 3, cy + 1, 8);
      d.setColor(BLACK);
      d.fillCircle(cx - 3, cy + 1, 6);
      d.setColor(WHITE);
      d.drawCircle(cx - 3, cy + 1, 6);
      for (int k = 0; k < 3; k++) d.drawLine(cx + 3 + k, cy + 7, cx + 9 + k, cy + 13);
      unsigned long u = t % 800;
      float p = u / 800.0f;
      int lift = (int)(40.0f * p * (1.0f - p));  // up to 10 px
      d.fillCircle(cx + 9, cy - 3 - lift, 2);
      break;
    }
    case MICON_CATCHER: {
      // A coin dropping into a basket
      int fy = (int)((t / 60) % 14);
      d.drawCircle(cx, y + 3 + fy, 4);
      d.drawVerticalLine(cx, y + 1 + fy, 5);
      d.drawLine(x + 4, cy + 4, x + 24, cy + 4);
      d.drawLine(x + 4, cy + 4, x + 8, y + 27);
      d.drawLine(x + 24, cy + 4, x + 20, y + 27);
      d.drawLine(x + 8, y + 27, x + 20, y + 27);
      d.drawLine(x + 10, cy + 4, x + 12, y + 27);
      d.drawLine(x + 18, cy + 4, x + 16, y + 27);
      break;
    }
    case MICON_SOLO:
      face(d, cx, cy, 10, (t % 2400) < 150);
      break;
    case MICON_FRIENDS:
      face(d, cx - 7, cy + 2, 7, (t % 2400) < 150);
      face(d, cx + 7, cy + 2, 7, ((t + 900) % 2400) < 150);
      break;
    case MICON_JOIN: {
      // A door with an arrow going in
      d.drawRect(x + 14, y + 3, 12, 22);
      d.fillCircle(x + 17, cy, 1);
      int s = (int)((t / 120) % 5);
      d.drawHorizontalLine(x + 1 + s, cy, 10);
      d.drawLine(x + 11 + s, cy, x + 7 + s, cy - 4);
      d.drawLine(x + 11 + s, cy, x + 7 + s, cy + 4);
      break;
    }
    case MICON_START: {
      // A star that twinkles bigger and smaller
      int r = (t / 300) % 2 ? 11 : 9;
      for (int k = 0; k < 5; k++) {
        float a1 = -1.5708f + k * 1.2566f, a2 = a1 + 0.6283f, a3 = a1 + 1.2566f;
        int ox = cx + (int)(r * cosf(a1)), oy = cy + (int)(r * sinf(a1));
        int ix = cx + (int)(r * 0.42f * cosf(a2)), iy = cy + (int)(r * 0.42f * sinf(a2));
        int nx = cx + (int)(r * cosf(a3)), ny = cy + (int)(r * sinf(a3));
        d.drawLine(ox, oy, ix, iy);
        d.drawLine(ix, iy, nx, ny);
      }
      break;
    }
    case MICON_REPLAY: {
      // A circular arrow chasing its tail, turning: an arc with an arrowhead
      // at its leading end pointing the way it goes round
      int a0 = (int)((t / 40) % 360);
      for (int a = 0; a <= 280; a += 4) {
        float r = (a0 + a) * 0.017453f;
        d.setPixel(cx + (int)lroundf(10 * cosf(r)), cy + (int)lroundf(10 * sinf(r)));
        d.setPixel(cx + (int)lroundf(9 * cosf(r)), cy + (int)lroundf(9 * sinf(r)));
      }
      float e = (a0 + 280) * 0.017453f;
      float ex = cx + 9.5f * cosf(e), ey = cy + 9.5f * sinf(e);   // the arc's end
      float tx = -sinf(e), ty = cosf(e);                          // the way it turns
      float nx = cosf(e), ny = sinf(e);                           // out from the centre
      int px = (int)lroundf(ex + 5 * tx), py = (int)lroundf(ey + 5 * ty);  // the tip
      for (float k = -4; k <= 4; k += 0.5f)
        d.drawLine(px, py, (int)lroundf(ex + k * nx), (int)lroundf(ey + k * ny));
      break;
    }
    case MICON_EASY:
    case MICON_MEDIUM:
    case MICON_HARD: {
      // A speedometer: the needle low for easy, straight up for medium, high
      // for hard, with a little wobble like a real one
      const int gx = cx, gy = y + 22, R = 12;
      for (int a = 180; a <= 360; a += 3) {                      // the dial (top half)
        float r = a * 0.017453f;
        d.setPixel(gx + (int)lroundf(R * cosf(r)), gy + (int)lroundf(R * sinf(r)));
        d.setPixel(gx + (int)lroundf((R - 1) * cosf(r)), gy + (int)lroundf((R - 1) * sinf(r)));
      }
      for (int k = 0; k <= 4; k++) {                             // ticks
        float r = (180 + k * 45) * 0.017453f;
        d.drawLine(gx + (int)lroundf((R - 4) * cosf(r)), gy + (int)lroundf((R - 4) * sinf(r)),
                   gx + (int)lroundf((R - 2) * cosf(r)), gy + (int)lroundf((R - 2) * sinf(r)));
      }
      d.drawHorizontalLine(gx - R, gy, 2 * R + 1);               // the base
      float base = icon == MICON_EASY ? 215 : icon == MICON_MEDIUM ? 270 : 325;
      float wob = 4 * sinf(t * (icon == MICON_HARD ? 0.012f : 0.006f));
      float r = (base + wob) * 0.017453f;
      int nx = gx + (int)lroundf((R - 3) * cosf(r)), ny = gy + (int)lroundf((R - 3) * sinf(r));
      d.drawLine(gx, gy, nx, ny);
      d.drawLine(gx + 1, gy, nx + 1, ny);
      d.fillRect(gx - 1, gy - 2, 3, 3);                          // the hub
      break;
    }
    case MICON_HOME:
      d.drawLine(x + 3, cy, cx, y + 3);
      d.drawLine(cx, y + 3, x + 25, cy);
      d.drawRect(x + 6, cy, 17, 12);
      d.drawRect(cx - 2, cy + 5, 5, 7);
      break;
    case MICON_GAMES: {
      // Four game tiles; the lit one goes round, like picking a game
      static const uint8_t ORDER[4] = {0, 1, 3, 2};
      int lit = ORDER[(t / 300) % 4];
      for (int i = 0; i < 4; i++) {
        int tx = x + 3 + (i % 2) * 12, ty = y + 3 + (i / 2) * 12;
        if (i == lit) d.fillRect(tx, ty, 10, 10);
        else d.drawRect(tx, ty, 10, 10);
      }
      break;
    }
    case MICON_BACK:
      d.drawLine(x + 6, cy, x + 14, cy - 8);
      d.drawLine(x + 6, cy, x + 14, cy + 8);
      d.drawLine(x + 7, cy, x + 15, cy - 8);
      d.drawLine(x + 7, cy, x + 15, cy + 8);
      d.fillRect(x + 8, cy - 1, 14, 3);
      break;
    default:
      break;
  }
}

// One choice at a time on a card: its picture on the left, its name big on
// the right (or across the card when the name is long), the menu's title
// small above, and a dot per choice below (filled for this one).
void drawMenuCard(SSD1306Wire &d, const char *title, const char *const *options, int count,
                  int selected, unsigned long t) {
  d.clear();
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  d.setFont(ArialMT_Plain_10);
  d.drawString(64, 0, title);
  d.drawRect(2, 13, 124, 36);

  const char *label = options[selected];
  uint8_t icon = menuIconFor(label);
  d.setFont(ArialMT_Plain_16);
  int w = d.getStringWidth(label);
  // Easy is practice: say so on its card, small, under the name
  const char *note = strcmp(label, "Easy") == 0 ? "No high scores" : nullptr;
  if (icon != MICON_NONE && w <= 84) {
    drawMenuIcon(d, icon, 5, 17, t);
    d.drawString(81, note ? 15 : 21, label);
    if (note) {
      d.setFont(ArialMT_Plain_10);
      d.drawString(81, 34, note);
    }
  } else if (w <= 118) {
    d.drawString(64, 21, label);
  } else {
    d.setFont(ArialMT_Plain_10);
    d.drawString(64, 25, label);
  }

  // While a kid is new to the buttons: what they do, instead of the dots
  if (holdHintsVisible()) {
    drawPressHints(d, t, "Hold: pick");
    return;
  }
  int x0 = 64 - (count - 1) * 5;
  for (int i = 0; i < count; i++) {
    if (i == selected) d.fillCircle(x0 + i * 10, 56, 2);
    else d.drawCircle(x0 + i * 10, 56, 2);
  }
}

// "Tap: next" beside a press (a dot in a ring), and holdLabel beside a little
// bar that keeps filling like a real hold, along the bottom row
void drawPressHints(SSD1306Wire &d, unsigned long t, const char *holdLabel) {
  d.setFont(ArialMT_Plain_10);
  d.setTextAlignment(TEXT_ALIGN_LEFT);
  // Hold (the bar filling) on the left, tap on the right
  int fill = (int)((t % 1600) * 10 / 1600);
  d.drawRect(1, 54, 12, 6);
  d.fillRect(2, 55, fill, 4);
  d.drawString(17, 51, holdLabel);
  d.fillCircle(75, 57, 2);
  d.drawCircle(75, 57, 4);
  d.drawString(82, 51, "Tap: next");
}
