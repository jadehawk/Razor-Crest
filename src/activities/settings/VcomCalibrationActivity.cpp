#include "VcomCalibrationActivity.h"

#if FREEINK_DEVICE_EEGO_A4
#include <HalDisplay.h>
#include <Logging.h>

#include <cstdio>
#include <utility>

#include "components/UITheme.h"

namespace fui = freeink::ui;

void EegoA4CalibrationActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));
  const auto activeVcom = display.eegoActiveVcom();
  const auto savedVcom = display.eegoSavedVcom();
  std::snprintf(active, sizeof(active), "0x%02X", static_cast<unsigned>(activeVcom));
  std::snprintf(saved, sizeof(saved), "0x%02X", static_cast<unsigned>(savedVcom));
  const char* labels[] = {tr(STR_EEGO_A4_ACTIVE_VCOM), tr(STR_EEGO_A4_SAVED_VCOM),
                          tr(STR_EEGO_A4_CALIBRATION_STATUS), tr(STR_EEGO_A4_RUN_CALIBRATION)};
  const char* values[] = {activeVcom ? active : tr(STR_NOT_SET), savedVcom ? saved : tr(STR_NOT_SET),
                          !activeVcom ? tr(STR_NOT_SET) : !savedVcom ? tr(STR_DEFAULT_VALUE)
                          : activeVcom == savedVcom ? tr(STR_EEGO_A4_VCOM_SAVED) : tr(STR_NOT_SET), ""};
  for (int i = 0; i < ROW_COUNT; ++i) {
    rows[i] = {};
    rows[i].label = labels[i];
    rows[i].value = values[i];
    rows[i].actionValue = i;
    rows[i].enabled = i == ROW_COUNT - 1;
  }
  rows[ROW_COUNT - 1].subtitle = tr(STR_EEGO_A4_CALIBRATE_DISPLAY_PROMPT);
  fui::ListProps props;
  props.items = rows;
  props.count = ROW_COUNT;
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  props.valueInset = 8;
  props.labelText = screen.theme().bodyText;
  props.labelText.maxLines = 2;
  props.subtitleText = screen.theme().smallText;
  props.subtitleText.maxLines = 3;
  syncListViewport(screen, props);
  screen.list(props);
}

bool EegoA4CalibrationActivity::handleCustomInput() {
  return popup.handleInput(mappedInput, [this] { requestUpdate(); });
}

void EegoA4CalibrationActivity::render(RenderLock&& lock) {
  if (std::exchange(redrawPopupBackground, false) && popup.isActive()) {
    renderer.clearScreen();
    drawChrome();
    renderUi();
  }
  if (popup.processRender(renderer, mappedInput)) return;
  UiListActivity::render(std::move(lock));
}

void EegoA4CalibrationActivity::activateIndex(int index) {
  if (popup.isActive() || index != ROW_COUNT - 1) return;
  app.clearTapFlash();
  const char* const options[] = {tr(STR_CANCEL), tr(STR_CONFIRM)};
  popup.showMessage(tr(STR_EEGO_A4_CALIBRATE_DISPLAY), tr(STR_EEGO_A4_CALIBRATE_DISPLAY_PROMPT), options, 2, 0,
                    [this](int selection) {
                      if (selection != 1) return;
                      RenderLock lock;
                      renderer.clearScreen();
                      GUI.drawPopup(renderer, tr(STR_EEGO_A4_CALIBRATING_DISPLAY));
                      const auto median = display.calibrateVcom();
                      if (median) {
                        LOG_INF("SET", "Display calibration saved: VCOM 0x%02X", static_cast<unsigned>(median));
                      } else {
                        LOG_ERR("SET", "Display calibration failed; previous setting kept");
                      }
                      const char* const done[] = {tr(STR_OK_BUTTON)};
                      char result[48]{};
                      if (median) {
                        std::snprintf(result, sizeof(result), "VCOM 0x%02X", static_cast<unsigned>(median));
                      }
                      popup.showMessage(median ? tr(STR_EEGO_A4_VCOM_SAVED) : tr(STR_ERROR_GENERAL_FAILURE),
                                        median ? result : tr(STR_EEGO_A4_CALIBRATION_FAILED), done, 1, 0, nullptr);
                      redrawPopupBackground = true;
                    });
  requestUpdate();
}
#endif
