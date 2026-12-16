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
#include <atomic>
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
  unsigned seeks = 0;
  uint32_t durationMs() const { return 90000; }
  bool seekMs(uint32_t at) { position = at; ++seeks; return true; }
  int read(uint8_t* dst, size_t size) {
    std::fill(dst, dst + size, uint8_t{0}); return int(size);
  }
};
struct Manager {
  uint32_t submitted = 0;
  unsigned starts = 0, stops = 0;
  bool success = false;
  std::function<int(uint8_t*, size_t)> read;
  void setVolume(uint8_t) {}
  bool playPcm16(const std::function<int(uint8_t*, size_t)>& cb) {
    read = cb; submitted = 0; success = false; ++starts; return true;
  }
  void powerDown() { read = {}; ++stops; }
  void block(unsigned count = 128) {
    uint8_t bytes[256];
    unsigned filled = 0;
    while (filled < count * 2) {
      const int n = read(bytes + filled, count * 2 - filled);
      assert(n > 0 && !(n % 2)); filled += n;
    }
    submitted += count;
  }
  bool playbackSucceeded() const { return success; }
  uint32_t submittedFrames() const { return submitted; }
};
struct HalAudio {
  bool file = true, bookRunning = false;
  uint32_t positionBaseMs = 0;
  std::atomic<unsigned> requestedSpeed{100};
  std::atomic<uint32_t> confirmedSourceMs{0};
  uint64_t deliveredUnits=0;
  uint32_t deliveredFrames=0, confirmedFrames=0;
  unsigned deliveredSpeed=100, confirmedSpeed=100;
  CompressedAudio decoder;
  Manager manager;
  std::unique_ptr<AudiobookTimeStretch> stretch;
  bool preparePlaybackSpeed(unsigned);
  bool requestPlaybackSpeed(unsigned);
  int readBookPcm(uint8_t*, size_t);
  bool resumeBook(uint32_t, uint8_t, unsigned = 100);
  uint32_t bookPositionMs() const;
  uint32_t pauseBook();
  void releaseIdleBuffers();
};
""" + methods + r"""
int main() {
  HalAudio h;
  assert(h.resumeBook(10000, 50));
  auto* allocated = h.stretch.get();
  assert(allocated);
  for (int i = 0; i < 125; ++i) h.manager.block();
  // The UI clock is conservative by at most one 128-frame submitted block.
  assert(h.bookPositionMs() == 10992);
  assert(h.requestPlaybackSpeed(200));
  for (int i = 0; i < 125; ++i) h.manager.block();
  assert(h.bookPositionMs() == 12984);
  assert(h.deliveredUnits == uint64_t(16000) * 300);
  assert(h.requestPlaybackSpeed(125));
  for (int i = 0; i < 125; ++i) h.manager.block();
  assert(h.bookPositionMs() >= 14200 && h.bookPositionMs() <= 14300);
  assert(h.requestPlaybackSpeed(100));
  for (int i = 0; i < 125; ++i) h.manager.block();
  assert(h.bookPositionMs() >= 15200 && h.bookPositionMs() <= 15350);
  assert(h.manager.starts == 1 && h.manager.stops == 0 && h.decoder.seeks == 1);
  assert(h.stretch.get() == allocated);
  const auto expected = 10000 + AudiobookTimeStretch::unitsToMs(h.deliveredUnits) - 100;
  assert(h.pauseBook() == expected);
  assert(h.manager.stops == 1);
  // A pause immediately after a seek cannot move before that seek.
  assert(h.resumeBook(45000, 50, 150));
  h.manager.block(16);
  assert(h.pauseBook() == 45000);
  assert(h.resumeBook(45000, 50, 200));
  h.manager.block();
  h.manager.block();
  // Source data returned for an unsuccessful write must not count.
  uint8_t bytes[256]; assert(h.manager.read(bytes, sizeof(bytes)) == 256);
  assert(h.deliveredFrames > h.manager.submittedFrames());
  assert(h.pauseBook() == 45000);
  assert(h.resumeBook(89000, 50, 200));
  h.manager.success = true;
  assert(h.pauseBook() == 90000);
  assert(h.resumeBook(0, 50));
  assert(h.stretch.get() == allocated);
  h.releaseIdleBuffers();assert(h.stretch.get()==allocated);
  assert(!h.requestPlaybackSpeed(110));
  h.pauseBook();h.releaseIdleBuffers();assert(!h.stretch);
  assert(h.resumeBook(5000,50,150)&&h.stretch&&h.bookPositionMs()==5000);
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
