#include <gtest/gtest.h>
#include <vector>
#include "AudioListing.h"
#include "../../src/components/themes/lyra/AudioCard.h"
#include "AudiobookArtwork.h"

TEST(AudioLibrary, PlayerAndListingAreIndependent) {
  for (bool enabled : {false,true}) for (bool listed : {false,true}) {
    EXPECT_EQ(library::audioVisible(enabled,listed,false), enabled && listed);
    EXPECT_EQ(library::audioVisible(enabled,listed,true), enabled);
  }
}

TEST(AudioLibrary, OnlySupportedFiles) {
  for (auto name : {"one.Mp3","two.m4a","three.M4B","four.MP4"}) EXPECT_TRUE(library::audioFile(name));
  for (auto name : {"book.epub","a.jpg","a.wav","mp3","file.mp3/","x.mp3.bak"}) EXPECT_FALSE(library::audioFile(name));
}

TEST(AudioLibrary, ExactThenCoverThenFolder) {
  std::vector<std::string> paths;
  audiobookcache::externalCovers("/a.b/Ch. 01.mp3",[&](auto p) { paths.push_back(p); return false; });
  EXPECT_EQ(paths,(std::vector<std::string>{"/a.b/Ch. 01.jpg","/a.b/Ch. 01.jpeg","/a.b/Ch. 01.png",
    "/a.b/cover.jpg","/a.b/cover.jpeg","/a.b/cover.png","/a.b/folder.jpg","/a.b/folder.jpeg","/a.b/folder.png"}));
}

TEST(AudioLibrary, ChaptersShareFolderAndStopAtFirstValidFile) {
  for (auto file : {"/book/1.mp3","/book/2.mp3"}) {
    int probes=0;
    audiobookcache::externalCovers(file,[&](auto p) { ++probes; return p=="/book/cover.png"; });
    EXPECT_EQ(probes,6);
  }
}

TEST(AudioLibrary, CacheIdentity) {
  using audiobookcache::fingerprint;
  const auto key=fingerprint("cover.jpg",123,4);
  EXPECT_NE(key,0u);
  EXPECT_NE(key,fingerprint("cover.jpg",124,4));
  EXPECT_NE(key,fingerprint("cover.jpg",123,5));
  EXPECT_NE(key,fingerprint("folder.jpg",123,4));
}

TEST(LyraCard, SquareStaysInsidePortraitColumn) {
  EXPECT_EQ(lyraCard::audioSide(226,384),150);
  EXPECT_EQ((226-lyraCard::audioSide(226,384))/2,38);
  EXPECT_EQ(lyraCard::audioSide(226,240),96);
}

TEST(LyraCard, PreserveAuthorAndOnlyStripExactPrefix) {
  EXPECT_EQ(lyraCard::cleanTitle("Allison Brennan - You'll Never Find Me","Allison Brennan"),"You'll Never Find Me");
  EXPECT_EQ(lyraCard::cleanTitle("Part One - The Harbor","Other"),"Part One - The Harbor");
  EXPECT_EQ(lyraCard::cleanTitle("Author - ","Author"),"Author - ");
}

TEST(LyraCard, ChapterNeverCrowdsProgress) {
  EXPECT_TRUE(lyraCard::chapterFits(242,190,30));
  EXPECT_FALSE(lyraCard::chapterFits(242,211,30));
}
