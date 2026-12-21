#pragma once

#include <cstdint>

namespace audiocore {

// Absolute sample counters wrap naturally; the queue is much smaller than 2^31 samples.
// Short units get at most half their duration, so their highlights aren't skipped.
constexpr bool highlightLeadReady(uint32_t start, uint32_t next, uint32_t consumed) {
  constexpr uint32_t MAX_LEAD = 12800;  // 800 ms at 16 kHz
  const uint32_t duration = next - start;
  if (duration == 0 || duration >= 0x80000000u) return false;
  const uint32_t lead = duration / 2 < MAX_LEAD ? duration / 2 : MAX_LEAD;
  return next - consumed <= lead;
}

}  // namespace audiocore
