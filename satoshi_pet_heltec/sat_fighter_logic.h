#ifndef SAT_FIGHTER_LOGIC_H
#define SAT_FIGHTER_LOGIC_H

// Sat Fighter's rules as a pure step function: no drawing, buttons or timers,
// so it builds on a computer for tests (test/sat_fighter_logic_test.py) and a
// later 1v1 version can run the same step with the other pet's presses in
// place of the computer's (sfCpuThink only fills in an SfInput).
//
// Two pets face each other, one on each side; they don't walk. A tap shoots a
// sat at the other pet, a hold jumps (shots can be fired in the air: they
// slant down toward the other pet). Shots that meet cancel out. 3 hearts
// each, best of 3 rounds. After a shot there's a short cooldown (taps in it
// do nothing). Now and then a power-up floats down over one pet and hovers
// above its head: jump into it to catch it. A lightning bolt makes your shots
// big and fast for a while (a big shot runs through a small one); a shield
// blocks the next hit.
//
// Mashing doesn't win (0.1.30): the computer's pet (guardSide) puts its guard
// up after SF_GUARD_AFTER standing sats hit it in a row. The guard stops
// small sats shot from the ground, and each one it stops gets a big sat shot
// straight back (a counter: only a jump clears it). A sat shot from the air,
// or a big one (the bolt), goes over or through the guard, hits, and drops
// it. A sat the computer jumps over gets a quick shot back too.
//
// Score (solo, per match; the leaderboard keeps a pet's best match): points
// for each hit, more for a jump sat and for switching moves, a bonus for
// each round won (hearts left, a perfect round, a quick round) and one for
// winning the match. See sfScoreHit and sfRoundBonus.
//
// One step = one frame of SF_FRAME_MS. Side 0 is the left pet, 1 the right.

#include <stdint.h>
#include <math.h>
#include <string.h>

#define SF_FRAME_MS 25
#define SF_W 128
#define SF_GROUND 63              // the ground line's row; feet stand on it
#define SF_PET_W 26               // each pet's box (its picture is shrunk to fit)
#define SF_PET_H 32
#define SF_LEFT_X 2               // box left edges
#define SF_RIGHT_X (SF_W - 2 - SF_PET_W)
#define SF_HIT_INSET_X 5          // the box is bigger than the pet: hits count a bit inside
#define SF_HIT_INSET_TOP 6
#define SF_GRAVITY 0.245f         // px per frame per frame
#define SF_JUMP_V 3.45f           // up to ~24 px, about 0.7 s in the air
#define SF_SHOT 8                 // a sat (an 8 x 8 coin)
#define SF_SHOT_BIG 12            // with the lightning bolt
#define SF_SHOT_Y 22              // shots leave 22 px below the top of the pet (low: a jump clears them)
#define SF_SHOT_V 2.0f            // px a frame
#define SF_SHOT_V_BIG 3.0f
#define SF_COOLDOWN 18            // frames between shots (0.45 s)
#define SF_COOLDOWN_BOLT 12       // (0.3 s) with the bolt
#define SF_MAX_SHOTS 3            // in the air at once, per pet
#define SF_HEARTS 3
#define SF_ROUNDS_TO_WIN 2        // best of 3
#define SF_HURT_FRAMES 24         // blinking after a hit: no more damage (0.6 s)
#define SF_BOLT_FRAMES 240        // the bolt lasts 6 s
#define SF_POWER 10               // a power-up's box
#define SF_POWER_HOVER_Y 12       // its top while it hovers: only a jump reaches it
#define SF_POWER_DRIFT 80         // frames to float down to a pet (2 s)
#define SF_POWER_HOVER 120        // frames it waits there (3 s)
#define SF_POWER_GAP_MIN 200      // frames between power-ups: 5 to 9 s
#define SF_POWER_GAP_MAX 360
#define SF_ROUND_INTRO 48         // "Round 1" (1.2 s)
#define SF_ROUND_END 56           // after a round (1.4 s)
#define SF_GUARD_AFTER 2          // standing sats in a row that hit before the guard goes up
#define SF_COUNTER_GAP 60         // frames between counter sats (1.5 s)
#define SF_WHIFF_BACK 8           // a sat it jumped over: it shoots back within this many frames

// Points
#define SF_PTS_HIT 100            // a sat shot from the ground hits
#define SF_PTS_JUMP_HIT 200       // a sat shot from the air hits
#define SF_PTS_MIX 100            // the hit was the other move from your last hit
#define SF_PTS_POWER 50           // a power-up caught
#define SF_PTS_HEART 100          // round won: each heart left
#define SF_PTS_PERFECT 300        // round won without losing a heart
#define SF_PTS_SECOND 10          // round won: each second under SF_PAR_SECONDS
#define SF_PAR_SECONDS 30
#define SF_PTS_WIN 1000           // match won

enum SfPhase : uint8_t { SF_ROUND_START = 0, SF_FIGHT, SF_ROUND_OVER, SF_MATCH_OVER };
enum SfPowerKind : uint8_t { SF_POWER_BOLT = 0, SF_POWER_SHIELD = 1 };

struct SfPet {
  float y = 0;                 // height above the ground (0 = standing)
  float vy = 0;
  bool inAir = false;
  uint8_t hearts = SF_HEARTS;
  uint8_t rounds = 0;          // rounds won
  uint16_t cooldown = 0;       // frames until it can shoot again
  uint16_t hurt = 0;           // frames of blinking left
  uint16_t bolt = 0;           // frames of the bolt left
  bool shield = false;
  uint8_t sameHits = 0;        // standing sats that hit it in a row (guardSide only)
  bool guard = false;          // its guard is up
  uint16_t counterIn = 0;      // frames until it can counter again
};

struct SfShot {
  bool on = false;
  uint8_t owner = 0;
  bool big = false;
  float x = 0, y = 0;          // top left
  float vx = 0, vy = 0;
  uint16_t age = 0;
  bool judged = false;         // the computer has decided whether to dodge it
  bool air = false;            // shot from the air (a jump sat)
};

struct SfPower {
  bool on = false;
  uint8_t kind = SF_POWER_BOLT;
  uint8_t toward = 0;          // the pet it floats down to
  float x = 0, y = 0;          // top left
  uint16_t age = 0;
};

struct SfSkill {               // the computer's (sfSkillFor)
  uint8_t reactFrames;         // how long before it notices a shot
  uint8_t dodgePct;            // chance it decides to jump a shot it noticed
  uint8_t jumpJitter;          // how far off (frames) its jump timing can be
  uint8_t fireGapMin, fireGapMax;   // frames it waits between its shots
  uint8_t aimPct;              // chance it waits for a good moment instead of firing anyway
  uint8_t powerPct;            // chance it jumps for a power-up over it
  uint8_t counterPct;          // chance its guard sends a counter sat back
};

// 0 easy, 1 medium, 2 hard
inline SfSkill sfSkillFor(uint8_t level) {
  static const SfSkill T[3] = {
    {20, 45, 5, 50, 90, 10, 30, 70},
    {12, 70, 3, 32, 60, 50, 60, 90},
    {9, 80, 2, 24, 44, 75, 85, 100},
  };
  return T[level > 2 ? 1 : level];
}

struct SfBonus {               // what a round won added
  uint16_t hearts = 0, perfect = 0, speed = 0;
  uint16_t total() const { return hearts + perfect + speed; }
};

struct SfState {
  SfPet pet[2];
  SfShot shots[2 * SF_MAX_SHOTS];
  SfPower power;
  uint16_t powerIn = SF_POWER_GAP_MIN;   // frames until the next power-up
  uint8_t powerNext = 0;                 // side the next one goes to (alternates)
  uint8_t phase = SF_ROUND_START;
  uint16_t phaseLeft = SF_ROUND_INTRO;
  uint8_t round = 1;
  int8_t roundWinner = -1;
  int8_t matchWinner = -1;
  uint32_t rng = 0x5EED1234u;
  uint32_t frame = 0;
  // The computer's plans (side 1 in solo)
  uint16_t cpuFireIn = 40;
  uint16_t cpuJumpIn = 0;                // > 0: jump when it reaches 1
  bool cpuPowerDecided = false;
  SfSkill skill;
  uint8_t guardSide = 1;                 // the pet that guards (the computer); 2 = none
  // Points, per pet (sfScoreHit, sfRoundBonus)
  uint32_t points[2] = {0, 0};
  int8_t lastMove[2] = {-1, -1};         // the move of its last hit: 0 standing, 1 jump
  uint16_t roundFrames = 0;              // frames fought this round
  uint8_t heartsLost[2] = {0, 0};        // this round
  SfBonus bonus;                         // the last round won's bonus
};

struct SfInput { bool shoot[2] = {false, false}; bool jump[2] = {false, false}; };

struct SfEvents {
  bool shot[2] = {false, false};
  bool jumped[2] = {false, false};
  bool hit[2] = {false, false};          // that pet lost a heart
  bool blocked[2] = {false, false};      // its shield took a hit
  bool guarded[2] = {false, false};      // its guard stopped a sat
  bool counter[2] = {false, false};      // it sent a counter sat back
  bool guardUp[2] = {false, false};      // its guard just went up
  uint16_t points[2] = {0, 0};           // points it got this frame (not the round bonus)
  bool cancel = false;                   // two shots met
  int8_t caught = -1;                    // who caught the power-up
  uint8_t caughtKind = 0;
  bool powerAppeared = false;
  bool roundOver = false;
  bool matchOver = false;
  bool fight = false;                    // a round just started
};

// ---- helpers ----
inline uint32_t sfRandU(SfState &s) {
  uint32_t x = s.rng ? s.rng : 0x9E3779B9u;
  x ^= x << 13; x ^= x >> 17; x ^= x << 5;
  s.rng = x;
  return x;
}
inline int sfRand(SfState &s, int lo, int hi) {   // [lo, hi]
  if (hi <= lo) return lo;
  return lo + (int)(sfRandU(s) % (uint32_t)(hi - lo + 1));
}
inline float sfPetX(uint8_t side) { return side == 0 ? (float)SF_LEFT_X : (float)SF_RIGHT_X; }
// Top of the pet's box on screen
inline float sfPetTop(const SfState &s, uint8_t side) { return SF_GROUND - SF_PET_H - s.pet[side].y; }
inline bool sfOverlap(float ax, float ay, float aw, float ah, float bx, float by, float bw, float bh) {
  return ax < bx + bw && bx < ax + aw && ay < by + bh && by < ay + ah;
}
// The part of the pet a shot hits
inline void sfHitBox(const SfState &s, uint8_t side, float &x, float &y, float &w, float &h) {
  x = sfPetX(side) + SF_HIT_INSET_X;
  w = SF_PET_W - 2 * SF_HIT_INSET_X;
  y = sfPetTop(s, side) + SF_HIT_INSET_TOP;
  h = SF_PET_H - SF_HIT_INSET_TOP;
}
inline float sfShotSize(const SfShot &sh) { return sh.big ? (float)SF_SHOT_BIG : (float)SF_SHOT; }

// Points for a hit by pet `side` with a sat shot from the ground (air =
// false) or the air: more for a jump sat, and a bonus for switching from the
// move of its last hit. Returns the points.
inline uint16_t sfScoreHit(SfState &s, uint8_t side, bool air) {
  int8_t move = air ? 1 : 0;
  uint16_t pts = air ? SF_PTS_JUMP_HIT : SF_PTS_HIT;
  if (s.lastMove[side] >= 0 && s.lastMove[side] != move) pts += SF_PTS_MIX;
  s.lastMove[side] = move;
  s.points[side] += pts;
  return pts;
}

// The bonus for a round won by `side` (hearts left, a perfect round, a quick
// round); the match bonus is added when the match is won
inline SfBonus sfRoundBonus(const SfState &s, uint8_t side) {
  SfBonus b;
  b.hearts = (uint16_t)(s.pet[side].hearts * SF_PTS_HEART);
  if (s.heartsLost[side] == 0) b.perfect = SF_PTS_PERFECT;
  int secs = (int)((uint32_t)s.roundFrames * SF_FRAME_MS / 1000);
  if (secs < SF_PAR_SECONDS) b.speed = (uint16_t)((SF_PAR_SECONDS - secs) * SF_PTS_SECOND);
  return b;
}

inline void sfStartRound(SfState &s) {
  for (int i = 0; i < 2; i++) {
    SfPet &p = s.pet[i];
    p.y = p.vy = 0;
    p.inAir = false;
    p.hearts = SF_HEARTS;
    p.cooldown = 0;
    p.hurt = 0;
    p.bolt = 0;
    p.shield = false;
    p.sameHits = 0;
    p.guard = false;
    p.counterIn = 0;
    s.heartsLost[i] = 0;
  }
  s.roundFrames = 0;
  for (auto &sh : s.shots) sh.on = false;
  s.power.on = false;
  s.powerIn = (uint16_t)sfRand(s, SF_POWER_GAP_MIN, SF_POWER_GAP_MAX);
  s.phase = SF_ROUND_START;
  s.phaseLeft = SF_ROUND_INTRO;
  s.roundWinner = -1;
  s.cpuFireIn = 40;
  s.cpuJumpIn = 0;
  s.cpuPowerDecided = false;
}

inline void sfSetupSkill(SfState &s, const SfSkill &skill, uint32_t seed) {
  s = SfState();
  s.rng = seed ? seed : 0x5EED1234u;
  s.skill = skill;
  s.round = 1;
  s.powerNext = (uint8_t)(sfRandU(s) & 1);
  sfStartRound(s);
}
inline void sfSetup(SfState &s, uint8_t level, uint32_t seed) { sfSetupSkill(s, sfSkillFor(level), seed); }

// A sat from pet `side`: big or small, at speed v
inline bool sfLaunch(SfState &s, uint8_t side, bool big, float v) {
  SfPet &p = s.pet[side];
  int slot = -1, mine = 0;
  for (int i = 0; i < 2 * SF_MAX_SHOTS; i++) {
    if (s.shots[i].on) mine += s.shots[i].owner == side;
    else if (slot < 0) slot = i;
  }
  if (slot < 0 || mine >= SF_MAX_SHOTS) return false;
  SfShot &sh = s.shots[slot];
  sh = SfShot();
  sh.on = true;
  sh.owner = side;
  sh.big = big;
  sh.air = p.inAir;
  float size = sfShotSize(sh);
  float top = sfPetTop(s, side);
  float cy = top + SF_SHOT_Y;                       // the shot's middle
  float groundCy = SF_GROUND - SF_PET_H + SF_SHOT_Y;  // where a standing pet's shot flies
  sh.x = side == 0 ? sfPetX(0) + SF_PET_W - 4 : sfPetX(1) + 4 - size;
  sh.y = cy - size / 2;
  sh.vx = side == 0 ? v : -v;
  // From the air it slants down, to be at a standing pet's shot height by
  // the time it reaches the other pet
  float dist = side == 0 ? (sfPetX(1) + SF_HIT_INSET_X) - (sh.x + size) : (sh.x) - (sfPetX(0) + SF_PET_W - SF_HIT_INSET_X);
  if (dist < 8) dist = 8;
  sh.vy = (groundCy - cy) * v / dist;
  return true;
}

inline bool sfFire(SfState &s, uint8_t side) {
  SfPet &p = s.pet[side];
  if (p.cooldown > 0) return false;   // a tap in the cooldown does nothing
  bool big = p.bolt > 0;
  if (!sfLaunch(s, side, big, big ? SF_SHOT_V_BIG : SF_SHOT_V)) return false;
  p.cooldown = big ? SF_COOLDOWN_BOLT : SF_COOLDOWN;
  return true;
}

inline bool sfJump(SfState &s, uint8_t side) {
  SfPet &p = s.pet[side];
  if (p.inAir) return false;
  p.inAir = true;
  p.vy = SF_JUMP_V;
  return true;
}

// The computer's presses for side `me` this frame (doesn't change the pets)
inline void sfCpuThink(SfState &s, uint8_t me, SfInput &in) {
  const SfSkill &k = s.skill;
  uint8_t you = (uint8_t)(1 - me);
  if (s.phase != SF_FIGHT) return;
  const SfPet &mine = s.pet[me];
  // Shots coming at it: notice each one after the reaction time, then maybe
  // plan a jump to be in the air when it arrives
  for (auto &sh : s.shots) {
    if (!sh.on || sh.owner == me || sh.judged || sh.age < k.reactFrames) continue;
    if (mine.inAir || s.cpuJumpIn > 0) continue;   // busy: looks at it again once landed
    sh.judged = true;
    if ((int)(sfRandU(s) % 100) >= k.dodgePct) continue;
    float hx, hy, hw, hh;
    sfHitBox(s, me, hx, hy, hw, hh);
    float front = me == 1 ? hx - (sh.x + sfShotSize(sh)) : sh.x - (hx + hw);
    float framesToHit = front / fabsf(sh.vx);
    // Best to leave the ground about 6 frames before it arrives
    int at = (int)framesToHit - 6 + sfRand(s, -k.jumpJitter, k.jumpJitter);
    s.cpuJumpIn = (uint16_t)(at < 1 ? 1 : at);
  }
  if (s.cpuJumpIn > 0) {
    if (--s.cpuJumpIn == 0) in.jump[me] = true;
  }
  // A power-up hovering over it: maybe jump for it (decided once per power-up)
  if (s.power.on && s.power.toward == me && s.power.age >= SF_POWER_DRIFT) {
    if (!s.cpuPowerDecided) {
      s.cpuPowerDecided = true;
      if ((int)(sfRandU(s) % 100) < k.powerPct && !mine.inAir) {
        if (s.cpuJumpIn == 0) s.cpuJumpIn = (uint16_t)sfRand(s, 4, 20);
      }
    }
  }
  // Shooting: every so often; a careful computer waits while the other pet
  // is high in the air (a shot would go under it)
  if (s.cpuFireIn > 0) s.cpuFireIn--;
  if (s.cpuFireIn == 0 && mine.cooldown == 0) {
    bool badMoment = s.pet[you].y > 10;
    if (badMoment && (int)(sfRandU(s) % 100) < k.aimPct) {
      s.cpuFireIn = 4;   // look again in a moment
    } else {
      in.shoot[me] = true;
      s.cpuFireIn = (uint16_t)sfRand(s, k.fireGapMin, k.fireGapMax);
    }
  }
}

// One frame
inline SfEvents sfStep(SfState &s, const SfInput &in) {
  SfEvents ev;
  s.frame++;
  if (s.phase == SF_MATCH_OVER) return ev;
  if (s.phase == SF_ROUND_START) {
    if (s.phaseLeft > 0) s.phaseLeft--;
    if (s.phaseLeft == 0) { s.phase = SF_FIGHT; ev.fight = true; }
    return ev;
  }
  if (s.phase == SF_ROUND_OVER) {
    // The pets land; then the next round, or the match is over
    for (int i = 0; i < 2; i++) {
      SfPet &p = s.pet[i];
      if (p.inAir) {
        p.vy -= SF_GRAVITY;
        p.y += p.vy;
        if (p.y <= 0) { p.y = 0; p.vy = 0; p.inAir = false; }
      }
    }
    if (s.phaseLeft > 0) s.phaseLeft--;
    if (s.phaseLeft == 0) {
      if (s.pet[0].rounds >= SF_ROUNDS_TO_WIN || s.pet[1].rounds >= SF_ROUNDS_TO_WIN) {
        s.phase = SF_MATCH_OVER;
        s.matchWinner = s.pet[0].rounds >= SF_ROUNDS_TO_WIN ? 0 : 1;
        s.points[s.matchWinner] += SF_PTS_WIN;
        ev.matchOver = true;
      } else {
        s.round++;
        sfStartRound(s);
      }
    }
    return ev;
  }

  // ---- the fight ----
  s.roundFrames++;
  for (uint8_t i = 0; i < 2; i++) {
    if (in.jump[i] && sfJump(s, i)) ev.jumped[i] = true;
    if (in.shoot[i] && sfFire(s, i)) ev.shot[i] = true;
  }
  for (int i = 0; i < 2; i++) {
    SfPet &p = s.pet[i];
    if (p.inAir) {
      p.vy -= SF_GRAVITY;
      p.y += p.vy;
      if (p.y <= 0) { p.y = 0; p.vy = 0; p.inAir = false; }
    }
    if (p.cooldown) p.cooldown--;
    if (p.counterIn) p.counterIn--;
    if (p.hurt) p.hurt--;
    if (p.bolt) p.bolt--;
  }

  // Shots fly
  for (auto &sh : s.shots) {
    if (!sh.on) continue;
    sh.x += sh.vx;
    sh.y += sh.vy;
    sh.age++;
    float size = sfShotSize(sh);
    if (sh.x + size < 0 || sh.x > SF_W || sh.y > SF_GROUND) {
      sh.on = false;
      // The guarding computer jumped it: it shoots back soon
      if (sh.owner != s.guardSide && s.guardSide < 2 && s.cpuFireIn > SF_WHIFF_BACK) s.cpuFireIn = SF_WHIFF_BACK;
    }
  }
  // Shots that meet cancel out; a big one runs through a small one
  for (int a = 0; a < 2 * SF_MAX_SHOTS; a++) {
    for (int b = a + 1; b < 2 * SF_MAX_SHOTS; b++) {
      SfShot &A = s.shots[a], &B = s.shots[b];
      if (!A.on || !B.on || A.owner == B.owner) continue;
      float sa = sfShotSize(A), sb = sfShotSize(B);
      if (!sfOverlap(A.x, A.y, sa, sa, B.x, B.y, sb, sb)) continue;
      ev.cancel = true;
      if (A.big == B.big) { A.on = false; B.on = false; }
      else if (A.big) B.on = false;
      else A.on = false;
    }
  }
  // Shots hit pets
  for (auto &sh : s.shots) {
    if (!sh.on) continue;
    uint8_t t = (uint8_t)(1 - sh.owner);
    float hx, hy, hw, hh, size = sfShotSize(sh);
    sfHitBox(s, t, hx, hy, hw, hh);
    if (!sfOverlap(sh.x, sh.y, size, size, hx, hy, hw, hh)) continue;
    sh.on = false;
    SfPet &p = s.pet[t];
    if (p.hurt) continue;                 // still blinking: no damage
    bool guards = t == s.guardSide;
    bool blockable = !sh.air && !sh.big;  // a small sat shot from the ground
    if (guards && p.guard && blockable) {
      ev.guarded[t] = true;
      // ...and a big sat goes straight back (only a jump clears it)
      if (p.counterIn == 0 && (int)(sfRandU(s) % 100) < s.skill.counterPct &&
          sfLaunch(s, t, true, SF_SHOT_V)) {
        p.counterIn = SF_COUNTER_GAP;
        ev.counter[t] = true;
      }
      continue;
    }
    if (p.shield) { p.shield = false; ev.blocked[t] = true; continue; }
    if (p.hearts > 0) p.hearts--;
    p.hurt = SF_HURT_FRAMES;
    ev.hit[t] = true;
    if (s.heartsLost[t] < 255) s.heartsLost[t]++;
    ev.points[sh.owner] += sfScoreHit(s, sh.owner, sh.air);
    if (guards) {
      if (blockable) {
        if (++p.sameHits >= SF_GUARD_AFTER && !p.guard) { p.guard = true; ev.guardUp[t] = true; }
      } else {
        p.sameHits = 0;                   // a jump sat or a big one: the guard drops
        p.guard = false;
      }
    }
  }

  // Power-ups: one at a time, taking turns between the pets
  if (!s.power.on) {
    if (s.powerIn > 0) s.powerIn--;
    if (s.powerIn == 0) {
      s.power = SfPower();
      s.power.on = true;
      s.power.kind = (uint8_t)(sfRandU(s) & 1);
      s.power.toward = s.powerNext;
      s.powerNext = (uint8_t)(1 - s.powerNext);
      s.power.x = (SF_W - SF_POWER) / 2.0f;
      s.power.y = -SF_POWER;
      s.cpuPowerDecided = false;
      ev.powerAppeared = true;
    }
  } else {
    SfPower &pw = s.power;
    pw.age++;
    float endX = sfPetX(pw.toward) + (SF_PET_W - SF_POWER) / 2.0f;
    float startX = (SF_W - SF_POWER) / 2.0f;
    if (pw.age <= SF_POWER_DRIFT) {
      float u = pw.age / (float)SF_POWER_DRIFT;
      float e = u * (2 - u);   // slows as it arrives
      pw.x = startX + (endX - startX) * e;
      pw.y = -SF_POWER + (SF_POWER_HOVER_Y + SF_POWER) * e;
    } else {
      pw.x = endX;
      pw.y = SF_POWER_HOVER_Y + (((pw.age / 8) % 4) == 1 ? -1 : ((pw.age / 8) % 4) == 3 ? 1 : 0);   // bobs
    }
    // Caught by jumping into it
    for (uint8_t i = 0; i < 2 && pw.on; i++) {
      if (!sfOverlap(pw.x, pw.y, SF_POWER, SF_POWER, sfPetX(i) + 3, sfPetTop(s, i), SF_PET_W - 6, SF_PET_H)) continue;
      pw.on = false;
      ev.caught = (int8_t)i;
      ev.caughtKind = pw.kind;
      s.points[i] += SF_PTS_POWER;
      ev.points[i] += SF_PTS_POWER;
      if (pw.kind == SF_POWER_BOLT) s.pet[i].bolt = SF_BOLT_FRAMES;
      else s.pet[i].shield = true;
    }
    if (pw.on && pw.age >= SF_POWER_DRIFT + SF_POWER_HOVER) pw.on = false;   // gone
    if (!pw.on) s.powerIn = (uint16_t)sfRand(s, SF_POWER_GAP_MIN, SF_POWER_GAP_MAX);
  }

  // Out of hearts: the round is over (both at once: the one hit first... a
  // draw is replayed as nobody's round)
  bool out0 = s.pet[0].hearts == 0, out1 = s.pet[1].hearts == 0;
  if (out0 || out1) {
    s.phase = SF_ROUND_OVER;
    s.phaseLeft = SF_ROUND_END;
    ev.roundOver = true;
    if (out0 && out1) {
      s.roundWinner = -1;
    } else {
      uint8_t w = out1 ? 0 : 1;
      s.roundWinner = (int8_t)w;
      s.pet[w].rounds++;
      s.bonus = sfRoundBonus(s, w);
      s.points[w] += s.bonus.total();
    }
    for (auto &sh : s.shots) sh.on = false;
    s.power.on = false;
  }
  return ev;
}

// How a press on the one button is read in Sat Fighter: let go before
// SF_HOLD_MS = a tap (shoot, on release); still down at SF_HOLD_MS = a hold
// (jump, at once). The rest of a hold does nothing more.
#define SF_HOLD_MS 170
struct SfPress { bool down = false; bool held = false; uint32_t since = 0; };
enum : uint8_t { SF_PRESS_NONE = 0, SF_PRESS_TAP = 1, SF_PRESS_HOLD = 2 };
inline uint8_t sfPressUpdate(SfPress &p, bool down, uint32_t now) {
  if (down && !p.down) { p.down = true; p.held = false; p.since = now; return SF_PRESS_NONE; }
  if (down && p.down) {
    if (!p.held && now - p.since >= SF_HOLD_MS) { p.held = true; return SF_PRESS_HOLD; }
    return SF_PRESS_NONE;
  }
  if (!down && p.down) {
    p.down = false;
    return p.held ? SF_PRESS_NONE : SF_PRESS_TAP;
  }
  return SF_PRESS_NONE;
}

#endif
