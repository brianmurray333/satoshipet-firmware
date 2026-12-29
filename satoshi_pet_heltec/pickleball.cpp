#include "pickleball.h"
#include "game_time.h"
#include "config.h"
#include "button_handler.h"
#include "sound.h"
#include "hold_press.h"
#include "ui_bits.h"
#include "economy.h"
#include "pb_cues.h"
#include <esp_task_wdt.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>

// ============================================================================
// Pickleball Game Implementation
// ============================================================================

// Global game state. Only the loop() task reads or writes it: the ESP-NOW
// receive callback (WiFi task) just queues raw packets, which are applied by
// pbProcessRx() from the game loop.
static PickleballState pbState;

// This device's STA MAC (filled at game start)
static uint8_t pbMyMac[6] = {0, 0, 0, 0, 0, 0};

// Countdown beep tracker (reset at every match start)
static int pbLastBeep = -1;

// ---- Pending button presses (host only; loop task only) ----
struct PendingButtonPress { uint8_t playerIndex; uint32_t volleyId; };
#define PB_PRESS_QUEUE_LEN 8
static PendingButtonPress pbButtonQueue[PB_PRESS_QUEUE_LEN];
static uint8_t pbButtonQueueHead = 0;
static uint8_t pbButtonQueueTail = 0;

static void flushButtonQueue() {
  pbButtonQueueHead = 0;
  pbButtonQueueTail = 0;
}

static bool queueButtonPress(uint8_t playerIndex, uint32_t volleyId) {
  uint8_t next = (pbButtonQueueHead + 1) % PB_PRESS_QUEUE_LEN;
  if (next == pbButtonQueueTail) return false;
  pbButtonQueue[pbButtonQueueHead].playerIndex = playerIndex;
  pbButtonQueue[pbButtonQueueHead].volleyId = volleyId;
  pbButtonQueueHead = next;
  return true;
}

static bool dequeueButtonPress(PendingButtonPress &press) {
  if (pbButtonQueueTail == pbButtonQueueHead) return false;
  press = pbButtonQueue[pbButtonQueueTail];
  pbButtonQueueTail = (pbButtonQueueTail + 1) % PB_PRESS_QUEUE_LEN;
  return true;
}

static int playerIndexForMac(const uint8_t *mac) {
  for (int i = 0; i < pbState.playerCount && i < MAX_GAME_PLAYERS; i++)
    if (memcmp(pbState.players[i].mac, mac, 6) == 0) return i;
  return -1;
}

// Clients accept host messages only from players[0] (the lobby creator).
static bool isFromHost(const uint8_t *mac) {
  return pbState.playerCount > 0 && memcmp(pbState.players[0].mac, mac, 6) == 0;
}

static bool macIsZero(const uint8_t *mac) {
  for (int i = 0; i < 6; i++) if (mac[i]) return false;
  return true;
}

// With exactly 3 players the CPU takes the empty quadrant. Every pet computes
// this from the same roster (room seats / GAME_START), so they all agree.
static void pbSetupCpu() {
  pbState.cpuActive = false;
  if (pbState.playerCount != 3) return;
  bool taken[2][2] = {{false, false}, {false, false}};
  for (int i = 0; i < 3; i++) {
    const ESPNowPlayer &p = pbState.players[i];
    if (p.side > 1 || p.position > 1 || taken[p.side][p.position]) return;  // bad roster: no CPU
    taken[p.side][p.position] = true;
  }
  for (uint8_t side = 0; side < 2; side++) {
    for (uint8_t pos = 0; pos < 2; pos++) {
      if (!taken[side][pos]) {
        pbState.cpuActive = true;
        pbState.cpuSide = side;
        pbState.cpuPosition = pos;
        return;
      }
    }
  }
}

static bool pbIsCpu(uint8_t idx) {
  return pbState.cpuActive && idx == PB_CPU_IDX;
}

static bool pbValidTarget(uint8_t idx) {
  return idx < pbState.playerCount || pbIsCpu(idx);
}

static uint8_t pbSideOf(uint8_t idx) {
  return pbIsCpu(idx) ? pbState.cpuSide : pbState.players[idx].side;
}

static uint8_t mySide() {
  return pbState.myPlayerIndex < MAX_GAME_PLAYERS
    ? pbState.players[pbState.myPlayerIndex].side : 0;
}

// Forward declarations
static void renderCourt(SSD1306Wire &display);
static void renderCountdown(SSD1306Wire &display, unsigned long elapsed);
static void renderBallTravel(SSD1306Wire &display);
static void renderBallLanded(SSD1306Wire &display);
static void renderPointResult(SSD1306Wire &display);
static void pbPlayerLabel(int i, char out[4]);
static void pbNoteLanding();
static void drawPaddle(SSD1306Wire &display, int px, int py, float deg);
static void pbForgetLanding();
static void renderGameOver(SSD1306Wire &display, unsigned long t);
static void renderScore(SSD1306Wire &display);
static void sendGameStateToPlayers();
static void handleLocalButtonPress();
static void awardPoint(uint8_t scoringSide, uint8_t reason);
static void pbHostOutOfTurnPress(uint8_t playerIdx);

// Sound effects defined in main .ino (blocking, menu-only)
extern void playButtonChirp();
extern void playMenuSelectTone();
extern void playMenuSelectToneBlocking();
extern bool anyButtonDown();

#ifndef RGB_LED
#define RGB_LED 35
#endif

// Button pins
#ifndef BUTTON_PIN_PRG
#define BUTTON_PIN_PRG 0
#endif
#ifndef BUTTON_PIN_EXTERNAL
#define BUTTON_PIN_EXTERNAL 2
#endif

// ============================================================================
// Sound Effects (non-blocking; see sound.h). All respect quiet hours.
// ============================================================================

#define PB_NOTE_COUNT(a) ((uint8_t)(sizeof(a) / sizeof((a)[0])))

static const ToneNote PB_SND_HIT[]   = {{1200, 30}, {1600, 40}};
static const ToneNote PB_SND_POINT[] = {{880, 80}, {1100, 80}, {1320, 150}};
static const ToneNote PB_SND_MISS[]  = {{400, 120}, {300, 150}};
static const ToneNote PB_SND_BEEP[]  = {{800, 80}};
static const ToneNote PB_SND_GO[]    = {{1200, 150}};
// The win jingle is the first PB_SND_WIN_NOTES notes of this tune.
static const ToneNote PB_SND_VICTORY[] = {
  {523, 100}, {659, 100}, {784, 100}, {1047, 150}, {784, 80}, {1047, 150},
  {1319, 200}, {1568, 400}
};
#define PB_SND_WIN_NOTES 6

static void playPickleballHit()       { soundPlay(PB_SND_HIT, PB_NOTE_COUNT(PB_SND_HIT), false); }
static void playPickleballPoint()     { soundPlay(PB_SND_POINT, PB_NOTE_COUNT(PB_SND_POINT), false); }
static void playPickleballMiss()      { soundPlay(PB_SND_MISS, PB_NOTE_COUNT(PB_SND_MISS), false); }
static void playCountdownBeep()       { soundPlay(PB_SND_BEEP, PB_NOTE_COUNT(PB_SND_BEEP), false); }
static void playCountdownGo()         { soundPlay(PB_SND_GO, PB_NOTE_COUNT(PB_SND_GO), false); }
static void playPickleballWin()       { soundPlay(PB_SND_VICTORY, PB_SND_WIN_NOTES, false); }

// delay() replacement that keeps the sound sequencer and watchdog serviced
static void pbWait(unsigned long ms) {
  unsigned long start = millis();
  while (millis() - start < ms) {
    soundUpdate();
    esp_task_wdt_reset();
    delay(5);
  }
}

// ============================================================================
// Input: both buttons debounced and combined into one logical button
// ============================================================================

struct PbInput {
  DebouncedButton prg;
  DebouncedButton ext;
  bool down;
};

static void pbInputInit(PbInput &in) {
  debounceInit(in.prg, BUTTON_PIN_PRG);
  debounceInit(in.ext, BUTTON_PIN_EXTERNAL);
  in.down = debounceIsDown(in.prg) || debounceIsDown(in.ext);
}

// True once per debounced press of either button (both together = one press)
static bool pbInputPressed(PbInput &in, unsigned long now) {
  debounceUpdate(in.prg, now);
  debounceUpdate(in.ext, now);
  bool d = debounceIsDown(in.prg) || debounceIsDown(in.ext);
  bool edge = d && !in.down;
  in.down = d;
  return edge;
}

static bool pbRawButtonDown() {
  return digitalRead(BUTTON_PIN_PRG) == LOW || digitalRead(BUTTON_PIN_EXTERNAL) == LOW;
}

// ============================================================================
// Reliable host broadcasts (POINT_SCORED / GAME_OVER): 3 copies, same sequence
// ============================================================================

#define PB_RELIABLE_COPIES 3
#define PB_RELIABLE_GAP_MS 30
static uint8_t pbReliableBuf[32];
static uint8_t pbReliableLen = 0;
static uint8_t pbReliableRemaining = 0;
static unsigned long pbReliableNextAt = 0;

static void pbSendReliable(const void *msg, size_t len) {
  espnowBroadcast((const uint8_t *)msg, len);
  if (len > sizeof(pbReliableBuf)) { pbReliableRemaining = 0; return; }
  memcpy(pbReliableBuf, msg, len);
  pbReliableLen = (uint8_t)len;
  pbReliableRemaining = PB_RELIABLE_COPIES - 1;
  pbReliableNextAt = millis() + PB_RELIABLE_GAP_MS;
}

static void pbServiceReliable(unsigned long now) {
  if (pbReliableRemaining && (long)(now - pbReliableNextAt) >= 0) {
    espnowBroadcast(pbReliableBuf, pbReliableLen);
    pbReliableRemaining--;
    pbReliableNextAt = now + PB_RELIABLE_GAP_MS;
  }
}

// Send any remaining copies now (before a blocking HTTP call)
static void pbFlushReliable() {
  while (pbReliableRemaining) {
    delay(PB_RELIABLE_GAP_MS);
    espnowBroadcast(pbReliableBuf, pbReliableLen);
    pbReliableRemaining--;
  }
}

// ============================================================================
// Match transitions
// ============================================================================

// Enter COUNTDOWN for a freshly confirmed match (host after all ACKs, client
// on accepted GAME_START). Clears all per-match volatile tracking.
static void pbStartMatch(unsigned long now) {
  pbState.phase = PB_PHASE_COUNTDOWN;
  pbState.phaseStartTime = now;
  pbState.volleyId = 0;
  pbState.buttonPressCount = 0;
  pbState.hitConfirmed = false;
  pbState.confirmDeadline = 0;
  pbState.volleyCount = 0;
  pbState.lastHitSide = 255;
  flushButtonQueue();
  for (int i = 0; i < MAX_GAME_PLAYERS; i++) pbState.playerLastSeen[i] = now;
  pbState.lastPresencePing = now;
  pbState.lastHostRx = now;
  pbLastBeep = -1;
}

// Enter GAME_OVER once (duplicate GAME_OVER packets are ignored) and play the
// result sound. Sats move only when the server settles the room.
static void pbEnterGameOver(uint8_t winnerSide) {
  if (pbState.phase == PB_PHASE_GAME_OVER) return;
  pbState.phase = PB_PHASE_GAME_OVER;
  pbState.phaseStartTime = millis();
  if (winnerSide == mySide()) playPickleballWin();
  else playPickleballMiss();
}

// ============================================================================
// ESP-NOW packet handling (loop task; packets queued by espnow_comm)
// ============================================================================

static void pbHandleHostPacket(const uint8_t *mac, const uint8_t *data, unsigned long now) {
  int sender = playerIndexForMac(mac);
  if (sender <= 0) return;  // unknown device, or our own MAC
  uint8_t msgType = data[0];

  if (msgType == MSG_BUTTON_PRESS) {
    ButtonPressMessage msg;
    memcpy(&msg, data, sizeof(msg));
    if (msg.generation != pbState.matchGeneration ||
        msg.sequence <= pbState.playerButtonSequence[sender]) return;
    pbState.playerButtonSequence[sender] = msg.sequence;
    pbState.playerLastSeen[sender] = now;
    // Presses count for the volley currently waiting on a hit; any other
    // press while the ball is in play may be an extra one (see below)
    if (pbState.phase == PB_PHASE_BALL_LANDED && msg.volleyId == pbState.volleyId) {
      queueButtonPress((uint8_t)sender, msg.volleyId);
    } else {
      pbHostOutOfTurnPress((uint8_t)sender);
    }
  }
  else if (msgType == MSG_LOBBY_READY) {
    LobbyReadyMessage msg;
    memcpy(&msg, data, sizeof(msg));
    if (msg.generation != pbState.matchGeneration) return;
    if (!pbState.players[sender].ready) Serial.printf("Player %d ESP-NOW ready\n", sender);
    pbState.players[sender].ready = true;
    pbState.playerLastSeen[sender] = now;
  }
  else if (msgType == MSG_GAME_START_ACK) {
    GameStartAckMessage msg;
    memcpy(&msg, data, sizeof(msg));
    if (msg.generation != pbState.matchGeneration) return;
    pbState.startAcknowledged[sender] = true;
    pbState.playerLastSeen[sender] = now;
  }
  else if (msgType == MSG_PONG) {
    PingMessage msg;
    memcpy(&msg, data, sizeof(msg));
    if (msg.generation == pbState.matchGeneration) pbState.playerLastSeen[sender] = now;
  }
}

static void pbSendStartAck(const uint8_t *mac) {
  GameStartAckMessage ack;
  ack.type = MSG_GAME_START_ACK;
  ack.generation = pbState.matchGeneration;
  ack.playerIndex = pbState.myPlayerIndex;
  espnowSend(mac, (uint8_t *)&ack, sizeof(ack));
}

static void pbHandleClientPacket(const uint8_t *mac, const uint8_t *data, unsigned long now) {
  if (!isFromHost(mac)) return;
  uint8_t msgType = data[0];

  if (msgType == MSG_GAME_START) {
    GameStartMessage msg;
    memcpy(&msg, data, sizeof(msg));
    if (msg.playerCount < 2 || msg.playerCount > MAX_GAME_PLAYERS) return;
    if (msg.yourIndex == 0 || msg.yourIndex >= msg.playerCount) return;
    for (int i = 0; i < msg.playerCount; i++) {
      if (msg.sides[i] > 1 || msg.positions[i] > 1) return;
    }
    if (pbState.matchGeneration != 0 && msg.generation < pbState.matchGeneration) return;
    if (pbState.startReceived && msg.generation == pbState.matchGeneration) {
      pbSendStartAck(mac);  // duplicate (our ACK was lost): re-ACK only
      return;
    }
    if (pbState.phase != PB_PHASE_LOBBY && pbState.phase != PB_PHASE_ESPNOW_SYNC) return;

    pbState.matchGeneration = msg.generation;
    pbState.lastReceivedSequence = msg.sequence;
    pbState.myPlayerIndex = msg.yourIndex;
    pbState.playerCount = msg.playerCount;
    for (int i = 0; i < msg.playerCount; i++) {
      pbState.players[i].petInitial = msg.initials[i];
      pbState.players[i].side = msg.sides[i];
      pbState.players[i].position = msg.positions[i];
    }
    pbSetupCpu();
    pbState.startReceived = true;
    pbStartMatch(now);
    pbSendStartAck(mac);
    Serial.printf("Game starting! I'm player %d of %d\n", msg.yourIndex, msg.playerCount);
    return;
  }

  if (msgType == MSG_PING) {
    PingMessage ping;
    memcpy(&ping, data, sizeof(ping));
    if (ping.generation != pbState.matchGeneration) return;
    pbState.lastHostRx = now;
    PingMessage pong;
    pong.type = MSG_PONG;
    pong.generation = pbState.matchGeneration;
    pong.timestamp = now;
    espnowSend(mac, (uint8_t *)&pong, sizeof(pong));
    return;
  }

  // Everything below requires an accepted GAME_START for this generation
  if (!pbState.startReceived) return;

  if (msgType == MSG_GAME_STATE) {
    GameStateMessage msg;
    memcpy(&msg, data, sizeof(msg));
    if (msg.generation != pbState.matchGeneration || msg.sequence <= pbState.lastReceivedSequence) return;
    // Host only broadcasts state for COUNTDOWN..BALL_LANDED
    if (msg.phase < PB_PHASE_COUNTDOWN || msg.phase > PB_PHASE_BALL_LANDED) return;
    if (!pbValidTarget(msg.targetPlayerIdx)) return;
    if (msg.ballSide > 1 || msg.ballZone > 1 || msg.servingSide > 1) return;
    if (pbState.phase == PB_PHASE_GAME_OVER) return;
    pbState.lastReceivedSequence = msg.sequence;
    pbState.lastHostRx = now;

    PickleballPhase newPhase = (PickleballPhase)msg.phase;
    if (newPhase != pbState.phase) {
      pbState.phaseStartTime = now;
      pbState.ballAnimFrame = 0;
    }
    pbState.phase = newPhase;
    pbState.ballSide = msg.ballSide;
    pbState.ballZone = msg.ballZone;
    pbState.scoreLeft = msg.scoreLeft;
    pbState.scoreRight = msg.scoreRight;
    pbState.servingSide = msg.servingSide;
    pbState.targetPlayerIdx = msg.targetPlayerIdx;
    pbState.volleyId = msg.volleyId;
    pbState.reactionDeadline = now + msg.reactionTimeMs;
  }
  else if (msgType == MSG_POINT_SCORED) {
    PointScoredMessage msg;
    memcpy(&msg, data, sizeof(msg));
    // Host sends 3 copies with one sequence; the sequence check drops repeats
    if (msg.generation != pbState.matchGeneration || msg.sequence <= pbState.lastReceivedSequence) return;
    if (msg.scoringSide > 1 || msg.reason > PB_MISS_DISCONNECTED) return;
    if (pbState.phase == PB_PHASE_GAME_OVER) return;
    pbState.lastReceivedSequence = msg.sequence;
    pbState.lastHostRx = now;
    pbState.scoreLeft = msg.scoreLeft;
    pbState.scoreRight = msg.scoreRight;
    pbState.lastPointWinner = msg.scoringSide;
    pbState.lastPointReason = msg.reason;
    pbState.phase = PB_PHASE_POINT_RESULT;
    pbState.phaseStartTime = now;

    if (msg.scoringSide == mySide()) playPickleballPoint();
    else playPickleballMiss();
  }
  else if (msgType == MSG_GAME_OVER) {
    GameOverMessage msg;
    memcpy(&msg, data, sizeof(msg));
    if (msg.generation != pbState.matchGeneration || msg.sequence <= pbState.lastReceivedSequence) return;
    if (msg.winnerSide > 1) return;
    pbState.lastReceivedSequence = msg.sequence;
    pbState.lastHostRx = now;
    pbState.scoreLeft = msg.scoreLeft;
    pbState.scoreRight = msg.scoreRight;
    pbEnterGameOver(msg.winnerSide);
  }
}

// Drain the ESP-NOW receive queue (call from the game loop)
static void pbProcessRx(unsigned long now) {
  ESPNowRxPacket pkt;
  uint8_t budget = ESPNOW_RX_QUEUE_LEN;
  while (budget-- && espnowReceive(pkt)) {
    if (pkt.len < 1) continue;   // lengths were validated per type on receive
    if (pbState.isHost) pbHandleHostPacket(pkt.mac, pkt.data, now);
    else pbHandleClientPacket(pkt.mac, pkt.data, now);
  }
}

// ============================================================================
// Practice (offline, single player)
// ============================================================================

// pbWait() that keeps sampling the buttons (every 5 ms, through the shared
// debounce). Returns true if a press began during the wait.
static bool pbWaitWatch(PbInput &input, unsigned long ms) {
  bool pressed = false;
  unsigned long start = millis();
  while (millis() - start < ms) {
    if (pbInputPressed(input, millis())) pressed = true;
    soundUpdate();
    esp_task_wdt_reset();
    delay(5);
  }
  return pressed;
}

// Solo: a rally streak against the CPU, which returns every ball a little
// faster each time. One missed return ends the game; the score (returns in a
// row) goes to the Pickleball leaderboard like a Flappy score.
static const int PB_SOLO_REACTION_MIN = 320;
int finishGameWithScore(SSD1306Wire &display, uint8_t game, int score);  // pet_blob.cpp  // solo keeps speeding up past the multiplayer floor

// Before the first solo rally: a "How to play" card, then the rules acted
// out on the court as a DEMO (tagged on every frame, so it can't be mistaken
// for the game), then "Ready to play? Press to start". A press during the
// card or demo jumps to the Ready screen; the rally only starts on a fresh
// press there. "Play again" goes straight to the Ready screen.

// The "DEMO" tag (inverted, top left) and the rule beside it
static void pbDemoHeader(SSD1306Wire &display, const char *rule) {
  display.setFont(ArialMT_Plain_10);
  display.drawRect(0, 0, 31, 12);
  display.setTextAlignment(TEXT_ALIGN_CENTER);
  display.drawString(15, 0, "DEMO");
  display.setTextAlignment(TEXT_ALIGN_LEFT);
  display.drawString(35, 0, rule);
  display.setTextAlignment(TEXT_ALIGN_CENTER);
}

// Waits for the button to be let go, then a new press. False after timeoutMs.
static bool pbWaitFreshPress(unsigned long timeoutMs, void (*frame)(SSD1306Wire &, unsigned long), SSD1306Wire &display) {
  unsigned long start = millis();
  bool armed = !pbRawButtonDown();
  long lastStep = -1;
  while (millis() - start < timeoutMs) {
    unsigned long t = millis() - start;
    bool down = pbRawButtonDown();
    if (!down) armed = true;
    else if (armed && t > 250) return true;
    long step = (long)(t / 50);
    if (step != lastStep) { lastStep = step; frame(display, t); }
    soundUpdate();
    esp_task_wdt_reset();
    delay(5);
  }
  return false;
}

static void pbReadyFrame(SSD1306Wire &display, unsigned long t) {
  display.clear();
  // A top score to aim for (pb_cues.h): "Beat Chewy" / 2,550 / your best
  if (pbTargetDraw(display, "Press to start", (t / 500) % 2 == 0)) {
    display.display();
    return;
  }
  display.setTextAlignment(TEXT_ALIGN_CENTER);
  display.setFont(ArialMT_Plain_16);
  display.drawString(64, 2, "Ready to play?");
  // a little paddle and ball bobbing between the lines
  int bob = (int)((t / 120) % 8);
  bob = bob < 4 ? bob : 8 - bob;
  drawPaddle(display, 54, 46, 20.0f);
  uiDot(display, 72, 38 - bob);
  display.setFont(ArialMT_Plain_10);
  if ((t / 500) % 2 == 0) display.drawString(64, 51, "Press to start");
  // "Your best: 24" under the title on a run with cues (pb_cues.h)
  pbCueDrawLine(display, 0, PB_PAUSE_READY, 20);
  display.display();
}

// Returns true to start the rally, false if nobody pressed for a minute
static bool pbPracticeIntro(SSD1306Wire &display, bool showDemo) {
  if (showDemo) {
    auto drawDemoHeader = [&](const char *rule) { pbDemoHeader(display, rule); };
    auto court = [&]() {
      display.drawRect(PB_COURT_X, PB_COURT_Y, PB_COURT_W, PB_COURT_H);
      display.drawLine(PB_NET_X, PB_COURT_Y, PB_NET_X, PB_COURT_Y + PB_COURT_H);
      display.drawLine(PB_COURT_X, PB_COURT_MID_Y, PB_COURT_X + PB_COURT_W, PB_COURT_MID_Y);
    };
    // One acted-out rule: the ball comes in to zone y, the presses show, the
    // paddle swings it back. Times are within the page.
    auto act = [&](unsigned long t, int zoneY, int presses, const char *title) {
      display.clear();
      drawDemoHeader(title);
      court();
      const unsigned long IN_END = 1000, PRESS1 = 1350, PRESS2 = 1750;
      unsigned long swingAt = presses == 1 ? PRESS1 + 150 : PRESS2 + 150;
      int bx, by;
      if (t < IN_END) {  // CPU's ball flies in, with an arc
        float u = t / (float)IN_END;
        bx = 99 + (int)((29 - 99) * u);
        by = PB_COURT_MID_Y + (int)((zoneY - PB_COURT_MID_Y) * u) - (int)(10 * u * (1 - u));
        if (t < 160) drawPaddle(display, 99 + 11, PB_COURT_MID_Y + 9, 60.0f - t * 0.4f);
      } else if (t < swingAt) {  // waiting for the presses
        bx = 29; by = zoneY;
        int shown = t >= PRESS2 && presses == 2 ? 2 : t >= PRESS1 ? 1 : 0;
        if (shown) {
          // the press count pops up big beside the ball, the zone flashes
          display.setFont(ArialMT_Plain_16);
          display.drawString(46, zoneY - 9, String(shown));
          display.setFont(ArialMT_Plain_10);
          unsigned long since = t - (shown == 2 ? PRESS2 : PRESS1);
          if (since < 90) {
            int zy = zoneY < PB_COURT_MID_Y ? PB_COURT_Y : PB_COURT_MID_Y;
            display.drawRect(PB_COURT_X + 2, zy + 2, PB_NET_X - PB_COURT_X - 4, PB_COURT_MID_Y - PB_COURT_Y - 4);
          }
        }
      } else {  // swing and send it back
        unsigned long st = t - swingAt;
        float ang = st < 90 ? -60.0f + st * 0.66f : st < 300 ? min(45.0f, (st - 90) * 0.4f) : 999;
        if (ang < 900) drawPaddle(display, 29 - 11, zoneY + 9, ang);
        float u = min(1.0f, st / 850.0f);
        bx = 29 + (int)((99 - 29) * u);
        by = zoneY + (int)((PB_COURT_MID_Y - zoneY) * u) - (int)(10 * u * (1 - u));
        if (st > 80 && st < 900) {
          display.setFont(ArialMT_Plain_10);
          display.drawString(80, PB_COURT_MID_Y - 6, "Nice!");
        }
      }
      uiDot(display, bx, by);
      display.display();
    };


    // Times within the how-to: card, two acted rules, the timing rule
    // A little longer than before (it was over before it sank in)
    const unsigned long CARD = 2000, PAGE_A = CARD, PAGE_B = CARD + 4000, PAGE_C = CARD + 8000, END = CARD + 11000;
    unsigned long start = millis();
    bool armed = !pbRawButtonDown();
    long lastStep = -1;
    int lastPressSound = -1;
    while (true) {
      unsigned long t = millis() - start;
      if (t >= END) break;
      bool down = pbRawButtonDown();
      if (!down) armed = true;
      else if (armed && t > 400) break;  // skip to the Ready screen
      long step = (long)(t / 40);
      if (step == lastStep) { soundUpdate(); esp_task_wdt_reset(); delay(5); continue; }
      lastStep = step;
      if (t < PAGE_A) {
        display.clear();
        display.setTextAlignment(TEXT_ALIGN_CENTER);
        display.setFont(ArialMT_Plain_10);
        display.drawString(64, 6, "PICKLEBALL");
        display.setFont(ArialMT_Plain_16);
        display.drawString(64, 22, "How to play");
        display.setFont(ArialMT_Plain_10);
        display.drawString(64, 50, "Press to skip");
        display.display();
      } else if (t < PAGE_B) {
        unsigned long pt = t - PAGE_A;
        act(pt, 23, 1, "High ball: press 1x");
        int snd = pt >= 1350 ? 1 : 0;
        if (snd != lastPressSound && snd) playPickleballHit();
        lastPressSound = snd;
      } else if (t < PAGE_C) {
        unsigned long pt = t - PAGE_B;
        act(pt, 48, 2, "Low ball: press 2x");
        int snd = pt >= 1750 ? 12 : pt >= 1350 ? 11 : 10;
        if (snd != lastPressSound && snd > 10) playPickleballHit();
        lastPressSound = snd;
      } else {
        display.clear();
        pbDemoHeader(display, "One more rule");
        display.setTextAlignment(TEXT_ALIGN_CENTER);
        display.setFont(ArialMT_Plain_16);
        display.drawString(64, 18, "Wait for the ball");
        display.drawString(64, 36, "to reach you");
        display.display();
      }
      soundUpdate();
      esp_task_wdt_reset();
      delay(5);
    }
  }

  // Ready? Starts only on a new press, so the player knows the game is on
  if (!pbWaitFreshPress(60000, pbReadyFrame, display)) return false;
  display.clear();
  display.setTextAlignment(TEXT_ALIGN_CENTER);
  display.setFont(ArialMT_Plain_24);
  display.drawString(64, 18, "GO!");
  display.display();
  playCountdownGo();
  unsigned long goAt = millis();
  while (millis() - goAt < 600) { soundUpdate(); esp_task_wdt_reset(); delay(5); }
  return true;
}

// One rally, through the shared game-over/leaderboard screens. Returns the
// happiness added; the streak goes to streakOut.
// finish: false before the pet is set up (no happiness, no game-over card
// here: the caller shows its own).
static int pbPracticeRally(SSD1306Wire &display, int &streakOut, bool showDemo, bool &started, bool finish = true) {
  Serial.println(F("Starting Pickleball solo (rally streak)"));

  PbInput input;
  pbInputInit(input);  // also configures both pins as INPUT_PULLUP

  int streak = 0;           // returns in a row: the score
  bool ballAtPlayer = true;
  // "PRESS 1" / "PRESS 2" (and the digit by the ball) only the first time the
  // ball comes to each half; after that the player knows
  bool hintedZone[2] = {false, false};
  bool hintNow = true;

  // swingSide: 0 = your paddle (left), 1 = the CPU's (right), -1 = none;
  // swingDeg is its angle this frame, at the zone it hits from (swingY)
  auto drawPracticeCourt = [&](bool ballVisible, uint8_t requiredPresses,
                               const char *status, int ballX, int ballY,
                               int swingSide = -1, float swingDeg = 0, int swingY = 0) {
    char buf[20];
    display.clear();
    display.setFont(ArialMT_Plain_10);
    display.setTextAlignment(TEXT_ALIGN_LEFT);
    snprintf(buf, sizeof(buf), "%d", streak);
    // No pet here: twinkles right of the score when close to the best; past
    // it, a small crown in the corner with the score moved over for it
    pbCueScore(streak);
    int scoreX = pbCueCrownOn() ? 10 : 0;
    display.drawString(scoreX, 0, buf);
    int scoreW = display.getStringWidth(buf);
    pbCueCrown(display, 4, 7, true);
    pbCueSparkles(display, scoreX, 0, scoreW, 11, PB_RIGHT);
    display.drawRect(PB_COURT_X, PB_COURT_Y, PB_COURT_W, PB_COURT_H);
    display.drawLine(PB_NET_X, PB_COURT_Y, PB_NET_X, PB_COURT_Y + PB_COURT_H);
    display.drawLine(PB_COURT_X, PB_COURT_MID_Y,
                     PB_COURT_X + PB_COURT_W, PB_COURT_MID_Y);
    if (swingSide == 0) drawPaddle(display, 29 - 11, swingY + 9, swingDeg);
    if (swingSide == 1) drawPaddle(display, 99 + 11, swingY + 9, swingDeg);
    if (ballVisible) {
      uiDot(display, ballX, ballY);
      if (ballAtPlayer && ballX == 29 && hintNow) {
        display.setTextAlignment(TEXT_ALIGN_CENTER);
        display.drawString(29, ballY - 7, requiredPresses == 1 ? "1" : "2");
      }
    }
    if (status && status[0] && hintNow) {
      display.setTextAlignment(TEXT_ALIGN_CENTER);
      display.drawString(64, 52, status);
    }
    pbCueFlash(display);
    display.display();
  };

  // Cues on a scored rally only (not the practice before setup)
  if (finish) pbCueBegin(GAME_PICKLEBALL);
  started = pbPracticeIntro(display, showDemo);
  if (!started) {
    pbCueEnd();
    streakOut = 0;
    return 0;
  }

  while (pbRawButtonDown()) {
    esp_task_wdt_reset();
    delay(10);
  }
  pbInputInit(input);

  bool missed = false;
  const char *missLabel = "MISSED";
  int lastHitY = PB_COURT_MID_Y;  // where the ball was last struck from (the serve: mid court)
  while (!missed) {
    uint8_t zone = random(0, 2);
    uint8_t requiredPresses = zone == 0 ? 1 : 2;
    hintNow = !ballAtPlayer || !hintedZone[zone];  // only matters on our side

    // Fly from the hitter to the receiving court. The small parabolic arc
    // makes direction and timing legible without doing more than eight OLED
    // transfers per volley.
    const int startX = ballAtPlayer ? 99 : 29;
    const int endX = ballAtPlayer ? 29 : 99;
    const int startY = lastHitY;  // leaves from where it was hit
    const int endY = zone == 0 ? 23 : 48;
    // While our return flies to the CPU and until it hits back, a press is
    // an extra press and ends the rally. While the CPU's ball flies at us,
    // an early press doesn't count (and isn't a fault).
    bool extraPress = false;
    for (int frame = 1; frame <= 8 && !extraPress; frame++) {
      int ballX = startX + ((endX - startX) * frame) / 8;
      int ballY = startY + ((endY - startY) * frame) / 8;
      int arc = (8 * frame * (8 - frame)) / 16;
      ballY -= arc;
      // The hitter's paddle swings through the ball over the first frames
      float swing = frame <= 1 ? -60.0f : frame == 2 ? 0.0f : frame == 3 ? 45.0f : 999.0f;
      int side = swing > 900 ? -1 : (ballAtPlayer ? 1 : 0);
      if (side == 1) swing = -swing;
      drawPracticeCourt(true, requiredPresses, "", ballX, ballY, side, swing, startY);
      bool pressed = pbWaitWatch(input, PB_BALL_TRAVEL_MS / 8);
      if (pressed && !ballAtPlayer) extraPress = true;
    }

    lastHitY = endY;

    if (!ballAtPlayer) {
      // The CPU always returns, a little sooner as the rally grows.
      if (!extraPress && pbWaitWatch(input, max(160, 520 - streak * 25))) extraPress = true;
      if (extraPress) {
        missed = true;
        missLabel = "EXTRA PRESS";
        break;
      }
      ballAtPlayer = true;
      continue;
    }

    unsigned long reactionWindow = max(PB_SOLO_REACTION_MIN,
      (int)PB_REACTION_TIME_START - streak * PB_REACTION_STEP);
    unsigned long reactStart = millis();
    uint8_t pressCount = 0;
    unsigned long confirmStart = 0;
    bool confirming = false;
    hintedZone[zone] = true;
    drawPracticeCourt(true, requiredPresses,
                      requiredPresses == 1 ? "PRESS 1" : "PRESS 2",
                      29, zone == 0 ? 23 : 48);
    hintNow = true;  // miss labels and other statuses still show

    while (true) {
      unsigned long now = millis();
      bool inWindow = now - reactStart < reactionWindow;
      bool inConfirm = confirming && now - confirmStart < PB_CONFIRM_WINDOW_MS;
      if (!inWindow && !inConfirm) break;
      if (pbInputPressed(input, now)) {
        pressCount++;
        playPickleballHit();
        if (pressCount == requiredPresses) {
          confirming = true;
          confirmStart = now;
        }
      }
      if (pressCount > requiredPresses) break;
      soundUpdate();
      esp_task_wdt_reset();
      delay(5);
    }

    if (pressCount == requiredPresses) {
      streak++;
      ballAtPlayer = false;
    } else {
      missed = true;
      missLabel = pressCount > requiredPresses ? "TOO MANY" : "MISSED";
    }
  }

  Serial.printf("Pickleball rally over: %d returns\n", streak);
  drawPracticeCourt(false, 1, missLabel, 0, 0);
  playPickleballMiss();
  pbWait(900);
  soundStop();
  while (pbRawButtonDown()) {  // don't carry a held press into the result screens
    esp_task_wdt_reset();
    delay(10);
  }
  streakOut = streak;
  if (!finish) {
    pbCueEnd();
    return 0;
  }
  return finishGameWithScore(display, GAME_PICKLEBALL, streak);
}

// One solo rally (free: no coin cost). The caller offers "Play again" or the
// game list afterwards, like every solo game. showDemo: the how-to on the
// Ready screen (first rally only). *started is false when nobody pressed on
// the Ready screen; *streak gets the returns.
int handlePickleballPractice(SSD1306Wire &display, bool showDemo, int *streak, bool *started, bool finish) {
  int s = 0;
  bool st = false;
  int happiness = pbPracticeRally(display, s, showDemo, st, finish);
  if (streak) *streak = s;
  if (started) *started = st;
  return happiness;
}

// ============================================================================
// Multiplayer
// ============================================================================

// Restores the radio on every exit path from handlePickleballRoomMatch():
// ESP-NOW off; WiFi off again if the game turned it on, otherwise modem
// sleep re-enabled (it is disabled during the game for ESP-NOW latency).
// Defined in satoshi_pet_heltec.ino
void wifiRadioOff();
bool wifiReady();

struct PbRadioSession {
  bool wifiStartedByGame = false;
  bool espnowActive = false;
  ~PbRadioSession() {
    soundStop();
    if (espnowActive) espnowDeinit();
    if (wifiStartedByGame) {
      wifiRadioOff();  // also resets the WiFi state machine + shared TLS client
    } else if (WiFi.getMode() != WIFI_OFF) {
      WiFi.setSleep(true);
    }
    digitalWrite(RGB_LED, LOW);
  }
};

static void pbShowMessage(SSD1306Wire &display, const char *line1, const char *line2) {
  display.clear();
  display.setFont(ArialMT_Plain_10);
  display.setTextAlignment(TEXT_ALIGN_CENTER);
  if (line1) display.drawString(64, line2 ? 18 : 25, line1);
  if (line2) display.drawString(64, 34, line2);
  display.display();
}

// Cheap fingerprint of everything static screens show; a change => redraw.
static uint32_t pbRenderSignature(unsigned long now) {
  uint32_t h = 2166136261u;
  auto mix = [&h](uint32_t v) { h = (h ^ v) * 16777619u; };
  mix(pbState.phase);
  mix(pbState.playerCount);
  mix(pbState.myPlayerIndex);
  mix(pbState.isHost);
  mix(pbState.scoreLeft);
  mix(pbState.scoreRight);
  mix(pbState.lastPointWinner);
  mix(pbState.lastPointReason);
  for (int i = 0; i < pbState.playerCount && i < MAX_GAME_PLAYERS; i++) {
    mix((uint8_t)pbState.players[i].petInitial);
    mix(pbState.players[i].side);
    mix(pbState.players[i].position);
  }
  if (pbState.phase == PB_PHASE_COUNTDOWN) {
    mix((now - pbState.phaseStartTime) / 1000);
  }
  return h;
}

static uint32_t pbRxAtStart = 0, pbOtherVersionAtStart = 0;

// Why the pets never connected, in words a kid can act on: a pet on other
// firmware (its packets are ignored), or nothing heard at all (another Wi-Fi
// channel: on a mesh network two pets can sit on different ones; or too far)
static void pbSyncFailText(const char *&l1, const char *&l2) {
  if (espnowRxOtherVersionCount() != pbOtherVersionAtStart) {
    l1 = "Other pet needs";
    l2 = "a firmware update";
  } else if (espnowRxAcceptedCount() == pbRxAtStart) {
    l1 = "Can't hear your friend";
    l2 = "Same Wi-Fi? Move closer";
  } else {
    l1 = "Couldn't connect";
    l2 = "Move closer, try again";
  }
  uint8_t primary = 0;
  wifi_second_chan_t second = WIFI_SECOND_CHAN_NONE;
  esp_wifi_get_channel(&primary, &second);
  Serial.printf("ESP-NOW sync failed: heard %lu packets, %lu from other firmware, channel %u, tx failed %lu\n",
                (unsigned long)(espnowRxAcceptedCount() - pbRxAtStart),
                (unsigned long)(espnowRxOtherVersionCount() - pbOtherVersionAtStart), (unsigned)primary,
                (unsigned long)espnowTxFailedCount());
}

static void pbLogChannel() {
  uint8_t primary = 0;
  wifi_second_chan_t second = WIFI_SECOND_CHAN_NONE;
  if (esp_wifi_get_channel(&primary, &second) == ESP_OK) {
    Serial.printf("ESP-NOW on WiFi channel %u (all players must share it)\n", (unsigned)primary);
  }
}

int handlePickleballRoomMatch(SSD1306Wire &display, const PbRosterEntry *roster, uint8_t count,
                              uint8_t myIndex, uint32_t matchGeneration, PbMatchOutcome &out) {
  out = PbMatchOutcome{};
  // Initialize game state (assignment, not memset: the struct holds Strings)
  pbState = PickleballState{};
  pbState.phaseStartTime = millis();
  flushButtonQueue();
  pbReliableRemaining = 0;
  pbLastBeep = -1;

  if (count < 2 || count > MAX_GAME_PLAYERS || myIndex >= count) return 0;

  PbRadioSession radio;  // restores WiFi/ESP-NOW/LED on every return below
  WiFi.macAddress(pbMyMac);

  // ESP-NOW works alongside the WiFi connection the room used
  if (!espnowInit()) {
    pbShowMessage(display, "Radio failed", "Try again");
    pbWait(2000);
    return 0;
  }
  radio.espnowActive = true;
  WiFi.setSleep(false);  // modem sleep adds 100ms+ latency to ESP-NOW
  pbLogChannel();
  // To say why, if the other pets are never heard (see pbSyncFailText)
  pbRxAtStart = espnowRxAcceptedCount();
  pbOtherVersionAtStart = espnowRxOtherVersionCount();

  // Roster from the room, in seat order: the host (seat 0) is players[0]
  for (uint8_t i = 0; i < count; i++) {
    ESPNowPlayer &pl = pbState.players[i];
    memcpy(pl.mac, roster[i].mac, 6);
    pl.petInitial = roster[i].initial ? roster[i].initial : '?';
    pl.petInitial2 = roster[i].initial ? roster[i].initial2 : 0;
    pl.side = roster[i].side;
    pl.position = roster[i].position;
    if (i != myIndex && !macIsZero(pl.mac)) espnowAddPeer(pl.mac);
  }
  pbState.playerCount = count;
  pbSetupCpu();
  pbState.myPlayerIndex = myIndex;
  pbState.isHost = (myIndex == 0);
  pbState.players[myIndex].connected = true;
  pbState.players[myIndex].ready = true;
  pbState.matchGeneration = matchGeneration;
  pbState.phase = PB_PHASE_ESPNOW_SYNC;
  pbState.phaseStartTime = millis();
  pbState.lastStateSend = 0;
  Serial.printf("Pickleball room match: %u players, me %u (%s), gen %lu\n",
                (unsigned)count, (unsigned)myIndex, pbState.isHost ? "host" : "client",
                (unsigned long)matchGeneration);

  // ====================================================================
  // Main game loop (blocks until game ends or cancelled)
  // ====================================================================

  bool gameRunning = true;
  const char *exitLine1 = nullptr;  // shown briefly when the game aborts
  const char *exitLine2 = nullptr;
  unsigned long lastRender = 0;
  const unsigned long RENDER_INTERVAL = 50; // 20 FPS while the ball moves
  uint32_t lastSignature = 0;
  bool forceRedraw = true;

  PbInput input;
  pbInputInit(input);

  while (gameRunning) {
    unsigned long now = millis();
    esp_task_wdt_reset(); // Feed watchdog
    soundUpdate();

    // --- Apply ESP-NOW packets queued by the WiFi-task callback ---
    pbProcessRx(now);

    // --- Check for local button press (debounced) ---
    if (pbInputPressed(input, now)) {
      handleLocalButtonPress();
    }

    // --- Phase-specific logic ---
    switch (pbState.phase) {
      case PB_PHASE_ESPNOW_SYNC: {
        if (pbState.isHost) {
          // Host: wait for all players to send LOBBY_READY via ESP-NOW
          bool allReady = true;
          bool allStartAcknowledged = true;
          for (int i = 1; i < pbState.playerCount; i++) { // Skip host (idx 0)
            if (!pbState.players[i].ready) allReady = false;
            if (!pbState.startAcknowledged[i]) allStartAcknowledged = false;
          }

          // Send ping to all peers to prompt ready response
          if (now - pbState.lastStateSend > 500) {
            pbState.lastStateSend = now;
            PingMessage ping;
            ping.type = MSG_PING;
            ping.generation = pbState.matchGeneration;
            ping.timestamp = now;
            espnowBroadcast((uint8_t*)&ping, sizeof(ping));
          }

          // Never begin with missing players. A dropped start packet is retried
          // until every client acknowledges the current match generation.
          if (pbState.playerCount >= 2 && allReady && allStartAcknowledged) {
            Serial.println(F("ESP-NOW sync complete, starting countdown"));
            pbStartMatch(now);
          } else if (allReady && now - pbState.lastStateSend > 250) {
            pbState.lastStateSend = now;
            // Send GAME_START to each player with their index
            GameStartMessage startMsg;
            memset(&startMsg, 0, sizeof(startMsg));
            startMsg.type = MSG_GAME_START;
            startMsg.generation = pbState.matchGeneration;
            startMsg.sequence = ++pbState.sendSequence;
            startMsg.playerCount = pbState.playerCount;
            for (int i = 0; i < pbState.playerCount && i < MAX_GAME_PLAYERS; i++) {
              startMsg.initials[i] = pbState.players[i].petInitial;
              startMsg.sides[i] = pbState.players[i].side;
              startMsg.positions[i] = pbState.players[i].position;
            }

            // Send to each non-host player with their specific index
            for (int i = 1; i < pbState.playerCount; i++) {
              if (!pbState.startAcknowledged[i]) {
                startMsg.yourIndex = i;
                espnowSend(pbState.players[i].mac, (uint8_t*)&startMsg, sizeof(startMsg));
              }
            }
          }
          if (pbState.phase == PB_PHASE_ESPNOW_SYNC && now - pbState.phaseStartTime > 15000) {
            Serial.println(F("ESP-NOW sync failed: missing ready/start acknowledgement"));
            pbSyncFailText(exitLine1, exitLine2);
            gameRunning = false;
          }
        } else {
          // Client: send LOBBY_READY to the host and wait for GAME_START
          if (now - pbState.lastStateSend > 500 && pbState.playerCount > 0) {
            pbState.lastStateSend = now;
            LobbyReadyMessage ready;
            ready.type = MSG_LOBBY_READY;
            ready.generation = pbState.matchGeneration;
            ready.playerIndex = pbState.myPlayerIndex;
            ready.petInitial = ganamosConfig.petName.charAt(0);
            espnowSend(pbState.players[0].mac, (uint8_t*)&ready, sizeof(ready));
          }

          // Timeout waiting for game start
          if (now - pbState.phaseStartTime > 15000) {
            Serial.println(F("ESP-NOW sync timeout (no GAME_START from host)"));
            pbSyncFailText(exitLine1, exitLine2);
            gameRunning = false;
          }
        }
        break;
      }

      case PB_PHASE_COUNTDOWN: {
        int elapsed = now - pbState.phaseStartTime;
        int secondsLeft = PB_COUNTDOWN_SECS - (elapsed / 1000);

        if (secondsLeft <= 0) {
          // Start the game!
          pbState.phase = PB_PHASE_SERVING;
          pbState.phaseStartTime = now;
          pbState.servingSide = 0; // Left serves first
          playCountdownGo();
        } else if (secondsLeft != pbLastBeep) {
          pbLastBeep = secondsLeft;
          playCountdownBeep();
        }
        break;
      }

      case PB_PHASE_SERVING: {
        if (pbState.isHost && (now - pbState.phaseStartTime > PB_SERVE_DELAY_MS)) {
          // Choose random target on the receiving side
          uint8_t receiveSide = 1 - pbState.servingSide;
          pbState.ballSide = receiveSide;
          pbState.ballZone = random(0, 2); // 0=top, 1=bottom

          // Find the target player (the CPU counts when it holds that quadrant)
          pbState.targetPlayerIdx = 255; // Invalid
          for (int i = 0; i < pbState.playerCount; i++) {
            if (pbState.players[i].side == receiveSide &&
                pbState.players[i].position == pbState.ballZone) {
              pbState.targetPlayerIdx = i;
              break;
            }
          }
          if (pbState.targetPlayerIdx == 255 && pbState.cpuActive &&
              pbState.cpuSide == receiveSide && pbState.cpuPosition == pbState.ballZone) {
            pbState.targetPlayerIdx = PB_CPU_IDX;
          }

          // If only 1 player on receiving side (1v2 or 1v1), they're the target regardless of zone
          if (pbState.targetPlayerIdx == 255) {
            for (int i = 0; i < pbState.playerCount; i++) {
              if (pbState.players[i].side == receiveSide) {
                pbState.targetPlayerIdx = i;
                break;
              }
            }
          }

          // Nobody on the receiving side (bad lobby assignment): can't play
          if (pbState.targetPlayerIdx == 255) {
            Serial.println(F("No player on receiving side; aborting game"));
            exitLine1 = "Team setup error";
            gameRunning = false;
            break;
          }

          // New volley: presses tagged with an older volleyId are dropped
          pbState.volleyId++;
          pbState.buttonPressCount = 0;
          pbState.hitConfirmed = false;
          pbState.confirmDeadline = 0;

          // Determine required presses: 1 for top zone, 2 for bottom zone
          bool isSoloOnSide = !(pbState.cpuActive && pbState.cpuSide == receiveSide);
          for (int i = 0; i < pbState.playerCount; i++) {
            if (i != pbState.targetPlayerIdx &&
                pbState.players[i].side == receiveSide) {
              isSoloOnSide = false;
              break;
            }
          }
          if (isSoloOnSide) {
            pbState.requiredPresses = (pbState.ballZone == 0) ? 1 : 2;
          } else {
            pbState.requiredPresses = 1;
          }

          pbState.phase = PB_PHASE_BALL_TRAVEL;
          pbState.phaseStartTime = now;
          pbState.ballAnimFrame = 0;

          sendGameStateToPlayers();
        }
        break;
      }

      case PB_PHASE_BALL_TRAVEL: {
        if (pbState.isHost && (now - pbState.phaseStartTime > PB_BALL_TRAVEL_MS)) {
          pbState.phase = PB_PHASE_BALL_LANDED;
          pbState.phaseStartTime = now;
          flushButtonQueue();  // only presses made while the ball is down count

          // Progressive difficulty: reaction window shrinks each volley
          int reactionMs = PB_REACTION_TIME_START - (pbState.volleyCount * PB_REACTION_STEP);
          if (reactionMs < PB_REACTION_TIME_MIN) reactionMs = PB_REACTION_TIME_MIN;
          pbState.reactionDeadline = now + reactionMs;

          // CPU's ball: it returns most of them, a little less often as the
          // rally speeds up, swinging somewhere inside the reaction window.
          if (pbIsCpu(pbState.targetPlayerIdx)) {
            int hitPct = PB_CPU_HIT_PCT_START - pbState.volleyCount * PB_CPU_HIT_PCT_STEP;
            if (hitPct < PB_CPU_HIT_PCT_MIN) hitPct = PB_CPU_HIT_PCT_MIN;
            pbState.cpuWillHit = (int)random(0, 100) < hitPct;
            int latest = reactionMs - 150;
            if (latest < 250) latest = 250;
            pbState.cpuHitAt = now + random(200, latest);
          } else {
            pbState.cpuWillHit = false;
          }

          sendGameStateToPlayers();
          playPickleballHit();
        }

        // Update animation frame
        pbState.ballAnimFrame = (now - pbState.phaseStartTime) * 4 / PB_BALL_TRAVEL_MS;
        break;
      }

      case PB_PHASE_BALL_LANDED: {
        if (pbState.isHost) {
          if (!pbValidTarget(pbState.targetPlayerIdx)) {
            // Should not happen (SERVING validates); re-serve safely
            pbState.phase = PB_PHASE_SERVING;
            pbState.phaseStartTime = now;
            break;
          }
          uint8_t targetSide = pbSideOf(pbState.targetPlayerIdx);

          // --- Handle incoming button presses for this volley ---
          PendingButtonPress pendingPress;
          while (pbState.phase == PB_PHASE_BALL_LANDED && dequeueButtonPress(pendingPress)) {
            if (pendingPress.volleyId != pbState.volleyId) continue;   // stale
            uint8_t pressedIdx = pendingPress.playerIndex;
            if (pressedIdx >= pbState.playerCount) continue;
            uint8_t presserSide = pbState.players[pressedIdx].side;

            if (presserSide == pbState.lastHitSide) {
              // Pressed again while their own return is still with the other side
              awardPoint(1 - presserSide, PB_MISS_DOUBLE_FAULT);
            } else if (presserSide != targetSide) {
              // Wrong side pressed — fault
              awardPoint(1 - presserSide, PB_MISS_WRONG_PLAYER);
            } else if (pbState.playerCount > 2 && pressedIdx != pbState.targetPlayerIdx) {
              // Doubles: wrong player on correct side
              awardPoint(1 - targetSide, PB_MISS_WRONG_PLAYER);
            } else if (pbState.hitConfirmed) {
              // Already hit the required count — extra press is a fault
              pbState.hitConfirmed = false;
              awardPoint(1 - targetSide, PB_MISS_DOUBLE_FAULT);
            } else {
              pbState.buttonPressCount++;

              if (pbState.buttonPressCount == pbState.requiredPresses) {
                // Correct count reached — start confirm window
                pbState.hitConfirmed = true;
                pbState.confirmDeadline = now + PB_CONFIRM_WINDOW_MS;
                playPickleballHit();
              } else if (pbState.buttonPressCount > pbState.requiredPresses) {
                // Over-pressed before confirm even started (safety net)
                awardPoint(1 - targetSide, PB_MISS_DOUBLE_FAULT);
              }
            }
          }
          if (pbState.phase != PB_PHASE_BALL_LANDED) break;

          // --- CPU's swing (host only) ---
          if (pbIsCpu(pbState.targetPlayerIdx) && pbState.cpuWillHit && !pbState.hitConfirmed &&
              (long)(now - pbState.cpuHitAt) >= 0) {
            pbState.cpuWillHit = false;
            pbState.hitConfirmed = true;
            pbState.confirmDeadline = now + PB_CONFIRM_WINDOW_MS;
            playPickleballHit();
          }

          // --- Check confirm window expiry (successful hit!) ---
          if (pbState.hitConfirmed && (long)(now - pbState.confirmDeadline) >= 0) {
            pbState.hitConfirmed = false;
            pbState.lastHitSide = targetSide;  // its presses are extra until returned
            pbState.volleyCount++;
            pbState.servingSide = targetSide;
            pbState.phase = PB_PHASE_SERVING;
            pbState.phaseStartTime = now;
            sendGameStateToPlayers();
            break;
          }

          // --- Check reaction timeout (missed the ball) ---
          if (!pbState.hitConfirmed && (long)(now - pbState.reactionDeadline) > 0) {
            awardPoint(1 - targetSide, PB_MISS_TIMEOUT);
          }
        }
        break;
      }

      case PB_PHASE_POINT_RESULT: {
        if (now - pbState.phaseStartTime > PB_POINT_DISPLAY_MS) {
          // Check for game over
          if (pbState.scoreLeft >= PB_WINNING_SCORE || pbState.scoreRight >= PB_WINNING_SCORE) {
            uint8_t winnerSide = (pbState.scoreLeft >= PB_WINNING_SCORE) ? 0 : 1;
            if (pbState.isHost) {
              GameOverMessage gameOver;
              gameOver.type = MSG_GAME_OVER;
              gameOver.generation = pbState.matchGeneration;
              gameOver.sequence = ++pbState.sendSequence;
              gameOver.winnerSide = winnerSide;
              gameOver.scoreLeft = pbState.scoreLeft;
              gameOver.scoreRight = pbState.scoreRight;
              pbSendReliable(&gameOver, sizeof(gameOver));
              pbFlushReliable();
            }
            // Clients also get here on their own if every GAME_OVER copy is lost
            pbEnterGameOver(winnerSide);
          } else {
            // Next serve
            pbState.phase = PB_PHASE_SERVING;
            pbState.phaseStartTime = now;
          }
        }
        break;
      }

      case PB_PHASE_GAME_OVER: {
        if (now - pbState.phaseStartTime > 4000) {
          gameRunning = false;
        }

        // Blink LED for winner during game-over display
        uint8_t winSide = (pbState.scoreLeft >= PB_WINNING_SCORE) ? 0 : 1;
        if (winSide == mySide()) {
          digitalWrite(RGB_LED, ((now - pbState.phaseStartTime) % 500 < 250) ? HIGH : LOW);
        }
        break;
      }
    }

    // --- Host: periodically broadcast game state during active play ---
    if (pbState.isHost && pbState.phase >= PB_PHASE_COUNTDOWN && pbState.phase <= PB_PHASE_BALL_LANDED) {
      if (now - pbState.lastStateSend > PB_ESPNOW_STATE_MS) {
        sendGameStateToPlayers();
        pbState.lastStateSend = now;
      }
    }

    // --- Host: presence pings + disconnect detection ---
    if (gameRunning && pbState.isHost && pbState.phase >= PB_PHASE_COUNTDOWN &&
        pbState.phase < PB_PHASE_GAME_OVER && now - pbState.lastPresencePing > 2000) {
      pbState.lastPresencePing = now;
      PingMessage ping;
      ping.type = MSG_PING;
      ping.generation = pbState.matchGeneration;
      ping.timestamp = now;
      espnowBroadcast((uint8_t*)&ping, sizeof(ping));
      for (int i = 1; i < pbState.playerCount; i++) {
        if (pbState.playerLastSeen[i] != 0 && now - pbState.playerLastSeen[i] > 8000) {
          Serial.printf("Player %d disconnected\n", i);
          uint8_t disconnectedSide = pbState.players[i].side;
          // Other side wins: set it one short, then award the final point
          if (disconnectedSide == 0) pbState.scoreRight = PB_WINNING_SCORE - 1;
          else pbState.scoreLeft = PB_WINNING_SCORE - 1;
          awardPoint(1 - disconnectedSide, PB_MISS_DISCONNECTED);
          break;
        }
      }
    }

    // --- Client: host-loss detection ---
    if (gameRunning && !pbState.isHost && pbState.startReceived &&
        pbState.phase >= PB_PHASE_COUNTDOWN && pbState.phase < PB_PHASE_GAME_OVER &&
        now - pbState.lastHostRx > PB_HOST_LOST_MS) {
      Serial.println(F("Host lost: no packets for 5s"));
      exitLine1 = "Host lost";
      exitLine2 = "Game ended";
      gameRunning = false;
    }

    pbServiceReliable(now);

    // --- Render: 20fps only while the ball moves; static screens on change ---
    if (gameRunning) {
      now = millis();
      bool animated = (pbState.phase == PB_PHASE_BALL_TRAVEL ||
                       pbState.phase == PB_PHASE_BALL_LANDED ||
                       (pbState.phase == PB_PHASE_POINT_RESULT && now - pbState.phaseStartTime < 400) ||
                       pbState.phase == PB_PHASE_ESPNOW_SYNC ||  // the dots travel
                       pbState.phase == PB_PHASE_COUNTDOWN ||   // the ring shrinks each second
                       pbState.phase == PB_PHASE_GAME_OVER);    // trophy and confetti, or the points
      bool draw = false;
      uint32_t sig = pbRenderSignature(now);
      if (forceRedraw || sig != lastSignature) {
        draw = true;
      } else if (animated && now - lastRender >= RENDER_INTERVAL) {
        draw = true;
      }

      if (draw) {
        lastRender = now;
        lastSignature = sig;
        forceRedraw = false;

        display.clear();

        switch (pbState.phase) {
          case PB_PHASE_ESPNOW_SYNC: {
            // Two smiling pets with dots travelling between them
            uiFace(display, 20, 28, 12, true);
            uiFace(display, 108, 28, 12, true);
            unsigned long at = now - pbState.phaseStartTime;
            for (int k = 0; k < 3; k++) {
              int x = 40 + (int)((at / 150 + k * 3) % 9) * 6;
              if (x < 88) uiDot(display, x, 28);
            }
            char buf[24];
            display.setFont(ArialMT_Plain_10);
            display.setTextAlignment(TEXT_ALIGN_CENTER);
            snprintf(buf, sizeof(buf), "Finding friends (%u)", (unsigned)pbState.playerCount);
            display.drawString(64, 48, buf);
            break;
          }
          case PB_PHASE_COUNTDOWN:
            renderCountdown(display, now - pbState.phaseStartTime);
            break;
          case PB_PHASE_SERVING:
          case PB_PHASE_BALL_TRAVEL:
          case PB_PHASE_BALL_LANDED:
            renderCourt(display);
            renderScore(display);
            if (pbState.phase == PB_PHASE_BALL_TRAVEL) renderBallTravel(display);
            if (pbState.phase == PB_PHASE_BALL_LANDED) {
              renderBallLanded(display);
              pbNoteLanding();
            }
            break;
          case PB_PHASE_POINT_RESULT:
            pbForgetLanding();
            renderCourt(display);
            renderScore(display);
            renderPointResult(display);
            break;
          case PB_PHASE_GAME_OVER:
            renderGameOver(display, now - pbState.phaseStartTime);
            break;
        }

        display.display();
      }
    }

    delay(5); // Small yield
  }

  if (exitLine1) {
    pbShowMessage(display, exitLine1, exitLine2);
    pbWait(1500);
  }

  // Bets are paid by the server once every pet's report agrees; won sats reach
  // the pet through the next config sync. (Radio/ESP-NOW/LED cleanup happens in
  // PbRadioSession's destructor.)
  if (pbState.phase == PB_PHASE_GAME_OVER) {
    uint8_t winnerSide = (pbState.scoreLeft >= PB_WINNING_SCORE) ? 0 : 1;
    out.finished = true;
    out.winnerSide = winnerSide;
    out.scoreLeft = pbState.scoreLeft;
    out.scoreRight = pbState.scoreRight;
    out.iWon = (winnerSide == mySide());
    return out.iWon ? 30 : 15;
  }
  return 0;
}

// ============================================================================
// Helper: Award a point (host only)
// ============================================================================

static void awardPoint(uint8_t scoringSide, uint8_t reason) {
  if (scoringSide == 0) {
    pbState.scoreLeft++;
  } else {
    pbState.scoreRight++;
  }

  pbState.lastPointWinner = scoringSide;
  pbState.lastPointReason = reason;
  pbState.phase = PB_PHASE_POINT_RESULT;
  pbState.phaseStartTime = millis();
  pbState.hitConfirmed = false;
  pbState.lastHitSide = 255;
  flushButtonQueue();

  // Reset rally volley count (difficulty resets each point)
  pbState.volleyCount = 0;

  // Alternate serve
  pbState.servingSide = 1 - scoringSide;

  // Send point scored to all players (3 copies, same sequence)
  PointScoredMessage msg;
  msg.type = MSG_POINT_SCORED;
  msg.generation = pbState.matchGeneration;
  msg.sequence = ++pbState.sendSequence;
  msg.scoringSide = scoringSide;
  msg.scoreLeft = pbState.scoreLeft;
  msg.scoreRight = pbState.scoreRight;
  msg.reason = reason;
  pbSendReliable(&msg, sizeof(msg));

  // Sound on host
  if (scoringSide == mySide()) {
    playPickleballPoint();
  } else {
    playPickleballMiss();
  }

  Serial.printf("Point! L:%d R:%d (reason:%d)\n", pbState.scoreLeft, pbState.scoreRight, reason);
}

// ============================================================================
// Button handling
// ============================================================================

// A press the host got outside the current volley's hit window while the
// ball is in play (serve pause, ball flying, or another volley's window). If
// the presser's side made the return that is still in flight, it is an extra
// press: the point goes to the other side. Presses before the first hit of a
// point, or while the ball flies toward the presser (an early swing), are
// ignored as before.
static void pbHostOutOfTurnPress(uint8_t playerIdx) {
  if (!pbState.isHost || playerIdx >= pbState.playerCount) return;
  if (pbState.phase != PB_PHASE_SERVING && pbState.phase != PB_PHASE_BALL_TRAVEL &&
      pbState.phase != PB_PHASE_BALL_LANDED) return;
  if (pbState.lastHitSide > 1 || pbState.players[playerIdx].side != pbState.lastHitSide) return;
  Serial.printf("Extra press from player %u after their return\n", playerIdx);
  awardPoint(1 - pbState.lastHitSide, PB_MISS_DOUBLE_FAULT);
}

static void handleLocalButtonPress() {
  if (pbState.phase == PB_PHASE_BALL_LANDED || pbState.phase == PB_PHASE_SERVING ||
      pbState.phase == PB_PHASE_BALL_TRAVEL) {
    // Every press while the ball is in play goes to the host, which decides:
    // a hit in this volley's window, an extra press (fault), or nothing
    if (pbState.isHost) {
      // Host handles own button press directly
      if (pbState.phase == PB_PHASE_BALL_LANDED) queueButtonPress(pbState.myPlayerIndex, pbState.volleyId);
      else pbHostOutOfTurnPress(pbState.myPlayerIndex);
    } else if (pbState.startReceived && pbState.playerCount > 0) {
      // Client: send button press to host, tagged with the current volley
      ButtonPressMessage msg;
      msg.type = MSG_BUTTON_PRESS;
      msg.generation = pbState.matchGeneration;
      msg.sequence = ++pbState.playerButtonSequence[pbState.myPlayerIndex];
      msg.playerIndex = pbState.myPlayerIndex;
      msg.timestamp = millis();
      msg.volleyId = pbState.volleyId;
      espnowSend(pbState.players[0].mac, (uint8_t*)&msg, sizeof(msg));
    }
    return;
  }

  if (pbState.phase == PB_PHASE_GAME_OVER) {
    // Any press during game over → exit early
    pbState.phaseStartTime -= 10000; // Force timeout
    return;
  }
}

// ============================================================================
// Send game state to all players (host only)
// ============================================================================

static void sendGameStateToPlayers() {
  if (!pbState.isHost) return;

  unsigned long now = millis();
  GameStateMessage msg;
  msg.type = MSG_GAME_STATE;
  msg.generation = pbState.matchGeneration;
  msg.sequence = ++pbState.sendSequence;
  msg.phase = (uint8_t)pbState.phase;
  msg.ballSide = pbState.ballSide;
  msg.ballZone = pbState.ballZone;
  msg.scoreLeft = pbState.scoreLeft;
  msg.scoreRight = pbState.scoreRight;
  msg.servingSide = pbState.servingSide;
  msg.targetPlayerIdx = pbState.targetPlayerIdx;
  long remaining = (long)(pbState.reactionDeadline - now);
  if (remaining < 0) remaining = 0;
  if (remaining > 65535) remaining = 65535;
  msg.reactionTimeMs = (uint16_t)remaining;
  msg.timestamp = now;
  msg.volleyId = pbState.volleyId;

  espnowBroadcast((uint8_t*)&msg, sizeof(msg));
}

// ============================================================================
// Rendering
// ============================================================================

static void renderScore(SSD1306Wire &display) {
  char buf[12];
  snprintf(buf, sizeof(buf), "%u - %u", (unsigned)pbState.scoreLeft, (unsigned)pbState.scoreRight);
  display.setFont(ArialMT_Plain_10);
  display.setTextAlignment(TEXT_ALIGN_CENTER);
  display.drawString(64, 0, buf);
}

static void renderCourt(SSD1306Wire &display) {
  // Outer court border
  display.drawRect(PB_COURT_X, PB_COURT_Y, PB_COURT_W, PB_COURT_H);

  // Net (center vertical line, dashed)
  for (int y = PB_COURT_Y; y < PB_COURT_Y + PB_COURT_H; y += 4) {
    display.drawLine(PB_NET_X, y, PB_NET_X, min(y + 2, PB_COURT_Y + PB_COURT_H - 1));
  }

  // Horizontal splits on each side (top/bottom zones)
  display.drawLine(PB_COURT_X, PB_COURT_MID_Y, PB_NET_X - 1, PB_COURT_MID_Y);
  display.drawLine(PB_NET_X + 1, PB_COURT_MID_Y, PB_COURT_X + PB_COURT_W - 1, PB_COURT_MID_Y);

  // Player initials in their zones
  display.setFont(ArialMT_Plain_10);

  for (int i = 0; i < pbState.playerCount && i < MAX_GAME_PLAYERS; i++) {
    ESPNowPlayer &p = pbState.players[i];
    int x = (p.side == 0)
      ? PB_COURT_X + (PB_NET_X - PB_COURT_X) / 2
      : PB_NET_X + (PB_COURT_X + PB_COURT_W - PB_NET_X) / 2;
    int y = (p.position == 0) ? PB_COURT_Y + 4 : PB_COURT_MID_Y + 4;

    char label[4];
    pbPlayerLabel(i, label);
    display.setTextAlignment(TEXT_ALIGN_CENTER);
    display.drawString(x, y, label);
  }
  if (pbState.cpuActive) {
    int x = (pbState.cpuSide == 0)
      ? PB_COURT_X + (PB_NET_X - PB_COURT_X) / 2
      : PB_NET_X + (PB_COURT_X + PB_COURT_W - PB_NET_X) / 2;
    int y = (pbState.cpuPosition == 0) ? PB_COURT_Y + 4 : PB_COURT_MID_Y + 4;
    display.setTextAlignment(TEXT_ALIGN_CENTER);
    display.drawString(x, y, "CPU");
  }

  // For solo player on a side: show "1" and "2" indicators
  display.setTextAlignment(TEXT_ALIGN_CENTER);
  for (uint8_t side = 0; side <= 1; side++) {
    int playersOnSide = (pbState.cpuActive && pbState.cpuSide == side) ? 1 : 0;
    int soloIdx = -1;
    for (int i = 0; i < pbState.playerCount && i < MAX_GAME_PLAYERS; i++) {
      if (pbState.players[i].side == side) {
        playersOnSide++;
        soloIdx = i;
      }
    }

    if (playersOnSide == 1 && soloIdx >= 0) {
      // Beside the player's letter, on the net side (the outer edge is where
      // the paddle swings)
      int baseX = (side == 0) ? PB_COURT_X + (PB_NET_X - PB_COURT_X) / 2 + 13
                              : PB_NET_X + (PB_COURT_X + PB_COURT_W - PB_NET_X) / 2 - 13;
      uint8_t playerPos = pbState.players[soloIdx].position;

      // The zone matching the player's position = 1 press, the other = 2
      if (playerPos == 0) {
        display.drawString(baseX, PB_COURT_Y + 4, "1");
        display.drawString(baseX, PB_COURT_MID_Y + 4, "2");
      } else {
        display.drawString(baseX, PB_COURT_Y + 4, "2");
        display.drawString(baseX, PB_COURT_MID_Y + 4, "1");
      }
    }
  }
}

// A pickleball paddle (head over handle), 9x13, drawn rotated about the end
// of its handle; deg 0 = upright, positive tips the head clockwise.
static const char *const PB_PADDLE[13] = {
  "..#####..", ".#######.", "#########", "#########", "#########", "#########",
  ".#######.", "..#####..", "...###...", "....#....", "....#....", "....#....", "....#...."};

static void drawPaddle(SSD1306Wire &display, int px, int py, float deg) {
  float a = deg * 0.0174533f, c = cosf(a), s = sinf(a);
  for (int y = 0; y < 13; y++) {
    for (int x = 0; x < 9; x++) {
      if (PB_PADDLE[y][x] != '#') continue;
      float dx = x - 4, dy = y - 12;
      for (float ox = 0; ox < 1; ox += 0.5f) {
        for (float oy = 0; oy < 1; oy += 0.5f) {
          float rx = (dx + ox) * c - (dy + oy) * s, ry = (dx + ox) * s + (dy + oy) * c;
          display.setPixel(px + (int)lroundf(rx), py + (int)lroundf(ry));
        }
      }
    }
  }
}

// Where the ball last waited to be hit (each pet notes it while drawing), so
// the swing that sends it back comes from that zone. A serve has none.
static int8_t pbLandSide = -1, pbLandZone = -1;
static void pbNoteLanding() { pbLandSide = pbState.ballSide; pbLandZone = pbState.ballZone; }
static void pbForgetLanding() { pbLandSide = pbLandZone = -1; }

static void renderBallTravel(SSD1306Wire &display) {
  // The hitter's paddle swings at the far edge of their side: back, through
  // the ball (a little burst), follow-through. The ball leaves the paddle at
  // contact and flies to the target zone on the other side.
  unsigned long t = millis() - pbState.phaseStartTime;
  const unsigned long CONTACT = 90;  // ms: paddle meets the ball
  uint8_t from = pbState.servingSide;
  int zoneH = PB_COURT_MID_Y - PB_COURT_Y;
  int hitY = (pbLandSide == (int)from && pbLandZone >= 0)
                 ? (pbLandZone == 0 ? PB_COURT_Y + zoneH / 2 : PB_COURT_MID_Y + zoneH / 2)
                 : PB_COURT_Y + PB_COURT_H / 2;  // serve: from mid-height

  if (t < 300) {
    float ang = t < CONTACT ? -75.0f + 75.0f * t / CONTACT
                            : min(45.0f, (t - CONTACT) * 45.0f / 120.0f);
    if (from == 1) ang = -ang;
    int px = from == 0 ? PB_COURT_X + 7 : PB_COURT_X + PB_COURT_W - 8;
    drawPaddle(display, px, hitY + 9, ang);
  }
  int startX = from == 0 ? PB_COURT_X + 11 : PB_COURT_X + PB_COURT_W - 12;
  int startY = hitY - 2;
  if (t >= CONTACT - 10 && t < CONTACT + 110) {
    for (int k = 0; k < 6; k++) {
      float a = k * 1.0472f;
      display.drawLine(startX + (int)(5 * cosf(a)), startY + (int)(5 * sinf(a)),
                       startX + (int)(8 * cosf(a)), startY + (int)(8 * sinf(a)));
    }
  }

  float progress = t <= CONTACT ? 0.0f : (float)(t - CONTACT) / (PB_BALL_TRAVEL_MS - CONTACT);
  if (progress > 1.0f) progress = 1.0f;
  int endX = from == 0 ? PB_NET_X + (PB_COURT_X + PB_COURT_W - PB_NET_X) / 2  // right zone centre
                       : PB_COURT_X + (PB_NET_X - PB_COURT_X) / 2;            // left zone centre
  int targetY = pbState.ballZone == 0 ? PB_COURT_Y + zoneH / 2 : PB_COURT_MID_Y + zoneH / 2;
  int ballX = startX + (int)((endX - startX) * progress);
  int midY = PB_COURT_Y + PB_COURT_H / 2;
  // Head to mid-height first (top/bottom stays a guess), then curve to the zone
  float reveal = progress <= 0.6f ? 0.0f : (progress - 0.6f) / 0.4f;
  int ballY = progress <= 0.6f ? startY + (int)((midY - startY) * (progress / 0.6f))
                               : midY + (int)((targetY - midY) * reveal);
  ballY -= (int)(5.0f * 4.0f * progress * (1.0f - progress));
  uiBall(display, ballX, ballY, true);  // drawn from a pixel map: round at any spot
}

static void renderBallLanded(SSD1306Wire &display) {
  // Ball is in the target zone - flash it to indicate "HIT NOW!"
  unsigned long now = millis();
  unsigned long elapsed = now - pbState.phaseStartTime;
  bool visible = (elapsed / 150) % 2 == 0; // Blink every 150ms

  if (visible) {
    int zoneX = (pbState.ballSide == 0)
      ? PB_COURT_X + (PB_NET_X - PB_COURT_X) / 2
      : PB_NET_X + (PB_COURT_X + PB_COURT_W - PB_NET_X) / 2;
    int zoneY = (pbState.ballZone == 0)
      ? PB_COURT_Y + (PB_COURT_MID_Y - PB_COURT_Y) / 2
      : PB_COURT_MID_Y + (PB_COURT_Y + PB_COURT_H - PB_COURT_MID_Y) / 2;

    uiBall(display, zoneX, zoneY, true);  // a round ball, not a lumpy small circle

    // Show remaining time bar at bottom
    long remaining = (long)(pbState.reactionDeadline - now);
    if (remaining < 0) remaining = 0;
    int currentReaction = PB_REACTION_TIME_START - (pbState.volleyCount * PB_REACTION_STEP);
    if (currentReaction < PB_REACTION_TIME_MIN) currentReaction = PB_REACTION_TIME_MIN;
    int barWidth = (int)((float)remaining / currentReaction * PB_COURT_W);
    if (barWidth > PB_COURT_W) barWidth = PB_COURT_W;
    display.fillRect(PB_COURT_X, PB_COURT_Y + PB_COURT_H + 1, barWidth, 2);
  }
}

// 3, 2, 1, GO!: each number pops in inside a ring that shrinks over its
// second; GO! bursts out with rays
static void renderCountdown(SSD1306Wire &display, unsigned long elapsed) {
  renderCourt(display);
  renderScore(display);
  int secondsLeft = PB_COUNTDOWN_SECS - (int)(elapsed / 1000);
  unsigned long st = elapsed % 1000;
  const int cx = 64, cy = PB_COURT_MID_Y;
  display.setColor(BLACK);
  display.fillCircle(cx, cy, 22);
  display.setColor(WHITE);
  display.setFont(ArialMT_Plain_24);
  display.setTextAlignment(TEXT_ALIGN_CENTER);
  if (secondsLeft > 0) {
    display.drawCircle(cx, cy, max(8, 22 - (int)(st * 14 / 1000)));
    char buf[4];
    snprintf(buf, sizeof(buf), "%d", secondsLeft);
    display.drawString(cx, cy - 14 - (st < 120 ? 3 : 0), buf);
  } else {
    display.drawString(cx, cy - 14, "GO!");
    for (int k = 0; k < 8; k++) {
      float a = k * 0.785f;
      int r0 = 24 + (int)(st / 40), r1 = r0 + 6;
      display.drawLine(cx + (int)(cosf(a) * r0), cy + (int)(sinf(a) * r0 * 0.7f),
                       cx + (int)(cosf(a) * r1), cy + (int)(sinf(a) * r1 * 0.7f));
    }
  }
}

// The letter(s) shown for player i: the first letter of the pet's name, or
// the first two when another pet in the match shares the first ("Ch", "Co").
static void pbPlayerLabel(int i, char out[4]) {
  if (i == PB_CPU_IDX && pbState.cpuActive) { strcpy(out, "CPU"); return; }
  if (i < 0 || i >= pbState.playerCount) { strcpy(out, "?"); return; }
  const ESPNowPlayer &p = pbState.players[i];
  out[0] = p.petInitial ? p.petInitial : '?';
  out[1] = 0;
  out[2] = 0;
  if (!p.petInitial2) return;
  for (int k = 0; k < pbState.playerCount && k < MAX_GAME_PLAYERS; k++) {
    if (k != i && toupper((unsigned char)pbState.players[k].petInitial) == toupper((unsigned char)out[0])) {
      out[1] = p.petInitial2;
      return;
    }
  }
}

static void renderPointResult(SSD1306Wire &display) {
  // A framed box pops up over the court: who missed (or what went wrong) in
  // big letters, then which side scores and the new score.
  char who[4];
  pbPlayerLabel(pbState.targetPlayerIdx, who);
  char head[24];
  if (pbState.lastPointReason == PB_MISS_TIMEOUT) {
    snprintf(head, sizeof(head), "%s missed!", who);
  } else if (pbState.lastPointReason == PB_MISS_WRONG_PLAYER) {
    snprintf(head, sizeof(head), "Wrong player!");
  } else if (pbState.lastPointReason == PB_MISS_DISCONNECTED) {
    snprintf(head, sizeof(head), "Player left!");
  } else if (pbState.lastPointReason == PB_MISS_DOUBLE_FAULT) {
    snprintf(head, sizeof(head), "Extra press!");
  } else {
    snprintf(head, sizeof(head), "Fault!");
  }
  char line2[28];
  snprintf(line2, sizeof(line2), "%s scores  %u - %u", pbState.lastPointWinner == 0 ? "Left" : "Right",
           (unsigned)pbState.scoreLeft, (unsigned)pbState.scoreRight);

  display.setFont(ArialMT_Plain_16);
  int w = max(92, (int)display.getStringWidth(head) + 12);
  display.setFont(ArialMT_Plain_10);
  w = min(124, max(w, (int)display.getStringWidth(line2) + 12));
  const int h = 34;

  // Pops in over the first 160 ms
  unsigned long t = millis() - pbState.phaseStartTime;
  float s = t < 160 ? t / 160.0f : 1.0f;
  int bw = max(4, (int)(w * s)), bh = max(4, (int)(h * s));
  int x = 64 - bw / 2, y = PB_COURT_Y + PB_COURT_H / 2 - bh / 2;
  display.setColor(BLACK);
  display.fillRect(x - 1, y - 1, bw + 2, bh + 2);
  display.setColor(WHITE);
  display.drawRect(x, y, bw, bh);
  if (bw > 6 && bh > 6) display.drawRect(x + 2, y + 2, bw - 4, bh - 4);
  if (t < 160) return;

  display.setTextAlignment(TEXT_ALIGN_CENTER);
  display.setFont(ArialMT_Plain_16);
  if (display.getStringWidth(head) > w - 8) display.setFont(ArialMT_Plain_10);
  display.drawString(64, y + 3, head);
  display.setFont(ArialMT_Plain_10);
  display.drawString(64, y + 20, line2);
}

// Game over. A win: a trophy drops in with confetti, "YOU WIN!" and the
// score. A loss: "So close!" and each side's points filling in as balls, one
// by one, yours stopping short.
static void renderGameOver(SSD1306Wire &display, unsigned long t) {
  uint8_t winnerSide = (pbState.scoreLeft >= PB_WINNING_SCORE) ? 0 : 1;
  bool iWon = winnerSide == mySide();
  int mine = mySide() == 0 ? pbState.scoreLeft : pbState.scoreRight;
  int theirs = mySide() == 0 ? pbState.scoreRight : pbState.scoreLeft;
  char score[12];
  snprintf(score, sizeof(score), "%d-%d", mine, theirs);
  if (iWon) {
    int b = t < 400 ? (int)(-20 + (long)t / 20) : (int)(-2 * fabsf(sinf(t / 200.0f)));
    uiTrophy(display, 6, 14 + b, true);
    if (t > 400 && t < 2400) {
      float sp = (t - 400) / 1000.0f;
      for (int i = 0; i < 14; i++) {
        float a = -3.1416f + i * 0.45f;
        int px = 23 + (int)(cosf(a) * (20 + i % 4 * 5) * sp);
        int py = 24 + (int)(sinf(a) * (18 + i % 3 * 5) * sp + 10 * sp * sp);
        if (px < 0 || px > 48 || py < 0 || py > 63) continue;
        if (i % 2) display.drawRect(px, py, 2, 2);
        else uiSpark(display, px, py, 1);
      }
    }
    display.setTextAlignment(TEXT_ALIGN_LEFT);
    display.setFont(ArialMT_Plain_16);
    display.drawString(50, 4, "YOU WIN!");
    display.setFont(ArialMT_Plain_24);
    display.drawString(56, 26, score);
  } else {
    display.setTextAlignment(TEXT_ALIGN_CENTER);
    display.setFont(ArialMT_Plain_16);
    display.drawString(64, 0, "So close!");
    display.setFont(ArialMT_Plain_10);
    display.setTextAlignment(TEXT_ALIGN_LEFT);
    int shown = (int)(t / 220);
    const char *who[2] = {"You", "Them"};
    int pts[2] = {min(mine, (int)PB_WINNING_SCORE), min(theirs, (int)PB_WINNING_SCORE)};
    for (int r = 0; r < 2; r++) {
      int y = 22 + r * 15;
      display.drawString(4, y, who[r]);
      for (int k = 0; k < PB_WINNING_SCORE; k++) {
        bool on = k < pts[r] && k < shown;
        uiBall(display, 48 + k * 13, y + 6 - ((on && k == shown - 1) ? 2 : 0), on);
      }
    }
    if (t > 1500) {
      display.setTextAlignment(TEXT_ALIGN_CENTER);
      display.drawString(64, 52, score);
    }
  }
}
