#include <NarrationMemory.h>
#include <gtest/gtest.h>

using audiocore::HeapFigures;
using audiocore::MemoryShort;
using audiocore::NARRATION_FLOORS_EINK4;
using audiocore::NARRATION_FLOORS_PLUS;
using audiocore::shortfall;

namespace {

// E-Ink 4 Plus, checkpoint 1a (2026-12-06), radio down: before the narration buffers, after the channel hold.
constexpr HeapFigures LOGGED_START{64248, 29684, 37900, 29684};
// The same session once it played. The log has no DMA largest block here.
constexpr HeapFigures LOGGED_PLAYING{35792, 22516, 12264, 0};
// That session's 4 KB MP4 table window was in DMA RAM; it is now in PSRAM.
constexpr size_t MP4_WINDOW_NOW_IN_PSRAM = 4096;

size_t minus(const size_t value, const size_t cost) { return value > cost ? value - cost : 0; }

// The figures once a session that started at `start` plays, at the Plus's measured cost.
HeapFigures afterSession(const HeapFigures& start) {
  return {minus(start.internalFree, audiocore::PLUS_NARRATION_INTERNAL_COST),
          minus(start.internalLargest, audiocore::PLUS_NARRATION_LARGEST_DROP),
          minus(start.dmaFree, audiocore::PLUS_NARRATION_DMA_COST), start.dmaLargest};
}

// The reader holds read aloud at or below either gate.
bool aboveReaderGates(const HeapFigures& playing) {
  return playing.internalFree > audiocore::READER_FREE_GATE && playing.internalLargest > audiocore::READER_LARGEST_GATE;
}

}  // namespace

TEST(NarrationMemoryTest, MeasuredCostsMatchTheLog) {
  const HeapFigures playing = afterSession(LOGGED_START);
  EXPECT_EQ(playing.internalFree, LOGGED_PLAYING.internalFree);
  EXPECT_EQ(playing.internalLargest, LOGGED_PLAYING.internalLargest);
  EXPECT_EQ(playing.dmaFree, LOGGED_PLAYING.dmaFree + MP4_WINDOW_NOW_IN_PSRAM);
}

TEST(NarrationMemoryTest, TheLoggedStartStillStartsOnThePlus) {
  EXPECT_EQ(shortfall(LOGGED_START, NARRATION_FLOORS_PLUS).which, MemoryShort::None);
}

TEST(NarrationMemoryTest, AStartAtThePlusFloorsPlaysAboveTheReaderGatesAtTheMeasuredCost) {
  const HeapFigures lowest = NARRATION_FLOORS_PLUS;  // the least a start may have
  ASSERT_EQ(shortfall(lowest, NARRATION_FLOORS_PLUS).which, MemoryShort::None);
  EXPECT_TRUE(aboveReaderGates(afterSession(lowest)));
}

// The device finding: a start at 48 KB plays under the reader's gate at the Plus's cost.
TEST(NarrationMemoryTest, AStartAt48KbWouldPlayUnderTheGate) {
  EXPECT_FALSE(aboveReaderGates(afterSession(NARRATION_FLOORS_EINK4)));
}

TEST(NarrationMemoryTest, A50KbStartIsRefusedOnThePlusWithItsFigures) {
  HeapFigures start = LOGGED_START;
  start.internalFree = 50 * 1024;
  const audiocore::Shortfall s = shortfall(start, NARRATION_FLOORS_PLUS);
  EXPECT_EQ(s.which, MemoryShort::InternalFree);
  EXPECT_FALSE(s.largestBlock());
  EXPECT_EQ(s.haveKb, 50u);
  EXPECT_EQ(s.needKb, 56u);
}

TEST(NarrationMemoryTest, KilobytesNeverReadAsEnough) {
  // 1 byte short: what is there rounds down, what is needed rounds up.
  HeapFigures start = LOGGED_START;
  start.internalFree = 56 * 1024 - 1;
  const audiocore::Shortfall s = shortfall(start, NARRATION_FLOORS_PLUS);
  EXPECT_EQ(s.haveKb, 55u);
  EXPECT_EQ(s.needKb, 56u);
  HeapFigures odd{57344, 24576, 32768, 8192};
  const audiocore::MemoryFloors oddNeed{57345, 0, 0, 0};
  EXPECT_EQ(shortfall(odd, oddNeed).needKb, 57u);  // 56 KB and 1 byte
}

TEST(NarrationMemoryTest, ShortfallsAreNamedInternalFirst) {
  HeapFigures start = LOGGED_START;
  start.internalLargest = 20 * 1024;
  start.dmaFree = 20 * 1024;
  audiocore::Shortfall s = shortfall(start, NARRATION_FLOORS_PLUS);
  EXPECT_EQ(s.which, MemoryShort::InternalLargest);
  EXPECT_TRUE(s.largestBlock());
  EXPECT_EQ(s.haveKb, 20u);
  EXPECT_EQ(s.needKb, 24u);

  start.internalLargest = LOGGED_START.internalLargest;
  s = shortfall(start, NARRATION_FLOORS_PLUS);
  EXPECT_EQ(s.which, MemoryShort::DmaFree);
  EXPECT_FALSE(s.largestBlock());

  start.dmaFree = LOGGED_START.dmaFree;
  start.dmaLargest = 4 * 1024;
  s = shortfall(start, NARRATION_FLOORS_PLUS);
  EXPECT_EQ(s.which, MemoryShort::DmaLargest);
  EXPECT_TRUE(s.largestBlock());
}

TEST(NarrationMemoryTest, TheEInk4KeepsTheVoiceFloors) {
  EXPECT_EQ(NARRATION_FLOORS_EINK4.internalFree, 48u * 1024);
  EXPECT_EQ(NARRATION_FLOORS_EINK4.internalLargest, 16u * 1024);
  EXPECT_EQ(NARRATION_FLOORS_EINK4.dmaFree, 24u * 1024);
  EXPECT_EQ(NARRATION_FLOORS_EINK4.dmaLargest, 8u * 1024);
}
