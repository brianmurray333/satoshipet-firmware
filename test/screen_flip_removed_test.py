"""Host checks that "Button on the right" (the screen flip of 0.1.35-0.1.36)
is gone (0.1.37).
Run: python3 test/screen_flip_removed_test.py (requires clang++ or g++).

- No code flips the screen: no screen_orientation files, no
  applyScreenOrientation, flipScreenVertically, resetOrientation or
  screenRotate anywhere, so display.init() leaves the chip in the normal
  orientation (the display library's init sends it, and a full redraw)
- The check-in no longer reads buttonRight (not kept by the response filter)
- On boot, the stored setting (NVS namespace "sp-screen", key "flip") is
  removed once: nothing is written on a pet that never had it, and nothing
  more once it's gone
"""
from pathlib import Path
import re, shutil, subprocess, tempfile

root = Path(__file__).resolve().parents[1] / 'satoshi_pet_heltec'
read = lambda n: (root / n).read_text()
cfg, ino, ver = read('config.cpp'), read('satoshi_pet_heltec.ino'), read('version.h')


def block(src, marker):
    a = src.index(marker)
    i = src.index('{', a)
    depth, j = 1, i + 1
    while depth:
        depth += (src[j] == '{') - (src[j] == '}')
        j += 1
    return src[a:j]


# ---- nothing flips the screen ----
for gone in ('screen_orientation.h', 'screen_orientation.cpp', 'screen_orientation_logic.h'):
    assert not (root / gone).exists(), gone
for f in sorted(root.glob('*.cpp')) + sorted(root.glob('*.h')) + [root / 'satoshi_pet_heltec.ino']:
    src = f.read_text()
    for bad in ('screen_orientation', 'applyScreenOrientation', 'flipScreenVertically(', 'resetOrientation(',
                'screenRotate(', 'mirrorScreen(', 'buttonRight', 'screenFlip'):
        assert bad not in src, f'{f.name} still has {bad}'
assert '"buttonRight"' not in block(cfg, 'static void configFilter(')

# ---- the leftover setting is dropped on boot ----
setup = block(ino, 'void setup() {')
assert setup.index('otaBegin();') < setup.index('dropOldScreenFlip();') < setup.index('playBootSplash(display);')
drop = block(ino, 'static void dropOldScreenFlip() {')
assert drop.count('"sp-screen"') == 2 and drop.count('"flip"') == 2
assert '#include <nvs.h>' in ino

# Version
assert int(re.search(r'#define FIRMWARE_VERSION_CODE (\d+)', ver).group(1)) >= 137

# ---- the cleanup, run on a computer against a fake NVS ----
harness = r'''
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
typedef int esp_err_t;
typedef uint32_t nvs_handle_t;
#define ESP_OK 0
#define ESP_ERR_NVS_NOT_FOUND 0x1102
enum nvs_open_mode_t { NVS_READONLY, NVS_READWRITE };
static std::map<std::string, std::map<std::string, uint8_t>> flash;  // namespace -> key -> value
static std::map<nvs_handle_t, std::string> open_ns;
static nvs_handle_t next_h = 1;
static int writes = 0, logs = 0;
esp_err_t nvs_open(const char *ns, nvs_open_mode_t mode, nvs_handle_t *h) {
  if (!flash.count(ns)) {
    if (mode == NVS_READONLY) return ESP_ERR_NVS_NOT_FOUND;
    flash[ns]; writes++;
  }
  *h = next_h++; open_ns[*h] = ns; return ESP_OK;
}
esp_err_t nvs_get_u8(nvs_handle_t h, const char *k, uint8_t *v) {
  auto &m = flash[open_ns.at(h)]; auto it = m.find(k);
  if (it == m.end()) return ESP_ERR_NVS_NOT_FOUND;
  *v = it->second; return ESP_OK;
}
esp_err_t nvs_erase_key(nvs_handle_t h, const char *k) {
  auto &m = flash[open_ns.at(h)];
  if (!m.erase(k)) return ESP_ERR_NVS_NOT_FOUND;
  writes++; return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t) { return ESP_OK; }
void nvs_close(nvs_handle_t h) { open_ns.erase(h); }
#define F(s) s
struct { void println(const char *) { logs++; } } Serial;

DROP

int main() {
  // A pet that was never flipped: no namespace, nothing written or logged
  dropOldScreenFlip();
  assert(flash.empty() && writes == 0 && logs == 0);
  // Flipped, then turned back off: the key is there (false), and goes
  flash["sp-screen"]["flip"] = 0;
  dropOldScreenFlip();
  assert(!flash["sp-screen"].count("flip") && writes == 1 && logs == 1);
  // Flipped: goes too; other namespaces untouched
  flash["sp-screen"]["flip"] = 1;
  flash["satoshi-pet"]["flip"] = 1;
  dropOldScreenFlip();
  assert(!flash["sp-screen"].count("flip") && flash["satoshi-pet"]["flip"] == 1 && writes == 2 && logs == 2);
  // Every later boot: nothing more
  dropOldScreenFlip();
  dropOldScreenFlip();
  assert(writes == 2 && logs == 2 && open_ns.empty());
  std::puts("cleanup ok");
}
'''.replace('DROP', drop)

cxx = shutil.which('clang++') or shutil.which('g++')
assert cxx, 'requires clang++ or g++'
with tempfile.TemporaryDirectory() as tmp:
    t = Path(tmp)
    (t / 'main.cpp').write_text(harness)
    exe = t / 'drop'
    subprocess.run([cxx, '-std=c++17', '-Wall', '-Werror', str(t / 'main.cpp'), '-o', str(exe)], check=True)
    out = subprocess.run([str(exe)], check=True, capture_output=True, text=True).stdout
    assert 'cleanup ok' in out, out

print('screen_flip_removed_test: ok')
