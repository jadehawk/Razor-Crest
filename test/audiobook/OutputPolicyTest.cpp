// A fake clock and a fake audio module drive OutputPolicy the way OutputLink does: tick every
// 10-50 ms, perform the returned action and report its result.
#include <OutputPolicy.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <ostream>
#include <utility>
#include <vector>

namespace {

const char* const ACTION_NAMES[] = {"None", "Open",        "SpeakerMode", "RenewSpeaker", "ConnectSaved", "Relink",
                                    "Scan", "ConnectPick", "Probe",       "PlayTone",     "SavePick"};
const char* const VERDICT_NAMES[] = {"None", "Working", "Ready", "Refused"};
const char* const CAUSE_NAMES[] = {"None",         "NoBus",        "NoHeadset",      "HeadphonesOff", "HeadsetNotFound",
                                   "NoAnswer",     "ModuleSilent", "NoClock",        "NoDmaMemory",   "AmpFailed",
                                   "WriterBusy",   "ModuleBusy",   "HeadphonesLost", "OutputStalled", "OutputChanged",
                                   "SpeakerReset", "Pairing"};
const char* const STATE_NAMES[] = {"Closed",   "Idle",  "WaitGap", "Switching", "Connecting", "Linked",
                                   "Checking", "Ready", "Lost",    "Failed",    "Pairing",    "Restoring"};
const char* const PHASE_NAMES[] = {"None", "Scanning", "ScanDone", "Picking", "PickSaved", "PickFailed"};

template <size_t N, typename E>
const char* nameIn(const char* const (&names)[N], const E value) {
  const auto i = static_cast<size_t>(value);
  return i < N ? names[i] : "?";
}

}  // namespace

namespace audiocore {

// Readable values in failure messages.
void PrintTo(const Action a, std::ostream* os) { *os << nameIn(ACTION_NAMES, a); }
void PrintTo(const Verdict v, std::ostream* os) { *os << nameIn(VERDICT_NAMES, v); }
void PrintTo(const OutputCause c, std::ostream* os) { *os << nameIn(CAUSE_NAMES, c); }
void PrintTo(const LinkState s, std::ostream* os) { *os << nameIn(STATE_NAMES, s); }
void PrintTo(const PairPhase p, std::ostream* os) { *os << nameIn(PHASE_NAMES, p); }
void PrintTo(const OutputPoll& p, std::ostream* os) {
  *os << "{" << nameIn(VERDICT_NAMES, p.verdict) << ", " << nameIn(CAUSE_NAMES, p.cause) << ", "
      << nameIn(STATE_NAMES, p.state) << ", " << static_cast<unsigned>(p.secondsLeft) << " s}";
}

}  // namespace audiocore

namespace {

using audiocore::Action;
using audiocore::AudioUser;
using audiocore::Choice;
using audiocore::CmdResult;
using audiocore::LinkEnd;
using audiocore::LinkState;
using audiocore::ModuleFacts;
using audiocore::ModuleLink;
using audiocore::OutputCause;
using audiocore::OutputKind;
using audiocore::OutputPolicy;
using audiocore::OutputPoll;
using audiocore::PairPhase;
using audiocore::ProbeResult;
using audiocore::RequestKind;
using audiocore::Verdict;

constexpr uint32_t START_MS = 1000000;
constexpr uint32_t CAP_MS = OutputPolicy::REQUEST_CAP_MS;
constexpr uint32_t RETRY_MS = OutputPolicy::CHECK_RETRY_MS;
constexpr uint32_t CONNECT_GUARD_MS = OutputPolicy::CONNECT_MS + OutputPolicy::CONNECT_SLACK_MS;
constexpr uint32_t STALL_LIMIT_MS = OutputPolicy::STALL_MS;
constexpr uint32_t SETTLE_GUARD_MS = OutputPolicy::RESTORE_SETTLE_MS;

constexpr AudioUser USERS[] = {AudioUser::None, AudioUser::Audiobook, AudioUser::ReadAloud, AudioUser::ReadAlong};
constexpr RequestKind KINDS[] = {RequestKind::Start, RequestKind::Play, RequestKind::Continue};

// Signed difference, as the policy compares times.
bool earlier(const uint32_t a, const uint32_t b) { return static_cast<int32_t>(a - b) < 0; }

// Whole seconds left of a request made at `start`, rounded up.
uint8_t secondsLeftAt(const uint32_t start, const uint32_t now) {
  const uint32_t used = now - start;
  return used >= CAP_MS ? 0 : static_cast<uint8_t>((CAP_MS - used + 999) / 1000);
}

bool isHeadsetCommand(const Action a) {
  return a == Action::ConnectSaved || a == Action::Relink || a == Action::Scan || a == Action::ConnectPick;
}

// Fixed-seed 32-bit xorshift: every run sees the same sequence.
class XorShift {
 public:
  explicit XorShift(const uint32_t seed) : state(seed) {}
  uint32_t next() {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
  }
  uint32_t below(const uint32_t n) { return next() % n; }
  bool percent(const uint32_t p) { return below(100) < p; }

 private:
  uint32_t state;
};

::testing::AssertionResult isRefused(const OutputPoll& p, const OutputCause cause) {
  if (p.verdict == Verdict::Refused && p.cause == cause) return ::testing::AssertionSuccess();
  return ::testing::AssertionFailure() << "poll is " << ::testing::PrintToString(p) << ", expected Refused("
                                       << ::testing::PrintToString(cause) << ")";
}

::testing::AssertionResult hasVerdict(const OutputPoll& p, const Verdict verdict) {
  if (p.verdict == verdict) return ::testing::AssertionSuccess();
  return ::testing::AssertionFailure() << "poll is " << ::testing::PrintToString(p) << ", expected "
                                       << ::testing::PrintToString(verdict);
}

bool samePoll(const OutputPoll& a, const OutputPoll& b) {
  return a.verdict == b.verdict && a.cause == b.cause && a.state == b.state && a.secondsLeft == b.secondsLeft;
}

// The fake audio module and the main-loop driver. tick() moves the clock, applies the module's
// scheduled changes, ticks the policy, then performs the action and reports its result unless
// `manual` is set.
class Rig {
 public:
  explicit Rig(const uint32_t seed = 0x9E3779B9u) : cadence(seed) { results.fill(CmdResult::Queued); }

  OutputPolicy policy;
  Choice choice;
  ModuleFacts facts;
  uint32_t now = START_MS;

  // Module behaviour.
  std::array<CmdResult, 11> results;  // per Action
  bool sendCommands = true;           // a queued command goes out on the next tick
  uint32_t drainMs = 700;             // until the queue is empty and the mode known
  uint32_t settleMs = 500;            // after the drain, until the mode is settled
  uint32_t connectMs = 2000;          // after the drain, until the connect result
  uint32_t musicMs = 300;             // after the link, until the headset is ready
  uint32_t scanMs = 5000;             // after the drain, until the scan ends
  bool connectAnswers = true;
  bool connectWorks = true;
  LinkEnd connectEnd = LinkEnd::Timeout;
  bool musicStarts = true;
  bool pickWorks = true;
  bool ackSave = true;
  std::vector<ProbeResult> probes;  // the next probe results, in order
  ProbeResult probeDefault = ProbeResult::Ok;
  bool manual = false;
  XorShift* chaos = nullptr;  // random command, probe and connect results

  struct Done {
    Action action;
    uint32_t at;
  };
  std::vector<Done> done;  // every action tick() returned
  ModuleFacts lastFacts;   // the facts the last tick saw
  uint32_t headsetReadyAt = 0;

  // Presets.
  void speakerSettled() {
    choice.output = OutputKind::Speaker;
    facts.open = true;
    facts.halOutput = OutputKind::Speaker;
    facts.modeKnown = true;
    facts.modeSettled = true;
  }
  // Bluetooth chosen; the module still in speaker mode, no link.
  void bluetoothUnlinked() {
    speakerSettled();
    choice.output = OutputKind::Bluetooth;
    choice.haveHeadset = true;
  }
  // Bluetooth chosen; linked to the saved headset with the music started.
  void bluetoothLinked() {
    bluetoothUnlinked();
    facts.halOutput = OutputKind::Bluetooth;
    facts.link = ModuleLink::Connected;
    relinkByModule();
  }
  // Bluetooth chosen; the module retries the saved headset by itself.
  void bluetoothRetrying() {
    bluetoothUnlinked();
    facts.halOutput = OutputKind::Bluetooth;
    facts.link = ModuleLink::Connecting;
  }

  // Module events.
  void loseHeadset() {
    if (facts.headsetConnected) facts.linkDrops++;
    facts.headsetConnected = false;
    facts.headsetReady = false;
    facts.clockConfirmed = false;
  }
  void dropLink() {
    loseHeadset();
    facts.link = ModuleLink::None;
  }
  void relinkByModule() {
    facts.link = ModuleLink::Connected;
    facts.linkEnd = LinkEnd::None;
    facts.headsetConnected = true;
    facts.headsetReady = true;
    facts.linkedToSaved = true;
    facts.linkedToPick = false;
  }
  void toggleStream() {
    if (facts.streaming) {
      facts.streaming = false;
      facts.stallMs = 0;
      policy.onStreamStopped(now);
    } else if (policy.leaseHeld()) {
      facts.streaming = true;
    }
  }
  // A scripted change of the facts at an absolute time.
  void at(const uint32_t when, std::function<void()> change) { events.push_back({when, false, std::move(change)}); }

  // Driver.
  OutputPoll request(const AudioUser who, const RequestKind kind) {
    return policy.request(who, kind, choice, facts, now);
  }
  OutputPoll poll(const AudioUser who) const { return policy.poll(who, now); }

  Action tick(const uint32_t dt) {
    now += dt;
    applyDue();
    lastFacts = facts;
    const Action a = policy.tick(choice, facts, now);
    if (a != Action::None) done.push_back({a, now});
    if (!manual) perform(a);
    return a;
  }
  Action tickTo(const uint32_t when) { return tick(when - now); }
  Action step() { return tick(10 + cadence.below(41)); }
  void run(const uint32_t ms) {
    const uint32_t end = now + ms;
    while (earlier(now, end)) step();
  }
  // Steps until `stop` holds; false when `maxMs` passed first.
  bool runUntil(const std::function<bool()>& stop, const uint32_t maxMs) {
    const uint32_t end = now + maxMs;
    while (earlier(now, end)) {
      step();
      if (stop()) return true;
    }
    return false;
  }
  bool settle(const AudioUser who, const uint32_t maxMs = 60000) {
    return runUntil([this, who] { return poll(who).verdict != Verdict::Working; }, maxMs);
  }
  // A feature request that ends Ready.
  bool lease(const AudioUser who, const RequestKind kind = RequestKind::Play) {
    request(who, kind);
    return settle(who) && poll(who).verdict == Verdict::Ready && policy.leaseHeld();
  }

  size_t mark() const { return done.size(); }
  std::vector<Action> actions(const size_t from = 0) const {
    std::vector<Action> out;
    for (size_t i = from; i < done.size(); i++) out.push_back(done[i].action);
    return out;
  }
  size_t count(const Action a, const size_t from = 0) const {
    size_t n = 0;
    for (size_t i = from; i < done.size(); i++) n += done[i].action == a ? 1 : 0;
    return n;
  }
  // When the first `a` at or after `from` was returned; 0 when none was.
  uint32_t timeOf(const Action a, const size_t from = 0) const {
    for (size_t i = from; i < done.size(); i++) {
      if (done[i].action == a) return done[i].at;
    }
    return 0;
  }

 private:
  struct Event {
    uint32_t at;
    bool command;
    std::function<void()> apply;
  };
  std::vector<Event> events;
  XorShift cadence;

  void moduleAfter(const uint32_t delay, std::function<void()> change) {
    events.push_back({now + delay, true, std::move(change)});
  }
  void applyDue() {
    for (;;) {
      size_t next = events.size();
      for (size_t i = 0; i < events.size(); i++) {
        if (earlier(now, events[i].at)) continue;
        if (next == events.size() || earlier(events[i].at, events[next].at)) next = i;
      }
      if (next == events.size()) return;
      const std::function<void()> change = std::move(events[next].apply);
      events.erase(events.begin() + static_cast<std::ptrdiff_t>(next));
      change();
    }
  }

  CmdResult resultOf(const Action a) {
    if (chaos) {
      const uint32_t roll = chaos->below(100);
      if (a == Action::Open) return roll < 95 ? CmdResult::Queued : CmdResult::Refused;
      return roll < 90 ? CmdResult::Queued : (roll < 95 ? CmdResult::NotNeeded : CmdResult::Refused);
    }
    return results[static_cast<size_t>(a)];
  }
  ProbeResult nextProbe() {
    if (chaos) {
      const uint32_t roll = chaos->below(100);
      if (roll < 75) return ProbeResult::Ok;
      if (roll < 92) return ProbeResult::NoClock;
      return roll < 96 ? ProbeResult::NoChannel : ProbeResult::WriterBusy;
    }
    if (probes.empty()) return probeDefault;
    const ProbeResult r = probes.front();
    probes.erase(probes.begin());
    return r;
  }

  void perform(const Action a) {
    switch (a) {
      case Action::None:
        return;
      case Action::Open: {
        const CmdResult r = resultOf(a);
        if (r == CmdResult::Queued) {
          // After begin() the mode is unknown.
          facts.open = true;
          facts.halOutput = OutputKind::Speaker;
          facts.modeKnown = false;
          facts.modeSettled = false;
        }
        policy.onCommand(a, r, now);
        return;
      }
      case Action::Probe: {
        const ProbeResult r = nextProbe();
        facts.clockConfirmed = r == ProbeResult::Ok;
        policy.onProbe(r, now);
        return;
      }
      case Action::PlayTone:
        policy.onTone(OutputCause::None, now);
        return;
      case Action::SavePick:
        if (!ackSave || (chaos && chaos->percent(10))) return;
        choice.haveHeadset = true;
        facts.linkedToSaved = facts.linkedToPick;
        policy.onPickSaved(now);
        return;
      default: {
        const CmdResult r = resultOf(a);
        if (r == CmdResult::Queued) queueCommand(a);
        policy.onCommand(a, r, now);
        return;
      }
    }
  }

  // The module follows the latest command: steps still pending from an earlier one are dropped.
  void queueCommand(const Action a) {
    events.erase(std::remove_if(events.begin(), events.end(), [](const Event& e) { return e.command; }), events.end());
    const bool toSpeaker = a == Action::SpeakerMode || a == Action::RenewSpeaker;
    const bool connects = a == Action::ConnectSaved || a == Action::Relink || a == Action::ConnectPick;
    const OutputKind target = toSpeaker ? OutputKind::Speaker : OutputKind::Bluetooth;
    if (facts.halOutput != target || a == Action::RenewSpeaker || a == Action::Relink) {
      facts.modeKnown = false;
      facts.modeSettled = false;
    }
    facts.halOutput = target;
    facts.commandsQueued = true;
    facts.clockConfirmed = false;
    if (a == Action::Relink) loseHeadset();
    if (connects) {
      facts.link = ModuleLink::Connecting;
      facts.linkEnd = LinkEnd::None;
      facts.busy = true;
    }
    if (a == Action::Scan) {
      facts.link = ModuleLink::Scanning;
      facts.linkEnd = LinkEnd::None;
      facts.busy = true;
    }
    if (!sendCommands) return;
    moduleAfter(1, [this, toSpeaker] {
      facts.commandsSent++;
      if (toSpeaker && facts.headsetConnected) dropLink();
    });
    moduleAfter(drainMs, [this] {
      facts.commandsQueued = false;
      facts.modeKnown = true;
    });
    moduleAfter(drainMs + settleMs, [this] { facts.modeSettled = true; });
    if (connects) {
      const bool pick = a == Action::ConnectPick;
      moduleAfter(drainMs + connectMs, [this, pick] { finishConnect(pick); });
    }
    if (a == Action::Scan) {
      moduleAfter(drainMs + scanMs, [this] {
        facts.busy = false;
        facts.link = facts.headsetConnected ? ModuleLink::Connected : ModuleLink::None;
      });
    }
  }

  void finishConnect(const bool pick) {
    const bool answers = chaos ? chaos->percent(95) : connectAnswers;
    if (!answers) return;
    facts.busy = false;
    const bool works = chaos ? chaos->percent(85) : (pick ? pickWorks : connectWorks);
    if (!works) {
      facts.link = ModuleLink::Failed;
      facts.linkEnd = connectEnd;
      return;
    }
    facts.link = ModuleLink::Connected;
    facts.linkEnd = LinkEnd::None;
    facts.headsetConnected = true;
    facts.linkedToSaved = !pick;
    facts.linkedToPick = pick;
    if (musicStarts) {
      moduleAfter(musicMs, [this] {
        if (!facts.headsetConnected) return;
        facts.headsetReady = true;
        headsetReadyAt = now;
      });
    }
  }
};

void randomizeFacts(ModuleFacts& f, XorShift& rng) {
  f.open = rng.percent(80);
  f.halOutput = rng.percent(50) ? OutputKind::Speaker : OutputKind::Bluetooth;
  f.modeKnown = rng.percent(70);
  f.modeSettled = f.modeKnown && rng.percent(70);
  f.commandsQueued = rng.percent(30);
  f.commandsSent += rng.below(3);
  f.link = static_cast<ModuleLink>(rng.below(5));
  f.linkEnd = static_cast<LinkEnd>(rng.below(3));
  const bool connected = rng.percent(50);
  if (f.headsetConnected && !connected) f.linkDrops++;
  f.headsetConnected = connected;
  f.headsetReady = connected && rng.percent(70);
  f.linkedToSaved = rng.percent(70);
  f.linkedToPick = rng.percent(30);
  f.busy = rng.percent(30);
  f.clockConfirmed = rng.percent(50);
  f.rxBytes += rng.below(40);
  f.streaming = rng.percent(30);
  f.stallMs = f.streaming ? rng.below(3000) : 0;
}

// Scans, picks a headset and saves it.
bool searchAndPick(Rig& r) {
  if (!r.policy.startScan(r.choice, r.facts, r.now)) return false;
  if (!r.runUntil([&r] { return r.policy.pairPhase() == PairPhase::ScanDone; }, 30000)) return false;
  if (!r.policy.startPick(r.choice, r.facts, r.now)) return false;
  return r.runUntil([&r] { return r.policy.pairPhase() == PairPhase::PickSaved; }, 30000);
}

TEST(OutputPolicyTest, NoHeadsetRefusedAtOnce) {
  Rig r;
  r.bluetoothUnlinked();
  r.choice.haveHeadset = false;
  EXPECT_EQ(OutputPolicy::refusalAtOnce(r.choice), OutputCause::NoHeadset);
  const LinkState before = r.policy.state();
  for (const AudioUser who : USERS) {
    for (const RequestKind kind : KINDS) {
      EXPECT_TRUE(isRefused(r.request(who, kind), OutputCause::NoHeadset));
      EXPECT_EQ(r.policy.state(), before);
      EXPECT_FALSE(r.policy.hasRequest());
      EXPECT_TRUE(hasVerdict(r.poll(who), Verdict::None));
    }
  }
  // Nothing was recorded, so whatever the module reports there is nothing to do.
  XorShift rng(0x1B873593u);
  for (int i = 0; i < 200; i++) {
    randomizeFacts(r.facts, rng);
    EXPECT_EQ(r.step(), Action::None) << "tick " << i;
  }
  EXPECT_TRUE(r.done.empty());

  // The refusal comes before the one-request-at-a-time check.
  Rig busy;
  busy.speakerSettled();
  ASSERT_TRUE(busy.lease(AudioUser::Audiobook));
  busy.choice.output = OutputKind::Bluetooth;
  busy.choice.haveHeadset = false;
  EXPECT_TRUE(isRefused(busy.request(AudioUser::ReadAloud, RequestKind::Play), OutputCause::NoHeadset));
  EXPECT_EQ(busy.policy.state(), LinkState::Ready);
}

TEST(OutputPolicyTest, OffGateBluetoothChosen) {
  XorShift rng(0x0FF6A7E2u);
  Rig r(0x2F6B1C3Du);
  r.chaos = &rng;
  r.bluetoothUnlinked();
  int offMidRequest = 0;
  int offMidLease = 0;
  int offMidPairing = 0;
  bool offUnseen = false;  // headphones turned Off and no tick has seen it yet
  for (int i = 0; i < 10000; i++) {
    const bool on = r.choice.headphonesOn;
    const uint32_t roll = rng.below(1000);
    if (roll < 6) {
      if (on) {
        r.choice.headphonesOn = false;
        offUnseen = true;
      }
      continue;
    }
    if (!on && roll < 36) {
      r.choice.headphonesOn = true;
      offUnseen = false;
      continue;
    }
    if (roll < 66) {
      const LinkState before = r.policy.state();
      const AudioUser who = USERS[rng.below(4)];
      const OutputPoll p = r.request(who, KINDS[rng.below(3)]);
      if (!on) {
        EXPECT_TRUE(isRefused(p, OutputCause::HeadphonesOff)) << "step " << i;
        EXPECT_EQ(r.policy.state(), before) << "step " << i;
      }
      continue;
    }
    if (roll < 81) {
      const bool started = r.policy.startScan(r.choice, r.facts, r.now);
      if (!on) {
        EXPECT_FALSE(started) << "step " << i;
      }
      if (started && rng.percent(25)) {
        r.choice.headphonesOn = false;
        offUnseen = true;
      }
      continue;
    }
    if (roll < 96) {
      const bool started = r.policy.startPick(r.choice, r.facts, r.now);
      if (!on) {
        EXPECT_FALSE(started) << "step " << i;
      }
      if (started && rng.percent(25)) {
        r.choice.headphonesOn = false;
        offUnseen = true;
      }
      continue;
    }
    if (roll < 101) {
      r.policy.endPairing(r.now);
      continue;
    }
    if (roll < 106) {
      r.policy.cancel(USERS[rng.below(4)], r.now);
      continue;
    }
    if (roll < 109) {
      r.dropLink();
      continue;
    }
    if (roll < 114) {
      if (r.facts.halOutput == OutputKind::Bluetooth) r.relinkByModule();
      continue;
    }
    if (roll < 129) {
      r.toggleStream();
      continue;
    }
    if (roll < 131) {
      if (r.policy.leaseHeld()) r.policy.onStreamFailed(OutputCause::AmpFailed, r.now);
      continue;
    }
    if (roll < 136) {
      r.facts.clockConfirmed = false;
      continue;
    }
    if (!on) {
      EXPECT_FALSE(r.policy.canPair(r.choice, r.facts)) << "step " << i;
    }

    const bool firstOff = offUnseen;
    offUnseen = false;
    const bool lease = r.policy.leaseHeld();
    const AudioUser who = r.policy.hasRequest() ? r.policy.requester() : AudioUser::None;
    // A request near its cap may end with the cap's cause instead.
    const bool working = r.policy.working() && r.poll(who).secondsLeft >= 2;
    const bool pairing = r.policy.state() == LinkState::Pairing;
    const Action a = r.step();
    if (on) continue;
    EXPECT_FALSE(isHeadsetCommand(a)) << ::testing::PrintToString(a) << " while Off, step " << i;
    if (!firstOff) continue;
    if (lease || working) {
      EXPECT_TRUE(isRefused(r.poll(who), OutputCause::HeadphonesOff)) << "first Off tick, step " << i;
      (lease ? offMidLease : offMidRequest)++;
    }
    if (pairing) {
      EXPECT_NE(r.policy.state(), LinkState::Pairing) << "first Off tick, step " << i;
      offMidPairing++;
    }
  }
  // The walk reached every case it is meant to check.
  EXPECT_GT(offMidRequest, 0);
  EXPECT_GT(offMidLease, 0);
  EXPECT_GT(offMidPairing, 0);
}

TEST(OutputPolicyTest, SpeakerStartRenewsOncePlayDoesNot) {
  Rig start;
  start.speakerSettled();
  start.request(AudioUser::Audiobook, RequestKind::Start);
  ASSERT_TRUE(start.settle(AudioUser::Audiobook));
  EXPECT_TRUE(hasVerdict(start.poll(AudioUser::Audiobook), Verdict::Ready));
  EXPECT_EQ(start.actions(), (std::vector<Action>{Action::RenewSpeaker, Action::Probe}));

  Rig play;
  play.speakerSettled();
  play.request(AudioUser::Audiobook, RequestKind::Play);
  ASSERT_TRUE(play.settle(AudioUser::Audiobook));
  EXPECT_TRUE(hasVerdict(play.poll(AudioUser::Audiobook), Verdict::Ready));
  EXPECT_EQ(play.actions(), (std::vector<Action>{Action::Probe}));
}

TEST(OutputPolicyTest, SpeakerUnknownModeIsSet) {
  Rig r;
  r.speakerSettled();
  r.facts.modeKnown = false;
  r.facts.modeSettled = false;
  r.request(AudioUser::Audiobook, RequestKind::Play);
  ASSERT_TRUE(r.settle(AudioUser::Audiobook));
  EXPECT_TRUE(hasVerdict(r.poll(AudioUser::Audiobook), Verdict::Ready));
  EXPECT_EQ(r.actions(), (std::vector<Action>{Action::RenewSpeaker, Action::Probe}));
}

TEST(OutputPolicyTest, SpeakerSettlingIsNotResent) {
  Rig r;
  r.speakerSettled();
  r.facts.modeSettled = false;  // speaker mode was set less than 0.5 s ago
  const uint32_t settledAt = r.now + 400;
  r.at(settledAt, [&r] { r.facts.modeSettled = true; });
  r.request(AudioUser::Audiobook, RequestKind::Play);
  EXPECT_EQ(r.policy.state(), LinkState::Switching);
  while (earlier(r.now + 50, settledAt)) {
    EXPECT_EQ(r.step(), Action::None);
    EXPECT_EQ(r.policy.state(), LinkState::Switching);
    EXPECT_EQ(r.poll(AudioUser::Audiobook).state, LinkState::Switching);
  }
  ASSERT_TRUE(r.settle(AudioUser::Audiobook));
  EXPECT_TRUE(hasVerdict(r.poll(AudioUser::Audiobook), Verdict::Ready));
  EXPECT_EQ(r.actions(), (std::vector<Action>{Action::Probe}));
  EXPECT_FALSE(earlier(r.timeOf(Action::Probe), settledAt));
}

TEST(OutputPolicyTest, SpeakerLadderBounds) {
  Rig r;
  r.speakerSettled();
  r.probeDefault = ProbeResult::NoClock;
  r.request(AudioUser::Audiobook, RequestKind::Play);
  ASSERT_TRUE(r.settle(AudioUser::Audiobook));
  EXPECT_TRUE(isRefused(r.poll(AudioUser::Audiobook), OutputCause::NoClock));
  r.run(5000);
  EXPECT_EQ(r.actions(), (std::vector<Action>{Action::Probe, Action::RenewSpeaker, Action::Probe, Action::Probe}));
}

TEST(OutputPolicyTest, ConfirmedClockSkipsProbe) {
  Rig r;
  r.speakerSettled();
  r.facts.clockConfirmed = true;
  r.request(AudioUser::Audiobook, RequestKind::Play);
  ASSERT_TRUE(r.settle(AudioUser::Audiobook, 2000));
  EXPECT_TRUE(hasVerdict(r.poll(AudioUser::Audiobook), Verdict::Ready));
  EXPECT_TRUE(r.done.empty());
}

TEST(OutputPolicyTest, OneConnectPerRequest) {
  Rig r;
  r.bluetoothUnlinked();
  r.connectAnswers = false;
  r.request(AudioUser::Audiobook, RequestKind::Play);
  ASSERT_TRUE(r.runUntil([&r] { return r.count(Action::ConnectSaved) == 1; }, 1000));
  // The module's RECONNECT and CONNECTING lines: bytes arrive while the link stays Connecting.
  const uint32_t sentAt = r.timeOf(Action::ConnectSaved);
  for (uint32_t t = 500; t <= 14000; t += 500) {
    r.at(sentAt + t, [&r] {
      r.facts.rxBytes += 24;
      r.facts.link = ModuleLink::Connecting;
    });
  }
  while (earlier(r.now, sentAt + 14000)) {
    r.step();
    ASSERT_TRUE(hasVerdict(r.poll(AudioUser::Audiobook), Verdict::Working)) << r.now - sentAt << " ms";
  }
  EXPECT_EQ(r.policy.state(), LinkState::Connecting);
  EXPECT_EQ(r.actions(), (std::vector<Action>{Action::ConnectSaved}));
}

TEST(OutputPolicyTest, ModuleRetryGetsOneConnect) {
  // The module's retry ends at 5 s: one connect of ours, which fails, and no second.
  Rig early;
  early.bluetoothRetrying();
  early.connectWorks = false;
  const uint32_t t0 = early.now;
  early.at(t0 + 5000, [&early] { early.facts.link = ModuleLink::None; });
  early.request(AudioUser::Audiobook, RequestKind::Play);
  while (earlier(early.now + 50, t0 + 5000)) {
    EXPECT_EQ(early.step(), Action::None);
    EXPECT_TRUE(hasVerdict(early.poll(AudioUser::Audiobook), Verdict::Working));
  }
  ASSERT_TRUE(early.settle(AudioUser::Audiobook));
  EXPECT_TRUE(hasVerdict(early.poll(AudioUser::Audiobook), Verdict::Refused));
  early.run(10000);
  EXPECT_EQ(early.actions(), (std::vector<Action>{Action::ConnectSaved}));
  EXPECT_FALSE(earlier(early.timeOf(Action::ConnectSaved), t0 + 5000));

  // The retry ends at 30 s: no connect of ours.
  Rig late;
  late.bluetoothRetrying();
  late.at(late.now + 30000, [&late] { late.facts.link = ModuleLink::None; });
  late.request(AudioUser::Audiobook, RequestKind::Play);
  ASSERT_TRUE(late.settle(AudioUser::Audiobook));
  EXPECT_TRUE(hasVerdict(late.poll(AudioUser::Audiobook), Verdict::Refused));
  late.run(10000);
  EXPECT_EQ(late.count(Action::ConnectSaved), 0u);

  // The retry ends with less than one connect's worst case left of the budget: no connect of
  // ours. The request waited 20 s behind a restore, so its budget started before Connecting.
  Rig tight;
  tight.bluetoothRetrying();
  tight.facts.link = ModuleLink::Scanning;  // a search still runs
  tight.facts.busy = true;
  tight.policy.beginRestore(tight.now);
  const uint32_t t1 = tight.now;
  EXPECT_TRUE(hasVerdict(tight.request(AudioUser::Audiobook, RequestKind::Play), Verdict::Working));
  tight.at(t1 + 20000, [&tight] {
    tight.facts.busy = false;
    tight.facts.link = ModuleLink::Connecting;
  });
  tight.at(t1 + 30000, [&tight] { tight.facts.link = ModuleLink::None; });
  ASSERT_TRUE(tight.settle(AudioUser::Audiobook));
  EXPECT_TRUE(hasVerdict(tight.poll(AudioUser::Audiobook), Verdict::Refused));
  EXPECT_FALSE(earlier(tight.now, t1 + 30000)) << "the request ended before the retry did";
  tight.run(5000);
  EXPECT_EQ(tight.count(Action::ConnectSaved), 0u);
}

TEST(OutputPolicyTest, ConnectTimeoutLineIsHeadsetNotFound) {
  Rig r;
  r.bluetoothUnlinked();
  r.connectWorks = false;
  r.connectEnd = LinkEnd::Timeout;
  r.request(AudioUser::Audiobook, RequestKind::Play);
  ASSERT_TRUE(r.settle(AudioUser::Audiobook));
  EXPECT_TRUE(isRefused(r.poll(AudioUser::Audiobook), OutputCause::HeadsetNotFound));
  EXPECT_EQ(r.actions(), (std::vector<Action>{Action::ConnectSaved}));
}

TEST(OutputPolicyTest, NoReplyWithBytesIsNoAnswer) {
  Rig r;
  r.bluetoothUnlinked();
  r.connectWorks = false;
  r.connectEnd = LinkEnd::NoReply;
  r.at(r.now + 200, [&r] { r.facts.rxBytes += 40; });
  r.request(AudioUser::Audiobook, RequestKind::Play);
  ASSERT_TRUE(r.settle(AudioUser::Audiobook));
  EXPECT_TRUE(isRefused(r.poll(AudioUser::Audiobook), OutputCause::NoAnswer));
}

TEST(OutputPolicyTest, NoReplyWithoutBytesIsModuleSilent) {
  Rig r;
  r.bluetoothUnlinked();
  r.facts.rxBytes = 500;  // bytes from before the request do not count
  r.connectWorks = false;
  r.connectEnd = LinkEnd::NoReply;
  r.request(AudioUser::Audiobook, RequestKind::Play);
  ASSERT_TRUE(r.settle(AudioUser::Audiobook));
  EXPECT_TRUE(isRefused(r.poll(AudioUser::Audiobook), OutputCause::ModuleSilent));
}

TEST(OutputPolicyTest, PolicyGuardsConnectWithoutHal) {
  Rig r;
  r.bluetoothUnlinked();
  r.connectAnswers = false;  // HalAudio's own timeout never fires
  r.request(AudioUser::Audiobook, RequestKind::Play);
  ASSERT_TRUE(r.runUntil([&r] { return r.policy.state() == LinkState::Connecting; }, 5000));
  const uint32_t since = r.now;
  while (earlier(r.now + 50, since + CONNECT_GUARD_MS - 1)) {
    r.step();
    ASSERT_TRUE(hasVerdict(r.poll(AudioUser::Audiobook), Verdict::Working)) << r.now - since << " ms";
  }
  r.tickTo(since + CONNECT_GUARD_MS - 1);
  EXPECT_TRUE(hasVerdict(r.poll(AudioUser::Audiobook), Verdict::Working));
  while (earlier(r.now, since + CONNECT_GUARD_MS + 100)) r.tick(25);
  const OutputPoll p = r.poll(AudioUser::Audiobook);
  EXPECT_TRUE(isRefused(p, OutputCause::ModuleSilent) || isRefused(p, OutputCause::NoAnswer))
      << ::testing::PrintToString(p);
  EXPECT_EQ(r.count(Action::ConnectSaved), 1u);
}

TEST(OutputPolicyTest, RequestCapIsExact) {
  Rig r;
  r.bluetoothLinked();
  r.facts.headsetReady = false;  // the music start never makes the headset ready
  EXPECT_EQ(CAP_MS, 45000u);
  const uint32_t start = r.now;
  const OutputPoll first = r.request(AudioUser::Audiobook, RequestKind::Play);
  EXPECT_TRUE(hasVerdict(first, Verdict::Working));
  EXPECT_EQ(first.secondsLeft, 45);
  uint8_t last = first.secondsLeft;
  while (earlier(r.now + 50, start + CAP_MS - 1)) {
    r.step();
    const OutputPoll p = r.poll(AudioUser::Audiobook);
    ASSERT_TRUE(hasVerdict(p, Verdict::Working)) << r.now - start << " ms";
    EXPECT_EQ(p.state, LinkState::Linked);
    EXPECT_LE(p.secondsLeft, last);
    EXPECT_EQ(p.secondsLeft, secondsLeftAt(start, r.now));
    last = p.secondsLeft;
  }
  r.tickTo(start + CAP_MS - 1);
  EXPECT_TRUE(hasVerdict(r.poll(AudioUser::Audiobook), Verdict::Working));
  EXPECT_EQ(r.poll(AudioUser::Audiobook).secondsLeft, 1);
  r.tickTo(start + CAP_MS);
  EXPECT_TRUE(isRefused(r.poll(AudioUser::Audiobook), OutputCause::NoClock));
  EXPECT_EQ(r.poll(AudioUser::Audiobook).secondsLeft, 0);
  EXPECT_TRUE(r.done.empty());
}

TEST(OutputPolicyTest, RelinkOnlyIfItFits) {
  // Linked and ready about 3 s into the request: the failed checks earn one re-link.
  Rig fits;
  fits.bluetoothUnlinked();
  fits.probeDefault = ProbeResult::NoClock;
  fits.request(AudioUser::Audiobook, RequestKind::Play);
  ASSERT_TRUE(fits.settle(AudioUser::Audiobook));
  EXPECT_TRUE(isRefused(fits.poll(AudioUser::Audiobook), OutputCause::NoClock));
  EXPECT_EQ(fits.count(Action::Relink), 1u);
  EXPECT_EQ(fits.count(Action::ConnectSaved), 1u);

  // Ready only at 25 s: a re-link no longer fits in the budget.
  Rig late;
  late.bluetoothLinked();
  late.facts.headsetReady = false;
  late.probeDefault = ProbeResult::NoClock;
  late.at(late.now + 25000, [&late] { late.facts.headsetReady = true; });
  late.request(AudioUser::Audiobook, RequestKind::Play);
  ASSERT_TRUE(late.settle(AudioUser::Audiobook));
  EXPECT_TRUE(isRefused(late.poll(AudioUser::Audiobook), OutputCause::NoClock));
  EXPECT_EQ(late.actions(), (std::vector<Action>{Action::Probe, Action::Probe}));
}

TEST(OutputPolicyTest, NoConnectAfterFailedRelink) {
  // Linked and ready at the request, so no connect of ours before the re-link. The re-link's connect
  // fails early with budget left: no further connect of ours follows.
  Rig r;
  r.bluetoothLinked();
  r.probeDefault = ProbeResult::NoClock;
  r.connectWorks = false;
  r.connectMs = 500;
  r.request(AudioUser::Audiobook, RequestKind::Play);
  ASSERT_TRUE(r.settle(AudioUser::Audiobook));
  EXPECT_EQ(r.poll(AudioUser::Audiobook).verdict, Verdict::Refused);
  EXPECT_EQ(r.actions(), (std::vector<Action>{Action::Probe, Action::Probe, Action::Relink}));
  EXPECT_EQ(r.count(Action::ConnectSaved), 0u);
}

TEST(OutputPolicyTest, CheckWaitsAfterRelink) {
  Rig r;
  r.bluetoothUnlinked();
  r.probes = {ProbeResult::NoClock, ProbeResult::NoClock, ProbeResult::Ok};
  r.request(AudioUser::Audiobook, RequestKind::Play);
  ASSERT_TRUE(r.settle(AudioUser::Audiobook));
  EXPECT_TRUE(hasVerdict(r.poll(AudioUser::Audiobook), Verdict::Ready));
  ASSERT_EQ(r.actions(),
            (std::vector<Action>{Action::ConnectSaved, Action::Probe, Action::Probe, Action::Relink, Action::Probe}));
  const uint32_t readyAgain = r.headsetReadyAt;  // the re-link's music start
  const uint32_t probeAt = r.done[4].at;
  EXPECT_TRUE(earlier(r.done[3].at, readyAgain));
  EXPECT_GE(probeAt - readyAgain, RETRY_MS);
}

TEST(OutputPolicyTest, ContinueNeverConnectsOrRelinks) {
  // An unbroken link whose checks fail: no re-link.
  Rig r;
  r.bluetoothLinked();
  ASSERT_TRUE(r.lease(AudioUser::Audiobook));
  r.policy.onStreamStopped(r.now);
  r.facts.clockConfirmed = false;
  r.probeDefault = ProbeResult::NoClock;
  const size_t from = r.mark();
  EXPECT_FALSE(hasVerdict(r.request(AudioUser::Audiobook, RequestKind::Continue), Verdict::Refused));
  ASSERT_TRUE(r.settle(AudioUser::Audiobook));
  EXPECT_TRUE(isRefused(r.poll(AudioUser::Audiobook), OutputCause::NoClock));
  r.run(5000);
  EXPECT_EQ(r.actions(from), (std::vector<Action>{Action::Probe, Action::Probe}));

  // Not linked: refused at once, nothing sent.
  Rig gone;
  gone.bluetoothLinked();
  ASSERT_TRUE(gone.lease(AudioUser::Audiobook));
  gone.policy.onStreamStopped(gone.now);
  gone.dropLink();
  const size_t goneFrom = gone.mark();
  EXPECT_TRUE(isRefused(gone.request(AudioUser::Audiobook, RequestKind::Continue), OutputCause::HeadphonesLost));
  gone.run(5000);
  EXPECT_TRUE(gone.actions(goneFrom).empty());
}

TEST(OutputPolicyTest, ContinueDuringModuleRetryIsLost) {
  Rig r;
  r.bluetoothLinked();
  ASSERT_TRUE(r.lease(AudioUser::Audiobook));
  r.policy.onStreamStopped(r.now);
  r.dropLink();
  r.facts.link = ModuleLink::Connecting;  // the module retries by itself
  const size_t from = r.mark();
  EXPECT_TRUE(isRefused(r.request(AudioUser::Audiobook, RequestKind::Continue), OutputCause::HeadphonesLost));
  r.at(r.now + 5000, [&r] {
    r.facts.link = ModuleLink::Connected;
    r.facts.headsetConnected = true;
    r.facts.linkedToSaved = true;
  });
  r.at(r.now + 5300, [&r] { r.facts.headsetReady = true; });
  const uint32_t end = r.now + 30000;
  while (earlier(r.now, end)) {
    EXPECT_EQ(r.step(), Action::None);
    const Verdict v = r.poll(AudioUser::Audiobook).verdict;
    EXPECT_NE(v, Verdict::Ready);
    EXPECT_NE(v, Verdict::Working);
  }
  EXPECT_FALSE(r.policy.leaseHeld());
  EXPECT_TRUE(r.actions(from).empty());
}

TEST(OutputPolicyTest, DropBetweenLeasesNeedsPlay) {
  Rig r;
  r.bluetoothLinked();
  ASSERT_TRUE(r.lease(AudioUser::Audiobook));
  r.facts.streaming = true;
  r.run(200);
  r.facts.streaming = false;
  r.policy.onStreamStopped(r.now);
  EXPECT_EQ(r.policy.state(), LinkState::Idle);
  EXPECT_TRUE(hasVerdict(r.poll(AudioUser::Audiobook), Verdict::None));

  // The link drops and the module re-makes it while nothing plays.
  r.dropLink();
  r.run(500);
  r.relinkByModule();
  r.run(500);
  EXPECT_TRUE(isRefused(r.request(AudioUser::Audiobook, RequestKind::Continue), OutputCause::HeadphonesLost));

  const size_t from = r.mark();
  ASSERT_TRUE(r.lease(AudioUser::Audiobook, RequestKind::Play));
  EXPECT_EQ(r.actions(from), (std::vector<Action>{Action::Probe}));

  r.policy.onStreamStopped(r.now);
  EXPECT_FALSE(hasVerdict(r.request(AudioUser::Audiobook, RequestKind::Continue), Verdict::Refused));
  ASSERT_TRUE(r.settle(AudioUser::Audiobook));
  EXPECT_TRUE(hasVerdict(r.poll(AudioUser::Audiobook), Verdict::Ready));
}

TEST(OutputPolicyTest, ProbeFailuresNeverEscalate) {
  struct Case {
    bool bluetooth;
    std::vector<ProbeResult> probes;
    OutputCause cause;
  };
  const Case cases[] = {
      {false, {ProbeResult::NoChannel}, OutputCause::NoDmaMemory},
      {false, {ProbeResult::WriterBusy}, OutputCause::WriterBusy},
      // At the step where a NoClock would re-link.
      {true, {ProbeResult::NoClock, ProbeResult::NoChannel}, OutputCause::NoDmaMemory},
      {true, {ProbeResult::NoClock, ProbeResult::WriterBusy}, OutputCause::WriterBusy},
  };
  for (const Case& c : cases) {
    Rig r;
    if (c.bluetooth) {
      r.bluetoothLinked();
    } else {
      r.speakerSettled();
    }
    r.probes = c.probes;
    r.request(AudioUser::Audiobook, RequestKind::Play);
    ASSERT_TRUE(r.settle(AudioUser::Audiobook));
    EXPECT_TRUE(isRefused(r.poll(AudioUser::Audiobook), c.cause));
    r.run(5000);
    EXPECT_EQ(r.actions(), std::vector<Action>(c.probes.size(), Action::Probe));
  }
}

TEST(OutputPolicyTest, DropDuringSetupIsLost) {
  // Linked, the music start not yet done: the headset drops.
  Rig linked;
  linked.bluetoothUnlinked();
  linked.musicStarts = false;
  linked.request(AudioUser::Audiobook, RequestKind::Play);
  ASSERT_TRUE(linked.runUntil([&linked] { return linked.policy.state() == LinkState::Linked; }, 20000));
  linked.dropLink();
  const uint32_t linkedDrop = linked.now;
  ASSERT_TRUE(linked.settle(AudioUser::Audiobook));
  EXPECT_TRUE(isRefused(linked.poll(AudioUser::Audiobook), OutputCause::HeadphonesLost));
  EXPECT_LT(linked.now - linkedDrop, 1000u);

  // Checking, waiting for the second probe: the headset drops.
  Rig checking;
  checking.bluetoothLinked();
  checking.probes = {ProbeResult::NoClock};
  checking.request(AudioUser::Audiobook, RequestKind::Play);
  ASSERT_TRUE(checking.runUntil([&checking] { return checking.count(Action::Probe) == 1; }, 5000));
  checking.dropLink();
  const uint32_t checkingDrop = checking.now;
  ASSERT_TRUE(checking.settle(AudioUser::Audiobook));
  EXPECT_TRUE(isRefused(checking.poll(AudioUser::Audiobook), OutputCause::HeadphonesLost));
  EXPECT_LT(checking.now - checkingDrop, 1000u);
  EXPECT_EQ(checking.count(Action::Probe), 1u);
}

TEST(OutputPolicyTest, DropWhileReadySendsNothing) {
  Rig r;
  r.bluetoothLinked();
  ASSERT_TRUE(r.lease(AudioUser::Audiobook));
  r.facts.streaming = true;
  r.run(200);
  const size_t from = r.mark();
  r.dropLink();
  r.step();
  EXPECT_TRUE(isRefused(r.poll(AudioUser::Audiobook), OutputCause::HeadphonesLost));
  r.facts.streaming = false;
  XorShift rng(0x85EBCA6Bu);
  const uint32_t end = r.now + 60000;
  while (earlier(r.now, end)) {
    r.facts.link = static_cast<ModuleLink>(rng.below(5));
    r.facts.linkEnd = static_cast<LinkEnd>(rng.below(3));
    const bool connected = rng.percent(50);
    if (r.facts.headsetConnected && !connected) r.facts.linkDrops++;
    r.facts.headsetConnected = connected;
    r.facts.headsetReady = connected && rng.percent(70);
    r.facts.linkedToSaved = rng.percent(80);
    r.facts.busy = rng.percent(30);
    r.facts.rxBytes += rng.below(50);
    EXPECT_EQ(r.step(), Action::None);
  }
  EXPECT_TRUE(r.actions(from).empty());
  EXPECT_TRUE(isRefused(r.poll(AudioUser::Audiobook), OutputCause::HeadphonesLost));
}

TEST(OutputPolicyTest, LostLatchedUntilCancelOrRequest) {
  Rig r;
  r.bluetoothLinked();
  ASSERT_TRUE(r.lease(AudioUser::Audiobook));
  r.facts.streaming = true;
  r.dropLink();
  r.step();
  r.facts.streaming = false;
  ASSERT_TRUE(isRefused(r.poll(AudioUser::Audiobook), OutputCause::HeadphonesLost));
  const size_t from = r.mark();
  r.relinkByModule();
  r.run(3000);
  EXPECT_TRUE(isRefused(r.poll(AudioUser::Audiobook), OutputCause::HeadphonesLost));
  EXPECT_TRUE(r.actions(from).empty());

  r.policy.cancel(AudioUser::Audiobook, r.now);
  EXPECT_TRUE(hasVerdict(r.poll(AudioUser::Audiobook), Verdict::None));
  ASSERT_TRUE(r.lease(AudioUser::Audiobook, RequestKind::Play));
  EXPECT_EQ(r.actions(from), (std::vector<Action>{Action::Probe}));

  // A request by another feature also ends the latch.
  Rig other;
  other.bluetoothLinked();
  ASSERT_TRUE(other.lease(AudioUser::Audiobook));
  other.dropLink();
  other.step();
  ASSERT_TRUE(isRefused(other.poll(AudioUser::Audiobook), OutputCause::HeadphonesLost));
  other.relinkByModule();
  EXPECT_FALSE(hasVerdict(other.request(AudioUser::ReadAloud, RequestKind::Play), Verdict::Refused));
  EXPECT_TRUE(hasVerdict(other.poll(AudioUser::Audiobook), Verdict::None));
}

TEST(OutputPolicyTest, FailedLatched) {
  Rig r;
  r.bluetoothUnlinked();
  r.connectWorks = false;
  r.connectEnd = LinkEnd::Timeout;
  r.request(AudioUser::Audiobook, RequestKind::Play);
  ASSERT_TRUE(r.settle(AudioUser::Audiobook));
  ASSERT_TRUE(isRefused(r.poll(AudioUser::Audiobook), OutputCause::HeadsetNotFound));
  const size_t from = r.mark();
  r.relinkByModule();
  r.run(3000);
  EXPECT_TRUE(isRefused(r.poll(AudioUser::Audiobook), OutputCause::HeadsetNotFound));
  EXPECT_TRUE(r.actions(from).empty());

  ASSERT_TRUE(r.lease(AudioUser::Audiobook, RequestKind::Play));
}

TEST(OutputPolicyTest, CommandResults) {
  // Refused: the request fails at once and never waits for a link.
  Rig refused;
  refused.bluetoothUnlinked();
  refused.results[static_cast<size_t>(Action::ConnectSaved)] = CmdResult::Refused;
  refused.request(AudioUser::Audiobook, RequestKind::Play);
  ASSERT_TRUE(refused.runUntil(
      [&refused] {
        EXPECT_NE(refused.policy.state(), LinkState::Connecting);
        return refused.poll(AudioUser::Audiobook).verdict != Verdict::Working;
      },
      45000));
  EXPECT_TRUE(isRefused(refused.poll(AudioUser::Audiobook), OutputCause::ModuleBusy));
  EXPECT_EQ(refused.actions(), (std::vector<Action>{Action::ConnectSaved}));

  // NotNeeded: no wait for the queue; the request routes again.
  Rig notNeeded;
  notNeeded.speakerSettled();
  notNeeded.manual = true;
  notNeeded.request(AudioUser::Audiobook, RequestKind::Start);
  ASSERT_EQ(notNeeded.step(), Action::RenewSpeaker);
  notNeeded.policy.onCommand(Action::RenewSpeaker, CmdResult::NotNeeded, notNeeded.now);
  EXPECT_NE(notNeeded.policy.state(), LinkState::WaitGap);
  notNeeded.manual = false;
  ASSERT_TRUE(notNeeded.settle(AudioUser::Audiobook, 1000));
  EXPECT_TRUE(hasVerdict(notNeeded.poll(AudioUser::Audiobook), Verdict::Ready));
  EXPECT_EQ(notNeeded.actions(), (std::vector<Action>{Action::RenewSpeaker, Action::Probe}));

  // Three NotNeeded in a row.
  Rig loop;
  loop.speakerSettled();
  loop.facts.halOutput = OutputKind::Bluetooth;
  loop.results[static_cast<size_t>(Action::SpeakerMode)] = CmdResult::NotNeeded;
  loop.request(AudioUser::Audiobook, RequestKind::Play);
  ASSERT_TRUE(loop.settle(AudioUser::Audiobook, 5000));
  EXPECT_TRUE(isRefused(loop.poll(AudioUser::Audiobook), OutputCause::ModuleBusy));
  loop.run(2000);
  EXPECT_EQ(loop.actions(), std::vector<Action>(3, Action::SpeakerMode));

  // Queued: nothing moves until the command went out. The facts stay as before the command.
  Rig queued;
  queued.speakerSettled();
  queued.manual = true;
  queued.request(AudioUser::Audiobook, RequestKind::Start);
  ASSERT_EQ(queued.step(), Action::RenewSpeaker);
  queued.policy.onCommand(Action::RenewSpeaker, CmdResult::Queued, queued.now);
  const uint32_t heldUntil = queued.now + 1000;
  while (earlier(queued.now, heldUntil)) {
    EXPECT_EQ(queued.step(), Action::None);
    EXPECT_EQ(queued.policy.state(), LinkState::WaitGap);
  }
  queued.facts.commandsSent++;
  queued.facts.commandsQueued = true;
  queued.facts.modeKnown = false;
  queued.facts.modeSettled = false;
  EXPECT_EQ(queued.step(), Action::None);
  EXPECT_NE(queued.policy.state(), LinkState::WaitGap);
  queued.facts.commandsQueued = false;
  queued.facts.modeKnown = true;
  queued.facts.modeSettled = true;
  ASSERT_TRUE(queued.runUntil([&queued] { return queued.count(Action::Probe) == 1; }, 3000));
  queued.facts.clockConfirmed = true;
  queued.policy.onProbe(ProbeResult::Ok, queued.now);
  EXPECT_TRUE(hasVerdict(queued.poll(AudioUser::Audiobook), Verdict::Ready));

  // Open: Refused is NoBus; Queued routes again.
  Rig closed;
  closed.speakerSettled();
  closed.facts.open = false;
  closed.results[static_cast<size_t>(Action::Open)] = CmdResult::Refused;
  closed.request(AudioUser::Audiobook, RequestKind::Play);
  ASSERT_TRUE(closed.settle(AudioUser::Audiobook, 2000));
  EXPECT_TRUE(isRefused(closed.poll(AudioUser::Audiobook), OutputCause::NoBus));
  EXPECT_EQ(closed.actions(), (std::vector<Action>{Action::Open}));

  Rig opens;
  opens.speakerSettled();
  opens.facts.open = false;
  opens.request(AudioUser::Audiobook, RequestKind::Play);
  ASSERT_TRUE(opens.settle(AudioUser::Audiobook, 5000));
  EXPECT_TRUE(hasVerdict(opens.poll(AudioUser::Audiobook), Verdict::Ready));
  EXPECT_EQ(opens.actions(), (std::vector<Action>{Action::Open, Action::RenewSpeaker, Action::Probe}));
}

TEST(OutputPolicyTest, StallVerdict) {
  Rig r;
  r.speakerSettled();
  ASSERT_TRUE(r.lease(AudioUser::Audiobook));
  r.facts.streaming = true;
  r.facts.stallMs = STALL_LIMIT_MS - 100;
  r.run(500);
  EXPECT_TRUE(hasVerdict(r.poll(AudioUser::Audiobook), Verdict::Ready));
  r.facts.stallMs = STALL_LIMIT_MS;
  r.step();
  EXPECT_TRUE(isRefused(r.poll(AudioUser::Audiobook), OutputCause::OutputStalled));
}

TEST(OutputPolicyTest, FeatureRequestsOneAtATime) {
  Rig r;
  r.bluetoothUnlinked();
  r.connectAnswers = false;
  r.request(AudioUser::Audiobook, RequestKind::Play);
  r.run(3000);
  ASSERT_TRUE(hasVerdict(r.poll(AudioUser::Audiobook), Verdict::Working));
  const OutputPoll before = r.poll(AudioUser::Audiobook);
  const LinkState state = r.policy.state();
  for (const AudioUser other : {AudioUser::ReadAloud, AudioUser::ReadAlong}) {
    for (const RequestKind kind : KINDS) {
      EXPECT_TRUE(isRefused(r.request(other, kind), OutputCause::ModuleBusy));
      EXPECT_TRUE(hasVerdict(r.poll(other), Verdict::None));
    }
  }
  EXPECT_TRUE(samePoll(r.poll(AudioUser::Audiobook), before)) << ::testing::PrintToString(r.poll(AudioUser::Audiobook));
  EXPECT_EQ(r.policy.state(), state);
  EXPECT_EQ(r.policy.requester(), AudioUser::Audiobook);

  // A lease is just as exclusive.
  Rig held;
  held.speakerSettled();
  ASSERT_TRUE(held.lease(AudioUser::Audiobook));
  EXPECT_TRUE(isRefused(held.request(AudioUser::ReadAloud, RequestKind::Start), OutputCause::ModuleBusy));
  EXPECT_TRUE(hasVerdict(held.poll(AudioUser::Audiobook), Verdict::Ready));
}

TEST(OutputPolicyTest, UserRequestRefusedDuringLeaseOrStream) {
  Rig lease;
  lease.speakerSettled();
  ASSERT_TRUE(lease.lease(AudioUser::Audiobook));
  lease.facts.streaming = true;
  const size_t from = lease.mark();
  EXPECT_TRUE(isRefused(lease.request(AudioUser::None, RequestKind::Play), OutputCause::ModuleBusy));
  lease.run(1000);
  EXPECT_TRUE(lease.actions(from).empty());
  EXPECT_TRUE(hasVerdict(lease.poll(AudioUser::Audiobook), Verdict::Ready));

  Rig stream;
  stream.speakerSettled();
  stream.facts.streaming = true;
  const LinkState before = stream.policy.state();
  EXPECT_TRUE(isRefused(stream.request(AudioUser::None, RequestKind::Play), OutputCause::ModuleBusy));
  EXPECT_EQ(stream.policy.state(), before);
  stream.run(1000);
  EXPECT_TRUE(stream.done.empty());

  // Checking while a stream runs: no probe, only the cap ends it.
  Rig checking;
  checking.speakerSettled();
  checking.facts.streaming = true;
  checking.request(AudioUser::Audiobook, RequestKind::Play);
  checking.run(1000);
  EXPECT_EQ(checking.policy.state(), LinkState::Checking);
  ASSERT_TRUE(checking.settle(AudioUser::Audiobook, CAP_MS + 1000));
  EXPECT_TRUE(isRefused(checking.poll(AudioUser::Audiobook), OutputCause::NoClock));
  EXPECT_EQ(checking.count(Action::Probe), 0u);
}

TEST(OutputPolicyTest, FeaturePlayJoinsUserPlay) {
  const auto userPlayConnecting = [](Rig& r) {
    r.bluetoothUnlinked();
    r.connectMs = 12000;
    const uint32_t t0 = r.now;
    r.request(AudioUser::None, RequestKind::Play);
    r.run(10000);
    return r.now - t0 >= 10000 && r.policy.state() == LinkState::Connecting;
  };

  Rig r;
  ASSERT_TRUE(userPlayConnecting(r));
  EXPECT_TRUE(isRefused(r.request(AudioUser::Audiobook, RequestKind::Continue), OutputCause::ModuleBusy));
  const OutputPoll user = r.poll(AudioUser::None);
  ASSERT_TRUE(hasVerdict(user, Verdict::Working));
  const OutputPoll joined = r.request(AudioUser::Audiobook, RequestKind::Play);
  EXPECT_TRUE(hasVerdict(joined, Verdict::Working));
  EXPECT_EQ(joined.secondsLeft, user.secondsLeft);
  EXPECT_TRUE(hasVerdict(r.poll(AudioUser::None), Verdict::None));
  EXPECT_EQ(r.policy.requester(), AudioUser::Audiobook);
  ASSERT_TRUE(r.settle(AudioUser::Audiobook));
  EXPECT_TRUE(hasVerdict(r.poll(AudioUser::Audiobook), Verdict::Ready));
  EXPECT_TRUE(r.policy.leaseHeld());
  EXPECT_FALSE(r.policy.readyShown());
  EXPECT_TRUE(hasVerdict(r.poll(AudioUser::None), Verdict::None));
  EXPECT_EQ(r.count(Action::ConnectSaved), 1u);

  // Nothing joins while a tone is wanted.
  Rig tone;
  ASSERT_TRUE(userPlayConnecting(tone));
  tone.policy.wantTone();
  EXPECT_TRUE(isRefused(tone.request(AudioUser::Audiobook, RequestKind::Play), OutputCause::ModuleBusy));
  EXPECT_TRUE(hasVerdict(tone.poll(AudioUser::None), Verdict::Working));

  // Cancelling the feature that joined ends the request.
  Rig cancel;
  ASSERT_TRUE(userPlayConnecting(cancel));
  ASSERT_TRUE(hasVerdict(cancel.request(AudioUser::Audiobook, RequestKind::Play), Verdict::Working));
  cancel.policy.cancel(AudioUser::Audiobook, cancel.now);
  EXPECT_EQ(cancel.policy.state(), LinkState::Idle);
  EXPECT_FALSE(cancel.policy.hasRequest());
  EXPECT_TRUE(hasVerdict(cancel.poll(AudioUser::Audiobook), Verdict::None));
  EXPECT_TRUE(hasVerdict(cancel.poll(AudioUser::None), Verdict::None));
  const size_t from = cancel.mark();
  cancel.run(5000);
  EXPECT_TRUE(cancel.actions(from).empty());
}

TEST(OutputPolicyTest, UserRequestReplacesUserRequest) {
  Rig r;
  r.bluetoothLinked();
  r.choice.output = OutputKind::Speaker;
  r.request(AudioUser::None, RequestKind::Play);
  r.sendCommands = false;  // the speaker pair stays queued
  ASSERT_EQ(r.step(), Action::SpeakerMode);
  ASSERT_TRUE(r.facts.headsetConnected);
  ASSERT_TRUE(r.facts.commandsQueued);
  ASSERT_EQ(r.facts.halOutput, OutputKind::Speaker);

  r.choice.output = OutputKind::Bluetooth;
  const size_t from = r.mark();
  EXPECT_FALSE(hasVerdict(r.request(AudioUser::None, RequestKind::Play), Verdict::Refused));
  EXPECT_NE(r.policy.state(), LinkState::Linked);
  r.sendCommands = true;
  r.step();
  ASSERT_FALSE(r.actions(from).empty());
  EXPECT_EQ(r.actions(from)[0], Action::ConnectSaved);
}

TEST(OutputPolicyTest, EndPairingOnlyInPairing) {
  const auto script = [](Rig& r, const bool endPairing) {
    r.bluetoothUnlinked();
    r.connectAnswers = false;
    r.request(AudioUser::Audiobook, RequestKind::Play);
    EXPECT_TRUE(r.runUntil([&r] { return r.policy.state() == LinkState::Connecting; }, 5000));
    if (endPairing) r.policy.endPairing(r.now);
  };
  Rig plain;
  Rig ended;
  script(plain, false);
  script(ended, true);
  ASSERT_EQ(plain.now, ended.now);
  EXPECT_EQ(ended.policy.state(), LinkState::Connecting);
  EXPECT_TRUE(samePoll(ended.poll(AudioUser::Audiobook), plain.poll(AudioUser::Audiobook)));
  for (int i = 0; i < 400; i++) {
    plain.step();
    ended.step();
    ASSERT_EQ(ended.policy.state(), plain.policy.state()) << "tick " << i;
    ASSERT_TRUE(samePoll(ended.poll(AudioUser::Audiobook), plain.poll(AudioUser::Audiobook))) << "tick " << i;
  }
  EXPECT_EQ(ended.actions(), plain.actions());
}

TEST(OutputPolicyTest, PairingExits) {
  // Bluetooth chosen: the saved pick is checked and used, with no new connect.
  Rig r;
  r.bluetoothUnlinked();
  ASSERT_TRUE(r.policy.startScan(r.choice, r.facts, r.now));
  ASSERT_EQ(r.step(), Action::Scan);
  EXPECT_EQ(r.policy.pairPhase(), PairPhase::Scanning);
  EXPECT_TRUE(isRefused(r.request(AudioUser::None, RequestKind::Play), OutputCause::ModuleBusy));
  EXPECT_TRUE(isRefused(r.request(AudioUser::Audiobook, RequestKind::Play), OutputCause::Pairing));
  ASSERT_TRUE(r.runUntil([&r] { return r.policy.pairPhase() == PairPhase::ScanDone; }, 30000));
  ASSERT_TRUE(r.policy.startPick(r.choice, r.facts, r.now));
  ASSERT_TRUE(r.runUntil([&r] { return r.policy.pairPhase() == PairPhase::PickSaved; }, 30000));
  EXPECT_EQ(r.policy.state(), LinkState::Pairing);
  EXPECT_TRUE(isRefused(r.request(AudioUser::ReadAloud, RequestKind::Start), OutputCause::Pairing));
  const size_t from = r.mark();
  EXPECT_FALSE(hasVerdict(r.request(AudioUser::None, RequestKind::Play), Verdict::Refused));
  ASSERT_TRUE(r.settle(AudioUser::None));
  EXPECT_TRUE(hasVerdict(r.poll(AudioUser::None), Verdict::Ready));
  EXPECT_TRUE(r.policy.readyShown());
  EXPECT_EQ(r.actions(from), (std::vector<Action>{Action::Probe}));

  // Speaker chosen: the request puts the module back in speaker mode.
  Rig speaker;
  speaker.speakerSettled();
  ASSERT_TRUE(searchAndPick(speaker));
  const size_t speakerFrom = speaker.mark();
  EXPECT_FALSE(hasVerdict(speaker.request(AudioUser::None, RequestKind::Play), Verdict::Refused));
  speaker.step();
  ASSERT_FALSE(speaker.actions(speakerFrom).empty());
  EXPECT_EQ(speaker.actions(speakerFrom)[0], Action::SpeakerMode);
}

TEST(OutputPolicyTest, RestoringWaitsForTheModule) {
  // Speaker chosen: nothing while the search runs, then speaker mode once.
  Rig r;
  r.speakerSettled();
  r.scanMs = 20000;
  ASSERT_TRUE(r.policy.startScan(r.choice, r.facts, r.now));
  ASSERT_EQ(r.step(), Action::Scan);
  r.run(1000);
  r.policy.endPairing(r.now);
  EXPECT_EQ(r.policy.state(), LinkState::Restoring);
  const size_t from = r.mark();
  ASSERT_TRUE(r.runUntil([&r] { return r.policy.state() == LinkState::Idle; }, 40000));
  EXPECT_EQ(r.actions(from), (std::vector<Action>{Action::SpeakerMode}));
  EXPECT_FALSE(r.facts.busy);
  EXPECT_GE(r.timeOf(Action::SpeakerMode, from) - r.done[from - 1].at, r.drainMs + r.scanMs);
  EXPECT_FALSE(r.policy.pairingBusy());
  r.run(3000);
  EXPECT_EQ(r.count(Action::SpeakerMode, from), 1u);

  // The mode never settles: the guard ends the restore, counted from the command.
  Rig stuck;
  stuck.speakerSettled();
  stuck.scanMs = 20000;
  ASSERT_TRUE(stuck.policy.startScan(stuck.choice, stuck.facts, stuck.now));
  ASSERT_EQ(stuck.step(), Action::Scan);
  stuck.sendCommands = false;
  stuck.run(1000);
  stuck.policy.endPairing(stuck.now);
  const size_t stuckFrom = stuck.mark();
  ASSERT_TRUE(stuck.runUntil([&stuck, stuckFrom] { return stuck.count(Action::SpeakerMode, stuckFrom) == 1; }, 30000));
  const uint32_t commandAt = stuck.timeOf(Action::SpeakerMode, stuckFrom);
  ASSERT_TRUE(stuck.runUntil(
      [&stuck, commandAt] {
        if (earlier(stuck.now - commandAt, SETTLE_GUARD_MS)) {
          EXPECT_EQ(stuck.policy.state(), LinkState::Restoring) << stuck.now - commandAt << " ms";
        }
        return stuck.policy.state() == LinkState::Idle;
      },
      SETTLE_GUARD_MS + 5000));
  EXPECT_LE(stuck.now - commandAt, SETTLE_GUARD_MS + 100);
  EXPECT_EQ(stuck.count(Action::SpeakerMode, stuckFrom), 1u);

  // Bluetooth chosen: nothing at all.
  Rig bt;
  bt.bluetoothUnlinked();
  bt.scanMs = 20000;
  ASSERT_TRUE(bt.policy.startScan(bt.choice, bt.facts, bt.now));
  ASSERT_EQ(bt.step(), Action::Scan);
  bt.run(1000);
  bt.policy.endPairing(bt.now);
  const size_t btFrom = bt.mark();
  ASSERT_TRUE(bt.runUntil([&bt] { return bt.policy.state() == LinkState::Idle; }, 40000));
  bt.run(3000);
  EXPECT_TRUE(bt.actions(btFrom).empty());
}

TEST(OutputPolicyTest, RestoringOutwaitsASearchThatNeverEnds) {
  // Back before AT+INQUIRING went out (mode gap 2 s, role delay 0.7 s, mode wait 1.5 s), then a search
  // that ends only by the driver's 25 s guard: no speaker mode while it runs.
  Rig r;
  r.speakerSettled();
  r.drainMs = 2000 + 700 + 1500;
  r.scanMs = 25000;
  ASSERT_TRUE(r.policy.startScan(r.choice, r.facts, r.now));
  ASSERT_EQ(r.step(), Action::Scan);
  r.policy.endPairing(r.now);
  const size_t from = r.mark();
  ASSERT_TRUE(r.runUntil(
      [&r, from] {
        if (r.count(Action::SpeakerMode, from) > 0) {
          EXPECT_FALSE(r.facts.busy) << "speaker mode during the search";
        }
        return r.policy.state() == LinkState::Idle;
      },
      60000));
  EXPECT_EQ(r.count(Action::SpeakerMode, from), 1u);
}

TEST(OutputPolicyTest, FeatureRequestWaitsBehindRestoring) {
  Rig r;
  r.speakerSettled();
  r.scanMs = 15000;
  ASSERT_TRUE(r.policy.startScan(r.choice, r.facts, r.now));
  ASSERT_EQ(r.step(), Action::Scan);
  r.run(1000);
  r.policy.endPairing(r.now);
  r.run(4000);
  ASSERT_EQ(r.policy.state(), LinkState::Restoring);
  const uint32_t asked = r.now;
  const size_t from = r.mark();
  const OutputPoll first = r.request(AudioUser::Audiobook, RequestKind::Play);
  EXPECT_TRUE(hasVerdict(first, Verdict::Working));
  EXPECT_EQ(first.secondsLeft, 45);
  EXPECT_EQ(r.policy.state(), LinkState::Restoring);
  bool restored = false;
  ASSERT_TRUE(r.runUntil(
      [&r, &restored, asked] {
        const OutputPoll p = r.poll(AudioUser::Audiobook);
        if (r.policy.state() == LinkState::Restoring) {
          EXPECT_EQ(r.count(Action::Probe), 0u);
        } else {
          restored = true;
        }
        if (p.verdict == Verdict::Working) {
          EXPECT_EQ(p.secondsLeft, secondsLeftAt(asked, r.now));
        }
        return p.verdict != Verdict::Working;
      },
      CAP_MS));
  EXPECT_TRUE(restored);
  EXPECT_TRUE(hasVerdict(r.poll(AudioUser::Audiobook), Verdict::Ready));
  EXPECT_EQ(r.actions(from), (std::vector<Action>{Action::SpeakerMode, Action::Probe}));

  // The restore's own guards end it well within 45 s, so only a stalled main loop lets the cap
  // pass while the request still waits. The restore needs speaker mode first, so it cannot end
  // on the late tick.
  Rig stalled;
  stalled.speakerSettled();
  stalled.scanMs = 20000;
  ASSERT_TRUE(stalled.policy.startScan(stalled.choice, stalled.facts, stalled.now));
  ASSERT_EQ(stalled.step(), Action::Scan);
  stalled.run(1000);
  stalled.policy.endPairing(stalled.now);
  ASSERT_EQ(stalled.policy.state(), LinkState::Restoring);
  const uint32_t stalledAsked = stalled.now;
  EXPECT_TRUE(hasVerdict(stalled.request(AudioUser::Audiobook, RequestKind::Play), Verdict::Working));
  stalled.run(10000);
  ASSERT_EQ(stalled.policy.state(), LinkState::Restoring);
  ASSERT_TRUE(hasVerdict(stalled.poll(AudioUser::Audiobook), Verdict::Working));
  stalled.tickTo(stalledAsked + CAP_MS);
  EXPECT_TRUE(isRefused(stalled.poll(AudioUser::Audiobook), OutputCause::ModuleBusy));
  EXPECT_EQ(stalled.count(Action::Probe), 0u);
}

TEST(OutputPolicyTest, PickSavedUntilAcknowledged) {
  Rig r;
  r.bluetoothUnlinked();
  r.ackSave = false;
  ASSERT_TRUE(r.policy.startScan(r.choice, r.facts, r.now));
  ASSERT_TRUE(r.runUntil([&r] { return r.policy.pairPhase() == PairPhase::ScanDone; }, 30000));
  ASSERT_TRUE(r.policy.startPick(r.choice, r.facts, r.now));
  ASSERT_TRUE(r.runUntil([&r] { return r.count(Action::SavePick) == 1; }, 30000));
  for (int i = 0; i < 20; i++) {
    EXPECT_EQ(r.step(), Action::SavePick) << "tick " << i;
    EXPECT_EQ(r.policy.pairPhase(), PairPhase::Picking);
  }
  r.choice.haveHeadset = true;
  r.facts.linkedToSaved = true;
  r.policy.onPickSaved(r.now);
  EXPECT_EQ(r.policy.pairPhase(), PairPhase::PickSaved);
  const size_t from = r.mark();
  r.run(2000);
  EXPECT_TRUE(r.actions(from).empty());

  Rig failed;
  failed.bluetoothUnlinked();
  failed.pickWorks = false;
  ASSERT_TRUE(failed.policy.startScan(failed.choice, failed.facts, failed.now));
  ASSERT_TRUE(failed.runUntil([&failed] { return failed.policy.pairPhase() == PairPhase::ScanDone; }, 30000));
  ASSERT_TRUE(failed.policy.startPick(failed.choice, failed.facts, failed.now));
  ASSERT_TRUE(failed.runUntil([&failed] { return failed.policy.pairPhase() == PairPhase::PickFailed; }, 30000));
  EXPECT_EQ(failed.count(Action::SavePick), 0u);
}

TEST(OutputPolicyTest, CancelClearsRequest) {
  // In Checking, with the next probe due.
  Rig r;
  r.bluetoothLinked();
  r.probes = {ProbeResult::NoClock};
  r.request(AudioUser::Audiobook, RequestKind::Play);
  ASSERT_TRUE(r.runUntil([&r] { return r.count(Action::Probe) == 1; }, 3000));
  ASSERT_EQ(r.policy.state(), LinkState::Checking);
  r.policy.cancel(AudioUser::Audiobook, r.now);
  EXPECT_EQ(r.policy.state(), LinkState::Idle);
  EXPECT_FALSE(r.policy.hasRequest());
  EXPECT_TRUE(hasVerdict(r.poll(AudioUser::Audiobook), Verdict::None));
  const size_t from = r.mark();
  r.run(5000);
  EXPECT_TRUE(r.actions(from).empty());

  // In Lost.
  Rig lost;
  lost.bluetoothLinked();
  ASSERT_TRUE(lost.lease(AudioUser::Audiobook));
  lost.dropLink();
  lost.step();
  ASSERT_TRUE(isRefused(lost.poll(AudioUser::Audiobook), OutputCause::HeadphonesLost));
  lost.policy.cancel(AudioUser::Audiobook, lost.now);
  EXPECT_EQ(lost.policy.state(), LinkState::Idle);
  EXPECT_TRUE(hasVerdict(lost.poll(AudioUser::Audiobook), Verdict::None));

  // By anyone else: nothing changes.
  Rig other;
  other.bluetoothLinked();
  other.probes = {ProbeResult::NoClock};
  other.request(AudioUser::Audiobook, RequestKind::Play);
  ASSERT_TRUE(other.runUntil([&other] { return other.count(Action::Probe) == 1; }, 3000));
  const OutputPoll before = other.poll(AudioUser::Audiobook);
  const LinkState state = other.policy.state();
  other.policy.cancel(AudioUser::ReadAloud, other.now);
  other.policy.cancel(AudioUser::None, other.now);
  EXPECT_TRUE(samePoll(other.poll(AudioUser::Audiobook), before));
  EXPECT_EQ(other.policy.state(), state);
  ASSERT_TRUE(other.settle(AudioUser::Audiobook));
  EXPECT_TRUE(hasVerdict(other.poll(AudioUser::Audiobook), Verdict::Ready));
  EXPECT_EQ(other.count(Action::Probe), 2u);
}

TEST(OutputPolicyTest, ClockForgottenEndsLease) {
  Rig r;
  r.speakerSettled();
  ASSERT_TRUE(r.lease(AudioUser::Audiobook));
  const size_t from = r.mark();
  r.facts.clockConfirmed = false;
  r.step();
  EXPECT_EQ(r.policy.state(), LinkState::Idle);
  EXPECT_FALSE(r.policy.leaseHeld());
  EXPECT_TRUE(hasVerdict(r.poll(AudioUser::Audiobook), Verdict::None));
  r.run(2000);
  EXPECT_TRUE(r.actions(from).empty());
}

TEST(OutputPolicyTest, SpeakerLeaseChecks) {
  Rig changed;
  changed.speakerSettled();
  ASSERT_TRUE(changed.lease(AudioUser::Audiobook));
  changed.facts.halOutput = OutputKind::Bluetooth;
  changed.step();
  EXPECT_TRUE(isRefused(changed.poll(AudioUser::Audiobook), OutputCause::OutputChanged));

  Rig reset;
  reset.speakerSettled();
  ASSERT_TRUE(reset.lease(AudioUser::Audiobook));
  reset.facts.modeKnown = false;  // the driver re-sent the speaker commands
  reset.facts.modeSettled = false;
  reset.facts.commandsQueued = true;
  reset.step();
  EXPECT_TRUE(isRefused(reset.poll(AudioUser::Audiobook), OutputCause::SpeakerReset));
}

TEST(OutputPolicyTest, BluetoothChosenNeverReadyOnSpeaker) {
  XorShift rng(0x5EED0038u);
  Rig r(0x13579BDFu);
  r.chaos = &rng;
  r.bluetoothLinked();
  int riskyTicks = 0;  // on speaker, mid-request, with the headset facts all ready
  int successes = 0;
  for (int i = 0; i < 10000; i++) {
    const uint32_t roll = rng.below(1000);
    if (roll < 40) {
      r.request(USERS[rng.below(4)], KINDS[rng.below(3)]);
      continue;
    }
    if (roll < 50) {
      r.policy.wantTone();
      continue;
    }
    if (roll < 54) {
      r.policy.dropTone();
      continue;
    }
    if (roll < 60) {
      r.policy.cancel(USERS[rng.below(4)], r.now);
      continue;
    }
    if (roll < 90) {
      r.facts.halOutput = OutputKind::Speaker;
      continue;
    }
    if (roll < 110) {
      r.facts.halOutput = OutputKind::Bluetooth;
      continue;
    }
    if (roll < 115) {
      r.dropLink();
      continue;
    }
    if (roll < 135) {
      r.relinkByModule();
      continue;
    }
    if (roll < 145) {
      r.toggleStream();
      continue;
    }
    const bool leaseBefore = r.policy.leaseHeld();
    const bool shownBefore = r.policy.readyShown();
    const bool midRequest = r.policy.working() || leaseBefore;
    const Action a = r.step();
    const ModuleFacts& f = r.lastFacts;
    if (f.halOutput == OutputKind::Speaker) {
      EXPECT_NE(a, Action::Probe) << "step " << i;
      EXPECT_NE(a, Action::PlayTone) << "step " << i;
      EXPECT_FALSE(r.policy.leaseHeld()) << "step " << i;
      EXPECT_FALSE(!shownBefore && r.policy.readyShown()) << "step " << i;
      if (midRequest && f.headsetConnected && f.headsetReady && f.linkedToSaved) riskyTicks++;
    } else if ((!leaseBefore && r.policy.leaseHeld()) || (!shownBefore && r.policy.readyShown())) {
      successes++;
    }
  }
  EXPECT_GT(riskyTicks, 0);
  EXPECT_GT(successes, 0);
}

TEST(OutputPolicyTest, StreamFailureLatches) {
  Rig r;
  r.speakerSettled();
  ASSERT_TRUE(r.lease(AudioUser::Audiobook));
  const size_t from = r.mark();
  r.policy.onStreamFailed(OutputCause::NoDmaMemory, r.now);
  EXPECT_TRUE(isRefused(r.poll(AudioUser::Audiobook), OutputCause::NoDmaMemory));
  r.run(2000);
  EXPECT_TRUE(isRefused(r.poll(AudioUser::Audiobook), OutputCause::NoDmaMemory));
  EXPECT_TRUE(r.actions(from).empty());
}

TEST(OutputPolicyTest, ToneOnceForUser) {
  Rig r;
  r.speakerSettled();
  r.request(AudioUser::None, RequestKind::Play);
  r.policy.wantTone();
  ASSERT_TRUE(r.settle(AudioUser::None, 5000));
  r.run(3000);
  EXPECT_EQ(r.actions(), (std::vector<Action>{Action::Probe, Action::PlayTone}));
  EXPECT_TRUE(hasVerdict(r.poll(AudioUser::None), Verdict::Ready));
  EXPECT_TRUE(r.policy.readyShown());

  Rig dropped;
  dropped.speakerSettled();
  dropped.request(AudioUser::None, RequestKind::Play);
  dropped.policy.wantTone();
  dropped.policy.dropTone();
  ASSERT_TRUE(dropped.settle(AudioUser::None, 5000));
  dropped.run(3000);
  EXPECT_EQ(dropped.actions(), (std::vector<Action>{Action::Probe}));
  EXPECT_TRUE(hasVerdict(dropped.poll(AudioUser::None), Verdict::Ready));
}

TEST(OutputPolicyTest, ReplacingRequestDropsTheTone) {
  // Test Sound, then an output change before the tone played (seen on the device): no tone on the
  // new output.
  Rig r;
  r.speakerSettled();
  r.request(AudioUser::None, RequestKind::Play);
  r.policy.wantTone();
  r.request(AudioUser::None, RequestKind::Play);
  ASSERT_TRUE(r.settle(AudioUser::None, 5000));
  r.run(3000);
  EXPECT_EQ(r.count(Action::PlayTone), 0u);
  EXPECT_TRUE(hasVerdict(r.poll(AudioUser::None), Verdict::Ready));
}

TEST(OutputPolicyTest, ToneFailureLatchesItsCause) {
  Rig r;
  r.speakerSettled();
  r.manual = true;
  r.request(AudioUser::None, RequestKind::Play);
  r.policy.wantTone();
  bool toneTried = false;
  for (int i = 0; i < 200 && !toneTried; i++) {
    const Action a = r.step();
    if (a == Action::Probe) {
      r.facts.clockConfirmed = true;
      r.policy.onProbe(ProbeResult::Ok, r.now);
    } else if (a == Action::PlayTone) {
      r.policy.onTone(OutputCause::AmpFailed, r.now);
      toneTried = true;
    }
  }
  ASSERT_TRUE(toneTried);
  EXPECT_TRUE(isRefused(r.poll(AudioUser::None), OutputCause::AmpFailed));
  EXPECT_FALSE(r.policy.readyShown());
  r.run(2000);
  EXPECT_EQ(r.count(Action::PlayTone), 1u);
}

TEST(OutputPolicyTest, DropAndRelinkBetweenTicksEndsLease) {
  // The module reported a drop and a new link in one poll: the lease still ends, nothing plays on.
  Rig r;
  r.bluetoothLinked();
  ASSERT_TRUE(r.lease(AudioUser::Audiobook));
  r.facts.streaming = true;
  r.run(500);
  ASSERT_TRUE(r.policy.leaseHeld());
  r.facts.linkDrops++;
  r.step();
  EXPECT_TRUE(isRefused(r.poll(AudioUser::Audiobook), OutputCause::HeadphonesLost));
  const size_t from = r.mark();
  r.run(10000);
  EXPECT_EQ(r.count(Action::ConnectSaved, from) + r.count(Action::Relink, from), 0u);
}

TEST(OutputPolicyTest, ContinueDropAndRelinkDuringRequestIsLost) {
  // A Continue accepted on an unbroken link; before it succeeds the module drops and re-links in one
  // poll. It must not become a lease: nothing plays until the user's Play.
  Rig r;
  r.bluetoothLinked();
  ASSERT_TRUE(r.lease(AudioUser::ReadAloud));
  r.policy.onStreamStopped(r.now);
  r.facts.clockConfirmed = false;  // a stopped stream forgets the clock
  r.manual = true;
  ASSERT_TRUE(hasVerdict(r.request(AudioUser::ReadAloud, RequestKind::Continue), Verdict::Working));
  r.facts.linkDrops++;
  r.facts.headsetReady = false;  // the re-link's music start has not settled yet
  r.step();
  EXPECT_TRUE(isRefused(r.poll(AudioUser::ReadAloud), OutputCause::HeadphonesLost));
  r.facts.headsetReady = true;
  r.run(5000);
  EXPECT_FALSE(r.policy.leaseHeld());
  EXPECT_EQ(r.count(Action::Probe), 1u);  // the first lease's only
}

TEST(OutputPolicyTest, ProgressStepsEveryTwoSeconds) {
  Rig r;
  r.bluetoothUnlinked();
  r.connectMs = 60000;  // the connect never answers within the test
  r.request(AudioUser::Audiobook, RequestKind::Play);
  const uint32_t start = r.now;
  EXPECT_EQ(r.policy.progressAt(), start);
  r.tickTo(start + OutputPolicy::PROGRESS_STEP_MS - 1);
  EXPECT_EQ(r.policy.progressAt(), start);
  r.tickTo(start + OutputPolicy::PROGRESS_STEP_MS);
  EXPECT_EQ(r.policy.progressAt(), start + OutputPolicy::PROGRESS_STEP_MS);
  EXPECT_EQ(r.policy.poll(AudioUser::Audiobook, r.policy.progressAt()).secondsLeft, 43u);
}

TEST(OutputPolicyTest, PickQueriesFollowThePick) {
  Rig r;
  r.bluetoothUnlinked();
  EXPECT_FALSE(r.policy.canPick(r.choice, r.facts));
  ASSERT_TRUE(r.policy.startScan(r.choice, r.facts, r.now));
  ASSERT_TRUE(r.runUntil([&r] { return r.policy.pairPhase() == PairPhase::ScanDone; }, 30000));
  EXPECT_TRUE(r.policy.canPick(r.choice, r.facts));
  r.choice.headphonesOn = false;
  EXPECT_FALSE(r.policy.canPick(r.choice, r.facts));
  r.choice.headphonesOn = true;
  EXPECT_EQ(r.policy.pickSecondsLeft(r.now), 0u);
  ASSERT_TRUE(r.policy.startPick(r.choice, r.facts, r.now));
  EXPECT_EQ(r.policy.pickSecondsLeft(r.now), CAP_MS / 1000);
  EXPECT_EQ(r.policy.pickSecondsLeft(r.now + 44001), 1u);
  EXPECT_EQ(r.policy.pickSecondsLeft(r.now + CAP_MS), 0u);
}

// At boot: the bus was just opened, the module's mode is unknown and the policy is still Closed.
void bootOpened(Rig& r) {
  r.facts.open = true;
  r.facts.halOutput = OutputKind::Speaker;
  r.facts.modeKnown = false;
  r.facts.modeSettled = false;
}

TEST(OutputPolicyTest, BootRestoreFromClosedSendsSpeakerOnce) {
  Rig r;
  bootOpened(r);
  ASSERT_EQ(r.policy.state(), LinkState::Closed);
  r.policy.beginRestore(r.now);
  EXPECT_EQ(r.policy.state(), LinkState::Restoring);
  ASSERT_TRUE(r.runUntil(
      [&r] {
        if (!r.lastFacts.modeSettled) {
          EXPECT_EQ(r.policy.state(), LinkState::Restoring) << "before the mode settled";
        }
        return r.policy.state() == LinkState::Idle;
      },
      r.drainMs + r.settleMs + 1000));  // well before the guard
  r.run(3000);
  EXPECT_EQ(r.actions(), (std::vector<Action>{Action::SpeakerMode}));
  EXPECT_EQ(r.policy.state(), LinkState::Idle);

  // The module never answers: the guard ends the restore, counted from the command.
  Rig silent;
  bootOpened(silent);
  silent.sendCommands = false;
  silent.policy.beginRestore(silent.now);
  ASSERT_EQ(silent.step(), Action::SpeakerMode);
  const uint32_t commandAt = silent.now;
  ASSERT_TRUE(silent.runUntil(
      [&silent, commandAt] {
        if (earlier(silent.now - commandAt, SETTLE_GUARD_MS)) {
          EXPECT_EQ(silent.policy.state(), LinkState::Restoring) << silent.now - commandAt << " ms";
        }
        return silent.policy.state() == LinkState::Idle;
      },
      SETTLE_GUARD_MS + 5000));
  EXPECT_LE(silent.now - commandAt, SETTLE_GUARD_MS + 100);
  silent.run(3000);
  EXPECT_EQ(silent.actions(), (std::vector<Action>{Action::SpeakerMode}));
}

TEST(OutputPolicyTest, BootRestoreWithBluetoothChosenSendsNothing) {
  Rig r;
  bootOpened(r);
  r.choice.output = OutputKind::Bluetooth;
  r.choice.haveHeadset = true;
  r.policy.beginRestore(r.now);
  EXPECT_EQ(r.policy.state(), LinkState::Restoring);
  EXPECT_EQ(r.step(), Action::None);
  EXPECT_EQ(r.policy.state(), LinkState::Idle);
  r.run(3000);
  EXPECT_TRUE(r.done.empty());
  EXPECT_EQ(r.policy.state(), LinkState::Idle);
}

TEST(OutputPolicyTest, StartDuringBootRestoreWaitsThenRenews) {
  Rig r;
  bootOpened(r);
  r.settleMs = 3000;  // a slow settle keeps the restore running when the book starts
  r.policy.beginRestore(r.now);
  ASSERT_EQ(r.step(), Action::SpeakerMode);
  r.run(2000);
  ASSERT_EQ(r.policy.state(), LinkState::Restoring);
  const uint32_t asked = r.now;
  const size_t from = r.mark();
  const OutputPoll first = r.request(AudioUser::Audiobook, RequestKind::Start);
  EXPECT_TRUE(hasVerdict(first, Verdict::Working));
  EXPECT_EQ(first.secondsLeft, 45);
  EXPECT_EQ(r.policy.state(), LinkState::Restoring);
  bool restored = false;
  ASSERT_TRUE(r.runUntil(
      [&r, &restored, asked, from] {
        const OutputPoll p = r.poll(AudioUser::Audiobook);
        if (r.policy.state() == LinkState::Restoring) {
          EXPECT_TRUE(r.actions(from).empty()) << "an action while the restore runs";
          EXPECT_TRUE(hasVerdict(p, Verdict::Working));
        } else {
          restored = true;
        }
        if (p.verdict == Verdict::Working) {
          EXPECT_EQ(p.secondsLeft, secondsLeftAt(asked, r.now));
        }
        return p.verdict != Verdict::Working;
      },
      CAP_MS));
  EXPECT_TRUE(restored);
  EXPECT_TRUE(hasVerdict(r.poll(AudioUser::Audiobook), Verdict::Ready));
  EXPECT_EQ(r.actions(from), (std::vector<Action>{Action::RenewSpeaker, Action::Probe}));
  EXPECT_EQ(r.count(Action::SpeakerMode), 1u);
}

TEST(OutputPolicyTest, BootRestoreLeavesALeaseAlone) {
  Rig r;
  r.speakerSettled();
  ASSERT_TRUE(r.lease(AudioUser::Audiobook));
  const size_t from = r.mark();
  r.policy.beginRestore(r.now);
  EXPECT_EQ(r.policy.state(), LinkState::Ready);
  EXPECT_TRUE(hasVerdict(r.poll(AudioUser::Audiobook), Verdict::Ready));
  r.run(2000);
  EXPECT_TRUE(r.policy.leaseHeld());
  EXPECT_TRUE(r.actions(from).empty());
}

TEST(OutputPolicyTest, OffAtBluetoothRoutesToSpeaker) {
  Rig r;
  r.bluetoothLinked();
  ASSERT_TRUE(r.lease(AudioUser::Audiobook));
  const size_t from = r.mark();
  // As the Off action does, with no tick in between: pause the holder, save {Speaker, Off}, then ask.
  r.policy.cancel(AudioUser::Audiobook, r.now);
  r.choice.output = OutputKind::Speaker;
  r.choice.haveHeadset = true;
  r.choice.headphonesOn = false;
  EXPECT_FALSE(hasVerdict(r.request(AudioUser::None, RequestKind::Play), Verdict::Refused));
  EXPECT_FALSE(r.policy.latched());
  ASSERT_TRUE(r.runUntil(
      [&r] {
        EXPECT_FALSE(r.policy.latched()) << ::testing::PrintToString(r.policy.cause());
        return r.poll(AudioUser::None).verdict != Verdict::Working;
      },
      CAP_MS));
  EXPECT_TRUE(hasVerdict(r.poll(AudioUser::None), Verdict::Ready));
  EXPECT_TRUE(r.policy.readyShown());
  const std::vector<Action> sent = r.actions(from);
  ASSERT_FALSE(sent.empty());
  EXPECT_EQ(sent[0], Action::SpeakerMode);
  for (const Action a : sent) {
    EXPECT_FALSE(isHeadsetCommand(a)) << ::testing::PrintToString(a);
  }
}

TEST(OutputPolicyTest, OffDuringPickSavedRestoresSpeaker) {
  Rig r;
  r.speakerSettled();
  ASSERT_TRUE(searchAndPick(r));
  ASSERT_EQ(r.policy.state(), LinkState::Pairing);
  const size_t from = r.mark();
  r.choice.headphonesOn = false;
  EXPECT_EQ(r.step(), Action::SpeakerMode);
  EXPECT_EQ(r.policy.state(), LinkState::Restoring);
  ASSERT_TRUE(r.runUntil([&r] { return r.policy.state() == LinkState::Idle; }, 30000));
  r.run(3000);
  EXPECT_EQ(r.actions(from), (std::vector<Action>{Action::SpeakerMode}));
}

}  // namespace
