#pragma once
#include "activities/UiListActivity.h"

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
class VcomCalibrationActivity final : public UiListActivity {
 public:
  VcomCalibrationActivity(GfxRenderer& renderer, MappedInputManager& input)
      : UiListActivity("VcomCalibration", renderer, input) {}

 private:
  static constexpr int ROW_COUNT = 7;
  freeink::ui::ListItem rows[ROW_COUNT]{};
  char measured[24]{};
  char active[24]{};
  int listCount() const override { return ROW_COUNT; }
  const char* headerTitle() const override { return "VCOM Calibration"; }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
};
#elif FREEINK_DEVICE_EEGO_A4
#include "components/OptionPopup.h"

class EegoA4CalibrationActivity final : public UiListActivity {
 public:
  EegoA4CalibrationActivity(GfxRenderer& renderer, MappedInputManager& input)
      : UiListActivity("EegoA4Calibration", renderer, input) {}

 private:
  static constexpr int ROW_COUNT = 4;
  freeink::ui::ListItem rows[ROW_COUNT]{};
  char active[12]{};
  char saved[12]{};
  OptionPopup popup;
  bool redrawPopupBackground = false;
  int listCount() const override { return ROW_COUNT; }
  const char* headerTitle() const override { return tr(STR_EEGO_A4_CALIBRATE_DISPLAY); }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  bool handleCustomInput() override;
  void render(RenderLock&& lock) override;
};
#endif
