#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

// Keep the existing on-disk progress.bin format; coalesce only the writes.
// Access is serialized by the reader's render lock.
class ProgressCheckpoint {
 public:
  struct Record {
    std::array<uint8_t, 10> bytes{};
    uint8_t size = 0;

    bool valid() const { return size == 4 || size == 6 || size == 10; }
    bool operator==(const Record&) const = default;

    static Record fromBytes(const uint8_t* data, size_t length) {
      Record record;
      if (length == 4 || length == 6 || length == 10) {
        std::copy_n(data, length, record.bytes.begin());
        record.size = static_cast<uint8_t>(length);
      }
      return record;
    }
  };

  static constexpr uint32_t INTERVAL_MS = 60000;
  static constexpr uint32_t RETRY_MS = 5000;
  static constexpr uint8_t MAX_CHANGES = 10;

  void seed(const Record& record) {
    *this = {};
    if (record.valid()) latest = saved = record;
  }

  bool observe(const Record& record, uint32_t now, bool urgent = false) {
    if (!record.valid() || record == latest) return false;
    const bool wasDirty = dirty();
    latest = record;
    if (!dirty()) {
      changes = 0;
      urgentSave = false;
      return true;
    }
    if (!wasDirty) {
      dirtySince = now;
      changes = 0;
    }
    if (changes < MAX_CHANGES) ++changes;
    urgentSave = urgentSave || urgent;
    return true;
  }

  bool hasSavedRecord() const { return saved.valid(); }

  bool dirty() const { return latest.valid() && latest != saved; }

  // Return false only if an attempted write failed. A forced flush bypasses
  // the timer and retry delay, but never rewrites an unchanged record.
  template <typename Writer>
  bool flush(uint32_t now, bool force, Writer write) {
    if (!dirty()) return true;
    if (!force) {
      if (retryPending && now - lastAttempt < RETRY_MS) return true;
      if (saved.valid() && !urgentSave && changes < MAX_CHANGES && now - dirtySince < INTERVAL_MS) return true;
    }
    if (!write(latest)) {
      // A failed remove/rename may have lost the previous canonical file.
      // Never consider its bytes durable again until a write succeeds.
      saved = {};
      retryPending = true;
      lastAttempt = now;
      return false;
    }
    saved = latest;
    changes = 0;
    retryPending = false;
    urgentSave = false;
    return true;
  }

 private:
  Record latest{};
  Record saved{};
  uint32_t dirtySince = 0;
  uint32_t lastAttempt = 0;
  uint8_t changes = 0;
  bool retryPending = false;
  bool urgentSave = false;
};
