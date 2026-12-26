#ifndef PET_BLOB_H
#define PET_BLOB_H
#define RGB_LED 35  // Heltec V3 RGB LED pin
#define BUZZER_PIN 48  // Piezo buzzer pin

#include <Arduino.h>
#include "HT_SSD1306Wire.h"

// External functions for sounds (defined in main .ino file)
extern void playSatsEarnedSound();
extern void playNewJobChirp();
extern void playFixRejectedSound();

struct PetStats {
  int happiness;     // 0-100 (0 = sad, 100 = very happy)
  int fullness;      // 0-100 (0 = starving, 100 = full)
  unsigned long lastUpdate;  // millis() of the last in-session decay step
  unsigned long lastActivity; // millis() of the last game played (written by the .ino; not read)
};

// Pet species, resolved once from ganamosConfig.petType ("bunny" and "rabbit"
// share PET_BUNNY; unknown types fall back to PET_CAT).
enum PetKind : uint8_t {
  PET_CAT = 0,
  PET_DOG,
  PET_SQUIRREL,
  PET_TURTLE,
  PET_BUNNY,
  PET_OWL,
  PET_PANDA,
  PET_FOX,
  PET_BEAR,
  PET_KIND_COUNT
};
PetKind petKindFromString(const String& petType);
extern PetStats petStats;
extern bool showCelebration;
extern bool showNewJobNotification;
extern unsigned long newJobNotificationStart;
extern const unsigned long NEW_JOB_NOTIFICATION_DURATION;
extern unsigned long newJobDuration;  // this one's length (longer when the title scrolls)
extern bool showRejection;
extern unsigned long rejectionStart;
extern String rejectionMessage;

void updatePetStats(int newBalance, int oldBalance);

void initPet(String petType);
void updatePetMood(int price, int sats); // no-op, kept for the .ino call site
void applyTimeBasedDecay(); // Apply fullness/happiness decay based on elapsed time
void savePetStats(); // Save stats to NVS
void loadPetStats(); // Load stats from NVS
void renderPet(SSD1306Wire &display, int btcPrice, int satoshis, int batteryPercent);
// True while the pet plays a gesture, intro or eating: redraw every 200 ms.
bool petAnimating();
void renderScreensaver(SSD1306Wire &display, int satoshis);
void renderMenu(SSD1306Wire &display, int menuOption); // 0=Home, 1=Play, 2=Feed
// Animated, blocks ~3.5 s (a press skips it)
void renderFeedResult(SSD1306Wire &display, bool success, int foodIndex, bool hadEnoughCoins);
// The food picker; t = ms since the selection changed (the food hops), flush =
// send it to the screen (false when something is drawn on top first)
void renderFoodSelectionMenu(SSD1306Wire &display, int selectedFood, unsigned long t = 1000, bool flush = true);
// "Need more coins" with a wobbling jar (blocks ~3 s; a press skips it)
void showNotEnoughCoins(SSD1306Wire &display, int need, int have);
bool handleFeedPet(int foodIndex);
int getFoodCostByIndex(int foodIndex);
int getFoodFullnessPercent(int foodIndex);
const char* getFoodNameByIndex(int foodIndex);
int getFoodOptionCount();
// The Shop lists foods cheapest first (by today's price, ties as they are):
// the food index shown on list row `row`
int getFoodIndexAtRow(int row);
int handleLightningGame(SSD1306Wire &display); // Returns happiness increase (0 if failed)
// Sat Catcher: tap to turn the pet around, catch falling sats, dodge skulls.
// Applies its own happiness reward and leaderboard; returns the reward.
int handleSatCatcherGame(SSD1306Wire &display);

// Room turns: one run on the room's shared course (same seed for every player).
// Return the score only: no coin cost, happiness or leaderboard.
int playFlappyRoomTurn(SSD1306Wire &display, uint32_t seed);
// One easy Flappy round with no coins or scores (setup, before pairing)
int playFlappyPractice(SSD1306Wire &display);
int playSetupPracticeGame(SSD1306Wire &display, uint8_t game);  // before setup: any game, then game over
// While set, both room turns call this every frame with the running score
// (game_rooms uses it to send live scores; it must return quickly).
extern void (*roomTurnScoreHook)(int score);
int playSatCatcherRoomTurn(SSD1306Wire &display, uint32_t seed);
// Shared game-over: +10 happiness, score to the game's leaderboard (game is a
// PetGame from economy.h), celebration on a top-5/personal best with a score
// above 0 ("New High Score!" only for rank #1). Returns +10.
int finishGameWithScore(SSD1306Wire &display, uint8_t game, int score);

// Jobs feature
void handleJobsMenu(SSD1306Wire &display);
// at: the job's posting time from the server (empty from older servers)
void triggerNewJobNotification(String title, int reward, const String &at = "");
void renderNewJobNotification(SSD1306Wire &display);
// New jobs that arrive while pairing or during the first-time intro wait;
// call this when the intro ends to show the one that came in.
void releaseHeldNewJob();
// Announce the next queued job when nothing else is showing (call every loop)
void serviceNewJobQueue();
// A payment the server says arrived (config "credits"): celebrated with its
// own amount and reason, one at a time (pet_blob.cpp)
void queueCreditCelebration(int amount, const String &reason);
void serviceCreditQueue();
// "New me!" after an over-the-air update: shown once, when the new-job rules
// allow (call every loop; screenBusy: a press, a warning or another notice
// is on screen). It plays in the new-job slot (showNewJobNotification).
void serviceUpgradeNotice(bool screenBusy);
bool upgradeNoticeOnScreen();   // "New me!", "Friend joined!" or "Top earner!" (all animate fast)
// "Friend joined!" (config "referral"): shown when the new-job rules allow,
// in the new-job slot, after "New me!" (call every loop; screenBusy as above)
void serviceReferralNotice(bool screenBusy);
// "Top earner!" (config "featherAward"): the same, after "Friend joined!"
void serviceFeatherNotice(bool screenBusy);
// ArialMT_Plain_10 / 16 / 24 (size 10, 16, 24) without a copy of its own
const uint8_t *petFont(int size);
// "<Rival> beat your score!" (config "rankDrop", rank_drop.h): waiting and
// allowed this wake (the alerts after it wait for it)
bool rankDropAlertDue();
// It may play now: the same rules, after "Top earner!", never while the games
// are open, one per wake (call every loop; screenBusy as above)
bool rankDropAlertAllowed(bool screenBusy);
// Plays it (blocks about 8 s; counts as seen as it starts). Returns the game
// (PetGame) to open for "Hold: play", or -1; pressed: a press ended it
int playRankDropAlert(SSD1306Wire &display, bool &pressed);
bool shopAlertAllowed();   // "New in the Shop!" may play now (shop.h)
bool newGameAlertAllowed(bool screenBusy);   // "New game!" may play now (released_games.h)
// "Good morning": jobs posted overnight that are still open (count, sats)
void triggerMorningSummary(int count, long sats);
void renderMorningSummary(SSD1306Wire &display);
extern bool showMorningSummary;
extern unsigned long morningStart;
extern const unsigned long MORNING_DURATION;
// Just paired with the app: "<name> Connected!" on top, the pet hopping
// happily in the middle with sparkles on both sides, the light blinking and a
// happy tune. Blocks for about 4.5 s.
void showPetConnected(SSD1306Wire &display, const String &petName);
// Paired or unpaired: the next balance is taken in without a "sats earned" celebration
void resetBalanceBaseline();
// Onboarding after pairing: Earn, Eat, Play (animated; call every frame)
#define ONBOARDING_STEP_COUNT 3
void renderOnboardingStep(SSD1306Wire &display, int step, const String &petName);
void onboardingBegin();                  // call when step 1 first shows
bool onboardingStepFinished(int step);   // true once a step has played through
// Warnings with the pet's sad/died animation and icons (animated; call every frame)
void renderHungerWarning(SSD1306Wire &display, String petName, int fullness);
void renderSadnessWarning(SSD1306Wire &display, String petName, int happiness);
void renderDeathWarning(SSD1306Wire &display, String petName);   // fainted: "Revive 100, hold"
void renderFadingWarning(SSD1306Wire &display, String petName);  // food and happiness under 10%

// Fainted (food and happiness both 0): only a 100-coin revive brings it back;
// eating, games and jobs don't. runFaintedScreen shows the fainted screen
// (hold = revive; without the coins, a job or an ask to the parents);
// reviveRightAway skips straight to the revive. True when a tap asked for the menu.
bool petFainted();
bool runFaintedScreen(SSD1306Wire &d, bool reviveRightAway = false);
void renderLowBatteryWarning(SSD1306Wire &display, int batteryPercent);
void triggerRejection(String message);
void renderRejection(SSD1306Wire &display);

// External battery functions (defined in main .ino file)
extern int getBatteryPercentage();
extern int getBatteryLevel();
extern bool isBatteryCharging();
extern float getBatteryVoltage();

#endif

// How long the current sats celebration lasts (longer when its text scrolls)
extern unsigned long celebrationDuration;
extern unsigned long celebrationStart;
