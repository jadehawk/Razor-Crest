#include <SkipNotice.h>
#include <gtest/gtest.h>

using audiocore::SkipNotice;

namespace {
constexpr uint8_t VOICE_M = 1;
constexpr uint8_t SPEED_15 = 3;  // 1.5x
constexpr uint8_t SPEED_10 = 1;  // 1x
}  // namespace

TEST(SkipNoticeTest, ThreeSkipsInAMinuteShowTheNoteOnce) {
  SkipNotice notice;
  notice.skip(0, VOICE_M, SPEED_15);
  notice.skip(20000, VOICE_M, SPEED_15);
  EXPECT_FALSE(notice.take(VOICE_M, SPEED_15));
  notice.skip(60000, VOICE_M, SPEED_15);
  EXPECT_TRUE(notice.take(VOICE_M, SPEED_15));
  EXPECT_FALSE(notice.take(VOICE_M, SPEED_15));
}

TEST(SkipNoticeTest, SkipsSpreadOverMoreThanAMinuteDoNot) {
  SkipNotice notice;
  notice.skip(0, VOICE_M, SPEED_15);
  notice.skip(30000, VOICE_M, SPEED_15);
  notice.skip(61000, VOICE_M, SPEED_15);
  EXPECT_FALSE(notice.armed());
  // The last three are within a minute again.
  notice.skip(70000, VOICE_M, SPEED_15);
  EXPECT_TRUE(notice.take(VOICE_M, SPEED_15));
}

TEST(SkipNoticeTest, TheSameVoiceAndSpeedShowNoSecondNote) {
  SkipNotice notice;
  for (uint32_t t = 0; t < 3000; t += 1000) notice.skip(t, VOICE_M, SPEED_15);
  ASSERT_TRUE(notice.take(VOICE_M, SPEED_15));
  notice.endSession();
  for (uint32_t t = 0; t < 3000; t += 1000) notice.skip(t, VOICE_M, SPEED_15);
  EXPECT_FALSE(notice.armed());
  EXPECT_FALSE(notice.take(VOICE_M, SPEED_15));
}

TEST(SkipNoticeTest, AnotherSpeedCanShowItsOwnNote) {
  SkipNotice notice;
  for (uint32_t t = 0; t < 3000; t += 1000) notice.skip(t, VOICE_M, SPEED_15);
  ASSERT_TRUE(notice.take(VOICE_M, SPEED_15));
  for (uint32_t t = 5000; t < 8000; t += 1000) notice.skip(t, VOICE_M, SPEED_10);
  EXPECT_TRUE(notice.take(VOICE_M, SPEED_10));
}

TEST(SkipNoticeTest, AChangeOfSpeedStartsTheCountAgain) {
  SkipNotice notice;
  notice.skip(0, VOICE_M, SPEED_15);
  notice.skip(1000, VOICE_M, SPEED_15);
  notice.skip(2000, VOICE_M, SPEED_10);
  EXPECT_FALSE(notice.armed());
  EXPECT_FALSE(notice.take(VOICE_M, SPEED_15));
}

TEST(SkipNoticeTest, TheNoteBelongsToTheVoiceAndSpeedThatSkipped) {
  SkipNotice notice;
  for (uint32_t t = 0; t < 3000; t += 1000) notice.skip(t, VOICE_M, SPEED_15);
  EXPECT_FALSE(notice.take(VOICE_M, SPEED_10));
  EXPECT_TRUE(notice.take(VOICE_M, SPEED_15));
}

TEST(SkipNoticeTest, AnEndedSessionDropsANoteNotShown) {
  SkipNotice notice;
  for (uint32_t t = 0; t < 3000; t += 1000) notice.skip(t, VOICE_M, SPEED_15);
  EXPECT_EQ(notice.skipped(), 3u);
  notice.endSession();
  EXPECT_FALSE(notice.armed());
  EXPECT_EQ(notice.skipped(), 0u);
  // Not shown yet, so a later session can still show it.
  for (uint32_t t = 0; t < 3000; t += 1000) notice.skip(t, VOICE_M, SPEED_15);
  EXPECT_TRUE(notice.take(VOICE_M, SPEED_15));
}

TEST(SkipNoticeTest, SkipsAcrossTheMillisWrapCount) {
  SkipNotice notice;
  notice.skip(0xFFFFF000u, VOICE_M, SPEED_15);
  notice.skip(0xFFFFFF00u, VOICE_M, SPEED_15);
  notice.skip(0x00001000u, VOICE_M, SPEED_15);  // 8.2 s after the first
  EXPECT_TRUE(notice.take(VOICE_M, SPEED_15));
}
