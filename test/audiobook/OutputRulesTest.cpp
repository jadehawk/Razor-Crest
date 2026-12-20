// The Audio Output screen's questions and row reasons, the output icon, the boot restore and the sleep
// park, as pure functions of their inputs.
#include <OutputRules.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <initializer_list>
#include <ostream>

namespace audiocore {

// Readable values in failure messages.
void PrintTo(const OutputBadge b, std::ostream* os) {
  switch (b) {
    case OutputBadge::Speaker:
      *os << "Speaker";
      return;
    case OutputBadge::SpeakerWorking:
      *os << "SpeakerWorking";
      return;
    case OutputBadge::Headphones:
      *os << "Headphones";
      return;
    case OutputBadge::HeadphonesLinked:
      *os << "HeadphonesLinked";
      return;
    case OutputBadge::HeadphonesWorking:
      *os << "HeadphonesWorking";
      return;
  }
  *os << "?";
}

void PrintTo(const Ask a, std::ostream* os) {
  switch (a) {
    case Ask::Nothing:
      *os << "Nothing";
      return;
    case Ask::SpeakerTakesOver:
      *os << "SpeakerTakesOver";
      return;
    case Ask::ForgetOnly:
      *os << "ForgetOnly";
      return;
    case Ask::PlaybackPauses:
      *os << "PlaybackPauses";
      return;
    case Ask::SearchPauses:
      *os << "SearchPauses";
      return;
    case Ask::UseNow:
      *os << "UseNow";
      return;
  }
  *os << "?";
}

void PrintTo(const ScreenStep s, std::ostream* os) {
  switch (s) {
    case ScreenStep::None:
      *os << "None";
      return;
    case ScreenStep::ChooseSpeaker:
      *os << "ChooseSpeaker";
      return;
    case ScreenStep::ChooseBluetooth:
      *os << "ChooseBluetooth";
      return;
    case ScreenStep::HeadphonesOn:
      *os << "HeadphonesOn";
      return;
    case ScreenStep::HeadphonesOff:
      *os << "HeadphonesOff";
      return;
    case ScreenStep::Forget:
      *os << "Forget";
      return;
    case ScreenStep::Search:
      *os << "Search";
      return;
    case ScreenStep::EndPairing:
      *os << "EndPairing";
      return;
  }
  *os << "?";
}

void PrintTo(const AfterPick a, std::ostream* os) {
  switch (a) {
    case AfterPick::Wait:
      *os << "Wait";
      return;
    case AfterPick::AskUse:
      *os << "AskUse";
      return;
    case AfterPick::EndPairing:
      *os << "EndPairing";
      return;
    case AfterPick::Done:
      *os << "Done";
      return;
  }
  *os << "?";
}

void PrintTo(const RowBlock b, std::ostream* os) {
  switch (b) {
    case RowBlock::None:
      *os << "None";
      return;
    case RowBlock::NoBus:
      *os << "NoBus";
      return;
    case RowBlock::Busy:
      *os << "Busy";
      return;
    case RowBlock::HeadphonesOff:
      *os << "HeadphonesOff";
      return;
    case RowBlock::NoHeadset:
      *os << "NoHeadset";
      return;
    case RowBlock::SpeakerChosen:
      *os << "SpeakerChosen";
      return;
    case RowBlock::Playing:
      *os << "Playing";
      return;
  }
  *os << "?";
}

void PrintTo(const ParkStep s, std::ostream* os) {
  *os << (s == ParkStep::SelectSpeaker ? "SelectSpeaker" : s == ParkStep::RenewSpeaker ? "RenewSpeaker" : "?");
}

}  // namespace audiocore

namespace {

using audiocore::AfterPick;
using audiocore::Ask;
using audiocore::LinkState;
using audiocore::OutputBadge;
using audiocore::OutputKind;
using audiocore::PairPhase;
using audiocore::ParkStep;
using audiocore::RowBlock;
using audiocore::ScreenAction;
using audiocore::ScreenFacts;
using audiocore::ScreenRow;
using audiocore::ScreenStep;

constexpr OutputKind OUTPUTS[] = {OutputKind::Speaker, OutputKind::Bluetooth};
constexpr bool BOTH[] = {false, true};
constexpr ScreenAction ACTIONS[] = {
    ScreenAction::ChooseSpeaker, ScreenAction::ChooseBluetooth, ScreenAction::HeadphonesOn, ScreenAction::HeadphonesOff,
    ScreenAction::Forget,        ScreenAction::Search,          ScreenAction::UsePick};
constexpr LinkState STATES[] = {LinkState::Closed,     LinkState::Idle,   LinkState::WaitGap,  LinkState::Switching,
                                LinkState::Connecting, LinkState::Linked, LinkState::Checking, LinkState::Ready,
                                LinkState::Lost,       LinkState::Failed, LinkState::Pairing,  LinkState::Restoring};

const char* outputName(const OutputKind o) { return o == OutputKind::Speaker ? "Speaker" : "Bluetooth"; }

// A screen where every row can act: bus open, the switch On, a headset saved, nothing running.
ScreenFacts allClear(const OutputKind chosen) {
  ScreenFacts f;
  f.busOpen = true;
  f.chosen = chosen;
  f.switchOn = true;
  f.haveHeadset = true;
  f.somethingPlays = false;
  f.pairingBusy = false;
  f.linkBusy = false;
  f.canPair = true;
  return f;
}

TEST(OutputRulesTest, SpeakerBadgeIgnoresLink) {
  EXPECT_EQ(audiocore::outputBadge(OutputKind::Speaker, false, true), OutputBadge::Speaker);
  EXPECT_EQ(audiocore::outputBadge(OutputKind::Speaker, false, false), OutputBadge::Speaker);
  EXPECT_EQ(audiocore::outputBadge(OutputKind::Speaker, true, true), OutputBadge::SpeakerWorking);
  EXPECT_EQ(audiocore::outputBadge(OutputKind::Speaker, true, false), OutputBadge::SpeakerWorking);
}

TEST(OutputRulesTest, WorkingBeforeLinked) {
  EXPECT_EQ(audiocore::outputBadge(OutputKind::Bluetooth, true, true), OutputBadge::HeadphonesWorking);
  EXPECT_EQ(audiocore::outputBadge(OutputKind::Bluetooth, true, false), OutputBadge::HeadphonesWorking);
}

TEST(OutputRulesTest, LinkedGetsDot) {
  EXPECT_EQ(audiocore::outputBadge(OutputKind::Bluetooth, false, true), OutputBadge::HeadphonesLinked);
  EXPECT_EQ(audiocore::outputBadge(OutputKind::Bluetooth, false, false), OutputBadge::Headphones);
}

TEST(OutputRulesTest, FeatureCheckKeepsIcon) {
  EXPECT_FALSE(audiocore::badgeWorking(LinkState::Checking, true, false, false));
  EXPECT_TRUE(audiocore::badgeWorking(LinkState::Switching, true, false, false));
  EXPECT_TRUE(audiocore::badgeWorking(LinkState::Checking, true, true, false));
  EXPECT_TRUE(audiocore::badgeWorking(LinkState::Idle, false, false, true));
  // A feature's request shows work only while it switches modes or connects; a user request always.
  for (const LinkState s : STATES) {
    const auto i = static_cast<unsigned>(s);
    EXPECT_EQ(audiocore::badgeWorking(s, true, false, false), s < LinkState::Checking) << "state " << i;
    EXPECT_TRUE(audiocore::badgeWorking(s, true, true, false)) << "state " << i;
    EXPECT_FALSE(audiocore::badgeWorking(s, false, false, false)) << "state " << i;
    EXPECT_FALSE(audiocore::badgeWorking(s, false, true, false)) << "state " << i;
    EXPECT_TRUE(audiocore::badgeWorking(s, false, false, true)) << "state " << i;
  }
}

TEST(OutputRulesTest, OffAtBluetoothAsksWhenIdle) {
  EXPECT_EQ(audiocore::askBefore(ScreenAction::HeadphonesOff, OutputKind::Bluetooth, false), Ask::SpeakerTakesOver);
}

TEST(OutputRulesTest, OneQuestionForOffWhilePlaying) {
  EXPECT_EQ(audiocore::askBefore(ScreenAction::HeadphonesOff, OutputKind::Bluetooth, true), Ask::SpeakerTakesOver);
}

TEST(OutputRulesTest, OffAtSpeakerDoesNotAsk) {
  EXPECT_EQ(audiocore::askBefore(ScreenAction::HeadphonesOff, OutputKind::Speaker, true), Ask::Nothing);
  EXPECT_EQ(audiocore::askBefore(ScreenAction::HeadphonesOff, OutputKind::Speaker, false), Ask::Nothing);
}

TEST(OutputRulesTest, ForgetAlwaysAsks) {
  for (const bool plays : BOTH) {
    EXPECT_EQ(audiocore::askBefore(ScreenAction::Forget, OutputKind::Bluetooth, plays), Ask::SpeakerTakesOver)
        << "playing " << plays;
    EXPECT_EQ(audiocore::askBefore(ScreenAction::Forget, OutputKind::Speaker, plays), Ask::ForgetOnly)
        << "playing " << plays;
  }
}

TEST(OutputRulesTest, OnNeverAsks) {
  for (const OutputKind chosen : OUTPUTS) {
    for (const bool plays : BOTH) {
      EXPECT_EQ(audiocore::askBefore(ScreenAction::HeadphonesOn, chosen, plays), Ask::Nothing)
          << outputName(chosen) << ", playing " << plays;
    }
  }
}

TEST(OutputRulesTest, ChangeAndSearchAskOnlyWhilePlaying) {
  for (const OutputKind chosen : OUTPUTS) {
    for (const ScreenAction change : {ScreenAction::ChooseSpeaker, ScreenAction::ChooseBluetooth}) {
      EXPECT_EQ(audiocore::askBefore(change, chosen, true), Ask::PlaybackPauses) << outputName(chosen);
      EXPECT_EQ(audiocore::askBefore(change, chosen, false), Ask::Nothing) << outputName(chosen);
    }
    EXPECT_EQ(audiocore::askBefore(ScreenAction::Search, chosen, true), Ask::SearchPauses) << outputName(chosen);
    EXPECT_EQ(audiocore::askBefore(ScreenAction::Search, chosen, false), Ask::Nothing) << outputName(chosen);
  }
}

TEST(OutputRulesTest, UsePickAlwaysAsks) {
  for (const OutputKind chosen : OUTPUTS) {
    for (const bool plays : BOTH) {
      EXPECT_EQ(audiocore::askBefore(ScreenAction::UsePick, chosen, plays), Ask::UseNow)
          << outputName(chosen) << ", playing " << plays;
    }
  }
}

TEST(OutputRulesTest, CancelDoesNothingButKeepSpeaker) {
  for (const ScreenAction a : ACTIONS) {
    const ScreenStep expected = a == ScreenAction::UsePick ? ScreenStep::EndPairing : ScreenStep::None;
    EXPECT_EQ(audiocore::stepFor(a, false), expected) << "action " << static_cast<unsigned>(a);
  }
}

TEST(OutputRulesTest, YesMapsToItsStep) {
  EXPECT_EQ(audiocore::stepFor(ScreenAction::ChooseSpeaker, true), ScreenStep::ChooseSpeaker);
  EXPECT_EQ(audiocore::stepFor(ScreenAction::ChooseBluetooth, true), ScreenStep::ChooseBluetooth);
  EXPECT_EQ(audiocore::stepFor(ScreenAction::HeadphonesOn, true), ScreenStep::HeadphonesOn);
  EXPECT_EQ(audiocore::stepFor(ScreenAction::HeadphonesOff, true), ScreenStep::HeadphonesOff);
  EXPECT_EQ(audiocore::stepFor(ScreenAction::Forget, true), ScreenStep::Forget);
  EXPECT_EQ(audiocore::stepFor(ScreenAction::Search, true), ScreenStep::Search);
  EXPECT_EQ(audiocore::stepFor(ScreenAction::UsePick, true), ScreenStep::ChooseBluetooth);
}

TEST(OutputRulesTest, AfterPickTable) {
  constexpr OutputKind SPEAKER = OutputKind::Speaker;
  constexpr OutputKind BLUETOOTH = OutputKind::Bluetooth;
  // Unless a row says otherwise: Pairing, Speaker chosen, the switch On, a headset saved.
  EXPECT_EQ(audiocore::afterPick(LinkState::Pairing, PairPhase::Picking, SPEAKER, true, true), AfterPick::Wait);
  EXPECT_EQ(audiocore::afterPick(LinkState::Pairing, PairPhase::PickSaved, SPEAKER, true, true), AfterPick::AskUse);
  EXPECT_EQ(audiocore::afterPick(LinkState::Pairing, PairPhase::PickSaved, BLUETOOTH, true, true),
            AfterPick::EndPairing);
  EXPECT_EQ(audiocore::afterPick(LinkState::Pairing, PairPhase::PickSaved, SPEAKER, true, false),
            AfterPick::EndPairing);
  EXPECT_EQ(audiocore::afterPick(LinkState::Pairing, PairPhase::PickSaved, SPEAKER, false, true),
            AfterPick::EndPairing);
  EXPECT_EQ(audiocore::afterPick(LinkState::Pairing, PairPhase::PickFailed, SPEAKER, true, true), AfterPick::Done);
  EXPECT_EQ(audiocore::afterPick(LinkState::Pairing, PairPhase::ScanDone, SPEAKER, true, true), AfterPick::Done);
  EXPECT_EQ(audiocore::afterPick(LinkState::Pairing, PairPhase::Scanning, SPEAKER, true, true), AfterPick::Done);
  EXPECT_EQ(audiocore::afterPick(LinkState::Restoring, PairPhase::PickSaved, SPEAKER, true, true), AfterPick::Done);
  EXPECT_EQ(audiocore::afterPick(LinkState::Restoring, PairPhase::Picking, SPEAKER, true, true), AfterPick::Done);
}

TEST(OutputRulesTest, RowReasons) {
  ScreenFacts f;

  // Output.
  EXPECT_EQ(audiocore::rowBlock(ScreenRow::Output, allClear(OutputKind::Speaker)), RowBlock::None);
  f = allClear(OutputKind::Speaker);
  f.busOpen = false;
  EXPECT_EQ(audiocore::rowBlock(ScreenRow::Output, f), RowBlock::NoBus);
  f = allClear(OutputKind::Speaker);
  f.pairingBusy = true;
  EXPECT_EQ(audiocore::rowBlock(ScreenRow::Output, f), RowBlock::Busy);
  f = allClear(OutputKind::Speaker);
  f.switchOn = false;
  EXPECT_EQ(audiocore::rowBlock(ScreenRow::Output, f), RowBlock::HeadphonesOff);
  f = allClear(OutputKind::Speaker);
  f.haveHeadset = false;
  EXPECT_EQ(audiocore::rowBlock(ScreenRow::Output, f), RowBlock::NoHeadset);
  EXPECT_EQ(audiocore::rowBlock(ScreenRow::Output, allClear(OutputKind::Bluetooth)), RowBlock::None);
  f = allClear(OutputKind::Bluetooth);
  f.haveHeadset = false;  // Bluetooth chosen with none saved: the speaker can still be chosen
  EXPECT_EQ(audiocore::rowBlock(ScreenRow::Output, f), RowBlock::None);

  // Pair.
  EXPECT_EQ(audiocore::rowBlock(ScreenRow::Pair, allClear(OutputKind::Speaker)), RowBlock::None);
  f = allClear(OutputKind::Speaker);
  f.busOpen = false;
  EXPECT_EQ(audiocore::rowBlock(ScreenRow::Pair, f), RowBlock::NoBus);
  for (const bool canPair : BOTH) {
    f = allClear(OutputKind::Speaker);
    f.switchOn = false;
    f.canPair = canPair;
    EXPECT_EQ(audiocore::rowBlock(ScreenRow::Pair, f), RowBlock::HeadphonesOff) << "canPair " << canPair;
  }
  f = allClear(OutputKind::Speaker);
  f.canPair = false;
  EXPECT_EQ(audiocore::rowBlock(ScreenRow::Pair, f), RowBlock::Busy);

  // Connect Now.
  EXPECT_EQ(audiocore::rowBlock(ScreenRow::ConnectNow, allClear(OutputKind::Bluetooth)), RowBlock::None);
  f = allClear(OutputKind::Bluetooth);
  f.busOpen = false;
  EXPECT_EQ(audiocore::rowBlock(ScreenRow::ConnectNow, f), RowBlock::NoBus);
  EXPECT_EQ(audiocore::rowBlock(ScreenRow::ConnectNow, allClear(OutputKind::Speaker)), RowBlock::SpeakerChosen);
  for (const bool linkBusy : BOTH) {
    // Not busy: a Read Aloud drain gap, where the link reports idle while the session plays.
    f = allClear(OutputKind::Bluetooth);
    f.somethingPlays = true;
    f.linkBusy = linkBusy;
    EXPECT_EQ(audiocore::rowBlock(ScreenRow::ConnectNow, f), RowBlock::Playing) << "linkBusy " << linkBusy;
  }
  f = allClear(OutputKind::Bluetooth);
  f.linkBusy = true;
  EXPECT_EQ(audiocore::rowBlock(ScreenRow::ConnectNow, f), RowBlock::Busy);

  // Test Sound.
  for (const OutputKind chosen : OUTPUTS) {
    EXPECT_EQ(audiocore::rowBlock(ScreenRow::TestSound, allClear(chosen)), RowBlock::None) << outputName(chosen);
    f = allClear(chosen);
    f.busOpen = false;
    EXPECT_EQ(audiocore::rowBlock(ScreenRow::TestSound, f), RowBlock::NoBus) << outputName(chosen);
    for (const bool linkBusy : BOTH) {
      f = allClear(chosen);
      f.somethingPlays = true;
      f.linkBusy = linkBusy;
      EXPECT_EQ(audiocore::rowBlock(ScreenRow::TestSound, f), RowBlock::Playing)
          << outputName(chosen) << ", linkBusy " << linkBusy;
    }
    f = allClear(chosen);
    f.linkBusy = true;
    EXPECT_EQ(audiocore::rowBlock(ScreenRow::TestSound, f), RowBlock::Busy) << outputName(chosen);
  }
  f = allClear(OutputKind::Bluetooth);
  f.haveHeadset = false;
  EXPECT_EQ(audiocore::rowBlock(ScreenRow::TestSound, f), RowBlock::NoHeadset);
  f = allClear(OutputKind::Speaker);
  f.haveHeadset = false;  // the speaker needs no headset
  EXPECT_EQ(audiocore::rowBlock(ScreenRow::TestSound, f), RowBlock::None);

  // The switch and Forget: blocked only while a search, pick or restore runs.
  for (const ScreenRow row : {ScreenRow::Headphones, ScreenRow::Forget}) {
    for (const OutputKind chosen : OUTPUTS) {
      f = allClear(chosen);
      EXPECT_EQ(audiocore::rowBlock(row, f), RowBlock::None) << outputName(chosen);
      f.pairingBusy = true;
      EXPECT_EQ(audiocore::rowBlock(row, f), RowBlock::Busy) << outputName(chosen);
    }
  }
}

TEST(OutputRulesTest, RestoreAtBootOnce) {
  EXPECT_TRUE(audiocore::restoreAtBoot(OutputKind::Speaker, LinkState::Closed, true, false));
  EXPECT_FALSE(audiocore::restoreAtBoot(OutputKind::Bluetooth, LinkState::Closed, true, false));
  EXPECT_FALSE(audiocore::restoreAtBoot(OutputKind::Speaker, LinkState::Idle, true, false));
  EXPECT_FALSE(audiocore::restoreAtBoot(OutputKind::Speaker, LinkState::Restoring, true, false));
  for (const LinkState s : STATES) {
    const auto i = static_cast<unsigned>(s);
    EXPECT_EQ(audiocore::restoreAtBoot(OutputKind::Speaker, s, true, false), s == LinkState::Closed) << "state " << i;
    EXPECT_FALSE(audiocore::restoreAtBoot(OutputKind::Bluetooth, s, true, false)) << "state " << i;
  }
}

TEST(OutputRulesTest, RestoreAtBootOnlyAfterHeadphonesWereUsed) {
  // Headphones saved with the switch Off: a link may survive, so the speaker is set.
  EXPECT_TRUE(audiocore::restoreAtBoot(OutputKind::Speaker, LinkState::Closed, false, true));
  // Switch Off and no headphones saved: the bus stays closed.
  EXPECT_FALSE(audiocore::restoreAtBoot(OutputKind::Speaker, LinkState::Closed, false, false));
  for (const LinkState s : STATES) {
    const auto i = static_cast<unsigned>(s);
    for (const OutputKind chosen : {OutputKind::Speaker, OutputKind::Bluetooth}) {
      EXPECT_FALSE(audiocore::restoreAtBoot(chosen, s, false, false)) << outputName(chosen) << ", state " << i;
    }
  }
}

TEST(OutputRulesTest, ParkDecision) {
  // Speaker driver, mode known, no link, not connecting: nothing to park.
  EXPECT_FALSE(audiocore::parkBeforeSleep(OutputKind::Speaker, true, false, false));
  EXPECT_TRUE(audiocore::parkBeforeSleep(OutputKind::Bluetooth, true, false, false));
  EXPECT_TRUE(audiocore::parkBeforeSleep(OutputKind::Speaker, false, false, false));
  EXPECT_TRUE(audiocore::parkBeforeSleep(OutputKind::Speaker, true, true, false));
  EXPECT_TRUE(audiocore::parkBeforeSleep(OutputKind::Speaker, true, false, true));
}

TEST(OutputRulesTest, ParkStepRenewsOnSpeaker) {
  EXPECT_EQ(audiocore::parkStep(OutputKind::Speaker), ParkStep::RenewSpeaker);
  EXPECT_EQ(audiocore::parkStep(OutputKind::Bluetooth), ParkStep::SelectSpeaker);
}

}  // namespace
