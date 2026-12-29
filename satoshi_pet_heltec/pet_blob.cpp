#ifndef BUTTON_PIN_PRG
#define BUTTON_PIN_PRG 0      // Heltec KEY button (PRG) on GPIO0
#endif
#ifndef BUTTON_PIN_EXTERNAL
#define BUTTON_PIN_EXTERNAL 2 // External button (active LOW with pull-up)
#endif

#include "game_rng.h"
#include <Wire.h>
#include <esp_task_wdt.h>
#include "pet_blob.h"
#include "config.h"
#include <time.h>
#include <utility>
// config.cpp: quiet hours (the pet sleeps through them: no decay)
bool isQuietHourNow(int hour);
void quietHoursRange(int &start, int &end);
#include <WiFi.h>
#include "economy.h"
extern void wakeForNotification();
extern bool lastSyncSucceeded;
#include "pet_sprites_simple.h"
#include "display_assets.h"
#include "food_bitmaps.h"
#include "celebration_coin.h"
#include "treasure_chest.h"
#include "celebration_icons.h"
#include "sound.h"
#include "hold_press.h"
#include "ui_bits.h"
#include "menu_icons.h"
#include "button_handler.h"
#include "stickers.h"
#include "shop.h"
#include "ota_update.h"
#include "ota_notice_logic.h"
#include "released_games.h"
#include "text_scroll.h"
#include "referral_logic.h"
#include "pb_cues.h"
#include "rank_drop.h"

// Forward declarations
void handleJobsMenu(SSD1306Wire &display);
static void drawReviveTag(SSD1306Wire &d);   // fainted: "Revive 100" on the home screen

extern GanamosConfig ganamosConfig;

PetKind petKindFromString(const String& petType) {
  if (petType.equalsIgnoreCase("dog")) return PET_DOG;
  if (petType.equalsIgnoreCase("squirrel")) return PET_SQUIRREL;
  if (petType.equalsIgnoreCase("turtle")) return PET_TURTLE;
  if (petType.equalsIgnoreCase("rabbit") || petType.equalsIgnoreCase("bunny")) return PET_BUNNY;
  if (petType.equalsIgnoreCase("owl")) return PET_OWL;
  if (petType.equalsIgnoreCase("panda")) return PET_PANDA;
  if (petType.equalsIgnoreCase("fox")) return PET_FOX;
  if (petType.equalsIgnoreCase("bear")) return PET_BEAR;
  return PET_CAT;  // "cat" and unknown types
}

// The pet type string only changes on a config fetch, so the enum is cached and
// recomputed when the string differs (one String compare per call).
static PetKind currentPetKind() {
  static String cachedType;
  static PetKind cachedKind = PET_CAT;
  static bool cachedValid = false;
  if (!cachedValid || cachedType != ganamosConfig.petType) {
    cachedType = ganamosConfig.petType;
    cachedKind = petKindFromString(cachedType);
    cachedValid = true;
  }
  return cachedKind;
}

// Frame `index` of the current pet's animation `state` (a PetAnimationState;
// past the last frame: the last one), with its size. For stickers.cpp.
const uint8_t *petStateFrame(int state, int index, int &w, int &h) {
  const PetSpriteAnim &a = getPetSpriteAnim(currentPetKind(), (PetAnimationState)state);
  w = a.width;
  h = a.height;
  if (index >= a.frameCount) index = a.frameCount - 1;
  if (index < 0) index = 0;
  return a.frames[index];
}
PetKind petKindNow() { return currentPetKind(); }
// Idle frame `index` of any pet kind (the versus screen draws other players' pets)
const uint8_t *petKindFrame(PetKind kind, int index, int &w, int &h) {
  const PetSpriteAnim &a = getPetSpriteAnim(kind, (PetAnimationState)0);
  w = a.width;
  h = a.height;
  return a.frames[constrain(index, 0, a.frameCount - 1)];
}
// Frame `index` (clamped) of animation `state` of any pet kind (the room screens)
const uint8_t *petKindStateFrame(PetKind kind, int state, int index, int &w, int &h) {
  const PetSpriteAnim &a = getPetSpriteAnim(kind, (PetAnimationState)state);
  w = a.width;
  h = a.height;
  return a.frames[constrain(index, 0, a.frameCount - 1)];
}
int petKindStateFrameCount(PetKind kind, int state) {
  return getPetSpriteAnim(kind, (PetAnimationState)state).frameCount;
}
int petStateFrameCount(int state) {
  return getPetSpriteAnim(currentPetKind(), (PetAnimationState)state).frameCount;
}

// Horizontal position of the pet sprite on the home screen. Sprite width and
// height come from the per-pet animation table (getPetSpriteAnim).
static int petSpriteHomeX(PetKind kind) {
  return (kind == PET_BUNNY || kind == PET_OWL) ? 64 : 54;
}

bool showCelebration = false;
unsigned long celebrationStart = 0;
const unsigned long CELEBRATION_DURATION = 6000; // 6 seconds - longer celebration for earning sats!
// This celebration's length: at least 6 s, longer when the reason has to scroll
unsigned long celebrationDuration = CELEBRATION_DURATION;
int celebrationFrame = 0;
int satsEarned = 0;
String celebrationMessage = "";

// New job notification state
bool showNewJobNotification = false;
unsigned long newJobNotificationStart = 0;
const unsigned long NEW_JOB_NOTIFICATION_DURATION = 12000; // "New job!", the chest, then 7 s of the job itself
// This one's length (fixed now: long titles wrap instead of scrolling)
unsigned long newJobDuration = NEW_JOB_NOTIFICATION_DURATION;
String newJobTitle = "";
static bool newJobIsUpgrade = false;   // this "new job" slot is showing "New me!" instead
static bool newJobIsReferral = false;  // ... or "Friend joined!"
static bool newJobIsFeather = false;   // ... or "Top earner!" (the feather award)
int newJobReward = 0;

// Fix rejection notification state
bool showRejection = false;
unsigned long rejectionStart = 0;
const unsigned long REJECTION_DURATION = 5000; // 5 seconds
String rejectionMessage = "";

// Animation state tracking
PetAnimationState currentAnimState = ANIM_DEFAULT;
int eatAnimLoopsCompleted = 0;
const int EAT_ANIM_TOTAL_LOOPS = 5;  // Number of eat animation cycles
static int eatFoodIndex = -1;         // food being eaten (drawn at the mouth)

// ---- Pet animation timing ----
// Real pets mostly sit still: idle holds the first (rest) frame for a random
// 3-6 s, then plays the full idle sequence once (wink, sparkle...). Sad and
// die play through once, hold their last frame, and replay their last frames
// now and then. A 1 px "breath" bob runs while idle or sad.
static const unsigned long ANIM_FRAME_MS = 400;
enum AnimPhase : uint8_t { PHASE_REST, PHASE_GESTURE, PHASE_INTRO };
static AnimPhase animPhase = PHASE_REST;
static unsigned long animPhaseStart = 0;
static unsigned long nextGestureAt = 0;
static int currentAnimFrame = 0;
static const int TAIL_GESTURE_FRAMES = 4;  // sad/die: frames replayed as a gesture

static void scheduleGesture(unsigned long now, unsigned long minMs, unsigned long maxMs) {
  nextGestureAt = now + (unsigned long)random((long)minMs, (long)maxMs + 1);
}

static void enterAnimState(PetAnimationState state, unsigned long now) {
  currentAnimState = state;
  currentAnimFrame = 0;
  animPhaseStart = now;
  eatAnimLoopsCompleted = 0;
  if (state == ANIM_DEFAULT) {
    animPhase = PHASE_REST;
    scheduleGesture(now, 3000, 6000);
  } else {
    animPhase = PHASE_INTRO;  // sad/die play through; eat loops on its own
  }
}

// Advances the animation and returns the frame to draw for `now`.
static void advancePetAnimation(PetKind kind, unsigned long now) {
  int count = getPetAnimFrameCount(kind, currentAnimState);
  unsigned long elapsed = now - animPhaseStart;
  int step = (int)(elapsed / ANIM_FRAME_MS);

  if (currentAnimState == ANIM_EAT) {
    if (step >= count) {
      eatAnimLoopsCompleted++;
      animPhaseStart += (unsigned long)count * ANIM_FRAME_MS;
      step -= count;
      if (eatAnimLoopsCompleted >= EAT_ANIM_TOTAL_LOOPS) {
        eatFoodIndex = -1;
        enterAnimState((petStats.fullness < 20 || petStats.happiness < 20) ? ANIM_SAD : ANIM_DEFAULT, now);
        currentAnimFrame = 0;
        return;
      }
    }
    currentAnimFrame = step % count;
    return;
  }

  if (currentAnimState == ANIM_DEFAULT) {
    if (animPhase == PHASE_REST) {
      currentAnimFrame = 0;
      if ((long)(now - nextGestureAt) >= 0 && count > 1) {
        animPhase = PHASE_GESTURE;
        animPhaseStart = now;
        currentAnimFrame = 1;
      }
    } else {  // gesture: frames 1..count-1 once
      int frame = 1 + step;
      if (frame >= count) {
        animPhase = PHASE_REST;
        currentAnimFrame = 0;
        scheduleGesture(now, 3000, 6000);
      } else {
        currentAnimFrame = frame;
      }
    }
    return;
  }

  // ANIM_SAD / ANIM_DIE
  int tailStart = max(0, count - TAIL_GESTURE_FRAMES);
  if (animPhase == PHASE_INTRO) {
    if (step >= count - 1) {
      animPhase = PHASE_REST;
      currentAnimFrame = count - 1;
      scheduleGesture(now, 4000, 8000);
    } else {
      currentAnimFrame = step;
    }
  } else if (animPhase == PHASE_REST) {
    currentAnimFrame = count - 1;
    if ((long)(now - nextGestureAt) >= 0) {
      animPhase = PHASE_GESTURE;
      animPhaseStart = now;
      currentAnimFrame = tailStart;
    }
  } else {
    int frame = tailStart + step;
    if (frame >= count) {
      animPhase = PHASE_REST;
      currentAnimFrame = count - 1;
      scheduleGesture(now, 4000, 8000);
    } else {
      currentAnimFrame = frame;
    }
  }
}

// True while frames change faster than the 1 s idle redraw (a gesture, an
// intro or eating): the main loop then redraws every ANIM_FRAME_MS/2.
bool petAnimating() {
  return currentAnimState == ANIM_EAT || animPhase != PHASE_REST;
}

// 1 px breathing bob: up for the first half of each 2 s breath (idle and sad
// only). Half a breath matches the 1 s idle redraw, so each redraw alternates.
static int petBreathOffset(unsigned long now) {
  if (currentAnimState != ANIM_DEFAULT && currentAnimState != ANIM_SAD) return 0;
  return (now % 2000) < 1000 ? -1 : 0;
}

// Food on the floor beside the pet while it eats: the 48x48 icon pooled down
// to 16x16 (a pixel is set if any source pixel in its 3x3 block is), losing a
// bite from the side facing the pet every couple of chew loops.

// Last animation step drawn by each timed overlay; identical frames are not
// re-sent to the OLED. Reset by the matching trigger function.
static long lastCelebrationStepDrawn = -1;
static long lastNewJobStepDrawn = -1;
static long lastRejectionStepDrawn = -1;

struct FoodOption {
  const char* name;
  int coinCost;
  int fullnessPercent;   // Percent of hunger bar refilled (0-100)
  const unsigned char* bitmap;  // Pointer to food bitmap (all are 48x48)
};

// Cat food options (const without static allows linker to place in flash)
const FoodOption CAT_FOOD_OPTIONS[] PROGMEM = {
  {"Mouse", 100, 10, mouse_bitmap},
  {"Milk",  250, 25, milk_bitmap},
  {"Tuna", 1000, 100, tuna_bitmap}
};

// Dog food options
const FoodOption DOG_FOOD_OPTIONS[] PROGMEM = {
  {"Bone",   100, 10, bone_bitmap},
  {"Kibble", 250, 25, kibble_bitmap},
  {"Steak", 1000, 100, steak_bitmap}
};

// Rabbit food options
const FoodOption RABBIT_FOOD_OPTIONS[] PROGMEM = {
  {"Lettuce", 100, 10, lettuce_bitmap},
  {"Celery",  250, 25, celery_bitmap},
  {"Carrot", 1000, 100, carrot_bitmap}
};

// Squirrel food options
const FoodOption SQUIRREL_FOOD_OPTIONS[] PROGMEM = {
  {"Lettuce", 100, 10, lettuce_bitmap},
  {"Peanut",  250, 25, peanut_bitmap},
  {"Acorn",  1000, 100, acorn_bitmap}
};

// Turtle food options
// Bear: nuts and fish (the fish uses the tuna art)
const FoodOption BEAR_FOOD_OPTIONS[] PROGMEM = {
  {"Acorn",  100, 10, acorn_bitmap},
  {"Peanut", 250, 25, peanut_bitmap},
  {"Fish",  1000, 100, tuna_bitmap}
};

const FoodOption PANDA_FOOD_OPTIONS[] PROGMEM = {
  {"Berries", 100, 10, berries_bitmap},
  {"Fish",    250, 25, fish_bitmap},
  {"Bamboo", 1000, 100, bamboo_bitmap}
};

const FoodOption TURTLE_FOOD_OPTIONS[] PROGMEM = {
  {"Lettuce", 100, 10, lettuce_bitmap},
  {"Celery",  250, 25, celery_bitmap},
  {"Snail",  1000, 100, snail_bitmap}
};

static const int FOOD_OPTION_COUNT = 3; // All pets have 3 food options

static int clampFoodIndex(int index) {
  if (index < 0) return 0;
  if (index >= FOOD_OPTION_COUNT) return FOOD_OPTION_COUNT - 1;
  return index;
}

// Get the appropriate food options array based on pet type.
// "bunny" and "rabbit" both get rabbit food (they share the bunny sprites).
// There is no owl-specific food art, so the owl uses the cat menu
// (mouse/milk/tuna); unknown pet types also fall back to cat food.
static const FoodOption* getPetFoodOptions() {
  switch (currentPetKind()) {
    case PET_DOG: return DOG_FOOD_OPTIONS;
    case PET_BUNNY: return RABBIT_FOOD_OPTIONS;
    case PET_SQUIRREL: return SQUIRREL_FOOD_OPTIONS;
    case PET_TURTLE: return TURTLE_FOOD_OPTIONS;
    case PET_PANDA: return PANDA_FOOD_OPTIONS;
    case PET_BEAR: return BEAR_FOOD_OPTIONS;
    case PET_FOX:                                  // the cat menu: mouse/milk/tuna
    case PET_OWL:
    case PET_CAT:
    default: return CAT_FOOD_OPTIONS;
  }
}

static const FoodOption& getFoodOption(int index) {
  const FoodOption* options = getPetFoodOptions();
  return options[clampFoodIndex(index)];
}

// Where each pet's mouth is in its eating frames (found from the sprites:
// the lowest feature near the middle of the face): x across, y its bottom,
// and how big the food it holds is drawn (16 px, or 12 for the owl, whose
// beak sits between its eyes). In PetKind order.
static const int8_t PET_MOUTH[PET_KIND_COUNT][3] = {
  {30, 39, 16},  // cat
  {29, 35, 16},  // dog
  {30, 38, 16},  // squirrel
  {29, 36, 16},  // turtle
  {27, 43, 16},  // bunny (55 px eating frames)
  {24, 19, 12},  // owl: hanging from its beak (the tip is at row 19)
  {30, 45, 16},  // panda
  {30, 43, 16},  // fox
  {30, 44, 16},  // bear
};

// The food held in the pet's mouth: 16 px (or the pet's size; the 48 px art,
// each pixel the OR of a block so thin lines survive), on a black patch so
// the face's lines don't run through it, with `cols` of 16 columns' worth
// left (it gets smaller from both sides with each bite). spriteX/Y/H: where
// the eating sprite is.
static void drawFoodInMouth(SSD1306Wire &display, int foodIndex, int spriteX, int spriteY, int spriteH, int cols) {
  if (cols <= 0) return;
  PetKind kind = currentPetKind();
  const int size = PET_MOUTH[kind][2];     // 16 or 12 px
  const int blk = 48 / size;               // 3 or 4 art pixels per screen pixel
  int keep = cols * size / 16;
  if (keep <= 0) keep = 1;
  int half = size / 2;
  int mx = spriteX + PET_MOUTH[kind][0];
  int my = spriteY + min((int)PET_MOUTH[kind][1] - 1, spriteH - half - 1);  // its middle, on the screen
  if (size < 16) my = spriteY + PET_MOUTH[kind][1] + half - 2;  // hanging from the beak's tip
  int x0 = mx - half, y0 = my - half;
  int first = (size - keep) / 2;
  display.setColor(BLACK);
  display.fillRect(x0 + first - 1, y0 - 1, keep + 2, size + 2);
  display.setColor(WHITE);
  const unsigned char* bmp = getFoodOption(foodIndex).bitmap;
  for (int ty = 0; ty < size; ty++) {
    for (int tx = first; tx < first + keep; tx++) {
      bool on = false;
      for (int dy = 0; dy < blk && !on; dy++) {
        const unsigned char* row = bmp + (ty * blk + dy) * 6;  // 48 px = 6 bytes a row
        for (int dx = 0; dx < blk && !on; dx++) {
          int sx = tx * blk + dx;
          on = (pgm_read_byte(row + (sx >> 3)) >> (sx & 7)) & 1;
        }
      }
      if (on) display.setPixel(x0 + tx, y0 + ty);
    }
  }
}

// The price of a food (server-set, else built in)...
static int foodPrice(int foodIndex) {
  int i = clampFoodIndex(foodIndex);
  int c = economyConfig.foodCost[i];
  return c > 0 ? c : getFoodOption(i).coinCost;
}

// ...charged only for the fullness it actually adds: a feast at 75 full adds
// 25 and costs a quarter (rounded up to 10 coins). 0 when already full.
static int foodCharge(int foodIndex) {
  const FoodOption &o = getFoodOption(foodIndex);
  int gain = min(o.fullnessPercent, 100 - petStats.fullness);
  if (gain <= 0 || o.fullnessPercent <= 0) return 0;
  long c = ((long)foodPrice(foodIndex) * gain + o.fullnessPercent - 1) / o.fullnessPercent;
  return (int)(((c + 9) / 10) * 10);
}

static int lastFeedCharge = 0;

// A paid job: happiness up (the payment celebration plays as well)
void petJobDone() {
  if (petFainted()) return;   // the coins came; only a revive brings it back
  int before = petStats.happiness;
  petStats.happiness = min(100, petStats.happiness + economyConfig.jobHappiness);
  if (petStats.happiness != before) {
    Serial.printf("Job done: happiness %d -> %d\n", before, petStats.happiness);
    savePetStats();
  }
}

int getFoodCostByIndex(int foodIndex) {
  return foodCharge(foodIndex);
}

int getFoodFullnessPercent(int foodIndex) {
  return getFoodOption(foodIndex).fullnessPercent;
}

const char* getFoodNameByIndex(int foodIndex) {
  return getFoodOption(foodIndex).name;
}

int getFoodOptionCount() {
  return FOOD_OPTION_COUNT;
}

int getFoodIndexAtRow(int row) {
  int order[FOOD_OPTION_COUNT];
  for (int i = 0; i < FOOD_OPTION_COUNT; i++) order[i] = i;
  // Insertion sort: stable, so foods at the same price keep their order
  for (int i = 1; i < FOOD_OPTION_COUNT; i++)
    for (int j = i; j > 0 && foodPrice(order[j]) < foodPrice(order[j - 1]); j--) std::swap(order[j], order[j - 1]);
  return order[clampFoodIndex(row)];
}

// The reason line comes from the payment itself (queueCreditCelebration)
// rather than the server's legacy "last message" fields
static bool celebrationFromCredit = false;

void triggerCelebration(int earnedSats, String message = "") {
  celebrationFromCredit = false;
  showCelebration = true;
  celebrationStart = millis();
  celebrationFrame = 0;
  lastCelebrationStepDrawn = -1;
  celebrationDuration = CELEBRATION_DURATION;
  satsEarned = earnedSats;
  celebrationMessage = message;
  Serial.println("🎉 CELEBRATION! Earned " + String(earnedSats) + " sats!");
  if (message.length() > 0) {
    Serial.println("Message: " + message);
  }
  
  wakeForNotification();

  // Play the celebration sound!
  playSatsEarnedSound();
}

// New jobs wait in a queue and are announced one at a time, each with its
// chirp, a moment apart. The queue holds while the pet is pairing or showing
// its first-time intro and while a menu or game is open. During quiet hours a
// job shows silently (sounds are muted then) and never wakes a sleeping
// screen: it waits, and shows when someone wakes the pet. Jobs still waiting
// when quiet hours end are left to the morning summary.
// "Good morning": one announcement, with a chime, after quiet hours: how many
// jobs were posted overnight that are still open, not yet seen on the pet,
// and what they're worth. The server counts them for the night the pet asks
// about, after the newest job it has shown (config.cpp, noteJobSeen).
bool showMorningSummary = false;
unsigned long morningStart = 0;
const unsigned long MORNING_DURATION = 9500;
static int morningCount = 0;
static long morningSats = 0;
static bool morningPending = false;
static long lastMorningStepDrawn = -1;

static const ToneNote MORNING_TUNE[] = {{523, 110}, {659, 110}, {784, 110}, {1047, 220}, {0, 60}, {988, 110}, {1047, 260}};

void triggerMorningSummary(int count, long sats) {
  if (count <= 0) return;
  morningCount = count;
  morningSats = sats;
  morningPending = true;
  Serial.printf("🌅 Morning summary: %d job(s), %ld sats\n", count, sats);
  serviceNewJobQueue();
}

static void showMorning() {
  showMorningSummary = true;
  morningStart = millis();
  lastMorningStepDrawn = -1;
  wakeForNotification();
  soundPlay(MORNING_TUNE, sizeof(MORNING_TUNE) / sizeof(MORNING_TUNE[0]));
}

// Payments that arrived, celebrated one at a time like new jobs: never over a
// menu, a game or another announcement, and during quiet hours only once
// someone wakes the screen (silently, as sounds are muted then)
static const int CREDIT_QUEUE_MAX = 4;
static int creditQueueAmount[CREDIT_QUEUE_MAX];
static String creditQueueReason[CREDIT_QUEUE_MAX];
static int creditQueueCount = 0;

void queueCreditCelebration(int amount, const String &reason) {
  if (creditQueueCount >= CREDIT_QUEUE_MAX) {
    // Fold the rest into the last one: the total is still right
    creditQueueAmount[CREDIT_QUEUE_MAX - 1] += amount;
    creditQueueReason[CREDIT_QUEUE_MAX - 1] = "";
    return;
  }
  creditQueueAmount[creditQueueCount] = amount;
  creditQueueReason[creditQueueCount] = reason;
  creditQueueCount++;
  Serial.println("💰 Payment queued: " + String(amount) + " sats " + reason);
}

void serviceCreditQueue() {
  if (creditQueueCount == 0) return;
  extern bool showNewJobNotification;
  extern bool isPaired;
  extern int onboardingStep;
  extern bool inMenuMode;
  extern bool isQuietHours();
  extern bool isDisplayOff;
  extern bool isScreensaverActive;
  if (showCelebration || showNewJobNotification || showMorningSummary) return;
  if (!isPaired || onboardingStep > 0 || inMenuMode) return;
  if (isQuietHours() && (isDisplayOff || isScreensaverActive)) return;
  int amount = creditQueueAmount[0];
  String reason = creditQueueReason[0];
  for (int i = 1; i < creditQueueCount; i++) {
    creditQueueAmount[i - 1] = creditQueueAmount[i];
    creditQueueReason[i - 1] = creditQueueReason[i];
  }
  creditQueueCount--;
  triggerCelebration(amount, reason);
  celebrationFromCredit = true;
}

// "New in the Shop!" may show now: like the other alerts, not over another
// one, a menu or setup, and not in quiet hours (it waits for the morning).
// Games run their own loops, so it never shows during one.
bool shopAlertAllowed() {
  extern bool isPaired;
  extern int onboardingStep;
  extern bool inMenuMode;
  extern bool isQuietHours();
  if (showCelebration || showNewJobNotification || showMorningSummary || creditQueueCount > 0) return false;
  ReferralNotice r;
  if (referralAlertWaiting(r)) return false;   // "Friend joined!" first
  FeatherNotice fn;
  if (featherAlertWaiting(fn)) return false;   // and "Top earner!"
  if (rankDropAlertDue()) return false;         // and "<Rival> beat your score!"
  if (!isPaired || onboardingStep > 0 || inMenuMode) return false;
  return !isQuietHours();
}

static const int JOB_QUEUE_MAX = 6;
static String jobQueueTitle[JOB_QUEUE_MAX];
static int jobQueueReward[JOB_QUEUE_MAX];
static String jobQueueAt[JOB_QUEUE_MAX];     // posting time, for noteJobSeen
static bool jobQueueHeld[JOB_QUEUE_MAX];     // waited for the screen in quiet hours
static int jobQueueCount = 0;
static const unsigned long JOB_GAP_MS = 1500;  // between one announcement and the next
static unsigned long jobQueueNextAt = 0;

static void showNewJob(const String &title, int reward) {
  showNewJobNotification = true;
  newJobIsUpgrade = false;
  newJobIsReferral = false;
  newJobIsFeather = false;
  newJobNotificationStart = millis();
  lastNewJobStepDrawn = -1;
  newJobDuration = NEW_JOB_NOTIFICATION_DURATION;
  newJobTitle = title;
  newJobReward = reward;

  Serial.println("📋 NEW JOB! " + title + " (" + String(reward) + " sats)");

  wakeForNotification();

  // Play the new job chirp
  extern void playNewJobChirp();
  playNewJobChirp();
}

void triggerNewJobNotification(String title, int reward, const String &at) {
  if (jobQueueCount >= JOB_QUEUE_MAX) {
    // The newest wait for the morning summary: what was shown stays the
    // oldest jobs, so "seen up to" stays true
    Serial.println("📋 Job queue full, dropping: " + title);
    return;
  }
  jobQueueTitle[jobQueueCount] = title;
  jobQueueReward[jobQueueCount] = reward;
  jobQueueAt[jobQueueCount] = at;
  jobQueueHeld[jobQueueCount] = false;
  jobQueueCount++;
  Serial.println("📋 New job queued (" + String(jobQueueCount) + "): " + title);
  serviceNewJobQueue();
}

void serviceNewJobQueue() {
  static bool wasShowing = false;
  unsigned long now = millis();
  if (showNewJobNotification || showMorningSummary) {
    wasShowing = true;
    return;
  }
  if (wasShowing) {  // one just finished: a short pause before the next
    wasShowing = false;
    jobQueueNextAt = now + JOB_GAP_MS;
  }
  extern bool isPaired;
  extern int onboardingStep;
  extern bool inMenuMode;
  extern bool isQuietHours();
  extern bool isDisplayOff;
  extern bool isScreensaverActive;
  if (!isPaired || onboardingStep > 0 || inMenuMode) return;
  bool quiet = isQuietHours();
  // Jobs that waited through quiet hours for the screen: the morning summary
  // counts them instead
  if (!quiet && jobQueueCount > 0) {
    int kept = 0;
    for (int i = 0; i < jobQueueCount; i++) {
      if (jobQueueHeld[i]) continue;
      jobQueueTitle[kept] = jobQueueTitle[i];
      jobQueueReward[kept] = jobQueueReward[i];
      jobQueueAt[kept] = jobQueueAt[i];
      jobQueueHeld[kept] = false;
      kept++;
    }
    if (kept != jobQueueCount) Serial.println("📋 " + String(jobQueueCount - kept) + " job(s) from the night left to the morning summary");
    jobQueueCount = kept;
  }
  // The morning summary goes first
  if (morningPending && !quiet) {
    morningPending = false;
    showMorning();
    return;
  }
  if (showMorningSummary) return;
  if (jobQueueCount == 0 || (long)(now - jobQueueNextAt) < 0) return;
  if (quiet && (isDisplayOff || isScreensaverActive)) {
    // Nobody's looking at night: don't wake the screen. They wait, and show
    // (silently) when someone wakes the pet before morning.
    for (int i = 0; i < jobQueueCount; i++) jobQueueHeld[i] = true;
    return;
  }
  String title = jobQueueTitle[0];
  int reward = jobQueueReward[0];
  String at = jobQueueAt[0];
  for (int i = 1; i < jobQueueCount; i++) {
    jobQueueTitle[i - 1] = jobQueueTitle[i];
    jobQueueReward[i - 1] = jobQueueReward[i];
    jobQueueAt[i - 1] = jobQueueAt[i];
    jobQueueHeld[i - 1] = jobQueueHeld[i];
  }
  jobQueueCount--;
  extern bool jobAlreadySeen(const String &postedAt);
  extern void noteJobSeen(const String &postedAt);
  if (jobAlreadySeen(at)) {
    Serial.println("📋 Already seen in the Jobs list: " + title);
    return;
  }
  noteJobSeen(at);
  showNewJob(title, reward);
}

void releaseHeldNewJob() {
  serviceNewJobQueue();
}

static String celebrationAmountText(SSD1306Wire &display, long sats);
// Shared with the "sats earned" screen: when its reason line starts, and how
// a long bottom line scrolls
static const unsigned long CELEB_REASON_AT = 2400;   // ms: the reason line starts
static const int CELEB_SCROLL_PX_PER_S = 40;
static const unsigned long CELEB_SCROLL_HOLD = 1200;  // ms on the end of the text

// "New job!" in three parts:
//  1. "New job!" in big letters beside the big spinning ₿ coin (with its
//     shine and twinkles) from "sats earned", so it's clear straight away
//     what this is (0-1.6 s).
//  2. A treasure chest drops in low on the screen, rattles and bursts open;
//     the reward counts up above it while ₿ coins spill out over both sides
//     (1.6-5 s).
//  3. The job itself, which matters most: its title in big letters (smaller
//     when long, on up to four lines), the reward under it (5 s on).
// The chirp starts in triggerNewJobNotification.
static const unsigned long JOB_CHEST_AT = 1600;       // part 2
static const unsigned long JOB_OPEN_AT = JOB_CHEST_AT + 800;   // lid starts to lift
static const unsigned long JOB_OPENED_AT = JOB_OPEN_AT + 200;  // open: reward and coins
static const unsigned long JOB_INFO_AT = 5000;        // part 3
static const int JOB_CX = (128 - CHEST_W) / 2, JOB_CY = 22;     // chest's resting spot: low, under the reward
static const int JOB_COINS = 14;

// Word-wraps `text` to `maxW` px in the current font, at most `maxLines`
// lines (the last one ends in ".." if the text doesn't fit, and *cut says so).
// Returns the count.
static int wrapLines(SSD1306Wire &display, const String &text, int maxW, int maxLines, String *out, bool *cut) {
  int n = 0;
  String line;
  int i = 0, len = text.length();
  while (i < len && n < maxLines) {
    int sp = text.indexOf(' ', i);
    if (sp < 0) sp = len;
    String word = text.substring(i, sp);
    String trial = line.length() ? line + " " + word : word;
    if (display.getStringWidth(trial) <= maxW) {
      line = trial;
      i = sp + 1;
      continue;
    }
    if (!line.length()) {  // one word wider than the screen: cut it
      while (word.length() > 1 && display.getStringWidth(word) > maxW) word.remove(word.length() - 1);
      out[n++] = word;
      i += word.length();
      continue;
    }
    out[n++] = line;
    line = "";
  }
  bool more = i < len || (line.length() && n >= maxLines);
  if (!more && line.length()) out[n++] = line;
  *cut = more && n > 0;
  if (*cut) {  // more text than lines: end the last one with ".."
    String last = out[n - 1];
    while (last.length() && display.getStringWidth(last + "..") > maxW) last.remove(last.length() - 1);
    out[n - 1] = last + "..";
  }
  return n;
}

static void renderUpgradeNotice(SSD1306Wire &display);
static void renderReferralNotice(SSD1306Wire &display);
static void renderFeatherNotice(SSD1306Wire &display);
void renderNewJobNotification(SSD1306Wire &display) {
  if (newJobIsFeather) {
    renderFeatherNotice(display);
    return;
  }
  if (newJobIsUpgrade) {
    renderUpgradeNotice(display);
    return;
  }
  if (newJobIsReferral) {
    renderReferralNotice(display);
    return;
  }
  esp_task_wdt_reset();
  unsigned long now = millis();
  unsigned long t = now - newJobNotificationStart;

  // Blink LED
  digitalWrite(RGB_LED, t % 600 < 300 ? HIGH : LOW);

  // About 25 frames a second, only when the frame changes
  long step = (long)(t / 40);
  if (step == lastNewJobStepDrawn) return;
  lastNewJobStepDrawn = step;

  display.clear();
  display.setTextAlignment(TEXT_ALIGN_CENTER);
  int spin = (int)(t / 90);

  if (t < JOB_CHEST_AT) {
    // 1. The big ₿ coin from "sats earned" on the left (spins in, then a
    // shine sweeps across it), twinkles around, "New job!" beside it
    const unsigned char *coin = t < 800 ? CELEB_COIN_SPIN[(t * 2 * CELEB_COIN_SPIN_FRAMES / 800) % CELEB_COIN_SPIN_FRAMES]
                                        : CELEB_COIN_SHINE[((t - 800) % 700) * CELEB_COIN_SHINE_FRAMES / 700];
    display.drawXbm(3, 12, CELEB_COIN_SIZE, CELEB_COIN_SIZE, coin);
    if (t >= 500) {
      static const int8_t sparks[8][2] = {{50, 8}, {122, 6}, {47, 50}, {124, 46}, {60, 58}, {104, 57}, {8, 6}, {40, 4}};
      for (int k = 0; k < 8; k++) {
        if (((t / 140) + k) % 3 == 0) continue;
        int x = sparks[k][0], y = sparks[k][1];
        bool big = ((t / 280) + k) % 2;
        display.drawHorizontalLine(x - (big ? 2 : 1), y, big ? 5 : 3);
        display.drawVerticalLine(x, y - (big ? 2 : 1), big ? 5 : 3);
      }
    }
    display.setFont(ArialMT_Plain_16);
    int y = t < 200 ? 23 - (int)(200 - t) / 40 : 23;  // pops in a touch high
    display.drawString(86, y, "New job!");
  } else if (t < JOB_INFO_AT) {
    // 2. The chest: drops in, one small bounce, rattles twice, then opens
    unsigned long c = t - JOB_CHEST_AT;
    int cx = JOB_CX, cy = JOB_CY;
    if (c < 300) {
      long left = 300 - (long)c;
      cy = JOB_CY - (int)(left * left * (JOB_CY + CHEST_H) / (300L * 300L));
    } else if (c < 450) {
      long u = (long)c - 300;  // 0..150: up 3 px and back
      cy = JOB_CY - (int)(3 - (u - 75) * (u - 75) * 3 / 5625);
    } else if ((c >= 480 && c < 620) || (c >= 650 && c < 790)) {
      cx += ((c / 50) % 2) ? 1 : -1;
    }
    const unsigned char *chest = t < JOB_OPEN_AT ? chest_closed : t < JOB_OPEN_AT + 100 ? chest_ajar1 : t < JOB_OPENED_AT ? chest_ajar2 : chest_open;
    display.drawXbm(cx, cy, CHEST_W, CHEST_H, chest);

    // Rays of light to each side of the open lid
    if (t >= JOB_OPENED_AT) {
      int len = 4 + (int)((t - JOB_OPENED_AT) / 80) % 4;
      int y = JOB_CY + 12;
      display.drawLine(JOB_CX - 3, y, JOB_CX - 3 - len, y - len / 2);
      display.drawLine(JOB_CX - 3, y + 5, JOB_CX - 3 - len, y + 5);
      display.drawLine(JOB_CX + CHEST_W + 2, y, JOB_CX + CHEST_W + 2 + len, y - len / 2);
      display.drawLine(JOB_CX + CHEST_W + 2, y + 5, JOB_CX + CHEST_W + 2 + len, y + 5);

      // Coins pop out of the chest's mouth, arc over the sides and tumble down
      for (int i = 0; i < JOB_COINS; i++) {
        unsigned long t0 = JOB_OPENED_AT + (unsigned long)i * 80;
        if (t < t0) break;
        float dt = (t - t0) / 1000.0f;
        float side = (i % 2) ? 1.0f : -1.0f;
        float vx = side * (float)(28 + (i * 29) % 45);
        float vy = -(float)(55 + (i * 41) % 45);
        int x = 64 - 4 + (int)(side * (6 + (i % 3) * 4)) + (int)(vx * dt);
        int y2 = JOB_CY + 14 + (int)(vy * dt + 0.5f * 300.0f * dt * dt);
        if (y2 > 64 || x < -8 || x > 128) continue;
        display.drawXbm(x, y2, 8, 8, bitcoin_spin_frames[(spin + i) % 4]);
      }

      // The reward pops up above the chest, counting up
      long shown = newJobReward;
      if (t < JOB_OPENED_AT + 600) shown = (long)newJobReward * (long)(t - JOB_OPENED_AT) / 600;
      display.setFont(ArialMT_Plain_16);
      display.drawString(64, t < JOB_OPENED_AT + 150 ? 0 : 2, celebrationAmountText(display, shown).substring(1) + " sats");
    }
  } else {
    // 3. The job: title big (smaller and on more lines if it's long), then
    // the reward between two small spinning coins
    String title = newJobTitle.length() > 0 && newJobTitle != "null" ? newJobTitle : String("Open Ganamos to see it");
    String lines[4];
    display.setFont(ArialMT_Plain_16);
    bool cut = false;
    int n = wrapLines(display, title, 124, 2, lines, &cut);
    bool big = true;
    if (cut) {  // doesn't fit in two big lines: go smaller, on up to four
      display.setFont(ArialMT_Plain_10);
      n = wrapLines(display, title, 124, 4, lines, &cut);
      big = false;
    }
    int lineH = big ? 18 : 12;
    int top = max(0, (48 - n * lineH) / 2);  // centred above the reward line
    int slide = t < JOB_INFO_AT + 300 ? (int)(JOB_INFO_AT + 300 - t) / 15 : 0;  // eases up into place
    for (int k = 0; k < n; k++) display.drawString(64, top + k * lineH + slide, lines[k]);

    display.setFont(ArialMT_Plain_10);
    String reward = celebrationAmountText(display, newJobReward).substring(1) + " sats reward";
    int w = display.getStringWidth(reward);
    display.drawString(64, 52, reward);
    display.drawXbm(64 - w / 2 - 12, 54, 8, 8, bitcoin_spin_frames[spin % 4]);
    display.drawXbm(64 + w / 2 + 4, 54, 8, 8, bitcoin_spin_frames[(spin + 2) % 4]);
  }

  display.display();
}

void triggerRejection(String message) {
  showRejection = true;
  rejectionStart = millis();
  lastRejectionStepDrawn = -1;
  rejectionMessage = message;
  Serial.println("❌ FIX REJECTED! " + message);
  
  wakeForNotification();

  // Play the rejection sound
  playFixRejectedSound();
}

// Fix sent back: a job card gets a "NOT YET" stamp slammed onto it (it
// shakes as it lands), with "Almost!", the job and a nudge to try again.
void renderRejection(SSD1306Wire &display) {
  unsigned long elapsed = millis() - rejectionStart;
  if (elapsed > REJECTION_DURATION) {
    showRejection = false;
    return;
  }
  long step = (long)(elapsed / 40);
  if (step == lastRejectionStepDrawn) return;
  lastRejectionStepDrawn = step;
  unsigned long t = elapsed;

  display.clear();
  // The job card
  const int cx = 2, cy = 10;
  display.drawRect(cx, cy, 48, 40);
  for (int k = 0; k < 4; k++) display.drawHorizontalLine(cx + 6, cy + 8 + k * 8, k == 0 ? 24 : 32);
  // The stamp comes down big and lands
  if (t > 500) {
    float sc = t < 700 ? 1.8f - (t - 500) / 200.0f * 0.8f : 1.0f;
    int w = (int)(48 * sc), h = (int)(16 * sc);
    int shake = (t > 700 && t < 850) ? (int)(2 * sinf(t / 15.0f)) : 0;
    int sx = 26 - w / 2 + shake, sy = 30 - h / 2;
    display.setColor(BLACK);
    display.fillRect(sx - 1, sy - 1, w + 2, h + 2);
    display.setColor(WHITE);
    display.drawRect(sx, sy, w, h);
    display.drawRect(sx + 1, sy + 1, w - 2, h - 2);
    if (sc < 1.05f) {
      display.setFont(ArialMT_Plain_10);
      display.setTextAlignment(TEXT_ALIGN_CENTER);
      display.drawString(26, sy + 2, "NOT YET");
    }
    if (t > 700 && t < 1000) { uiSpark(display, 4, 22, 2); uiSpark(display, 50, 40, 2); }
  }
  display.setTextAlignment(TEXT_ALIGN_LEFT);
  display.setFont(ArialMT_Plain_16);
  display.drawString(54, 0, "Almost!");
  display.setFont(ArialMT_Plain_10);
  String title = ganamosConfig.rejectionPostTitle.length() ? ganamosConfig.rejectionPostTitle : String("Your fix");
  title.trim();
  if (display.getStringWidth(title) > 128 - 54) {
    while (title.length() > 1 && display.getStringWidth(title + "..") > 128 - 54) title.remove(title.length() - 1);
    title += "..";
  }
  display.drawString(54, 20, title);
  if (t > 1100) {
    display.drawString(54, 34, "Give it");
    display.drawString(54, 46, "another go!");
  }
  display.display();
}

void turnOffLED() {
  digitalWrite(RGB_LED, LOW);
}

void renderScreensaver(SSD1306Wire &display, int satoshis) {
  static unsigned long lastScreensaverFrame = 0;
  static int screensaverFrame = 0;
  unsigned long now = millis();
  
  // Update screensaver animation frame every 500ms
  if (now - lastScreensaverFrame > 500) {
    screensaverFrame++;
    lastScreensaverFrame = now;
  }
  
  // Note: During animated screensaver, display stays at normal brightness
  // Display OFF happens later (after 1 more minute) for power saving

  // The frame only advances every 500 ms; don't resend an identical frame.
  // (Re-entering the screensaver after a pause always advances the frame.)
  static int lastDrawnScreensaverFrame = -1;
  if (screensaverFrame == lastDrawnScreensaverFrame) return;
  lastDrawnScreensaverFrame = screensaverFrame;
  
  display.clear();
  display.setTextAlignment(TEXT_ALIGN_CENTER);
  
  // Draw pet sprite centered and moved up, using the pet's real dimensions
  PetKind kind = currentPetKind();
  const PetSpriteAnim& anim = getPetSpriteAnim(kind, ANIM_DEFAULT);
  int spriteFrame = (screensaverFrame / 2) % 3;
  display.drawXbm(34, 6, anim.width, anim.height, getPetSprite(kind, ANIM_DEFAULT, spriteFrame));
  
  // Draw floating bitcoin coins at different positions
  int coinFrame = screensaverFrame % 4;
  
  // Coin 1 - top left, floating up and down
  int y1 = 10 + (screensaverFrame % 20) - 10;
  display.drawXbm(10, y1, 8, 8, bitcoin_spin_frames[coinFrame]);
  
  // Coin 2 - top right, different phase
  int y2 = 15 + ((screensaverFrame + 10) % 20) - 10;
  display.drawXbm(110, y2, 8, 8, bitcoin_spin_frames[(coinFrame + 1) % 4]);
  
  // Coin 3 - bottom left
  int y3 = 45 + ((screensaverFrame + 5) % 20) - 10;
  display.drawXbm(15, y3, 8, 8, bitcoin_spin_frames[(coinFrame + 2) % 4]);
  
  // Coin 4 - bottom right
  int y4 = 50 + ((screensaverFrame + 15) % 20) - 10;
  display.drawXbm(105, y4, 8, 8, bitcoin_spin_frames[(coinFrame + 3) % 4]);
  
  display.display();
}

// "+3,000" (commas; a "k"/"M" short form if it would be too wide)
// The morning summary: (1) the sun comes up over the hills as the stars fade,
// "Good morning!"; (2) the chest opens, coins fly, "3 new jobs" and the sats
// they're worth count up; (3) where to find them.
void renderMorningSummary(SSD1306Wire &display) {
  esp_task_wdt_reset();
  unsigned long t = millis() - morningStart;
  digitalWrite(RGB_LED, t % 800 < 400 ? HIGH : LOW);
  long step = (long)(t / 40);
  if (step == lastMorningStepDrawn) return;
  lastMorningStepDrawn = step;

  display.clear();
  display.setTextAlignment(TEXT_ALIGN_CENTER);
  int spin = (int)(t / 90);
  const unsigned long PART2 = 2600, PART3 = 6400;

  if (t < PART2) {
    // Stars twinkle, then fade as the sun rises
    static const int8_t stars[6][2] = {{10, 20}, {28, 30}, {100, 22}, {118, 32}, {20, 40}, {108, 41}};
    for (int k = 0; k < 6; k++) {
      if (t > 500 + (unsigned long)k * 120) continue;
      if (((t / 120) + k) % 3 == 0) continue;
      int x = stars[k][0], y = stars[k][1];
      display.drawHorizontalLine(x - 1, y, 3);
      display.drawVerticalLine(x, y - 1, 3);
    }
    // The sun, rising behind the hills, its rays turning
    float u = t < 1500 ? t / 1500.0f : 1.0f;
    u = 1 - (1 - u) * (1 - u);
    int sy = 66 - (int)(28 * u);
    display.fillCircle(64, sy, 9);
    if (t > 900) {
      float a0 = t / 900.0f;
      int len = 4 + (int)((t / 120) % 3);
      for (int r = 0; r < 8; r++) {
        float a = a0 + r * 0.785f;
        int x1 = 64 + (int)(13 * cosf(a)), y1 = sy + (int)(13 * sinf(a));
        int x2 = 64 + (int)((13 + len) * cosf(a)), y2 = sy + (int)((13 + len) * sinf(a));
        display.drawLine(x1, y1, x2, y2);
      }
    }
    // Hills in front of it (black fill hides the sun's lower half)
    display.setColor(BLACK);
    display.fillRect(0, 50, 128, 14);
    display.setColor(WHITE);
    for (int x = 0; x < 128; x++) {
      int y = 50 - (int)(3 * sinf(x / 14.0f));
      display.setPixel(x, y);
      display.setColor(BLACK);
      display.drawVerticalLine(x, y + 1, 64 - y);
      display.setColor(WHITE);
    }
    if (t >= 500) {
      display.setFont(ArialMT_Plain_16);
      display.drawString(64, t < 700 ? 0 : 1, "Good morning!");   // y >= 0: a negative y drops the top of the letters
    }
  } else if (t < PART3) {
    unsigned long c = t - PART2;
    // The chest drops in on the left and opens
    int cy = 18;
    if (c < 300) { long left = 300 - (long)c; cy = 18 - (int)(left * left * (18 + CHEST_H) / (300L * 300L)); }
    const unsigned char *chest = c < 600 ? chest_closed : c < 700 ? chest_ajar1 : c < 800 ? chest_ajar2 : chest_open;
    int cx = 6;
    display.drawXbm(cx, cy, CHEST_W, CHEST_H, chest);
    if (c >= 800) {
      for (int i = 0; i < 14; i++) {
        unsigned long t0 = 800 + (unsigned long)i * 80;
        if (c < t0) break;
        float dt = (c - t0) / 1000.0f;
        float vx = (float)(i % 3 == 0 ? -(8 + (i * 7) % 14) : 20 + (i * 23) % 50);
        float vy = -(float)(80 + (i * 37) % 45);
        int x = cx + CHEST_W / 2 - 4 + (int)(vx * dt);
        int y = cy + 10 + (int)(vy * dt + 0.5f * 300.0f * dt * dt);
        if (y > 64 || x > 128) continue;
        display.drawXbm(x, y, 8, 8, bitcoin_spin_frames[(spin + i) % 4]);
      }
    }
    // The count pops in, then the sats count up underneath
    int colX = cx + CHEST_W + (128 - cx - CHEST_W) / 2;
    display.setFont(ArialMT_Plain_10);
    display.drawString(colX, 0, "While you slept");
    if (c >= 500) {
      display.setFont(ArialMT_Plain_24);
      display.drawString(colX, c < 650 ? 10 : 12, String(morningCount));
      display.setFont(ArialMT_Plain_10);
      display.drawString(colX, 37, morningCount == 1 ? "new job" : "new jobs");
    }
    if (c >= 900) {
      long shown = c < 1700 ? morningSats * (long)(c - 900) / 800 : morningSats;
      display.setFont(ArialMT_Plain_10);
      display.drawString(colX, 51, celebrationAmountText(display, shown).substring(1) + " sats");
    }
  } else {
    unsigned long c = t - PART3;
    // Where to find them, with a little sun still shining in the corner
    display.fillCircle(118, 8, 4);
    for (int r = 0; r < 8; r++) {
      float a = (t / 900.0f) + r * 0.785f;
      display.drawLine(118 + (int)(6 * cosf(a)), 8 + (int)(6 * sinf(a)), 118 + (int)(8 * cosf(a)), 8 + (int)(8 * sinf(a)));
    }
    display.setFont(ArialMT_Plain_16);
    display.drawString(64, c < 150 ? 12 : 14, morningCount == 1 ? "1 job waiting" : String(morningCount) + " jobs waiting");
    display.setFont(ArialMT_Plain_10);
    display.drawString(64, 38, "See them in Jobs");
    display.drawString(64, 50, celebrationAmountText(display, morningSats).substring(1) + " sats to earn");
  }
  display.display();
}

static String celebrationAmountText(SSD1306Wire &display, long sats) {
  String digits = String(sats);
  String withCommas;
  int n = digits.length();
  for (int k = 0; k < n; k++) {
    withCommas += digits[k];
    if ((n - k - 1) % 3 == 0 && k < n - 1) withCommas += ',';
  }
  String full = "+" + withCommas;
  if (display.getStringWidth(full) <= 84) return full;
  if (sats >= 1000000) return "+" + String(sats / 1000000.0, 1) + "M";
  return "+" + String(sats / 1000) + "k";
}

// "You got sats": a big ₿ coin spins in and a shine sweeps across it while the
// amount counts up beside it, with twinkles all over the screen; then the
// reason comes in on the bottom line (the twinkles go), scrolling sideways when
// it is too long to fit so it can be read in full. Light and tune unchanged
// (the tune starts in triggerCelebration).

void renderCelebration(SSD1306Wire &display) {
  esp_task_wdt_reset(); // Feed watchdog during celebration animation
  unsigned long now = millis();
  unsigned long t = now - celebrationStart;

  // Blink LED with nice rhythm - on/off every 250ms
  if (t % 500 < 250) {
    digitalWrite(RGB_LED, HIGH);
  } else {
    digitalWrite(RGB_LED, LOW);
  }

  // Redraw about 25 times a second (smooth spin and scroll), only when the frame changes
  celebrationFrame = (int)(t / 40);
  long step = celebrationFrame;
  if (step == lastCelebrationStepDrawn) return;
  lastCelebrationStepDrawn = step;

  bool isFixReward = (ganamosConfig.lastMessageType == "fix");
  bool isTransfer = (ganamosConfig.lastMessageType == "transfer");

  // The reason line, and how long the celebration lasts so it can be read
  String reason;
  if (celebrationFromCredit) {
    reason = celebrationMessage.length() ? celebrationMessage : ganamosConfig.petName + " is happy!";
  } else if (isFixReward && ganamosConfig.lastPostTitle.length() > 0) {
    reason = "fix: " + ganamosConfig.lastPostTitle;
  } else if (isTransfer && ganamosConfig.lastSenderName.length() > 0) {
    reason = "sent from " + ganamosConfig.lastSenderName;
  } else if (celebrationMessage.length() > 0 && celebrationMessage != "null") {
    reason = celebrationMessage;
  } else {
    reason = ganamosConfig.petName + " is happy!";
  }
  display.setFont(ArialMT_Plain_10);
  int reasonW = display.getStringWidth(reason);
  bool scrolls = reasonW > 124;
  if (scrolls) {
    unsigned long travel = (unsigned long)(128 - (124 - reasonW)) * 1000UL / CELEB_SCROLL_PX_PER_S;
    celebrationDuration = max(CELEBRATION_DURATION, min(20000UL, CELEB_REASON_AT + travel + CELEB_SCROLL_HOLD));
  }

  display.clear();

  // Coin: 0-1 s spins in (two turns); 1-2.4 s a shine sweeps across twice; then still
  const int CX = 3, CY = 1;
  const unsigned char *coin;
  if (t < 1000) {
    coin = CELEB_COIN_SPIN[(t * 2 * CELEB_COIN_SPIN_FRAMES / 1000) % CELEB_COIN_SPIN_FRAMES];
  } else if (t < CELEB_REASON_AT) {
    coin = CELEB_COIN_SHINE[((t - 1000) % 700) * CELEB_COIN_SHINE_FRAMES / 700];
  } else {
    coin = CELEB_COIN_SPIN[0];
  }
  display.drawXbm(CX, CY, CELEB_COIN_SIZE, CELEB_COIN_SIZE, coin);

  // Twinkles all over the screen (the bottom line too) until the reason comes in
  if (t >= 900 && t < CELEB_REASON_AT) {
    static const int8_t sparks[10][2] = {{47, 5}, {124, 4}, {50, 30}, {122, 34}, {8, 50},
                                         {34, 57}, {62, 52}, {90, 58}, {116, 50}, {46, 44}};
    for (int k = 0; k < 10; k++) {
      if (((t / 140) + k) % 3 == 0) continue;
      int x = sparks[k][0], y = sparks[k][1];
      bool big = ((t / 280) + k) % 2;
      display.drawHorizontalLine(x - (big ? 2 : 1), y, big ? 5 : 3);
      display.drawVerticalLine(x, y - (big ? 2 : 1), big ? 5 : 3);
    }
  }

  // Amount: counts up from 0.6 s to 1.8 s, to the right of the coin
  long shown = satsEarned;
  if (t < 600) shown = 0;
  else if (t < 1800) shown = (long)satsEarned * (long)(t - 600) / 1200;
  display.setTextAlignment(TEXT_ALIGN_CENTER);
  display.setFont(ArialMT_Plain_16);
  display.drawString(87, 5, celebrationAmountText(display, shown));
  display.setFont(ArialMT_Plain_10);
  display.drawString(87, 24, isTransfer ? "sats received" : "sats earned");

  // The reason, on the bottom line: slides in, or scrolls through when it's long
  if (t >= CELEB_REASON_AT) {
    unsigned long rt = t - CELEB_REASON_AT;
    if (!scrolls) {
      int slide = rt < 400 ? (int)(40 * (400 - rt) / 400) : 0;
      display.drawString(64 + slide, 51, reason);
    } else {
      long x = 128 - (long)(rt * CELEB_SCROLL_PX_PER_S / 1000);
      long endX = 124 - reasonW;  // where the end of the text is on screen
      if (x < endX) x = endX;
      display.setTextAlignment(TEXT_ALIGN_LEFT);
      display.drawString((int)x, 51, reason);
    }
  }

  display.display();
}

// Paired: "<name> Connected!" over the pet, who hops for joy (three hops,
// then a little wiggle through its idle gestures) with sparkles twinkling on
// both sides. The light blinks along and a bright rising tune plays (always:
// someone is right there setting the pet up, so not held for quiet hours).
static const ToneNote PET_CONNECTED_TUNE[] = {
  {784, 90}, {0, 20}, {988, 90}, {0, 20}, {1175, 90}, {0, 20}, {1568, 160}, {0, 50},
  {1319, 90}, {0, 20}, {1568, 320}
};
static const unsigned long PET_CONNECTED_MS = 4500;

void showPetConnected(SSD1306Wire &display, const String &petName) {
  PetKind kind = currentPetKind();
  const PetSpriteAnim &anim = getPetSpriteAnim(kind, ANIM_DEFAULT);
  int frames = getPetAnimFrameCount(kind, ANIM_DEFAULT);

  // The title: big if it fits, else small, else the name cut short
  String name = petName.length() ? petName : String("Pet");
  const char *tail = " Connected!";
  const uint8_t *font = ArialMT_Plain_16;
  display.setFont(font);
  if (display.getStringWidth(name + tail) > 126) {
    font = ArialMT_Plain_10;
    display.setFont(font);
    if (display.getStringWidth(name + tail) > 126) {
      while (name.length() > 1 && display.getStringWidth(name + ".." + tail) > 126) name.remove(name.length() - 1);
      name += "..";
    }
  }
  String title = name + tail;
  bool big = font == ArialMT_Plain_16;

  // Pet: centred, just under the title (its feet may touch the bottom edge)
  const int px = (128 - anim.width) / 2;
  const int restY = big ? 16 : 13;

  // Sparkles in the side margins, left and right of the pet
  static const int8_t sparks[10][2] = {{8, 24}, {22, 36}, {6, 48}, {26, 56}, {18, 18},
                                       {120, 24}, {106, 36}, {122, 48}, {102, 56}, {110, 18}};

  soundPlay(PET_CONNECTED_TUNE, (uint8_t)(sizeof(PET_CONNECTED_TUNE) / sizeof(PET_CONNECTED_TUNE[0])), false);
  unsigned long start = millis();
  long lastStep = -1;
  for (;;) {
    unsigned long t = millis() - start;
    if (t >= PET_CONNECTED_MS) break;
    esp_task_wdt_reset();
    soundUpdate();
    digitalWrite(RGB_LED, (t % 400) < 200 ? HIGH : LOW);

    long step = (long)(t / 40);  // ~25 frames a second
    if (step != lastStep) {
      lastStep = step;
      display.clear();

      // Three hops of 450 ms each in the first 1.6 s (a little squash-free
      // arc, 6 px high), then the idle gestures play while it bobs
      int y = restY, frame = 0;
      if (t >= 200 && t < 1550) {
        unsigned long h = (t - 200) % 450;
        float u = h / 450.0f;               // 0..1 through one hop
        y = restY - (int)(20.0f * u * (1.0f - u) + 0.5f);  // peak 5 px
      } else if (t >= 1550) {
        unsigned long g = t - 1550;
        frame = frames > 1 ? 1 + (int)((g / 220) % (unsigned long)(frames - 1)) : 0;
        y = restY - ((g % 900) < 450 ? 1 : 0);
      }
      display.drawXbm(px, y, anim.width, anim.height, getPetSprite(kind, ANIM_DEFAULT, frame));

      // Sparkles: pop in after the first hop, twinkling big and small
      if (t >= 300) {
        for (int k = 0; k < 10; k++) {
          if (((t / 160) + k) % 3 == 0) continue;
          int x = sparks[k][0], sy = sparks[k][1];
          bool large = ((t / 320) + k) % 2;
          display.drawHorizontalLine(x - (large ? 2 : 1), sy, large ? 5 : 3);
          display.drawVerticalLine(x, sy - (large ? 2 : 1), large ? 5 : 3);
          if (large) {  // a little glint on the diagonals
            display.setPixel(x - 2, sy - 2);
            display.setPixel(x + 2, sy - 2);
            display.setPixel(x - 2, sy + 2);
            display.setPixel(x + 2, sy + 2);
          }
        }
      }

      // Title on top, over a cleared band so the hop never runs into it
      display.setColor(BLACK);
      display.fillRect(0, 0, 128, big ? 16 : 12);
      display.setColor(WHITE);
      display.setFont(font);
      display.setTextAlignment(TEXT_ALIGN_CENTER);
      display.drawString(64, 0, title);
      display.display();
    }
    delay(10);
  }
  digitalWrite(RGB_LED, LOW);
  soundFinish();
}

// ===== "New me!", after an over-the-air update =====
// The update restarts the pet quietly (no splash, the screen stays off); this
// plays afterwards in the new-job slot, with the same rules as a new job: one
// thing at a time, never over a game, a menu or another alert, it wakes a
// sleeping screen only outside quiet hours (at night it waits until someone
// wakes the pet), and a press skips it. About 8 s:
//   0-0.4 s   the kid's pet, sad, on the left
//   0.4-1.5 s a big magic wand sweeps left to right over the whole pet, its
//             star leaving a trail of sparkles; as the stick crosses the
//             pet's middle the pet pops happy (with what it wears) and the
//             happy tune plays
//   1.5 s     "New me!" on the right, twinkles around the pet
//   1.9 s     "Now running" and the version under it, held until 8 s
static const unsigned long UPGRADE_NOTICE_MS = 8000;   // the finished card stays ~6 s
static const unsigned long WAND_FROM = 400, WAND_MS = 1100;
static const float WAND_COS = 0.342f, WAND_SIN = 0.940f;   // the stick leans 70 degrees
static const int WAND_LEN = 58;
static String upgradeVersion;
static unsigned long upgradeFlipAt = 0;   // when the pet turns happy (0: not worked out yet)
static bool upgradeChimed = false;

// The star at the wand's tip, u = 0..1 through the sweep: across the screen
// a fifth of the way down, with a slight arc
static void wandTip(float u, float &x, float &y) {
  x = -6 + 96 * u;
  y = 23 - 2 * sinf(u * PI);
}

// Where the stick (which starts just under the star and runs down-left) is at height y
static float wandStickXAt(float u, float y) {
  float tx, ty;
  wandTip(u, tx, ty);
  float sx = tx - 7 * WAND_COS, sy = ty + 7 * WAND_SIN;
  return sx - (y - sy) * WAND_COS / WAND_SIN;
}

// When the stick crosses the pet's middle
static unsigned long wandCrossesAt(int cx, int cy) {
  for (unsigned long t = 0; t <= WAND_MS; t += 10)
    if (wandStickXAt(t / (float)WAND_MS, cy) >= cx) return WAND_FROM + t;
  return WAND_FROM + WAND_MS;
}

// The wand, with a dark outline cleared around it so it shows over the lit pet
static void drawWand(SSD1306Wire &d, float tx, float ty, unsigned long t) {
  int x = (int)lroundf(tx), y = (int)lroundf(ty);
  int sx = (int)lroundf(tx - 7 * WAND_COS), sy = (int)lroundf(ty + 7 * WAND_SIN);
  int ex = (int)lroundf(tx - (7 + WAND_LEN) * WAND_COS), ey = (int)lroundf(ty + (7 + WAND_LEN) * WAND_SIN);
  d.setColor(BLACK);
  for (int w = -3; w <= 3; w++) d.drawLine(sx + w, sy, ex + w, ey);
  d.fillCircle(x, y, 7);
  d.fillRect(x - 11, y - 2, 23, 5);
  d.fillRect(x - 2, y - 11, 5, 23);
  d.setColor(WHITE);
  for (int w = -2; w <= 2; w++) d.drawLine(sx + w, sy, ex + w, ey);
  // Five dark notches along the stick
  d.setColor(BLACK);
  for (int k = 0; k < 5; k++) {
    float along = 14 + k * 9;
    d.fillRect((int)lroundf(sx - along * WAND_COS) - 1, (int)lroundf(sy + along * WAND_SIN) - 1, 3, 2);
  }
  d.setColor(WHITE);
  // The star: four arms 3 px thick, little rays on the diagonals, a round
  // middle; it pulses a pixel
  int r = 9 + (int)((t / 120) % 2);
  d.fillRect(x - r, y - 1, 2 * r + 1, 3);
  d.fillRect(x - 1, y - r, 3, 2 * r + 1);
  for (int k = 1; k <= 5; k++) {
    d.setPixel(x + k, y + k);
    d.setPixel(x - k, y - k);
    d.setPixel(x + k, y - k);
    d.setPixel(x - k, y + k);
  }
  d.fillCircle(x, y, 3);
}

extern void drawTwinkle(SSD1306Wire &d, int x, int y, int size);   // the .ino's boot twinkle

static void renderUpgradeNotice(SSD1306Wire &display) {
  esp_task_wdt_reset();
  unsigned long t = millis() - newJobNotificationStart;
  digitalWrite(RGB_LED, t % 600 < 300 ? HIGH : LOW);

  // About 25 frames a second, only when the frame changes
  long step = (long)(t / 40);
  if (step == lastNewJobStepDrawn) return;
  lastNewJobStepDrawn = step;
  display.clear();

  // The pet: sad until the wand reaches it, then a little pop and happy, its
  // idle gestures (a wink, a sparkle) once, then its usual look
  bool happy = upgradeFlipAt && t >= upgradeFlipAt;
  int state = ANIM_SAD, frame = petStateFrameCount(ANIM_SAD) - 1, lift = 0;
  if (happy) {
    unsigned long g = t - upgradeFlipAt;
    state = ANIM_DEFAULT;
    frame = 0;
    if (g < 220) lift = (int)lroundf(3 * sinf(g / 220.0f * PI));
    int frames = petStateFrameCount(ANIM_DEFAULT);
    if (g >= 220 && frames > 1) {
      int k = 1 + (int)((g - 220) / 220);
      if (k < frames) frame = k;
    }
    if (!upgradeChimed) {
      upgradeChimed = true;
      soundPlay(PET_CONNECTED_TUNE, (uint8_t)(sizeof(PET_CONNECTED_TUNE) / sizeof(PET_CONNECTED_TUNE[0])));  // muted in quiet hours
    }
  }
  int cx, cy;
  drawPetInBox(display, -2, state, frame, ganamosConfig.wearing, lift, cx, cy);
  if (!upgradeFlipAt) upgradeFlipAt = wandCrossesAt(cx, cy);

  // The wand, with the sparkles its star leaves falling along where the stick passed
  if (t >= WAND_FROM && t < WAND_FROM + WAND_MS + 7 * 50) {
    for (int k = 1; k <= 7; k++) {
      long tk = (long)t - (long)WAND_FROM - k * 50;
      if (tk <= 0 || tk >= (long)WAND_MS || (k + t / 90) % 2 == 0) continue;
      float ax, ay;
      wandTip(tk / (float)WAND_MS, ax, ay);
      drawTwinkle(display, (int)lroundf(ax) - k % 3, (int)lroundf(ay) + 6 + k * 4, k < 3 ? 3 : 2);
    }
    if (t < WAND_FROM + WAND_MS) {
      float tx, ty;
      wandTip((t - WAND_FROM) / (float)WAND_MS, tx, ty);
      drawWand(display, tx, ty, t);
    }
  }

  // Twinkles around the pet once it's happy
  if (happy) {
    static const int8_t SPOTS[6][2] = {{5, 6}, {22, 3}, {40, 5}, {55, 9}, {2, 28}, {56, 31}};
    for (int i = 0; i < 6; i++) {
      int ph = (int)((t / 160 + i * 2) % 6);
      if (ph < 4) drawTwinkle(display, SPOTS[i][0], SPOTS[i][1], (ph < 2 ? ph + 1 : 4 - ph) + 1);
    }
  }

  // The words on the right (each fits: "New me!" is 63 px wide, "Now
  // running" 58, centred on x 94, so x 62 to 126, clear of the pet)
  display.setTextAlignment(TEXT_ALIGN_CENTER);
  if (t >= 1500) {
    display.setFont(ArialMT_Plain_16);
    display.drawString(94, t < 1700 ? 4 - (int)(1700 - t) / 70 : 4, "New me!");   // pops in a touch high
  }
  if (t >= 1900) {
    display.setFont(ArialMT_Plain_10);
    display.drawString(94, 28, "Now running");
    display.drawString(94, 40, "v" + upgradeVersion);
  }
  display.display();
}

bool upgradeNoticeOnScreen() {
  return showNewJobNotification && (newJobIsUpgrade || newJobIsReferral || newJobIsFeather);   // all animate at ~25 fps
}

static bool upgradeWaiting = false;   // "New me!" still to show (the new-game alert waits for it)

void serviceUpgradeNotice(bool screenBusy) {
  static bool checked = false, pending = false;
  if (!checked) {
    checked = true;
    pending = otaUpgradeNotice(upgradeVersion);
  }
  upgradeWaiting = pending;
  if (!pending) return;
  extern bool isPaired;
  extern int onboardingStep;
  extern bool inMenuMode;
  extern bool isQuietHours();
  extern bool isDisplayOff;
  extern bool isScreensaverActive;
  UpgradeNoticeGate g;
  g.paired = isPaired;
  g.setupOrIntro = onboardingStep > 0;
  g.inMenu = inMenuMode;
  g.otherAlert = showCelebration || showNewJobNotification || showMorningSummary || showRejection ||
                 jobQueueCount > 0 || morningPending || creditQueueCount > 0;
  g.screenBusy = screenBusy;
  g.gapOver = (long)(millis() - jobQueueNextAt) >= 0;
  g.screenAsleep = isDisplayOff || isScreensaverActive;
  g.quietHours = isQuietHours();
  g.clockSet = time(nullptr) >= 1600000000;
  if (!upgradeNoticeMayShow(g)) return;

  pending = false;
  upgradeWaiting = false;
  otaUpgradeNoticeShown();   // once only, even if a press skips it
  showNewJobNotification = true;
  newJobIsUpgrade = true;
  newJobIsReferral = false;
  newJobIsFeather = false;
  newJobNotificationStart = millis();
  lastNewJobStepDrawn = -1;
  newJobDuration = UPGRADE_NOTICE_MS;
  upgradeFlipAt = 0;
  upgradeChimed = false;
  Serial.println("✨ New me! Now running v" + upgradeVersion);
  wakeForNotification();
}

// "New game!" (released_games.h) may play now: never over setup, a menu, a
// game or another alert (one waiting included), never waking the screen
// (it waits until someone wakes the pet), not in quiet hours, and one per wake.
bool newGameAlertAllowed(bool screenBusy) {
  ReferralNotice waitingReferral;
  FeatherNotice waitingFeather;
  extern bool isPaired;
  extern int onboardingStep;
  extern bool inMenuMode;
  extern bool isQuietHours();
  extern bool isDisplayOff;
  extern bool isScreensaverActive;
  NewGameAlertGate g;
  g.paired = isPaired;
  g.setupOrIntro = onboardingStep > 0;
  g.inMenu = inMenuMode;
  g.otherAlert = showCelebration || showNewJobNotification || showMorningSummary || showRejection ||
                 jobQueueCount > 0 || morningPending || creditQueueCount > 0 || upgradeWaiting ||
                 shopAlertPending() || referralAlertWaiting(waitingReferral) || featherAlertWaiting(waitingFeather) ||
                 rankDropAlertDue();
  g.screenBusy = screenBusy;
  g.gapOver = (long)(millis() - jobQueueNextAt) >= 0;
  g.screenAsleep = isDisplayOff || isScreensaverActive;
  g.quietHours = isQuietHours();
  g.clockSet = time(nullptr) >= 1600000000;
  g.sleptSinceLast = newGameSleptSinceLast(g.screenAsleep);
  return newGameAlertMayShow(g);
}

// ---- "Friend joined!" (0.1.28) ----
// A friend the kid invited got a pet, and the reward (sats, the same number
// of coins) arrived (config "referral", config.cpp). It plays in the new-job
// slot by the same rules as "New me!" (one alert at a time, never over a
// menu, a game or setup, waking the screen only outside quiet hours; a press
// skips it), after "New me!" and before "New in the Shop!" and "New game!".
//   0 s      the pet, happy, wearing its Ambassador rosette with the old
//            number; a cheerful tune and the light blinking; twinkles
//   0.3 s    "Friend" / "joined!" pops in on the right
//   1.2 s    the rosette's number ticks up, the pet wiggles, a burst of twinkles
//   1.6 s    "+10,000 sats" under the words, held until 8 s
// Once it starts it counts as seen (a press may skip it): the next config
// requests send X-Referral-Seen until the server stops sending the notice.
static const unsigned long REFERRAL_NOTICE_MS = 8000;
static const unsigned long REF_WORDS_AT = 300, REF_TICK_AT = 1200, REF_AMOUNT_AT = 1600;
static const ToneNote REFERRAL_TUNE[] = {{784, 90}, {988, 90}, {1175, 90}, {1568, 160}, {0, 60}, {1175, 90}, {1568, 90}, {2093, 260}};
static const ToneNote REFERRAL_TICK[] = {{2093, 50}, {2637, 110}};
static ReferralNotice shownReferral;
static bool referralTicked = false;

static void renderReferralNotice(SSD1306Wire &display) {
  esp_task_wdt_reset();
  unsigned long t = millis() - newJobNotificationStart;
  digitalWrite(RGB_LED, t % 600 < 300 ? HIGH : LOW);
  long step = (long)(t / 40);   // about 25 frames a second
  if (step == lastNewJobStepDrawn) return;
  lastNewJobStepDrawn = step;
  display.clear();

  bool ticked = t >= REF_TICK_AT;
  if (ticked && !referralTicked) {
    referralTicked = true;
    soundPlay(REFERRAL_TICK, sizeof(REFERRAL_TICK) / sizeof(REFERRAL_TICK[0]));   // muted in quiet hours
  }
  int count = ticked ? referralCountAfter(ganamosConfig.referralCount, shownReferral.fresh)
                     : referralCountBefore(ganamosConfig.referralCount, shownReferral.fresh);
  // A happy wiggle when the number ticks up (side to side: the rosette
  // already lifts most pets to the top of the screen), then its idle
  // gestures once
  int wiggle = 0, frame = 0;
  if (ticked && t < REF_TICK_AT + 600) {
    float u = (t - REF_TICK_AT) / 600.0f;
    wiggle = (int)lroundf(3 * (1 - u) * sinf(u * 4 * PI));
  }
  int frames = petStateFrameCount(ANIM_DEFAULT);
  if (ticked && t >= REF_TICK_AT + 600 && frames > 1) {
    int k = 1 + (int)((t - REF_TICK_AT - 600) / 220);
    if (k < frames) frame = k;
  }
  int cx, cy;
  drawPetInBox(display, -2 + wiggle, ANIM_DEFAULT, frame, SHOP_AMBASSADOR_ID, 0, cx, cy, count);

  // Twinkles around the pet; a bigger burst as the number ticks up
  static const int8_t SPOTS[6][2] = {{5, 6}, {22, 3}, {40, 5}, {55, 9}, {2, 28}, {58, 31}};
  bool burst = ticked && t < REF_TICK_AT + 700;
  for (int i = 0; i < 6; i++) {
    int ph = (int)((t / 160 + i * 2) % 6);
    if (burst) drawTwinkle(display, SPOTS[i][0], SPOTS[i][1], 3 + (int)((t / 120 + i) % 2));
    else if (ph < 4) drawTwinkle(display, SPOTS[i][0], SPOTS[i][1], (ph < 2 ? ph + 1 : 4 - ph) + 1);
  }

  // The words on the right, centred on x 95 (62 to 127, clear of the pet)
  display.setTextAlignment(TEXT_ALIGN_CENTER);
  if (t >= REF_WORDS_AT) {
    char who[16];
    referralWho(shownReferral.fresh, who);
    int pop = t < REF_WORDS_AT + 200 ? (int)(REF_WORDS_AT + 200 - t) / 70 : 0;   // pops in a touch high
    display.setFont(ArialMT_Plain_16);
    if (display.getStringWidth(who) > 64) display.setFont(ArialMT_Plain_10);
    display.drawString(95, 2 - pop, who);
    display.setFont(ArialMT_Plain_16);
    display.drawString(95, 19 - pop, REFERRAL_JOINED);
  }
  if (t >= REF_AMOUNT_AT && shownReferral.amount > 0) {
    display.setFont(ArialMT_Plain_10);
    String amount = "+" + uiCommas(shownReferral.amount) + " sats";
    if (display.getStringWidth(amount) > 64) amount = "+" + formatSatsShort((int)min(shownReferral.amount, 2000000000L)) + " sats";
    display.drawString(95, 42, amount);
  }
  display.display();
}

void serviceReferralNotice(bool screenBusy) {
  ReferralNotice n;
  if (!referralAlertWaiting(n)) return;
  extern bool isPaired;
  extern int onboardingStep;
  extern bool inMenuMode;
  extern bool isQuietHours();
  extern bool isDisplayOff;
  extern bool isScreensaverActive;
  UpgradeNoticeGate g;   // the same rules as "New me!" (ota_notice_logic.h)
  g.paired = isPaired;
  g.setupOrIntro = onboardingStep > 0;
  g.inMenu = inMenuMode;
  g.otherAlert = showCelebration || showNewJobNotification || showMorningSummary || showRejection ||
                 jobQueueCount > 0 || morningPending || creditQueueCount > 0 || upgradeWaiting;
  g.screenBusy = screenBusy;
  g.gapOver = (long)(millis() - jobQueueNextAt) >= 0;
  g.screenAsleep = isDisplayOff || isScreensaverActive;
  g.quietHours = isQuietHours();
  g.clockSet = time(nullptr) >= 1600000000;
  if (!upgradeNoticeMayShow(g)) return;

  shownReferral = n;
  referralAlertShown();   // seen, even if a press skips it
  showNewJobNotification = true;
  newJobIsUpgrade = false;
  newJobIsReferral = true;
  newJobIsFeather = false;
  newJobNotificationStart = millis();
  lastNewJobStepDrawn = -1;
  newJobDuration = REFERRAL_NOTICE_MS;
  referralTicked = false;
  Serial.printf("🎀 Friend joined! %d new, +%ld sats\n", n.fresh, n.amount);
  wakeForNotification();
  soundPlay(REFERRAL_TUNE, sizeof(REFERRAL_TUNE) / sizeof(REFERRAL_TUNE[0]));   // muted in quiet hours
}

// ---- "Top earner!": a feather in your cap (0.1.29, feather_logic.h) ----
// The kid who earned the most sats in the family this week (config
// "featherAward"). It plays in the new-job slot by the same rules as "New me!"
// and "Friend joined!" (one alert at a time, never over a menu, a game or
// setup, waking the screen only outside quiet hours; a press skips it), after
// "Friend joined!" and before "New in the Shop!" and "New game!". About 8 s:
//   0-0.4 s   the pet on the left, happy, in its hat
//   0.4 s     "Top" / "earner!" pops in on the right
//   1.0-3.6 s the feather floats down from the top, swaying less and less
//   3.6 s     it lands in the cap: a burst of sparkles, the pet hops and runs
//             its happy frames, the happy tune
//   4.0-8 s   "Top earner!" / "A feather" / "in your cap!", twinkles
// Once it starts it counts as seen: the next config requests send
// X-Feather-Seen until the server stops sending the award.
static bool featherLanded = false;

static void renderFeatherNotice(SSD1306Wire &display) {
  esp_task_wdt_reset();
  unsigned long t = millis() - newJobNotificationStart;
  digitalWrite(RGB_LED, t % 600 < 300 ? HIGH : LOW);
  long step = (long)(t / 40);   // about 25 frames a second
  if (step == lastNewJobStepDrawn) return;
  lastNewJobStepDrawn = step;
  display.clear();

  bool landed = t >= FEATHER_LAND_AT;
  if (landed && !featherLanded) {
    featherLanded = true;
    soundPlay(PET_CONNECTED_TUNE, (uint8_t)(sizeof(PET_CONNECTED_TUNE) / sizeof(PET_CONNECTED_TUNE[0])));  // muted in quiet hours
  }
  // The hop, then the happy frames once
  int lift = 0, frame = 0;
  int frames = petStateFrameCount(ANIM_DEFAULT);
  if (landed) {
    unsigned long g = t - FEATHER_LAND_AT;
    if (g < 260) lift = (int)lroundf(4 * sinf(g / 260.0f * PI));
    else if (frames > 1 && g < 260 + 220UL * frames) frame = (int)((g - 260) / 220) % frames;
  }
  int cx, cy;
  // The pet and its hat, but not the feather: that's the one falling
  drawPetInBox(display, -2, ANIM_DEFAULT, frame, ganamosConfig.wearing, lift, cx, cy, -1, 0);
  // Where it lands: in the cap of the pet standing still (it hops with it)
  int fx, fy;
  {
    int w, h;
    petStateFrame(0, 0, w, h);
    int petX = -2 + (64 - w) / 2;
    int petY = 64 - h + shopWornDrop(ganamosConfig.wearing, petX, 64 - h);
    shopFeatherSpot(ganamosConfig.wearing, petX, petY, fx, fy);
  }
  if (t >= FEATHER_FALL_AT) {
    int x = fx, y = fy - lift;
    if (!landed) {   // floating down, swaying side to side less and less
      float u = (t - FEATHER_FALL_AT) / (float)(FEATHER_LAND_AT - FEATHER_FALL_AT);
      float ease = 1 - (1 - u) * (1 - u);
      y = (int)lroundf(-FEATHER_H + (fy + FEATHER_H) * ease);
      x = (int)lroundf(fx + 7 * sinf((t - FEATHER_FALL_AT) / 420.0f) * (1 - u));
    }
    shopDrawFeather(display, x, y);
  }
  // A burst of sparkles where it lands
  if (landed && t < FEATHER_LAND_AT + 700) {
    float g = (t - FEATHER_LAND_AT) / 700.0f;
    for (int k = 0; k < 8; k++) {
      float ang = k * PI / 4, r = 3 + 14 * g;
      drawTwinkle(display, (int)(fx + 4 + r * cosf(ang)), (int)(fy + 12 + r * sinf(ang) * 0.8f), g < 0.6f ? 3 : 2);
    }
  }
  // Twinkles round the pet afterwards
  if (t >= FEATHER_LAND_AT + 400) {
    static const int8_t SPOTS[6][2] = {{5, 8}, {22, 4}, {50, 3}, {58, 14}, {3, 30}, {58, 34}};
    for (int i = 0; i < 6; i++) {
      int ph = (int)((t / 160 + i * 2) % 6);
      if (ph < 4) drawTwinkle(display, SPOTS[i][0], SPOTS[i][1], (ph < 2 ? ph + 1 : 4 - ph) + 1);
    }
  }
  // The words on the right, centred on x 94 (62 to 126, clear of the pet)
  display.setTextAlignment(TEXT_ALIGN_CENTER);
  if (t >= FEATHER_WORDS_AT && t < FEATHER_TEXT2_AT) {
    int pop = t < FEATHER_WORDS_AT + 200 ? (int)(FEATHER_WORDS_AT + 200 - t) / 70 : 0;   // pops in a touch high
    display.setFont(ArialMT_Plain_16);
    display.drawString(94, 6 - pop, "Top");
    display.drawString(94, 24 - pop, "earner!");
  } else if (t >= FEATHER_TEXT2_AT) {
    display.setFont(ArialMT_Plain_10);
    display.drawString(94, 6, "Top earner!");
    display.drawString(94, 26, "A feather");
    display.drawString(94, 38, "in your cap!");
  }
  display.display();
}

void serviceFeatherNotice(bool screenBusy) {
  FeatherNotice n;
  if (!featherAlertWaiting(n)) return;
  ReferralNotice r;
  extern bool isPaired;
  extern int onboardingStep;
  extern bool inMenuMode;
  extern bool isQuietHours();
  extern bool isDisplayOff;
  extern bool isScreensaverActive;
  UpgradeNoticeGate g;   // the same rules as "New me!" (ota_notice_logic.h)
  g.paired = isPaired;
  g.setupOrIntro = onboardingStep > 0;
  g.inMenu = inMenuMode;
  g.otherAlert = showCelebration || showNewJobNotification || showMorningSummary || showRejection ||
                 jobQueueCount > 0 || morningPending || creditQueueCount > 0 || upgradeWaiting ||
                 referralAlertWaiting(r);
  g.screenBusy = screenBusy;
  g.gapOver = (long)(millis() - jobQueueNextAt) >= 0;
  g.screenAsleep = isDisplayOff || isScreensaverActive;
  g.quietHours = isQuietHours();
  g.clockSet = time(nullptr) >= 1600000000;
  if (!upgradeNoticeMayShow(g)) return;

  featherAlertShown();   // seen, even if a press skips it
  showNewJobNotification = true;
  newJobIsUpgrade = false;
  newJobIsReferral = false;
  newJobIsFeather = true;
  newJobNotificationStart = millis();
  lastNewJobStepDrawn = -1;
  newJobDuration = FEATHER_ALERT_MS;
  featherLanded = false;
  Serial.printf("🪶 Top earner! Week %s, %ld sats\n", n.week, n.sats);
  wakeForNotification();
}

// The display's fonts by size, for files that would otherwise copy them
// (the library defines each font in its header: every file that names one
// gets its own copy, up to 9.6 KB). This file has all three already.
const uint8_t *petFont(int size) {
  return size >= 24 ? ArialMT_Plain_24 : size >= 16 ? ArialMT_Plain_16 : ArialMT_Plain_10;
}

// ---- "<Rival> beat your score!" (0.1.32, rank_drop.h) ----
// Another pet's new best pushed this one down a game's board (config
// "rankDrop"). It plays by the same rules as "New me!", "Friend joined!" and
// "Top earner!" (one at a time, never over a menu, a game or setup, waking
// the screen only outside quiet hours; a press skips it), after "Top
// earner!" and before "New in the Shop!" and "New game!", and one per wake.
// It runs its own loop (rank_drop.cpp: "Hold: play" opens the game), so the
// .ino calls it like the shop's alert. Once it starts it counts as seen: the
// next config requests send X-RankDrop-Seen until the server stops sending it.
static RankDropWake rankDropWake;

bool rankDropAlertDue() {
  RankDropNotice n;
  return rankDropAlertWaiting(n) && rankDropWake.sleptSinceLast;
}

bool rankDropAlertAllowed(bool screenBusy) {
  extern bool isPaired;
  extern int onboardingStep;
  extern bool inMenuMode;
  extern bool isQuietHours();
  extern bool isDisplayOff;
  extern bool isScreensaverActive;
  extern bool gamesMenuOpen;   // satoshi_pet_heltec.ino: the games, their menus or a room
  bool asleep = isDisplayOff || isScreensaverActive;
  RankDropGate g;
  g.sleptSinceLast = rankDropWake.noteScreen(asleep);
  RankDropNotice n;
  if (!rankDropAlertWaiting(n)) return false;
  ReferralNotice r;
  FeatherNotice f;
  g.base.paired = isPaired;
  g.base.setupOrIntro = onboardingStep > 0;
  g.base.inMenu = inMenuMode;
  g.base.otherAlert = showCelebration || showNewJobNotification || showMorningSummary || showRejection ||
                      jobQueueCount > 0 || morningPending || creditQueueCount > 0 || upgradeWaiting ||
                      referralAlertWaiting(r) || featherAlertWaiting(f);
  g.base.screenBusy = screenBusy;
  g.base.gapOver = (long)(millis() - jobQueueNextAt) >= 0;
  g.base.screenAsleep = asleep;
  g.base.quietHours = isQuietHours();
  g.base.clockSet = time(nullptr) >= 1600000000;
  g.gamesOpen = gamesMenuOpen;
  return rankDropMayShow(g);
}

int playRankDropAlert(SSD1306Wire &display, bool &pressed) {
  pressed = false;
  RankDropNotice n;
  if (!rankDropAlertWaiting(n)) return -1;
  rankDropAlertShown();   // seen, even if a press skips it
  rankDropWake.shown();
  wakeForNotification();
  int open = runRankDropNotice(display, n, pressed);
  jobQueueNextAt = millis() + JOB_GAP_MS;   // the gap before the next announcement
  return open;
}

void initPet(String petType) {
  // Initialize pet stats based on type
  petStats.happiness = 50;  // Start at neutral happiness
  petStats.fullness = 50;   // Start at neutral fullness
  petStats.lastUpdate = millis();  // Initialize entropy tracking
  
  Serial.println("Initialized " + petType + " pet with default stats");
}

// Intentionally empty: mood is driven by updatePetStats(). Kept only because
// the .ino still calls it; safe to delete together with that call.
void updatePetMood(int price, int sats) {
  (void)price;
  (void)sats;
}

PetStats petStats = {50, 50, 0, 0}; // happiness, fullness, lastUpdate, lastActivity

static float hungerDecayRemainder = 0.0f;
static float happinessDecayRemainder = 0.0f;

// The pet sleeps through quiet hours: no decay then. The rates are per
// calendar day, so awake time decays at rate / awake share (scale).
static float quietFractionOfDay() {
  int qs, qe;
  quietHoursRange(qs, qe);
  int hours = qe >= qs ? qe - qs : 24 - qs + qe;
  return constrain(hours, 0, 20) / 24.0f;
}

static bool quietNow() {
  time_t now = time(nullptr);
  if (now < 1600000000) return false;  // clock not set: decay as usual
  struct tm t;
  localtime_r(&now, &t);
  return isQuietHourNow(t.tm_hour);
}

static void applyDecayForMilliseconds(unsigned long elapsedMs, float scale = 1.0f) {
  if (elapsedMs == 0) return;
  const float days = (float)elapsedMs / 86400000.0f * scale;
  hungerDecayRemainder += economyConfig.hungerDecayPer24h * days;
  happinessDecayRemainder += economyConfig.happinessDecayPer24h * days;

  const int hungerPoints = (int)hungerDecayRemainder;
  const int happinessPoints = (int)happinessDecayRemainder;
  hungerDecayRemainder -= hungerPoints;
  happinessDecayRemainder -= happinessPoints;
  petStats.fullness = max(0, petStats.fullness - hungerPoints);
  petStats.happiness = max(0, petStats.happiness - happinessPoints);
}

// --- Offline decay across reboots -----------------------------------------
// The device saves the epoch with its stats. At boot NTP is usually not synced
// yet, so the offline gap is applied the first time a valid wall-clock time is
// available (checked in the 60 s block of updatePetStats).
static const time_t MIN_VALID_EPOCH = 1600000000;  // Sep 2020
static uint32_t petBaseEpoch = 0;          // epoch the loaded stats were saved at (0 = unknown)
static unsigned long petBaseMillis = 0;    // millis() when the stats were loaded
static bool offlineDecayPending = false;   // offline gap not applied yet

static bool currentEpoch(time_t& out) {
  time_t t = time(nullptr);
  if (t > MIN_VALID_EPOCH) {
    out = t;
    return true;
  }
  return false;
}

// Epoch up to which decay has already been applied to petStats. Before the
// offline gap is applied (or while the clock is unknown) this is the loaded
// epoch plus uptime, so a reboot before NTP sync never loses the saved epoch.
static uint32_t accountedEpoch() {
  time_t now;
  if (!offlineDecayPending && currentEpoch(now)) return (uint32_t)now;
  if (petBaseEpoch == 0) return 0;
  return petBaseEpoch + (uint32_t)((millis() - petBaseMillis) / 1000UL);
}

// Applies the offline gap once a valid time exists. Returns true if the stats
// should be saved (decay applied or the stored epoch needs correcting).
static bool tryApplyOfflineDecay() {
  if (!offlineDecayPending) return false;
  time_t now;
  if (!currentEpoch(now)) return false;

  const uint32_t accounted = accountedEpoch();
  offlineDecayPending = false;
  const long elapsedSeconds = (long)((int64_t)now - (int64_t)accounted);

  if (elapsedSeconds < 0) {
    Serial.println("Pet stats: saved time is in the future; skipping offline decay");
    return true;  // re-save with the real epoch
  }
  if (elapsedSeconds == 0) return false;

  const int oldFullness = petStats.fullness;
  const int oldHappiness = petStats.happiness;
  // More than 30 days already takes both meters to zero at current rates;
  // cap the conversion so seconds-to-milliseconds cannot overflow uint32_t.
  const unsigned long cappedSeconds = min((unsigned long)elapsedSeconds, 30UL * 86400UL);
  // Whole days of it: the daily rates already allow for the quiet hours
  applyDecayForMilliseconds(cappedSeconds * 1000UL);
  // Switched off for a long time (a holiday): the pet comes back hungry and a
  // bit sad, not at zero
  const int OFFLINE_FLOOR = 15;
  if (oldFullness > OFFLINE_FLOOR) petStats.fullness = max(petStats.fullness, OFFLINE_FLOOR);
  if (oldHappiness > OFFLINE_FLOOR) petStats.happiness = max(petStats.happiness, OFFLINE_FLOOR);
  Serial.printf("Pet stats: offline %ld min; fullness %d -> %d, happiness %d -> %d\n",
                elapsedSeconds / 60, oldFullness, petStats.fullness, oldHappiness, petStats.happiness);
  return true;
}

void updatePetStats(int newBalance, int oldBalance) {
  (void)newBalance;
  (void)oldBalance;
  unsigned long now = millis();
  
  // Note: Earning sats no longer automatically feeds pet
  // Pet feeding must be done manually via menu
  
  // Accumulate fractional decay. The old five-minute integer calculation always
  // truncated 0.05 * 5 to zero and then reset the timer, effectively disabling decay.
  if (petStats.lastUpdate == 0) petStats.lastUpdate = now;
  if (now - petStats.lastUpdate >= 60000) {
    unsigned long elapsedMs = now - petStats.lastUpdate;
    
    int oldFullness = petStats.fullness;
    int oldHappiness = petStats.happiness;

    bool dirty = tryApplyOfflineDecay();
    // The daily rates are per calendar day: none while asleep in quiet hours,
    // so a little faster while awake, to the same total a day
    if (!quietNow()) applyDecayForMilliseconds(elapsedMs, 1.0f / (1.0f - quietFractionOfDay()));
    
    petStats.lastUpdate = now;
    
    // Save pet stats to flash if they changed due to entropy
    if (dirty || oldFullness != petStats.fullness || oldHappiness != petStats.happiness) {
      savePetStats();
    }
  }
}

// Writes the last known sats balance and coin count with one NVS session,
// skipping keys whose value did not change.
static int persistedLastBalance = -1;
static int persistedLastCoins = -1;
static void persistLastKnownBalances(int sats, int coins) {
  if (sats == persistedLastBalance && coins == persistedLastCoins) return;
  extern Preferences preferences;
  if (!preferences.begin("satoshi-pet", false)) return;
  if (sats != persistedLastBalance) preferences.putInt("lastBalance", sats);
  if (coins != persistedLastCoins) preferences.putInt("lastCoins", coins);
  preferences.end();
  persistedLastBalance = sats;
  persistedLastCoins = coins;
}

// Set when the pet is paired to an account (or unpaired): the next balance
// it sees is that account's, not money earned, so it's taken in silently
static bool balanceBaselineReset = false;
void resetBalanceBaseline() { balanceBaselineReset = true; }

// Balance bookkeeping driven by renderPet(): detects earned sats (celebration),
// persists the last known balance, and advances pet decay.
static void trackBalanceChange(int satoshis) {
  static int oldBalance = -1; // Initialize to -1 to detect first balance
  static bool firstRun = true;
  static bool firstSyncAfterBoot = true; // Skip celebration on first sync after boot
  if (balanceBaselineReset) {
    // A new account's balance: no "sats earned" for what was already there
    balanceBaselineReset = false;
    firstSyncAfterBoot = true;
  }

  // On first run, load the last known balance from flash to prevent false celebrations
  if (firstRun) {
    oldBalance = loadLastKnownBalance();
    persistedLastBalance = oldBalance;
    Serial.println("Loaded last known balance from flash: " + String(oldBalance) + " sats");
    firstRun = false;
  }

  // On first sync after boot: silently update oldBalance to current balance without celebration
  // This handles the case where the device was off and balance changed - we don't want to celebrate that
  if (firstSyncAfterBoot) {
    // Only once a balance has come from the server: the one saved before
    // power-off (shown until then) mustn't count as the "first" balance
    extern bool balanceFromServer;
    if (balanceFromServer) {
      Serial.println("First sync after boot - balance " + String(satoshis) + " sats (was " + String(oldBalance) + ", no celebration)");
      int previousBalance = oldBalance;
      persistLastKnownBalances(satoshis, getLocalCoins());
      updatePetStats(satoshis, previousBalance);
      oldBalance = satoshis;
      firstSyncAfterBoot = false;
    }
    return;
  }

  // After first sync is complete, check for actual sats earned
  // A server that lists each payment: those are celebrated instead
  // (serviceCreditQueue); the balance just follows
  extern bool creditsSupported;
  if (!creditsSupported && satoshis > oldBalance && oldBalance >= 0) {
    int earned = satoshis - oldBalance;
    Serial.println("BALANCE INCREASED! Old: " + String(oldBalance) + " New: " + String(satoshis) + " Earned: " + String(earned));
    triggerCelebration(earned, ganamosConfig.lastMessage);
  }

  // Persist the latest balance (and coins) whenever the balance changes so
  // the value survives a power-off.
  if (satoshis != oldBalance) {
    persistLastKnownBalances(satoshis, getLocalCoins());
  }

  updatePetStats(satoshis, oldBalance);
  oldBalance = satoshis;
}

// Offline: the last try to join the saved Wi-Fi failed (e.g. away from home).
// A hold on the pet screen then opens Wi-Fi setup, so the screens say so.
static bool offlineNeedsWifi() {
  extern bool wifiLastConnectFailed;
  return wifiLastConnectFailed && WiFi.status() != WL_CONNECTED;
}

void renderPet(SSD1306Wire &display, int btcPrice, int satoshis, int batteryPercent) {
  unsigned long funcStart = millis();

  trackBalanceChange(satoshis);
  
  // Check if we should show celebration
  if (showCelebration) {
    if (millis() - celebrationStart < celebrationDuration) {
      renderCelebration(display);
      return; // Skip normal display
    } else {
      showCelebration = false; // End celebration
      turnOffLED(); // Turn off the rainbow LED
    }
  }
  
  // Determine animation state based on pet stats
  PetAnimationState targetAnimState;
  if (petStats.fullness == 0 && petStats.happiness == 0) {
    targetAnimState = ANIM_DIE;
  } else if (petStats.fullness < 20 || petStats.happiness < 20) {
    targetAnimState = ANIM_SAD;
  } else if (currentAnimState == ANIM_EAT) {
    // Keep eating animation running if active
    targetAnimState = ANIM_EAT;
  } else {
    targetAnimState = ANIM_DEFAULT;
  }
  
  // State changes restart the animation; eating finishes before it changes.
  unsigned long now = millis();
  if (targetAnimState != currentAnimState && currentAnimState != ANIM_EAT) {
    enterAnimState(targetAnimState, now);
  }
  advancePetAnimation(currentPetKind(), now);
  
  unsigned long preDrawTime = millis() - funcStart;
  if (preDrawTime > 50) {
    Serial.print(F("Pre-draw logic took "));
    Serial.print(preDrawTime);
    Serial.println(F("ms"));
  }
  
  // Normal display
  unsigned long drawStart = millis();
  display.clear();
  display.setFont(ArialMT_Plain_10);

  // Left side: Stats stacked vertically
  display.setTextAlignment(TEXT_ALIGN_LEFT);
  
  // Top left: Pet name
  String shortName = ganamosConfig.petName;
  while (shortName.length() && display.getStringWidth(shortName) > 62) shortName.remove(shortName.length() - 1);
  display.drawString(0, 0, shortName);
  // Sync status just left of the battery: nothing when synced, animated dots
  // nothing while connecting/syncing, an icon only once something actually failed.
  static const uint8_t ICON_WIFI_OFF[] = {  // WiFi with a slash: no WiFi
    0x7A, 0x00, 0x86, 0x00, 0x29, 0x01, 0x54, 0x00, 0x30, 0x00, 0x40, 0x00, 0x80, 0x00, 0x00, 0x01 };
  static const uint8_t ICON_WARNING[] = {   // warning triangle: last sync failed
    0x10, 0x00, 0x28, 0x00, 0x28, 0x00, 0x54, 0x00, 0x54, 0x00, 0x82, 0x00, 0x92, 0x00, 0xFF, 0x01 };
  static const uint8_t ICON_UPLOAD[] = {    // up arrow: feedings/scores waiting to upload
    0x10, 0x00, 0x38, 0x00, 0x54, 0x00, 0x92, 0x00, 0x10, 0x00, 0x10, 0x00, 0x00, 0x00, 0xFE, 0x00 };
  extern bool wifiConnecting;
  extern bool wifiLastConnectFailed;
  extern bool syncPending;
  extern bool syncInFlight;
  extern bool syncAttempted;
  extern int syncFailStreak;
  const uint8_t* statusIcon = nullptr;
  if (syncPending || syncInFlight || wifiConnecting) {
    // Connecting or syncing: nothing. It happens in the background (core 0)
    // and the pet stays usable, so a busy sign was only noise.
  } else if (wifiLastConnectFailed && WiFi.status() != WL_CONNECTED) {
    statusIcon = ICON_WIFI_OFF;                 // the last connect attempt failed
  } else if (getPendingSpendCount() || getPendingGameScoreCount()) {
    statusIcon = ICON_UPLOAD;
  } else if (syncAttempted && !lastSyncSucceeded && syncFailStreak >= 2) {
    statusIcon = ICON_WARNING;                  // syncs keep failing, not just one hiccup
  }
  if (statusIcon) display.drawXbm(128 - 18 - 12, 0, 9, 8, statusIcon);
  
    // Top right: Battery icon (16x8 pixels, right-aligned)
  extern int getBatteryLevel();
  extern bool isBatteryCharging();
  int batteryLvl = getBatteryLevel();
  bool charging = isBatteryCharging();

  int battX = 128 - 18;
  int battY = 1;

  // Draw battery outline (12x6 body + 2x3 nub)
  display.drawRect(battX, battY, 12, 6);
  display.fillRect(battX + 12, battY + 1, 2, 4);

  // Draw fill bars - animate if charging
  int displayLevel;
  if (charging) {
    // Fill up while charging: empty, 1, 2, 3 bars, and again. One step per
    // redraw (at most every 600 ms): stepping by the clock instead read
    // backwards, since the screen redraws about once a second and two
    // 500 ms steps in a cycle of three look like one step back.
    static uint8_t chargeStep = 0;
    static unsigned long chargeStepAt = 0;
    unsigned long nowMs = millis();
    if (nowMs - chargeStepAt >= 600) {
      chargeStep = (chargeStep + 1) % 4;
      chargeStepAt = nowMs;
    }
    displayLevel = chargeStep;
  } else {
    displayLevel = batteryLvl;
  }

  for (int i = 0; i < displayLevel; i++) {
    int barX = battX + 1 + (i * 3);
    display.fillRect(barX, battY + 1, 2, 4);
  }
  
  // Coins with "C:" prefix - use LOCAL balance (works offline, reflects spending)
  extern int getLocalCoins();
  int coins = getLocalCoins();
  String coinsText = "C: ";
  if (coins >= 100000) {
    // 100k and above: round to nearest k without decimal (max 3 digits)
    int roundedK = (coins + 500) / 1000; // Round to nearest thousand
    coinsText += String(roundedK) + "k";
  } else if (coins > 999) {
    // 1k to 99.9k: show one decimal place
    coinsText += String(coins/1000.0, 1) + "k";
  } else {
    coinsText += String(coins);
  }
  display.drawString(0, 13, coinsText);
  
  // Happiness with "H:" prefix
  display.drawString(0, 26, "H: " + String(petStats.happiness));
  
  // Fullness with "F:" prefix
  display.drawString(0, 39, "F: " + String(petStats.fullness));
  
  // Bottom left: Sats balance with "B:" prefix and USD equivalent
  String satsText = "B: ";
  int sats = ganamosConfig.balance;
  if (sats >= 1000000) {
    satsText += String(sats / 1000000.0, 1) + "M";
  } else if (sats >= 10000) {
    satsText += String(sats / 1000) + "k";
  } else if (sats >= 1000) {
    satsText += String(sats / 1000.0, 1) + "k";
  } else {
    satsText += String(sats);
  }

  // Add USD equivalent if we have a valid BTC price
  if (ganamosConfig.btcPrice > 0) {
    float usdValue = (sats / 100000000.0) * ganamosConfig.btcPrice;
    int roundedUsd = (int)(usdValue + 0.5);  // Round to nearest dollar
    satsText += " \xC2\xB7 $" + String(roundedUsd);  // UTF-8 interpunct (·): the display library drops a bare 0xB7
  }

  // Offline: every other 3 s the bottom line says how to get back on Wi-Fi
  // (a hold on this screen opens Wi-Fi setup)
  bool wifiHint = offlineNeedsWifi() && (millis() / 3000) % 2 == 1;
  display.drawString(0, 54, wifiHint ? String("Hold for Wi-Fi") : satsText);

  // Right side: Draw pet sprite - position and size vary by pet type/animation
  PetKind kind = currentPetKind();
  const PetSpriteAnim& anim = getPetSpriteAnim(kind, currentAnimState);
  const uint8_t* sprite = getPetSprite(kind, currentAnimState, currentAnimFrame);
  // Sprites differ in size between states (bunny: 50 px idle, 55 px eating),
  // so centre each one on the same point and stand it on the bottom row
  // instead of pinning its top-left corner; the pet no longer jumps.
  const PetSpriteAnim& home = getPetSpriteAnim(kind, ANIM_DEFAULT);
  int centreX = petSpriteHomeX(kind) + home.width / 2;
  int spriteX = centreX - anim.width / 2;
  int spriteY = 64 - anim.height + petBreathOffset(millis());
  // A tall hat: the pet stands a little lower so the hat's top shows
  // (measured at the top of a breath, so it doesn't jump as it breathes)
  int homeX = centreX - home.width / 2;
  int wornDrop = shopWornDrop(ganamosConfig.wearing, homeX, 64 - home.height - 1);
  // A long neck item (the Ambassador rosette) lifts the pet instead:
  // measured at the bottom of a breath, so it never runs off the bottom
  if (wornDrop < 0) wornDrop = shopWornDrop(ganamosConfig.wearing, homeX, 64 - home.height);
  spriteY += wornDrop;
  display.drawXbm(spriteX, spriteY, anim.width, anim.height, sprite);
  // The shop item it wears, on the idle animation (not while eating or sad)
  if (currentAnimState == ANIM_DEFAULT) drawWornItem(display, ganamosConfig.wearing, spriteX, spriteY);
  if (currentAnimState == ANIM_DIE) drawReviveTag(display);
  if (currentAnimState == ANIM_EAT && eatFoodIndex >= 0) {
    // Held in its mouth, smaller with each bite: whole, 2 bites, 3, crumbs
    static const int8_t COLS_LEFT[EAT_ANIM_TOTAL_LOOPS] = {16, 16, 11, 6, 3};
    int cols = COLS_LEFT[constrain(eatAnimLoopsCompleted, 0, EAT_ANIM_TOTAL_LOOPS - 1)];
    drawFoodInMouth(display, eatFoodIndex, spriteX, spriteY, anim.height, cols);
  }

  unsigned long drawTime = millis() - drawStart;
  if (drawTime > 50) {
    Serial.print(F("Draw commands took "));
    Serial.print(drawTime);
    Serial.println(F("ms"));
  }
  
  unsigned long dispStart = millis();
  display.display();
  unsigned long dispTime = millis() - dispStart;
  if (dispTime > 50) {
    Serial.print(F("display.display() took "));
    Serial.print(dispTime);
    Serial.println(F("ms"));
  }
}

void renderMenu(SSD1306Wire &display, int menuOption) {
  // 2x2 grid: Home, Play / Shop, Jobs. After Jobs, the number of open jobs
  // (white on a rounded box; none at 0). Shop twinkles on both sides while
  // this month's new item hasn't been looked at.
  extern bool shopSparkleOnMenu();
  display.clear();
  display.setFont(ArialMT_Plain_16);
  display.setTextAlignment(TEXT_ALIGN_LEFT);

  static const char *const options[] = {"Home", "Play", "Shop", "Jobs"};
  static const int positions[4][2] = {{8, 9}, {62, 9}, {8, 30}, {62, 30}};
  String labels[4];
  for (int i = 0; i < 4; i++) {
    labels[i] = String(i == menuOption ? "> " : "  ") + options[i];
    display.drawString(positions[i][0], positions[i][1], labels[i]);
  }

  int jobs = ganamosConfig.openJobCount;
  if (jobs > 0) {
    String s = jobs > 99 ? String("99") : String(jobs);
    display.setFont(ArialMT_Plain_10);
    int w = display.getStringWidth(s) + 6;
    display.setFont(ArialMT_Plain_16);
    int bx = 62 + display.getStringWidth(labels[3]) + 2;
    display.fillRect(bx, 33, w, 12);
    display.setColor(BLACK);
    display.setPixel(bx, 33);
    display.setPixel(bx + w - 1, 33);
    display.setPixel(bx, 44);
    display.setPixel(bx + w - 1, 44);
    display.setFont(ArialMT_Plain_10);
    display.drawString(bx + 3, 33, s);
    display.setColor(WHITE);
  }

  if (shopSparkleOnMenu()) {
    display.setFont(ArialMT_Plain_16);
    int sx = 8 + display.getStringWidth(labels[2].substring(0, 2));
    int ex = 8 + display.getStringWidth(labels[2]);
    const int P[2] = {sx - 2, ex + 1};
    unsigned long t = millis();
    for (int k = 0; k < 2; k++) {
      int ph = ((t / 260) + k * 2) % 4;
      if (ph < 3) uiSpark(display, P[k], 34, ph == 1 ? 2 : 1);
    }
  }

  display.setFont(ArialMT_Plain_10);
  display.setTextAlignment(TEXT_ALIGN_CENTER);
  if (offlineNeedsWifi()) display.drawString(64, 50, "No Wi-Fi? Hold on pet");
  else if (holdHintsVisible()) display.drawString(64, 50, "Tap: next  Hold: pick");
  display.display();
}

// ============================================================================
// Jobs List Feature - Browse open jobs from user's private groups
// ============================================================================

// "Looking for jobs" (only when no list is saved yet): the pet looks around
// with a magnifying glass while three little job cards drop in one by one
static void renderJobsLoading(SSD1306Wire &display, unsigned long t = 0) {
  display.clear();
  int w, h;
  const uint8_t *f = petStateFrame(0, (t % 3000) > 2850 ? 3 : 0, w, h);
  display.drawXbm(-6, 13, w, h, f);
  float ang = t / 500.0f;
  int mx = 44 + (int)roundf(cosf(ang) * 6), my = 30 + (int)roundf(sinf(ang) * 5);
  // The lens: a thick ring with a clear middle, a glint, and a handle
  for (int y = -8; y <= 8; y++)
    for (int x = -8; x <= 8; x++) {
      int d2 = x * x + y * y;
      if (d2 <= 25) { display.setColor(BLACK); display.setPixel(mx + x, my + y); }
      else if (d2 <= 64 + 8) { display.setColor(WHITE); display.setPixel(mx + x, my + y); }
    }
  display.setColor(WHITE);
  display.setPixel(mx - 3, my - 3);
  display.setPixel(mx - 2, my - 4);
  for (int k = 0; k < 7; k++) {
    display.setPixel(mx + 6 + k, my + 6 + k);
    display.setPixel(mx + 7 + k, my + 6 + k);
    display.setPixel(mx + 6 + k, my + 7 + k);
  }
  display.setFont(ArialMT_Plain_10);
  display.setTextAlignment(TEXT_ALIGN_CENTER);
  display.drawString(92, 0, "Looking for");
  display.drawString(92, 11, "jobs");
  int n = (t % 3600) / 900;
  for (int i = 0; i < n && i < 3; i++) {
    int y = 27 + i * 12;
    display.drawRect(64, y, 58, 10);
    display.drawXbm(66, y + 1, 8, 8, bitcoin_spin_frames[((t + i * 90) / 120) % 4]);
    display.drawHorizontalLine(76, y + 3, 30 - i * 6);
    display.drawHorizontalLine(76, y + 6, 18);
  }
  display.display();
}

static bool jobsLoadingIdle(void *ctx, unsigned long t) {
  static unsigned long drawnAt = 0;
  if (t < drawnAt || t - drawnAt >= 60) {
    renderJobsLoading(*(SSD1306Wire *)ctx, t);
    drawnAt = t;
  }
  soundUpdate();
  return true;
}

// No open jobs: a bobbing trophy with twinkles
static void jobsEmptyFrame(SSD1306Wire &display, unsigned long t, void *) {
  display.clear();
  uiTrophy(display, 6, 17 + (int)(2 * sinf(t / 250.0f)), false);
  static const int8_t SX[3] = {4, 44, 40}, SY[3] = {14, 12, 50};
  for (int k = 0; k < 3; k++)
    if (((t / 200) + k) % 3) uiSpark(display, SX[k], SY[k], 1 + ((t / 400) + k) % 2);
  display.setTextAlignment(TEXT_ALIGN_LEFT);
  display.setFont(ArialMT_Plain_16);
  display.drawString(50, 8, "All done!");
  display.setFont(ArialMT_Plain_10);
  display.drawString(50, 30, "No open jobs");
  display.drawString(50, 42, "right now");
  display.display();
}

// Couldn't load the list: a sad face and try again
static void jobsFailedFrame(SSD1306Wire &display, unsigned long t, void *) {
  (void)t;
  display.clear();
  uiFace(display, 22, 30, 17, false);
  display.setTextAlignment(TEXT_ALIGN_LEFT);
  display.setFont(ArialMT_Plain_16);
  display.drawString(48, 6, "Oops!");
  display.setFont(ArialMT_Plain_10);
  display.drawString(48, 28, "Couldn't load");
  display.drawString(48, 40, "jobs. Try again");
  display.display();
}

// 1234567 -> "1,234,567"
static String jobSatsText(int sats) {
  String digits = String(sats < 0 ? 0 : sats), out;
  for (int i = 0; i < (int)digits.length(); i++) {
    if (i > 0 && (digits.length() - i) % 3 == 0) out += ',';
    out += digits[i];
  }
  return out;
}

// ---- Marking a job done: "All done?", sending, then the result ----

// The tick and the cross used in the footers
static void drawTick(SSD1306Wire &d, int x, int y) {
  d.drawLine(x, y, x + 2, y + 2); d.drawLine(x + 2, y + 2, x + 6, y - 3);
  d.drawLine(x, y + 1, x + 2, y + 3); d.drawLine(x + 2, y + 3, x + 6, y - 2);
}
static void drawCross(SSD1306Wire &d, int x, int y) {
  d.drawLine(x, y - 3, x + 6, y + 3); d.drawLine(x + 6, y - 3, x, y + 3);
  d.drawLine(x + 1, y - 3, x + 7, y + 3); d.drawLine(x + 7, y - 3, x + 1, y + 3);
}

// One line of text cut with ".." to fit maxW
static String fitLine(SSD1306Wire &d, String text, int maxW) {
  text.trim();
  if (d.getStringWidth(text) <= maxW) return text;
  int cut = text.length();
  while (cut > 1 && d.getStringWidth(text.substring(0, cut) + "..") > maxW) cut--;
  String out = text.substring(0, cut);
  out.trim();
  return out + "..";
}

// "All done?": the coin bobbing, the job, and tap = yes / hold = no
static void renderDoneConfirm(SSD1306Wire &d, const Job &job, unsigned long t) {
  d.clear();
  int bob = (int)(2.5f * sinf(t / 260.0f));
  d.drawXbm(2, 5 + bob, CELEB_COIN_SIZE, CELEB_COIN_SIZE, CELEB_COIN_SPIN[0]);
  d.setTextAlignment(TEXT_ALIGN_LEFT);
  d.setFont(ArialMT_Plain_16);
  d.drawString(47, 1, "All done?");
  d.setFont(ArialMT_Plain_10);
  d.drawString(47, 20, fitLine(d, job.title, 128 - 47));
  String amount = jobSatsText(job.reward);
  d.drawString(47, 32, amount + " sats");
  d.drawHorizontalLine(0, 49, 128);
  drawTick(d, 1, 56);
  d.drawString(10, 50, "Tap: yes!");
  drawCross(d, 78, 56);
  d.drawString(89, 50, "Hold: no");
  d.display();
}

// A paper plane: nose at (x, y)
static void drawPlane(SSD1306Wire &d, int x, int y) {
  d.drawLine(x, y, x - 16, y - 7);
  d.drawLine(x - 16, y - 7, x - 11, y);
  d.drawLine(x - 11, y, x - 16, y + 7);
  d.drawLine(x - 16, y + 7, x, y);
  d.drawLine(x, y, x - 11, y);
  d.drawLine(x - 11, y, x - 13, y + 4);
}

// Sending: the plane flies in on a dotted loop; at the end it holds
// (the request then blocks the loop until the server answers)
static void renderDoneSending(SSD1306Wire &d, unsigned long t, const String &note) {
  d.clear();
  float p = min(1.0f, t / 700.0f);
  int x = (int)(-4 + p * 80), y = (int)(26 - 10 * sinf(p * 3.1416f));
  for (int k = 1; k < 8; k++) {   // the trail
    float q = p - k * 0.06f;
    if (q < 0) break;
    int tx = (int)(-4 + q * 80) - 14, ty = (int)(26 - 10 * sinf(q * 3.1416f));
    d.setPixel(tx, ty);
  }
  drawPlane(d, x, y);
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  d.setFont(ArialMT_Plain_16);
  d.drawString(64, 38, "Sending...");
  if (note.length()) {
    d.setFont(ArialMT_Plain_10);
    d.drawString(64, 2, note);
  }
  d.display();
}

static bool doneSendingIdle(void *ctx, unsigned long t) {
  static unsigned long drawnAt = 0;
  if (t < drawnAt || t - drawnAt >= 40) {
    // One flight takes 0.7 s, then a short rest at the far side, again
    renderDoneSending(*(SSD1306Wire *)ctx, t % 1000, "To the poster");
    drawnAt = t;
  }
  soundUpdate();
  return true;
}

// Success: a ring draws itself, a tick strokes in, confetti bursts out;
// "Nice work!" and the reward waiting for the poster's check
static const unsigned long DONE_SUCCESS_MS = 4200;
static const ToneNote DONE_FAIL_TUNE[] = {{523, 140}, {415, 140}, {330, 320}};
static const ToneNote DONE_TUNE[] = {{784, 90}, {988, 90}, {1175, 90}, {1568, 200}, {0, 50}, {1319, 90}, {1568, 240}};

static void renderDoneSuccess(SSD1306Wire &d, const Job &job, unsigned long t) {
  d.clear();
  const int cx = 22, cy = 27, r = 18;
  // Ring
  float ring = min(1.0f, t / 500.0f);
  int steps = (int)(ring * 48);
  for (int i = 0; i < steps; i++) {
    float a0 = -1.5708f + i * (6.2832f / 48), a1 = a0 + 6.2832f / 48;
    for (int rr = r - 1; rr <= r; rr++)
      d.drawLine(cx + (int)roundf(rr * cosf(a0)), cy + (int)roundf(rr * sinf(a0)),
                 cx + (int)roundf(rr * cosf(a1)), cy + (int)roundf(rr * sinf(a1)));
  }
  // Tick, stroked in
  if (t > 450) {
    float k = min(1.0f, (t - 450) / 350.0f);
    int x0 = cx - 9, y0 = cy, x1 = cx - 3, y1 = cy + 7, x2 = cx + 10, y2 = cy - 8;
    float a = min(1.0f, k * 2), b = k <= 0.5f ? 0 : (k - 0.5f) * 2;
    for (int o = 0; o < 3; o++) {   // three pixels thick, stacked straight down
      d.drawLine(x0, y0 + o, x0 + (int)roundf((x1 - x0) * a), y0 + o + (int)roundf((y1 - y0) * a));
      if (b > 0) d.drawLine(x1, y1 + o, x1 + (int)roundf((x2 - x1) * b), y1 + o + (int)roundf((y2 - y1) * b));
    }
  }
  // Confetti from the tick, falling
  if (t > 750 && t < 3000) {
    float s = (t - 750) / 1000.0f;
    for (int i = 0; i < 20; i++) {
      float ang = -3.1416f + i * 0.3142f + (i % 3) * 0.15f;   // all round, more of it upward
      float sp = 22 + (i * 7) % 20;
      int px = cx + (int)(cosf(ang) * sp * s);
      int py = cy + (int)(sinf(ang) * sp * s * 0.8f - 8 * s + 14 * s * s);
      if (px < 0 || px > 127 || py < 0 || py > 63) continue;
      if (i % 2) d.drawRect(px, py, 2, 2);
      else { d.drawHorizontalLine(px - 1, py, 3); d.drawVerticalLine(px, py - 1, 3); }
    }
  }
  // Words
  if (t > 600) {
    d.setTextAlignment(TEXT_ALIGN_LEFT);
    d.setFont(ArialMT_Plain_16);
    d.drawString(47, 2, "Nice work!");
    if (t > 1100) {
      String amount = jobSatsText(job.reward);
      int aw = d.getStringWidth(amount);
      d.drawString(47, 24, amount);
      d.setFont(ArialMT_Plain_10);
      d.drawString(47 + aw + 3, 29, "sats");
      d.drawString(47, 46, "once it's checked");
    }
  }
  d.display();
}

// Didn't go through: a sad face, and try again
static void renderDoneFailed(SSD1306Wire &d) {
  d.clear();
  const int cx = 22, cy = 28;
  d.drawCircle(cx, cy, 17);
  d.drawCircle(cx, cy, 16);
  d.fillRect(cx - 7, cy - 6, 3, 4);
  d.fillRect(cx + 5, cy - 6, 3, 4);
  for (int i = -6; i <= 6; i++) {   // a frown
    int y = cy + 6 + (int)(i * i / 9);
    d.setPixel(cx + i, y);
    d.setPixel(cx + i, y + 1);
  }
  d.setTextAlignment(TEXT_ALIGN_LEFT);
  d.setFont(ArialMT_Plain_16);
  d.drawString(47, 6, "Oops!");
  d.setFont(ArialMT_Plain_10);
  d.drawString(47, 28, "Couldn't send");
  d.drawString(47, 40, "Try again soon");
  d.display();
}

// ---- The Jobs cards ----
extern void playMenuSelectTone();  // satoshi_pet_heltec.ino
// One card at a time, like the game menu: each job with the spinning coin,
// its whole title (three lines, a longer one scrolls) and the reward big; then "Ask for more jobs"
// (kids with a linked parent) and Back. A dot per card along the bottom.
// Tap = next card, hold = pick (a job: "All done?"; Ask: emails the parents).

// The coin on a job card: spins in, then a shine sweeps across now and then
static const unsigned char *jobCardCoin(unsigned long t) {
  if (t < 800) return CELEB_COIN_SPIN[(t * 2 * CELEB_COIN_SPIN_FRAMES / 800) % CELEB_COIN_SPIN_FRAMES];
  unsigned long c = (t - 800) % 2600;
  return c < 700 ? CELEB_COIN_SHINE[c * CELEB_COIN_SHINE_FRAMES / 700] : CELEB_COIN_SPIN[0];
}

// `text` wrapped to lines of maxW px, at spaces (a word too long for a line
// is split); up to `most` lines into out. Returns how many.
static int wrapLines(SSD1306Wire &d, String rest, int maxW, String *out, int most) {
  int n = 0;
  rest.trim();
  while (rest.length() && n < most) {
    if (d.getStringWidth(rest) <= maxW) {
      out[n++] = rest;
      break;
    }
    int cut = rest.length();
    while (cut > 1 && d.getStringWidth(rest.substring(0, cut)) > maxW) cut--;
    int space = rest.lastIndexOf(' ', cut);
    if (space > 0) cut = space;
    out[n] = rest.substring(0, cut);
    out[n].trim();
    n++;
    rest = rest.substring(cut);
    rest.trim();
  }
  return n;
}

// A paper plane k times the usual size, nose at (x, y) (k = 2: doubled lines)
static void drawPlaneK(SSD1306Wire &d, int x, int y, int k) {
  d.drawLine(x, y, x - 16 * k, y - 7 * k);
  d.drawLine(x - 16 * k, y - 7 * k, x - 11 * k, y);
  d.drawLine(x - 11 * k, y, x - 16 * k, y + 7 * k);
  d.drawLine(x - 16 * k, y + 7 * k, x, y);
  d.drawLine(x, y, x - 11 * k, y);
  d.drawLine(x - 11 * k, y, x - 13 * k, y + 4 * k);
  if (k > 1) {
    d.drawLine(x - 1, y, x - 16 * k + 1, y - 7 * k + 1);
    d.drawLine(x - 1, y, x - 16 * k + 1, y + 7 * k - 1);
  }
}

// The whole title on up to three lines (rows 0-34); a longer one scrolls up
// by itself (text_scroll.h), with a thin bar at the right edge showing where
// it's at. The reward under it, clear of the dots.
static const int JOB_TITLE_X = 46, JOB_TITLE_W = 81, JOB_TITLE_LINE = 11, JOB_TITLE_BOTTOM = 34;
static const int JOB_TITLE_MAX_LINES = 12;

static void drawJobCard(SSD1306Wire &d, const Job &job, unsigned long t) {
  d.drawXbm(2, 2, CELEB_COIN_SIZE, CELEB_COIN_SIZE, jobCardCoin(t));
  d.setTextAlignment(TEXT_ALIGN_LEFT);
  d.setFont(ArialMT_Plain_10);
  String lines[JOB_TITLE_MAX_LINES];
  int n = wrapLines(d, job.title, JOB_TITLE_W, lines, JOB_TITLE_MAX_LINES);
  if (n > 3) n = wrapLines(d, job.title, JOB_TITLE_W - 4, lines, JOB_TITLE_MAX_LINES);   // room for the bar
  int extra = max(0, (n - 3) * JOB_TITLE_LINE);
  int off = textScrollOffset(extra, JOB_TITLE_LINE, t);
  for (int i = 0; i < n; i++) {
    int y = i * JOB_TITLE_LINE - off;
    if (y > -JOB_TITLE_LINE && y <= JOB_TITLE_BOTTOM) d.drawString(JOB_TITLE_X, y, lines[i]);
  }
  // Only the title's box shows text: clear what scrolled below it
  d.setColor(BLACK);
  d.fillRect(JOB_TITLE_X, JOB_TITLE_BOTTOM + 1, 128 - JOB_TITLE_X, 64 - JOB_TITLE_BOTTOM - 1);
  d.setColor(WHITE);
  if (extra > 0) {
    const int boxH = JOB_TITLE_BOTTOM + 1;
    int barH = max(4, boxH * 3 / n);
    d.drawVerticalLine(126, off * (boxH - barH) / extra, barH);
  }
  String amount = jobSatsText(job.reward);
  d.setFont(ArialMT_Plain_16);
  d.drawString(JOB_TITLE_X, 34, amount);
  int aw = d.getStringWidth(amount);
  d.setFont(ArialMT_Plain_10);
  if (JOB_TITLE_X + aw + 3 + d.getStringWidth("sats") <= 128) d.drawString(JOB_TITLE_X + aw + 3, 39, "sats");
}

// "Ask for more jobs": a big paper plane bobbing, a dotted wake behind it
static void drawAskCard(SSD1306Wire &d, bool noJobs, unsigned long t) {
  int bob = (int)roundf(3 * sinf(t / 260.0f));
  for (int k = 0; k < 4; k++) {
    int px = 4 + k * 3 - (int)((t / 80) % 3);
    if (((t / 120) + k) % 4) d.setPixel(px, 24 + bob + (int)roundf(2 * sinf(t / 260.0f - k * 0.5f)));
  }
  drawPlaneK(d, 42, 24 + bob, 2);
  d.setTextAlignment(TEXT_ALIGN_LEFT);
  if (noJobs) {
    d.setFont(ArialMT_Plain_10);
    d.drawString(50, 0, "No jobs yet!");
  }
  d.setFont(ArialMT_Plain_16);
  d.drawString(50, noJobs ? 13 : 6, "Ask for");
  d.drawString(50, noJobs ? 29 : 22, "more jobs");
}

static void drawBackCard(SSD1306Wire &d, unsigned long t) {
  drawMenuIcon(d, MICON_BACK, 8, 8, t);
  d.setTextAlignment(TEXT_ALIGN_LEFT);
  d.setFont(ArialMT_Plain_16);
  d.drawString(50, 14, "Back");
}

// Card `sel` (jobs, then Ask when `canAsk`, then Back), t = ms since it showed
static void renderJobsCards(SSD1306Wire &d, int sel, bool canAsk, unsigned long t) {
  extern Job cachedJobs[];
  extern int cachedJobCount;
  int total = cachedJobCount + (canAsk ? 1 : 0) + 1;
  d.clear();
  if (sel < cachedJobCount) drawJobCard(d, cachedJobs[sel], t);
  else if (canAsk && sel == cachedJobCount) drawAskCard(d, cachedJobCount == 0, t);
  else drawBackCard(d, t);
  int x0 = 64 - (total - 1) * 5;
  for (int i = 0; i < total; i++) {
    if (i == sel) d.fillCircle(x0 + i * 10, 57, 2);
    else d.drawCircle(x0 + i * 10, 57, 2);
  }
}

// Asked: the plane flies off the top, a heart pops in its place; who got it
static void askSentFrame(SSD1306Wire &d, unsigned long t, void *ctx) {
  const String &who = *(const String *)ctx;
  d.clear();
  if (t < 700) {
    float p = t / 700.0f;
    drawPlaneK(d, (int)(42 + p * 110), (int)(24 - p * 40), 2);
  }
  if (t > 450) {
    float g = min(1.0f, (t - 450) / 250.0f);
    float sc = g < 1 ? g * 1.25f : 1.0f + 0.06f * sinf((t - 700) / 150.0f);
    int r = (int)roundf(6 * sc), cx = 22, cy = 24;
    if (r > 0) {   // two circles and a point
      d.fillCircle(cx - r + 1, cy - r / 2, r);
      d.fillCircle(cx + r - 1, cy - r / 2, r);
      for (int y = 0; y <= 2 * r; y++) {
        int w = 2 * r - y;
        d.drawHorizontalLine(cx - w, cy - r / 2 + y, 2 * w + 1);
      }
    }
    static const int8_t SX[4] = {6, 38, 36, 8}, SY[4] = {8, 10, 40, 40};
    for (int k = 0; k < 4; k++)
      if (((t / 150) + k) % 3) uiSpark(d, SX[k], SY[k], 1 + ((t / 300) + k) % 2);
  }
  d.setTextAlignment(TEXT_ALIGN_LEFT);
  if (t > 600) {
    d.setFont(ArialMT_Plain_16);
    d.drawString(50, 4, "Asked!");
  }
  if (t > 800) {
    d.setFont(ArialMT_Plain_10);
    d.drawString(50, 26, "Sent to");
    d.drawString(50, 38, fitLine(d, who.length() ? who : String("your parents"), 77));
  }
  d.display();
}

// Asked within the hour already: a smiling face, try later
static void askTooSoonFrame(SSD1306Wire &d, unsigned long t, void *) {
  d.clear();
  uiFace(d, 22, 28 + (int)roundf(1.5f * sinf(t / 300.0f)), 17, true);
  d.setTextAlignment(TEXT_ALIGN_LEFT);
  d.setFont(ArialMT_Plain_16);
  d.drawString(47, 4, "Already");
  d.drawString(47, 20, "asked!");
  d.setFont(ArialMT_Plain_10);
  d.drawString(47, 42, "Try again later");
  d.display();
}

static bool askSendingIdle(void *ctx, unsigned long t) {
  static unsigned long drawnAt = 0;
  if (t < drawnAt || t - drawnAt >= 40) {
    renderDoneSending(*(SSD1306Wire *)ctx, t % 1000, "To your parents");
    drawnAt = t;
  }
  soundUpdate();
  return true;
}

// Hold on Ask: pick a sticker, the plane flies, the server emails the
// parents (with the sticker), then the result
static void runAskForJobs(SSD1306Wire &display) {
  extern int cachedJobCount;
  extern void playMenuSelectToneBlocking();
  playMenuSelectTone();
  int sticker = runStickerPicker(display);
  if (sticker == STICKER_CANCEL) return;   // no press for 30 s: back to the cards
  playMenuSelectToneBlocking();
  soundStop();
  for (unsigned long st = millis(), e = 0; (e = millis() - st) <= 720; delay(30)) {
    esp_task_wdt_reset();
    renderDoneSending(display, e, "To your parents");
  }
  String who;
  AskJobsResult r = askForMoreJobs(cachedJobCount, stickerApiId(sticker), who, askSendingIdle, &display);
  if (r == ASK_JOBS_SENT) {
    soundPlay(DONE_TUNE, sizeof(DONE_TUNE) / sizeof(DONE_TUNE[0]));
    uiAnimate(display, 3500, askSentFrame, &who, 1500);
  } else if (r == ASK_JOBS_TOO_SOON) {
    uiAnimate(display, 3000, askTooSoonFrame, nullptr, 1000);
  } else {
    renderDoneFailed(display);
    soundPlay(DONE_FAIL_TUNE, sizeof(DONE_FAIL_TUNE) / sizeof(DONE_FAIL_TUNE[0]));
    for (unsigned long st = millis(); millis() - st < 2500; delay(30)) {
      esp_task_wdt_reset();
      soundUpdate();
    }
  }
  holdPressSwallow();  // a press during the animation isn't a tap on the cards
}

// Hold on a job: "All done?" (tap = yes, hold = no), then send it to the
// poster. True when the server took it (the job then leaves the list).
static bool runMarkJobDone(SSD1306Wire &display, int jobIndex) {
  extern Job cachedJobs[];
  extern bool anyButtonDown();
  extern void playMenuSelectToneBlocking();
  playMenuSelectTone();

  // "All done?" (animated while it waits; the hold that got here is ignored
  // until it is released)
  unsigned long confirmOpened = millis(), lastConfirmFrame = 0;
  renderDoneConfirm(display, cachedJobs[jobIndex], 0);
  unsigned long confirmStart = millis();
  while (millis() - confirmStart < 10000) {  // 10 s without a press = no
    esp_task_wdt_reset();
    soundUpdate();
    PressEvent ev = holdPressUpdate(anyButtonDown());
    if (holdPressActive()) confirmStart = millis();
    if (millis() - lastConfirmFrame >= 60) {
      lastConfirmFrame = millis();
      renderDoneConfirm(display, cachedJobs[jobIndex], lastConfirmFrame - confirmOpened);
    }
    holdPressDrawBar(display);
    if (ev == PRESS_HOLD) {  // no
      playMenuSelectTone();
      return false;
    }
    if (ev == PRESS_TAP) break;  // yes
    delay(30);
  }
  if (millis() - confirmStart >= 10000) return false;

  // Yes! Finish the tone before the network call: nothing services the sound
  // sequencer while the request blocks, so a non-blocking tone would hold its
  // first note until the server answers.
  playMenuSelectToneBlocking();
  soundStop();

  // The plane flies in, then keeps flying round while the server answers
  for (unsigned long st = millis(), e = 0; (e = millis() - st) <= 720; delay(30)) {
    esp_task_wdt_reset();
    renderDoneSending(display, e, "To the poster");
  }
  renderDoneSending(display, 720, "To the poster");
  esp_task_wdt_reset();
  Job doneJob = cachedJobs[jobIndex];
  bool success = markJobComplete(doneJob.id, doneSendingIdle, &display);

  // A tick with confetti and a jingle, or a sad face
  if (success) {
    soundPlay(DONE_TUNE, sizeof(DONE_TUNE) / sizeof(DONE_TUNE[0]));
    for (unsigned long st = millis(), e = 0; (e = millis() - st) < DONE_SUCCESS_MS; delay(30)) {
      esp_task_wdt_reset();
      soundUpdate();
      renderDoneSuccess(display, doneJob, e);
    }
  } else {
    renderDoneFailed(display);
    soundPlay(DONE_FAIL_TUNE, sizeof(DONE_FAIL_TUNE) / sizeof(DONE_FAIL_TUNE[0]));
    for (unsigned long st = millis(); millis() - st < 2500; delay(30)) {
      esp_task_wdt_reset();
      soundUpdate();
    }
  }
  holdPressSwallow();  // a press during the animation isn't a tap on the cards
  return success;
}

// Main Jobs menu handler - called when Jobs is selected from main menu
void handleJobsMenu(SSD1306Wire &display) {
  extern Job cachedJobs[];
  extern int cachedJobCount;
  extern bool anyButtonDown();
  extern void playButtonChirp();

  // Nothing else is drawn while the list is open: no light left on from an
  // announcement it interrupted
  digitalWrite(RGB_LED, LOW);

  // The saved list opens at once and refreshes quietly (config.cpp); with
  // none saved yet, "Looking for jobs" while it loads
  if (jobsListCached) {
    jobsRefreshSoon(true);
  } else {
    renderJobsLoading(display);
    // Fetch jobs from server (the screen keeps animating meanwhile)
    if (!fetchJobs(jobsLoadingIdle, &display)) {
      uiAnimate(display, 2600, jobsFailedFrame, nullptr);
      return;
    }
  }
  // Nothing to show and no one to ask: "All done!"
  if (cachedJobCount == 0 && !canAskForJobs) {
    uiAnimate(display, 2600, jobsEmptyFrame, nullptr);
    return;
  }

  bool canAsk = canAskForJobs;
  int sel = 0;
  uint32_t listSeen = jobsListVersion;
  unsigned long lastInput = millis(), shownAt = millis(), drawnAt = 0;
  while (millis() - lastInput < 30000) {
    esp_task_wdt_reset();
    soundUpdate();
    // The quiet refresh landed: the cards now show it (same card if it's still there)
    jobsRefreshService(true);
    netWorkerPoll(NET_KIND_JOBS);
    if (jobsListVersion != listSeen) {
      listSeen = jobsListVersion;
      canAsk = canAskForJobs;
      if (cachedJobCount == 0 && !canAsk) {
        uiAnimate(display, 2600, jobsEmptyFrame, nullptr);
        return;
      }
      sel = min(sel, cachedJobCount + (canAsk ? 1 : 0));
      drawnAt = 0;
    }
    int askIndex = canAsk ? cachedJobCount : -1;
    int backIndex = cachedJobCount + (canAsk ? 1 : 0);
    int total = backIndex + 1;

    // Tap = next card, hold = pick (counts as soon as the line fills)
    PressEvent ev = holdPressUpdate(anyButtonDown());
    if (holdPressActive()) lastInput = millis();
    if (millis() - drawnAt >= 60) {
      // Redraw for the animation, with the hold line on top in the same frame
      drawnAt = millis();
      renderJobsCards(display, sel, canAsk, drawnAt - shownAt);
      holdPressDrawBar(display, false);
      display.display();
    } else {
      holdPressDrawBar(display);
    }

    if (ev == PRESS_TAP) {
      lastInput = shownAt = millis();
      sel = (sel + 1) % total;
      playButtonChirp();
      drawnAt = 0;
    } else if (ev == PRESS_HOLD) {
      lastInput = millis();
      if (sel == backIndex) {
        playMenuSelectTone();
        return;
      }
      if (sel == askIndex) {
        runAskForJobs(display);
      } else if (runMarkJobDone(display, sel)) {
        // The job now waits for the poster's review and the server stops
        // listing it: drop it from the cards too
        for (int i = sel; i < cachedJobCount - 1; i++) cachedJobs[i] = cachedJobs[i + 1];
        cachedJobCount--;
        if (cachedJobCount == 0 && !canAsk) return;
        if (sel >= cachedJobCount && !canAsk) sel = max(0, cachedJobCount - 1);
      }
      lastInput = shownAt = millis();
      drawnAt = 0;
    }
    delay(20);
  }
}

// ---- Feeding ----
static int lastFeedFullnessBefore = 0;   // set by handleFeedPet, for the bar
static const ToneNote YUM_TUNE[] = {{659, 70}, {0, 50}, {659, 70}, {0, 50}, {784, 90}, {1047, 180}};
static const ToneNote AWW_TUNE[] = {{523, 140}, {415, 140}, {330, 320}};

// Not enough coins: an almost-empty jar wobbles; a bar shows how close you
// are ("120 of 250") beside "Need more coins". Shared by feeding and games.
struct CoinsNeeded { int have; int need; };
static void notEnoughCoinsFrame(SSD1306Wire &display, unsigned long t, void *ctx) {
  const CoinsNeeded &c = *(const CoinsNeeded *)ctx;
  display.clear();
  bool wobble = (t % 1600) < 600;
  int sh = wobble ? (int)(3 * sinf(t / 40.0f)) : 0;
  uiCoinJar(display, 6 + sh, 14, c.have > 0 ? 2 : 0);
  if (wobble && (t / 100) % 2) {
    display.drawLine(2 + sh, 22, 4 + sh, 26);
    display.drawLine(39 + sh, 22, 37 + sh, 26);
  }
  display.setTextAlignment(TEXT_ALIGN_LEFT);
  display.setFont(ArialMT_Plain_16);
  display.drawString(44, 0, "Need more");
  display.drawString(44, 17, "coins");
  float frac = c.need > 0 ? (float)c.have / c.need : 0;
  uiBar(display, 44, 38, 82, 9, frac * min(1.0f, t / 900.0f));
  uiCoin(display, 49, 56);
  display.setFont(ArialMT_Plain_10);
  display.drawString(57, 50, uiCommas(c.have) + " of " + uiCommas(c.need));
  display.display();
}

void showNotEnoughCoins(SSD1306Wire &display, int need, int have) {
  CoinsNeeded c = {have, need};
  soundPlay(AWW_TUNE, sizeof(AWW_TUNE) / sizeof(AWW_TUNE[0]));
  uiAnimate(display, 3000, notEnoughCoinsFrame, &c);
}

// Fed: the food drops in beside the pet, which chomps it down bite by bite
// (its eating animation); hearts float up and the fullness bar fills from
// where it was; "Yum!", the food and what it cost on the right.
struct FedCtx { int foodIndex; int before; int after; };
static void fedFrame(SSD1306Wire &display, unsigned long t, void *ctx) {
  const FedCtx &c = *(const FedCtx *)ctx;
  const FoodOption &option = getFoodOption(c.foodIndex);
  display.clear();
  PetKind kind = currentPetKind();
  const PetSpriteAnim &eat = getPetSpriteAnim(kind, ANIM_EAT);
  const PetSpriteAnim &idle = getPetSpriteAnim(kind, ANIM_DEFAULT);
  const uint8_t *frame = t < 500 ? idle.frames[0]
                       : t < 2300 ? eat.frames[((t - 500) / 150) % eat.frameCount]
                                  : idle.frames[(t / 250) % idle.frameCount];
  const PetSpriteAnim &shown = (t >= 500 && t < 2300) ? eat : idle;
  display.drawXbm(0, 64 - shown.height, shown.width, shown.height, frame);
  // The food drops into the pet's mouth, then it munches it down: held in
  // its mouth, smaller with each bite
  if (t < 2300) {
    int sy = 64 - eat.height;
    if (t < 500) {
      // falling from the top to the mouth
      int my = sy + min((int)PET_MOUTH[kind][1] - 1, eat.height - 9);
      int fy = -16 + (int)((my - 8 + 16) * (long)t / 500);
      uiXbmScaled(display, PET_MOUTH[kind][0] - 8, fy, option.bitmap, 48, 48, 1.0f / 3);
    } else {
      int cols = t < 900 ? 16 : t < 1300 ? 12 : t < 1700 ? 8 : t < 2100 ? 4 : 2;
      drawFoodInMouth(display, c.foodIndex, 0, sy, eat.height, cols);
      if (t > 700 && t < 2200 && (t / 150) % 2) {  // crumbs falling from the mouth
        int mx = PET_MOUTH[kind][0], my = sy + PET_MOUTH[kind][1];
        display.setPixel(mx - 6, min(63, my + 4));
        display.setPixel(mx + 5, min(63, my + 6));
        display.setPixel(mx - 2, min(63, my + 9));
      }
    }
  }
  if (t > 1600)
    for (int k = 0; k < 3; k++) {
      long h = (long)t - 1600 - k * 350;
      if (h < 0 || h > 1500) continue;
      uiHeart(display, 14 + k * 14, 36 - (int)(h / 40));
    }
  display.setTextAlignment(TEXT_ALIGN_LEFT);
  if (t > 600) {
    display.setFont(ArialMT_Plain_16);
    display.drawString(76, 0, "Yum!");
  }
  display.setFont(ArialMT_Plain_10);
  if (t > 900) {
    display.drawString(76, 19, option.name);
    float p = min(1.0f, max(0.0f, ((long)t - 1200) / 1200.0f));
    display.drawString(76, 31, "Full");
    uiBar(display, 100, 33, 27, 8, (c.before + (c.after - c.before) * p) / 100.0f);
  }
  if (t > 1400) {
    uiCoin(display, 81, 55);
    display.drawString(89, 49, "-" + uiCommas(lastFeedCharge));
  }
  display.display();
}

// Couldn't feed for another reason (the coins couldn't be spent): a sad face
static void alreadyFullFrame(SSD1306Wire &display, unsigned long t, void *) {
  display.clear();
  uiFace(display, 22, 30 + (int)(2 * sinf(t / 250.0f)), 17, true);
  display.setTextAlignment(TEXT_ALIGN_LEFT);
  display.setFont(ArialMT_Plain_16);
  display.drawString(48, 6, "So full!");
  display.setFont(ArialMT_Plain_10);
  display.drawString(48, 28, "No room for more.");
  display.drawString(48, 40, "Nothing spent");
  display.display();
}

static void feedFailedFrame(SSD1306Wire &display, unsigned long t, void *) {
  (void)t;
  display.clear();
  uiFace(display, 22, 30, 17, false);
  display.setTextAlignment(TEXT_ALIGN_LEFT);
  display.setFont(ArialMT_Plain_16);
  display.drawString(48, 6, "Oops!");
  display.setFont(ArialMT_Plain_10);
  display.drawString(48, 28, "Couldn't eat");
  display.drawString(48, 40, "Try again soon");
  display.display();
}

// The result of feeding, animated (blocks ~3.5 s; a press skips it)
void renderFeedResult(SSD1306Wire &display, bool success, int foodIndex, bool hadEnoughCoins) {
  extern int getLocalCoins();
  if (success) {
    FedCtx c = {foodIndex, lastFeedFullnessBefore, petStats.fullness};
    soundPlay(YUM_TUNE, sizeof(YUM_TUNE) / sizeof(YUM_TUNE[0]));
    uiAnimate(display, 3600, fedFrame, &c);
  } else if (!hadEnoughCoins) {
    showNotEnoughCoins(display, foodCharge(foodIndex), getLocalCoins());
  } else if (petStats.fullness >= 100) {
    // Nothing to eat for: nothing was spent
    soundPlay(AWW_TUNE, sizeof(AWW_TUNE) / sizeof(AWW_TUNE[0]));
    uiAnimate(display, 2200, alreadyFullFrame, nullptr);
  } else {
    soundPlay(AWW_TUNE, sizeof(AWW_TUNE) / sizeof(AWW_TUNE[0]));
    uiAnimate(display, 2500, feedFailedFrame, nullptr);
  }
}

static void drawFoodIllustration(SSD1306Wire &display, int foodIndex) {
  const int iconY = 2;  // Start at y=2, icon ends at y=50 (2+48), leaves room for text below
  const int iconX = 72; // All food items are 48x48, positioned at x=72 (moved from 80)
  const int iconWidth = 48;
  const int iconHeight = 48;

  const FoodOption& option = getFoodOption(foodIndex);
  display.drawXbm(iconX, iconY, iconWidth, iconHeight, option.bitmap);
}

// The Shop: foods, then hats and accessories (shop.cpp), each cheapest
// first, then Back, down the
// left five rows at a time (the list scrolls with the selection); the
// selected one on a white bar. On the right its 48x48 picture hops when
// picked, then bobs; under it the price with a ₿ coin (foods also show four
// blocks for how filling they are). t = ms since this row was picked.
void renderFoodSelectionMenu(SSD1306Wire &display, int selectedFood, unsigned long t, bool flush) {
  const int items = shopItemCount();
  const int backRow = FOOD_OPTION_COUNT + items;
  const int total = backRow + 1, visible = 5;
  int top = constrain(selectedFood - 2, 0, total - visible);
  display.clear();
  display.setFont(ArialMT_Plain_10);
  display.setTextAlignment(TEXT_ALIGN_LEFT);
  for (int r = 0; r < visible; r++) {
    int i = top + r, y = r * 13;
    bool on = i == selectedFood;
    if (on) display.fillRect(0, y, 62, 12);
    display.setColor(on ? BLACK : WHITE);
    if (i == backRow) {
      display.drawLine(4, y + 6, 8, y + 2);
      display.drawLine(4, y + 6, 8, y + 10);
      display.drawHorizontalLine(4, y + 6, 7);
      display.drawString(15, y, "Back");
    } else if (i >= FOOD_OPTION_COUNT) {
      // A long name ("Ambassador") starts a little further left to fit the bar
      const char *name = shopItemName(i - FOOD_OPTION_COUNT);
      display.drawString(max(1, min(4, 60 - (int)display.getStringWidth(name))), y, name);
    } else {
      display.drawString(4, y, getFoodOption(getFoodIndexAtRow(i)).name);
    }
    display.setColor(WHITE);
  }

  int hop = t < 300 ? (int)(-8 * sinf(t / 300.0f * 3.1416f)) : (int)(1.5f * sinf(t / 220.0f));
  if (selectedFood == backRow) {
    display.setTextAlignment(TEXT_ALIGN_CENTER);
    display.drawString(96, 26, "Back to pet");
  } else if (selectedFood >= FOOD_OPTION_COUNT) {
    drawShopItemPanel(display, selectedFood - FOOD_OPTION_COUNT, hop);
  } else {
    int food = getFoodIndexAtRow(selectedFood);
    const FoodOption &option = getFoodOption(food);
    display.drawXbm(72, hop, 48, 48, option.bitmap);
    uiCoin(display, 74, 57);
    int charge = foodCharge(food);
    display.drawString(81, 51, charge ? uiCommas(charge) : String("Full"));
    int pips = option.fullnessPercent >= 100 ? 4 : option.fullnessPercent >= 50 ? 3
             : option.fullnessPercent >= 25 ? 2 : 1;
    for (int k = 0; k < 4; k++) {
      int px = 108 + k * 5;
      if (k < pips) display.fillRect(px, 53, 4, 7);
      else display.drawRect(px, 53, 4, 7);
    }
  }
  if (flush) display.display();
}


// Same notes and gaps as the old tone()+delay() loops (freq 0 = rest).
static const ToneNote HIGH_SCORE_MELODY[] = {
  {988, 120}, {0, 40}, {1175, 120}, {0, 40}, {1319, 150}, {0, 40}, {1568, 220}, {0, 60},
  {1319, 110}, {0, 30}, {1568, 110}, {0, 30}, {2093, 360}
};
static const ToneNote GAME_OVER_WOMP[] = {
  {392, 200}, {0, 60}, {330, 220}, {0, 60}, {262, 300}, {0, 60}
};

// Played by the game-over screens, which service the sequencer themselves.
// Game sounds play during quiet hours: someone is playing, so they aren't an
// unprompted alert.


// A leaderboard row: the rank and name on the left, cut with "..." to leave
// room for the score on the right (a long name used to run into a 4-digit
// score)
static void leaderboardRow(SSD1306Wire &display, int y, const String &line, int score) {
  String num = String(score);
  int room = 124 - display.getStringWidth(num) - 5 - 4;
  display.setTextAlignment(TEXT_ALIGN_LEFT);
  display.drawString(4, y, uiFitWithDots(display, line, room));
  display.setTextAlignment(TEXT_ALIGN_RIGHT);
  display.drawString(124, y, num);
  display.setTextAlignment(TEXT_ALIGN_LEFT);
}

static void renderLeaderboard(SSD1306Wire &display, const GameScoreResponse &response) {
  display.clear();
  display.setFont(ArialMT_Plain_10);
  display.setTextAlignment(TEXT_ALIGN_CENTER);
  display.drawString(64, 0, "Top Scores");
  display.drawLine(0, 13, 127, 13);

  display.setFont(ArialMT_Plain_10);
  display.setTextAlignment(TEXT_ALIGN_LEFT);

  // Everything on the 64 rows: 5 rows 10 apart, or with your own row below
  // a line, 4 rows 9 apart (before, a 5th row lost its bottom and your row
  // was drawn off the screen)
  int rows = response.hasPersonalEntry ? 4 : 5;
  int pitch = response.hasPersonalEntry ? 9 : 10;
  int y = 13;
  for (int i = 0; i < response.leaderboardCount && i < rows; i++) {
    const LeaderboardEntry &entry = response.leaderboard[i];
    String line = String(entry.rank) + ". ";
    // Every row shows the pet's name, this pet's own too (the server sends
    // it; the pet's own name stands in if it didn't)
    if (entry.petName.length() > 0 && !(entry.isYou && (entry.petName == "Pet" || entry.petName == "You"))) {
      line += entry.petName;
    } else {
      line += entry.isYou && ganamosConfig.petName.length() > 0 ? ganamosConfig.petName : "Pet";
    }
    leaderboardRow(display, y, line, entry.score);
    y += pitch;
  }

  if (response.leaderboardCount == 0 && !response.hasPersonalEntry) {
    display.setTextAlignment(TEXT_ALIGN_CENTER);
    display.drawString(64, 36, "No scores yet");
    display.display();
    return;
  }

  if (response.hasPersonalEntry) {
    y = 51;
    display.drawLine(0, y, 127, y);
    y += 1;
    const LeaderboardEntry &me = response.personalEntry;
    String name = me.petName.length() > 0 && me.petName != "Pet" && me.petName != "You"
                      ? me.petName
                      : (ganamosConfig.petName.length() > 0 ? ganamosConfig.petName : String("Pet"));
    String line = "#" + String(me.rank) + " " + name;
    leaderboardRow(display, y, line, me.score);
  }

  display.display();
}

bool handleFeedPet(int foodIndex) {
  const FoodOption& option = getFoodOption(foodIndex);
  int foodCost = foodCharge(foodIndex);
  if (foodCost <= 0) {
    Serial.println("Already full: not fed, nothing spent");
    return false;
  }
  
  // Check if we have enough coins (use local balance for offline support)
  extern int getLocalCoins();
  int localCoins = getLocalCoins();
  if (localCoins < foodCost) {
    Serial.println("Not enough coins to feed pet! Need " + String(foodCost) + ", have " + String(localCoins));
    return false;
  }
  
  // Spend coins locally (works offline, syncs when online)
  extern bool spendCoinsLocal(int amount, const char* action);
  bool success = spendCoinsLocal(foodCost, "feed");
  
  if (success) {
    lastFeedCharge = foodCost;
    int oldFullness = petStats.fullness;
    lastFeedFullnessBefore = oldFullness;
    int fullnessIncrease = option.fullnessPercent;
    petStats.fullness = min(100, petStats.fullness + fullnessIncrease);
    int actualIncrease = petStats.fullness - oldFullness;
    petStats.lastUpdate = millis(); // Reset entropy timer after feeding
    
    Serial.println("Pet fed with " + String(option.name) + " (" + String(foodCost) + " coins)");
    Serial.println("Fullness increased by " + String(actualIncrease) + " (target +" + String(option.fullnessPercent) + "%), now " + String(petStats.fullness));
    
    // Eat animation (EAT_ANIM_TOTAL_LOOPS chew loops) with the food at the mouth
    eatFoodIndex = foodIndex;
    enterAnimState(ANIM_EAT, millis());
    Serial.println("🍽️ Starting eat animation");
    
    // Save pet stats to flash after feeding
    savePetStats();
    
    return true;
  } else {
    Serial.println("Failed to spend coins for feeding");
    return false;
  }
}

struct FlapDebouncedButton {
  int pin;
  bool lastStable = true;       // HIGH = not pressed (because of pull-up)
  bool lastEdgeState = true;
  unsigned long lastChange = 0;
  unsigned long graceUntil = 0; // press buffer window (ms)
  const unsigned long debounceMs = 25;
  const unsigned long graceMs = 120;

  void begin() {
    pinMode(pin, INPUT_PULLUP);   // IMPORTANT for GPIO0
    lastStable   = digitalRead(pin);
    lastEdgeState = lastStable;
  }

  // Call every frame. Returns true exactly once per press (on the falling edge).
  bool justPressed() {
    bool reading = digitalRead(pin);
    unsigned long now = millis();

    if (reading != lastStable) {          // input changed -> debounce timer
      lastChange = now;
      lastStable = reading;
    }

    // Accept change only if stable for debounceMs
    bool edgeFired = false;
    if (now - lastChange > debounceMs) {
      // Detect falling edge (HIGH -> LOW) = press
      if (lastEdgeState == HIGH && lastStable == LOW) {
        edgeFired = true;
        graceUntil = now + graceMs;       // make it “hard” to miss while rendering
      }
      lastEdgeState = lastStable;
    }

    // Edge fires immediately; additionally, allow a late consumer to “see” it within grace window
    if (edgeFired) return true;
    if (graceUntil && now <= graceUntil) {
      graceUntil = 0;                     // consume buffered press once
      return true;
    }
    return false;
  }
};

void renderInsufficientCoinsForGame(SSD1306Wire &display, int required, int available) {
  showNotEnoughCoins(display, required, available);
}

// ---- Game over and celebrations ----
// Every wait here ends early on a button press, so nobody feels stuck. The
// only part that can't be cut short is sending the score (one web request);
// the screen says so meanwhile.
extern bool anyButtonDown();

// Waits up to `ms` (sound and watchdog serviced), returning true if the button
// was pressed after `minMs`. A press already held when it starts must be let go
// first, so a press from the game doesn't skip the screen.
static bool waitOrPress(unsigned long ms, unsigned long minMs = 400) {
  unsigned long start = millis();
  bool armed = !anyButtonDown();
  while (millis() - start < ms) {
    bool down = anyButtonDown();
    if (!down) armed = true;
    else if (armed && millis() - start >= minMs) {
      while (anyButtonDown()) { esp_task_wdt_reset(); soundUpdate(); delay(10); }
      return true;
    }
    soundUpdate();
    esp_task_wdt_reset();
    delay(10);
  }
  return false;
}

// A small heart (7 x 6)
static void goHeart(SSD1306Wire &display, int x, int y) {
  static const uint8_t ROWS[6] = {0x36, 0x7F, 0x7F, 0x3E, 0x1C, 0x08};
  for (int r = 0; r < 6; r++)
    for (int c = 0; c < 7; c++)
      if (ROWS[r] & (0x40 >> c)) display.setPixel(x + c, y + r);
}

// A twinkle: a plus that grows and shrinks, glints on the diagonals when big
static void goSparkle(SSD1306Wire &display, int x, int y, int size) {
  if (size <= 0) return;
  display.drawHorizontalLine(x - size, y, 2 * size + 1);
  display.drawVerticalLine(x, y - size, 2 * size + 1);
  if (size >= 2) {
    display.setPixel(x - 1, y - 1); display.setPixel(x + 1, y - 1);
    display.setPixel(x - 1, y + 1); display.setPixel(x + 1, y + 1);
  }
}

// Game over: a scoreboard card pops in while hearts drift down behind it;
// the score counts up between two twinkles, then the bottom line shows
static void drawGameOverFrame(SSD1306Wire &display, unsigned long t, int score, const String &bottom) {
  display.clear();
  // Hearts falling behind the card, each at its own pace and column
  for (int i = 0; i < 9; i++) {
    unsigned long period = 1300 + (i * 173) % 600;
    unsigned long lt = (t + (unsigned long)i * 313) % period;
    int x = (i * 29 + 3) % 121;
    int y = (int)(lt * 76 / period) - 8;
    goHeart(display, x, y);
  }
  // The card grows in from its centre
  int g = t < 260 ? (int)(260 - t) / 26 : 0;
  display.setColor(BLACK);
  display.fillRect(14 + g, 6 + g, 100 - 2 * g, 52 - 2 * g);
  display.setColor(WHITE);
  display.drawRect(14 + g, 6 + g, 100 - 2 * g, 52 - 2 * g);
  display.drawRect(15 + g, 7 + g, 98 - 2 * g, 50 - 2 * g);
  if (t >= 260) {
    display.setTextAlignment(TEXT_ALIGN_CENTER);
    display.setFont(ArialMT_Plain_10);
    display.drawString(64, 8, "GAME OVER");
    display.drawHorizontalLine(30, 20, 68);
    long shown = t >= 1050 ? score : t < 350 ? 0 : (long)score * (long)(t - 350) / 700;
    String num = String(shown);
    display.setFont(ArialMT_Plain_24);
    display.drawString(64, 20, num);
    // Twinkles either side of the number, out of step with each other
    int half = display.getStringWidth(String(score)) / 2;
    static const uint8_t SIZES[6] = {0, 1, 2, 3, 2, 1};
    goSparkle(display, 64 - half - 10, 33, SIZES[(t / 110) % 6]);
    goSparkle(display, 64 + half + 10, 33, SIZES[(t / 110 + 3) % 6]);
  }
  if (t >= 1150) {
    display.setFont(ArialMT_Plain_10);
    display.setTextAlignment(TEXT_ALIGN_CENTER);
    display.drawString(64, 44, bottom);
  }
  display.display();
}

// The score goes to the server from the background worker (net_worker.h)
// while the game-over card keeps animating, instead of the screen freezing
// on "Saving score..." until the request returns.
static const unsigned long SCORE_ANSWER_WAIT_MS = 15000;
static uint32_t s_scoreToken = 0;          // the answer the screen is waiting for
static bool s_scoreAnswered = false;
static bool s_scoreSaved = false;
static int s_scoreValue = 0;
static uint8_t s_scoreGame = 0;
static GameScoreResponse *s_scoreOut = nullptr;

static void scoreAnswer(NetBatch *b) {
  // An answer that came after the screen stopped waiting changes nothing
  if (b->token != s_scoreToken || !s_scoreOut || b->count == 0) return;
  s_scoreSaved = gameScoreParseResponse(b->req[0], s_scoreValue, s_scoreGame, *s_scoreOut);
  if (!s_scoreSaved) Serial.printf("Score not saved (HTTP %d)\n", b->req[0].code);
  s_scoreAnswered = true;
}

// The animated game-over card. With `batch` (the score request) it also sends
// the score, and keeps animating until the answer is in (at most
// SCORE_ANSWER_WAIT_MS); returns whether the server took it, with its answer
// in `response`. A request that never went out is queued for the next sync.
static bool playGameOver(SSD1306Wire &display, int score, uint8_t game, const String &bottom,
                         NetBatch *batch, GameScoreResponse &response) {
  soundPlay(GAME_OVER_WOMP, (uint8_t)(sizeof(GAME_OVER_WOMP) / sizeof(GAME_OVER_WOMP[0])), false);
  bool sending = batch != nullptr;
  bool submitted = false;
  if (sending) {
    batch->kind = NET_KIND_SCORE;
    batch->token = ++s_scoreToken;
    batch->onDone = scoreAnswer;
    s_scoreAnswered = s_scoreSaved = false;
    s_scoreValue = score;
    s_scoreGame = game;
    s_scoreOut = &response;
    netWorkerCancel();  // a background sync in progress stops after its current request
  }
  unsigned long start = millis();
  long lastStep = -1;
  while (true) {
    unsigned long t = millis() - start;
    if (sending && !submitted) {
      if (netWorkerSubmit(batch)) {
        submitted = true;
      } else if (!netWorkerBusy()) {
        break;  // no worker: give up on sending now
      }
    }
    if (submitted) netWorkerPoll(NET_KIND_SCORE);
    bool waiting = submitted && !s_scoreAnswered && t < SCORE_ANSWER_WAIT_MS;
    if (sending && !submitted && t >= SCORE_ANSWER_WAIT_MS) break;
    if (t > 1500 && !waiting && !(sending && !submitted)) break;
    digitalWrite(RGB_LED, t < 1500 && (t / 150) % 2 ? HIGH : LOW);
    long step = (long)(t / 40);
    if (step != lastStep) {
      lastStep = step;
      // "Saving score..." with the dots going round while it waits
      String line = bottom;
      if (sending) {
        line = "Saving score";
        for (unsigned long d = 0; d < (t / 300) % 4; d++) line += '.';
      }
      drawGameOverFrame(display, t, score, line);
    }
    soundUpdate();
    esp_task_wdt_reset();
    delay(5);
  }
  digitalWrite(RGB_LED, LOW);
  bool saved = false;
  if (sending) {
    if (!submitted) {
      delete batch;
      Serial.println(F("Score: worker busy; queued for the next sync"));
      queueGameScoreLocal(score, game);
    } else if (s_scoreAnswered) {
      saved = s_scoreSaved;
    } else {
      Serial.println(F("Score: no answer in time"));
    }
    s_scoreOut = nullptr;
    s_scoreToken++;  // a late answer is ignored
  }
  drawGameOverFrame(display, 99999, score, bottom);
  return saved;
}

// Confetti for the celebrations: bits of paper falling and swaying
static void drawConfetti(SSD1306Wire &display, unsigned long t) {
  for (int i = 0; i < 26; i++) {
    unsigned long period = 1400 + (i * 137) % 900;
    unsigned long lt = (t + (unsigned long)i * 211) % period;
    int x = (i * 53 + 7) % 128 + (int)(4 * sinf((lt / 180.0f) + i));
    int y = -4 + (int)(68L * (long)lt / (long)period);
    if ((i % 3) == 0) display.fillRect(x, y, 2, 2);
    else if ((i % 3) == 1) display.drawHorizontalLine(x, y, 3);
    else display.drawVerticalLine(x, y, 3);
  }
}

static void twinkle(SSD1306Wire &display, int x, int y, bool big) {
  display.drawHorizontalLine(x - (big ? 3 : 1), y, big ? 7 : 3);
  display.drawVerticalLine(x, y - (big ? 3 : 1), big ? 7 : 3);
}

// kind: 0 = new high score (#1, a trophy), 1 = top 5 (a medal with the rank),
// 2 = personal best (a star). The icon bounces up on the left with twinkles
// round it, confetti falls, the words sit on the right. Ends early on a press.
static void playCelebration(SSD1306Wire &display, int kind, int score, int rank) {
  soundPlay(HIGH_SCORE_MELODY, (uint8_t)(sizeof(HIGH_SCORE_MELODY) / sizeof(HIGH_SCORE_MELODY[0])), false);
  // Big words that fit beside the icon (about 80 px), the score under them
  const char *l1 = kind == 0 ? "HIGH" : kind == 1 ? "TOP 5!" : "NEW";
  const char *l2 = kind == 0 ? "SCORE!" : kind == 1 ? "" : "BEST!";
  String l3 = kind == 1 ? ("Rank #" + String(rank) + " (" + String(score) + ")") : String(score);
  unsigned long start = millis();
  bool armed = !anyButtonDown();
  long lastStep = -1;
  while (true) {
    unsigned long t = millis() - start;
    if (t > 4200) break;
    bool down = anyButtonDown();
    if (!down) armed = true;
    else if (armed && t > 700) { while (anyButtonDown()) { esp_task_wdt_reset(); delay(10); } break; }
    digitalWrite(RGB_LED, (t / 120) % 2 ? HIGH : LOW);
    long step = (long)(t / 40);
    if (step != lastStep) {
      lastStep = step;
      display.clear();
      drawConfetti(display, t);
      // The icon rises from below with a bounce, then bobs
      int iw = kind == 0 ? TROPHY_W : kind == 1 ? MEDAL_W : STAR_W;
      int ih = kind == 0 ? TROPHY_H : kind == 1 ? MEDAL_H : STAR_H;
      int restY = (64 - ih) / 2;
      int y;
      if (t < 420) {
        float u = t / 420.0f;
        y = restY + (int)((64 - restY) * (1 - u) * (1 - u)) - (int)(8 * sinf(u * 3.14159f));
      } else {
        y = restY + (int)(2 * sinf((t - 420) / 260.0f));
      }
      int ix = 24 - iw / 2;
      display.setColor(BLACK);
      display.fillRect(ix - 2, y - 2, iw + 4, ih + 4);
      display.setColor(WHITE);
      const unsigned char *bmp = kind == 0 ? trophy_xbm : kind == 1 ? medal_xbm : star_xbm;
      display.drawXbm(ix, y, iw, ih, bmp);
      if (kind == 1) {  // the rank on the medal
        display.setColor(BLACK);
        display.setFont(ArialMT_Plain_10);
        display.setTextAlignment(TEXT_ALIGN_CENTER);
        display.drawString(ix + iw / 2, y + 17, String(rank));
        display.setColor(WHITE);
      }
      if (t > 300) {
        twinkle(display, ix - 2, y + 4, (t / 200) % 2);
        twinkle(display, ix + iw + 2, y + 2, (t / 200 + 1) % 2);
        twinkle(display, ix + iw, y + ih - 2, (t / 260) % 2);
      }
      // Words on the right, each popping in
      display.setTextAlignment(TEXT_ALIGN_CENTER);
      int cx = 88;
      int wordsW = 76;
      display.setColor(BLACK);
      display.fillRect(cx - wordsW / 2, 0, wordsW, 64);
      display.setColor(WHITE);
      display.setFont(ArialMT_Plain_16);
      if (t > 250) display.drawString(cx, l2[0] ? 4 : 10, l1);
      if (t > 450 && l2[0]) display.drawString(cx, 22, l2);
      if (t > 700) {
        display.setFont(l3.length() > 8 ? ArialMT_Plain_10 : ArialMT_Plain_16);
        display.drawString(cx, l3.length() > 8 ? 36 : 42, l3);
      }
      display.display();
    }
    soundUpdate();
    esp_task_wdt_reset();
    delay(5);
  }
  digitalWrite(RGB_LED, LOW);
}

// Shared end of every scored game (Flappy, Pickleball solo, Sat Catcher,
// Pong, Sat Fighter):
// +10 happiness for playing, an animated "GAME OVER" with the score, then the
// score goes to that game's leaderboard (queued if offline). A top-5 or
// personal-best score earns +20 more and a celebration (a top-5 one also shows
// the board); a score of 0 never does. Every screen after the score is sent
// can be left with a press. Saves the pet stats; returns the base happiness.
// Solo game difficulty, picked before every solo game but Pickleball: 0 easy,
// 1 medium (how they always played), 2 hard. Room games always play medium,
// so everyone in a room gets the same course.
static uint8_t s_gameDifficulty = 1;
void setGameDifficulty(uint8_t level) { s_gameDifficulty = level > 2 ? 1 : level; }
uint8_t gameDifficulty() { return s_gameDifficulty; }

int finishGameWithScore(SSD1306Wire &display, uint8_t game, int score) {
  // Fainted: games still play, but don't bring it back (only a revive does)
  int happinessIncrease = petFainted() ? 0 : 10;
  Serial.printf("Game %s played! Score: %d Base happiness: +%d\n", petGameApiName(game), score, happinessIncrease);
  int oldHappiness = petStats.happiness;
  petStats.happiness = min(100, petStats.happiness + happinessIncrease);
  Serial.println("Happiness: " + String(oldHappiness) + " → " + String(petStats.happiness));

  // Easy is practice: it cheers the pet up but stays off the leaderboard
  // (medium and hard count the same)
  bool practice = (game == GAME_FLAPPY || game == GAME_SATCATCHER || game == GAME_PONG || game == GAME_SATFIGHTER) &&
                  s_gameDifficulty == 0;
  String happyLine = petFainted() ? String("Revive to cheer up")
                                  : "Happiness +" + String(happinessIncrease) + (practice ? " (Easy)" : "");
  bool canSend = false;
  #ifndef WOKWI_SIMULATOR
  canSend = ganamosConfig.deviceId.length() > 0 && !practice;
  #endif
  // Offline: queued and sent with a later sync (no leaderboard this time)
  NetBatch *scoreBatch = nullptr;
  if (canSend && WiFi.status() != WL_CONNECTED) {
    queueGameScoreLocal(score, game);
  } else if (canSend) {
    scoreBatch = new NetBatch();
    if (!gameScoreAddRequest(*scoreBatch, score, game)) {
      delete scoreBatch;
      scoreBatch = nullptr;
    }
  }
  if (!canSend) Serial.println(practice ? "Easy: not sent to the leaderboard" : "Skipping leaderboard submission - missing deviceId (or simulator)");

  // The announcer's line for this game (pb_cues.h; "" without cues), worked
  // out against the best from before the game; then a higher score is the
  // new best at once, before the server answers (or offline)
  String cueLine = pbCueLine(score, PB_PAUSE_GAME_OVER, display, 94);
  if (!practice) pbBestsNoteScore(game, score);

  GameScoreResponse leaderboardResponse;
  bool leaderboardSuccess = playGameOver(display, score, game, happyLine, scoreBatch, leaderboardResponse);
  // Then the card's bottom line turns to it ("3 to your best!", "NEW BEST!",
  // "120 to pass Player A") for the rest of its time on the screen
  if (cueLine.length()) {
    waitOrPress(900, 200);
    drawGameOverFrame(display, 99999, score, cueLine);
  }

  // What the server's flags mean: isNewHighScore = this score entered the
  // game's top 5 (not necessarily #1); isPersonalBest = beat this pet's best.
  bool scored = score > 0;
  bool topFive = scored && leaderboardSuccess && leaderboardResponse.isNewHighScore;
  bool personalBest = scored && leaderboardSuccess && !topFive && leaderboardResponse.isPersonalBest;

  if (topFive || personalBest) {
    oldHappiness = petStats.happiness;
    if (!petFainted()) petStats.happiness = min(100, petStats.happiness + 20);
    Serial.println("🎉 Bonus! Happiness: " + String(oldHappiness) + " → " + String(petStats.happiness) + " (+20)");
    // A short look at the score first, then the party
    waitOrPress(900, 200);
    int rank = leaderboardResponse.currentScoreRank;
    playCelebration(display, topFive ? (rank == 1 ? 0 : 1) : 2, score, rank);
    // Then the leaderboard (a personal best below the top 5 sees where it stands)
    renderLeaderboard(display, leaderboardResponse);
    waitOrPress(5000);
  } else if (leaderboardSuccess) {
    // Not on the leaderboard this time: "Nice try!", then the leaderboard anyway
    waitOrPress(1500);
    display.clear();
    display.setTextAlignment(TEXT_ALIGN_CENTER);
    display.setFont(ArialMT_Plain_16);
    display.drawString(64, 14, "Nice try!");
    display.setFont(ArialMT_Plain_10);
    display.drawString(64, 38, "Score: " + String(score));
    display.display();
    waitOrPress(1800);
    renderLeaderboard(display, leaderboardResponse);
    waitOrPress(5000);
  } else {
    waitOrPress(2000);
  }

  pbCueEnd();
  savePetStats();
  int batteryPct = getBatteryPercentage();
  renderPet(display, ganamosConfig.btcPrice, ganamosConfig.balance, batteryPct);
  digitalWrite(RGB_LED, LOW);
  return happinessIncrease;
}

void (*roomTurnScoreHook)(int score) = nullptr;


// One Flappy Pet run on the current course (courseRngSeed first). Returns the
// score; no coin cost, happiness or leaderboard (callers handle those).
static int flappyRun(SSD1306Wire &display) {
  Serial.println("Starting Flappy Pet Game!");
  
  // ===== Game constants (tuned for easier start, better progression) =====
  const int PET_X = 25;
  const int PET_SPRITE_HEIGHT = 16;
  const int PET_SPRITE_WIDTH  = 16;
  const float GRAVITY         = 0.25f;   // Reduced from 0.35f - slower falling for better control
  const float FLAP_VELOCITY   = -3.5f;   // Reduced from -6.0f - smaller jump, need multiple clicks to reach top (like Flappy Bird)
  const float MAX_FALL_SPEED  = 5.0f;    // Reduced from 6.5f - slower terminal velocity
  const int   WALL_WIDTH      = 8;
  // Difficulty (setGameDifficulty): how fast the walls come and how soon the
  // harder kinds start. Easy: slow, and never a top-and-bottom pair to
  // squeeze through; hard: fast from the start, and the pairs come early.
  const uint8_t DIFF = s_gameDifficulty;
  const int   WALL_SPACING    = DIFF == 0 ? 130 : 120;
  const float INITIAL_SPEED   = DIFF == 0 ? 0.55f : DIFF == 1 ? 0.9f : 1.3f;
  const float SPEED_INCREASE  = DIFF == 0 ? 0.01f : DIFF == 1 ? 0.025f : 0.035f;
  const float MAX_WALL_SPEED  = DIFF == 0 ? 1.4f : 99.0f;   // easy stays easy
  const int   SINGLE_WALL_START_SCORE = DIFF == 0 ? 20 : DIFF == 1 ? 15 : 8;   // single upper or lower walls
  const int   COMBINED_WALL_START_SCORE = DIFF == 0 ? 100000 : DIFF == 1 ? 30 : 18; // upper+lower pairs
  
// ===== Button init =====
  FlapDebouncedButton flapBtnExternal;
  flapBtnExternal.pin = BUTTON_PIN_EXTERNAL;
  flapBtnExternal.begin();

  FlapDebouncedButton flapBtnPrg;
  flapBtnPrg.pin = BUTTON_PIN_PRG;
  flapBtnPrg.begin();

  // ===== Game state =====
  float petY = 32.0f;
  float petVelocity = 0.0f;
  int   score = 0;
  float wallSpeed = INITIAL_SPEED;
  unsigned long lastFrameTime = millis();
  bool gameOver = false;
  
    // Ready screen (non-blocking release; don’t hold PRG to auto-flap)
  display.clear();
  bool cueShown;
  if (pbTargetDraw(display, "Press to flap!", true)) {
    // A top score to aim for (pb_cues.h), as long as the "Your best" line
    cueShown = true;
  } else {
    display.setFont(ArialMT_Plain_16);
    display.setTextAlignment(TEXT_ALIGN_CENTER);
    display.drawString(64, 20, "Ready?");
    display.setFont(ArialMT_Plain_10);
    display.drawString(64, 40, "Press to flap!");
    // "Your best: 24" above it on a run with cues (a little longer to read it)
    cueShown = pbCueDrawLine(display, 0, PB_PAUSE_READY, 4);
  }
  display.display();
  delay(cueShown ? 1400 : 800);

  // Ensure the first press after ready is counted once
  // (call once here to clear any residual edge)
  (void)flapBtnExternal.justPressed();
  (void)flapBtnPrg.justPressed();

  // ===== Walls init - Single lower wall only (top walls added after score >= 20) =====
  struct Wall { 
    float x; 
    int wallHeight;  // Height of lower wall (from bottom)
    int topWallHeight;  // Height of top wall (from top) - 0 means no top wall
    bool passed; 
  };
  Wall walls[4];
  for (int i = 0; i < 4; i++) {
    walls[i].x = 128 + (i * WALL_SPACING);
    // Wall height varies - start very easy, get gradually harder
    // Pet starts at y=32, sprite height=16, so pet bottom is at y=48
    // Screen is 64 pixels tall
    // Wall height determines how much clearance: lower wall = easier to clear
    // Wall top Y = 64 - wallHeight, so wallHeight=12 means wall top at y=52 (pet clears by 4px)
    if (i == 0) {
      walls[i].wallHeight = 12;  // First wall: very low (12px) - wall top at y=52, pet at y=48 clears easily
      walls[i].topWallHeight = 0;  // No top wall initially
    } else if (i == 1) {
      walls[i].wallHeight = courseRandom(12, 18);  // Second wall: 12-17px (still easy)
      walls[i].topWallHeight = 0;  // No top wall initially
    } else if (i == 2) {
      walls[i].wallHeight = courseRandom(15, 22);  // Third wall: 15-21px (medium)
      walls[i].topWallHeight = 0;  // No top wall initially
    } else {
      walls[i].wallHeight = courseRandom(18, 28);  // Later walls: 18-27px (harder but jumpable)
      walls[i].topWallHeight = 0;  // No top wall initially
    }
    walls[i].passed = false;
  }
  
  // ===== Main loop =====
  while (!gameOver) {
    unsigned long now = millis();
    float deltaTime = (now - lastFrameTime) / 16.6667f;   // ~frames
    if (deltaTime < 0.25f) deltaTime = 0.25f;             // guard slow clocks
    if (deltaTime > 2.0f)  deltaTime = 2.0f;              // guard hiccups
    lastFrameTime = now;

    // ---- INPUT FIRST (edge + grace) ----
    if (flapBtnExternal.justPressed() || flapBtnPrg.justPressed()) {
      petVelocity = FLAP_VELOCITY;                        // immediate impulse
    }

    // ---- PHYSICS ----
    petVelocity += GRAVITY * deltaTime;
    if (petVelocity >  MAX_FALL_SPEED) petVelocity =  MAX_FALL_SPEED;
    if (petVelocity < -MAX_FALL_SPEED) petVelocity = -MAX_FALL_SPEED;

    petY += petVelocity * deltaTime;

    // Clamp for drawing (not a death at edges)
    if (petY < -8) petY = -8;                             // allow small overshoot
    if (petY > 64 - PET_SPRITE_HEIGHT + 8) petY = 64 - PET_SPRITE_HEIGHT + 8;

    // ---- WALLS / SCORING (same as yours) ----
    for (int i = 0; i < 4; i++) {
      walls[i].x -= wallSpeed * deltaTime;

      if (!walls[i].passed && walls[i].x + WALL_WIDTH < PET_X) {
        walls[i].passed = true;
        score++;
        wallSpeed = min(MAX_WALL_SPEED, wallSpeed + SPEED_INCREASE);
      }

      if (walls[i].x + WALL_WIDTH < 0) {
        float rightmostX = walls[0].x;
        for (int j = 1; j < 4; j++) rightmostX = max(rightmostX, walls[j].x);
        walls[i].x = rightmostX + WALL_SPACING;
        // Progressive difficulty: walls get taller as score increases
        int maxHeight = min(DIFF == 0 ? 24 : 30, 18 + (score / 2));
        int minHeight = max(10, 12 - (score / 8));
        
        if (score < SINGLE_WALL_START_SCORE) {
          // Early game: lower walls only
          walls[i].wallHeight = courseRandom(minHeight, maxHeight + 1);
          walls[i].topWallHeight = 0;
        }
        else if (score < COMBINED_WALL_START_SCORE) {
          // Mid game (15-29): mix of upper-only and lower-only walls
          bool upperOnly = courseRandom(0, 2) == 0; // 50% chance
          if (upperOnly) {
            walls[i].wallHeight = 0; // No lower wall
            walls[i].topWallHeight = courseRandom(12, 24); // Upper wall only
          } else {
            walls[i].wallHeight = courseRandom(minHeight, maxHeight + 1); // Lower wall only
            walls[i].topWallHeight = 0; // No upper wall
          }
        }
        else {
          // Late game (30+): combined upper+lower walls
          // Screen is 64px, pet is 16px, so gap needs to be at least 20px for playability
          const int MIN_GAP = DIFF == 2 ? 36 : 40;  // Minimum gap size (comfortable for 16px pet)
          const int MAX_WALL_HEIGHT = 18;  // Max height for each wall
          
          // First, decide the gap size (28-36 pixels)
          int gapSize = courseRandom(MIN_GAP, MIN_GAP + 8);
          
          // Then allocate remaining space to walls
          int availableForWalls = 64 - gapSize;  // e.g., 64 - 30 = 34 pixels for both walls
          
          // Split available space between top and bottom walls
          int bottomWallMax = min(MAX_WALL_HEIGHT, availableForWalls / 2);
          int topWallMax = min(MAX_WALL_HEIGHT, availableForWalls / 2);
          
          walls[i].wallHeight = courseRandom(8, bottomWallMax + 1);  // Bottom wall
          walls[i].topWallHeight = courseRandom(6, topWallMax + 1);  // Top wall
        }
        
        walls[i].passed = false;
      }
    }

    // ---- COLLISION - Check both lower wall and top wall (if present) ----
    int petLeft = PET_X, petRight = PET_X + PET_SPRITE_WIDTH;
    int petTop = (int)petY, petBottom = (int)petY + PET_SPRITE_HEIGHT;

    for (int i = 0; i < 4; i++) {
      int wallLeft = (int)walls[i].x;
      int wallRight = wallLeft + WALL_WIDTH;
      
      // Check horizontal overlap
      if (petRight > wallLeft && petLeft < wallRight) {
        // Check lower wall collision (if lower wall exists)
        if (walls[i].wallHeight > 0) {
          int lowerWallTop = 64 - walls[i].wallHeight;  // Wall starts from bottom, extends upward
          if (petBottom > lowerWallTop) {  // Pet's bottom overlaps with lower wall top
            gameOver = true;
            break;
          }
        }
        
        // Check top wall collision (if top wall exists)
        if (walls[i].topWallHeight > 0) {
          int topWallBottom = walls[i].topWallHeight;  // Top wall extends from top (y=0) downward
          if (petTop < topWallBottom) {  // Pet's top overlaps with top wall bottom
            gameOver = true;
            break;
          }
        }
      }
    }
    if (gameOver) break;

    // ---- RENDER - Draw lower walls and top walls (if present) ----
    display.clear();
    for (int i = 0; i < 4; i++) {
      int wallX = (int)walls[i].x;
      if (wallX >= -WALL_WIDTH && wallX < 128) {
        // Draw lower wall from bottom upward (wall extends from y = 64 - wallHeight to y = 64)
        int wallTopY = 64 - walls[i].wallHeight;
        display.fillRect(wallX, wallTopY, WALL_WIDTH, walls[i].wallHeight);
        
        // Draw top wall if present (wall extends from y = 0 to y = topWallHeight)
        if (walls[i].topWallHeight > 0) {
          display.fillRect(wallX, 0, WALL_WIDTH, walls[i].topWallHeight);
        }
      }
    }

    // Always use cat sprite in game regardless of pet type
    // Use dedicated 16x16 game character (same for all pet types)
    const uint8_t* petSprite = game_character_bitmap;
    int drawY = (int)petY;
    if (drawY < 0) drawY = 0;
    if (drawY + PET_SPRITE_HEIGHT > 64) drawY = 64 - PET_SPRITE_HEIGHT;
    display.drawXbm(PET_X, drawY, PET_SPRITE_WIDTH, PET_SPRITE_HEIGHT, petSprite);

    // Close to the best: twinkles round the pet; past it: the crown on its
    // head (its head is rows 3-14, centred 12 px in). Under the score, which
    // is drawn after them.
    pbCueScore(score);
    pbCueSparkles(display, PET_X, drawY + 3, PET_SPRITE_WIDTH, 12, PB_AROUND, 12);
    pbCueCrown(display, PET_X + 12, drawY + 2, false);

    display.setFont(ArialMT_Plain_10);
    display.setTextAlignment(TEXT_ALIGN_LEFT);
    display.drawString(0, 0, "Score: " + String(score));
    pbCueFlash(display);
    display.display();

    soundUpdate();        // a note left playing must still end
    if (roomTurnScoreHook) roomTurnScoreHook(score);
    esp_task_wdt_reset(); // Feed watchdog during game loop
    delay(16); // ~60 FPS
  }
  
  return score;
}

int handleLightningGame(SSD1306Wire &display) {
  extern GanamosConfig ganamosConfig;
  extern int getLocalCoins();
  extern void setLocalCoins(int coins);
  
  // Check if we have enough coins for game (use local balance)
  int localCoins = getLocalCoins();
  if (localCoins < ganamosConfig.gameCost) {
    Serial.println("Not enough coins to play game! Need " + String(ganamosConfig.gameCost) + ", have " + String(localCoins));
    
    // Show error screen to user
    renderInsufficientCoinsForGame(display, ganamosConfig.gameCost, localCoins);
    
    return 0;
  }
  
  // Spend coins locally (offline-first)
  extern bool spendCoinsLocal(int amount, const char* action);
  Serial.println("Spending " + String(ganamosConfig.gameCost) + " coins to play game (current coins: " + String(localCoins) + ")");
  if (!spendCoinsLocal(ganamosConfig.gameCost, "game")) {
    Serial.println("Failed to spend coins locally");
    return 0;
  }
  
  courseRngSeed(0);  // solo: a fresh course
  pbCueBegin(GAME_FLAPPY);
  int score = flappyRun(display);
  return finishGameWithScore(display, GAME_FLAPPY, score);
}

// One round before the pet is set up: easy, free, and the score goes nowhere
int playFlappyPractice(SSD1306Wire &display) {
  courseRngSeed(0);
  uint8_t was = s_gameDifficulty;
  s_gameDifficulty = 0;
  int score = flappyRun(display);
  s_gameDifficulty = was;
  return score;
}

int playFlappyRoomTurn(SSD1306Wire &display, uint32_t seed) {
  courseRngSeed(seed);  // same course as everyone else in the room
  uint8_t was = s_gameDifficulty;
  s_gameDifficulty = 1;  // rooms always play medium
  int score = flappyRun(display);
  s_gameDifficulty = was;
  return score;
}

static bool anyButtonDownForGame() {
  return digitalRead(BUTTON_PIN_EXTERNAL) == LOW || digitalRead(BUTTON_PIN_PRG) == LOW;
}

// ============================================================================
// Sat Catcher
// The pet walks along the ground and turns around on every tap. Sats and
// skulls fall from the sky: catch sats (+1), dodge skulls (3 lives). Things
// fall faster and more often as the score climbs. Costs a game like Flappy.
// ============================================================================

static const ToneNote SC_CATCH[] = {{1568, 45}, {2093, 70}};
static const ToneNote SC_HIT[]   = {{196, 90}, {147, 140}};

// 7x6 heart for the lives counter
static const unsigned char SC_HEART[] PROGMEM = {0x36, 0x7F, 0x7F, 0x3E, 0x1C, 0x08};
// 8x8 skull: the things to dodge. A round rock looked too much like a coin.
static const unsigned char SC_SKULL[] PROGMEM = {0x7E, 0xFF, 0x99, 0x99, 0xFF, 0x66, 0x3C, 0x54};

// One Sat Catcher run on the current course (courseRngSeed first). Returns
// the score; no coin cost, happiness or leaderboard.
static int satCatcherRun(SSD1306Wire &display, bool sharedCourse) {
  Serial.println(F("Starting Sat Catcher"));

  const int GROUND_Y = 62;             // ground line
  const int PET_W = 16, PET_H = 16;
  const int PET_Y = GROUND_Y - PET_H;  // pet stands on the ground
  const int ITEM = 8;                  // sats and skulls are 8x8
  const int MAX_ITEMS = 6;
  const unsigned long FRAME_MS = 30;

  struct Item { float x, y; bool active, rock; };
  Item items[MAX_ITEMS] = {};

  DebouncedButton bExt, bPrg;
  debounceInit(bExt, BUTTON_PIN_EXTERNAL);
  debounceInit(bPrg, BUTTON_PIN_PRG);

  // A top score to aim for first (pb_cues.h; a press skips it), then the tips
  pbTargetCard(display, "Get ready...");
  display.clear();
  display.setTextAlignment(TEXT_ALIGN_CENTER);
  display.setFont(ArialMT_Plain_16);
  display.drawString(64, 4, "Sat Catcher");
  display.setFont(ArialMT_Plain_10);
  display.drawString(64, 26, "Tap to turn around");
  display.drawString(64, 39, "Catch sats, dodge skulls");
  if (!pbTargetDrawTipsLine(display, 52)) pbCueDrawLine(display, 0, PB_PAUSE_READY, 52);
  display.display();
  for (unsigned long t = millis(); millis() - t < 1800;) {
    esp_task_wdt_reset();
    soundUpdate();
    delay(20);
  }
  // A press held from the menu doesn't count as the first tap
  debounceInit(bExt, BUTTON_PIN_EXTERNAL);
  debounceInit(bPrg, BUTTON_PIN_PRG);

  float petX = 56;
  int dir = 1;
  int score = 0;
  int lives = 3;
  unsigned long hurtUntil = 0;   // brief blink after a rock hit
  unsigned long caughtAt = 0;    // last catch: the HUD coin spins and the score jumps
  // "+1" pops up where a sat was caught and floats up for a moment
  const int MAX_POPS = 4;
  const unsigned long POP_MS = 650;
  struct Pop { int x, y; unsigned long at; bool on; };
  Pop pops[MAX_POPS] = {};
  unsigned long nextSpawn = millis() + 600;
  unsigned long lastFrame = millis();
  int spawned = 0;  // items dropped so far (shared-course difficulty)

  while (lives > 0) {
    unsigned long now = millis();
    if (now - lastFrame < FRAME_MS) {
      soundUpdate();
      delay(2);
      continue;
    }
    lastFrame = now;
    esp_task_wdt_reset();
    soundUpdate();
    if (roomTurnScoreHook) roomTurnScoreHook(score);

    // Input: one turn per press (either button)
    bool pressed = (debounceUpdate(bExt, now) == 1) | (debounceUpdate(bPrg, now) == 1);
    if (pressed) dir = -dir;

    // Difficulty ramps with the score. On a shared (room) course it ramps with
    // the number of items dropped instead, so every player gets the same
    // sequence of sats and rocks at the same pace whatever they catch.
    float level = sharedCourse ? spawned * 0.6f : (float)score;
    float petSpeed  = min(2.8f, 1.5f + level * 0.04f);
    float fallSpeed = min(2.2f, 0.8f + level * 0.04f);
    unsigned long spawnMs = (unsigned long)max(320, 950 - (int)(level * 18));
    int rockChance = min(45, 22 + (int)level);
    // Difficulty (solo only; a room course is always medium): easy drops
    // slower and further apart with fewer rocks, hard faster and closer
    if (!sharedCourse && s_gameDifficulty == 0) {
      fallSpeed *= 0.65f;
      spawnMs = spawnMs * 3 / 2;
      rockChance = max(10, rockChance - 10);
    } else if (!sharedCourse && s_gameDifficulty == 2) {
      fallSpeed = min(2.8f, fallSpeed * 1.3f);
      spawnMs = max(260UL, spawnMs * 3 / 4);
      rockChance = min(50, rockChance + 6);
      petSpeed = min(3.2f, petSpeed * 1.1f);
    }

    petX += dir * petSpeed;
    if (petX <= 0) { petX = 0; dir = 1; }
    if (petX >= 128 - PET_W) { petX = 128 - PET_W; dir = -1; }

    if ((long)(now - nextSpawn) >= 0) {
      for (int i = 0; i < MAX_ITEMS; i++) {
        if (!items[i].active) {
          items[i].active = true;
          items[i].rock = courseRandom(0, 100) < rockChance;
          items[i].x = courseRandom(0, 128 - ITEM);
          spawned++;
          items[i].y = 12 - ITEM;
          break;
        }
      }
      nextSpawn = now + spawnMs;
    }

    for (int i = 0; i < MAX_ITEMS; i++) {
      Item &it = items[i];
      if (!it.active) continue;
      it.y += fallSpeed * (it.rock ? 1.15f : 1.0f);
      // Catch / hit: boxes overlap, 2 px forgiveness on the pet's edges
      bool overlap = it.x + ITEM > petX + 2 && it.x < petX + PET_W - 2 &&
                     it.y + ITEM > PET_Y + 3 && it.y < PET_Y + PET_H;
      if (overlap) {
        it.active = false;
        if (it.rock) {
          if ((long)(now - hurtUntil) >= 0) {   // no double hits while blinking
            lives--;
            hurtUntil = now + 900;
            soundPlay(SC_HIT, 2, false);
          }
        } else {
          score++;
          caughtAt = now;
          soundPlay(SC_CATCH, 2, false);
          int slot = 0;  // reuse the oldest popup if all are showing
          for (int p = 0; p < MAX_POPS; p++) {
            if (!pops[p].on) { slot = p; break; }
            if (pops[p].at < pops[slot].at) slot = p;
          }
          pops[slot] = {(int)it.x + ITEM / 2, PET_Y - 2, now, true};
        }
      } else if (it.y > GROUND_Y) {
        it.active = false;  // landed
      }
    }

    // Draw
    display.clear();
    // Score: a coin with a big readable count beside it. On a catch the coin
    // spins and the number hops up a pixel so the change is easy to see.
    bool justCaught = caughtAt && now - caughtAt < 300;
    // (Never drawn above y = 0: the display library drops the top 8 rows of a
    // glyph drawn at a negative y, which cut the digits in half before 0.1.30.)
    display.drawXbm(0, 6, 8, 8, bitcoin_spin_frames[justCaught ? (now / 60) % 4 : 0]);
    display.setFont(ArialMT_Plain_16);
    display.setTextAlignment(TEXT_ALIGN_LEFT);
    display.drawString(11, justCaught ? 0 : 1, String(score));
    display.setFont(ArialMT_Plain_10);
    display.setTextAlignment(TEXT_ALIGN_CENTER);
    for (int p = 0; p < MAX_POPS; p++) {
      if (!pops[p].on) continue;
      unsigned long age = now - pops[p].at;
      if (age >= POP_MS) { pops[p].on = false; continue; }
      int px = constrain(pops[p].x, 8, 120);
      display.drawString(px, pops[p].y - 12 - (int)(age * 16 / POP_MS), "+1");
    }
    display.setTextAlignment(TEXT_ALIGN_LEFT);
    for (int l = 0; l < lives; l++) display.drawXbm(120 - l * 9, 2, 7, 6, SC_HEART);
    display.drawLine(0, GROUND_Y + 1, 127, GROUND_Y + 1);

    for (int i = 0; i < MAX_ITEMS; i++) {
      const Item &it = items[i];
      if (!it.active) continue;
      if (it.rock) display.drawXbm((int)it.x, (int)it.y, 8, 8, SC_SKULL);
      else display.drawXbm((int)it.x, (int)it.y, 8, 8, bitcoin_spin_frames[(now / 120 + i) % 4]);
    }

    // Pet, facing the way it walks; blinks after a hit
    bool visible = (long)(now - hurtUntil) >= 0 || ((now / 90) % 2);
    if (visible) {
      int px = (int)petX;
      for (int y = 0; y < PET_H; y++) {
        for (int x = 0; x < PET_W; x++) {
          int sx = dir > 0 ? x : PET_W - 1 - x;
          if ((pgm_read_byte(game_character_bitmap + y * 2 + (sx >> 3)) >> (sx & 7)) & 1) {
            display.setPixel(px + x, PET_Y + y);
          }
        }
      }
    }
    // Close to the best: twinkles beside the pet (low, off the path of what
    // falls onto it); past it: the crown on its head (head centred 12 px in,
    // 4 px when it faces left)
    pbCueScore(score);
    pbCueSparkles(display, (int)petX, PET_Y + 6, PET_W, 9, PB_AROUND, PET_Y);
    pbCueCrown(display, (int)petX + (dir > 0 ? 12 : 4), PET_Y + 2, false);
    pbCueFlash(display);
    display.display();
  }

  // Let the last hit sound finish, and don't carry a held press onward
  while (soundBusy() || anyButtonDownForGame()) {
    esp_task_wdt_reset();
    soundUpdate();
    delay(10);
  }
  Serial.printf("Sat Catcher over: %d sats\n", score);
  return score;
}

int handleSatCatcherGame(SSD1306Wire &display) {
  extern GanamosConfig ganamosConfig;
  extern int getLocalCoins();
  int localCoins = getLocalCoins();
  if (localCoins < ganamosConfig.gameCost) {
    renderInsufficientCoinsForGame(display, ganamosConfig.gameCost, localCoins);
    return 0;
  }
  extern bool spendCoinsLocal(int amount, const char* action);
  if (!spendCoinsLocal(ganamosConfig.gameCost, "game")) return 0;
  courseRngSeed(0);  // solo: a fresh course
  pbCueBegin(GAME_SATCATCHER);
  int score = satCatcherRun(display, false);
  return finishGameWithScore(display, GAME_SATCATCHER, score);
}

// A practice round before the pet is set up (the egg's Play card): any of
// the three games, easy, free, nothing saved. Ends on the same animated
// game-over card as a real game. Returns the score, or -1 if no round was
// played (Pickleball left before the rally started).
int playSetupPracticeGame(SSD1306Wire &display, uint8_t game) {
  extern int handlePickleballPractice(SSD1306Wire &display, bool showDemo, int *streak, bool *started, bool finish);
  uint8_t was = s_gameDifficulty;
  s_gameDifficulty = 0;
  int score = 0;
  if (game == GAME_PICKLEBALL) {
    bool started = false;
    handlePickleballPractice(display, true, &score, &started, false);  // its own game-over is skipped
    if (!started) score = -1;
  } else if (game == GAME_SATCATCHER) {
    courseRngSeed(0);
    score = satCatcherRun(display, false);
  } else {
    courseRngSeed(0);
    score = flappyRun(display);
  }
  s_gameDifficulty = was;
  if (score < 0) return -1;
  GameScoreResponse unused;
  playGameOver(display, score, game, "Practice round", nullptr, unused);
  waitOrPress(1500);
  return score;
}

int playSatCatcherRoomTurn(SSD1306Wire &display, uint32_t seed) {
  courseRngSeed(seed);
  return satCatcherRun(display, true);
}

// Pet stats persistence (single checksummed NVS record)
static constexpr uint32_t PET_STATE_MAGIC = 0x50545632; // "PTV2"
static constexpr uint16_t PET_STATE_VERSION = 2;

struct PetStateV2 {
  uint32_t magic;
  uint16_t version;
  int16_t happiness;
  int16_t fullness;
  uint32_t savedEpoch;
  uint32_t checksum;
};

static uint32_t petStateChecksum(const PetStateV2& state) {
  const uint8_t* bytes = reinterpret_cast<const uint8_t*>(&state);
  uint32_t hash = 2166136261UL;
  for (size_t i = 0; i < sizeof(state) - sizeof(state.checksum); ++i) {
    hash ^= bytes[i];
    hash *= 16777619UL;
  }
  return hash;
}

void loadPetStats() {
  extern Preferences preferences;
  preferences.begin("satoshi-pet", true);

  PetStateV2 state = {};
  const size_t stateLength = preferences.getBytesLength("petStateV2");
  const bool validState = stateLength == sizeof(state) &&
                          preferences.getBytes("petStateV2", &state, sizeof(state)) == sizeof(state) &&
                          state.magic == PET_STATE_MAGIC &&
                          state.version == PET_STATE_VERSION &&
                          state.happiness >= 0 && state.happiness <= 100 &&
                          state.fullness >= 0 && state.fullness <= 100 &&
                          state.checksum == petStateChecksum(state);

  uint32_t lastSaveEpoch = 0;
  if (validState) {
    petStats.happiness = state.happiness;
    petStats.fullness = state.fullness;
    lastSaveEpoch = state.savedEpoch;
  } else if (stateLength == 0) {
    // One-time migration from the original independent keys.
    petStats.happiness = constrain(preferences.getInt("happiness", 50), 0, 100);
    petStats.fullness = constrain(preferences.getInt("fullness", 50), 0, 100);
    lastSaveEpoch = (uint32_t)preferences.getULong("lastSaveEpoch", 0);
  } else {
    // A partial/corrupt state must not create impossible pet values.
    petStats.happiness = 50;
    petStats.fullness = 50;
    Serial.println("Pet stats: corrupt state rejected; using safe defaults");
  }

  preferences.end();

  // Remember the saved epoch; the offline gap is applied once the wall clock
  // is valid (usually shortly after NTP sync, see updatePetStats()).
  petBaseEpoch = (lastSaveEpoch > (uint32_t)MIN_VALID_EPOCH) ? lastSaveEpoch : 0;
  petBaseMillis = millis();
  offlineDecayPending = petBaseEpoch != 0;

  Serial.println("Loaded pet stats: happiness " + String(petStats.happiness) +
                 ", fullness " + String(petStats.fullness) +
                 ", saved at " + String((unsigned long)lastSaveEpoch));

  bool needSave = !validState;
  if (tryApplyOfflineDecay()) needSave = true;
  if (offlineDecayPending) {
    Serial.println("Pet stats: clock not synced yet - offline decay deferred");
  }
  if (needSave) savePetStats();
}

void savePetStats() {
  extern Preferences preferences;

  // Real time when known; otherwise the loaded epoch advanced by uptime, so an
  // unsynced clock never erases the saved timestamp.
  const uint32_t epoch = accountedEpoch();

  PetStateV2 state = {};
  state.magic = PET_STATE_MAGIC;
  state.version = PET_STATE_VERSION;
  state.happiness = constrain(petStats.happiness, 0, 100);
  state.fullness = constrain(petStats.fullness, 0, 100);
  state.savedEpoch = epoch;
  state.checksum = petStateChecksum(state);

  preferences.begin("satoshi-pet", false);
  const size_t written = preferences.putBytes("petStateV2", &state, sizeof(state));
  preferences.end();

  if (written != sizeof(state)) Serial.println("Pet stats: incomplete NVS write");
  
  Serial.println("Saved pet stats: happiness " + String(petStats.happiness) +
                 ", fullness " + String(petStats.fullness) +
                 ", epoch " + String((unsigned long)epoch));
}

void applyTimeBasedDecay() {
  updatePetStats(0, 0);
}

// The steak reads as food at a glance, whatever the pet eats day to day
static const unsigned char *onbFoodBitmap() { return steak_bitmap; }

// ===== Onboarding: three animated "how it works" screens =====
// Left: a looping picture (~60 px). Right: three short lines in the 16 px
// font, centred in the text column. Three dots under the text show the step.
// Drawn every frame (ANIMATED_FRAME_MS) from the loop; never blocks.
static const int ONB_TEXT_CX = 95;  // centre of the text column (x 62..128)

// A small coin: ring with a "B" stroke, or squashed edge-on as it flips
static void onbCoin(SSD1306Wire &display, int cx, int cy, int phase) {
  static const int8_t HALF_W[4] = {4, 3, 1, 3};
  int hw = HALF_W[phase & 3];
  if (hw <= 1) {
    display.drawVerticalLine(cx, cy - 4, 9);
    return;
  }
  for (int dy = -4; dy <= 4; dy++) {
    int w = (hw * (int)(sqrtf(16.0f - dy * dy) + 0.5f)) / 4;
    display.setPixel(cx - w, cy + dy);
    display.setPixel(cx + w, cy + dy);
  }
  display.drawHorizontalLine(cx - hw / 2, cy - 4, hw + 1);
  display.drawHorizontalLine(cx - hw / 2, cy + 4, hw + 1);
  if (hw >= 3) display.drawVerticalLine(cx, cy - 2, 5);
}

static void onbHeart(SSD1306Wire &display, int x, int y) {
  // 7x6 heart
  static const uint8_t ROWS[6] = {0x36, 0x7F, 0x7F, 0x3E, 0x1C, 0x08};
  for (int r = 0; r < 6; r++)
    for (int c = 0; c < 7; c++)
      if (ROWS[r] & (0x40 >> c)) display.setPixel(x + c, y + r);
}

// 1. Earn: the job chest rattles, bursts open and coins fly out
static void onbDrawEarn(SSD1306Wire &display, unsigned long t) {
  const unsigned long LOOP = 2600;
  unsigned long u = t % LOOP;
  int cx = 8, cy = 26;
  const unsigned char *chest = chest_closed;
  if (u < 700) {
    if ((u / 90) % 2 && u > 250) cx += ((u / 180) % 2) ? 1 : -1;  // rattle
  } else if (u < 780) chest = chest_ajar1;
  else if (u < 860) chest = chest_ajar2;
  else chest = chest_open;
  display.drawXbm(cx, cy, CHEST_W, CHEST_H, chest);

  if (u >= 820) {
    // Three coins arc out of the chest, then hang spinning above it
    static const int8_t TX[3] = {-14, 0, 14}, TY[3] = {10, 4, 10};
    for (int k = 0; k < 3; k++) {
      long s = (long)u - 820 - k * 90;
      if (s < 0) continue;
      float p = s > 420 ? 1.0f : s / 420.0f;
      int x = 30 + (int)(TX[k] * p);
      int y = 36 - (int)((36 - TY[k]) * (1.0f - (1.0f - p) * (1.0f - p)));
      if (s > 420) y += ((s / 200) + k) % 2;  // bob
      onbCoin(display, x, y, (int)((s / 110) + k));
    }
    // Sparkles at the lid
    if (u < 1400) {
      int r = 2 + (int)((u - 820) / 150);
      display.setPixel(30 - r - 6, 22 - r);
      display.setPixel(30 + r + 6, 22 - r);
    }
  }
}

// 2. Eat: a treat drops in and gets eaten, chomp by chomp
static void onbDrawEat(SSD1306Wire &display, unsigned long t) {
  const unsigned long LOOP = 3200;
  unsigned long u = t % LOOP;
  const int fx = 6, fy = 10;
  // Drop in with one small bounce
  int y = fy;
  if (u < 300) y = fy - 40 + (int)(u * 40 / 300);
  else if (u < 450) y = fy - (int)(4.0f * sinf((u - 300) / 150.0f * 3.14159f));
  display.drawXbm(fx, y, 48, 48, onbFoodBitmap());
  // Three bites out of the right side, then crumbs, then gone
  static const unsigned long BITE_AT[3] = {1000, 1450, 1900};
  static const int8_t BX[3] = {50, 38, 26}, BY[3] = {18, 30, 22};
  display.setColor(BLACK);
  for (int k = 0; k < 3; k++)
    if (u >= BITE_AT[k]) display.fillCircle(fx + BX[k], fy + BY[k], 12);
  if (u >= 2350) display.fillRect(fx, fy - 2, 50, 52);  // last bite: all gone
  display.setColor(WHITE);
  for (int k = 0; k < 3; k++) {
    if (u < BITE_AT[k] || u >= BITE_AT[k] + 400) continue;
    unsigned long c = u - BITE_AT[k];
    int cx = fx + BX[k] - 12, cy = fy + BY[k] + 6 + (int)(c / 25);
    display.setPixel(cx, cy);
    display.setPixel(cx + 4, cy + 3);
    display.setPixel(cx - 3, cy + 5);
    if (c < 200) {  // "chomp" lines
      display.drawLine(cx + 6, cy - 10, cx + 9, cy - 13);
      display.drawLine(cx + 8, cy - 6, cx + 12, cy - 7);
    }
  }
  if (u >= 2350 && u < 3100) {  // all gone: "Yum!" with a twinkle
    display.setFont(ArialMT_Plain_16);
    display.setTextAlignment(TEXT_ALIGN_CENTER);
    display.drawString(29, 22 - (u < 2500 ? (int)(2500 - u) / 50 : 0), "Yum!");
    int r = 1 + (int)((u / 120) % 3);
    display.drawHorizontalLine(8 - r, 18, 2 * r + 1);
    display.drawVerticalLine(8, 18 - r, 2 * r + 1);
    display.drawHorizontalLine(50 - r, 44, 2 * r + 1);
    display.drawVerticalLine(50, 44 - r, 2 * r + 1);
  }
}

// 3. Play: the pet bounces a ball on its head; hearts float up
static void onbDrawPlay(SSD1306Wire &display, unsigned long t) {
  PetKind kind = currentPetKind();
  const PetSpriteAnim &anim = getPetSpriteAnim(kind, ANIM_DEFAULT);
  int frames = getPetAnimFrameCount(kind, ANIM_DEFAULT);
  const unsigned long HOP = 700;
  unsigned long h = t % HOP;
  float p = h / (float)HOP;
  int lift = (int)(16.0f * p * (1.0f - p) + 0.5f);  // 4 px hop
  int frame = frames > 1 ? 1 + (int)((t / 350) % (unsigned long)(frames - 1)) : 0;
  int cx = 30;
  int top = 64 - anim.height + 4 - lift;
  display.drawXbm(cx - anim.width / 2, top, anim.width, anim.height,
                  getPetSprite(kind, ANIM_DEFAULT, frame));
  // The ball: bounces off its head, landing as it lands
  float q = 1.0f - fabsf(2.0f * p - 1.0f);         // 0 at contact, 1 at peak
  int by = 9 - (int)(6.0f * (1.0f - (1.0f - q) * (1.0f - q)));
  display.setColor(BLACK);
  display.fillCircle(cx, by, 5);
  display.setColor(WHITE);
  display.fillCircle(cx, by, 3);
  // Hearts pop in the top corners, one after the other
  for (int k = 0; k < 2; k++) {
    unsigned long s = (t + k * 600) % 1200;
    if (s > 800) continue;
    onbHeart(display, k ? 50 : 3, 6 - (int)(s / 200));
  }
}

// Each step's animation restarts when the step shows, and the step moves on
// by itself after its animation has played twice (a press moves on sooner)
static const unsigned long ONB_STEP_MS[ONBOARDING_STEP_COUNT] = {5200, 6400, 5600};
static int onbShownStep = -1;
static unsigned long onbStepStart = 0;

void onboardingBegin() {
  onbShownStep = -1;
}

bool onboardingStepFinished(int step) {
  if (step < 1 || step > ONBOARDING_STEP_COUNT || step != onbShownStep) return false;
  return millis() - onbStepStart >= ONB_STEP_MS[step - 1];
}

void renderOnboardingStep(SSD1306Wire &display, int step, const String &petName) {
  (void)petName;
  if (step != onbShownStep) {
    onbShownStep = step;
    onbStepStart = millis();
  }
  unsigned long t = millis() - onbStepStart;
  display.clear();
  switch (step) {
    case 1: onbDrawEarn(display, t); break;
    case 2: onbDrawEat(display, t); break;
    default: onbDrawPlay(display, t); break;
  }

  // Clear the text column so the picture never runs under the words
  display.setColor(BLACK);
  display.fillRect(61, 0, 67, 64);
  display.setColor(WHITE);

  static const char *const LINES[3][3] = {
    {"Do jobs", "to earn", "bitcoin"},
    {"Spend", "coins on", "food"},
    {"Play", "games to", "be happy"},
  };
  int s = constrain(step, 1, ONBOARDING_STEP_COUNT) - 1;
  display.setFont(ArialMT_Plain_16);
  display.setTextAlignment(TEXT_ALIGN_CENTER);
  for (int i = 0; i < 3; i++) display.drawString(ONB_TEXT_CX, 1 + i * 17, LINES[s][i]);

  // Step dots: filled for this step
  for (int i = 0; i < ONBOARDING_STEP_COUNT; i++) {
    int x = ONB_TEXT_CX - 8 + i * 8;
    if (i == s) display.fillCircle(x, 59, 2);
    else display.drawCircle(x, 59, 2);
  }
  display.display();
}

// ===== Warning screens: hungry, sad, died, low battery =====
// The title across the top (16 px, 10 px if the name is long), the pet's own
// sad (or died) animation on the left, and on the right the number big with
// an icon and a bar showing how full it is.

// The title, big if it fits, else small, else the name cut short
static void warnTitle(SSD1306Wire &display, const String &petName, const char *tail) {
  String name = petName.length() ? petName : String("Pet");
  display.setTextAlignment(TEXT_ALIGN_CENTER);
  display.setFont(ArialMT_Plain_16);
  if (display.getStringWidth(name + tail) > 126) {
    display.setFont(ArialMT_Plain_10);
    while (name.length() > 1 && display.getStringWidth(name + ".." + tail) > 126) name.remove(name.length() - 1);
    if (display.getStringWidth(name + tail) > 126) name += "..";
  }
  display.drawString(64, 0, name + tail);
}

// The pet on the left, under the title; its feet may touch the bottom edge
static void warnPet(SSD1306Wire &display, PetAnimationState state, unsigned long t, bool hold) {
  PetKind kind = currentPetKind();
  const PetSpriteAnim &anim = getPetSpriteAnim(kind, state);
  int frames = getPetAnimFrameCount(kind, state);
  int frame = 0;
  if (frames > 0) {
    // Sad loops gently; died plays once then sways on its last frames
    int step = (int)(t / 400);
    if (!hold) frame = step % frames;
    else frame = step < frames ? step : frames - 2 + (step % 2);
    if (frame < 0) frame = 0;
  }
  int x = 30 - anim.width / 2;
  int y = 64 - anim.height + 3;
  display.drawXbm(x, y, anim.width, anim.height, getPetSprite(kind, state, frame));
  // Keep the title band clear
  display.setColor(BLACK);
  display.fillRect(0, 0, 128, 16);
  display.setColor(WHITE);
}

// A food bowl with steam rising (16 x 14)
static void drawBowlIcon(SSD1306Wire &display, int x, int y, unsigned long t) {
  display.drawHorizontalLine(x, y + 7, 16);
  display.drawCircleQuads(x + 8, y + 7, 7, 0x4 | 0x8);  // the bowl's lower half
  display.drawHorizontalLine(x + 4, y + 14, 8);
  int s = (t / 250) % 2;
  for (int k = 0; k < 2; k++) {
    int sx = x + 5 + k * 6;
    display.setPixel(sx + s, y + 1);
    display.setPixel(sx + 1 - s, y + 3);
    display.setPixel(sx + s, y + 5);
  }
}

// An 11 x 10 heart
static void drawBigHeart(SSD1306Wire &display, int x, int y) {
  static const uint16_t ROWS[10] = {0x18C, 0x3DE, 0x7FF, 0x7FF, 0x7FF, 0x3FE, 0x1FC, 0x0F8, 0x070, 0x020};
  for (int r = 0; r < 10; r++)
    for (int c = 0; c < 11; c++)
      if (ROWS[r] & (0x400 >> c)) display.setPixel(x + c, y + r);
}

// The number big, then an icon and a bar (blinking when nearly empty)
static void warnMeter(SSD1306Wire &display, int value, unsigned long t, bool heart) {
  value = constrain(value, 0, 100);
  display.setTextAlignment(TEXT_ALIGN_CENTER);
  display.setFont(ArialMT_Plain_24);
  display.drawString(95, 16, String(value) + "%");
  if (heart) {
    // A heart that beats: a quick double thump
    unsigned long b = t % 1000;
    bool small = b < 120 || (b >= 240 && b < 360);
    if (small) onbHeart(display, 64, 49);
    else drawBigHeart(display, 62, 47);
  } else {
    drawBowlIcon(display, 59, 45, t);
  }
  const int bx = 78, by = 49, bw = 46, bh = 8;
  display.drawRect(bx, by, bw, bh);
  int fill = (bw - 4) * value / 100;
  if (value > 0 && fill < 1) fill = 1;
  if (value > 15 || (t / 400) % 2 == 0) display.fillRect(bx + 2, by + 2, fill, bh - 4);
}

void renderHungerWarning(SSD1306Wire &display, String petName, int fullness) {
  unsigned long t = millis();
  display.clear();
  warnPet(display, ANIM_SAD, t, false);
  warnTitle(display, petName, " is hungry!");
  warnMeter(display, fullness, t, false);
  display.display();
}

void renderSadnessWarning(SSD1306Wire &display, String petName, int happiness) {
  unsigned long t = millis();
  display.clear();
  warnPet(display, ANIM_SAD, t, false);
  warnTitle(display, petName, " is sad!");
  warnMeter(display, happiness, t, true);
  display.display();
}

// ===== Fainting and the 100-coin revive =====
// The pet faints when food and happiness both reach zero. Eating, games and
// jobs don't bring it back: only a revive, which costs REVIVE_COST pet coins
// taken by the server (shopRevive). Without the coins the pet points to a
// job, or, with no jobs, asks the parents for one.

static const int REVIVE_COST = 100;

bool petFainted() { return petStats.fullness == 0 && petStats.happiness == 0; }

// "or (coin) 100", centred on x
static void orCoin100(SSD1306Wire &d, int cx, int y) {
  d.setFont(ArialMT_Plain_10);
  d.setTextAlignment(TEXT_ALIGN_LEFT);
  int a = d.getStringWidth("or "), w = a + 13 + d.getStringWidth("100"), x = cx - w / 2;
  d.drawString(x, y, "or");
  uiCoin(d, x + a + 5, y + 6);
  d.drawString(x + a + 13, y, "100");
}

// About to faint (food and happiness both under 10%): save it now
void renderFadingWarning(SSD1306Wire &display, String petName) {
  unsigned long t = millis();
  display.clear();
  warnPet(display, ANIM_SAD, t, false);
  warnTitle(display, petName, " is fading!");
  display.setTextAlignment(TEXT_ALIGN_CENTER);
  display.setFont(ArialMT_Plain_16);
  display.drawString(95, 15, "Eat or");
  display.drawString(95, 31, "play!");
  orCoin100(display, 95, 50);
  display.display();
}

// The fainted screen at t ms: the fainting animation once, then swaying;
// "Revive (coin) 100" and the hint. Not flushed.
static void drawFainted(SSD1306Wire &d, const String &petName, unsigned long t) {
  d.clear();
  warnPet(d, ANIM_DIE, t, true);
  warnTitle(d, petName, " fainted!");
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  d.setFont(ArialMT_Plain_16);
  d.drawString(95, 17, "Revive");
  int w = d.getStringWidth("100") + 14, x = 95 - w / 2;
  uiCoin(d, x + 3, 41);
  d.setTextAlignment(TEXT_ALIGN_LEFT);
  d.drawString(x + 12, 33, "100");
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  d.setFont(ArialMT_Plain_10);
  d.drawString(95, 52, "Hold: revive");
}

void renderDeathWarning(SSD1306Wire &display, String petName) {
  // The animation starts when the screen first shows (not from boot)
  static unsigned long startedAt = 0, lastAt = 0;
  unsigned long now = millis();
  if (now - lastAt > 1000) startedAt = now;
  lastAt = now;
  drawFainted(display, petName, now - startedAt);
  display.display();
}

// The home screen while fainted: "(coin) Revive 100" under the battery
static void drawReviveTag(SSD1306Wire &d) {
  d.setFont(ArialMT_Plain_10);
  int w = d.getStringWidth("Revive 100") + 17, x = 127 - w, y = 11;
  d.setColor(BLACK);
  d.fillRect(x, y, w + 1, 15);
  d.setColor(WHITE);
  d.drawRect(x, y, w + 1, 15);
  uiCoin(d, x + 7, y + 7);
  d.setTextAlignment(TEXT_ALIGN_LEFT);
  d.drawString(x + 15, y + 1, "Revive 100");
}

// A modal screen's loop: draw(t) every 60 ms (with the hold line), until a
// tap or hold or ms pass. Returns the press (PRESS_NONE on time out).
static PressEvent faintLoop(SSD1306Wire &d, unsigned long ms, void (*draw)(SSD1306Wire &, unsigned long, void *), void *ctx) {
  extern bool anyButtonDown();
  holdPressSwallow();
  unsigned long st = millis(), drawnAt = 0;
  bool first = true;
  while (millis() - st < ms) {
    esp_task_wdt_reset();
    soundUpdate();
    PressEvent ev = holdPressUpdate(anyButtonDown());
    if (ev != PRESS_NONE) { holdPressSwallow(); return ev; }
    if (first || millis() - drawnAt >= 60) {
      first = false;
      drawnAt = millis();
      draw(d, drawnAt - st, ctx);
      holdPressDrawBar(d, false);
      d.display();
    } else {
      holdPressDrawBar(d);
    }
    delay(10);
  }
  holdPressSwallow();
  return PRESS_NONE;
}

static void faintedFrame(SSD1306Wire &d, unsigned long t, void *) { drawFainted(d, ganamosConfig.petName, t); }

// Not enough coins, and jobs waiting: "Need N more", have / 100, the jobs
struct NeedCtx { int have; int jobs; };
static void needFrame(SSD1306Wire &d, unsigned long t, void *ctx) {
  const NeedCtx &c = *(const NeedCtx *)ctx;
  d.clear();
  warnPet(d, ANIM_DIE, 100000, true);
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  d.setFont(ArialMT_Plain_16);
  d.drawString(64, 0, "Need " + String(REVIVE_COST - c.have) + " more");
  uiCoin(d, 73, 24);
  d.setTextAlignment(TEXT_ALIGN_LEFT);
  d.setFont(ArialMT_Plain_10);
  d.drawString(82, 18, String(c.have) + " / " + String(REVIVE_COST));
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  if (c.jobs > 0) {
    d.setFont(ArialMT_Plain_16);
    d.drawString(95, 31, String(c.jobs) + (c.jobs == 1 ? " job" : " jobs"));
    d.setFont(ArialMT_Plain_10);
    d.drawString(95, 52, "Hold: Jobs");
  } else {
    // No jobs and no parent to ask from here
    d.drawString(95, 32, "No jobs yet:");
    d.drawString(95, 44, "ask a parent");
  }
}

// Not enough coins and no jobs: the "Ask for more jobs" card, and why
static void askFaintedFrame(SSD1306Wire &d, unsigned long t, void *) {
  d.clear();
  drawAskCard(d, true, t);
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  d.setFont(ArialMT_Plain_10);
  String name = ganamosConfig.petName.length() ? ganamosConfig.petName : String("Your pet");
  d.drawString(64, 52, fitLine(d, name + " needs " + String(REVIVE_COST), 126));
}

// Revived: a coin flies into the pet, it pops back up with sparkles, the
// coins count down
struct RevivedCtx { int before; int after; };
static void revivedFrame(SSD1306Wire &d, unsigned long c, void *ctx) {
  const RevivedCtx &r = *(const RevivedCtx *)ctx;
  PetKind kind = currentPetKind();
  d.clear();
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  if (c < 1100) {
    warnPet(d, ANIM_DIE, 100000, true);
    float p = min(1.0f, c / 900.0f);
    int cx = (int)roundf(100 - 70 * p), cy = (int)roundf(30 - 14 * sinf(p * 3.1416f) + 10 * p);
    uiCoin(d, cx + 5, cy + 5);
    d.setFont(ArialMT_Plain_16);
    d.drawString(64, 0, "Reviving...");
    d.setFont(ArialMT_Plain_24);
    d.drawString(95, 18, String(r.before));
    return;
  }
  unsigned long k = c - 1100;
  const PetSpriteAnim &anim = getPetSpriteAnim(kind, ANIM_DEFAULT);
  int frames = max(1, getPetAnimFrameCount(kind, ANIM_DEFAULT));
  int hop = k < 400 ? -(int)roundf(8 * sinf(k / 400.0f * 3.1416f)) : 0;
  d.drawXbm(30 - anim.width / 2, 64 - anim.height + 3 + hop, anim.width, anim.height,
            getPetSprite(kind, ANIM_DEFAULT, (k / 250) % frames));
  static const int8_t SX[5] = {6, 52, 4, 56, 30}, SY[5] = {14, 12, 48, 44, 6};
  for (int i = 0; i < 5; i++) {
    int ph = ((k / 160) + i) % 3;
    if (ph && k < 2600) uiSpark(d, SX[i], SY[i], ph);
  }
  d.setColor(BLACK);
  d.fillRect(0, 0, 128, 16);
  d.setColor(WHITE);
  warnTitle(d, ganamosConfig.petName, " is back!");
  d.setTextAlignment(TEXT_ALIGN_CENTER);
  int n = k < 700 ? r.before - (int)((long)(r.before - r.after) * (long)k / 700) : r.after;
  d.setFont(ArialMT_Plain_24);
  d.drawString(95, 18, String(n));
  d.setFont(ArialMT_Plain_10);
  if (k < 1400) d.drawString(95, 44, "-" + String(REVIVE_COST));
  else d.drawString(95, 46, "coins left");
}

static bool revivingIdle(void *ctx, unsigned long t) {
  static unsigned long drawnAt = 0;
  if (t < drawnAt || t - drawnAt >= 60) {
    drawnAt = t;
    SSD1306Wire &d = *(SSD1306Wire *)ctx;
    d.clear();
    warnPet(d, ANIM_DIE, 100000, true);
    d.setTextAlignment(TEXT_ALIGN_CENTER);
    d.setFont(ArialMT_Plain_16);
    d.drawString(64, 0, "Reviving");
    for (int k = 0; k < 3; k++)
      if ((t / 250) % 4 > (unsigned)k) d.fillCircle(83 + k * 12, 36, 2);
    d.display();
  }
  soundUpdate();
  return true;
}

static void faintMessage(SSD1306Wire &d, const char *title, const char *l1, const char *l2) {
  for (unsigned long st = millis(), t = 0; (t = millis() - st) < 2800; delay(40)) {
    esp_task_wdt_reset();
    soundUpdate();
    d.clear();
    warnPet(d, ANIM_DIE, 100000, true);
    d.setTextAlignment(TEXT_ALIGN_CENTER);
    d.setFont(ArialMT_Plain_16);
    d.drawString(64, 0, title);
    d.setFont(ArialMT_Plain_10);
    d.drawString(95, 24, l1);
    d.drawString(95, 36, l2);
    d.display();
  }
  holdPressSwallow();
}

// Ask the parents for a job from the fainted screen (no sticker: the email
// says the pet fainted)
static void askFromFainted(SSD1306Wire &display) {
  extern int cachedJobCount;
  extern void playMenuSelectToneBlocking();
  playMenuSelectToneBlocking();
  soundStop();
  for (unsigned long st = millis(), e = 0; (e = millis() - st) <= 720; delay(30)) {
    esp_task_wdt_reset();
    renderDoneSending(display, e, "To your parents");
  }
  String who;
  AskJobsResult r = askForMoreJobs(cachedJobCount, nullptr, who, askSendingIdle, &display, "fainted");
  if (r == ASK_JOBS_SENT) {
    soundPlay(DONE_TUNE, sizeof(DONE_TUNE) / sizeof(DONE_TUNE[0]));
    uiAnimate(display, 3500, askSentFrame, &who, 1500);
  } else if (r == ASK_JOBS_TOO_SOON) {
    uiAnimate(display, 3000, askTooSoonFrame, nullptr, 1000);
  } else {
    renderDoneFailed(display);
    soundPlay(DONE_FAIL_TUNE, sizeof(DONE_FAIL_TUNE) / sizeof(DONE_FAIL_TUNE[0]));
    for (unsigned long st = millis(); millis() - st < 2500; delay(30)) {
      esp_task_wdt_reset();
      soundUpdate();
    }
  }
  holdPressSwallow();
}

// Fewer than 100 coins: a job if there is one, else ask the parents
static void notEnoughToRevive(SSD1306Wire &d, int have) {
  extern int cachedJobCount;
  extern bool canAskForJobs;
  int jobs = max(cachedJobCount, ganamosConfig.openJobCount);
  if (jobs <= 0 && canAskForJobs) {
    if (faintLoop(d, 15000, askFaintedFrame, nullptr) == PRESS_HOLD) askFromFainted(d);
    return;
  }
  NeedCtx c = {constrain(have, 0, REVIVE_COST - 1), max(0, jobs)};
  PressEvent ev = faintLoop(d, 15000, needFrame, &c);
  if (ev == PRESS_HOLD && jobs > 0) {
    extern void playMenuSelectToneBlocking();
    extern bool wifiReady();
    playMenuSelectToneBlocking();
    if (!wifiReady()) wifiEnsureConnected(20000);
    handleJobsMenu(d);
  }
}

// Hold on the fainted screen: pay 100 coins (the server takes them)
static void reviveNow(SSD1306Wire &d) {
  if (!petFainted()) return;
  int have = getLocalCoins();
  if (have < REVIVE_COST) {
    notEnoughToRevive(d, have);
    return;
  }
  extern void playMenuSelectToneBlocking();
  extern bool wifiReady();
  playMenuSelectToneBlocking();
  if (!wifiReady()) {
    revivingIdle(&d, 0);
    wifiEnsureConnected(15000);
  }
  int coins = have;
  int code = shopRevive(coins, revivingIdle, &d);
  if (code == 200) {
    // The server took the coins; take them here too (the next sync agrees)
    int before = have;
    setLocalCoins(max(0, have - REVIVE_COST));
    petStats.fullness = 50;
    petStats.happiness = 50;
    petStats.lastUpdate = millis();
    savePetStats();
    RevivedCtx r = {before, getLocalCoins()};
    playSatsEarnedSound();
    uiAnimate(d, 4000, revivedFrame, &r, 1500);
    holdPressSwallow();
  } else if (code == 402) {
    notEnoughToRevive(d, coins);
  } else if (code == 0) {
    faintMessage(d, "Oops!", "Can't reach", "the internet");
  } else {
    faintMessage(d, "Oops!", "Couldn't revive", "Try again soon");
  }
}

bool runFaintedScreen(SSD1306Wire &d, bool reviveRightAway) {
  if (!petFainted()) return true;
  if (reviveRightAway) {
    reviveNow(d);
    return false;
  }
  PressEvent ev = faintLoop(d, 15000, faintedFrame, nullptr);
  if (ev == PRESS_HOLD) reviveNow(d);
  return ev == PRESS_TAP;
}

// Low battery: a battery whose last bar blinks, the percentage big
void renderLowBatteryWarning(SSD1306Wire &display, int batteryPercent) {
  unsigned long t = millis();
  int pct = constrain(batteryPercent, 0, 100);
  display.clear();
  display.setTextAlignment(TEXT_ALIGN_CENTER);
  display.setFont(ArialMT_Plain_16);
  display.drawString(64, 0, "Low battery");
  // The battery: body 44 x 26 with a nub, a fill for the charge left
  const int x = 6, y = 27, w = 44, h = 26;
  display.drawRect(x, y, w, h);
  display.drawRect(x + 1, y + 1, w - 2, h - 2);
  display.fillRect(x + w, y + 8, 4, h - 16);
  int fill = (w - 8) * pct / 100;
  if (fill < 3) fill = 3;
  if ((t / 500) % 2 == 0) display.fillRect(x + 4, y + 4, fill, h - 8);
  // A little lightning bolt above it: plug me in
  display.drawLine(x + 24, 17, x + 20, 21);
  display.drawLine(x + 20, 21, x + 25, 21);
  display.drawLine(x + 25, 21, x + 21, 25);
  display.setFont(ArialMT_Plain_24);
  display.drawString(94, 18, String(pct) + "%");
  display.setFont(ArialMT_Plain_10);
  display.drawString(94, 50, "Please charge");
  display.display();
}
