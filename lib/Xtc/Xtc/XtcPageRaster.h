#pragma once

#include <cstddef>
#include <cstdint>

namespace xtc {

enum class PageMask : uint8_t { Base, Lsb, Msb };

// XTG is row-major. XTH stores matching right-to-left column bytes in
// two planes. Ignore padding at the end of each row or column.
template <typename DrawPixel>
void paintPageChunk(uint16_t width, uint16_t height, const uint8_t* first, const uint8_t* second, size_t count,
                    size_t offset, PageMask mask, DrawPixel drawPixel) {
  const size_t stride = (static_cast<size_t>(second ? height : width) + 7) / 8;
  if (!stride) return;
  for (size_t i = 0; i < count; ++i) {
    const size_t major = (offset + i) / stride;
    const size_t minor = ((offset + i) % stride) * 8;
    if (major >= (second ? width : height)) break;
    uint8_t bits;
    if (!second) {
      bits = static_cast<uint8_t>(~first[i]);
    } else if (mask == PageMask::Base) {
      bits = first[i] | second[i];
    } else if (mask == PageMask::Lsb) {
      bits = static_cast<uint8_t>(~first[i] & second[i]);
    } else {
      bits = first[i] ^ second[i];
    }
    for (unsigned bit = 0; bit < 8 && minor + bit < (second ? height : width); ++bit) {
      if (!(bits & (0x80u >> bit))) continue;
      if (second) {
        drawPixel(static_cast<uint16_t>(width - 1 - major), static_cast<uint16_t>(minor + bit));
      } else {
        drawPixel(static_cast<uint16_t>(minor + bit), static_cast<uint16_t>(major));
      }
    }
  }
}

}  // namespace xtc
