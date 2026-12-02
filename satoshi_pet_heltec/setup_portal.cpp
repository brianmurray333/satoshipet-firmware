#include "setup_portal.h"
#include "portal_pages.h"
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <algorithm>

static const size_t MAX_LISTED = 15;
static const unsigned long CONNECT_TIMEOUT_MS = 20000;

static WebServer *s_server = nullptr;
static std::vector<PortalNet> s_nets;
static bool s_scanning = false;
static std::string s_error;
static std::string s_joinSsid, s_joinPass;
static bool s_joinRequested = false;
static unsigned long s_lastActivity = 0;

// Strongest entry per name, hidden networks dropped, best signal first.
static void collectScan(int n) {
  s_nets.clear();
  for (int i = 0; i < n; i++) {
    String name = WiFi.SSID(i);
    if (name.length() == 0 || name.length() > PORTAL_SSID_MAX) continue;
    std::string ssid(name.c_str());
    int rssi = WiFi.RSSI(i);
    bool secure = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
    auto same = std::find_if(s_nets.begin(), s_nets.end(), [&](const PortalNet &x) { return x.ssid == ssid; });
    if (same != s_nets.end()) {
      if (rssi > same->rssi) *same = {ssid, rssi, secure};
      continue;
    }
    s_nets.push_back({ssid, rssi, secure});
  }
  std::sort(s_nets.begin(), s_nets.end(), [](const PortalNet &a, const PortalNet &b) { return a.rssi > b.rssi; });
  if (s_nets.size() > MAX_LISTED) s_nets.resize(MAX_LISTED);
  WiFi.scanDelete();
}

static void pollScan() {
  if (!s_scanning) return;
  int n = WiFi.scanComplete();
  if (n == WIFI_SCAN_RUNNING) return;
  s_scanning = false;
  if (n >= 0) collectScan(n);
}

static void sendPage(const std::string &html) {
  s_server->sendHeader("Cache-Control", "no-store");
  s_server->send(200, "text/html; charset=utf-8", String(html.c_str()));
}

static void redirectHome() {
  s_server->sendHeader("Location", String("http://") + WiFi.softAPIP().toString() + "/");
  s_server->send(302, "text/plain", "");
}

static void handleRoot() {
  s_lastActivity = millis();
  pollScan();
  sendPage(portalPageNetworks(s_nets, s_scanning, s_error));
}

// Refresh: an async scan, so the page (and the phone's connection) stay up
static void handleScan() {
  s_lastActivity = millis();
  if (!s_scanning && WiFi.scanNetworks(true) == WIFI_SCAN_RUNNING) s_scanning = true;
  s_error.clear();
  redirectHome();
}

static void handleJoin() {
  s_lastActivity = millis();
  std::string ssid(s_server->arg("s").c_str());
  if (ssid.empty() || ssid.size() > PORTAL_SSID_MAX) return redirectHome();
  bool secure = !s_server->hasArg("open");
  for (const PortalNet &n : s_nets) {
    if (n.ssid == ssid) secure = n.secure;
  }
  sendPage(portalPagePassword(ssid, secure));
}

static void handleConnect() {
  s_lastActivity = millis();
  if (s_server->method() != HTTP_POST) return redirectHome();
  std::string ssid(s_server->arg("s").c_str());
  std::string pass(s_server->arg("p").c_str());
  if (ssid.empty() || ssid.size() > PORTAL_SSID_MAX) {
    s_error = "Pick a network first.";
    return redirectHome();
  }
  if (pass.size() > PORTAL_PASS_MAX || (!pass.empty() && pass.size() < PORTAL_PASS_MIN)) {
    s_error = "That password is too short.";
    return redirectHome();
  }
  s_joinSsid = ssid;
  s_joinPass = pass;
  s_joinRequested = true;
  s_error.clear();
  sendPage(portalPageConnecting(ssid));
}

static void serviceFor(DNSServer &dns, unsigned long ms) {
  unsigned long start = millis();
  while (millis() - start < ms) {
    dns.processNextRequest();
    s_server->handleClient();
    delay(5);
  }
}

// Try the chosen network with the portal still up. Leaves the access point
// running on failure so the phone can come back and try again.
static bool tryJoin(DNSServer &dns, PortalStatusFn status) {
  // Let the "Connecting" page reach the phone before the radio changes channel
  serviceFor(dns, 600);
  if (status) status("Connecting to", s_joinSsid.c_str());
  Serial.print(F("Setup portal: joining "));
  Serial.println(s_joinSsid.c_str());
  WiFi.begin(s_joinSsid.c_str(), s_joinPass.empty() ? nullptr : s_joinPass.c_str());

  unsigned long start = millis();
  bool joined = false;
  while (millis() - start < CONNECT_TIMEOUT_MS) {
    dns.processNextRequest();
    s_server->handleClient();
    if (WiFi.status() == WL_CONNECTED && WiFi.localIP() != IPAddress(0, 0, 0, 0)) {
      joined = true;
      break;
    }
    // A rejected password shows up within a few seconds; no point waiting 20
    if (WiFi.status() == WL_CONNECT_FAILED && millis() - start > 3000) break;
    delay(50);
  }
  s_joinPass.assign(s_joinPass.size(), '\0');  // don't leave it lying in RAM
  s_joinPass.clear();
  if (joined) return true;

  Serial.println(F("Setup portal: join failed"));
  WiFi.disconnect(false);  // stop retrying; the access point stays up
  s_error = "Couldn't join " + s_joinSsid + ". Check the password and try again.";
  if (status) status("Couldn't connect.", "Rejoin SatoshiPet-Setup");
  s_lastActivity = millis();
  return false;
}

bool runSetupPortal(const char *apName, unsigned long timeoutMs, PortalStatusFn status) {
  // Full speed while serving: at 80 MHz phones drop off or fail to join
  setCpuFrequencyMhz(240);
  s_nets.clear();
  s_error.clear();
  s_scanning = false;
  s_joinRequested = false;

  // Scan once before the access point starts, so nobody is connected while
  // the radio hops channels. No station connect runs during the portal for
  // the same reason (a retrying connect drops phones off the access point).
  WiFi.setAutoReconnect(false);
  WiFi.persistent(true);  // a successful join is remembered across reboots
  WiFi.mode(WIFI_STA);
  WiFi.disconnect(false);
  if (status) status("Looking for Wi-Fi...", nullptr);
  int n = WiFi.scanNetworks();
  if (n >= 0) collectScan(n);

  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(apName);
  delay(100);
  IPAddress ip = WiFi.softAPIP();

  DNSServer dns;
  dns.setErrorReplyCode(DNSReplyCode::NoError);
  dns.start(53, "*", ip);  // every name resolves to the pet: captive portal

  WebServer server(80);
  s_server = &server;
  server.on("/", HTTP_GET, handleRoot);
  server.on("/scan", HTTP_GET, handleScan);
  server.on("/join", HTTP_GET, handleJoin);
  server.on("/connect", HTTP_ANY, handleConnect);
  server.onNotFound(redirectHome);  // phones' captive checks land on the list
  server.begin();

  if (status) status("On your phone, join", apName);
  Serial.print(F("Setup portal up: "));
  Serial.println(apName);

  bool joined = false;
  s_lastActivity = millis();
  while (true) {
    dns.processNextRequest();
    server.handleClient();
    pollScan();
    if (s_joinRequested) {
      s_joinRequested = false;
      if (tryJoin(dns, status)) {
        joined = true;
        break;
      }
    }
    if (timeoutMs && millis() - s_lastActivity > timeoutMs) break;
    delay(2);
  }

  server.stop();
  dns.stop();
  s_server = nullptr;
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  setCpuFrequencyMhz(80);
  return joined;
}
