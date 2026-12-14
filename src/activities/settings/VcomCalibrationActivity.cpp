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
#endif
