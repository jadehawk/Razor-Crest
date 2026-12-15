#include "VcomCalibrationActivity.h"

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include <Arduino.h>
#include <HalDisplay.h>
#include <HalGPIO.h>
#include <MetalioPlusEpdBoard.h>
#include <cstdio>
#include "components/UITheme.h"

namespace fui = freeink::ui;
namespace {
void formatVoltage(char* out, size_t size, int mv) {
  if (mv <= 0) std::snprintf(out, size, "Not measured");
  else std::snprintf(out, size, "-%d.%03d V", mv / 1000, mv % 1000);
}
}

void VcomCalibrationActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));
  const int mv = display.activeVcomMv();
  formatVoltage(measured, sizeof(measured), display.measuredVcomMv());
  formatVoltage(active, sizeof(active), mv);
  const char* labels[] = {"Default VCOM", "Measured median", "Active VCOM", "Calibration status",
                          "Run VCOM Diagnostic", "Apply Measured VCOM", "Restore Default VCOM"};
  const char* values[] = {"-1.200 V", measured, active,
                          mv < 0 ? "Unavailable" : !display.vcomTrialSaved() && mv != freeink::metalioplus::DEFAULT_VCOM_MV ? "Not saved" :
                          mv == freeink::metalioplus::DEFAULT_VCOM_MV ? "Default" : "SD trial",
                          "", "", ""};
  for (int i = 0; i < ROW_COUNT; ++i) {
    rows[i] = {};
    rows[i].label = labels[i];
    rows[i].value = values[i];
    rows[i].actionValue = i;
    rows[i].enabled = i >= 4;
  }
  rows[4].subtitle = "USB power; 5 spaced measurements";
  rows[5].enabled = display.canApplyMeasuredVcom() && display.measuredVcomMv() != mv;
  rows[5].subtitle = display.canApplyMeasuredVcom() ? "Saved on SD; survives power-off" : "Requires stable trial readings";
  rows[6].enabled = mv > 0 && (mv != freeink::metalioplus::DEFAULT_VCOM_MV || !display.vcomTrialSaved());
  rows[6].subtitle = "Restore default; update SD record";
  fui::ListProps props;
  props.items = rows;
  props.count = ROW_COUNT;
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  props.valueInset = 8;
  props.labelText = screen.theme().bodyText;
  props.labelText.maxLines = 2;
  props.subtitleText = screen.theme().smallText;
  props.subtitleText.maxLines = 2;
  syncListViewport(screen, props);
  screen.list(props);
}

void VcomCalibrationActivity::activateIndex(int index) {
  if (index < 4 || index >= ROW_COUNT) return;
  app.clearTapFlash();
  nav.selected = index;
  RenderLock lock;
  if (index == 4) {
    if (!gpio.isUsbConnected()) {
      GUI.drawPopup(renderer, "Connect USB power first");
    } else {
      GUI.drawPopup(renderer, "Measuring VCOM (5 samples)...");
      const int median = display.measureVcomKickback();
      if (median < 0) GUI.drawPopup(renderer, "Measurement failed; active VCOM unchanged");
      else if (!display.vcomTrialSaved()) GUI.drawPopup(renderer, "Measured; SD save failed");
      else GUI.drawPopup(renderer, display.canApplyMeasuredVcom() ? "Measurement complete" : "Outside experimental limits");
    }
  } else if (index == 5) {
    if (!display.canApplyMeasuredVcom() || display.measuredVcomMv() == display.activeVcomMv()) return;
    const bool ok = display.setExperimentalVcom(true);
    GUI.drawPopup(renderer, ok ? "Trial VCOM saved to SD" : "Apply/save failed; default selected");
  } else {
    if (display.activeVcomMv() == freeink::metalioplus::DEFAULT_VCOM_MV && display.vcomTrialSaved()) return;
    const bool ok = display.setExperimentalVcom(false);
    GUI.drawPopup(renderer, ok ? "Default VCOM restored" : "Default selected; check SD or panel");
  }
  delay(1200);
  requestUpdate();
}
#elif FREEINK_DEVICE_EEGO_A4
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
