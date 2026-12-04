#pragma once

#include <cstddef>
#include <cstdint>

namespace dessenlaunch {
// Arduino defines word(...) as a macro. Use an unambiguous little-endian
// decoder shared by the preflight check and its host regression tests.
inline uint32_t readHeaderLe32(const uint8_t* header, size_t offset) {
  return static_cast<uint32_t>(header[offset]) | (static_cast<uint32_t>(header[offset + 1]) << 8) |
         (static_cast<uint32_t>(header[offset + 2]) << 16) | (static_cast<uint32_t>(header[offset + 3]) << 24);
}

inline bool validHeader(const uint8_t* header, size_t size, uint32_t magic, uint32_t abi) {
  if (size < 16) return false;
  const uint32_t memory = readHeaderLe32(header, 4);
  const uint32_t entry = readHeaderLe32(header, 8);
  return readHeaderLe32(header, 0) == magic && readHeaderLe32(header, 12) == abi && entry < size && !(entry & 3u) &&
         !(memory & 15u);
}

// A fresh launch may request one memory-recovery boot. A resumed VM must
// never be restarted as a fresh app, and the retry boot cannot retry itself.
class Recovery {
 public:
  explicit Recovery(bool alreadyRetried = false) : attempted_(alreadyRetried) {}
  bool tryRestart(bool allocationFailed, bool continuation) {
    if (!allocationFailed || continuation || attempted_) return false;
    attempted_ = true;
    return true;
  }
  bool attempted() const { return attempted_; }

 private:
  bool attempted_;
};
}  // namespace dessenlaunch
