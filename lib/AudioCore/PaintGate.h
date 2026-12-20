#pragma once
// Whether the reader may move the read-aloud view on this pass: turn a page, go to another chapter or paint the
// highlight. Pure: the reader feeds it the internal heap figures, the host tests replay them. The speech never
// waits for it; a view that waited goes straight to the unit read now.
#include <NarrationMemory.h>

#include <cstddef>
#include <cstdint>

namespace audiocore {

enum class PaintVerdict : uint8_t {
  Paint,    // above the reader's gate: the view follows as usual
  CatchUp,  // under the gate for HOLD_RETRY_MS since the hold began or the last catch-up: the view may move once
  Hold,     // under the gate for less than that, or under the floor: the view waits
};

class PaintGate {
 public:
  // Under the gate, the view moves at most this often. A sentence lasts a few seconds.
  static constexpr uint32_t HOLD_RETRY_MS = 3000;

  // One reader pass at `nowMs` with the internal heap's free bytes and largest block.
  PaintVerdict decide(const uint32_t nowMs, const size_t internalFree, const size_t internalLargest) {
    if (!underReaderGate(internalFree, internalLargest)) {
      held_ = false;
      return PaintVerdict::Paint;
    }
    if (!held_) {
      held_ = true;
      heldSinceMs_ = retrySinceMs_ = nowMs;
      holdCatchUps_ = 0;
    }
    if (!underReaderFloor(internalFree, internalLargest) && nowMs - retrySinceMs_ >= HOLD_RETRY_MS) {
      return PaintVerdict::CatchUp;
    }
    viewOwed_ = true;
    return PaintVerdict::Hold;
  }

  // A CatchUp pass moved the view or asked for a paint: the next one waits HOLD_RETRY_MS again.
  void caughtUp(const uint32_t nowMs) {
    retrySinceMs_ = nowMs;
    holdCatchUps_++;
    catchUps_++;
  }

  // The view waited since it last could move: the next pass that may move it checks the page.
  bool viewOwed() const { return viewOwed_; }
  void viewSettled() { viewOwed_ = false; }

  bool held() const { return held_; }                    // under the gate at the last pass
  uint32_t heldSinceMs() const { return heldSinceMs_; }  // when the current, or last, hold began
  uint32_t holdCatchUps() const { return holdCatchUps_; }
  uint32_t catchUps() const { return catchUps_; }  // since clear()

  void clear() { *this = PaintGate(); }

 private:
  bool held_ = false;
  bool viewOwed_ = false;
  uint32_t heldSinceMs_ = 0;
  uint32_t retrySinceMs_ = 0;  // the hold's start, or the last catch-up
  uint32_t holdCatchUps_ = 0;
  uint32_t catchUps_ = 0;
};

}  // namespace audiocore
