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

#endif
