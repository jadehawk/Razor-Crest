#include <cstdlib>
#include <iostream>
#include <limits>

#include "src/activities/reader/ProgressCheckpoint.h"

namespace {
#define CHECK(condition)                                     \
  do {                                                       \
    if (!(condition)) {                                      \
      std::cerr << __LINE__ << ": " #condition << std::endl; \
      std::exit(1);                                          \
    }                                                        \
  } while (false)

using Record = ProgressCheckpoint::Record;

Record page(uint8_t number, size_t size = 10) {
  const uint8_t data[10] = {0, 0, number, 0, 100, 0, 0, 0, 0, 0};
  return Record::fromBytes(data, size);
}

struct Disk {
  unsigned writes = 0;
  bool fail = false;
  Record last;
  bool operator()(const Record& record) {
    ++writes;
    if (fail) return false;
    last = record;
    return true;
  }
};
}  // namespace

int main() {
  ProgressCheckpoint checkpoint;
  Disk disk;
  auto flush = [&](uint32_t now, bool force = false) {
    return checkpoint.flush(now, force, [&](const Record& record) { return disk(record); });
  };

  // Old and current formats remain unchanged; invalid lengths are rejected.
  CHECK(page(1, 4).valid());
  CHECK(page(1, 6).valid());
  CHECK(page(1, 10).valid());
  CHECK(!page(1, 5).valid());
  CHECK(!page(1, 11).valid());

  // No writes on idle, and a new book gets its first record immediately.
  CHECK(flush(0, true) && disk.writes == 0);
  CHECK(!checkpoint.observe(page(0, 5), 0));
  CHECK(checkpoint.observe(page(0), 0));
  CHECK(flush(0) && disk.writes == 1 && disk.last == page(0));
  for (uint32_t time = 1; time < 20; ++time) {
    CHECK(!checkpoint.observe(page(0), time));
    CHECK(flush(time));
  }
  CHECK(disk.writes == 1);

  // Exactly one write for ten distinct page changes.
  for (uint8_t i = 1; i <= 9; ++i) {
    checkpoint.observe(page(i), i * 1000);
    CHECK(flush(i * 1000) && disk.writes == 1);
  }
  checkpoint.observe(page(10), 10000);
  CHECK(flush(10000) && disk.writes == 2 && disk.last == page(10));

  // Idle after a changed position still saves at the time limit.
  checkpoint.observe(page(11), 20000);
  CHECK(flush(79999) && disk.writes == 2);
  CHECK(flush(80000) && disk.writes == 3 && disk.last == page(11));
  CHECK(flush(90000) && disk.writes == 3);

  // Lifecycle flushes and jumps save immediately; unchanged forces do not.
  checkpoint.observe(page(12), 90001);
  CHECK(flush(90002, true) && disk.writes == 4 && disk.last == page(12));
  CHECK(flush(90003, true) && disk.writes == 4);
  checkpoint.observe(page(42), 91000, true);
  CHECK(flush(91000) && disk.writes == 5 && disk.last == page(42));

  // Returning to the last persisted position needs no write.
  CHECK(checkpoint.observe(page(43), 92000));
  CHECK(checkpoint.observe(page(42), 93000));
  CHECK(!checkpoint.dirty());
  CHECK(flush(160000, true) && disk.writes == 5);

  // Reopening with an existing record does not rewrite it.
  checkpoint.seed(page(42));
  checkpoint.observe(page(42), 170000);
  CHECK(flush(170000, true) && disk.writes == 5);

  // Failed writes are retried, but not every main-loop tick. Even a return to
  // the old position must be persisted after a possibly destructive failure.
  disk.fail = true;
  checkpoint.observe(page(43), 180000, true);
  CHECK(!flush(180000) && disk.writes == 6 && checkpoint.dirty());
  checkpoint.observe(page(42), 181000);
  CHECK(flush(184999) && disk.writes == 6 && checkpoint.dirty());
  disk.fail = false;
  CHECK(flush(185000) && disk.writes == 7 && disk.last == page(42));

  // A forced flush bypasses retry delay (for sleep/exit/sync).
  disk.fail = true;
  checkpoint.observe(page(44), 190000, true);
  CHECK(!flush(190000) && disk.writes == 8);
  disk.fail = false;
  CHECK(flush(190001, true) && disk.writes == 9 && disk.last == page(44));

  // Reset after explicit cache deletion forces restoration, even if identical.
  checkpoint.seed({});
  checkpoint.observe(page(44), 200000);
  CHECK(flush(200000, true) && disk.writes == 10);

  // millis() rollover does not stall time-based saves.
  const uint32_t nearWrap = std::numeric_limits<uint32_t>::max() - 1000;
  checkpoint.observe(page(45), nearWrap);
  CHECK(flush(nearWrap + 59999) && disk.writes == 10);
  CHECK(flush(nearWrap + 60000) && disk.writes == 11 && disk.last == page(45));

  // A visible-text offset or page-count change is still a new record.
  auto changed = page(45);
  changed.bytes[6] = 99;
  checkpoint.observe(changed, 70000);
  CHECK(flush(70001, true) && disk.writes == 12 && disk.last == changed);

  std::cout << "Progress checkpoint tests passed" << std::endl;
}
