#include <ShadeOwed.h>
#include <gtest/gtest.h>

using audiocore::NO_UNIT;
using audiocore::ShadeUnits;
using audiocore::ShadeView;
using audiocore::unitKey;

namespace {

ShadeUnits units(const bool playing, const uint32_t playingGen, const uint32_t playingId, const uint32_t readerGen,
                 const uint64_t readerUnit) {
  return {playing, playingGen, playingId, readerGen, readerUnit};
}

}  // namespace

TEST(ShadeOwedTest, TheUnitReadNowIsTheTarget) {
  EXPECT_EQ(audiocore::shadeTarget(units(true, 3, 41, 3, unitKey(3, 40))), unitKey(3, 41));
}

TEST(ShadeOwedTest, BeforeTheSoundTheUnitTheSessionStartsAtIsTheTarget) {
  EXPECT_EQ(audiocore::shadeTarget(units(false, 0, 0, 0, unitKey(0, 7))), unitKey(0, 7));
}

TEST(ShadeOwedTest, NoUnitAnywhereIsNoTarget) {
  EXPECT_EQ(audiocore::shadeTarget(units(false, 0, 0, 0, NO_UNIT)), NO_UNIT);
}

// A skip raises the reader's generation; the output still names the unit read before it until the next one
// plays. A slow first sentence after a skip must not look like a stall.
TEST(ShadeOwedTest, RightAfterASkipTheUnitSkippedToIsTheTarget) {
  EXPECT_EQ(audiocore::shadeTarget(units(true, 3, 41, 4, unitKey(4, 50))), unitKey(4, 50));
  EXPECT_EQ(audiocore::shadeTarget(units(true, 0xFFFFFFFFu, 41, 0, unitKey(0, 50))), unitKey(0, 50));  // the wrap
  // Before the reader has moved to a unit of the new generation, nothing is owed.
  EXPECT_EQ(audiocore::shadeTarget(units(true, 3, 41, 4, NO_UNIT)), NO_UNIT);
}

// The output plays a generation the reader never asked for: still owed, so the watch pauses with a log line.
TEST(ShadeOwedTest, AGenerationTheReaderDoesNotKnowStaysTheTarget) {
  EXPECT_EQ(audiocore::shadeTarget(units(true, 5, 2, 4, unitKey(4, 50))), unitKey(5, 2));
  EXPECT_EQ(audiocore::shadeTarget(units(true, 0, 2, 0xFFFFFFFFu, unitKey(0xFFFFFFFFu, 50))), unitKey(0, 2));
}

TEST(ShadeOwedTest, OwedUntilShownOrSettled) {
  const uint64_t target = unitKey(3, 41);
  EXPECT_TRUE(audiocore::shadeOwed(target, unitKey(3, 40), NO_UNIT));
  EXPECT_FALSE(audiocore::shadeOwed(target, target, NO_UNIT));           // painted as the highlight
  EXPECT_FALSE(audiocore::shadeOwed(target, unitKey(3, 40), target));    // a silence, style Off, ...
  EXPECT_FALSE(audiocore::shadeOwed(NO_UNIT, unitKey(3, 40), NO_UNIT));  // nothing to shade
}

TEST(ShadeOwedTest, APageThatCanShowTheHighlightIsNotExempt) { EXPECT_FALSE(audiocore::shadeExempt(ShadeView{})); }

// Each case in which no highlight need follow, alone. The style Off is not one: it settles each unit, so the
// memory watch still sees a reader that cannot move on.
TEST(ShadeOwedTest, EachViewWithoutAHighlightIsExempt) {
  ShadeView covered;
  covered.covered = true;
  ShadeView browsing;
  browsing.following = false;
  ShadeView paused;
  paused.paused = true;
  ShadeView starting;
  starting.starting = true;
  for (const ShadeView& view : {covered, browsing, paused, starting}) {
    EXPECT_TRUE(audiocore::shadeExempt(view));
  }
}

// Sound after the first highlight: the cases that keep a start silent, and those that let it play.

TEST(ShadeOwedTest, TheSoundWaitsUntilTheReaderHasAUnit) {
  // The first pass after a start can run before the reader has moved to its first unit: nothing is owed yet.
  EXPECT_FALSE(audiocore::firstSoundFree(ShadeView{}, NO_UNIT, /*owed=*/false));
}

TEST(ShadeOwedTest, TheSoundWaitsForAnOwedHighlight) {
  EXPECT_FALSE(audiocore::firstSoundFree(ShadeView{}, unitKey(0, 7), /*owed=*/true));
}

TEST(ShadeOwedTest, AHighlightShownOrNotNeededLetsTheSoundStart) {
  EXPECT_TRUE(audiocore::firstSoundFree(ShadeView{}, unitKey(0, 7), /*owed=*/false));
}

TEST(ShadeOwedTest, APageThatCannotShowAHighlightLetsTheSoundStart) {
  ShadeView covered;
  covered.covered = true;
  ShadeView browsing;
  browsing.following = false;
  for (const ShadeView& view : {covered, browsing}) {
    EXPECT_TRUE(audiocore::firstSoundFree(view, NO_UNIT, false));
    EXPECT_TRUE(audiocore::firstSoundFree(view, unitKey(0, 7), true));
  }
}
