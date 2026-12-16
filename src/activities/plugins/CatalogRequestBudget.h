#pragma once

#include <stdint.h>

namespace catalogrequest {
enum class Stop { None, Back, Home, Timeout, Offline };

// One deadline for all attempts in a user-initiated request, including TLS
// protocol fallback and authentication retries. Unsigned elapsed time handles
// millis() wraparound. A stop reason stays latched until an explicit new load.
class Budget {
 public:
  static constexpr uint32_t kTimeoutMs = 30000;
  void begin(uint32_t now) {
    started = now;
    reason = Stop::None;
  }
  bool poll(uint32_t now, bool back, bool home, bool wifi) {
    if (reason != Stop::None) return true;
    if (home)
      reason = Stop::Home;
    else if (back)
      reason = Stop::Back;
    else if (!wifi)
      reason = Stop::Offline;
    else if (now - started >= kTimeoutMs)
      reason = Stop::Timeout;
    return reason != Stop::None;
  }
  Stop stopReason() const { return reason; }
  bool userCancelled() const { return reason == Stop::Back || reason == Stop::Home; }

 private:
  uint32_t started = 0;
  Stop reason = Stop::None;
};
}  // namespace catalogrequest
