#include "game_rooms.h"
#include "game_time.h"
#include "config.h"
#include "economy.h"
#include "hold_press.h"
#include "ui_bits.h"
#include "sound.h"
#include "pickleball.h"
#include "pet_blob.h"
#include "espnow_comm.h"
#include "versus.h"
#include "room_screens.h"
#include "shop.h"
#include "menu_icons.h"
#include <ArduinoJson.h>
#include <WiFi.h>
#include <esp_task_wdt.h>

// Defined in satoshi_pet_heltec.ino
extern bool anyButtonDown();
extern PetKind petKindNow();  // pet_blob.cpp
extern void drawTwinkle(SSD1306Wire &d, int x, int y, int size);   // satoshi_pet_heltec.ino

extern void playButtonChirp();
extern void playMenuSelectTone();
extern void playMenuSelectToneBlocking();
bool wifiReady();
void wifiRadioOff();

// ============================================================================
// Room data (what the server's room view carries; see game_room_view in the
// Ganamos migration 20261126000000_game_rooms.sql)
// ============================================================================

#define ROOM_MAX_PLAYERS 6
#define ROOM_LIST_MAX 10
#define NAME_LEN 13

struct RoomPlayer {
  uint8_t seat = 0;
  char name[NAME_LEN] = "";
  bool isYou = false;
  bool isHost = false;
  bool played = false;
  int32_t score = 0;
  int32_t payout = 0;
  uint8_t mac[6] = {0, 0, 0, 0, 0, 0};
  bool hasMac = false;
  PetKind kind = PET_CAT;     // for the versus screen
  char wearing[16] = "";
  int16_t referrals = -1;     // the number on an Ambassador rosette, if the server says (-1: blank)
};

struct Room {
  char id[40] = "";
  char status[10] = "";  // open, playing, finished, void
  uint8_t game = GAME_FLAPPY;
  uint16_t bet = 0;
  uint32_t pot = 0;
  RoomPlayer players[ROOM_MAX_PLAYERS];
  uint8_t count = 0;
  bool youAreIn = false;
  bool youAreHost = false;
  bool yourTurn = false;
  int32_t yourPayout = 0;
  bool stakeReturned = false;
  int8_t currentSeat = -1;
  int32_t secondsLeft = 0;
  uint32_t seed = 0;
  uint32_t generation = 0;
  char voidReason[20] = "";
  bool left = false;        // response to "leave": we're out
  uint16_t returned = 0;    // sats returned on leave
};

struct RoomListing {
  char id[40] = "";
  uint16_t bet = 0;
  char host[NAME_LEN] = "";
  uint8_t players = 0;
  uint8_t maxPlayers = 0;
  bool canAfford = true;
  int8_t hostKind = -1;        // the host's pet (a PetKind); -1: not sent or unknown
  char hostWearing[16] = "";   // the host's shop item ("" for none)
};

// The last request's error, for the screen ("Not enough sats", "Room is full")
static char lastError[40] = "";

static bool isStatus(const Room &r, const char *s) { return strcmp(r.status, s) == 0; }

static uint8_t gameFromName(const char *name) {
  if (strcmp(name, "pickleball") == 0) return GAME_PICKLEBALL;
  if (strcmp(name, "satcatcher") == 0) return GAME_SATCATCHER;
  return GAME_FLAPPY;
}

static const char *gameLabel(uint8_t game) {
  switch (game) {
    case GAME_PICKLEBALL: return "Pickleball";
    case GAME_SATCATCHER: return "Sat Catcher";
    default: return "Flappy Pet";
  }
}

static void copyName(char *dst, const char *src) {
  strncpy(dst, src ? src : "", NAME_LEN - 1);
  dst[NAME_LEN - 1] = 0;
}

static void copyStr(char *dst, size_t len, const char *src) {
  strncpy(dst, src ? src : "", len - 1);
  dst[len - 1] = 0;
}

static void parseRoom(JsonVariantConst r, Room &room) {
  room = Room{};
  copyStr(room.id, sizeof(room.id), r["roomId"] | "");
  copyStr(room.status, sizeof(room.status), r["status"] | "");
  room.game = gameFromName(r["game"] | "flappy");
  room.bet = r["bet"] | 0;
  room.pot = r["pot"] | 0;
  room.youAreIn = r["youAreIn"] | false;
  room.youAreHost = r["youAreHost"] | false;
  room.yourTurn = r["yourTurn"] | false;
  room.yourPayout = r["yourPayout"] | 0;
  room.stakeReturned = r["yourStakeReturned"] | false;
  room.currentSeat = r["currentSeat"].is<int>() ? (int8_t)(r["currentSeat"].as<int>()) : -1;
  room.secondsLeft = r["secondsLeft"] | 0;
  room.seed = r["seed"] | 0;
  room.generation = r["matchGeneration"] | 0;
  copyStr(room.voidReason, sizeof(room.voidReason), r["voidReason"] | "");
  room.left = r["left"] | false;
  room.returned = r["returned"] | 0;
  for (JsonVariantConst p : r["players"].as<JsonArrayConst>()) {
    if (room.count >= ROOM_MAX_PLAYERS) break;
    RoomPlayer &pl = room.players[room.count++];
    pl.seat = p["seat"] | 0;
    copyName(pl.name, p["petName"] | "Pet");
    pl.isYou = p["isYou"] | false;
    pl.isHost = p["isHost"] | false;
    pl.played = p["played"] | false;
    pl.score = p["score"] | 0;
    pl.payout = p["payout"] | 0;
    const char *mac = p["mac"] | "";
    pl.hasMac = mac[0] && espnowParseMac(mac, pl.mac);
    pl.kind = petKindFromString(String(p["petType"] | "cat"));
    copyStr(pl.wearing, sizeof(pl.wearing), p["wearing"] | "");
    pl.referrals = p["referralCount"].is<int>() ? (int16_t)constrain(p["referralCount"].as<int>(), 0, 999) : -1;
  }
}

// ============================================================================
// HTTP: sent by the background worker (net_worker.h), so the screen, sound
// and buttons keep going while a request is out
// ============================================================================

// Bumped by every request that waits for its answer: a background poll sent
// before it carries an older view of the room and is dropped
static uint32_t s_roomSeq = 0;

static NetRequest roomsBuild(const String &path, const JsonDocument *body) {
  NetRequest r;
  r.path = path;
  r.tag = NET_TAG_OTHER;
  r.timeoutMs = 8000;
  r.maxResponse = 6144;
  netAddIdentity(r);
  r.header("X-Device-Secret", gameSecret());
  if (body) {
    r.post = true;
    serializeJson(*body, r.body);
  } else {
    r.retryTransportOnce = true;  // reading only: safe to repeat
  }
  return r;
}

// Reads a reply (success or error) into out and sets lastError.
static int roomsFinish(const char *method, const String &path, int code, const String &reply, JsonDocument &out) {
  lastError[0] = 0;
  if (code > 0) deserializeJson(out, reply);
  if (code < 0) {
    copyStr(lastError, sizeof(lastError), "No connection");
  } else if (code != 200) {
    copyStr(lastError, sizeof(lastError), out["message"] | "Something went wrong");
  }
  Serial.printf("Rooms %s %s -> %d %s\n", method, path.c_str(), code, lastError);
  return code;
}

// ----- "Finding rooms...": a radar sweeps while a request is out -----
static SSD1306Wire *s_loadDisplay = nullptr;
static const char *s_loadWord1 = nullptr, *s_loadWord2 = nullptr;
static unsigned long s_loadStart = 0, s_loadDrawn = 0;

static void drawRadar(SSD1306Wire &d, unsigned long t, const char *w1, const char *w2) {
  d.clear();
  const int cx = 25, cy = 32;
  d.drawCircle(cx, cy, 22);
  d.drawCircle(cx, cy, 13);
  d.setPixel(cx, cy);
  // The sweep (one turn in 1.4 s) with a short fading tail
  float a = (t % 1400) / 1400.0f * 6.2832f;
  for (int k = 0; k < 4; k++) {
    float b = a - k * 0.12f;
    d.drawLine(cx, cy, cx + (int)(21 * cosf(b)), cy + (int)(21 * sinf(b)));
  }
  // Blips light up as the sweep passes them, then fade
  static const float BLIP_ANGLE[3] = {0.9f, 2.6f, 4.6f};
  static const int BLIP_RADIUS[3] = {17, 9, 15};
  for (int i = 0; i < 3; i++) {
    float since = a - BLIP_ANGLE[i];
    if (since < 0) since += 6.2832f;
    if (since < 2.2f) {
      int x = cx + (int)(BLIP_RADIUS[i] * cosf(BLIP_ANGLE[i])), y = cy + (int)(BLIP_RADIUS[i] * sinf(BLIP_ANGLE[i]));
      int r = since < 0.6f ? 2 : 1;
      d.fillRect(x - r, y - r, 2 * r + 1, 2 * r + 1);
    }
  }
  d.setTextAlignment(TEXT_ALIGN_LEFT);
  d.setFont(ArialMT_Plain_16);
  d.drawString(54, 12, w1);
  String second = w2;
  for (unsigned long i = 0; i < 1 + (t / 350) % 3; i++) second += '.';
  d.drawString(54, 30, second);
  d.display();
}

// Shows the radar with two words ("Finding" / "rooms") for as long as it's
// in scope; requests made meanwhile keep it moving.
struct RadarScreen {
  RadarScreen(SSD1306Wire &d, const char *w1, const char *w2) {
    s_loadDisplay = &d;
    s_loadWord1 = w1;
    s_loadWord2 = w2;
    s_loadStart = millis();
    s_loadDrawn = s_loadStart;
    drawRadar(d, 0, w1, w2);
  }
  ~RadarScreen() { s_loadDisplay = nullptr; }
};

// ----- The screen that's showing, kept moving while a request is out -----
// A screen sets its frame function for as long as a ScreenRedraw is in scope;
// blocking requests (roomsWaitIdle) and waits (serviceWait, waitOrPress) then
// redraw it about 25 times a second, so nothing freezes. Display only: it
// changes no request, no timing and reads no buttons. An inner one (a message
// over the screen) wins until it goes out of scope.
typedef void (*RoomFrameFn)(SSD1306Wire &d, void *ctx);
static SSD1306Wire *s_frameDisplay = nullptr;
static RoomFrameFn s_frameFn = nullptr;
static void *s_frameCtx = nullptr;
static unsigned long s_frameDrawn = 0;

struct ScreenRedraw {
  SSD1306Wire *prevDisplay;
  RoomFrameFn prevFn;
  void *prevCtx;
  ScreenRedraw(SSD1306Wire &d, RoomFrameFn fn, void *ctx)
      : prevDisplay(s_frameDisplay), prevFn(s_frameFn), prevCtx(s_frameCtx) {
    s_frameDisplay = &d;
    s_frameFn = fn;
    s_frameCtx = ctx;
    s_frameDrawn = millis();
  }
  ~ScreenRedraw() {
    s_frameDisplay = prevDisplay;
    s_frameFn = prevFn;
    s_frameCtx = prevCtx;
  }
  ScreenRedraw(const ScreenRedraw &) = delete;
  ScreenRedraw &operator=(const ScreenRedraw &) = delete;
};

static const unsigned long FRAME_MS = 40;  // 25 fps

static void screenRedrawTick() {
  if (!s_frameFn || !s_frameDisplay || millis() - s_frameDrawn < FRAME_MS) return;
  s_frameDrawn = millis();
  s_frameFn(*s_frameDisplay, s_frameCtx);
  s_frameDisplay->display();
}

static bool roomsWaitIdle(void *, unsigned long) {
  soundUpdate();
  if (s_loadDisplay) {
    if (millis() - s_loadDrawn >= 50) {
      s_loadDrawn = millis();
      drawRadar(*s_loadDisplay, s_loadDrawn - s_loadStart, s_loadWord1, s_loadWord2);
    }
  } else {
    screenRedrawTick();
  }
  return true;
}

// GET (body == nullptr) or POST JSON, waiting for the answer (sound keeps
// playing meanwhile). Parses the reply into out. Returns the HTTP code,
// negative on transport failure.
static int roomsRequest(const String &path, const JsonDocument *body, JsonDocument &out) {
  s_roomSeq++;
  if (!wifiReady()) {
    copyStr(lastError, sizeof(lastError), "No connection");
    return -1;
  }
  NetRequest r = roomsBuild(path, body);
  netRunAndWait(r, 20000, roomsWaitIdle, nullptr);
  return roomsFinish(body ? "POST" : "GET", path, r.code, r.response, out);
}

// ----- The background poll of the room someone is waiting in -----
static bool s_pollOut = false;        // with the worker
static bool s_pollReady = false;      // answered, not yet read
static int s_pollCode = 0;
static String s_pollReply;
static uint32_t s_pollSeq = 0;
static char s_pollRoom[40] = {0};

static void roomPollAnswered(NetBatch *b) {
  s_pollOut = false;
  if (b->count == 0) return;
  s_pollReady = true;
  s_pollCode = b->req[0].code;
  s_pollReply = b->req[0].response;
  s_pollSeq = b->token;
  copyStr(s_pollRoom, sizeof(s_pollRoom), b->req[0].ref);
}

// Sends a poll without waiting; false if one is out already or the worker is busy.
static bool roomPollStart(const Room &room) {
  if (s_pollOut || !wifiReady()) return false;
  NetBatch *b = new NetBatch();
  b->kind = NET_KIND_ROOMS;
  b->keepOpen = true;  // the next poll follows in about 2 s
  b->token = s_roomSeq;
  b->onDone = roomPollAnswered;
  b->req[0] = roomsBuild(String("/api/game/rooms/") + room.id, nullptr);
  copyStr(b->req[0].ref, sizeof(b->req[0].ref), room.id);
  b->count = 1;
  if (!netWorkerSubmit(b)) {
    delete b;
    return false;
  }
  s_pollOut = true;
  return true;
}

// Takes a poll's answer if one came: true when `room` was updated from it.
static bool roomPollCollect(Room &room) {
  netWorkerPoll(NET_KIND_ROOMS);
  if (!s_pollReady) return false;
  s_pollReady = false;
  String reply = s_pollReply;
  s_pollReply = String();
  // Sent before a request that changed the room, or about another room: stale
  if (s_pollSeq != s_roomSeq || strcmp(s_pollRoom, room.id) != 0) return false;
  JsonDocument out;
  roomsFinish("GET", String("/api/game/rooms/") + room.id, s_pollCode, reply, out);
  if (s_pollCode == 200 && out["room"].is<JsonObjectConst>()) {
    parseRoom(out["room"], room);
    return true;
  }
  return false;
}

// The nearby code of the invite the player said yes to, when joining that room
// (empty otherwise). See "Room invites to pets nearby" below.
static String acceptedInviteCode(const char *roomId);

// POST an action to a room; on success the reply's room view replaces `room`.
static bool roomAction(Room &room, const char *action, JsonDocument *extra = nullptr) {
  JsonDocument body;
  if (extra) body = *extra;
  body["action"] = action;
  if (strcmp(action, "join") == 0) {
    body["mac"] = espnowGetMacString();
    // From another family's room heard nearby: the code proves we're near it
    String nearby = acceptedInviteCode(room.id);
    if (nearby.length()) body["nearbyCode"] = nearby;
  }
  JsonDocument out;
  String path = String("/api/game/rooms/") + room.id;
  int code = roomsRequest(path, &body, out);
  if (out["room"].is<JsonObjectConst>()) {
    String id = room.id;
    parseRoom(out["room"], room);
    if (!room.id[0]) copyStr(room.id, sizeof(room.id), id.c_str());
  }
  return code == 200;
}

static bool roomPoll(Room &room) {
  JsonDocument out;
  int code = roomsRequest(String("/api/game/rooms/") + room.id, nullptr, out);
  if (code == 200 && out["room"].is<JsonObjectConst>()) {
    parseRoom(out["room"], room);
    return true;
  }
  return false;
}

// Open rooms for this game, the spendable balance, and any room we're in.
static int parseRoomListings(const JsonDocument &out, RoomListing *rooms) {
  int n = 0;
  for (JsonVariantConst r : out["rooms"].as<JsonArrayConst>()) {
    if (n >= ROOM_LIST_MAX) break;
    RoomListing &l = rooms[n++];
    copyStr(l.id, sizeof(l.id), r["roomId"] | "");
    l.bet = r["bet"] | 0;
    copyName(l.host, r["hostPetName"] | "Someone");
    l.players = r["players"] | 0;
    l.maxPlayers = r["maxPlayers"] | 0;
    l.canAfford = r["canAfford"] | true;
    // The host's look, for the invite and the room cards (newer servers).
    // Missing, null or an unknown type: the game's icon shows instead; an item
    // id this firmware doesn't know draws nothing.
    l.hostKind = (int8_t)roomPetKindFromType(r["hostPetType"] | "");
    roomCopyBounded(l.hostWearing, sizeof(l.hostWearing), r["hostWearing"] | "");
  }
  return n;
}

static bool roomsList(uint8_t game, RoomListing *rooms, int &n, int32_t &balance, Room &current, bool &hasCurrent) {
  n = 0;
  hasCurrent = false;
  JsonDocument out;
  int code = roomsRequest(String("/api/game/rooms?game=") + petGameApiName(game), nullptr, out);
  if (code != 200) return false;
  balance = out["balance"] | 0;
  n = parseRoomListings(out, rooms);
  if (out["current"].is<JsonObjectConst>()) {
    parseRoom(out["current"], current);
    hasCurrent = current.id[0] != 0;
  }
  return true;
}

// ============================================================================
// Screens and sounds
// ============================================================================

static const ToneNote SND_TURN[]  = {{988, 90}, {0, 40}, {1319, 160}};
static const ToneNote SND_SCORE[] = {{1568, 50}};
static const ToneNote SND_WIN[]   = {{523, 100}, {659, 100}, {784, 100}, {1047, 150}, {784, 80}, {1047, 150}, {1319, 200}, {1568, 400}};
static const ToneNote SND_LOSE[]  = {{392, 200}, {0, 60}, {330, 220}, {0, 60}, {262, 300}};
#define NOTES(a) ((uint8_t)(sizeof(a) / sizeof((a)[0])))

static void serviceWait(unsigned long ms) {
  unsigned long start = millis();
  while (millis() - start < ms) {
    esp_task_wdt_reset();
    soundUpdate();
    screenRedrawTick();
    delay(10);
  }
}

// Wait up to ms, or until a press (released). Returns true if pressed.
static bool waitOrPress(unsigned long ms) {
  holdPressSwallow();
  unsigned long start = millis();
  while (millis() - start < ms) {
    esp_task_wdt_reset();
    soundUpdate();
    screenRedrawTick();
    if (holdPressUpdate(anyButtonDown()) != PRESS_NONE) return true;
    delay(15);
  }
  return false;
}

struct MessageView { const char *l1, *l2; };

static void drawMessage(SSD1306Wire &d, void *ctx) {
  const MessageView &m = *(const MessageView *)ctx;
  d.clear();
  d.setFont(ArialMT_Plain_10);
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  if (m.l1) d.drawString(64, m.l2 ? 18 : 25, m.l1);
  if (m.l2) d.drawString(64, 34, m.l2);
}

// A plain message ("You left the room"); a screen behind it doesn't redraw over it
static void showMessage(SSD1306Wire &d, const char *l1, const char *l2, unsigned long ms = 2200) {
  MessageView m{l1, l2};
  drawMessage(d, &m);
  d.display();
  ScreenRedraw redraw(d, drawMessage, &m);
  waitOrPress(ms);
}

// ----- Pets on the room screens -----

// Your own pet as it is now; the others as the server says
static void buildYou(RoomPet &p, float k, int state = 0, int frames = 1) {
  roomPetBuild(p, petKindNow(), ganamosConfig.wearing.c_str(), k, state, frames, ganamosConfig.referralCount,
               shopFeatherOn());
}

static void buildPlayer(RoomPet &p, const RoomPlayer &pl, float k, int state = 0, int frames = 1) {
  if (pl.isYou) buildYou(p, k, state, frames);
  else roomPetBuild(p, pl.kind, pl.wearing, k, state, frames, pl.referrals);
}

static int hostIndex(const Room &room) {
  for (int i = 0; i < room.count; i++)
    if (room.players[i].isHost) return i;
  return -1;
}

static const int8_t TWINKLES_SIDE[6][2] = {{4, 8}, {52, 12}, {2, 34}, {58, 30}, {8, 54}, {54, 52}};

// ----- "Oops!": your pet, sad, beside what went wrong -----

struct ErrorView {
  RoomPet pet;
  char l1[40] = "", l2[40] = "";
  unsigned long start = 0;
};

static int widthOf10(const char *s, void *ctx) {
  SSD1306Wire *d = (SSD1306Wire *)ctx;
  d->setFont(ArialMT_Plain_10);
  return d->getStringWidth(s);
}

static void drawError(SSD1306Wire &d, void *ctx) {
  ErrorView &v = *(ErrorView *)ctx;
  unsigned long t = millis() - v.start;
  d.clear();
  rsText(d, 94, 10, "Oops!", ArialMT_Plain_16, TEXT_ALIGN_CENTER);
  rsText(d, 94, 30, v.l1, ArialMT_Plain_10, TEXT_ALIGN_CENTER);
  if (v.l2[0]) rsText(d, 94, 41, v.l2, ArialMT_Plain_10, TEXT_ALIGN_CENTER);
  // The pet's middle level with the middle of the words ("Oops!" from row
  // 13 to the last line's foot)
  int mid = v.l2[0] ? 31 : 26;
  if (v.pet.ok()) rsPutMid(d, v.pet.frame(min<unsigned long>(v.pet.n - 1, t / 200)), 30, mid);
}

// A failure ("Couldn't join", "Room is full"): reason if there is one, else fallback
static void showError(SSD1306Wire &d, const char *reason, const char *fallback, unsigned long ms = 2200) {
  ErrorView v;
  const char *text = reason && reason[0] ? reason : fallback;
  roomWrap2(text ? text : "", 66, widthOf10, &d, v.l1, v.l2, sizeof(v.l1));
  buildYou(v.pet, 1.5f, 2, ROOM_PET_MAX_FRAMES);  // ANIM_SAD
  v.start = millis();
  drawError(d, &v);
  d.display();
  ScreenRedraw redraw(d, drawError, &v);
  waitOrPress(ms);
}

static String satsText(uint32_t sats) {
  return String(sats) + (sats == 1 ? " sat" : " sats");
}

static String betText(uint16_t bet) {
  return bet == 0 ? String("Free") : satsText(bet);
}

// Why a room ended without a winner, in the pet's words.
struct VoidView {
  RoomPet pet;
  const char *l1 = "", *l2 = "";
  uint16_t bet = 0;
  unsigned long start = 0;
};

// "No winner": your pet, sad, the reason on the right, and the bet coming back
static void drawVoid(SSD1306Wire &d, void *ctx) {
  VoidView &v = *(VoidView *)ctx;
  unsigned long t = millis() - v.start;
  d.clear();
  rsText(d, 64, -2, "No winner", ArialMT_Plain_16, TEXT_ALIGN_CENTER);
  if (v.pet.ok()) rsPutMid(d, v.pet.frame(min<unsigned long>(v.pet.n - 1, t / 250)), 22, 33);
  rsText(d, 96, 22, v.l1, ArialMT_Plain_10, TEXT_ALIGN_CENTER);
  rsText(d, 96, 33, v.l2, ArialMT_Plain_10, TEXT_ALIGN_CENTER);
  if (v.bet > 0) {
    String back = satsText(v.bet) + " back";
    rsChip(d, 64 - rsChipWidth(d, back) / 2, 51, back);
  } else {
    rsTapHint(d, 64 - rsTapHintWidth(d, "Tap: OK") / 2, 51, "Tap: OK");
  }
}

static void showVoid(SSD1306Wire &d, const Room &room) {
  VoidView v;
  roomVoidLines(room.voidReason, v.l1, v.l2);
  v.bet = room.bet;  // every bet goes back when a game doesn't finish
  buildYou(v.pet, 2.0f, 2, ROOM_PET_MAX_FRAMES);  // ANIM_SAD
  v.start = millis();
  drawVoid(d, &v);
  d.display();
  ScreenRedraw redraw(d, drawVoid, &v);
  waitOrPress(6000);
}

// A money decision: a long hold (1.5 s) with the bar filling, so a habitual
// hold can't spend sats by accident. A tap (or 20 s) says no.
// The big coin turning beside the amount, a line each for win and lose
static void drawConfirmBet(SSD1306Wire &d, uint16_t bet, unsigned long t) {
  d.clear();
  rsCoinSpin(d, 2, 6, t, 90);
  rsText(d, 86, 2, satsText(bet), ArialMT_Plain_16, TEXT_ALIGN_CENTER);
  rsText(d, 86, 21, "Win: the pot", ArialMT_Plain_10, TEXT_ALIGN_CENTER);
  rsText(d, 86, 33, "Lose: " + String(bet), ArialMT_Plain_10, TEXT_ALIGN_CENTER);
  rsHoldHint(d, 0, 51, "Hold: bet", t);
  rsTapHint(d, 81, 51, "Tap: no");
}

static bool confirmBet(SSD1306Wire &d, uint16_t bet, int32_t balance) {
  const unsigned long HOLD_MS = 1500;
  (void)balance;  // checked by the caller; the screen no longer shows it
  const unsigned long shownAt = millis();
  // The hold that picked the room must end first: only a fresh press can bet
  while (anyButtonDown()) {
    esp_task_wdt_reset();
    soundUpdate();
    delay(10);
  }
  holdPressSwallow();
  unsigned long start = millis();
  unsigned long pressStart = 0;
  bool wasDown = false;
  while (millis() - start < 20000) {
    esp_task_wdt_reset();
    soundUpdate();
    bool down = anyButtonDown();
    unsigned long now = millis();
    if (down && !wasDown) pressStart = now;
    if (!down && wasDown) {
      if (now - pressStart >= 40) return false;  // a tap: no
    }
    wasDown = down;
    drawConfirmBet(d, bet, now - shownAt);
    if (down) {
      unsigned long held = now - pressStart;
      if (held >= HOLD_MS) {
        drawHoldBar(d, HOLD_SELECT_MS, false);
        d.display();
        holdPressSwallow();
        playMenuSelectTone();
        return true;
      }
      drawHoldBar(d, held * HOLD_SELECT_MS / HOLD_MS, false);
      start = now;  // holding counts as attention
    }
    d.display();
    delay(20);
  }
  return false;
}

// ============================================================================
// Choosing: start or join
// ============================================================================

// Bet for a new room. Returns LIST_BACK for Back, LIST_TIMEOUT when nothing
// was picked in 30 s.
// The bet for a new room (10 to 500 sats; a free room needs no picking).
static int pickBet(SSD1306Wire &d, int32_t balance) {
  static const uint16_t BETS[] = {0, 10, 50, 100, 500};
  const int N = 5;  // plus Back
  int idx = 1;      // Free isn't offered: "Start a room" is the free game
  unsigned long lastInput = millis(), pickedAt = millis();
  holdPressSwallow();
  while (millis() - lastInput < 30000) {
    esp_task_wdt_reset();
    soundUpdate();
    // The amount big, sliding in when it changes; a stack of coins beside it
    // that grows with the bet (a smiley for free)
    unsigned long st = millis() - pickedAt;
    int slide = st < 160 ? (int)(24 - st * 24 / 160) : 0;
    d.clear();
    d.setFont(ArialMT_Plain_10);
    d.setTextAlignment(TEXT_ALIGN_CENTER);
    d.drawString(64, 0, "BET PER PLAYER");
    d.setTextAlignment(TEXT_ALIGN_LEFT);
    if (idx == N) {
      d.drawLine(40 + slide, 30, 46 + slide, 24);
      d.drawLine(40 + slide, 30, 46 + slide, 36);
      d.drawHorizontalLine(40 + slide, 30, 12);
      d.setFont(ArialMT_Plain_24);
      d.drawString(58 + slide, 16, "Back");
    } else {
      uint16_t bet = BETS[idx];
      int coins = bet == 0 ? 0 : bet <= 10 ? 2 : bet <= 50 ? 3 : bet <= 100 ? 4 : 6;
      for (int k = 0; k < coins; k++) {
        int y = 54 - k * 6;
        d.setColor(BLACK);
        d.fillRect(6, y - 4, 24, 7);
        d.setColor(WHITE);
        d.drawRect(6, y - 4, 24, 7);
        d.drawHorizontalLine(9, y - 1, 18);
      }
      if (!coins) uiFace(d, 18, 36, 11, true);
      d.setFont(ArialMT_Plain_24);
      d.drawString(38 + slide, 12, bet ? String(bet) : String("Free"));
      d.setFont(ArialMT_Plain_10);
      if (bet > balance) {
        d.drawString(38 + slide, 40, "Not enough sats");
        d.drawString(38 + slide, 51, "You have " + String(balance > 0 ? balance : 0));
      } else if (bet) {
        d.drawString(38 + slide, 40, "sats each,");
        d.drawString(38 + slide, 51, "winner gets all");
      } else {
        d.drawString(38 + slide, 40, "just for fun");
      }
    }
    d.drawLine(121, 26, 125, 30);   // tap for the next one
    d.drawLine(121, 34, 125, 30);
    PressEvent ev = holdPressUpdate(anyButtonDown());
    if (holdPressActive()) lastInput = millis();
    holdPressDrawBar(d, false);
    d.display();
    if (ev == PRESS_TAP) {
      lastInput = pickedAt = millis();
      idx = idx >= N ? 1 : idx + 1;  // 10 .. 500, Back, round again
      playButtonChirp();
    } else if (ev == PRESS_HOLD) {
      if (idx == N) return LIST_BACK;
      if (BETS[idx] > balance) {
        showError(d, "Not enough sats", nullptr, 1600);
        lastInput = millis();
        continue;
      }
      playMenuSelectTone();
      return BETS[idx];
    }
    delay(25);
  }
  return LIST_TIMEOUT;
}

// Pick one of the open rooms: Hold joins it (a bet still asks to confirm),
// Tap shows the next room, then a "Back" item; with just one room, Tap is
// back. Returns its index, LIST_BACK for Back, or LIST_TIMEOUT when nothing
// was picked in 30 s.
// One room as a menu card: the host's pet in the icon slot (the game's icon
// when the server doesn't say), the host's name big, the bet and how many are
// in; a dot per card below (or what the presses do, while hints show)
static void drawRoomCard(SSD1306Wire &d, uint8_t game, const RoomListing *rooms, int n, int idx, const RoomPet &pet,
                         unsigned long t, bool single) {
  d.clear();
  rsText(d, 64, -1, "Open rooms", ArialMT_Plain_10, TEXT_ALIGN_CENTER);
  d.drawRect(2, 13, 124, 36);
  bool afford = true;
  if (idx < n) {
    const RoomListing &r = rooms[idx];
    afford = r.canAfford;
    if (pet.ok()) rsPutMid(d, pet.frame(0), 20, 31, false, roomHop(t, 900, 1));
    else rsGameIcon(d, game, 5, 17, t);
    rsText(d, 81, 14, rsFit(d, r.host, 84, ArialMT_Plain_16), ArialMT_Plain_16, TEXT_ALIGN_CENTER);
    if (r.bet) {
      uiCoin(d, 62, 38);
      rsText(d, 69, 32, String(r.bet), ArialMT_Plain_10, TEXT_ALIGN_LEFT);
    } else {
      rsText(d, 57, 32, "Free", ArialMT_Plain_10, TEXT_ALIGN_LEFT);
    }
    rsText(d, 122, 32, String(r.players) + " in", ArialMT_Plain_10, TEXT_ALIGN_RIGHT);
  } else {
    drawMenuIcon(d, MICON_BACK, 5, 17, t);
    rsText(d, 81, 21, "Back", ArialMT_Plain_16, TEXT_ALIGN_CENTER);
  }
  if (!afford) {
    rsText(d, 64, 51, "Not enough sats", ArialMT_Plain_10, TEXT_ALIGN_CENTER);
  } else if (holdHintsVisible()) {
    const char *hold = idx < n ? "Hold: join" : "Hold: back";
    rsHoldHint(d, 1, 51, hold, t);
    rsTapHint(d, 73, 51, single ? "Tap: back" : "Tap: next");
  } else {
    int x0 = 64 - n * 5;   // n rooms and Back
    for (int i = 0; i <= n; i++) {
      if (i == idx) d.fillCircle(x0 + i * 10, 56, 2);
      else d.drawCircle(x0 + i * 10, 56, 2);
    }
  }
}

static int browseRooms(SSD1306Wire &d, uint8_t game, const RoomListing *rooms, int n) {
  const bool single = n == 1;
  int idx = 0;
  unsigned long lastInput = millis();
  const unsigned long shownAt = millis();
  RoomPet pet;           // the host's, for the card showing (built when it changes)
  int petFor = -1;
  holdPressSwallow();
  while (millis() - lastInput < 30000) {
    esp_task_wdt_reset();
    soundUpdate();
    if (petFor != idx) {
      petFor = idx;
      roomPetFree(pet);
      if (idx < n && rooms[idx].hostKind >= 0)
        roomPetBuild(pet, (PetKind)rooms[idx].hostKind, rooms[idx].hostWearing, 2.5f);
    }
    drawRoomCard(d, game, rooms, n, idx, pet, millis() - shownAt, single);
    PressEvent ev = holdPressUpdate(anyButtonDown());
    if (holdPressActive()) lastInput = millis();
    holdPressDrawBar(d, false);
    d.display();
    if (ev == PRESS_TAP) {
      lastInput = millis();
      playButtonChirp();
      if (single) return LIST_BACK;
      idx = (idx + 1) % (n + 1);
    } else if (ev == PRESS_HOLD) {
      if (idx == n) return LIST_BACK;
      if (!rooms[idx].canAfford) {
        showError(d, "Not enough sats", nullptr, 1600);
        lastInput = millis();
        continue;
      }
      playMenuSelectTone();
      return idx;
    }
    delay(25);
  }
  return LIST_TIMEOUT;
}

// ============================================================================
// Lobby: wait for friends; the host starts
// ============================================================================

// Pickleball's how-to, shown in turns with the lobby while players wait:
// three pages, each a mini court acting a rule out (the ball flies over, lands
// in a box, the presses pop up) beside the rule in words.
static const unsigned long PB_HOWTO_PAGE_MS = 3000;
static const int PB_HOWTO_PAGES = 3;

static void drawPbLobbyHowTo(SSD1306Wire &d, int page, unsigned long t) {
  d.clear();
  // Mini court on the left: net down the middle, two boxes a side
  const int cx = 1, cy = 13, cw = 62, ch = 50, net = cx + cw / 2, mid = cy + ch / 2;
  d.drawRect(cx, cy, cw, ch);
  for (int y = cy; y < cy + ch; y += 4) d.drawVerticalLine(net, y, 2);
  d.drawHorizontalLine(cx, mid, cw);
  d.setFont(ArialMT_Plain_10);
  d.setTextAlignment(TEXT_ALIGN_LEFT);
  d.drawString(0, 0, "HOW TO PLAY");
  d.setTextAlignment(TEXT_ALIGN_RIGHT);
  d.drawString(127, 0, String(page + 1) + "/" + String(PB_HOWTO_PAGES));

  // Who's where on our (left) side, and where the ball lands
  const int leftX = cx + cw / 4, topY = cy + ch / 4, botY = mid + ch / 4;
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  bool landsBottom = page == 1;
  d.drawString(leftX, topY - 9, "YOU");
  if (page != 1) d.drawString(leftX, botY - 9 + 4, "PAL");
  int landY = landsBottom ? botY + 5 : topY + 6;
  int presses = page == 1 ? 2 : 1;

  // The ball: in from the right with an arc, lands, the presses pop, back out
  const unsigned long IN_END = 900, PRESS1 = 1250, PRESS2 = 1550;
  unsigned long hitAt = presses == 2 ? PRESS2 + 150 : PRESS1 + 150;
  float bx, by;
  if (t < IN_END) {
    float u = t / (float)IN_END;
    bx = cx + cw * 3 / 4 + (leftX + 10 - (cx + cw * 3 / 4)) * u;
    by = mid + (landY - mid) * u - 12 * u * (1 - u);
  } else if (t < hitAt) {
    bx = leftX + 10; by = landY;
    int shown = t >= PRESS2 && presses == 2 ? 2 : t >= PRESS1 ? 1 : 0;
    if (page == 2 && t < PRESS1) {
      d.drawString(net + 15, landY - 6, "wait..");
    }
    if (shown) {
      d.setFont(ArialMT_Plain_16);
      d.drawString(leftX + 22, landY - 9, String(shown));
      d.setFont(ArialMT_Plain_10);
    }
  } else {
    float u = min(1.0f, (t - hitAt) / 700.0f);
    bx = leftX + 10 + (cx + cw * 3 / 4 - (leftX + 10)) * u;
    by = landY + (mid - landY) * u - 12 * u * (1 - u);
  }
  d.fillCircle((int)bx, (int)by, 2);

  // The rule
  const char *rule[3][3] = {
    {"Ball in your", "box? Press", "once!"},
    {"Alone on", "your side?", "Far box: 2x"},
    {"Wait till it", "lands. First", "to 6 wins!"},
  };
  d.setTextAlignment(TEXT_ALIGN_LEFT);
  for (int i = 0; i < 3; i++) d.drawString(67, 16 + i * 15, rule[page][i]);
}

// ===== Room invites to pets nearby (ESP-NOW) =====

// "1b4e28ba-2fa1-11d2-883f-0016d3cca427" <-> 16 bytes
static bool uuidToBytes(const char *id, uint8_t out[16]) {
  int n = 0;
  for (const char *p = id; *p && n < 32; p++) {
    if (*p == '-') continue;
    char c = *p;
    int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
    if (v < 0) return false;
    if (n % 2 == 0) out[n / 2] = (uint8_t)(v << 4);
    else out[n / 2] |= (uint8_t)v;
    n++;
  }
  return n == 32;
}

static void uuidFromBytes(const uint8_t in[16], char out[37]) {
  snprintf(out, 37, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
           in[0], in[1], in[2], in[3], in[4], in[5], in[6], in[7], in[8], in[9], in[10], in[11],
           in[12], in[13], in[14], in[15]);
}

// A room's nearby code: 24 hex characters from the server <-> 12 bytes
static bool nearbyCodeFromHex(const char *hex, uint8_t out[ROOM_NEARBY_CODE_LEN]) {
  if (!hex || strlen(hex) != ROOM_NEARBY_CODE_LEN * 2) return false;
  for (int i = 0; i < ROOM_NEARBY_CODE_LEN * 2; i++) {
    char c = hex[i];
    int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
    if (v < 0) return false;
    if (i % 2 == 0) out[i / 2] = (uint8_t)(v << 4);
    else out[i / 2] |= (uint8_t)v;
  }
  return true;
}

static String nearbyCodeHex(const uint8_t in[ROOM_NEARBY_CODE_LEN]) {
  char hex[ROOM_NEARBY_CODE_LEN * 2 + 1];
  for (int i = 0; i < ROOM_NEARBY_CODE_LEN; i++) snprintf(hex + i * 2, 3, "%02x", in[i]);
  return String(hex);
}

// The host's room and its nearby code (the server sends it once, when the room
// opens). Kept for the lobby's invites, also after a menu exit back into the
// room; lost on a reboot (the room is then only for family, as before 0.1.20).
static char s_hostNearbyRoom[40] = "";
static uint8_t s_hostNearbyCode[ROOM_NEARBY_CODE_LEN];

static void rememberHostNearbyCode(const Room &room, const char *hex) {
  if (room.id[0] && nearbyCodeFromHex(hex, s_hostNearbyCode)) {
    copyStr(s_hostNearbyRoom, sizeof(s_hostNearbyRoom), room.id);
  } else {
    s_hostNearbyRoom[0] = 0;
  }
}

// The host's "I opened a room", about once a second while it waits. ESP-NOW
// is turned on for it if it wasn't on, and off again afterwards.
struct InviteBeacon {
  RoomInviteNearbyMessage msg = {};
  size_t len = sizeof(RoomInviteMessage);
  bool valid = false;
  bool startedEspnow = false;
  unsigned long sentAt = 0;
  explicit InviteBeacon(const Room &room) {
    msg.invite.type = MSG_ROOM_INVITE;
    msg.invite.game = room.game;
    valid = uuidToBytes(room.id, msg.invite.room);
    // With this room's nearby code, pets from other families nearby can join
    if (s_hostNearbyRoom[0] && strcmp(s_hostNearbyRoom, room.id) == 0) {
      memcpy(msg.nearbyCode, s_hostNearbyCode, ROOM_NEARBY_CODE_LEN);
      len = sizeof(RoomInviteNearbyMessage);
    }
  }
  void tick(unsigned long now) {
    if (!valid || now - sentAt < 1000 || !wifiReady()) return;
    sentAt = now;
    if (!espnowIsInitialized()) {
      if (!espnowInit()) { valid = false; return; }
      startedEspnow = true;
    }
    espnowSendToAll((const uint8_t *)&msg, len);
  }
  ~InviteBeacon() {
    if (startedEspnow) espnowDeinit();  // a game turns it on again with its own peers
  }
};

// The pet hearing an invite: it checks the room on the server, then asks.
static bool s_inviteHeard = false;      // a room id is waiting to be checked
static bool s_inviteChecking = false;   // with the worker
static bool s_inviteReady = false;      // checked: a room this pet may join
static char s_inviteRoom[40] = "";
static uint8_t s_inviteGame = 0;
static RoomListing s_inviteListing;
static bool s_inviteHasCode = false;    // the invite carried the room's nearby code
static uint8_t s_inviteCode[ROOM_NEARBY_CODE_LEN];
static char s_acceptedRoom[40] = "";    // the invite the player said yes to...
static String s_acceptedCode;           // ...and its nearby code (hex), for the join
static char s_lastInviteRoom[40] = "";  // asked about (or checked) already
static unsigned long s_lastInviteAt = 0;
static const unsigned long INVITE_REPEAT_MS = 10UL * 60UL * 1000UL;

void roomInviteHeard(const uint8_t *data, size_t len) {
  if (len < sizeof(RoomInviteMessage) || s_inviteHeard || s_inviteChecking || s_inviteReady) return;
  const RoomInviteMessage *m = (const RoomInviteMessage *)data;
  if (m->game > GAME_SATCATCHER) return;
  char id[37];
  uuidFromBytes(m->room, id);
  // The same room keeps calling every second: once per 10 minutes is enough
  if (strcmp(id, s_lastInviteRoom) == 0 && millis() - s_lastInviteAt < INVITE_REPEAT_MS) return;
  copyStr(s_inviteRoom, sizeof(s_inviteRoom), id);
  copyStr(s_lastInviteRoom, sizeof(s_lastInviteRoom), id);
  s_lastInviteAt = millis();
  s_inviteGame = m->game;
  s_inviteHasCode = len >= sizeof(RoomInviteNearbyMessage);
  if (s_inviteHasCode) memcpy(s_inviteCode, ((const RoomInviteNearbyMessage *)data)->nearbyCode, ROOM_NEARBY_CODE_LEN);
  s_inviteHeard = true;
}

static String acceptedInviteCode(const char *roomId) {
  return roomId && s_acceptedRoom[0] && strcmp(roomId, s_acceptedRoom) == 0 ? s_acceptedCode : String();
}

static void inviteChecked(NetBatch *b) {
  s_inviteChecking = false;
  if (b->count == 0 || b->req[0].code != 200) return;
  JsonDocument out;
  if (deserializeJson(out, b->req[0].response)) return;
  static RoomListing rooms[ROOM_LIST_MAX];  // static: off the loop task stack
  int n = parseRoomListings(out, rooms);
  for (int i = 0; i < n; i++) {
    // Only a room this pet may join (the server lists no other), with space
    if (strcmp(rooms[i].id, s_inviteRoom) == 0 && rooms[i].players < rooms[i].maxPlayers) {
      s_inviteListing = rooms[i];
      s_inviteReady = true;
      Serial.printf("Invite: %s opened a %s room nearby\n", rooms[i].host, petGameApiName(s_inviteGame));
      return;
    }
  }
  Serial.println(F("Invite: heard a room this pet can't join; ignored"));
}

bool roomInviteService() {
  if (s_inviteHeard && !s_inviteChecking && hasGameSecret() && wifiReady()) {
    NetBatch *b = new NetBatch();
    b->kind = NET_KIND_ROOMS;
    b->onDone = inviteChecked;
    b->req[0] = roomsBuild(String("/api/game/rooms?game=") + petGameApiName(s_inviteGame), nullptr);
    // Nearby play: the code from the invite lets the server list this room
    // even if it's another family's
    if (s_inviteHasCode) {
      b->req[0].header("X-Nearby-Room", s_inviteRoom);
      b->req[0].header("X-Nearby-Code", nearbyCodeHex(s_inviteCode));
    }
    b->count = 1;
    if (netWorkerSubmit(b)) {
      s_inviteHeard = false;
      s_inviteChecking = true;
    } else {
      delete b;  // the worker is busy: next time round
    }
  } else if (s_inviteHeard && (!hasGameSecret() || !wifiReady())) {
    s_inviteHeard = false;  // can't join rooms without them anyway
  }
  return s_inviteReady;
}

void roomInviteDismiss() { s_inviteReady = false; }

struct InviteView {
  uint8_t game = 0;
  const RoomListing *listing = nullptr;
  RoomPet pet;
  String title;
};

static void drawInvite(SSD1306Wire &d, const InviteView &v, unsigned long t) {
  const RoomListing &l = *v.listing;
  d.clear();
  rsPing(d, 64, 33, t, 17, 30, 36, 11, 92, 50);
  if (v.pet.ok()) {
    // Up from below, then hopping, in the middle of the rings
    float up = roomEase(t / 400.0f);
    int lift = t > 400 ? roomHop((long)t - 400, 700, 3) : 0;
    rsPutMid(d, v.pet.frame(t / 260), 64, 31 + (int)((1 - up) * 50), false, lift, true);
    rsGameIcon(d, v.game, 2, 16, t);
  } else {
    d.setColor(BLACK);
    d.fillCircle(64, 33, 15);
    d.setColor(WHITE);
    rsGameIcon(d, v.game, 50, 19, t);
  }
  if (l.bet) {
    uiCoin(d, 110, 22);
    rsText(d, 110, 30, String(l.bet), ArialMT_Plain_16, TEXT_ALIGN_CENTER);
  } else {
    rsText(d, 110, 22, "Free", ArialMT_Plain_10, TEXT_ALIGN_CENTER);
  }
  d.setColor(BLACK);
  d.fillRect(0, 0, 128, 11);
  d.fillRect(0, 52, 128, 12);
  d.setColor(WHITE);
  rsText(d, 64, -1, v.title, ArialMT_Plain_10, TEXT_ALIGN_CENTER);
  if (l.canAfford) {
    const char *label = l.bet ? "Hold to bet" : "Hold: join";
    rsHoldHint(d, 64 - rsHoldHintWidth(d, label) / 2, 51, label, t);
  } else {
    rsTapHint(d, 64 - rsTapHintWidth(d, "Not enough sats") / 2, 51, "Not enough sats");
  }
}

// "Skippy opened a Pickleball room": hold joins, a tap (or 20 s) says no.
// In a room with a bet this is also the bet's confirmation (the same long
// hold as "BET 50 sats?"), so joining never asks twice.
bool roomInviteAsk(SSD1306Wire &d, uint8_t &game, char *roomId, size_t roomIdLen) {
  s_inviteReady = false;
  game = s_inviteGame;
  copyStr(roomId, roomIdLen, s_inviteListing.id);
  // Kept apart from the invite state: another invite may be heard before the join
  copyStr(s_acceptedRoom, sizeof(s_acceptedRoom), s_inviteListing.id);
  s_acceptedCode = s_inviteHasCode ? nearbyCodeHex(s_inviteCode) : String();
  const uint16_t bet = s_inviteListing.bet;
  const unsigned long HOLD_MS = bet ? 1500 : HOLD_SELECT_MS;
  // "Ping": the host's pet in radar rings (built once; the game's icon when
  // the server didn't say what it looks like)
  InviteView view;
  view.game = game;
  view.listing = &s_inviteListing;
  if (s_inviteListing.hostKind >= 0)
    roomPetBuild(view.pet, (PetKind)s_inviteListing.hostKind, s_inviteListing.hostWearing, 1.5f, 0, ROOM_PET_MAX_FRAMES);
  d.setFont(ArialMT_Plain_10);
  view.title = rsFit(d, s_inviteListing.host, 128 - d.getStringWidth(" wants to play!"), ArialMT_Plain_10) +
               " wants to play!";
  soundPlay(SND_TURN, NOTES(SND_TURN), false);
  while (anyButtonDown()) { esp_task_wdt_reset(); soundUpdate(); delay(10); }
  unsigned long start = millis(), pressStart = 0;
  bool wasDown = false, join = false;
  while (millis() - start < 20000) {
    esp_task_wdt_reset();
    soundUpdate();
    unsigned long now = millis(), t = now - start;
    digitalWrite(RGB_LED, t < 3000 && (t / 250) % 2 ? HIGH : LOW);
    bool down = anyButtonDown();
    if (down && !wasDown) pressStart = now;
    if (!down && wasDown && now - pressStart >= 40) break;  // a tap: no
    wasDown = down;
    drawInvite(d, view, t);
    if (down && s_inviteListing.canAfford) {
      unsigned long held = now - pressStart;
      if (held >= HOLD_MS) { join = true; d.display(); break; }
      drawHoldBar(d, held * HOLD_SELECT_MS / HOLD_MS, false);
    }
    d.display();
    delay(20);
  }
  digitalWrite(RGB_LED, LOW);
  holdPressSwallow();
  if (join) playMenuSelectToneBlocking();
  else playButtonChirp();
  return join;
}

// "Leave the room?": hold leaves, a tap (or 10 s) stays. Leaving is never a
// hold on the lobby itself: players hold expecting to start or get ready.
// Your pet (sad) under an arrow pointing at a door standing ajar; what
// leaving does on the right
static void drawLeave(SSD1306Wire &d, const RoomPet &pet, const String &l1, const String &l2, unsigned long t) {
  d.clear();
  if (pet.ok()) {
    int last = pet.n - 1;
    rsPutMid(d, pet.frame(t < 1500 ? min<unsigned long>(last, t / 250) : last), 21, 35);
  }
  int s = (int)((t / 120) % 5);
  d.drawHorizontalLine(8 + s, 9, 20);
  d.drawLine(27 + s, 9, 23 + s, 5);
  d.drawLine(27 + s, 9, 23 + s, 13);
  d.drawRect(42, 6, 20, 44);         // the frame
  d.drawLine(49, 10, 60, 7);         // the door swung in, a gap beside it
  d.drawLine(49, 45, 60, 48);
  d.drawVerticalLine(49, 10, 36);
  d.drawVerticalLine(60, 7, 42);
  d.fillCircle(52, 29, 1);           // its knob
  rsText(d, 95, 4, "Leave?", ArialMT_Plain_16, TEXT_ALIGN_CENTER);
  rsText(d, 95, 24, l1, ArialMT_Plain_10, TEXT_ALIGN_CENTER);
  if (l2.length()) rsText(d, 95, 35, l2, ArialMT_Plain_10, TEXT_ALIGN_CENTER);
  rsHoldHint(d, 0, 51, "Hold: leave", t);
  rsTapHint(d, 73, 51, "Tap: stay");
}

static bool confirmLeave(SSD1306Wire &d, const Room &room) {
  holdPressSwallow();
  RoomPet pet;
  buildYou(pet, 1.5f, 2, ROOM_PET_MAX_FRAMES);  // ANIM_SAD
  String back = room.bet ? satsText(room.bet) + " back" : String();
  String l1 = room.youAreHost ? String("Room closes") : back.length() ? back : String("Rejoin later");
  String l2 = room.youAreHost ? back : String();
  unsigned long start = millis();
  while (millis() - start < 10000) {
    esp_task_wdt_reset();
    soundUpdate();
    drawLeave(d, pet, l1, l2, millis() - start);
    PressEvent ev = holdPressUpdate(anyButtonDown());
    holdPressDrawBar(d, false);
    d.display();
    if (ev == PRESS_HOLD) return true;
    if (ev == PRESS_TAP) { playButtonChirp(); return false; }
    delay(25);
  }
  return false;
}

// The versus screen, once per game (not again after a reboot or a menu exit
// back into the same room)
static void showVersusOnce(SSD1306Wire &d, const Room &room) {
  extern PetKind petKindNow();
  static char shownFor[56] = "";
  char key[56];
  snprintf(key, sizeof(key), "%s/%lu", room.id, (unsigned long)room.generation);
  if (strcmp(shownFor, key) == 0) return;
  copyStr(shownFor, sizeof(shownFor), key);
  // You first, then the others (at most four in all)
  VsPlayer vp[4];
  int n = 0;
  for (int pass = 0; pass < 2; pass++)
    for (int i = 0; i < room.count && n < 4; i++) {
      const RoomPlayer &pl = room.players[i];
      if (pl.isYou != (pass == 0)) continue;
      VsPlayer &v = vp[n++];
      // Your own pet as it is right now; the others as the server says
      v.kind = pl.isYou ? petKindNow() : pl.kind;
      copyStr(v.wearing, sizeof(v.wearing), pl.isYou ? ganamosConfig.wearing.c_str() : pl.wearing);
      v.referrals = pl.isYou ? (int16_t)constrain(ganamosConfig.referralCount, 0, 999) : pl.referrals;
      copyStr(v.name, sizeof(v.name), pl.name);
      v.isYou = pl.isYou;
    }
  runVersusScreen(d, vp, n);
}

enum LobbyResult { LOBBY_STARTED, LOBBY_LEFT, LOBBY_ENDED };

// ----- The lobby's pictures -----

struct LobbyView {
  const Room *room = nullptr;
  unsigned long start = 0;
  long secs = 0;                  // until the server closes the room
  bool canStart = false;
  const char *busy = nullptr;     // "Starting" / "Leaving" while that request is out
  RoomPet pets[4];
  uint8_t layout = 0;
  uint32_t sig = 0;               // the player list the pictures were built for
  int lastCount = -1;
  unsigned long arrivedAt = 0;    // a friend joined (the host's slide-in and "Derek's in!")
  char arrived[NAME_LEN] = "";
};

static uint32_t lobbySignature(const Room &room) {
  uint32_t h = 2166136261u;
  auto mix = [&](uint32_t v) { h = (h ^ v) * 16777619u; };
  mix(room.count);
  mix(room.youAreHost);
  for (int i = 0; i < room.count; i++) {
    const RoomPlayer &p = room.players[i];
    mix(p.isYou);
    mix(p.isHost);
    mix(p.kind);
    for (const char *c = p.wearing; *c; c++) mix((uint8_t)*c);
  }
  return h;
}

// The players in the order the layout shows them: you first, then the rest
// (the guest's screen: you and the host)
static int lobbyOrder(const Room &room, uint8_t layout, int *out, int max) {
  int n = 0;
  for (int i = 0; i < room.count && n < max; i++) if (room.players[i].isYou) out[n++] = i;
  if (layout == ROOM_LOBBY_GUEST) {
    int h = hostIndex(room);
    if (h >= 0 && !room.players[h].isYou && n < max) out[n++] = h;
    return n;
  }
  for (int i = 0; i < room.count && n < max; i++) if (!room.players[i].isYou) out[n++] = i;
  return n;
}

// Builds the pictures when the player list changes (never per frame)
static void lobbyPets(LobbyView &v) {
  const Room &room = *v.room;
  uint32_t sig = lobbySignature(room);
  if (sig == v.sig) return;
  v.sig = sig;
  v.layout = roomLobbyLayout(room.youAreHost, room.count);
  int order[4];
  int n = lobbyOrder(room, v.layout, order, 4);
  float k = v.layout == ROOM_LOBBY_CROWD ? 2.5f : 2.0f;
  for (int i = 0; i < 4; i++) {
    if (i < n) buildPlayer(v.pets[i], room.players[order[i]], k);
    else roomPetFree(v.pets[i]);
  }
}

// The bottom row: its hint, "Tap: leave" in turns with it while hints show
// (as the menu cards), or "Starting..." while that request is out
static void lobbyFoot(SSD1306Wire &d, const LobbyView &v, unsigned long t, bool holdHint, int x,
                      const String &waitText) {
  if (v.busy) {
    rsDotsText(d, 64, 51, v.busy, t, ArialMT_Plain_10, TEXT_ALIGN_CENTER);
    return;
  }
  if (holdHintsVisible() && (t / 3000) % 2) {
    rsTapHint(d, x < 0 ? 0 : 64 - rsTapHintWidth(d, "Tap: leave") / 2, 51, "Tap: leave");
    return;
  }
  if (holdHint) rsHoldHint(d, 34, 51, "Hold: start", t);
  else rsDotsText(d, x < 0 ? 0 : 64, 51, waitText, t, ArialMT_Plain_10, x < 0 ? TEXT_ALIGN_LEFT : TEXT_ALIGN_CENTER);
}

static void lobbyHeader(SSD1306Wire &d, const Room &room) {
  // On black, so a tall hat in the line-up doesn't run into the words
  d.setColor(BLACK);
  d.fillRect(0, 0, rsWidth(d, gameLabel(room.game), ArialMT_Plain_10) + 1, 12);
  String right = room.bet ? String(room.pot) : String("Free");
  int rw = rsWidth(d, right, ArialMT_Plain_10) + (room.bet ? 8 : 0);
  d.fillRect(127 - rw - 1, 0, rw + 1, 12);
  d.setColor(WHITE);
  rsText(d, 0, -1, gameLabel(room.game), ArialMT_Plain_10, TEXT_ALIGN_LEFT);
  if (room.bet) {
    String pot = String(room.pot);
    int w = rsWidth(d, pot, ArialMT_Plain_10);
    uiCoin(d, 127 - w - 7, 5);
    rsText(d, 127, -1, pot, ArialMT_Plain_10, TEXT_ALIGN_RIGHT);
  } else {
    rsText(d, 127, -1, "Free", ArialMT_Plain_10, TEXT_ALIGN_RIGHT);
  }
}

static String hostNameOf(const Room &room) {
  int h = hostIndex(room);
  return h >= 0 ? String(room.players[h].name) : String("the host");
}

static void drawLobby(SSD1306Wire &d, LobbyView &v) {
  const Room &room = *v.room;
  unsigned long now = millis(), t = now - v.start;
  lobbyPets(v);
  // A friend just joined (on the host's pet): it slides in, "Derek's in!"
  if (v.lastCount >= 0 && room.count > v.lastCount && room.youAreHost) {
    v.arrivedAt = now;
    copyStr(v.arrived, sizeof(v.arrived), "");
    for (int i = room.count - 1; i >= 0; i--)
      if (!room.players[i].isYou) { copyStr(v.arrived, sizeof(v.arrived), room.players[i].name); break; }
  }
  v.lastCount = room.count;
  d.clear();
  switch (v.layout) {
    case ROOM_LOBBY_ALONE: {
      lobbyHeader(d, room);
      if (v.pets[0].ok()) rsPutMid(d, v.pets[0].frame(0), 24, 32, false, roomHop(t, 900, 2));
      rsWaves(d, 46, 32, t, 3, false, 900);
      rsRing(d, 96, 33, 12 + ((t / 450) % 2 ? 1 : 0), 2);   // the empty seat, breathing
      rsText(d, 96, 24, "?", ArialMT_Plain_16, TEXT_ALIGN_CENTER);
      char tm[12];
      roomClockText(v.secs, tm, sizeof(tm));
      int hx = 127 - rsWidth(d, tm, ArialMT_Plain_10) - 8;
      rsHourglass(d, hx, 54);
      rsText(d, 127, 51, tm, ArialMT_Plain_10, TEXT_ALIGN_RIGHT);
      if (v.busy) rsDotsText(d, 0, 51, v.busy, t, ArialMT_Plain_10, TEXT_ALIGN_LEFT);
      else if (holdHintsVisible() && (t / 3000) % 2) rsTapHint(d, 0, 51, "Tap: leave");
      else rsDotsText(d, 0, 51, "Calling pals", t, ArialMT_Plain_10, TEXT_ALIGN_LEFT);
      break;
    }
    case ROOM_LOBBY_PAIR: {
      unsigned long ta = now - v.arrivedAt;
      bool arriving = v.arrivedAt && ta < 2200;
      if (v.pets[0].ok()) rsPutMid(d, v.pets[0].frame(0), 24, 32, false, roomHop(t, 900, 2));
      float u = v.arrivedAt ? roomEase(ta / 400.0f) : 1.0f;
      if (v.pets[1].ok())
        rsPutMid(d, v.pets[1].frame(0), (int)(150 + (104 - 150) * u), 32, false,
                 v.arrivedAt && ta > 400 ? roomHop((long)ta - 400, 600, 3) : 0);
      if (v.arrivedAt && ta > 400 && ta < 1600) {
        static const int8_t SPOTS[4][2] = {{86, 20}, {122, 16}, {84, 44}, {124, 40}};
        rsTwinkles(d, ta, SPOTS, 4, 120);
      }
      if (room.game == GAME_PICKLEBALL) rsPaddleIcon(d, 50, 16, t);
      else rsGameIcon(d, room.game, 50, 16, t);
      if (arriving) rsText(d, 64, -1, rsFit(d, v.arrived, 100, ArialMT_Plain_10) + "'s in!", ArialMT_Plain_10, TEXT_ALIGN_CENTER);
      else lobbyHeader(d, room);
      lobbyFoot(d, v, t, true, 34, String());
      break;
    }
    case ROOM_LOBBY_GUEST: {
      lobbyHeader(d, room);
      if (v.pets[0].ok()) rsPutMid(d, v.pets[0].frame(0), 24, 32, false, roomHop(t, 600, 3));
      if (v.pets[1].ok()) rsPutMid(d, v.pets[1].frame(0), 104, 34);
      rsThought(d, 70, 17, t);
      d.setFont(ArialMT_Plain_10);
      String host = rsFit(d, hostNameOf(room), 124 - d.getStringWidth("Waiting for ..."), ArialMT_Plain_10);
      lobbyFoot(d, v, t, false, 64, "Waiting for " + host);
      break;
    }
    default: {   // 3 and more: a line-up, the CPU's robot in Pickleball's 4th seat
      bool robot;
      int extra;
      int shown = roomCrowdSlots(room.count, room.game == GAME_PICKLEBALL, robot, extra);
      int order[4];
      int n = lobbyOrder(room, v.layout, order, 4);
      for (int i = 0; i < shown && i < n; i++) {
        int cx = 16 + i * 32;
        if (v.pets[i].ok()) rsPut(d, v.pets[i].frame(0), cx, 38, false, roomHop((long)t + i * 230, 700, 2));
        const RoomPlayer &p = room.players[order[i]];
        rsText(d, cx, 38, p.isYou ? String("You") : rsFit(d, p.name, 31, ArialMT_Plain_10), ArialMT_Plain_10,
               TEXT_ALIGN_CENTER);
      }
      if (robot) {
        rsRobot(d, 112, t);
        rsText(d, 112, 38, "CPU", ArialMT_Plain_10, TEXT_ALIGN_CENTER);
      } else if (extra > 0) {
        rsText(d, 112, 18, "+" + String(extra), ArialMT_Plain_16, TEXT_ALIGN_CENTER);
        rsText(d, 112, 38, "more", ArialMT_Plain_10, TEXT_ALIGN_CENTER);
      }
      lobbyHeader(d, room);
      if (room.youAreHost) {
        lobbyFoot(d, v, t, true, 34, String());
      } else {
        d.setFont(ArialMT_Plain_10);
        String host = rsFit(d, hostNameOf(room), 124 - d.getStringWidth("Waiting for ..."), ArialMT_Plain_10);
        lobbyFoot(d, v, t, false, 64, "Waiting for " + host);
      }
      break;
    }
  }
}

static void lobbyFrame(SSD1306Wire &d, void *ctx) { drawLobby(d, *(LobbyView *)ctx); }

static LobbyResult runLobby(SSD1306Wire &d, Room &room) {
  const unsigned long POLL_MS = 2500;
  unsigned long lastPoll = millis();      // when the room view was last refreshed
  unsigned long lastPollSent = millis();
  bool couldStart = false;
  // Pickleball: the lobby takes turns with how to play (5 s lobby, then the
  // three how-to pages). A press brings the lobby back for a while.
  const unsigned long LOBBY_SHOW_MS = 5000;
  unsigned long cycleStart = millis();
  // The host tells pets nearby (ESP-NOW) that the room is open; they look it
  // up on the server and offer to join. Off again when the lobby ends.
  InviteBeacon beacon(room);
  LobbyView view;
  view.room = &room;
  view.start = millis();
  view.lastCount = room.count;
  holdPressSwallow();
  while (true) {
    esp_task_wdt_reset();
    soundUpdate();
    unsigned long now = millis();
    if (room.youAreHost && isStatus(room, "open") && room.count < ROOM_MAX_PLAYERS) beacon.tick(now);

    // In the background: the lobby keeps drawing and reading presses
    if (now - lastPollSent >= POLL_MS && roomPollStart(room)) lastPollSent = now;
    if (roomPollCollect(room)) lastPoll = millis();
    if (isStatus(room, "playing")) return LOBBY_STARTED;
    if (isStatus(room, "void") || isStatus(room, "finished")) {
      showVoid(d, room);
      return LOBBY_ENDED;
    }

    bool canStart = room.youAreHost && room.count >= 2;
    if (canStart && !couldStart) soundPlay(SND_TURN, NOTES(SND_TURN), false);  // a friend just joined
    couldStart = canStart;

    // Screen
    // secondsLeft: time until the server closes the room if nobody starts it
    // (it then voids as "Nobody started in time"). Counted down between polls.
    long secs = (long)room.secondsLeft - (long)((millis() - lastPoll) / 1000);
    if (secs < 0) secs = 0;
    view.secs = secs;
    view.canStart = canStart;
    unsigned long cycleT = (millis() - cycleStart) % (LOBBY_SHOW_MS + PB_HOWTO_PAGES * PB_HOWTO_PAGE_MS);
    bool showHowTo = room.game == GAME_PICKLEBALL && !canStart && cycleT >= LOBBY_SHOW_MS &&
                     !holdPressActive();
    if (showHowTo) {
      unsigned long ht = cycleT - LOBBY_SHOW_MS;
      drawPbLobbyHowTo(d, (int)(ht / PB_HOWTO_PAGE_MS), ht % PB_HOWTO_PAGE_MS);
    } else {
      drawLobby(d, view);
    }

    PressEvent ev = holdPressUpdate(anyButtonDown());
    if (ev != PRESS_NONE || holdPressActive()) {
      // Back to the lobby (and its choices) on any press
      if (showHowTo || cycleT >= LOBBY_SHOW_MS) cycleStart = millis();
    }
    holdPressDrawBar(d, false);
    d.display();

    if (ev == PRESS_HOLD && canStart) {
      view.busy = "Starting";
      drawLobby(d, view);
      d.display();
      ScreenRedraw redraw(d, lobbyFrame, &view);  // the lobby keeps moving while it starts
      if (roomAction(room, "start") && isStatus(room, "playing")) {
        playMenuSelectTone();
        return LOBBY_STARTED;
      }
      view.busy = nullptr;
      showError(d, lastError, "Couldn't start", 1800);
      lastPollSent = 0;  // refresh right away
    } else if (ev == PRESS_HOLD) {
      // Nothing to start yet: say what's happening instead of leaving
      showMessage(d, room.youAreHost ? "Waiting for a friend" : "Waiting for the host",
                  room.youAreHost ? "to join your room" : "to start the game", 1400);
    } else if (ev == PRESS_TAP) {
      playButtonChirp();
      if (confirmLeave(d, room)) {
        view.busy = "Leaving";
        drawLobby(d, view);
        d.display();
        ScreenRedraw redraw(d, lobbyFrame, &view);  // the lobby keeps moving while it leaves
        uint16_t bet = room.bet;
        if (roomAction(room, "leave")) {
          if (bet > 0) {
            showMessage(d, "You left the room", (satsText(bet) + " back").c_str(), 1800);
          } else {
            showMessage(d, "You left the room", nullptr, 1400);
          }
          return LOBBY_LEFT;
        }
        view.busy = nullptr;
        showError(d, lastError, "Couldn't leave", 1800);
      }
      lastPollSent = 0;  // refresh right away
    }
    delay(25);
  }
}

// ============================================================================
// Results
// ============================================================================

// The result screen with a "Play again / Leave" choice in the footer (tap:
// switch, hold: pick). Returns true for Play again; Leave, or 30 s without
// input, returns false.
// The result screens draw their picture (ResultView: when it started, and
// whether the pills show yet); chooseAgain adds the pills on top.
struct ResultView {
  unsigned long start = 0;
  bool pills = true;      // drawn now (the podium shows its title first)
  bool pillsTop = false;  // in the title row (the podium) or down the right (Pickleball)
};
typedef void (*ResultDrawFn)(SSD1306Wire &d, ResultView &v);

static void drawAgainPills(SSD1306Wire &d, const ResultView &v, int choice, bool timeUp) {
  if (!v.pills) return;
  if (v.pillsTop) {
    d.setColor(BLACK);
    d.fillRect(0, 0, 128, 13);
    d.setColor(WHITE);
    if (timeUp) rsText(d, 2, -1, "Time's up", ArialMT_Plain_10, TEXT_ALIGN_LEFT);
    else rsPill(d, 2, 0, 62, "Play again", choice == 0);
    rsPill(d, 68, 0, 58, "Leave", timeUp || choice == 1);
  } else {
    if (timeUp) rsText(d, 96, 33, "Time's up", ArialMT_Plain_10, TEXT_ALIGN_CENTER);
    else rsPill(d, 66, 33, 60, "Play again", choice == 0);
    rsPill(d, 66, 48, 60, "Leave", timeUp || choice == 1);
  }
}

static bool chooseAgain(SSD1306Wire &d, ResultDrawFn draw, ResultView &view) {
  int choice = 0;  // 0 = Play again, 1 = Leave
  unsigned long lastInput = millis();
  bool pressed = false;   // any press shows the pills at once
  holdPressSwallow();  // a press already down (e.g. the last shot) doesn't count
  // Out of game time: the game just played counted in full; now only Leave
  if (gameTimeUp()) {
    while (millis() - lastInput < 30000) {
      esp_task_wdt_reset();
      soundUpdate();
      if (holdPressActive()) pressed = true;
      view.pills = !view.pillsTop || roomPillsShown(millis() - view.start, pressed);
      draw(d, view);
      drawAgainPills(d, view, 1, true);
      PressEvent ev = holdPressUpdate(anyButtonDown());
      holdPressDrawBar(d, false);
      d.display();
      if (ev == PRESS_HOLD) {
        playMenuSelectTone();
        break;
      }
      delay(25);
    }
    return false;
  }
  while (millis() - lastInput < 30000) {
    esp_task_wdt_reset();
    soundUpdate();
    if (holdPressActive()) pressed = true;
    view.pills = !view.pillsTop || roomPillsShown(millis() - view.start, pressed);
    draw(d, view);
    drawAgainPills(d, view, choice, false);
    PressEvent ev = holdPressUpdate(anyButtonDown());
    if (holdPressActive()) lastInput = millis();
    holdPressDrawBar(d, false);
    d.display();
    if (ev == PRESS_TAP) {
      lastInput = millis();
      choice = 1 - choice;
      playButtonChirp();
    } else if (ev == PRESS_HOLD) {
      playMenuSelectTone();
      return choice == 0;
    }
    delay(25);
  }
  return false;
}

// The podium: the top three on blocks as high as their place (ties alike),
// the winner hopping; the title row turns into Play again / Leave
struct PodiumView : ResultView {
  const Room *room = nullptr;
  int order[3] = {-1, -1, -1};
  int places[3] = {0, 0, 0};
  int n = 0;
  RoomPet pets[3];
  String title, money;
};

static void drawPodium(SSD1306Wire &d, ResultView &rv) {
  PodiumView &v = (PodiumView &)rv;
  unsigned long t = millis() - v.start;
  d.clear();
  for (int k = 0; k < v.n; k++) {
    const RoomPlayer &p = v.room->players[v.order[k]];
    int x = roomPodiumX(k), w = 38, top = roomPodiumTop(v.places[k]);
    float u = roomEase(((long)t - k * 200) / 350.0f);
    int yy = (int)(64 - (64 - top) * u);
    if (yy < 64) d.drawRect(x, yy, w, 64 - yy + 1);
    if (64 - yy > 12) rsText(d, x + w / 2, yy + 1, String(p.score), ArialMT_Plain_10, TEXT_ALIGN_CENTER);
    if (u >= 1 && v.pets[k].ok())
      rsPut(d, v.pets[k].frame(0), x + w / 2, top - 1, false,
            v.places[k] == 1 ? (int)(fabsf(sinf(t / 220.0f)) * 4) : 0);
  }
  if (t > 700) {
    static const int8_t SPOTS[4][2] = {{48, 16}, {80, 14}, {44, 30}, {84, 30}};
    rsTwinkles(d, t, SPOTS, 4);
  }
  if (!v.pills) {
    rsText(d, 0, -1, v.title, ArialMT_Plain_10, TEXT_ALIGN_LEFT);
    if (v.money.length()) {
      int w = rsWidth(d, v.money, ArialMT_Plain_10);
      uiCoin(d, 127 - w - 7, 5);
      rsText(d, 127, -1, v.money, ArialMT_Plain_10, TEXT_ALIGN_RIGHT);
    }
  }
}

static void podiumFrame(SSD1306Wire &d, void *ctx) { drawPodium(d, *(ResultView *)ctx); }

static int showTurnResults(SSD1306Wire &d, const Room &room, bool &again) {
  // Rank by score (seat order breaks ties for display)
  int order[ROOM_MAX_PLAYERS];
  for (int i = 0; i < room.count; i++) order[i] = i;
  for (int i = 0; i < room.count; i++)
    for (int j = i + 1; j < room.count; j++)
      if (room.players[order[j]].score > room.players[order[i]].score) { int t = order[i]; order[i] = order[j]; order[j] = t; }
  // Top score shared by more than one player: a tie (the server splits the
  // pot between them), not a win for whoever went first
  long top = room.count > 0 ? (long)room.players[order[0]].score : 0;
  int atTop = 0;
  bool youAtTop = false;
  for (int i = 0; i < room.count; i++)
    if ((long)room.players[i].score == top) { atTop++; if (room.players[i].isYou) youAtTop = true; }
  bool tie = youAtTop && atTop > 1;
  bool won = !tie && (room.bet > 0 ? room.yourPayout > 0 : youAtTop);
  // The outcome is the title; the money beside it
  PodiumView v;
  v.room = &room;
  v.pillsTop = true;
  v.pills = false;
  v.title = tie ? String("It's a tie!") : won || room.yourPayout > 0 ? String("You win!")
          : room.bet > 0 ? String("You lost") : String("Good game!");
  if (room.yourPayout > 0) v.money = "+" + String(room.yourPayout);
  else if (room.bet > 0) v.money = "-" + String(room.bet);
  int32_t scores[ROOM_MAX_PLAYERS];
  for (int i = 0; i < room.count; i++) scores[i] = room.players[i].score;
  v.n = min(3, (int)room.count);
  for (int k = 0; k < v.n; k++) {
    v.order[k] = order[k];
    v.places[k] = roomPlace(scores, room.count, order[k]);   // equal scores share a place (1, 1, 3)
    buildPlayer(v.pets[k], room.players[order[k]], 2.5f);
  }
  v.start = millis();
  drawPodium(d, v);
  d.display();
  {
    // The podium rises while the fanfare plays (presses wait, as before)
    ScreenRedraw redraw(d, podiumFrame, &v);
    soundPlay(won || tie ? SND_WIN : SND_LOSE, won || tie ? NOTES(SND_WIN) : NOTES(SND_LOSE), false);
    while (soundBusy()) {
      esp_task_wdt_reset();
      soundUpdate();
      screenRedrawTick();
      delay(2);
    }
  }
  again = chooseAgain(d, drawPodium, v);
  return won ? 30 : tie ? 22 : 15;
}

// The winner's pet jumping in twinkles, the score and the sats beside it
struct PbResultView : ResultView {
  RoomPet pet;
  bool iWon = false;
  String name, score, money;
};

static void drawPbResult(SSD1306Wire &d, ResultView &rv) {
  PbResultView &v = (PbResultView &)rv;
  unsigned long t = millis() - v.start;
  d.clear();
  int jump = (int)(fabsf(sinf(t / 260.0f)) * 6);
  if (v.pet.ok()) rsPutMid(d, v.pet.frame(0), 30, 34, false, jump);
  rsTwinkles(d, t, TWINKLES_SIDE, v.iWon ? 6 : 4);
  if (v.iWon) {
    rsText(d, 96, -2, "You win!", ArialMT_Plain_16, TEXT_ALIGN_CENTER);
    rsText(d, 66, 17, v.score, ArialMT_Plain_10, TEXT_ALIGN_LEFT);
    if (v.money.length()) {
      uiCoin(d, 98, 23);
      rsText(d, 105, 17, v.money, ArialMT_Plain_10, TEXT_ALIGN_LEFT);
    }
  } else {
    rsText(d, 96, -2, v.name, ArialMT_Plain_16, TEXT_ALIGN_CENTER);
    rsText(d, 96, 16, v.score, ArialMT_Plain_10, TEXT_ALIGN_CENTER);
  }
}

// Returns true for Play again.
static bool showPickleballResult(SSD1306Wire &d, const Room &room, const PbMatchOutcome &m) {
  PbResultView v;
  v.iWon = m.iWon;
  // Your side's score first
  int mySide = 0, winner = -1;
  for (int i = 0; i < room.count; i++)
    if (room.players[i].isYou) mySide = roomPbSide(room.players[i].seat);
  unsigned mine = mySide == 0 ? m.scoreLeft : m.scoreRight, theirs = mySide == 0 ? m.scoreRight : m.scoreLeft;
  String score = String(mine) + "-" + String(theirs);
  if (m.iWon) {
    buildYou(v.pet, 1.5f);
    v.score = score;
    if (room.yourPayout > 0) v.money = "+" + String(room.yourPayout);
  } else {
    // The winner celebrates: the first pet on the winning side
    for (int i = 0; i < room.count && winner < 0; i++)
      if (!room.players[i].isYou && roomPbSide(room.players[i].seat) == m.winnerSide) winner = i;
    if (winner >= 0) {
      buildPlayer(v.pet, room.players[winner], 1.5f);
      v.name = rsFit(d, room.players[winner].name, 62, ArialMT_Plain_16);
    } else {
      v.name = "They win";
    }
    String full = "wins  " + score + (room.bet > 0 ? "  -" + String(room.bet) : String());
    v.score = rsWidth(d, full, ArialMT_Plain_10) <= 62 ? full
            : room.bet > 0 ? score + "  -" + String(room.bet) : "wins " + score;
  }
  v.start = millis();
  return chooseAgain(d, drawPbResult, v);
}

// ============================================================================
// Live scores (turn games): the player's pet sends its running score over
// ESP-NOW to the other pets in the room, which show it while they wait. The
// room's MACs come from the server like for Pickleball. Pets out of radio
// range, or on another WiFi channel, just keep showing the server's view.
// ============================================================================

static uint32_t liveGen = 0;        // hash of the room id
static uint32_t liveSeq = 0;
static unsigned long liveSentAt = 0;
static int liveSentScore = -1;

static uint32_t roomHash(const char *id) {
  uint32_t h = 2166136261u;  // FNV-1a
  for (; *id; id++) h = (h ^ (uint8_t)*id) * 16777619u;
  return h;
}

// esp_now_send only queues the packet: cheap enough for a game frame.
static void liveSend(int score, bool over) {
  LiveScoreMessage m;
  m.type = MSG_LIVE_SCORE;
  m.generation = liveGen;
  m.sequence = ++liveSeq;
  m.score = (int16_t)constrain(score, 0, 32767);
  m.flags = over ? LIVE_SCORE_OVER : 0;
  espnowBroadcast((const uint8_t *)&m, sizeof(m));
  liveSentAt = millis();
  liveSentScore = score;
}

// Every frame of our turn: send on a new point (at most every 150 ms), and
// every 500 ms regardless so a waiting pet that missed one catches up.
static void liveScoreHook(int score) {
  unsigned long since = millis() - liveSentAt;
  if (since >= 500 || (score != liveSentScore && since >= 150)) liveSend(score, false);
}

// ESP-NOW for the length of playTurns(), restored on every return.
struct LiveSession {
  bool on = false;
  explicit LiveSession(const Room &room) {
    liveGen = roomHash(room.id);
    liveSentScore = -1;
    if (!espnowInit()) return;
    for (int i = 0; i < room.count; i++) {
      if (!room.players[i].isYou && room.players[i].hasMac) espnowAddPeer(room.players[i].mac);
    }
    WiFi.setSleep(false);  // a dozing radio misses most ESP-NOW packets
    on = true;
  }
  ~LiveSession() {
    roomTurnScoreHook = nullptr;
    if (!on) return;
    espnowDeinit();
    WiFi.setSleep(true);   // as Pickleball leaves it
  }
};

// What the waiting pets last heard.
struct LiveView {
  int player = -1;               // index in room.players
  int score = 0;
  bool over = false;
  uint32_t seq = 0;
  unsigned long at = 0;
};

static void liveReceive(const Room &room, LiveView &v) {
  ESPNowRxPacket pkt;
  uint8_t budget = ESPNOW_RX_QUEUE_LEN;
  while (budget-- && espnowReceive(pkt)) {
    if (pkt.data[0] != MSG_LIVE_SCORE || pkt.len < sizeof(LiveScoreMessage)) continue;
    LiveScoreMessage m;
    memcpy(&m, pkt.data, sizeof(m));
    if (m.generation != liveGen) continue;
    int who = -1;
    for (int i = 0; i < room.count; i++) {
      if (room.players[i].hasMac && memcmp(room.players[i].mac, pkt.mac, 6) == 0) who = i;
    }
    if (who < 0 || room.players[who].isYou) continue;
    if (who == v.player && m.sequence <= v.seq) continue;  // stale or repeated
    v.player = who;
    v.seq = m.sequence;
    v.score = m.score;
    v.over = m.flags & LIVE_SCORE_OVER;
    v.at = millis();
  }
}

// ============================================================================
// Playing
// ============================================================================

// ----- Turn games: your turn, someone else's, your score going out -----

struct TurnView {
  const Room *room = nullptr;
  unsigned long start = 0;
  RoomPet you;
  RoomPet player;          // whoever's turn it is
  int playerFor = -1;
  int best = -1;           // the best score so far (-1: none yet)
  int bestIdx = -1;
  long secs = 0, secsMax = 1;
  // watching
  int turnIdx = -1;
  int played = 0;
  bool showLive = false;
  int liveScore = 0;
  bool liveOver = false;
  // sending
  int score = 0;
};

// "Your turn!": your pet hops beside the score to beat and the game; a
// little clock counts down the time to start
static void drawYourTurn(SSD1306Wire &d, TurnView &v) {
  unsigned long t = millis() - v.start;
  d.clear();
  rsText(d, 64, -2, "Your turn!", ArialMT_Plain_16, TEXT_ALIGN_CENTER);
  if (v.you.ok()) rsPutMid(d, v.you.frame(0), 20, 33, false, roomHop(t, 420, 4));
  if (v.best >= 0) {
    rsText(d, 66, 16, "Beat", ArialMT_Plain_10, TEXT_ALIGN_CENTER);
    rsText(d, 66, 26, String(v.best), ArialMT_Plain_24, TEXT_ALIGN_CENTER);
  } else {
    rsText(d, 66, 20, "Set the", ArialMT_Plain_10, TEXT_ALIGN_CENTER);
    rsText(d, 66, 31, "score", ArialMT_Plain_10, TEXT_ALIGN_CENTER);
  }
  rsGameIcon(d, v.room->game, 96, 18, t);
  rsHoldHint(d, 0, 51, "Hold: play", t);
  d.drawCircle(120, 57, 6);
  float ang = (1.0f - (float)v.secs / (float)max(1L, v.secsMax)) * 6.2832f;
  d.drawLine(120, 57, 120 + (int)lroundf(5 * sinf(ang)), 57 - (int)lroundf(5 * cosf(ang)));
  rsText(d, 111, 51, String(v.secs) + "s", ArialMT_Plain_10, TEXT_ALIGN_RIGHT);
}

static void yourTurnFrame(SSD1306Wire &d, void *ctx) { drawYourTurn(d, *(TurnView *)ctx); }

// Someone else's turn: their pet with the game flying beside it, their live
// score big (dots while none comes), a dot per turn, the best so far
static void drawWatching(SSD1306Wire &d, TurnView &v) {
  const Room &room = *v.room;
  unsigned long t = millis() - v.start;
  if (v.playerFor != v.turnIdx) {   // a new player's turn: their picture, once
    v.playerFor = v.turnIdx;
    if (v.turnIdx >= 0) buildPlayer(v.player, room.players[v.turnIdx], 2.0f);
    else roomPetFree(v.player);
  }
  d.clear();
  // Dots: played, playing (blinking), to come; right-aligned
  int x0 = 127 - 4 - (room.count - 1) * 9;
  for (int i = 0; i < room.count; i++) {
    int x = x0 + i * 9;
    int st = roomTurnDot(room.players[i].played, i == v.turnIdx);
    if (st == 1) d.fillCircle(x, 6, 2);
    else if (st == 2) { if ((t / 300) % 2) d.drawCircle(x, 6, 3); else d.fillCircle(x, 6, 2); }
    else d.drawCircle(x, 6, 2);
  }
  String who = v.turnIdx >= 0 ? String(room.players[v.turnIdx].name) : String("Someone");
  rsText(d, 0, -1, rsFit(d, who, x0 - 8 - rsWidth(d, "'s turn", ArialMT_Plain_10), ArialMT_Plain_10) + "'s turn",
         ArialMT_Plain_10, TEXT_ALIGN_LEFT);
  int by = 22 + (int)(4 * sinf(t / 180.0f));
  if (v.player.ok()) {
    rsPutMid(d, v.player.frame(0), 20, 33, false, roomHop(t, 500, 2));
    rsGameIcon(d, room.game, 36, by - 14, t);
  } else {
    rsGameIcon(d, room.game, 10, by - 14, t);
  }
  if (v.showLive) rsText(d, 98, 14, String(v.liveScore), ArialMT_Plain_24, TEXT_ALIGN_CENTER);
  else {
    int n = roomDotCount(t);
    for (int i = 0; i < n; i++) d.fillRect(88 + i * 8, 28, 3, 3);
  }
  String best = v.bestIdx >= 0
      ? "Best: " + (room.players[v.bestIdx].isYou ? String("you") : rsFit(d, room.players[v.bestIdx].name, 50, ArialMT_Plain_10)) +
        " " + String(v.best)
      : String("No scores yet");
  rsText(d, 127, 51, best, ArialMT_Plain_10, TEXT_ALIGN_RIGHT);
}

// Your score going out: big in the middle, pinging out; "Sending" stays put
static void drawScoreSend(SSD1306Wire &d, TurnView &v) {
  unsigned long t = millis() - v.start;
  d.clear();
  rsPing(d, 64, 34, t, 16, 34, 0, 12, 127, 63);
  String sc = String(v.score);
  int w = rsWidth(d, sc, ArialMT_Plain_24);
  d.setColor(BLACK);
  d.fillRect(64 - w / 2 - 4, 22, w + 8, 24);
  d.setColor(WHITE);
  rsText(d, 64, 20, sc, ArialMT_Plain_24, TEXT_ALIGN_CENTER);
  rsDotsText(d, 64, -1, "Sending", t, ArialMT_Plain_10, TEXT_ALIGN_CENTER);
}

static void scoreSendFrame(SSD1306Wire &d, void *ctx) { drawScoreSend(d, *(TurnView *)ctx); }

// again: set when the player picks "Play again" on the result screen.
static int playTurns(SSD1306Wire &d, Room &room, bool &again) {
  again = false;
  const unsigned long POLL_MS = 2000;
  unsigned long lastPoll = 0;
  int lastPlayed = -1;
  bool turnAnnounced = false;
  LiveSession liveSession(room);
  LiveView live;
  TurnView view;
  view.room = &room;
  view.start = millis();
  buildYou(view.you, 2.0f);
  int32_t secsSeen = -1;            // the turn's time left, counted down between polls
  unsigned long secsAt = millis();
  holdPressSwallow();
  while (true) {
    esp_task_wdt_reset();
    soundUpdate();
    if (liveSession.on) liveReceive(room, live);
    // In the background (lastPoll = 0 asks for one now)
    if ((lastPoll == 0 || millis() - lastPoll >= POLL_MS) && roomPollStart(room)) lastPoll = millis();
    roomPollCollect(room);
    if (isStatus(room, "finished")) return showTurnResults(d, room, again);
    if (isStatus(room, "void")) { showVoid(d, room); return 0; }

    int played = 0, best = -1, bestIdx = -1, turnIdx = -1;
    for (int i = 0; i < room.count; i++) {
      const RoomPlayer &p = room.players[i];
      if (p.played) {
        played++;
        if (p.score > best) { best = p.score; bestIdx = i; }
      }
      if (p.seat == room.currentSeat) turnIdx = i;
    }
    if (lastPlayed >= 0 && played > lastPlayed) soundPlay(SND_SCORE, NOTES(SND_SCORE), false);
    lastPlayed = played;

    if (room.yourTurn) {
      if (!turnAnnounced) {
        soundPlay(SND_TURN, NOTES(SND_TURN), false);
        turnAnnounced = true;
      }
      if (room.secondsLeft != secsSeen) {
        if (secsSeen < 0 || room.secondsLeft > view.secsMax) view.secsMax = max<long>(1, room.secondsLeft);
        secsSeen = room.secondsLeft;
        secsAt = millis();
      }
      view.secs = max(0L, (long)room.secondsLeft - (long)((millis() - secsAt) / 1000));
      view.best = best;
      drawYourTurn(d, view);
      ScreenRedraw redraw(d, yourTurnFrame, &view);  // still moving while turn_begin is out
      PressEvent ev = holdPressUpdate(anyButtonDown());
      holdPressDrawBar(d, false);
      d.display();
      if (ev == PRESS_HOLD) {
        // Blocking: turn_begin and the game don't service soundUpdate()
        playMenuSelectToneBlocking();
        if (!roomAction(room, "turn_begin")) {
          showError(d, lastError, "Couldn't start turn", 1800);
          lastPoll = 0;
          continue;
        }
        uint32_t seed = room.seed;
        if (liveSession.on) roomTurnScoreHook = liveScoreHook;
        int score = room.game == GAME_SATCATCHER ? playSatCatcherRoomTurn(d, seed) : playFlappyRoomTurn(d, seed);
        roomTurnScoreHook = nullptr;
        if (liveSession.on) {
          liveSend(score, true);  // twice: the last one matters most
          liveSend(score, true);
        }
        // Send the score; retry through a dropped connection
        bool sent = false;
        view.score = score;
        view.start = millis();
        ScreenRedraw sending(d, scoreSendFrame, &view);  // moving while it sends and between tries
        for (int attempt = 0; attempt < 4 && !sent; attempt++) {
          drawScoreSend(d, view);
          d.display();
          JsonDocument extra;
          extra["score"] = score;
          sent = roomAction(room, "turn_submit", &extra);
          if (!sent && strcmp(lastError, "No connection") != 0) break;  // the server said no
          if (!sent) serviceWait(1500);
        }
        if (!sent) showError(d, lastError, "Score not sent", 2200);
        else showMessage(d, "Score sent!", (String(score) + " - nice run").c_str(), 1400);
        turnAnnounced = false;
        lastPoll = 0;
        view.start = millis();
        holdPressSwallow();
      }
    } else {
      turnAnnounced = false;
      // Their score as they play, while packets keep coming (3 s grace)
      bool showLive = turnIdx >= 0 && live.player == turnIdx && !room.players[turnIdx].played &&
                      millis() - live.at < 3000;
      view.turnIdx = turnIdx;
      view.played = played;
      view.best = best;
      view.bestIdx = bestIdx;
      view.showLive = showLive;
      view.liveScore = live.score;
      view.liveOver = live.over;
      drawWatching(d, view);
      d.display();
      holdPressUpdate(anyButtonDown());  // presses while waiting do nothing
    }
    delay(25);
  }
}

// "Checking score...": the final score between you and the other side. Your
// report in: a check over your pet; the others (no per-pet flag from the
// server, so all of them): a ring pinging out while the server waits on them
struct CheckView {
  RoomPet you, other;
  String score;
  bool reported = false;
  unsigned long start = 0;
};

static void drawChecking(SSD1306Wire &d, void *ctx) {
  CheckView &v = *(CheckView *)ctx;
  unsigned long t = millis() - v.start;
  d.clear();
  rsDotsText(d, 64, -1, "Checking score", t, ArialMT_Plain_10, TEXT_ALIGN_CENTER);
  rsText(d, 64, 14, v.score, ArialMT_Plain_24, TEXT_ALIGN_CENTER);
  if (v.you.ok()) {
    int top = rsPutMid(d, v.you.frame(0), 20, 34);
    if (v.reported) rsCheck(d, 20, top - 6);
  }
  float ph = (t % 1200) / 1200.0f;
  rsRing(d, 106, 34, 13 + (int)(ph * 8), 3, 92, 12, 127, 63);
  if (v.other.ok()) rsPutMid(d, v.other.frame(0), 106, 34, false, roomHop(t, 900, 2), true);
}

static int playPickleball(SSD1306Wire &d, Room &room, bool &again) {
  again = false;
  // Roster in seat order; sides by seat: 0 left-top, 1 right-top, 2 right-bottom, 3 left-bottom
  static const uint8_t SIDE[4] = {0, 1, 1, 0};
  static const uint8_t POS[4] = {0, 0, 1, 1};
  PbRosterEntry roster[MAX_GAME_PLAYERS];
  uint8_t n = 0;
  int myIndex = -1;
  bool macsOk = true;
  for (int i = 0; i < room.count && n < MAX_GAME_PLAYERS; i++) {
    const RoomPlayer &p = room.players[i];
    if (p.seat > 3) { macsOk = false; break; }
    PbRosterEntry &e = roster[n];
    memcpy(e.mac, p.mac, 6);
    e.initial = p.name[0];
    e.initial2 = p.name[0] ? p.name[1] : 0;
    e.side = SIDE[p.seat];
    e.position = POS[p.seat];
    if (!p.hasMac) macsOk = false;
    if (p.isYou) myIndex = n;
    n++;
  }
  if (!macsOk || myIndex < 0 || n < 2 || !room.players[0].isHost) {
    roomAction(room, "abandon");
    showVoid(d, room);
    return 0;
  }

  PbMatchOutcome m;
  int bonus = handlePickleballRoomMatch(d, roster, n, (uint8_t)myIndex, room.generation, m);
  if (!m.finished) {
    roomAction(room, "abandon");  // every bet goes back
    if (!isStatus(room, "void")) roomPoll(room);
    showVoid(d, room);
    return 0;
  }

  // The checking screen: you and the other side (pictures built once)
  CheckView check;
  {
    int mySide = roster[myIndex].side;
    unsigned mine = mySide == 0 ? m.scoreLeft : m.scoreRight, theirs = mySide == 0 ? m.scoreRight : m.scoreLeft;
    check.score = String(mine) + "-" + String(theirs);
    buildYou(check.you, 2.0f);
    int other = -1;
    for (int i = 0; i < room.count && other < 0; i++)
      if (!room.players[i].isYou && roomPbSide(room.players[i].seat) != mySide) other = i;
    for (int i = 0; i < room.count && other < 0; i++)
      if (!room.players[i].isYou) other = i;
    if (other >= 0) buildPlayer(check.other, room.players[other], 2.0f);
    check.start = millis();
  }
  ScreenRedraw checking(d, drawChecking, &check);  // moving through the report and the wait

  // Every pet reports what it saw; the server pays once they all agree
  JsonDocument extra;
  extra["winner"] = m.winnerSide == 0 ? "left" : "right";
  extra["left"] = m.scoreLeft;
  extra["right"] = m.scoreRight;
  bool sent = false;
  for (int attempt = 0; attempt < 5 && !sent; attempt++) {
    drawChecking(d, &check);
    d.display();
    sent = roomAction(room, "report", &extra);
    if (!sent && strcmp(lastError, "No connection") != 0) break;
    if (!sent) serviceWait(1500);
  }
  check.reported = sent;
  // Wait for the other pets' reports (the server gives them 2 minutes)
  unsigned long waitStart = millis();
  while (isStatus(room, "playing") && millis() - waitStart < 150000UL) {
    drawChecking(d, &check);
    d.display();
    serviceWait(2500);
    roomPoll(room);
  }
  if (isStatus(room, "void")) {
    showVoid(d, room);
    return 0;
  }
  if (!isStatus(room, "finished")) {
    // No word from the server: don't show a result it hasn't settled
    showMessage(d, "Result not confirmed", "Check Ganamos later", 3000);
    return 0;
  }
  again = showPickleballResult(d, room, m);
  return bonus;
}

// ============================================================================
// Linking: the owner approves this pet for games with friends, once
// ============================================================================

extern String pairingCode;

// Shows a fresh code for the owner to enter in Ganamos (Connect Pet), and
// waits until the server accepts this pet's secret. Returns true when linked.
static bool linkPetForBets(SSD1306Wire &d) {
  generatePairingCode();  // sent with every config request (X-Pairing-Code)
  String code = pairingCode;
  unsigned long start = millis();
  unsigned long lastCheck = millis();
  holdPressSwallow();
  while (millis() - start < 300000UL) {
    esp_task_wdt_reset();
    soundUpdate();
    d.clear();
    d.setFont(ArialMT_Plain_10);
    d.setTextAlignment(TEXT_ALIGN_LEFT);
    d.drawString(0, 0, "LINK YOUR PET");
    d.drawLine(0, 12, 127, 12);
    d.drawString(0, 14, "In Ganamos: Connect Pet");
    d.setFont(ArialMT_Plain_16);
    d.setTextAlignment(TEXT_ALIGN_CENTER);
    d.drawString(64, 27, code);
    d.setFont(ArialMT_Plain_10);
    d.drawString(64, 50, "Tap: cancel");
    d.display();
    if (holdPressUpdate(anyButtonDown()) != PRESS_NONE) break;
    if (millis() - lastCheck > 5000) {
      fetchGanamosConfig();
      lastCheck = millis();
      if (hasGameSecret()) {
        saveDeviceConfig();  // keep the code the server now has on file
        soundPlay(SND_TURN, NOTES(SND_TURN), false);
        showMessage(d, "Linked!", "Ready to play with friends", 1800);
        return true;
      }
    }
    delay(30);
  }
  showMessage(d, "Not linked yet", "Try again any time", 1600);
  return false;
}

// ============================================================================
// Entry point
// ============================================================================

// Open a room for this game with this bet. Fills room; false on failure.
static bool openRoom(SSD1306Wire &d, uint8_t game, uint16_t bet, Room &room) {
  RadarScreen radar(d, "Opening", "room");
  JsonDocument body;
  body["game"] = petGameApiName(game);
  body["bet"] = bet;
  body["mac"] = espnowGetMacString();
  JsonDocument out;
  if (roomsRequest("/api/game/rooms", &body, out) != 200) {
    showError(d, lastError, "Couldn't open room");
    return false;
  }
  parseRoom(out["room"], room);
  rememberHostNearbyCode(room, out["room"]["nearbyCode"] | "");
  return true;
}

// Join a listed room. Fills room; false on failure.
struct JoinedView {
  RoomPet you, host;
  String room;   // "Chewy's room"
};

// "You're in!": the two pets slide together and meet in a burst of twinkles
static void joinedFrame(SSD1306Wire &d, unsigned long t, void *ctx) {
  JoinedView &v = *(JoinedView *)ctx;
  d.clear();
  float u = roomEase(t / 500.0f);
  int bump = t >= 500 && t < 620 ? 2 : 0;
  if (v.you.ok())
    rsPutMid(d, v.you.frame(0), (int)(-20 + (42 + bump + 20) * u), 35, false, t > 620 ? roomHop((long)t - 620, 500, 3) : 0);
  if (v.host.ok())
    rsPutMid(d, v.host.frame(0), (int)(150 + (86 - bump - 150) * u), 35, false, t > 620 ? roomHop((long)t - 870, 500, 3) : 0, true);
  if (t >= 500 && t < 1200) {
    unsigned long g = t - 500;
    for (int k = 0; k < 8; k++) {
      float a = k * 3.14159265f / 4, r = 6 + min<unsigned long>(g, 400) / 400.0f * 16;
      drawTwinkle(d, 64 + (int)(r * cosf(a)), 30 + (int)(r * sinf(a) * 0.8f), (g / 100 + k) % 2 ? 2 : 3);
    }
  }
  if (t >= 450) rsText(d, 64, t > 600 ? 0 : -6 + (int)(t - 450) / 25, "You're in!", ArialMT_Plain_16, TEXT_ALIGN_CENTER);
  if (t >= 700) rsText(d, 64, 52, v.room, ArialMT_Plain_10, TEXT_ALIGN_CENTER);
  d.display();
}

static void showJoined(SSD1306Wire &d, const Room &room) {
  JoinedView v;
  buildYou(v.you, 2.0f);
  int h = hostIndex(room);
  if (h >= 0 && !room.players[h].isYou) {
    buildPlayer(v.host, room.players[h], 2.0f);
    v.room = rsFit(d, room.players[h].name, 90, ArialMT_Plain_10) + "'s room";
  }
  uiAnimate(d, 1800, joinedFrame, &v, 500);  // a press skips it
}

static bool joinRoom(SSD1306Wire &d, const RoomListing &listing, Room &room) {
  {
    RadarScreen radar(d, "Joining", "room");
    copyStr(room.id, sizeof(room.id), listing.id);
    if (!roomAction(room, "join") || !room.youAreIn) {
      showError(d, lastError, "Couldn't join");
      return false;
    }
  }
  showJoined(d, room);  // display only, once the join has succeeded
  return true;
}

// Play again as a guest: wait (up to 30 s, tap cancels) for the last game's
// host to open a new room for this game with the same bet. Refreshes the
// listing; returns the room's index in it, or -1.
struct RematchView {
  RoomPet host;
  uint8_t game = 0;
  String name;
  const uint8_t *font = ArialMT_Plain_16;   // the small one for a long name
  unsigned long start = 0;
};

// "Waiting for Chewy...": the host's pet with rings pinging out of its face
static void drawRematch(SSD1306Wire &d, void *ctx) {
  RematchView &v = *(RematchView *)ctx;
  unsigned long t = millis() - v.start;
  d.clear();
  rsText(d, 0, 4, "Waiting for", ArialMT_Plain_10, TEXT_ALIGN_LEFT);
  rsDotsText(d, 0, v.font == ArialMT_Plain_16 ? 16 : 18, v.name, t, v.font, TEXT_ALIGN_LEFT);
  int face = v.host.ok() ? 30 - rsPicHeight(v.host.frame(0)) / 10 : 30;
  rsPing(d, 100, face, t, 12, 20, 80, 0, 127, 50);
  if (v.host.ok()) {
    rsPutMid(d, v.host.frame(0), 100, 30, false, roomHop(t, 900, 2), true);
  } else {
    d.setColor(BLACK);
    d.fillCircle(100, 30, 15);
    d.setColor(WHITE);
    rsGameIcon(d, v.game, 86, 16, t);
  }
  rsTapHint(d, 0, 51, "Tap: cancel");
}

static int waitForRematchRoom(SSD1306Wire &d, uint8_t game, const char *host, uint16_t bet,
                              RoomListing *rooms, int &n, int32_t &balance,
                              int8_t hostKind = -1, const char *hostWearing = "") {
  RematchView view;
  view.game = game;
  // The name and its dots stay left of the rings (76 px)
  if (rsWidth(d, String(host) + "...", ArialMT_Plain_16) <= 76) view.name = host;
  else {
    view.font = ArialMT_Plain_10;
    view.name = rsFit(d, host, 76 - rsWidth(d, "...", ArialMT_Plain_10), ArialMT_Plain_10);
  }
  if (hostKind >= 0) roomPetBuild(view.host, (PetKind)hostKind, hostWearing, 2.0f);
  view.start = millis();
  ScreenRedraw redraw(d, drawRematch, &view);  // moving through the waits and the list requests
  unsigned long start = millis();
  while (true) {
    for (int i = 0; i < n; i++) {
      if (rooms[i].bet == bet && strcmp(rooms[i].host, host) == 0) return i;
    }
    if (millis() - start > 30000UL) {
      showMessage(d, "No new room yet", "Pick a room or start one", 1800);
      return -1;
    }
    drawRematch(d, &view);
    d.display();
    if (waitOrPress(2500)) return -1;
    static Room ignored;  // static: keeps ~0.5 KB off the loop task stack
    bool inRoom = false;
    if (!roomsList(game, rooms, n, balance, ignored, inRoom)) return -1;
  }
}

int runFriendsGame(SSD1306Wire &d, uint8_t game, uint8_t *exitTo, const char *joinRoomId) {
  if (exitTo) *exitTo = FRIENDS_EXIT_HOME;
  // Multiplayer is free (no coins): playing with friends is encouraged.
  // A bet room stakes real sats, settled by the server.
  bool startedWifi = false;
  if (!wifiReady()) {
    showMessage(d, "Connecting WiFi...", nullptr, 10);
    if (!wifiEnsureConnected(15000)) {
      showError(d, "WiFi failed", nullptr);
      return 0;
    }
    startedWifi = true;
  }
  struct WifiRestore {
    bool off;
    ~WifiRestore() { if (off) wifiRadioOff(); }
  } wifiRestore{startedWifi};

  // The game secret is claimed through the config request; the server takes it
  // only with the pairing code the owner entered in the app (proof it's theirs)
  if (!hasGameSecret()) {
    showMessage(d, "Getting ready...", nullptr, 10);
    bool ok = fetchGanamosConfig();
    if (!ok) {
      showError(d, "Can't reach Ganamos", nullptr);
      return 0;
    }
    if (!hasGameSecret() && !linkPetForBets(d)) return 0;
  }

  // Play again: the last game's host opens a new room with the same bet and
  // the others join it from the list (finished rooms can't be reopened).
  enum : uint8_t { REMATCH_NONE, REMATCH_HOST, REMATCH_GUEST } rematch = REMATCH_NONE;
  uint16_t rematchBet = 0;
  char rematchHost[NAME_LEN] = "";
  int8_t rematchHostKind = -1;          // the host's look, for the wait (display only)
  char rematchHostWearing[16] = "";
  char finishedId[sizeof(Room::id)] = "";  // the game just played

  int bonus = 0;
  for (int round = 0; round < 20; round++) {
    static RoomListing rooms[ROOM_LIST_MAX];
    int n = 0;
    int32_t balance = 0;
    Room room;
    bool inRoom = false;
    bool joinedDirect = false;
    if (joinRoomId && joinRoomId[0]) {
      // From an invite the player already said yes (and to the bet): straight
      // in, no room list and no second "join". The server checks the rest.
      RoomListing invited;
      copyStr(invited.id, sizeof(invited.id), joinRoomId);
      joinRoomId = nullptr;  // later rounds use the menu as usual
      if (!joinRoom(d, invited, room)) continue;
      joinedDirect = true;
    } else {
      bool listed;
      {
        RadarScreen radar(d, "Finding", "rooms");
        listed = roomsList(game, rooms, n, balance, room, inRoom);
      }
      if (!listed) {
        showError(d, lastError, "Can't reach Ganamos");
        return bonus;
      }
      // The game we just finished isn't one to go back to
      if (inRoom && finishedId[0] && strcmp(room.id, finishedId) == 0) inRoom = false;
    }

    if (joinedDirect) {
      // in the room from the invite
    } else if (!inRoom && rematch != REMATCH_NONE) {
      bool asHost = rematch == REMATCH_HOST;
      rematch = REMATCH_NONE;
      if (asHost) {
        if ((int32_t)rematchBet > balance) {
          showError(d, "Not enough sats", nullptr, 1800);
          continue;
        }
        // A new game is a new bet: confirm it like joining a room with one
        if (rematchBet > 0 && !confirmBet(d, rematchBet, balance)) continue;
        if (!openRoom(d, game, rematchBet, room)) continue;
      } else {
        int idx = waitForRematchRoom(d, game, rematchHost, rematchBet, rooms, n, balance, rematchHostKind,
                                     rematchHostWearing);
        if (idx < 0) continue;  // the MULTIPLAYER menu
        if (!rooms[idx].canAfford) {
          showError(d, "Not enough sats", nullptr, 1800);
          continue;
        }
        if (rooms[idx].bet > 0 && !confirmBet(d, rooms[idx].bet, balance)) continue;
        if (!joinRoom(d, rooms[idx], room)) continue;
      }
    } else if (!inRoom) {
      // Each open room is its own item, named for its host: "Join Skippy",
      // "Join Bo 50 sats". Picking it is the "join"; a bet room then asks
      // about the bet (that's money) and nothing else. More than three open:
      // the first two, then "More rooms (3)" for the list.
      const int MAX_ROOM_ITEMS = 3;
      const int roomItems = n <= MAX_ROOM_ITEMS ? n : MAX_ROOM_ITEMS - 1;
      const bool moreRooms = n > MAX_ROOM_ITEMS;
      static char joinLabels[MAX_ROOM_ITEMS][28];
      char moreLabel[24];
      // "Start a room" opens a free room at once (one step); a game with a
      // bet is its own item, only offered when there are sats to bet.
      const bool canBet = balance >= 10;
      const char *options[MAX_ROOM_ITEMS + 3];
      int count = 0;
      for (int i = 0; i < roomItems; i++) {
        if (rooms[i].bet) snprintf(joinLabels[i], sizeof(joinLabels[i]), "Join %s %u sats", rooms[i].host, (unsigned)rooms[i].bet);
        else snprintf(joinLabels[i], sizeof(joinLabels[i]), "Join %s", rooms[i].host);
        options[count++] = joinLabels[i];
      }
      const int moreIdx = moreRooms ? count : -1;
      if (moreRooms) {
        snprintf(moreLabel, sizeof(moreLabel), "More rooms (%d)", n - roomItems);
        options[count++] = moreLabel;
      }
      const int startIdx = count;
      options[count++] = "Start a room";
      const int betIdx = canBet ? count : -1;
      if (canBet) options[count++] = "Start a bet game";
      options[count++] = "Back";
      int pick = runListMenu("MULTIPLAYER", options, count);
      if (pick < 0) {
        // Back: up to the Solo / Multiplayer list. A timeout goes home.
        if (exitTo && pick == LIST_BACK) *exitTo = FRIENDS_EXIT_BACK;
        return bonus;
      }

      if (pick == startIdx) {
        if (!openRoom(d, game, 0, room)) continue;  // free: straight to the lobby
      } else if (pick == betIdx) {
        int bet = pickBet(d, balance);
        if (bet == LIST_TIMEOUT) return bonus;
        if (bet < 0) continue;  // Back: this menu again
        // Holding on the amount is the yes (it says "sats each, winner gets all")
        if (!openRoom(d, game, (uint16_t)bet, room)) continue;
      } else {
        int idx;
        if (pick == moreIdx) {
          // The rest of the rooms; "No" on a bet goes back to that list
          while (true) {
            idx = browseRooms(d, game, rooms + roomItems, n - roomItems);
            if (idx < 0) break;
            idx += roomItems;
            if (rooms[idx].bet == 0 || confirmBet(d, rooms[idx].bet, balance)) break;
          }
        } else {
          idx = pick;  // a "Join ..." item
          if (!rooms[idx].canAfford) {
            showError(d, "Not enough sats", nullptr, 1800);
            continue;
          }
          if (rooms[idx].bet > 0 && !confirmBet(d, rooms[idx].bet, balance)) continue;
        }
        if (idx == LIST_TIMEOUT) return bonus;
        if (idx < 0) continue;
        if (!joinRoom(d, rooms[idx], room)) continue;
      }
    } else {
      // Back in a room we were already in (after a reboot or a menu exit)
      showMessage(d, "Back to your room", gameLabel(room.game), 1200);
    }

    if (isStatus(room, "open")) {
      LobbyResult lr = runLobby(d, room);
      if (lr != LOBBY_STARTED) continue;  // left or closed: the MULTIPLAYER menu
    }
    bool again = false;
    if (isStatus(room, "playing")) {
      showVersusOnce(d, room);
      bonus += room.game == GAME_PICKLEBALL ? playPickleball(d, room, again) : playTurns(d, room, again);
    } else if (isStatus(room, "finished")) {
      if (room.game != GAME_PICKLEBALL) bonus += showTurnResults(d, room, again);
    } else if (isStatus(room, "void")) {
      showVoid(d, room);
    }
    if (again && isStatus(room, "finished")) {
      copyStr(finishedId, sizeof(finishedId), room.id);
      rematch = room.youAreHost ? REMATCH_HOST : REMATCH_GUEST;
      rematchBet = room.bet;
      rematchHost[0] = 0;
      for (int i = 0; i < room.count; i++) {
        if (room.players[i].isHost) copyName(rematchHost, room.players[i].name);
      }
      rematchHostKind = -1;
      rematchHostWearing[0] = 0;
      int h = hostIndex(room);
      if (h >= 0 && !room.players[h].isYou) {
        rematchHostKind = (int8_t)room.players[h].kind;
        roomCopyBounded(rematchHostWearing, sizeof(rematchHostWearing), room.players[h].wearing);
      }
      round = 0;  // a new game, not a retry
      continue;
    }
    // Leave (or a game that didn't finish): back to the game list
    if (exitTo) *exitTo = FRIENDS_EXIT_GAME_LIST;
    return bonus;
  }
  return bonus;
}
