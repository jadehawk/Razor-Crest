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
#endif
