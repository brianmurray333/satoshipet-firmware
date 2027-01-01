  #include <Wire.h>
  #include <algorithm>
  #include <Preferences.h>
  #include <nvs.h>
  #include <WiFi.h>
  #include "HT_SSD1306Wire.h"
  #include <HTTPClient.h>
  #include <ArduinoJson.h>
  #include <time.h>
  #include "config.h"
  #include "pet_blob.h"
#include "shop.h"
  #include "economy.h"
  #include "button_handler.h"
#include "setup_screens.h"
#include "wifi_connected.h"
  #include "display_assets.h"
  #include "espnow_comm.h"
  #include "pickleball.h"
#include "game_rooms.h"
#include "setup_portal.h"
#include "game_time.h"
#include "fact_art.h"
#include "menu_icons.h"
#include "net_worker.h"
#include "ota_update.h"
#include "version.h"
#include "known_networks.h"
#include "setup_logic.h"
#include "released_games.h"
#include "pb_cues.h"
#include "new_games.h"
  #include <esp_log.h>
  #include <esp_task_wdt.h>  // Watchdog timer support (framework auto-initializes)
  #include "watchdog.h"
  #include <esp_idf_version.h>
  #include <esp_sleep.h>
  #include <esp_system.h>  // esp_reset_reason()
  #include <esp_wifi.h>
  #include <driver/gpio.h>
  #include <driver/rtc_io.h>  // button pull-ups that last through deep sleep
  #include <esp_timer.h>
  #include "sound.h"
  #include "hold_press.h"

  // Keep declarations explicit so this sketch builds consistently with both
  // Arduino IDE and non-IDE toolchains such as PlatformIO/Wokwi.
  bool isQuietHours();
  bool isQuietHourNow(int hour);             // config.cpp
  void quietHoursRange(int &start, int &end);  // config.cpp
  void playLowBatterySound();
  void handleFactoryReset();
  void forgetPreviousOwner();
  void playButtonChirp();
  void playMenuSelectTone();
  void VextON();
  void playDeathSound();
  void playSadSound();
  void wifiRadioOff();
  float getBatteryVoltage();
  bool isBatteryCharging();
  void wifiStartConnect();
  void wifiService();
  bool wifiReady();
  void invalidateRender();
  void playMenuSelectToneBlocking();
  void readButtons(bool &prgDown, bool &externalDown);

  // Debug logging - comment out to disable verbose logs and save memory
  // #define DEBUG_LOGGING

  // Vext (the screen's power switch, active LOW) comes from the board's pin
  // map: GPIO 36 on the Heltec V3. This used to be redefined as 21, which is
  // the screen's RESET pin, so the screen's power was never switched on and it
  // ran dim or blank on boards that don't power it some other way.
  #define BUTTON_PIN_PRG 0      // PRG button
  #define BUTTON_PIN_EXTERNAL 2 // External button
  #define RGB_LED 35            // Heltec V3 RGB LED pin
  #define BUZZER_PIN 48         // Piezo buzzer pin
  #define ADC_CTRL 37           // GPIO37 - Control pin to enable battery voltage divider
  #define VBAT_PIN 1            // GPIO1 - Battery voltage ADC reading pin (ADC1_CH0)
  // Heltec WiFi Kit 32 V3 (ESP32-S3) voltage divider: 100kΩ/390kΩ = multiply by 4.9

  #ifdef WOKWI_SIMULATOR
  // Wokwi's standalone SSD1306 part has no reset pin. The real Heltec OLED
  // does, so preserve the hardware behavior in the normal build.
  SSD1306Wire display(0x3c, 400000, SDA_OLED, SCL_OLED, GEOMETRY_128_64, -1);
  #else
  SSD1306Wire display(0x3c, 500000, SDA_OLED, SCL_OLED, GEOMETRY_128_64, RST_OLED);
  #endif

  // Function to dim OLED display (SSD1306 commands)
  // Based on Heltec forum: contrast control may not work well on V2.0+ boards
  // Using multiple SSD1306 commands for better dimming effect
  void setOLEDContrast(uint8_t contrast) {
    Wire.beginTransmission(0x3c);
    Wire.write(0x00); // Command mode
    
    // Set contrast (0x81)
    Wire.write(0x81);
    Wire.write(contrast);
    
    // Set precharge period (0xD9) - affects brightness
    // Lower values = dimmer, but too low causes flicker
    if (contrast < 128) {
      Wire.write(0xD9);
      Wire.write(0x11); // Dim: phase 1 = 1, phase 2 = 1 (minimum)
    } else {
      Wire.write(0xD9);
      Wire.write(0xF1); // Bright: phase 1 = 15, phase 2 = 1 (default)
    }
    
    // Set VCOMH deselect level (0xDB) - affects brightness
    if (contrast < 128) {
      Wire.write(0xDB);
      Wire.write(0x20); // Dim: 0.77 * VCC (lower voltage = dimmer)
    } else {
      Wire.write(0xDB);
      Wire.write(0x40); // Bright: 0.83 * VCC (default)
    }
    
    Wire.endTransmission();
    
    // Also try library method as backup
    display.setContrast(contrast);
  }

  bool isPaired = false;  
  unsigned long lastUpdate = 0;
  // Server pollInterval is in seconds; clamp so config can't create a battery-heavy loop.
  const long DEFAULT_POLL_INTERVAL_S = 60;
  const long MIN_POLL_INTERVAL_S = 60;
  const long MAX_POLL_INTERVAL_S = 3600;
  // Display off/screensaver: check every 5 min so new jobs and earned sats
  // wake the pet (each check is a ~1 s fast reconnect + one request)
  const unsigned long IDLE_POLL_INTERVAL_MS = 300000UL;
  const unsigned long DECAY_CHECK_INTERVAL_MS = 60000UL;
  bool buttonPressed = false;
  bool consumeButtonUntilRelease = false;
  bool lastSyncSucceeded = false;
  bool syncAttempted = false;  // a sync has been tried since boot (success or not)
  // Syncs failed in a row; the warning icon waits for two, so one slow or
  // dropped request (a server hiccup, a weak signal) doesn't flag a problem
  int syncFailStreak = 0;
  unsigned long buttonPressTime = 0;
  unsigned long lastButtonPress = 0;
  bool hadSavedConfigOnBoot = false; // Track if we loaded saved config on boot
  int consecutiveConfig404s = 0;
  const int CONFIG_404_THRESHOLD = 3;
  // Unpaired on Wi-Fi: check-ins in a row that got no answer from Ganamos (a
  // guest or filtered network); after a few the pairing screen says so
  ServerReach serverReach;
  const unsigned long CONFIG_404_RECHECK_MS = 12000;  // next check after a 404
  // WiFi reconnection with exponential backoff
  unsigned long lastWifiReconnectAttempt = 0;
  int wifiReconnectAttempts = 0;
  const int WIFI_MAX_QUICK_RETRIES = 5;  // After 5 quick failures, slow down significantly
  const unsigned long WIFI_MIN_BACKOFF_MS = 5000;  // Start with 5 seconds between attempts
  const unsigned long WIFI_MAX_BACKOFF_MS = 300000;  // Max 5 minutes between attempts
  bool wifiConfigPortalRequested = false;  // Flag to enter WiFi setup mode
  // Non-blocking WiFi connection state (driven by WiFi.onEvent + wifiService())
  volatile bool wifiHasIp = false;
  volatile bool wifiDisconnectEvt = false;
  bool wifiConnecting = false;
  // True only after a connect attempt failed; the radio being off on purpose
  // (between polls, display off) is not a failure and shows no WiFi-off icon.
  bool wifiLastConnectFailed = false;
  // Failed joins in a row (reset by a successful one). Away from home the
  // saved network isn't there: retrying every few minutes empties the battery
  // (each try scans for up to ~10 s). So check-ins back off, then stop, and
  // only a press (the pet being woken) tries again; see wifiRequestConnect.
  int wifiFailStreak = 0;
  const int WIFI_SLOW_AFTER = 3;    // then a background try every 30 min
  const int WIFI_PAUSE_AFTER = 6;   // then none until someone wakes the pet
  const unsigned long WIFI_SLOW_RETRY_MS = 30UL * 60UL * 1000UL;
  // When "Not now" was picked on the "Can't find Wi-Fi" prompt
  unsigned long wifiPromptSnoozedAt = 0;
  bool wifiPromptSnoozed = false;
  // Holding on the home screen with no Wi-Fi: the hold line and then "Let go
  // to join a new Wi-Fi" are on screen (the normal screens wait meanwhile)
  bool homeHoldUi = false;
  bool wifiFastAttempt = false;
  // Looking for any of the pet's saved networks (known_networks.h) after the
  // last one didn't answer: a scan, then a join of the strongest one in range
  bool wifiScanningKnown = false;
  unsigned long wifiConnectStart = 0;
  const unsigned long WIFI_CONNECT_TIMEOUT_MS = 10000;
  const unsigned long WIFI_FAST_CONNECT_TIMEOUT_MS = 4000;
  bool syncPending = false;            // A scheduled sync is waiting for an IP
  bool syncInFlight = false;           // A sync is with the background worker (or its result not yet applied)
  bool syncRequested = false;          // requestSyncSoon(): sync at the next chance, not at the next poll
  unsigned long syncStartedAt = 0;
  unsigned long lastDecayCheck = 0;
  unsigned long lastBatteryCheck = 0;
  // Debounced buttons (button_handler.h)
  DebouncedButton dbPrg;
  DebouncedButton dbExt;
  // Redraw throttling for the main render chain
  uint32_t lastRenderKey = 0;
  unsigned long lastRenderAt = 0;
  enum ButtonSource {
    BUTTON_SOURCE_NONE,
    BUTTON_SOURCE_EXTERNAL,
    BUTTON_SOURCE_PRG,
    BUTTON_SOURCE_BOTH
  };
  ButtonSource lastButtonSource = BUTTON_SOURCE_NONE;
  void logCurrentPairingState();
  bool confirmFactoryReset();
  void renderFactoryResetPrompt(int selectedOption);

  // Menu system state
  bool inMenuMode = false;
  bool gamesMenuOpen = false;  // the games, their menus or a room are running (runGamesMenu)
  int currentMenuOption = 0; // 0=Feed, 1=Play, 2=Home
  unsigned long lastMenuCycle = 0;

  // Screensaver settings for power saving
#ifdef WOKWI_SIMULATOR
  // Accelerate power-state transitions so sleep/wake can be covered quickly.
  const unsigned long SCREENSAVER_TIMEOUT = 15000;
  const unsigned long BITCOIN_FACTS_TIMEOUT = 30000;
  const unsigned long SCREENSAVER_DISPLAY_OFF_TIMEOUT = 45000;
  const unsigned long BATTERY_CHECK_INTERVAL = 5000;
#else
  const unsigned long SCREENSAVER_TIMEOUT = 30000; // Dim after 30 seconds
  const unsigned long BITCOIN_FACTS_TIMEOUT = 45000; // Brief facts screen
  const unsigned long SCREENSAVER_DISPLAY_OFF_TIMEOUT = 60000; // Off after one minute
  const unsigned long BATTERY_CHECK_INTERVAL = 60000;
#endif
  float cachedBatteryVoltage = 0.0f;
  unsigned long lastBatteryVoltageSample = 0;
  bool batteryVoltageSampled = false;  // a 0 V reading (USB, no battery) is a valid cached value too
  float batteryScale = 0;            // divider scale, 0 until loaded (see getBatteryVoltage)
  bool batteryCharging = false;      // worked out from the voltage (see getBatteryVoltage)
  uint8_t NORMAL_BRIGHTNESS = 255;  // Full brightness (non-const so it can be extern)
  uint8_t DIM_BRIGHTNESS = 10;      // Dimmed brightness (much lower for V2.0+ boards that don't respond well to contrast)
  bool isScreensaverActive = false;
  bool isBitcoinFactsActive = false;
  bool isDisplayOff = false;
  int bitcoinFactsForSession[3] = {0, 1, 2}; // 3 facts to show in this session
  int onboardingStep = 0;
  unsigned long bitcoinFactsStartTime = 0; // When facts mode started  // Track if display is completely off (power saving mode)

  // Low battery warning state
  bool isLowBatteryWarningActive = false;
  unsigned long lowBatteryWarningStartTime = 0;
  bool lowBatteryAlertPlayed = false; // Prevent repeated alerts

  const unsigned long HOLD_PRESS_MIN = HOLD_SELECT_MS;
  const unsigned long SHORT_PRESS_MAX = HOLD_PRESS_MIN - 1;
  const unsigned long VERY_LONG_PRESS = 10000; // 10 seconds to prevent accidental factory reset

  bool notificationActive = false;
  bool notificationReturnToSleep = false;
  unsigned long notificationStarted = 0;
  const unsigned long NOTIFICATION_DURATION = 6000;
  int petWarning = 0;
  bool pressOnFaintAlert = false;   // the press began on the fainted alert

  void wakeForNotification() {
    notificationReturnToSleep |= isScreensaverActive || isDisplayOff;
    notificationActive = true;
    notificationStarted = millis();
    if (isDisplayOff) {
      VextON();
      delay(100);
      display.init();
    }
    isDisplayOff = isScreensaverActive = isBitcoinFactsActive = false;
    setOLEDContrast(NORMAL_BRIGHTNESS);
  }

  // LiPo voltage -> charge, for a cell at rest or under the pet's light load
  static int percentFromVoltage(float voltage) {
    int percentage;
    if (voltage >= 4.15) percentage = 100;
    else if (voltage >= 4.0) percentage = 85 + (int)((voltage - 4.0) / 0.15 * 15);
    else if (voltage >= 3.85) percentage = 60 + (int)((voltage - 3.85) / 0.15 * 25);
    else if (voltage >= 3.7) percentage = 40 + (int)((voltage - 3.7) / 0.15 * 20);
    else if (voltage >= 3.5) percentage = 15 + (int)((voltage - 3.5) / 0.2 * 25);
    else if (voltage >= 3.2) percentage = 5 + (int)((voltage - 3.2) / 0.3 * 10);
    else if (voltage >= 3.0) percentage = (int)((voltage - 3.0) / 0.2 * 5);
    else percentage = 0;
    return constrain(percentage, 0, 100);
  }

  // The charge shown. While discharging it never creeps back up by a few
  // points (noise, or the cell recovering after a game): only a real rise of
  // 5+ points, or charging, moves it up.
  // For the check-in: "&battMv=3871&battPct=62&chg=0" ("" with no cell), so
  // Ganamos can chart how fast each pet drains
  String batteryQuery() {
    if (!batteryVoltageSampled || cachedBatteryVoltage < 2.5f) return "";
    return "&battMv=" + String((int)roundf(cachedBatteryVoltage * 1000)) + "&battPct=" +
           String(percentFromVoltage(cachedBatteryVoltage)) + "&chg=" + (batteryCharging ? "1" : "0");
  }

  int getBatteryPercentage() {
    static int shown = -1;
    int pct = percentFromVoltage(getBatteryVoltage());
    if (shown < 0 || isBatteryCharging() || pct < shown || pct >= shown + 5) shown = pct;
    return shown;
  }

  // Battery icon bars 0-3, from the same charge as the percentage (they used
  // to disagree: full bars at 68%), with a little hysteresis between bars.
  int getBatteryLevel() {
    static int level = -1;
    int pct = getBatteryPercentage();
    int target = pct >= 67 ? 3 : pct >= 34 ? 2 : pct >= 10 ? 1 : 0;
    if (level < 0 || target < level) {
      level = target;
    } else if (target > level && pct >= (target == 3 ? 70 : target == 2 ? 37 : 13)) {
      level = target;  // up only a few points past the line, so it doesn't flicker
    }
    return level;
  }

  // Charging detection requires a hardware status signal, not a voltage guess.
  // A LiPo can't keep the board running below ~3 V, so if we are running and
  // the sense pin reads under 3 V, USB is what powers us: no battery, a bad
  // lead, a cell that's flat or protection-tripped, or a misread divider.
  // Low-battery alerts and the radio-off power save are skipped then.
  bool batteryPresent() {
    return getBatteryVoltage() >= 3.0f;
  }

  // Boot diagnostic: read the sense pin with the divider switch at each level,
  // so a log shows which level is right and what the battery really reads.
  void logBatteryProbe() {
    analogReadResolution(12);
    analogSetAttenuation(ADC_11db);
    pinMode(ADC_CTRL, OUTPUT);
    for (int level : {HIGH, LOW}) {
      digitalWrite(ADC_CTRL, level);
      delay(10);
      long sum = 0, lo = 100000, hi = 0;
      for (int i = 0; i < 8; i++) {
        int mv = analogReadMilliVolts(VBAT_PIN);
        sum += mv; if (mv < lo) lo = mv; if (mv > hi) hi = mv;
        delay(2);
      }
      float pinMv = sum / 8.0f;
      Serial.printf("🔋 Probe ctrl=%s: pin %.0f mV (min %ld max %ld) -> %.2f V battery\n",
                    level == HIGH ? "HIGH" : "LOW", pinMv, lo, hi, pinMv / 1000.0f * 4.9f);
    }
    // getBatteryVoltage() sets the level it settles on next time it samples.
  }

  // One line per battery sample: voltage, percent, and how fast it's moving.
  // Rising while plugged in means it charges; flat or falling means it doesn't.
  void logBatteryTrend(unsigned long now) {
    static float firstV = -1, lastV = -1;
    static unsigned long firstAt = 0, lastAt = 0;
    float v = cachedBatteryVoltage;
    if (firstV < 0) { firstV = lastV = v; firstAt = lastAt = now; }
    float mins = (now - lastAt) / 60000.0f;
    float totalMins = (now - firstAt) / 60000.0f;
    Serial.printf("🔋 Battery %.3f V %d%% | %+.0f mV/min recent | %+.0f mV over %.0f min | %s\n",
                  v, getBatteryPercentage(),
                  mins > 0.1f ? (v - lastV) * 1000.0f / mins : 0.0f,
                  (v - firstV) * 1000.0f, totalMins,
                  batteryCharging ? "charging" : v >= 3.0f ? "on battery" : "too low to run on: USB power");
    lastV = v; lastAt = now;
  }

  // ===== Battery measurement =====
  // The cell is read through a 390k/100k divider (x4.9) that ADC_CTRL switches
  // on only while sampling. The board can't tell us it's charging, so that's
  // worked out from the voltage: plugging in makes it jump up (and keep
  // rising), unplugging makes it drop. The divider's resistors are only
  // nominally x4.9 (a few % off is a few % to 20% of charge); while charging
  // the charger holds the cell at exactly 4.20 V, so when the reading sits
  // still near the top while charging, the pet corrects its own scale from it
  // (kept in flash, a little at a time, within +-6%).
  static const float BATT_DIVIDER_NOMINAL = 4.9f;
  static const float BATT_CHARGE_VOLTS = 4.20f;
  static float battHistory[6];       // the last samples (about one a minute)
  static unsigned long battHistoryAt[6];
  static uint8_t battHistoryN = 0;
  static bool battCalibratedThisCharge = false;

  static void loadBatteryScale() {
    if (batteryScale > 0) return;
    batteryScale = BATT_DIVIDER_NOMINAL;
    Preferences p;
    if (p.begin("battery", true)) {
      float saved = p.getFloat("scale", 0);
      p.end();
      if (saved > BATT_DIVIDER_NOMINAL * 0.94f && saved < BATT_DIVIDER_NOMINAL * 1.06f) batteryScale = saved;
    }
    if (batteryScale != BATT_DIVIDER_NOMINAL) Serial.printf("Battery: calibrated scale x%.4f\n", batteryScale);
  }

  bool isBatteryCharging() {
    return batteryCharging;
  }

  // One careful reading of the cell: settle, discard the first conversion,
  // take 32 and average the middle 16 (drops spikes from the radio).
  static int adcOnLevel = -1;  // divider enable polarity, found on first read
  static float readBatteryVoltsNow() {
    analogReadResolution(12);
    // 11 dB, the same range everything else reads at: analogReadMilliVolts
    // keeps the calibration made for the pin's first range, so switching to
    // 6 dB here read every cell ~1.85x high (3.2 V as 5.9 V, 3.9 V as 7.3 V)
    analogSetPinAttenuation(VBAT_PIN, ADC_11db);
    pinMode(ADC_CTRL, OUTPUT);
    // ADC_CTRL's polarity differs between Heltec V3 board revisions. With the
    // divider OFF the pin isn't at 0: on some boards it floats up toward the
    // cell through the 390k (one read 1.54 V at the pin, "7.5 V"), so "reads
    // something" doesn't tell on from off. Read both levels and take the one
    // that gives a believable cell voltage; if both do, the lower one (off
    // floats high). Nothing believable (no cell): try again next time.
    if (adcOnLevel < 0) {
      float volts[2] = {0, 0};
      const int levels[2] = {HIGH, LOW};
      for (int k = 0; k < 2; k++) {
        digitalWrite(ADC_CTRL, levels[k]);
        delay(20);
        analogReadMilliVolts(VBAT_PIN);
        uint16_t probe[8];
        for (int i = 0; i < 8; i++) probe[i] = analogReadMilliVolts(VBAT_PIN);
        std::sort(probe, probe + 8);
        volts[k] = (probe[3] + probe[4]) / 2.0f / 1000.0f * BATT_DIVIDER_NOMINAL;
      }
      auto believable = [](float v) { return v >= 2.5f && v <= 4.6f; };
      int found = -1;
      if (believable(volts[0]) && believable(volts[1])) found = volts[0] <= volts[1] ? HIGH : LOW;
      else if (believable(volts[0])) found = HIGH;
      else if (believable(volts[1])) found = LOW;
      Serial.printf("Battery divider: ctrl HIGH reads %.2f V, LOW reads %.2f V -> %s\n", volts[0], volts[1],
                    found < 0 ? "neither (no cell?)" : found == HIGH ? "HIGH" : "LOW");
      if (found < 0) {
        digitalWrite(ADC_CTRL, LOW);
        return 0;
      }
      adcOnLevel = found;
    }
    digitalWrite(ADC_CTRL, adcOnLevel == LOW ? LOW : HIGH);
    delay(20);                      // the 100k divider needs time to settle
    analogReadMilliVolts(VBAT_PIN); // first conversion after switching: discarded
    uint16_t mv[32];
    for (int i = 0; i < 32; i++) mv[i] = analogReadMilliVolts(VBAT_PIN);
    // Off between samples so the divider doesn't drain the battery
    digitalWrite(ADC_CTRL, adcOnLevel == LOW ? HIGH : LOW);
    std::sort(mv, mv + 32);
    uint32_t sum = 0;
    for (int i = 8; i < 24; i++) sum += mv[i];
    return (sum / 16.0f) / 1000.0f * batteryScale;
  }

  static void noteBatteryHistory(float v, unsigned long now) {
    if (battHistoryN == 6) {
      memmove(battHistory, battHistory + 1, 5 * sizeof(float));
      memmove(battHistoryAt, battHistoryAt + 1, 5 * sizeof(unsigned long));
      battHistoryN = 5;
    }
    battHistory[battHistoryN] = v;
    battHistoryAt[battHistoryN] = now;
    battHistoryN++;
  }

  // Charging steady near the top: the charger is holding the cell at 4.20 V.
  // Nudge the scale halfway toward what makes the reading say so.
  static void maybeCalibrateBattery(float smoothed) {
    if (!batteryCharging || battCalibratedThisCharge || battHistoryN < 6) return;
    if (battHistoryAt[5] - battHistoryAt[0] < 4UL * 60000UL) return;
    float lo = battHistory[0], hi = battHistory[0];
    for (int i = 1; i < 6; i++) { lo = min(lo, battHistory[i]); hi = max(hi, battHistory[i]); }
    if (hi - lo > 0.015f || smoothed < 4.0f || smoothed > 4.45f) return;
    float wanted = batteryScale * BATT_CHARGE_VOLTS / smoothed;
    float next = constrain((batteryScale + wanted) / 2, BATT_DIVIDER_NOMINAL * 0.94f, BATT_DIVIDER_NOMINAL * 1.06f);
    battCalibratedThisCharge = true;
    if (fabsf(next - batteryScale) < batteryScale * 0.002f) return;  // already right
    Serial.printf("Battery: charge plateau at %.3f V; scale x%.4f -> x%.4f\n", smoothed, batteryScale, next);
    float ratio = next / batteryScale;
    batteryScale = next;
    for (int i = 0; i < battHistoryN; i++) battHistory[i] *= ratio;
    cachedBatteryVoltage *= ratio;
    Preferences p;
    if (p.begin("battery", false)) { p.putFloat("scale", batteryScale); p.end(); }
  }

  float getBatteryVoltage() {
    unsigned long now = millis();
    loadBatteryScale();
    if (batteryVoltageSampled) {
      unsigned long age = now - lastBatteryVoltageSample;
      if (age < BATTERY_CHECK_INTERVAL) return cachedBatteryVoltage;
      // Not mid-transmission or mid-tune (they sag the cell), unless overdue.
      // Not while asleep with the display off either: readings then come out
      // far too low; on USB (charging) that doesn't apply, see loop().
      extern bool soundBusy();
      bool busy = netWorkerBusy() || wifiConnecting || soundBusy();
      if ((busy && age < 5 * BATTERY_CHECK_INTERVAL) || (isDisplayOff && !batteryCharging)) {
        return cachedBatteryVoltage;
      }
    }

    float rawVoltage = readBatteryVoltsNow();
    lastBatteryVoltageSample = now;

    static float smoothedVoltage = 0;
    static uint8_t suspectDips = 0;
    if (smoothedVoltage == 0) {
      smoothedVoltage = rawVoltage;  // first reading
    } else {
      float jump = rawVoltage - smoothedVoltage;
      if (!batteryCharging && jump >= 0.07f && rawVoltage >= 3.0f) {
        // Plugged in: the charger lifts the cell at once. Start from here.
        batteryCharging = true;
        battCalibratedThisCharge = false;
        battHistoryN = 0;
        smoothedVoltage = rawVoltage;
        Serial.printf("🔌 Battery: charging (%.2f V -> %.2f V)\n", rawVoltage - jump, rawVoltage);
      } else if (batteryCharging && jump <= -0.07f) {
        // Unplugged: start from the new reading instead of easing down to it
        batteryCharging = false;
        battHistoryN = 0;
        smoothedVoltage = rawVoltage;
        Serial.printf("🔋 Battery: unplugged (%.2f V)\n", rawVoltage);
      } else if (smoothedVoltage >= 3.0f && jump < -0.35f && suspectDips < 2) {
        // A cell can't lose a third of a volt in a minute, but a misread can
        // (seen: 2.84 V on a 3.7 V cell): one or two are ignored, more count
        suspectDips++;
        Serial.printf("Battery: ignoring a %.2f V reading (%.2f V before)\n", rawVoltage, smoothedVoltage);
        return cachedBatteryVoltage;
      } else {
        smoothedVoltage = 0.7f * smoothedVoltage + 0.3f * rawVoltage;
      }
      if (jump >= -0.35f) suspectDips = 0;
    }
    noteBatteryHistory(smoothedVoltage, now);

    // Slow trends: charging keeps rising; on battery it never rises 30 mV in
    // 4+ minutes. A fall while "charging" means it was unplugged at the top.
    if (battHistoryN >= 5 && battHistoryAt[battHistoryN - 1] - battHistoryAt[0] >= 4UL * 60000UL) {
      float trend = battHistory[battHistoryN - 1] - battHistory[0];
      if (!batteryCharging && trend >= 0.03f) {
        batteryCharging = true;
        battCalibratedThisCharge = false;
        Serial.println(F("🔌 Battery: charging (rising)"));
      } else if (batteryCharging && trend <= -0.02f) {
        batteryCharging = false;
        Serial.println(F("🔋 Battery: on battery (falling)"));
      }
    }
    maybeCalibrateBattery(smoothedVoltage);

    cachedBatteryVoltage = smoothedVoltage;
    batteryVoltageSampled = true;

    static float loggedVoltage = -1.0f;
    if (loggedVoltage < 0.0f || fabsf(smoothedVoltage - loggedVoltage) >= 0.05f) {
      loggedVoltage = smoothedVoltage;
      if (smoothedVoltage < 0.1) Serial.println(F("🔋 No battery voltage (running on USB, or check the battery lead)"));
      Serial.println("Battery: Raw=" + String(rawVoltage, 2) + "V Smoothed=" + String(smoothedVoltage, 2) + "V");
    }
    return smoothedVoltage;
  }

  // Melodies are static so the non-blocking sound player can keep pointers.
  // freq 0 = rest. Quiet hours are enforced inside soundPlay().
  static const ToneNote SATS_EARNED_MELODY[] = {
    {523, 100}, {0, 20}, {587, 100}, {0, 20}, {659, 100}, {0, 20},
    {784, 150}, {0, 20}, {880, 150}, {0, 20}, {1047, 300}
  };
  static const ToneNote FIX_REJECTED_MELODY[] = {
    {880, 150}, {0, 30}, {784, 150}, {0, 30}, {659, 150}, {0, 30},
    {587, 200}, {0, 30}, {523, 200}, {0, 30}, {392, 400}
  };
  static const ToneNote BUTTON_CHIRP[] = {{880, 60}, {1319, 60}};
  static const ToneNote MENU_SELECT_TONE[] = {{988, 90}, {1319, 150}};
  static const ToneNote SAD_MELODY[] = {{659, 180}, {587, 180}, {523, 280}};
  static const ToneNote DEATH_MELODY[] = {{523, 230}, {440, 230}, {349, 230}, {262, 480}};
  static const ToneNote LOW_BATTERY_MELODY[] = {{880, 140}, {659, 140}, {440, 190}};
  static const ToneNote NEW_JOB_CHIRP[] = {{784, 130}, {988, 130}, {1175, 180}};
  #define NOTE_COUNT(a) ((uint8_t)(sizeof(a) / sizeof((a)[0])))

  void playSatsEarnedSound() {
    // Uplifting 8-bit style melody for earning sats
    soundPlay(SATS_EARNED_MELODY, NOTE_COUNT(SATS_EARNED_MELODY));
  }

  void playFixRejectedSound() {
    // Sad descending tone - opposite of the celebration melody
    soundPlay(FIX_REJECTED_MELODY, NOTE_COUNT(FIX_REJECTED_MELODY));
  }

  // The pairing code as a QR code a grown-up scans (a link to Ganamos with
  // the code in it), the code itself in small print (setup_screens.cpp)
  void displayPairingCode() {
  #ifdef DEBUG_LOGGING
    Serial.print(F("Pairing code: "));
    Serial.println(maskForLog(pairingCode));
  #endif
    // Once the QR link has been opened, the egg rocks instead of the code
    // (while the server keeps saying so; a tap brings the code back)
    static unsigned long scannedSince = 0;
    if (!wifiReady() && wifiLastConnectFailed && !wifiConnecting) {
      // Offline: the code can't pair, so say how to fix it instead
      drawNoWifiPairingScreen(display);
    } else if (wifiReady() && serverReach.unreachable()) {
      // On Wi-Fi, but it doesn't reach Ganamos: the same, a hold changes Wi-Fi
      drawNoInternetPairingScreen(display);
    } else if (pairScan.showEgg(millis())) {
      if (!scannedSince) scannedSince = millis();
      drawScannedEggScreen(display, millis() - scannedSince);
    } else {
      scannedSince = 0;
      drawPairingQrScreen(display, pairingCode);
    }
    display.display();
  }

  // A Bitcoin fact: its own little animation on the left (fact_art.cpp), the
  // fact wrapped to fit beside it and centred on the animation's middle.
  // Redrawn about 8 times a second while it shows.
  void renderBitcoinFact(SSD1306Wire &display, int factIndex) {
    factIndex = factIndex % BITCOIN_FACTS_COUNT;
    display.clear();
    drawFactArt(display, factArtFor(factIndex), 0, 12, millis());

    char factBuffer[128];
    strncpy_P(factBuffer, (char*)pgm_read_ptr(&(bitcoin_facts[factIndex])), sizeof(factBuffer) - 1);
    factBuffer[sizeof(factBuffer) - 1] = '\0';

    // Word wrap by measured width: up to 5 lines of 84 px
    display.setFont(ArialMT_Plain_10);
    display.setTextAlignment(TEXT_ALIGN_LEFT);
    const int textX = 44, maxW = 84, lineH = 11, maxLines = 5;
    String lines[maxLines];
    int n = 0;
    String cur;
    String text(factBuffer);
    int pos = 0;
    while (pos < (int)text.length() && n < maxLines) {
      int sp = text.indexOf(' ', pos);
      if (sp < 0) sp = text.length();
      String word = text.substring(pos, sp);
      String trial = cur.length() ? cur + " " + word : word;
      if (display.getStringWidth(trial) <= maxW || !cur.length()) {
        cur = trial;
        pos = sp + 1;
      } else {
        lines[n++] = cur;
        cur = "";
      }
    }
    if (cur.length() && n < maxLines) lines[n++] = cur;
    // Centre the block on the animation's middle (y 32)
    int top = 32 - (n * lineH) / 2 - 2;
    if (top < 0) top = 0;
    for (int k = 0; k < n; k++) display.drawString(textX, top + k * lineH, lines[k]);
    display.display();
  }

  void VextON(void) {
  #ifdef DEBUG_LOGGING
    Serial.println(F("VextON - display power on"));
  #endif
    // First restore power via Vext pin
    pinMode(Vext, OUTPUT);
    digitalWrite(Vext, LOW);  // LOW = display ON (Vext enabled)
    
    delay(10); // Small delay for power to stabilize
    
    // Then wake up SSD1306 controller
    Wire.beginTransmission(0x3c);
    Wire.write(0x00); // Command mode
    Wire.write(0xAF); // Display ON command
    Wire.endTransmission();
  }

  void VextOFF(void) {
    // First, send display sleep command to SSD1306 controller
    Wire.beginTransmission(0x3c);
    Wire.write(0x00); // Command mode
    Wire.write(0xAE); // Display OFF command (0xAE = display off, 0xAF = display on)
    Wire.endTransmission();
    
    // Then cut power to display via Vext pin
    pinMode(Vext, OUTPUT);
    digitalWrite(Vext, HIGH);  // HIGH = display OFF (Vext disabled, saves power)
    
  #ifdef DEBUG_LOGGING
    Serial.println(F("VextOFF - display powered off"));
  #endif
  }

  // Calculate exponential backoff delay for WiFi reconnection
  unsigned long getWifiBackoffDelay() {
    if (wifiReconnectAttempts == 0) return WIFI_MIN_BACKOFF_MS;
    
    // Exponential backoff: 5s, 10s, 20s, 40s, 80s, then cap at 5 min
    unsigned long delay = WIFI_MIN_BACKOFF_MS << min(wifiReconnectAttempts, 6);
    return min(delay, WIFI_MAX_BACKOFF_MS);
  }

  // ===== Non-blocking WiFi =====
  // Runs in the WiFi event task: only set flags here.
  void onWifiEvent(arduino_event_id_t event) {
    switch (event) {
      case ARDUINO_EVENT_WIFI_STA_GOT_IP:
        wifiHasIp = true;
        wifiLastConnectFailed = false;
        break;
      case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
      case ARDUINO_EVENT_WIFI_STA_LOST_IP:
        wifiHasIp = false;
        wifiDisconnectEvt = true;
        break;
      default:
        break;
    }
  }

  bool wifiReady() {
    return wifiHasIp && WiFi.status() == WL_CONNECTED;
  }

  // Turn the radio fully off and drop the shared TLS connection.
  void wifiRadioOff() {
    if (espnowIsInitialized()) espnowDeinit();  // the room-invite listener (or a game's)
    // Never pull the radio out from under a background request: it stops
    // after the one in progress (a few seconds at most)
    netWorkerStopAndWait(12000, soundUpdate);
    otaCancel();                 // a firmware download starts over later
    netWorkerResetConnection();  // its kept-open connection dies with the radio
    ganamosHttpReset();
    if (wifiScanningKnown) WiFi.scanDelete();
    wifiScanningKnown = false;
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    wifiConnecting = false;
    wifiHasIp = false;
  }

  // Whether the WiFi driver has a network saved from an earlier setup.
  bool hasSavedWifi() {
  #ifdef WOKWI_SIMULATOR
    return true;
  #else
    WiFi.mode(WIFI_STA);  // the driver must be up to read its saved config
    wifi_config_t conf;
    memset(&conf, 0, sizeof(conf));
    if (esp_wifi_get_config(WIFI_IF_STA, &conf) != ESP_OK) return false;
    return conf.sta.ssid[0] != 0;
  #endif
  }

  // Issue one WiFi.begin(). Fast path pins the cached BSSID/channel (skips the
  // full scan); the fallback uses the stored SSID/password without pinning so
  // the driver config is unpinned again if the AP changed.
  void wifiBeginAttempt(bool allowFast) {
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(false);
    wifiFastAttempt = false;
  #ifdef WOKWI_SIMULATOR
    (void)allowFast;
    WiFi.begin("Wokwi-GUEST", "", 6);
  #else
    // Credentials saved by the setup portal live in the WiFi driver's NVS config.
    char ssid[33] = {0};
    char pass[65] = {0};
    wifi_config_t conf;
    memset(&conf, 0, sizeof(conf));
    if (esp_wifi_get_config(WIFI_IF_STA, &conf) == ESP_OK) {
      memcpy(ssid, conf.sta.ssid, sizeof(conf.sta.ssid));
      memcpy(pass, conf.sta.password, sizeof(conf.sta.password));
    }
    // Pets set up before several networks were remembered: the one the
    // driver has becomes the first saved network
    static bool seeded = false;
    if (!seeded) {
      seeded = true;
      if (ssid[0] && knownNetsCount() == 0) knownNetsRemember(String(ssid), String(pass));
    }
    uint8_t bssid[6];
    int32_t channel = 0;
    if (ssid[0] == '\0') {
      WiFi.begin();
    } else if (allowFast && loadWifiFastConnect(bssid, channel)) {
      wifiFastAttempt = true;
      WiFi.begin(ssid, pass[0] ? pass : nullptr, channel, bssid);
    } else {
      WiFi.begin(ssid, pass[0] ? pass : nullptr);
    }
  #endif
    wifiDisconnectEvt = false;
    wifiScanningKnown = false;
    wifiConnectStart = millis();
    wifiConnecting = true;
  }

  // The last network didn't answer and the pet knows others: scan (in the
  // background) for whichever of them is here
  void wifiStartKnownScan() {
    WiFi.disconnect(false);
    WiFi.scanDelete();
    if (WiFi.scanNetworks(true) == WIFI_SCAN_FAILED) {
      wifiBeginAttempt(false);  // couldn't scan: just try the last one
      return;
    }
    Serial.println(F("📶 Looking for any saved Wi-Fi"));
    wifiScanningKnown = true;
    wifiFastAttempt = false;
  }

  // A finished scan: join the strongest saved network in range. False when
  // none of them is here.
  bool wifiJoinKnownFromScan(int found) {
    const int MAX_SEEN = 24;
    String ssids[MAX_SEEN];
    int rssis[MAX_SEEN];
    int n = std::min(found, MAX_SEEN);
    for (int i = 0; i < n; i++) {
      ssids[i] = WiFi.SSID(i);
      rssis[i] = WiFi.RSSI(i);
    }
    WiFi.scanDelete();
    int pick = knownNetsPick(ssids, rssis, n);
    String ssid, pass;
    if (pick < 0 || !knownNetsGet(pick, ssid, pass)) return false;
    Serial.printf("📶 Joining saved Wi-Fi %s\n", ssid.c_str());
    WiFi.begin(ssid.c_str(), pass.length() ? pass.c_str() : nullptr);
    pass = String();
    return true;
  }

  // Start a background connect. No-op while connected or already connecting,
  // so it never races a pending WiFi.begin().
  void wifiStartConnect() {
    if (wifiConnecting || wifiReady()) return;
    Serial.println(F("📶 Starting WiFi connect (non-blocking)"));
    wifiBeginAttempt(true);
  }

  // Start a connect for scheduled work, honoring exponential backoff.
  bool wifiRequestConnect(unsigned long now) {
    if (wifiConnecting) return true;
    // The saved network keeps not being there (away from home): background
    // tries slow to one every 30 min, then stop until the pet is woken
    if (wifiFailStreak >= WIFI_PAUSE_AFTER) return false;
    if (wifiFailStreak >= WIFI_SLOW_AFTER && lastWifiReconnectAttempt != 0 &&
        now - lastWifiReconnectAttempt < WIFI_SLOW_RETRY_MS) {
      return false;
    }
    if (lastWifiReconnectAttempt != 0 && now - lastWifiReconnectAttempt < getWifiBackoffDelay()) {
      return false;
    }
    wifiReconnectAttempts++;
    lastWifiReconnectAttempt = now;
    Serial.print(F("📶 WiFi reconnect attempt #"));
    Serial.println(wifiReconnectAttempts);
    if (wifiReconnectAttempts >= WIFI_MAX_QUICK_RETRIES && wifiReconnectAttempts % 5 == 0) {
      Serial.println(F("💡 Tip: Hold the button to enter WiFi setup"));
    }
    wifiStartConnect();
    return wifiConnecting;
  }

  // Advance the connect state machine; call every loop iteration.
  void wifiService() {
    if (!wifiConnecting) {
      if (wifiDisconnectEvt) {
        wifiDisconnectEvt = false;
        ganamosHttpReset();  // Connection dropped: the TLS session is dead
      }
      return;
    }
    unsigned long now = millis();
    if (wifiScanningKnown) {
      int found = WiFi.scanComplete();
      if (found == WIFI_SCAN_RUNNING && now - wifiConnectStart < WIFI_CONNECT_TIMEOUT_MS) return;
      wifiScanningKnown = false;
      if (found >= 0 && wifiJoinKnownFromScan(found)) {
        // A fresh 8 s for this join
        wifiDisconnectEvt = false;
        wifiConnectStart = now - (WIFI_CONNECT_TIMEOUT_MS - 8000);
        return;
      }
      if (found >= 0) Serial.println(F("📶 None of the saved Wi-Fi networks is here"));
      wifiConnectStart = now - WIFI_CONNECT_TIMEOUT_MS - 1;  // fails just below
    }
    if (wifiReady()) {
      wifiConnecting = false;
      knownNetsRemember(WiFi.SSID(), WiFi.psk());  // the one joined goes first (no write if it already was)
      wifiReconnectAttempts = 0;
      wifiFailStreak = 0;
      wifiPromptSnoozed = false;
      Serial.print(F("✅ WiFi connected in "));
      Serial.print(now - wifiConnectStart);
      Serial.print(F("ms: "));
      Serial.println(WiFi.localIP());
  #ifndef WOKWI_SIMULATOR
      saveWifiFastConnect(WiFi.BSSID(), WiFi.channel());
  #endif
      WiFi.setSleep(WIFI_PS_MAX_MODEM);
      if (time(nullptr) < 1600000000) startTimeSync();  // Retry SNTP now that we have a route
      return;
    }
    unsigned long elapsed = now - wifiConnectStart;
    if (wifiFastAttempt &&
        (elapsed > WIFI_FAST_CONNECT_TIMEOUT_MS || (wifiDisconnectEvt && elapsed > 300))) {
      Serial.println(F("📶 Fast reconnect failed - falling back to full scan"));
      WiFi.disconnect(false);
      if (knownNetsCount() > 1) {
        wifiStartKnownScan();  // maybe it's somewhere else it knows
      } else {
        wifiBeginAttempt(false);
      }
      return;
    }
    if (elapsed > WIFI_CONNECT_TIMEOUT_MS) {
      Serial.println(F("❌ WiFi connect timed out"));
      wifiLastConnectFailed = true;
      wifiFailStreak++;
      if (wifiFailStreak == WIFI_SLOW_AFTER) Serial.println(F("📶 Wi-Fi keeps failing: trying every 30 min"));
      if (wifiFailStreak == WIFI_PAUSE_AFTER) Serial.println(F("📶 Wi-Fi paused until the pet is woken"));
      wifiRadioOff();  // Save power until the next attempt
    }
  }

  bool wifiEnsureConnected(unsigned long timeoutMs) {
    if (wifiReady()) return true;
    if (!wifiConnecting) {
      lastWifiReconnectAttempt = millis();
      wifiStartConnect();
    }
    unsigned long start = millis();
    while (millis() - start < timeoutMs) {
      wifiService();
      if (wifiReady()) return true;
      if (!wifiConnecting) return false;
      feedWatchdog();
      soundUpdate();
      delay(50);
    }
    return wifiReady();
  }

  // ===== Redraw throttling =====
  // The render chain only redraws when the screen identity/content key changes
  // or its refresh period elapses (static screens: slow self-heal refresh;
  // animated screens: ~8 fps).
  const unsigned long STATIC_SCREEN_REFRESH_MS = 2000;
  const unsigned long ANIMATED_FRAME_MS = 125;
  enum RenderScreen {
    SCREEN_LOW_BATTERY = 1, SCREEN_PET_WARNING, SCREEN_NEW_JOB, SCREEN_REJECTION,
    SCREEN_FACT, SCREEN_SCREENSAVER, SCREEN_CELEBRATION, SCREEN_ONBOARDING, SCREEN_PET
  };

  uint32_t renderKey(uint32_t screen, uint32_t content) {
    return (screen << 24) | (content & 0xFFFFFFUL);
  }

  void invalidateRender() {
    lastRenderKey = 0;
  }

  bool renderDue(uint32_t key, unsigned long now, unsigned long refreshMs) {
    if (key != lastRenderKey || now - lastRenderAt >= refreshMs) {
      lastRenderKey = key;
      lastRenderAt = now;
      return true;
    }
    return false;
  }

  // Debounced, active-low button levels.
  void readButtons(bool &prgDown, bool &externalDown) {
    unsigned long now = millis();
    debounceUpdate(dbPrg, now);
    debounceUpdate(dbExt, now);
    prgDown = debounceIsDown(dbPrg);
    externalDown = debounceIsDown(dbExt);
  }

  bool anyButtonDown() {
    bool prgDown, externalDown;
    readButtons(prgDown, externalDown);
    return prgDown || externalDown;
  }

  // Poll interval: server value is seconds, clamped; idle polls at least every 5 minutes.
  unsigned long currentPollIntervalMs() {
    // After a 404 (the pet may have been unpaired), check again soon rather
    // than a whole interval later, so it resets in well under a minute
    if (isPaired && consecutiveConfig404s > 0) return CONFIG_404_RECHECK_MS;
    long seconds = ganamosConfig.pollInterval > 0 ? ganamosConfig.pollInterval : DEFAULT_POLL_INTERVAL_S;
    seconds = constrain(seconds, MIN_POLL_INTERVAL_S, MAX_POLL_INTERVAL_S);
    unsigned long intervalMs = (unsigned long)seconds * 1000UL;
    if (isScreensaverActive && intervalMs < IDLE_POLL_INTERVAL_MS) {
      intervalMs = IDLE_POLL_INTERVAL_MS;
    }
    return intervalMs;
  }

  unsigned long msUntil(unsigned long last, unsigned long interval, unsigned long now) {
    unsigned long elapsed = now - last;
    return elapsed >= interval ? 0 : interval - elapsed;
  }

  // Time until the next scheduled job (poll, decay tick) for the light sleep
  // while the display is off. Not the battery sample: it waits for the
  // display to be on again (see loop()), so it mustn't wake the CPU.
  // While asleep (screen off) the normal readings stop, so a pet left alone
  // never noticed its cell running out and drained it far too low (2.5 V,
  // which wears a LiPo). Every 30 min asleep it now takes a careful reading.
  const unsigned long SLEEP_BATTERY_CHECK_MS = 30UL * 60UL * 1000UL;
  const float SLEEP_CUTOFF_V = 3.40f;   // before the cliff: deep sleep until charged
  unsigned long lastSleepBatteryCheck = 0;
  int sleepLowReadings = 0;
  void sleepBatteryCheck(unsigned long now);

  unsigned long msUntilNextScheduledJob(unsigned long now) {
    unsigned long next = msUntil(lastDecayCheck, DECAY_CHECK_INTERVAL_MS, now);
    if (isDisplayOff) next = min(next, msUntil(lastSleepBatteryCheck, SLEEP_BATTERY_CHECK_MS, now) + 1);
    if (isPaired) {
      next = min(next, msUntil(lastUpdate, currentPollIntervalMs(), now) + 1);
    }
    return constrain(next, 20UL, DECAY_CHECK_INTERVAL_MS);
  }

  // A titled tap/hold list (tap = next, hold = pick). Returns the picked
  // index, LIST_BACK when the picked item is "Back", or LIST_TIMEOUT after
  // 30 s without input (see hold_press.h).
  int runListMenu(const char* title, const char* const* options, int count, int initial) {
    int selected = (initial >= 0 && initial < count) ? initial : 0;
    unsigned long lastInput = millis();
    // One choice at a time on a card, with its own little animation
    // (menu_icons.cpp); redrawn a few times a second while nothing is pressed
    unsigned long shownAt = millis(), drawnAt = 0;
    auto render = [&]() {
      drawMenuCard(display, title, options, count, selected, millis() - shownAt);
      display.display();
      drawnAt = millis();
    };
    render();
    while (millis() - lastInput < 30000) {
      PressEvent ev = holdPressUpdate(anyButtonDown());
      if (holdPressActive()) lastInput = lastButtonPress = millis();
      else if (millis() - drawnAt >= 120) render();
      if (ev == PRESS_TAP) {
        lastInput = lastButtonPress = millis();
        selected = (selected + 1) % count;
        playButtonChirp();
        render();
      } else if (ev == PRESS_HOLD) {
        lastButtonPress = millis();
        bool back = strcmp(options[selected], "Back") == 0;
        // Every pick sounds, like the other menus. A caller that hands off to
        // a blocking screen replays it blocking, which restarts the same tone.
        playMenuSelectTone();
        return back ? LIST_BACK : selected;
      }
      holdPressDrawBar(display);
      feedWatchdog();
      soundUpdate();
      delay(20);
    }
    return LIST_TIMEOUT;
  }

  void applyGameHappinessBonus(int bonus) {
    if (bonus <= 0 || petFainted()) return;   // fainted: only a revive brings it back
    int oldHappiness = petStats.happiness;
    petStats.happiness = min(100, petStats.happiness + bonus);
    savePetStats();
    Serial.println("Game bonus: Happiness " + String(oldHappiness) + " → " + String(petStats.happiness));
  }

  // A twinkle: a plus that grows and shrinks; glints on the diagonals at full size
  // (also used by "New me!" in pet_blob.cpp)
  void drawTwinkle(SSD1306Wire &d, int x, int y, int size) {
    if (size <= 0) return;
    if (size == 1) { d.setPixel(x, y); return; }
    d.drawHorizontalLine(x - size + 1, y, 2 * size - 1);
    d.drawVerticalLine(x, y - size + 1, 2 * size - 1);
    if (size >= 3) {
      d.setPixel(x - 1, y - 1); d.setPixel(x + 1, y - 1);
      d.setPixel(x - 1, y + 1); d.setPixel(x + 1, y + 1);
    }
  }

  // Twinkles at the given spots, each on its own beat
  static void drawBootTwinkles(SSD1306Wire &d, unsigned long t, const int8_t (*pts)[2], int n) {
    static const uint8_t SIZES[8] = {0, 1, 2, 3, 3, 2, 1, 0};
    for (int k = 0; k < n; k++) {
      int s = SIZES[((t / 90) + k * 3) % 8];
      drawTwinkle(d, pts[k][0], pts[k][1], s);
    }
  }

  // ---- Wi-Fi setup screens ----
  // The setup portal reports each step once (drawPortalStatus); the pet's
  // screen then animates between reports (portalScreenTick, called from the
  // portal's loops): a Wi-Fi sign filling up, twinkles, and bouncing coins
  // while it's busy. Text is 16 px where it fits, else 10 px.
  static String portalLine1, portalLine2;
  static bool portalHasLine2 = false;
  static unsigned long portalShownAt = 0, portalDrawnAt = 0;
  static bool portalStill = false;  // the QR screens don't move: drawn once

  static void drawFitted(SSD1306Wire &d, int y, const String &text) {
    String s = text;
    d.setFont(ArialMT_Plain_16);
    if (d.getStringWidth(s) > 126) {
      d.setFont(ArialMT_Plain_10);
      y += 3;
    }
    while (s.length() && d.getStringWidth(s) > 128) s.remove(s.length() - 1);
    d.drawString(64, y, s);
  }

  static void drawPortalFrame() {
    SSD1306Wire &d = display;
    unsigned long t = millis() - portalShownAt;
    // Waiting for a phone: the setup network as a QR code to scan
    bool joinScreen = portalLine1.startsWith("On your phone");
    bool noInternet = portalLine1.startsWith("No internet");
    if (joinScreen || noInternet || portalLine1.startsWith("Not connected")) {
      drawWifiQrScreen(d, portalLine2, !joinScreen, noInternet ? "No internet." : nullptr);
      d.display();
      portalDrawnAt = millis();
      portalStill = true;
      return;
    }
    d.clear();
    d.setTextAlignment(TEXT_ALIGN_CENTER);

    // The Wi-Fi sign: a dot and three arcs that light up one by one
    const int wx = 64, wy = 13;
    d.fillCircle(wx, wy, 1);
    int lit = (int)((t / 300) % 4);
    for (int a = 1; a <= 3; a++) {
      if (a > lit) continue;
      d.drawCircleQuads(wx, wy, a * 4, 0x1 | 0x2);
    }
    // Twinkles on the progress screens; the "join this network" screen stays
    // plain so the network name is easy to read
    if (!portalLine1.startsWith("On your phone")) {
      static const int8_t SPARKS[][2] = {{10, 6}, {30, 11}, {98, 11}, {118, 6}, {6, 56}, {122, 56}};
      drawBootTwinkles(d, t, SPARKS, 6);
    }

    bool busy = portalLine1.endsWith("...") || portalLine1.startsWith("Connecting");
    if (portalHasLine2) {
      drawFitted(d, 17, portalLine1);
      drawFitted(d, 36, portalLine2);
    } else {
      drawFitted(d, 24, portalLine1);
    }
    if (busy && !portalHasLine2) {
      // Three little coins hopping in turn
      for (int k = 0; k < 3; k++) {
        unsigned long u = (t + 1000 - k * 150) % 600;
        int hop = u < 300 ? (int)(u * (300 - u) / 7500) : 0;  // up to 3 px
        int cx = 52 + k * 12, cy = 52 - hop;
        d.drawCircle(cx, cy, 3);
        d.drawVerticalLine(cx, cy - 1, 3);
      }
    }
    d.display();
    portalDrawnAt = millis();
  }

  // The setup portal's progress on the pet's own screen.
  void drawPortalStatus(const char* line1, const char* line2) {
    portalLine1 = line1 ? line1 : "";
    portalHasLine2 = line2 != nullptr;
    portalLine2 = line2 ? line2 : "";
    portalShownAt = millis();
    portalStill = false;
    drawPortalFrame();
  }

  // Called from the portal's loops; redraws a few times a second
  void serialCommands();  // below: "beep" etc. also work while Wi-Fi setup waits

  void portalScreenTick() {
    serialCommands();
    // Each redraw holds up the setup network's replies for a moment (the
    // screen takes ~20 ms to send), so a still screen isn't redrawn at all
    if (portalShownAt && !portalStill && millis() - portalDrawnAt >= 150) drawPortalFrame();
  }

  // Enter WiFi config portal to connect to a new network
  void enterWifiConfigPortal() {
    Serial.println(F("📶 Entering WiFi config portal..."));
    
    // Disable watchdog during portal (it blocks for up to 3 minutes)
    esp_task_wdt_delete(NULL);
    Serial.println(F("🐕 Watchdog disabled for config portal"));
    
    // Turn on display if off. Clear the dim/off state too: the portal drew on
    // a screen the main loop still thought was off, so when it returned the
    // loop left it blank until a press.
    if (isDisplayOff) {
      VextON();
      delay(100);
      display.init();
    }
    isDisplayOff = isScreensaverActive = isBitcoinFactsActive = false;
    setOLEDContrast(NORMAL_BRIGHTNESS);
    
    // Disconnect from any existing connection
    ganamosHttpReset();
    WiFi.disconnect(true);
    wifiConnecting = false;
    delay(100);
    
    // Blocks until a network is joined, or 3 minutes pass with nobody using it
    // (unpaired and plugged in, it stays up: that's setup)
    serverReach.reset();
    bool connected = runSetupPortal(setupApName(), 180000, drawPortalStatus, isPaired ? nullptr : setupKeepAwake);
    
    if (connected) {
      Serial.println(F("✅ WiFi connected via config portal!"));
      wifiReconnectAttempts = 0;
      clearWifiFastConnect();  // New network: re-learn BSSID/channel
      saveWifiFastConnect(WiFi.BSSID(), WiFi.channel());
      WiFi.setSleep(WIFI_PS_MAX_MODEM);
      lastWifiReconnectAttempt = 0;
      
      // Wi-Fi arcs fill, a ripple and twinkles, "to <network>" (about 1.8 s,
      // in place of the plain "Connected!" held for 1.5 s)
      showWifiConnected(display, WiFi.SSID());
    } else {
      Serial.println(F("❌ Config portal timed out"));
      wifiRadioOff();  // Turn off to save power
    }
    
    wifiConfigPortalRequested = false;

    // Back to the home screen, awake, with a fresh idle timer: the portal can
    // take minutes, and the old timer would dim or blank the screen at once
    lastButtonPress = millis();
    isDisplayOff = isScreensaverActive = isBitcoinFactsActive = false;
    setOLEDContrast(NORMAL_BRIGHTNESS);
    if (connected) lastUpdate = 0;  // check in now on the new network
    invalidateRender();
    if (isPaired && onboardingStep == 0) {
      renderPet(display, ganamosConfig.btcPrice, ganamosConfig.balance, getBatteryPercentage());
    }
    
    // Re-enable watchdog
    esp_task_wdt_add(NULL);
    Serial.println(F("🐕 Watchdog re-enabled"));
  }

  // The spinning coin, then "Earn" / "bitcoin" beside it (u: ms into this
  // part, t: ms since the splash began, for the twinkles)
  static unsigned long bootSplashEndedAt = 0;
  static void drawEarnFrame(SSD1306Wire &d, unsigned long u, unsigned long t) {
    drawFactArt(d, ART_COIN, 4, 12, u);
    d.setTextAlignment(TEXT_ALIGN_CENTER);
    d.setFont(ArialMT_Plain_24);
    d.drawString(87, 6, "Earn");
    if (u >= 300) {
      d.setFont(ArialMT_Plain_16);
      d.drawString(87, 36, "bitcoin");
    }
    static const int8_t COIN_SPARKS[][2] = {{50, 6}, {124, 4}, {52, 56}, {124, 58}};
    drawBootTwinkles(d, t, COIN_SPARKS, 4);
  }

  // Boot: the Ganamos logo with twinkles, then "Fix your community", then a
  // spinning coin with "Earn bitcoin". About 6 s, the same as before.
  void playBootSplash(SSD1306Wire &d) {
    static const int8_t LOGO_SPARKS[][2] = {
      {6, 8}, {28, 4}, {50, 12}, {74, 5}, {98, 11}, {121, 6},
      {44, 52}, {70, 58}, {96, 51}, {121, 58}, {4, 36}, {126, 32}};
    static const int8_t WORD_SPARKS[][2] = {{8, 10}, {120, 8}, {14, 54}, {116, 52}, {64, 60}};
    const unsigned long LOGO_MS = 2300, FIX_MS = 1700, EARN_MS = 2200;
    unsigned long start = millis();
    for (;;) {
      unsigned long t = millis() - start;
      if (t >= LOGO_MS + FIX_MS + EARN_MS) break;
      d.clear();
      if (t < LOGO_MS) {
        d.drawXbm(0, 0, 128, 64, epd_bitmap_g_logo);
        drawBootTwinkles(d, t, LOGO_SPARKS, sizeof(LOGO_SPARKS) / sizeof(LOGO_SPARKS[0]));
      } else if (t < LOGO_MS + FIX_MS) {
        // "Fix your" drops in, then "community"
        unsigned long u = t - LOGO_MS;
        d.setFont(ArialMT_Plain_16);
        d.setTextAlignment(TEXT_ALIGN_CENTER);
        int y1 = u < 250 ? 13 - (int)(250 - u) / 12 : 13;
        d.drawString(64, y1, "Fix your");
        if (u >= 250) {
          int y2 = u < 500 ? 31 + (int)(500 - u) / 12 : 31;
          d.drawString(64, y2, "community");
        }
        drawBootTwinkles(d, t, WORD_SPARKS, sizeof(WORD_SPARKS) / sizeof(WORD_SPARKS[0]));
      } else {
        drawEarnFrame(d, t - LOGO_MS - FIX_MS, t);
      }
      d.display();
      delay(40);
    }
    bootSplashEndedAt = millis();
  }

  // Keeps the last splash frame moving (coin spinning, twinkles) while boot
  // waits on something, e.g. trying the saved Wi-Fi, so it doesn't look frozen
  void bootSplashTick(SSD1306Wire &d) {
    static unsigned long drawnAt = 0;
    if (millis() - drawnAt < 40) return;
    drawnAt = millis();
    unsigned long u = 2200 + (millis() - bootSplashEndedAt);
    d.clear();
    drawEarnFrame(d, u, 6200 + (millis() - bootSplashEndedAt));
    d.display();
  }

  // Why the pet restarted, printed at boot, with a count of unplanned
  // restarts kept in flash: a pet that keeps rebooting says why on its next
  // start (the crash message itself goes to a serial port USB doesn't show).
  void logResetReason() {
    esp_reset_reason_t r = esp_reset_reason();
    const char *why = "unknown";
    bool unplanned = true;
    switch (r) {
      case ESP_RST_POWERON:   why = "power on"; unplanned = false; break;
      case ESP_RST_SW:        why = "restart by the firmware"; unplanned = false; break;
      case ESP_RST_DEEPSLEEP: why = "wake from deep sleep"; unplanned = false; break;
      case ESP_RST_EXT:       why = "reset pin"; unplanned = false; break;
      case ESP_RST_PANIC:     why = "CRASH (panic)"; break;
      case ESP_RST_INT_WDT:   why = "FREEZE (interrupt watchdog)"; break;
      case ESP_RST_TASK_WDT:  why = "FREEZE (task watchdog, loop stuck 15 s)"; break;
      case ESP_RST_WDT:       why = "FREEZE (watchdog)"; break;
      case ESP_RST_BROWNOUT:  why = "LOW POWER (brownout: battery too weak for a Wi-Fi burst)"; break;
      default: break;
    }
    Preferences p;
    uint32_t count = 0;
    if (p.begin("resets", false)) {
      count = p.getUInt("unplanned", 0);
      if (unplanned) {
        p.putUInt("unplanned", ++count);
        p.putUChar("last", (uint8_t)r);
      }
      p.end();
    }
    Serial.printf("Last restart: %s (code %d); unplanned restarts so far: %lu\n", why, (int)r, (unsigned long)count);
  }

  // ===== An empty battery =====
  // Below this a Wi-Fi burst (or the boot animation) can pull the cell under
  // the board's brown-out level: it resets, boots, turns Wi-Fi on and resets
  // again, over and over. So an empty pet says so and sleeps instead.
  const float BATTERY_EMPTY_V = 3.30f;
  const unsigned long EMPTY_RECHECK_MIN = 30;

  // "Battery empty, plug me in", then deep sleep until a button press or the
  // next check (a charging battery is back above the line by then).
  void sleepUntilCharged(float volts, bool displayOn) {
    Serial.printf("🔋 Battery empty (%.2f V): sleeping until charged\n", volts);
    savePetStats();
    if (WiFi.getMode() != WIFI_OFF) {
      WiFi.disconnect(true);
      WiFi.mode(WIFI_OFF);
    }
    if (!displayOn) {
      VextON();
      delay(50);
      display.init();
    }
    setOLEDContrast(NORMAL_BRIGHTNESS);
    display.clear();
    display.setTextAlignment(TEXT_ALIGN_CENTER);
    display.drawRect(44, 4, 36, 18);      // an empty battery
    display.fillRect(80, 9, 4, 8);
    if (volts < BATTERY_EMPTY_V) display.drawLine(49, 18, 75, 8);  // crossed out
    else display.fillRect(47, 7, 6, 12);                            // one bar left
    display.setFont(ArialMT_Plain_16);
    display.drawString(64, 26, volts < BATTERY_EMPTY_V ? "Battery empty" : "Battery low");
    display.setFont(ArialMT_Plain_10);
    display.drawString(64, 46, "Plug me in to charge");
    display.display();
    delay(3500);
    display.clear();
    display.display();
    VextOFF();
    Serial.flush();
    // Either button wakes it (pressed = low). The normal pull-ups switch off
    // in deep sleep, so the pins would float low and wake it at once: that
    // flashed "Battery empty" over and over. Keep RTC pull-ups on instead.
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);
    for (gpio_num_t pin : {(gpio_num_t)BUTTON_PIN_PRG, (gpio_num_t)BUTTON_PIN_EXTERNAL}) {
      rtc_gpio_init(pin);
      rtc_gpio_set_direction(pin, RTC_GPIO_MODE_INPUT_ONLY);
      rtc_gpio_pulldown_dis(pin);
      rtc_gpio_pullup_en(pin);
    }
    esp_sleep_enable_ext1_wakeup((1ULL << BUTTON_PIN_PRG) | (1ULL << BUTTON_PIN_EXTERNAL), ESP_EXT1_WAKEUP_ANY_LOW);
    esp_sleep_enable_timer_wakeup((uint64_t)EMPTY_RECHECK_MIN * 60ULL * 1000000ULL);
    esp_deep_sleep_start();
  }

  // Every 30 min while asleep: a careful reading of the cell; at 3.40 V (twice
  // in a row) deep sleep until charged, before the cliff where a LiPo gets
  // damaged. Readings taken asleep have come out wrong before (far too low),
  // so one is only trusted if it's close to the last trusted one: a pet that
  // sleeps at ~2 mA can't lose more than a little in 30 minutes.
  void sleepBatteryCheck(unsigned long now) {
    static bool wasOff = false;
    static float trustedV = 0;
    if (!isDisplayOff || batteryCharging) {
      wasOff = false;
      sleepLowReadings = 0;
      return;
    }
    if (!wasOff) {  // just went to sleep: start counting from the last awake reading
      wasOff = true;
      lastSleepBatteryCheck = now;
      trustedV = cachedBatteryVoltage;
      return;
    }
    if (now - lastSleepBatteryCheck < SLEEP_BATTERY_CHECK_MS) return;
    lastSleepBatteryCheck = now;
    extern bool soundBusy();
    if (trustedV < 2.5f || WiFi.getMode() != WIFI_OFF || soundBusy() || netWorkerBusy()) return;

    float v = readBatteryVoltsNow();
    delay(200);
    v = max(v, readBatteryVoltsNow());
    bool trusted = v >= 2.8f && v >= trustedV - 0.15f && v <= trustedV + 0.15f;
    Serial.printf("🔋 Asleep: %.2f V (last trusted %.2f V)%s\n", v, trustedV, trusted ? "" : " - looks wrong, ignored");
    if (!trusted) return;
    trustedV = v;
    cachedBatteryVoltage = v;
    sleepLowReadings = v < SLEEP_CUTOFF_V ? sleepLowReadings + 1 : 0;
    if (sleepLowReadings >= 2) sleepUntilCharged(v, false);  // doesn't return
  }

  // Woken somewhere the saved Wi-Fi isn't (grandparents' house): after the
  // second miss in a row, ask once whether to join a new network. "Not now"
  // (or no answer) leaves it alone for 6 hours or until a join works.
  void maybePromptForNewWifi() {
    static int askedAtStreak = 0;
    if (!isPaired || wifiFailStreak < 2 || wifiFailStreak == askedAtStreak) return;
    if (isDisplayOff || isScreensaverActive || isBitcoinFactsActive || inMenuMode || onboardingStep > 0 ||
        buttonPressed || homeHoldUi || showNewJobNotification || showMorningSummary || isLowBatteryWarningActive) {
      return;
    }
    if (wifiPromptSnoozed && millis() - wifiPromptSnoozedAt < 6UL * 60UL * 60UL * 1000UL) return;
    askedAtStreak = wifiFailStreak;
    static const char* const OPTIONS[] = {"New Wi-Fi", "Not now"};
    holdPressSwallow();
    int pick = runListMenu("Can't find Wi-Fi", OPTIONS, 2, 0);
    lastButtonPress = millis();
    if (pick == 0) {
      playMenuSelectToneBlocking();
      enterWifiConfigPortal();
    } else {
      wifiPromptSnoozed = true;
      wifiPromptSnoozedAt = millis();
    }
    consumeButtonUntilRelease = true;
    invalidateRender();
  }

  // While it waits: the battery outline, filling and refilling when the
  // cell is rising (charging), empty and crossed out when it isn't
  static void drawPowerWait(bool charging, float volts, unsigned long t) {
    display.clear();
    display.setTextAlignment(TEXT_ALIGN_CENTER);
    display.drawRect(44, 4, 36, 18);
    display.fillRect(80, 9, 4, 8);
    if (charging) {
      int fill = (int)((t / 400) % 5);  // 0..4 bars, over and over
      for (int k = 0; k < fill; k++) display.fillRect(47 + k * 8, 7, 6, 12);
      display.setFont(ArialMT_Plain_16);
      display.drawString(64, 26, "Charging...");
      display.setFont(ArialMT_Plain_10);
      display.drawString(64, 46, "Back soon!");
    } else {
      // Not seen charging (yet): low, not "charging", until the reading rises
      if (volts < BATTERY_EMPTY_V) display.drawLine(49, 18, 75, 8);  // crossed out
      else display.fillRect(47, 7, 6, 12);                            // one bar left
      display.setFont(ArialMT_Plain_16);
      display.drawString(64, 26, volts < BATTERY_EMPTY_V ? "Battery empty" : "Battery low");
      display.setFont(ArialMT_Plain_10);
      display.drawString(64, 46, "Plug me in to charge");
    }
    display.display();
  }

  // Runs at boot, before Wi-Fi. Returns once the cell can take Wi-Fi: above
  // 3.30 V normally, above 3.75 V after a brown-out (while charging the
  // reading runs high, so it waits for a real margin). Plugged in, it shows
  // "Charging..." (screen dims off after a minute; a press shows it again).
  // Not plugged in (no rise in 2 minutes): deep sleep until charged.
  void waitForPowerAtBoot() {
    loadBatteryScale();
    const bool brownedOut = esp_reset_reason() == ESP_RST_BROWNOUT;
    const float need = brownedOut ? 3.75f : BATTERY_EMPTY_V;
    float v = readBatteryVoltsNow();
    delay(150);
    v = max(v, readBatteryVoltsNow());
    // Below 2.5 V usually means USB with no cell (or a loose lead): nothing to
    // wait for. Not after a brown-out though: then it's a deeply drained cell
    // (a charger trickles it below ~3 V, so it reads low for a while)
    if ((v < 2.5f && !brownedOut) || v >= need) return;

    Serial.printf("🔋 Waiting for power at boot (%.2f V, need %.2f V%s)\n", v, need, brownedOut ? ", after a brown-out" : "");
    if (WiFi.getMode() != WIFI_OFF) WiFi.mode(WIFI_OFF);
    // Woken by the half-hourly check from an empty sleep: look quietly (no
    // screen) and go back to sleep sooner if nothing's charging it
    const bool quiet = esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_TIMER;
    const unsigned long giveUpMs = quiet ? 30000UL : 120000UL;
    if (!quiet) {
      VextON();
      delay(100);
      display.init();
      setOLEDContrast(NORMAL_BRIGHTNESS);
    }
    pinMode(BUTTON_PIN_PRG, INPUT_PULLUP);
    pinMode(BUTTON_PIN_EXTERNAL, INPUT_PULLUP);

    const unsigned long started = millis();
    unsigned long lastRead = started, shownAt = started, aboveSince = 0;
    float startV = v, lowest = v;
    // Charging only once the reading actually rises: a brown-out says nothing
    // about a charger (a weak cell browns out on a Wi-Fi burst unplugged too)
    bool charging = false;
    bool screenOn = !quiet;
    while (true) {
      unsigned long now = millis();
      if (now - lastRead >= 3000) {
        lastRead = now;
        v = readBatteryVoltsNow();
        lowest = min(lowest, v);
        if (v - lowest >= 0.03f || v - startV >= 0.03f) charging = true;
        // Enough, and staying enough for 20 s (not one high reading)
        if (v >= need + 0.05f) {
          if (!aboveSince) aboveSince = now;
          if (now - aboveSince >= 20000) break;
        } else {
          aboveSince = 0;
        }
        // Not plugged in: nothing will change, so sleep properly
        if (!charging && now - started >= giveUpMs) {
          if (quiet) {
            sleepUntilCharged(v, false);  // shows the empty screen briefly, then sleeps
          }
          if (!screenOn) { VextON(); delay(50); display.init(); }
          sleepUntilCharged(v, true);  // doesn't return
        }
      }
      bool pressed = digitalRead(BUTTON_PIN_PRG) == LOW || digitalRead(BUTTON_PIN_EXTERNAL) == LOW;
      if (pressed) {
        shownAt = now;
        if (!screenOn) { VextON(); delay(50); display.init(); screenOn = true; }
      }
      if (screenOn && now - shownAt >= 60000) {
        display.clear();
        display.display();
        VextOFF();
        screenOn = false;
      }
      if (screenOn) drawPowerWait(charging, v, now - started);
      delay(100);
    }
    Serial.printf("🔋 Enough power (%.2f V): starting\n", v);
    if (!screenOn) { VextON(); delay(50); }
    // The rest of boot sees a charging pet straight away
    batteryCharging = charging;
  }

  // ===== Power during setup (setup_logic.h) =====
  // Plugged in: the setup screens, the setup network and the pairing screen
  // stay up instead of sleeping. A reading that hasn't fallen over the last
  // minute counts too: a slow charger may never show the rise that sets
  // batteryCharging (setupOnPowerTrend)
  bool setupKeepAwake() {
    float v = getBatteryVoltage();
    float prev = 0;
    unsigned long gap = 0;
    if (battHistoryN >= 2) {
      prev = battHistory[battHistoryN - 2];
      gap = battHistoryAt[battHistoryN - 1] - battHistoryAt[battHistoryN - 2];
    }
    return setupOnPowerTrend(batteryCharging, v, prev, gap);
  }

  // Hatch me on a weak cell, unplugged: the setup network (full speed, radio
  // on) could brown the board out. "Plug me in to set up" until it's plugged
  // in (the reading rises) or the cell reads enough. The voltage can't always
  // tell a charger (a slow one barely moves it), so it can never get stuck
  // here: it goes on by itself once the reading holds steady (setup_logic.h),
  // and a tap goes on anyway, unless the cell is really low and falling. A
  // cell too weak for Wi-Fi then browns out and waits at boot
  // (waitForPowerAtBoot) instead of resetting in a loop. Sleeps like the
  // other setup screens when nobody touches it.
  void waitForSetupPower() {
    float v = getBatteryVoltage();
    if (!setupNeedsPower(batteryCharging, v)) return;
    Serial.printf("🔋 %.2f V on battery: asking to be plugged in before Wi-Fi setup\n", v);
    float startV = readBatteryVoltsNow(), lowest = startV;
    unsigned long started = millis(), lastRead = started, lastPress = started;
    PowerTrend trend;
    trend.note(startV, started);
    const char *why = "plugged in";
    holdPressSwallow();
    while (true) {
      feedWatchdog();
      soundUpdate();
      unsigned long now = millis();
      if (now - lastRead >= 2000) {
        lastRead = now;
        v = readBatteryVoltsNow();
        lowest = min(lowest, v);
        trend.note(v, now);
        // Plugged in: the charger lifts the reading (as waitForPowerAtBoot)
        if (v - lowest >= 0.03f || v - startV >= 0.03f) batteryCharging = true;
        if (!setupNeedsPower(batteryCharging, v)) break;
        if (setupPowerAutoGo(trend.v, trend.steadyMs(now))) {
          why = "steady";
          break;
        }
      }
      bool tapGoes = setupPowerTapGoes(trend.v, trend.falling(now));
      PressEvent press = holdPressUpdate(anyButtonDown());
      if (press != PRESS_NONE) {
        lastPress = now;
        if (tapGoes) {
          why = "tapped";
          break;
        }
      }
      if (now - lastPress > SETUP_SLEEP_MS) {
        setupSleepUntilPress(display);
        lastPress = lastRead = millis();
        startV = lowest = readBatteryVoltsNow();
        trend = PowerTrend();
        trend.note(startV, lastRead);
        continue;
      }
      display.clear();
      display.setTextAlignment(TEXT_ALIGN_CENTER);
      display.drawRect(46, 1, 32, 15);  // a battery with one bar left
      display.fillRect(78, 5, 3, 7);
      if (((now - started) / 600) % 2 == 0) display.fillRect(49, 4, 5, 9);  // blinking
      display.setFont(ArialMT_Plain_16);
      display.drawString(64, 17, "Plug me in");
      display.setFont(ArialMT_Plain_10);
      display.drawString(64, 36, "to set up");
      // A charger the reading doesn't show: go on anyway
      if (tapGoes) display.drawString(64, 51, "Tap: set up anyway");
      display.display();
      delay(40);
    }
    Serial.printf("🔌 Power for setup (%.2f V%s, %s)\n", v, batteryCharging ? ", charging" : "", why);
    holdPressSwallow();
  }

  // Firmware 0.1.35-0.1.36 had "Button on the right" (the screen flipped 180
  // degrees for a right-handed case), kept in flash under sp-screen/flip. It
  // was removed in 0.1.37: nothing sends the flip any more, and display.init()
  // puts the chip back to the normal orientation, so only the stored setting
  // is left. Drop it. The namespace only exists on a pet that was flipped at
  // some point, so this does nothing (and writes nothing) on any other pet,
  // and nothing once the key is gone. Raw NVS rather than Preferences, which
  // logs an error for a missing namespace or key.
  static void dropOldScreenFlip() {
    nvs_handle_t h;
    if (nvs_open("sp-screen", NVS_READONLY, &h) != ESP_OK) return;  // never flipped
    uint8_t v;
    bool has = nvs_get_u8(h, "flip", &v) == ESP_OK;
    nvs_close(h);
    if (!has || nvs_open("sp-screen", NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_erase_key(h, "flip") == ESP_OK) nvs_commit(h);
    nvs_close(h);
    Serial.println(F("Removed the old screen flip setting"));
  }

  void setup() {
    // 80 MHz is ample for the UI, WiFi and TLS and cuts active current.
    setCpuFrequencyMhz(80);
    Serial.begin(115200);
    // The watchdog only watches this task once setup is done, but screens
    // shared with setup (the egg welcome, menus, games) feed it anyway, and
    // before then each feed logs "task not found" many times a second
    esp_log_level_set("task_wdt", ESP_LOG_NONE);
    Serial.println(F("Satoshi Pet boot, firmware " FIRMWARE_VERSION));
    logResetReason();  // why the last run ended (crash, watchdog, low battery...)
    otaBegin();  // a new firmware that keeps failing goes back to the old one here
    dropOldScreenFlip();  // the stored "Button on the right" from 0.1.35-0.1.36

    // Not enough power for Wi-Fi: an empty cell, or the last run ended in a
    // brown-out (Wi-Fi pulled the cell under the board's limit). Plugged in,
    // the charger lifts the reading over the "empty" line long before the cell
    // can take a Wi-Fi burst, so starting then just resets it again, in a
    // loop. Wait here with the radio off instead (waitForPowerAtBoot).
    waitForPowerAtBoot();

    // Track WiFi link state from driver events (non-blocking connect logic).
    WiFi.onEvent(onWifiEvent);
    
    // ESP32 Arduino framework already initializes watchdog timer (5s default)
    // DISABLED: Watchdog registration causing boot loop
    // esp_task_wdt_add(NULL); // Add loop() task to watchdog
    
    // Just installed an update (the pet restarted itself while asleep): start
    // quietly, with no splash and the screen left off, and carry on as a
    // sleeping pet. "New me!" shows later, like a new job (serviceUpgradeNotice).
    // Any other start (power on, a crash, a brown-out) shows the splash.
    bool quietBoot = otaQuietBoot();
    if (quietBoot) {
      Serial.println(F("Quiet start after an update: the screen stays off"));
      // The screen's power stays off; init only readies the library (its
      // commands reach nothing, and waking the pet inits the screen again)
      pinMode(Vext, OUTPUT);
      digitalWrite(Vext, HIGH);
      display.init();
    } else {
      VextON();
      delay(100);

      display.init();
      setOLEDContrast(NORMAL_BRIGHTNESS);  // Setup and pairing screens at full brightness
    #ifdef DEBUG_LOGGING
      Serial.println(F("Display initialized"));
    #endif

      // Splash: the logo with twinkles, "Fix your community", a spinning coin
      playBootSplash(display);
    }
    
    display.setFont(ArialMT_Plain_10);
    display.setTextAlignment(TEXT_ALIGN_LEFT);
    pinMode(RGB_LED, OUTPUT);  // Enable RGB LED
    digitalWrite(RGB_LED, LOW);  // Start with LED off
    soundInit();  // Buzzer: GPIO 48 (+GND), or GPIO 46 + 45 on case v2 wiring
    
    // Configure ADC for battery reading
    analogReadResolution(12);  // 12-bit resolution (0-4095)
    analogSetAttenuation(ADC_11db);  // Full scale ~3.3V

      // FIRST: Check if device is already paired (before WiFi setup)
    // This determines whether we need mandatory WiFi setup or can try quick reconnect
    hadSavedConfigOnBoot = loadDeviceConfig();
    gameTimeBegin();  // today's game time survives a reboot
#ifdef WOKWI_SIMULATOR
    // Wokwi is an isolated functional test fixture. Seed a paired device so the
    // complete UI can be exercised without a phone, personal WiFi, or production
    // account. This block is compiled out of physical Heltec firmware.
    hadSavedConfigOnBoot = true;
    pairingCode = "SIM-TEST";
    ganamosConfig.deviceId = "wokwi-simulator";
    ganamosConfig.petName = "Satoshi";
    ganamosConfig.petType = "cat";
    ganamosConfig.userName = "Simulator";
    ganamosConfig.balance = 12345;
    ganamosConfig.coins = 1000;
    ganamosConfig.btcPrice = 100000.0;
    ganamosConfig.pollInterval = DEFAULT_POLL_INTERVAL_S;
#endif
    logCurrentPairingState();
    
    if (!hadSavedConfigOnBoot) {
      // ===== UNPAIRED DEVICE: WiFi setup is REQUIRED before pairing =====
      Serial.println(F("No saved config - WiFi setup required for pairing"));
      if (quietBoot) {  // setup needs the screen after all
        quietBoot = false;
        VextON();
        delay(100);
        display.init();
        setOLEDContrast(NORMAL_BRIGHTNESS);
      }
      // The buttons work from here on (the welcome and the setup screens)
      initButtons();
      debounceInit(dbPrg, BUTTON_PIN_PRG);
      debounceInit(dbExt, BUTTON_PIN_EXTERNAL);
      
      // A network saved earlier (e.g. before an unpair) is tried first;
      // otherwise the egg says hi and, once a kid picks Hatch me, the setup
      // portal shows a QR code for a grown-up. Nobody joining for a while
      // puts the pet to sleep; a press wakes it back at the welcome.
      bool wifiConfigured = false;
      if (hasSavedWifi()) {
        drawPortalStatus("Joining Wi-Fi...", nullptr);
        wifiStartConnect();
        while (wifiConnecting) {
          wifiService();
          portalScreenTick();
          delay(50);
        }
        wifiConfigured = wifiReady();
      }
      // Waking from sleep inside Wi-Fi setup goes straight back to the Wi-Fi
      // QR code (the hello is only for the start). Plugged in, neither the
      // welcome nor the setup network sleeps.
      bool sayHello = true;
      while (!wifiConfigured) {
        if (sayHello) runSetupWelcome(display);
        sayHello = false;
        waitForSetupPower();  // a weak cell: "Plug me in to set up" first
        wifiConfigured = runSetupPortal(setupApName(), SETUP_SLEEP_MS, drawPortalStatus, setupKeepAwake);
        if (!wifiConfigured) {
          wifiRadioOff();
          setupSleepUntilPress(display);
        }
      }
      
      if (wifiConfigured && WiFi.status() == WL_CONNECTED) {
        Serial.print(F("WiFi configured and connected: "));
        Serial.println(WiFi.localIP());
#ifndef WOKWI_SIMULATOR
        saveWifiFastConnect(WiFi.BSSID(), WiFi.channel());
#endif
      } else {
        // WiFi setup failed or timed out - show error and restart
        Serial.println(F("WiFi setup failed - restarting..."));
        display.clear();
        display.setFont(ArialMT_Plain_16);
        display.setTextAlignment(TEXT_ALIGN_CENTER);
        display.drawString(64, 12, "Wi-Fi didn't");
        display.drawString(64, 30, "connect");
        display.setFont(ArialMT_Plain_10);
        display.drawString(64, 52, "Restarting...");
        display.display();
        delay(3000);
        ESP.restart();
      }
    } else {
      // ===== PAIRED DEVICE: Try quick reconnect, offline is OK =====
      // Fast path pins the cached BSSID/channel; wifiService() falls back to
      // a full scan and gives up after the connect timeout (radio off).
      Serial.println(F("Device paired - trying quick WiFi reconnect..."));
      wifiStartConnect();
      while (wifiConnecting) {
        wifiService();
        // The splash's coin keeps spinning meanwhile (a full scan can take
        // several seconds); a quiet start leaves the screen off
        if (!quietBoot) bootSplashTick(display);
        delay(10);
      }
      
      if (wifiReady()) {
        Serial.print(F("WiFi connected: "));
        Serial.println(WiFi.localIP());
      } else {
        Serial.println(F("WiFi unavailable - continuing offline"));
        wifiRadioOff();
      }
    }
    if (wifiReady()) {
      // Max modem sleep keeps the association while the radio idles.
      WiFi.setSleep(WIFI_PS_MAX_MODEM);
    }

    // Initialize NTP with a POSIX TZ (DST-aware); server config may override it.
    startTimeSync();

    initPet("default");
    
    // Initialize economy system
    extern void initEconomy();
    extern void loadPetStats();
    extern void setLocalCoins(int coins);
    extern int getPendingSpendCount();
    extern void clearEconomyData();
    
    initEconomy();
#ifdef WOKWI_SIMULATOR
    // Give simulator tests enough local currency to exercise games and feeding.
    setLocalCoins(1000);
#endif
    
    // (Removed the boot-time wipe when >10 spends were pending: queue entries
    //  are checksum-verified on load, and 11+ is a normal offline backlog.)
    
    loadPetStats();
    
    // Now handle pairing - WiFi is guaranteed to be connected for unpaired devices
    if (hadSavedConfigOnBoot) {
      Serial.println("Found saved config! Device already paired.");
      Serial.println("Device ID: " + maskForLog(ganamosConfig.deviceId));
      Serial.println("Pet name: " + ganamosConfig.petName);
      Serial.println("Pairing code: " + maskForLog(pairingCode));
      Serial.println("Last known balance from config: " + String(ganamosConfig.balance) + " sats");
      Serial.println("Last known coins from config (server): " + String(ganamosConfig.coins) + " coins");
      
      // DON'T overwrite local economy balance with server config!
      extern int getLocalCoins();
      Serial.println("Actual local coin balance: " + String(getLocalCoins()) + " coins");
      
      isPaired = true;
      Serial.println("Will fetch data in main loop...");
    } else {
      // WiFi is now connected - safe to generate and display pairing code
      Serial.println(F("WiFi connected - generating pairing code"));
      generatePairingCode();
      Serial.print(F("Pairing code: "));
      Serial.println(maskForLog(pairingCode));
      displayPairingCode();
      isPaired = false;
      lastButtonPress = millis();  // the pairing screen's sleep counts from now
    }
    // Initialize buttons using button_handler module
    initButtons();
    debounceInit(dbPrg, BUTTON_PIN_PRG);
    debounceInit(dbExt, BUTTON_PIN_EXTERNAL);
#ifndef WOKWI_SIMULATOR
    gpio_wakeup_enable((gpio_num_t)BUTTON_PIN_PRG, GPIO_INTR_LOW_LEVEL);
    gpio_wakeup_enable((gpio_num_t)BUTTON_PIN_EXTERNAL, GPIO_INTR_LOW_LEVEL);
    esp_sleep_enable_gpio_wakeup();
#endif
    
    // Quick battery test before main loop starts
    Serial.println("\n=== Battery Quick Test ===");
    logBatteryProbe();
    float testVoltage = getBatteryVoltage();
    Serial.printf("Voltage: %.2f V (%s)\n", testVoltage,
                  testVoltage >= 3.0f ? "battery" : "below 3 V: treating as USB power");
    Serial.println("==========================\n");
    
    // Initialize lastButtonPress to prevent immediate screensaver activation
    lastButtonPress = millis();
    if (quietBoot && isPaired) {
      // Asleep, as before the update: a press wakes it as usual. Check in
      // straight away (a successful sync proves the new firmware good).
      isDisplayOff = isScreensaverActive = true;
      isBitcoinFactsActive = false;
      syncRequested = true;
    } else {
      setOLEDContrast(NORMAL_BRIGHTNESS); // Start at full brightness (direct I2C command)
      display.setContrast(NORMAL_BRIGHTNESS); // Also try library method
    }
    
      // Register main loop task with watchdog (15 second timeout)
    // Configure watchdog with 15 second timeout
    #if ESP_IDF_VERSION_MAJOR >= 5
      esp_task_wdt_config_t wdt_config = {
        .timeout_ms = 15000,           // 15 second timeout
        .idle_core_mask = 0,           // Don't watch idle tasks
        .trigger_panic = true          // Panic (reset) on timeout
      };
      esp_task_wdt_reconfigure(&wdt_config);
    #else
      // Arduino-ESP32 2.x / ESP-IDF 4.x uses the legacy seconds-based API.
      esp_task_wdt_init(15, true);
    #endif
    esp_task_wdt_add(NULL);                  // Add current task (main loop)
    Serial.println("🐕 Watchdog initialized (15s timeout)");
    if (!netWorkerBegin()) Serial.println(F("⚠️ Background network task failed to start"));

    Serial.println("Setup complete!");
  }

  void logCurrentPairingState() {
    Serial.println("🔍 Current pairing snapshot:");
    Serial.println("  deviceId: " + maskForLog(ganamosConfig.deviceId));
    Serial.println("  pairingCode: " + maskForLog(pairingCode));
    Serial.println("  petName: " + ganamosConfig.petName);
    Serial.println("  petType: " + ganamosConfig.petType);
    Serial.println("  balance: " + String(ganamosConfig.balance));
    Serial.println("  coins: " + String(ganamosConfig.coins));
  }

  int cachedBatteryPct = -1; // Cached battery percentage (-1 = not initialized)

  // ===== Server sync, in the background (net_worker.h) =====
  // The config poll and the uploads (spends, queued scores, game time) go to
  // the worker task as one batch; loop() keeps drawing the pet and reading the
  // buttons meanwhile. syncApply() then runs on the main loop with the results.
  const int SYNC_MAX_SPENDS = 5;
  const int SYNC_MAX_SCORES = 4;
  void syncApply(NetBatch *batch);

  void requestSyncSoon() { syncRequested = true; }

  // Hands a sync to the worker. False if it can't go now (try again later).
  bool startConfigSync() {
    if (syncInFlight) return true;
    if (otaBusy()) return false;  // a firmware download is using the connection
    NetBatch *batch = new NetBatch();
    batch->kind = NET_KIND_SYNC;
    batch->onDone = syncApply;
    batch->token = configGenerationNow();
    if (!configAddRequest(*batch)) {
      delete batch;
      return false;
    }
    economyAddSpendRequests(*batch, SYNC_MAX_SPENDS);
    economyAddScoreRequests(*batch, SYNC_MAX_SCORES);
    gameTimeAddReport(*batch);
    // Lighter power save while exchanging data keeps request latency low.
    WiFi.setSleep(WIFI_PS_MIN_MODEM);
    if (!netWorkerSubmit(batch)) {
      delete batch;
      WiFi.setSleep(WIFI_PS_MAX_MODEM);
      return false;
    }
    syncInFlight = true;
    syncStartedAt = millis();
    return true;
  }

  // The sync's results, on the main loop: config, uploads, reconciliation.
  void syncApply(NetBatch *batch) {
    syncInFlight = false;
    unsigned long took = millis() - syncStartedAt;
    if (took > 3000) Serial.printf("Sync took %lums (in the background)\n", took);
    // The display may have gone off while the sync ran: the radio goes off
    // again now, including on early returns and HTTP errors.
    struct IdleRadioCleanup {
      bool wasSleeping;
      ~IdleRadioCleanup() {
        if (wasSleeping && !otaBusy()) {  // a firmware download keeps it (see loop)
          wifiRadioOff();
        }
      }
    } radioCleanup{isDisplayOff};

    const NetRequest *configReq = nullptr;
    for (uint8_t i = 0; i < batch->count; i++) {
      if (batch->req[i].tag == NET_TAG_CONFIG) configReq = &batch->req[i];
    }
    if (!configReq || configReq->code == NET_SKIPPED) {
      // Cancelled (a game score went first, or the radio was turned off):
      // again soon, unless the pet is asleep (the next idle poll does it)
      if (!isDisplayOff) requestSyncSoon();
      if (wifiReady()) WiFi.setSleep(WIFI_PS_MAX_MODEM);
      return;
    }
    ConfigResult configResult = configApplyResponse(*configReq, batch->token);

    // Uploads: each was accepted by the server or not, whatever the config did
    int synced = economyApplySpendResults(*batch);
    clearSyncedSpends();  // Persists the synced marks (single NVS write)
    if (synced > 0) {
      Serial.println("✅ Synced " + String(synced) + " pending spends");
    }
    economyApplyScoreResults(*batch);
    clearSyncedGameScores();
    gameTimeApplyReport(*batch);

    if (configResult == CONFIG_STALE) {  // a newer config was applied meanwhile
      if (wifiReady()) WiFi.setSleep(WIFI_PS_MAX_MODEM);
      return;
    }
    bool fetchSuccess = configResult == CONFIG_APPLIED;
    syncAttempted = true;
    lastSyncSucceeded = fetchSuccess;
    syncFailStreak = fetchSuccess ? 0 : syncFailStreak + 1;

    if (!fetchSuccess) {
      // Only consecutive 404s count toward a reset; any success clears the
      // counter. A 410 is the server saying this pet was unpaired: reset now.
      int code = getLastHttpCode();
      if (code == 404 || code == 410) {
        consecutiveConfig404s = code == 410 ? CONFIG_404_THRESHOLD : consecutiveConfig404s + 1;
        if (code == 410) Serial.println(F("⚠️ Server says this pet was unpaired"));
        else Serial.println("⚠️ Device config 404 (" + String(consecutiveConfig404s) + "/" + String(CONFIG_404_THRESHOLD) + ")");
        if (consecutiveConfig404s >= CONFIG_404_THRESHOLD) {
          Serial.println("⚠️ Device not found after repeated attempts - clearing saved config");
          forgetPreviousOwner();
          isPaired = false;
          hadSavedConfigOnBoot = false;
          ganamosConfig.deviceId = "";  // Pair with the new code only
          generatePairingCode();
          // Turn display back on (full brightness) to show the pairing code,
          // and keep the radio on so pairing can complete.
          if (isDisplayOff) {
            VextON();
            delay(100);
            display.init();
          }
          isDisplayOff = isScreensaverActive = isBitcoinFactsActive = false;
          radioCleanup.wasSleeping = false;
          setOLEDContrast(NORMAL_BRIGHTNESS);
          // First say why the pairing code is back
          inMenuMode = false;
          onboardingStep = 0;
          showUnpairedNotice(display);
          serverReach.reset();
          lastButtonPress = millis();
          displayPairingCode();
          Serial.println("New pairing code generated: " + maskForLog(pairingCode));
          consecutiveConfig404s = 0;
          return;
        }
        Serial.println("⚠️ Checking again shortly before resetting.");
      }
      if (wifiReady()) WiFi.setSleep(WIFI_PS_MAX_MODEM);
      return;  // Pet keeps showing cached data
    }

    consecutiveConfig404s = 0;
    otaMarkHealthy();  // after an update: this firmware reaches the server, it's good
    static int lastBalance = ganamosConfig.balance;

    // Sync economy: update local balance from server and sync pending spends
    int serverCoins = ganamosConfig.coins;
    int localCoins = getLocalCoins();

    // Check how many pending spends are still unsynced
    int remainingPending = getPendingSpendCount();

    // After sync attempt, reconcile local balance with server
    // BUT only trust server if we have NO pending spends - otherwise our offline
    // spending hasn't been acknowledged by the server yet!
    // serverCoins was read before this round's spends were synced, so it is
    // stale whenever we just synced something; reconcile on the next poll.
    if (synced > 0) {
      Serial.println("⏳ Spends synced this round - reconciling balance next poll");
    } else if (serverCoins != localCoins) {
      int diff = localCoins - serverCoins;

      if (remainingPending > 0) {
        // DON'T trust server - we have unsynced spends that server doesn't know about
        Serial.println("⏳ Balance mismatch but " + String(remainingPending) + " pending spends not synced yet");
        Serial.println("   Local: " + String(localCoins) + ", Server: " + String(serverCoins));
        Serial.println("   Keeping local balance until spends sync successfully");
      } else if (diff > 0) {
        // No pending spends, but local is higher - this shouldn't happen normally
        // Could be corrupted data, so trust server
        Serial.println("⚠️ Local balance higher than server by " + String(diff) + " coins (no pending spends)");
        Serial.println("   This may indicate corrupted data - trusting server balance");
        setLocalCoins(serverCoins);
      } else {
        // Server is higher - user earned coins while offline, safe to update
        Serial.println("💰 Server balance higher by " + String(-diff) + " coins (earned while offline)");
        setLocalCoins(serverCoins);
      }
    }

    // Apply time-based decay to pet stats
    applyTimeBasedDecay();
    lastDecayCheck = millis();

    if (!isDisplayOff) cachedBatteryPct = getBatteryPercentage();  // asleep, readings come out low

    // Preserve the idle state before the celebration renderer wakes us.
    if (!creditsSupported && ganamosConfig.balance > lastBalance && isScreensaverActive) {
      wakeForNotification();
    }
    lastBalance = ganamosConfig.balance;

    // Check for fix rejection notification. The server keeps sending the
    // last rejection, so remember which one was shown in flash: otherwise
    // every reboot or re-flash would show an old rejection again.
    static String lastSeenRejectionId;
    static bool rejectionSeenLoaded = false;
    if (!rejectionSeenLoaded) {
      Preferences uiPrefs;
      if (uiPrefs.begin("sp-ui", true)) {
        lastSeenRejectionId = uiPrefs.getString("seenReject", "");
        uiPrefs.end();
      }
      rejectionSeenLoaded = true;
      // First run with this firmware: whatever rejection the server reports
      // now is from before; record it without showing it.
      if (lastSeenRejectionId.length() == 0 && ganamosConfig.lastRejectionId.length() > 0) {
        lastSeenRejectionId = ganamosConfig.lastRejectionId;
        Preferences w;
        if (w.begin("sp-ui", false)) { w.putString("seenReject", lastSeenRejectionId); w.end(); }
      }
    }
    if (ganamosConfig.lastRejectionId.length() > 0 &&
        ganamosConfig.lastRejectionId != lastSeenRejectionId) {
      // New rejection detected!
      lastSeenRejectionId = ganamosConfig.lastRejectionId;
      Preferences w;
      if (w.begin("sp-ui", false)) { w.putString("seenReject", lastSeenRejectionId); w.end(); }
      triggerRejection(ganamosConfig.rejectionMessage);
    }

    if (isDisplayOff) {
      Serial.println("💤💤 Display OFF: Balance=" + String(ganamosConfig.balance) + " Battery=" + String(cachedBatteryPct) + "%");
    }
    if (wifiReady()) WiFi.setSleep(WIFI_PS_MAX_MODEM);
    invalidateRender();  // Show fresh data on the next render pass
  }

  // Serial monitor commands, for checking a pet on the bench. Type a word and
  // press Enter (any line ending):
  //   beep  plays a test tone (ignores quiet hours) and prints the buzzer
  //         pins, the clock and whether it's quiet hours right now
  static const ToneNote BUZZER_TEST_TONE[] = {{523, 300}, {659, 300}, {784, 300}, {2000, 600}};
  void serialCommands() {
    static char buf[16];
    static uint8_t len = 0;
    while (Serial.available()) {
      int c = Serial.read();
      if (c == '\r' || c == '\n') {
        buf[len] = '\0';
        if (len && strcasecmp(buf, "beep") == 0) {
          time_t nowEpoch = time(nullptr);
          char when[24] = "not synced yet";
          if (nowEpoch >= 1600000000) {
            struct tm tmNow;
            localtime_r(&nowEpoch, &tmNow);
            strftime(when, sizeof(when), "%Y-%m-%d %H:%M", &tmNow);
          }
          Serial.println(F("BEEP: playing C-E-G then a 2 kHz tone (quiet hours ignored)"));
          Serial.println(F("BEEP: buzzer on GPIO 48 (other lead to GND), or case v2: GPIO 46 with GPIO 45 held low"));
          int qs, qe;
          quietHoursRange(qs, qe);
          Serial.printf("BEEP: local time %s (TZ %s), quiet hours (%d:00-%d:00) %s\n", when,
                        getenv("TZ") ? getenv("TZ") : "unset", qs, qe, isQuietHours() ? "ON" : "off");
          // Blocking (1.5 s): also plays from Wi-Fi setup, which runs no sound updates
          soundPlayBlocking(BUZZER_TEST_TONE, NOTE_COUNT(BUZZER_TEST_TONE), false);
        } else if (len) {
          Serial.printf("Unknown command '%s' (try: beep)\n", buf);
        }
        len = 0;
      } else if (len < sizeof(buf) - 1) {
        buf[len++] = (char)c;
      }
    }
  }

  // Next onboarding step, or after the last one the pet's home screen. A
  // press chirps; a step moving on by itself is quiet.
  void advanceOnboarding(bool byButton) {
    if (onboardingStep < ONBOARDING_STEP_COUNT) {
      onboardingStep++;
      if (byButton) playButtonChirp();
      renderOnboardingStep(display, onboardingStep, ganamosConfig.petName);
    } else {
      // Last step - complete onboarding
      onboardingStep = 0;
      playMenuSelectTone();
      // Go to normal pet screen
      int batteryPct = getBatteryPercentage();
      renderPet(display, ganamosConfig.btcPrice, ganamosConfig.balance, batteryPct);
      // A job that came in during setup shows now
      releaseHeldNewJob();
    }
  }

  // ===== Room invites from pets nearby (game_rooms.h) =====
  // ESP-NOW listens only while the screen is on and WiFi is up: a dozing
  // radio misses most packets, so the radio's power save is kept light then.
  bool inviteListening = false;
  void serviceRoomInvites() {
    unsigned long now = millis();
    bool want = isPaired && !isDisplayOff && onboardingStep == 0 && wifiReady() && hasGameSecret();
    if (want && !espnowIsInitialized()) {
      if (espnowInit()) Serial.println(F("Listening for room invites nearby"));
    } else if (!want && inviteListening && espnowIsInitialized()) {
      espnowDeinit();
    }
    inviteListening = want && espnowIsInitialized();
    if (!inviteListening) return;
    static unsigned long sleepSetAt = 0;
    if (!isScreensaverActive && now - sleepSetAt > 3000) {
      WiFi.setSleep(WIFI_PS_MIN_MODEM);  // re-applied: a sync sets the deeper one when done
      sleepSetAt = now;
    }
    ESPNowRxPacket pkt;
    uint8_t budget = ESPNOW_RX_QUEUE_LEN;
    while (budget-- && espnowReceive(pkt)) {
      if (pkt.data[0] == MSG_ROOM_INVITE) roomInviteHeard(pkt.data, pkt.len);
    }
    if (!roomInviteService()) return;
    // Checked and real: ask once the pet isn't busy with something else
    extern bool showMorningSummary;
    bool busy = inMenuMode || buttonPressed || consumeButtonUntilRelease || notificationActive ||
                isLowBatteryWarningActive || petWarning || showCelebration || showNewJobNotification ||
                showMorningSummary || showRejection;
    if (busy) return;
    isScreensaverActive = isBitcoinFactsActive = false;  // wakes a dimmed pet
    setOLEDContrast(NORMAL_BRIGHTNESS);
    uint8_t game = 0;
    char roomId[40];
    bool join = roomInviteAsk(display, game, roomId, sizeof(roomId));
    lastButtonPress = millis();
    if (join && gameTimeGate(display)) {
      // As if picked from Games > Multiplayer > Join a room
      gameTimeSessionStart();
      uint8_t exitTo = FRIENDS_EXIT_HOME;
      applyGameHappinessBonus(runFriendsGame(display, game, &exitTo, roomId));
      gameTimeSessionEnd();
      if (gameTimeUp()) gameTimeAfterSession(display);
      lastButtonPress = millis();
    }
    invalidateRender();
    renderPet(display, ganamosConfig.btcPrice, ganamosConfig.balance, getBatteryPercentage());
  }

// The Shop: foods, then this window's monthly items, the starters and
// anything else owned (shop.cpp), each group cheapest first, then Back. From the menu and from the
// "New in the Shop!" alert.
void runShopMenu() {
  shopOpened();   // the menu's Shop sparkle stops until next month's item
  bool inFoodMenu = true;
  int selectedFood = 0;
  int foodOptionCount = getFoodOptionCount();
  // The Shop: foods, then hats and accessories, then Back
  int shopItems = shopItemCount();
  int backIndex = foodOptionCount + shopItems;
  int totalFoodItems = backIndex + 1;
  unsigned long lastFoodCycle = millis();
  unsigned long foodPickedAt = millis(), lastFoodFrame = 0;
  renderFoodSelectionMenu(display, selectedFood, 0);

  while (inFoodMenu) {
    feedWatchdog();
    unsigned long now = millis();

    if (now - lastFoodCycle > 30000) { // 30 seconds timeout (was 10)
      inFoodMenu = false;
      break;
    }

    soundUpdate();
    PressEvent foodEv = holdPressUpdate(anyButtonDown());
    if (holdPressActive()) lastButtonPress = lastFoodCycle = millis();

    if (foodEv != PRESS_NONE) {
      bool foodShort = foodEv == PRESS_TAP;
      bool foodHold = foodEv == PRESS_HOLD;

      if (foodShort) {
        selectedFood = (selectedFood + 1) % totalFoodItems;
        lastFoodCycle = millis();
        playButtonChirp();
        foodPickedAt = millis();
      } else if (foodHold) {
        if (selectedFood == backIndex) {
          // Back selected - exit food menu
          playMenuSelectTone();
          inFoodMenu = false;
        } else if (selectedFood >= foodOptionCount) {
          // A hat or accessory: buy it (sats to bitcoin developers),
          // or put it on / take it off; then back to the list
          playMenuSelectTone();
          runShopItem(display, selectedFood - foodOptionCount);
          lastFoodCycle = foodPickedAt = millis();
        } else if (petFainted()) {
          // Fainted: food won't bring it back, only a revive
          inFoodMenu = false;
          playMenuSelectTone();
          runFaintedScreen(display);
        } else {
          int food = getFoodIndexAtRow(selectedFood);   // listed cheapest first
          int foodCost = getFoodCostByIndex(food);
          inFoodMenu = false;
          playMenuSelectToneBlocking();  // Result screen below blocks
          
          // Check local coin balance (not stale server balance)
          extern int getLocalCoins();
          int localCoins = getLocalCoins();
          bool hadEnoughCoins = localCoins >= foodCost;
          bool success = false;
          if (hadEnoughCoins) {
            success = handleFeedPet(food);
          }
          renderFeedResult(display, success, food, hadEnoughCoins);  // animated, ~3.5 s
        }
      }
    }

    // The food hops and bobs: redraw, with the hold line on top
    if (inFoodMenu && millis() - lastFoodFrame >= 50) {
      lastFoodFrame = millis();
      renderFoodSelectionMenu(display, selectedFood, lastFoodFrame - foodPickedAt, false);
      holdPressDrawBar(display, false);
      display.display();
    } else {
      holdPressDrawBar(display);
    }
    delay(20);
  }
}

// The Play menu: choose game -> Solo / Multiplayer (or how hard) -> the
// game, and back. jumpTo: a game (PetGame) to open straight away instead of
// the list ("Hold: play" on "<Rival> beat your score!"), -1 for the list.
void runGamesMenu(int jumpTo) {
  // Every game in menu order. Pong and Sat Fighter show only once the
  // server has released them (released_games.h), and are solo only
  // for now (no Solo / Multiplayer step, no rooms).
  static const char* const ALL_GAME_NAMES[] = {"Flappy Pet", "Pickleball", "Sat Catcher", "Pong", "Sat Fighter"};
  static const uint8_t ALL_GAME_IDS[] = {GAME_FLAPPY, GAME_PICKLEBALL, GAME_SATCATCHER, GAME_PONG, GAME_SATFIGHTER};
  static const int ALL_GAME_COUNT = 5;
  static const char* const MODE_OPTIONS[] = {"Solo", "Multiplayer", "Back"};
  // Choose game -> Solo / Multiplayer -> the game. "Back" goes up one
  // level; Back on the game list (or a menu timing out) goes home.
  // After a solo game: "Play again" (the same game) or "Back" (to the games)
  // (the game list). Back on the Multiplayer menu returns to its Solo /
  // Multiplayer list; Leave after a game with friends returns to
  // the game list; a menu left to time out goes home.
  bool goHome = false;
  int game = 0, mode = 0;  // where each menu's cursor starts
  gamesMenuOpen = true;
  while (!goHome) {
    // Game time: checked each time the game list opens, never mid-round
    if (!gameTimeGate(display)) break;
    String gameTitle = gameTimeLimited() ? "Games: " + gameTimeLeftLabel() : String("Choose game");
    // The list is built each time it opens: a release can arrive meanwhile
    const char* gameOptions[ALL_GAME_COUNT + 1];
    uint8_t gameIds[ALL_GAME_COUNT];
    int gameCount = 0;
    for (int i = 0; i < ALL_GAME_COUNT; i++) {
      if (!gameReleased(ALL_GAME_IDS[i])) continue;
      gameOptions[gameCount] = ALL_GAME_NAMES[i];
      gameIds[gameCount++] = ALL_GAME_IDS[i];
    }
    gameOptions[gameCount] = "Back";
    if (game > gameCount) game = 0;
    // "Hold: play" on "<Rival> beat your score!": straight to that game (if
    // it's in the list); Back from it comes up to the list as usual
    int jumped = -1;
    for (int i = 0; jumpTo >= 0 && i < gameCount; i++)
      if (gameIds[i] == (uint8_t)jumpTo) jumped = i;
    jumpTo = -1;
    if (jumped >= 0) game = jumped;
    else game = runListMenu(gameTitle.c_str(), gameOptions, gameCount + 1, game);
    if (game < 0) break;
    const uint8_t gameId = gameIds[game];
    const char* const gameName = gameOptions[game];
    const bool soloOnly = gameId == GAME_PONG || gameId == GAME_SATFIGHTER;
    mode = 0;
    while (true) {
      // Play alone, or a room with friends (solo-only games skip this)
      int pick = 0;
      if (!soloOnly) {
        pick = runListMenu(gameName, MODE_OPTIONS, 3, mode);
        if (pick == LIST_BACK) break;  // up to the game list
        if (pick < 0) { goHome = true; break; }
      }
      mode = pick;
      // Flappy Pet and Sat Catcher alone: how hard? (Picked once;
      // Play again keeps it.) The cursor always starts on Easy, so
      // taps go Easy, Medium, Hard, Back in the order they're listed
      if (mode == 0 && gameId != GAME_PICKLEBALL) {
        static const char* const DIFF_OPTIONS[] = {"Easy", "Medium", "Hard", "Back"};
        extern void setGameDifficulty(uint8_t level);
        int diff = runListMenu(gameName, DIFF_OPTIONS, 4, 0);
        if (diff == LIST_BACK && soloOnly) break;   // back to the game list
        if (diff == LIST_BACK) continue;     // back to Solo / Multiplayer
        if (diff < 0) { goHome = true; break; }
        setGameDifficulty((uint8_t)diff);
      }
      playMenuSelectToneBlocking();  // Games run their own blocking loops
      bool backToMenu = false;
      bool toGameList = false;
      gameTimeSessionStart();
      if (mode == 0) {
        // Solo: each applies its own happiness and leaderboard
        static const char* const AFTER_OPTIONS[] = {"Play again", "Back"};
        bool firstRound = true;
        while (true) {
          bool played;
          char title[24];
          if (gameId == GAME_PICKLEBALL) {
            // Costs coins like every game; charged once the rally
            // has started (nobody pressing Ready costs nothing)
            extern void renderInsufficientCoinsForGame(SSD1306Wire &display, int required, int available);
            if (getLocalCoins() < ganamosConfig.gameCost) {
              renderInsufficientCoinsForGame(display, ganamosConfig.gameCost, getLocalCoins());
              played = false;
            } else {
              int streak = 0;
              handlePickleballPractice(display, firstRound, &streak, &played);
              if (played) spendCoinsLocal(ganamosConfig.gameCost, "pickleball");
              snprintf(title, sizeof(title), "Rally over: %d", streak);
            }
          } else {
            // 0: not enough coins (that screen was shown)
            int happy = gameId == GAME_FLAPPY ? handleLightningGame(display)
                      : gameId == GAME_SATCATCHER ? handleSatCatcherGame(display)
                      : gameId == GAME_PONG ? handlePongGame(display)
                      : handleSatFighterGame(display);
            played = happy > 0;
            snprintf(title, sizeof(title), "%s", gameName);
          }
          firstRound = false;
          // Not played (no coins, or nobody pressed Ready): back to the games
          if (!played) { toGameList = true; break; }
          if (gameTimeUp()) break;  // the "time's up" screen comes next
          holdPressSwallow();  // a press already down when the menu opens doesn't count
          int pick = runListMenu(title, AFTER_OPTIONS, 2);
          if (pick == 0) {
            playMenuSelectToneBlocking();  // the game runs its own blocking loop
            continue;
          }
          toGameList = pick == LIST_BACK;  // "Back" to the games; a timeout goes home
          break;
        }
      } else {
#ifdef WOKWI_SIMULATOR
        display.clear();
        display.setTextAlignment(TEXT_ALIGN_CENTER);
        display.drawString(64, 22, "Friends games need");
        display.drawString(64, 38, "physical devices");
        display.display();
        delay(1800);
#else
        uint8_t exitTo = FRIENDS_EXIT_HOME;
        applyGameHappinessBonus(runFriendsGame(display, gameId, &exitTo));
        backToMenu = exitTo == FRIENDS_EXIT_BACK;
        toGameList = exitTo == FRIENDS_EXIT_GAME_LIST;
#endif
      }
      gameTimeSessionEnd();
      if (gameTimeUp()) {
        // Used up the last of today's game time: say so, then home
        gameTimeAfterSession(display);
        goHome = true;
        break;
      }
      if (toGameList) break;
      if (!backToMenu) { goHome = true; break; }
    }
  }
  // These screens ran their own loops for minutes without touching
  // lastButtonPress, so the idle timers in loop() would otherwise see
  // the pet as idle the whole time and dim, show facts and turn the
  // display off in one pass: a black screen right after the game.
  gamesMenuOpen = false;
  lastButtonPress = millis();
  int batteryPct = getBatteryPercentage();
  renderPet(display, ganamosConfig.btcPrice, ganamosConfig.balance, batteryPct);
}

  void loop() {
    feedWatchdog();  // Feed watchdog at start of every loop iteration
    serialCommands();
    soundUpdate();
    serviceNewJobQueue();  // announce queued jobs one at a time
    serviceCreditQueue();  // then payments that arrived, one at a time
    // "New me!" after an update: only on the plain home screen or asleep
    serviceUpgradeNotice(buttonPressed || consumeButtonUntilRelease || homeHoldUi || notificationActive ||
                         isLowBatteryWarningActive || petWarning || showRejection);
    // "Friend joined!": a referral reward arrived (the same rules, after "New me!")
    serviceReferralNotice(buttonPressed || consumeButtonUntilRelease || homeHoldUi || notificationActive ||
                          isLowBatteryWarningActive || petWarning || showRejection);
    // "Top earner!": this week's feather (the same rules, after "Friend joined!")
    serviceFeatherNotice(buttonPressed || consumeButtonUntilRelease || homeHoldUi || notificationActive ||
                         isLowBatteryWarningActive || petWarning || showRejection);
    // "<Rival> beat your score!": pushed down a leaderboard (the same rules,
    // after "Top earner!"; one per wake). "Hold: play" opens that game.
    if (rankDropAlertAllowed(buttonPressed || consumeButtonUntilRelease || homeHoldUi || notificationActive ||
                             isLowBatteryWarningActive || petWarning || showRejection)) {
      bool pressed;
      int game = playRankDropAlert(display, pressed);
      consumeButtonUntilRelease = true;   // the press that ended it isn't a press on the home screen
      // A press means someone is looking: stay awake, as a press on any notice does
      if (pressed) notificationActive = notificationReturnToSleep = false;
      if (game >= 0) {
        playMenuSelectToneBlocking();
        runGamesMenu(game);
      }
      lastButtonPress = millis();
      invalidateRender();
      renderPet(display, ganamosConfig.btcPrice, ganamosConfig.balance, getBatteryPercentage());
    }
    // This month's new shop item, once: a press opens the Shop
    if (shopAlertPending() && shopAlertAllowed()) {
      wakeForNotification();
      if (runShopNewAlert(display)) runShopMenu();
      lastButtonPress = millis();
      invalidateRender();
      renderPet(display, ganamosConfig.btcPrice, ganamosConfig.balance, getBatteryPercentage());
    }
    // A game the server just released (Pong, Sat Fighter): "New game!" once,
    // when someone next wakes the pet (released_games.h)
    if (newGameWaiting() &&
        newGameAlertAllowed(buttonPressed || consumeButtonUntilRelease || homeHoldUi || notificationActive ||
                            isLowBatteryWarningActive || petWarning || showRejection || isBitcoinFactsActive)) {
      runNewGameAlert(display);
      lastButtonPress = millis();
      invalidateRender();
      renderPet(display, ganamosConfig.btcPrice, ganamosConfig.balance, getBatteryPercentage());
    }
    wifiService();
    maybePromptForNewWifi();
    netWorkerPoll();       // apply a background sync that finished
    jobsRefreshService(!isDisplayOff && !isScreensaverActive);   // keep the job list fresh
    // Ensure WiFi stays off if we're in offline mode (prevents background blocking)
    static bool wifiDisabled = false;
    if (!wifiDisabled && !wifiConnecting && !netWorkerBusy() && WiFi.status() != WL_CONNECTED) {
      if (WiFi.getMode() != WIFI_OFF) {
        Serial.println(F("Forcing WiFi OFF to prevent blocking"));
        wifiRadioOff();
      }
      wifiDisabled = true;
    }
    
    static unsigned long lastLoopDebug = 0;
    static unsigned long lastLoopTime = 0;
    unsigned long now = millis();
    // (a sats celebration may run longer than a notification while its text scrolls)
    if (notificationActive && now - notificationStarted >= NOTIFICATION_DURATION && !(showCelebration && now - celebrationStart < celebrationDuration) &&
        !(showNewJobNotification && now - newJobNotificationStart < newJobDuration) &&
        !(showMorningSummary && now - morningStart < MORNING_DURATION)) {
      notificationActive = false;
      petWarning = 0;
      isLowBatteryWarningActive = false;
      showCelebration = false;
      showNewJobNotification = false;
      showMorningSummary = false;
      showRejection = false;
      digitalWrite(RGB_LED, LOW);
      if (notificationReturnToSleep) {
        isDisplayOff = isScreensaverActive = true;
        isBitcoinFactsActive = false;
        VextOFF();
        // A sync still running turns the radio off itself when it's done
        if (!syncInFlight) wifiRadioOff();
      }
      notificationReturnToSleep = false;
    }
    
    // Warn if loop is running slowly (taking more than 500ms between iterations)
    if (!isDisplayOff && lastLoopTime > 0 && (now - lastLoopTime) > 500) {
      Serial.print(F("SLOW LOOP: "));
      Serial.print(now - lastLoopTime);
      Serial.println(F("ms since last iteration"));
    }
    lastLoopTime = now;
    
    // Debug: track time through loop sections
    unsigned long sectionStart = millis();
    
    // Log loop alive status every 30 seconds to help debug reboots
  #ifdef DEBUG_LOGGING
    if (now - lastLoopDebug > 30000) {
      Serial.print(F("Loop alive, uptime: "));
      Serial.print(now/1000);
      Serial.println(F("s"));
      lastLoopDebug = now;
    }
  #endif
    // Initialize battery on first loop, then sample at the target-specific cadence.
    // Not while the display is off: readings then (between light sleeps) come
    // out far too low; the next sample after waking catches up.
    if (cachedBatteryPct < 0 || ((!isDisplayOff || batteryCharging) && now - lastBatteryCheck >= BATTERY_CHECK_INTERVAL)) {
      cachedBatteryPct = getBatteryPercentage();
      lastBatteryCheck = now;
      logBatteryTrend(now);
      
      // Trigger low battery warning at 10% (only once per charge cycle)
      if (cachedBatteryPct <= 10 && batteryPresent() && !batteryCharging && !lowBatteryAlertPlayed && !isLowBatteryWarningActive) {
        Serial.println("🔋 LOW BATTERY WARNING - waking display to show warning");
        
        wakeForNotification();
        
        // Enter low battery warning mode
        isLowBatteryWarningActive = true;
        lowBatteryWarningStartTime = now;
        isScreensaverActive = false;
        isBitcoinFactsActive = false;
        isDisplayOff = false;
        
        // Play warning sound
        playLowBatterySound();
        lowBatteryAlertPlayed = true;
        
        // Show the warning screen
        renderLowBatteryWarning(display, cachedBatteryPct);
      }
    }
    
    // Empty: sleep before the battery browns the board out (which would
    // restart it, and Wi-Fi at boot would do it again). Not on USB power with
    // no battery (reads ~0 V), and not while charging.
    if (cachedBatteryVoltage >= 2.5f && cachedBatteryVoltage < BATTERY_EMPTY_V && !batteryCharging) {
      sleepUntilCharged(cachedBatteryVoltage, !isDisplayOff);
    }

    // Reset low battery alert flag when battery charged above 20%
    if (cachedBatteryPct > 20) {
      lowBatteryAlertPlayed = false;
    }
    
    // Unpaired, on the pairing screen: after 10 minutes with no press (time
    // for a grown-up to scan it and make an account), screen
    // and radio off (a press wakes it, reconnects and shows the code again;
    // the pet doesn't check in while asleep, so a stale code can't pair).
    // Plugged in it stays on (setup_logic.h); on battery it says so first.
    if (!isPaired && onboardingStep == 0 && !isDisplayOff && !buttonPressed && !syncInFlight &&
        (now - lastButtonPress > SETUP_PAIR_SLEEP_MS)) {
      if (setupKeepAwake()) {
        lastButtonPress = now;
      } else if (!setupSleepNotice(display)) {
        // A press during "Sleeping / Press to wake": stay on the code
        lastButtonPress = millis();
        consumeButtonUntilRelease = anyButtonDown();
        displayPairingCode();
      } else {
        isDisplayOff = true;
        VextOFF();
        if (!syncPending && !otaBusy()) wifiRadioOff();
        Serial.println(F("Pairing screen asleep (press to wake)"));
      }
    }

    // Multi-stage sleep transition: screensaver → facts → display OFF.
    // Not while unpaired or onboarding: someone is reading the pairing code
    // or the intro screens, and setup usually happens on USB power.
    if (isPaired && onboardingStep == 0 && !notificationActive && !inMenuMode && !buttonPressed && !isScreensaverActive && (now - lastButtonPress > SCREENSAVER_TIMEOUT)) {
      isScreensaverActive = true;
      isBitcoinFactsActive = false;
      isDisplayOff = false;
      setOLEDContrast(DIM_BRIGHTNESS);
      // Strongest modem sleep while idle (radio stays associated)
      if (wifiReady()) {
        WiFi.setSleep(WIFI_PS_MAX_MODEM);
      }
  #ifdef DEBUG_LOGGING
      Serial.println(F("Entering screensaver"));
  #endif
    }
    
    // Briefly show facts before display-off.
    if (isPaired && isScreensaverActive && !isBitcoinFactsActive && !isDisplayOff && (now - lastButtonPress > BITCOIN_FACTS_TIMEOUT)) {
      isBitcoinFactsActive = true;
      bitcoinFactsStartTime = now;
      
      // Pick 3 random facts to show (20 seconds each = 60 seconds total)
      for (int i = 0; i < 3; i++) {
        bitcoinFactsForSession[i] = random(0, BITCOIN_FACTS_COUNT);
      }
  #ifdef DEBUG_LOGGING
      Serial.println(F("Entering Bitcoin facts mode"));
  #endif
    }
    
    // End the idle display period.
    if (isPaired && isBitcoinFactsActive && !isDisplayOff && (now - lastButtonPress > SCREENSAVER_DISPLAY_OFF_TIMEOUT)) {
      isDisplayOff = true;
      VextOFF();  // Turn display OFF completely to save power
      
      // Disconnect WiFi to save significant power. A sync that is still
      // connecting or running turns the radio off itself when it finishes.
      if (!syncPending && !syncInFlight && !otaBusy()) {
        wifiRadioOff();
      }
  #ifdef DEBUG_LOGGING
      Serial.println(F("Display OFF, WiFi OFF (power saving)"));
  #endif
    }
    
    // Debug timing checkpoint
    if (millis() - sectionStart > 100) {
      Serial.print(F("SLOW: Battery section took "));
      Serial.print(millis() - sectionStart);
      Serial.println(F("ms"));
    }
    sectionStart = millis();
    
    static unsigned long lastScannedFrame = 0;
    if (!isPaired) {
      // Check every 7 seconds if we're now paired (the server allows a pet
      // 10 config requests a minute; every 5 s ran into its limit)
      if (now - lastUpdate > 7000) {
        lastUpdate = now;
        
        if (!wifiReady()) {
          // Connect in the background; the next 5 s tick fetches once we have an IP.
          wifiRequestConnect(now);
        } else if (fetchGanamosConfig()) {
          serverReach.reset();
          isPaired = true;
          saveDeviceConfig(); // SAVE TO FLASH!
          pairingCodeForget();  // the server has used this code: a later unpair gets a new one
          // A pet paired before this build may have dimmed on the code screen
          isScreensaverActive = isBitcoinFactsActive = false;
          setOLEDContrast(NORMAL_BRIGHTNESS);
          Serial.println("Successfully paired and saved to flash memory!");
          resetBalanceBaseline();  // this account's balance isn't "earned" sats
          consecutiveConfig404s = 0;
          lastUpdate = millis();  // that was a full config fetch: no second one straight away
          
          // The egg hatches, then "<name> Connected!", the pet hopping for
          // joy, lights and a tune
          if (isDisplayOff) {
            VextON();
            delay(100);
            display.init();
            isDisplayOff = false;
          }
          playHatchAnimation(display);
          showPetConnected(display, ganamosConfig.petName);
          // Check in again straight away: the app's setup shows the egg
          // until this second check-in, which says the pet has hatched
          requestSyncSoon();
          
          // Start onboarding flow
          onboardingStep = 1;
          onboardingBegin();
          lastButtonPress = millis();
          invalidateRender();
          renderOnboardingStep(display, onboardingStep, ganamosConfig.petName);
          return;
        } else {
          // No answer at all, again and again, while on Wi-Fi: "Can't reach
          // Ganamos" (any answer, even a 404, clears it)
          bool wasUnreachable = serverReach.unreachable();
          serverReach.note(getLastHttpCode(), wifiReady());
          if (serverReach.unreachable() && !wasUnreachable) Serial.println(F("⚠️ On Wi-Fi but Ganamos doesn't answer: asking to change Wi-Fi"));
          pairingCodeTick();  // the clock may be set by now
          // Check if we got a 404 - only regenerate if we had saved config that's now invalid
          // If we're starting fresh (no saved config), 404 is expected - don't regenerate code
          static bool hasHandledSavedConfig404 = false;
          bool gotUnpaired = (getLastHttpCode() == 410);  // server: this pet was unpaired
          bool got404 = gotUnpaired || (getLastHttpCode() == 404);

          if (got404) {
            consecutiveConfig404s = gotUnpaired ? CONFIG_404_THRESHOLD : consecutiveConfig404s + 1;
            Serial.println("⚠️ Pairing fetch returned 404 (" + String(consecutiveConfig404s) + "/" + String(CONFIG_404_THRESHOLD) + ")");
          }
          
          if (got404 && hadSavedConfigOnBoot && !hasHandledSavedConfig404 && consecutiveConfig404s >= CONFIG_404_THRESHOLD) {
            // Had saved config but it's invalid - clear and regenerate ONCE
            Serial.println("⚠️ Saved pairing info invalid (404) - clearing saved config");
            showUnpairedNotice(display);
            forgetPreviousOwner();
            isPaired = false;
            ganamosConfig.deviceId = "";  // Pair with the new code only
            generatePairingCode(); // Generate new pairing code
            Serial.println("New pairing code generated: " + maskForLog(pairingCode));
            hasHandledSavedConfig404 = true;
            consecutiveConfig404s = 0;
          } else if (!got404) {
            Serial.println("Connection failed (not 404) - keeping pairing code");
          } else {
            Serial.println("Not paired yet - waiting for user to pair (pairing code static)");
          }
        }
        // Keep the (static) pairing code on screen
        displayPairingCode();
      } else if (!isDisplayOff && now - lastScannedFrame >= 60 && pairScan.showEgg(now)) {
        // Setup under way on the phone: the egg animates, and the screen
        // stays on while it does
        lastScannedFrame = now;
        lastButtonPress = now;
        displayPairingCode();
      }
    } else {
      // Debug timing checkpoint
      if (millis() - sectionStart > 100) {
        Serial.print(F("SLOW: Unpaired section took "));
        Serial.print(millis() - sectionStart);
        Serial.println(F("ms"));
      }
      sectionStart = millis();
      
      // Debug: Print state flags
      static unsigned long lastStateLog = 0;
      if (!isDisplayOff && millis() - lastStateLog > 10000) {
        Serial.print(F("State: menu="));
        Serial.print(inMenuMode);
        Serial.print(F(" scrsvr="));
        Serial.print(isScreensaverActive);
        Serial.print(F(" dispOff="));
        Serial.print(isDisplayOff);
        Serial.print(F(" celeb="));
        Serial.println(showCelebration);
        lastStateLog = millis();
      }
      
      // Normal operation - poll less often while idle to save power
      unsigned long updateInterval = currentPollIntervalMs();
#ifdef WOKWI_SIMULATOR
      // Keep simulator tests deterministic and completely separate from the live API.
      updateInterval = 0xFFFFFFFFUL;
#endif
      
      if (!syncPending && !syncInFlight && (syncRequested || now - lastUpdate > updateInterval)) {
        bool scheduled = !syncRequested;
        syncRequested = false;
        lastUpdate = now;
        if (scheduled && !isPaired && isDisplayOff) {
          // Unpaired and asleep: nobody can be reading the code
        } else if (scheduled && isScreensaverActive && isQuietHours()) {
          // Nobody is looking and sounds are muted: skip idle polls overnight.
          Serial.println(F("💤 Quiet hours - skipping idle poll"));
        } else if (wifiReady() || wifiRequestConnect(now)) {
          // Runs below as soon as we have an IP; never blocks waiting for WiFi.
          syncPending = true;
        }
      }

      if (syncPending) {
        // The sync runs in the background (net_worker.h), so it no longer
        // waits for a pause in button presses or an announcement to end.
        if (wifiReady()) {
          // The worker may be busy with a game score: then try on a later pass
          if (startConfigSync() || !netWorkerBusy()) syncPending = false;
        } else if (!wifiConnecting) {
          // Connect attempt gave up (radio already turned off by wifiService)
          syncPending = false;
          syncAttempted = true;
          lastSyncSucceeded = false;
          syncFailStreak++;
          Serial.println(F("❌ WiFi reconnect failed - sync skipped"));
        }
      }
      
      // Apply decay even when offline (every minute)
      if (now - lastDecayCheck >= DECAY_CHECK_INTERVAL_MS) {
        applyTimeBasedDecay();
        lastDecayCheck = now;
      }
      
      static int lastPetWarning = 0;
      // 3 fainted, 4 about to faint (both under 10%: save it, or it costs
      // 100 coins), 1 hungry, 2 sad
      int warning = petStats.fullness == 0 && petStats.happiness == 0 ? 3
        : petStats.fullness < 10 && petStats.happiness < 10 ? 4
        : petStats.fullness < 20 ? 1 : petStats.happiness < 20 ? 2 : 0;
      if (warning != lastPetWarning) {
        lastPetWarning = warning;
        if (warning && isScreensaverActive && !notificationActive) {
          wakeForNotification();
          petWarning = warning;
          if (warning == 3) playDeathSound();
          else playSadSound();
        }
      }

      // Check if the sats celebration should end (its light off with it)
      if (showCelebration && (millis() - celebrationStart >= celebrationDuration)) {
        showCelebration = false;
        digitalWrite(RGB_LED, LOW);
      }

      // Check if the morning summary should end
      if (showMorningSummary && (millis() - morningStart >= MORNING_DURATION)) {
        showMorningSummary = false;
        digitalWrite(RGB_LED, LOW);
      }

      // Check if new job notification should end
      if (showNewJobNotification && (millis() - newJobNotificationStart >= newJobDuration)) {
        showNewJobNotification = false;
        digitalWrite(RGB_LED, LOW);
      }

      // Check if rejection notification should end (5 seconds)
      if (showRejection && (millis() - rejectionStart >= 5000)) {
        showRejection = false;
        digitalWrite(RGB_LED, LOW);
      }
      
      // Menu mode is handled separately in button handling section.
      // Each screen redraws only when its content key changes, on a slow
      // self-heal refresh (static screens) or at ~8 fps (animated screens).
      if (!inMenuMode && !homeHoldUi) {
        unsigned long renderStart = millis();
        if (isDisplayOff) {
          // Display is completely OFF - no rendering needed (maximum power saving)
        } else if (isLowBatteryWarningActive) {
          if (renderDue(renderKey(SCREEN_LOW_BATTERY, cachedBatteryPct), now, 250)) {  // the charge blinks
            renderLowBatteryWarning(display, cachedBatteryPct);
          }
        } else if (petWarning) {
          int value = petWarning == 1 ? petStats.fullness : petStats.happiness;
          if (renderDue(renderKey(SCREEN_PET_WARNING, ((uint32_t)petWarning << 8) | (value & 0xFF)), now, ANIMATED_FRAME_MS)) {
            if (petWarning == 3) renderDeathWarning(display, ganamosConfig.petName);
            else if (petWarning == 4) renderFadingWarning(display, ganamosConfig.petName);
            else if (petWarning == 1) renderHungerWarning(display, ganamosConfig.petName, petStats.fullness);
            else renderSadnessWarning(display, ganamosConfig.petName, petStats.happiness);
          }
        } else if (showMorningSummary) {
          if (renderDue(renderKey(SCREEN_NEW_JOB, 1), now, ANIMATED_FRAME_MS)) {
            renderMorningSummary(display);
          }
        } else if (showNewJobNotification) {
          // New job notification takes priority (animated)
          // ("New me!" moves its wand at about 25 frames a second)
          if (renderDue(renderKey(SCREEN_NEW_JOB, 0), now, upgradeNoticeOnScreen() ? 40 : ANIMATED_FRAME_MS)) {
            renderNewJobNotification(display);
          }
        } else if (showRejection) {
          if (renderDue(renderKey(SCREEN_REJECTION, 0), now, ANIMATED_FRAME_MS)) {
            renderRejection(display);
          }
        } else if (isBitcoinFactsActive) {
          unsigned long timeInFacts = now - bitcoinFactsStartTime;
          int factSlot = (timeInFacts / 20000) % 3;
          int fact = bitcoinFactsForSession[factSlot];
          // Animated: about 8 frames a second
          if (renderDue(renderKey(SCREEN_FACT, ((uint32_t)factSlot << 16) | (fact & 0xFFFF)), now, ANIMATED_FRAME_MS)) {
            renderBitcoinFact(display, fact);
          }
        } else if (isScreensaverActive) {
          if (renderDue(renderKey(SCREEN_SCREENSAVER, 0), now, 500)) {
            renderScreensaver(display, ganamosConfig.balance);
          }
        } else if (showCelebration) {
          if (renderDue(renderKey(SCREEN_CELEBRATION, 0), now, ANIMATED_FRAME_MS)) {
            renderPet(display, ganamosConfig.btcPrice, ganamosConfig.balance, cachedBatteryPct);
          }
        } else if (onboardingStep > 0) {
          // Onboarding active: a press moves it on (button handler); otherwise
          // each step moves on by itself once its animation has played
          if (onboardingStepFinished(onboardingStep)) {
            advanceOnboarding(false);
          } else if (renderDue(renderKey(SCREEN_ONBOARDING, onboardingStep), now, ANIMATED_FRAME_MS)) {
            renderOnboardingStep(display, onboardingStep, ganamosConfig.petName);
          }
        } else {
          // Normal mode
          static unsigned long lastDisplayUpdate = 0;
          static int lastDisplayedCoins = -1;
          static int lastDisplayedFullness = -1;
          static int lastDisplayedHappiness = -1;
          static int lastDisplayedBattery = -1;
          
          int currentCoins = getLocalCoins();
          bool dataChanged = (currentCoins != lastDisplayedCoins ||
                            petStats.fullness != lastDisplayedFullness ||
                            petStats.happiness != lastDisplayedHappiness ||
                            cachedBatteryPct != lastDisplayedBattery);
          const uint32_t petKey = renderKey(SCREEN_PET, 0);
          bool screenChanged = lastRenderKey != petKey;
          
          // One frame per second keeps the pet feeling alive while halving idle
          // OLED transfers compared with the previous 500 ms refresh cadence.
          // While syncing, refresh faster so the "..." indicator animates.
          // While the pet plays a gesture or eats, redraw every 200 ms so no
          // frame is skipped; otherwise once a second (the breath bob).
          unsigned long frameMs = petAnimating() ? 200UL : ((syncPending || syncInFlight || wifiConnecting) ? 400UL : 1000UL);
          bool animationUpdate = (now - lastDisplayUpdate >= frameMs);
          
          if (dataChanged || animationUpdate || screenChanged) {
            renderPet(display, ganamosConfig.btcPrice, ganamosConfig.balance, cachedBatteryPct);
            lastRenderKey = petKey;
            lastRenderAt = now;
            lastDisplayUpdate = now;
            lastDisplayedCoins = currentCoins;
            lastDisplayedFullness = petStats.fullness;
            lastDisplayedHappiness = petStats.happiness;
            lastDisplayedBattery = cachedBatteryPct;
          }
        }
        // Check if rendering took too long
        if (millis() - renderStart > 100) {
          Serial.print(F("SLOW RENDER: "));
          Serial.print(millis() - renderStart);
          Serial.println(F("ms"));
        }
      }
    }
    
    // Debug timing checkpoint
    if (millis() - sectionStart > 100) {
      Serial.print(F("SLOW: Display section took "));
      Serial.print(millis() - sectionStart);
      Serial.println(F("ms"));
    }
    
    serviceRoomInvites();

    // Handle button presses (debounced levels; long-press timing unchanged)
    bool prgButtonState, externalButtonState;
    readButtons(prgButtonState, externalButtonState);
    bool currentButtonState = prgButtonState || externalButtonState;

    if (consumeButtonUntilRelease) {
      if (!currentButtonState) consumeButtonUntilRelease = false;
      delay(10);
      return;
    }
    if (currentButtonState && !buttonPressed) {
      buttonPressed = true;
      buttonPressTime = millis();
      lastButtonPress = millis();
      notificationActive = notificationReturnToSleep = false;
      // A hold on the fainted alert ("Hold: revive") revives on release
      pressOnFaintAlert = petWarning == 3;
      petWarning = 0;
      invalidateRender();
      if (prgButtonState && externalButtonState) {
        lastButtonSource = BUTTON_SOURCE_BOTH;
        Serial.println(F("Both buttons pressed"));
      } else if (externalButtonState) {
        lastButtonSource = BUTTON_SOURCE_EXTERNAL;
        Serial.println(F("External button pressed"));
      } else if (prgButtonState) {
        lastButtonSource = BUTTON_SOURCE_PRG;
        Serial.println(F("PRG button pressed"));
      } else {
        lastButtonSource = BUTTON_SOURCE_NONE;
      }
      
      // Dismiss low battery warning on any button press
      if (isLowBatteryWarningActive && !inMenuMode) {
        isLowBatteryWarningActive = false;
        // Force immediate display update
        int batteryPct = getBatteryPercentage();
        renderPet(display, ganamosConfig.btcPrice, ganamosConfig.balance, batteryPct);
        
        // Reset button state
        buttonPressed = false;
        consumeButtonUntilRelease = true;
        lastButtonSource = BUTTON_SOURCE_NONE;
        return; // Skip rest of button handling for this press
      }
      
      // Dismiss new job notification on any button press
      extern bool showNewJobNotification;
      if ((showNewJobNotification || showMorningSummary) && !inMenuMode) {
        bool openJobs = showMorningSummary;  // "Good morning" press goes straight to Jobs
        showNewJobNotification = false;
        showMorningSummary = false;
        digitalWrite(RGB_LED, LOW);
        if (openJobs) {
          soundStop();
          playMenuSelectToneBlocking();
          // The press that got us here is still down: the jobs list ignores
          // it until release, so it can't also count as a tap there.
          holdPressSwallow();
          if (!wifiReady()) {
            drawPortalStatus("Joining Wi-Fi...", nullptr);
            wifiEnsureConnected(WIFI_CONNECT_TIMEOUT_MS + WIFI_FAST_CONNECT_TIMEOUT_MS);
          }
          handleJobsMenu(display);
        }
        // Force immediate display update
        int batteryPct = getBatteryPercentage();
        renderPet(display, ganamosConfig.btcPrice, ganamosConfig.balance, batteryPct);
        
        // Reset button state
        buttonPressed = false;
        consumeButtonUntilRelease = true;
        lastButtonSource = BUTTON_SOURCE_NONE;
        return; // Skip rest of button handling for this press
      }
      
      // Wake from screensaver/facts on any button press
        if ((isScreensaverActive || isBitcoinFactsActive) && !inMenuMode) {
        Serial.println(F("Waking from screensaver..."));
        isScreensaverActive = false;
        isBitcoinFactsActive = false;
        if (isDisplayOff) {
          VextON();
          delay(100);
          display.init();
          display.setFont(ArialMT_Plain_10);
          display.setTextAlignment(TEXT_ALIGN_LEFT);
          
          // Start WiFi reconnection in background (non-blocking). A due poll
          // waits for this connect instead of issuing its own WiFi.begin().
          if (!wifiReady() && !wifiConnecting) {
            Serial.println(F("Starting WiFi reconnection..."));
            lastWifiReconnectAttempt = millis();
            wifiStartConnect();
          }
        }
        // Refresh right away on wake (the screen shows "..." meanwhile) so
        // new sats and jobs appear without waiting for the next poll.
        // Unpaired too: the server must see the pet to accept its code
        if (!syncPending && !syncInFlight && (wifiReady() || wifiConnecting)) {
          lastUpdate = millis();
          syncPending = true;
          syncAttempted = false;
        }
        // Button handling is local, so modem sleep can remain enabled after wake.
        if (wifiReady()) WiFi.setSleep(WIFI_PS_MAX_MODEM);
        isDisplayOff = false;
        setOLEDContrast(NORMAL_BRIGHTNESS);
        if (isPaired) {
          int batteryPct = getBatteryPercentage();
          renderPet(display, ganamosConfig.btcPrice, ganamosConfig.balance, batteryPct);
        } else {
          displayPairingCode();
        }
        Serial.println(F("Wake complete"));
        
        buttonPressed = false;
        consumeButtonUntilRelease = true;
        lastButtonSource = BUTTON_SOURCE_NONE;
        return;
      }
    }
    
    // Home screen with no Wi-Fi: a hold sets up a new network. The line
    // fills while it's held, then the screen says what letting go does, so
    // it's clear it worked before the button comes up. (It still acts on
    // release, so the 10 s factory-reset hold keeps working.)
    if (buttonPressed && currentButtonState && !inMenuMode && isPaired && onboardingStep == 0 &&
        !isDisplayOff && !isScreensaverActive && !isBitcoinFactsActive && !showNewJobNotification &&
        !showMorningSummary && !isLowBatteryWarningActive && WiFi.status() != WL_CONNECTED && wifiLastConnectFailed) {
      unsigned long held = millis() - buttonPressTime;
      if (held >= 250 && held < VERY_LONG_PRESS) {
        homeHoldUi = true;
        if (held < HOLD_PRESS_MIN) {
          drawHoldBar(display, held);
        } else {
          static unsigned long drawnAt = 0;
          if (millis() - drawnAt >= 200) {
            drawnAt = millis();
            drawPortalStatus("Let go to join", "a new Wi-Fi");
          }
        }
      }
    }

    // In the menu a hold counts as soon as the line fills, without waiting
    // for release; the rest of that press is ignored. Elsewhere (home screen)
    // presses are still measured on release, so the 10 s factory-reset hold
    // and the WiFi-setup hold stay reachable.
    bool menuHoldReached = buttonPressed && currentButtonState && inMenuMode &&
                           onboardingStep == 0 &&
                           millis() - buttonPressTime >= HOLD_PRESS_MIN;
    if ((!currentButtonState && buttonPressed) || menuHoldReached) {
      unsigned long pressDuration = menuHoldReached ? HOLD_PRESS_MIN : millis() - buttonPressTime;
      buttonPressed = false;
      if (menuHoldReached) {
        consumeButtonUntilRelease = true;
        holdPressSwallow();     // nested screens ignore this press too
        holdHintsNoteHold();
      }
      ButtonSource triggeredSource = lastButtonSource;
      lastButtonSource = BUTTON_SOURCE_NONE;

      bool isVeryLongPress = pressDuration >= VERY_LONG_PRESS;
      bool isHoldPress = (pressDuration >= HOLD_PRESS_MIN) && !isVeryLongPress;
      bool isShortPress = pressDuration <= SHORT_PRESS_MAX;
      
      if (homeHoldUi) {
        homeHoldUi = false;
        invalidateRender();
      }
      Serial.print(F("Button released - duration: "));
      Serial.print(pressDuration);
      Serial.println(F("ms"));

      if (isVeryLongPress) {
        if (triggeredSource == BUTTON_SOURCE_EXTERNAL) {
          inMenuMode = false;
          if (confirmFactoryReset()) {
            handleFactoryReset();
          }
        }
        return;
      }

// Handle onboarding navigation
      if (onboardingStep > 0) {
        if (isShortPress) advanceOnboarding(true);
        return; // Don't process other button actions during onboarding
      }

      if (inMenuMode) {
        if (isHoldPress) {
          int selectedOption = currentMenuOption;
          if (selectedOption == 3) playMenuSelectToneBlocking();  // Jobs screen blocks
          else playMenuSelectTone();
          inMenuMode = false;
          currentMenuOption = 0;

          if (selectedOption == 0) {
            // Home - refresh main screen
            int batteryPct = getBatteryPercentage();
            renderPet(display, ganamosConfig.btcPrice, ganamosConfig.balance, batteryPct);
          } else if (selectedOption == 1) {
            runGamesMenu(-1);
                  } else if (selectedOption == 2) {
            runShopMenu();
            int batteryPct = getBatteryPercentage();
            renderPet(display, ganamosConfig.btcPrice, ganamosConfig.balance, batteryPct);
          } else if (selectedOption == 3) {
            // Jobs - browse open jobs from user's groups. If the radio is
            // still (re)connecting after wake, wait for it here (user-initiated)
            // instead of failing the fetch.
            if (!wifiReady()) {
              drawPortalStatus("Joining Wi-Fi...", nullptr);
              wifiEnsureConnected(WIFI_CONNECT_TIMEOUT_MS + WIFI_FAST_CONNECT_TIMEOUT_MS);
            }
            handleJobsMenu(display);
            int batteryPct = getBatteryPercentage();
            renderPet(display, ganamosConfig.btcPrice, ganamosConfig.balance, batteryPct);
          }
        } else if (isShortPress) {
          currentMenuOption = (currentMenuOption + 1) % 4;  // 4 menu items: Home, Play, Feed, Jobs
          lastMenuCycle = millis();
          playButtonChirp();
          renderMenu(display, currentMenuOption);
        }
      } else {
        static bool justWokeUp = false;
        if (isScreensaverActive) {
          justWokeUp = true;
          return;
        }

        if (justWokeUp && isShortPress) {
          justWokeUp = false;
          return;
        }
        justWokeUp = false;

        // Unpaired with no Wi-Fi ("No Wi-Fi: hold the button to set it up"):
        // a hold opens Wi-Fi setup, then the pairing screen comes back
        // The same on Wi-Fi that doesn't reach Ganamos ("No internet")
        if (!isPaired && onboardingStep == 0 && isHoldPress && (!wifiReady() || serverReach.unreachable())) {
          Serial.println(F("📶 Hold press, unpaired, no WiFi (or no internet) - entering config portal"));
          playMenuSelectToneBlocking();
          enterWifiConfigPortal();
          if (wifiReady()) lastUpdate = 0;  // check in at once: online with the code
          displayPairingCode();
          return;
        }
        // On the hatching egg (setup under way on the phone): a press shows
        // the QR code again, for a grown-up who backed out and needs to scan
        // it again. The code stays the same; pairing still hatches as normal.
        if (!isPaired && onboardingStep == 0 && (isShortPress || isHoldPress) && pairScan.showEgg(millis())) {
          Serial.println(F("Tap on the egg: showing the pairing code again"));
          pairScan.tapShowCode(millis());
          playButtonChirp();
          displayPairingCode();
          return;
        }
        // Only allow menu/game access if device is paired
        // Fainted: a press shows the fainted screen first (hold there to
        // revive; a tap goes on to the menu). A hold on the fainted alert
        // revives straight away. (A hold with no Wi-Fi still opens Wi-Fi setup.)
        bool onFaintAlert = pressOnFaintAlert;
        pressOnFaintAlert = false;
        if (isPaired && petFainted() &&
            (isShortPress || (isHoldPress && (onFaintAlert || WiFi.status() == WL_CONNECTED)))) {
          bool toMenu = runFaintedScreen(display, onFaintAlert && isHoldPress);
          lastButtonPress = millis();
          consumeButtonUntilRelease = anyButtonDown();
          invalidateRender();
          if (!toMenu) {
            renderPet(display, ganamosConfig.btcPrice, ganamosConfig.balance, getBatteryPercentage());
            return;
          }
          isShortPress = true;   // on to the menu
          isHoldPress = false;
        }
        if (isPaired) {
          if (isShortPress) {
            // Short press → open menu
            inMenuMode = true;
            currentMenuOption = 0;
            lastMenuCycle = millis();
            playButtonChirp();
            renderMenu(display, currentMenuOption);
          } else if (isHoldPress) {
            // Hold press → WiFi setup (only if disconnected)
            if (WiFi.status() != WL_CONNECTED) {
              Serial.println(F("📶 Hold press + no WiFi - entering config portal"));
              playMenuSelectToneBlocking();
              enterWifiConfigPortal();
              int batteryPct = getBatteryPercentage();
              renderPet(display, ganamosConfig.btcPrice, ganamosConfig.balance, batteryPct);
            } else {
              // Connected to WiFi - just open menu like short press
              inMenuMode = true;
              currentMenuOption = 0;
              lastMenuCycle = millis();
              playButtonChirp();
              renderMenu(display, currentMenuOption);
            }
          }
        }
      }
    }
    
    // Auto-exit menu after 10 seconds of inactivity
    if (inMenuMode && !buttonPressed && (millis() - lastMenuCycle > 10000)) {
      inMenuMode = false;
      int batteryPct = getBatteryPercentage();
      renderPet(display, ganamosConfig.btcPrice, ganamosConfig.balance, batteryPct);
    }
    
    // If in menu mode, keep rendering menu
    if (inMenuMode) {
      static unsigned long lastMenuRender = 0;
      // Not while the button is down: a redraw would wipe the hold line
      extern bool shopSparkleOnMenu();
      unsigned long menuEvery = shopSparkleOnMenu() ? 130 : 500;   // the Shop twinkles
      if (!buttonPressed && millis() - lastMenuRender > menuEvery) {
        renderMenu(display, currentMenuOption);
        lastMenuRender = millis();
      }
      if (buttonPressed && !consumeButtonUntilRelease) {
        drawHoldBar(display, millis() - buttonPressTime);
      }
    }
    
    // Firmware updates: download while the pet sleeps, install when idle
    if (isPaired) {
      otaService(isDisplayOff, millis() - lastButtonPress, isQuietHours(), cachedBatteryPct, batteryCharging);
    }
    sleepBatteryCheck(millis());

    // Asleep with the radio still on and nothing using it (e.g. a firmware
    // download just finished): off, so the CPU can light-sleep
    if (isDisplayOff && WiFi.getMode() != WIFI_OFF && !syncPending && !syncInFlight && !wifiConnecting &&
        !otaBusy() && !netWorkerBusy()) {
      wifiRadioOff();
    }

    // When both OLED and radio are off, light-sleep the CPU until the next
    // scheduled job (poll / decay tick / battery sample). Buttons wake via
    // GPIO. RAM is retained. Wokwi cannot validate current draw.
#ifndef WOKWI_SIMULATOR
    // On USB (charging) there's no battery to save: stay awake, so the
    // battery keeps being measured and the charge shows when it's woken.
    if (isDisplayOff && WiFi.getMode() == WIFI_OFF && !soundBusy() && !netWorkerBusy() && !batteryCharging) {
      unsigned long sleepMs = msUntilNextScheduledJob(millis());
      esp_sleep_enable_timer_wakeup((uint64_t)sleepMs * 1000ULL);
      // An intentional sleep can exceed the 15 s task-watchdog timeout:
      // unsubscribe for its duration and re-subscribe on wake.
      feedWatchdog();
      esp_task_wdt_delete(NULL);
      esp_light_sleep_start();
      esp_task_wdt_add(NULL);
      feedWatchdog();
    } else {
      delay(10);
    }
#else
    delay(10);
#endif
  }

  // User-initiated feedback tones play regardless of quiet hours (as before).
  void playButtonChirp() {
    soundPlay(BUTTON_CHIRP, NOTE_COUNT(BUTTON_CHIRP), false);
  }

  void playMenuSelectTone() {
    soundPlay(MENU_SELECT_TONE, NOTE_COUNT(MENU_SELECT_TONE), false);
  }

  // Blocking variant for selections that hand control to a blocking screen
  // (games, jobs, portal) which does not service soundUpdate().
  void playMenuSelectToneBlocking() {
    soundPlayBlocking(MENU_SELECT_TONE, NOTE_COUNT(MENU_SELECT_TONE), false);
  }

  // Check if current time is during quiet hours (local time; the family sets
  // them in the app, default 8pm-8am; see config.cpp).
  // Cheap and non-blocking: no SNTP wait. Returns false until time is valid.
  bool isQuietHours() {
    time_t nowEpoch = time(nullptr);
    if (nowEpoch < 1600000000) return false;  // Clock not yet synced
    struct tm timeinfo;
    localtime_r(&nowEpoch, &timeinfo);
    return isQuietHourNow(timeinfo.tm_hour);
  }

  void playSadSound() {
    soundPlay(SAD_MELODY, NOTE_COUNT(SAD_MELODY));
  }

  void playDeathSound() {
    soundPlay(DEATH_MELODY, NOTE_COUNT(DEATH_MELODY));
  }

  void playLowBatterySound() {
    soundPlay(LOW_BATTERY_MELODY, NOTE_COUNT(LOW_BATTERY_MELODY));
  }

  void playNewJobChirp() {
    // Distinct attention-getting chirp - rising G5, B5, D6
    soundPlay(NEW_JOB_CHIRP, NOTE_COUNT(NEW_JOB_CHIRP));
  }

  void renderFactoryResetPrompt(int selectedOption) {
    display.clear();
    display.setFont(ArialMT_Plain_10);
    display.setTextAlignment(TEXT_ALIGN_CENTER);
    display.drawString(64, 4, "Factory Reset?");
    display.drawString(64, 16, "Erase pairing & data");

    display.setTextAlignment(TEXT_ALIGN_LEFT);
    const char* options[2] = {"No", "Yes"};
    int baseY = 34;
    for (int i = 0; i < 2; i++) {
      String prefix = (i == selectedOption) ? "> " : "  ";
      display.setFont(ArialMT_Plain_10);
      display.drawString(26, baseY + (i * 14), prefix + String(options[i]));
    }
    // The firmware version, tucked away here (the 10 s hold) rather than on a
    // screen kids use
    display.setTextAlignment(TEXT_ALIGN_RIGHT);
    display.drawString(127, 52, "v" FIRMWARE_VERSION);

    display.display();
  }

  bool confirmFactoryReset() {
    int selectedOption = 0; // 0 = No (default), 1 = Yes
    bool confirmButtonPressed = false;
    unsigned long pressStart = 0;
    unsigned long lastInteraction = millis();
    const unsigned long timeoutMs = 15000; // 15 seconds

    renderFactoryResetPrompt(selectedOption);

    while (millis() - lastInteraction < timeoutMs) {
      feedWatchdog();
      soundUpdate();
      bool prgState, externalState;
      readButtons(prgState, externalState);

      if (prgState) {
        return false;
      }

      if (externalState && !confirmButtonPressed) {
        confirmButtonPressed = true;
        pressStart = millis();
      }

      if (!externalState && confirmButtonPressed) {
        unsigned long duration = millis() - pressStart;
        confirmButtonPressed = false;
        lastInteraction = millis();

        bool shortPress = duration <= SHORT_PRESS_MAX;
        bool holdPress = duration >= HOLD_PRESS_MIN;

        if (shortPress) {
          selectedOption = (selectedOption + 1) % 2;
          playButtonChirp();
          renderFactoryResetPrompt(selectedOption);
        } else if (holdPress) {
          if (selectedOption == 1) {
            playMenuSelectToneBlocking();  // Device reboots right after
            return true;
          } else {
            playButtonChirp();
            return false;
          }
        }
      }

      delay(45);
    }

    return false;
  }

  // The server unpaired this pet (a 410, or its id is gone): forget the
  // pairing and everything of the last owner's that could otherwise be sent
  // under whoever pairs it next: coins and unsynced spends, queued scores,
  // shop items and a revive waiting for its answer. Wi-Fi stays (the family
  // may pair it again straight away).
  void forgetPreviousOwner() {
    clearDeviceConfig();
    clearEconomyData();
    shopClearLocal();
    releasedGamesClearLocal();
    pbBestsClearLocal();   // the last owner's bests (pb_cues.h)
    resetBalanceBaseline();
  }

  void handleFactoryReset() {
    display.clear();
    display.setTextAlignment(TEXT_ALIGN_CENTER);
    display.setFont(ArialMT_Plain_10);
    display.drawString(64, 15, "Factory Reset");
    display.drawString(64, 30, "Clearing memory...");
    display.display();
    
    extern void clearEconomyData();
    clearDeviceConfig();
    clearEconomyData(); // Also clear economy/pending spends
    shopClearLocal();
    releasedGamesClearLocal();
    pbBestsClearLocal();   // the last owner's bests (pb_cues.h)
    // And every Wi-Fi network and password it knows: a reset pet may be
    // given away, and it starts setup from the egg again
    knownNetsClear();
    clearWifiFastConnect();
    WiFi.disconnect(true, true);
    
    display.clear();
    display.drawString(64, 20, "Reset complete!");
    display.drawString(64, 35, "Rebooting...");
    display.display();
    delay(2000);
    
    ESP.restart(); // Reboot the device
  }
