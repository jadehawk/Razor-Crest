#include "AudiobookTimeStretch.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {
struct Source {
  std::vector<int16_t> pcm;
  size_t cursor = 0;
  size_t maxRead = 98;  // Exercise partial, frame-aligned reads.
  bool fail = false;
  static int read(void* context, uint8_t* dst, size_t bytes) {
    auto& s = *static_cast<Source*>(context);
    if (s.fail) return -1;
    const size_t count = std::min({bytes, s.maxRead, (s.pcm.size() - s.cursor) * 2});
    if (count) std::memcpy(dst, s.pcm.data() + s.cursor, count);
    s.cursor += count / 2;
    return static_cast<int>(count);
  }
};

std::vector<int16_t> run(AudiobookTimeStretch& stretch, Source& source, unsigned speed) {
  stretch.reset(speed);
  source.cursor = 0;
  std::vector<int16_t> out;
  uint8_t bytes[258];
  int read = 0;
  while ((read = stretch.read(bytes + 1, 256, &source, Source::read)) > 0) {
    assert(read % 2 == 0 && read <= 256);
    for (int i = 1; i <= read; i += 2)
      out.push_back(static_cast<int16_t>(uint16_t(bytes[i]) | (uint16_t(bytes[i + 1]) << 8)));
    assert(out.size() <= source.pcm.size());
  }
  assert(read == 0);
  assert(stretch.read(bytes, 256, &source, Source::read) == 0);
  assert(out.size() == (source.pcm.size() * 100 + speed / 2) / speed);
  return out;
}

double crossings(const std::vector<int16_t>& data) {
  const size_t start = 1600, end = data.size() - 1600;
  unsigned count = 0;
  for (size_t i = start + 1; i < end; ++i)
    if (data[i - 1] <= 0 && data[i] > 0) ++count;
  return count * 16000.0 / (end - start - 1);
}
}

int main() {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  AudiobookTimeStretch stretch;
  constexpr unsigned speeds[] = {100, 125, 150, 200};
  static_assert(sizeof(AudiobookTimeStretch) < 2048);
  static_assert(AudiobookTimeStretch::sourceElapsedMs(16000, 125) == 1250);
  static_assert(AudiobookTimeStretch::sourceElapsedMs(16000, 150) == 1500);
  static_assert(AudiobookTimeStretch::sourceElapsedMs(16000, 200) == 2000);
  static_assert(AudiobookTimeStretch::sourceElapsedMs(16000u * 3600 * 20, 200) == 144000000);
  assert(!AudiobookTimeStretch::validSpeed(110));
  printf("Processor state: %zu bytes\n", sizeof(stretch));
  for (int hz : {80, 125, 220, 330, 440}) {
    Source source;
    for (int i = 0; i < 16000 * 8 + 37; ++i)
      source.pcm.push_back(static_cast<int16_t>(20000 * std::sin(6.283185307179586 * hz * i / 16000)));
    for (unsigned speed : speeds) {
      const auto start = std::chrono::steady_clock::now();
      const auto result = run(stretch, source, speed);
      const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
      const double measured = crossings(result);
      printf("%d Hz @ %u%%: %zu frames, %.2f Hz, %.2f ms host\n", hz, speed, result.size(), measured, ms);
      // Integer pitch periods introduce a small quantization error.
      assert(std::abs(measured - hz) <= std::max(1.0, hz * 0.0125));
      if (speed == 100) assert(source.pcm == result);
    }
  }
  // EOF at every phase of the analysis window; short buffers and full scale.
  for (size_t n : {0, 1, 2, 39, 40, 127, 245, 246, 491, 492, 493, 999, 1001, 15000}) {
    Source source;
    for (size_t i = 0; i < n; ++i)
      source.pcm.push_back(i % 9 ? INT16_MIN : INT16_MAX);
    for (unsigned speed : speeds) run(stretch, source, speed);
  }
  Source silence;
  silence.pcm.resize(16000, 0);
  for (unsigned speed : speeds) {
    const auto result = run(stretch, silence, speed);
    assert(std::all_of(result.begin(), result.end(), [](int16_t x) { return x == 0; }));
  }
  // Live changes at arbitrary output boundaries, including the direct 1x
  // path, must never discard lookahead, return early EOF, or rewrite time.
  for (size_t n : {1u, 39u, 127u, 246u, 491u, 492u, 493u, 999u, 4000u, 128037u}) {
    for (unsigned initial : speeds) {
      Source source;
      for (size_t i = 0; i < n; ++i)
        source.pcm.push_back(static_cast<int16_t>(18000 * std::sin(6.283185307179586 * 220 * i / 16000)));
      stretch.reset(initial);
      uint8_t data[258];
      size_t frames = 0, calls = 0;
      uint64_t before = 0;
      int got;
      do {
        // Change repeatedly at non-pitch-aligned blocks and around EOF.
        if (calls % 3 == 1) stretch.setSpeed(speeds[(calls / 3 + initial) % 4]);
        const size_t want = (1 + (calls * 67) % 129) * 2;
        ++calls;
        got = stretch.read(data, want, &source, Source::read);
        assert(got >= 0 && !(got % 2) && size_t(got) <= want);
        frames += got / 2;
        const auto units = stretch.deliveredSourceUnits();
        assert(units >= before + uint64_t(got / 2) * 100);
        assert(units <= before + uint64_t(got / 2) * 200);
        before = units;
        assert(frames <= n && calls <= n + 2);
      } while (got);
      assert(source.cursor == n);
      const auto target = uint64_t(n) * 100;
      assert(before <= target + 100 && before + 100 >= target);
      for (unsigned speed : speeds) {
        stretch.setSpeed(speed);
        assert(stretch.read(data, sizeof(data), &source, Source::read) == 0);
      }
    }
  }
  Source fault;
  fault.fail = true;
  uint8_t bytes[256];
  stretch.reset(150);
  assert(stretch.read(bytes, sizeof(bytes), &fault, Source::read) == -1);
  assert(stretch.read(bytes, sizeof(bytes), &fault, Source::read) == -1);
  stretch.reset(200);
  assert(stretch.read(bytes, 1, &fault, Source::read) == -1);
  puts("Pitch, exact duration, 1x identity, EOF, reset and error tests passed.");
}
