"""Host checks of the quiet start and "New me!" after an over-the-air update (0.1.18).
Run: python3 test/ota_notice_test.py (requires clang++ or g++).

- ota_notice_logic.h: which starts are quiet, which saved notice is still
  good, and when "New me!" may show (the new-job rules)
- ota_update.cpp / satoshi_pet_heltec.ino / pet_blob.cpp: the notice is saved
  on the first start of a new firmware and cleared once shown; a quiet start
  skips the splash and leaves the screen off; the old at-boot screen is gone
"""
from pathlib import Path
import shutil, subprocess, tempfile

root = Path(__file__).resolve().parents[1] / 'satoshi_pet_heltec'
ino = (root / 'satoshi_pet_heltec.ino').read_text()
ota = (root / 'ota_update.cpp').read_text()
pet = (root / 'pet_blob.cpp').read_text()


def block(src, marker):
    """The function (or block) starting at marker, through its closing brace."""
    a = src.index(marker)
    i = src.index('{', a)
    depth, j = 1, i + 1
    while depth:
        depth += (src[j] == '{') - (src[j] == '}')
        j += 1
    return src[a:j]


# otaBegin: the notice is saved on the first start only, the quiet start
# needs a software restart, and the roll-back rules are untouched
begin = block(ota, 'void otaBegin()')
assert 'if (tries == 1) p.putString("notice", FIRMWARE_VERSION);' in begin
assert 'otaBootIsQuiet(true, tries, esp_reset_reason() == ESP_RST_SW)' in begin
assert 'if (tries > OTA_MAX_TRIES) {' in begin and 'p.putUInt("badCode", FIRMWARE_VERSION_CODE);' in begin
assert 'otaNoticeIsFor(notice.c_str(), FIRMWARE_VERSION)' in begin and 'p.remove("notice")' in begin
assert 'p.remove("notice")' in block(ota, 'void otaUpgradeNoticeShown()')
# A successful sync still proves the firmware the same way
healthy = block(ota, 'void otaMarkHealthy()')
assert 'p.putBool("pending", false);' in healthy and 'p.putUChar("tries", 0);' in healthy

# setup(): a quiet start powers nothing on and skips the splash; any other start plays it
setup = block(ino, '  void setup() {')
assert 'bool quietBoot = otaQuietBoot();' in setup
quiet = setup[setup.index('if (quietBoot) {'):]
quiet_branch = block(quiet, 'if (quietBoot) {')
assert 'playBootSplash' not in quiet_branch and 'VextON' not in quiet_branch
assert 'digitalWrite(Vext, HIGH);' in quiet_branch
assert 'playBootSplash(display);' in quiet[len(quiet_branch):quiet.index('display.setFont(ArialMT_Plain_10);')]
assert 'if (!quietBoot) bootSplashTick(display);' in setup
asleep = block(setup, '    if (quietBoot && isPaired) {')
assert 'isDisplayOff = isScreensaverActive = true;' in asleep and 'syncRequested = true;' in asleep
# Unpaired (setup needs the screen): turned back on
unpaired = setup[setup.index('// ===== UNPAIRED DEVICE'):]
assert 'VextON();' in block(unpaired, '      if (quietBoot) {')
assert 'playUpdatedScreen' not in ino and 'otaJustUpdated' not in ino

# The notice runs in the new-job slot, after jobs and payments, every loop
loop = block(ino, '  void loop() {')
assert loop.index('serviceNewJobQueue();') < loop.index('serviceCreditQueue();') < loop.index('serviceUpgradeNotice(')
svc = block(pet, 'void serviceUpgradeNotice(bool screenBusy)')
assert 'upgradeNoticeMayShow(g)' in svc and 'otaUpgradeNoticeShown();' in svc
assert svc.index('otaUpgradeNoticeShown();') < svc.index('wakeForNotification();')
assert 'newJobIsUpgrade = false;' in block(pet, 'static void showNewJob(')

main = r'''
#include <cassert>
#include <cstdio>
#include "ota_notice_logic.h"

static UpgradeNoticeGate idleHome() {
  UpgradeNoticeGate g;
  g.paired = true; g.setupOrIntro = false; g.inMenu = false; g.otherAlert = false;
  g.screenBusy = false; g.gapOver = true; g.screenAsleep = false; g.quietHours = false; g.clockSet = true;
  return g;
}

int main() {
  // Quiet start: the first start after the pet restarted itself to install
  assert(otaBootIsQuiet(true, 1, true));
  assert(!otaBootIsQuiet(true, 1, false));   // brown-out, crash, watchdog or power-on mid-restart
  assert(!otaBootIsQuiet(true, 2, true));    // a second start before it has proven itself
  assert(!otaBootIsQuiet(false, 0, true));   // an ordinary restart (no update waiting to prove itself)
  assert(!otaBootIsQuiet(false, 1, true));

  // The saved notice: only for the firmware running now
  assert(otaNoticeIsFor("0.1.18", "0.1.18"));
  assert(!otaNoticeIsFor("0.1.18", "0.1.17"));   // rolled back
  assert(!otaNoticeIsFor("", "0.1.18"));
  assert(!otaNoticeIsFor(nullptr, "0.1.18"));

  // When it shows: the plain home screen, day or night
  UpgradeNoticeGate g = idleHome();
  assert(upgradeNoticeMayShow(g));
  g.quietHours = true;
  assert(upgradeNoticeMayShow(g));             // someone is looking: shows (silently)
  // Asleep: it wakes the screen in the day only, and only once the time is known
  g = idleHome(); g.screenAsleep = true;
  assert(upgradeNoticeMayShow(g));
  g.quietHours = true;
  assert(!upgradeNoticeMayShow(g));
  g.quietHours = false; g.clockSet = false;
  assert(!upgradeNoticeMayShow(g));
  // Never over anything else
  g = idleHome(); g.paired = false;       assert(!upgradeNoticeMayShow(g));
  g = idleHome(); g.setupOrIntro = true;  assert(!upgradeNoticeMayShow(g));
  g = idleHome(); g.inMenu = true;        assert(!upgradeNoticeMayShow(g));
  g = idleHome(); g.otherAlert = true;    assert(!upgradeNoticeMayShow(g));
  g = idleHome(); g.screenBusy = true;    assert(!upgradeNoticeMayShow(g));
  g = idleHome(); g.gapOver = false;      assert(!upgradeNoticeMayShow(g));

  // Saved in flash until shown: a restart in between still shows it, once
  struct Flash { const char *notice; } flash = {"0.1.18"};
  int shown = 0;
  for (int start = 0; start < 3; start++) {
    bool pending = otaNoticeIsFor(flash.notice, "0.1.18");
    if (pending && start == 1) { shown++; flash.notice = ""; }   // shown on the second start
  }
  assert(shown == 1);
  puts("ota notice: all checks passed");
  return 0;
}
'''

cxx = shutil.which('clang++') or shutil.which('g++')
with tempfile.TemporaryDirectory() as d:
    t = Path(d) / 't.cpp'
    t.write_text(main)
    exe = Path(d) / 't'
    subprocess.run([cxx, '-std=c++17', '-I', str(root), str(t), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
