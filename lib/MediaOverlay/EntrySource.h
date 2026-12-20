#pragma once

// One stored (uncompressed) zip entry read in place from its archive, so an audio track inside an
// EPUB plays without being copied out. The range comes from ZipFile::entryDataRange, which checks
// that it lies inside the archive; reads never go past it, whatever offsets the audio file holds.

#include <ByteSource.h>

#include <cstdint>

namespace mediaoverlay {

class EntrySource final : public audiobook::ByteSource {
 public:
  void attach(audiobook::ByteSource* archive, const uint64_t offset, const uint64_t size) {
    archive_ = archive;
    offset_ = offset;
    size_ = size;
  }

  int readAt(const uint64_t pos, uint8_t* dst, size_t len) override {
    if (!archive_ || pos >= size_) return 0;
    const uint64_t left = size_ - pos;
    if (len > left) len = static_cast<size_t>(left);
    return archive_->readAt(offset_ + pos, dst, len);
  }
  uint64_t size() const override { return size_; }

 private:
  audiobook::ByteSource* archive_ = nullptr;
  uint64_t offset_ = 0;
  uint64_t size_ = 0;
};

}  // namespace mediaoverlay
