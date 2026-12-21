#pragma once
// When the voice cannot keep up, the reader leaves sentences without a highlight rather than hold up the speech.
// This decides when to say so: once for each voice and speed while the object lives (the reader keeps one until
// a restart). It uses no device code, so the host tests cover it.
#include <cstdint>

namespace audiocore {

class SkipNotice {
 public:
  static constexpr uint8_t SKIPS = 3;           // this many sentences without a highlight...
  static constexpr uint32_t WINDOW_MS = 60000;  // ...within this time arm the note
  static constexpr uint8_t MAX_VOICES = 24;
  static constexpr uint8_t MAX_SPEEDS = 8;

  // A sentence went without a highlight because too little speech was ready, while the page was shown and
  // reading went on. `voice` and `speed` are the session's voice and speed index.
  void skip(const uint32_t nowMs, const uint8_t voice, const uint8_t speed) {
    skipped_++;
    const uint8_t key = keyOf(voice, speed);
    if (key != key_) {
      key_ = key;
      count_ = 0;
      armed_ = false;
    }
    times_[count_ % SKIPS] = nowMs;
    count_++;
    // The oldest of the last SKIPS skips is within the window of this one.
    if (count_ >= SKIPS && nowMs - times_[count_ % SKIPS] <= WINDOW_MS && !shown(key)) armed_ = true;
  }

  // True once, when the note is armed for this voice and speed and was not shown before.
  bool take(const uint8_t voice, const uint8_t speed) {
    const uint8_t key = keyOf(voice, speed);
    if (!armed_ || key != key_) return false;
    shown_[key / 64] |= uint64_t{1} << (key % 64);
    armed_ = false;
    return true;
  }

  bool armed() const { return armed_; }
  uint32_t skipped() const { return skipped_; }

  // A session ended: its count and any note not yet shown are cleared. Notes already shown stay shown.
  void endSession() {
    skipped_ = 0;
    count_ = 0;
    armed_ = false;
    key_ = NO_KEY;
  }

 private:
  static constexpr uint8_t NO_KEY = 0xFF;
  static_assert(MAX_VOICES * MAX_SPEEDS < NO_KEY, "one bit per voice and speed");

  static uint8_t keyOf(const uint8_t voice, const uint8_t speed) {
    return static_cast<uint8_t>((voice % MAX_VOICES) * MAX_SPEEDS + speed % MAX_SPEEDS);
  }
  bool shown(const uint8_t key) const { return (shown_[key / 64] >> (key % 64)) & 1u; }

  uint32_t times_[SKIPS] = {};
  uint32_t count_ = 0;
  uint32_t skipped_ = 0;
  uint64_t shown_[(MAX_VOICES * MAX_SPEEDS + 63) / 64] = {};
  uint8_t key_ = NO_KEY;
  bool armed_ = false;
};

}  // namespace audiocore
