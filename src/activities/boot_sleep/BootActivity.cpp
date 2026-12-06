#include "BootActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>

#include <algorithm>
#include <cmath>

#include "components/UITheme.h"
#include "fontIds.h"
#include "images/RazorCrestLogoImage.h"
#include "util/FirmwareIdentity.h"

void BootActivity::onEnter() {
  Activity::onEnter();

  renderer.clearScreen();
  if (UITheme::getInstance().renderExternalScene(ThemeScene::Region::Boot, renderer,
                                                 Rect{0, 0, renderer.getScreenWidth(), renderer.getScreenHeight()})) {
    renderer.displayBuffer();
    return;
  }

  // Native artwork must not be resampled by the logical UI scaler.
  const GfxRenderer::PhysicalScope physical(renderer);
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();
  const auto logo = selectRazorCrestLogoImage(pageWidth, pageHeight);
  const int logoSize = logo.size;

  const int taglineHeight = renderer.getLineHeight(UI_12_FONT_ID);
  const int brandHeight = renderer.getLineHeight(UI_10_FONT_ID);
  const int bootHeight = renderer.getLineHeight(SMALL_FONT_ID);
  const float scale = renderer.uiScale();
  const int artGap = std::lround(16 * scale);
  const int brandGap = std::lround(28 * scale);
  const int bootGap = std::lround(6 * scale);
  const int footerReserve = std::lround(54 * scale);
  const int blockHeight = logoSize + artGap + taglineHeight + brandGap + brandHeight + bootGap + bootHeight;
  const int top = std::max(static_cast<int>(std::lround(8 * scale)), (pageHeight - footerReserve - blockHeight) / 2);

  renderer.drawImage(logo.pixels, (pageWidth - logoSize) / 2, top, logoSize, logoSize);
  const int taglineY = top + logoSize + artGap;
  renderer.drawCenteredText(UI_12_FONT_ID, taglineY, "This Is the Way", true, EpdFontFamily::BOLD);
  const int brandY = taglineY + taglineHeight + brandGap;
  renderer.drawCenteredText(UI_10_FONT_ID, brandY, firmwareidentity::ID, true, EpdFontFamily::BOLD);
  renderer.drawCenteredText(SMALL_FONT_ID, brandY + brandHeight + bootGap, tr(STR_BOOTING));
  renderer.drawCenteredText(SMALL_FONT_ID, pageHeight - std::lround(30 * scale), CROSSPOINT_VERSION);
  renderer.displayBuffer();
}
