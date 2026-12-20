#include "BookAudioPanelActivity.h"

#if CROSSPOINT_TTS

#include <AudioOwnerCore.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>

#include <cstdio>
#include <cstring>
#include <vector>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "activities/settings/AudiobookActivity.h"
#include "audio/AudioOutput.h"
#include "audio/AudioOwner.h"
#include "audio/ReadAloudService.h"
#include "components/UITheme.h"

namespace fui = freeink::ui;

namespace {
using namespace readaloud;

constexpr StrId VOICE_LABELS[] = {StrId::STR_TTS_VOICE_AUTO, StrId::STR_TTS_VOICE_ENGLISH,
                                  StrId::STR_TTS_VOICE_VIETNAMESE, StrId::STR_TTS_VOICE_VIETNAMESE_ENGLISH};
constexpr StrId SIZE_LABELS[] = {StrId::STR_TTS_SIZE_S, StrId::STR_TTS_SIZE_M};
constexpr StrId METHOD_LABELS[] = {StrId::STR_TTS_METHOD_NATIVE, StrId::STR_TTS_METHOD_SONIC,
                                   StrId::STR_TTS_METHOD_HYBRID};
// The highlight popup, lightest to darkest, then Off; the stored values are in another order.
constexpr HighlightStyle HIGHLIGHT_ORDER[] = {HighlightStyle::Underline, HighlightStyle::ShadeLight,
                                              HighlightStyle::ShadeMedium, HighlightStyle::ShadeDark,
                                              HighlightStyle::Off};
constexpr StrId HIGHLIGHT_LABELS[] = {StrId::STR_TTS_HIGHLIGHT_UNDERLINE, StrId::STR_TTS_HIGHLIGHT_SHADE_LIGHT,
                                      StrId::STR_TTS_HIGHLIGHT_SHADE_MEDIUM, StrId::STR_TTS_HIGHLIGHT_SHADE_DARK,
                                      StrId::STR_STATE_OFF};
static_assert(sizeof(VOICE_LABELS) / sizeof(VOICE_LABELS[0]) == VOICE_CHOICE_COUNT, "voice labels");
static_assert(sizeof(SIZE_LABELS) / sizeof(SIZE_LABELS[0]) == VOICE_SIZE_COUNT, "size labels");
static_assert(sizeof(METHOD_LABELS) / sizeof(METHOD_LABELS[0]) == METHOD_COUNT, "method labels");
static_assert(sizeof(HIGHLIGHT_LABELS) / sizeof(HIGHLIGHT_LABELS[0]) == HIGHLIGHT_STYLE_COUNT, "highlight labels");
static_assert(sizeof(HIGHLIGHT_ORDER) / sizeof(HIGHLIGHT_ORDER[0]) == HIGHLIGHT_STYLE_COUNT, "highlight order");

constexpr int highlightRow(const HighlightStyle style) {
  for (int row = 0; row < HIGHLIGHT_STYLE_COUNT; ++row) {
    if (HIGHLIGHT_ORDER[row] == style) return row;
  }
  return 0;
}
constexpr bool everyHighlightHasARow() {
  for (uint8_t value = 0; value < HIGHLIGHT_STYLE_COUNT; ++value) {
    if (HIGHLIGHT_ORDER[highlightRow(static_cast<HighlightStyle>(value))] != static_cast<HighlightStyle>(value)) {
      return false;
    }
  }
  return true;
}
static_assert(everyHighlightHasARow(), "HIGHLIGHT_ORDER lists every stored value once");

std::string speedText(const uint8_t index) {
  char text[16];
  snprintf(text, sizeof(text), "%gx", static_cast<double>(audiobook::playbackSpeed(index)));
  return text;
}

// The play row's label follows the state (playLabel()); its entry here only keeps the count.
constexpr StrId ROW_NAMES[] = {StrId::STR_TTS_STATUS,
                               StrId::STR_TTS_PANEL_START,
                               StrId::STR_TTS_PANEL_STOP,
                               StrId::STR_AUDIOBOOK_HEADPHONES_SETTINGS,
                               StrId::STR_TTS_NARRATION,
                               StrId::STR_TTS_NARRATOR,
                               StrId::STR_TTS_NARRATION_LENGTH,
                               StrId::STR_TTS_NARRATION_AUDIO,
                               StrId::STR_TTS_NARRATED,
                               StrId::STR_TTS_VOICE,
                               StrId::STR_TTS_SIZE,
                               StrId::STR_TTS_METHOD,
                               StrId::STR_TTS_SPEED,
                               StrId::STR_TTS_CORES,
                               StrId::STR_TTS_HIGHLIGHT};

// A list value is never shortened and takes the row's width from its label: a name from the book
// is cut to fit beside it.
constexpr size_t MAX_NARRATOR_CHARS = 26;

std::string shortened(const std::string& text, const size_t maxChars) {
  size_t chars = 0;
  for (size_t i = 0; i < text.size(); ++i) {
    if ((static_cast<unsigned char>(text[i]) & 0xC0) == 0x80) continue;  // inside a code point
    if (++chars > maxChars) return text.substr(0, i) + "…";
  }
  return text;
}
}  // namespace

BookAudioPanelActivity::BookAudioPanelActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                               const Feature feature, NarrationInfo narrationInfo)
    : UiListActivity("BookAudioPanel", renderer, mappedInput),
      feature(feature),
      opened(SETTINGS.readAloud),
      narration(std::move(narrationInfo)) {
  static_assert(sizeof(ROW_NAMES) / sizeof(ROW_NAMES[0]) == ROW_COUNT, "row names");
  shown = currentShown();
  layoutRows(shown, RowState);
  shownRevision = READ_ALOUD.revision() + OUTPUT_LINK.revision();
  lineTexts(shown, stateLine, outputLine);
}

void BookAudioPanelActivity::onExit() {
  popup.dismiss();
  // A Start, Pause or Stop also closes the panel: the card is written only for a changed choice.
  if (!(SETTINGS.readAloud == opened)) SETTINGS.saveToFile();
  UiListActivity::onExit();
}

const char* BookAudioPanelActivity::headerTitle() const { return audiobook::userName(readaloud::userOf(feature)); }

BookAudioPanelActivity::Shown BookAudioPanelActivity::currentShown() const {
  if (!READ_ALOUD.isActive()) return Shown::Idle;
  const bool starting = READ_ALOUD.isStarting();
  if (READ_ALOUD.narrating() != (feature == Feature::Narration)) return starting ? Shown::OtherStarting : Shown::Idle;
  if (starting) return Shown::Starting;
  return READ_ALOUD.isPaused() ? Shown::Paused : Shown::Playing;
}

// Main loop; the render lock is held once the panel is on screen. One start at a time: no Start while
// either feature starts. The selection stays on `keep` when that row is still shown.
void BookAudioPanelActivity::layoutRows(const Shown now, const Row keep) {
  rowCount = 0;
  const auto add = [this](const Row row) { rowOrder[rowCount++] = row; };
  const bool playable = feature == Feature::Voice || narration.status == NarrationInfo::Status::Ready;
  add(RowState);
  if (now == Shown::Playing || now == Shown::Paused) add(RowPlay);
  if (now == Shown::Idle && playable) add(RowPlay);
  if (now == Shown::Starting || now == Shown::Playing || now == Shown::Paused) add(RowStop);
  add(RowOutput);
  if (feature == Feature::Narration) {
    add(RowNarration);
    if (narration.status == NarrationInfo::Status::Ready) {
      if (!narration.narrator.empty()) add(RowNarrator);
      if (narration.durationMs > 0) add(RowLength);
      add(RowAudio);
      add(RowNarrated);
    } else if (narration.status == NarrationInfo::Status::AudioUnsupported) {
      add(RowAudio);
    }
    add(RowSpeed);  // 1x is the narrator's own pace
  } else {
    add(RowVoice);
    add(RowSize);
    add(RowMethod);
    add(RowSpeed);
    add(RowCores);
  }
  add(RowHighlight);
  const int kept = indexOf(keep);
  if (kept >= 0) {
    nav.selected = kept;
  } else if (nav.selected >= rowCount) {
    nav.selected = rowCount - 1;
  }
}

int BookAudioPanelActivity::indexOf(const Row row) const {
  for (int i = 0; i < rowCount; ++i) {
    if (rowOrder[i] == row) return i;
  }
  return -1;
}

const char* BookAudioPanelActivity::playLabel() const {
  if (shown == Shown::Playing) return tr(STR_TTS_PANEL_PAUSE);
  if (shown == Shown::Paused) return tr(STR_TTS_PANEL_RESUME);
  return tr(STR_TTS_PANEL_START);
}

// Main loop: the state line for `now` and the output line, as the card reads them.
void BookAudioPanelActivity::lineTexts(const Shown now, char (&state)[LINE_CAP], char (&output)[LINE_CAP]) {
  const char* text = tr(STR_STATE_OFF);
  switch (now) {
    case Shown::Starting:
      text = tr(STR_TTS_STARTING);
      if (ReadAloudSession::stepText(READ_ALOUD.step(), state, LINE_CAP) > 0) text = nullptr;
      break;
    case Shown::Playing:
      text = tr(STR_AUDIOBOOK_PLAYING);
      break;
    case Shown::Paused:
      text = tr(STR_AUDIOBOOK_PAUSED);
      break;
    case Shown::Idle:
    case Shown::OtherStarting:
      break;
  }
  if (text) snprintf(state, LINE_CAP, "%s", text);
  audiobook::outputStatus(output, LINE_CAP);
}

std::string BookAudioPanelActivity::narrationText(const Row row) const {
  using Status = NarrationInfo::Status;
  char text[96];
  switch (row) {
    case RowNarration:
      switch (narration.status) {
        case Status::Ready:
          return tr(STR_TTS_FORMAT_MEDIA_OVERLAY);
        case Status::AudioUnsupported:
          return tr(STR_TTS_NARRATION_UNSUPPORTED);
        case Status::Protected:
          return tr(STR_TTS_NARRATION_PROTECTED);
        case Status::Unreadable:
          return tr(STR_TTS_NARRATION_UNREADABLE);
        case Status::None:
          break;
      }
      return tr(STR_TTS_NARRATION_NONE);
    case RowNarrator:
      return shortened(narration.narrator, MAX_NARRATOR_CHARS);
    case RowLength: {
      const uint32_t minutes = (narration.durationMs + 30000) / 60000;
      if (minutes >= 60) {
        snprintf(text, sizeof(text), tr(STR_TTS_HOURS_MINUTES), static_cast<unsigned>(minutes / 60),
                 static_cast<unsigned>(minutes % 60));
      } else {
        snprintf(text, sizeof(text), tr(STR_TTS_MINUTES), static_cast<unsigned>(minutes));
      }
      return text;
    }
    case RowAudio: {
      std::string formats;
      const auto add = [&formats](const char* name) { formats += (formats.empty() ? "" : " + ") + std::string(name); };
      if (narration.mp4Tracks > 0) add("AAC (M4A)");
      if (narration.mp3Tracks > 0) add("MP3");
      if (narration.otherTracks > 0) add(tr(STR_TTS_AUDIO_UNSUPPORTED));
      const unsigned files = narration.mp3Tracks + narration.mp4Tracks + narration.otherTracks;
      snprintf(text, sizeof(text), files == 1 ? tr(STR_TTS_AUDIO_ONE_FILE) : tr(STR_TTS_AUDIO_FILES), formats.c_str(),
               files);
      return text;
    }
    case RowNarrated:
      snprintf(text, sizeof(text), tr(STR_TTS_NARRATED_OF), static_cast<unsigned>(narration.narratedChapters),
               static_cast<unsigned>(narration.chapters));
      return text;
    default:
      return {};
  }
}

// Render task.
std::string BookAudioPanelActivity::valueText(const Row row) const {
  const ReadAloudSettings& s = SETTINGS.readAloud;
  switch (row) {
    case RowState:
      return stateLine;
    case RowPlay:
    case RowStop:
      return {};
    case RowOutput:
      return outputLine;
    case RowVoice:
      return I18N.get(VOICE_LABELS[static_cast<uint8_t>(s.voiceChoice)]);
    case RowSize:
      return I18N.get(SIZE_LABELS[static_cast<uint8_t>(s.size)]);
    case RowMethod:
      return I18N.get(METHOD_LABELS[static_cast<uint8_t>(s.method)]);
    case RowSpeed:
      return speedText(speedFor(s, feature));
    case RowCores:
      return std::to_string(s.cores);
    case RowHighlight:
      return I18N.get(HIGHLIGHT_LABELS[highlightRow(highlightFor(s, feature))]);
    default:
      return narrationText(row);
  }
}

void BookAudioPanelActivity::finishWith(const Action action) {
  MenuResult result;
  result.action = static_cast<int>(action);
  setResult(std::move(result));
  finish();
}

// A start stops whatever feature holds the speaker (an open audiobook holds it also while paused): ask first.
void BookAudioPanelActivity::askThenStart() {
  const audiocore::AudioUser holder = AUDIO_OWNER.holder();
  if (!audiocore::startNeedsConfirm(holder, readaloud::userOf(feature))) {
    finishWith(Action::Start);
    return;
  }
  char text[160];
  snprintf(text, sizeof(text), tr(STR_TTS_START_STOPS_OTHER), audiobook::userName(holder),
           audiobook::userName(readaloud::userOf(feature)));
  const char* options[2] = {tr(STR_TTS_PANEL_START), tr(STR_CANCEL)};
  {
    RenderLock lock;  // the render task draws an active popup
    popup.showMessage("", text, options, 2, 0, [this](const int choice) {
      if (choice == 0) {
        finishWith(Action::Start);
      } else {
        requestUpdate();
      }
    });
  }
  requestUpdate();
}

void BookAudioPanelActivity::activateIndex(const int index) {
  if (popup.isActive() || index < 0 || index >= rowCount) return;
  app.clearTapFlash();
  nav.selected = index;
  ReadAloudSettings& s = SETTINGS.readAloud;
  switch (rowOrder[index]) {
    case RowPlay:
      if (shown == Shown::Idle) {
        askThenStart();
      } else {
        finishWith(Action::PauseResume);
      }
      return;
    case RowStop:
      finishWith(Action::Stop);
      return;
    case RowOutput: {
      // Only the Audio Output screen changes the output.
      auto next = makeHeadphonePicker(renderer, mappedInput);
      if (!next) {
        LOG_ERR("TTS", "OOM: BtHeadphonesActivity");
        return;
      }
      startActivityForResult(std::move(next), [this](const ActivityResult&) { requestUpdate(); });
      return;
    }
    case RowVoice:
      popup.show(StrId::STR_TTS_VOICE, VOICE_LABELS, VOICE_CHOICE_COUNT, static_cast<int>(s.voiceChoice),
                 [this](int i) {
                   SETTINGS.readAloud.voiceChoice = static_cast<VoiceChoice>(i);
                   requestUpdate();
                 });
      break;
    case RowSize:
      popup.show(StrId::STR_TTS_SIZE, SIZE_LABELS, VOICE_SIZE_COUNT, static_cast<int>(s.size), [this](int i) {
        SETTINGS.readAloud.size = static_cast<VoiceSize>(i);
        requestUpdate();
      });
      break;
    case RowMethod:
      popup.show(StrId::STR_TTS_METHOD, METHOD_LABELS, METHOD_COUNT, static_cast<int>(s.method), [this](int i) {
        SETTINGS.readAloud.method = static_cast<Method>(i);
        requestUpdate();
      });
      break;
    case RowSpeed: {
      std::vector<std::string> speeds;
      for (uint8_t i = 0; i < audiobook::PLAYBACK_SPEED_COUNT; ++i) speeds.push_back(speedText(i));
      popup.show(StrId::STR_TTS_SPEED, speeds, speedFor(s, feature), [this](int i) {
        uint8_t& speed =
            feature == Feature::Narration ? SETTINGS.readAloud.narrationSpeedIndex : SETTINGS.readAloud.speedIndex;
        speed = static_cast<uint8_t>(i);
        requestUpdate();
      });
      break;
    }
    case RowCores:
      popup.show(StrId::STR_TTS_CORES, std::vector<std::string>{"1", "2"}, s.cores == 1 ? 0 : 1, [this](int i) {
        SETTINGS.readAloud.cores = static_cast<uint8_t>(i + 1);
        requestUpdate();
      });
      break;
    case RowHighlight:
      popup.show(StrId::STR_TTS_HIGHLIGHT, HIGHLIGHT_LABELS, HIGHLIGHT_STYLE_COUNT,
                 highlightRow(highlightFor(s, feature)), [this](int i) {
                   HighlightStyle& style = feature == Feature::Narration ? SETTINGS.readAloud.narrationHighlight
                                                                         : SETTINGS.readAloud.highlight;
                   style = HIGHLIGHT_ORDER[i];
                   requestUpdate();
                 });
      break;
    default:
      return;  // the state and the narration rows only inform
  }
  requestUpdate();
}

// The session may start, pause or end under the panel (the control center, the power button): the
// state, play and stop rows follow it.
// Each model chunk and each sentence moves a revision: only a changed look repaints, as on the card.
bool BookAudioPanelActivity::handleCustomInput() {
  const Shown now = currentShown();
  const uint32_t revision = READ_ALOUD.revision() + OUTPUT_LINK.revision();
  if (now != shown || revision != shownRevision) {
    shownRevision = revision;
    char state[LINE_CAP];
    char output[LINE_CAP];
    lineTexts(now, state, output);
    if (now != shown || strcmp(state, stateLine) != 0 || strcmp(output, outputLine) != 0) {
      {
        RenderLock lock;  // the render task reads the rows and their lines
        if (now != shown) {
          const Row selected = nav.selected >= 0 && nav.selected < rowCount ? rowOrder[nav.selected] : RowState;
          shown = now;
          layoutRows(now, selected);
        }
        memcpy(stateLine, state, LINE_CAP);
        memcpy(outputLine, output, LINE_CAP);
      }
      requestUpdate();
    }
  }
  return popup.handleInput(mappedInput, [this] { requestUpdate(); });
}

// A tap names a place in the frame drawn last: rows may have moved since that frame, so it acts on the row
// drawn there.
void BookAudioPanelActivity::onRowAction(const fui::ActionEvent& event) {
  if (event.longPress) return;
  Row row = RowState;
  {
    RenderLock lock;  // the render task writes the drawn order
    if (event.value < 0 || event.value >= drawnCount) return;
    row = drawnOrder[event.value];
  }
  const int index = indexOf(row);
  if (index < 0) return;  // that row is gone
  nav.selected = index;
  activateIndex(index);
}

void BookAudioPanelActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));

  drawnCount = rowCount;
  for (int i = 0; i < rowCount; ++i) {
    const Row row = rowOrder[i];
    values[i] = valueText(row);
    fui::ListItem item;
    item.label = row == RowPlay ? playLabel() : I18N.get(ROW_NAMES[row]);
    item.value = values[i].c_str();
    item.actionValue = static_cast<int16_t>(i);  // the list bounds it by listCount(); onRowAction() maps it
    drawnOrder[i] = row;
    rows[i] = item;
  }

  fui::ListProps props;
  props.items = rows;
  props.count = rowCount;
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;  // physical buttons stay in loop()
  syncListViewport(screen, props);
  screen.list(props);
}

void BookAudioPanelActivity::render(RenderLock&& lock) {
  if (popup.processRender(renderer, mappedInput)) return;
  UiListActivity::render(std::move(lock));
}

#endif
