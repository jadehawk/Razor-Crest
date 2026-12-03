#include <cassert>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

#include "ReadingHistoryImport.h"
#include "ReadingHistoryProvider.h"
#include "ReadingHistoryMigration.h"
#include "RecentBooksStore.h"

FakeHalStorage Storage;
FakeRecentBooks RECENT_BOOKS;
using namespace readingHistory;
using namespace readingstats::legacy;

namespace {
constexpr char LOG[] = "/.crosspoint/reading_sessions.jsonl";
constexpr char BACKUP[] = "/.crosspoint/reading_sessions.import.bak";
constexpr char VCODEX[] = "/.crosspoint/reading_stats.json";
constexpr char CROSSINK[] = "/.crosspoint/global_stats_crossink-a0a1a2a3a4a5.bin";
constexpr char CURSOR[] = "/.crosspoint/reading_sessions_sync.json";
constexpr char A[] = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
constexpr char B[] = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
const std::string existing = std::string("{\"doc\":\"") + A +
    "\",\"start\":1771200000,\"secs\":60,\"tracked_secs\":60,\"v\":2,\"turns\":4,\"title\":\"Current title\",\"path\":\"/Books/a.epub\",\"to\":7500}\n";
const std::string vcodex = R"JSON({"formatVersion":6,"books":[
 {"bookId":"one","path":"/Books/a.epub","title":"Old title","author":"Author A","totalReadingMs":3600000,"sessions":3,
  "readingDays":[{"dayOrdinal":20500,"readingMs":3600000}]},
 {"bookId":"two","path":"/Books/b.epub","title":"Book B","author":"Author B","totalReadingMs":61000,"sessions":1,
  "readingDays":[{"dayOrdinal":20501,"readingMs":61000}]}
]})JSON";

std::string resolve(const std::string& path) {
  if (path == "/Books/a.epub") return A;
  if (path == "/Books/b.epub") return B;
  return {};
}
void reset(bool withHistory = true) {
  Storage.files.clear();
  Storage.directories.clear();
  Storage.failRenameTo.clear();
  Storage.failRemoveDir = false;
  Storage.readLimit = SIZE_MAX;
  RECENT_BOOKS.entries.clear();
  Storage.mkdir("/");
  Storage.mkdir("/Books");
  Storage.mkdir("/.crosspoint");
  Storage.files[VCODEX] = vcodex;
  Storage.files[CURSOR] = "original cursor";
  if (withHistory) Storage.files[LOG] = existing;
  assert(migrateLegacy(resolve));
}
void verifyVcodex(bool withHistory) {
  Provider provider;
  assert(provider.begin(A) == Status::Scanning);
  while (provider.step() == Status::Scanning) {}
  auto* s = provider.summary();
  assert(s && s->importedSource == 2 && !s->baselineApplied && !s->sourceConflict && !s->rejected);
  assert(s->overall.seconds == 3661 + (withHistory ? 60 : 0));
  assert(s->overall.sessions == 4 + (withHistory ? 1 : 0));
  assert(s->book.seconds == 3600 + (withHistory ? 60 : 0));
  assert(!s->overall.turnsComplete && !s->book.turnsComplete && s->books == 2);
  Day d;
  assert(provider.readDay(20500, d) && d.seconds == 3600 && d.bookSeconds == 3600);
  assert(provider.readDay(20501, d) && d.seconds == 61 && d.bookSeconds == 0);
  BookInfo info;
  assert(provider.readBooks(0, &info, 1) == Status::Ready && info.id[0] == 0xaa);
  if (withHistory) {
    assert(info.progress == 7500);
    assert(std::string(info.title, info.titleLength) == "Current title");
  }
  // Reopen cached summary; import provenance must not vanish on cache hits.
  Provider cached;
  assert(cached.begin(A) == Status::Scanning);
  while (cached.step() == Status::Scanning) {}
  assert(cached.summary() && cached.summary()->importedSource == 2);
}
void sealSlot(std::string& bytes, uint32_t seq) {
  auto put = [&](size_t at, uint32_t v) { for (unsigned i=0;i<4;++i) bytes[at+i] = char(v >> (8*i)); };
  put(bytes.size()-8, seq);
  put(bytes.size()-4, crossInkCrc(reinterpret_cast<const uint8_t*>(bytes.data()),bytes.size()-4));
}
void crossInkFixture() {
  std::string global(183, '\0'); global[0] = 4; global[1] = 4;
  global[5] = char(0x10); global[6] = char(0x0e); global[9] = 30;
  sealSlot(global, 3);
  Storage.files[CROSSINK] = global;
  const std::string path = "/Books/a.epub";
  uint64_t hash = 14695981039346656037ULL;
  for (unsigned char c : path) hash = (hash ^ c) * 1099511628211ULL;
  std::string book(99, '\0'); book[0] = 7; book[1] = 2;
  book[3] = char(0xb0); book[4] = 4; book[7] = 11;
  sealSlot(book, 4);
  const auto directory = "/.crosspoint/epub_" + std::to_string(hash);
  Storage.mkdir(directory.c_str());
  Storage.files[directory + "/stats_v7_crossink-a0a1a2a3a4a5.bin"] = book;
  Storage.files[path] = "book";
  // This book is not in Recent Books; directory discovery must still find it.
}
void actualCrossInk(const char* root) {
  reset(false);
  Storage.files.clear();
  const std::string bookA = "/Books/Matt Dinniman - Dungeon Crawler Carl_ Dungeon Crawler Carl Book 1.epub";
  const std::string bookB = "/Books/Matt Dinniman - Carl's Doomsday Scenario_ Dungeon Crawler Carl.epub";
  Storage.files[bookA] = "mock EPUB";
  Storage.files[bookB] = "mock EPUB";
  RECENT_BOOKS.entries.push_back({bookA, "Dungeon Crawler Carl", "Matt Dinniman"});
  RECENT_BOOKS.entries.push_back({bookB, "Carl's Doomsday Scenario", "Matt Dinniman"});
  const char* paths[] = {
    "/.crosspoint/global_stats_crossink-1cdbd410acfc.bin",
    "/.crosspoint/global_stats_crossink-1cdbd410acfc.bin.bak",
    "/.crosspoint/epub_13520714763617914741/stats_v7_crossink-1cdbd410acfc.bin",
    "/.crosspoint/epub_13520714763617914741/stats_v7_crossink-1cdbd410acfc.bin.bak",
    "/.crosspoint/epub_3092164374559932735/stats_v7_crossink-1cdbd410acfc.bin",
    "/.crosspoint/daily_reading_crossink-1cdbd410acfc/2026-12.a.bin",
    "/.crosspoint/daily_reading_crossink-1cdbd410acfc/2026-12.b.bin"
  };
  for (auto path : paths) {
    std::ifstream file(std::string(root) + path, std::ios::binary);
    assert(file.good());
    Storage.files[path] = std::string(std::istreambuf_iterator<char>(file), {});
    Storage.mkdir(std::string(path).substr(0,std::string(path).find_last_of('/')).c_str());
  }
  auto original = Storage.files;
  auto preview = inspect(Source::CrossInk);
  assert(preview.present && preview.supported && preview.totals.totalSeconds == 601);
  auto identify = [](const std::string& path) -> std::string {
    return path.find("Book 1.epub") != std::string::npos ? A : B;
  };
  auto result = importLegacyHistory(Source::CrossInk, identify);
  assert(result.success && result.imported == 2 && result.booksSeen == 1);
  Provider p;
  assert(p.begin(A) == Status::Scanning);
  while (p.step() == Status::Scanning) {}
  assert(p.summary() && p.summary()->overall.seconds == 601 && p.summary()->overall.sessions == 1 &&
         p.summary()->overall.turns == 43 && p.summary()->books == 1);
  assert(p.summary()->book.seconds == 601 && p.summary()->book.sessions == 1 && p.summary()->book.turns == 43);
  Day day;
  assert(p.readDay(10957+9832,day) && day.seconds == 601);
  assert(p.summary()->latestDay == 10957+9832);
  const auto history = Storage.files[LOG];
  assert(importLegacyHistory(Source::CrossInk, identify).alreadyImported && Storage.files[LOG] == history);
  for (const auto& [path, bytes] : original) assert(Storage.files[path] == bytes);
  std::puts("PASS real X4 CrossInk v2.0: 601 seconds, 1 session, 43 turns, 1 read book, Dec 2 calendar, preserved source bytes");
}
}
int main(int argc, char** argv) {
  reset();
  auto r = importLegacyHistory(Source::VCodex, resolve);
  assert(r.success && r.imported == 3 && r.booksSeen == 2);
  assert(Storage.files[LOG].starts_with(existing) && Storage.files[VCODEX] == vcodex);
  assert(Storage.files[CURSOR] == "original cursor" && !Storage.exists("/.crosspoint/reading-stats"));
  verifyVcodex(true);
  const auto completed = Storage.files[LOG];
  auto repeat = importLegacyHistory(Source::VCodex, resolve);
  assert(repeat.success && !repeat.imported && repeat.alreadyImported && Storage.files[LOG] == completed);
  crossInkFixture();
  assert(importLegacyHistory(Source::CrossInk, resolve).otherSourceAlreadyImported);
  assert(Storage.files[LOG] == completed);
  reset(false);
  assert(importLegacyHistory(Source::VCodex, resolve).success);
  verifyVcodex(false);
  reset();
  crossInkFixture();
  auto ink = importLegacyHistory(Source::CrossInk, resolve);
  assert(ink.success && ink.imported == 2 && ink.booksSeen == 1);
  Provider p;
  assert(p.begin(A) == Status::Scanning);
  while (p.step() == Status::Scanning) {}
  assert(p.summary() && p.summary()->importedSource == 1 && p.summary()->overall.seconds == 3660);
  assert(p.summary()->overall.sessions == 5 && p.summary()->overall.turns == 34);
  assert(p.summary()->book.seconds == 1260 && p.summary()->book.turns == 15);
  reset();
  Storage.failRenameTo = LOG;
  assert(!importLegacyHistory(Source::VCodex, resolve).success && Storage.exists(BACKUP));
  assert(!migrationReady() && migrationPending());
  Storage.failRenameTo.clear();
  assert(migrateLegacy(resolve) && Storage.files[LOG] == existing && !Storage.exists(BACKUP));
  assert(importLegacyHistory(Source::VCodex, resolve).success);
  verifyVcodex(true);
  reset();
  Storage.files[LOG] += "{incomplete";
  const auto broken = Storage.files[LOG];
  assert(!importLegacyHistory(Source::VCodex, resolve).success && Storage.files[LOG] == broken);
  reset();
  assert(!importLegacyHistory(Source::VCodex, [](const std::string&) -> std::string { return A; }).success);
  assert(Storage.files[LOG] == existing);
  std::puts("PASS additive CrossInk/vCodex JSONL imports, exact source preservation, metadata, dates, repeat/cross-source protection, interrupted publication");
  if (argc == 2) actualCrossInk(argv[1]);
}
