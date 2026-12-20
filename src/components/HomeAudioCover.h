#pragma once

#include <GfxRenderer.h>
#include <algorithm>

#include "RecentBooksStore.h"
#include "components/themes/BaseTheme.h"
#include "activities/settings/AudiobookSession.h"
#include "icons/listIcons.h"

namespace homeAudio {
// listIcons uses upright, row-major masks. drawIcon expects rotated theme assets.
inline void drawBadge(const GfxRenderer& renderer, int left, int top, int side) {
  if (side < 44) return;
  const int x = left + side - 40, y = top + side - 40;
  renderer.fillRoundedRect(x, y, 36, 36, 18, Color::White);
  renderer.drawRoundedRect(x, y, 36, 36, 2, 18, true);
  renderer.drawMask(icon_book_headphones_24_bits, 24, 24, true, x + 6, y + 6, 24, 24);
}

inline bool drawCover(const GfxRenderer& renderer, const RecentBook& book, int x, int y, int side) {
  HalMemory::PsramBuffer mono, gray;
  if (side <= 0 || !AudiobookSession::readHomeCover(book, mono, gray)) return false;
  const int w = book.audioWidth, h = book.audioHeight;
  if (w <= 0 || h <= 0) return false;
  const int longest = std::max(w, h);
  const int dw = std::max(1, side * w / longest), dh = std::max(1, side * h / longest);
  renderer.drawMask(mono.get(), w, h, false, x + (side - dw) / 2, y + (side - dh) / 2, dw, dh);
#if CROSSPOINT_GRAY_UI
  renderer.drawGrayPhoto(gray.get(), w, h, x, y, side, side);
#endif
  return true;
}

inline void drawCard(const GfxRenderer& renderer, const RecentBook& book, int x, int y, int side, int radius = 0) {
  if (side <= 0) return;
  if (!drawCover(renderer, book, x, y, side)) BaseTheme::drawCoverPlaceholder(renderer, Rect{x, y, side, side});
  if (radius > 0) {
    renderer.maskRoundedRectOutsideCorners(x, y, side, side, radius, Color::LightGray);
    renderer.drawRoundedRect(x, y, side, side, 1, radius, true);
  } else {
    renderer.drawRect(x, y, side, side);
  }
  drawBadge(renderer, x, y, side);
}
}  // namespace homeAudio
