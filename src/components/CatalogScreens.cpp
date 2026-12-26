#include "CatalogScreens.h"

#include <FreeInkUIIcon.h>
#include <GfxRenderer.h>
#include <HalGPIO.h>
#include <I18n.h>

#include <algorithm>
#include <numeric>

#include "HeaderBackTapTarget.h"
#include "TransferProgress.h"
#include "UITheme.h"
#include "icons/headerIcons.h"

namespace fui = freeink::ui;

void catalogScreenHeader(UiAppHost::UiScreen& screen, const GfxRenderer& renderer, const char* title,
                         const CatalogHeaderButton& trailing, const CatalogHeaderButton& adjacent,
                         const fui::ActionId backAction) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  // Keep the installed theme's full header on touch screens. The emblem
  // replaces the stock back arrow visually but remains a Back touch target.
  if (BaseTheme::drawExternalHeaderScene(
          renderer, Rect{0, 0, renderer.getScreenWidth(), metrics.topPadding + metrics.headerHeight}, title)) {
    HeaderBackTapTarget::clear();
    if (gpio.hasTouch()) {
      if (backAction == fui::NO_ACTION)
        HeaderBackTapTarget::set(0, 0, 58, metrics.topPadding + metrics.headerHeight);
      else
        screen.frame().hit(fui::Rect{0, 0, 58, static_cast<int16_t>(metrics.topPadding + metrics.headerHeight)},
                           backAction, 0, fui::InputTouch);
    }
    const auto drawAction = [&](const CatalogHeaderButton& button, int inset) {
      if (!button.icon || button.action == fui::NO_ACTION) return;
      fui::ButtonProps action;
      action.icon = button.icon;
      action.action = button.action;
      action.styles = fui::plainStyles(fui::Paint::solid(fui::Color::White));
      action.minTouchSize = screen.theme().minTouchSize;
      const int top = BaseTheme::headerStatusTopY(renderer) + BaseTheme::HEADER_STATUS_HEIGHT;
      const int height = std::max(1, metrics.topPadding + metrics.headerHeight - top);
      const int size = std::min(48, height);
      fui::button(screen.frame(),
                  fui::Rect{static_cast<int16_t>(renderer.getScreenWidth() - inset),
                            static_cast<int16_t>(top + (height - size) / 2), static_cast<int16_t>(size),
                            static_cast<int16_t>(size)},
                  action);
    };
    drawAction(trailing, 164);
    drawAction(adjacent, 220);
    screen.setContentMarginFromScreen(
        fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing), 0,
                    static_cast<int16_t>(metrics.buttonHintsHeight), 0});
    return;
  }
  const auto& theme = screen.theme();
  fui::HeaderProps header;
  header.title = title;
  header.borderEdges = fui::EdgeBottom;
  // Same battery/clock band as every GUI.drawHeader screen; the header
  // heights are unified across themes, so the buttons derive from the band.
  GUI.applyHeaderStatus(renderer, header);
  const auto frameRect = screen.frame().screen();
  const fui::Rect band = BaseTheme::headerBand(renderer,
                                               fui::Rect{frameRect.x, static_cast<int16_t>(metrics.topPadding),
                                                         frameRect.width, static_cast<int16_t>(metrics.headerHeight)},
                                               header);
  HeaderBackTapTarget::clear();
  if (gpio.hasTouch()) {
    header.leadingIcon = fui::bitmapFromIcon(icon_header_back_32);
    header.leadingAction = backAction;
    // Without its own action, the rect goes to HeaderBackTapTarget, which
    // MappedInputManager folds into Button::Back, so each page's own Back
    // handling applies (leaving a list, cancelling a download). The action id
    // only makes the header paint the button; no screen registers it.
    if (backAction == fui::NO_ACTION) {
      static constexpr fui::ActionId PAINT_ONLY_BACK = 0xFFFF;
      header.leadingAction = PAINT_ONLY_BACK;
      HeaderBackTapTarget::set(frameRect.x, metrics.topPadding, band.x + 4 + header.leadingSize - frameRect.x,
                               band.y + 4 + header.actionOffsetY + header.leadingSize - metrics.topPadding);
    }
    // Every state identical, like the trailing icons: no filled active box,
    // and a tap flash on the paint-only button (never cleared, since no
    // handler owns its action) renders the same as the resting state.
    header.leadingStyles = fui::plainStyles(fui::Paint::solid(fui::Color::Black));
  }
  // fui::header skips a button that has no icon or no action.
  header.trailingIcon = trailing.icon;
  header.trailingAction = trailing.action;
  header.trailingAdjacentIcon = adjacent.icon;
  header.trailingAdjacentAction = adjacent.action;
  header.titleText = theme.titleText;
  header.titleText.align = theme.headerTitleAlign;
  header.styles = theme.popup;
  if (header.styles.normal.border.kind == fui::PaintKind::None && theme.headerUnderline > 0) {
    header.styles.normal.border = fui::Paint::solid(fui::Color::Black);
    header.styles.normal.borderWidth = theme.headerUnderline;
  }
  header.trailingStyles = fui::plainStyles(fui::Paint::solid(fui::Color::Black));
  header.sidePadding = theme.headerSidePadding;
  header.minTouchSize = theme.minTouchSize;
  fui::header(screen.frame(), band, header);
  screen.setContentMarginFromScreen(UiAppHost::fullWidthContentMargin());
}

void catalogCenteredBlock(UiAppHost::UiScreen& screen, const std::initializer_list<CatalogLine> lines) {
  const int count = static_cast<int>(lines.size());
  if (count == 0) return;
  // Long lines (sign-in hints, server errors) wrap instead of clipping.
  fui::TextStyle centered = screen.theme().bodyText;
  centered.align = fui::TextAlign::Center;
  centered.maxLines = 4;
  const int16_t gap = screen.theme().spaceMd;
  const int16_t pad = static_cast<int16_t>(UITheme::getInstance().getMetrics().contentSidePadding);
  const int16_t width = static_cast<int16_t>(screen.body().width - 2 * pad);
  const auto styleOf = [&](const CatalogLine& line) {
    fui::TextStyle style = centered;
    style.bold = line.bold;
    return style;
  };
  const auto heightOf = [&](const CatalogLine& line) {
    const int16_t h = fui::measureWrappedText(screen.target(), line.text ? line.text : "", styleOf(line), width).height;
    return std::max(h, screen.target().lineHeight(centered.font));
  };
  const int blockH = std::accumulate(lines.begin(), lines.end(), gap * (count - 1),
                                     [&](const int sum, const CatalogLine& line) { return sum + heightOf(line); });
  const fui::Rect body = screen.body();
  if (body.height > blockH) screen.spacer(static_cast<int16_t>((body.height - blockH) / 2));
  int i = 0;
  for (const CatalogLine& line : lines) {
    const fui::Rect rect = screen.takeTop(heightOf(line), ++i < count ? gap : 0).inset(fui::Insets{0, pad, 0, pad});
    screen.target().text(rect, line.text ? line.text : "", styleOf(line));
  }
}

void catalogDownloadScreen(UiAppHost::UiScreen& screen, const char* heading, const char* status, const size_t progress,
                           const size_t total, const fui::ActionId cancelAction) {
  // Centered block: status line, item title, progress, optional cancel.
  const auto& theme = screen.theme();
  fui::TextStyle centered = theme.bodyText;
  centered.align = fui::TextAlign::Center;
  const int16_t lh = screen.target().lineHeight(centered.font);
  const int16_t gap = theme.spaceMd;
  const bool hasTotal = total > 0;
  const int16_t progressH = hasTotal ? transferprogress::kBarHeight : 0;
  const int16_t percentH = hasTotal ? lh : 0;
  const int16_t bytesH = lh;
  const bool withCancel = cancelAction != fui::NO_ACTION;
  const int16_t btnH = withCancel ? theme.rowHeight : 0;
  const bool hasStatus = status && status[0] != '\0';
  // The item title gets two padded lines: long book titles wrap once and then
  // truncate, instead of running edge-to-edge in a single clipped line.
  fui::TextStyle title = centered;
  title.maxLines = 2;
  const int16_t titleH = hasStatus ? static_cast<int16_t>(lh * 2) : 0;
  const int16_t pad = static_cast<int16_t>(UITheme::getInstance().getMetrics().contentSidePadding);
  const int16_t gaps = static_cast<int16_t>(1 + (hasStatus ? 1 : 0) + (hasTotal ? 2 : 0) + (withCancel ? 1 : 0));
  const int16_t blockH = static_cast<int16_t>(lh + titleH + progressH + percentH + bytesH + btnH + gap * gaps);
  const fui::Rect body = screen.body();
  if (body.height > blockH) screen.spacer(static_cast<int16_t>((body.height - blockH) / 2));

  screen.target().text(screen.takeTop(lh, gap), heading ? heading : tr(STR_DOWNLOADING), centered);
  if (hasStatus) screen.target().text(screen.takeTop(titleH, gap).inset(fui::Insets{0, pad, 0, pad}), status, title);

  if (hasTotal) {
    const fui::Rect progressArea = screen.takeTop(progressH, gap).inset(fui::Insets{0, 50, 0, 50});
    // Match BaseTheme::drawProgressBar: a 1px outline, with a 2px inset
    // around the solid fill (FreeInkUI's default fills over its outline).
    const auto black = fui::Paint::solid(fui::Color::Black);
    screen.target().stroke(progressArea, black, 1, 0);
    const int percent = transferprogress::percent(progress, total);
    const int16_t fillWidth = static_cast<int16_t>((progressArea.width - 4) * percent / 100);
    if (fillWidth > 0) {
      screen.target().fill(fui::Rect{static_cast<int16_t>(progressArea.x + 2), static_cast<int16_t>(progressArea.y + 2),
                                     fillWidth, static_cast<int16_t>(progressArea.height - 4)},
                           black);
    }

    const auto percentage = transferprogress::formatPercent(progress, total);
    screen.target().text(screen.takeTop(percentH, gap), percentage.c_str(), centered);
  }
  const auto bytes = transferprogress::formatTransfer(progress, total);
  screen.target().text(screen.takeTop(bytesH, withCancel ? gap : 0), bytes.c_str(), centered);

  if (withCancel) {
    const fui::Rect btnArea = screen.takeTop(btnH);
    const int16_t btnW = static_cast<int16_t>(btnArea.width / 3);
    fui::ButtonProps cancel;
    cancel.label = tr(STR_CANCEL);
    cancel.action = cancelAction;
    // Themed button with an outline and the theme's control rounding, same
    // as the publication page's acquire button.
    cancel.styles = screen.theme().button;
    cancel.styles.normal.border = fui::Paint::solid(fui::Color::Black);
    cancel.styles.normal.borderWidth = 1;
    cancel.radius = screen.theme().controlRadius;
    screen.button(cancel,
                  fui::Rect{static_cast<int16_t>(btnArea.x + (btnArea.width - btnW) / 2), btnArea.y, btnW, btnH});
  }
}
