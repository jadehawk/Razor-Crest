#include <NowPlaying.h>
#include <gtest/gtest.h>

using audiocore::NowPlayingCard;
using audiocore::nowPlayingCard;
using audiocore::NowPlayingFacts;

namespace {

NowPlayingFacts inBook() {
  NowPlayingFacts facts;
  facts.readerOpen = true;
  return facts;
}

}  // namespace

TEST(NowPlayingTest, AnOpenSessionShowsItsCardInAnOpenBook) {
  NowPlayingFacts facts = inBook();
  facts.readAloudSession = true;
  EXPECT_EQ(nowPlayingCard(facts), NowPlayingCard::ReadAloud);
}

TEST(NowPlayingTest, AnOpenSessionShowsItsCardWithNoBookOpen) {
  NowPlayingFacts facts;
  facts.readAloudSession = true;
  EXPECT_EQ(nowPlayingCard(facts), NowPlayingCard::ReadAloud);
}

TEST(NowPlayingTest, AnOpenSessionComesBeforeAnOpenAudiobook) {
  NowPlayingFacts facts = inBook();
  facts.readAloudSession = true;
  facts.audiobookOpen = true;
  EXPECT_EQ(nowPlayingCard(facts), NowPlayingCard::ReadAloud);
}

TEST(NowPlayingTest, AnOpenAudiobookKeepsItsCardInAnOpenBook) {
  NowPlayingFacts facts = inBook();
  facts.audiobookOpen = true;
  EXPECT_EQ(nowPlayingCard(facts), NowPlayingCard::Audiobook);
}

TEST(NowPlayingTest, AnOpenBookWithNoAudiobookShowsTheReadAloudCard) {
  EXPECT_EQ(nowPlayingCard(inBook()), NowPlayingCard::ReadAloud);
}

TEST(NowPlayingTest, NoBookOpenShowsTheAudiobookCard) {
  EXPECT_EQ(nowPlayingCard(NowPlayingFacts{}), NowPlayingCard::Audiobook);
  NowPlayingFacts open;
  open.audiobookOpen = true;
  EXPECT_EQ(nowPlayingCard(open), NowPlayingCard::Audiobook);
}
