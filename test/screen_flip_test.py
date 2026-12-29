"""Host checks of "Button on the right": the screen flipped for a right-handed
case (0.1.35, screen_orientation_logic.h, screen_orientation.cpp).
Run: python3 test/screen_flip_test.py (requires clang++ or g++).

- `buttonRight` in the check-in: true, false, left out (the stored value
  kept), the wrong type ("true", 1, an object...) and null (kept too)
- flash: the setting survives a restart (two runs of the same program share
  a fake flash), so the boot logo and setup are the right way up before any
  Wi-Fi; a repeat of the same value writes nothing
- applyScreenOrientation sends the flip, or the normal orientation, every time
- every display init() in the firmware is followed by applyScreenOrientation
  (init() puts the screen chip back to the normal orientation), and nothing
  else turns or mirrors the screen
- config.cpp keeps the field in its response filter, reads it as a real
  boolean and applies a change at once. With ArduinoJson on this computer the
  exact expression is also run against real JSON.
"""
from pathlib import Path
import os, re, shutil, subprocess, tempfile

root = Path(__file__).resolve().parents[1] / 'satoshi_pet_heltec'
read = lambda n: (root / n).read_text()


def block(src, marker):
    a = src.index(marker)
    i = src.index('{', a)
    depth, j = 1, i + 1
    while depth:
        depth += (src[j] == '{') - (src[j] == '}')
        j += 1
    return src[a:j]


ver, cfg = read('version.h'), read('config.cpp')
assert int(re.search(r'#define FIRMWARE_VERSION_CODE (\d+)', ver).group(1)) >= 135

# ---- every display init() is followed by the orientation (source check) ----
sources = sorted(p for p in root.iterdir() if p.suffix in ('.ino', '.cpp') and p.name != 'qrcodegen.c')
init_re = re.compile(r'\b(\w+)\s*(?:\.|->)\s*init\s*\(\s*\)\s*;')
sites = 0
for p in sources:
    src = p.read_text()
    for m in init_re.finditer(src):
        var = m.group(1)
        line = src.count('\n', 0, m.start()) + 1
        rest = src[m.end():]
        nxt = re.match(r'\s*applyScreenOrientation\s*\(\s*(\w+)\s*\)\s*;', rest)
        assert nxt, f'{p.name}:{line}: {var}.init() must be followed by applyScreenOrientation({var});'
        assert nxt.group(1) == var, f'{p.name}:{line}: applyScreenOrientation({nxt.group(1)}) after {var}.init()'
        sites += 1
    # Nothing else may turn, mirror or reset the screen's orientation
    if p.name == 'screen_orientation.cpp':
        continue  # the helper itself
    for bad in ('mirrorScreen(', 'resetOrientation(', 'screenRotate(', 'resetScreenRotate(', 'flipScreenVertically('):
        assert bad not in src, f'{p.name} calls {bad}: use applyScreenOrientation'
    # Nor the raw SSD1306 commands for it (segment remap 0xA0/0xA1, COM scan 0xC0/0xC8)
    for m in re.finditer(r'(?:Wire\.write|sendCommand)\s*\(\s*(0x[0-9A-Fa-f]+)', src):
        assert int(m.group(1), 16) not in (0xA0, 0xA1, 0xC0, 0xC8), f'{p.name}: raw orientation command {m.group(1)}'
assert sites >= 13, sites  # 12 in the sketch, 1 in setup_screens.cpp (0.1.35)
orient = read('screen_orientation.cpp')
assert 'flipScreenVertically()' in block(orient, 'void applyScreenOrientation(')
assert 'resetOrientation()' in block(orient, 'void applyScreenOrientation(')

# The boot splash comes after the first init (so it is flipped too)
boot = block(read('satoshi_pet_heltec.ino'), 'void setup() {')
assert boot.index('applyScreenOrientation(display);') < boot.index('playBootSplash(display);')

# ---- config.cpp reads it ----
assert '"buttonRight"' in block(cfg, 'static void configFilter(')
apply = block(cfg, 'static bool applyConfigDoc(JsonDocument &doc) {')
EXPR = 'b.isNull() ? SF_MISSING : !b.is<bool>() ? SF_OTHER : b.as<bool>() ? SF_TRUE : SF_FALSE'
assert 'JsonVariantConst b = config["buttonRight"];' in apply and EXPR in apply
assert 'if (screenFlipSet(screenFlipFromField(f, screenFlipped()))) {' in apply
assert 'applyScreenOrientation(display);' in apply

# ---- the rules and the flash (host build) ----
stub_prefs = r'''
#pragma once
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
// A fake flash kept in a file (FLASH_FILE), so a second run is a restart
extern int g_writes;
struct Preferences {
  std::string ns; bool ro = true; std::map<std::string, std::string> kv;
  static std::string path() { const char *p = getenv("FLASH_FILE"); return p ? p : "flash.txt"; }
  bool begin(const char *n, bool readOnly) {
    ns = n; ro = readOnly; kv.clear();
    FILE *f = fopen(path().c_str(), "r");
    bool found = false;
    if (f) {
      char k[128], v[128];
      while (fscanf(f, "%127s %127s", k, v) == 2) { kv[k] = v; if (std::string(k).rfind(ns + "/", 0) == 0) found = true; }
      fclose(f);
    }
    return readOnly ? found : true;  // like NVS: a namespace never written can't be opened read-only
  }
  bool getBool(const char *k, bool d) { auto it = kv.find(ns + "/" + k); return it == kv.end() ? d : it->second == "1"; }
  void putBool(const char *k, bool v) {
    if (ro) abort();
    kv[ns + "/" + k] = v ? "1" : "0"; g_writes++;
    FILE *f = fopen(path().c_str(), "w");
    for (auto &e : kv) fprintf(f, "%s %s\n", e.first.c_str(), e.second.c_str());
    fclose(f);
  }
  void end() {}
};
'''
stub_display = r'''
#pragma once
struct SSD1306Wire {
  int flips = 0, resets = 0, angle = 0;  // the chip's orientation as last sent
  void init() { angle = 0; }             // the chip goes back to normal
  void flipScreenVertically() { flips++; angle = 180; }
  void resetOrientation() { resets++; angle = 0; }
};
'''
main = r'''
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include "HT_SSD1306Wire.h"
#include "screen_orientation.h"
int g_writes = 0;

static void parsing() {
  // true / false set it; left out, null or the wrong type keep what's stored
  for (bool stored : {false, true}) {
    assert(screenFlipFromField(SF_TRUE, stored) == true);
    assert(screenFlipFromField(SF_FALSE, stored) == false);
    assert(screenFlipFromField(SF_MISSING, stored) == stored);
    assert(screenFlipFromField(SF_OTHER, stored) == stored);
  }
}

int main(int argc, char **argv) {
  const char *step = argc > 1 ? argv[1] : "";
  SSD1306Wire d;
  if (!strcmp(step, "first")) {
    parsing();
    // Never set: the normal way up, and reading writes nothing
    assert(!screenFlipped());
    d.init(); applyScreenOrientation(d);
    assert(d.angle == 0 && d.resets == 1 && d.flips == 0);
    assert(g_writes == 0);
    // The same value again: nothing written, nothing to apply
    assert(!screenFlipSet(false) && g_writes == 0);
    // Turned on: written once, applied
    assert(screenFlipSet(true) && g_writes == 1 && screenFlipped());
    applyScreenOrientation(d);
    assert(d.angle == 180);
    assert(!screenFlipSet(true) && g_writes == 1);
    // Re-init (screen woken): the chip is back to normal until applied again
    d.init(); assert(d.angle == 0);
    applyScreenOrientation(d); assert(d.angle == 180);
    puts("first run ok");
  } else if (!strcmp(step, "restart-on")) {
    // After a restart, before any check-in: still flipped from the first frame
    assert(screenFlipped());
    d.init(); applyScreenOrientation(d);
    assert(d.angle == 180 && d.flips == 1);
    // A check-in turns it off: written, applied at once
    assert(screenFlipSet(screenFlipFromField(SF_FALSE, screenFlipped())) && g_writes == 1);
    applyScreenOrientation(d);
    assert(d.angle == 0);
    // A check-in from an older server (no field): kept
    assert(!screenFlipSet(screenFlipFromField(SF_MISSING, screenFlipped())) && g_writes == 1);
    puts("restart (on) ok");
  } else if (!strcmp(step, "restart-off")) {
    assert(!screenFlipped());
    d.init(); applyScreenOrientation(d);
    assert(d.angle == 0);
    // The wrong type doesn't turn it on
    assert(!screenFlipSet(screenFlipFromField(SF_OTHER, screenFlipped())) && g_writes == 0);
    puts("restart (off) ok");
  } else {
    return 2;
  }
  return 0;
}
'''

json_main = r'''
#include <cassert>
#include <cstdio>
#include <ArduinoJson.h>
#include "screen_orientation_logic.h"
static ScreenFlipField field(const char *json) {
  JsonDocument doc;
  assert(!deserializeJson(doc, json));
  JsonObjectConst config = doc["config"].as<JsonObjectConst>();
  JsonVariantConst b = config["buttonRight"];
  ScreenFlipField f = %s;
  return f;
}
int main() {
  assert(field("{\"config\":{\"buttonRight\":true}}") == SF_TRUE);
  assert(field("{\"config\":{\"buttonRight\":false}}") == SF_FALSE);
  assert(field("{\"config\":{}}") == SF_MISSING);
  assert(field("{\"config\":{\"buttonRight\":null}}") == SF_MISSING);
  assert(field("{\"config\":{\"buttonRight\":\"true\"}}") == SF_OTHER);
  assert(field("{\"config\":{\"buttonRight\":1}}") == SF_OTHER);
  assert(field("{\"config\":{\"buttonRight\":0}}") == SF_OTHER);
  assert(field("{\"config\":{\"buttonRight\":{}}}") == SF_OTHER);
  assert(field("{\"config\":{\"buttonRight\":[true]}}") == SF_OTHER);
  puts("json ok");
  return 0;
}
''' % EXPR

cxx = shutil.which('clang++') or shutil.which('g++')
assert cxx, 'needs clang++ or g++'
with tempfile.TemporaryDirectory() as tmp:
    t = Path(tmp)
    stubs = t / 'stubs'
    stubs.mkdir()
    (stubs / 'Preferences.h').write_text(stub_prefs)
    (stubs / 'HT_SSD1306Wire.h').write_text(stub_display)
    (t / 'main.cpp').write_text(main)
    exe = t / 'screen_flip_test'
    # The stubs come first, so the firmware's own module builds against them
    subprocess.run([cxx, '-std=c++17', '-Wall', '-Werror', '-I', str(stubs), '-I', str(root),
                    str(t / 'main.cpp'), str(root / 'screen_orientation.cpp'), '-o', str(exe)], check=True)
    for name, steps in [('on', ['first', 'restart-on', 'restart-off']), ('fresh', ['restart-off'])]:
        env = dict(os.environ, FLASH_FILE=str(t / f'flash-{name}.txt'))
        for step in steps:
            subprocess.run([str(exe), step], check=True, env=env)

    inc = next((p for p in [Path.home() / 'Arduino/libraries/ArduinoJson/src', Path('/usr/include/ArduinoJson')]
                if (p / 'ArduinoJson.h').exists()), None)
    if inc:
        (t / 'json.cpp').write_text(json_main)
        subprocess.run([cxx, '-std=c++17', '-Wall', '-Werror', '-I', str(inc), '-I', str(root),
                        str(t / 'json.cpp'), '-o', str(t / 'json')], check=True)
        subprocess.run([str(t / 'json')], check=True)
    else:
        print('ArduinoJson not found: the real-JSON check was skipped')
print(f'screen_flip_test: ok ({sites} init sites)')


# A live change (from a check-in) must rewrite the whole screen: the chip's
# segment remap only applies to data written after it, and the library sends
# only changed parts of a frame, so unchanged columns would stay in the old
# orientation until the next wake.
_cfg = (root / 'config.cpp').read_text()
_i = _cfg.index('if (screenFlipSet(')
_blk = _cfg[_i:_i + 900]
assert _blk.index('applyScreenOrientation(display);') < _blk.index('display.resetDisplay();'), \
    'a live flip must call display.resetDisplay() after applyScreenOrientation'
print('live flip rewrites the whole screen: ok')
