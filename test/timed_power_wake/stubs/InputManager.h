#pragma once
#include <cstdint>
class InputManager {
 public:
  void discardBufferedTouch() {}
  uint32_t touchFrameTime() const { return 0; }
  bool isPowerButtonPhysicallyPressed() const { return false; }
};
