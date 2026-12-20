#pragma once
// The audio module's link state machine: one request at a time, a 45 s budget per request, typed
// refusals, and the search/pick flow. Pure: the host tests drive it with a fake clock and scripted
// module facts. OutputLink performs the actions it returns.
#include <AudioOwnerCore.h>  // AudioUser; AudioUser::None is a user action from the Audio Output screen
#include <OutputCause.h>

#include <cstdint>

namespace audiocore {

enum class OutputKind : uint8_t { Speaker, Bluetooth };
enum class RequestKind : uint8_t {
  Start,     // a book or session starts: the speaker commands are re-sent once
  Play,      // Play, Resume, Connect Now, Test Sound or an output change: one connect, one re-link at most
  Continue,  // the holder restarts its own stream: no connect, no re-link, and only on an unbroken link
};
enum class LinkState : uint8_t {
  Closed,
  Idle,
  WaitGap,
  Switching,
  Connecting,
  Linked,
  Checking,
  Ready,
  Lost,
  Failed,
  Pairing,
  Restoring
};
enum class PairPhase : uint8_t { None, Scanning, ScanDone, Picking, PickSaved, PickFailed };
enum class ModuleLink : uint8_t { None, Scanning, Connecting, Connected, Failed };  // = HalAudio::Link
enum class LinkEnd : uint8_t { None, Timeout, NoReply };                            // = HalAudio::LinkEnd
enum class ProbeResult : uint8_t { Ok, NoClock, NoChannel, WriterBusy };            // = HalAudio::Probe
enum class CmdResult : uint8_t { Queued, NotNeeded, Refused };                      // = HalAudio::Cmd
enum class Action : uint8_t {
  None,
  Open,          // halAudio.begin()
  SpeakerMode,   // selectOutput(Speaker)
  RenewSpeaker,  // renewSpeakerMode()
  ConnectSaved,  // selectOutput(Headphones), then connect(saved address)
  Relink,        // relink(saved address)
  Scan,          // selectOutput(Headphones), then startScan()
  ConnectPick,   // selectOutput(Headphones), then connect(pick)
  Probe,         // probeClock(); the result comes back through onProbe()
  PlayTone,      // playTestTone(1000 ms, volume)
  SavePick,      // save the pick's address and name; repeated until onPickSaved()
};
enum class Verdict : uint8_t { None, Working, Ready, Refused };

struct ModuleFacts {  // HalAudio queries, read once per tick
  bool open = false;
  OutputKind halOutput = OutputKind::Speaker;  // HalAudio::output(): the mode the driver selected
  bool modeKnown = false;                      // the module is in halOutput's mode and no queued command changes it
  bool modeSettled = false;                    // modeKnown, and the settle time has passed
  bool commandsQueued = false;
  uint32_t commandsSent = 0;  // monotonic
  ModuleLink link = ModuleLink::None;
  LinkEnd linkEnd = LinkEnd::None;
  bool headsetConnected = false;
  bool headsetReady = false;
  uint32_t linkDrops = 0;      // monotonic: the headset link was lost, by any cause
  bool linkedToSaved = false;  // the address last connected is the saved headset
  bool linkedToPick = false;   // the address last connected is the pick
  bool busy = false;           // HalAudio::isBusy(): a scan, or a connect we started, runs
  bool clockConfirmed = false;
  uint32_t rxBytes = 0;  // since boot
  bool streaming = false;
  uint32_t stallMs = 0;  // HalAudio::stallMs()
};
struct Choice {  // the user's settings
  OutputKind output = OutputKind::Speaker;
  bool haveHeadset = false;
  bool headphonesOn = true;  // false refuses every Bluetooth request and headset command
};
struct OutputPoll {
  Verdict verdict = Verdict::None;  // None: no request by this user
  OutputCause cause = OutputCause::None;
  LinkState state = LinkState::Idle;
  uint8_t secondsLeft = 0;  // of the request's budget, while Working; never increases
};

// Main loop only. Every time is a millisecond counter that may wrap; differences are signed.
class OutputPolicy {
 public:
  static constexpr uint32_t REQUEST_CAP_MS = 45000;     // one budget per request
  static constexpr uint32_t CONNECT_MS = 15000;         // = metalio_bt::CONNECT_TIMEOUT_MS
  static constexpr uint32_t CONNECT_SLACK_MS = 1000;    // guard after HalAudio's own connect timeout
  static constexpr uint32_t CONNECT_WORST_MS = 19000;   // one connect of ours from headset mode not yet set
  static constexpr uint32_t CHECK_RETRY_MS = 1500;      // between clock checks
  static constexpr uint32_t STALL_MS = 2000;            // short writes while streaming before OutputStalled
  static constexpr uint32_t RELINK_WORST_MS = 21500;    // a re-link through to its clock check
  static constexpr uint32_t RESTORE_FREE_MS = 30000;    // Restoring waits this long for a scan or pick to end
  static constexpr uint32_t RESTORE_SETTLE_MS = 10000;  // from Restoring's speaker command to Idle at most
  static constexpr uint32_t PROGRESS_STEP_MS = 2000;    // revision() cadence while a request works
  static constexpr uint8_t MAX_REROUTES = 2;            // NotNeeded results in a row before Failed(ModuleBusy)

  OutputPoll request(AudioUser who, RequestKind kind, const Choice& c, const ModuleFacts& f, uint32_t now);
  OutputPoll poll(AudioUser who, uint32_t now) const;
  void cancel(AudioUser who, uint32_t now);           // drops who's request in any state; queued commands still go out
  static OutputCause refusalAtOnce(const Choice& c);  // NoHeadset, HeadphonesOff or None

  bool canPair(const Choice& c, const ModuleFacts& f) const;
  bool canPick(const Choice& c, const ModuleFacts& f) const;  // a search or pick ended, the module is free
  bool startScan(const Choice& c, const ModuleFacts& f, uint32_t now);
  bool startPick(const Choice& c, const ModuleFacts& f, uint32_t now);
  void endPairing(uint32_t now);    // Pairing only: starts Restoring; any other state is left as it is
  void beginRestore(uint32_t now);  // Restoring from Idle, Closed or Pairing
  void wantTone();                  // the running user request plays the tone once it succeeds
  void dropTone();

  Action tick(const Choice& c, const ModuleFacts& f, uint32_t now);  // at most one action per call
  void onCommand(Action a, CmdResult r, uint32_t now);
  void onProbe(ProbeResult r, uint32_t now);
  void onStreamFailed(OutputCause cause, uint32_t now);
  void onStreamStopped(uint32_t now);
  void onPickSaved(uint32_t now);
  // The test tone's result: None when it played, else why not (the user request ends with that cause).
  void onTone(OutputCause cause, uint32_t now);

  LinkState state() const { return state_; }
  OutputCause cause() const { return latched() ? cause_ : OutputCause::None; }  // of a latched request
  bool hasRequest() const { return hasRequest_; }
  AudioUser requester() const { return req_.who; }  // valid when hasRequest()
  // A request from Closed to Checking, or one waiting behind Restoring.
  bool working() const { return hasRequest_ && (state_ <= LinkState::Checking || state_ == LinkState::Restoring); }
  bool leaseHeld() const { return state_ == LinkState::Ready; }
  bool latched() const { return state_ == LinkState::Lost || state_ == LinkState::Failed; }
  bool readyShown() const { return readyShown_; }  // a user request succeeded and no request ran since
  PairPhase pairPhase() const { return phase_; }
  uint8_t pickSecondsLeft(uint32_t now) const;  // of a running pick's budget; 0 otherwise
  bool pairingBusy() const {                    // Scanning, Picking or Restoring
    return state_ == LinkState::Restoring ||
           (state_ == LinkState::Pairing && (phase_ == PairPhase::Scanning || phase_ == PairPhase::Picking));
  }
  Action lastAction() const { return lastAction_; }  // the working request's last action, for its progress text
  uint8_t checkStep() const { return req_.step; }
  uint32_t revision() const { return revision_; }  // every change, and every PROGRESS_STEP_MS while working
  // When the working request's progress last stepped: a countdown read at this time moves every
  // PROGRESS_STEP_MS, not with every module event.
  uint32_t progressAt() const { return progressAt_; }

 private:
  struct Request {
    AudioUser who = AudioUser::None;
    RequestKind kind = RequestKind::Play;
    uint32_t start = 0;
    uint32_t rxAtStart = 0;
    bool renewed = false;      // the speaker commands were queued for this request
    bool connectSent = false;  // a connect of ours was queued for this request
    bool relinked = false;
    uint8_t step = 0;      // clock check ladder
    uint8_t reroutes = 0;  // NotNeeded results in a row
  };

  // Moves revision_ when anything shown changed during a call.
  struct Revise {
    OutputPolicy& policy;
    const uint32_t before;
    explicit Revise(OutputPolicy& p) : policy(p), before(p.shown()) {}
    ~Revise() {
      if (policy.shown() != before) policy.revision_++;
    }
  };

  static int32_t since(const uint32_t from, const uint32_t now) { return static_cast<int32_t>(now - from); }
  static bool reached(const uint32_t from, const uint32_t now, const uint32_t ms) {
    return since(from, now) >= static_cast<int32_t>(ms);
  }
  int32_t budgetLeft(const uint32_t now) const { return static_cast<int32_t>(REQUEST_CAP_MS) - since(req_.start, now); }
  uint32_t shown() const;
  bool continueAllowed(AudioUser who, const ModuleFacts& f) const;
  bool dropsSince(AudioUser who, const ModuleFacts& f) const;  // the link dropped since who's last Ready
  // A Continue whose link dropped after it was accepted, even if the module linked again since. A
  // Continue is accepted only on a ready link, so it is routed straight to Checking, which checks this.
  bool continueBroken(const Choice& c, const ModuleFacts& f) const;
  void record(AudioUser who, RequestKind kind, const ModuleFacts& f, uint32_t now);
  void clearRequest(LinkState next);
  void route(const Choice& c, const ModuleFacts& f, uint32_t now);
  void issue(Action a, LinkState next);
  void enterChecking(uint32_t now);
  void succeed();
  void latch(LinkState s, OutputCause cause);
  void noClock(uint32_t now);
  bool expired(const Choice& c, const ModuleFacts& f, uint32_t now);
  OutputCause capCause(const ModuleFacts& f) const;
  Action emit();
  Action tickRequest(const Choice& c, const ModuleFacts& f, uint32_t now);
  void advance(const Choice& c, const ModuleFacts& f, uint32_t now);
  Action tickLease(const Choice& c, const ModuleFacts& f);
  Action tickPairing(const ModuleFacts& f, uint32_t now);
  Action tickRestoring(const Choice& c, const ModuleFacts& f, uint32_t now);
  Action finishRestore(const Choice& c, const ModuleFacts& f, uint32_t now);
  void onPairingCommand(Action a, CmdResult r);

  LinkState state_ = LinkState::Closed;
  OutputCause cause_ = OutputCause::None;
  bool hasRequest_ = false;
  Request req_;
  Action pending_ = Action::None;   // chosen by a route or a result; the next tick returns it
  Action awaiting_ = Action::None;  // returned, and its result has not come back yet
  Action lastAction_ = Action::None;
  bool rerouteDue_ = false;
  bool probeOk_ = false;  // a probe passed; the tone waits for the next tick's checks
  bool readyShown_ = false;
  bool toneWanted_ = false;
  uint32_t sentAtIssue_ = 0;
  uint32_t connectSince_ = 0;
  uint32_t checkAt_ = 0;
  uint32_t progressAt_ = 0;
  uint32_t revision_ = 0;

  // Facts of the last tick, for results that arrive after it.
  uint32_t sentSeen_ = 0;
  uint32_t dropsSeen_ = 0;
  OutputKind chosenSeen_ = OutputKind::Speaker;

  // linkDrops at each feature's last Ready on Bluetooth; epochSet_ false means none yet.
  uint32_t readyEpoch_[4] = {};
  bool epochSet_[4] = {};

  PairPhase phase_ = PairPhase::None;
  bool scanSent_ = false;
  bool pickSent_ = false;
  uint32_t pickAt_ = 0;
  bool restoreSent_ = false;   // Restoring's speaker command went out
  uint32_t restoreSince_ = 0;  // Restoring's start, then its speaker command
};

inline OutputCause OutputPolicy::refusalAtOnce(const Choice& c) {
  if (c.output != OutputKind::Bluetooth) return OutputCause::None;
  if (!c.headphonesOn) return OutputCause::HeadphonesOff;
  if (!c.haveHeadset) return OutputCause::NoHeadset;
  return OutputCause::None;
}

inline OutputPoll OutputPolicy::request(const AudioUser who, const RequestKind kind, const Choice& c,
                                        const ModuleFacts& f, const uint32_t now) {
  const Revise revise{*this};
  OutputPoll refused;
  refused.verdict = Verdict::Refused;
  refused.state = state_;
  refused.cause = refusalAtOnce(c);
  if (refused.cause != OutputCause::None) return refused;

  const bool feature = who != AudioUser::None;
  const bool active = working() || leaseHeld();
  bool leavePairing = false;
  if (active && req_.who == who) {
    if (feature) return poll(who, now);
    // A user request replaces the running user request.
  } else if (active) {
    // A feature joins a user request that is still setting up, keeping its budget.
    const bool joins = feature && kind != RequestKind::Continue && req_.who == AudioUser::None &&
                       state_ <= LinkState::Checking && !toneWanted_;
    if (!joins) {
      refused.cause = OutputCause::ModuleBusy;
      return refused;
    }
    req_.who = who;
    return poll(who, now);
  } else {
    if (!feature && f.streaming) {
      refused.cause = OutputCause::ModuleBusy;
      return refused;
    }
    if (state_ == LinkState::Pairing) {
      if (feature || pairingBusy()) {
        refused.cause = feature ? OutputCause::Pairing : OutputCause::ModuleBusy;
        return refused;
      }
      leavePairing = true;  // the route puts the module on the chosen output, so no Restoring
    }
  }

  if (kind == RequestKind::Continue && c.output == OutputKind::Bluetooth && !continueAllowed(who, f)) {
    refused.cause = OutputCause::HeadphonesLost;
    return refused;
  }
  if (leavePairing) phase_ = PairPhase::None;
  record(who, kind, f, now);
  if (state_ == LinkState::Restoring) return poll(who, now);  // routed when Restoring ends

  pending_ = Action::None;
  awaiting_ = Action::None;
  rerouteDue_ = false;
  cause_ = OutputCause::None;
  route(c, f, now);
  return poll(who, now);
}

inline OutputPoll OutputPolicy::poll(const AudioUser who, const uint32_t now) const {
  OutputPoll p;
  p.state = state_;
  if (hasRequest_ && req_.who == who) {
    if (working()) {
      p.verdict = Verdict::Working;
      int32_t left = budgetLeft(now);
      if (left > static_cast<int32_t>(REQUEST_CAP_MS)) left = static_cast<int32_t>(REQUEST_CAP_MS);
      if (left > 0) p.secondsLeft = static_cast<uint8_t>((left + 999) / 1000);  // whole seconds, rounded up
    } else if (leaseHeld()) {
      p.verdict = Verdict::Ready;
    } else if (latched()) {
      p.verdict = Verdict::Refused;
      p.cause = cause_;
    }
  } else if (who == AudioUser::None && readyShown_) {
    p.verdict = Verdict::Ready;
  }
  return p;
}

inline void OutputPolicy::cancel(const AudioUser who, const uint32_t now) {
  (void)now;
  if (!hasRequest_ || req_.who != who) return;
  const Revise revise{*this};
  toneWanted_ = false;
  if (state_ == LinkState::Restoring) {
    // Restoring continues without the request that waited for it.
    hasRequest_ = false;
    req_ = Request{};
    return;
  }
  clearRequest(LinkState::Idle);
}

inline bool OutputPolicy::canPair(const Choice& c, const ModuleFacts& f) const {
  const bool userWorking = working() && req_.who == AudioUser::None;
  return !pairingBusy() && !userWorking && c.headphonesOn && !f.busy;
}

inline bool OutputPolicy::startScan(const Choice& c, const ModuleFacts& f, const uint32_t now) {
  (void)now;
  if (!canPair(c, f) || working() || leaseHeld()) return false;
  const Revise revise{*this};
  clearRequest(LinkState::Pairing);
  readyShown_ = false;
  phase_ = PairPhase::Scanning;
  scanSent_ = false;
  pending_ = Action::Scan;
  return true;
}

inline bool OutputPolicy::canPick(const Choice& c, const ModuleFacts& f) const {
  const bool pickable =
      phase_ == PairPhase::ScanDone || phase_ == PairPhase::PickSaved || phase_ == PairPhase::PickFailed;
  return c.headphonesOn && state_ == LinkState::Pairing && pickable && !f.busy;
}

inline uint8_t OutputPolicy::pickSecondsLeft(const uint32_t now) const {
  if (state_ != LinkState::Pairing || phase_ != PairPhase::Picking) return 0;
  const int32_t left = static_cast<int32_t>(REQUEST_CAP_MS) - since(pickAt_, now);
  return left > 0 ? static_cast<uint8_t>((left + 999) / 1000) : 0;  // whole seconds, rounded up
}

inline bool OutputPolicy::startPick(const Choice& c, const ModuleFacts& f, const uint32_t now) {
  if (!canPick(c, f)) return false;
  const Revise revise{*this};
  phase_ = PairPhase::Picking;
  pickAt_ = now;
  pickSent_ = false;
  pending_ = Action::ConnectPick;
  awaiting_ = Action::None;
  return true;
}

inline void OutputPolicy::endPairing(const uint32_t now) {
  if (state_ == LinkState::Pairing) beginRestore(now);
}

inline void OutputPolicy::beginRestore(const uint32_t now) {
  if (state_ != LinkState::Idle && state_ != LinkState::Closed && state_ != LinkState::Pairing) return;
  const Revise revise{*this};
  // A request recorded in Closed now waits behind Restoring.
  state_ = LinkState::Restoring;
  restoreSince_ = now;
  restoreSent_ = false;
  pending_ = Action::None;
  awaiting_ = Action::None;
  rerouteDue_ = false;
}

inline void OutputPolicy::wantTone() {
  const Revise revise{*this};
  toneWanted_ = true;
}

inline void OutputPolicy::dropTone() {
  const Revise revise{*this};
  toneWanted_ = false;
}

inline Action OutputPolicy::tick(const Choice& c, const ModuleFacts& f, const uint32_t now) {
  const Revise revise{*this};
  sentSeen_ = f.commandsSent;
  dropsSeen_ = f.linkDrops;
  chosenSeen_ = c.output;

  Action a = Action::None;
  if (state_ == LinkState::Pairing && !c.headphonesOn) beginRestore(now);
  if (state_ == LinkState::Pairing) {
    a = tickPairing(f, now);
  } else if (state_ == LinkState::Restoring) {
    a = tickRestoring(c, f, now);
  } else if (working()) {
    a = tickRequest(c, f, now);
  } else if (leaseHeld()) {
    a = tickLease(c, f);
  } else if (state_ == LinkState::Closed && f.open) {
    state_ = LinkState::Idle;
  }

  if (working() && reached(progressAt_, now, PROGRESS_STEP_MS)) {
    progressAt_ = now;
    revision_++;
  }
  return a;
}

inline void OutputPolicy::onCommand(const Action a, const CmdResult r, const uint32_t now) {
  (void)now;
  // The test tone reports through onTone().
  if (a == Action::None || a == Action::PlayTone || a != awaiting_) return;
  const Revise revise{*this};
  awaiting_ = Action::None;
  if (state_ == LinkState::Pairing) {
    onPairingCommand(a, r);
    return;
  }
  if (!working()) return;
  if (a == Action::Open) {
    // Opened: Closed routes once the facts show the bus open.
    if (r == CmdResult::Refused) latch(LinkState::Failed, OutputCause::NoBus);
    return;
  }
  switch (r) {
    case CmdResult::Queued:
      // A re-link connects too: after it, no further connect of ours in this request.
      if (a == Action::ConnectSaved || a == Action::Relink) req_.connectSent = true;
      req_.reroutes = 0;
      sentAtIssue_ = sentSeen_;
      state_ = LinkState::WaitGap;
      break;
    case CmdResult::NotNeeded:
      if (++req_.reroutes > MAX_REROUTES) {
        latch(LinkState::Failed, OutputCause::ModuleBusy);
      } else {
        rerouteDue_ = true;
      }
      break;
    case CmdResult::Refused:
      latch(LinkState::Failed, OutputCause::ModuleBusy);
      break;
  }
}

inline void OutputPolicy::onProbe(const ProbeResult r, const uint32_t now) {
  if (awaiting_ != Action::Probe) return;
  const Revise revise{*this};
  awaiting_ = Action::None;
  if (!working() || state_ != LinkState::Checking) return;
  req_.reroutes = 0;
  switch (r) {
    case ProbeResult::Ok:
      // The tone is played from tick(), after the facts are checked once more.
      if (req_.who == AudioUser::None && toneWanted_) {
        probeOk_ = true;
      } else {
        succeed();
      }
      break;
    case ProbeResult::NoChannel:
      latch(LinkState::Failed, OutputCause::NoDmaMemory);
      break;
    case ProbeResult::WriterBusy:
      latch(LinkState::Failed, OutputCause::WriterBusy);
      break;
    case ProbeResult::NoClock:
      noClock(now);
      break;
  }
}

inline void OutputPolicy::onStreamFailed(const OutputCause cause, const uint32_t now) {
  (void)now;
  if (!leaseHeld()) return;
  const Revise revise{*this};
  latch(LinkState::Failed, cause);
}

inline void OutputPolicy::onStreamStopped(const uint32_t now) {
  (void)now;
  if (!leaseHeld()) return;
  const Revise revise{*this};
  clearRequest(LinkState::Idle);
}

inline void OutputPolicy::onPickSaved(const uint32_t now) {
  (void)now;
  const bool pairing = state_ == LinkState::Pairing || state_ == LinkState::Restoring;
  if (!pairing || phase_ != PairPhase::Picking) return;
  const Revise revise{*this};
  phase_ = PairPhase::PickSaved;
}

inline void OutputPolicy::onTone(const OutputCause cause, const uint32_t now) {
  (void)now;
  if (awaiting_ != Action::PlayTone) return;
  const Revise revise{*this};
  awaiting_ = Action::None;
  if (cause != OutputCause::None) {
    latch(LinkState::Failed, cause);
    return;
  }
  toneWanted_ = false;
  clearRequest(LinkState::Idle);
  readyShown_ = true;
}

inline uint32_t OutputPolicy::shown() const {
  return static_cast<uint32_t>(state_) | static_cast<uint32_t>(cause_) << 4 | static_cast<uint32_t>(phase_) << 9 |
         static_cast<uint32_t>(hasRequest_) << 12 | static_cast<uint32_t>(req_.who) << 13 |
         static_cast<uint32_t>(readyShown_) << 15 | static_cast<uint32_t>(req_.step) << 16 |
         static_cast<uint32_t>(lastAction_) << 18 | static_cast<uint32_t>(toneWanted_) << 22;
}

inline bool OutputPolicy::continueAllowed(const AudioUser who, const ModuleFacts& f) const {
  const auto i = static_cast<uint8_t>(who);
  return f.halOutput == OutputKind::Bluetooth && f.headsetReady && f.linkedToSaved && epochSet_[i] &&
         readyEpoch_[i] == f.linkDrops;
}

inline bool OutputPolicy::dropsSince(const AudioUser who, const ModuleFacts& f) const {
  const auto i = static_cast<uint8_t>(who);
  return epochSet_[i] && readyEpoch_[i] != f.linkDrops;
}

inline bool OutputPolicy::continueBroken(const Choice& c, const ModuleFacts& f) const {
  return req_.kind == RequestKind::Continue && c.output == OutputKind::Bluetooth && dropsSince(req_.who, f);
}

inline void OutputPolicy::record(const AudioUser who, const RequestKind kind, const ModuleFacts& f,
                                 const uint32_t now) {
  req_ = Request{};
  req_.who = who;
  req_.kind = kind;
  req_.start = now;
  req_.rxAtStart = f.rxBytes;
  hasRequest_ = true;
  readyShown_ = false;
  lastAction_ = Action::None;
  probeOk_ = false;
  progressAt_ = now;
  toneWanted_ = false;  // a tone belongs to the request it was asked with
}

inline void OutputPolicy::clearRequest(const LinkState next) {
  state_ = next;
  cause_ = OutputCause::None;
  hasRequest_ = false;
  req_ = Request{};
  pending_ = Action::None;
  awaiting_ = Action::None;
  rerouteDue_ = false;
  probeOk_ = false;
}

inline void OutputPolicy::route(const Choice& c, const ModuleFacts& f, const uint32_t now) {
  if (!f.open) {
    issue(Action::Open, LinkState::Closed);
  } else if (c.output == OutputKind::Speaker) {
    if (f.halOutput != OutputKind::Speaker) {
      issue(Action::SpeakerMode, LinkState::Switching);
    } else if (!f.modeKnown && !f.commandsQueued) {
      req_.renewed = true;
      issue(Action::RenewSpeaker, LinkState::Switching);
    } else if (!f.modeKnown) {
      req_.renewed = true;  // the queued switch sends the speaker commands
      state_ = LinkState::Switching;
    } else if (req_.kind == RequestKind::Start && !req_.renewed) {
      req_.renewed = true;
      issue(Action::RenewSpeaker, LinkState::Switching);
    } else if (!f.modeSettled) {
      state_ = LinkState::Switching;
    } else {
      enterChecking(now);
    }
  } else if (f.halOutput != OutputKind::Bluetooth) {
    issue(Action::ConnectSaved, LinkState::Switching);
  } else if (f.headsetReady && f.linkedToSaved) {
    enterChecking(now);
  } else if (f.headsetConnected && f.linkedToSaved) {
    state_ = LinkState::Linked;
  } else if (f.link == ModuleLink::Connecting) {
    // The module retries, or a connect of ours is queued: no command of ours yet.
    state_ = LinkState::Connecting;
    connectSince_ = now;
  } else {
    issue(Action::ConnectSaved, LinkState::Switching);
  }
}

inline void OutputPolicy::issue(const Action a, const LinkState next) {
  pending_ = a;
  state_ = next;
}

inline void OutputPolicy::enterChecking(const uint32_t now) {
  state_ = LinkState::Checking;
  checkAt_ = now + (req_.step > 0 ? CHECK_RETRY_MS : 0);
  probeOk_ = false;
}

inline void OutputPolicy::succeed() {
  if (req_.who != AudioUser::None) {
    state_ = LinkState::Ready;
    if (chosenSeen_ == OutputKind::Bluetooth) {
      const auto i = static_cast<uint8_t>(req_.who);
      readyEpoch_[i] = dropsSeen_;
      epochSet_[i] = true;
    }
  } else if (toneWanted_) {
    pending_ = Action::PlayTone;
  } else {
    clearRequest(LinkState::Idle);
    readyShown_ = true;
  }
}

// The request stays recorded so poll(who) reports the cause until cancel() or another request.
inline void OutputPolicy::latch(const LinkState s, const OutputCause cause) {
  state_ = s;
  cause_ = cause;
  pending_ = Action::None;
  awaiting_ = Action::None;
  rerouteDue_ = false;
  probeOk_ = false;
  toneWanted_ = false;
  phase_ = PairPhase::None;
}

// Speaker: probe, speaker commands again, probe, wait, probe. Bluetooth: probe, wait, probe, one re-link
// when it fits the budget, probe.
inline void OutputPolicy::noClock(const uint32_t now) {
  if (chosenSeen_ == OutputKind::Speaker) {
    if (req_.step == 0) {
      req_.step = 1;
      req_.renewed = true;
      issue(Action::RenewSpeaker, LinkState::Switching);
    } else if (req_.step == 1) {
      req_.step = 2;
      checkAt_ = now + CHECK_RETRY_MS;
    } else {
      latch(LinkState::Failed, OutputCause::NoClock);
    }
    return;
  }
  if (req_.step == 0) {
    req_.step = 1;
    checkAt_ = now + CHECK_RETRY_MS;
  } else if (req_.step == 1 && req_.kind != RequestKind::Continue && !req_.relinked &&
             budgetLeft(now) >= static_cast<int32_t>(RELINK_WORST_MS)) {
    req_.relinked = true;
    req_.step = 2;
    issue(Action::Relink, LinkState::Switching);
  } else {
    latch(LinkState::Failed, OutputCause::NoClock);
  }
}

// The budget and the Off gate end a working request, including one waiting behind Restoring.
inline bool OutputPolicy::expired(const Choice& c, const ModuleFacts& f, const uint32_t now) {
  if (reached(req_.start, now, REQUEST_CAP_MS)) {
    latch(LinkState::Failed, capCause(f));
    return true;
  }
  if (c.output == OutputKind::Bluetooth && !c.headphonesOn) {
    latch(LinkState::Failed, OutputCause::HeadphonesOff);
    return true;
  }
  return false;
}

inline OutputCause OutputPolicy::capCause(const ModuleFacts& f) const {
  switch (state_) {
    case LinkState::Connecting:
      return f.rxBytes != req_.rxAtStart ? OutputCause::NoAnswer : OutputCause::ModuleSilent;
    case LinkState::Linked:
    case LinkState::Checking:
      return OutputCause::NoClock;
    default:
      return OutputCause::ModuleBusy;
  }
}

inline Action OutputPolicy::emit() {
  const Action a = pending_;
  pending_ = Action::None;
  if (working()) lastAction_ = a;
  awaiting_ = a;
  return a;
}

inline Action OutputPolicy::tickRequest(const Choice& c, const ModuleFacts& f, const uint32_t now) {
  if (expired(c, f, now)) return Action::None;
  // Without the last action's result the policy cannot tell what the module does; the budget ends it.
  if (awaiting_ != Action::None) return Action::None;
  // Transitions run on until one returns an action or the state stops changing.
  for (uint8_t i = 0; i < 8; i++) {
    if (pending_ == Action::ConnectSaved || pending_ == Action::Relink) {
      // Headphones Off: no headset command, whatever the chosen output.
      if (!c.headphonesOn) {
        latch(LinkState::Failed, OutputCause::HeadphonesOff);
        return Action::None;
      }
    }
    if (pending_ != Action::None) return emit();
    if (rerouteDue_) {
      rerouteDue_ = false;
      route(c, f, now);
      continue;
    }
    const LinkState was = state_;
    advance(c, f, now);
    if (pending_ == Action::None && (state_ == was || !working())) break;
  }
  return Action::None;
}

inline void OutputPolicy::advance(const Choice& c, const ModuleFacts& f, const uint32_t now) {
  const bool bluetooth = c.output == OutputKind::Bluetooth;
  const bool linked = f.headsetConnected && f.linkedToSaved;
  switch (state_) {
    case LinkState::Closed:
      if (f.open) route(c, f, now);
      break;
    case LinkState::WaitGap:
      if (f.commandsSent != sentAtIssue_) state_ = LinkState::Switching;
      break;
    case LinkState::Switching:
      if (!bluetooth) {
        if (!f.commandsQueued && f.modeSettled) enterChecking(now);
      } else if (linked) {
        state_ = LinkState::Linked;
      } else if (!f.commandsQueued) {
        state_ = LinkState::Connecting;
        connectSince_ = now;
      }
      break;
    case LinkState::Connecting: {
      const bool noLink = !f.headsetConnected && f.link != ModuleLink::Connecting;
      if (linked) {
        state_ = LinkState::Linked;
      } else if (noLink && !req_.connectSent && budgetLeft(now) >= static_cast<int32_t>(CONNECT_WORST_MS)) {
        pending_ = Action::ConnectSaved;  // the module's own retry ended without a link
      } else if (f.link == ModuleLink::Failed && f.linkEnd == LinkEnd::Timeout) {
        latch(LinkState::Failed, OutputCause::HeadsetNotFound);
      } else if (noLink || reached(connectSince_, now, CONNECT_MS + CONNECT_SLACK_MS)) {
        latch(LinkState::Failed, f.rxBytes != req_.rxAtStart ? OutputCause::NoAnswer : OutputCause::ModuleSilent);
      }
      // Otherwise the module's RECONNECT and CONNECTING lines count inside its own timeout.
      break;
    }
    case LinkState::Linked:
      if (!f.headsetConnected) {
        latch(LinkState::Lost, OutputCause::HeadphonesLost);
      } else if (f.headsetReady) {
        enterChecking(now);
      }
      break;
    case LinkState::Checking: {
      const bool setupReady = bluetooth ? f.headsetReady && f.linkedToSaved : !f.commandsQueued && f.modeSettled;
      if (bluetooth && (!f.headsetConnected || continueBroken(c, f))) {
        latch(LinkState::Lost, OutputCause::HeadphonesLost);
      } else if (f.halOutput != c.output) {
        latch(LinkState::Failed, OutputCause::OutputChanged);
      } else if (f.streaming || !setupReady) {
        // Never a probe while a stream runs; the budget ends the wait.
      } else if (f.clockConfirmed || probeOk_) {
        succeed();
      } else if (since(checkAt_, now) >= 0) {
        pending_ = Action::Probe;
      }
      break;
    }
    default:
      break;
  }
}

inline Action OutputPolicy::tickLease(const Choice& c, const ModuleFacts& f) {
  const bool bluetooth = c.output == OutputKind::Bluetooth;
  if (bluetooth && !c.headphonesOn) {
    latch(LinkState::Failed, OutputCause::HeadphonesOff);
  } else if (bluetooth && (!f.headsetConnected || dropsSince(req_.who, f))) {
    // Also a drop and a re-link that both happened between two ticks.
    latch(LinkState::Lost, OutputCause::HeadphonesLost);
  } else if (f.halOutput != c.output) {
    latch(LinkState::Failed, OutputCause::OutputChanged);
  } else if (!bluetooth && !f.modeKnown) {
    // Only HalAudio's late-connect renew changes the speaker mode under a lease.
    latch(LinkState::Failed, OutputCause::SpeakerReset);
  } else if (f.streaming && f.stallMs >= STALL_MS) {
    latch(LinkState::Failed, OutputCause::OutputStalled);
  } else if (!f.streaming && !f.clockConfirmed) {
    // The holder asks again with a Continue, which checks the link epoch.
    clearRequest(LinkState::Idle);
  }
  return Action::None;
}

inline Action OutputPolicy::tickPairing(const ModuleFacts& f, const uint32_t now) {
  if (phase_ == PairPhase::Scanning) {
    if (pending_ == Action::Scan) return emit();
    if (awaiting_ != Action::None) return Action::None;
    if (!scanSent_) {
      if (f.commandsSent == sentAtIssue_) return Action::None;
      scanSent_ = true;
    }
    // The list is shown; the module stays in headset mode.
    if (!f.busy && f.link != ModuleLink::Scanning) phase_ = PairPhase::ScanDone;
    return Action::None;
  }
  if (phase_ != PairPhase::Picking) return Action::None;
  if (reached(pickAt_, now, REQUEST_CAP_MS)) {
    phase_ = PairPhase::PickFailed;
    pending_ = Action::None;
    awaiting_ = Action::None;
    return Action::None;
  }
  if (pending_ == Action::ConnectPick) return emit();
  if (awaiting_ != Action::None) return Action::None;
  if (!pickSent_) {
    if (f.commandsSent == sentAtIssue_) return Action::None;
    pickSent_ = true;
  }
  // The pick is saved as the headset; the output choice is never written here.
  if (f.headsetConnected && f.linkedToPick) return Action::SavePick;
  if (f.link == ModuleLink::Failed || (!f.busy && f.link != ModuleLink::Connecting && !f.headsetConnected)) {
    phase_ = PairPhase::PickFailed;
  }
  return Action::None;
}

inline void OutputPolicy::onPairingCommand(const Action a, const CmdResult r) {
  if (a == Action::Scan && phase_ == PairPhase::Scanning) {
    if (r == CmdResult::Refused) {
      phase_ = PairPhase::ScanDone;  // with an empty list
    } else if (r == CmdResult::NotNeeded) {
      scanSent_ = true;
    } else {
      sentAtIssue_ = sentSeen_;
    }
  } else if (a == Action::ConnectPick && phase_ == PairPhase::Picking) {
    if (r == CmdResult::Refused) {
      phase_ = PairPhase::PickFailed;
    } else if (r == CmdResult::NotNeeded) {
      pickSent_ = true;  // already linked or connecting to the pick
    } else {
      sentAtIssue_ = sentSeen_;
    }
  }
}

// Waits for a running scan or pick, saves a linked pick, then returns the module to the speaker when
// the speaker is chosen. A request recorded meanwhile is routed at the end.
inline Action OutputPolicy::tickRestoring(const Choice& c, const ModuleFacts& f, const uint32_t now) {
  if (hasRequest_ && expired(c, f, now)) return Action::None;
  if (restoreSent_) {
    const bool settled = f.halOutput == OutputKind::Speaker && f.modeSettled;
    if (settled || reached(restoreSince_, now, RESTORE_SETTLE_MS)) return finishRestore(c, f, now);
    return Action::None;
  }
  const bool waiting = !reached(restoreSince_, now, RESTORE_FREE_MS);
  if (waiting && phase_ == PairPhase::Picking && f.headsetConnected && f.linkedToPick) return Action::SavePick;
  if (waiting && f.busy) return Action::None;
  if (c.output == OutputKind::Speaker && (f.halOutput != OutputKind::Speaker || !f.modeKnown)) {
    restoreSent_ = true;
    restoreSince_ = now;
    return Action::SpeakerMode;
  }
  // Bluetooth chosen: a linked pick stays up and no connect is sent.
  return finishRestore(c, f, now);
}

inline Action OutputPolicy::finishRestore(const Choice& c, const ModuleFacts& f, const uint32_t now) {
  state_ = LinkState::Idle;
  phase_ = PairPhase::None;
  restoreSent_ = false;
  if (!hasRequest_) return Action::None;
  // A Continue recorded before Restoring needs the same unbroken link now.
  if (req_.kind == RequestKind::Continue && c.output == OutputKind::Bluetooth && !continueAllowed(req_.who, f)) {
    latch(LinkState::Lost, OutputCause::HeadphonesLost);
    return Action::None;
  }
  route(c, f, now);
  return tickRequest(c, f, now);
}

}  // namespace audiocore
