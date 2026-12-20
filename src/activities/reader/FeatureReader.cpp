#include "FeatureReader.h"

#if CROSSPOINT_TTS

#include <I18n.h>
#include <Logging.h>
#include <PcmPipeline.h>

#include <cstdio>

#include "CrossPointSettings.h"
#include "audio/AudioOutput.h"
#include "audio/AudioOwner.h"

namespace readaloud {
namespace {

bool known(const uint32_t offset) { return offset != UNKNOWN_OFFSET; }

}  // namespace

HighlightStyle FeatureReader::highlightStyle() const { return highlightFor(SETTINGS.readAloud, feature()); }

Feature FeatureReader::chooseFeature(const Epub& epub) {
  return defaultFeature(started_, lastStarted_, narration_.inspect(epub).status == NarrationInfo::Status::Ready);
}

Error FeatureReader::prepare(const Epub& epub, const std::vector<Word>& sampleWords, const Feature feature) {
  const ReadAloudSettings& settings = SETTINGS.readAloud;
  prepared_ = feature;
  speedIndex_ = speedFor(settings, feature);
  if (narrated()) {
    // Never the voice instead: the panel offers no Start for narration that cannot play.
    const NarrationInfo::Status status = narration_.inspect(epub).status;
    if (status != NarrationInfo::Status::Ready) {
      LOG_ERR("TTS", "The narration cannot play: status %u", static_cast<unsigned>(status));
      return status == NarrationInfo::Status::AudioUnsupported ? Error::NarrationAudioUnsupported
                                                               : Error::NarrationUnreadable;
    }
    return Error::None;
  }
  return aloud_.prepare(epub, sampleWords, speedIndex_);
}

void FeatureReader::takeSpeaker() {
  // The last prepare()'s feature: no session is open yet, so READ_ALOUD.feature() would give the voice.
  AUDIO_OWNER.claim(userOf(feature()));
  if (!OUTPUT_LINK.open()) LOG_ERR("TTS", "Audio bus did not open");  // start() reports it
}

Error FeatureReader::start(const std::shared_ptr<Epub>& epub, GfxRenderer& renderer, const Context& view,
                           const uint16_t spine, const uint32_t offset, const int minPage) {
  stop();
  const Error error = narrated() ? along_.startSession(*epub, speedIndex_) : aloud_.startSession();
  if (error != Error::None) {
    LOG_ERR("TTS", "Read aloud did not start: error %u", static_cast<unsigned>(error));
    return error;
  }

  READ_ALOUD.setBookPath(epub->getPath());
  started_ = true;  // the control center's Play keeps this feature
  lastStarted_ = feature();
  startFollowing(view, READ_ALOUD.generation());
  // The voice feeder begins for either feature: its text tools find a narration's paragraph skips too.
  aloud_.begin(epub, renderer, spine, offset, minPage);
  if (narrated()) along_.begin(epub, spine, offset);
  LOG_INF("TTS", "Reading starts at chapter %u offset %u, view chapter %d page %d%s", static_cast<unsigned>(spine),
          static_cast<unsigned>(offset), view.spine, view.page, narrated() ? " (narration)" : "");
  if (narrated() && !along_.narrateFrom(spine, offset)) {
    stop();
    return Error::NarrationEnded;
  }
  return Error::None;
}

void FeatureReader::stop() {
  if (!active()) return;
  READ_ALOUD.stop();
  finish();
}

void FeatureReader::finish() {
  endFollowing();
  aloud_.finish();
  along_.finish();
}

std::string FeatureReader::errorText(const Error error, const VoiceId voice) {
  char text[200];
  switch (error) {
    case Error::None:
      return {};
    case Error::VoiceFileMissing:
      snprintf(text, sizeof(text), tr(STR_TTS_ERR_VOICE_MISSING), ReadAloudService::voiceFileName(voice));
      return text;
    case Error::LexiconFileMissing:
      return tr(STR_TTS_ERR_WORD_LIST_MISSING);
    case Error::LexiconImportFailed:
      return tr(STR_TTS_ERR_WORD_LIST_IMPORT);
    case Error::NotEnoughMemory:
      return tr(STR_TTS_ERR_MEMORY);
    case Error::NarrationNoMemory: {
      // A refused start says by how much; a failure while playing has no such figure.
      const audiocore::Shortfall shortfall = READ_ALONG.narrationShortfall();
      if (shortfall.which == audiocore::MemoryShort::None) return tr(STR_TTS_ERR_NARRATION_MEMORY);
      snprintf(text, sizeof(text),
               shortfall.largestBlock() ? tr(STR_TTS_ERR_NARRATION_BLOCK_KB) : tr(STR_TTS_ERR_NARRATION_MEMORY_KB),
               static_cast<unsigned>(shortfall.haveKb), static_cast<unsigned>(shortfall.needKb));
      return text;
    }
    case Error::EngineInitFailed:
      return tr(STR_TTS_ERR_ENGINE);
    case Error::NarrationUnreadable:
      return tr(STR_TTS_ERR_NARRATION_UNREADABLE);
    case Error::NarrationAudioUnsupported:
      return tr(STR_TTS_ERR_NARRATION_AUDIO);
    case Error::NarrationEnded:
      return tr(STR_TTS_ERR_NARRATION_ENDED);
    case Error::OutputFailed:
      break;
  }
  // The output's own reason, in full.
  text[0] = '\0';
  OUTPUT_LINK.causeText(READ_ALOUD.outputCause(), audiobook::TextForm::Long, text, sizeof(text));
  return text;
}

std::string FeatureReader::voiceNoteText() const {
  char text[200];
  snprintf(text, sizeof(text), isVoiceSizeM(voice()) ? tr(STR_TTS_NOTE_VOICE_M) : tr(STR_TTS_NOTE_VOICE_S),
           static_cast<double>(audiobook::playbackSpeed(speedIndex_)));
  return text;
}

// ---------------------------------------------------------------------------
// Reading position

bool FeatureReader::readingPosition(uint16_t& spine, uint32_t& offset) const {
  if (!active()) return false;
  if (hasPlaying()) {
    spine = playing().spine;
    offset = playing().start;
    return known(offset);
  }
  return narrated() ? along_.position(spine, offset) : aloud_.position(spine, offset);
}

bool FeatureReader::skipParagraph(const Context& view, const bool forward) {
  uint16_t spine = 0;
  uint32_t from = 0;
  if (!active() || !readingPosition(spine, from)) return false;
  uint32_t target = 0;
  int minPage = 0;
  if (!aloud_.skipTarget(view, forward, spine, from, target, minPage)) return false;
  return narrated() ? along_.narrateFrom(spine, target) : aloud_.jumpTo(spine, target, minPage);
}

// ---------------------------------------------------------------------------
// Tick

FeatureReader::Action FeatureReader::tick(const Context& view) {
  Action action;
  if (!active()) return action;
  adoptLayout(view);

  // The session ended outside the reader: an audiobook started, the control center closed it, or something
  // failed. A lost output only pauses a session, so it is not why one ended.
  if (!READ_ALOUD.isActive()) {
    action.stopped = true;
    action.clean = takeHighlightRepaints() > 0;
    action.error = isPauseReason(READ_ALOUD.lastError()) ? Error::None : READ_ALOUD.lastError();
    if (narrated() && action.error == Error::NarrationAudioUnsupported) narration_.markAudioUnsupported();
    LOG_INF("TTS", "The session ended outside the reader (error %u)", static_cast<unsigned>(action.error));
    finish();
    return action;
  }
  checkView(view, action);
  if (narrated()) {
    along_.tick(view, action);
  } else {
    aloud_.tick(view, action);
  }
  // The feeder heard the last unit, or the narration failed: it stopped the session.
  if (action.stopped) finish();
  return action;
}

}  // namespace readaloud

#endif
