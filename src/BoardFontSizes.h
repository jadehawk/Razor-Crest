#pragma once

#include <BoardConfig.h>

#include <algorithm>
#include <cstdint>

constexpr uint8_t scaledFontPointSize(const int base) {
  return static_cast<uint8_t>(base * BoardConfig::DEFAULT_DEVICE.uiScale + 0.5f);
}

// Keep small vector sizes available on every board.
inline constexpr uint8_t MIN_VECTOR_READER_POINT_SIZE = 8;
#ifdef BOARD_HAS_PSRAM
// Keep reader sizes within the range supported by scaled TTF variants.
inline constexpr uint8_t MAX_VECTOR_READER_POINT_SIZE = std::min<uint8_t>(scaledFontPointSize(48), 72);
#else
inline constexpr uint8_t MAX_VECTOR_READER_POINT_SIZE = scaledFontPointSize(22);
#endif
