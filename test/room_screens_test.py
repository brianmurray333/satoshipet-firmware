"""Host checks of the game-room screens (0.1.27).
Run: python3 test/room_screens_test.py (requires clang++ or g++).

- room_screens_logic.h: the host's pet type from a room listing (unknown or
  missing -> the game's icon), bounded copies, the lobby layouts, the podium
  places and heights (ties alike), the void reasons, the clock text, the ping
  rings and hops, fitting and wrapping text by width
- game_rooms.cpp: the screens are display only. The hold-to-bet and
  hold-to-join confirmations keep their hold times and their "a tap says no",
  a timeout never confirms, every request is sent as before, and the
  redraw while a request is out reads no buttons
- versus.cpp: the box behind 3-2-1 is 40 px wide (as for GO!)
"""
from pathlib import Path
import re, shutil, subprocess, tempfile

root = Path(__file__).resolve().parents[1] / 'satoshi_pet_heltec'
rooms = (root / 'game_rooms.cpp').read_text()
screens = (root / 'room_screens.cpp').read_text()
versus = (root / 'versus.cpp').read_text()
shop = (root / 'shop.cpp').read_text()
version = (root / 'version.h').read_text()


def block(src, marker):
    """The function (or block) starting at marker, through its closing brace."""
    a = src.index(marker)
    i = src.index('{', a)
    depth, j = 1, i + 1
    while depth:
        depth += (src[j] == '{') - (src[j] == '}')
        j += 1
    return src[a:j]


# ---- the money screens keep their rules ----
bet = block(rooms, 'static bool confirmBet(SSD1306Wire &d, uint16_t bet, int32_t balance) {')
assert 'const unsigned long HOLD_MS = 1500;' in bet
assert 'if (now - pressStart >= 40) return false;  // a tap: no' in bet
assert 'if (held >= HOLD_MS) {' in bet and bet.count('return true;') == 1
assert 'while (millis() - start < 20000) {' in bet and bet.rstrip('}').rstrip().endswith('return false;')
assert 'while (anyButtonDown()) {' in bet   # the hold that picked the room must end first

ask = block(rooms, 'bool roomInviteAsk(SSD1306Wire &d, uint8_t &game, char *roomId, size_t roomIdLen) {')
assert 'const unsigned long HOLD_MS = bet ? 1500 : HOLD_SELECT_MS;' in ask
assert 'if (!down && wasDown && now - pressStart >= 40) break;  // a tap: no' in ask
assert 'if (down && s_inviteListing.canAfford) {' in ask
assert 'if (held >= HOLD_MS) { join = true; d.display(); break; }' in ask
assert ask.count('join = true') == 1 and 'while (millis() - start < 20000) {' in ask
assert 'drawInvite(d, view, t);' in ask

leave = block(rooms, 'static bool confirmLeave(SSD1306Wire &d, const Room &room) {')
assert 'if (ev == PRESS_HOLD) return true;' in leave and leave.count('return true;') == 1
assert 'while (millis() - start < 10000) {' in leave

# ---- requests: the same calls as before ----
for call, n in [('roomAction(room, "start")', 1), ('roomAction(room, "leave")', 1),
                ('roomAction(room, "turn_begin")', 1), ('roomAction(room, "turn_submit", &extra)', 1),
                ('roomAction(room, "report", &extra)', 1), ('roomAction(room, "abandon")', 2),
                ('roomAction(room, "join")', 1), ('roomPoll(room);', 2)]:
    assert rooms.count(call) == n, call
assert 'for (int attempt = 0; attempt < 4 && !sent; attempt++) {' in rooms
assert 'for (int attempt = 0; attempt < 5 && !sent; attempt++) {' in rooms
assert 'while (isStatus(room, "playing") && millis() - waitStart < 150000UL) {' in rooms
assert 'serviceWait(2500);' in rooms and rooms.count('serviceWait(1500);') == 2
assert 'netRunAndWait(r, 20000, roomsWaitIdle, nullptr);' in rooms

# The redraw while a request is out: draws only, always keeps waiting
idle = block(rooms, 'static bool roomsWaitIdle(void *, unsigned long) {')
assert 'return true;' in idle and 'return false' not in idle and 'screenRedrawTick();' in idle
tick = block(rooms, 'static void screenRedrawTick() {')
assert 'holdPress' not in tick and 'anyButtonDown' not in tick and 'roomAction' not in tick
assert 'FRAME_MS = 40;' in rooms
# The lobby's background poll and its beacon are as they were
lobby = block(rooms, 'static LobbyResult runLobby(SSD1306Wire &d, Room &room) {')
assert 'beacon.tick(now);' in lobby and 'roomPollStart(room)' in lobby and 'roomPollCollect(room)' in lobby
assert 'if (ev == PRESS_HOLD && canStart) {' in lobby and 'if (confirmLeave(d, room)) {' in lobby

# ---- the listing's new fields: bounded, unknown types fall back ----
listings = block(rooms, 'static int parseRoomListings(const JsonDocument &out, RoomListing *rooms) {')
assert 'roomPetKindFromType(r["hostPetType"] | "")' in listings
assert 'roomCopyBounded(l.hostWearing, sizeof(l.hostWearing), r["hostWearing"] | "");' in listings
assert 'int8_t hostKind = -1;' in rooms and 'char hostWearing[16] = "";' in rooms
# an item this firmware can't draw: nothing
comp = block(shop, 'void shopCompositePetFrame(')
assert 'if (art) {   // none, or an item this firmware can\'t draw: nothing' in comp

# Pet pictures are built once per screen, never in a frame function
for fn in ['static void drawInvite(', 'static void drawRoomCard(', 'static void drawYourTurn(',
           'static void drawScoreSend(', 'static void drawChecking(', 'static void drawRematch(',
           'static void drawVoid(', 'static void drawError(', 'static void drawLeave(', 'static void joinedFrame(',
           'static void drawPodium(', 'static void drawPbResult(']:
    assert 'roomPetBuild' not in block(rooms, fn) and 'buildYou' not in block(rooms, fn), fn
# (the lobby and the watching screen rebuild only when the players change)
assert 'if (sig == v.sig) return;' in block(rooms, 'static void lobbyPets(LobbyView &v) {')
assert 'if (v.playerFor != v.turnIdx) {' in block(rooms, 'static void drawWatching(')
assert 'free(full);' in block(screens, 'bool roomPetBuild(')
assert 'roomPetFree(*this);' in screens

# Animated loops feed the watchdog and the sound
for fn in ['static void serviceWait(', 'static bool waitOrPress(']:
    b = block(rooms, fn)
    assert 'esp_task_wdt_reset();' in b and 'soundUpdate();' in b and 'screenRedrawTick();' in b

# The versus countdown box covers "VS"
assert 'd.fillRect(44, 18, 40, 28);' in versus and 'fillRect(52, 18, 24, 28)' not in versus
# Released in 0.1.27 (or later)
assert int(re.search(r'#define FIRMWARE_VERSION_CODE (\d+)', version).group(1)) >= 127

main = r'''
#include <cassert>
#include <cstdio>
#include <cstring>
#include "room_screens_logic.h"

// 6 px a character, like a narrow font
static int w6(const char *s, void *) { return 6 * (int)strlen(s); }

int main() {
  // The host's pet
  assert(roomPetKindFromType("cat") == 0);
  assert(roomPetKindFromType("dog") == 1);
  assert(roomPetKindFromType("Dog") == 1);
  assert(roomPetKindFromType("BEAR") == 8);
  assert(roomPetKindFromType("bunny") == 4 && roomPetKindFromType("rabbit") == 4);
  assert(roomPetKindFromType("owl") == 5 && roomPetKindFromType("panda") == 6 && roomPetKindFromType("fox") == 7);
  assert(roomPetKindFromType("squirrel") == 2 && roomPetKindFromType("turtle") == 3);
  assert(roomPetKindFromType(nullptr) == -1);
  assert(roomPetKindFromType("") == -1);
  assert(roomPetKindFromType("dragon") == -1);           // a pet for a newer firmware: the icon
  assert(roomPetKindFromType("dog ") == -1);
  assert(roomPetKindFromType("squirrelsquirrelsquirrel") == -1);   // too long

  // Bounded copies
  char b[6];
  roomCopyBounded(b, sizeof(b), "cowboy-hat-deluxe");
  assert(strcmp(b, "cowbo") == 0);
  roomCopyBounded(b, sizeof(b), nullptr);
  assert(b[0] == 0);
  roomCopyBounded(b, sizeof(b), "hat");
  assert(strcmp(b, "hat") == 0);

  // Lobby layouts
  assert(roomLobbyLayout(true, 1) == ROOM_LOBBY_ALONE);
  assert(roomLobbyLayout(true, 2) == ROOM_LOBBY_PAIR);
  assert(roomLobbyLayout(false, 2) == ROOM_LOBBY_GUEST);
  assert(roomLobbyLayout(false, 1) == ROOM_LOBBY_GUEST);
  assert(roomLobbyLayout(true, 3) == ROOM_LOBBY_CROWD && roomLobbyLayout(false, 4) == ROOM_LOBBY_CROWD);
  bool robot; int extra;
  assert(roomCrowdSlots(3, true, robot, extra) == 3 && robot && extra == 0);    // the CPU plays 4th
  assert(roomCrowdSlots(3, false, robot, extra) == 3 && !robot);
  assert(roomCrowdSlots(4, true, robot, extra) == 4 && !robot && extra == 0);
  assert(roomCrowdSlots(6, false, robot, extra) == 3 && extra == 3);          // 3 pets and "+3"
  assert(roomCrowdSlots(5, false, robot, extra) == 3 && extra == 2);

  char tm[12];
  roomClockText(272, tm, sizeof(tm)); assert(strcmp(tm, "4:32") == 0);
  roomClockText(5, tm, sizeof(tm)); assert(strcmp(tm, "0:05") == 0);
  roomClockText(-3, tm, sizeof(tm)); assert(strcmp(tm, "0:00") == 0);

  // Podium: places shared by equal scores, blocks as high as the place
  int32_t s1[3] = {30, 42, 12};
  assert(roomPlace(s1, 3, 1) == 1 && roomPlace(s1, 3, 0) == 2 && roomPlace(s1, 3, 2) == 3);
  int32_t s2[3] = {42, 42, 12};
  assert(roomPlace(s2, 3, 0) == 1 && roomPlace(s2, 3, 1) == 1 && roomPlace(s2, 3, 2) == 3);
  assert(roomPodiumTop(1) == 38 && roomPodiumTop(2) == 46 && roomPodiumTop(3) == 50 && roomPodiumTop(5) == 50);
  assert(roomPodiumX(0) == 45 && roomPodiumX(1) == 5 && roomPodiumX(2) == 85);
  assert(!roomPillsShown(1000, false) && roomPillsShown(1000, true) && roomPillsShown(2600, false));

  const char *l1, *l2;
  roomVoidLines("expired", l1, l2); assert(!strcmp(l1, "Nobody") && !strcmp(l2, "started"));
  roomVoidLines("host_left", l1, l2); assert(!strcmp(l1, "The host") && !strcmp(l2, "left"));
  roomVoidLines("results_disagree", l1, l2); assert(!strcmp(l1, "Results") && !strcmp(l2, "didn't match"));
  roomVoidLines("", l1, l2); assert(!strcmp(l1, "Game didn't") && !strcmp(l2, "finish"));
  roomVoidLines(nullptr, l1, l2); assert(!strcmp(l1, "Game didn't"));

  assert(roomTurnDot(true, false) == 1 && roomTurnDot(false, true) == 2 && roomTurnDot(false, false) == 0);
  assert(roomPbSide(0) == 0 && roomPbSide(1) == 1 && roomPbSide(2) == 1 && roomPbSide(3) == 0 && roomPbSide(9) == 0);

  // Curves
  assert(roomEase(-1) == 0 && roomEase(2) == 1 && roomEase(0.5f) > 0.5f);
  assert(roomHop(-5, 700, 3) == 0 && roomHop(0, 700, 3) == 0 && roomHop(350, 700, 3) == 3);
  assert(roomHop(100, 0, 3) == 0);
  assert(roomDotCount(0) == 1 && roomDotCount(350) == 2 && roomDotCount(700) == 3 && roomDotCount(1050) == 1);
  for (unsigned long t = 0; t < 3000; t += 40)
    for (int i = 0; i < 3; i++) {
      int r = roomPingRadius(t, i, 3, 1500, 17, 30);
      assert(r >= 17 && r < 47);
    }
  assert(roomPingRadius(0, 0, 3, 1500, 17, 30) == 17 && roomPingRadius(0, 1, 3, 1500, 17, 30) == 27);

  // Fitting by width
  char out[48];
  roomFitText("Chewy", 60, w6, nullptr, out, sizeof(out)); assert(!strcmp(out, "Chewy"));
  roomFitText("Bartholomew", 42, w6, nullptr, out, sizeof(out)); assert(!strcmp(out, "Barth..") && w6(out, 0) <= 42);
  roomFitText("Bo Bartholomew", 30, w6, nullptr, out, sizeof(out)); assert(!strcmp(out, "Bo.."));  // no space before ".."
  roomFitText("Bartholomew", 5, w6, nullptr, out, sizeof(out)); assert(!strcmp(out, ".."));
  roomFitText(nullptr, 30, w6, nullptr, out, sizeof(out)); assert(!strcmp(out, ""));
  char a[40], c[40];
  assert(roomWrap2("Room is full", 80, w6, nullptr, a, c, sizeof(a)) == 1 && !strcmp(a, "Room is full") && !c[0]);
  assert(roomWrap2("Something went wrong", 66, w6, nullptr, a, c, sizeof(a)) == 2);
  assert(!strcmp(a, "Something") && !strcmp(c, "went wrong"));
  assert(roomWrap2("You need more sats for this room", 66, w6, nullptr, a, c, sizeof(a)) == 2);
  assert(w6(a, 0) <= 66 && w6(c, 0) <= 66 && strstr(c, ".."));
  assert(roomWrap2("Supercalifragilistic", 66, w6, nullptr, a, c, sizeof(a)) == 1 && w6(a, 0) <= 66);
  assert(roomWrap2("", 66, w6, nullptr, a, c, sizeof(a)) == 0 && !a[0] && !c[0]);
  puts("room screens: all checks passed");
  return 0;
}
'''

cxx = shutil.which('clang++') or shutil.which('g++')
with tempfile.TemporaryDirectory() as d:
    t = Path(d) / 't.cpp'
    t.write_text(main)
    exe = Path(d) / 't'
    subprocess.run([cxx, '-std=c++17', '-Wall', '-I', str(root), str(t), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
