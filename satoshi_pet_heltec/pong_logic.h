#ifndef PONG_LOGIC_H
#define PONG_LOGIC_H

// Pong's rules as a pure step function: no drawing, buttons or timers, so it
// builds on a computer for tests (test/pong_logic_test.py) and a later
// multiplayer version can run the same step on the host pet.
//
// The court is the whole 128 x 64 screen. Each of the 4 sides is a wall, a
// player's paddle, a computer paddle (beatable), or a computer paddle that
// never misses (with 3 players it fills the 4th side and plays like a wall
// that looks like a paddle). A player's paddle slides along its side by
// itself; a tap turns it around (like the pet in Sat Catcher). Top and
// bottom paddles are longer, as those sides are (128 vs 64 px).
//
// When the ball gets past a paddle, the step reports which side missed and
// the ball flies off. The caller decides what that means: solo serves again
// (a life lost); elimination turns that side into a wall (pongEliminate) and
// the last one left wins (pongPlayersLeft / pongWinner).
//
// One step = one frame of PONG_FRAME_MS.

#include <stdint.h>
#include <math.h>

#define PONG_FRAME_MS 25
#define PONG_W 128
#define PONG_H 64
#define PONG_WALL_FACE 1.0f       // a wall is the edge row/column of pixels
#define PONG_PADDLE_T 3           // paddle thickness
#define PONG_FACE 4.0f            // paddle face: 1 px gap + 3 px paddle from the edge
#define PONG_LEN_SIDE 14          // left / right paddles
#define PONG_LEN_END 26           // top / bottom paddles
#define PONG_POST 3               // corner posts: the ball bounces off them
#define PONG_BALL 3               // the ball is 3 x 3
#define PONG_SERVE_FRAMES 32      // pause before a serve (0.8 s)
#define PONG_MAX_ANGLE 0.96f      // ~55 degrees off straight, hitting a paddle's end

enum PongSideId : uint8_t { PONG_LEFT = 0, PONG_RIGHT = 1, PONG_TOP = 2, PONG_BOTTOM = 3 };
enum PongKind : uint8_t {
  PONG_KIND_WALL = 0,     // no one (or knocked out): the ball bounces
  PONG_KIND_HUMAN,        // a player: moves by itself, a tap turns it around
  PONG_KIND_CPU,          // the computer: follows the ball, can miss
  PONG_KIND_CPU_WALL,     // the computer that never misses
};
enum PongPhase : uint8_t { PONG_SERVE = 0, PONG_PLAY, PONG_OUT };

// Ball speed and the computer's skill (pongSkillFor)
struct PongSkill {
  float ballStart;     // px a frame at the serve
  float ballStep;      // added on every paddle hit...
  float ballMax;       // ...up to this
  float playerSpeed;   // a player's paddle, px a frame
  float cpuSpeed;      // the computer's paddle, px a frame at most
  float cpuError;      // how far off (px) it aims, at most
  float cpuMissPct;    // chance (0-100) it misjudges a ball completely...
  float cpuMissPctMax; // ...rising with the ball's speed up to this
};

// 0 easy, 1 medium, 2 hard
inline PongSkill pongSkillFor(uint8_t level) {
  static const PongSkill T[3] = {
    {1.20f, 0.040f, 2.20f, 1.50f, 0.95f, 7.0f, 16.0f, 34.0f},
    {1.50f, 0.050f, 2.80f, 1.60f, 1.30f, 4.0f, 8.0f, 22.0f},
    {1.80f, 0.060f, 3.30f, 1.75f, 1.70f, 2.0f, 4.0f, 14.0f},
  };
  return T[level > 2 ? 1 : level];
}

struct PongSide {
  uint8_t kind = PONG_KIND_WALL;
  uint8_t len = 0;      // paddle length (0 for a wall)
  float pos = 0;        // paddle's start along its side (y on left/right, x on top/bottom)
  int8_t dir = 1;       // a player's paddle: which way it slides
  float aimErr = 0;     // the computer: how far off it aims this time
};

struct PongState {
  PongSide side[4];
  PongSkill skill;
  float bx = PONG_W / 2.0f, by = PONG_H / 2.0f;   // ball centre
  float vx = 0, vy = 0, speed = 0;
  uint8_t phase = PONG_SERVE;
  uint16_t serveLeft = PONG_SERVE_FRAMES;
  uint8_t serveTo = PONG_LEFT;
  int8_t lastHit = -1;        // side that touched the ball last (-1 none)
  uint16_t hits[4] = {0, 0, 0, 0};
  uint16_t rally = 0;         // paddle hits since the serve
  uint32_t rng = 0x1234567u;
  uint32_t frame = 0;
};

struct PongInput { uint8_t tap = 0; };   // bit per side: a tap on that side's button
struct PongEvents {
  bool wall = false;     // bounced off a wall or post
  int8_t paddle = -1;    // the side whose paddle hit it
  int8_t missed = -1;    // the side it got past
  bool served = false;
};

// ---- helpers ----
inline float pongRand(PongState &s) {   // [0, 1)
  uint32_t x = s.rng ? s.rng : 0x9E3779B9u;
  x ^= x << 13; x ^= x >> 17; x ^= x << 5;
  s.rng = x;
  return (x >> 8) / 16777216.0f;
}
inline bool pongVertical(uint8_t sd) { return sd == PONG_LEFT || sd == PONG_RIGHT; }
inline float pongAxisLen(uint8_t sd) { return pongVertical(sd) ? (float)PONG_H : (float)PONG_W; }
inline float pongAlong(const PongState &s, uint8_t sd) { return pongVertical(sd) ? s.by : s.bx; }
inline bool pongIsPaddle(uint8_t kind) { return kind != PONG_KIND_WALL; }
inline float pongPosMin() { return (float)PONG_POST; }
inline float pongPosMax(const PongSide &p, uint8_t sd) { return pongAxisLen(sd) - PONG_POST - p.len; }
// Heading toward side sd
inline bool pongHeading(const PongState &s, uint8_t sd) {
  switch (sd) {
    case PONG_LEFT: return s.vx < 0;
    case PONG_RIGHT: return s.vx > 0;
    case PONG_TOP: return s.vy < 0;
    default: return s.vy > 0;
  }
}
inline float pongClamp(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

// Players still in: paddles that can miss (players and the beatable computer)
inline int pongPlayersLeft(const PongState &s) {
  int n = 0;
  for (int i = 0; i < 4; i++) n += s.side[i].kind == PONG_KIND_HUMAN || s.side[i].kind == PONG_KIND_CPU;
  return n;
}
// The last one left, or -1 while two or more are in
inline int pongWinner(const PongState &s) {
  if (pongPlayersLeft(s) != 1) return -1;
  for (int i = 0; i < 4; i++)
    if (s.side[i].kind == PONG_KIND_HUMAN || s.side[i].kind == PONG_KIND_CPU) return i;
  return -1;
}

// The ball to the middle, served toward side `to` after the pause
inline void pongServe(PongState &s, uint8_t to) {
  s.bx = PONG_W / 2.0f;
  s.by = PONG_H / 2.0f;
  s.vx = s.vy = 0;
  s.phase = PONG_SERVE;
  s.serveLeft = PONG_SERVE_FRAMES;
  s.serveTo = to;
  s.rally = 0;
  s.lastHit = -1;
}

// Knocked out: that side becomes a wall
inline void pongEliminate(PongState &s, uint8_t sd) {
  s.side[sd].kind = PONG_KIND_WALL;
  s.side[sd].len = 0;
}

// A court with these kinds on left, right, top, bottom. Paddles start in the
// middle of their side; players' paddles start sliding toward +.
inline void pongSetup(PongState &s, const uint8_t kinds[4], const PongSkill &skill, uint32_t seed) {
  s = PongState();
  s.skill = skill;
  s.rng = seed ? seed : 0x2545F491u;
  for (int i = 0; i < 4; i++) {
    PongSide &p = s.side[i];
    p.kind = kinds[i];
    p.len = pongIsPaddle(p.kind) ? (pongVertical(i) ? PONG_LEN_SIDE : PONG_LEN_END) : 0;
    p.pos = (pongAxisLen(i) - p.len) / 2.0f;
    p.dir = 1;
  }
  // The first serve goes to a player if there is one
  uint8_t to = PONG_LEFT;
  for (int i = 3; i >= 0; i--) if (s.side[i].kind == PONG_KIND_HUMAN) to = (uint8_t)i;
  pongServe(s, to);
}

// Solo: the player on the left, the computer on the right, walls top and bottom
inline void pongSetupSolo(PongState &s, uint8_t level, uint32_t seed) {
  const uint8_t kinds[4] = {PONG_KIND_HUMAN, PONG_KIND_CPU, PONG_KIND_WALL, PONG_KIND_WALL};
  pongSetup(s, kinds, pongSkillFor(level), seed);
}

// Where the ball will cross side sd's paddle face, along that side, with the
// bounces off the sides in between folded in
inline float pongPredict(const PongState &s, uint8_t sd) {
  bool vert = pongVertical(sd);
  float d = vert ? s.vx : s.vy;               // speed toward the side
  float a = vert ? s.vy : s.vx;               // speed along it
  float depth = vert ? s.bx : s.by;
  float target = (sd == PONG_LEFT || sd == PONG_TOP) ? PONG_FACE : (vert ? PONG_W : PONG_H) - PONG_FACE;
  if (d == 0) return pongAlong(s, sd);
  float t = (target - depth) / d;
  if (t < 0) t = 0;
  float L = pongAxisLen(sd);
  float lo = PONG_WALL_FACE + PONG_BALL / 2.0f, hi = L - PONG_WALL_FACE - PONG_BALL / 2.0f;
  float span = hi - lo;
  float p = pongAlong(s, sd) + a * t - lo;
  // Fold into [0, span] (mirror at each end)
  float period = 2 * span;
  p = fmodf(p, period);
  if (p < 0) p += period;
  if (p > span) p = period - p;
  return p + lo;
}

// The computer picks how far off it'll be for the ball now coming its way
inline void pongCpuNewAim(PongState &s, uint8_t sd) {
  PongSide &p = s.side[sd];
  float speedUp = s.skill.ballMax > s.skill.ballStart ? (s.speed - s.skill.ballStart) / (s.skill.ballMax - s.skill.ballStart) : 0;
  speedUp = pongClamp(speedUp, 0, 1);
  float missPct = s.skill.cpuMissPct + (s.skill.cpuMissPctMax - s.skill.cpuMissPct) * speedUp;
  float r = pongRand(s) * 2 - 1;
  if (pongRand(s) * 100 < missPct) {
    // Misjudged: far enough off that the paddle misses
    p.aimErr = (r < 0 ? -1 : 1) * (p.len / 2.0f + PONG_BALL + 3 + 4 * pongRand(s));
  } else {
    p.aimErr = r * s.skill.cpuError;
  }
}

// Sends the ball away from side sd off its paddle: straight out from the
// middle, up to PONG_MAX_ANGLE off at the ends; a little faster each time
inline void pongBounceOffPaddle(PongState &s, uint8_t sd) {
  PongSide &p = s.side[sd];
  float centre = p.pos + p.len / 2.0f;
  float off = pongClamp((pongAlong(s, sd) - centre) / (p.len / 2.0f + PONG_BALL / 2.0f), -1, 1);
  // Never dead straight: a ball going back and forth on one line is dull
  if (off > -0.08f && off < 0.08f) off = (pongRand(s) < 0.5f ? -0.12f : 0.12f);
  s.speed = s.speed + s.skill.ballStep;
  if (s.speed > s.skill.ballMax) s.speed = s.skill.ballMax;
  float ang = off * PONG_MAX_ANGLE;
  float out = s.speed * cosf(ang), along = s.speed * sinf(ang);
  switch (sd) {
    case PONG_LEFT: s.vx = out; s.vy = along; s.bx = PONG_FACE + PONG_BALL / 2.0f; break;
    case PONG_RIGHT: s.vx = -out; s.vy = along; s.bx = PONG_W - PONG_FACE - PONG_BALL / 2.0f; break;
    case PONG_TOP: s.vy = out; s.vx = along; s.by = PONG_FACE + PONG_BALL / 2.0f; break;
    default: s.vy = -out; s.vx = along; s.by = PONG_H - PONG_FACE - PONG_BALL / 2.0f; break;
  }
  s.hits[sd]++;
  s.rally++;
  s.lastHit = (int8_t)sd;
}

// Bounces off side sd as a wall (or a corner post)
inline void pongBounceOffWall(PongState &s, uint8_t sd, float face) {
  const float h = PONG_BALL / 2.0f;
  switch (sd) {
    case PONG_LEFT: s.vx = fabsf(s.vx); s.bx = face + h; break;
    case PONG_RIGHT: s.vx = -fabsf(s.vx); s.bx = PONG_W - face - h; break;
    case PONG_TOP: s.vy = fabsf(s.vy); s.by = face + h; break;
    default: s.vy = -fabsf(s.vy); s.by = PONG_H - face - h; break;
  }
}

// Moves the paddles one frame
inline void pongMovePaddles(PongState &s, const PongInput &in) {
  for (int i = 0; i < 4; i++) {
    PongSide &p = s.side[i];
    if (!pongIsPaddle(p.kind)) continue;
    float lo = pongPosMin(), hi = pongPosMax(p, i);
    if (p.kind == PONG_KIND_HUMAN) {
      if (in.tap & (1 << i)) p.dir = (int8_t)-p.dir;
      p.pos += p.dir * s.skill.playerSpeed;
      if (p.pos <= lo) { p.pos = lo; p.dir = 1; }
      if (p.pos >= hi) { p.pos = hi; p.dir = -1; }
    } else if (p.kind == PONG_KIND_CPU) {
      // Toward where the ball will come (a little off), or back to the middle
      float want = s.phase == PONG_PLAY && pongHeading(s, i) ? pongPredict(s, i) + p.aimErr : pongAxisLen(i) / 2.0f;
      float d = want - (p.pos + p.len / 2.0f);
      float step = s.skill.cpuSpeed;
      if (!(s.phase == PONG_PLAY && pongHeading(s, i))) step *= 0.5f;   // no hurry
      p.pos += pongClamp(d, -step, step);
      p.pos = pongClamp(p.pos, lo, hi);
    } else {
      // Never misses: always right behind the ball
      p.pos = pongClamp(pongAlong(s, i) - p.len / 2.0f, lo, hi);
    }
  }
}

// One frame
inline PongEvents pongStep(PongState &s, const PongInput &in) {
  PongEvents ev;
  s.frame++;
  pongMovePaddles(s, in);

  if (s.phase == PONG_SERVE) {
    if (s.serveLeft > 0) s.serveLeft--;
    if (s.serveLeft == 0) {
      // Toward serveTo, up to about 30 degrees off straight
      float ang = (pongRand(s) * 2 - 1) * 0.52f;
      s.speed = s.skill.ballStart;
      float out = s.speed * cosf(ang), along = s.speed * sinf(ang);
      switch (s.serveTo) {
        case PONG_LEFT: s.vx = -out; s.vy = along; break;
        case PONG_RIGHT: s.vx = out; s.vy = along; break;
        case PONG_TOP: s.vy = -out; s.vx = along; break;
        default: s.vy = out; s.vx = along; break;
      }
      s.phase = PONG_PLAY;
      ev.served = true;
      for (int i = 0; i < 4; i++)
        if (s.side[i].kind == PONG_KIND_CPU && pongHeading(s, i)) pongCpuNewAim(s, i);
    }
    return ev;
  }

  s.bx += s.vx;
  s.by += s.vy;
  if (s.phase == PONG_OUT) return ev;   // flying off the screen

  const float h = PONG_BALL / 2.0f;
  bool wasHeading[4];
  for (uint8_t i = 0; i < 4; i++) wasHeading[i] = pongHeading(s, i);
  for (uint8_t i = 0; i < 4; i++) {
    if (!pongHeading(s, i)) continue;
    const PongSide &p = s.side[i];
    float face = pongIsPaddle(p.kind) ? PONG_FACE : PONG_WALL_FACE;
    float depth;
    switch (i) {
      case PONG_LEFT: depth = s.bx - h; break;
      case PONG_RIGHT: depth = PONG_W - (s.bx + h); break;
      case PONG_TOP: depth = s.by - h; break;
      default: depth = PONG_H - (s.by + h); break;
    }
    if (depth > face) continue;
    if (!pongIsPaddle(p.kind)) {
      pongBounceOffWall(s, i, face);
      ev.wall = true;
      continue;
    }
    float along = pongAlong(s, i);
    float L = pongAxisLen(i);
    if (along < PONG_POST || along > L - PONG_POST) {
      // A corner post (only reachable with paddles on two touching sides)
      pongBounceOffWall(s, i, face);
      ev.wall = true;
      continue;
    }
    if (p.kind == PONG_KIND_CPU_WALL || (along >= p.pos - h && along <= p.pos + p.len + h)) {
      pongBounceOffPaddle(s, i);
      ev.paddle = (int8_t)i;
      continue;
    }
    // Past the paddle
    s.phase = PONG_OUT;
    ev.missed = (int8_t)i;
    return ev;
  }
  // A computer the ball has just turned toward (off a paddle or a wall)
  // decides how well it'll aim this time
  for (uint8_t i = 0; i < 4; i++)
    if (s.side[i].kind == PONG_KIND_CPU && pongHeading(s, i) && !wasHeading[i]) pongCpuNewAim(s, i);
  return ev;
}

// The ball has left the screen (after a miss: time to serve again)
inline bool pongBallGone(const PongState &s) {
  return s.bx < -6 || s.bx > PONG_W + 6 || s.by < -6 || s.by > PONG_H + 6;
}

// ---- Solo scoring ----
// Every return you make is a point, and the computer missing is worth
// PONG_CPU_MISS_POINTS. You have PONG_SOLO_BALLS balls: the game ends when
// you've missed that many.
#define PONG_SOLO_BALLS 3
#define PONG_CPU_MISS_POINTS 3

#endif
