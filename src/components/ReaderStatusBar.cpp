#include "ReaderStatusBar.h"

#include <algorithm>

namespace reader_status_bar {

Config presetConfig(Preset preset) {
  Config config;
  config.preset = preset;
  using I = Item;
  using P = Position;
  if (preset == Preset::Immersive) {
    config.topText = config.bottomText = false;
    return config;
  }
  if (preset == Preset::Minimal) {
    config.set(I::BookPercent, P::BottomRight);
    config.topText = false;
    return config;
  }
  if (preset == Preset::Classic || preset == Preset::Custom) {
    config.set(I::Battery, P::BottomLeft);
    config.set(I::ChapterTitle, P::BottomCenter);
    config.set(I::PageNumbers, P::BottomRight);
    config.set(I::BookPercent, P::BottomRight);
    config.separator = Separator::None;
    config.fontSize = 1;
    config.topText = false;
    return config;
  }
  config.set(I::Clock, P::TopLeft);
  config.set(I::BookTitle, P::TopCenter);
  config.set(I::Battery, P::TopRight);
  config.set(I::PageNumbers, P::BottomCenter);
  config.set(I::BookPercent, P::BottomRight);
  config.set(I::ChapterTime, P::BottomLeft);
  config.bookProgress.edge = Edge::Bottom;
  if (preset == Preset::Detailed) {
    config.set(I::SessionPages, P::BottomLeft);
    config.set(I::BookTime, P::BottomCenter);
    config.chapterProgress.edge = Edge::Top;
    config.chapterMarkers = true;
  }
  return config;
}

void sanitize(Config& config) {
  for (auto& pos : config.positions) {
    if (static_cast<uint8_t>(pos) > 6) pos = Position::Off;
  }
  for (auto* progress : {&config.bookProgress, &config.chapterProgress}) {
    if (static_cast<uint8_t>(progress->edge) > 2) progress->edge = Edge::Off;
    if (progress->thickness > 2) progress->thickness = 1;
    progress->offset = std::clamp<int>(progress->offset, -maxProgressOffset, maxProgressOffset);
  }
  config.topTextOffset = normalizeTextOffset(config.topTextOffset);
  config.bottomTextOffset = normalizeTextOffset(config.bottomTextOffset);
  config.chapterMarkerWidth = std::clamp<uint8_t>(config.chapterMarkerWidth, 1, maxChapterMarkerWidth);
  if (config.fontSize > 2) config.fontSize = 0;
  if (static_cast<uint8_t>(config.separator) > 2) config.separator = Separator::Line;
  if (static_cast<uint8_t>(config.titleOverflow) > 1) config.titleOverflow = TitleOverflow::Truncate;
  if (static_cast<uint8_t>(config.preset) > 5) config.preset = Preset::Custom;
}

int estimateChapterMinutes(uint32_t seconds, uint32_t turns, int pagesLeft) {
  if (turns < 5 || pagesLeft < 0) return -1;
  return static_cast<int>(
      std::min<uint64_t>(9999, (uint64_t{seconds} * pagesLeft + uint64_t{turns} * 60 - 1) / (uint64_t{turns} * 60)));
}

int estimateBookMinutes(uint32_t seconds, uint16_t startBp, uint16_t endBp, uint16_t currentBp) {
  if (endBp <= startBp || endBp - startBp < 25 || currentBp > 10000) return -1;
  const uint32_t progress = endBp - startBp;
  return static_cast<int>(
      std::min<uint64_t>(9999, (uint64_t{seconds} * (10000 - currentBp) + progress * 60 - 1) / (progress * 60)));
}

Columns allocateColumns(int width, const std::array<int, 3>& desired, int gap) {
  Columns out{};
  width = std::max(0, width);
  gap = std::max(0, gap);
  const int left = std::max(0, desired[0]);
  const int center = std::max(0, desired[1]);
  const int right = std::max(0, desired[2]);
  // Reserve gaps only between occupied clusters. Cap competing side clusters
  // symmetrically, then give the center the remaining safe room.
  const int active = (left > 0) + (center > 0) + (right > 0);
  if (!active) return out;
  gap = std::min(gap, active > 1 ? width / (active - 1) : width);
  const int usable = width - (active - 1) * gap;
  int l = std::min(left, usable);
  int r = std::min(right, usable);
  if (active > 1) {
    const int share = usable / active;
    l = std::min(left, share + std::max(0, share - right));
    r = std::min(right, share + std::max(0, share - left));
    if (center) {
      // A short side can give its spare space to a long side, but neither
      // steals the center's base share.
      l = std::min(l, usable - share);
      r = std::min(r, usable - share - l);
    } else {
      l = std::min(left, usable - std::min(right, share));
      r = std::min(right, usable - l);
    }
  }
  out[0] = {0, l};
  out[2] = {width - r, r};
  if (center) {
    const int minX = l + (left ? gap : 0);
    const int maxX = width - r - (right ? gap : 0);
    const int room = std::max(0, maxX - minX);
    const int c = std::min(center, room);
    out[1] = {std::clamp((width - c) / 2, minX, std::max(minX, maxX - c)), c};
  }
  return out;
}

}  // namespace reader_status_bar
