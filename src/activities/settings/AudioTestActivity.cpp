#include "AudioTestActivity.h"
#include "AudiobookSession.h"

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include <cstdio>
#include "components/UITheme.h"

namespace fui = freeink::ui;
namespace {
constexpr char WAV_PATH[] = "/audio-test.wav";
constexpr char MP3_PATH[] = "/audio-test.mp3";
constexpr char MP4_PATH[] = "/audio-test.mp4";
}

void AudioTestActivity::onEnter() {
  AudiobookSession::instance().release();
  UiListActivity::onEnter();
}

void AudioTestActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));
  const auto state = status.load();
  const char* stateText = "Ready";
  switch (state) {
    case Status::Starting: stateText = "Initializing audio"; break;
    case Status::Playing: stateText = "Playing"; break;
    case Status::Finished: stateText = "Playback complete"; break;
    case Status::Failed: stateText = "Failed - check serial log"; break;
    case Status::Stopped: stateText = "Stopped"; break;
    case Status::Ready: break;
  }
  const auto level = volume.load();
  std::snprintf(volumeText, sizeof(volumeText), "%u%%", static_cast<unsigned>(level));
  const char* labels[] = {"Status", "Play Test Tone", "Play WAV from SD", "Play MP3 from SD", "Play MP4 from SD", "Stop Playback", "Volume -", "Volume +"};
  for (int i = 0; i < ROW_COUNT; ++i) {
    rows[i] = {};
    rows[i].label = labels[i];
    rows[i].actionValue = i;
    rows[i].enabled = i != 0;
  }
  rows[0].value = stateText;
  rows[1].subtitle = "400 Hz, 2 seconds";
  rows[2].subtitle = "/audio-test.wav - 16 kHz, 16-bit PCM";
  rows[3].subtitle = "/audio-test.mp3";
  rows[4].subtitle = "/audio-test.mp4 - AAC-LC";
  rows[5].enabled = state == Status::Playing || state == Status::Starting;
  rows[6].value = volumeText;
  rows[6].enabled = level > 0;
  rows[7].value = volumeText;
  rows[7].enabled = level < 100;
  fui::ListProps props;
  props.items = rows;
  props.count = ROW_COUNT;
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  props.valueInset = 8;
  props.labelText = screen.theme().bodyText;
  props.labelText.maxLines = 2;
  props.subtitleText = screen.theme().smallText;
  props.subtitleText.maxLines = 2;
  syncListViewport(screen, props);
  screen.list(props);
}

void AudioTestActivity::activateIndex(int index) {
  if (index <= 0 || index >= ROW_COUNT) return;
  app.clearTapFlash();
  nav.selected = index;
  if (index >= 1 && index <= 4) {
    status = Status::Starting;
    requestUpdateAndWait();
    bool ok = false;
    switch (index) {
      case 1: ok = audio.playTone(volume.load()); break;
      case 2: ok = audio.playWav(WAV_PATH, volume.load()); break;
      case 3: ok = audio.playCompressed(MP3_PATH, CompressedAudio::Format::Mp3, volume.load()); break;
      case 4: ok = audio.playCompressed(MP4_PATH, CompressedAudio::Format::Mp4, volume.load()); break;
    }
    status = ok ? Status::Playing : Status::Failed;
  } else if (index == 5) {
    stopPlayback();
  } else {
    const int current = volume.load();
    const int next = index == 6 ? current - 10 : current + 10;
    volume = static_cast<uint8_t>(next < 0 ? 0 : next > 100 ? 100 : next);
    audio.setVolume(volume.load());
  }
  requestUpdate();
}

void AudioTestActivity::loop() {
  if (status == Status::Playing && !audio.isPlaying()) {
    const bool ok = audio.playbackSucceeded();
    audio.stop();
    status = ok ? Status::Finished : Status::Failed;
    LOG_INF("AUDIO", "Playback %s", ok ? "completed" : "failed");
    requestUpdate();
  }
  UiListActivity::loop();
}

void AudioTestActivity::stopPlayback() {
  audio.stop();
  status = Status::Stopped;
}

void AudioTestActivity::prepareForSleep() { stopPlayback(); }

void AudioTestActivity::onExit() {
  stopPlayback();
  Activity::onExit();
}
#endif
