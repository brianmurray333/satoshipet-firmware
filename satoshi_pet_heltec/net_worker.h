#ifndef NET_WORKER_H
#define NET_WORKER_H

// Background network requests to the Ganamos server.
//
// A sync (config poll, spend/score uploads, game-time report) used to run in
// loop() and block it for one to over ten seconds: the pet stopped moving and
// a button press got no chirp until it finished. Now a FreeRTOS task on the
// other core does the HTTPS work with its own TLS connection, and loop() keeps
// drawing and reading buttons meanwhile.
//
// Threading rule: the worker only touches the NetBatch it was handed (and
// WiFi/HTTP). Every request is built on the main loop, and every result is
// applied on the main loop, by the batch's onDone callback run from
// netWorkerPoll(). Game state is never touched from the worker.

#include <Arduino.h>

static const int NET_MAX_REQUESTS = 12;
static const int NET_MAX_HEADERS = 7;

// What a batch is for; netWorkerPoll() can be limited to some kinds.
enum NetKind : uint8_t {
  NET_KIND_SYNC = 1,   // the periodic config sync and uploads
  NET_KIND_SCORE = 2,  // a game score someone is waiting to see
};

// Request tags (NetRequest::tag), so each module finds its own results
enum NetTag : uint8_t {
  NET_TAG_CONFIG = 1,
  NET_TAG_SPEND,
  NET_TAG_SCORE_UPLOAD,
  NET_TAG_GAME_TIME,
  NET_TAG_SCORE_SUBMIT,
};

// Codes the worker sets besides HTTP status codes and HTTPClient's own
// negative transport errors.
static const int NET_SKIPPED = 0;            // not attempted (an earlier request failed, or cancelled)
static const int NET_NO_WIFI = -100;
static const int NET_LOW_MEMORY = -101;
static const int NET_RESPONSE_TOO_BIG = -102;

struct NetRequest {
  uint8_t tag = 0;           // the caller's own label (which module, which kind)
  char ref[40] = {0};        // the caller's id for it (spend id, score id...)
  bool post = false;
  String path;               // e.g. "/api/device/config?deviceId=..."
  String body;
  String headerNames[NET_MAX_HEADERS];
  String headerValues[NET_MAX_HEADERS];
  uint8_t headerCount = 0;
  uint16_t timeoutMs = 5000;
  int maxResponse = 4096;    // a bigger body counts as a failure
  bool retryTransportOnce = false;  // no response at all: try once more on a fresh connection
  bool stopUnlessOk = false;        // anything but a 200 skips the rest of the batch
  bool stopOnBusy = false;          // a 429 or 5xx skips the rest (try again next sync)

  // Filled in by the worker
  int code = NET_SKIPPED;
  String response;
  unsigned long tookMs = 0;

  void header(const char *name, const String &value) {
    if (headerCount < NET_MAX_HEADERS) {
      headerNames[headerCount] = name;
      headerValues[headerCount] = value;
      headerCount++;
    }
  }
  bool ok() const { return code == 200; }
};

struct NetBatch;
typedef void (*NetDoneFn)(NetBatch *batch);

struct NetBatch {
  uint8_t kind = NET_KIND_SYNC;
  NetRequest req[NET_MAX_REQUESTS];
  uint8_t count = 0;
  bool stopOnTransportError = true;  // no connection: skip the rest
  NetDoneFn onDone = nullptr;        // runs on the main loop, then the batch is deleted
  uint32_t token = 0;                // the caller's own

  // nullptr when full
  NetRequest *add(const String &path, bool post, const String &body = String()) {
    if (count >= NET_MAX_REQUESTS) return nullptr;
    NetRequest &r = req[count++];
    r.path = path;
    r.post = post;
    r.body = body;
    return &r;
  }
};

// Starts the task (once). False if it couldn't be created; callers then
// fall back to doing nothing in the background.
bool netWorkerBegin();

// Hands a heap-allocated batch to the worker. False (and the batch is not
// taken) while the worker has one already or isn't running.
bool netWorkerSubmit(NetBatch *batch);

// The worker is running a batch.
bool netWorkerBusy();

// Main loop only: runs onDone for finished batches of the given kinds (a
// bit mask of NetKind) and deletes them.
void netWorkerPoll(uint8_t kinds = 0xFF);

// Asks a running batch to stop after its current request.
void netWorkerCancel();

// Main loop only, before turning the radio off or changing its mode: cancels
// what's running and waits (calling idle() if given) until the worker is idle,
// at most maxMs. True when idle.
bool netWorkerStopAndWait(unsigned long maxMs, void (*idle)() = nullptr);

#endif
