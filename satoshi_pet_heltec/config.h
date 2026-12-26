#ifndef CONFIG_H
#define CONFIG_H

#include <Arduino.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include "setup_logic.h"
#include "net_worker.h"
#include "feather_logic.h"

// Forward declaration to avoid pulling HTTPClient into all includers
class HTTPClient;

extern String pairingCode;
// Unpaired: the code saved in flash while it's still good (setup_logic.h),
// else a new one (saved). Paired (no use for a saved one): always new. Sets
// pairingCode.
String generatePairingCode();
// Unpaired, now and then: dates a saved code made before the clock was set
void pairingCodeTick();
// Paired (the server has used the code) or reset: the next one is new
void pairingCodeForget();

bool saveDeviceConfig();
bool loadDeviceConfig();
// Sent by the background worker; idle(ctx, ms) keeps the caller's screen
// animating meanwhile (see netRunAndWait)
bool markJobComplete(String jobId, NetIdleFn idle = nullptr, void *ctx = nullptr);
void clearDeviceConfig();

struct GanamosConfig {
  String deviceId;
  String petName;
  String petType;
  String userName;
  int balance;
  int coins;           // Pet coins for pet care (separate from balance)
  float btcPrice;
  int pollInterval;    // Seconds (server sends seconds); clamped by the sketch
  String lastMessage;  // Message from last transaction
  String lastMessageType;    // "fix" for fix rewards, "transfer" for internal transfers
  String lastPostTitle;      // Post title for fix rewards
  String lastSenderName;     // Sender name for internal transfers
  // Pet care costs (loaded from server but food uses FoodOption costs, heal unused)
  int gameCost;        // Coins per solo game (multiplayer is free)
  int gameReward;      // Happiness increase per successful game (default: 15)
  String lastRejectionId;    // ID of last rejected fix (to detect new rejections)
  String rejectionMessage;   // Message to show on rejection
  String rejectionPostTitle; // Post title for rejected fix
  int openRooms = 0;         // Open game rooms this pet could join (family/groups)
  String wearing;            // shop item the pet wears ("" for none), from config
  int openJobCount = -1;     // open jobs (the Jobs list); -1 not known yet
  String shopNew;            // this month's new shop item id ("" for none)
  int referralCount = 0;     // friends this kid brought in: the number on the Ambassador rosette (kept in NVS)
  FeatherLook feather;       // "Feather in your cap": won, switched on (config "feather", kept in NVS)
};

extern GanamosConfig ganamosConfig;

// "Friend joined!" (config "referral", referral_logic.h): true with the
// unseen rewards when the alert should play; referralAlertShown() once it
// has (or a press skipped it): the next config requests say so
// (X-Referral-Seen) until the server stops sending the notice
struct ReferralNotice;
bool referralAlertWaiting(ReferralNotice &out);
void referralAlertShown();
// "Top earner!" (config "featherAward", feather_logic.h): the same, with
// X-Feather-Seen: <week>
bool featherAlertWaiting(FeatherNotice &out);
void featherAlertShown();
// Keep ganamosConfig.feather in flash (the Shop's Feather row changed it)
void saveFeatherLook();
// "<Rival> beat your score!" (config "rankDrop", rank_drop_logic.h): the
// same, with X-RankDrop-Seen: <at>
struct RankDropNotice;
bool rankDropAlertWaiting(RankDropNotice &out);
void rankDropAlertShown();
bool fetchGanamosConfig(); // Returns false on 404 (device not found)

// Background config sync (net_worker.h): add the config request to a batch
// (nullptr with neither a device id nor a pairing code), then apply its
// response on the main loop. A response that was sent before another config
// response got applied is stale and skipped.
enum ConfigResult { CONFIG_APPLIED, CONFIG_FAILED, CONFIG_STALE };
NetRequest *configAddRequest(NetBatch &batch);
ConfigResult configApplyResponse(const NetRequest &r, uint32_t generationAtSend);
uint32_t configGenerationNow();
void netAddIdentity(NetRequest &r);  // X-Device-Id / X-Pairing-Code
extern PairScanView pairScan;  // unpaired: the pet's QR link was opened, setup is under way
int getLastHttpCode(); // Get last HTTP response code (0 = connection error, 200 = success, 404 = not found, etc)

struct LeaderboardEntry {
  String petName;
  int score;
  bool isYou;
  int rank;
};

struct GameScoreResponse {
  bool success;
  bool isNewHighScore;      // True if score made it into top 5
  bool isPersonalBest;       // True if score beat your personal best
  int personalBest;
  int yourRank;              // Rank based on your personal best score
  int currentScoreRank;      // Rank of the score just submitted
  int leaderboardCount;
  LeaderboardEntry leaderboard[5];
  bool hasPersonalEntry;
  LeaderboardEntry personalEntry;
};

// A game score, sent by the background worker (net_worker.h) while the
// game-over screen keeps animating: the request (nullptr without a device id)
// and the server's answer read into `response`
NetRequest *gameScoreAddRequest(NetBatch &batch, int score, uint8_t game);  // game: PetGame
bool gameScoreParseResponse(const NetRequest &r, int score, uint8_t game, GameScoreResponse &response);
// The `bests` in the answer to a score sent from the offline queue
void gameScoreReadBests(const String &body, uint8_t game);

// Balance and coins persistence to prevent false celebrations on restart
int loadLastKnownBalance();
void saveLastKnownBalance(int balance);
void saveLastKnownCoins(int coins);

// Economy config parameters
struct EconomyConfig {
  // Decay rates (points per day; none during quiet hours, so a little
  // faster while awake to the same daily total)
  float hungerDecayPer24h;
  float happinessDecayPer24h;
  // Food prices (coins) for the snack, meal and feast of every pet; set by
  // the server (config "foodCosts"), these are the built-in fallbacks
  int foodCost[3];
  // Happiness a paid job gives the pet
  int jobHappiness;
};

extern EconomyConfig economyConfig;

// Jobs feature - browse open jobs from user's private groups
#define MAX_JOBS 10

struct Job {
  String id;
  String title;       // Full title for detail view
  int reward;         // Reward in sats
  String location;    // Location string
  String createdAt;   // ISO date string
  String groupName;   // Group name for context
};

// The newest job the pet has put on screen (announcement or Jobs list), as
// its posting time: the morning summary leaves out jobs up to it
void noteJobSeen(const String &postedAt);
// The server lists each payment that arrived (credits): then only those are
// celebrated, never a guess from the balance changing
extern bool creditsSupported;
// A balance has come from the server since boot (not just the saved one)
extern bool balanceFromServer;
bool jobAlreadySeen(const String &postedAt);

extern Job cachedJobs[MAX_JOBS];
extern int cachedJobCount;

// The server lets this pet ask for more jobs (its owner has a linked parent)
extern bool canAskForJobs;
enum AskJobsResult { ASK_JOBS_SENT, ASK_JOBS_TOO_SOON, ASK_JOBS_FAILED };
// Emails the owner's parents; sentTo gets who ("Brian & Annie")
// sticker: a stickers.h id ("ma", ...) or nullptr for none
// reason: nullptr, or "fainted" (asked from the fainted screen: the server
// says the pet needs 100 coins, with the pet's name and coins from its own records)
AskJobsResult askForMoreJobs(int openJobs, const char *sticker, String &sentTo, NetIdleFn idle = nullptr, void *ctx = nullptr,
                             const char *reason = nullptr);

// "&battMv=..&battPct=..&chg=0|1" for the check-in ("" with no cell reading)
String batteryQuery();

// Fetch jobs from server - returns true if successful
bool fetchJobs(NetIdleFn idle = nullptr, void *ctx = nullptr);  // the same, while "Looking for jobs" animates

// The job list kept fresh in the background (the net worker), so Jobs opens
// at once. Refreshed every 5 minutes while awake (and right after waking, as
// it's stale then), and soon after jobsRefreshSoon(): when the check-in says
// the jobs changed, or when the list is opened (shown: its jobs count as
// seen). jobsRefreshService() from the main loop; results arrive through
// netWorkerPoll() (NET_KIND_JOBS), bumping jobsListVersion.
extern bool jobsListCached;
extern unsigned long jobsCachedAt;
extern uint32_t jobsListVersion;
void jobsRefreshSoon(bool shown = false);
void jobsRefreshService(bool awake);
bool jobsRefreshing();

// Format sats with k/M suffix (e.g., 1500 -> "1.5k", 2000000 -> "2M")
String formatSatsShort(int sats);

// === Shared HTTPS client for the Ganamos API ===
// Prepares `http` for a request to https://www.ganamos.earth<path> using one
// persistent, CA-verified WiFiClientSecure (ca_roots.h), keep-alive enabled,
// ~5 s connect/read timeouts, and the standard device headers
// (X-Device-Id, X-Pairing-Code, Content-Type: application/json).
// Returns false if WiFi is not connected or begin() fails.
// Callers then do http.GET()/http.POST(), read the response, and call http.end().
// Keep-alive note: HTTPClient's destructor stops its client, so use a static /
// long-lived HTTPClient to actually reuse the TLS connection across calls; a
// local HTTPClient still works but reconnects (full TLS handshake) each time.
bool ganamosHttpBegin(HTTPClient& http, const String& path);
// Closes the shared TLS connection (call when WiFi goes down/off).
void ganamosHttpReset();
// The one long-lived HTTPClient for Ganamos requests. Use it (not a local
// HTTPClient) so back-to-back requests share one TLS connection: a local
// HTTPClient closes the shared connection when it goes out of scope, which
// makes every request pay a ~2 s TLS handshake.
HTTPClient& ganamosSharedHttp();

// === HTTP identity handling ===
// Attaches device identity headers to every HTTP request.
// - X-Device-Id: current device id, when available
// - X-Pairing-Code: current pairing code, when available
// Note: deviceId remains in the query string temporarily for one release as a compatibility fallback.
void attachIdentityHeaders(HTTPClient& http);

// Returns a redacted form of a secret for logs (first 4 chars + "****")
String maskForLog(const String& value);

// === Time zone / NTP ===
// Starts SNTP with the saved POSIX TZ (NVS) or the default US Pacific rule.
void startTimeSync();

// === WiFi fast-reconnect cache (BSSID + channel of the last good AP) ===
bool loadWifiFastConnect(uint8_t bssid[6], int32_t& channel);
void saveWifiFastConnect(const uint8_t* bssid, int32_t channel);
void clearWifiFastConnect();

// Defined in satoshi_pet_heltec.ino: starts (if needed) a non-blocking WiFi
// connect and waits up to timeoutMs for an IP, feeding the watchdog. Never
// calls WiFi.begin() while a connect is already pending. For user-initiated
// network actions only.
bool wifiEnsureConnected(unsigned long timeoutMs);

// Per-device secret that authenticates game-room (bet) requests. The pet makes
// it, keeps it in NVS and claims it with the server through the config request;
// game requests send it as X-Device-Secret. Unpairing clears it.
String gameSecret();
bool hasGameSecret();   // claimed and accepted by the server
void clearGameSecret();

#endif
