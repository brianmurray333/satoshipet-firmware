#include "setup_portal.h"
#include "portal_pages.h"
#include "net_worker.h"
#include "known_networks.h"
#include "setup_logic.h"
#include "portal_logic.h"
#include <WiFi.h>
#include <lwip/sockets.h>
#include <errno.h>
#include <DNSServer.h>
#include <algorithm>
#include <cstring>

static const size_t MAX_LISTED = 15;
static const unsigned long CONNECT_TIMEOUT_MS = 30000;
// The first try goes straight to the access point the scan saw; if that
// hasn't answered by now, search for the network instead (a mesh router can
// have moved the pet to another unit, or that one is busy)
static const unsigned long DIRECT_TRY_MS = 8000;

// A small HTTP server that serves several connections at once. The core's
// WebServer handles one connection at a time and waits up to 5 s for it to
// send a request; iPhones open spare connections ahead of time, so a tap
// could sit behind an idle one for seconds. Here idle connections just wait
// in their own slot and are dropped after a few seconds. An iPhone opening
// its setup sheet makes several connections at once, so there are slots for
// them all, and the listen queue holds more than the core's 4 (a connection
// that doesn't fit waits a second or more for the phone to try again).
static const int MAX_CONNS = 10;
static const int LISTEN_QUEUE = 12;
static const size_t MAX_REQUEST = 2048;  // headers + form body; ours are tiny
static const unsigned long CONN_IDLE_MS = 4000;
// Replies never block the server. The network list page (about 8 KB) is
// bigger than a connection's send buffer (5.7 KB), so part of it can only go
// once the phone acknowledges the start. WiFiClient::write() waited for that
// inside select(), up to a second at a time and ten times over, and the whole
// portal stood still meanwhile (pages took 8-10 s on an iPhone, and its setup
// sheet stayed blank or gave up). Now each connection keeps what's left of its
// reply and the loop hands the socket more whenever there's room, serving
// everyone else in between. A phone that stops taking it is dropped after:
static const unsigned long SEND_LIMIT_MS = 8000;

struct Conn {
  WiFiClient client;
  std::string buf;
  std::string out;            // the reply
  size_t outPos = 0;          // how much of it the socket has taken
  bool replied = false;
  unsigned long replyAt = 0;
  unsigned long pageT0 = 0;   // the network list, timed for the log (0: not that)
  unsigned long lastData = 0;
  bool open = false;
};

static Conn s_conns[MAX_CONNS];
static std::vector<PortalNet> s_nets;
static bool s_scanning = false;
static std::string s_error;
// What the "Connecting" page sees at /status
enum JoinState { JOIN_IDLE, JOIN_RUNNING, JOIN_OK, JOIN_FAILED };
static volatile JoinState s_joinState = JOIN_IDLE;
static std::string s_joinSsid, s_joinPass;
static bool s_joinRequested = false;
static unsigned long s_lastActivity = 0;
static IPAddress s_ip;
static int s_bestChannel = 1;                 // channel of the strongest network seen
// The pet's screen while a phone sets it up: the QR code to scan, then
// "Phone joined" the moment one joins (the iPhone takes a few seconds more to
// open the setup page, and a blank wait looks broken), then "pick your Wi-Fi"
// once the page is on the phone
static volatile bool s_phoneJoinedEvt = false, s_phoneLeftEvt = false;
static bool s_pageServed = false;
static volatile unsigned long s_phoneJoinedAt = 0;  // for the timing logs
static bool s_probeLogged = false, s_pageLogged = false;
enum PortalScreen { SCREEN_QR, SCREEN_PHONE, SCREEN_PICK };
static PortalScreen s_screen = SCREEN_QR;
static volatile int s_lastReason = 0;         // last station disconnect reason
static volatile bool s_staAssociated = false; // the router let the pet in (address may still be missing)
static volatile bool s_staDropped = false;    // a join attempt ended without success
static unsigned long s_okSentAt = 0;          // when the phone was first told "ok"
static bool s_noInternet = false;             // the last join worked but the internet didn't

static std::string s_apName;  // the setup network being served

const char *setupApName() {
  static char name[24] = {0};
  if (!name[0]) {
    uint64_t mac = ESP.getEfuseMac();  // the last bytes differ between chips
    snprintf(name, sizeof(name), "SatoshiPet-Setup-%02X%02X", (unsigned)((mac >> 32) & 0xFF), (unsigned)((mac >> 40) & 0xFF));
  }
  return name;
}

// Strongest entry per name, hidden networks and other pets' setup networks
// dropped, best signal first.
static void collectScan(int n) {
  s_nets.clear();
  int bestRssi = -1000;
  for (int i = 0; i < n; i++) {
    String name = WiFi.SSID(i);
    if (name.length() == 0 || name.length() > PORTAL_SSID_MAX) continue;
    if (name.startsWith("SatoshiPet-Setup")) continue;  // another pet, never a home network
    std::string ssid(name.c_str());
    int rssi = WiFi.RSSI(i);
    wifi_auth_mode_t auth = WiFi.encryptionType(i);
    // Security type and channel per network, for working out why a join fails
    Serial.printf("Scan: %s ch %d %d dBm security %d\n", name.c_str(), WiFi.channel(i), WiFi.RSSI(i), (int)auth);
    bool secure = auth != WIFI_AUTH_OPEN;
    bool enterprise = auth == WIFI_AUTH_WPA2_ENTERPRISE || auth == WIFI_AUTH_WPA3_ENTERPRISE ||
                      auth == WIFI_AUTH_WPA2_WPA3_ENTERPRISE || auth == WIFI_AUTH_WPA3_ENT_192;
    if (rssi > bestRssi) {
      bestRssi = rssi;
      s_bestChannel = WiFi.channel(i);
    }
    PortalNet net{ssid, rssi, secure};
    net.channel = WiFi.channel(i);
    net.enterprise = enterprise;
    if (const uint8_t *b = WiFi.BSSID(i)) memcpy(net.bssid, b, 6);
    auto same = std::find_if(s_nets.begin(), s_nets.end(), [&](const PortalNet &x) { return x.ssid == ssid; });
    if (same != s_nets.end()) {
      if (rssi > same->rssi) *same = net;
      continue;
    }
    s_nets.push_back(net);
  }
  // Best signal first; networks the pet can't join go last
  std::sort(s_nets.begin(), s_nets.end(), [](const PortalNet &a, const PortalNet &b) {
    if (a.enterprise != b.enterprise) return b.enterprise;
    return a.rssi > b.rssi;
  });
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

// Hands the socket as much of the reply as it takes right now, never waiting.
// True once it's all gone (or the connection failed): then it can be closed,
// and the network stack still delivers what it holds.
static bool flushReply(Conn &k) {
  int fd = k.client.fd();
  while (k.outPos < k.out.size()) {
    if (fd < 0) return true;
    int n = send(fd, k.out.data() + k.outPos, k.out.size() - k.outPos, MSG_DONTWAIT);
    if (n > 0) {
      k.outPos += n;
      continue;
    }
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return false;  // full: the rest on a later pass
    return true;  // the phone went
  }
  return true;
}

static void queueReply(Conn &c, const std::string &data) {
  c.out = data;
  c.outPos = 0;
  c.replied = true;
  c.replyAt = millis();
  flushReply(c);
}

static void sendPage(Conn &c, const std::string &html) {
  std::string h = "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nCache-Control: no-store\r\n"
                  "Connection: close\r\nContent-Length: " + std::to_string(html.size()) + "\r\n\r\n";
  queueReply(c, h + html);
}

static void sendStatus(Conn &c) {
  const char *st = s_joinState == JOIN_OK ? "ok" : s_joinState == JOIN_FAILED ? "fail" : s_joinState == JOIN_RUNNING ? "joining" : "idle";
  if (s_joinState == JOIN_OK && !s_okSentAt) s_okSentAt = millis();
  std::string body = std::string("{\"s\":\"") + st + "\"}";
  queueReply(c, "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nCache-Control: no-store\r\nConnection: close\r\nContent-Length: " +
                  std::to_string(body.size()) + "\r\n\r\n" + body);
}

// Milliseconds since the phone joined the setup network, for the logs
static unsigned long sinceJoined() { return s_phoneJoinedAt ? millis() - s_phoneJoinedAt : 0; }

static void sendRedirectHome(Conn &c) {
  std::string loc = std::string("http://") + s_ip.toString().c_str() + "/";
  queueReply(c, "HTTP/1.1 302 Found\r\nLocation: " + loc + "\r\nCache-Control: no-store\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
}

// One complete request: method, path, query string and (for POST) form body.
static void route(Conn &c, const std::string &method, const std::string &path, const std::string &query,
                  const std::string &body, bool captiveJson, const std::string &host) {
  s_lastActivity = millis();
  // Timestamped so a slow setup sheet can be traced (path only, never the body)
  Serial.printf("Portal %lu ms: %s %s\n", millis(), method.c_str(), path.c_str());
  if (captiveJson) {
    // The captive portal API (RFC 8908), at the address the setup network's
    // DHCP hands out (option 114): phones that use it open the setup page
    // from this answer without waiting for their own internet check
    std::string j = s_joinState == JOIN_OK ? "{\"captive\":false}"
                                           : std::string("{\"captive\":true,\"user-portal-url\":\"http://") + s_ip.toString().c_str() + "/\"}";
    queueReply(c, "HTTP/1.1 200 OK\r\nContent-Type: application/captive+json\r\nCache-Control: private\r\nConnection: close\r\nContent-Length: " +
                    std::to_string(j.size()) + "\r\n\r\n" + j);
    Serial.printf("Portal %lu ms: captive API answered (%lu ms after the phone joined)\n", millis(), sinceJoined());
    return;
  }
  if (portalIsCertCheck(host)) {
    // A certificate check (OCSP), not an internet check: a quick empty answer
    // instead of a redirect to the page
    queueReply(c, "HTTP/1.1 404 Not Found\r\nCache-Control: no-store\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
    return;
  }
  if (s_joinState == JOIN_OK && path != "/status") {
    // Joined. The phone's "is there internet?" checks now get the answer
    // that means online, so its setup sheet shows Done and doesn't open
    // again; anything else it loads shows that the pet is online, never the
    // network list again.
    if (path == "/hotspot-detect.html" || path == "/library/test/success.html") {
      const std::string ok = "<HTML><HEAD><TITLE>Success</TITLE></HEAD><BODY>Success</BODY></HTML>";
      queueReply(c, "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nCache-Control: no-store\r\nConnection: close\r\nContent-Length: " +
                      std::to_string(ok.size()) + "\r\n\r\n" + ok);
    } else if (path == "/generate_204" || path == "/gen_204") {
      queueReply(c, "HTTP/1.1 204 No Content\r\nCache-Control: no-store\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
    } else {
      sendPage(c, portalPageConnecting(s_joinSsid, true));
    }
  } else if (portalIsProbe(path)) {
    sendRedirectHome(c);
    if (!s_probeLogged) {
      s_probeLogged = true;
      Serial.printf("Portal %lu ms: probe answered (%lu ms after the phone joined)\n", millis(), sinceJoined());
    }
  } else if (path == "/favicon.ico" || path.compare(0, 17, "/apple-touch-icon") == 0) {
    // Icons the browser asks for on its own: none here. Without this they
    // were redirected to the full page, sent again for nothing.
    queueReply(c, "HTTP/1.1 404 Not Found\r\nCache-Control: max-age=600\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
  } else if (path == "/" && method == "GET") {
    s_pageServed = true;
    pollScan();
    unsigned long t0 = millis();
    sendPage(c, portalPageNetworks(s_nets, s_scanning, s_error));
    if (!s_pageLogged) {
      s_pageLogged = true;
      c.pageT0 = t0 ? t0 : 1;  // logged once the socket has taken all of it (serviceHttp)
    }
  } else if (path == "/status" && method == "GET") {
    sendStatus(c);
  } else if (path == "/scan" && method == "GET") {
    // Refresh: an async scan, so the page (and the phone's connection) stay up
    if (!s_scanning && WiFi.scanNetworks(true) == WIFI_SCAN_RUNNING) s_scanning = true;
    s_error.clear();
    sendRedirectHome(c);
  } else if (path == "/join" && method == "GET") {
    std::string ssid = portalFormValue(query, "s");
    if (ssid.empty() || ssid.size() > PORTAL_SSID_MAX) return sendRedirectHome(c);
    bool secure = !portalFormHas(query, "open");
    for (const PortalNet &n : s_nets) {
      if (n.ssid == ssid) secure = n.secure;
    }
    sendPage(c, portalPagePassword(ssid, secure));
  } else if (path == "/connect" && method == "POST") {
    std::string ssid = portalFormValue(body, "s");
    std::string pass = portalFormValue(body, "p");
    if (ssid.empty() || ssid.size() > PORTAL_SSID_MAX) {
      s_error = "Pick a network first.";
      return sendRedirectHome(c);
    }
    if (pass.size() > PORTAL_PASS_MAX || (!pass.empty() && pass.size() < PORTAL_PASS_MIN)) {
      s_error = "That password is too short.";
      return sendRedirectHome(c);
    }
    s_joinSsid = ssid;
    s_joinPass = pass;
    s_joinRequested = true;
    s_joinState = JOIN_RUNNING;
    s_error.clear();
    sendPage(c, portalPageConnecting(ssid));
  } else {
    // Phones' captive-portal checks (and anything else) land on the list
    sendRedirectHome(c);
  }
}

static void closeConn(Conn &k) {
  k.client.stop();
  k.buf.clear();
  k.buf.shrink_to_fit();
  k.out.clear();
  k.out.shrink_to_fit();
  k.outPos = 0;
  k.replied = false;
  k.pageT0 = 0;
  k.open = false;
}

// The network list's timing line, once all of it is with the socket
static void logPageDone(Conn &k) {
  if (!k.pageT0 || k.outPos < k.out.size()) return;
  Serial.printf("Portal %lu ms: page served (%u bytes in %lu ms, %lu ms after the phone joined)\n", millis(),
                (unsigned)k.out.size(), millis() - k.pageT0, sinceJoined());
  k.pageT0 = 0;
}

// Returns true once the buffered request is complete (and handled).
static bool tryHandle(Conn &k) {
  size_t headEnd = k.buf.find("\r\n\r\n");
  if (headEnd == std::string::npos) return false;
  size_t lineEnd = k.buf.find("\r\n");
  std::string line = k.buf.substr(0, lineEnd);
  size_t sp1 = line.find(' ');
  size_t sp2 = line.find(' ', sp1 + 1);
  if (sp1 == std::string::npos || sp2 == std::string::npos) return true;  // malformed: just close
  std::string method = line.substr(0, sp1);
  std::string target = line.substr(sp1 + 1, sp2 - sp1 - 1);
  size_t q = target.find('?');
  std::string path = target.substr(0, q);
  std::string query = q == std::string::npos ? "" : target.substr(q + 1);

  size_t contentLength = 0;
  std::string headers = k.buf.substr(lineEnd, headEnd - lineEnd);
  std::string lower = headers;
  std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char ch) { return (char)tolower(ch); });
  size_t cl = lower.find("\r\ncontent-length:");
  if (cl != std::string::npos) contentLength = strtoul(lower.c_str() + cl + 17, nullptr, 10);
  if (contentLength > MAX_REQUEST) return true;
  if (k.buf.size() < headEnd + 4 + contentLength) return false;  // body still arriving

  std::string body = k.buf.substr(headEnd + 4, contentLength);
  bool captiveJson = lower.find("application/captive+json") != std::string::npos;
  route(k, method, path, query, body, captiveJson, portalHost(lower));
  return true;
}

static void serviceHttp(WiFiServer &server) {
  // Take every waiting connection, each into its own slot
  while (true) {
    WiFiClient nc = server.accept();
    if (!nc) break;
    int slot = -1;
    for (int i = 0; i < MAX_CONNS; i++) {
      if (!s_conns[i].open) {
        slot = i;
        break;
      }
    }
    if (slot < 0) {
      // Full: drop the longest-idle connection to make room (one still
      // sending its reply only if every slot is)
      slot = 0;
      for (int i = 1; i < MAX_CONNS; i++) {
        const Conn &a = s_conns[i], &b = s_conns[slot];
        if (a.replied != b.replied ? !a.replied : a.lastData < b.lastData) slot = i;
      }
      closeConn(s_conns[slot]);
    }
    nc.setNoDelay(true);
    s_conns[slot].client = nc;
    s_conns[slot].buf.clear();
    s_conns[slot].lastData = millis();
    s_conns[slot].open = true;
  }

  for (Conn &k : s_conns) {
    if (!k.open) continue;
    if (k.replied) {
      // Answered: pass on more of the reply, close once it's all gone
      bool done = flushReply(k);
      logPageDone(k);
      if (done || millis() - k.replyAt > SEND_LIMIT_MS) closeConn(k);
      continue;
    }
    int avail = k.client.available();
    if (avail > 0) {
      char tmp[256];
      while (avail > 0 && k.buf.size() < MAX_REQUEST) {
        int n = k.client.read((uint8_t *)tmp, std::min<int>(sizeof(tmp), avail));
        if (n <= 0) break;
        k.buf.append(tmp, n);
        avail -= n;
      }
      k.lastData = millis();
      if (tryHandle(k) || k.buf.size() >= MAX_REQUEST) {
        logPageDone(k);
        // Close now unless part of the reply is still to go
        if (!k.replied || k.outPos >= k.out.size()) closeConn(k);
        continue;
      }
    }
    if (!k.client.connected() || millis() - k.lastData > CONN_IDLE_MS) closeConn(k);
  }
}

// The pet's screen animates between status reports (satoshi_pet_heltec.ino);
// a no-op where nothing provides it. It redraws at most a few times a second.
__attribute__((weak)) void portalScreenTick() {}

static void serviceFor(DNSServer &dns, WiFiServer &server, unsigned long ms) {
  unsigned long start = millis();
  while (millis() - start < ms) {
    dns.processNextRequest();
    serviceHttp(server);
    portalScreenTick();
    delay(5);
  }
}

// Try the chosen network with the portal still up. Leaves the access point
// running on failure so the phone can come back and try again.
//
// A first association often fails for a passing reason (the router is busy,
// the radio is still settling onto the network's channel), so a failed
// attempt is retried, up to JOIN_ATTEMPTS, inside CONNECT_TIMEOUT_MS. Only a
// clear "wrong password" twice in a row stops early.
static const int JOIN_ATTEMPTS = 3;

static bool isPasswordReason(int r) {
  return r == WIFI_REASON_AUTH_FAIL || r == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT || r == WIFI_REASON_HANDSHAKE_TIMEOUT;
}

// One quick HTTPS request to the Ganamos server (the background worker's
// connection, with its pinned roots) while the portal keeps serving the phone.
// Any HTTP answer at all passes (see internetCheckPassed).
static const unsigned long INTERNET_CHECK_MS = 12000;

struct PortalCtx {
  DNSServer *dns;
  WiFiServer *server;
};

static bool portalIdle(void *ctx, unsigned long) {
  PortalCtx *p = (PortalCtx *)ctx;
  p->dns->processNextRequest();
  serviceHttp(*p->server);
  portalScreenTick();
  return true;
}

static bool internetReachable(DNSServer &dns, WiFiServer &server) {
  netWorkerBegin();  // at first setup it isn't running yet
  NetRequest req;
  req.path = "/api/device/config";  // no pet named: a small error answer is enough
  req.timeoutMs = 4000;
  req.maxResponse = 2048;
  req.freshConnection = true;
  req.retryTransportOnce = true;  // the first request on a new network can fail while it settles
  PortalCtx ctx{&dns, &server};
  unsigned long started = millis();
  netRunAndWait(req, INTERNET_CHECK_MS, portalIdle, &ctx);
  bool ok = internetCheckPassed(req.code, NET_LOW_MEMORY, NET_RESPONSE_TOO_BIG);
  Serial.printf("Setup portal: internet check %s (%d, %lu ms)\n", ok ? "ok" : "failed", req.code, millis() - started);
  return ok;
}

static bool tryJoin(DNSServer &dns, WiFiServer &server, PortalStatusFn status) {
  // Let the "Connecting" page reach the phone before the radio changes channel
  serviceFor(dns, server, 600);
  if (status) status("Connecting to", s_joinSsid.c_str());
  s_screen = SCREEN_PICK;

  unsigned long start = millis();
  bool joined = false;
  int attempts = 0, passwordFails = 0;
  int lastReason = 0;
  bool sawPasswordReason = false;
  bool sawAssociated = false;
  while (!joined && attempts < JOIN_ATTEMPTS && millis() - start < CONNECT_TIMEOUT_MS) {
    attempts++;
    Serial.printf("Setup portal: joining %s (attempt %d)\n", s_joinSsid.c_str(), attempts);
    s_staDropped = false;
    s_staAssociated = false;
    s_lastReason = 0;
    // First try straight to the access point the scan found: with its channel
    // and BSSID the radio doesn't scan every channel first, which takes it off
    // the setup network's channel and stalls the phone's page. Later attempts
    // let it search, in case that access point has gone.
    const PortalNet *seen = nullptr;
    for (const PortalNet &n : s_nets) {
      if (n.ssid == s_joinSsid && n.channel > 0) seen = &n;
    }
    const char *pass = s_joinPass.empty() ? nullptr : s_joinPass.c_str();
    bool direct = attempts == 1 && seen;
    if (direct) {
      WiFi.begin(s_joinSsid.c_str(), pass, seen->channel, seen->bssid);
    } else {
      WiFi.begin(s_joinSsid.c_str(), pass);
    }
    unsigned long tryStart = millis();
    while (millis() - start < CONNECT_TIMEOUT_MS && !(direct && millis() - tryStart > DIRECT_TRY_MS)) {
      dns.processNextRequest();
      serviceHttp(server);
      if (WiFi.status() == WL_CONNECTED && WiFi.localIP() != IPAddress(0, 0, 0, 0)) {
        joined = true;
        break;
      }
      if (s_staDropped) break;  // this attempt is over; maybe try again
      portalScreenTick();
      delay(20);
    }
    if (joined) break;
    lastReason = s_lastReason;
    if (isPasswordReason(lastReason)) sawPasswordReason = true;
    if (s_staAssociated) sawAssociated = true;
    Serial.printf("Setup portal: attempt %d failed, reason %d, status %d, %s, %lu ms\n", attempts, lastReason,
                  (int)WiFi.status(), direct ? "direct" : "searched", millis() - tryStart);
    passwordFails = isPasswordReason(lastReason) ? passwordFails + 1 : 0;
    if (passwordFails >= 2) break;
    WiFi.disconnect(false);
    serviceFor(dns, server, 500);  // brief pause before the next attempt
  }
  // Joined, but can it reach Ganamos? A guest or filtered network (or one
  // with a sign-in page) gives the pet an address and nothing else, and the
  // pairing code would then never work. Checked before the phone hears "ok".
  bool noInternet = false;
  s_noInternet = false;
  if (joined) {
    if (status) status("Checking internet...", nullptr);
    noInternet = !internetReachable(dns, server);
    if (noInternet) joined = false;
    s_noInternet = noInternet;
  }
  if (joined) knownNetsRemember(WiFi.SSID(), WiFi.psk());  // one of the pet's networks from now on
  s_joinPass.assign(s_joinPass.size(), '\0');  // don't leave it lying in RAM
  s_joinPass.clear();
  if (joined) {
    // Keep the setup network up until the "Connecting" page has seen it
    // worked (plus a moment to show it), up to 15 s, so the phone gets the
    // success screen and its setup sheet sees the network as online
    s_joinState = JOIN_OK;
    s_okSentAt = 0;
    unsigned long okStart = millis();
    // (6 s after "ok": the sheet reloads and re-checks the network in that time)
    while (millis() - okStart < 15000 && !(s_okSentAt && millis() - s_okSentAt > 6000)) serviceFor(dns, server, 100);
    Serial.printf("Setup portal: joined; phone %s\n", s_okSentAt ? "saw it" : "didn't check in");
    return true;
  }

  s_joinState = JOIN_FAILED;
  Serial.println(noInternet ? F("Setup portal: joined, but no internet") : F("Setup portal: join failed"));
  // Stop retrying; the access point stays up. A network with no internet is
  // forgotten too, so the pet doesn't rejoin it after a restart.
  WiFi.disconnect(false, noInternet);
  // Say what went wrong: the router answered and refused the password, or
  // the pet never got an answer (too far away, or the network went)
  if (noInternet) {
    s_error = s_joinSsid + " has no internet. Try another network.";
  } else if (sawAssociated && !sawPasswordReason) {
    // The password worked, but the router never handed the pet an address:
    // usually a router that holds new devices until someone approves them
    s_error = s_joinSsid + " let the pet in but didn't give it an address. "
              "The router may need to approve new devices (check its app), then try again.";
  } else if (passwordFails >= 2 || sawPasswordReason) {
    s_error = s_joinSsid + " didn't accept the password. Check it (capitals count). "
              "If it's right, the router may use a security setting the pet can't join.";
  } else if (lastReason == WIFI_REASON_NO_AP_FOUND) {
    s_error = "Couldn't find " + s_joinSsid + ". It needs to be a 2.4 GHz network in range of the pet.";
  } else {
    s_error = "Couldn't reach " + s_joinSsid + ". Move the pet closer to the router and try again.";
  }
  // The network name is long now (it has the pet's own code), so it gets
  // the second line to itself
  if (status) status(noInternet ? "No internet. Rejoin" : "Not connected. Rejoin", s_apName.c_str());
  s_screen = SCREEN_QR;
  s_lastActivity = millis();
  return false;
}

bool runSetupPortal(const char *apName, unsigned long timeoutMs, PortalStatusFn status, bool (*keepOpen)()) {
  netWorkerStopAndWait(12000);  // the radio is about to change modes
  // Full speed while serving: at 80 MHz phones drop off or fail to join
  setCpuFrequencyMhz(240);
  s_apName = apName;
  s_nets.clear();
  s_error.clear();
  s_scanning = false;
  s_joinRequested = false;
  s_joinState = JOIN_IDLE;
  s_noInternet = false;

  // Scan once before the access point starts, so nobody is connected while
  // the radio hops channels. No station connect runs during the portal for
  // the same reason (a retrying connect drops phones off the access point).
  WiFi.setAutoReconnect(false);
  WiFi.persistent(true);  // a successful join is remembered across reboots
  WiFi.mode(WIFI_STA);
  WiFi.disconnect(false);
  if (status) status("Finding Wi-Fi...", nullptr);
  int n = WiFi.scanNetworks();
  if (n >= 0) collectScan(n);

  WiFi.mode(WIFI_AP_STA);
  // Hand out the pet itself as the DNS server, explicitly, so every name a
  // phone looks up (captive.apple.com etc.) comes straight back to the pet
  const IPAddress apIp(192, 168, 4, 1);
  WiFi.softAPConfig(apIp, apIp, IPAddress(255, 255, 255, 0), IPAddress(192, 168, 4, 2), apIp);
  // On the strongest network's channel (most likely the home network), so
  // joining it later doesn't force the access point to hop and drop the phone
  WiFi.softAP(apName, nullptr, s_bestChannel);
  WiFi.setSleep(false);  // no modem sleep: replies go out right away
#if ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 1, 0)
  // DHCP option 114 (RFC 8910): newer iPhones and Android phones learn the
  // setup page's address when they join, instead of only finding it through
  // their own internet check (which can time out and show "No Internet")
  WiFi.AP.enableDhcpCaptivePortal();
#endif
  delay(100);
  s_ip = WiFi.softAPIP();

  DNSServer dns;
  dns.setErrorReplyCode(DNSReplyCode::NoError);
  dns.start(53, "*", s_ip);  // every name resolves to the pet: captive portal

  WiFiServer server(80, LISTEN_QUEUE);
  server.begin();
  server.setNoDelay(true);

  if (status) status("On your phone, join", apName);
  Serial.print(F("Setup portal up: "));
  Serial.println(apName);

  // Log phones joining and leaving the setup network, to trace slow setups
  wifi_event_id_t apEvents = WiFi.onEvent([](arduino_event_id_t event, arduino_event_info_t) {
    if (event == ARDUINO_EVENT_WIFI_AP_STACONNECTED) {
      Serial.printf("Portal %lu ms: phone joined\n", millis());
      s_phoneJoinedAt = millis();
      s_phoneJoinedEvt = true;
    }
    if (event == ARDUINO_EVENT_WIFI_AP_STADISCONNECTED) {
      Serial.printf("Portal %lu ms: phone left\n", millis());
      s_phoneLeftEvt = true;
    }
    if (event == ARDUINO_EVENT_WIFI_AP_STAIPASSIGNED) Serial.printf("Portal %lu ms: phone got its address\n", millis());
  });
  wifi_event_id_t staEvents = WiFi.onEvent([](arduino_event_id_t event, arduino_event_info_t info) {
    if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
      s_lastReason = info.wifi_sta_disconnected.reason;
      s_staDropped = true;
    }
    // Each step of a join, so a failed one shows how far it got
    if (event == ARDUINO_EVENT_WIFI_STA_CONNECTED) {
      s_staAssociated = true;
      Serial.printf("Portal %lu ms: joined the router (channel %d, security %d), waiting for an address\n", millis(),
                    (int)info.wifi_sta_connected.channel, (int)info.wifi_sta_connected.authmode);
    }
    if (event == ARDUINO_EVENT_WIFI_STA_GOT_IP) {
      Serial.printf("Portal %lu ms: got address %s\n", millis(), IPAddress(info.got_ip.ip_info.ip.addr).toString().c_str());
    }
  });

  bool joined = false;
  s_lastActivity = millis();
  s_phoneJoinedEvt = s_phoneLeftEvt = s_pageServed = false;
  s_phoneJoinedAt = 0;
  s_probeLogged = s_pageLogged = false;
  s_screen = SCREEN_QR;
  while (true) {
    dns.processNextRequest();
    serviceHttp(server);
    pollScan();
    // The pet's screen follows the phone (drawn here, not in the Wi-Fi event)
    if (s_phoneJoinedEvt) {
      s_phoneJoinedEvt = false;
      s_probeLogged = s_pageLogged = false;  // time this phone's sheet
      if (s_screen == SCREEN_QR) {
        s_pageServed = false;
        s_screen = SCREEN_PHONE;
        if (status) status("Phone joined!", "Opening setup...");
      }
    }
    if (s_screen == SCREEN_PHONE && s_pageServed) {
      s_screen = SCREEN_PICK;
      if (status) status("On the phone:", "pick your Wi-Fi");
    }
    if (s_phoneLeftEvt) {
      s_phoneLeftEvt = false;
      if (s_screen != SCREEN_QR && WiFi.softAPgetStationNum() == 0) {
        s_screen = SCREEN_QR;
        if (status) status(s_joinState != JOIN_FAILED ? "On your phone, join" : s_noInternet ? "No internet. Rejoin" : "Not connected. Rejoin", apName);
      }
    }
    if (s_joinRequested) {
      s_joinRequested = false;
      if (tryJoin(dns, server, status)) {
        joined = true;
        break;
      }
    }
    // A phone still on the setup network counts as someone setting up (they
    // may be typing a password), so only an empty network times out. Asked
    // a few times a second, not every pass: each ask waits on the Wi-Fi task
    static unsigned long lastStaCheck = 0;
    if (millis() - lastStaCheck >= 250) {
      lastStaCheck = millis();
      if (WiFi.softAPgetStationNum() > 0) s_lastActivity = millis();
    }
    if (timeoutMs && millis() - s_lastActivity > timeoutMs) {
      // Plugged in: no need to close for lack of a phone
      if (!keepOpen || !keepOpen()) break;
      s_lastActivity = millis();
    }
    portalScreenTick();
    delay(1);
  }

  for (Conn &k : s_conns) {
    if (k.open) closeConn(k);
  }
  WiFi.removeEvent(apEvents);
  WiFi.removeEvent(staEvents);
  server.end();
  dns.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  setCpuFrequencyMhz(80);
  return joined;
}
