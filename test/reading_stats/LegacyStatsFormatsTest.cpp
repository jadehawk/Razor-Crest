#include <cassert>
#include <cstdint>
#include <cstdio>
#include "../../src/util/ReadingStatsLegacyFormats.h"

using namespace readingstats::legacy;

static void seal(uint8_t* data, size_t size) {
  const auto crc = crossInkCrc(data, size-4);
  for (unsigned i=0;i<4;++i) data[size-4+i] = uint8_t(crc >> (8*i));
}
int main() {
  uint8_t global[183]{};
  global[0] = 4; global[1] = 9; global[5] = 0x10; global[6] = 0x0e; global[9] = 20;
  seal(global, sizeof(global));
  Counters out{};
  assert(crossInkGlobal(global, sizeof(global), out));
  assert(out.sessions == 9 && out.totalSeconds == 3600 && out.turns == 20);
  assert(!crossInkGlobal(global, 175, out) && !crossInkGlobal(global, 159, out));
  global[6] ^= 1;
  assert(!crossInkGlobal(global, sizeof(global), out));
  global[0] = 3;
  seal(global, sizeof(global));
  assert(!crossInkGlobal(global, sizeof(global), out));

  uint8_t book[99]{};
  book[0] = 7; book[1] = 12; book[3] = 0x20; book[4] = 0x1c; book[7] = 91;
  seal(book, sizeof(book));
  assert(crossInkBook(book, sizeof(book), out));
  assert(out.sessions == 12 && out.totalSeconds == 7200 && out.turns == 91);
  assert(!crossInkBook(book, 91, out) && !crossInkBook(book, 73, out));
  book[0] = 5;
  seal(book, sizeof(book));
  assert(!crossInkBook(book, sizeof(book), out));
  assert(newerSequence(0,UINT32_MAX) && !newerSequence(UINT32_MAX,0) && !newerSequence(2,2));

  uint32_t oneBased = 0;
  assert(vCodexDay(0, oneBased) && oneBased == 1);
  assert(vCodexDay(20500, oneBased) && oneBased == 20501);
  assert(!vCodexDay(UINT32_MAX, oneBased));
  std::puts("CrossInk 2.0 slot formats, CRC, sequence wrap and vCodex ordinal conversion PASS");
}
