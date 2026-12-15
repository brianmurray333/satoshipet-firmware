#include "net_worker.h"

#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_task_wdt.h>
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

static void runBatch(NetBatch &b) {
  // Created once, on this task: one TLS connection used only here
  static WiFiClientSecure *client = nullptr;
  static HTTPClient http;
  if (!client) {
    client = new WiFiClientSecure();
    client->setCACert(ganamosRootCAs());
    client->setHandshakeTimeout(5);
  }
  bool skipRest = false;
  for (uint8_t i = 0; i < b.count; i++) {
    NetRequest &r = b.req[i];
    if (skipRest || s_cancel) {
      r.code = NET_SKIPPED;
      continue;
    }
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
  // Frees the TLS buffers until the next batch (a minute or more away)
  client->stop();
}

static void workerTask(void *) {
  for (;;) {
    NetBatch *b = nullptr;
    if (xQueueReceive(s_inbox, &b, portMAX_DELAY) != pdTRUE || !b) continue;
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
    esp_task_wdt_reset();
    delay(10);
  }
  return !s_running;
}
