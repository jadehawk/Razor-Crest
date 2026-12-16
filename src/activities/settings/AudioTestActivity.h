#pragma once
#include "activities/UiListActivity.h"

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include <HalAudio.h>

class AudioTestActivity final : public UiListActivity {
 public:
  AudioTestActivity(GfxRenderer& renderer, MappedInputManager& input)
      : UiListActivity("AudioTest", renderer, input) {}
  void onEnter() override;
  void onExit() override;
  void prepareForSleep() override;
  void loop() override;
  bool preventAutoSleep() override { return audio.isPlaying(); }

 private:
  enum class Status { Ready, Starting, Playing, Finished, Failed, Stopped };
  static constexpr int ROW_COUNT = 8;
  freeink::ui::ListItem rows[ROW_COUNT]{};
  HalAudio audio;
  std::atomic<Status> status{Status::Ready};
  std::atomic<uint8_t> volume{50};
  char volumeText[12]{};

  int listCount() const override { return ROW_COUNT; }
  const char* headerTitle() const override { return "Audio Test"; }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  void stopPlayback();
};
#endif
