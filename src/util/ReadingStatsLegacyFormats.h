#pragma once

#include <cstddef>
#include <cstdint>

namespace readingstats::legacy {

// CrossInk BookReadingStats and GlobalReadingStats use little-endian packed
// byte streams, not native C++ struct layouts. Never reinterpret_cast them.
struct Counters {
  uint32_t sessions = 0;
  uint64_t totalSeconds = 0;
  uint32_t turns = 0;
};

inline uint16_t le16(const uint8_t* p) { return uint16_t(p[0]) | (uint16_t(p[1]) << 8); }
inline uint32_t le32(const uint8_t* p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

// CrossInk 2.0 only: device-qualified global v4 and book v7 slots.
// The trailer contains a sequence and CRC-32 (IEEE) over payload+sequence.
inline uint32_t crossInkCrc(const uint8_t* data, size_t size) {
  uint32_t crc = UINT32_MAX;
  for (size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    for (unsigned bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}
inline bool crossInkSlot(const uint8_t* data, size_t size, size_t payload, uint8_t version) {
  return data && size == payload + 8 && data[0] == version &&
         le32(data + payload + 4) == crossInkCrc(data, payload + 4);
}
inline bool crossInkGlobal(const uint8_t* data, size_t size, Counters& out) {
  if (!crossInkSlot(data, size, 175, 4)) return false;
  out = {le32(data + 1), le32(data + 5), le32(data + 9)};
  return true;
}
inline bool crossInkBook(const uint8_t* data, size_t size, Counters& out) {
  if (!crossInkSlot(data, size, 91, 7) || le16(data + 73) >= 1000) return false;
  out = {le16(data + 1), le32(data + 3), le32(data + 7)};
  return true;
}
inline bool newerSequence(uint32_t candidate, uint32_t current) {
  const uint32_t delta = candidate - current;
  return delta && delta < 0x80000000u;
}

// vCodex TimeUtils::daysFromCivil() is zero-based at 1970-01-01.
// Razor-Crest Snapshot day ordinals are one-based. The import must
// not shift historical dates into an adjacent day.
inline bool vCodexDay(uint32_t legacyDay, uint32_t& out) {
  if (legacyDay == UINT32_MAX) return false;
  out = legacyDay + 1;
  return true;
}
}  // namespace readingstats::legacy
