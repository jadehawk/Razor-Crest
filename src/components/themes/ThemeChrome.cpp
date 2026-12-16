#include <BoardConfig.h>
#include <GfxRenderer.h>
#include <HalGPIO.h>

#include <algorithm>
#include <string>

#include "ThemeScene.h"
#include "HintLayout.h"
#include "components/UITheme.h"
#include "components/icons/blocks.h"
#include "components/icons/book.h"
#include "components/icons/bookmark.h"
#include "components/icons/folder.h"
#include "components/icons/hotspot.h"
#include "components/icons/library.h"
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include "components/icons/listIcons.h"
#endif
#include "components/icons/recent.h"
#include "components/icons/settings2.h"
#include "components/icons/transfer.h"
#include "components/icons/wifi.h"
#include "fontIds.h"
#include "util/HomeMenuGeometry.h"

namespace {
void chamfer(const GfxRenderer& r, int x, int y, int w, int h, int cut, bool black) {
  if (w <= 0 || h <= 0) return;
  cut = std::max(0, std::min({cut, w / 3, h / 3}));
  const int xs[6] = {x + cut, x + w - 1, x + w - 1, x + w - 1 - cut, x, x};
  const int ys[6] = {y, y, y + h - 1 - cut, y + h - 1, y + h - 1, y + cut};
  r.fillPolygon(xs, ys, 6, black);
}

const uint8_t* menuIcon(UIIcon icon) {
  switch (icon) {
    case Folder:
      return FolderIcon;
    case Book:
      return BookIcon;
    case Recent:
      return RecentIcon;
    case Settings:
      return Settings2Icon;
    case Transfer:
      return TransferIcon;
    case Library:
      return LibraryIcon;
    case Plugins:
    case Blocks:
      return BlocksIcon;
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
    case UIIcon::Audiobook:
      return icon_book_headphones_32_bits;
#endif
    case Wifi:
      return WifiIcon;
    case Hotspot:
      return HotspotIcon;
    case Bookmark:
      return BookmarkIcon;
    default:
      return nullptr;
  }
}

void coloredIcon(const GfxRenderer& r, const uint8_t* image, int x, int y, bool black) {
  if (!image) return;
  constexpr int SIZE = 32;
  constexpr int ROW_BYTES = SIZE / 8;
  for (int row = 0; row < SIZE; ++row) {
    for (int col = 0; col < SIZE; ++col) {
      const uint8_t cell = image[row * ROW_BYTES + (col >> 3)];
      if (!(cell & (0x80u >> (col & 7)))) r.drawPixel(x + SIZE - 1 - row, y + col, black);
    }
  }
}

std::string uppercase(std::string input) {
  std::transform(input.begin(), input.end(), input.begin(),
                 [](char c) { return c >= 'a' && c <= 'z' ? c - ('a' - 'A') : c; });
  return input;
}
}  // namespace

int ThemeScene::homeMenuFooterHeight(const GfxRenderer& renderer) const {
  if (menuFooterFile.empty()) return 0;
  const bool largePortrait = renderer.getScreenWidth() == 480 && renderer.getScreenHeight() >= 800;
  return ((gpio.hasTouch() || largePortrait) && !menuFooterTouchFile.empty()) ? 80 : 46;
}

bool ThemeScene::drawMenu(const GfxRenderer& renderer, const Rect area, int itemCount, int selected,
                          const std::function<std::string(int)>& label, const std::function<UIIcon(int)>& icon) const {
  if (rowCut <= 0 || itemCount < 0 || area.width < 80 || area.height < 30) return false;
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int rowHeight = std::max(32, metrics.menuRowHeight);
  const int rowStep = rowHeight + metrics.menuSpacing;
  const int pageItems = home_menu::rowsFitting(area.height, rowHeight, metrics.menuSpacing, !menuFooterFile.empty());
  const int pageStart = std::max(0, selected) / pageItems * pageItems;
  const int x = area.x + 12;
  const int width = area.width - 24;
  for (int i = pageStart; i < itemCount && i < pageStart + pageItems; ++i) {
    const int y = area.y + (i - pageStart) * rowStep;
    const bool active = i == selected;
    if (menuDoubleOutline) {
      // Two bounded chamfer outlines give a Peanuts-inspired panel treatment
      // without altering the touch hitboxes or making regular rows look active.
      if (active) {
        chamfer(renderer, x, y, width, rowHeight - 2, rowCut, true);
      } else {
        chamfer(renderer, x, y, width, rowHeight - 2, rowCut, true);
        chamfer(renderer, x + 2, y + 2, width - 4, rowHeight - 6, rowCut - 2, false);
        chamfer(renderer, x + 5, y + 5, width - 10, rowHeight - 12, rowCut - 5, true);
        chamfer(renderer, x + 6, y + 6, width - 12, rowHeight - 14, rowCut - 6, false);
      }
    } else if (active) {
      chamfer(renderer, x, y, width, rowHeight - 2, rowCut, true);
    } else if (rowSeparators && i + 1 != selected && i + 1 < itemCount) {
      renderer.drawLine(x + 12, y + rowHeight - 1, x + width - 1, y + rowHeight - 1, true);
    }

    int tx = x + 14;
    const uint8_t* picture = icon ? menuIcon(icon(i)) : nullptr;
    if (picture) {
      coloredIcon(renderer, picture, tx, y + (rowHeight - 34) / 2, !active);
      tx += 46;
    }
    const std::string text = menuDoubleOutline ? label(i) : uppercase(label(i));
    const auto fitted = renderer.truncatedText(UI_12_FONT_ID, text.c_str(), std::max(1, x + width - tx - 42));
    const int lineY = y + (rowHeight - renderer.getLineHeight(UI_12_FONT_ID)) / 2;
    renderer.drawText(UI_12_FONT_ID, tx, lineY, fitted.c_str(), !active);
    const int cx = x + width - 18;
    const int cy = y + (rowHeight - 2) / 2;
    renderer.drawLine(cx - 4, cy - 6, cx + 2, cy, 2, !active);
    renderer.drawLine(cx + 2, cy, cx - 4, cy + 6, 2, !active);
  }
  if (!menuFooterFile.empty() && pageStart == 0) {
    // Footer is decoration only. Restrict it to the unused lane above
    // physical button hints so it never covers navigation or menu rows.
    const bool roomyPanel = homeMenuFooterHeight(renderer) == 80;
    const int afterRows = area.y + itemCount * rowStep + 4;
    const Rect panel = UITheme::getContentArea(renderer);
    const int bottom = panel.y + panel.height - (gpio.hasTouch() ? 0 : metrics.buttonHintsHeight) - 4;
    const int available = bottom - afterRows;
    const int footerHeight = roomyPanel ? std::min(80, available) : 46;
    const int lowest = bottom - footerHeight;
    if (footerHeight >= 46 && afterRows <= lowest) {
      themebitmap::Options footer;
      footer.x = area.x;
      footer.y = lowest;
      footer.width = area.width;
      footer.height = footerHeight;
      footer.fit = themebitmap::Fit::Contain;
      footer.inkOnly = true;
      footer.inkBlack = true;
      themebitmap::draw(renderer, roomyPanel ? menuFooterTouchFile : menuFooterFile, footer);
    }
  }
  return true;
}

bool ThemeScene::drawHints(GfxRenderer& renderer, const char* first, const char* second, const char* third,
                           const char* fourth) const {
  if (hintCut <= 0 || gpio.hasTouch()) return false;
  const auto originalOrientation = renderer.getOrientation();
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  const int width = renderer.getScreenWidth();
  const int height = renderer.getScreenHeight();
  constexpr int BUTTON_HEIGHT = 32;
  const char* captions[4] = {first, second, third, fourth};
  std::array<std::string, 4> labels{};
  std::array<int, 4> needed{};
  for (int i = 0; i < 4; ++i) {
    if (!captions[i] || !*captions[i]) continue;
    labels[i] = uppercase(captions[i]);
    needed[i] = renderer.getTextWidth(SMALL_FONT_ID, labels[i].c_str()) + 14;
  }
  const auto boxes = hint_layout::allocate(width, 8, 8, needed, 104);
  const bool grayscale = renderer.getRenderMode() != GfxRenderer::BW && !renderer.grayPlanesAreAbsolute();
  for (int i = 0; i < 4; ++i) {
    if (!captions[i] || !*captions[i]) continue;
    const int x = boxes[i].x;
    const int buttonWidth = boxes[i].width;
    if (buttonWidth <= 14) continue;
    const int y = height - BUTTON_HEIGHT - 5;
    if (grayscale) {
      renderer.fillRect(x, y, buttonWidth, BUTTON_HEIGHT, true);
      continue;
    }
    chamfer(renderer, x, y, buttonWidth, BUTTON_HEIGHT, hintCut, true);
    int font = SMALL_FONT_ID;
    if ((renderer.getTextWidth(font, labels[i].c_str()) > buttonWidth - 14 ||
         renderer.getTextHeight(font) > BUTTON_HEIGHT - 4) &&
        renderer.getTextHeight(NOTOSANS_12_FONT_ID) <= BUTTON_HEIGHT - 4)
      font = NOTOSANS_12_FONT_ID;
    if (renderer.getTextHeight(font) > BUTTON_HEIGHT - 2) continue;
    const auto text = renderer.truncatedText(font, labels[i].c_str(), buttonWidth - 14);
    const int tw = renderer.getTextWidth(font, text.c_str());
    if (tw <= buttonWidth - 14)
      renderer.drawText(font, x + (buttonWidth - tw) / 2,
                        y + (BUTTON_HEIGHT - renderer.getTextHeight(font)) / 2, text.c_str(), false);
  }
  renderer.setOrientation(originalOrientation);
  return true;
}
