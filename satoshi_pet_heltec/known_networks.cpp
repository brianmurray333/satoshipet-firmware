#include "known_networks.h"
#include <Preferences.h>

static const char *NS = "sp-nets";

namespace {
struct Net {
  String ssid, pass;
};

int load(Net (&nets)[KNOWN_NETS_MAX]) {
  Preferences p;
  if (!p.begin(NS, true)) return 0;
  int n = p.getInt("n", 0);
  if (n < 0) n = 0;
  if (n > KNOWN_NETS_MAX) n = KNOWN_NETS_MAX;
  int kept = 0;
  for (int i = 0; i < n; i++) {
    char ks[12], kp[12];
    snprintf(ks, sizeof ks, "s%d", i);
    snprintf(kp, sizeof kp, "p%d", i);
    String s = p.getString(ks, "");
    if (s.length() == 0 || s.length() > 32) continue;
    nets[kept].ssid = s;
    nets[kept].pass = p.getString(kp, "");
    kept++;
  }
  p.end();
  return kept;
}

void save(const Net (&nets)[KNOWN_NETS_MAX], int n) {
  Preferences p;
  if (!p.begin(NS, false)) return;
  p.clear();
  for (int i = 0; i < n; i++) {
    char ks[12], kp[12];
    snprintf(ks, sizeof ks, "s%d", i);
    snprintf(kp, sizeof kp, "p%d", i);
    p.putString(ks, nets[i].ssid);
    p.putString(kp, nets[i].pass);
  }
  p.putInt("n", n);
  p.end();
}
}  // namespace

int knownNetsCount() {
  Net nets[KNOWN_NETS_MAX];
  return load(nets);
}

bool knownNetsGet(int index, String &ssid, String &pass) {
  Net nets[KNOWN_NETS_MAX];
  int n = load(nets);
  if (index < 0 || index >= n) return false;
  ssid = nets[index].ssid;
  pass = nets[index].pass;
  return true;
}

void knownNetsRemember(const String &ssid, const String &pass) {
  if (ssid.length() == 0 || ssid.length() > 32 || pass.length() > 64) return;
  Net nets[KNOWN_NETS_MAX];
  int n = load(nets);
  if (n > 0 && nets[0].ssid == ssid && nets[0].pass == pass) return;  // nothing new
  Net out[KNOWN_NETS_MAX];
  out[0].ssid = ssid;
  out[0].pass = pass;
  int m = 1;
  for (int i = 0; i < n && m < KNOWN_NETS_MAX; i++) {
    if (nets[i].ssid == ssid) continue;  // the same network, now first
    out[m++] = nets[i];
  }
  save(out, m);
  Serial.printf("📶 Remembering Wi-Fi %s (%d saved)\n", ssid.c_str(), m);
}

void knownNetsClear() {
  Preferences p;
  if (!p.begin(NS, false)) return;
  p.clear();
  p.end();
}

int knownNetsPick(const String *ssids, const int *rssis, int count) {
  Net nets[KNOWN_NETS_MAX];
  int n = load(nets);
  int best = -1, bestRssi = -1000;
  for (int k = 0; k < n; k++) {
    for (int i = 0; i < count; i++) {
      if (ssids[i] == nets[k].ssid && rssis[i] > bestRssi) {
        bestRssi = rssis[i];
        best = k;
      }
    }
  }
  return best;
}
