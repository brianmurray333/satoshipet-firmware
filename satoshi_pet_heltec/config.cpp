#include "config.h"
#include <new>
#include "version.h"
#include "ota_update.h"
#include "game_time.h"
#include "ca_roots.h"
#include "economy.h"
#include "setup_logic.h"
#include "released_games.h"
#include "referral_logic.h"
#include "rank_drop_logic.h"
#include "pb_cues.h"
#include "screen_orientation.h"
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_task_wdt.h>
#include "watchdog.h"
#include <esp_random.h>
#include <time.h>

GanamosConfig ganamosConfig = {
  "",          // deviceId
  "Pet",       // petName
  "cat",       // petType
  "",          // userName
  0,           // balance
  0,           // coins
  0.0,         // btcPrice
  60,          // pollInterval (seconds)
  "",          // lastMessage
  "",          // lastMessageType
  "",          // lastPostTitle
  "",          // lastSenderName
  150,         // gameCost (coins per solo game; multiplayer is free; the server sets it)
  15,          // gameReward (default: 15 happiness per game)
  "",          // lastRejectionId
  "",          // rejectionMessage
  ""           // rejectionPostTitle
};
int lastHttpCode = 0; // Track last HTTP response code
PairScanView pairScan;  // unpaired: someone opened this pet's QR link (each 404 says so, or not)

static const char GANAMOS_BASE_URL[] = "https://www.ganamos.earth";
static const uint16_t GANAMOS_HTTP_TIMEOUT_MS = 5000;
static WiFiClientSecure* ganamosClient = nullptr;
// One long-lived HTTPClient for this file's requests. HTTPClient's destructor
// stops its client, so a function-local HTTPClient would close the shared
// keep-alive connection every time it goes out of scope.
static HTTPClient ganamosHttp;
// Requests within one sync burst reuse the connection; after a longer idle
// gap the server has likely closed it, so start fresh instead of failing on
// a stale socket.
static const unsigned long GANAMOS_KEEPALIVE_IDLE_MS = 10000;
// Requests someone is waiting on (the Jobs list, marking a job done)
static const uint16_t JOBS_HTTP_TIMEOUT_MS = 12000;
static unsigned long ganamosLastBegin = 0;

// Attach device identity headers to a request
void attachIdentityHeaders(HTTPClient& http) {
  // Send device identity via headers (primary)
  if (ganamosConfig.deviceId.length() > 0) {
    http.addHeader("X-Device-Id", ganamosConfig.deviceId);
  }
  if (pairingCode.length() > 0) {
    http.addHeader("X-Pairing-Code", pairingCode);
  }
}

bool ganamosHttpBegin(HTTPClient& http, const String& path) {
  if (WiFi.status() != WL_CONNECTED) {
    return false;
  }

  if (!ganamosClient) {
    // Created once and kept for the life of the firmware: avoids heap churn
    // and lets HTTPClient reuse an open TLS session (keep-alive).
    ganamosClient = new WiFiClientSecure();
    if (!ganamosClient) {
      return false;
    }
    ganamosClient->setCACert(GANAMOS_ROOT_CAS);
    ganamosClient->setHandshakeTimeout(GANAMOS_HTTP_TIMEOUT_MS / 1000);
  }

  unsigned long now = millis();
  if (ganamosLastBegin != 0 && now - ganamosLastBegin > GANAMOS_KEEPALIVE_IDLE_MS) {
    ganamosClient->stop();
  }
  ganamosLastBegin = now;

  if (!http.begin(*ganamosClient, String(GANAMOS_BASE_URL) + path)) {
    return false;
  }

  http.setReuse(true);
  http.setConnectTimeout(GANAMOS_HTTP_TIMEOUT_MS);
  http.setTimeout(GANAMOS_HTTP_TIMEOUT_MS);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  attachIdentityHeaders(http);
  http.addHeader("Content-Type", "application/json");
  return true;
}

HTTPClient& ganamosSharedHttp() { return ganamosHttp; }

// For the background worker (net_worker.cpp), which keeps its own connection
const char *ganamosBaseUrl() { return GANAMOS_BASE_URL; }
const char *ganamosRootCAs() { return GANAMOS_ROOT_CAS; }

// The identity headers of attachIdentityHeaders(), for a background request
void netAddIdentity(NetRequest &r) {
  if (ganamosConfig.deviceId.length() > 0) r.header("X-Device-Id", ganamosConfig.deviceId);
  if (pairingCode.length() > 0) r.header("X-Pairing-Code", pairingCode);
}

void ganamosHttpReset() {
  if (ganamosClient) {
    ganamosClient->stop();
  }
}

// Redact secrets for logs: show first 4 characters only
String maskForLog(const String& value) {
  if (value.length() == 0) return "";
  int visible = value.length() < 4 ? value.length() : 4;
  return value.substring(0, visible) + "****";
}

// Assign only when the value changed, to avoid needless heap reallocations.
static void assignIfChanged(String& dst, JsonVariantConst value) {
  const char* s = value.as<const char*>();
  if (!s) s = "";
  if (dst != s) dst = s;
}

// Safe offline defaults match the live server configuration.
EconomyConfig economyConfig = {
  40.0,               // hungerDecayPer24h
  25.0,               // happinessDecayPer24h
  {200, 500, 1800},   // foodCost: snack +10, meal +25, feast +100
  10                  // jobHappiness
};

// Jobs data - cached from server
Job cachedJobs[MAX_JOBS];
int cachedJobCount = 0;
bool canAskForJobs = false;

// Format sats with k/M suffix for compact display
String formatSatsShort(int sats) {
  if (sats >= 1000000) {
    return String(sats / 1000000.0, 1) + "M";
  } else if (sats >= 10000) {
    // 10k+ show without decimal: "15k"
    return String(sats / 1000) + "k";
  } else if (sats >= 1000) {
    // 1k-9.9k show with decimal: "1.5k"
    return String(sats / 1000.0, 1) + "k";
  }
  return String(sats);
}

// Parse a JSON response body. Streams straight from the socket when the
// length is known; falls back to a String for chunked/unknown-length bodies
// (ArduinoJson cannot de-chunk) so keep-alive stays possible.
static DeserializationError parseJsonResponse(HTTPClient& http, JsonDocument& doc,
                                              JsonDocument& filter, int maxBytes) {
  int size = http.getSize();
  if (size > maxBytes) {
    return DeserializationError::InvalidInput;
  }
  if (size > 0) {
    return deserializeJson(doc, http.getStream(), DeserializationOption::Filter(filter));
  }
  String body = http.getString();
  if ((int)body.length() > maxBytes) {
    return DeserializationError::InvalidInput;
  }
  return deserializeJson(doc, body, DeserializationOption::Filter(filter));
}

// Fills the job cache from a /api/device/jobs answer. shown: someone is
// looking at the list, so its jobs count as seen.
static bool parseJobsBody(const String &body, bool shown) {
  JsonDocument filter;
  filter["success"] = true;
  JsonObject jobFilter = filter["jobs"].add<JsonObject>();
  jobFilter["id"] = true;
  jobFilter["title"] = true;
  jobFilter["reward"] = true;
  jobFilter["location"] = true;
  jobFilter["createdAt"] = true;
  jobFilter["groupName"] = true;
  filter["canAskForJobs"] = true;

  JsonDocument doc;
  if (deserializeJson(doc, body, DeserializationOption::Filter(filter))) {
    Serial.println("fetchJobs: JSON parse error");
    return false;
  }
  if (!(doc["success"] | false)) {
    Serial.println("fetchJobs: API returned success=false");
    return false;
  }

  // Older servers don't say: no Ask card then
  canAskForJobs = doc["canAskForJobs"] | false;
  cachedJobCount = 0;
  for (JsonVariantConst jobVar : doc["jobs"].as<JsonArrayConst>()) {
    if (cachedJobCount >= MAX_JOBS) break;
    JsonObjectConst job = jobVar.as<JsonObjectConst>();
    Job& slot = cachedJobs[cachedJobCount];
    assignIfChanged(slot.id, job["id"]);
    assignIfChanged(slot.title, job["title"]);
    slot.reward = job["reward"] | 0;
    assignIfChanged(slot.location, job["location"]);
    assignIfChanged(slot.createdAt, job["createdAt"]);
    assignIfChanged(slot.groupName, job["groupName"]);
    cachedJobCount++;
  }
  // Opening the list shows every open job: all of them count as seen
  if (shown) for (int i = 0; i < cachedJobCount; i++) noteJobSeen(cachedJobs[i].createdAt);
  jobsListCached = true;
  jobsCachedAt = millis();
  ganamosConfig.openJobCount = cachedJobCount;   // the menu's number matches the list
  Serial.println("fetchJobs: Loaded " + String(cachedJobCount) + " jobs");
  return true;
}

static String jobsPath(bool background) {
  return "/api/device/jobs?deviceId=" + ganamosConfig.deviceId + (background ? "&background=1" : "");
}

bool fetchJobs(NetIdleFn idle, void *ctx) {
  if (ganamosConfig.deviceId.length() == 0) {
    Serial.println("fetchJobs: No deviceId");
    return false;
  }
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("fetchJobs: WiFi not connected");
    return false;
  }

  // Someone is looking at "Looking for jobs": give the server longer than a
  // background poll gets (a cold start runs several queries), and if no
  // answer comes at all (a timeout, or a kept-alive connection the server had
  // already closed), try once more on a fresh connection before giving up.
  // Sent by the background worker, so that screen keeps animating meanwhile.
  NetRequest req;
  req.path = jobsPath(false);
  req.tag = NET_TAG_OTHER;
  req.timeoutMs = JOBS_HTTP_TIMEOUT_MS;
  req.maxResponse = 16384;
  req.retryTransportOnce = true;
  netAddIdentity(req);
  netRunAndWait(req, 2UL * JOBS_HTTP_TIMEOUT_MS + 10000, idle, ctx);
  if (req.code != 200) {
    Serial.println("fetchJobs: HTTP error " + String(req.code));
    return false;
  }
  return parseJobsBody(req.response, true);
}

// ---- The job list, kept fresh in the background (config.h) ----
bool jobsListCached = false;
unsigned long jobsCachedAt = 0;
uint32_t jobsListVersion = 0;
static bool jobsWanted = false, jobsWantedShown = false, jobsInFlight = false;
static unsigned long jobsTriedAt = 0;
static const unsigned long JOBS_REFRESH_MS = 5UL * 60 * 1000;
static const unsigned long JOBS_RETRY_MS = 30UL * 1000;

void jobsRefreshSoon(bool shown) {
  jobsWanted = true;
  if (shown) jobsWantedShown = true;
}
bool jobsRefreshing() { return jobsInFlight || jobsWanted; }

static void jobsRefreshDone(NetBatch *b) {
  jobsInFlight = false;
  const NetRequest &r = b->req[0];
  if (r.ok() && parseJobsBody(r.response, b->token == 1)) jobsListVersion++;
  else Serial.println("Jobs refresh failed: " + String(r.code));
}

void jobsRefreshService(bool awake) {
  if (jobsInFlight || ganamosConfig.deviceId.length() == 0 || WiFi.status() != WL_CONNECTED) return;
  unsigned long now = millis();
  bool stale = !jobsListCached || now - jobsCachedAt >= JOBS_REFRESH_MS;
  if (!(jobsWanted || (awake && stale))) return;
  if (jobsTriedAt && now - jobsTriedAt < (jobsWantedShown ? 3000UL : JOBS_RETRY_MS)) return;
  NetBatch *b = new (std::nothrow) NetBatch();
  if (!b) return;
  b->kind = NET_KIND_JOBS;
  b->onDone = jobsRefreshDone;
  b->token = jobsWantedShown ? 1 : 0;
  NetRequest *r = b->add(jobsPath(!jobsWantedShown), false);
  r->tag = NET_TAG_OTHER;
  r->timeoutMs = JOBS_HTTP_TIMEOUT_MS;
  r->maxResponse = 16384;
  r->retryTransportOnce = true;
  netAddIdentity(*r);
  jobsTriedAt = now;
  if (!netWorkerSubmit(b)) { delete b; return; }   // the worker is busy: next loop
  jobsInFlight = true;
  jobsWanted = jobsWantedShown = false;
}

// "Ask for more jobs": the server emails the owner's parents (one ask an hour)
AskJobsResult askForMoreJobs(int openJobs, const char *sticker, String &sentTo, NetIdleFn idle, void *ctx, const char *reason) {
  sentTo = "";
  if (ganamosConfig.deviceId.length() == 0 || WiFi.status() != WL_CONNECTED) return ASK_JOBS_FAILED;

  JsonDocument doc;
  doc["openJobs"] = openJobs;
  if (sticker) doc["sticker"] = sticker;  // an id the server checks against its list
  if (reason) doc["reason"] = reason;     // likewise ("fainted")
  String payload;
  serializeJson(doc, payload);

  // Not repeated if it fails (a retry could email twice), on a fresh connection
  NetRequest req;
  req.path = "/api/device/ask-for-jobs?deviceId=" + ganamosConfig.deviceId;
  req.post = true;
  req.body = payload;
  req.tag = NET_TAG_OTHER;
  req.timeoutMs = JOBS_HTTP_TIMEOUT_MS;
  req.maxResponse = 1024;
  req.freshConnection = true;
  netAddIdentity(req);
  netRunAndWait(req, JOBS_HTTP_TIMEOUT_MS + 10000, idle, ctx);

  if (req.code == 429) return ASK_JOBS_TOO_SOON;
  if (req.code != 200) {
    Serial.println("askForMoreJobs: HTTP " + String(req.code));
    return ASK_JOBS_FAILED;
  }
  JsonDocument filter;
  filter["success"] = true;
  filter["sentTo"] = true;
  JsonDocument res;
  if (deserializeJson(res, req.response, DeserializationOption::Filter(filter)) || !(res["success"] | false))
    return ASK_JOBS_FAILED;
  sentTo = res["sentTo"] | "";
  if (sentTo.length() > 40) sentTo = sentTo.substring(0, 40);
  return ASK_JOBS_SENT;
}

// ===== Time zone =====
static const char DEFAULT_TZ[] = "PST8PDT,M3.2.0,M11.1.0";
static String currentTz;

// A POSIX TZ string ("PST8PDT,M3.2.0,M11.1.0", "CET-1CEST,...", "<+0530>-5:30")
// always has an offset digit and never contains '/' (IANA names do).
static bool isPosixTz(const char* tz) {
  if (!tz) return false;
  size_t len = strlen(tz);
  if (len < 4 || len > 60) return false;
  if (strchr(tz, '/') != nullptr) return false;
  for (size_t i = 0; i < len; i++) {
    if (isdigit((unsigned char)tz[i])) return true;
  }
  return false;
}

static void loadQuietHours();
void startTimeSync() {
  loadQuietHours();  // read NVS here, not from inside a sound call
  if (currentTz.length() == 0) {
    Preferences tzPrefs;
    String saved;
    if (tzPrefs.begin("satoshi-pet", true)) {
      if (tzPrefs.isKey("tz")) saved = tzPrefs.getString("tz", "");
      tzPrefs.end();
    }
    currentTz = isPosixTz(saved.c_str()) ? saved : String(DEFAULT_TZ);
  }
  configTzTime(currentTz.c_str(), "pool.ntp.org", "time.nist.gov");
  Serial.println("NTP time sync initiated (TZ " + currentTz + ")");
}

// Quiet hours: the pet makes no sounds from quietStartHour up to quietEndHour
// (local time; start == end means never quiet). The family sets them in the
// Ganamos app; the default is 8pm to 8am. Kept in NVS so they hold offline.
static int8_t quietStartHour = -1, quietEndHour = -1;  // -1: not loaded yet
static const int8_t QUIET_START_DEFAULT = 20, QUIET_END_DEFAULT = 8;

static void loadQuietHours() {
  if (quietStartHour >= 0) return;
  quietStartHour = QUIET_START_DEFAULT;
  quietEndHour = QUIET_END_DEFAULT;
  Preferences p;
  if (p.begin("satoshi-pet", true)) {
    int s = p.getChar("quietStart", QUIET_START_DEFAULT), e = p.getChar("quietEnd", QUIET_END_DEFAULT);
    if (s >= 0 && s <= 23 && e >= 0 && e <= 23) { quietStartHour = s; quietEndHour = e; }
    p.end();
  }
}

bool isQuietHourNow(int hour) {
  loadQuietHours();
  if (quietStartHour == quietEndHour) return false;  // quiet hours off
  if (quietStartHour < quietEndHour) return hour >= quietStartHour && hour < quietEndHour;
  return hour >= quietStartHour || hour < quietEndHour;  // across midnight
}

void quietHoursRange(int &start, int &end) {
  loadQuietHours();
  start = quietStartHour;
  end = quietEndHour;
}

// The most recent quiet period that has ended and not been summarized yet
// (unix seconds), when quiet hours are on, the clock is set and we're not in
// quiet hours now. A night that ended more than 18 hours ago is skipped.
static long summarizedNightEnd = -1;  // NVS "nightDone"
static bool overnightWindow(long &start, long &end) {
  loadQuietHours();
  if (quietStartHour == quietEndHour) return false;
  time_t now = time(nullptr);
  if (now < 1600000000) return false;
  struct tm lt;
  localtime_r(&now, &lt);
  if (isQuietHourNow(lt.tm_hour)) return false;
  // Today's end hour, or yesterday's if it hasn't come yet
  struct tm e = lt;
  e.tm_hour = quietEndHour; e.tm_min = 0; e.tm_sec = 0;
  time_t endT = mktime(&e);
  if (endT > now) endT -= 24 * 3600;
  int hours = (quietEndHour - quietStartHour + 24) % 24;
  time_t startT = endT - (time_t)hours * 3600;
  if (now - endT > 18 * 3600) return false;
  if (summarizedNightEnd < 0) {
    Preferences p;
    summarizedNightEnd = 0;
    if (p.begin("satoshi-pet", true)) {
      summarizedNightEnd = p.getLong("nightDone", 0);
      p.end();
    }
  }
  if ((long)endT <= summarizedNightEnd) return false;
  start = (long)startT;
  end = (long)endT;
  return true;
}

bool creditsSupported = false;
bool balanceFromServer = false;

// Where the server's list of payments continues from (its creditsCursor)
static String creditsAt;
static bool creditsAtLoaded = false;
static const String &creditsCursor() {
  if (!creditsAtLoaded) {
    creditsAtLoaded = true;
    Preferences p;
    if (p.begin("satoshi-pet", true)) {
      creditsAt = p.getString("creditsAt", "");
      p.end();
    }
  }
  return creditsAt;
}
static void saveCreditsCursor(const String &cursor) {
  if (cursor.length() < 19 || cursor.length() > 40 || cursor == creditsCursor()) return;
  creditsAt = cursor;
  Preferences p;
  if (p.begin("satoshi-pet", false)) {
    p.putString("creditsAt", creditsAt);
    p.end();
  }
}

// Posting times all come from the server in one format (UTC, same offset),
// so comparing the strings orders them
static String jobSeenAt;
static bool jobSeenLoaded = false;

static const String &lastJobSeen() {
  if (!jobSeenLoaded) {
    jobSeenLoaded = true;
    Preferences p;
    if (p.begin("satoshi-pet", true)) {
      jobSeenAt = p.getString("jobSeen", "");
      p.end();
    }
  }
  return jobSeenAt;
}

void noteJobSeen(const String &postedAt) {
  if (postedAt.length() < 19 || postedAt.length() > 40) return;
  if (lastJobSeen().length() && postedAt.compareTo(jobSeenAt) <= 0) return;
  jobSeenAt = postedAt;
  Preferences p;
  if (p.begin("satoshi-pet", false)) {
    p.putString("jobSeen", jobSeenAt);
    p.end();
  }
}

// Already on screen before (e.g. in the Jobs list): no need to announce it
bool jobAlreadySeen(const String &postedAt) {
  return postedAt.length() && lastJobSeen().length() && postedAt.compareTo(lastJobSeen()) <= 0;
}

static void markNightSummarized(long end) {
  summarizedNightEnd = end;
  Preferences p;
  if (p.begin("satoshi-pet", false)) {
    p.putLong("nightDone", end);
    p.end();
  }
}

static void applyServerQuietHours(int start, int end) {
  if (start < 0 || start > 23 || end < 0 || end > 23) return;
  loadQuietHours();
  if (start == quietStartHour && end == quietEndHour) return;
  quietStartHour = start;
  quietEndHour = end;
  Preferences p;
  if (p.begin("satoshi-pet", false)) {
    p.putChar("quietStart", start);
    p.putChar("quietEnd", end);
    p.end();
  }
  Serial.printf("Quiet hours updated from server: %d:00 to %d:00%s\n", start, end, start == end ? " (off)" : "");
}

static void applyServerTimezone(const char* tz) {
  if (!isPosixTz(tz) || currentTz == tz) return;
  currentTz = tz;
  Preferences tzPrefs;
  if (tzPrefs.begin("satoshi-pet", false)) {
    tzPrefs.putString("tz", currentTz);
    tzPrefs.end();
  }
  setenv("TZ", currentTz.c_str(), 1);
  tzset();
  Serial.println("Timezone updated from server: " + currentTz);
}

// ===== Device config =====
// ---- Game-room secret (NVS "sp-game") ----
// The pet makes its own random secret and claims it with the server through
// the config request (X-Game-Secret-Claim) until the server accepts it. A
// claim can be retried safely; the secret never comes from the server.
static String cachedGameSecret;
static bool gameSecretClaimed = false;
static bool gameSecretLoaded = false;

static void loadGameSecret() {
  if (gameSecretLoaded) return;
  gameSecretLoaded = true;
  Preferences p;
  if (p.begin("sp-game", true)) {
    cachedGameSecret = p.getString("secret", "");
    gameSecretClaimed = p.getBool("claimed", false);
    p.end();
  }
  if (cachedGameSecret.length() != 64) {
    char buf[65];
    for (int i = 0; i < 32; i++) snprintf(buf + i * 2, 3, "%02x", (unsigned)(esp_random() & 0xFF));
    cachedGameSecret = buf;
    gameSecretClaimed = false;
    if (p.begin("sp-game", false)) {
      p.putString("secret", cachedGameSecret);
      p.putBool("claimed", false);
      p.end();
    }
  }
}

String gameSecret() {
  loadGameSecret();
  return cachedGameSecret;
}

bool hasGameSecret() {
  loadGameSecret();
  return gameSecretClaimed;
}

static void markGameSecretClaimed(bool accepted) {
  loadGameSecret();
  if (accepted == gameSecretClaimed) return;
  gameSecretClaimed = accepted;
  Preferences p;
  if (p.begin("sp-game", false)) {
    p.putBool("claimed", accepted);
    p.end();
  }
  Serial.println(accepted ? F("Game secret accepted") : F("Game secret refused (pair again to play for sats)"));
}

void clearGameSecret() {
  Preferences p;
  if (p.begin("sp-game", false)) {
    p.clear();
    p.end();
  }
  cachedGameSecret = "";
  gameSecretClaimed = false;
  gameSecretLoaded = false;  // a new one is made on next use
}

// ---- Referrals (referral_logic.h) ----
// The count on the Ambassador rosette and the count we've acknowledged are
// kept in "satoshi-pet" (so an unpaired pet forgets them with the rest)
static ReferralState referralState;
static bool referralLoaded = false;

static ReferralState &referralStateNow() {
  if (!referralLoaded) {
    referralLoaded = true;
    Preferences p;
    if (p.begin("satoshi-pet", true)) {
      referralState.acked = p.getLong("refSeen", 0);
      p.end();
    }
  }
  return referralState;
}

static void saveReferralAck() {
  Preferences p;
  if (!p.begin("satoshi-pet", false)) return;
  if (referralState.acked > 0) p.putLong("refSeen", referralState.acked);
  else p.remove("refSeen");
  p.end();
}

static void saveReferralCount(int n) {
  Preferences p;
  if (!p.begin("satoshi-pet", false)) return;
  p.putInt("refCount", n);
  p.end();
}

bool referralAlertWaiting(ReferralNotice &out) {
  ReferralState &s = referralStateNow();
  if (!s.alertWaiting) return false;
  out = s.waiting;
  return true;
}

void referralAlertShown() {
  if (referralOnShown(referralStateNow())) saveReferralAck();
  Serial.printf("Referral alert shown: acknowledging %ld\n", referralState.acked);
}

// ---- "Feather in your cap" (feather_logic.h) ----
// Whether the kid has it and has it on, and the award week acknowledged,
// kept in "satoshi-pet" (so an unpaired pet forgets them with the rest)
static FeatherState featherState;
static bool featherLoaded = false;

static FeatherState &featherStateNow() {
  if (!featherLoaded) {
    featherLoaded = true;
    Preferences p;
    if (p.begin("satoshi-pet", true)) {
      String w = p.getString("featherSeen", "");
      if (featherWeekValid(w.c_str())) strcpy(featherState.acked, w.c_str());
      p.end();
    }
  }
  return featherState;
}

static void saveFeatherAck() {
  Preferences p;
  if (!p.begin("satoshi-pet", false)) return;
  if (featherState.acked[0]) p.putString("featherSeen", featherState.acked);
  else p.remove("featherSeen");
  p.end();
}

void saveFeatherLook() {
  Preferences p;
  if (!p.begin("satoshi-pet", false)) return;
  p.putBool("featherOwn", ganamosConfig.feather.owned);
  p.putBool("featherOn", ganamosConfig.feather.on);
  p.end();
}

bool featherAlertWaiting(FeatherNotice &out) {
  FeatherState &s = featherStateNow();
  if (!s.alertWaiting) return false;
  out = s.waiting;
  return true;
}

void featherAlertShown() {
  if (featherOnShown(featherStateNow())) saveFeatherAck();
  Serial.printf("Feather alert shown: acknowledging %s\n", featherState.acked);
}

// ---- "<Rival> beat your score!" (rank_drop_logic.h) ----
// The notice's `at` acknowledged, kept in "satoshi-pet" (so an unpaired pet
// forgets it with the rest), as the feather's week
static RankDropState rankDropState;
static bool rankDropLoaded = false;

static RankDropState &rankDropStateNow() {
  if (!rankDropLoaded) {
    rankDropLoaded = true;
    Preferences p;
    if (p.begin("satoshi-pet", true)) {
      String a = p.getString("rankDropSeen", "");
      if (rankDropAtValid(a.c_str())) strcpy(rankDropState.acked, a.c_str());
      p.end();
    }
  }
  return rankDropState;
}

static void saveRankDropAck() {
  Preferences p;
  if (!p.begin("satoshi-pet", false)) return;
  if (rankDropState.acked[0]) p.putString("rankDropSeen", rankDropState.acked);
  else p.remove("rankDropSeen");
  p.end();
}

bool rankDropAlertWaiting(RankDropNotice &out) {
  RankDropState &s = rankDropStateNow();
  if (!s.alertWaiting) return false;
  out = s.waiting;
  return true;
}

void rankDropAlertShown() {
  if (rankDropOnShown(rankDropStateNow())) saveRankDropAck();
  Serial.printf("Rank drop shown: acknowledging %s\n", rankDropState.acked);
}

// The config request's extra headers, for either connection
template <typename AddHeader>
static void configRequestHeaders(AddHeader add) {
  // Game time: the server answers with this day's total
  String gameDay = gameTimeDay();
  if (gameDay.length()) add("X-Game-Day", gameDay);
  // Payments that arrived after the newest one we've had
  if (creditsCursor().length()) add("X-Credits-Since", creditsCursor());
  // After quiet hours, ask once for last night's summary: the jobs posted
  // during it that are still open (see overnightWindow)
  long nightStart, nightEnd;
  if (overnightWindow(nightStart, nightEnd)) {
    add("X-Overnight", String(nightStart) + "-" + String(nightEnd));
    // Jobs already shown in the night aren't counted again
    if (lastJobSeen().length()) add("X-Night-Seen", lastJobSeen());
  }
  // "Friend joined!" was shown: say so until the server stops sending it
  char referralSeen[24];
  if (referralAckHeader(referralStateNow(), referralSeen)) add("X-Referral-Seen", String(referralSeen));
  // "Top earner!" too
  char featherSeen[FEATHER_WEEK_LEN + 1];
  if (featherAckHeader(featherStateNow(), featherSeen)) add("X-Feather-Seen", String(featherSeen));
  // "<Rival> beat your score!" too (the `at` exactly as it came)
  char rankDropSeen[RD_AT_MAX + 1];
  if (rankDropAckHeader(rankDropStateNow(), rankDropSeen)) add("X-RankDrop-Seen", String(rankDropSeen));
  // Claim our game-room secret until the server has accepted it
  if (!hasGameSecret()) add("X-Game-Secret-Claim", gameSecret());
  // Our version: the server offers a newer signed release (ota_update.h)
  add("X-Firmware-Version", String(FIRMWARE_VERSION));
  add("X-Firmware-Code", String(FIRMWARE_VERSION_CODE));
}

static bool requestConfigOnce(HTTPClient& http, const String& path) {
  lastHttpCode = 0;
  if (!ganamosHttpBegin(http, path)) {
    return false;
  }
  configRequestHeaders([&http](const char *name, const String &value) { http.addHeader(name, value); });
  unsigned long started = millis();
  lastHttpCode = http.GET();
  if (lastHttpCode == 200) {
    return true;
  }
  Serial.printf("Config request failed after %lums: %d %s\n", millis() - started,
                lastHttpCode,
                lastHttpCode < 0 ? HTTPClient::errorToString(lastHttpCode).c_str() : "");
  if (lastHttpCode > 0) {
    // Drain the error body so the connection stays reusable. An unpaired
    // pet's 404 says whether its QR link has been opened (pet setup started)
    String body = http.getString();
    if (lastHttpCode == 404) pairScan.noteAnswer(body.indexOf("\"scanned\":true") >= 0, millis());
  }
  http.end();
  if (lastHttpCode < 0) {
    ganamosHttpReset(); // Transport error: don't reuse this socket
  }
  return false;
}

// A transport error (no HTTP response at all) is retried once on a fresh
// connection: the first request after the radio wakes can fail while the
// network path settles, and one retry is cheaper than showing a warning and
// waiting for the next poll.
static bool requestConfig(HTTPClient& http, const String& path) {
  if (requestConfigOnce(http, path)) return true;
  if (lastHttpCode >= 0 || WiFi.status() != WL_CONNECTED) return false;
  feedWatchdog();
  Serial.println(F("Retrying config request on a new connection"));
  return requestConfigOnce(http, path);
}

// The largest check-in read: 8 KB until 0.1.31, which added `bests` (up to
// about 2 KB with five games of long names)
static const int CONFIG_MAX_BYTES = 12288;

static void configFilter(JsonDocument &filter) {
  filter["success"] = true;
  JsonObject f = filter["config"].to<JsonObject>();
  const char* const fields[] = {
    "deviceId", "petName", "petType", "wearing", "userName", "balance", "coins", "btcPrice",
    "pollInterval", "lastMessage", "lastMessageType", "lastPostTitle",
    "lastSenderName", "gameCost", "gameReward", "lastRejectionId",
    "rejectionMessage", "rejectionPostTitle", "hungerDecayPer24h",
    "happinessDecayPer24h", "coinsEarnedSinceLastSync", "hasNewJob",
    "newJobTitle", "newJobReward", "newJobs", "timezone", "tz", "gameSecretAccepted", "openRooms", "openJobCount", "shopNew",
    // Read below too: a field missing here is dropped before parsing
    "quietStartHour", "quietEndHour", "gameLimitMin", "gameBonusMin", "gameSecondsToday", "overnightJobs", "credits", "creditsCursor", "firmware", "foodCosts", "jobHappiness",
    "releasedGames", "referralCount", "referral", "feather", "featherAward", "bests", "rankDrop",
    "buttonRight"
  };
  for (const char* field : fields) {
    f[field] = true;
  }
}

// Bumped each time a config response is applied. A background response that
// went out before another one was applied (e.g. a game room's own fetch)
// is stale: its credits and job lists were already shown.
static uint32_t configGeneration = 0;
uint32_t configGenerationNow() { return configGeneration; }

static bool applyConfigDoc(JsonDocument &doc);

static bool parseConfigResponse(HTTPClient& http) {
  JsonDocument filter;
  configFilter(filter);
  JsonDocument doc;
  DeserializationError error = parseJsonResponse(http, doc, filter, CONFIG_MAX_BYTES);
  if (error) {
    Serial.println("fetchGanamosConfig: JSON parse error: " + String(error.c_str()));
    return false;
  }
  return applyConfigDoc(doc);
}

static bool applyConfigDoc(JsonDocument &doc) {
  if (!(doc["success"] | false)) {
    return false;
  }
  configGeneration++;

  JsonObjectConst config = doc["config"].as<JsonObjectConst>();
  const char* deviceId = config["deviceId"].as<const char*>();
  if (deviceId && deviceId[0] && ganamosConfig.deviceId != deviceId) {
    ganamosConfig.deviceId = deviceId;
  }
  if (config["petName"].is<const char*>()) assignIfChanged(ganamosConfig.petName, config["petName"]);
  if (config["petType"].is<const char*>()) assignIfChanged(ganamosConfig.petType, config["petType"]);
  // The shop item it wears, or null / absent (older servers) for none
  assignIfChanged(ganamosConfig.wearing, config["wearing"]);
  assignIfChanged(ganamosConfig.userName, config["userName"]);
  if (config["balance"].is<int>()) balanceFromServer = true;
  ganamosConfig.balance = config["balance"] | ganamosConfig.balance;
  ganamosConfig.coins = config["coins"] | 0; // Default to 0 if not present (deprecated)
  ganamosConfig.btcPrice = config["btcPrice"] | ganamosConfig.btcPrice;
  ganamosConfig.pollInterval = config["pollInterval"] | 60; // seconds
  assignIfChanged(ganamosConfig.lastMessage, config["lastMessage"]);
  assignIfChanged(ganamosConfig.lastMessageType, config["lastMessageType"]);
  assignIfChanged(ganamosConfig.lastPostTitle, config["lastPostTitle"]);
  assignIfChanged(ganamosConfig.lastSenderName, config["lastSenderName"]);
  // Pet care costs (with defaults)
  ganamosConfig.gameCost = constrain((int)(config["gameCost"] | 150), 0, 100000);
  // Food prices: snack, meal, feast (absent on older servers: keep ours)
  JsonArrayConst foodCosts = config["foodCosts"].as<JsonArrayConst>();
  if (!foodCosts.isNull() && foodCosts.size() == 3) {
    for (int i = 0; i < 3; i++) {
      int c = foodCosts[i] | 0;
      if (c > 0 && c <= 100000) economyConfig.foodCost[i] = c;
    }
  }
  if (config["jobHappiness"].is<int>()) economyConfig.jobHappiness = constrain(config["jobHappiness"].as<int>(), 0, 100);
  ganamosConfig.gameReward = config["gameReward"] | 15;

  // Parse fix rejection data
  assignIfChanged(ganamosConfig.lastRejectionId, config["lastRejectionId"]);
  assignIfChanged(ganamosConfig.rejectionMessage, config["rejectionMessage"]);
  assignIfChanged(ganamosConfig.rejectionPostTitle, config["rejectionPostTitle"]);

  // Economy parameters (with defaults)
  if (config["hungerDecayPer24h"].is<float>()) {
    economyConfig.hungerDecayPer24h = config["hungerDecayPer24h"].as<float>();
  }
  if (config["happinessDecayPer24h"].is<float>()) {
    economyConfig.happinessDecayPer24h = config["happinessDecayPer24h"].as<float>();
  }

  // Optional POSIX time zone for quiet hours / pet clock
  const char* tz = config["timezone"].is<const char*>() ? config["timezone"].as<const char*>()
                                                        : config["tz"].as<const char*>();
  if (tz) applyServerTimezone(tz);
  // Quiet hours (absent on old servers: keep what we have)
  if (config["quietStartHour"].is<int>() && config["quietEndHour"].is<int>()) {
    applyServerQuietHours(config["quietStartHour"].as<int>(), config["quietEndHour"].as<int>());
  }

  // Game rooms
  ganamosConfig.openRooms = config["openRooms"] | 0;
  // The number on the Jobs menu; a change means the list changed: fetch it
  // in the background so Jobs opens with it (absent on older servers)
  if (config["openJobCount"].is<int>()) {
    int n = constrain(config["openJobCount"].as<int>(), 0, 99);
    if (n != ganamosConfig.openJobCount && jobsListCached) jobsRefreshSoon();
    ganamosConfig.openJobCount = n;
  }
  // This month's new shop item: the Shop sparkles, and a one-time alert
  {
    String was = ganamosConfig.shopNew;
    assignIfChanged(ganamosConfig.shopNew, config["shopNew"]);
    extern void shopNewArrived(const String &id);
    if (ganamosConfig.shopNew.length() && ganamosConfig.shopNew != was) shopNewArrived(ganamosConfig.shopNew);
  }
  // "Button on the right" (right-handed case): the screen flipped 180
  // degrees. Only a real boolean counts; left out (older servers) or the
  // wrong type keeps what's stored. Applied at once when it changes.
  {
    JsonVariantConst b = config["buttonRight"];
    ScreenFlipField f = b.isNull() ? SF_MISSING : !b.is<bool>() ? SF_OTHER : b.as<bool>() ? SF_TRUE : SF_FALSE;
    if (screenFlipSet(screenFlipFromField(f, screenFlipped()))) {
      extern SSD1306Wire display;
      applyScreenOrientation(display);
      // The chip's segment remap only applies to data written after it, and
      // the library sends only the parts of a frame that changed: without a
      // full rewrite, unchanged columns stay in the old orientation (cut-off
      // scraps at one edge until the next wake). resetDisplay() blanks the
      // screen and rewrites all of it; the next frame draws on top.
      display.resetDisplay();
      Serial.printf("Button on the right: %s\n", screenFlipped() ? "on (screen flipped)" : "off");
    }
  }
  // Referrals: the number on the rosette (always sent by servers that have
  // them, 0 for none), and "Friend joined!" while rewards are unseen
  if (config["referralCount"].is<int>()) {
    int n = constrain(config["referralCount"].as<int>(), 0, 100000);
    if (n != ganamosConfig.referralCount) {
      ganamosConfig.referralCount = n;
      saveReferralCount(n);
    }
  }
  {
    JsonVariantConst r = config["referral"];
    ReferralNotice n = referralNoticeFrom(r.is<JsonObjectConst>(), r["amount"] | 0L, r["new"] | 1L, r["count"] | 0L);
    if (referralOnConfig(referralStateNow(), n)) saveReferralAck();
    if (n.present) Serial.printf("Referral: %d new, %ld sats (count %ld)\n", n.fresh, n.amount, n.count);
  }
  // The feather: won and switched on (absent on older servers: keep ours),
  // and "Top earner!" while this week's award is unseen
  {
    JsonVariantConst f = config["feather"];
    if (featherLookOnConfig(ganamosConfig.feather, f.is<JsonObjectConst>(), f["owned"] | false, f["on"] | false))
      saveFeatherLook();
    JsonVariantConst a = config["featherAward"];
    FeatherNotice n = featherNoticeFrom(a.is<JsonObjectConst>(), a["week"] | "", a["sats"] | 0L);
    if (featherOnConfig(featherStateNow(), n)) saveFeatherAck();
    if (n.present) Serial.printf("Feather award: week %s, %ld sats\n", n.week, n.sats);
  }
  // Pushed down a leaderboard: "<Rival> beat your score!" while unseen (the
  // newest, up to 3 days old; absent once it's acknowledged)
  {
    JsonVariantConst r = config["rankDrop"];
    RankDropNotice n = rankDropNoticeFrom(r.is<JsonObjectConst>(), r["game"] | "", r["name"] | "", r["score"] | 0L,
                                          r["rank"] | 0L, r["n"] | 1L, r["at"] | "");
    if (rankDropOnConfig(rankDropStateNow(), n)) saveRankDropAck();
    if (n.present) Serial.printf("Rank drop: %s passed us in %s (%ld), now #%ld, %ld time(s)%s\n", n.name, r["game"] | "?",
                                 (long)n.score, (long)n.rank, (long)n.n, n.game < 0 ? ": not a game here" : "");
  }
  // Games released by the server (shipped hidden in this firmware): an array
  // of ids such as ["pong","satfighter"]. Missing or not a list: none. One
  // string ("pong,satfighter") is read too.
  {
    uint8_t released = 0;
    JsonVariantConst rg = config["releasedGames"];
    if (rg.is<JsonArrayConst>()) {
      for (JsonVariantConst id : rg.as<JsonArrayConst>())
        if (id.is<const char *>()) released |= releasedBitForId(id.as<const char *>());
    } else if (rg.is<const char *>()) {
      released = releasedMaskFromText(rg.as<const char *>());
    }
    releasedGamesApply(released);
  }
  // How the pet stands on each game's leaderboard, for the "close to your
  // best" cues (pb_cues.h). Absent when the server couldn't read it: keep ours.
  if (config["bests"].is<JsonObjectConst>()) {
    String bests;
    serializeJson(config["bests"], bests);
    pbBestsFromConfig(bests.c_str(), bests.length());
  }
  // Game time (sent with 0 when the family has no limit; absent on old servers)
  if (config["gameLimitMin"].is<int>()) {
    gameTimeApplyServer(config["gameLimitMin"].as<int>(), config["gameBonusMin"] | 0,
                        config["gameSecondsToday"] | -1L, gameTimeDay());
  }
  if (config["gameSecretAccepted"].is<bool>()) {
    markGameSecretClaimed(config["gameSecretAccepted"].as<bool>());
  }
  // A newer signed firmware release for this pet (downloaded while it sleeps)
  if (config["firmware"].is<JsonObjectConst>()) otaOffer(config["firmware"].as<JsonObjectConst>());

  // Apply coins earned from server
  int coinsEarned = config["coinsEarnedSinceLastSync"] | 0;
  if (coinsEarned > 0) {
    extern int getLocalCoins();
    extern void setLocalCoins(int coins);
    setLocalCoins(getLocalCoins() + coinsEarned);
  }

  // Each payment that arrived: job rewards, sats sent by family, other
  // gifts. Game wins aren't (the game showed them) and nor are refunds.
  if (config["creditsCursor"].is<const char*>()) {
    extern void queueCreditCelebration(int amount, const String &reason);
    creditsSupported = true;
    for (JsonObjectConst c : config["credits"].as<JsonArrayConst>()) {
      int amount = c["amount"] | 0;
      String kind = c["kind"] | "";
      String title = c["title"] | "";
      if (amount <= 0) continue;
      // Referral rewards: "Friend joined!" shows them (config "referral"),
      // so no "sats earned" as well
      if (creditIsReferral(kind.c_str())) continue;
      if (kind == "fix") {
        queueCreditCelebration(amount, title.length() ? "fix: " + title : String());
        extern void petJobDone();
        petJobDone();  // a job done cheers the pet up
      }
      else if (kind == "transfer") queueCreditCelebration(amount, title.length() ? "sent from " + title : String());
      else if (kind == "other") queueCreditCelebration(amount, title);
    }
    saveCreditsCursor(String(config["creditsCursor"] | ""));
  }

  // Last night's summary (only when we asked): marks that night done, then
  // the "Good morning" announcement if any jobs from it are still open
  if (config["overnightJobs"].is<JsonObjectConst>()) {
    long nightStart, nightEnd;
    if (overnightWindow(nightStart, nightEnd)) markNightSummarized(nightEnd);
    int count = config["overnightJobs"]["count"] | 0;
    long sats = config["overnightJobs"]["sats"] | 0L;
    extern void triggerMorningSummary(int count, long sats);
    if (count > 0) triggerMorningSummary(count, sats);
  }

  // New jobs: queued and announced one at a time (pet_blob.cpp). Newer servers
  // send every unannounced job in newJobs (oldest first); older ones only the
  // newest in hasNewJob / newJobTitle / newJobReward.
  extern void triggerNewJobNotification(String title, int reward, const String &at);
  JsonArrayConst jobs = config["newJobs"].as<JsonArrayConst>();
  if (!jobs.isNull()) {
    for (JsonObjectConst job : jobs) {
      const char* jobTitle = job["title"] | "";
      int jobReward = job["reward"] | 0;
      if (jobTitle[0] && jobReward > 0) triggerNewJobNotification(String(jobTitle), jobReward, String(job["at"] | ""));
    }
    if (jobs.size() > 0) jobsRefreshSoon();
  } else if (config["hasNewJob"] | false) {
    const char* jobTitle = config["newJobTitle"] | "";
    int jobReward = config["newJobReward"] | 0;
    if (jobTitle[0] && jobReward > 0) triggerNewJobNotification(String(jobTitle), jobReward, String());
  }
  return true;
}

// ===== Background config sync (net_worker.h) =====

NetRequest *configAddRequest(NetBatch &batch) {
  String path;
  if (ganamosConfig.deviceId.length() > 0) path = "/api/device/config?deviceId=" + ganamosConfig.deviceId + batteryQuery();
  else if (pairingCode.length() > 0) path = "/api/device/config?pairingCode=" + pairingCode;
  else return nullptr;
  NetRequest *r = batch.add(path, false);
  if (!r) return nullptr;
  r->tag = NET_TAG_CONFIG;
  r->maxResponse = CONFIG_MAX_BYTES;
  // The first request after the radio wakes can fail while the network path
  // settles: one retry on a fresh connection (as requestConfig() does)
  r->retryTransportOnce = true;
  // No config, no uploads: the same order as the blocking sync had
  r->stopUnlessOk = true;
  netAddIdentity(*r);
  configRequestHeaders([r](const char *name, const String &value) { r->header(name, value); });
  return r;
}

ConfigResult configApplyResponse(const NetRequest &r, uint32_t generationAtSend) {
  lastHttpCode = r.code;
  if (r.code != 200) {
    Serial.printf("Config request failed after %lums: %d %s\n", r.tookMs, r.code,
                  r.code < 0 && r.code > NET_NO_WIFI ? HTTPClient::errorToString(r.code).c_str() : "");
    return CONFIG_FAILED;
  }
  if (configGeneration != generationAtSend) {
    Serial.println(F("Config: a newer response was applied meanwhile; skipping this one"));
    return CONFIG_STALE;
  }
  JsonDocument filter;
  configFilter(filter);
  JsonDocument doc;
  DeserializationError error = deserializeJson(doc, r.response, DeserializationOption::Filter(filter));
  if (error) {
    Serial.println("Config: JSON parse error: " + String(error.c_str()));
    return CONFIG_FAILED;
  }
  return applyConfigDoc(doc) ? CONFIG_APPLIED : CONFIG_FAILED;
}

bool fetchGanamosConfig() {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println(F("fetchGanamosConfig: WiFi not connected, skipping"));
    lastHttpCode = 0;
    return false;
  }

  extern bool isPaired;
  HTTPClient& http = ganamosHttp;
  bool haveDeviceId = ganamosConfig.deviceId.length() > 0;
  bool ok = false;

  // Strategy: try deviceId first (stable). The pairing code is only a
  // fallback while pairing is still in progress (no deviceId yet, or the
  // deviceId was rejected and the device is not paired).
  if (haveDeviceId) {
    ok = requestConfig(http, "/api/device/config?deviceId=" + ganamosConfig.deviceId + batteryQuery());
  }
  if (!ok && pairingCode.length() > 0 &&
      (!haveDeviceId || (lastHttpCode == 404 && !isPaired))) {
    feedWatchdog();
    ok = requestConfig(http, "/api/device/config?pairingCode=" + pairingCode);
  }
  if (!ok) {
    return false;
  }

  bool parsed = parseConfigResponse(http);
  http.end();
  return parsed;
}

String pairingCode = "";

// The unpaired pet's code, kept in its own namespace (clearDeviceConfig()
// wipes "satoshi-pet"): see setup_logic.h
static const char PAIR_CODE_NS[] = "pair-code";

static String makePairingCode() {
  // Generate a 6-character alphanumeric code
  String code = "";
  const char chars[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789"; // no 0/O or 1/I: easy to mix up on the small screen

  for (int i = 0; i < 6; i++) {
    code += chars[random(0, sizeof(chars) - 1)];
  }
  return code;
}

String generatePairingCode() {
  // Paired (linking for games with friends): a fresh one each time, not kept
  if (ganamosConfig.deviceId.length() > 0) {
    pairingCode = makePairingCode();
    return pairingCode;
  }
  uint32_t now = (uint32_t)time(nullptr);
  Preferences p;
  String saved;
  uint32_t madeAt = 0;
  if (p.begin(PAIR_CODE_NS, true)) {
    saved = p.getString("code", "");
    madeAt = p.getUInt("at", 0);
    p.end();
  }
  if (pairCodeReusable(saved.length(), madeAt, now)) {
    Serial.println(F("Pairing code: the saved one (still unpaired)"));
    pairingCode = saved;
    pairingCodeTick();  // a clock now: the day counts from here
    return saved;
  }
  String code = makePairingCode();
  if (p.begin(PAIR_CODE_NS, false)) {
    p.putString("code", code);
    p.putUInt("at", now >= CLOCK_VALID_AFTER ? now : 0);
    p.end();
  }
  pairingCode = code;
  return code;
}

void pairingCodeTick() {
  uint32_t now = (uint32_t)time(nullptr);
  if (now < CLOCK_VALID_AFTER || pairingCode.length() != PAIR_CODE_LEN) return;
  Preferences p;
  if (!p.begin(PAIR_CODE_NS, true)) return;
  String saved = p.getString("code", "");
  uint32_t madeAt = p.getUInt("at", 0);
  p.end();
  if (saved != pairingCode || !pairCodeNeedsStamp(saved.length(), madeAt, now)) return;
  if (p.begin(PAIR_CODE_NS, false)) {
    p.putUInt("at", now);
    p.end();
  }
}

void pairingCodeForget() {
  Preferences p;
  if (p.begin(PAIR_CODE_NS, false)) {
    p.clear();
    p.end();
  }
}

Preferences preferences;

bool saveDeviceConfig() {
  preferences.begin("satoshi-pet", false);
  preferences.putString("deviceId", ganamosConfig.deviceId);
  preferences.putString("petName", ganamosConfig.petName);
  preferences.putString("petType", ganamosConfig.petType);
  preferences.putString("wearing", ganamosConfig.wearing);
  preferences.putString("pairingCode", pairingCode);
  preferences.putBool("isPaired", true);
  // Save last known balance, coins, and BTC price to prevent false celebrations and show $0
  preferences.putInt("lastBalance", ganamosConfig.balance);
  preferences.putInt("lastCoins", ganamosConfig.coins);
  preferences.putFloat("lastBtcPrice", ganamosConfig.btcPrice);  // Save BTC price
  preferences.end();
  return true;
}

bool loadDeviceConfig() {
  preferences.begin("satoshi-pet", true);
  bool isPaired = preferences.getBool("isPaired", false);
  String storedDeviceId = preferences.getString("deviceId", "");
  String storedPairingCode = preferences.getString("pairingCode", "");
  int storedBalance = preferences.getInt("lastBalance", 0);
  int storedCoins = preferences.getInt("lastCoins", 0);
  float storedBtcPrice = preferences.getFloat("lastBtcPrice", 0);

  Serial.println("🔐 loadDeviceConfig() - raw values:");
  Serial.println("  isPaired: " + String(isPaired ? "true" : "false"));
  Serial.println("  deviceId: " + maskForLog(storedDeviceId));
  Serial.println("  pairingCode: " + maskForLog(storedPairingCode));
  Serial.println("  lastBalance: " + String(storedBalance));
  Serial.println("  lastCoins: " + String(storedCoins));
  Serial.println("  lastBtcPrice: " + String(storedBtcPrice, 2));

  if (isPaired && storedDeviceId.length() > 0) {
    ganamosConfig.deviceId = storedDeviceId;
    ganamosConfig.petName = preferences.getString("petName", "");
    ganamosConfig.petType = preferences.getString("petType", "");
    ganamosConfig.wearing = preferences.getString("wearing", "");
    ganamosConfig.referralCount = preferences.getInt("refCount", 0);
    ganamosConfig.feather.owned = preferences.getBool("featherOwn", false);
    ganamosConfig.feather.on = preferences.getBool("featherOn", false);
    pairingCode = storedPairingCode;
    // Load last known balance, coins, and BTC price to prevent false celebrations and show $0
    ganamosConfig.balance = storedBalance;
    ganamosConfig.coins = storedCoins;
    ganamosConfig.btcPrice = storedBtcPrice;
    preferences.end();
    Serial.println("✅ loadDeviceConfig succeeded - deviceId restored.");
    return true;
  }

  preferences.end();
  Serial.println("⚠️ loadDeviceConfig failed - no valid pairing found.");
  return false;
}

void clearDeviceConfig() {
  preferences.begin("satoshi-pet", false);
  preferences.clear();
  preferences.end();
  // Referrals went with it: the next kid's pet starts with none
  referralState = ReferralState();
  referralLoaded = true;
  ganamosConfig.referralCount = 0;
  // and the feather
  featherState = FeatherState();
  featherLoaded = true;
  ganamosConfig.feather = FeatherLook();
  // and the rank drop acknowledged
  rankDropState = RankDropState();
  rankDropLoaded = true;
  clearGameSecret();  // a new pairing gets a new one
  pairingCodeForget();  // and a new code: the server has used the old one
}

int loadLastKnownBalance() {
  preferences.begin("satoshi-pet", true);
  int balance = preferences.getInt("lastBalance", 0);
  preferences.end();
  return balance;
}

void saveLastKnownBalance(int balance) {
  preferences.begin("satoshi-pet", false);
  preferences.putInt("lastBalance", balance);
  preferences.end();
}

void saveLastKnownCoins(int coins) {
  preferences.begin("satoshi-pet", false);
  preferences.putInt("lastCoins", coins);
  preferences.end();
}

// ===== WiFi fast-reconnect cache =====
// Stored in its own namespace and only rewritten when the AP changes, so a
// normal reconnect costs no flash writes.
bool loadWifiFastConnect(uint8_t bssid[6], int32_t& channel) {
  Preferences wifiPrefs;
  if (!wifiPrefs.begin("sp-wifi", true)) return false;
  bool ok = false;
  if (wifiPrefs.isKey("bssid") && wifiPrefs.isKey("chan")) {
    ok = wifiPrefs.getBytes("bssid", bssid, 6) == 6;
    channel = wifiPrefs.getInt("chan", 0);
    ok = ok && channel >= 1 && channel <= 14;
  }
  wifiPrefs.end();
  return ok;
}

void saveWifiFastConnect(const uint8_t* bssid, int32_t channel) {
  if (!bssid || channel < 1 || channel > 14) return;
  uint8_t oldBssid[6];
  int32_t oldChannel = 0;
  if (loadWifiFastConnect(oldBssid, oldChannel) && oldChannel == channel &&
      memcmp(oldBssid, bssid, 6) == 0) {
    return;
  }
  Preferences wifiPrefs;
  if (!wifiPrefs.begin("sp-wifi", false)) return;
  wifiPrefs.putBytes("bssid", bssid, 6);
  wifiPrefs.putInt("chan", channel);
  wifiPrefs.end();
}

void clearWifiFastConnect() {
  Preferences wifiPrefs;
  if (!wifiPrefs.begin("sp-wifi", false)) return;
  wifiPrefs.clear();
  wifiPrefs.end();
}

static void resetScoreResponse(GameScoreResponse &response) {
  response.success = false;
  response.isNewHighScore = false;
  response.isPersonalBest = false;
  response.personalBest = 0;
  response.yourRank = 0;
  response.currentScoreRank = 0;
  response.leaderboardCount = 0;
  response.hasPersonalEntry = false;
  response.personalEntry = {};
}

// The score POST for the game-over screen (sent by the background worker while
// the screen keeps animating). nullptr without a device id.
NetRequest *gameScoreAddRequest(NetBatch &batch, int score, uint8_t game) {
  if (score < 0 || ganamosConfig.deviceId.length() == 0) return nullptr;
  JsonDocument payloadDoc;
  payloadDoc["score"] = score;
  payloadDoc["game"] = petGameApiName(game);
  String payload;
  serializeJson(payloadDoc, payload);
  NetRequest *r = batch.add("/api/device/game-score?deviceId=" + ganamosConfig.deviceId, true, payload);
  if (!r) return nullptr;
  r->tag = NET_TAG_SCORE_SUBMIT;
  r->maxResponse = 4096;   // the top 5 and, since 0.1.31, this game's `bests`
  netAddIdentity(*r);
  return r;
}

// Reads the server's answer to that POST: leaderboard, ranks, personal best
bool gameScoreParseResponse(const NetRequest &r, int score, uint8_t game, GameScoreResponse &response) {
  resetScoreResponse(response);
  if (r.code != 200) return false;
  const String &body = r.response;

  // Safety checks
  if (body.length() > 4096 || !body.startsWith("{")) {
    return false;
  }

  JsonDocument doc;
  DeserializationError error = deserializeJson(doc, body);
  if (error) {
    return false;
  }

  response.success = doc["success"] | false;
  response.isNewHighScore = doc["isNewHighScore"] | false;
  response.isPersonalBest = doc["isPersonalBest"] | false;
  response.personalBest = doc["personalBest"] | score;
  response.yourRank = doc["yourRank"] | 0;
  response.currentScoreRank = doc["currentScoreRank"] | 0;
  // This game's standing after the score (pb_cues.h); absent on older servers
  if (response.success && doc["bests"].is<JsonObjectConst>()) {
    String bests;
    serializeJson(doc["bests"], bests);
    pbBestsFromScore(game, bests.c_str(), bests.length());
  }

  JsonArrayConst leaderboard = doc["leaderboard"].as<JsonArrayConst>();
  if (!leaderboard.isNull()) {
    int idx = 0;
    for (JsonVariantConst entry : leaderboard) {
      if (idx >= 4) break;

      if (!entry.is<JsonObjectConst>()) {
        continue;
      }

      LeaderboardEntry &slot = response.leaderboard[idx];
      slot.rank = entry["rank"] | (idx + 1);

      // Safety: Limit pet name length to prevent buffer issues
      const char* name = entry["petName"].as<const char*>();
      if (name && strlen(name) > 0) {
        slot.petName = String(name).substring(0, 20); // Max 20 chars
      } else {
        slot.petName = "Pet";
      }

      slot.score = entry["score"] | 0;
      slot.isYou = entry["isYou"] | false;
      response.leaderboardCount = idx + 1;
      idx++;
    }
  }

  if (doc["yourEntry"].is<JsonObjectConst>()) {
    JsonObjectConst personal = doc["yourEntry"].as<JsonObjectConst>();
    response.hasPersonalEntry = true;
    response.personalEntry.rank = personal["rank"] | response.yourRank;
    const char* personalName = personal["petName"].as<const char*>();
    response.personalEntry.petName = personalName ? String(personalName) : ganamosConfig.petName;
    response.personalEntry.score = personal["score"] | response.personalBest;
    response.personalEntry.isYou = true;
  }

  return response.success;
}

// A queued score's answer (economy.cpp): only its `bests`, for that game
void gameScoreReadBests(const String &body, uint8_t game) {
  if (body.indexOf("\"bests\"") < 0) return;
  JsonDocument filter;
  filter["bests"] = true;
  JsonDocument doc;
  if (deserializeJson(doc, body, DeserializationOption::Filter(filter))) return;
  if (!doc["bests"].is<JsonObjectConst>()) return;
  String bests;
  serializeJson(doc["bests"], bests);
  pbBestsFromScore(game, bests.c_str(), bests.length());
}

int getLastHttpCode() {
  return lastHttpCode;
}

// Mark a job as complete - sends request to server which emails the poster
bool markJobComplete(String jobId, NetIdleFn idle, void *ctx) {
  if (ganamosConfig.deviceId.length() == 0) {
    Serial.println("markJobComplete: No deviceId");
    return false;
  }

  if (jobId.length() == 0) {
    Serial.println("markJobComplete: No jobId");
    return false;
  }
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("markJobComplete: WiFi not connected");
    return false;
  }

  JsonDocument doc;
  doc["jobId"] = jobId;
  String payload;
  serializeJson(doc, payload);

  Serial.println("📋 Marking job complete: " + jobId);

  // Not repeated if it fails (a lost answer would make a retry look like a
  // failure: "already claimed"), so on a fresh connection, not a kept-alive
  // one the server may have closed, and with time for a slow server. Sent by
  // the background worker while the "Sending..." plane keeps flying.
  NetRequest req;
  req.path = "/api/device/job-complete?deviceId=" + ganamosConfig.deviceId;
  req.post = true;
  req.body = payload;
  req.tag = NET_TAG_OTHER;
  req.timeoutMs = JOBS_HTTP_TIMEOUT_MS;
  req.maxResponse = 2048;
  req.freshConnection = true;
  netAddIdentity(req);
  netRunAndWait(req, JOBS_HTTP_TIMEOUT_MS + 10000, idle, ctx);

  bool success = false;
  if (req.code == 200) {
    JsonDocument filter;
    filter["success"] = true;
    JsonDocument responseDoc;
    DeserializationError error = deserializeJson(responseDoc, req.response, DeserializationOption::Filter(filter));
    if (!error && (responseDoc["success"] | false)) {
      success = true;
      Serial.println("✅ Job marked complete - notification sent to poster");
    } else {
      Serial.println("❌ Server returned error for job completion");
    }
  } else {
    Serial.println("❌ Job complete request failed (HTTP " + String(req.code) + ")");
  }
  return success;
}


