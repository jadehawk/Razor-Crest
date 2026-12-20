#include <AudioOwnerCore.h>
#include <gtest/gtest.h>

#include <vector>

using audiocore::AudioOwnerCore;
using audiocore::AudioUser;
using audiocore::OutputCause;

namespace {

struct Stop {
  AudioUser stopped;
  AudioUser takenBy;
};

std::vector<Stop> stops;
AudioOwnerCore* owner = nullptr;

// As the services do: the stopped feature releases its own claim.
void stopAudiobook(const AudioUser takenBy) {
  stops.push_back({AudioUser::Audiobook, takenBy});
  owner->release(AudioUser::Audiobook);
}
void stopReadAloud(const AudioUser takenBy) {
  stops.push_back({AudioUser::ReadAloud, takenBy});
  owner->release(AudioUser::ReadAloud);
  owner->release(AudioUser::ReadAlong);
}

class AudioOwnerCoreTest : public ::testing::Test {
 protected:
  AudioOwnerCore core{stopAudiobook, stopReadAloud, stopReadAloud};
  void SetUp() override {
    stops.clear();
    owner = &core;
  }
};

TEST_F(AudioOwnerCoreTest, FirstClaimStopsNothing) {
  EXPECT_EQ(core.claim(AudioUser::Audiobook), AudioUser::None);
  EXPECT_EQ(core.holder(), AudioUser::Audiobook);
  EXPECT_TRUE(stops.empty());
}

TEST_F(AudioOwnerCoreTest, ClaimStopsTheOtherHolderAndSaysWhoTookIt) {
  core.claim(AudioUser::Audiobook);
  EXPECT_EQ(core.claim(AudioUser::ReadAloud), AudioUser::Audiobook);
  ASSERT_EQ(stops.size(), 1u);
  EXPECT_EQ(stops[0].stopped, AudioUser::Audiobook);
  EXPECT_EQ(stops[0].takenBy, AudioUser::ReadAloud);
  // The stopped feature's release left the new claim in place.
  EXPECT_EQ(core.holder(), AudioUser::ReadAloud);
}

TEST_F(AudioOwnerCoreTest, ClaimAgainBySameFeatureStopsNothing) {
  core.claim(AudioUser::ReadAlong);
  EXPECT_EQ(core.claim(AudioUser::ReadAlong), AudioUser::None);
  EXPECT_TRUE(stops.empty());
  EXPECT_EQ(core.holder(), AudioUser::ReadAlong);
}

TEST_F(AudioOwnerCoreTest, ReleaseByAnotherFeatureKeepsTheHolder) {
  core.claim(AudioUser::ReadAloud);
  core.release(AudioUser::Audiobook);
  EXPECT_EQ(core.holder(), AudioUser::ReadAloud);
  core.release(AudioUser::ReadAloud);
  EXPECT_EQ(core.holder(), AudioUser::None);
}

TEST_F(AudioOwnerCoreTest, ClaimAfterReleaseStopsNothing) {
  core.claim(AudioUser::Audiobook);
  core.release(AudioUser::Audiobook);
  EXPECT_EQ(core.claim(AudioUser::ReadAloud), AudioUser::None);
  EXPECT_TRUE(stops.empty());
}

TEST_F(AudioOwnerCoreTest, ClaimByNoneChangesNothing) {
  core.claim(AudioUser::Audiobook);
  EXPECT_EQ(core.claim(AudioUser::None), AudioUser::None);
  EXPECT_EQ(core.holder(), AudioUser::Audiobook);
  EXPECT_TRUE(stops.empty());
}

TEST(AudioOwnerCoreNoTts, MissingStopIsSkipped) {
  // An audiobook-only build has no Read Aloud to stop.
  AudioOwnerCore core{nullptr, nullptr, nullptr};
  core.claim(AudioUser::ReadAloud);
  EXPECT_EQ(core.claim(AudioUser::Audiobook), AudioUser::ReadAloud);
  EXPECT_EQ(core.holder(), AudioUser::Audiobook);
}

struct Pause {
  AudioUser paused;
  OutputCause cause;
};

std::vector<Pause> pauses;

// As the services do: a paused feature keeps its claim.
void pauseAudiobook(const OutputCause cause) { pauses.push_back({AudioUser::Audiobook, cause}); }
void pauseReadAloud(const OutputCause cause) { pauses.push_back({AudioUser::ReadAloud, cause}); }
void pauseReadAlong(const OutputCause cause) { pauses.push_back({AudioUser::ReadAlong, cause}); }

class AudioOwnerCorePauseTest : public AudioOwnerCoreTest {
 protected:
  AudioOwnerCore paused{stopAudiobook, stopReadAloud, stopReadAloud, pauseAudiobook, pauseReadAloud, pauseReadAlong};
  void SetUp() override {
    AudioOwnerCoreTest::SetUp();
    pauses.clear();
    owner = &paused;
  }
};

TEST_F(AudioOwnerCorePauseTest, PauseReachesOnlyHolder) {
  for (const AudioUser holder : {AudioUser::Audiobook, AudioUser::ReadAloud, AudioUser::ReadAlong}) {
    paused.release(paused.holder());
    paused.claim(holder);
    ASSERT_EQ(paused.holder(), holder);
    stops.clear();
    pauses.clear();
    EXPECT_EQ(paused.pauseHolder(OutputCause::OutputChanged), holder);
    ASSERT_EQ(pauses.size(), 1u);
    EXPECT_EQ(pauses[0].paused, holder);
    EXPECT_EQ(pauses[0].cause, OutputCause::OutputChanged);
    EXPECT_TRUE(stops.empty());
  }
}

TEST_F(AudioOwnerCorePauseTest, PauseWithoutHolderDoesNothing) {
  EXPECT_EQ(paused.pauseHolder(OutputCause::Pairing), AudioUser::None);
  EXPECT_EQ(paused.holder(), AudioUser::None);
  EXPECT_TRUE(pauses.empty());

  // A holder without a pause hook: nothing to call.
  owner = &core;
  core.claim(AudioUser::ReadAloud);
  EXPECT_EQ(core.pauseHolder(OutputCause::Pairing), AudioUser::None);
  EXPECT_EQ(core.holder(), AudioUser::ReadAloud);
  EXPECT_TRUE(pauses.empty());
  EXPECT_TRUE(stops.empty());
}

TEST_F(AudioOwnerCorePauseTest, PauseKeepsHolder) {
  paused.claim(AudioUser::Audiobook);
  EXPECT_EQ(paused.pauseHolder(OutputCause::HeadphonesLost), AudioUser::Audiobook);
  EXPECT_EQ(paused.holder(), AudioUser::Audiobook);
  // Still the holder, so a second pause reaches it again.
  EXPECT_EQ(paused.pauseHolder(OutputCause::Pairing), AudioUser::Audiobook);
  ASSERT_EQ(pauses.size(), 2u);
  EXPECT_EQ(pauses[1].cause, OutputCause::Pairing);
  EXPECT_TRUE(stops.empty());
}

struct Seen {
  AudioUser holder;
  size_t stopsBefore;  // stops made before the observer was told
};

std::vector<Seen> seen;

void holderSeen(const AudioUser holder) { seen.push_back({holder, stops.size()}); }

class AudioOwnerCoreObserverTest : public AudioOwnerCoreTest {
 protected:
  AudioOwnerCore observed{stopAudiobook, stopReadAloud, stopReadAloud, nullptr, nullptr, nullptr, holderSeen};
  void SetUp() override {
    AudioOwnerCoreTest::SetUp();
    seen.clear();
    owner = &observed;
  }
};

TEST_F(AudioOwnerCoreObserverTest, ObserverSeesClaimAndSwitch) {
  observed.claim(AudioUser::ReadAloud);
  ASSERT_EQ(seen.size(), 1u);
  EXPECT_EQ(seen[0].holder, AudioUser::ReadAloud);

  // Once, after Read Aloud was stopped; its own releases find the new holder and report nothing.
  EXPECT_EQ(observed.claim(AudioUser::Audiobook), AudioUser::ReadAloud);
  ASSERT_EQ(seen.size(), 2u);
  EXPECT_EQ(seen[1].holder, AudioUser::Audiobook);
  EXPECT_EQ(seen[1].stopsBefore, 1u);
}

TEST_F(AudioOwnerCoreObserverTest, ObserverSeesReleaseOnlyWhenItClears) {
  observed.claim(AudioUser::ReadAlong);
  seen.clear();
  observed.release(AudioUser::Audiobook);
  EXPECT_TRUE(seen.empty());
  observed.release(AudioUser::ReadAlong);
  ASSERT_EQ(seen.size(), 1u);
  EXPECT_EQ(seen[0].holder, AudioUser::None);
  observed.release(AudioUser::ReadAlong);
  EXPECT_EQ(seen.size(), 1u);
}

TEST_F(AudioOwnerCoreObserverTest, ObserverSilentWithoutChange) {
  observed.claim(AudioUser::Audiobook);
  seen.clear();
  observed.claim(AudioUser::Audiobook);
  observed.release(AudioUser::ReadAloud);
  observed.claim(AudioUser::None);
  observed.release(AudioUser::None);
  EXPECT_TRUE(seen.empty());
  EXPECT_EQ(observed.holder(), AudioUser::Audiobook);

  observed.release(AudioUser::Audiobook);
  seen.clear();
  // With no holder, release(None) would succeed without its guard.
  observed.release(AudioUser::None);
  observed.claim(AudioUser::None);
  EXPECT_TRUE(seen.empty());
  EXPECT_EQ(observed.holder(), AudioUser::None);
}

// The panel's Start asks before it stops another feature, and only then.
TEST(AudioOwnerStartTest, AStartAsksOnlyWhileAnotherFeatureHoldsTheSpeaker) {
  using audiocore::startNeedsConfirm;
  EXPECT_FALSE(startNeedsConfirm(AudioUser::None, AudioUser::ReadAloud));
  EXPECT_FALSE(startNeedsConfirm(AudioUser::ReadAloud, AudioUser::ReadAloud));  // its own, e.g. a stuck task
  EXPECT_TRUE(startNeedsConfirm(AudioUser::Audiobook, AudioUser::ReadAloud));   // open, also paused
  EXPECT_TRUE(startNeedsConfirm(AudioUser::Audiobook, AudioUser::ReadAlong));
  EXPECT_TRUE(startNeedsConfirm(AudioUser::ReadAlong, AudioUser::ReadAloud));  // the other read-aloud feature
  EXPECT_TRUE(startNeedsConfirm(AudioUser::ReadAloud, AudioUser::ReadAlong));
}

}  // namespace
