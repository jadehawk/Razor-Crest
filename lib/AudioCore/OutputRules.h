#pragma once
// Decisions of the Audio Output screen, the output icons, the boot assertion and the sleep park. Pure:
// the host tests cover them; the firmware maps the results to its own types.
#include <OutputPolicy.h>

#include <cstdint>

namespace audiocore {

// The output icon in the player and the control center.
enum class OutputBadge : uint8_t {
  Speaker,
  SpeakerWorking,     // gray background: the speaker is being set up
  Headphones,         // chosen and not linked: Play connects them
  HeadphonesLinked,   // a dot: linked to the saved headphones
  HeadphonesWorking,  // gray background: being connected or searched
};

// Work the icon shows: a search or restore, a request from the Audio Output screen, or a feature's
// request while it switches modes or connects. A feature's clock check is left out: Read Aloud makes one
// after every drain gap, and each would repaint the icon twice.
inline bool badgeWorking(const LinkState state, const bool requestWorking, const bool userRequest,
                         const bool pairingBusy) {
  if (pairingBusy) return true;
  return requestWorking && (userRequest || state < LinkState::Checking);
}

inline OutputBadge outputBadge(const OutputKind chosen, const bool working, const bool linkedToSaved) {
  if (chosen == OutputKind::Speaker) return working ? OutputBadge::SpeakerWorking : OutputBadge::Speaker;
  if (working) return OutputBadge::HeadphonesWorking;
  return linkedToSaved ? OutputBadge::HeadphonesLinked : OutputBadge::Headphones;
}

enum class ScreenAction : uint8_t {
  ChooseSpeaker,
  ChooseBluetooth,
  HeadphonesOn,
  HeadphonesOff,
  Forget,
  Search,
  UsePick
};

// The one question an action asks before it acts.
enum class Ask : uint8_t {
  Nothing,
  SpeakerTakesOver,  // Off or Forget with Bluetooth as the output: Speaker is set, playback stays paused
  ForgetOnly,        // Forget with the speaker as the output
  PlaybackPauses,    // an output change pauses what plays
  SearchPauses,      // a search pauses what plays until it ends
  UseNow,            // a pick saved new headphones while the speaker is the output
};

inline Ask askBefore(const ScreenAction action, const OutputKind chosen, const bool somethingPlays) {
  const bool bluetooth = chosen == OutputKind::Bluetooth;
  switch (action) {
    case ScreenAction::HeadphonesOn:
      return Ask::Nothing;
    case ScreenAction::HeadphonesOff:
      return bluetooth ? Ask::SpeakerTakesOver : Ask::Nothing;
    case ScreenAction::Forget:
      return bluetooth ? Ask::SpeakerTakesOver : Ask::ForgetOnly;
    case ScreenAction::ChooseSpeaker:
    case ScreenAction::ChooseBluetooth:
      return somethingPlays ? Ask::PlaybackPauses : Ask::Nothing;
    case ScreenAction::Search:
      return somethingPlays ? Ask::SearchPauses : Ask::Nothing;
    case ScreenAction::UsePick:
      return Ask::UseNow;
  }
  return Ask::Nothing;
}

// What an answer does. A "no" does nothing, except that "Keep speaker" ends the search.
enum class ScreenStep : uint8_t {
  None,
  ChooseSpeaker,
  ChooseBluetooth,
  HeadphonesOn,
  HeadphonesOff,
  Forget,
  Search,
  EndPairing
};

inline ScreenStep stepFor(const ScreenAction action, const bool yes) {
  if (!yes) return action == ScreenAction::UsePick ? ScreenStep::EndPairing : ScreenStep::None;
  switch (action) {
    case ScreenAction::ChooseSpeaker:
      return ScreenStep::ChooseSpeaker;
    case ScreenAction::ChooseBluetooth:
    case ScreenAction::UsePick:
      return ScreenStep::ChooseBluetooth;
    case ScreenAction::HeadphonesOn:
      return ScreenStep::HeadphonesOn;
    case ScreenAction::HeadphonesOff:
      return ScreenStep::HeadphonesOff;
    case ScreenAction::Forget:
      return ScreenStep::Forget;
    case ScreenAction::Search:
      return ScreenStep::Search;
  }
  return ScreenStep::None;
}

// After a pick: wait while it connects, then ask about the new headphones or end the search.
enum class AfterPick : uint8_t { Wait, AskUse, EndPairing, Done };

inline AfterPick afterPick(const LinkState state, const PairPhase phase, const OutputKind chosen,
                           const bool headphonesOn, const bool haveHeadset) {
  if (state != LinkState::Pairing) return AfterPick::Done;  // a restore or a request ended the pick
  if (phase == PairPhase::Picking) return AfterPick::Wait;
  // A failed pick keeps its text until the user acts or leaves; a new search starts over.
  if (phase != PairPhase::PickSaved) return AfterPick::Done;
  // With Bluetooth chosen the new headphones are the output already.
  if (chosen == OutputKind::Bluetooth || !headphonesOn || !haveHeadset) return AfterPick::EndPairing;
  return AfterPick::AskUse;
}

enum class ScreenRow : uint8_t { Output, Headphones, Pair, ConnectNow, TestSound, Forget };
// Why a row cannot act now; None: it can.
enum class RowBlock : uint8_t { None, NoBus, Busy, HeadphonesOff, NoHeadset, SpeakerChosen, Playing };

struct ScreenFacts {
  bool busOpen = false;
  OutputKind chosen = OutputKind::Speaker;
  bool switchOn = false;  // the Bluetooth Headphones switch
  bool haveHeadset = false;
  bool somethingPlays = false;  // a feature plays or waits for its output
  bool pairingBusy = false;     // a search, pick or restore runs
  bool linkBusy = false;        // OutputLink::busy(): also a request, a lease or a stream
  bool canPair = false;         // OutputPolicy::canPair()
};

inline RowBlock rowBlock(const ScreenRow row, const ScreenFacts& f) {
  const bool bluetooth = f.chosen == OutputKind::Bluetooth;
  switch (row) {
    case ScreenRow::Headphones:
    case ScreenRow::Forget:
      return f.pairingBusy ? RowBlock::Busy : RowBlock::None;
    case ScreenRow::Output:
      if (!f.busOpen) return RowBlock::NoBus;
      if (f.pairingBusy) return RowBlock::Busy;
      if (!bluetooth && !f.switchOn) return RowBlock::HeadphonesOff;
      if (!bluetooth && !f.haveHeadset) return RowBlock::NoHeadset;
      return RowBlock::None;
    case ScreenRow::Pair:
      if (!f.busOpen) return RowBlock::NoBus;
      if (!f.switchOn) return RowBlock::HeadphonesOff;
      return f.canPair ? RowBlock::None : RowBlock::Busy;
    case ScreenRow::ConnectNow:
      if (!f.busOpen) return RowBlock::NoBus;
      if (!bluetooth) return RowBlock::SpeakerChosen;
      if (f.somethingPlays) return RowBlock::Playing;
      return f.linkBusy ? RowBlock::Busy : RowBlock::None;
    case ScreenRow::TestSound:
      if (!f.busOpen) return RowBlock::NoBus;
      if (f.somethingPlays) return RowBlock::Playing;
      if (bluetooth && !f.haveHeadset) return RowBlock::NoHeadset;
      return f.linkBusy ? RowBlock::Busy : RowBlock::None;
  }
  return RowBlock::None;
}

// Once per boot, with the speaker chosen and the bus not opened yet. Only when the headphones switch is On or
// headphones are saved: otherwise the bus stays closed. A link left by a reset just after Off or Forget then
// stays until a feature's next start, which sets speaker mode again.
inline bool restoreAtBoot(const OutputKind chosen, const LinkState state, const bool headphonesOn,
                          const bool haveHeadset) {
  return (headphonesOn || haveHeadset) && chosen == OutputKind::Speaker && state == LinkState::Closed;
}

// Before a sleep: the module may be in headset mode, linked or connecting, or in a mode unknown since a
// restart (a powered module keeps its mode across one).
inline bool parkBeforeSleep(const OutputKind driverOutput, const bool modeKnown, const bool headsetConnected,
                            const bool connecting) {
  return driverOutput == OutputKind::Bluetooth || !modeKnown || headsetConnected || connecting;
}

enum class ParkStep : uint8_t { SelectSpeaker, RenewSpeaker };
// With the driver already on the speaker, selecting it sends nothing; renewing sends the speaker pair.
inline ParkStep parkStep(const OutputKind driverOutput) {
  return driverOutput == OutputKind::Bluetooth ? ParkStep::SelectSpeaker : ParkStep::RenewSpeaker;
}

}  // namespace audiocore
