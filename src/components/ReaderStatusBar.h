#pragma once

#include <array>
#include <cstdint>

namespace reader_status_bar {

enum class Position : uint8_t { Off, TopLeft, TopCenter, TopRight, BottomLeft, BottomCenter, BottomRight };
enum class Edge : uint8_t { Off, Top, Bottom };
enum class Item : uint8_t {
  Battery,
  Clock,
  BookTitle,
  ChapterTitle,
  PageNumbers,
  BookPercent,
  ChapterPercent,
  ChapterNumber,
  SessionPages,
  ParagraphPages,
  ChapterTime,
  BookTime,
  Count
};
enum class Preset : uint8_t { Classic, Balanced, Detailed, Minimal, Immersive, Custom };
enum class Separator : uint8_t { None, Dot, Line };
enum class TitleOverflow : uint8_t { Truncate, Wrap };

constexpr int itemCount = static_cast<int>(Item::Count);

inline constexpr int maxProgressOffset = 5;
inline constexpr const char* progressOffsetLabels[] = {"-5 px", "-4 px", "-3 px", "-2 px", "-1 px", "0 px",
                                                       "+1 px", "+2 px", "+3 px", "+4 px", "+5 px"};

inline constexpr int maxTextOffset = 15;
inline constexpr int textOffsetStep = 3;
inline constexpr const char* textOffsetLabels[] = {"-15 px", "-12 px", "-9 px", "-6 px",  "-3 px", "0 px",
                                                   "+3 px",  "+6 px",  "+9 px", "+12 px", "+15 px"};
constexpr int normalizeTextOffset(int value) {
  const int bounded = value < -maxTextOffset ? -maxTextOffset : value > maxTextOffset ? maxTextOffset : value;
  return ((bounded + (bounded < 0 ? -1 : 1)) / textOffsetStep) * textOffsetStep;
}
constexpr int textOffsetIndex(int value) { return (normalizeTextOffset(value) + maxTextOffset) / textOffsetStep; }
constexpr int textOffsetFromIndex(int index) {
  return (index < 0 ? 0 : index > 10 ? 10 : index) * textOffsetStep - maxTextOffset;
}

inline constexpr uint8_t maxChapterMarkerWidth = 5;
inline constexpr const char* chapterMarkerWidthLabels[] = {"1 px", "2 px", "3 px", "4 px", "5 px"};

struct Progress {
  int8_t offset = 0;  // positive is down, negative is up
  Edge edge = Edge::Off;
  uint8_t thickness = 1;  // thin, medium, thick
  constexpr int pixels() const { return (thickness + 1) * 2; }
  // Fixed travel lane: offsets cannot overlap or repaginate.
  constexpr int slotPixels() const { return pixels() + 2 * maxProgressOffset; }
  constexpr int offsetInSlot() const { return maxProgressOffset + offset; }
};

// Outer edge is the physical panel edge in the reader, or the preview frame
// edge in settings. The text band retains its separate safe-area coordinates.
constexpr int progressBarY(Edge edge, int outerEdge, int usedPixels, const Progress& progress) {
  const int slotTop = edge == Edge::Top ? outerEdge + usedPixels : outerEdge - usedPixels - progress.slotPixels();
  return slotTop + progress.offsetInSlot();
}

// Use the existing 8/10/12 point UI font roles in ascending order.
constexpr int fontPointSize(uint8_t size) { return size == 2 ? 12 : size == 1 ? 10 : 8; }

struct BatterySize {
  int width;
  int height;
  // The existing outline helper draws the terminal at x + width.
  constexpr int footprint() const { return width + 1; }
};
constexpr BatterySize batterySize(uint8_t size, int baseWidth, int baseHeight) {
  const int points = fontPointSize(size);
  return {(baseWidth * points + 4) / 8, (baseHeight * points + 4) / 8};
}
constexpr int batteryVerticalOffset(int inkTop, int inkHeight, int iconHeight, int lineHeight) {
  const int desired = inkTop + (inkHeight - iconHeight) / 2;
  const int limit = lineHeight > iconHeight ? lineHeight - iconHeight : 0;
  return desired < 0 ? 0 : desired > limit ? limit : desired;
}

struct Config {
  bool enabled = true;
  std::array<Position, itemCount> positions{};
  bool topText = true;
  bool bottomText = true;
  int8_t topTextOffset = 0;
  int8_t bottomTextOffset = 0;
  Progress bookProgress{};
  Progress chapterProgress{};
  bool chapterMarkers = false;
  uint8_t chapterMarkerWidth = 1;
  uint8_t fontSize = 0;
  Separator separator = Separator::Line;
  TitleOverflow titleOverflow = TitleOverflow::Truncate;
  Preset preset = Preset::Classic;

  constexpr Position position(Item item) const { return positions[static_cast<int>(item)]; }
  constexpr void set(Item item, Position pos) { positions[static_cast<int>(item)] = pos; }
};

constexpr bool onEdge(Position pos, Edge edge) {
  const auto value = static_cast<uint8_t>(pos);
  return edge == Edge::Top ? value >= 1 && value <= 3 : edge == Edge::Bottom && value >= 4 && value <= 6;
}

constexpr bool chapterOnly(Item item) {
  return item == Item::ChapterTitle || item == Item::ChapterPercent || item == Item::ChapterNumber ||
         item == Item::ParagraphPages || item == Item::ChapterTime;
}

constexpr bool available(Item item, bool hasChapters, bool clockAvailable) {
  return (!chapterOnly(item) || hasChapters) && (item != Item::Clock || clockAvailable);
}

constexpr bool hasText(const Config& config, Edge edge, bool hasChapters, bool clockAvailable) {
  if (!config.enabled || edge == Edge::Off || (edge == Edge::Top && !config.topText) ||
      (edge == Edge::Bottom && !config.bottomText))
    return false;
  for (int i = 0; i < itemCount; ++i) {
    const auto item = static_cast<Item>(i);
    if (available(item, hasChapters, clockAvailable) && onEdge(config.position(item), edge)) return true;
  }
  return false;
}

constexpr int progressHeight(const Config& config, Edge edge, bool hasChapters) {
  if (!config.enabled || edge == Edge::Off) return 0;
  return (config.bookProgress.edge == edge ? config.bookProgress.slotPixels() : 0) +
         (hasChapters && config.chapterProgress.edge == edge ? config.chapterProgress.slotPixels() : 0);
}

constexpr int textLines(const Config& config, Edge edge, bool hasChapters, bool clockAvailable) {
  if (!hasText(config, edge, hasChapters, clockAvailable)) return 0;
  if (config.titleOverflow == TitleOverflow::Wrap &&
      (onEdge(config.position(Item::BookTitle), edge) ||
       (hasChapters && onEdge(config.position(Item::ChapterTitle), edge))))
    return 2;
  return 1;
}

// Actual innermost progress ink, measured from the physical display edge.
constexpr int progressExtent(const Config& config, Edge edge, bool hasChapters) {
  if (!config.enabled || edge == Edge::Off) return 0;
  int used = 0;
  int extent = 0;
  for (const auto* bar : {&config.bookProgress, &config.chapterProgress}) {
    if (bar == &config.chapterProgress && !hasChapters) continue;
    if (bar->edge != edge) continue;
    const int inner = used + bar->pixels() + maxProgressOffset + (edge == Edge::Top ? bar->offset : -bar->offset);
    if (inner > extent) extent = inner;
    used += bar->slotPixels();
  }
  return extent;
}

struct BandLayout {
  int textStart = 0;  // Distance inward from the physical edge.
  int height = 0;     // Additional viewport margin beyond the board's safe inset.
};

// Keep the zero-offset placement, but reserve only the occupied text band
// after adjustment. Never let text cross the safe edge or progress ink.
constexpr BandLayout bandLayout(const Config& config, Edge edge, bool hasChapters, bool clockAvailable, int lineHeight,
                                int gap, int safeInset = 0) {
  const int slots = progressHeight(config, edge, hasChapters);
  const int lines = textLines(config, edge, hasChapters, clockAvailable);
  if (!lines) return {0, slots};
  const int inward = edge == Edge::Top ? config.topTextOffset : -config.bottomTextOffset;
  const int extent = progressExtent(config, edge, hasChapters);
  const int minStart = extent > 0 && extent + gap / 2 > safeInset ? extent + gap / 2 : safeInset;
  const int desired = safeInset + slots + gap / 2 + inward;
  const int start = desired > minStart ? desired : minStart;
  return {start, start + lines * lineHeight + gap - gap / 2 - safeInset};
}

constexpr int bandHeight(const Config& config, Edge edge, bool hasChapters, bool clockAvailable, int lineHeight,
                         int gap, int safeInset = 0) {
  return bandLayout(config, edge, hasChapters, clockAvailable, lineHeight, gap, safeInset).height;
}

// Marker span is centered on the chapter boundary and clipped to the bar.
struct MarkerSpan {
  int start;
  int end;
};
constexpr MarkerSpan chapterMarkerSpan(int x, int width, int markerWidth) {
  const int start = x - (markerWidth - 1) / 2;
  const int end = start + markerWidth;
  return {start < 0 ? 0 : start, end > width ? width : end};
}

Config presetConfig(Preset preset);
void sanitize(Config& config);

// Values remain owned by the reader; the renderer borrows titles and never
// performs metadata lookups, filesystem access or network calls.
struct Data {
  const char* bookTitle = nullptr;
  const char* chapterTitle = nullptr;
  const char* notice = nullptr;
  int page = 0;
  int pages = 0;
  int bookPercent = 0;
  int chapterPercent = 0;
  int chapterNumber = 0;
  int chapterCount = 0;
  int sessionPages = -1;
  int paragraphPages = -1;
  int chapterMinutes = -1;
  int bookMinutes = -1;
  const uint16_t* chapterMarks = nullptr;
  uint8_t chapterMarkCount = 0;
  bool hasChapters = true;
  bool pageEstimated = false;
  bool bookmarked = false;
};

int estimateChapterMinutes(uint32_t seconds, uint32_t turns, int pagesLeft);
int estimateBookMinutes(uint32_t seconds, uint16_t startBp, uint16_t endBp, uint16_t currentBp);

struct Column {
  int x = 0;
  int width = 0;
};
using Columns = std::array<Column, 3>;

// Columns never overlap, and a sole occupied column may use the entire band.
// The center retains geometric centering when both side clusters fit.
Columns allocateColumns(int width, const std::array<int, 3>& desired, int gap);

}  // namespace reader_status_bar
