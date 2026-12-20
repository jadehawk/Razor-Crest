#pragma once
// The memory a Read Along session needs before it starts. Pure: the host tests replay the device figures; the
// firmware reads the heaps and picks the board's floors.
#include <cstddef>
#include <cstdint>

namespace audiocore {

// At or below either, the reader moves the read-aloud view (highlight, page turns) only every few seconds; the
// speech goes on. EpubReaderActivity asserts that its RENDER_MIN_FREE_HEAP and BACKGROUND_BUILD_MIN_MAX_ALLOC
// equal these.
inline constexpr size_t READER_FREE_GATE = 24 * 1024;
inline constexpr size_t READER_LARGEST_GATE = 16 * 1024;

// Under either, the reader does not move the read-aloud view at all, and a chapter build during a session waits.
// A render needs little internal RAM: its large buffers are in PSRAM, and small requests spill there. The floor
// keeps internal RAM for its other users (audio, the card, the tasks). The 4 Plus log of 2026-12-08 shows renders
// and build steps going through at 19.3 KB free and a 10.2 KB largest block.
inline constexpr size_t READER_FREE_FLOOR = 12 * 1024;
inline constexpr size_t READER_LARGEST_FLOOR = 8 * 1024;
static_assert(READER_FREE_FLOOR < READER_FREE_GATE && READER_LARGEST_FLOOR < READER_LARGEST_GATE,
              "the floor is under the gate");

constexpr bool underReaderGate(const size_t internalFree, const size_t internalLargest) {
  return internalFree <= READER_FREE_GATE || internalLargest <= READER_LARGEST_GATE;
}
constexpr bool underReaderFloor(const size_t internalFree, const size_t internalLargest) {
  return internalFree < READER_FREE_FLOOR || internalLargest < READER_LARGEST_FLOOR;
}

struct HeapFigures {
  size_t internalFree = 0;
  size_t internalLargest = 0;
  size_t dmaFree = 0;
  size_t dmaLargest = 0;
};

using MemoryFloors = HeapFigures;

enum class MemoryShort : uint8_t { None, InternalFree, InternalLargest, DmaFree, DmaLargest };

// The first figure under its floor, internal before DMA, in KB for the message: what is there rounded down,
// what is needed rounded up, so the two never read as equal.
struct Shortfall {
  MemoryShort which = MemoryShort::None;
  uint16_t haveKb = 0;
  uint16_t needKb = 0;
  // A largest block, not a total, is short.
  bool largestBlock() const { return which == MemoryShort::InternalLargest || which == MemoryShort::DmaLargest; }
};

constexpr Shortfall shortfall(const HeapFigures& have, const MemoryFloors& need) {
  MemoryShort which = MemoryShort::None;
  size_t haveBytes = 0;
  size_t needBytes = 0;
  if (have.internalFree < need.internalFree) {
    which = MemoryShort::InternalFree;
    haveBytes = have.internalFree;
    needBytes = need.internalFree;
  } else if (have.internalLargest < need.internalLargest) {
    which = MemoryShort::InternalLargest;
    haveBytes = have.internalLargest;
    needBytes = need.internalLargest;
  } else if (have.dmaFree < need.dmaFree) {
    which = MemoryShort::DmaFree;
    haveBytes = have.dmaFree;
    needBytes = need.dmaFree;
  } else if (have.dmaLargest < need.dmaLargest) {
    which = MemoryShort::DmaLargest;
    haveBytes = have.dmaLargest;
    needBytes = need.dmaLargest;
  } else {
    return {};
  }
  return {which, static_cast<uint16_t>(haveBytes / 1024), static_cast<uint16_t>((needBytes + 1023) / 1024)};
}

// What one Read Along session took on the E-Ink 4 Plus once it played (AAC, 1.5x, radio down; device log
// 2026-12-06). Before its buffers: internal free 64,248 B, largest 29,684 B, DMA free 37,900 B. Playing:
// 35,792 B, 22,516 B and 12,264 B. Its buffers took 7.7 KB; the rest went while it started up. The speed
// pipeline's buffers are each under the 4 KB malloc limit, so they take internal RAM. The internal costs still
// include the 4 KB MP4 table window, which is now in PSRAM, so they are about 4 KB high.
inline constexpr size_t PLUS_NARRATION_INTERNAL_COST = 28456;
inline constexpr size_t PLUS_NARRATION_LARGEST_DROP = 7168;
// DMA: the logged 25,636 B minus the MP4 window. A start on 2026-12-09 (AAC, 1.25x) had 35,888 B of DMA free at
// the narration check and 17,612 B once the stream started: 18,276 B less.
inline constexpr size_t PLUS_NARRATION_DMA_COST = 25636 - 4096;

// A session that starts at these figures plays above the reader's gates at the measured cost. Brief dips
// during a page refresh go lower. The largest-block drop comes from one start: a more fragmented heap can
// lose more of its largest block.
inline constexpr MemoryFloors NARRATION_FLOORS_PLUS{56 * 1024, 24 * 1024, 28 * 1024, 8 * 1024};
static_assert(NARRATION_FLOORS_PLUS.internalFree >= READER_FREE_GATE + PLUS_NARRATION_INTERNAL_COST + 4 * 1024,
              "the Plus floor keeps 4 KB above the reader's gate once the session plays");
static_assert(NARRATION_FLOORS_PLUS.internalLargest > READER_LARGEST_GATE + PLUS_NARRATION_LARGEST_DROP,
              "the Plus largest-block floor stays above the reader's gate once the session plays");
static_assert(NARRATION_FLOORS_PLUS.dmaFree >= PLUS_NARRATION_DMA_COST + 6 * 1024,
              "the Plus DMA floor leaves 6 KB once the session plays");

// Not measured on the E-Ink 4: the same floors as the voice.
inline constexpr MemoryFloors NARRATION_FLOORS_EINK4{48 * 1024, 16 * 1024, 24 * 1024, 8 * 1024};

}  // namespace audiocore
