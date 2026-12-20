#pragma once
// Watches whether the sentence highlight and the page turns keep up with the speech: statistics, and one verdict
// for a stall. It never pauses the speech. Pure: the reader feeds it once per read-aloud pass, and the host tests
// replay device figures.
#include <NarrationMemory.h>

#include <cstddef>
#include <cstdint>

namespace audiocore {

// Why a pass of the reader's read-aloud tick did not run in full.
enum class SyncHold : uint8_t {
  None,        // the tick ran
  LowFree,     // internal free at or below the reader's gate
  LowLargest,  // largest internal block at or below the reader's gate
  InputHeld,   // a button or the screen is held
  RenderBusy,  // the render task holds the lock
  Count,
};

// What a pass found: nothing, or a stalled highlight.
enum class SyncVerdict : uint8_t {
  None,
  Stalled,  // the tick ran, yet the highlight did not reach the unit being read
};

// The reader's memory gate: which figure holds it, or None.
constexpr SyncHold readerGateHold(const size_t internalFree, const size_t internalLargest) {
  if (!underReaderGate(internalFree, internalLargest)) return SyncHold::None;
  return internalFree <= READER_FREE_GATE ? SyncHold::LowFree : SyncHold::LowLargest;
}

class SyncWatch {
 public:
  // A stall that lasts this long with a highlight owed is logged and kicks a repaint; nothing pauses. Short
  // holds, such as the dip during a page refresh, pass on their own; the longest logged Plus render took 2.1 s.
  static constexpr uint32_t STALL_AFTER_MS = 5000;
  // Passes further apart than this (a message over the page, another screen, a radio stop) start the count again.
  static constexpr uint32_t FEED_GAP_MS = 1000;

  struct HoldStats {
    uint32_t runs = 0;  // runs of passes held for this reason
    uint32_t longestMs = 0;
  };

  // One pass at `nowMs`. `owedNow`: a unit is read (or, before the sound, the session starts at one) whose
  // highlight the page has not shown and that is not known to need none. `exempt`: the highlight need not
  // follow (the page is covered, the reader does not follow, the session is paused or starting).
  //
  // Stalled: once per owed run, after STALL_AFTER_MS counted between passes in which the tick ran. Render,
  // input and memory holds stop that count and keep it.
  SyncVerdict feed(const uint32_t nowMs, const SyncHold hold, const bool owedNow, const bool exempt) {
    const bool gap = fed_ && nowMs - lastMs_ > FEED_GAP_MS;
    if (gap) {
      endRun(lastMs_);
      endOwed(lastMs_);
    }
    if (runHold_ != hold) {
      endRun(nowMs);
      runHold_ = hold;
      runStartMs_ = nowMs;
      if (hold != SyncHold::None) stats_[static_cast<uint8_t>(hold)].runs++;
    }

    const bool owed = owedNow && !exempt;
    if (!owed) {
      endOwed(nowMs);
    } else if (owedSinceMs_ == NOT_OWED) {
      owedSinceMs_ = nowMs;
    }

    SyncVerdict verdict = SyncVerdict::None;
    if (gap || !owed) {
      stallMs_ = 0;
      stallFired_ = false;
    } else if (hold == SyncHold::None) {
      // Only the time between two passes in which the tick ran counts.
      if (lastRan_) stallMs_ += nowMs - lastMs_;
      if (stallMs_ >= STALL_AFTER_MS && !stallFired_) {
        stallFired_ = true;
        stalls_++;
        verdict = SyncVerdict::Stalled;
      }
    }
    lastRan_ = owed && hold == SyncHold::None;
    fed_ = true;
    lastMs_ = nowMs;
    return verdict;
  }

  // Closes the open runs at the last pass, for the summary at the end of a session.
  void finish() {
    if (!fed_) return;
    endRun(lastMs_);
    endOwed(lastMs_);
    runHold_ = SyncHold::Count;
  }

  bool hasData() const { return fed_; }
  const HoldStats& stats(const SyncHold hold) const { return stats_[static_cast<uint8_t>(hold)]; }
  uint32_t longestOwedMs() const { return longestOwedMs_; }
  uint32_t stalls() const { return stalls_; }  // Stalled verdicts

  void clear() { *this = SyncWatch(); }

 private:
  static constexpr uint32_t NOT_OWED = UINT32_MAX;

  void endRun(const uint32_t nowMs) {
    if (runHold_ == SyncHold::None || runHold_ == SyncHold::Count || !fed_) return;
    HoldStats& s = stats_[static_cast<uint8_t>(runHold_)];
    const uint32_t ms = nowMs - runStartMs_;
    if (ms > s.longestMs) s.longestMs = ms;
    runHold_ = SyncHold::Count;
  }

  void endOwed(const uint32_t nowMs) {
    if (owedSinceMs_ == NOT_OWED) return;
    const uint32_t ms = nowMs - owedSinceMs_;
    if (ms > longestOwedMs_) longestOwedMs_ = ms;
    owedSinceMs_ = NOT_OWED;
  }

  bool fed_ = false;
  uint32_t lastMs_ = 0;
  SyncHold runHold_ = SyncHold::Count;  // Count: no run open
  uint32_t runStartMs_ = 0;
  uint32_t owedSinceMs_ = NOT_OWED;
  uint32_t stallMs_ = 0;
  bool lastRan_ = false;
  bool stallFired_ = false;
  uint32_t stalls_ = 0;
  uint32_t longestOwedMs_ = 0;
  HoldStats stats_[static_cast<uint8_t>(SyncHold::Count)] = {};
};

}  // namespace audiocore
