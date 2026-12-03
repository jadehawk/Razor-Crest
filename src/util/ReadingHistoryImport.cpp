#include "ReadingHistoryImport.h"

#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>
#include <Utf8.h>
#if defined(ARDUINO)
#include <Arduino.h>
#endif

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "ReadingHistory.h"
#include "RecentBooksStore.h"

namespace readingHistory {
namespace {
using namespace readingstats;
using namespace readingstats::legacy;
constexpr char LOG[] = "/.crosspoint/reading_sessions.jsonl";
constexpr char TEMP[] = "/.crosspoint/reading_sessions.import.tmp";
constexpr size_t CHUNK = 4096;
constexpr uint64_t HASH_INIT = 14695981039346656037ULL;

void yieldWork() {
#if defined(ARDUINO)
  yield();
#endif
}

uint64_t hash64(uint64_t h, const char* data, size_t size) {
  for (size_t i = 0; i < size; ++i) h = (h ^ static_cast<uint8_t>(data[i])) * 1099511628211ULL;
  return h;
}

struct Writer {
  HalFile& file;
  char* line;
  uint32_t records = 0, hash = 2166136261u;
  bool row(const JsonDocument& doc, bool body = true) {
    const size_t n = measureJson(doc);
    if (doc.overflowed() || n > MAX_LINE || serializeJson(doc, line, MAX_LINE + 1) != n) return false;
    line[n] = '\n';
    if (file.write(line, n + 1) != n + 1) return false;
    if (body) {
      ++records;
      for (size_t i = 0; i <= n; ++i) hash = (hash ^ static_cast<uint8_t>(line[i])) * 16777619u;
    }
    return true;
  }
};

void totalRow(JsonDocument& doc, const Counters& counters, uint32_t latest, const uint32_t* buckets = nullptr) {
  doc["v"] = 1;
  doc["type"] = "rc-import-total";
  doc["seconds"] = counters.totalSeconds;
  doc["sessions"] = counters.sessions;
  doc["turns"] = counters.turns;
  doc["latest"] = latest;
  auto periods = doc["periods"].to<JsonArray>();
  for (unsigned i = 0; i < 4; ++i) periods.add(buckets ? buckets[i] : 0);
}

struct ImportContext {
  Writer& writer;
  ResolveDocument resolve;
  const Query& previous;
  HalFile& old;
  DocumentId* seen;
  size_t seenCount = 0;
  bool vcodex;
  ImportReport& report;
  const std::string& crossInkOrigin;

  bool book(const BookRecord& b, const uint32_t* buckets = nullptr) {
    DocumentId id{};
    const std::string key = resolve(b.path);
    if (!decodeDocumentId(key, id) || id == DocumentId{} || seenCount >= MAX_BOOKS) return false;
    for (size_t i = 0; i < seenCount; ++i) if (seen[i] == id) return false;
    seen[seenCount++] = id;
    const auto& snapshot = b.delta;
    uint64_t daily = 0;
    for (uint32_t i = 0; i < kHistoryDays && i < snapshot.latestDay; ++i)
      daily += snapshot.secondsOnDay(snapshot.latestDay - i);
    if (!snapshot.valid() || daily > snapshot.totalSeconds() ||
        (snapshot.latestDay && (snapshot.latestDay < 10958 || snapshot.latestDay > 47483))) return false;
    JsonDocument doc;
    totalRow(doc, {snapshot.sessions, snapshot.totalSeconds(), snapshot.pageTurns},
             snapshot.latestDay ? snapshot.latestDay - 1 : 0, buckets);
    doc["doc"] = key;
    doc["path"] = b.path;
    doc["title"] = b.title;
    doc["author"] = b.author;
    // Preserve the current book metadata and position if this document is
    // already tracked. Imported aggregates carry no new reading position.
    const auto* prior = previous.summary();
    for (size_t i = 0; prior && i < prior->books; ++i) {
      if (*previous.bookAt(i) != id) continue;
      const auto offset = previous.bookOffsetAt(i);
      if (offset == UINT32_MAX || !old.seek64(offset)) return false;
      const int n = old.read(writer.line, MAX_LINE + 2);
      if (n <= 0) return false;
      const auto* end = static_cast<const char*>(memchr(writer.line, '\n', n));
      JsonDocument meta;
      if (!end || deserializeJson(meta, static_cast<const char*>(writer.line), end - writer.line))
        return false;
      for (const char* name : {"path", "title", "author", "series", "series_index", "to"}) {
        if (!meta[name].isNull()) doc[name].set(meta[name]);
      }
      break;
    }
    // Keep identity, duration and position even when old metadata is long.
    for (const char* name : {"author", "series", "series_index", "title", "path"})
      if (measureJson(doc) > MAX_LINE) doc.remove(name);
    if (!writer.row(doc)) return false;
    doc.clear();
    doc["v"] = 1;
    doc["type"] = "rc-import-day";
    for (uint32_t i = 0; vcodex && i < kHistoryDays && i < snapshot.latestDay; ++i) {
      const uint32_t ordinal = snapshot.latestDay - i;
      const auto seconds = snapshot.secondsOnDay(ordinal);
      if (!seconds) continue;
      doc["day"] = ordinal - 1;
      doc["seconds"] = seconds;
      doc["doc"] = key;
      if (!writer.row(doc)) return false;
      doc.remove("doc");
      if (!writer.row(doc)) return false; // global days derived from dated book totals
    }
    ++report.imported;
    yieldWork();
    return true;
  }
};

bool crossInkBookAt(const std::string& path, const std::string& title, const std::string& author,
                    ImportContext& context) {
  if (path.empty() || path[0] != '/' || !path.ends_with(".epub") || !Storage.exists(path.c_str()))
    return true;
  const std::string directory = "/.crosspoint/epub_" + std::to_string(hash64(HASH_INIT, path.data(), path.size()));
  const auto filename = directory + "/stats_v7_" + context.crossInkOrigin + ".bin";
  if (!Storage.exists(filename.c_str()) && !Storage.exists((filename + ".bak").c_str())) return true;
  Counters counters;
  uint32_t buckets[4]{};
  if (!readCrossInkSlots(filename, false, counters, buckets)) return false;
  if (!counters.totalSeconds && !counters.sessions && !counters.turns) return true;
  BookRecord book;
  book.path = path; book.title = title; book.author = author;
  book.delta.totalSecondsLo = static_cast<uint32_t>(counters.totalSeconds);
  book.delta.totalSecondsHi = static_cast<uint32_t>(counters.totalSeconds >> 32);
  book.delta.sessions = counters.sessions;
  book.delta.pageTurns = counters.turns;
  book.delta.seal();
  ++context.report.booksSeen;
  return context.book(book, buckets);
}

// CrossInk filenames encode paths, not metadata. Discover all visible EPUBs
// on the SD card, not only the bounded Recent Books list. Never open the EPUB
// for decompression; use its exact path to find the existing cache record.
bool scanCrossInkDirectory(const std::string& directory, unsigned depth, uint32_t& visited,
                           ImportContext& context) {
  if (depth > 8) return false;
  auto dir = Storage.open(directory.c_str());
  if (!dir || !dir.isDirectory()) return false;
  for (auto file = dir.openNextFile(); file; file = dir.openNextFile()) {
    if (++visited > 100000) return false;
    char name[256]{};
    if (!file.getName(name, sizeof(name))) return false;
    if (name[0] == '.') continue;
    const std::string path = (directory == "/" ? "" : directory) + "/" + name;
    const bool folder = file.isDirectory();
    file.close();
    if (folder) {
      if (!scanCrossInkDirectory(path, depth + 1, visited, context)) return false;
    } else if (path.ends_with(".epub")) {
      const auto& recent = RECENT_BOOKS.getBooks();
      const auto it = std::find_if(recent.begin(), recent.end(), [&](const auto& b) { return b.path == path; });
      if (!crossInkBookAt(path, it == recent.end() ? name : it->title,
                          it == recent.end() ? "" : it->author, context)) return false;
    }
    yieldWork();
  }
  return true;
}

// CrossInk 2.0 global daily totals are monthly alternating snapshots, not
// individual sessions. Import the newest valid month once, never its outbox.
bool crossInkDays(const Preview& preview, Writer& writer) {
  const std::string directory = "/.crosspoint/daily_reading_" + preview.crossInkOrigin;
  if (!Storage.exists(directory.c_str())) return true;
  auto dir = Storage.open(directory.c_str());
  if (!dir || !dir.isDirectory()) return false;
  uint64_t total = 0;
  for (auto file = dir.openNextFile(); file; file = dir.openNextFile()) {
    char name[64]{};
    if (!file.getName(name, sizeof(name))) return false;
    file.close();
    const std::string_view n(name);
    if (n.size() != 13 || (n.substr(7) != ".a.bin" && n.substr(7) != ".b.bin")) continue;
    // Process the family only once, including months with a missing A slot.
    const std::string base = directory + "/" + std::string(n.substr(0, 7));
    if (n[8] == 'b' && Storage.exists((base + ".a.bin").c_str())) continue;
    if (n[4] != '-' || n.substr(0, 4).find_first_not_of("0123456789") != std::string_view::npos ||
        n.substr(5, 2).find_first_not_of("0123456789") != std::string_view::npos) return false;
    const unsigned year = (n[0]-'0')*1000 + (n[1]-'0')*100 + (n[2]-'0')*10 + n[3]-'0';
    const unsigned month = (n[5]-'0')*10 + n[6]-'0';
    if (year < 2000 || year > 2099 || month < 1 || month > 12) return false;
    constexpr uint8_t lengths[12] = {31,28,31,30,31,30,31,31,30,31,30,31};
    auto daysInMonth = [&](unsigned m) { return unsigned(lengths[m-1]) + (m == 2 && year % 4 == 0); };
    uint32_t first = 0;
    for (unsigned y = 2000; y < year; ++y) first += 365 + (y % 4 == 0);
    for (unsigned m = 1; m < month; ++m) first += daysInMonth(m);
    const unsigned days = daysInMonth(month);
    uint32_t seconds[31]{}, generation = 0;
    bool valid = false;
    for (const char* suffix : {".a.bin", ".b.bin"}) {
      const std::string path = base + suffix;
      if (!Storage.exists(path.c_str())) continue;
      HalFile slot;
      uint8_t data[264]{};
      if (!Storage.openFileForRead("RIMP", path, slot) || slot.isDirectory()) return false;
      const auto size = slot.fileSize64();
      if (size > sizeof(data)) return false;
      if (size != sizeof(data)) continue;
      if (slot.read(data, sizeof(data)) != sizeof(data) || !slot.close()) return false;
      if (data[0] > 2) return false;
      if (data[0] != 2 || data[1] != 'D' || data[2] != 'R' || data[3] ||
          le32(data+4) != first || le32(data+260) != checksumBytes(data, 260)) continue;
      bool consistent = true;
      for (unsigned i = 0; i < 31; ++i) {
        const auto value = le32(data+12+8*i), uploaded = le32(data+16+8*i);
        if (uploaded > value || (i >= days && value)) consistent = false;
      }
      if (!consistent) continue;
      const auto next = le32(data+8);
      if (valid && !newerSequence(next, generation)) continue;
      valid = true;
      generation = next;
      for (unsigned i = 0; i < days; ++i) seconds[i] = le32(data+12+8*i);
    }
    if (!valid) return false;
    JsonDocument row;
    row["v"] = 1;
    row["type"] = "rc-import-day";
    for (unsigned i = 0; i < days; ++i) {
      if (!seconds[i]) continue;
      total += seconds[i];
      if (total > preview.totals.totalSeconds) return false;
      row["day"] = first + 10957 + i; // CrossInk epoch 2000 -> Unix day
      row["seconds"] = seconds[i];
      if (!writer.row(row)) return false;
    }
    yieldWork();
  }
  return true;
}

bool copyAndScan(HalFile& old, HalFile& dest, Query& query, char* buffer, uint64_t& prefixHash) {
  if (query.begin() != Status::Scanning) return false;
  if (old) {
    auto remaining = old.fileSize64();
    while (remaining) {
      const size_t n = std::min<uint64_t>(CHUNK, remaining);
      if (old.read(buffer, n) != static_cast<int>(n) || dest.write(buffer, n) != n ||
          query.feed(buffer, n) != Status::Scanning) return false;
      prefixHash = hash64(prefixHash, buffer, n);
      remaining -= n;
      yieldWork();
    }
  }
  return query.finish() == Status::Ready;
}
} // namespace

ImportReport importLegacyHistory(Source source, ResolveDocument resolve) {
  ImportReport report{};
  auto failed = [&]() {
    report.success = false;
    report.imported = 0;
    ++report.errors;
    return report;
  };
  const Preview preview = inspect(source);
  report.sourcePresent = preview.present;
  report.supported = preview.supported;
  if (!preview.supported || !resolve || !migrationReady() || migrationPending()) return failed();
  const uint8_t sourceId = source == Source::CrossInk ? 1 : 2;
  auto prior = makeUniqueNoThrow<Query>();
  auto buffer = makeUniqueNoThrow<char[]>(CHUNK);
  auto seen = makeUniqueNoThrow<DocumentId[]>(MAX_BOOKS);
  if (!prior || !buffer || !seen) return failed();
  HalFile old, dest;
  if (Storage.exists(LOG) && (!Storage.openFileForRead("RIMP", LOG, old) || old.isDirectory())) return failed();
  const uint64_t oldSize = old ? old.fileSize64() : 0;
  if (!Storage.openFileForWrite("RIMP", TEMP, dest)) return failed();
  uint64_t prefixHash = HASH_INIT;
  if (!copyAndScan(old, dest, *prior, buffer.get(), prefixHash)) return failed();
  const auto before = *prior->summary();
  if (before.rejected || before.incompleteTail || before.sourceConflict || before.booksLimited) return failed();
  if (before.importedSource) {
    report.otherSourceAlreadyImported = before.importedSource != sourceId;
    if (report.otherSourceAlreadyImported) return failed();
    report.success = true;
    report.alreadyImported = 1;
    return report;
  }
  // Previous Razor-Crest baselines did not persist old import receipts.
  // Refuse an ambiguous second import instead of counting unknown overlap.
  if (before.baselineApplied) {
    report.otherSourceAlreadyImported = true;
    return failed();
  }
  if (preview.totals.totalSeconds > UINT64_MAX - before.overall.seconds) return failed();
  const auto begin = [&](unsigned count) {
    return snprintf(buffer.get(), CHUNK,
                    "{\"type\":\"rc-import-begin\",\"v\":1,\"source\":%u,\"records\":%8u}\n",
                    static_cast<unsigned>(sourceId), count);
  };
  const int beginSize = begin(0);
  if (beginSize <= 0 || dest.write(buffer.get(), beginSize) != static_cast<size_t>(beginSize)) return failed();
  Writer writer{dest, buffer.get()};
  writer.hash = (writer.hash ^ sourceId) * 16777619u;
  JsonDocument global;
  totalRow(global, preview.totals, 0, preview.periods);
  if (!writer.row(global)) return failed();
  ImportContext context{writer, resolve, *prior, old, seen.get(), 0, source == Source::VCodex, report, preview.crossInkOrigin};
  if (source == Source::VCodex) {
    uint32_t count = 0;
    if (!scanVCodexBooks([](const BookRecord& b, void* data) {
          return static_cast<ImportContext*>(data)->book(b);
        }, &context, count) || count != preview.books) return failed();
    report.booksSeen = count;
  } else {
    // Global counters include books that no longer exist on the SD card.
    // Import their duration globally; never invent document identities.
    uint32_t visited = 0;
    if (!crossInkDays(preview, writer) || !scanCrossInkDirectory("/", 0, visited, context)) return failed();
  }
  JsonDocument end;
  end["type"] = "rc-import-end";
  end["v"] = 1;
  end["hash"] = writer.hash;
  if (!writer.row(end, false)) return failed();
  const uint64_t newSize = dest.fileSize64();
  if (begin(writer.records) != beginSize || !dest.seek64(oldSize) ||
      dest.write(buffer.get(), beginSize) != static_cast<size_t>(beginSize) || !dest.close()) return failed();
  if (old) old.close();
  prior.reset();
  seen.reset();
  auto query = makeUniqueNoThrow<Query>();
  HalFile candidate;
  if (!query || query->begin() != Status::Scanning || !Storage.openFileForRead("RIMP", TEMP, candidate) ||
      candidate.fileSize64() != newSize) return failed();
  uint64_t read = 0, candidatePrefix = HASH_INIT;
  while (read < newSize) {
    const size_t n = std::min<uint64_t>(CHUNK, newSize - read);
    if (candidate.read(buffer.get(), n) != static_cast<int>(n)) return failed();
    if (read < oldSize) candidatePrefix = hash64(candidatePrefix, buffer.get(), std::min<uint64_t>(n, oldSize - read));
    if (query->feed(buffer.get(), n) != Status::Scanning) return failed();
    read += n;
    yieldWork();
  }
  if (candidatePrefix != prefixHash || query->finish() != Status::Ready) return failed();
  const auto& after = *query->summary();
  if (after.rejected || after.incompleteTail || after.sourceConflict || after.booksLimited ||
      after.importedSource != sourceId || after.overall.seconds != before.overall.seconds + preview.totals.totalSeconds ||
      after.overall.sessions != before.overall.sessions + preview.totals.sessions ||
      after.overall.turns != before.overall.turns + preview.totals.turns ||
      after.sourceId != before.sourceId || after.sourceMac != before.sourceMac) return failed();
  candidate.close();
  if (!publishImportCandidate(TEMP)) return failed();
  report.success = true;
  ++report.imported; // global aggregate
  LOG_INF("RIMP", "Verified historical import: source=%u books=%u", static_cast<unsigned>(sourceId),
          static_cast<unsigned>(report.booksSeen));
  return report;
}
} // namespace readingHistory
