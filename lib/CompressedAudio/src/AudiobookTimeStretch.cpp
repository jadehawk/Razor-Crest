/*
 * Pitch-period AMDF and overlap-add adapted from Sonic Lite.
 * Copyright 2010 Bill Cox. Apache-2.0, see ../licenses/Sonic-Apache-2.0.txt.
 * Source: waywardgeek/sonic b93885dcb70aae50c6f76b0fe4e0868f029a077e.
 * Adaptation: per-instance bounded 16 kHz streams, integer presets,
 * pull-based processing and exact-length EOF handling.
 */
#include "AudiobookTimeStretch.h"

#include <algorithm>
#include <climits>
#include <cstring>

void AudiobookTimeStretch::reset(unsigned percent) {
  speed = requestedSpeed = outputSpeed = validSpeed(percent) ? percent : 100;
  inputCount = outputCount = outputOffset = remainingCopy = previousPeriod = 0;
  previousDiff = 0;
  inputFrames = producedUnits = deliveredUnits = 0;
  eof = failed = finished = false;
}

bool AudiobookTimeStretch::fill(void* context, ReadSource source) {
  // CompressedAudio delivers signed little-endian 16-bit samples. The target
  // and host test platforms are little-endian. Require complete PCM frames.
  while (!eof && inputCount < Lookahead) {
    const size_t want = static_cast<size_t>(Lookahead - inputCount) * sizeof(int16_t);
    int n = source(context, reinterpret_cast<uint8_t*>(input + inputCount), want);
    if (n < 0 || static_cast<size_t>(n) > want || n % 2) {
      failed = true;
      return false;
    }
    if (!n) {
      eof = true;
      break;
    }
    inputCount += n / 2;
    inputFrames += n / 2;
  }
  if (eof) std::fill(input + inputCount, input + Lookahead, int16_t{0});
  return true;
}

int AudiobookTimeStretch::matchPeriod(const int16_t* samples, int low, int high,
                                      uint32_t& best, uint32_t& worst) {
  int bestPeriod = low, worstPeriod = low;
  uint32_t bestSum = 0, worstSum = 0;
  // At 16 kHz / 65 Hz, even the maximum signed PCM difference times
  // period squared fits in 32 bits. Avoid 64-bit multiplies in the search.
  static_assert(uint64_t(MaxPeriod) * MaxPeriod * 65535 <= UINT32_MAX);
  for (int p = low; p <= high; ++p) {
    uint32_t sum = 0;
    for (int i = 0; i < p; ++i) {
      const int diff = int(samples[i]) - int(samples[i + p]);
      sum += static_cast<uint32_t>(diff < 0 ? -diff : diff);
    }
    if (p == low || sum * bestPeriod < bestSum * p) {
      bestPeriod = p;
      bestSum = sum;
    }
    if (sum * worstPeriod > worstSum * p) {
      worstPeriod = p;
      worstSum = sum;
    }
  }
  best = bestSum / bestPeriod;
  worst = worstSum / worstPeriod;
  return bestPeriod;
}

int AudiobookTimeStretch::findPeriod() {
  for (int i = 0; i < Lookahead / Skip; ++i) {
    int sum = 0;
    for (int j = 0; j < Skip; ++j) sum += input[i * Skip + j];
    downsampled[i] = static_cast<int16_t>(sum / Skip);
  }
  uint32_t best, worst;
  const int coarse = matchPeriod(downsampled, MinPeriod / Skip, MaxPeriod / Skip, best, worst) * Skip;
  const int period = matchPeriod(input, std::max(MinPeriod, coarse - 4 * Skip),
                                 std::min(MaxPeriod, coarse + 4 * Skip), best, worst);
  // At an abruptly unvoiced segment, prefer the preceding period if the
  // current match is significantly worse and no clear new pitch was found.
  const int selected = best && previousPeriod && worst <= best * 3 &&
                               best * 2 > previousDiff * 3 ? previousPeriod : period;
  previousPeriod = period;
  previousDiff = best;
  return selected;
}

void AudiobookTimeStretch::consume(int frames) {
  const int used = std::min(inputCount, frames);
  inputCount -= used;
  if (inputCount) std::memmove(input, input + used, inputCount * sizeof(int16_t));
}

bool AudiobookTimeStretch::produce(void* context, ReadSource source) {
  if (!fill(context, source)) return false;
  // Cap the final output in source-frame units, including earlier speeds.
  // Every complete pitch cycle has exact source/output length accounting.
  const uint64_t sourceUnits = inputFrames * 100;
  const uint64_t remaining = sourceUnits > producedUnits ? sourceUnits - producedUnits : 0;
  const uint64_t target = eof ? (remaining + speed / 2) / speed : UINT64_MAX;
  if (!target) return false;
  int count;
  if (remainingCopy) {
    count = std::min(remainingCopy, MaxPeriod);
    std::memcpy(output, input, count * sizeof(int16_t));
    consume(count);
    remainingCopy -= count;
  } else {
    const int period = findPeriod();
    // Blend two adjacent pitch periods into one, preserving the waveform
    // period. Copy intervening unmodified samples for speeds below 2x.
    count = period;
    for (int i = 0; i < period; ++i) {
      output[i] = static_cast<int16_t>((int32_t(input[i]) * (period - i) +
                                       int32_t(input[i + period]) * i) / period);
    }
    consume(2 * period);
    remainingCopy = period * (200 - int(speed)) / (int(speed) - 100);
  }
  outputCount = static_cast<int>(std::min<uint64_t>(count, target));
  outputOffset = 0;
  producedUnits += uint64_t(outputCount) * speed;
  return outputCount != 0;
}

int AudiobookTimeStretch::read(uint8_t* dst, size_t bytes, void* context, ReadSource source) {
  if (!dst || !source || bytes > INT_MAX || bytes % 2 || failed) return -1;
  if (finished) return 0;
  size_t done = 0;
  while (done < bytes) {
    if (outputOffset == outputCount && remainingCopy == 0 && speed != requestedSpeed) {
      // All previous output and its copy interval are complete. Keep source
      // lookahead intact, even when switching back to the direct 1x path.
      if (speed == 100) previousPeriod = previousDiff = 0;
      speed = requestedSpeed;
    }
    if (speed == 100) {
      if (inputCount) {
        const size_t frames = std::min((bytes - done) / 2, size_t(inputCount));
        std::memcpy(dst + done, input, frames * 2);
        consume(static_cast<int>(frames));
        done += frames * 2;
        producedUnits += frames * 100;
        deliveredUnits += frames * 100;
        outputSpeed = 100;
        continue;
      }
      if (eof) { finished = true; break; }
      // No DSP or intermediate copies at steady-state 1x.
      const int n = source(context, dst + done, bytes - done);
      if (n < 0 || size_t(n) > bytes - done || n % 2) { failed = true; break; }
      if (!n) { eof = finished = true; break; }
      inputFrames += n / 2;
      producedUnits += uint64_t(n / 2) * 100;
      deliveredUnits += uint64_t(n / 2) * 100;
      outputSpeed = 100;
      done += n;
      break;  // A partial source read is valid; caller may fill its block.
    }
    if (outputOffset == outputCount && !produce(context, source)) {
      if (eof && !failed) finished = true;
      break;
    }
    const size_t frames = std::min((bytes - done) / 2, size_t(outputCount - outputOffset));
    deliveredUnits += uint64_t(frames) * speed;
    outputSpeed = speed;
    // Write explicit little-endian PCM, regardless of dst alignment.
    for (size_t i = 0; i < frames; ++i) {
      const auto sample = static_cast<uint16_t>(output[outputOffset++]);
      dst[done++] = static_cast<uint8_t>(sample);
      dst[done++] = static_cast<uint8_t>(sample >> 8);
    }
  }
  return done ? static_cast<int>(done) : failed ? -1 : 0;
}
