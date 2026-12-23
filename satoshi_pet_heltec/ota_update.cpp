#include "ota_update.h"
#include "ota_pubkey.h"
#include "version.h"
#include "config.h"
#include "ota_notice_logic.h"

#include <HTTPClient.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
// Crypto: the legacy mbedtls API where the core still has it (arduino-esp32
// 3.x); PSA Crypto where it doesn't (4.x, mbedtls 4 made the legacy headers
// private). Either way: SHA-256 and an ECDSA P-256 signature check.
#if __has_include(<mbedtls/sha256.h>)
#define OTA_LEGACY_MBEDTLS 1
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>
#else
#define OTA_LEGACY_MBEDTLS 0
#include <psa/crypto.h>
#endif

// config.cpp
const char *ganamosBaseUrl();
const char *ganamosRootCAs();

static const char *OTA_NS = "ota";
static const int OTA_MAX_TRIES = 3;                          // restarts before it's proven: then roll back
static const unsigned long OTA_PROVE_WITHIN_MS = 30UL * 60UL * 1000UL;
static const unsigned long OTA_INSTALL_IDLE_MS = 4UL * 60UL * 1000UL;  // press-free before installing
static const int OTA_MIN_BATTERY = 40;                       // % to download on battery
static const uint32_t OTA_MIN_FREE_HEAP = 70000;

// ----- the offer (main loop only) -----
struct OtaOffer {
  bool valid = false;
  String version;
  uint32_t code = 0;
  uint32_t size = 0;
  String sha256;      // hex
  String signature;   // base64 DER
  String path;
};
static OtaOffer s_offer;

// ----- the download task -----
enum OtaState : uint8_t { OTA_IDLE, OTA_DOWNLOADING, OTA_FAILED, OTA_READY };
static volatile OtaState s_state = OTA_IDLE;
static volatile bool s_cancel = false;
static TaskHandle_t s_task = nullptr;
static OtaOffer s_job;              // copied for the task when it starts
static String s_jobDevice;
static const esp_partition_t *s_target = nullptr;
static uint32_t s_readyCode = 0;
static String s_readyVersion;
static unsigned long s_retryAt = 0;  // after a failure, wait before trying again

// ----- after an update -----
static bool s_pendingProof = false;  // running a new version that hasn't synced yet
static bool s_quietBoot = false;   // first start after installing: no splash, screen off
static String s_notice;            // "New me!" still to show (its version), or empty

static bool hexEquals(const uint8_t *hash, const String &hex) {
  if (hex.length() != 64) return false;
  char buf[65];
  for (int i = 0; i < 32; i++) snprintf(buf + i * 2, 3, "%02x", hash[i]);
  return hex.equalsIgnoreCase(buf);
}

// Base64 (standard alphabet, padding optional); false on anything else
static bool base64Decode(const char *in, size_t inLen, uint8_t *out, size_t outCap, size_t &outLen) {
  uint32_t acc = 0;
  int bits = 0;
  outLen = 0;
  for (size_t i = 0; i < inLen; i++) {
    char c = in[i];
    int v;
    if (c >= 'A' && c <= 'Z') v = c - 'A';
    else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
    else if (c >= '0' && c <= '9') v = c - '0' + 52;
    else if (c == '+') v = 62;
    else if (c == '/') v = 63;
    else if (c == '=' || c == '\n' || c == '\r') continue;
    else return false;
    acc = (acc << 6) | (uint32_t)v;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      if (outLen >= outCap) return false;
      out[outLen++] = (uint8_t)(acc >> bits);
    }
  }
  return true;
}

// ----- SHA-256, streamed -----
struct OtaHash {
#if OTA_LEGACY_MBEDTLS
  mbedtls_sha256_context ctx;
  bool begin() { mbedtls_sha256_init(&ctx); return mbedtls_sha256_starts(&ctx, 0) == 0; }
  bool update(const uint8_t *d, size_t n) { return mbedtls_sha256_update(&ctx, d, n) == 0; }
  bool finish(uint8_t out[32]) { bool ok = mbedtls_sha256_finish(&ctx, out) == 0; mbedtls_sha256_free(&ctx); return ok; }
  void abort() { mbedtls_sha256_free(&ctx); }
#else
  psa_hash_operation_t op = PSA_HASH_OPERATION_INIT;
  bool begin() { return psa_crypto_init() == PSA_SUCCESS && psa_hash_setup(&op, PSA_ALG_SHA_256) == PSA_SUCCESS; }
  bool update(const uint8_t *d, size_t n) { return psa_hash_update(&op, d, n) == PSA_SUCCESS; }
  bool finish(uint8_t out[32]) { size_t len = 0; return psa_hash_finish(&op, out, 32, &len) == PSA_SUCCESS && len == 32; }
  void abort() { psa_hash_abort(&op); }
#endif
};

#if !OTA_LEGACY_MBEDTLS
// DER ECDSA signature -> raw r||s (32 bytes each), as PSA wants it
static bool derSignatureToRaw(const uint8_t *der, size_t len, uint8_t raw[64]) {
  size_t i = 0;
  if (len < 8 || der[i++] != 0x30) return false;
  size_t seqLen = der[i++];
  if (seqLen & 0x80) {  // long form (only 0x81 can occur here)
    if (seqLen != 0x81 || i >= len) return false;
    seqLen = der[i++];
  }
  if (i + seqLen != len) return false;
  for (int part = 0; part < 2; part++) {
    if (i + 2 > len || der[i++] != 0x02) return false;
    size_t n = der[i++];
    if (n == 0 || i + n > len) return false;
    const uint8_t *v = der + i;
    i += n;
    while (n > 32 && *v == 0) { v++; n--; }  // drop sign padding
    if (n > 32) return false;
    memset(raw + part * 32, 0, 32 - n);
    memcpy(raw + part * 32 + (32 - n), v, n);
  }
  return i == len;
}

// PEM public key (SubjectPublicKeyInfo, P-256) -> the 65-byte uncompressed point
static bool pemToPoint(const char *pem, uint8_t point[65]) {
  const char *begin = strstr(pem, "-----BEGIN PUBLIC KEY-----");
  const char *end = strstr(pem, "-----END PUBLIC KEY-----");
  if (!begin || !end || end <= begin) return false;
  begin += strlen("-----BEGIN PUBLIC KEY-----");
  uint8_t der[128];
  size_t derLen = 0;
  if (!base64Decode(begin, end - begin, der, sizeof(der), derLen) || derLen < 65) return false;
  // A P-256 key ends with its point: 0x04 then X and Y
  if (der[derLen - 65] != 0x04) return false;
  memcpy(point, der + derLen - 65, 65);
  return true;
}
#endif

// The owner's signature over the manifest, checked with the built-in key
static bool signatureOk(const OtaOffer &o) {
  if (!OTA_PUBLIC_KEY_PEM[0]) return false;
  String manifest = "satoshipet-fw|" + o.version + "|" + String(o.code) + "|" + String(o.size) + "|" + o.sha256;
  manifest.toLowerCase();
  uint8_t sig[160];
  size_t sigLen = 0;
  if (!base64Decode(o.signature.c_str(), o.signature.length(), sig, sizeof(sig), sigLen) || sigLen < 8) return false;
#if OTA_LEGACY_MBEDTLS
  uint8_t hash[32];
  OtaHash h;
  if (!h.begin() || !h.update((const uint8_t *)manifest.c_str(), manifest.length()) || !h.finish(hash)) return false;
  mbedtls_pk_context pk;
  mbedtls_pk_init(&pk);
  bool ok = mbedtls_pk_parse_public_key(&pk, (const uint8_t *)OTA_PUBLIC_KEY_PEM, sizeof(OTA_PUBLIC_KEY_PEM)) == 0 &&
            mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA256, hash, sizeof(hash), sig, sigLen) == 0;
  mbedtls_pk_free(&pk);
  return ok;
#else
  uint8_t point[65], raw[64];
  if (!pemToPoint(OTA_PUBLIC_KEY_PEM, point) || !derSignatureToRaw(sig, sigLen, raw)) return false;
  if (psa_crypto_init() != PSA_SUCCESS) return false;
  psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
  psa_set_key_type(&attr, PSA_KEY_TYPE_ECC_PUBLIC_KEY(PSA_ECC_FAMILY_SECP_R1));
  psa_set_key_bits(&attr, 256);
  psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_VERIFY_MESSAGE);
  psa_set_key_algorithm(&attr, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
  psa_key_id_t key = 0;
  if (psa_import_key(&attr, point, sizeof(point), &key) != PSA_SUCCESS) return false;
  bool ok = psa_verify_message(key, PSA_ALG_ECDSA(PSA_ALG_SHA_256), (const uint8_t *)manifest.c_str(),
                               manifest.length(), raw, sizeof(raw)) == PSA_SUCCESS;
  psa_destroy_key(key);
  return ok;
#endif
}

static void downloadTask(void *) {
  bool ok = false;
  esp_ota_handle_t handle = 0;
  bool began = false;
  uint8_t *buf = (uint8_t *)malloc(4096);
  WiFiClientSecure *client = new WiFiClientSecure();
  HTTPClient *http = new HTTPClient();
  OtaHash sha;
  bool hashing = sha.begin();
  uint32_t got = 0;
  unsigned long started = millis();

  do {
    if (!buf || !client || !http || !s_target || !hashing) break;
    client->setCACert(ganamosRootCAs());
    client->setHandshakeTimeout(10);
    if (!http->begin(*client, String(ganamosBaseUrl()) + s_job.path)) break;
    http->setTimeout(15000);
    http->addHeader("X-Device-Id", s_jobDevice);
    int code = http->GET();
    if (code != 200) {
      Serial.printf("OTA: download refused (HTTP %d)\n", code);
      break;
    }
    if ((uint32_t)http->getSize() != s_job.size) {
      Serial.printf("OTA: size %d, expected %lu\n", http->getSize(), (unsigned long)s_job.size);
      break;
    }
    // Erases as it writes, a sector at a time: no long freeze up front
    if (esp_ota_begin(s_target, OTA_WITH_SEQUENTIAL_WRITES, &handle) != ESP_OK) break;
    began = true;
    WiFiClient *stream = http->getStreamPtr();
    unsigned long lastData = millis();
    while (got < s_job.size && !s_cancel) {
      size_t avail = stream->available();
      if (!avail) {
        if (!http->connected() || millis() - lastData > 15000) break;
        vTaskDelay(pdMS_TO_TICKS(5));
        continue;
      }
      size_t want = min((size_t)4096, (size_t)(s_job.size - got));
      int n = stream->readBytes(buf, min(avail, want));
      if (n <= 0) continue;
      lastData = millis();
      if (!sha.update(buf, n)) break;
      if (esp_ota_write(handle, buf, n) != ESP_OK) break;
      got += n;
    }
    if (s_cancel || got != s_job.size) {
      Serial.printf("OTA: download %s at %lu of %lu bytes\n", s_cancel ? "stopped" : "cut short",
                    (unsigned long)got, (unsigned long)s_job.size);
      break;
    }
    uint8_t hash[32];
    hashing = false;
    if (!sha.finish(hash) || !hexEquals(hash, s_job.sha256)) {
      Serial.println(F("OTA: the file doesn't match its checksum; thrown away"));
      break;
    }
    if (!signatureOk(s_job)) {
      Serial.println(F("OTA: signature doesn't check out; thrown away"));
      break;
    }
    began = false;  // esp_ota_end() frees the handle either way
    if (esp_ota_end(handle) != ESP_OK) {  // also checks the image itself
      Serial.println(F("OTA: not a valid firmware image"));
      break;
    }
    ok = true;
  } while (false);

  if (began) esp_ota_abort(handle);
  if (hashing) sha.abort();
  if (http) { http->end(); delete http; }
  if (client) { client->stop(); delete client; }
  free(buf);
  if (ok) {
    Serial.printf("OTA: %s downloaded and verified in %lus; installs when the pet is idle\n",
                  s_job.version.c_str(), (millis() - started) / 1000);
    s_readyCode = s_job.code;
    s_readyVersion = s_job.version;
  }
  s_state = ok ? OTA_READY : OTA_FAILED;
  s_task = nullptr;
  vTaskDelete(nullptr);
}

void otaBegin() {
  Preferences p;
  if (!p.begin(OTA_NS, false)) return;
  if (p.getBool("pending", false)) {
    uint8_t tries = p.getUChar("tries", 0) + 1;
    p.putUChar("tries", tries);
    // The first start of the new firmware: "New me!" is saved now (a restart
    // before it shows doesn't lose it), and a restart the old firmware did
    // to install it starts quietly
    if (tries == 1) p.putString("notice", FIRMWARE_VERSION);
    s_quietBoot = otaBootIsQuiet(true, tries, esp_reset_reason() == ESP_RST_SW);
    if (tries > OTA_MAX_TRIES) {
      // The new firmware keeps failing: back to the one it replaced, and
      // never take this version again
      String prev = p.getString("prev", "");
      p.putUInt("badCode", FIRMWARE_VERSION_CODE);
      p.putBool("pending", false);
      p.end();
      const esp_partition_t *back = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY,
                                                             prev.c_str());
      Serial.printf("OTA: %s failed %d times; rolling back to %s\n", FIRMWARE_VERSION, OTA_MAX_TRIES, prev.c_str());
      if (back && esp_ota_set_boot_partition(back) == ESP_OK) {
        delay(100);
        ESP.restart();
      }
      return;
    }
    s_pendingProof = true;
    Serial.printf("OTA: running %s, start %u of %d before it's proven%s\n", FIRMWARE_VERSION, tries, OTA_MAX_TRIES,
                  s_quietBoot ? " (quiet start)" : "");
  }
  // "New me!" waiting from an earlier start; one for another version is dropped
  String notice = p.getString("notice", "");
  if (otaNoticeIsFor(notice.c_str(), FIRMWARE_VERSION)) s_notice = notice;
  else if (notice.length()) p.remove("notice");
  p.end();
}

void otaMarkHealthy() {
  if (!s_pendingProof) return;
  s_pendingProof = false;
  Preferences p;
  if (p.begin(OTA_NS, false)) {
    p.putBool("pending", false);
    p.putUChar("tries", 0);
    p.end();
  }
  Serial.printf("OTA: %s confirmed good\n", FIRMWARE_VERSION);
}

bool otaQuietBoot() {
  return s_quietBoot;
}

bool otaUpgradeNotice(String &version) {
  if (!s_notice.length()) return false;
  version = s_notice;
  return true;
}

void otaUpgradeNoticeShown() {
  if (!s_notice.length()) return;
  s_notice = String();
  Preferences p;
  if (p.begin(OTA_NS, false)) {
    p.remove("notice");
    p.end();
  }
}

void otaOffer(JsonObjectConst fw) {
  if (fw.isNull()) return;
  OtaOffer o;
  o.version = fw["version"] | "";
  o.code = fw["code"] | 0;
  o.size = fw["size"] | 0;
  o.sha256 = fw["sha256"] | "";
  o.signature = fw["signature"] | "";
  o.path = fw["path"] | "";
  if (!OTA_PUBLIC_KEY_PEM[0]) return;  // this build can't check signatures: no updates
  if (o.code <= FIRMWARE_VERSION_CODE || !o.path.startsWith("/api/device/firmware/") || o.sha256.length() != 64 ||
      !o.signature.length() || o.size < 1024) {
    return;
  }
  const esp_partition_t *target = esp_ota_get_next_update_partition(nullptr);
  if (!target || o.size > target->size) return;
  Preferences p;
  uint32_t bad = 0;
  if (p.begin(OTA_NS, true)) { bad = p.getUInt("badCode", 0); p.end(); }
  if (o.code == bad) return;  // rolled back from this one before
  // Already have it (or are getting it)
  if ((s_state == OTA_READY && s_readyCode == o.code) || (s_state == OTA_DOWNLOADING && s_job.code == o.code)) return;
  if (!s_offer.valid || s_offer.code != o.code) {
    Serial.printf("OTA: %s is available (running %s)\n", o.version.c_str(), FIRMWARE_VERSION);
  }
  o.valid = true;
  s_offer = o;
}

bool otaBusy() { return s_state == OTA_DOWNLOADING; }

void otaCancel() {
  if (s_state != OTA_DOWNLOADING) return;
  s_cancel = true;
  unsigned long start = millis();
  while (s_state == OTA_DOWNLOADING && millis() - start < 5000) delay(10);
}

void otaService(bool displayOff, unsigned long idleMs, bool quietHours, int batteryPct, bool charging) {
  unsigned long now = millis();

  // A new version that can't reach the server for 30 minutes isn't proven:
  // restart (each start counts toward rolling back)
  if (s_pendingProof && now > OTA_PROVE_WITHIN_MS) {
    Serial.println(F("OTA: no successful sync since the update; restarting"));
    delay(100);
    ESP.restart();
  }

  if (s_state == OTA_FAILED) {
    s_state = OTA_IDLE;
    s_retryAt = now + 30UL * 60UL * 1000UL;  // the next idle poll after half an hour
  }
  // Someone picked the pet up: stop downloading (flash writes would stutter
  // the screen); it starts over next time it sleeps
  if (s_state == OTA_DOWNLOADING && !displayOff) otaCancel();

  if (s_state == OTA_IDLE && s_offer.valid && displayOff && (long)(now - s_retryAt) >= 0 &&
      WiFi.status() == WL_CONNECTED && (charging || batteryPct >= OTA_MIN_BATTERY) &&
      ESP.getFreeHeap() >= OTA_MIN_FREE_HEAP) {
    s_target = esp_ota_get_next_update_partition(nullptr);
    if (!s_target) { s_offer.valid = false; return; }
    s_job = s_offer;
    s_jobDevice = ganamosConfig.deviceId;
    s_cancel = false;
    s_state = OTA_DOWNLOADING;
    Serial.printf("OTA: downloading %s (%lu bytes)\n", s_job.version.c_str(), (unsigned long)s_job.size);
    if (xTaskCreatePinnedToCore(downloadTask, "ota", 12288, nullptr, 1, &s_task, 0) != pdPASS) {
      s_state = OTA_FAILED;
    }
    return;
  }

  // Install once nobody has touched the pet for a while, never at night (the
  // restart lights the screen)
  if (s_state == OTA_READY && displayOff && idleMs >= OTA_INSTALL_IDLE_MS && !quietHours) {
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (!s_target || !running || esp_ota_set_boot_partition(s_target) != ESP_OK) {
      s_state = OTA_IDLE;
      return;
    }
    Preferences p;
    if (p.begin(OTA_NS, false)) {
      p.putBool("pending", true);
      p.putUChar("tries", 0);
      p.putString("prev", running->label);
      p.end();
    }
    Serial.printf("OTA: installing %s; restarting\n", s_readyVersion.c_str());
    delay(200);
    ESP.restart();
  }
}
