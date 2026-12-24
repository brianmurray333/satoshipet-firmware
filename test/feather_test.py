"""Host checks of "Feather in your cap" (0.1.29, feather_logic.h).
Run: python3 test/feather_test.py (requires clang++ or g++).

- The feather's place: tucked into a head item's band on the right (quill
  end 5 rows above its bottom, left edge 3/4 across), else 3 rows into the
  top of the head, 6 px right of its middle; kept in the picture (top row 0,
  right edge). On all 9 pets with every item: test/shop_fit_test.py
- Config "feather" {owned, on}: both needed to draw it; absent keeps ours;
  kept in NVS, forgotten on unpairing
- The Shop's Feather row: listed once owned, a hold switches it, POST
  /api/device/shop/feather {"on"} with the device secret; the pet shows the
  new value at once and goes back when the request fails
- Config "featherAward" {week, sats}: "Top earner!" plays once per week; then
  X-Feather-Seen: <week> on config requests until the notice stops arriving;
  the acked week is kept in NVS so a restart neither replays it nor stops
  the header (as X-Referral-Seen)
- The alert: the new-job slot, the same gate as "New me!" and "Friend
  joined!", after "Friend joined!", before "New in the Shop!" / "New game!"
- The feather is drawn wherever the pet wears its items: home, "New me!",
  the Shop picture, versus, rooms, Sat Fighter (own pet only)
- The Shop list holds every owned item (80), owned ones first
"""
from pathlib import Path
import shutil, subprocess, tempfile

root = Path(__file__).resolve().parents[1] / 'satoshi_pet_heltec'
read = lambda n: (root / n).read_text()
shop, cfg, pet, ino = read('shop.cpp'), read('config.cpp'), read('pet_blob.cpp'), read('satoshi_pet_heltec.ino')
rooms, vs, sf, screens = read('game_rooms.cpp'), read('versus.cpp'), read('sat_fighter.cpp'), read('room_screens.cpp')


def block(src, marker):
    a = src.index(marker)
    i = src.index('{', a)
    depth, j = 1, i + 1
    while depth:
        depth += (src[j] == '{') - (src[j] == '}')
        j += 1
    return src[a:j]


# ---- config: the look, the award, the header, NVS ----
assert '"feather", "featherAward"' in block(cfg, 'static void configFilter(')
apply = block(cfg, 'static bool applyConfigDoc(JsonDocument &doc) {')
assert 'featherLookOnConfig(ganamosConfig.feather, f.is<JsonObjectConst>(), f["owned"] | false, f["on"] | false)' in apply
assert 'saveFeatherLook();' in apply
assert 'featherNoticeFrom(a.is<JsonObjectConst>(), a["week"] | "", a["sats"] | 0L)' in apply
assert 'if (featherOnConfig(featherStateNow(), n)) saveFeatherAck();' in apply
hdr = block(cfg, 'static void configRequestHeaders(')
assert 'if (featherAckHeader(featherStateNow(), featherSeen)) add("X-Feather-Seen", String(featherSeen));' in hdr
assert 'p.getString("featherSeen", "")' in block(cfg, 'static FeatherState &featherStateNow()')
assert 'p.putString("featherSeen", featherState.acked)' in block(cfg, 'static void saveFeatherAck()')
assert 'if (featherOnShown(featherStateNow())) saveFeatherAck();' in block(cfg, 'void featherAlertShown()')
load = block(cfg, 'bool loadDeviceConfig()')
assert 'preferences.getBool("featherOwn", false)' in load and 'preferences.getBool("featherOn", false)' in load
clear = block(cfg, 'void clearDeviceConfig()')
assert 'featherState = FeatherState();' in clear and 'ganamosConfig.feather = FeatherLook();' in clear

# ---- the Shop's Feather row and the toggle ----
assert 'if (ganamosConfig.feather.owned) listIds[listCount++] = FEATHER_ROW_ID;' in block(shop, 'static void buildList()')
assert 'return "Feather";' in block(shop, 'const char *shopItemName(')
assert 'drawFeatherPanel(d, hop);' in block(shop, 'void drawShopItemPanel(')
run = block(shop, 'void runShopItem(')
assert run.index('toggleFeather(d);') < run.index('shopRequest(req, "/api/device/shop", nullptr);')
tog = block(shop, 'static void toggleFeather(')
assert 'featherToggleStart(ganamosConfig.feather, before, want)' in tog
assert 'doc["on"] = want;' in tog and 'shopRequest(req, "/api/device/shop/feather", &body);' in tog
assert 'featherToggleDone(ganamosConfig.feather, ok, before);' in tog and 'saveFeatherLook();' in tog
assert 'req.header("X-Device-Secret", gameSecret());' in block(shop, 'static void shopRequest(')

# ---- drawn everywhere the pet wears things ----
assert 'if (feather < 0 ? shopFeatherOn() : feather > 0) {' in block(shop, 'void drawWornItem(')
assert 'drawWornItem(d, wearing, petX, petY, referrals, feather);' in block(shop, 'void drawPetInBox(')
assert 'if (shopFeatherOn()) {' in block(shop, 'static void drawPetWearing(')
comp = block(shop, 'void shopCompositePetFrame(')
assert comp.index('if (art) {') < comp.index('if (feather) {')   # after the item
assert 'drawWornItem(display, ganamosConfig.wearing, spriteX, spriteY);' in pet   # home: feather -1 = the kid's
assert 'shopFeatherOn());' in block(rooms, 'static void buildYou(')
assert 'order[i].isYou && shopFeatherOn()' in vs
assert "makePic(mine, ganamosConfig.wearing.c_str(), pics[0], shopFeatherOn()) && makePic(theirs, \"\", pics[1], false)" in sf
assert 'shopCompositePetFrame(kind, wearing, state, i, full, FULL_W, FULL_H, referrals, feather);' in screens

# ---- the alert ----
svc = block(pet, 'void serviceFeatherNotice(bool screenBusy)')
assert 'upgradeNoticeMayShow(g)' in svc and 'referralAlertWaiting(r)' in svc and 'upgradeWaiting' in svc
assert svc.index('featherAlertShown();') < svc.index('newJobIsFeather = true;')
assert 'newJobDuration = FEATHER_ALERT_MS;' in svc and 'wakeForNotification();' in svc
render = block(pet, 'static void renderFeatherNotice(SSD1306Wire &display) {')
assert 'esp_task_wdt_reset();' in render
assert 'drawPetInBox(display, -2, ANIM_DEFAULT, frame, ganamosConfig.wearing, lift, cx, cy, -1, 0);' in render
for words in ['"Top"', '"earner!"', '"Top earner!"', '"A feather"', '"in your cap!"']:
    assert words in render, words
assert 'ArialMT_Plain_10' in render and 'PET_CONNECTED_TUNE' in render
assert 'renderFeatherNotice(display);' in block(pet, 'void renderNewJobNotification(')
assert 'newJobIsFeather' in block(pet, 'bool upgradeNoticeOnScreen()')
assert 'featherAlertWaiting(fn)' in block(pet, 'bool shopAlertAllowed()')
assert 'featherAlertWaiting(waitingFeather)' in block(pet, 'bool newGameAlertAllowed(')
loop = block(ino, 'void loop()')
assert loop.index('serviceReferralNotice(') < loop.index('serviceFeatherNotice(') < loop.index('shopAlertPending()')

# ---- the list: every owned item, owned ones first ----
assert 'static const int SHOP_MAX_ITEMS = 80;' in shop
parse = block(shop, 'static bool parseShopState(')
assert parse.index('doc["owned"]') < parse.index('for (JsonObjectConst it : items) {\n    const char *id = it["id"]')
assert 'if (shopCount >= SHOP_MAX_ITEMS' in parse
assert 'req.maxResponse = SHOP_RESPONSE_MAX;' in shop and 'SHOP_RESPONSE_MAX = 8192' in shop

stub_arduino = r'''
#pragma once
#include <cstdint>
#include <cstring>
#define PROGMEM
#define pgm_read_byte(p) (*(const uint8_t *)(p))
'''

main = r'''
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include "feather_logic.h"

int main() {
  // ---- placement ----
  int fx, fy;
  // a head item at (40, 2), 31x23: quill end at 2 + 23 - 5 = 20, left at 40 + 23 - 1
  featherPlace(true, 40, 2, 31, 23, 0, 0, 0, 0, 127, fx, fy);
  assert(fx == 62 && fy + FEATHER_H - 1 == 20);
  // no head item: quill end 3 rows into the head, 6 px right of the middle
  featherPlace(false, 0, 0, 0, 0, 54, 13, 9, 30, 127, fx, fy);
  assert(fx == 90 && fy + FEATHER_H - 1 == 13 + 9 + 3);
  // kept in the picture: never above row 0, never past the right edge
  featherPlace(true, 110, -5, 30, 12, 0, 0, 0, 0, 127, fx, fy);
  assert(fy == 0 && fx + FEATHER_W - 1 == 127);
  featherPlace(false, 0, 0, 0, 0, 40, 0, 2, 30, 63, fx, fy);
  assert(fy == 0 && fx + FEATHER_W - 1 <= 63);
  // the art: 9x16, every lit pixel inside the mask
  for (int i = 0; i < FEATHER_H * 2; i++) assert((FEATHER_ON[i] & ~FEATHER_MASK[i]) == 0);
  assert(FEATHER_ON[FEATHER_H * 2 - 2] != 0 && FEATHER_ON[0] != 0);   // quill end on the bottom row, tip on the top

  // ---- the look ----
  FeatherLook f;
  assert(!featherShown(f));
  assert(!featherLookOnConfig(f, false, true, true) && !f.owned);   // absent: keep ours
  assert(featherLookOnConfig(f, true, true, false) && !featherShown(f));   // owned, off
  assert(!featherLookOnConfig(f, true, true, false));                     // no change
  assert(featherLookOnConfig(f, true, true, true) && featherShown(f));
  assert(featherLookOnConfig(f, true, false, true) && !featherShown(f));  // on but not owned: not drawn

  // ---- the toggle: optimistic, back on failure ----
  FeatherLook t;
  bool before, want;
  assert(!featherToggleStart(t, before, want));          // not owned: nothing to switch
  t.owned = true;
  assert(featherToggleStart(t, before, want) && want && t.on && !before);
  featherToggleDone(t, false, before);
  assert(!t.on);                                          // failed: back off
  assert(featherToggleStart(t, before, want) && want);
  featherToggleDone(t, true, before);
  assert(t.on && featherShown(t));
  assert(featherToggleStart(t, before, want) && !want && !t.on);
  featherToggleDone(t, true, before);
  assert(!t.on);

  // ---- the award notice ----
  assert(featherWeekValid("2026-12-21"));
  for (const char *bad : {"", "2026-12-2", "2026-12-210", "2026/12/21", "2026-1a-21", "2026-12-21\r", (const char *)nullptr})
    assert(!featherWeekValid(bad));
  assert(!featherNoticeFrom(false, "2026-12-21", 5).present);
  assert(!featherNoticeFrom(true, "", 5).present);
  assert(!featherNoticeFrom(true, "x\r\nX-Evil: 1", 5).present);   // never goes into a header
  FeatherNotice n = featherNoticeFrom(true, "2026-12-21", 33000);
  assert(n.present && !strcmp(n.week, "2026-12-21") && n.sats == 33000);
  assert(featherNoticeFrom(true, "2026-12-21", -4).sats == 0);

  FeatherState s;
  char hdr[FEATHER_WEEK_LEN + 1];
  assert(!featherAckHeader(s, hdr));
  assert(!featherOnConfig(s, n) && s.alertWaiting);        // waits to play
  assert(!featherAckHeader(s, hdr));                       // not seen yet: no header
  assert(!featherOnConfig(s, n) && s.alertWaiting);        // the same notice again: still one alert
  assert(featherOnShown(s) && !s.alertWaiting);            // shown (or skipped): acked, save
  assert(featherAckHeader(s, hdr) && !strcmp(hdr, "2026-12-21"));
  assert(!featherOnShown(s));                              // once
  assert(!featherOnConfig(s, n) && !s.alertWaiting);       // the server hasn't caught up: no replay
  assert(featherAckHeader(s, hdr));                        // keep saying so
  // A restart: the acked week comes back from flash
  FeatherState r;
  strcpy(r.acked, s.acked);
  assert(!featherOnConfig(r, n) && !r.alertWaiting && featherAckHeader(r, hdr));
  // The server took it: the notice stops, so does the header (save)
  assert(featherOnConfig(s, FeatherNotice()) && !featherAckHeader(s, hdr) && !s.alertWaiting);
  assert(!featherOnConfig(s, FeatherNotice()));
  // Next week's award plays again
  FeatherNotice n2 = featherNoticeFrom(true, "2026-12-28", 21000);
  assert(!featherOnConfig(s, n2) && s.alertWaiting);
  assert(featherOnShown(s) && !strcmp(s.acked, "2026-12-28"));
  // A new week arriving while the old one is still acked: plays (the newest wins)
  FeatherState q;
  strcpy(q.acked, "2026-12-21");
  assert(!featherOnConfig(q, n2) && q.alertWaiting && !strcmp(q.waiting.week, "2026-12-28"));
  // The notice vanishing before it played: nothing waits any more
  FeatherState v;
  featherOnConfig(v, n);
  assert(!featherOnConfig(v, FeatherNotice()) && !v.alertWaiting);
  assert(!featherOnShown(v));

  // ---- the timeline ----
  assert(FEATHER_WORDS_AT < FEATHER_FALL_AT && FEATHER_FALL_AT < FEATHER_LAND_AT &&
         FEATHER_LAND_AT < FEATHER_TEXT2_AT && FEATHER_TEXT2_AT < FEATHER_ALERT_MS && FEATHER_ALERT_MS == 8000);
  puts("feather ok");
}
'''

cxx = shutil.which('clang++') or shutil.which('g++')
with tempfile.TemporaryDirectory() as d:
    stub = Path(d) / 'stub'
    stub.mkdir()
    (stub / 'Arduino.h').write_text(stub_arduino)
    t = Path(d) / 't.cpp'
    t.write_text(main)
    exe = Path(d) / 't'
    subprocess.run([cxx, '-std=c++17', '-Wall', '-I', str(stub), '-I', str(root), str(t), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print('feather_test: all passed')
