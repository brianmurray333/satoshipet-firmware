#include "game_time.h"
#include <Preferences.h>
#include <time.h>
#include <esp_task_wdt.h>
#include "watchdog.h"
#include "config.h"
#include <ArduinoJson.h>
#include "hold_press.h"
#include "ui_bits.h"
#include "sound.h"

extern bool anyButtonDown();

static int s_limitMin = 0;          // 0 = no limit
static int s_bonusMin = 0;          // a parent's "+15 min today"
static String s_day;                // the day s_seconds belongs to
static long s_seconds = 0;          // played today (finished sessions)
static unsigned long s_sessionStart = 0;  // millis() of the session in progress, 0 if none
static bool s_pending = false;      // a report still to send
static bool s_wasUpBefore = false;  // time was already up when the session began

static void save() {
  Preferences p;
  p.begin("gametime", false);
  p.putString("day", s_day);
  p.putLong("sec", s_seconds);
  p.putInt("limit", s_limitMin);
  p.putInt("bonus", s_bonusMin);
  p.end();
}

String gameTimeDay() {
  time_t now = time(nullptr);
  if (now < 1600000000) return "";  // clock not set yet
  struct tm t;
  localtime_r(&now, &t);
  char buf[11];
  strftime(buf, sizeof(buf), "%Y-%m-%d", &t);
  return String(buf);
}

// A new local day starts from zero (and without yesterday's bonus)
static void rollDay() {
  String today = gameTimeDay();
  if (today.length() && today != s_day) {
    s_day = today;
    s_seconds = 0;
    s_bonusMin = 0;
    save();
  }
}

void gameTimeBegin() {
  Preferences p;
  p.begin("gametime", true);
  s_day = p.getString("day", "");
  s_seconds = p.getLong("sec", 0);
  s_limitMin = p.getInt("limit", 0);
  s_bonusMin = p.getInt("bonus", 0);
  p.end();
}

void gameTimeApplyServer(int limitMin, int bonusMin, long serverSeconds, const String &day) {
  rollDay();
  bool changed = limitMin != s_limitMin;
  s_limitMin = max(0, limitMin);
  if (day.length() && day == s_day) {
    if (bonusMin != s_bonusMin) changed = true;
    s_bonusMin = max(0, bonusMin);
    // The server keeps the highest total it has seen (e.g. from before a reset)
    if (serverSeconds > s_seconds) {
      s_seconds = serverSeconds;
      changed = true;
    }
  }
  if (changed) save();
}

bool gameTimeLimited() { return s_limitMin > 0; }

long gameTimeRemaining() {
  if (!gameTimeLimited()) return LONG_MAX;
  rollDay();
  long used = s_seconds;
  if (s_sessionStart) used += (millis() - s_sessionStart) / 1000;
  return (long)(s_limitMin + s_bonusMin) * 60 - used;
}

bool gameTimeUp() { return gameTimeLimited() && gameTimeRemaining() <= 0; }

String gameTimeLeftLabel() {
  if (!gameTimeLimited()) return "";
  long left = max(0L, gameTimeRemaining());
  return String((left + 59) / 60) + " min left";
}

// The report goes out with the next background sync (net_worker.h): the
// request is built here, and its answer applied here, on the main loop.
bool gameTimeAddReport(NetBatch &batch) {
  extern GanamosConfig ganamosConfig;
  if (!s_pending || s_day.length() == 0 || ganamosConfig.deviceId.length() == 0) return false;
  JsonDocument body;
  body["day"] = s_day;
  body["seconds"] = s_seconds;
  String payload;
  serializeJson(body, payload);
  NetRequest *r = batch.add("/api/device/game-time?deviceId=" + ganamosConfig.deviceId, true, payload);
  if (!r) return false;
  r->tag = NET_TAG_GAME_TIME;
  r->maxResponse = 600;
  // Which total went out, so a session that ended meanwhile still gets sent
  snprintf(r->ref, sizeof(r->ref), "%s|%ld", s_day.c_str(), s_seconds);
  netAddIdentity(*r);
  return true;
}

void gameTimeApplyReport(const NetBatch &batch) {
  for (uint8_t i = 0; i < batch.count; i++) {
    const NetRequest &r = batch.req[i];
    if (r.tag != NET_TAG_GAME_TIME || r.code == NET_SKIPPED) continue;
    const char *bar = strchr(r.ref, '|');
    if (!bar) continue;
    String day = String(r.ref).substring(0, bar - r.ref);
    long sent = atol(bar + 1);
    bool done = false;
    if (r.code == 200) {
      int limit = s_limitMin, bonus = s_bonusMin;
      long serverSec = -1;
      JsonDocument doc;
      if (r.response.length() < 600 && !deserializeJson(doc, r.response)) {
        limit = doc["gameLimitMin"] | limit;
        bonus = doc["gameBonusMin"] | bonus;
        serverSec = doc["gameSecondsToday"] | -1L;
      }
      gameTimeApplyServer(limit, bonus, serverSec, day);
      done = true;
    } else if (r.code == 400 || r.code == 404) {
      done = true;  // a bad day or an unknown pet: it never will be saved
    }
    // A later session (or a new day) still needs its own report
    if (done && (day != s_day || s_seconds <= sent)) s_pending = false;
  }
}

void gameTimeSessionStart() {
  rollDay();
  s_wasUpBefore = gameTimeUp();
  s_sessionStart = millis();
}

void gameTimeSessionEnd() {
  if (!s_sessionStart) return;
  long played = (millis() - s_sessionStart) / 1000;
  s_sessionStart = 0;
  rollDay();
  if (played <= 0) return;
  s_seconds = min(86400L, s_seconds + played);
  save();
  if (gameTimeDay().length()) {
    s_pending = true;
    extern void requestSyncSoon();
    requestSyncSoon();  // reported in the background, not while the menu waits
  }
}

// A full-screen message; returns after a tap or hold, or `timeoutMs`
static void message(SSD1306Wire &d, const char *title, const char *l1, const char *l2, const char *foot, unsigned long timeoutMs) {
  holdPressSwallow();
  unsigned long start = millis();
  while (millis() - start < timeoutMs) {
    feedWatchdog();
    soundUpdate();
    d.clear();
    d.setTextAlignment(TEXT_ALIGN_CENTER);
    d.setFont(ArialMT_Plain_16);
    d.drawString(64, 2, title);
    d.setFont(ArialMT_Plain_10);
    if (l1) d.drawString(64, 24, l1);
    if (l2) d.drawString(64, 36, l2);
    if (foot) d.drawString(64, 52, foot);
    d.display();
    if (holdPressUpdate(anyButtonDown()) != PRESS_NONE) break;
    delay(25);
  }
  holdPressSwallow();
}

// Out of game time: a crescent moon with drifting z's and twinkling stars,
// the title and two lines beside it. Returns after a tap or hold, or timeoutMs.
static void moonMessage(SSD1306Wire &d, const char *title, const char *l1, const char *l2, unsigned long timeoutMs) {
  holdPressSwallow();
  unsigned long start = millis();
  while (millis() - start < timeoutMs) {
    feedWatchdog();
    soundUpdate();
    unsigned long t = millis() - start;
    d.clear();
    d.fillCircle(22, 26, 14);
    d.setColor(BLACK);
    d.fillCircle(28, 22, 13);
    d.setColor(WHITE);
    static const int8_t SX[4] = {6, 40, 44, 14}, SY[4] = {8, 6, 40, 50};
    for (int k = 0; k < 4; k++)
      if (((t / 250) + k) % 3) uiSpark(d, SX[k], SY[k], 1 + ((t / 500) + k) % 2);
    d.setFont(ArialMT_Plain_10);
    d.setTextAlignment(TEXT_ALIGN_LEFT);
    for (int k = 0; k < 3; k++) {
      long z = ((long)t - k * 500);
      if (z < 0) continue;
      z %= 1500;
      d.drawString(34 + k * 4, 30 - (int)(z / 80) - k * 6, "z");
    }
    d.setColor(BLACK);
    d.fillRect(50, 0, 78, 64);   // keep the z's out of the words
    d.setColor(WHITE);
    d.setFont(ArialMT_Plain_16);
    d.drawString(52, 4, title);
    d.setFont(ArialMT_Plain_10);
    if (l1) d.drawString(52, 28, l1);
    if (l2) d.drawString(52, 40, l2);
    d.display();
    if (holdPressUpdate(anyButtonDown()) != PRESS_NONE) break;
    delay(25);
  }
  holdPressSwallow();
}

bool gameTimeGate(SSD1306Wire &d) {
  if (!gameTimeLimited()) return true;
  long left = gameTimeRemaining();
  if (left <= 0) {
    // Hours and minutes until local midnight, when games come back
    String when = "tomorrow";
    time_t now = time(nullptr);
    if (now > 1600000000) {
      struct tm t;
      localtime_r(&now, &t);
      int mins = (23 - t.tm_hour) * 60 + (60 - t.tm_min);
      when = "in " + String(mins / 60) + "h " + String(mins % 60) + "m";
    }
    moonMessage(d, "Time's up!", "Games are back", when.c_str(), 8000);
    return false;
  }
  if (left <= 60) {
    message(d, "Last game", "for today!", nullptr, "Tap: OK", 6000);
  } else if (left <= 5 * 60) {
    String l1 = String((left + 59) / 60) + " min of game time";
    message(d, "Almost done", l1.c_str(), "left today", "Tap: OK", 6000);
  }
  return true;
}

void gameTimeAfterSession(SSD1306Wire &d) {
  if (!s_wasUpBefore && gameTimeUp()) {
    moonMessage(d, "That's all!", "That was the last", "game for today", 6000);
  }
}
