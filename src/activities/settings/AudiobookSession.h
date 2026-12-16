#pragma once
#include <BoardConfig.h>
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include <HalAudio.h>
#include <HalMemory.h>
#include <atomic>
#include <functional>
#include <string>

// One application-task-owned session, independent of the activity stack.
// Only atomic snapshots and render-lock-protected artwork/strings are read
// by the render task. The decoder's worker is joined by HalAudio on release.
class AudiobookSession final {
 public:
  enum class State { Empty, Loading, Paused, Playing, Finished, Failed };
  using Redraw = std::function<void(bool wait)>;
  static AudiobookSession& instance();
  bool hasBook() const { return duration.load() != 0; }
  bool isPlaying() const { return state.load() == State::Playing; }
  bool canPlay() const { return hasBook() && state.load()!=State::Loading && outputState.load()!=1; }
  uint32_t elapsedMs() const { return position.load(); }
  unsigned currentChapter() const { return chapter.load(); }
  unsigned chapterCount() const { return chapters.load(); }
  uint8_t currentVolume() const { return volume.load(); }
  unsigned currentSpeed() const { return speedPercent.load(); }
  bool setSpeed(unsigned percent, const Redraw& redraw = {});
  void setVolume(uint8_t value);
  void checkpoint();
  void release();
  bool tick();
  void play(const Redraw& redraw = {});
  void pause();
  void seekTo(uint32_t ms, const Redraw& redraw = {});
  void previousChapter(const Redraw& redraw = {});
  void nextChapter(const Redraw& redraw = {});
  void togglePlayback(const Redraw& redraw = {});
 private:
  friend class AudiobookActivity;
  AudiobookSession() = default;
  HalAudio audio;
  std::string path, title, author, narrator, outputName;
  HalMemory::PsramBuffer coverPixels, coverGrayPixels;
  uint16_t coverWidth=0, coverHeight=0;
  bool restorePending=true, engaged=false;
  std::atomic<State> state{State::Empty};
  std::atomic<uint32_t> duration{0}, position{0};
  std::atomic<unsigned> chapter{0}, chapters{0}, indexing{0};
  std::atomic<uint8_t> volume{50};
  std::atomic<unsigned> speedPercent{100};
  std::atomic<unsigned> outputState{0};
  std::atomic<bool> outputUnresponsive{false}, playbackHealthProbes{true};
  uint32_t lastUpdate=0,lastSave=0;
  uint32_t savedPosition=UINT32_MAX;
  uint8_t savedVolume=255;
  unsigned savedSpeed=0;
  void begin();
  void persistAudioSettings();
  void rememberOutput();
  void openBook(const std::string& selected, const Redraw& redraw);
  void loadBookMedia(CompressedAudio::Format);
  void rememberLastBook();
  void updateChapter();
  bool updateAudioOutput();
  void loadProgress();
  void saveProgress();
  std::string bookDirectory() const;
  std::string progressPath() const;
};
#endif
