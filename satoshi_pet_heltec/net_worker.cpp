#include "net_worker.h"

#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_task_wdt.h>
#include "watchdog.h"
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

// config.cpp
const char *ganamosBaseUrl();
const char *ganamosRootCAs();

// TLS needs about 40 KB while a connection is open; below this the request is
// skipped (and retried next sync) rather than risk running out of memory.
static const uint32_t NET_MIN_FREE_HEAP = 60000;
static const uint32_t NET_TASK_STACK = 16384;
static const int NET_DONE_SLOTS = 4;

static TaskHandle_t s_task = nullptr;
static QueueHandle_t s_inbox = nullptr;       // depth 1: the batch to run
static volatile bool s_running = false;       // a batch is queued or running
static volatile bool s_cancel = false;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static NetBatch *s_done[NET_DONE_SLOTS] = {nullptr};

static void runOne(HTTPClient &http, WiFiClientSecure &client, NetRequest &r) {
  unsigned long started = millis();
  r.response = String();
  if (WiFi.status() != WL_CONNECTED) {
    r.code = NET_NO_WIFI;
    return;
  }
  if (ESP.getFreeHeap() < NET_MIN_FREE_HEAP && !client.connected()) {
    r.code = NET_LOW_MEMORY;
    return;
  }
  if (!http.begin(client, String(ganamosBaseUrl()) + r.path)) {
    r.code = HTTPC_ERROR_CONNECTION_REFUSED;
    return;
  }
  http.setReuse(true);
  http.setConnectTimeout(r.timeoutMs);
  http.setTimeout(r.timeoutMs);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  for (uint8_t i = 0; i < r.headerCount; i++) {
    http.addHeader(r.headerNames[i], r.headerValues[i]);
  }
  http.addHeader("Content-Type", "application/json");
  r.code = r.post ? http.POST(r.body) : http.GET();
  if (r.code > 0) {
    int size = http.getSize();
    if (size > r.maxResponse) {
      r.code = NET_RESPONSE_TOO_BIG;
      http.end();
      client.stop();  // the unread body would be in the way of the next request
    } else {
      r.response = http.getString();  // also drains error bodies so keep-alive works
      http.end();
      if ((int)r.response.length() > r.maxResponse) {
        r.response = String();
        r.code = NET_RESPONSE_TOO_BIG;
      }
    }
  } else {
    http.end();
    client.stop();  // transport error: don't reuse this socket
  }
  r.tookMs = millis() - started;
}

// Created once, on this task: one TLS connection used only here
static WiFiClientSecure *s_client = nullptr;
static HTTPClient s_http;
static unsigned long s_lastUsed = 0;
static volatile bool s_resetConnection = false;
// A kept-open connection (keepOpen batches, e.g. a game room's 2 s polls)
// is closed after this long unused: the server has likely dropped it, and
// TLS holds about 40 KB meanwhile.
static const unsigned long NET_KEEPALIVE_MS = 10000;

static void runBatch(NetBatch &b) {
  if (!s_client) {
    s_client = new WiFiClientSecure();
    s_client->setCACert(ganamosRootCAs());
    s_client->setHandshakeTimeout(5);
  }
  WiFiClientSecure *client = s_client;
  HTTPClient &http = s_http;
  if (s_resetConnection || millis() - s_lastUsed > NET_KEEPALIVE_MS) client->stop();
  s_resetConnection = false;
  bool skipRest = false;
  for (uint8_t i = 0; i < b.count; i++) {
    NetRequest &r = b.req[i];
    if (skipRest || s_cancel) {
      r.code = NET_SKIPPED;
      continue;
    }
    if (r.freshConnection) client->stop();
    runOne(http, *client, r);
    if (r.code < 0 && r.code != NET_NO_WIFI && r.code != NET_LOW_MEMORY && r.retryTransportOnce &&
        !s_cancel && WiFi.status() == WL_CONNECTED) {
      Serial.printf("Net: retrying a request after %lums (%d)\n", r.tookMs, r.code);
      runOne(http, *client, r);
    }
    if (r.code < 0 && b.stopOnTransportError) skipRest = true;
    if (r.code != 200 && r.stopUnlessOk) skipRest = true;
    if (r.stopOnBusy && (r.code == 429 || r.code >= 500)) skipRest = true;
  }
  // Frees the TLS buffers until the next batch, unless another one is
  // expected within seconds (then the idle timeout in workerTask closes it)
  if (!b.keepOpen) client->stop();
  s_lastUsed = millis();
}

static void workerTask(void *) {
  for (;;) {
    NetBatch *b = nullptr;
    if (xQueueReceive(s_inbox, &b, pdMS_TO_TICKS(NET_KEEPALIVE_MS)) != pdTRUE || !b) {
      // Nothing for a while: close a kept-open connection to free its memory
      if (s_client && (s_resetConnection || millis() - s_lastUsed > NET_KEEPALIVE_MS)) s_client->stop();
      continue;
    }
    runBatch(*b);
    // Hand it back; netWorkerPoll() on the main loop applies it
    bool stored = false;
    while (!stored) {
      portENTER_CRITICAL(&s_mux);
      for (int i = 0; i < NET_DONE_SLOTS && !stored; i++) {
        if (!s_done[i]) {
          s_done[i] = b;
          stored = true;
        }
      }
      if (stored) {
        s_running = false;
        s_cancel = false;
      }
      portEXIT_CRITICAL(&s_mux);
      if (!stored) vTaskDelay(pdMS_TO_TICKS(50));  // main loop hasn't collected yet
    }
  }
}

bool netWorkerBegin() {
  if (s_task) return true;
  s_inbox = xQueueCreate(1, sizeof(NetBatch *));
  if (!s_inbox) return false;
  // Core 0, beside the WiFi stack; the Arduino loop runs on core 1
  if (xTaskCreatePinnedToCore(workerTask, "net", NET_TASK_STACK, nullptr, 1, &s_task, 0) != pdPASS) {
    s_task = nullptr;
    return false;
  }
  return true;
}

bool netWorkerSubmit(NetBatch *batch) {
  if (!s_task || !batch) return false;
  portENTER_CRITICAL(&s_mux);
  bool busy = s_running;
  if (!busy) {
    s_running = true;
    s_cancel = false;
  }
  portEXIT_CRITICAL(&s_mux);
  if (busy) return false;
  if (xQueueSend(s_inbox, &batch, 0) != pdTRUE) {
    s_running = false;
    return false;
  }
  return true;
}

bool netWorkerBusy() { return s_running; }

void netWorkerPoll(uint8_t kinds) {
  for (int i = 0; i < NET_DONE_SLOTS; i++) {
    NetBatch *b = nullptr;
    portENTER_CRITICAL(&s_mux);
    if (s_done[i] && (s_done[i]->kind & kinds)) {
      b = s_done[i];
      s_done[i] = nullptr;
    }
    portEXIT_CRITICAL(&s_mux);
    if (b) {
      if (b->onDone) b->onDone(b);
      delete b;
    }
  }
}

void netWorkerCancel() {
  if (s_running) s_cancel = true;
}

bool netWorkerStopAndWait(unsigned long maxMs, void (*idle)()) {
  if (!s_running) return true;
  netWorkerCancel();
  unsigned long start = millis();
  while (s_running && millis() - start < maxMs) {
    if (idle) idle();
    feedWatchdog();
    delay(10);
  }
  return !s_running;
}

void netWorkerResetConnection() { s_resetConnection = true; }

// ===== One request someone is waiting on =====
static uint32_t s_waitToken = 0;
static bool s_waitDone = false;
static NetRequest *s_waitOut = nullptr;

static void waitAnswered(NetBatch *b) {
  // An answer that comes after the caller gave up changes nothing
  if (b->token != s_waitToken || !s_waitOut || b->count == 0) return;
  *s_waitOut = b->req[0];
  s_waitDone = true;
}

bool netRunAndWait(NetRequest &req, unsigned long maxMs, NetIdleFn idle, void *ctx) {
  NetBatch *b = new NetBatch();
  b->kind = NET_KIND_WAIT;
  b->req[0] = req;
  b->count = 1;
  b->keepOpen = true;  // a game room's next request usually follows within seconds
  b->token = ++s_waitToken;
  b->onDone = waitAnswered;
  s_waitOut = &req;
  s_waitDone = false;
  netWorkerCancel();  // a background sync stops after its current request
  bool submitted = false;
  unsigned long start = millis();
  while (true) {
    unsigned long t = millis() - start;
    if (!submitted) {
      if (netWorkerSubmit(b)) submitted = true;
      else if (!s_running) break;  // no worker
    }
    if (submitted) netWorkerPoll(NET_KIND_WAIT);
    if (s_waitDone || t >= maxMs) break;
    if (idle && !idle(ctx, t)) break;  // the caller gave up (e.g. a tap to cancel)
    feedWatchdog();
    delay(10);
  }
  if (!submitted) delete b;
  bool answered = s_waitDone;
  s_waitOut = nullptr;
  s_waitToken++;  // a late answer is ignored
  if (!answered) {
    req.code = submitted ? HTTPC_ERROR_READ_TIMEOUT : HTTPC_ERROR_CONNECTION_REFUSED;
    req.response = String();
  }
  return answered;
}
