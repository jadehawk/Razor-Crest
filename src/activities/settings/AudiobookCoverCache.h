#pragma once
#include <cstddef>
#include <cstdint>

namespace audiobookcache {
constexpr unsigned MaxSide = 400;
inline bool validDimensions(unsigned w, unsigned h) {
  return w && h && w <= MaxSide && h <= MaxSide;
}
inline size_t grayStride(unsigned w) { return (w + 1) / 2; }
inline size_t monoStride(unsigned w) { return (w + 7) / 8; }
inline uint8_t ink(uint8_t luminance) { return (255 - luminance + 8) / 17; }
inline void pack(uint8_t* row, unsigned x, uint8_t value) {
  row[x / 2] |= static_cast<uint8_t>(value << ((x & 1) ? 0 : 4));
}
inline uint8_t unpack(const uint8_t* row, unsigned x) {
  return (row[x / 2] >> ((x & 1) ? 0 : 4)) & 15;
}
inline uint32_t checksum(const uint8_t* data, size_t n) {
  uint32_t hash = 2166136261u;
  for (size_t i = 0; i < n; ++i) { hash ^= data[i]; hash *= 16777619u; }
  return hash;
}
inline void toMono(const uint8_t* gray, uint8_t* mono, unsigned w, unsigned h) {
  for (unsigned y = 0; y < h; ++y) {
    auto* row = mono + y * monoStride(w);
    for (size_t i = 0; i < monoStride(w); ++i) row[i] = 0;
    for (unsigned x = 0; x < w; ++x)
      if (unpack(gray + y * grayStride(w), x) >= 8) row[x / 8] |= 0x80 >> (x & 7);
  }
}
}
