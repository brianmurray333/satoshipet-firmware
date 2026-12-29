#ifndef PORTAL_LOGIC_H
#define PORTAL_LOGIC_H

// The setup portal's request sorting, free of hardware calls so it builds on
// a computer for tests (test/portal_speed_test.py).

#include <cstring>
#include <string>

// The addresses phones and computers load to ask "is there internet?". The
// answer decides when the setup sheet opens (iPhone: anything but its
// "Success" page; Android: anything but 204), so they get a tiny redirect
// straight away, never the full page.
inline bool portalIsProbe(const std::string &path) {
  static const char *const PROBES[] = {
      "/hotspot-detect.html", "/library/test/success.html",  // Apple
      "/generate_204", "/gen_204",                            // Android, Chrome
      "/connecttest.txt", "/ncsi.txt", "/redirect",          // Windows
      "/success.txt", "/canonical.html", "/check_network_status.txt"};
  for (const char *p : PROBES) {
    if (path == p) return true;
  }
  return false;
}

// The Host header's name (no port), lower case, from the request's headers
// already lowered and starting at the "\r\n" after the request line. Empty
// when there is none.
inline std::string portalHost(const std::string &lowerHeaders) {
  size_t at = lowerHeaders.find("\r\nhost:");
  if (at == std::string::npos) return "";
  at += 7;
  size_t end = lowerHeaders.find("\r\n", at);
  std::string h = lowerHeaders.substr(at, end == std::string::npos ? std::string::npos : end - at);
  size_t a = h.find_first_not_of(" \t");
  if (a == std::string::npos) return "";
  h = h.substr(a);
  size_t colon = h.find(':');
  if (colon != std::string::npos) h.resize(colon);
  size_t b = h.find_last_not_of(" \t");
  h.resize(b == std::string::npos ? 0 : b + 1);
  return h;
}

// A phone checking whether a certificate was revoked (OCSP: iPhones ask
// ocsp.apple.com, ocsp2.apple.com, ocsp.digicert.com... the moment they join).
// Every name points at the pet, so these land here: a quick empty 404 lets the
// phone move on. They are never internet checks, so the setup sheet still
// opens from the probes above.
inline bool portalIsCertCheck(const std::string &host) {
  return host.compare(0, 4, "ocsp") == 0 || host.find(".ocsp.") != std::string::npos;
}

#endif
