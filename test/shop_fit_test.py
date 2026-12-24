"""Host checks of the Shop's hats and list order (0.1.19).
Run: python3 test/shop_fit_test.py (requires clang++ or g++).

- No hat or accessory is drawn above the top of the screen on any pet: the
  pet stands a little lower (blank rows and at most 2 px of feet), and what's
  still too tall sits lower on the head (the party hat's pom-pom was cut off)
- A long neck item (0.1.28, the Ambassador rosette: liftsPet) never runs off
  the bottom: the pet sits higher instead, never so high that an ear tip
  leaves the top (other items never lift it). Checked
  on the home screen (both breaths), the "New me!" / "Friend joined!" box,
  the Shop's picture of the pet and the versus / room pictures
- The Shop lists foods cheapest first, then accessories cheapest first; items
  at the same price keep their order
- A worn item says a hold takes it off
- A job card shows the whole title: three lines, a longer one scrolls up by
  itself (text_scroll.h) and starts over, the reward clear of the dots
"""
from pathlib import Path
import shutil, subprocess, tempfile

root = Path(__file__).resolve().parents[1] / 'satoshi_pet_heltec'
shop = (root / 'shop.cpp').read_text()
blob = (root / 'pet_blob.cpp').read_text()
ino = (root / 'satoshi_pet_heltec.ino').read_text()


def block(src, marker):
    """The function (or block) starting at marker, through its closing brace."""
    a = src.index(marker)
    i = src.index('{', a)
    depth, j = 1, i + 1
    while depth:
        depth += (src[j] == '{') - (src[j] == '}')
        j += 1
    return src[a:j]


# Text checks: every place a worn item is drawn keeps it on the screen
assert 'y = max(y, -artFirstRow(*art));' in block(shop, 'void drawWornItem(')
assert 'y = max(y, -artFirstRow(*art));' in block(shop, 'static void drawPetWearing(')
assert 'shopWornDrop(wearing' in block(shop, 'void drawPetInBox(')
assert 'shopWornDrop(ganamosConfig.wearing' in blob
# Home: a lift is measured at the bottom of a breath
assert 'if (wornDrop < 0) wornDrop = shopWornDrop(ganamosConfig.wearing, homeX, 64 - home.height);' in blob
assert 'if (art && art->liftsPet) petY += min(0, wornDrop(*art, a, petX, petY));' in block(shop, 'static void drawPetWearing(')
assert 'wornDrop(*art, a0, (bw - w0) / 2, bh - h0, bh - 1)' in block(shop, 'void shopCompositePetFrame(')
# The list in order, and the hold that feeds uses the food on that row
assert 'sortByPrice(listIds, listCount, listPrice);' in block(shop, 'static void buildList()')
assert 'getFoodIndexAtRow(i)' in block(blob, 'void renderFoodSelectionMenu(')
assert 'handleFeedPet(food)' in ino and 'int food = getFoodIndexAtRow(selectedFood);' in ino
assert '"Hold: take off"' in block(shop, 'void drawShopItemPanel(')
assert 'doc["itemId"] = nullptr;' in block(shop, 'static void toggleWear(')   # taking it off, as before

# Job cards: the whole title (no ".."), scrolled when longer than 3 lines
card = block(blob, 'static void drawJobCard(')
assert 'fitLine' not in card and 'textScrollOffset(extra, JOB_TITLE_LINE, t)' in card
assert 'drawVerticalLine(126' in card and 'd.drawString(JOB_TITLE_X, 34, amount)' in card
assert 'drawTwoLines' not in blob

# Solo games: Easy, Medium, Hard, Back, and the cursor starts on Easy
assert '{"Easy", "Medium", "Hard", "Back"}' in ino
assert 'runListMenu(gameName, DIFF_OPTIONS, 4, 0)' in ino

stub_arduino = r'''
#pragma once
#include <cstdint>
#include <cstring>
#include <cmath>
#include <string>
#include <algorithm>
#include <utility>
using std::min; using std::max;
typedef std::string String;
#define PROGMEM
#define pgm_read_byte(p) (*(const uint8_t *)(p))
'''

main = r'''
#include "pet_sprites_simple.h"
#include "shop_monthly.h"
#include "text_scroll.h"
#include <cassert>
#include <cstdio>
''' + block(shop, 'struct PetAnchors') + ';\n' \
    + block(shop, 'static PetAnchors measureAnchors(') + '\n' \
    + block(shop, 'static void artPosition(') + '\n' \
    + block(shop, 'static int artFirstRow(') + '\n' \
    + block(shop, 'static int artLastRow(') + '\n' \
    + 'static const int SHOP_FEET_HIDDEN_MAX = 2;\n' \
    + block(shop, 'static int wornDrop(') + '\n' \
    + block(shop, 'static void sortByPrice(') + r'''

static int lastRow(const ShopItemArt &art) { return artLastRow(art); }

static int fakePrice(const char *id) { return id[0] == 'a' ? 300 : id[0] == 'b' ? 100 : id[0] == 'c' ? 300 : 50; }

int main() {
  int worstSink = 0;
  for (int k = 0; k < PET_KIND_COUNT; k++) {
    const PetSpriteAnim &home = getPetSpriteAnim((PetKind)k, ANIM_DEFAULT);
    PetAnchors a = measureAnchors(home.frames[0], home.width, home.height, (PetKind)k);
    const char *kindName = (const char *[]){"cat","dog","squirrel","turtle","bunny","owl","panda","fox","bear"}[k];
    auto check = [&](const ShopItemArt &art) {
      // The home screen (pet_blob.cpp renderPet + drawWornItem): measured at
      // the top of a breath, a lift at the bottom of one
      int petX = 54, base = 64 - home.height;
      int drop = wornDrop(art, a, petX, base - 1);
      if (drop < 0) drop = wornDrop(art, a, petX, base);
      for (int breath = -1; breath <= 0; breath++) {
        int petY = base + breath + drop;
        int x, y;
        artPosition(art, a, petX, petY, x, y);
        int placed = max(y, -artFirstRow(art));
        assert(placed + artFirstRow(art) >= 0);          // nothing above the screen
        assert(drop <= home.height - 1 - a.bottom + SHOP_FEET_HIDDEN_MAX);   // feet: at most 2 px hidden
        if (art.liftsPet) assert(placed + lastRow(art) <= 63);   // nor below it (older neck items run off a little)
        assert(petY + a.first >= 0);                     // the whole pet shows
        worstSink = max(worstSink, placed - y);
        if (breath == -1 && (drop || placed != y))
          printf("%-10s %-9s pet %d px %s, item %d px lower on the head\n", art.id, kindName, abs(drop),
                 drop < 0 ? "higher" : "lower", placed - y);
      }
      if (!art.liftsPet) { assert(drop >= 0); return; }   // only a long neck item lifts the pet
      assert(art.wear == WEAR_NECK);
      // The 64x64 box ("New me!", "Friend joined!": drawPetInBox, no hop)
      {
        int petY = 64 - a.h + wornDrop(art, a, 0, 64 - a.h), x, y;
        artPosition(art, a, 0, petY, x, y);
        assert(y + lastRow(art) <= 63 && petY + a.first >= 0);
      }
      // The Shop's picture (drawPetWearing): no hat, so the pet starts at the top
      {
        int petY = min(64 - a.h, 0), x, y;
        petY += min(0, wornDrop(art, a, 0, petY));
        artPosition(art, a, 0, petY, x, y);
        assert(y + lastRow(art) <= 63 && petY + a.first >= 0);
      }
      // The versus / room picture (shopCompositePetFrame, 64x80)
      {
        const int bw = 64, bh = 80;
        int lift = -min(0, wornDrop(art, a, (bw - a.w) / 2, bh - a.h, bh - 1)), x, y;
        artPosition(art, a, (bw - a.w) / 2, bh - a.h - lift, x, y);
        assert(y + lastRow(art) <= bh - 1 && bh - a.h - lift + a.first >= 0);
      }
    };
    for (const ShopItemArt &art : SHOP_ITEM_ART) check(art);
    for (const ShopItemArt &art : MONTHLY_ART) check(art);
  }
  assert(worstSink <= 10);
  // The rosette is there, worn at the neck, and long enough to lift every pet but the owl
  bool found = false;
  for (const ShopItemArt &art : SHOP_ITEM_ART)
    if (strcmp(art.id, "ambassador") == 0) {
      found = true;
      assert(art.wear == WEAR_NECK && art.liftsPet && art.w == 23 && art.h == 27 && art.dx == 13 && art.dy == -12);
      for (int k = 0; k < PET_KIND_COUNT; k++) {
        const PetSpriteAnim &home = getPetSpriteAnim((PetKind)k, ANIM_DEFAULT);
        PetAnchors a = measureAnchors(home.frames[0], home.width, home.height, (PetKind)k);
        int lift = -wornDrop(art, a, 54, 64 - home.height);
        assert(k == PET_OWL ? lift == 0 : lift > 0);
      }
    }
  assert(found);

  // Cheapest first, ties in their order
  const char *ids[] = {"a1", "b1", "c1", "d1", "a2"};
  sortByPrice(ids, 5, fakePrice);
  const char *want[] = {"d1", "b1", "a1", "c1", "a2"};
  for (int i = 0; i < 5; i++) assert(strcmp(ids[i], want[i]) == 0);
  // Scrolling: fits, no scroll; 2 lines too many (22 px): hold, glide, hold, again
  assert(textScrollOffset(0, 11, 5000) == 0);
  assert(textScrollOffset(22, 11, 0) == 0 && textScrollOffset(22, 11, 1599) == 0);
  assert(textScrollOffset(22, 11, 1600 + 700) == 11);           // a line per 0.7 s
  assert(textScrollOffset(22, 11, 1600 + 1400) == 22 && textScrollOffset(22, 11, 1600 + 1400 + 1599) == 22);
  assert(textScrollOffset(22, 11, 1600 + 1400 + 1600) == 0);    // back to the top
  for (unsigned long t = 0, last = 0; t < 4600; t += 60) {      // never past the end, never backwards mid-glide
    int o = textScrollOffset(22, 11, t);
    assert(o >= 0 && o <= 22 && (o >= (int)last || o == 0));
    last = o;
  }
  puts("shop fit ok");
}
'''

cxx = shutil.which('clang++') or shutil.which('g++')
with tempfile.TemporaryDirectory() as d:
    stub = Path(d) / 'stub'
    stub.mkdir()
    (stub / 'Arduino.h').write_text(stub_arduino)
    (stub / 'HT_SSD1306Wire.h').write_text('#pragma once\nstruct SSD1306Wire {};\n')
    t = Path(d) / 't.cpp'
    t.write_text(main)
    exe = Path(d) / 't'
    subprocess.run([cxx, '-std=c++17', '-w', '-I', str(stub), '-I', str(root), str(t), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
