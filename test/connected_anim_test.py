"""Host checks of the "Connected!" screen after Wi-Fi joins (0.1.38,
wifi_connected.cpp).
Run: python3 test/connected_anim_test.py (requires clang++ or g++).

- The plain one-frame "Connected!" (drawn at x 64 with no alignment, held
  with delay(1500)) is gone from every place that showed it
- Every path that joins a network through the setup portal and then says
  "Connected!" plays showWifiConnected(display, WiFi.SSID()) instead: the
  new-Wi-Fi portal (enterWifiConfigPortal, reached from the Wi-Fi menu and
  the hold on the home screen) is the only one today
- The animation: arcs fill one by one, then a ripple and twinkles, the
  title centred in 16 px and "to <SSID>" centred in 10 px under it; about
  1.5-2 s at 25 fps, through uiAnimate (which feeds the watchdog and the
  sound in its loop; a press skips the rest)
- "to <SSID>" is cut with "..." to fit 124 px (whole UTF-8 characters) and
  left off when the SSID is empty
"""
from pathlib import Path
import re, shutil, subprocess, tempfile

root = Path(__file__).resolve().parents[1] / 'satoshi_pet_heltec'
read = lambda n: (root / n).read_text()
ino, ui, wc, wch, ver = read('satoshi_pet_heltec.ino'), read('ui_bits.cpp'), read('wifi_connected.cpp'), read('wifi_connected.h'), read('version.h')
srcs = {p.name: p.read_text() for p in root.iterdir() if p.suffix in ('.ino', '.cpp', '.h')}


def block(src, marker):
    """The function (or block) starting at marker, through its closing brace."""
    a = src.index(marker)
    i = src.index('{', a)
    depth, j = 1, i + 1
    while depth:
        depth += (src[j] == '{') - (src[j] == '}')
        j += 1
    return src[a:j]


# ---- the old plain screen is gone ----
for name, s in srcs.items():
    assert 'drawString(64, 25, "Connected!")' not in s, name
# "Connected!" on its own (not "<name> Connected!", the pairing screen) is
# only drawn by the new animation
for name, s in srcs.items():
    if name == 'wifi_connected.cpp':
        continue
    assert not re.search(r'drawString\([^;]*"Connected!"', s), name

# ---- every Connected path plays the animation ----
portal = block(ino, 'void enterWifiConfigPortal() {')
joined = block(portal, 'if (connected) {')
assert 'showWifiConnected(display, WiFi.SSID());' in joined
assert 'delay(1500)' not in joined and 'drawString' not in joined
assert '#include "wifi_connected.h"' in ino
# Every setup-portal run that can end joined is either the first setup
# (which goes straight on to pairing: no "Connected!") or this one
runs = [m.start() for m in re.finditer(r'runSetupPortal\(', ino)]
assert len(runs) == 2, runs
assert ino.index('bool connected = runSetupPortal(') > ino.index('void enterWifiConfigPortal() {')
# ... and everything that opens the new-Wi-Fi portal goes through it
assert ino.count('enterWifiConfigPortal();') >= 3

# ---- the animation ----
show = block(wc, 'void showWifiConnected(')
assert 'wifiConnectedLine(d, ssid)' in show
m = re.search(r'uiAnimate\(d, WIFI_CONNECTED_MS, connectedFrame, &line, (\d+)\)', show)
assert m and 0 < int(m.group(1)) < 1800
total = int(re.search(r'WIFI_CONNECTED_MS = (\d+);', wch).group(1))
assert 2500 <= total <= 3500, total
# uiAnimate: a frame every 40 ms (25 fps), the watchdog fed in its loop
anim = block(ui, 'void uiAnimate(')
loop = block(anim, 'while (true) {')
assert 'feedWatchdog();' in loop and 't / 40' in loop
assert 'esp_task_wdt_reset' not in wc
frame = block(wc, 'void drawWifiConnectedFrame(')
assert 'setTextAlignment(TEXT_ALIGN_CENTER)' in frame
assert frame.index('setTextAlignment(TEXT_ALIGN_CENTER)') < frame.index('drawString(64, 28 - pop, "Connected!")')
assert 'ArialMT_Plain_16' in frame and 'ArialMT_Plain_10' in frame
assert 'drawString(64, 28 - pop, "Connected!")' in frame and 'drawString(64, 48, line)' in frame
assert 'a <= arcs' in frame and 'drawCircleQuads' in frame and 'twinkles(d, t' in frame
assert 'extern void drawTwinkle(' in wc
line = block(wc, 'String wifiConnectedLine(')
assert 'ssid.length() == 0' in line and 'uiFitWithDots(d, "to " + ssid, 124)' in line

# Version
assert int(re.search(r'#define FIRMWARE_VERSION_CODE (\d+)', ver).group(1)) >= 138

# ---- the SSID line, on a computer: pbFitWithDots (what uiFitWithDots
# runs) with Arial 10's widths ----
W = [3, 3, 4, 6, 6, 9, 7, 2, 3, 3, 4, 6, 3, 3, 3, 3, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 3, 3, 6, 6, 6, 6, 10, 7, 7, 7, 7, 7,
     6, 8, 7, 3, 5, 7, 6, 8, 7, 8, 7, 8, 7, 7, 6, 7, 7, 9, 7, 7, 6, 3, 3, 3, 5, 6, 3, 6, 6, 5, 6, 6, 3, 6, 6, 2, 2, 5,
     2, 8, 6, 6, 6, 6, 3, 5, 3, 6, 5, 7, 5, 5, 5, 3, 3, 3, 6]
main = r'''
#include <cassert>
#include <string>
#include "pb_cues_logic.h"
static const int W[] = {%s};
static int width(const char *s) {
  int w = 0;
  for (; *s; s++) {
    unsigned char c = (unsigned char)*s;
    if (c >= 32 && c < 127) w += W[c - 32];
    else if ((c & 0xC0) != 0x80) w += 6;   // a non-ASCII character
  }
  return w;
}
// wifiConnectedLine, as in wifi_connected.cpp
static std::string line(const std::string &ssid) {
  if (ssid.empty()) return "";
  char buf[96];
  snprintf(buf, sizeof buf, "to %%s", ssid.c_str());
  pbFitWithDots(buf, 124, width);
  return buf;
}
static bool validUtf8(const std::string &s) {
  for (size_t i = 0; i < s.size();) {
    unsigned char c = s[i];
    size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
    if (!n || i + n > s.size()) return false;
    for (size_t k = 1; k < n; k++) if ((s[i + k] & 0xC0) != 0x80) return false;
    i += n;
  }
  return true;
}
int main() {
  assert(line("") == "");
  assert(line("HomeNet") == "to HomeNet");
  std::string longest = "The Smith Family Network 5G Extender";   // 32 chars max in Wi-Fi, this is 37 bytes on purpose
  std::string a = line(longest);
  assert(width(a.c_str()) <= 124);
  assert(a.size() > 6 && a.compare(a.size() - 3, 3, "...") == 0);
  assert(a.compare(0, 3, "to ") == 0 && longest.compare(0, a.size() - 6, a.substr(3, a.size() - 6)) == 0);
  assert(width(("to " + longest).c_str()) > 124);
  // exactly at the edge stays whole
  std::string fit = "WWWWWWWWWWWWWW";   // 14 x 9 = 126 + "to " (9) > 124
  std::string b = line(fit);
  assert(width(b.c_str()) <= 124 && b.compare(b.size() - 3, 3, "...") == 0);
  std::string ok = "abcdefghijklmnopqrst";   // 20 x ~5.5 = 110 + 9 fits
  assert(width(("to " + ok).c_str()) <= 124 && line(ok) == "to " + ok);
  // a cut never splits a UTF-8 character
  std::string utf = "Caf\xC3\xA9 \xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9";
  std::string c = line(utf);
  assert(width(c.c_str()) <= 124 && validUtf8(c));
  puts("connected line ok");
  return 0;
}
''' % ', '.join(map(str, W))

cxx = shutil.which('clang++') or shutil.which('g++')
assert cxx, 'needs clang++ or g++'
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / 'connected_anim_test.cpp'
    exe = Path(tmp) / 'connected_anim_test'
    src.write_text(main)
    subprocess.run([cxx, '-std=c++17', '-Wall', '-Werror', '-I', str(root), str(src), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print('connected_anim_test: ok')
