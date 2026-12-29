"""Host checks of the WiFi setup portal pages (satoshi_pet_heltec/portal_pages.cpp).
Run: python3 test/portal_pages_test.py (requires clang++ or g++).
Network names are broadcast by anyone nearby, so a hostile SSID must never
reach a page unescaped.
"""
from pathlib import Path
import shutil, subprocess, tempfile

root = Path(__file__).resolve().parents[1] / 'satoshi_pet_heltec'
main = r'''
#include "portal_pages.h"
#include <cassert>
#include <cstdio>
static bool has(const std::string &h, const char *s) { return h.find(s) != std::string::npos; }
int main() {
  const std::string evil = "<script>x</script>\"'&";
  std::vector<PortalNet> nets = {{"funnycat", -50, true}, {evil, -70, true}, {"Cafe", -85, false}};
  std::string p = portalPageNetworks(nets, false, "");
  assert(!has(p, "<script>x"));
  assert(has(p, "&lt;script&gt;x&lt;/script&gt;&quot;&#39;&amp;"));
  assert(has(p, "/join?s=%3Cscript%3Ex%3C%2Fscript%3E%22%27%26"));
  assert(has(p, "/join?s=Cafe&amp;open=1"));
  assert(has(p, "class='bars s3'") && has(p, "class='bars s2'") && has(p, "class='bars s1'"));
  // A weak network says so; a work/school one is listed but can't be tapped
  assert(has(p, "Weak here") && p.find("Weak here") > p.find("Cafe"));
  { PortalNet ent{"Office", -40, true}; ent.enterprise = true;
    std::string q = portalPageNetworks({ent}, false, "");
    assert(has(q, "class='net off'") && has(q, "Won't work.") && !has(q, "/join?s=Office")); }
  assert(has(p, "Don't see your network?") && has(p, "href='/scan'"));
  // "Search again" lives under "Don't see your network?", no refresh icon up top
  assert(!has(p, "aria-label='Refresh'") && has(p, "class='again'") && has(p, "<details>"));
  // Nothing found: that section starts open, with the search again link
  assert(has(portalPageNetworks({}, false, ""), "<details open>"));
  assert(!has(p, "No AP set"));
  assert(has(p, "Set up your pet") && has(p, "class='pet'") && has(p, "2.4&nbsp;GHz"));
  // Error text is escaped too (it can contain the SSID)
  p = portalPageNetworks(nets, false, "Couldn't join " + evil);
  assert(!has(p, "<script>x") && has(p, "role='alert'"));
  // Scanning: spinner and auto-reload, no refresh link
  p = portalPageNetworks({}, true, "");
  assert(has(p, "http-equiv='refresh'") && !has(p, "href='/scan'"));
  // Password page: SSID escaped in the heading and the hidden field
  p = portalPagePassword(evil, true);
  assert(!has(p, "<script>x") && has(p, "value='&lt;script&gt;"));
  // No password field and no masking when it opens (iOS would offer a "strong
  // password" instead of the keyboard); "Hide password" masks it on request
  assert(!has(p, "class='pw'") && !has(p, "type='password'") && has(p, "Hide password") and has(p, "disabled>Join"));
  // iOS reads the word "Password" in the page as a new account: it's drawn by CSS
  assert(!has(p, ">Password<") && !has(p, ">Hide password<") && has(p, "data-l='Password'") && has(p, "one-time-code"));
  assert(!has(portalPageNetworks(nets, false, ""), ">Password<"));
  p = portalPagePassword("Cafe", false);
  assert(!has(p, "class='pw'") && has(p, "no password"));
  p = portalPageConnecting(evil);
  assert(!has(p, "<script>x"));
  // Once joined, the page points the phone back to Ganamos
  assert(has(p, "fetch('/status'") && has(p, "https://ganamos.earth/connect-pet?from=pet") && has(p, "Open Ganamos"));
  // Each status check times out, so a stalled request can't stop the page
  assert(has(p, "AbortController") && has(p, "id='k' hidden") && has(p, "var ok=0"));
  // Already joined (the phone's sheet reloaded): success shows straight away
  p = portalPageConnecting("funnycat", true);
  assert(has(p, "id='w' hidden") && !has(p, "id='k' hidden") && has(p, "var ok=1") && has(p, "Your pet is online"));
  // In the iPhone setup sheet no outside site loads: it says tap Done, and the
  // link to Ganamos only shows in a normal browser
  assert(has(p, "Tap Done") && has(p, "id='g' style='display:none'") && has(p, "Safari"));
  assert(portalUrlEncode("a b/c") == "a%20b%2Fc");
  assert(portalHtmlEscape(std::string("a\x01" "b")) == "a&#65533;b");
  // Form/query decoding
  assert(portalFormValue("s=fun+ny%26cat&p=a%3Db", "s") == "fun ny&cat");
  assert(portalFormValue("s=fun+ny%26cat&p=a%3Db", "p") == "a=b");
  assert(portalFormValue("s=x", "p").empty() && !portalFormHas("s=x", "p"));
  assert(portalFormHas("s=x&open=1", "open") && portalFormHas("open", "open"));
  assert(portalFormValue("s=%zz%4", "s") == "%zz%4");
  // 0.1.19: the lock is drawn once and reused per row, and a full list
  // (15 networks, the most shown) stays small enough to arrive quickly
  { std::vector<PortalNet> many;
    for (int i = 0; i < 15; i++) many.push_back({"HomeNetwork-" + std::to_string(i), -50 - 3 * i, true});
    std::string q = portalPageNetworks(many, false, "");
    size_t locks = 0;
    for (size_t at = q.find("href='#lk'"); at != std::string::npos; at = q.find("href='#lk'", at + 1)) locks++;
    assert(locks == 15 && has(q, "<symbol id='lk'"));
    printf("network page: %zu bytes with 15 networks\n", q.size());
    assert(q.size() < 12000); }
  // Tap feedback script is on every page
  assert(has(portalPagePassword("x", true), "Joining..."));
  puts("portal pages ok");
}
'''
# The setup portal's server (setup_portal.cpp, hardware: text checks). Phones'
# "is there internet?" checks get a tiny redirect at once, never the page;
# icons get a quick 404 instead of the page again; the captive portal API
# (DHCP option 114) gets its JSON; several connections at once fit
portal = (root / 'setup_portal.cpp').read_text()
# The probe list lives in portal_logic.h (0.1.36; unit tests: portal_speed_test.py)
portal_logic = (root / 'portal_logic.h').read_text()
for probe in ['"/hotspot-detect.html"', '"/generate_204"', '"/gen_204"', '"/connecttest.txt"', '"/ncsi.txt"']:
    assert probe in portal_logic, probe
assert '} else if (portalIsProbe(path)) {\n    sendRedirectHome(c);' in portal
assert portal.index('portalIsProbe(path)') < portal.index('path == "/" && method == "GET"')
assert '"/favicon.ico"' in portal and '404 Not Found' in portal
assert 'application/captive+json' in portal and 'user-portal-url' in portal
assert 'WiFiServer server(80, LISTEN_QUEUE);' in portal and 'static const int MAX_CONNS = 10;' in portal
assert 'WiFi.setSleep(false);' in portal
# Timing lines a real-device log can be read for
assert 'probe answered' in portal and 'page served' in portal and 'captive API answered' in portal

cxx = shutil.which('clang++') or shutil.which('g++')
with tempfile.TemporaryDirectory() as d:
    t = Path(d) / 't.cpp'
    t.write_text(main)
    exe = Path(d) / 't'
    subprocess.run([cxx, '-std=c++17', '-I', str(root), str(t), str(root / 'portal_pages.cpp'), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
