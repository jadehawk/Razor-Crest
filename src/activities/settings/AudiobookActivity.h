#pragma once
#include <BoardConfig.h>
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include "activities/Activity.h"
#include "components/UiAppHost.h"
#include "AudiobookSession.h"
#include "util/ButtonNavigator.h"

std::unique_ptr<Activity> makeHeadphonePicker(GfxRenderer&, MappedInputManager&);

class AudiobookActivity final : public Activity, private UiAppHost {
 public:
  AudiobookActivity(GfxRenderer& renderer, MappedInputManager& input,
                    bool resumePlayback = false, bool resumeBluetooth = false)
      : Activity("Audiobook",renderer,input), UiAppHost(renderer),
        resumePlayback(resumePlayback), resumeBluetooth(resumeBluetooth) {}
  void selectBook(std::string path) { requestedBook = std::move(path); }
  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;
  void onExit() override;
  bool preventAutoSleep() override { return session.isPlaying()||session.isRecovering(); }
  int controlCenterVolume() const override { return volume.load(); }
  void setControlCenterVolume(uint8_t value) override;
  void controlCenterClosed() override;
  void pauseForAudioRouteChange() { session.cancelAudioRouteChange(); }
  bool playbackHealthProbesEnabled() const { return playbackHealthProbes.load(); }
  void setPlaybackHealthProbes(bool enabled);
 private:
  using State = AudiobookSession::State;
  enum Row { Library, AudioOutput, PlayPause, Back30, Forward30, PrevChapter, NextChapter,
             ChapterPicker, RowCount };
  static constexpr freeink::ui::ActionId ACTION_CONTROL=1, ACTION_SEEK=2, ACTION_SPEED=3;
  // Borrow session snapshots; destroying the screen never destroys playback.
  AudiobookSession& session=AudiobookSession::instance();
  const HalAudio& audio=session.audio;
  const std::string& path=session.path;
  const std::string& title=session.title;
  const std::string& author=session.author;
  const std::string& narrator=session.narrator;
  std::string& outputName=session.outputName;
  const HalMemory::PsramBuffer& coverPixels=session.coverPixels;
  const HalMemory::PsramBuffer& coverGrayPixels=session.coverGrayPixels;
  const uint16_t& coverWidth=session.coverWidth;
  const uint16_t& coverHeight=session.coverHeight;
  std::atomic<State>& state=session.state;
  const std::atomic<uint32_t>& duration=session.duration;
  const std::atomic<uint32_t>& position=session.position;
  const std::atomic<unsigned>& chapter=session.chapter;
  const std::atomic<unsigned>& chapters=session.chapters;
  const std::atomic<unsigned>& indexing=session.indexing;
  const std::atomic<uint8_t>& volume=session.volume;
  const std::atomic<unsigned>& outputState=session.outputState;
  const std::atomic<bool>& outputUnresponsive=session.outputUnresponsive;
  std::atomic<bool>& playbackHealthProbes=session.playbackHealthProbes;
  ButtonNavigator volumeButtons{200, 500};
  char loadingText[40]{};
  std::string requestedBook;
  bool resumePlayback=false, resumeBluetooth=false;
  bool startupFallbackNotice=false;
  void adjustVolume(int delta);
  void buildScreen(UiScreen&);
  static void screenFn(UiScreen&,void*);
  void activateIndex(int);
  void chooseChapter();
  void restoreLastBook();
  void browse();
  void chooseAudioOutput();
  void updateAudioOutput();
  void restoreAudioOutput();
  void resumeAfterWifiRestart();
  void connectStartupHeadphones(const std::string& address,const std::string& name);
  void openSelection(const std::string& selected);
  void openBook(const std::string&);
  void pause();
  void seekTo(uint32_t);
  void updateChapter();
};
#endif
