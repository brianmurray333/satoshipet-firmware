"""Host checks of referrals: the Ambassador rosette and "Friend joined!" (0.1.28).
Run: python3 test/referral_test.py (requires clang++ or g++).

- referral_logic.h: the rosette's number ("99+" over 99), centred in its
  11x5 window with 1 px gaps; the notice read from config, the alert waiting,
  and X-Referral-Seen sent from the moment it plays until the server stops
  sending the notice
- the rosette's art: its window is blank and covered (lit digits show on
  it), and the doubled number fits inside the Shop picture's inner ring
- config.cpp / pet_blob.cpp / shop.cpp: the fields read, the header sent,
  referral credits left to the referral alert, the alert in the new-job slot
  by the "New me!" rules, the rosette never for sale but listed once owned
"""
from pathlib import Path
import shutil, subprocess, tempfile

root = Path(__file__).resolve().parents[1] / 'satoshi_pet_heltec'
cfg = (root / 'config.cpp').read_text()
pet = (root / 'pet_blob.cpp').read_text()
shop = (root / 'shop.cpp').read_text()
ino = (root / 'satoshi_pet_heltec.ino').read_text()
rooms = (root / 'game_rooms.cpp').read_text()


def block(src, marker):
    """The function (or block) starting at marker, through its closing brace."""
    a = src.index(marker)
    i = src.index('{', a)
    depth, j = 1, i + 1
    while depth:
        depth += (src[j] == '{') - (src[j] == '}')
        j += 1
    return src[a:j]


# Config: both fields pass the filter; the count is kept; the ack header
assert '"referralCount", "referral"' in block(cfg, 'static void configFilter(')
apply = block(cfg, 'static bool applyConfigDoc(JsonDocument &doc) {')
assert 'saveReferralCount(n);' in apply and 'referralOnConfig(referralStateNow(), n)' in apply
assert 'referralNoticeFrom(r.is<JsonObjectConst>(), r["amount"] | 0L, r["new"] | 1L, r["count"] | 0L)' in apply
headers = block(cfg, 'static void configRequestHeaders(')
assert 'add("X-Referral-Seen", String(referralSeen));' in headers
assert 'referralCount = preferences.getInt("refCount", 0);' in block(cfg, 'bool loadDeviceConfig()')
assert 'referralState = ReferralState();' in block(cfg, 'void clearDeviceConfig()')
# Referral payments in "credits" aren't celebrated twice
credits = apply[apply.index('for (JsonObjectConst c : config["credits"]'):]
assert credits.index('if (creditIsReferral(kind.c_str())) continue;') < credits.index('queueCreditCelebration(')

# The alert: the new-job slot, the "New me!" rules, seen once it starts,
# after "New me!" and before the shop and new-game alerts
svc = block(pet, 'void serviceReferralNotice(bool screenBusy)')
assert 'upgradeNoticeMayShow(g)' in svc and 'upgradeWaiting' in svc
assert svc.index('referralAlertShown();') < svc.index('wakeForNotification();')
assert 'newJobIsReferral = true;' in svc and 'newJobDuration = REFERRAL_NOTICE_MS;' in svc
assert 'newJobIsReferral = false;' in block(pet, 'static void showNewJob(')
assert 'renderReferralNotice(display);' in block(pet, 'void renderNewJobNotification(')
assert 'referralAlertWaiting(r)' in block(pet, 'bool shopAlertAllowed()')
assert 'referralAlertWaiting(waitingReferral)' in block(pet, 'bool newGameAlertAllowed(')
loop = block(ino, '  void loop() {')
assert loop.index('serviceUpgradeNotice(') < loop.index('serviceReferralNotice(') < loop.index('shopAlertPending()')
render = block(pet, 'static void renderReferralNotice(SSD1306Wire &display) {')
assert 'esp_task_wdt_reset();' in render
assert 'drawPetInBox(display, -2 + wiggle, ANIM_DEFAULT, frame, SHOP_AMBASSADOR_ID, 0, cx, cy, count);' in render

# The shop: never sold, listed to wear once owned, the number wherever it's worn
assert 'if (isAmbassador(id)) continue;' in block(shop, 'static bool parseShopState(')
assert 'if (isAmbassador(e.id)) return;' in block(shop, 'static void buy(')
assert 'isAmbassador(id) && ganamosConfig.referralCount > 0' in block(shop, 'static bool isOwned(')
assert 'STARTERS[] = {"party", "bowtie", "shades", "wizard", "crown"}' in shop
assert 'ambDrawCount(referrals' in block(shop, 'static void drawArt(')
assert 'ambDrawCount(referrals' in block(shop, 'void shopCompositePetFrame(')
assert 'ambDrawLabel(label' in block(shop, 'void drawShopItemPanel(')
assert 'pl.referrals = p["referralCount"].is<int>()' in rooms
assert 'roomPetBuild(p, petKindNow(), ganamosConfig.wearing.c_str(), k, state, frames, ganamosConfig.referralCount);' in rooms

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
#include <cmath>
#include <string>
#include <set>
#include <utility>
#include "referral_logic.h"
#include "shop_items.h"
#include "shop_icons.h"

// The label drawn at (0, 0) as text rows
static std::set<std::pair<int, int>> lit(int n, int wx = 0, int wy = 0) {
  std::set<std::pair<int, int>> s;
  ambDrawCount(n, wx, wy, [&](int x, int y) { s.insert({x, y}); });
  return s;
}

static int bit(const uint8_t *bits, int w, int x, int y) {
  return (bits[y * ((w + 7) >> 3) + (x >> 3)] >> (x & 7)) & 1;
}

int main() {
  char l[4];
  // Labels: 1, 9, 10, 99, then "99+"
  ambCountLabel(1, l);   assert(!strcmp(l, "1"));
  ambCountLabel(9, l);   assert(!strcmp(l, "9"));
  ambCountLabel(10, l);  assert(!strcmp(l, "10"));
  ambCountLabel(99, l);  assert(!strcmp(l, "99"));
  ambCountLabel(100, l); assert(!strcmp(l, "99+"));
  ambCountLabel(12345, l); assert(!strcmp(l, "99+"));
  ambCountLabel(0, l);   assert(!strcmp(l, "0"));
  ambCountLabel(-3, l);  assert(!strcmp(l, "0"));
  // Widths: 3 per glyph, 1 between; centred in the 11 px window
  assert(ambLabelWidth("1") == 3 && ambLabelWidth("10") == 7 && ambLabelWidth("99+") == 11);
  assert(ambLabelOffset("1") == 4 && ambLabelOffset("10") == 2 && ambLabelOffset("99+") == 0);
  for (int n : {1, 9, 10, 23, 99, 100, 5000}) {
    auto s = lit(n);
    int minx = 99, maxx = -1, miny = 99, maxy = -1;
    for (auto &p : s) {
      minx = std::min(minx, p.first); maxx = std::max(maxx, p.first);
      miny = std::min(miny, p.second); maxy = std::max(maxy, p.second);
    }
    // Inside the window, and as far from its left edge as from its right
    // (to a pixel: the extra one goes on the left)
    assert(minx >= 0 && maxx <= AMB_WIN_W - 1 && miny >= 0 && maxy <= AMB_WIN_H - 1);
    ambCountLabel(n, l);
    int x0 = ambLabelOffset(l), x1 = x0 + ambLabelWidth(l) - 1;
    assert(x0 - 0 >= (AMB_WIN_W - 1) - x1 && x0 - 0 - ((AMB_WIN_W - 1) - x1) <= 1);
  }
  // The pixels themselves: "1" is the font's 1, at columns 4-6
  {
    auto s = lit(1);
    std::set<std::pair<int, int>> want = {{5, 0}, {4, 1}, {5, 1}, {5, 2}, {5, 3}, {4, 4}, {5, 4}, {6, 4}};
    assert(s == want);
  }
  // 1 px gaps: "10" leaves column 5 dark; "99+" has dark columns 3 and 7
  {
    auto s = lit(10);
    for (int y = 0; y < 5; y++) assert(!s.count({4 + 1, y}));
    auto t = lit(100);
    for (int y = 0; y < 5; y++) assert(!t.count({3, y}) && !t.count({7, y}));
    assert(t.count({9, 2}) && t.count({8, 2}) && t.count({10, 2}) && t.count({9, 1}) && t.count({9, 3}));  // the +
  }
  // Doubled (the Shop picture): each pixel 2x2
  {
    std::set<std::pair<int, int>> s;
    ambDrawLabel("1", 0, 0, 2, [&](int x, int y) { s.insert({x, y}); });
    assert(s.size() == 8 * 4 && s.count({2, 0}) && s.count({3, 1}) && !s.count({0, 0}));
  }

  // The worn rosette: the window is covered (mask) and dark (no outline
  // pixels), so every number shows; and the art is the 23x27 design
  const ShopItemArt *amb = nullptr;
  for (const ShopItemArt &a : SHOP_ITEM_ART) if (!strcmp(a.id, SHOP_AMBASSADOR_ID)) amb = &a;
  assert(amb && amb->w == 23 && amb->h == 27);
  for (int y = 0; y < AMB_WIN_H; y++)
    for (int x = 0; x < AMB_WIN_W; x++) {
      assert(bit(amb->mask, amb->w, AMB_WIN_X + x, AMB_WIN_Y + y));
      assert(!bit(amb->on, amb->w, AMB_WIN_X + x, AMB_WIN_Y + y));
    }
  // ... with a dark pixel all round it, inside the ring (the corners may touch it)
  for (int x = 0; x < AMB_WIN_W; x++)
    assert(!bit(amb->on, amb->w, AMB_WIN_X + x, AMB_WIN_Y - 1) && !bit(amb->on, amb->w, AMB_WIN_X + x, AMB_WIN_Y + AMB_WIN_H));
  for (int y = 1; y < AMB_WIN_H - 1; y++)   // (the ring meets its sides at the top and bottom rows)
    assert(!bit(amb->on, amb->w, AMB_WIN_X - 1, AMB_WIN_Y + y) && !bit(amb->on, amb->w, AMB_WIN_X + AMB_WIN_W, AMB_WIN_Y + y));
  // The Shop picture: "99+" doubled (22x10, from x 24 - 11, y 15) on dark pixels
  const unsigned char *icon = nullptr;
  for (const ShopIcon &i : SHOP_ICONS) if (!strcmp(i.id, SHOP_AMBASSADOR_ID)) icon = i.bits;
  assert(icon);
  for (int y = 15; y < 25; y++)
    for (int x = 24 - 11; x < 24 + 11; x++) assert(!bit(icon, 48, x, y));

  // The notice from config
  ReferralNotice none = referralNoticeFrom(false, 10000, 1, 3);
  assert(!none.present);
  assert(!referralNoticeFrom(true, 10000, 1, 0).present);    // no count: nothing to acknowledge
  ReferralNotice n = referralNoticeFrom(true, 10000, 1, 3);
  assert(n.present && n.amount == 10000 && n.fresh == 1 && n.count == 3);
  ReferralNotice odd = referralNoticeFrom(true, -5, 0, 7);
  assert(odd.present && odd.amount == 0 && odd.fresh == 1);

  // The alert and its acknowledgement
  ReferralState s;
  char h[24];
  assert(!referralAckHeader(s, h));                           // nothing to say yet
  assert(!referralOnConfig(s, none) && !s.alertWaiting);
  assert(!referralOnConfig(s, n) && s.alertWaiting);         // waits to play
  assert(!referralAckHeader(s, h));                           // not seen yet: no header
  assert(!referralOnConfig(s, n) && s.alertWaiting);         // the same again: still one alert
  assert(referralOnShown(s) && !s.alertWaiting && s.acked == 3);   // played (or skipped): seen
  assert(referralAckHeader(s, h) && !strcmp(h, "3"));
  assert(!referralOnShown(s));                                // once
  // A response sent before the header went out still has the notice: no replay
  assert(!referralOnConfig(s, n) && !s.alertWaiting && referralAckHeader(s, h));
  // The server took it: the notice stops, and so does the header
  assert(referralOnConfig(s, none) && s.acked == 0 && !referralAckHeader(s, h));
  assert(!referralOnConfig(s, none));                          // nothing to save twice
  // Two more friends: one alert for both, their total
  ReferralNotice two = referralNoticeFrom(true, 20000, 2, 5);
  referralOnConfig(s, two);
  assert(s.alertWaiting && s.waiting.fresh == 2 && s.waiting.amount == 20000);
  // Another arrives before it plays: the newest notice covers them all
  ReferralNotice three = referralNoticeFrom(true, 30000, 3, 6);
  referralOnConfig(s, three);
  assert(s.alertWaiting && s.waiting.count == 6 && s.waiting.fresh == 3);
  referralOnShown(s);
  assert(referralAckHeader(s, h) && !strcmp(h, "6"));
  // While the server hasn't caught up, a newer reward still alerts
  ReferralNotice four = referralNoticeFrom(true, 40000, 4, 7);
  referralOnConfig(s, four);
  assert(s.alertWaiting && referralAckHeader(s, h) && !strcmp(h, "6"));
  referralOnShown(s);
  assert(!strcmp((referralAckHeader(s, h), h), "7"));
  // Gone before it played (seen elsewhere): no alert, no header
  ReferralState g;
  referralOnConfig(g, n);
  referralOnConfig(g, none);
  assert(!g.alertWaiting && !referralAckHeader(g, h) && !referralOnShown(g));

  // The words, and the rosette's number before and after it ticks up
  char who[16];
  referralWho(1, who); assert(!strcmp(who, "Friend"));
  referralWho(2, who); assert(!strcmp(who, "2 friends"));
  referralWho(150, who); assert(!strcmp(who, "99 friends"));
  assert(referralCountBefore(3, 1) == 2 && referralCountAfter(3, 1) == 3);
  assert(referralCountBefore(0, 2) == 0 && referralCountAfter(0, 2) == 2);   // an older server without referralCount
  // Credits of kind "referral" are the alert's, not "sats earned"
  assert(creditIsReferral("referral") && !creditIsReferral("fix") && !creditIsReferral("other") && !creditIsReferral(nullptr));
  puts("referrals ok");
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
    subprocess.run([cxx, '-std=c++17', '-w', '-I', str(stub), '-I', str(root), str(t), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
