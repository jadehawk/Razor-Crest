#pragma once

#include <HalMemory.h>

#include <array>
#include <cstring>
#include <utility>

// A guest can copy or reuse its bitmap buffer between calls. Match the complete
// BW image, never a guest address. Keep only a small working set in PSRAM.
class GrayMaskCache {
 public:
  struct Photo {
    HalMemory::PsramBuffer storage;
    int width = 0, height = 0;
    int maskWidth = 0, maskHeight = 0;
    int x = 0, y = 0, w = 0, h = 0;
    bool inkAt(int dx, int dy) const {
      const int sx = dx * maskWidth / w, sy = dy * maskHeight / h;
      return (storage[sy * ((maskWidth + 7) / 8) + sx / 8] & (0x80 >> (sx & 7))) != 0;
    }
    int levelAt(int dx, int dy) const {
      const int sx = dx * width / w, sy = dy * height / h;
      return (pixels()[sy * ((width + 1) / 2) + sx / 2] >> ((sx & 1) ? 0 : 4)) & 3;
    }
    size_t maskBytes() const { return ((maskWidth + 7) / 8) * maskHeight; }
    uint8_t* pixels() const { return storage.get() + maskBytes(); }
  };

  Photo* find(const uint8_t* bits, int w, int h) {
    for (auto& item : items) {
      if (item.storage && item.maskWidth == w && item.maskHeight == h &&
          std::memcmp(item.storage.get(), bits, item.maskBytes()) == 0)
        return &item;
    }
    return nullptr;
  }

  void insert(Photo photo, const uint8_t* bits) {
    if (!photo.storage || !bits) return;
    std::memcpy(photo.storage.get(), bits, photo.maskBytes());
    for (auto& item : items) {
      if (item.storage && item.maskWidth == photo.maskWidth && item.maskHeight == photo.maskHeight &&
          std::memcmp(item.storage.get(), bits, item.maskBytes()) == 0) {
        item = std::move(photo);
        return;
      }
    }
    items[next] = std::move(photo);
    next = (next + 1) % items.size();
  }

  template <typename Visit>
  void forPlaced(Visit visit) {
    for (auto& item : items)
      if (item.storage && item.w > 0 && item.h > 0) visit(item);
  }

  void clear() {
    for (auto& item : items) item.storage.reset();
    next = 0;
  }

 private:
  std::array<Photo, 8> items{};
  size_t next = 0;
};
