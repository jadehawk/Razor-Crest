#pragma once

#include <BoardConfig.h>

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include <AudioManager.h>
#include <CompressedAudio.h>
#include <AudiobookTimeStretch.h>
#include <memory>
#include <atomic>
#include <HalStorage.h>

// Playback owner may outlive an activity; all control methods run on the application task.
class HalAudio {
 public:
  ~HalAudio();
  bool playTone(uint8_t volume);
  bool playWav(const char* path, uint8_t volume);
  bool playCompressed(const char* path, CompressedAudio::Format format, uint8_t volume);
  void setVolume(uint8_t volume) { manager.setVolume(volume); }
  bool isPlaying() const { return manager.isPlaying(); }
  bool playbackSucceeded() const { return manager.playbackSucceeded(); }
  void stop();
  // Dedicated player keeps the indexed source open while paused. Stop joins
  // the worker before seeking/closing any source.
  bool openBook(const char* path, CompressedAudio::Format format, CompressedAudio::IndexProgress progress={});
  bool preparePlaybackSpeed(unsigned percent);
  bool requestPlaybackSpeed(unsigned percent);
  bool resumeBook(uint32_t positionMs, uint8_t volume, unsigned speedPercent=100);
  uint32_t pauseBook();
  void releaseIdleBuffers();
  uint32_t bookPositionMs() const;
  uint32_t bookDurationMs() const { return decoder.durationMs(); }
  size_t chapterCount() const { return decoder.chapterCount(); }
  uint32_t chapterMs(size_t index) const { return decoder.chapterMs(index); }
  uint64_t bookSize() const { return openedSize; }
  uint32_t bookMtime() const { return openedMtime; }

 private:
  AudioManager manager;
  HalFile file;
  CompressedAudio decoder;
  std::unique_ptr<AudiobookTimeStretch> stretch;
  // Only the requested speed and confirmed source clock cross task boundaries.
  std::atomic<unsigned> requestedSpeed{100};
  std::atomic<uint32_t> confirmedSourceMs{0};
  // Audio worker owns these until powerDown() joins it.
  uint64_t deliveredUnits=0;
  uint32_t deliveredFrames=0, confirmedFrames=0;
  unsigned deliveredSpeed=100, confirmedSpeed=100;
  int readBookPcm(uint8_t* dst, size_t count);
  size_t toneOffset = 0;
  uint64_t openedSize = 0;
  uint32_t openedMtime = 0;
  uint32_t positionBaseMs = 0;
  bool bookRunning = false;
};
#endif
