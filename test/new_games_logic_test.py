"""Host checks of the Pong and Sat Fighter rules (0.1.23, Sat Fighter 0.1.30).
Run: python3 test/new_games_logic_test.py (requires clang++ or g++).

pong_logic.h
- a player's paddle slides by itself and a tap turns it round; top and
  bottom paddles are longer; the serve waits, then goes at the start speed
- the ball never leaves through a wall, speeds up per hit up to the cap
- a computer that "never loses" never misses; 4 computers knocking each
  other out leave exactly one winner, the others walls
- the beatable computer misses more on Easy than on Hard, and a player who
  never taps loses
sat_fighter_logic.h
- the jump arc; the cooldown; shots that meet cancel (a big one wins); a hit
  costs a heart, then a short blink with no damage; the shield blocks one hit;
  a jump clears a ground shot; a power-up is only caught by jumping
- best of 3 with 3 hearts; it dodges more on Hard than on Easy
- mashing doesn't win (0.1.30): after 2 standing hits in a row the computer
  guards, stops standing sats and counters with a big sat; a jump sat (or a
  big one) gets through and drops the guard. A masher loses every match on
  every level; a player who jumps and mixes moves wins
- points (0.1.30): 100 a standing hit, 200 a jump hit, +100 for switching
  moves, 50 a power-up; a round won adds hearts left, perfect and speed
  bonuses; the match winner gets 1000
- a tap vs a hold on the button
"""
from pathlib import Path
import shutil, subprocess, tempfile

root = Path(__file__).resolve().parents[1] / 'satoshi_pet_heltec'

main = r'''
#include <cassert>
#include <cstdio>
#include <cmath>
#include "pong_logic.h"
#include "sat_fighter_logic.h"

// ---------------- Pong ----------------

// A player who steers well: turns the paddle round to meet the ball
static void pongBot(const PongState &s, PongInput &in) {
  const PongSide &p = s.side[PONG_LEFT];
  float centre = p.pos + p.len / 2.0f;
  float want = s.phase == PONG_PLAY && pongHeading(s, PONG_LEFT) ? pongPredict(s, PONG_LEFT) : PONG_H / 2.0f;
  if ((want - centre) * p.dir < -3) in.tap = 1 << PONG_LEFT;
}

static void pongPaddles() {
  PongState s;
  pongSetupSolo(s, 1, 42);
  assert(s.side[PONG_LEFT].kind == PONG_KIND_HUMAN && s.side[PONG_RIGHT].kind == PONG_KIND_CPU);
  assert(s.side[PONG_TOP].kind == PONG_KIND_WALL && s.side[PONG_BOTTOM].kind == PONG_KIND_WALL);
  assert(s.side[PONG_LEFT].len == PONG_LEN_SIDE);
  const uint8_t four[4] = {PONG_KIND_HUMAN, PONG_KIND_HUMAN, PONG_KIND_HUMAN, PONG_KIND_HUMAN};
  PongState f;
  pongSetup(f, four, pongSkillFor(1), 1);
  assert(f.side[PONG_TOP].len == PONG_LEN_END && f.side[PONG_LEFT].len == PONG_LEN_SIDE);
  assert(PONG_LEN_END > PONG_LEN_SIDE);

  // Slides by itself; a tap turns it round
  float y0 = s.side[PONG_LEFT].pos;
  PongInput none;
  pongStep(s, none);
  assert(fabsf(s.side[PONG_LEFT].pos - (y0 + s.skill.playerSpeed)) < 1e-4f);
  PongInput tap; tap.tap = 1 << PONG_LEFT;
  pongStep(s, tap);
  assert(s.side[PONG_LEFT].dir == -1);
  assert(fabsf(s.side[PONG_LEFT].pos - y0) < 1e-4f);
  // Turns round by itself at the ends, never past them
  for (int i = 0; i < 400; i++) {
    pongStep(s, none);
    assert(s.side[PONG_LEFT].pos >= pongPosMin() - 1e-3f);
    assert(s.side[PONG_LEFT].pos <= pongPosMax(s.side[PONG_LEFT], PONG_LEFT) + 1e-3f);
  }
}

static void pongServeAndWalls() {
  PongState s;
  pongSetupSolo(s, 0, 7);
  PongInput none;
  int served = -1;
  for (int i = 0; i < PONG_SERVE_FRAMES + 2; i++) if (pongStep(s, none).served) served = i;
  assert(served == PONG_SERVE_FRAMES - 1);
  assert(fabsf(s.speed - s.skill.ballStart) < 1e-4f && s.vx < 0);   // toward the player first

  // A long rally between two never-missing computers: the ball stays on
  // the court, speeds up to the cap and no more
  const uint8_t walls[4] = {PONG_KIND_CPU_WALL, PONG_KIND_CPU_WALL, PONG_KIND_WALL, PONG_KIND_WALL};
  for (uint8_t lvl = 0; lvl < 3; lvl++) {
    PongState w;
    pongSetup(w, walls, pongSkillFor(lvl), 99 + lvl);
    for (int i = 0; i < 30000; i++) {
      PongEvents ev = pongStep(w, none);
      assert(ev.missed < 0);
      assert(w.bx >= 0 && w.bx <= PONG_W && w.by >= 0 && w.by <= PONG_H);
      assert(w.speed <= w.skill.ballMax + 1e-4f);
    }
    assert(fabsf(w.speed - w.skill.ballMax) < 1e-4f);
    assert(w.hits[PONG_LEFT] > 100 && w.hits[PONG_RIGHT] > 100);
  }
}

static void pongThreeAndFour() {
  // 3 players and the never-losing computer: it never misses
  const uint8_t three[4] = {PONG_KIND_CPU, PONG_KIND_CPU, PONG_KIND_CPU, PONG_KIND_CPU_WALL};
  // 4: everyone can be knocked out; the last one in wins
  const uint8_t four[4] = {PONG_KIND_CPU, PONG_KIND_CPU, PONG_KIND_CPU, PONG_KIND_CPU};
  for (int round = 0; round < 2; round++) {
    for (uint32_t seed = 1; seed <= 20; seed++) {
      PongState s;
      pongSetup(s, round ? four : three, pongSkillFor(0), seed);
      PongInput none;
      int frames = 0;
      while (pongWinner(s) < 0 && frames < 400000) {
        PongEvents ev = pongStep(s, none);
        frames++;
        if (ev.missed >= 0) {
          assert(s.side[ev.missed].kind == PONG_KIND_CPU);
          pongEliminate(s, (uint8_t)ev.missed);
        }
        if (s.phase == PONG_OUT && pongBallGone(s)) {
          int to = 0;
          while (s.side[to].kind == PONG_KIND_WALL) to++;
          pongServe(s, (uint8_t)to);
        }
        assert(s.phase == PONG_OUT || (s.bx >= -1 && s.bx <= PONG_W + 1 && s.by >= -1 && s.by <= PONG_H + 1));
      }
      int w = pongWinner(s);
      assert(w >= 0 && pongPlayersLeft(s) == 1);
      if (!round) assert(s.side[3].kind == PONG_KIND_CPU_WALL && w != 3);
      for (int i = 0; i < 4; i++)
        if (i != w && !(round == 0 && i == 3)) assert(s.side[i].kind == PONG_KIND_WALL);
    }
  }
}

// Solo games with the steering bot: how often the computer misses per return
static float pongCpuMissRate(uint8_t lvl, int *botReturns) {
  int cpuMiss = 0, ret = 0;
  for (uint32_t seed = 1; seed <= 60; seed++) {
    PongState s;
    pongSetupSolo(s, lvl, seed * 7919);
    int balls = PONG_SOLO_BALLS, frames = 0;
    int8_t missed = -1;
    while (balls > 0 && frames < 200000) {
      PongInput in;
      pongBot(s, in);
      PongEvents ev = pongStep(s, in);
      frames++;
      if (ev.paddle == PONG_LEFT) ret++;
      if (ev.missed == PONG_LEFT) balls--;
      if (ev.missed == PONG_RIGHT) cpuMiss++;
      if (ev.missed >= 0) missed = ev.missed;
      if (s.phase == PONG_OUT && pongBallGone(s)) pongServe(s, (uint8_t)missed);
      if (cpuMiss > 3000) break;
    }
  }
  *botReturns = ret;
  return ret ? cpuMiss / (float)ret : 0;
}

static void pongDifficulty() {
  int r0, r1, r2;
  float e = pongCpuMissRate(0, &r0), m = pongCpuMissRate(1, &r1), h = pongCpuMissRate(2, &r2);
  printf("pong: computer misses per return easy %.3f, medium %.3f, hard %.3f (returns %d/%d/%d)\n", e, m, h, r0, r1, r2);
  assert(e > m && m > h && h > 0);
  assert(r0 > 0 && r2 > 0);
  // Harder is faster
  assert(pongSkillFor(0).ballStart < pongSkillFor(1).ballStart && pongSkillFor(1).ballStart < pongSkillFor(2).ballStart);
  assert(pongSkillFor(0).cpuSpeed < pongSkillFor(2).cpuSpeed);

  // Never tapping: the game ends
  PongState s;
  pongSetupSolo(s, 1, 5);
  int balls = PONG_SOLO_BALLS, frames = 0;
  int8_t missed = -1;
  PongInput none;
  while (balls > 0 && frames < 200000) {
    PongEvents ev = pongStep(s, none);
    frames++;
    if (ev.missed == PONG_LEFT) balls--;
    if (ev.missed >= 0) missed = ev.missed;
    if (s.phase == PONG_OUT && pongBallGone(s)) pongServe(s, (uint8_t)missed);
  }
  assert(balls == 0);
}

// ---------------- Sat Fighter ----------------

static SfState fightNow(uint8_t lvl = 1, uint32_t seed = 3) {
  SfState s;
  sfSetup(s, lvl, seed);
  SfInput none;
  while (s.phase != SF_FIGHT) sfStep(s, none);
  s.powerIn = 60000;   // no power-ups unless a check wants one
  return s;
}

static void sfJumpArc() {
  SfState s = fightNow();
  SfInput in; in.jump[0] = true;
  SfEvents ev = sfStep(s, in);
  assert(ev.jumped[0]);
  float peak = 0;
  int air = 1;
  SfInput none;
  // A second jump in the air does nothing
  SfInput again; again.jump[0] = true;
  assert(!sfStep(s, again).jumped[0]);
  air++;
  while (s.pet[0].inAir) { sfStep(s, none); air++; if (s.pet[0].y > peak) peak = s.pet[0].y; }
  printf("sat fighter: jump peak %.1f px, %d frames in the air\n", peak, air);
  assert(peak > 20 && peak < 27);
  assert(air >= 25 && air <= 32);
  assert(s.pet[0].y == 0);
}

static void sfCooldownAndCancel() {
  SfState s = fightNow();
  int shots = 0;
  for (int i = 0; i < 100; i++) {
    SfInput in; in.shoot[0] = true;
    if (sfStep(s, in).shot[0]) shots++;
  }
  assert(shots <= 100 / SF_COOLDOWN + 1 && shots >= 100 / (SF_COOLDOWN + 1));

  // Both fire at once, standing: the sats meet in the middle and cancel
  s = fightNow();
  SfInput both; both.shoot[0] = both.shoot[1] = true;
  sfStep(s, both);
  bool cancel = false, hit = false;
  SfInput none;
  for (int i = 0; i < 80; i++) {
    SfEvents ev = sfStep(s, none);
    cancel |= ev.cancel;
    hit |= ev.hit[0] || ev.hit[1];
  }
  assert(cancel && !hit);
  assert(s.pet[0].hearts == SF_HEARTS && s.pet[1].hearts == SF_HEARTS);

  // With the bolt, a big sat runs through a small one and hits
  s = fightNow();
  s.pet[0].bolt = SF_BOLT_FRAMES;
  sfStep(s, both);
  cancel = false;
  for (int i = 0; i < 80; i++) {
    SfEvents ev = sfStep(s, none);
    cancel |= ev.cancel;
  }
  assert(cancel && s.pet[1].hearts == SF_HEARTS - 1 && s.pet[0].hearts == SF_HEARTS);
}

static void sfHitsShieldDodge() {
  // A hit costs a heart; a second sat while it blinks does nothing
  SfState s = fightNow();
  SfInput shoot; shoot.shoot[0] = true;
  SfInput none;
  sfStep(s, shoot);
  int hitAt = -1;
  for (int i = 0; i < 80 && hitAt < 0; i++) if (sfStep(s, none).hit[1]) hitAt = i;
  assert(hitAt > 0 && s.pet[1].hearts == SF_HEARTS - 1 && s.pet[1].hurt > 0);
  s.pet[1].hurt = 0;
  s.pet[0].cooldown = 0;
  // The shield takes the next one
  s.pet[1].shield = true;
  sfStep(s, shoot);
  bool blocked = false;
  for (int i = 0; i < 80; i++) blocked |= sfStep(s, none).blocked[1];
  assert(blocked && !s.pet[1].shield && s.pet[1].hearts == SF_HEARTS - 1);

  // A jump at the right time clears a ground shot
  s = fightNow();
  sfStep(s, shoot);
  SfShot *sh = nullptr;
  for (auto &x : s.shots) if (x.on) sh = &x;
  assert(sh);
  float hx, hy, hw, hh;
  sfHitBox(s, 1, hx, hy, hw, hh);
  int arrive = (int)((hx - (sh->x + SF_SHOT)) / sh->vx);
  bool hit = false;
  for (int i = 0; i < 90; i++) {
    SfInput in;
    in.jump[1] = (i == arrive - 6);
    hit |= sfStep(s, in).hit[1];
  }
  assert(!hit && s.pet[1].hearts == SF_HEARTS);
  // Shot from the air slants down and still reaches a standing pet
  s = fightNow();
  SfInput jump; jump.jump[0] = true;
  sfStep(s, jump);
  for (int i = 0; i < 12; i++) sfStep(s, none);
  assert(s.pet[0].y > 15);
  sfStep(s, shoot);
  hit = false;
  for (int i = 0; i < 90; i++) hit |= sfStep(s, none).hit[1];
  assert(hit);
}

static void sfPowerUps() {
  for (int kind = 0; kind < 2; kind++) {
    // Standing still: it floats down, hovers out of reach and goes
    SfState s = fightNow(1, 11 + kind);
    s.powerIn = 1;
    SfInput none;
    bool appeared = false, caught = false;
    for (int i = 0; i < SF_POWER_DRIFT + SF_POWER_HOVER + 10; i++) {
      SfEvents ev = sfStep(s, none);
      appeared |= ev.powerAppeared;
      caught |= ev.caught >= 0;
    }
    assert(appeared && !caught && !s.power.on);

    // Jumping into it once it hovers over you: caught
    s = fightNow(1, 21 + kind);
    s.powerIn = 1;
    sfStep(s, none);
    assert(s.power.on);
    uint8_t who = s.power.toward;
    s.power.kind = (uint8_t)kind;
    for (int i = 0; i < SF_POWER_DRIFT + 5; i++) sfStep(s, none);
    SfInput jump; jump.jump[who] = true;
    caught = false;
    SfEvents ev = sfStep(s, jump);
    for (int i = 0; i < 40 && ev.caught < 0; i++) ev = sfStep(s, none);
    assert(ev.caught == who && ev.caughtKind == kind);
    if (kind == SF_POWER_BOLT) {
      assert(s.pet[who].bolt > 0);
      while (s.pet[who].inAir || s.pet[who].cooldown) sfStep(s, none);
      SfInput sh; sh.shoot[who] = true;
      sfStep(s, sh);
      bool big = false;
      for (auto &x : s.shots) if (x.on && x.owner == who) big = x.big && fabsf(x.vx) == SF_SHOT_V_BIG;
      assert(big);
    } else {
      assert(s.pet[who].shield);
    }
    // The next one goes to the other pet
    assert(s.powerNext != who);
  }
}

// A whole match: the player (side 0) shoots now and then and never jumps
static void sfMatch(uint8_t lvl, uint32_t seed, int shootEvery, int *score, int *winner, int *cpuHits, int *playerShots) {
  SfState s;
  sfSetup(s, lvl, seed);
  int frames = 0;
  *cpuHits = *playerShots = 0;
  while (s.phase != SF_MATCH_OVER && frames < 100000) {
    SfInput in;
    in.shoot[0] = shootEvery > 0 && frames % shootEvery == 0;
    sfCpuThink(s, 1, in);
    SfEvents ev = sfStep(s, in);
    if (ev.hit[1]) (*cpuHits)++;
    if (ev.shot[0]) (*playerShots)++;
    assert(s.pet[0].rounds <= SF_ROUNDS_TO_WIN && s.pet[1].rounds <= SF_ROUNDS_TO_WIN);
    frames++;
  }
  assert(s.phase == SF_MATCH_OVER);
  *score = s.pet[0].rounds;
  *winner = s.matchWinner;
  assert(s.round <= 3);
  assert(s.pet[s.matchWinner].rounds == SF_ROUNDS_TO_WIN);
}

static void sfMatchesAndDifficulty() {
  // Never shooting: the computer wins 2-0
  int score, winner, cpuHits, shots;
  sfMatch(1, 5, 0, &score, &winner, &cpuHits, &shots);
  assert(winner == 1 && score == 0);

  // Easy lets more of the player's sats through than Hard
  float rate[3];
  for (uint8_t lvl = 0; lvl < 3; lvl++) {
    long hits = 0, fired = 0;
    for (uint32_t seed = 1; seed <= 40; seed++) {
      sfMatch(lvl, seed * 131, 37, &score, &winner, &cpuHits, &shots);
      hits += cpuHits;
      fired += shots;
    }
    rate[lvl] = hits / (float)fired;
  }
  printf("sat fighter: player's sats that hit the computer easy %.2f, medium %.2f, hard %.2f\n", rate[0], rate[1], rate[2]);
  assert(rate[0] > rate[1] && rate[1] > rate[2]);
}

// A player: 0 mashes (a tap every 6 frames, never jumps); 1 plays well
// (jumps the computer's sats, jump-shoots while its guard is up)
static void sfPlay(uint8_t lvl, uint32_t seed, int policy, SfState &s, int *guardBlocks, int *counters) {
  sfSetup(s, lvl, seed);
  int f = 0, airShotAt = -1;
  *guardBlocks = *counters = 0;
  while (s.phase != SF_MATCH_OVER && f < 200000) {
    SfInput in;
    if (policy == 0) {
      in.shoot[0] = f % 6 == 0;
    } else {
      bool jump = false;
      for (auto &sh : s.shots) {
        if (!sh.on || sh.owner != 1) continue;
        float hx, hy, hw, hh;
        sfHitBox(s, 0, hx, hy, hw, hh);
        float d = sh.x - (hx + hw);
        if (d > 0 && d / fabsf(sh.vx) < 9 && !s.pet[0].inAir) jump = true;
      }
      if (s.pet[1].guard && !s.pet[0].inAir && s.pet[0].cooldown == 0) jump = true;
      if (jump) { in.jump[0] = true; airShotAt = f + 8; }
      if (s.pet[0].inAir && f == airShotAt) in.shoot[0] = true;
      else if (!s.pet[0].inAir && f % 4 == 0 && !s.pet[1].guard && !s.pet[1].inAir) in.shoot[0] = true;
    }
    sfCpuThink(s, 1, in);
    SfEvents ev = sfStep(s, in);
    *guardBlocks += ev.guarded[1];
    *counters += ev.counter[1];
    f++;
  }
  assert(s.phase == SF_MATCH_OVER);
}

static void sfNoMashing() {
  // The guard: two standing hits in a row put it up; a third standing sat is
  // stopped (no heart lost) and a big counter sat comes back
  SfState s = fightNow(1, 21);
  s.skill.counterPct = 100;
  s.skill.dodgePct = 0;
  s.cpuFireIn = 60000;
  s.powerIn = 60000;
  SfInput shoot; shoot.shoot[0] = true;
  SfInput none;
  auto hitOnce = [&](SfInput first) {
    SfEvents ev = sfStep(s, first);
    for (int i = 0; i < 120; i++) {
      if (ev.hit[1] || ev.guarded[1]) return ev;
      ev = sfStep(s, none);
    }
    return ev;
  };
  auto settle = [&]() { while (s.pet[1].hurt || s.pet[0].cooldown || s.pet[0].inAir) sfStep(s, none); };
  SfEvents ev = hitOnce(shoot);
  assert(ev.hit[1] && !s.pet[1].guard && s.points[0] == SF_PTS_HIT);
  settle();
  ev = hitOnce(shoot);
  assert(ev.hit[1] && ev.guardUp[1] && s.pet[1].guard && s.pet[1].hearts == 1);
  settle();
  ev = hitOnce(shoot);
  assert(ev.guarded[1] && !ev.hit[1] && ev.counter[1] && s.pet[1].hearts == 1);
  bool bigBack = false;
  for (auto &x : s.shots) bigBack |= x.on && x.owner == 1 && x.big;
  assert(bigBack);
  // Jumping clears the counter
  int lost = 0;
  for (int i = 0; i < 160; i++) {
    SfInput in;
    for (auto &x : s.shots) {
      if (!x.on || x.owner != 1) continue;
      float hx, hy, hw, hh;
      sfHitBox(s, 0, hx, hy, hw, hh);
      if (x.x - (hx + hw) < 14 && !s.pet[0].inAir) in.jump[0] = true;
    }
    lost += sfStep(s, in).hit[0];
  }
  assert(lost == 0);
  settle();
  // A jump sat goes over the guard: a hit, the guard drops, and it scores
  // 200 + 100 for switching from standing
  SfInput jump; jump.jump[0] = true;
  sfStep(s, jump);
  for (int i = 0; i < 10; i++) sfStep(s, none);
  ev = hitOnce(shoot);
  assert(ev.hit[1] && !s.pet[1].guard && s.pet[1].sameHits == 0);
  assert(ev.points[0] == SF_PTS_JUMP_HIT + SF_PTS_MIX);
  // That was its last heart: the round bonus is in too (1 heart lost to
  // nothing: perfect)
  assert(ev.roundOver && s.roundWinner == 0 && s.bonus.perfect == SF_PTS_PERFECT && s.bonus.hearts == 3 * SF_PTS_HEART);
  assert(s.points[0] == 2 * SF_PTS_HIT + SF_PTS_JUMP_HIT + SF_PTS_MIX + s.bonus.total());

  // Whole matches: a masher loses every one on every level; a player who
  // jumps and mixes moves wins most, and scores far more
  for (uint8_t lvl = 0; lvl < 3; lvl++) {
    int mashWins = 0, goodWins = 0;
    long mashPts = 0, goodPts = 0;
    for (uint32_t seed = 1; seed <= 60; seed++) {
      SfState m, g;
      int gb, ct;
      sfPlay(lvl, seed * 7919, 0, m, &gb, &ct);
      mashWins += m.matchWinner == 0;
      mashPts += m.points[0];
      assert(gb > 0);
      sfPlay(lvl, seed * 7919, 1, g, &gb, &ct);
      goodWins += g.matchWinner == 0;
      goodPts += g.points[0];
    }
    printf("sat fighter level %d: masher wins %d/60 (%ld pts avg), good player %d/60 (%ld pts avg)\n",
           lvl, mashWins, mashPts / 60, goodWins, goodPts / 60);
    assert(mashWins == 0);
    assert(goodWins >= (lvl == 2 ? 25 : 55));
    assert(goodPts > 4 * mashPts);
  }
}

static void sfPoints() {
  SfState s;
  sfSetup(s, 1, 1);
  // Hits: standing 100, jump 200, +100 when the move changes
  assert(sfScoreHit(s, 0, false) == SF_PTS_HIT);
  assert(sfScoreHit(s, 0, false) == SF_PTS_HIT);
  assert(sfScoreHit(s, 0, true) == SF_PTS_JUMP_HIT + SF_PTS_MIX);
  assert(sfScoreHit(s, 0, true) == SF_PTS_JUMP_HIT);
  assert(sfScoreHit(s, 0, false) == SF_PTS_HIT + SF_PTS_MIX);
  assert(s.points[0] == 900 && s.points[1] == 0);
  // A round won: hearts left, perfect, speed (10 a second under 30)
  s.pet[0].hearts = 3; s.heartsLost[0] = 0; s.roundFrames = 12000 / SF_FRAME_MS;   // 12 s
  SfBonus b = sfRoundBonus(s, 0);
  assert(b.hearts == 300 && b.perfect == SF_PTS_PERFECT && b.speed == 180 && b.total() == 780);
  s.pet[0].hearts = 1; s.heartsLost[0] = 2; s.roundFrames = 40000 / SF_FRAME_MS;    // slow and hurt
  b = sfRoundBonus(s, 0);
  assert(b.hearts == 100 && b.perfect == 0 && b.speed == 0);
}

static void sfPress() {
  SfPress p;
  assert(sfPressUpdate(p, true, 1000) == SF_PRESS_NONE);
  assert(sfPressUpdate(p, true, 1100) == SF_PRESS_NONE);
  assert(sfPressUpdate(p, false, 1120) == SF_PRESS_TAP);           // quick: shoot
  assert(sfPressUpdate(p, true, 2000) == SF_PRESS_NONE);
  assert(sfPressUpdate(p, true, 2000 + SF_HOLD_MS) == SF_PRESS_HOLD);  // held: jump at once
  assert(sfPressUpdate(p, true, 2600) == SF_PRESS_NONE);           // once per hold
  assert(sfPressUpdate(p, false, 2700) == SF_PRESS_NONE);          // letting go doesn't shoot too
}

int main() {
  pongPaddles();
  pongServeAndWalls();
  pongThreeAndFour();
  pongDifficulty();
  sfJumpArc();
  sfCooldownAndCancel();
  sfHitsShieldDodge();
  sfPowerUps();
  sfMatchesAndDifficulty();
  sfNoMashing();
  sfPoints();
  sfPress();
  puts("new games logic: ok");
  return 0;
}
'''

cxx = shutil.which('clang++') or shutil.which('g++')
assert cxx, 'needs clang++ or g++'
with tempfile.TemporaryDirectory() as d:
    src = Path(d) / 't.cpp'
    src.write_text(main)
    exe = Path(d) / 't'
    subprocess.run([cxx, '-std=c++17', '-O1', '-Wall', '-Werror', '-I', str(root), str(src), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print('new_games_logic_test: all passed')
