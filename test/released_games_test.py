"""Host checks of the hidden games and the "New game!" alert (0.1.23).
Run: python3 test/released_games_test.py (requires clang++ or g++).

- released_games_logic.h: reading `releasedGames` (ids, case, spaces, unknown
  ids, a single string), what's left to announce (each game once, one at a
  time), and when the alert may show (never in setup, a menu or over another
  alert, never waking the screen, not in quiet hours, one per wake)
- config.cpp: the field is kept by the response filter and read tolerantly
- the games menu lists Pong and Sat Fighter only once released, without the
  Solo / Multiplayer step; rooms and invites never offer them
- the main loop runs the alert, and a reset or unpairing forgets both lists
"""
from pathlib import Path
import shutil, subprocess, tempfile

root = Path(__file__).resolve().parents[1] / 'satoshi_pet_heltec'
ino = (root / 'satoshi_pet_heltec.ino').read_text()
cfg = (root / 'config.cpp').read_text()
blob = (root / 'pet_blob.cpp').read_text()
rg = (root / 'released_games.cpp').read_text()
rooms = (root / 'game_rooms.cpp').read_text()
eco = (root / 'economy.cpp').read_text()
icons = (root / 'menu_icons.cpp').read_text()
setup_screens = (root / 'setup_screens.cpp').read_text()


def block(src, marker):
    """The function (or block) starting at marker, through its closing brace."""
    a = src.index(marker)
    i = src.index('{', a)
    depth, j = 1, i + 1
    while depth:
        depth += (src[j] == '{') - (src[j] == '}')
        j += 1
    return src[a:j]


# config.cpp: the filter keeps the field (a field missing there is dropped
# before parsing), and it's read as an array, or one string; absent = none
assert '"releasedGames"' in block(cfg, 'static void configFilter(')
apply = block(cfg, 'static bool applyConfigDoc(JsonDocument &doc) {')
assert 'config["releasedGames"]' in apply and 'releasedGamesApply(released);' in apply
assert 'releasedBitForId(' in apply and 'releasedMaskFromText(' in apply

# Saved in flash; announced ids too, before the alert plays (once even if skipped)
assert 'save("released", mask);' in block(rg, 'void releasedGamesApply(')
alert = block(rg, 'void runNewGameAlert(')
assert alert.index('save("announced"') < alert.index('soundPlay(')
assert '"New"' in rg and '"game!"' in rg and 'drawPetInBox(' in rg and 'drawMenuIcon(' in rg

# Server names and menu pictures
assert 'case GAME_PONG: return "pong";' in eco and 'case GAME_SATFIGHTER: return "satfighter";' in eco
assert '"Pong") == 0) return MICON_PONG;' in icons and '"Sat Fighter") == 0) return MICON_SATFIGHTER;' in icons

# The games menu: only released games, solo-only ones skip Solo / Multiplayer
menu = ino[ino.index('static const char* const ALL_GAME_NAMES[]'):]
menu = menu[:menu.index('renderPet(display')]
assert 'if (!gameReleased(ALL_GAME_IDS[i])) continue;' in menu
assert 'const bool soloOnly = gameId == GAME_PONG || gameId == GAME_SATFIGHTER;' in menu
assert 'if (!soloOnly) {' in menu and 'runListMenu(gameName, MODE_OPTIONS, 3, mode)' in menu
assert 'handlePongGame(display)' in menu and 'handleSatFighterGame(display)' in menu
# Easy is practice for them too (no leaderboard)
fin = block(blob, 'int finishGameWithScore(')
assert 'game == GAME_PONG || game == GAME_SATFIGHTER' in fin
# Rooms: invites for games past Sat Catcher are ignored; the egg's practice
# list (before setup) is the first three
assert 'if (m->game > GAME_SATCATCHER) return;' in rooms
assert '"Pong"' not in rooms and '"Sat Fighter"' not in rooms
assert '{"Flappy Pet", "Pickleball", "Sat Catcher", "Back"}' in setup_screens

# The main loop runs it after the other alerts; resets forget both lists
loop = block(ino, '  void loop() {')
assert loop.index('serviceUpgradeNotice(') < loop.index('runShopNewAlert(') < loop.index('runNewGameAlert(display);')
assert 'newGameWaiting() &&' in loop and 'newGameAlertAllowed(' in loop
assert 'releasedGamesClearLocal();' in block(ino, '  void forgetPreviousOwner() {')
assert 'releasedGamesClearLocal();' in block(ino, '  void handleFactoryReset() {')
gate = block(blob, 'bool newGameAlertAllowed(bool screenBusy)')
assert 'upgradeWaiting' in gate and 'shopAlertPending()' in gate and 'newGameSleptSinceLast(' in gate

main = r'''
#include <cassert>
#include <cstdio>
#include "released_games_logic.h"

static NewGameAlertGate awake() {
  NewGameAlertGate g;
  g.paired = true; g.setupOrIntro = false; g.inMenu = false; g.otherAlert = false;
  g.screenBusy = false; g.gapOver = true; g.screenAsleep = false; g.quietHours = false;
  g.clockSet = true; g.sleptSinceLast = true;
  return g;
}

int main() {
  // Ids: exact, any case, spaces; unknown ones and junk ignored
  assert(releasedBitForId("pong") == RG_PONG);
  assert(releasedBitForId("satfighter") == RG_SATFIGHTER);
  assert(releasedBitForId(" Pong ") == RG_PONG);
  assert(releasedBitForId("SatFighter") == RG_SATFIGHTER);
  assert(releasedBitForId("sat fighter") == 0);
  assert(releasedBitForId("flappy") == 0 && releasedBitForId("") == 0 && releasedBitForId(nullptr) == 0);
  assert(releasedBitForId("pongx") == 0 && releasedBitForId("pon") == 0);
  const char *both[] = {"pong", "satfighter"};
  assert(releasedMaskFromIds(both, 2) == (RG_PONG | RG_SATFIGHTER));
  const char *odd[] = {nullptr, "chess", "PONG"};
  assert(releasedMaskFromIds(odd, 3) == RG_PONG);
  assert(releasedMaskFromIds(nullptr, 0) == 0);           // missing field: none
  assert(releasedMaskFromText("pong,satfighter") == (RG_PONG | RG_SATFIGHTER));
  assert(releasedMaskFromText(" satfighter ; pong ") == (RG_PONG | RG_SATFIGHTER));
  assert(releasedMaskFromText("") == 0 && releasedMaskFromText(nullptr) == 0);

  // Announce: each released game once, the lowest first, one at a time
  assert(nextGameToAnnounce(0, 0) == 0);
  assert(nextGameToAnnounce(RG_PONG, 0) == RG_PONG);
  assert(nextGameToAnnounce(RG_ALL, 0) == RG_PONG);
  assert(nextGameToAnnounce(RG_ALL, RG_PONG) == RG_SATFIGHTER);
  assert(nextGameToAnnounce(RG_ALL, RG_ALL) == 0);
  assert(nextGameToAnnounce(RG_SATFIGHTER, 0) == RG_SATFIGHTER);
  // A game taken back and released again isn't announced twice
  assert(nextGameToAnnounce(RG_PONG, RG_PONG) == 0);
  // First sight still fires: nothing is "already known" on a pet that never
  // announced anything (released and announced both start at 0)
  assert(gamesToAnnounce(RG_ALL, 0) == RG_ALL);
  // Bits for games this firmware doesn't have never count
  assert(gamesToAnnounce(0xFF, 0) == RG_ALL);

  // The gate
  assert(newGameAlertMayShow(awake()));
  NewGameAlertGate g;
  g = awake(); g.paired = false; assert(!newGameAlertMayShow(g));         // the egg / pairing
  g = awake(); g.setupOrIntro = true; assert(!newGameAlertMayShow(g));    // still setting up
  g = awake(); g.inMenu = true; assert(!newGameAlertMayShow(g));
  g = awake(); g.otherAlert = true; assert(!newGameAlertMayShow(g));
  g = awake(); g.screenBusy = true; assert(!newGameAlertMayShow(g));
  g = awake(); g.gapOver = false; assert(!newGameAlertMayShow(g));
  g = awake(); g.screenAsleep = true; assert(!newGameAlertMayShow(g));    // never wakes the screen
  g = awake(); g.quietHours = true; assert(!newGameAlertMayShow(g));      // waits for the morning
  g = awake(); g.clockSet = false; assert(!newGameAlertMayShow(g));
  g = awake(); g.sleptSinceLast = false; assert(!newGameAlertMayShow(g)); // one per wake
  puts("released games logic: ok");
  return 0;
}
'''

cxx = shutil.which('clang++') or shutil.which('g++')
assert cxx, 'needs clang++ or g++'
with tempfile.TemporaryDirectory() as d:
    src = Path(d) / 't.cpp'
    src.write_text(main)
    exe = Path(d) / 't'
    subprocess.run([cxx, '-std=c++17', '-Wall', '-Werror', '-I', str(root), str(src), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print('released_games_test: all passed')
