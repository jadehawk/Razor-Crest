"""Exercise the actual HalAudio speed/position methods with a deterministic PCM source."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
hal = (root / "lib/hal/HalAudio.cpp").read_text()
methods = hal[hal.index("bool HalAudio::preparePlaybackSpeed("):hal.index("bool HalAudio::playCompressed(")]
code = r"""
#include "AudiobookTimeStretch.h"
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <functional>
#include <memory>
#include <new>
#define LOG_ERR(...) ((void)0)
#define LOG_INF(...) ((void)0)
void logHeap(const char*) {}
struct CompressedAudio {
  uint32_t position = 0;
  uint32_t durationMs() const { return 90000; }
  bool seekMs(uint32_t at) { position = at; return true; }
  int read(uint8_t* dst, size_t size) {
    std::fill(dst, dst + size, uint8_t{0}); return int(size);
  }
};
struct Manager {
  uint32_t submitted = 0;
  bool success = false;
  std::function<int(uint8_t*, size_t)> read;
  void setVolume(uint8_t) {}
  bool playPcm16(const std::function<int(uint8_t*, size_t)>& cb) {
    read = cb; submitted = 0; success = false; return true;
  }
  void powerDown() { read = {}; }
  bool playbackSucceeded() const { return success; }
  uint32_t submittedFrames() const { return submitted; }
};
struct HalAudio {
  bool file = true, bookRunning = false;
  uint32_t positionBaseMs = 0;
  unsigned activeSpeed = 100;
  CompressedAudio decoder;
  Manager manager;
  std::unique_ptr<AudiobookTimeStretch> stretch;
  bool preparePlaybackSpeed(unsigned);
  bool resumeBook(uint32_t, uint8_t, unsigned = 100);
  uint32_t bookPositionMs() const;
  uint32_t pauseBook();
};
""" + methods + r"""
int main() {
  HalAudio h;
  assert(h.resumeBook(10000, 50));
  assert(!h.stretch);
  uint8_t bytes[256];
  assert(h.manager.read(bytes, sizeof(bytes)) == 256);
  h.manager.submitted = 16000;
  assert(h.bookPositionMs() == 11000);
  assert(h.pauseBook() == 10900);
  assert(h.resumeBook(10900, 50, 200));
  auto* allocated = h.stretch.get();
  assert(allocated && h.manager.read(bytes, sizeof(bytes)) == 256);
  h.manager.submitted = 16000;
  assert(h.bookPositionMs() == 12900);
  assert(h.pauseBook() == 12700);
  assert(h.resumeBook(12700, 50, 125) && h.stretch.get() == allocated);
  h.manager.submitted = 16000;
  assert(h.bookPositionMs() == 13950);
  assert(h.pauseBook() == 13825);
  // A pause immediately after a seek cannot move before that seek.
  assert(h.resumeBook(45000, 50, 150));
  h.manager.submitted = 16;
  assert(h.pauseBook() == 45000);
  assert(h.resumeBook(89000, 50, 200));
  h.manager.submitted = 16000;
  assert(h.bookPositionMs() == 90000);
  h.manager.success = true;
  assert(h.pauseBook() == 90000);
  assert(h.resumeBook(0, 50));
  assert(h.stretch.get() == allocated); // Bypass at 1x, reuse on next speed change.
  assert(!h.preparePlaybackSpeed(110));
}
"""
with tempfile.TemporaryDirectory(prefix="audiobook-hal-") as directory:
    directory = Path(directory)
    cpp = directory / "test.cpp"
    cpp.write_text(code)
    src = root / "lib/CompressedAudio/src"
    exe = directory / "test"
    subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined", "-I" + str(src), str(cpp),
                    str(src / "AudiobookTimeStretch.cpp"), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("HalAudio speed clock, DMA correction, seek bounds, reuse, 1x bypass and EOF passed.")
