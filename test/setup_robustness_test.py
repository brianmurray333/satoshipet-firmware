"""Host checks of the setup robustness logic (0.1.17), with mocked hardware.
Run: python3 test/setup_robustness_test.py (requires clang++ or g++).

- setup_logic.h: pairing code reuse/expiry, the "can't reach Ganamos" counter,
  the setup portal's internet check verdict, power during setup (0.1.19: the
  "Plug me in" screen can't trap a plugged-in pet), the hatching egg only
  while the server says "scanned", and a tap that shows the code again
- config.cpp: the unpaired pairing code survives a reboot, and a new one is
  made after pairing (pairingCodeForget) or a reset (clearDeviceConfig)
- satoshi_pet_heltec.ino: a pet the server unpaired forgets the last owner's
  coins, spends, scores and shop data, but keeps its Wi-Fi
- economy.cpp / shop.cpp: those clear functions wipe what they should
"""
from pathlib import Path
import shutil, subprocess, tempfile

root = Path(__file__).resolve().parents[1] / 'satoshi_pet_heltec'
ino = (root / 'satoshi_pet_heltec.ino').read_text()
config = (root / 'config.cpp').read_text()
economy = (root / 'economy.cpp').read_text()
shop = (root / 'shop.cpp').read_text()


def block(src, marker):
    """The function (or block) starting at marker, through its closing brace."""
    a = src.index(marker)
    i = src.index('{', a)
    depth, j = 1, i + 1
    while depth:
        depth += (src[j] == '{') - (src[j] == '}')
        j += 1
    return src[a:j]


# Text checks: each reset path uses the shared forget function and the notice
paired_reset = block(ino, '        if (consecutiveConfig404s >= CONFIG_404_THRESHOLD) {')
assert 'forgetPreviousOwner();' in paired_reset and 'showUnpairedNotice(display);' in paired_reset
assert 'clearDeviceConfig();' not in paired_reset
unpaired_reset = block(ino, '          if (got404 && hadSavedConfigOnBoot')
assert 'forgetPreviousOwner();' in unpaired_reset and 'showUnpairedNotice(display);' in unpaired_reset
assert 'pairingCodeForget();' in block(config, 'void clearDeviceConfig()')
assert 'pairingCodeForget();' in block(ino, '        } else if (fetchGanamosConfig()) {')
# 0.1.19: "scanned" counts per check-in (no flag that sticks), and a press on
# the egg shows the code again, the same code
assert 'pairingScanned' not in ino and 'pairingScanned' not in config
assert 'pairScan.noteAnswer(body.indexOf("\\"scanned\\":true") >= 0, millis());' in config
egg_tap = block(ino, '        if (!isPaired && onboardingStep == 0 && (isShortPress || isHoldPress) && pairScan.showEgg(millis())) {')
assert 'pairScan.tapShowCode(millis());' in egg_tap and 'displayPairingCode();' in egg_tap
assert 'generatePairingCode' not in egg_tap and 'return;' in egg_tap
assert '} else if (pairScan.showEgg(millis())) {' in block(ino, '  void displayPairingCode() {')
screens = (root / 'setup_screens.cpp').read_text()
egg = block(screens, 'void drawScannedEggScreen(')
assert '"Tap: show code"' in egg and '"Hatching!"' in egg and '"Finish on"' in egg and '"the phone"' in egg
# "Plug me in" can't trap a plugged-in pet: a tap or a steady reading goes on
plug = block(ino, '  void waitForSetupPower() {')
assert '"Tap: set up anyway"' in plug and 'setupPowerTapGoes(' in plug and 'setupPowerAutoGo(' in plug
assert 'setupOnPowerTrend(' in block(ino, '  bool setupKeepAwake() {')

# A hold on "No internet" opens Wi-Fi setup even though Wi-Fi is up
assert 'serverReach.unreachable()' in ino[ino.index('isHoldPress && (!wifiReady()'):][:80]

main = r'''
#include <cassert>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include "setup_logic.h"
typedef std::string String;
#define F(x) x
struct { void println(const char *) {} void println(const String &) {} } Serial;

// ---- Flash: namespace -> key -> value ----
static std::map<std::string, std::map<std::string, std::string>> nvs;
static std::set<std::string> cleared;
struct Preferences {
  std::string ns;
  bool begin(const char *n, bool readOnly) {
    if (readOnly && !nvs.count(n)) return false;
    ns = n;
    nvs[ns];
    return true;
  }
  void end() {}
  bool clear() { nvs[ns].clear(); cleared.insert(ns); return true; }
  String getString(const char *k, const char *def) { auto &m = nvs[ns]; return m.count(k) ? m[k] : String(def); }
  size_t putString(const char *k, const String &v) { nvs[ns][k] = v; return v.size(); }
  uint32_t getUInt(const char *k, uint32_t def) { auto &m = nvs[ns]; return m.count(k) ? (uint32_t)std::stoul(m[k]) : def; }
  size_t putUInt(const char *k, uint32_t v) { nvs[ns][k] = std::to_string(v); return 4; }
};

// ---- config.cpp: the pairing code ----
static uint32_t fakeNow = 1000;  // seconds since boot: no clock yet
static uint32_t time(void *) { return fakeNow; }
static unsigned seed = 1;
static long random(long lo, long hi) { seed = seed * 1103515245u + 12345u; return lo + (seed >> 8) % (hi - lo); }
String pairingCode;
struct { String deviceId; } ganamosConfig;
void pairingCodeTick();
void pairingCodeForget();
static const char PAIR_CODE_NS[] = "pair-code";
''' + block(config, 'static String makePairingCode()') + '\n' \
    + block(config, 'String generatePairingCode()') + '\n' \
    + block(config, 'void pairingCodeTick()') + '\n' \
    + block(config, 'void pairingCodeForget()') + '\n' + r'''

// ---- The reset path (satoshi_pet_heltec.ino) ----
static std::set<std::string> calls;
void clearDeviceConfig() { calls.insert("device"); }
void clearEconomyData() { calls.insert("economy"); }
void shopClearLocal() { calls.insert("shop"); }
void releasedGamesClearLocal() { calls.insert("games"); }
void pbBestsClearLocal() { calls.insert("bests"); }
void resetBalanceBaseline() { calls.insert("baseline"); }
void knownNetsClear() { assert(!"Wi-Fi must be kept"); }
void clearWifiFastConnect() { assert(!"Wi-Fi must be kept"); }
''' + block(ino, '  void forgetPreviousOwner() {') + r'''

// ---- economy.cpp: clearEconomyData ----
namespace econ {
struct Entry { int x; };
struct State { int count; Entry entries[4]; };
static const char *const ECON_NS = "economy";
static const char *const SCORE_NS = "scores";
static Preferences economyPrefs;
static State spendState{3, {}}, scoreState{2, {}};
static int localCoinBalance = 50, persistedCoinBalance = 50;
''' + block(economy, 'void clearEconomyData()') + r'''
}

int main() {
  // setup_logic.h
  const uint32_t T = 1700000000;
  assert(pairCodeReusable(6, 0, 500));             // no clock: reuse
  assert(pairCodeReusable(6, 0, T));               // made before the clock: reuse (then dated)
  assert(pairCodeReusable(6, T, 500));             // clock lost after a reboot: reuse
  assert(pairCodeReusable(6, T, T + 86399));
  assert(!pairCodeReusable(6, T, T + 86400));      // a day old: a new one
  assert(pairCodeReusable(6, T, T - 10));          // clock went back
  assert(!pairCodeReusable(0, 0, 500) && !pairCodeReusable(8, 0, 500));
  assert(pairCodeNeedsStamp(6, 0, T) && !pairCodeNeedsStamp(6, T, T + 5) && !pairCodeNeedsStamp(6, 0, 500));

  ServerReach r;
  r.note(-1, true); r.note(-11, true); assert(!r.unreachable());
  r.note(404, true); assert(r.fails == 0);         // any HTTP answer: reachable
  r.note(-1, true); r.note(0, true); r.note(-4, false); assert(!r.unreachable());  // off Wi-Fi doesn't count
  r.note(-1, true); assert(r.unreachable());
  r.note(-1, true); assert(r.fails == SERVER_UNREACHABLE_AFTER);
  r.note(500, true); assert(!r.unreachable());
  r.note(-1, true); r.note(-1, true); r.note(-1, true); r.reset(); assert(!r.unreachable());

  assert(internetCheckPassed(200, -101, -102) && internetCheckPassed(400, -101, -102) && internetCheckPassed(503, -101, -102));
  assert(internetCheckPassed(-101, -101, -102) && internetCheckPassed(-102, -101, -102));
  assert(!internetCheckPassed(-1, -101, -102) && !internetCheckPassed(-11, -101, -102) && !internetCheckPassed(0, -101, -102));

  assert(setupOnPower(true, 3.6f) && setupOnPower(false, 0.0f) && setupOnPower(false, 4.18f));
  assert(!setupOnPower(false, 3.9f));
  assert(setupNeedsPower(false, 3.6f) && !setupNeedsPower(true, 3.6f) && !setupNeedsPower(false, 3.85f));
  assert(!setupNeedsPower(false, 0.0f));  // USB, no cell

  // 0.1.19: plugged in, but the reading doesn't show it (slow charger)
  assert(setupOnPowerTrend(false, 3.62f, 3.62f, 60000));     // steady over a minute: plugged in
  assert(setupOnPowerTrend(false, 3.63f, 3.61f, 120000));    // rising
  assert(!setupOnPowerTrend(false, 3.58f, 3.62f, 60000));    // falling: on battery
  assert(!setupOnPowerTrend(false, 3.62f, 3.62f, 10000));    // too soon to tell
  assert(!setupOnPowerTrend(false, 3.62f, 3.62f, 30UL * 60000UL));  // too old to tell
  assert(!setupOnPowerTrend(false, 3.62f, 0, 0));            // no earlier sample
  assert(setupOnPowerTrend(true, 3.5f, 3.6f, 60000) && setupOnPowerTrend(false, 4.15f, 4.2f, 60000));

  // The "Plug me in" screen: readings every 2 s
  {
    PowerTrend t; unsigned long now = 0;
    // 3.72 V and steady (a charger that barely moves it): on after 15 s
    for (; now <= 14000; now += 2000) { t.note(3.72f + ((now / 2000) % 2) * 0.005f, now); assert(!setupPowerAutoGo(t.v, t.steadyMs(now))); }
    now = 16000; t.note(3.72f, now); assert(setupPowerAutoGo(t.v, t.steadyMs(now)));
    assert(setupPowerTapGoes(t.v, t.falling(now)));
  }
  {
    PowerTrend t; unsigned long now = 0;
    // 3.60 V and steady: on by itself after a minute; a tap goes on any time
    for (; now < 60000; now += 2000) { t.note(3.60f, now); assert(!setupPowerAutoGo(t.v, t.steadyMs(now))); assert(setupPowerTapGoes(t.v, t.falling(now))); }
    t.note(3.60f, now); assert(setupPowerAutoGo(t.v, t.steadyMs(now)));
  }
  {
    PowerTrend t; unsigned long now = 0;
    // 3.45 V and falling: stays, a tap doesn't go on; steady again, a tap does
    float v = 3.48f;
    for (; now < 30000; now += 2000, v -= 0.006f) t.note(v, now);
    assert(t.falling(now - 2000) && !setupPowerTapGoes(t.v, t.falling(now - 2000)));
    assert(!setupPowerAutoGo(t.v, t.steadyMs(now - 2000)));
    for (int i = 0; i < 20; i++, now += 2000) t.note(v, now);
    assert(!t.falling(now - 2000) && setupPowerTapGoes(t.v, t.falling(now - 2000)));
    // Under 3.5 V it never goes on by itself, however steady
    for (int i = 0; i < 60; i++, now += 2000) t.note(v, now);
    assert(!setupPowerAutoGo(t.v, t.steadyMs(now - 2000)));
  }
  {
    PowerTrend t; unsigned long now = 0;
    // 3.75 V but falling: no auto start until it holds steady 15 s
    float v = 3.78f;
    for (; now < 20000; now += 2000, v -= 0.008f) { t.note(v, now); }
    assert(t.falling(now - 2000) && setupPowerTapGoes(t.v, t.falling(now - 2000)));
    assert(!setupPowerAutoGo(t.v, t.steadyMs(now - 2000)));
  }
  assert(setupPowerAutoGo(3.85f, 0));  // enough: straight on

  // The hatching egg: only while the server says "scanned"; a tap shows the code
  {
    PairScanView v;
    assert(!v.showEgg(0));
    v.noteAnswer(true, 1000); assert(v.showEgg(1000) && v.showEgg(1000 + PAIR_SCAN_FRESH_MS));
    assert(!v.showEgg(1000 + PAIR_SCAN_FRESH_MS + 1));       // no fresh answer: back to the code
    v.noteAnswer(true, 30000); assert(v.showEgg(30000));
    v.noteAnswer(false, 37000); assert(!v.showEgg(37000));   // the server stopped saying so
    v.noteAnswer(true, 44000); assert(v.showEgg(44000));
    // A tap: the code for a minute, even though the server still says scanned
    v.tapShowCode(45000);
    for (unsigned long t = 45000; t < 45000 + PAIR_SHOW_CODE_MS; t += 7000) { v.noteAnswer(true, t); assert(!v.showEgg(t)); }
    v.noteAnswer(true, 45000 + PAIR_SHOW_CODE_MS); assert(v.showEgg(45000 + PAIR_SHOW_CODE_MS));  // still scanned: the egg again
    // The server stops saying scanned while the code shows: stays on the code
    v.tapShowCode(200000); v.noteAnswer(false, 207000);
    assert(!v.showEgg(207000) && !v.showEgg(300000));
  }

  // The pairing code survives a reboot (no clock)
  String first = generatePairingCode();
  assert(first.size() == 6 && pairingCode == first);
  pairingCode = "";
  assert(generatePairingCode() == first);
  // Once the clock is set it's dated, and kept for a day from then
  fakeNow = T;
  pairingCodeTick();
  assert(nvs["pair-code"]["at"] == std::to_string(T));
  fakeNow = T + 3600; pairingCode = "";
  assert(generatePairingCode() == first);
  fakeNow = T + 86400 + 5; pairingCode = "";
  String second = generatePairingCode();
  assert(second != first && nvs["pair-code"]["code"] == second);
  assert(nvs["pair-code"]["at"] == std::to_string(T + 86400 + 5));
  // Paired: the next unpaired code is a new one
  pairingCodeForget();
  fakeNow = 2000; pairingCode = "";
  String third = generatePairingCode();
  assert(third != second && nvs["pair-code"]["at"] == "0");
  // A ticking pet with no clock leaves it undated
  pairingCodeTick();
  assert(nvs["pair-code"]["at"] == "0");
  // Paired (linking for games): a fresh code each time, and the saved one is left alone
  ganamosConfig.deviceId = "dev-1";
  String link1 = generatePairingCode(), link2 = generatePairingCode();
  assert(link1 != link2 && link1 != third && nvs["pair-code"]["code"] == third);
  ganamosConfig.deviceId = "";

  // Unpaired by the server: the last owner's data goes, Wi-Fi stays
  forgetPreviousOwner();
  assert(calls.count("device") && calls.count("economy") && calls.count("shop") && calls.count("baseline"));
  assert(calls.count("games"));   // released games and "New game!" alerts seen (0.1.23)
  assert(calls.count("bests"));   // the last owner's leaderboard standing (0.1.31)

  // clearEconomyData wipes coins, spends and the queued scores
  nvs["economy"]["localCoins"] = "50";
  nvs["scores"]["scoresV3"] = "x";
  econ::clearEconomyData();
  assert(nvs["economy"].empty() && nvs["scores"].empty());
  assert(econ::spendState.count == 0 && econ::scoreState.count == 0 && econ::localCoinBalance == 0);
  puts("setup robustness ok");
}
'''

# shop.cpp: shopClearLocal wipes the sp-shop namespace and the revive id
shop_clear = block(shop, 'void shopClearLocal()')
for needle in ['p.begin("sp-shop", false)', 'p.clear()', 'ownedIds = ""', 'pendingId[0] = 0', 'alertPending = false']:
    assert needle in shop_clear, needle

cxx = shutil.which('clang++') or shutil.which('g++')
with tempfile.TemporaryDirectory() as d:
    t = Path(d) / 't.cpp'
    t.write_text(main)
    exe = Path(d) / 't'
    subprocess.run([cxx, '-std=c++17', '-Wno-unused-function', '-I', str(root), str(t), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
