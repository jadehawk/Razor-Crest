#include <cassert>
#include <cstdio>
#include <string>

#include "../../src/util/ReadingStatsLegacyPreview.h"
#include "fake_hal/HalStorage.h"

FakeHalStorage Storage;
using readingstats::legacy::inspect;
using readingstats::legacy::Source;

int main() {
  auto missing = inspect(Source::VCodex);
  assert(!missing.present && !missing.supported);
  auto missingCross = inspect(Source::CrossInk);
  assert(!missingCross.present && !missingCross.supported);

  Storage.mkdir("/.crosspoint");
  const std::string path = "/.crosspoint/global_stats_crossink-a0a1a2a3a4a5.bin";
  std::string crossInk(183, '\0');
  crossInk[0] = 4;
  crossInk[1] = 5;
  crossInk[5] = char(0x10);
  crossInk[6] = char(0x0e);
  crossInk[9] = 21;
  auto seal = [&](uint8_t seq) {
    crossInk[175] = char(seq);
    const auto crc = readingstats::legacy::crossInkCrc(reinterpret_cast<const uint8_t*>(crossInk.data()),179);
    for (unsigned i=0;i<4;++i) crossInk[179+i] = char(crc >> (8*i));
  };
  seal(1);
  Storage.files[path] = crossInk;
  crossInk[1] = 6;
  seal(2);
  Storage.files[path+".bak"] = crossInk;
  auto cross = inspect(Source::CrossInk);
  assert(cross.present && cross.supported);
  assert(cross.totals.sessions == 6 && cross.totals.totalSeconds == 3600 && cross.totals.turns == 21);
  Storage.files[path+".bak"][179] ^= 1;
  assert(inspect(Source::CrossInk).totals.sessions == 5);
  Storage.files["/.crosspoint/global_stats_crossink-b0b1b2b3b4b5.bin"] = crossInk;
  assert(!inspect(Source::CrossInk).supported);
  Storage.files.erase("/.crosspoint/global_stats_crossink-b0b1b2b3b4b5.bin");
  Storage.files[path] = std::string(73, '\0');
  assert(!inspect(Source::CrossInk).supported);

  Storage.files["/.crosspoint/reading_stats.json"] = R"JSON(
{"formatVersion":6,"readingDays":[{"dayOrdinal":20000,"readingMs":3599000}],"legacyReadingDays":[],
 "sessionLog":[{"dayOrdinal":20000,"sessionMs":3599000,"bookId":"book-one"}],
 "books":[
 {"bookId":"one","path":"/Library/one.epub","title":"Escaped \"books\"","author":"Author",
  "totalReadingMs":3600500,"sessions":3,"readingDays":[{"dayOrdinal":20000,"readingMs":3600500}]},
 {"bookId":"two","path":"/Library/two.epub","totalReadingMs":61000,"sessions":1,
  "knownPaths":["/Another/two.epub"],"readingDays":[]}
]})JSON";
  auto v = inspect(Source::VCodex);
  assert(v.present && v.supported && !v.truncated);
  assert(v.books == 2 && v.totals.sessions == 4 && v.totals.totalSeconds == 3661);
  assert(v.totals.turns == 0);

  Storage.files["/.crosspoint/reading_stats.json"] = R"JSON({"formatVersion":5,"books":[]})JSON";
  assert(!inspect(Source::VCodex).supported);
  Storage.files["/.crosspoint/reading_stats.json"] =
      R"JSON({"formatVersion":6,"books":[{"path":"../escape","totalReadingMs":1,"sessions":1}]})JSON";
  assert(!inspect(Source::VCodex).supported);
  Storage.files["/.crosspoint/reading_stats.json"] =
      R"JSON({"formatVersion":6,"books":[{"path":"/Library/ok","totalReadingMs":1,"sessions":1}]ERROR})JSON";
  assert(!inspect(Source::VCodex).supported);
  std::puts("Legacy streaming preview: CrossInk and vCodex source tests PASS");
  return 0;
}
