#pragma once

#include <atomic>
#include <cstdint>

namespace xtc {

// One recovery attempt per reader instance. The dedicated silent-reboot
// route constructs the replacement instance already exhausted. The render
// task requests recovery; the main activity loop performs the restart.
class MemoryRecovery {
 public:
  explicit MemoryRecovery(bool alreadyRetried = false) : state_(alreadyRetried ? State::Exhausted : State::Idle) {}

  bool request(bool hasPsram) {
    if (hasPsram) return false;
    State expected = State::Idle;
    return state_.compare_exchange_strong(expected, State::Pending);
  }

  bool pending() const { return state_.load() == State::Pending; }
  void finish() { state_.store(State::Exhausted); }

 private:
  enum class State : uint8_t { Idle, Pending, Exhausted };
  std::atomic<State> state_;
};

}  // namespace xtc
