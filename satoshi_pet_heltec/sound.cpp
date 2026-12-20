#include "sound.h"
#include <esp_task_wdt.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#ifndef BUZZER_PIN
#define BUZZER_PIN 48  // Piezo buzzer pin (matches satoshi_pet_heltec.ino / pet_blob.h)
#endif

// Case v2 wiring: the buzzer sits on the last two holes at the board's keyring
// end, GPIO 46 (tone) and GPIO 45 (held LOW as its ground), so neither lead
// runs to the GND pin at the USB-C end. Earlier pets wire it to GPIO 48 + GND.
// Both outputs share one LEDC channel, so one build drives either wiring.
// (45 and 46 are strapping pins: both default LOW at reset, which is what they
// need for a normal boot, and the buzzer coil between them keeps them equal.)
#ifndef BUZZER_PIN_ALT
#define BUZZER_PIN_ALT 46
#endif
#ifndef BUZZER_LOW_PIN
#define BUZZER_LOW_PIN 45
#endif
#define BUZZER_LEDC_CHANNEL 7
#define BUZZER_LEDC_BITS    10

static bool s_init = false;

// The sequencer runs on its own esp_timer (every 5 ms while a sequence plays),
// so a note never hangs on when the code that started it goes on to block (a
// game loop, an HTTP request, a long screen). soundUpdate() is still safe to
// call and does the same step. A mutex guards the state and the buzzer, as the
// timer runs in its own task.
static SemaphoreHandle_t s_lock = nullptr;
static esp_timer_handle_t s_timer = nullptr;
static const uint64_t TICK_US = 5000;

static void tickCallback(void *);

void soundInit() {
  if (s_init) return;
  pinMode(BUZZER_LOW_PIN, OUTPUT);
  digitalWrite(BUZZER_LOW_PIN, LOW);
  ledcAttachChannel(BUZZER_PIN, 2000, BUZZER_LEDC_BITS, BUZZER_LEDC_CHANNEL);
  ledcAttachChannel(BUZZER_PIN_ALT, 2000, BUZZER_LEDC_BITS, BUZZER_LEDC_CHANNEL);
  ledcWrite(BUZZER_PIN, 0);  // silent: both outputs low
  s_lock = xSemaphoreCreateMutex();
  esp_timer_create_args_t args = {};
  args.callback = &tickCallback;
  args.name = "sound";
  esp_timer_create(&args, &s_timer);
  s_init = true;
}

static void buzzerTone(uint16_t freq) {
  ledcWriteTone(BUZZER_PIN, freq);  // the channel drives both outputs
}

static void buzzerOff() {
  ledcWrite(BUZZER_PIN, 0);
}

extern bool isQuietHours();  // defined in satoshi_pet_heltec.ino

static const ToneNote* s_notes = nullptr;
static uint8_t s_count = 0;
static uint8_t s_index = 0;
static unsigned long s_noteStart = 0;
static volatile bool s_active = false;

// All below run with s_lock held
static void startNote(uint8_t index) {
  s_index = index;
  s_noteStart = millis();
  uint16_t freq = s_notes[index].freq;
  if (freq > 0) {
    buzzerTone(freq);
  } else {
    buzzerOff();
  }
}

static void stopLocked() {
  buzzerOff();
  s_active = false;
  s_notes = nullptr;
  s_count = 0;
  s_index = 0;
  if (s_timer && esp_timer_is_active(s_timer)) esp_timer_stop(s_timer);
}

static void stepLocked() {
  if (!s_active) return;
  if (millis() - s_noteStart < s_notes[s_index].ms) return;
  uint8_t next = s_index + 1;
  if (next >= s_count) {
    stopLocked();
    return;
  }
  startNote(next);
}

static void tickCallback(void *) {
  // Skip this tick if the main task holds the lock; the next one is 5 ms away
  if (xSemaphoreTake(s_lock, 0) != pdTRUE) return;
  stepLocked();
  xSemaphoreGive(s_lock);
}

void soundStop() {
  if (!s_init) return;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  stopLocked();
  xSemaphoreGive(s_lock);
}

void soundPlay(const ToneNote* notes, uint8_t count, bool respectQuietHours) {
  if (!notes || count == 0) return;
  if (respectQuietHours && isQuietHours()) return;
  if (!s_init) soundInit();
  xSemaphoreTake(s_lock, portMAX_DELAY);
  s_notes = notes;
  s_count = count;
  s_active = true;
  startNote(0);
  if (!esp_timer_is_active(s_timer)) esp_timer_start_periodic(s_timer, TICK_US);
  xSemaphoreGive(s_lock);
}

void soundUpdate() {
  if (!s_init || !s_active) return;
  if (xSemaphoreTake(s_lock, 0) != pdTRUE) return;  // the timer is stepping it
  stepLocked();
  xSemaphoreGive(s_lock);
}

bool soundBusy() {
  return s_active;
}

void soundFinish() {
  // Feed the watchdog only if this task is on it (setup and the Wi-Fi
  // portal run with it off, and resetting then just logs an error)
  bool onWatchdog = esp_task_wdt_status(NULL) == ESP_OK;
  while (s_active) {
    soundUpdate();
    if (onWatchdog) esp_task_wdt_reset();
    delay(2);
  }
}

void soundPlayBlocking(const ToneNote* notes, uint8_t count, bool respectQuietHours) {
  soundPlay(notes, count, respectQuietHours);
  soundFinish();
}
