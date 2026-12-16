#pragma once
#include <BoardConfig.h>
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include "activities/Activity.h"
#include "components/UiAppHost.h"
#include <HalMemory.h>
#include <HalAudio.h>
#include <atomic>
#include <string>

class AudiobookActivity final : public Activity, private UiAppHost {
 public:
  AudiobookActivity(GfxRenderer& renderer, MappedInputManager& input)
      : Activity("Audiobook",renderer,input), UiAppHost(renderer) {}
  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;
  void onExit() override;
  void prepareForSleep() override;
  bool preventAutoSleep() override { return audio.isPlaying(); }
  int controlCenterVolume() const override { return volume.load(); }
  void setControlCenterVolume(uint8_t value) override;
  void controlCenterTick() override;
  void controlCenterClosed() override;
  void pauseForAudioRouteChange() { pause(); }
  bool playbackHealthProbesEnabled() const { return playbackHealthProbes.load(); }
  void setPlaybackHealthProbes(bool enabled);
 private:
  enum class State { Empty, Loading, Paused, Playing, Finished, Failed };
  enum Row { Library, AudioOutput, PlayPause, Back30, Forward30, PrevChapter, NextChapter,
             ChapterPicker, RowCount };
  static constexpr freeink::ui::ActionId ACTION_CONTROL=1, ACTION_SEEK=2;
  HalAudio audio;
  std::string path, title, author, narrator, outputName;
  HalMemory::PsramBuffer coverPixels, coverGrayPixels;
  uint16_t coverWidth=0, coverHeight=0;
  bool restorePending=true;
  std::atomic<State> state{State::Empty};
  std::atomic<uint32_t> duration{0}, position{0};
  std::atomic<unsigned> chapter{0}, chapters{0};
  std::atomic<unsigned> indexing{0};
  char loadingText[40]{};
  std::atomic<uint8_t> volume{50};
  // Render task sees a snapshot, never the UART control state.
  std::atomic<unsigned> outputState{0};
  std::atomic<bool> outputUnresponsive{false};
  // Temporary session diagnostic; never persisted to SD.
  std::atomic<bool> playbackHealthProbes{true};
  uint32_t lastUpdate=0,lastSave=0;
  uint32_t savedPosition=UINT32_MAX;
  uint8_t savedVolume=255;
  void buildScreen(UiScreen&);
  static void screenFn(UiScreen&,void*);
  void activateIndex(int);
  void chooseChapter();
  void restoreLastBook();
  void rememberLastBook();
  void loadBookMedia(CompressedAudio::Format);
  void browse();
  void chooseAudioOutput();
  void updateAudioOutput();
  void restoreAudioOutput();
  void connectStartupHeadphones(const std::string& address,const std::string& name);
  void servicePlayback(bool redraw);
  void openBook(const std::string&);
  void play();
  void pause();
  void seekTo(uint32_t);
  void updateChapter();
  void loadProgress();
  void saveProgress();
  std::string progressPath() const;
};
#endif
