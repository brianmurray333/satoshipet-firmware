#pragma once

// HTML for the WiFi setup portal. Plain std::string and no hardware calls, so
// the same code builds on a computer for tests and page previews.
//
// Network names come from the air: anyone nearby can broadcast any SSID, so
// every SSID is HTML-escaped (and URL-encoded in links) before it reaches a
// page.

#include <cstdint>
#include <string>
#include <vector>

struct PortalNet {
  std::string ssid;
  int rssi;     // dBm
  bool secure;  // needs a password
  int channel = 0;            // from the scan, so joining needs no scan of its own
  uint8_t bssid[6] = {0};     // the strongest access point with this name
  bool enterprise = false;    // needs a username and password (work/school): the pet can't join
};

static const size_t PORTAL_SSID_MAX = 32;  // 802.11 limit
static const size_t PORTAL_PASS_MAX = 64;  // WPA2 passphrase (63) or 64 hex digits
static const size_t PORTAL_PASS_MIN = 8;   // WPA2 minimum

std::string portalHtmlEscape(const std::string &s);
std::string portalUrlEncode(const std::string &s);

// The one main screen: pick your network. `scanning` shows a spinner instead
// of the list; `error` (already plain text) shows above the list.
std::string portalPageNetworks(const std::vector<PortalNet> &nets, bool scanning, const std::string &error);

// After a network is picked: its password (or a Join button for open ones).
std::string portalPagePassword(const std::string &ssid, bool secure);

// Shown while the pet tries the network. The phone drops off the setup
// network now, so the pet's own screen shows the result.
// Where the setup page sends people once the pet is online
#define PORTAL_GANAMOS_URL "https://ganamos.earth/connect-pet?from=pet"
// joined: the pet is already on the network, so show the success state
// straight away (e.g. when the phone's setup sheet reloads its first page)
std::string portalPageConnecting(const std::string &ssid, bool joined = false);

// Value of `key` in a query string or form body ("a=1&b=x%20y"), URL-decoded
// ('+' is a space). Empty when absent.
std::string portalFormValue(const std::string &encoded, const char *key);
bool portalFormHas(const std::string &encoded, const char *key);
