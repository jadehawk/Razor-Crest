#include <gtest/gtest.h>

#include "network/OtaVersion.h"

TEST(OtaVersion, ParsesReleaseTag) {
  const auto v = otaversion::parse("razor-crest-v2.0.0-r5");
  EXPECT_TRUE(v.valid);
  EXPECT_EQ(v.major, 2);
  EXPECT_EQ(v.minor, 0);
  EXPECT_EQ(v.patch, 0);
  EXPECT_EQ(v.revision, 5);
  EXPECT_FALSE(v.releaseCandidate);
  EXPECT_FALSE(v.development);
}

TEST(OtaVersion, ParsesCompiledVersion) {
  const auto v = otaversion::parse("2.0.0-r5");
  EXPECT_TRUE(v.valid);
  EXPECT_EQ(v.revision, 5);
}

TEST(OtaVersion, ParsesVPrefixAndMultiDigitRevision) {
  const auto v = otaversion::parse("v2.0.0-r12");
  EXPECT_TRUE(v.valid);
  EXPECT_EQ(v.revision, 12);
}

TEST(OtaVersion, ParsesCandidateAndDevelopmentBuilds) {
  EXPECT_TRUE(otaversion::parse("2.0.0-rc1").releaseCandidate);
  EXPECT_TRUE(otaversion::parse("2.0.0-dev-razor-crest-abc1234").development);
}

TEST(OtaVersion, ParsesBareCandidateSuffix) {
  EXPECT_TRUE(otaversion::parse("2.0.0rc").releaseCandidate);
  EXPECT_TRUE(otaversion::parse("v2.0.0-rc1").releaseCandidate);
}

TEST(OtaVersion, BuildsUpstreamAssetName) {
  char out[64] = {};
  ASSERT_TRUE(otaversion::buildAssetName("crosspoint-", "2.0.0rc", "-x4pro", out, sizeof(out)));
  EXPECT_STREQ(out, "crosspoint-2.0.0rc-x4pro.bin");
}

TEST(OtaVersion, RejectsGarbage) {
  EXPECT_FALSE(otaversion::parse("not-a-version").valid);
  EXPECT_FALSE(otaversion::parse("").valid);
  EXPECT_FALSE(otaversion::parse(nullptr).valid);
}

TEST(OtaVersion, SameRevisionIsNotNewer) {
  EXPECT_FALSE(otaversion::isNewer("razor-crest-v2.0.0-r5", "2.0.0-r5-x4pro"));
}

TEST(OtaVersion, HigherRevisionIsNewer) { EXPECT_TRUE(otaversion::isNewer("razor-crest-v2.0.0-r6", "2.0.0-r5-x4pro")); }

TEST(OtaVersion, LowerRevisionIsNotNewer) {
  EXPECT_FALSE(otaversion::isNewer("razor-crest-v2.0.0-r4", "2.0.0-r5-x4pro"));
}

TEST(OtaVersion, HigherBaseVersionWinsOverRevision) {
  EXPECT_TRUE(otaversion::isNewer("razor-crest-v2.0.1-r1", "2.0.0-r9-x4pro"));
  EXPECT_FALSE(otaversion::isNewer("razor-crest-v1.6.5-r99", "2.0.0-r1-x4pro"));
}

TEST(OtaVersion, UpstreamCandidateIsOlderThanFinalRelease) {
  EXPECT_TRUE(otaversion::isNewer("2.0.0", "2.0.0-rc+abc123"));
  EXPECT_FALSE(otaversion::isNewer("1.6.5", "2.0.0"));
}

TEST(OtaVersion, BuildsUpstreamBoardAssetName) {
  char out[64] = {};
  ASSERT_TRUE(otaversion::buildAssetName("crosspoint-", "2.0.0rc", "-metalio_eink4", out, sizeof(out)));
  EXPECT_STREQ(out, "crosspoint-2.0.0rc-metalio_eink4.bin");
}

TEST(OtaVersion, DevelopmentBuildIsNeverDowngraded) {
  EXPECT_FALSE(otaversion::isNewer("razor-crest-v2.0.0-r5", "2.0.0-dev-razor-crest-abc1234"));
}

TEST(OtaVersion, ReleaseSupersedesCandidate) {
  EXPECT_TRUE(otaversion::isNewer("razor-crest-v2.0.0-r1", "2.0.0-rc1-x4pro"));
}

TEST(OtaVersion, BuildsReleaseAssetName) {
  char out[64] = {};
  ASSERT_TRUE(otaversion::buildAssetName("razor-crest-", "razor-crest-v2.0.0-r5", "-x4pro", out, sizeof(out)));
  EXPECT_STREQ(out, "razor-crest-2.0.0-r5-x4pro.bin");

  ASSERT_TRUE(otaversion::buildAssetName("razor-crest-", "razor-crest-v2.0.0-r5", "-x3-x4", out, sizeof(out)));
  EXPECT_STREQ(out, "razor-crest-2.0.0-r5-x3-x4.bin");

  ASSERT_TRUE(otaversion::buildAssetName("razor-crest-", "razor-crest-v2.0.0-r5", "-metalio-eink4", out, sizeof(out)));
  EXPECT_STREQ(out, "razor-crest-2.0.0-r5-metalio-eink4.bin");

  ASSERT_TRUE(otaversion::buildAssetName("razor-crest-", "razor-crest-v2.0.0-r5", "-eego-a4", out, sizeof(out)));
  EXPECT_STREQ(out, "razor-crest-2.0.0-r5-eego-a4.bin");
}

TEST(OtaVersion, RejectsAssetNameThatDoesNotFit) {
  char out[16] = {};
  EXPECT_FALSE(otaversion::buildAssetName("razor-crest-", "razor-crest-v2.0.0-r5", "-x4pro", out, sizeof(out)));
}

// The actual firmware tag is "CROSSPOINT-BOARD-V1:<board>;", so boardName()
// points at a non-null-terminated substring. These tests include the semicolon.
TEST(OtaVersion, LengthDelimitedBoardNamesSelectSpecialAssets) {
  char suffix[24] = {};
  ASSERT_TRUE(otaversion::buildBoardAssetSuffix("x4;", 2, true, suffix, sizeof(suffix)));
  EXPECT_STREQ(suffix, "-x3-x4");

  ASSERT_TRUE(
      otaversion::buildBoardAssetSuffix("metalio_eink4;", sizeof("metalio_eink4") - 1, true, suffix, sizeof(suffix)));
  EXPECT_STREQ(suffix, "-metalio-eink4");

  ASSERT_TRUE(otaversion::buildBoardAssetSuffix("metalio_eink4_plus;", sizeof("metalio_eink4_plus") - 1, true, suffix, sizeof(suffix)));
  EXPECT_STREQ(suffix, "-metalio-eink4-plus");

  ASSERT_TRUE(otaversion::buildBoardAssetSuffix("eego_a4;", sizeof("eego_a4") - 1, true, suffix, sizeof(suffix)));
  EXPECT_STREQ(suffix, "-eego-a4");
}

TEST(OtaVersion, UpstreamBoardSuffixesKeepUnderscores) {
  char suffix[24] = {};
  ASSERT_TRUE(otaversion::buildBoardAssetSuffix("x4;", 2, false, suffix, sizeof(suffix)));
  EXPECT_STREQ(suffix, "-x3-x4");

  ASSERT_TRUE(
      otaversion::buildBoardAssetSuffix("metalio_eink4;", sizeof("metalio_eink4") - 1, false, suffix, sizeof(suffix)));
  EXPECT_STREQ(suffix, "-metalio_eink4");

  ASSERT_TRUE(otaversion::buildBoardAssetSuffix("metalio_eink4_plus;", sizeof("metalio_eink4_plus") - 1, false, suffix, sizeof(suffix)));
  EXPECT_STREQ(suffix, "-metalio_eink4_plus");

  ASSERT_TRUE(otaversion::buildBoardAssetSuffix("eego_a4;", sizeof("eego_a4") - 1, false, suffix, sizeof(suffix)));
  EXPECT_STREQ(suffix, "-eego_a4");
}

TEST(OtaVersion, AllPublishedRazorCrestBoardsBuildActualReleaseAssetNames) {
  struct BoardCase {
    const char* taggedBoard;
    size_t boardLen;
    const char* asset;
  };
  const BoardCase boards[] = {
      {"x4;", 2, "razor-crest-2.0.0-r6-x3-x4.bin"},
      {"x4pro;", sizeof("x4pro") - 1, "razor-crest-2.0.0-r6-x4pro.bin"},
      {"x4c;", sizeof("x4c") - 1, "razor-crest-2.0.0-r6-x4c.bin"},
      {"papermono;", sizeof("papermono") - 1, "razor-crest-2.0.0-r6-papermono.bin"},
      {"sticky;", sizeof("sticky") - 1, "razor-crest-2.0.0-r6-sticky.bin"},
      {"metalio_eink4;", sizeof("metalio_eink4") - 1, "razor-crest-2.0.0-r6-metalio-eink4.bin"},
      {"eego_a4;", sizeof("eego_a4") - 1, "razor-crest-2.0.0-r6-eego-a4.bin"},
  };
  for (const auto& board : boards) {
    char suffix[24] = {};
    char asset[48] = {};
    ASSERT_TRUE(otaversion::buildBoardAssetSuffix(board.taggedBoard, board.boardLen, true, suffix, sizeof(suffix)))
        << board.taggedBoard;
    ASSERT_TRUE(otaversion::buildAssetName("razor-crest-", "razor-crest-v2.0.0-r6", suffix, asset, sizeof(asset)));
    EXPECT_STREQ(asset, board.asset) << board.taggedBoard;
  }
}

TEST(OtaVersion, BoardSuffixRejectsInvalidInputAndTruncation) {
  char suffix[8] = {};
  EXPECT_FALSE(otaversion::buildBoardAssetSuffix(nullptr, 2, true, suffix, sizeof(suffix)));
  EXPECT_FALSE(otaversion::buildBoardAssetSuffix("x4;", 0, true, suffix, sizeof(suffix)));
  EXPECT_FALSE(otaversion::buildBoardAssetSuffix("x4;", 2, true, nullptr, sizeof(suffix)));
  EXPECT_FALSE(
      otaversion::buildBoardAssetSuffix("metalio_eink4;", sizeof("metalio_eink4") - 1, true, suffix, sizeof(suffix)));
  EXPECT_FALSE(otaversion::buildBoardAssetSuffix("x4pro;", sizeof("x4pro") - 1, true, suffix, 0));
}

TEST(OtaVersion, ParsesNightlyDateAndRunNumber) {
  const auto v = otaversion::parse("2.0.0-n20261107.1");
  EXPECT_TRUE(v.valid);
  EXPECT_TRUE(v.nightly);
  EXPECT_EQ(v.nightlyDate, 20261107u);
  EXPECT_EQ(v.nightlyRun, 1u);
  EXPECT_TRUE(otaversion::parse("rn-v2.0.0-n20261108.123").nightly);
}

TEST(OtaVersion, RejectsMalformedNightlyStamp) {
  for (const char* version : {"2.0.0-n20261107", "2.0.0-n20261107.0", "2.0.0-n20261107.1abc", "2.0.0-n20261107.+1",
                              "2.0.0-n20261107.-1", "2.0.0-n20261307.1", "2.0.0-n20261100.1", "2.0.0-n2026117.1"}) {
    EXPECT_FALSE(otaversion::parse(version).valid) << version;
  }
}

TEST(OtaVersion, ComparesNightliesWithinSelectedChannel) {
  using otaversion::Channel;
  EXPECT_TRUE(otaversion::isNewerForChannel("rn-v2.0.0-n20261108.1", "2.0.0-n20261107.99", Channel::Nightly));
  EXPECT_TRUE(otaversion::isNewerForChannel("rn-v2.0.0-n20261107.2", "2.0.0-n20261107.1", Channel::Nightly));
  EXPECT_FALSE(otaversion::isNewerForChannel("rn-v2.0.0-n20261107.1", "2.0.0-n20261107.1", Channel::Nightly));
  EXPECT_FALSE(otaversion::isNewerForChannel("rn-v2.0.0-n20261107.1", "2.0.0-n20261108.2", Channel::Nightly));
  EXPECT_TRUE(otaversion::isNewerForChannel("rn-v2.0.0-n20261107.1", "2.0.0-r10", Channel::Nightly));
  EXPECT_FALSE(otaversion::isNewerForChannel("rn-v1.9.9-n20261107.1", "2.0.0-r10", Channel::Nightly));
  EXPECT_FALSE(otaversion::isNewerForChannel("razor-crest-v2.0.0-r12", "2.0.0-r10", Channel::Nightly));
  EXPECT_FALSE(otaversion::isNewerForChannel("rn-v2.0.0-n20261108.1", "2.0.0-dev-custom", Channel::Nightly));
}

TEST(OtaVersion, StableIsExplicitSwitchFromNightly) {
  using otaversion::Channel;
  EXPECT_TRUE(otaversion::isSwitchingToStable("2.0.0-n20261108.8", Channel::Stable));
  EXPECT_FALSE(otaversion::isSwitchingToStable("2.0.0-r10", Channel::Stable));
  EXPECT_FALSE(otaversion::isSwitchingToStable("2.0.0-n20261108.8", Channel::Nightly));
  EXPECT_TRUE(otaversion::isNewerForChannel("razor-crest-v2.0.0-r10", "2.0.0-n20261108.8", Channel::Stable));
  EXPECT_TRUE(otaversion::isNewerForChannel("razor-crest-v1.9.9-r2", "2.0.0-n20261108.8", Channel::Stable));
  EXPECT_FALSE(otaversion::isNewerForChannel("rn-v2.0.0-n20261108.8", "2.0.0-r10", Channel::Stable));
  EXPECT_TRUE(otaversion::isNewerForChannel("razor-crest-v2.0.0-r11", "2.0.0-r10", Channel::Stable));
  EXPECT_FALSE(otaversion::isNewerForChannel("razor-crest-v2.0.0-r10", "2.0.0-r10", Channel::Stable));
}

TEST(OtaVersion, ParsesCommitBasedNightlyVersion) {
  const auto v = otaversion::parse("rn-v2.0.0n-a1b2c3d");
  EXPECT_TRUE(v.valid);
  EXPECT_TRUE(v.nightly);
  EXPECT_EQ(v.major, 2);
  EXPECT_STREQ(v.nightlyCommit, "a1b2c3d");
  EXPECT_STREQ(otaversion::parse("2.0.0n-abcdef0").nightlyCommit, "abcdef0");
  EXPECT_STREQ(otaversion::parse("rn-vRC.2.0.0n-abcdef0").nightlyCommit, "abcdef0");
  EXPECT_STREQ(otaversion::parse("RC.2.0.0n-abcdef0").nightlyCommit, "abcdef0");
  const auto dated = otaversion::parse("rn-v2.0.0n-11-21-abcdef0");
  EXPECT_TRUE(dated.valid);
  EXPECT_TRUE(dated.nightly);
  EXPECT_STREQ(dated.nightlyCommit, "abcdef0");
}

TEST(OtaVersion, RejectsMalformedCommitNightlyVersions) {
  for (const char* version :
       {"RC.2.0.0n-abc123", "RC.2.0.0n-abcdefg", "RC.2.0.0-r10", "2.0.0n-abc123", "2.0.0n-abcdefg", "2.0.0n-1234567x",
        "2.0.0n-11-21-abc123", "2.0.0n--", "2.0.0n-a1234567890123456789012345678901234567890"}) {
    EXPECT_FALSE(otaversion::parse(version).valid) << version;
  }
}

TEST(OtaVersion, ComparesTrailingHashesAcrossNightlyLabels) {
  using otaversion::Channel;
  EXPECT_STREQ(otaversion::parse("2.0.0n-a longer label - ABCDEF01").nightlyCommit, "abcdef01");
  EXPECT_STREQ(otaversion::parse("rn-vLong nightly label - ABCDEF0").nightlyCommit, "abcdef0");
  EXPECT_STREQ(otaversion::parse("Long nightly label - ABCDEF0").nightlyCommit, "abcdef0");
  EXPECT_STREQ(otaversion::parse("2.0.0-custom-label-ABCDEF0").nightlyCommit, "abcdef0");
  EXPECT_FALSE(otaversion::isNewerForChannel("rn-v2.0.0n-label-ABCDEF01", "2.0.0n-abcdef0", Channel::Nightly));
  EXPECT_TRUE(otaversion::isNewerForChannel("rn-v2.0.0n-label-abcdef02", "2.0.0n-abcdef01", Channel::Nightly));
  EXPECT_TRUE(otaversion::isNewerForChannel("rn-v2.0.0n-label-abcdef0", "2.1.0n-bbcdef0", Channel::Nightly));
  EXPECT_FALSE(otaversion::isNewerForChannel("razor-crest-v2.0.0-r12", "2.0.0n-abcdef0", Channel::Nightly));

  EXPECT_TRUE(otaversion::isNewerForChannel("rn-vLong-nightly-label-ABCDEF0", "2.0.0-r12", Channel::Nightly));

  char asset[256] = {};
  ASSERT_TRUE(
      otaversion::buildAssetName("razor-crest-", "rn-vLong-nightly-label-ABCDEF0", "-x3-x4", asset, sizeof(asset)));
  EXPECT_STREQ(asset, "razor-crest-Long-nightly-label-ABCDEF0-x3-x4.bin");
}

TEST(OtaVersion, ComparesCommitNightliesByIdentityAndMigratesLegacy) {
  using otaversion::Channel;
  EXPECT_TRUE(otaversion::isNewerForChannel("rn-vRC.2.0.0n-a1b2c3d", "2.0.0-n20261108.23", Channel::Nightly));
  EXPECT_FALSE(otaversion::isNewerForChannel("rn-v2.0.0n-a1b2c3d", "RC.2.0.0n-a1b2c3d", Channel::Nightly));
  EXPECT_FALSE(otaversion::isNewerForChannel("rn-vRC.2.0.0n-a1b2c3d", "2.0.0n-a1b2c3d", Channel::Nightly));
  EXPECT_TRUE(otaversion::isNewerForChannel("rn-v2.0.0n-b1b2c3d", "RC.2.0.0n-a1b2c3d", Channel::Nightly));
  EXPECT_TRUE(otaversion::isNewerForChannel("rn-v2.0.0n-11-21-b1b2c3d", "2.0.0n-a1b2c3d", Channel::Nightly));
  EXPECT_FALSE(otaversion::isNewerForChannel("rn-v2.0.0n-11-21-a1b2c3d", "2.0.0n-a1b2c3d", Channel::Nightly));
  EXPECT_FALSE(otaversion::isNewerForChannel("rn-v2.0.0n-11-22-a1b2c3d", "2.0.0n-11-21-a1b2c3d", Channel::Nightly));
  EXPECT_TRUE(otaversion::isNewerForChannel("rn-v2.0.0n-11-22-b1b2c3d", "2.0.0n-11-21-a1b2c3d", Channel::Nightly));
  EXPECT_TRUE(otaversion::isNewerForChannel("rn-vRC.2.0.0n-a1b2c3d", "2.0.0-r10", Channel::Nightly));
  EXPECT_FALSE(otaversion::isNewerForChannel("rn-vRC.1.9.9n-a1b2c3d", "2.0.0-r10", Channel::Nightly));
  EXPECT_FALSE(otaversion::isNewerForChannel("rn-v2.0.0-n20261108.23", "RC.2.0.0n-a1b2c3d", Channel::Nightly));
  EXPECT_TRUE(otaversion::isSwitchingToStable("RC.2.0.0n-a1b2c3d", Channel::Stable));
  EXPECT_TRUE(otaversion::isSwitchingToStable("2.0.0n-a1b2c3d", Channel::Stable));
  EXPECT_TRUE(otaversion::isNewerForChannel("razor-crest-v2.0.0-r10", "RC.2.0.0n-a1b2c3d", Channel::Stable));
}

TEST(OtaVersion, BuildsCommitNightlyAssetsWithoutRCPrefix) {
  char out[80] = {};
  ASSERT_TRUE(otaversion::buildAssetName("razor-crest-", "rn-v2.0.0n-a1b2c3d", "-x3-x4", out, sizeof(out)));
  EXPECT_STREQ(out, "razor-crest-2.0.0n-a1b2c3d-x3-x4.bin");
  ASSERT_TRUE(otaversion::buildAssetName("razor-crest-", "rn-v2.0.0n-a1b2c3d", "-metalio-eink4", out, sizeof(out)));
  EXPECT_STREQ(out, "razor-crest-2.0.0n-a1b2c3d-metalio-eink4.bin");
  ASSERT_TRUE(otaversion::buildAssetName("razor-crest-", "rn-v2.0.0n-11-21-a1b2c3d", "-picco", out, sizeof(out)));
  EXPECT_STREQ(out, "razor-crest-2.0.0n-11-21-a1b2c3d-picco.bin");
}

TEST(OtaVersion, BuildsNightlyAssetsWithExistingBoardNaming) {
  char suffix[24] = {};
  char asset[80] = {};
  ASSERT_TRUE(otaversion::buildBoardAssetSuffix("metalio_eink4;", 13, true, suffix, sizeof(suffix)));
  ASSERT_TRUE(otaversion::buildAssetName("razor-crest-", "rn-v2.0.0-n20261108.123", suffix, asset, sizeof(asset)));
  EXPECT_STREQ(asset, "razor-crest-2.0.0-n20261108.123-metalio-eink4.bin");
}

TEST(OtaVersion, MetalioPlusBetaCanAdvanceToNightly) {
  using otaversion::Channel;
  EXPECT_TRUE(otaversion::isNewerForChannel("rn-v2.1.0n-abcdef0", "2.1.0-beta-metalio_eink4_plus", Channel::Nightly));
  EXPECT_FALSE(otaversion::isNewerForChannel("rn-v2.1.0n-abcdef0", "2.1.0n-abcdef0", Channel::Nightly));
  EXPECT_TRUE(otaversion::isNewerForChannel("rn-v2.1.0n-abcdef1", "2.1.0n-abcdef0", Channel::Nightly));
  char suffix[24] = {};
  char asset[96] = {};
  ASSERT_TRUE(otaversion::buildBoardAssetSuffix("metalio_eink4_plus", 18, true, suffix, sizeof(suffix)));
  ASSERT_TRUE(otaversion::buildAssetName("razor-crest-", "rn-v2.1.0n-abcdef0", suffix, asset, sizeof(asset)));
  EXPECT_STREQ(asset, "razor-crest-2.1.0n-abcdef0-metalio-eink4-plus.bin");
}


TEST(OtaVersion, UpstreamDevelopmentAdvancesToMatchingStableRelease) {
  using otaversion::Channel;
  EXPECT_TRUE(otaversion::isNewerForChannel("2.1.0", "2.1.0-dev", Channel::Stable));
  EXPECT_TRUE(otaversion::isNewerForChannel("2.1.0", "2.1.0-dev-develop-abc1234", Channel::Stable));
  EXPECT_FALSE(otaversion::isNewerForChannel("2.0.9", "2.1.0-dev", Channel::Stable));
  EXPECT_FALSE(otaversion::isNewerForChannel("2.1.0-rc+abc1234", "2.1.0-dev", Channel::Stable));
  EXPECT_FALSE(otaversion::isNewerForChannel("2.1.0", "2.1.0-dev-razor-crest-abc1234", Channel::Stable));
  EXPECT_FALSE(otaversion::isNewerForChannel("2.1.0+slim", "2.1.0", Channel::Stable));
}

TEST(OtaVersion, DistinguishesUpToDateNewerAndUncomparableBuilds) {
  using otaversion::Channel;
  using otaversion::CurrentStatus;
  EXPECT_EQ(otaversion::currentStatus("rn-v2.1.0n-03506e0", "2.1.0n-03506e0", Channel::Nightly), CurrentStatus::Same);
  EXPECT_EQ(otaversion::currentStatus("rn-v2.1.0n-03506e0", "2.1.0n-03506e0bb", Channel::Nightly), CurrentStatus::Same);
  EXPECT_EQ(otaversion::currentStatus("razor-crest-v2.1.0-r2", "2.1.0-r2-x4pro", Channel::Stable), CurrentStatus::Same);
  EXPECT_EQ(otaversion::currentStatus("razor-crest-v2.1.0-r2", "2.1.0-r3", Channel::Stable),
            CurrentStatus::InstalledNewer);
  EXPECT_EQ(otaversion::currentStatus("razor-crest-v2.1.0-r2", "2.1.0-r1", Channel::Stable), CurrentStatus::NoNewer);
  EXPECT_EQ(otaversion::currentStatus("razor-crest-v2.1.0-r2", "2.1.0-dev-razor-crest-abc1234", Channel::Stable),
            CurrentStatus::NoNewer);
  EXPECT_EQ(otaversion::currentStatus("rn-v2.1.0n-03506e0", "not-a-version", Channel::Nightly), CurrentStatus::NoNewer);
  EXPECT_EQ(otaversion::currentStatus("rn-v2.1.0n-03506e0", "2.1.0n-abcdef0", Channel::Nightly),
            CurrentStatus::NoNewer);
  EXPECT_STREQ(otaversion::displayVersion("rn-v2.1.0n-03506e0"), "2.1.0n-03506e0");
  EXPECT_STREQ(otaversion::displayVersion("razor-crest-v2.1.0-r2"), "2.1.0-r2");
}

TEST(OtaVersionTest, RejectsOverflowingVersionFieldsAndNightlyRuns) {
  EXPECT_FALSE(otaversion::parse("1000000.0.0").valid);
  EXPECT_FALSE(otaversion::parse("2.0.0-n20261230.4294967296").valid);
  EXPECT_TRUE(otaversion::parse("2.0.0-n20261230.4294967295").valid);
}
