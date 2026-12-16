#pragma once

#include <cstddef>
#include <cstdint>

// Bounded, mono, 16 kHz time stretching for audiobook PCM.
// All arrays are owned by one stream; no allocations in read().
class AudiobookTimeStretch {
 public:
  using ReadSource = int (*)(void*, uint8_t*, size_t);
  static constexpr uint32_t SampleRate = 16000;
  static constexpr bool validSpeed(unsigned percent) {
    return percent == 100 || percent == 125 || percent == 150 || percent == 200;
  }
  // Convert submitted output frames to the original audiobook timeline.
  static constexpr uint64_t sourceElapsedMs(uint32_t frames, unsigned percent) {
    return uint64_t(frames) * percent * 1000 / (SampleRate * 100);
  }
  void reset(unsigned percent);
  int read(uint8_t* dst, size_t bytes, void* context, ReadSource source);

 private:
  static constexpr int MinPeriod = SampleRate / 400;
  static constexpr int MaxPeriod = SampleRate / 65;
  static constexpr int Lookahead = 2 * MaxPeriod;
  static constexpr int Skip = 4;
  int16_t input[Lookahead];
  int16_t output[MaxPeriod];
  int16_t downsampled[Lookahead / Skip];
  unsigned speed = 100;
  int inputCount = 0, outputCount = 0, outputOffset = 0;
  int remainingCopy = 0, previousPeriod = 0;
  uint32_t previousDiff = 0;
  uint64_t inputFrames = 0, producedFrames = 0;
  bool eof = false, failed = false;

  bool fill(void* context, ReadSource source);
  int findPeriod();
  static int matchPeriod(const int16_t* samples, int low, int high, uint32_t& best, uint32_t& worst);
  void consume(int frames);
  bool produce(void* context, ReadSource source);
};
