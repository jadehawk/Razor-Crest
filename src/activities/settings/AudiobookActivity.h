#pragma once
#include <BoardConfig.h>
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include "activities/UiListActivity.h"
#include <HalAudio.h>
#include <atomic>
#include <string>

class AudiobookActivity final : public UiListActivity {
 public:
  AudiobookActivity(GfxRenderer& renderer, MappedInputManager& input)
      : UiListActivity("Audiobook",renderer,input) {}
  void loop() override;
  void onExit() override;
  void prepareForSleep() override;
  bool preventAutoSleep() override { return audio.isPlaying(); }
 private:
  enum class State { Empty, Loading, Paused, Playing, Finished, Failed };
  enum Row { Browse, Book, Position, AudioOutput, PlayPause, Back30, Forward30, PrevChapter, NextChapter,
             Restart, VolumeDown, VolumeUp, RowCount };
  HalAudio audio;
  std::string path, title;
  std::atomic<State> state{State::Empty};
  std::atomic<uint32_t> duration{0}, position{0};
  std::atomic<unsigned> chapter{0}, chapters{0};
  std::atomic<unsigned> indexing{0};
  char loadingText[40]{};
  std::atomic<uint8_t> volume{50};
  // Render task sees a snapshot, never the UART control state.
  std::atomic<unsigned> outputState{0};
  uint32_t lastUpdate=0,lastSave=0;
  uint32_t savedPosition=UINT32_MAX;
  uint8_t savedVolume=255;
  freeink::ui::ListItem rows[RowCount]{};
  char timeText[40]{}, chapterText[32]{}, volumeText[12]{};
  const char* headerTitle() const override { return "Audiobooks"; }
  int listCount() const override { return RowCount; }
  void buildScreen(UiScreen&) override;
  void activateIndex(int) override;
  void browse();
  void chooseAudioOutput();
  void updateAudioOutput();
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
