#ifndef SETUP_LOGIC_H
#define SETUP_LOGIC_H

// Small setup decisions, kept free of hardware calls so they build on a
// computer for tests (test/setup_robustness_test.py).

#include <stdint.h>

// ---- The pairing code of an unpaired pet ----
// Kept in flash so a reboot or brown-out on the pairing screen doesn't change
// the code a grown-up is typing in. Reused for up to a day; with no clock (no
// time from the network yet) it's simply reused: it's random either way. A new
// one is made only once the pet has paired (the server has used the old one)
// or after a factory reset.
static const uint32_t PAIR_CODE_MAX_AGE_S = 24UL * 60UL * 60UL;
static const uint32_t CLOCK_VALID_AFTER = 1600000000UL;  // before this, time() is just seconds since boot
static const unsigned PAIR_CODE_LEN = 6;

// madeAt: when the saved code was made (0: before the pet knew the time);
// now: time(nullptr)
inline bool pairCodeReusable(unsigned codeLen, uint32_t madeAt, uint32_t now) {
  if (codeLen != PAIR_CODE_LEN) return false;  // none saved (or not one of ours)
  if (now < CLOCK_VALID_AFTER || madeAt < CLOCK_VALID_AFTER) return true;  // can't tell its age
  if (now < madeAt) return true;  // the clock went back: can't tell either
  return now - madeAt < PAIR_CODE_MAX_AGE_S;
}

// A saved code made before the pet knew the time gets its time once it does,
// so the day counts from then
inline bool pairCodeNeedsStamp(unsigned codeLen, uint32_t madeAt, uint32_t now) {
  return codeLen == PAIR_CODE_LEN && madeAt < CLOCK_VALID_AFTER && now >= CLOCK_VALID_AFTER;
}

// ---- Unpaired, on Wi-Fi, but Ganamos can't be reached ----
// A guest or filtered network (or one that wants a sign-in page) lets the pet
// join but not reach the server: the pairing code could never work. After a
// few check-ins in a row with no answer at all, the pairing screen says so and
// a hold opens Wi-Fi setup even though the pet is on Wi-Fi. Any HTTP answer
// (even an error) means the server is reachable.
static const int SERVER_UNREACHABLE_AFTER = 3;

struct ServerReach {
  int fails = 0;
  // httpCode: the check-in's result (>0 an HTTP status, <=0 no answer);
  // wifiUp: the pet was on Wi-Fi when it tried (otherwise it's a Wi-Fi
  // problem, shown as such, and doesn't count)
  void note(int httpCode, bool wifiUp) {
    if (httpCode > 0) fails = 0;
    else if (wifiUp && fails < SERVER_UNREACHABLE_AFTER) fails++;
  }
  void reset() { fails = 0; }
  bool unreachable() const { return fails >= SERVER_UNREACHABLE_AFTER; }
};

// The setup portal's internet check after joining a network: an HTTP answer of
// any kind means the internet works. No answer (DNS taken over by a sign-in
// page, a filtered connection, a TLS failure) means it doesn't. noAnswerCodes
// that are the pet's own (too little memory, a big answer) aren't the
// network's fault, so they pass.
inline bool internetCheckPassed(int code, int lowMemoryCode, int tooBigCode) {
  return code > 0 || code == lowMemoryCode || code == tooBigCode;
}

// ---- Power during setup ----
// On USB (charging, or no cell at all) the setup screens and the setup portal
// stay up: setup usually happens plugged in, and going dark mid-setup looks
// broken. The charger is worked out from the voltage (see getBatteryVoltage):
// a reading under 3 V means USB is running the board, and one near the top
// means plugged in (or freshly charged: a few minutes more awake is fine).
static const float SETUP_USB_FULL_V = 4.12f;
inline bool setupOnPower(bool charging, float volts) {
  return charging || volts < 3.0f || volts >= SETUP_USB_FULL_V;
}

// Hatch me starts the setup network at full speed with the radio on, which
// can pull a weak cell under the board's brown-out level: below this, on
// battery, the pet asks to be plugged in first
static const float SETUP_MIN_BATTERY_V = 3.80f;
inline bool setupNeedsPower(bool charging, float volts) {
  return !setupOnPower(charging, volts) && volts < SETUP_MIN_BATTERY_V;
}

// "Plugged in?" from the voltage alone can miss a charger: a slow cable, or a
// charger that holds the reading nearly still, never shows the rise. So a
// reading that hasn't fallen over the last minute counts as plugged in too
// (prev: the battery sample before the latest, gapMs apart: at least about
// a minute, and not so old it says nothing). On battery the cell sags only
// slowly, so this can keep a pet on battery awake too; the empty-battery
// sleep still catches that.
static const float SETUP_FALL_V = 0.02f;  // a drop this big is a real fall, not noise
inline bool setupOnPowerTrend(bool charging, float volts, float prevVolts, unsigned long gapMs) {
  if (setupOnPower(charging, volts)) return true;
  bool minuteOld = gapMs >= 45000UL && gapMs <= 15UL * 60000UL;
  return minuteOld && prevVolts > 0 && volts - prevVolts > -SETUP_FALL_V;
}

// The "Plug me in / to set up" screen before the setup network. Readings
// every couple of seconds; it goes on by itself once the cell reads enough,
// or reads fairly well and holds steady (a charger that barely lifts it), and
// a tap goes on anyway unless the cell is really low and falling. A weak cell
// that browns out on Wi-Fi is still caught at boot (waitForPowerAtBoot).
static const float SETUP_STEADY_V = 3.70f;     // with 15 s steady: go on
static const float SETUP_TOO_LOW_V = 3.50f;    // under this and falling: stay
static const unsigned long SETUP_STEADY_SHORT_MS = 15000;
static const unsigned long SETUP_STEADY_LONG_MS = 60000;
static const unsigned long SETUP_FALLING_MS = 15000;  // a fall counts this long

struct PowerTrend {
  float v = 0, peak = 0;  // smoothed reading, and its highest since it last fell
  unsigned long steadySince = 0, fellAt = 0;
  bool any = false, fell = false;
  void note(float raw, unsigned long now) {
    if (!any) {
      any = true;
      v = peak = raw;
      steadySince = now;
      return;
    }
    v = 0.6f * v + 0.4f * raw;
    if (v > peak) peak = v;  // rising is fine
    if (peak - v >= SETUP_FALL_V) {
      fell = true;
      fellAt = steadySince = now;
      peak = v;
    }
  }
  unsigned long steadyMs(unsigned long now) const { return any ? now - steadySince : 0; }
  bool falling(unsigned long now) const { return fell && now - fellAt < SETUP_FALLING_MS; }
};

inline bool setupPowerAutoGo(float volts, unsigned long steadyMs) {
  return volts >= SETUP_MIN_BATTERY_V || (volts >= SETUP_STEADY_V && steadyMs >= SETUP_STEADY_SHORT_MS) ||
         (volts >= SETUP_TOO_LOW_V && steadyMs >= SETUP_STEADY_LONG_MS);
}
inline bool setupPowerTapGoes(float volts, bool falling) { return !(volts < SETUP_TOO_LOW_V && falling); }

// ---- The pairing screen after the QR link was opened ----
// The server's check-in answer says "scanned" while the grown-up is setting
// the pet up on the phone; the pet shows the hatching egg then. Each answer
// counts only briefly (check-ins are every 7 s), so the code comes back soon
// after the server stops saying so. A tap on the egg shows the code again,
// for at least a minute, even if the server still says "scanned" (the
// grown-up backed out and needs to scan again).
static const unsigned long PAIR_SCAN_FRESH_MS = 20000;     // about three check-ins
static const unsigned long PAIR_SHOW_CODE_MS = 60000;

struct PairScanView {
  bool scanned = false;
  unsigned long seenAt = 0, codeAt = 0;
  bool codeAsked = false;
  // Each check-in the server answered (the 404 of an unpaired pet)
  void noteAnswer(bool saysScanned, unsigned long now) {
    scanned = saysScanned;
    seenAt = now;
  }
  void tapShowCode(unsigned long now) {
    codeAsked = true;
    codeAt = now;
  }
  bool showEgg(unsigned long now) {
    if (!scanned || now - seenAt > PAIR_SCAN_FRESH_MS) return false;
    if (codeAsked && now - codeAt < PAIR_SHOW_CODE_MS) return false;
    codeAsked = false;
    return true;
  }
};

#endif
