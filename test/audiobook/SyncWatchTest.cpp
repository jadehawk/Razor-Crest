#include <NarrationMemory.h>
#include <SyncWatch.h>
#include <gtest/gtest.h>

using audiocore::SyncHold;
using audiocore::SyncVerdict;
using audiocore::SyncWatch;

namespace {

constexpr uint32_t PASS_MS = 50;  // the reader's loop runs about this often

SyncHold gateHold(const size_t freeBytes, const size_t largestBytes) {
  return audiocore::readerGateHold(freeBytes, largestBytes);
}

// Feeds passes from `from` up to and including `to`; returns how many gave `verdict`.
int runFor(const SyncVerdict verdict, SyncWatch& watch, const uint32_t from, const uint32_t to, const SyncHold hold,
           const bool owed = true, const bool exempt = false) {
  int count = 0;
  for (uint32_t t = from; t - from <= to - from; t += PASS_MS) count += watch.feed(t, hold, owed, exempt) == verdict;
  return count;
}

int stalls(SyncWatch& watch, const uint32_t from, const uint32_t to, const SyncHold hold, const bool owed = true,
           const bool exempt = false) {
  return runFor(SyncVerdict::Stalled, watch, from, to, hold, owed, exempt);
}

}  // namespace

// A memory hold never gives a verdict: the reader moves the view less often, the speech goes on. The first run
// is long enough that the old five-second pause would have fired.
TEST(SyncWatchTest, ALongMemoryHoldWithAHighlightOwedNeverGivesAVerdict) {
  SyncWatch watch;
  int verdicts = 0;
  for (uint32_t t = 0; t <= 60000; t += PASS_MS)
    verdicts += watch.feed(t, SyncHold::LowFree, true, false) != SyncVerdict::None;
  for (uint32_t t = 60050; t <= 120000; t += PASS_MS) {
    verdicts += watch.feed(t, SyncHold::LowLargest, true, false) != SyncVerdict::None;
  }
  EXPECT_EQ(verdicts, 0);
  EXPECT_EQ(watch.stalls(), 0u);
}

TEST(SyncWatchTest, TheGateNamesTheFigureThatHolds) {
  EXPECT_EQ(gateHold(audiocore::READER_FREE_GATE, audiocore::READER_LARGEST_GATE + 1), SyncHold::LowFree);
  EXPECT_EQ(gateHold(audiocore::READER_FREE_GATE + 1, audiocore::READER_LARGEST_GATE), SyncHold::LowLargest);
  EXPECT_EQ(gateHold(audiocore::READER_FREE_GATE + 1, audiocore::READER_LARGEST_GATE + 1), SyncHold::None);
}

TEST(SyncWatchTest, TheSummaryCountsRunsAndTheLongest) {
  SyncWatch watch;
  stalls(watch, 0, 1000, SyncHold::None, false);
  stalls(watch, 1050, 2000, SyncHold::LowFree);  // run of 950 ms, then None
  stalls(watch, 2050, 3000, SyncHold::None, false);
  stalls(watch, 3050, 6050, SyncHold::LowFree);  // run of 3,000 ms
  stalls(watch, 6100, 6500, SyncHold::RenderBusy);
  stalls(watch, 6550, 7000, SyncHold::None, false);
  watch.finish();
  EXPECT_EQ(watch.stats(SyncHold::LowFree).runs, 2u);
  EXPECT_EQ(watch.stats(SyncHold::LowFree).longestMs, 3050u);  // from its first pass to the next run's first
  EXPECT_EQ(watch.stats(SyncHold::RenderBusy).runs, 1u);
  EXPECT_EQ(watch.longestOwedMs(), 3500u);  // 3,050 ms to 6,550 ms
  EXPECT_TRUE(watch.hasData());
  watch.clear();
  EXPECT_FALSE(watch.hasData());
}

// Stalled: the tick runs, nothing holds it, and the highlight still does not reach the unit read.

TEST(SyncWatchTest, FiveSecondsOwedWithTheTickRunningStallsOnce) {
  SyncWatch watch;
  EXPECT_EQ(stalls(watch, 0, 4950, SyncHold::None), 0);
  EXPECT_EQ(watch.feed(5000, SyncHold::None, true, false), SyncVerdict::Stalled);
  EXPECT_EQ(stalls(watch, 5050, 30000, SyncHold::None), 0);  // once per owed run
  EXPECT_EQ(watch.stalls(), 1u);
}

TEST(SyncWatchTest, AHighlightShownInTimeNeverStalls) {
  // Each unit is owed for 4.5 s at most, then shown: the count starts again with each one.
  SyncWatch watch;
  int count = 0;
  for (uint32_t unit = 0; unit < 20; ++unit) {
    const uint32_t start = unit * 5000;
    count += stalls(watch, start, start + 4500, SyncHold::None);
    count += stalls(watch, start + 4550, start + 4950, SyncHold::None, /*owed=*/false);
  }
  EXPECT_EQ(count, 0);
}

TEST(SyncWatchTest, RenderAndInputHoldsDoNotCountTowardAStall) {
  SyncWatch watch;
  EXPECT_EQ(stalls(watch, 0, 2000, SyncHold::None), 0);           // 2.0 s counted
  EXPECT_EQ(stalls(watch, 2050, 6000, SyncHold::RenderBusy), 0);  // a long paint: not counted
  EXPECT_EQ(stalls(watch, 6050, 8000, SyncHold::InputHeld), 0);   // a held button: not counted
  EXPECT_EQ(stalls(watch, 8050, 11000, SyncHold::None), 0);       // 2.95 s more: 4.95 s
  EXPECT_EQ(watch.feed(11050, SyncHold::None, true, false), SyncVerdict::Stalled);
}

TEST(SyncWatchTest, AMemoryHoldDoesNotCountTowardAStallEither) {
  SyncWatch watch;
  EXPECT_EQ(stalls(watch, 0, 2000, SyncHold::None), 0);        // 2.0 s counted
  EXPECT_EQ(stalls(watch, 2050, 9000, SyncHold::LowFree), 0);  // a long memory hold: not counted
  EXPECT_EQ(stalls(watch, 9050, 12000, SyncHold::None), 0);    // 2.95 s more: 4.95 s
  EXPECT_EQ(watch.feed(12050, SyncHold::None, true, false), SyncVerdict::Stalled);
}

TEST(SyncWatchTest, NothingOwedOrExemptNeverStalls) {
  SyncWatch notOwed;
  EXPECT_EQ(stalls(notOwed, 0, 60000, SyncHold::None, /*owed=*/false), 0);
  SyncWatch exempt;
  EXPECT_EQ(stalls(exempt, 0, 60000, SyncHold::None, /*owed=*/true, /*exempt=*/true), 0);
}

TEST(SyncWatchTest, AGapStartsTheStallCountAgain) {
  SyncWatch watch;
  EXPECT_EQ(stalls(watch, 0, 4000, SyncHold::None), 0);
  // A message over the page for 2 s: no passes.
  EXPECT_EQ(stalls(watch, 6000, 10950, SyncHold::None), 0);
  EXPECT_EQ(watch.feed(11000, SyncHold::None, true, false), SyncVerdict::Stalled);
}

TEST(SyncWatchTest, AnExemptPauseLetsTheNextRunStallAgain) {
  SyncWatch watch;
  EXPECT_EQ(stalls(watch, 0, 5000, SyncHold::None), 1);
  // The pause makes the session exempt; after Play the highlight is owed again.
  EXPECT_EQ(stalls(watch, 5050, 8000, SyncHold::None, true, /*exempt=*/true), 0);
  EXPECT_EQ(stalls(watch, 8050, 13050, SyncHold::None), 1);
  EXPECT_EQ(watch.stalls(), 2u);
}
