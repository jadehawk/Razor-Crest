#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
class CompressedAudio {
 public:
  enum class Format { Mp3, Mp4 };
  using ReadAt=std::function<int(uint64_t,uint8_t*,size_t)>;
  CompressedAudio()=default;
  ~CompressedAudio();
  CompressedAudio(const CompressedAudio&)=delete;
  CompressedAudio& operator=(const CompressedAudio&)=delete;
  using IndexProgress=std::function<void(unsigned)>;
  bool open(Format,uint64_t,ReadAt,IndexProgress progress={});
  int read(uint8_t*,size_t);
  // Prepared on the control task, read() runs on the playback worker.
  bool seekMs(uint32_t ms);
  uint32_t durationMs() const;
  size_t chapterCount() const;
  uint32_t chapterMs(size_t index) const;
  void close();
 private:
  struct Impl;
  Impl* impl_=nullptr;
};
