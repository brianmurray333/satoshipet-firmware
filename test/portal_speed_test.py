"""Host checks of the setup portal speed fixes (0.1.36).
Run: python3 test/portal_speed_test.py (requires clang++ or g++).

- watchdog.h: the task watchdog is fed only from a task that is on it. Wi-Fi
  setup runs before the main loop joins the watchdog, and every bare
  esp_task_wdt_reset() there logged "task not found" (thousands of lines on
  an unpaired pet). No code calls esp_task_wdt_reset() but the helper.
- setup_portal.cpp: replies never block the server. The network list (about
  8 KB) is bigger than a connection's send buffer, and WiFiClient::write()
  waited for the phone inside select() (up to 10 x 1 s), freezing the whole
  portal: pages took 8-10 s and the iPhone setup sheet stayed blank. Each
  connection now keeps the rest of its reply and the loop passes it on.
- portal_logic.h: probes still get the redirect (the iPhone sheet opens);
  certificate checks (OCSP) get a quick empty 404 instead.
"""
from pathlib import Path
import re, shutil, subprocess, tempfile

root = Path(__file__).resolve().parents[1] / 'satoshi_pet_heltec'


def block(src, marker):
    """The function (or block) starting at marker, through its closing brace."""
    a = src.index(marker)
    i = src.index('{', a)
    depth, j = 1, i + 1
    while depth:
        depth += (src[j] == '{') - (src[j] == '}')
        j += 1
    return src[a:j]


# ---- The watchdog: only the safe helper resets it ----
wd = (root / 'watchdog.h').read_text()
feed = block(wd, 'inline void feedWatchdog()')
assert 'esp_task_wdt_status(NULL) == ESP_OK' in feed and 'esp_task_wdt_reset();' in feed
sources = sorted(p for p in root.iterdir() if p.suffix in ('.cpp', '.ino', '.h', '.c'))
callers = []
for p in sources:
    text = p.read_text(errors='replace')
    if p.name != 'watchdog.h':
        assert 'esp_task_wdt_reset(' not in text, f'{p.name}: use feedWatchdog() (watchdog.h)'
    if 'feedWatchdog();' in text and p.name != 'watchdog.h':
        callers.append(p.name)
        assert '#include "watchdog.h"' in text, f'{p.name} calls feedWatchdog() without watchdog.h'
for must in ['setup_screens.cpp', 'satoshi_pet_heltec.ino', 'ui_bits.cpp', 'sound.cpp', 'pet_blob.cpp']:
    assert must in callers, must
# The setup sleep still takes a watched task off the watchdog and back on
screens = (root / 'setup_screens.cpp').read_text()
sleep = block(screens, 'void setupSleepUntilPress(')
assert 'bool watched = esp_task_wdt_status(NULL) == ESP_OK;' in sleep
assert sleep.index('esp_task_wdt_delete(NULL)') < sleep.index('esp_light_sleep_start()') < sleep.index('esp_task_wdt_add(NULL)')
for name in ['runSetupWelcome(', 'setupSleepNotice(', 'playHatchAnimation(', 'showUnpairedNotice(']:
    assert 'feedWatchdog();' in block(screens, name), name
# The paired loop still joins the watchdog (15 s) and its light sleep leaves and rejoins it
ino = (root / 'satoshi_pet_heltec.ino').read_text()
assert 'esp_task_wdt_add(NULL);                  // Add current task (main loop)' in ino
assert 'feedWatchdog();\n      esp_task_wdt_delete(NULL);\n      esp_light_sleep_start();\n      esp_task_wdt_add(NULL);' in ino

# ---- The portal's server: nothing waits on a phone ----
portal = (root / 'setup_portal.cpp').read_text()
code = re.sub(r'//[^\n]*', '', portal)
assert '.write(' not in code, 'WiFiClient::write() can block for seconds'
flush = block(portal, 'static bool flushReply(Conn &k)')
assert 'MSG_DONTWAIT' in flush and 'EAGAIN' in flush and 'delay(' not in flush
assert 'flushReply(c);' in block(portal, 'static void queueReply(Conn &c, const std::string &data)')
service = block(portal, 'static void serviceHttp(WiFiServer &server)')
assert 'if (k.replied) {' in service and 'SEND_LIMIT_MS' in service
assert 'if (!k.replied || k.outPos >= k.out.size()) closeConn(k);' in service
assert service.index('if (k.replied) {') < service.index('k.client.available()')
# The "page served" timing is logged once the socket has all of it
assert 'page served' in block(portal, 'static void logPageDone(Conn &k)')
# One scan before the access point starts, else only on "Search again"; the
# only station connects are the join the phone asked for
assert code.count('WiFi.scanNetworks(') == 2
assert 'WiFi.scanNetworks(true)' in block(portal, '  } else if (path == "/scan" && method == "GET") {')
assert code.index('int n = WiFi.scanNetworks();') < code.index('WiFi.softAP(apName')
join = block(code, 'static bool tryJoin(')
assert code.count('WiFi.begin(') == 2 and join.count('WiFi.begin(') == 2
assert 'WiFi.setAutoReconnect(false);' in block(portal, 'bool runSetupPortal(')
# Certificate checks are answered before anything else that could send a page
route = block(portal, 'static void route(Conn &c,')
assert route.index('portalIsCertCheck(host)') < route.index('s_joinState == JOIN_OK && path != "/status"')
assert route.index('portalIsCertCheck(host)') > route.index('if (captiveJson) {')
assert 'route(k, method, path, query, body, captiveJson, portalHost(lower));' in portal

main = r'''
#include <cassert>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>
#include "portal_logic.h"

// ---- flushReply, with a socket that takes so much at a time ----
#define MSG_DONTWAIT 0x08
static size_t room = 0;       // what the socket takes before it's full
static bool broken = false;   // the phone went
static std::string wire;
static int sends = 0;
static int send(int fd, const void *p, size_t n, int flags) {
  sends++;
  assert(fd == 7 && (flags & MSG_DONTWAIT));
  if (broken) { errno = ECONNRESET; return -1; }
  if (!room) { errno = EAGAIN; return -1; }
  size_t k = n < room ? n : room;
  wire.append((const char *)p, k);
  room -= k;
  return (int)k;
}
struct Client { int f = 7; int fd() const { return f; } };
struct Conn { Client client; std::string out; size_t outPos = 0; };
''' + block(portal, 'static bool flushReply(Conn &k)') + r'''

int main() {
  // A page bigger than the send buffer: what fits goes now, the rest later,
  // and no call waits
  Conn k;
  k.out = std::string(8270, 'x');
  room = 5760;
  assert(!flushReply(k) && k.outPos == 5760 && wire.size() == 5760);
  assert(!flushReply(k) && k.outPos == 5760);   // still full: back at once
  room = 1000;
  assert(!flushReply(k) && k.outPos == 6760);
  room = 100000;
  assert(flushReply(k) && k.outPos == 8270 && wire == k.out);
  assert(flushReply(k));                          // nothing left: done
  // A phone that went: done (closed), not retried forever
  Conn g; g.out = "abc"; broken = true; room = 10;
  assert(flushReply(g) && g.outPos == 0);
  broken = false;
  // No socket at all
  Conn n; n.out = "abc"; n.client.f = -1;
  assert(flushReply(n));

  // ---- Request sorting ----
  assert(portalIsProbe("/hotspot-detect.html") && portalIsProbe("/library/test/success.html"));
  assert(portalIsProbe("/generate_204") && portalIsProbe("/gen_204") && portalIsProbe("/connecttest.txt"));
  assert(!portalIsProbe("/") && !portalIsProbe("/status") && !portalIsProbe("/hotspot-detect.html/x"));
  assert(!portalIsProbe("/ME8wTTBLMEkwRzAHBgUrDgMCGgQU1hMHX7beoRvfAYLTl%2BHTfG6SVQkE"));

  assert(portalHost("\r\nhost: ocsp.apple.com\r\naccept: */*") == "ocsp.apple.com");
  assert(portalHost("\r\naccept: */*\r\nhost:captive.apple.com") == "captive.apple.com");
  assert(portalHost("\r\nhost: 192.168.4.1:80 \r\n") == "192.168.4.1");
  assert(portalHost("\r\nx-host: a\r\n") == "" && portalHost("") == "" && portalHost("\r\nhost:   \r\n") == "");

  // iPhones' certificate checks: a quick 404, never the page
  assert(portalIsCertCheck("ocsp.apple.com") && portalIsCertCheck("ocsp2.apple.com"));
  assert(portalIsCertCheck("ocsp.digicert.com") && portalIsCertCheck("ocsp.pki.goog") && portalIsCertCheck("r3.o.lencr.org") == false);
  // Internet checks and the pet itself are never taken for one
  assert(!portalIsCertCheck("captive.apple.com") && !portalIsCertCheck("www.apple.com"));
  assert(!portalIsCertCheck("connectivitycheck.gstatic.com") && !portalIsCertCheck("192.168.4.1") && !portalIsCertCheck(""));
  printf("flush: %d sends\n", sends);
  puts("portal speed ok");
}
'''
cxx = shutil.which('clang++') or shutil.which('g++')
with tempfile.TemporaryDirectory() as d:
    t = Path(d) / 't.cpp'
    t.write_text(main)
    exe = Path(d) / 't'
    subprocess.run([cxx, '-std=c++17', '-Wall', '-I', str(root), str(t), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print('portal_speed_test: ok')
