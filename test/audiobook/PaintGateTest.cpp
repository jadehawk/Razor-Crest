#include <PaintGate.h>
#include <SyncWatch.h>
#include <gtest/gtest.h>

using audiocore::PaintGate;
using audiocore::PaintVerdict;
using audiocore::READER_FREE_FLOOR;
using audiocore::READER_FREE_GATE;
using audiocore::READER_LARGEST_FLOOR;
using audiocore::READER_LARGEST_GATE;
using audiocore::SyncHold;

namespace {

constexpr uint32_t RETRY = PaintGate::HOLD_RETRY_MS;

// Between the floor and the gate on both figures.
constexpr size_t LOW_FREE = READER_FREE_GATE - 1024;
constexpr size_t LOW_LARGEST = READER_LARGEST_GATE - 1024;
// Above the gate on both figures.
constexpr size_t OK_FREE = READER_FREE_GATE + 1;
constexpr size_t OK_LARGEST = READER_LARGEST_GATE + 1;

PaintVerdict underGate(PaintGate& gate, const uint32_t nowMs) { return gate.decide(nowMs, LOW_FREE, LOW_LARGEST); }

}  // namespace

TEST(PaintGateTest, AboveTheGatePaintsAndIsNotHeld) {
  PaintGate gate;
  EXPECT_EQ(gate.decide(0, OK_FREE, OK_LARGEST), PaintVerdict::Paint);
  EXPECT_FALSE(gate.held());
}

TEST(PaintGateTest, ExactlyAtTheFreeGateHolds) {
  PaintGate gate;
  EXPECT_EQ(gate.decide(0, READER_FREE_GATE, OK_LARGEST), PaintVerdict::Hold);
  EXPECT_TRUE(gate.held());
}

TEST(PaintGateTest, ExactlyAtTheLargestGateHolds) {
  PaintGate gate;
  EXPECT_EQ(gate.decide(0, OK_FREE, READER_LARGEST_GATE), PaintVerdict::Hold);
  EXPECT_TRUE(gate.held());
}

TEST(PaintGateTest, UnderTheGateHoldsUntilTheRetryTimeThenCatchesUp) {
  PaintGate gate;
  EXPECT_EQ(underGate(gate, 10000), PaintVerdict::Hold);
  EXPECT_EQ(underGate(gate, 10000 + RETRY - 1), PaintVerdict::Hold);
  EXPECT_EQ(underGate(gate, 10000 + RETRY), PaintVerdict::CatchUp);
}

TEST(PaintGateTest, CatchUpRepeatsUntilTheReaderReportsItAndThenWaitsAgain) {
  PaintGate gate;
  underGate(gate, 0);
  EXPECT_EQ(underGate(gate, RETRY), PaintVerdict::CatchUp);
  EXPECT_EQ(underGate(gate, RETRY + 500), PaintVerdict::CatchUp);  // not reported yet
  gate.caughtUp(RETRY + 1000);
  EXPECT_EQ(underGate(gate, RETRY + 1000 + RETRY - 1), PaintVerdict::Hold);
  EXPECT_EQ(underGate(gate, RETRY + 1000 + RETRY), PaintVerdict::CatchUp);
}

TEST(PaintGateTest, CatchUpsCountsTheReports) {
  PaintGate gate;
  EXPECT_EQ(gate.catchUps(), 0u);
  gate.caughtUp(RETRY);
  gate.caughtUp(2 * RETRY);
  EXPECT_EQ(gate.catchUps(), 2u);
}

TEST(PaintGateTest, UnderTheFreeFloorHoldsEvenAfterTheRetryTime) {
  PaintGate gate;
  EXPECT_EQ(gate.decide(0, READER_FREE_FLOOR - 1, OK_LARGEST), PaintVerdict::Hold);
  EXPECT_EQ(gate.decide(10 * RETRY, READER_FREE_FLOOR - 1, OK_LARGEST), PaintVerdict::Hold);
}

TEST(PaintGateTest, UnderTheLargestFloorHoldsEvenAfterTheRetryTime) {
  PaintGate gate;
  EXPECT_EQ(gate.decide(0, OK_FREE, READER_LARGEST_FLOOR - 1), PaintVerdict::Hold);
  EXPECT_EQ(gate.decide(10 * RETRY, OK_FREE, READER_LARGEST_FLOOR - 1), PaintVerdict::Hold);
}

TEST(PaintGateTest, ExactlyAtTheFloorsMayCatchUp) {
  PaintGate gate;
  EXPECT_EQ(gate.decide(0, READER_FREE_FLOOR, READER_LARGEST_FLOOR), PaintVerdict::Hold);
  EXPECT_EQ(gate.decide(RETRY, READER_FREE_FLOOR, READER_LARGEST_FLOOR), PaintVerdict::CatchUp);
}

TEST(PaintGateTest, ComingBackAboveTheFloorAfterTheWindowCatchesUpAtOnce) {
  PaintGate gate;
  EXPECT_EQ(gate.decide(0, READER_FREE_FLOOR - 1, OK_LARGEST), PaintVerdict::Hold);
  EXPECT_EQ(gate.decide(2 * RETRY, READER_FREE_FLOOR - 1, OK_LARGEST), PaintVerdict::Hold);
  EXPECT_EQ(underGate(gate, 2 * RETRY + 50), PaintVerdict::CatchUp);
}

TEST(PaintGateTest, GoingBackAboveTheGateEndsTheHoldAndANewHoldStartsAFreshWindow) {
  PaintGate gate;
  underGate(gate, 0);
  EXPECT_EQ(gate.decide(RETRY - 1, OK_FREE, OK_LARGEST), PaintVerdict::Paint);
  EXPECT_FALSE(gate.held());
  EXPECT_EQ(underGate(gate, RETRY), PaintVerdict::Hold);  // the old window would have ended here
  EXPECT_TRUE(gate.held());
  EXPECT_EQ(underGate(gate, 2 * RETRY - 1), PaintVerdict::Hold);
  EXPECT_EQ(underGate(gate, 2 * RETRY), PaintVerdict::CatchUp);
}

TEST(PaintGateTest, TheWindowSurvivesTheMillisWrap) {
  PaintGate gate;
  const uint32_t start = 0xFFFFF000u;  // 4,096 ms before the wrap
  EXPECT_EQ(underGate(gate, start), PaintVerdict::Hold);
  EXPECT_EQ(underGate(gate, start + RETRY - 1), PaintVerdict::Hold);
  EXPECT_EQ(underGate(gate, start + RETRY), PaintVerdict::CatchUp);  // past the wrap
  gate.caughtUp(start + RETRY);
  EXPECT_EQ(underGate(gate, start + 2 * RETRY - 1), PaintVerdict::Hold);
  EXPECT_EQ(underGate(gate, start + 2 * RETRY), PaintVerdict::CatchUp);
}

TEST(PaintGateTest, TheHoldStartSurvivesACatchUpAndANewHoldSetsIt) {
  PaintGate gate;
  underGate(gate, 7000);
  EXPECT_EQ(gate.heldSinceMs(), 7000u);
  gate.caughtUp(7000 + RETRY);
  EXPECT_EQ(gate.heldSinceMs(), 7000u);  // only the retry clock restarts
  gate.decide(20000, OK_FREE, OK_LARGEST);
  underGate(gate, 30000);
  EXPECT_EQ(gate.heldSinceMs(), 30000u);
}

TEST(PaintGateTest, HoldCatchUpsRestartWithANewHoldWhileCatchUpsKeepCounting) {
  PaintGate gate;
  underGate(gate, 0);
  gate.caughtUp(RETRY);
  gate.caughtUp(2 * RETRY);
  EXPECT_EQ(gate.holdCatchUps(), 2u);
  gate.decide(3 * RETRY, OK_FREE, OK_LARGEST);
  EXPECT_EQ(gate.holdCatchUps(), 2u);  // the last hold's count stays until a new hold begins
  underGate(gate, 4 * RETRY);
  EXPECT_EQ(gate.holdCatchUps(), 0u);
  gate.caughtUp(5 * RETRY);
  EXPECT_EQ(gate.holdCatchUps(), 1u);
  EXPECT_EQ(gate.catchUps(), 3u);
}

TEST(PaintGateTest, AHoldBeforeTheRetryTimeOwesTheView) {
  PaintGate gate;
  EXPECT_FALSE(gate.viewOwed());
  EXPECT_EQ(underGate(gate, 0), PaintVerdict::Hold);
  EXPECT_TRUE(gate.viewOwed());
}

TEST(PaintGateTest, AHoldUnderTheFloorOwesTheView) {
  PaintGate gate;
  gate.decide(0, READER_FREE_FLOOR - 1, OK_LARGEST);
  gate.viewSettled();
  EXPECT_EQ(gate.decide(10 * RETRY, OK_FREE, READER_LARGEST_FLOOR - 1), PaintVerdict::Hold);
  EXPECT_TRUE(gate.viewOwed());
}

TEST(PaintGateTest, PassesThatOnlyPaintOweNothing) {
  PaintGate gate;
  for (uint32_t t = 0; t < 10 * RETRY; t += RETRY) EXPECT_EQ(gate.decide(t, OK_FREE, OK_LARGEST), PaintVerdict::Paint);
  EXPECT_FALSE(gate.viewOwed());
}

TEST(PaintGateTest, TheOwedViewIsKeptThroughPaintAndCatchUpAndClearedOnlyBySettling) {
  PaintGate gate;
  underGate(gate, 0);
  EXPECT_EQ(underGate(gate, RETRY), PaintVerdict::CatchUp);
  EXPECT_TRUE(gate.viewOwed());
  EXPECT_EQ(gate.decide(RETRY + 50, OK_FREE, OK_LARGEST), PaintVerdict::Paint);
  EXPECT_TRUE(gate.viewOwed());
  gate.viewSettled();
  EXPECT_FALSE(gate.viewOwed());
  EXPECT_EQ(gate.decide(RETRY + 100, OK_FREE, OK_LARGEST), PaintVerdict::Paint);
  EXPECT_FALSE(gate.viewOwed());
}

TEST(PaintGateTest, ClearForgetsEverything) {
  PaintGate gate;
  underGate(gate, 5000);
  gate.caughtUp(5000 + RETRY);
  gate.clear();
  EXPECT_FALSE(gate.held());
  EXPECT_FALSE(gate.viewOwed());
  EXPECT_EQ(gate.heldSinceMs(), 0u);
  EXPECT_EQ(gate.holdCatchUps(), 0u);
  EXPECT_EQ(gate.catchUps(), 0u);
  EXPECT_EQ(underGate(gate, 10 * RETRY), PaintVerdict::Hold);  // a fresh window, not the old one
}

TEST(PaintGateTest, TheGateAndFloorBoundaries) {
  EXPECT_TRUE(audiocore::underReaderGate(READER_FREE_GATE, OK_LARGEST));
  EXPECT_FALSE(audiocore::underReaderGate(READER_FREE_GATE + 1, OK_LARGEST));
  EXPECT_TRUE(audiocore::underReaderGate(OK_FREE, READER_LARGEST_GATE));
  EXPECT_FALSE(audiocore::underReaderGate(OK_FREE, READER_LARGEST_GATE + 1));
  EXPECT_FALSE(audiocore::underReaderFloor(READER_FREE_FLOOR, READER_LARGEST_FLOOR));
  EXPECT_TRUE(audiocore::underReaderFloor(READER_FREE_FLOOR - 1, READER_LARGEST_FLOOR));
  EXPECT_TRUE(audiocore::underReaderFloor(READER_FREE_FLOOR, READER_LARGEST_FLOOR - 1));
}

TEST(PaintGateTest, TheSyncWatchGateHoldsExactlyWhenUnderTheGate) {
  const size_t points[][2] = {{OK_FREE, OK_LARGEST},          {READER_FREE_GATE, OK_LARGEST},
                              {OK_FREE, READER_LARGEST_GATE}, {READER_FREE_GATE, READER_LARGEST_GATE},
                              {LOW_FREE, LOW_LARGEST},        {0, 0}};
  for (const auto& p : points) {
    EXPECT_EQ(audiocore::readerGateHold(p[0], p[1]) != SyncHold::None, audiocore::underReaderGate(p[0], p[1]))
        << p[0] << " " << p[1];
  }
  EXPECT_EQ(audiocore::readerGateHold(OK_FREE, READER_LARGEST_GATE), SyncHold::LowLargest);
  EXPECT_EQ(audiocore::readerGateHold(READER_FREE_GATE, OK_LARGEST), SyncHold::LowFree);
}
