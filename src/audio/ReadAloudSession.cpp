#include "ReadAloudSession.h"

#if CROSSPOINT_TTS

#include <BookModel.h>
#include <HalAudio.h>
#include <I18n.h>
#include <Logging.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <cstdio>

#include "audio/AudioOutput.h"
#include "audio/AudioOwner.h"

namespace readaloud {
namespace {

constexpr size_t PREBUFFER_SAMPLES = 16000;  // narration: 1 s
constexpr size_t VOICE_PREBUFFER_SAMPLES = 32000;  // voice: 2 s
constexpr uint32_t DRAIN_STOP_MS = 2000;
// A start's sound waits for the page to show its first highlight; false starts it as soon as it is ready. The
// reader's highlight watch ends a wait that lasts: it counts a held start as owed (EpubReaderActivity).
constexpr bool SOUND_AFTER_FIRST_SHADE = true;
constexpr uint32_t STOP_WAIT_MS = 3000;

}  // namespace

ReadAloudSession& ReadAloudSession::instance() {
  static ReadAloudSession session;
  return session;
}

// ---------------------------------------------------------------------------
// Session: start, stop

void ReadAloudSession::setError(const Error error) {
  lastError_ = static_cast<uint8_t>(error);
  revision_++;
}

Feature ReadAloudSession::feature() const {
  const SessionEngine* engine = engine_.load();
  return engine ? engine->feature() : Feature::Voice;
}

audiocore::AudioUser ReadAloudSession::user() const { return userOf(feature()); }

Error ReadAloudSession::closeForStart() {
  if (state_.load() != State::Idle) stop();
  if (tasksStuck_) {
    if (!joinTasks()) return Error::EngineInitFailed;
    releaseEngine();
  }
  setError(Error::None);
  outputCause_ = audiocore::OutputCause::None;
  return Error::None;
}

Error ReadAloudSession::checkOutput() {
  const audiocore::OutputCause cause = OUTPUT_LINK.open() ? OUTPUT_LINK.refusalAtOnce() : audiocore::OutputCause::NoBus;
  if (cause == audiocore::OutputCause::None) return Error::None;
  LOG_ERR("TTS", "Start refused: output cause %u", static_cast<unsigned>(cause));
  noteRefusedStart(cause);
  return Error::OutputFailed;
}

void ReadAloudSession::open(SessionEngine& engine) {
  engine_ = &engine;
  lastEngine_ = &engine;
}

Error ReadAloudSession::holdOutput() {
  // Before the session's own buffers: the channel's DMA buffers need internal RAM that those take.
  const audiocore::OutputCause cause = OUTPUT_LINK.holdChannel(user());
  if (cause != audiocore::OutputCause::None) {
    LOG_ERR("TTS", "Audio channel not held: output cause %u", static_cast<unsigned>(cause));
    noteRefusedStart(cause);  // still Idle: the card says why
    return Error::OutputFailed;
  }
  nextKind_ = audiocore::RequestKind::Start;
  return Error::None;
}

void ReadAloudSession::resetSession() {
  quit_ = false;
  userPaused_ = false;
  out_.reset();
  waiting_ = false;
  outputUp_ = false;
  awaitingAudio_ = true;
  holdForShade_ = SOUND_AFTER_FIRST_SHADE;
  heldForShade_ = false;
  drainedSinceMs_ = 0;
  sessionStartedMs_ = millis();
}

void ReadAloudSession::enter(const State state) {
  state_ = state;
  revision_++;
}

bool ReadAloudSession::joinTasks() {
  // No notify: the synth task may have deleted itself already, and it wakes every WAIT_TICKS.
  quit_ = true;
  const unsigned long start = millis();
  SessionEngine& engine = *engine_.load();
  const auto alive = [this, &engine] { return engine.tasksAlive() || out_.taskAlive(); };
  while (alive() && millis() - start < STOP_WAIT_MS) vTaskDelay(pdMS_TO_TICKS(10));
  if (alive()) {
    LOG_ERR("TTS", "A task did not stop; keeping its buffers");
    tasksStuck_ = true;
    return false;
  }
  tasksStuck_ = false;
  engine.forgetTasks();
  out_.forgetTask();
  return true;
}

void ReadAloudSession::stop() {
  // A stopped session keeps no pause reason: a paused one ends with no error.
  outputCause_ = audiocore::OutputCause::None;
  if (isPauseReason(lastError())) lastError_ = static_cast<uint8_t>(Error::None);
  if (state_.load() == State::Idle && !tasksStuck_) {
    releaseSpeakerIfStopped();
    return;
  }
  const bool wasActive = state_.load() == State::Active;
  quit_ = true;
  userPaused_ = true;  // nothing else starts while stopping
  holdForShade_ = false;
  heldForShade_ = false;
  OUTPUT_LINK.cancel(user());
  waiting_ = false;
  out_.stopStream(user());
  const bool joined = joinTasks();
  state_ = State::Idle;
  listClean_ = true;
  revision_++;
  if (!joined) return;  // a stuck task still uses the buffers; closeForStart() or the next claim retries the join
  if (wasActive) engine_.load()->logEnd();
  releaseEngine();
  releaseSpeakerIfStopped();
}

void ReadAloudSession::releaseSpeakerIfStopped() {
  // A task that would not stop still holds the session's buffers and audio channel.
  if (state_.load() != State::Idle || tasksStuck_) return;
  AUDIO_OWNER.release(audiocore::AudioUser::ReadAloud);
  AUDIO_OWNER.release(audiocore::AudioUser::ReadAlong);
}

void ReadAloudSession::releaseEngine() {
  engine_.load()->release();
  out_.playing = UINT64_MAX;
  engine_ = nullptr;
}

// ---------------------------------------------------------------------------
// Transport

void ReadAloudSession::pause() {
  if (state_.load() == State::Idle) return;
  userPaused_ = true;
  OUTPUT_LINK.cancel(user());  // a request would go on behind other screens
  waiting_ = false;
  out_.stopStream(user());
  revision_++;
}

void ReadAloudSession::resume() {
  if (state_.load() == State::Idle) return;
  userPaused_ = false;
  holdForShade_ = false;  // only a start waits for the highlight
  heldForShade_ = false;
  if (isPauseReason(lastError())) lastError_ = static_cast<uint8_t>(Error::None);
  outputCause_ = audiocore::OutputCause::None;
  // A press may connect and re-link; before the output first came up, the speaker is set up again.
  nextKind_ = outputUp_.load() ? audiocore::RequestKind::Play : audiocore::RequestKind::Start;
  awaitingAudio_ = true;
  revision_++;
}

void ReadAloudSession::pauseFor(const audiocore::OutputCause cause) {
  if (state_.load() == State::Idle) return;
  if (userPaused_.load()) {
    // Already paused for an output reason: the newer one replaces it. A user's own pause stays as it is.
    if (outputCause_.load() != audiocore::OutputCause::None) {
      outputCause_ = cause;
      revision_++;
    }
    return;
  }
  // A session in a drain gap is still paused.
  LOG_INF("TTS", "Paused for output cause %u", static_cast<unsigned>(cause));
  pause();
  outputCause_ = cause;
  setError(Error::OutputFailed);
}

void ReadAloudSession::releaseFirstSound() {
  if (!holdForShade_) return;
  holdForShade_ = false;
  if (heldForShade_) {
    LOG_INF("TTS", "Sound released after %lu ms waiting for the first highlight",
            static_cast<unsigned long>(millis() - shadeHeldSinceMs_));
  }
  heldForShade_ = false;
}

void ReadAloudSession::noteRefusedStart(const audiocore::OutputCause cause) {
  if (state_.load() != State::Idle) return;
  outputCause_ = cause;
  setError(Error::OutputFailed);
}

void ReadAloudSession::toggle() {
  if (userPaused_.load()) {
    resume();
  } else {
    pause();
  }
}

Step ReadAloudSession::step() const {
  if (state_.load() == State::Idle || userPaused_.load() || !awaitingAudio_) return Step::None;
  if (!outputUp_.load() || waiting_) return Step::Output;
  // Held for the first highlight, the sound waits only for the page: the step popup goes, and the page paint that
  // removes it draws the highlight. The reader's watch counts this wait because no step is shown.
  if (heldForShade_) return Step::None;
  return engine_.load()->waitStep();
}

size_t ReadAloudSession::stepText(const Step step, char* out, const size_t cap) {
  if (!out || cap == 0) return 0;
  out[0] = '\0';
  const char* text = "";
  switch (step) {
    case Step::None:
      break;
    case Step::Output:
      return OUTPUT_LINK.progressText(out, cap);
    case Step::Voice:
      text = tr(STR_TTS_LOADING);
      break;
    case Step::Narration:
      text = tr(STR_TTS_STEP_NARRATION);
      break;
  }
  const int written = snprintf(out, cap, "%s", text);
  if (written <= 0) return 0;
  return std::min(static_cast<size_t>(written), cap - 1);
}

void ReadAloudSession::setReaderOpen(const bool open) {
  readerOpen_ = open;
  request_ = ReaderRequest::None;
}

bool ReadAloudSession::isAffectedBy(const std::string& path) const {
  // No book recorded: any change may be to it.
  return isActive() && (bookPath_.empty() || audiobook::affectsPath(path, bookPath_));
}

Playing ReadAloudSession::playing() const {
  const uint64_t packed = out_.playing.load();
  if (packed == UINT64_MAX) return {};
  return {static_cast<uint32_t>(packed >> 32), static_cast<uint32_t>(packed & 0xFFFFFFFFu), true};
}

Playing ReadAloudSession::highlightPlaying(Playing actual) const {
  if (!actual.valid || narrating()) return actual;
  const uint64_t current = (static_cast<uint64_t>(actual.gen) << 32) | actual.id;
  const uint64_t next = out_.preview(current);
  return {static_cast<uint32_t>(next >> 32), static_cast<uint32_t>(next), true};
}

int ReadAloudSession::outstanding() const {
  const SessionEngine* engine = engine_.load();
  return out_.pending.load() + (engine ? engine->held() : 0);
}

bool ReadAloudSession::isSynthesizingOrPlaying() const {
  const State s = state_.load();
  if (s == State::Idle) return false;
  // Paused before the output came up: nothing runs until the user resumes.
  if (isPaused() && !outputUp_.load()) return false;
  if (s == State::Loading) return true;
  const SessionEngine* engine = lastEngine_.load();
  return out_.streamOn.load() || (engine->working() && !out_.producerBlocked.load()) || (waiting_ && !isPaused());
}

bool ReadAloudSession::speechBufferBelow(const uint32_t ms) const {
  const SessionEngine* engine = lastEngine_.load();
  const bool moreComing = engine && engine->moreComing();
  return moreComing && out_.bufferedSamples.load() < static_cast<int32_t>(ms * (16000 / 1000));
}

// ---------------------------------------------------------------------------
// Output state machine (main loop)

void ReadAloudSession::tick() {
  const State s = state_.load();
  if (s == State::Idle) {
    // A task that did not stop in time has gone since: free what it was using. No blocking join
    // here, so a task that never exits cannot stall every loop.
    if (tasksStuck_ && !engine_.load()->tasksAlive() && !out_.taskAlive()) {
      tasksStuck_ = false;
      engine_.load()->forgetTasks();
      out_.forgetTask();
      releaseEngine();
      releaseSpeakerIfStopped();
    }
    return;
  }
  if (s == State::Loading) {
    // The output comes up before the voice loads.
    if (!outputUp_.load()) {
      tickOutput();
      return;
    }
    engine_.load()->loadStep();
    return;
  }

  const Error error = lastError();
  if (error != Error::None && !isPauseReason(error)) {
    stop();  // the engine failed in a task
    return;
  }
  tickOutput();
}

void ReadAloudSession::tickOutput() {
  using audiocore::Verdict;
  const unsigned long now = millis();
  if (isPaused()) {
    OUTPUT_LINK.cancel(user());
    waiting_ = false;
    out_.stopStream(user());
    drainedSinceMs_ = 0;
    return;
  }

  if (out_.streamOn.load()) {
    const audiocore::OutputPoll p = OUTPUT_LINK.poll(user());
    if (p.verdict == Verdict::Refused) {
      pauseForOutput(p.cause);
    } else if (p.verdict == Verdict::None) {
      LOG_ERR("TTS", "Output lease dropped while streaming");
      pauseForOutput(audiocore::OutputCause::ModuleBusy);
    } else if (out_.pending.load() <= 0 && out_.bufferedSamples.load() <= 0) {
      // Nothing left to say: close the stream after a while so the amplifier turns off. The next
      // stream asks to continue on the same link.
      if (drainedSinceMs_ == 0) drainedSinceMs_ = now;
      if (now - drainedSinceMs_ > DRAIN_STOP_MS) {
        out_.stopStream(user());
        nextKind_ = audiocore::RequestKind::Continue;
      }
    } else {
      drainedSinceMs_ = 0;
    }
    return;
  }

  drainedSinceMs_ = 0;
  // A session brings its output up first, before anything is queued. With nothing to say it holds
  // no request; a request that failed meanwhile still pauses it.
  if (outputUp_.load() && out_.pending.load() <= 0 && out_.bufferedSamples.load() <= 0) {
    const audiocore::OutputPoll p = OUTPUT_LINK.poll(user());
    if (p.verdict == Verdict::Refused) {
      pauseForOutput(p.cause);
      return;
    }
    OUTPUT_LINK.cancel(user());
    waiting_ = false;
    return;
  }

  audiocore::OutputPoll p = OUTPUT_LINK.poll(user());
  if (p.verdict == Verdict::None) {
    p = OUTPUT_LINK.request(user(), nextKind_);
    if (p.verdict == Verdict::Refused) {
      pauseForOutput(p.cause);
      return;
    }
    waiting_ = true;
    awaitingAudio_ = true;  // the reader says what it waits for, also after the output dropped
    revision_++;
    return;
  }
  if (p.verdict == Verdict::Working) return;
  if (p.verdict == Verdict::Refused) {
    // Before the output first came up, the session stays open and paused; resume() asks again.
    pauseForOutput(p.cause);
    return;
  }

  // Ready: this session holds the output.
  if (waiting_) revision_++;  // the step shown moves on
  waiting_ = false;
  SessionEngine& engine = *engine_.load();
  if (!outputUp_.exchange(true)) {
    LOG_INF("TTS", "Output up after %lu ms", static_cast<unsigned long>(now - sessionStartedMs_));
    revision_++;
    engine.onOutputUp();
  }
  nextKind_ = audiocore::RequestKind::Continue;

  // Give synthesis a head start, including after a resume. Narration keeps
  // its original startup policy; a short last utterance must still play.
  const bool moreComing = engine.moreComing();
  const size_t target = narrating() ? PREBUFFER_SAMPLES : VOICE_PREBUFFER_SAMPLES;
  const bool prebuffered = out_.bufferedSamples.load() >= static_cast<int32_t>(target) ||
                           (narrating() && out_.sentEnds.load() != out_.endsAtStreamOff) ||
                           out_.producerBlocked.load() || !moreComing;
  if (!prebuffered || out_.bufferedSamples.load() <= 0) return;
  if (holdForShade_) {
    if (!heldForShade_) {
      heldForShade_ = true;
      shadeHeldSinceMs_ = now;
      LOG_INF("TTS", "Sound ready after %lu ms: waits for the first highlight",
              static_cast<unsigned long>(now - sessionStartedMs_));
      revision_++;
    }
    return;
  }
  const audiocore::OutputCause cause = OUTPUT_LINK.startStream(user());
  if (cause != audiocore::OutputCause::None) {
    pauseForOutput(cause);
    return;
  }
  out_.streamOn = true;
  awaitingAudio_ = false;
  revision_++;
}

// The reason shows until resume(), which asks for the output again; nothing resumes by itself.
void ReadAloudSession::pauseForOutput(const audiocore::OutputCause cause) {
  userPaused_ = true;
  outputCause_ = cause;
  setError(Error::OutputFailed);
  waiting_ = false;
  OUTPUT_LINK.cancel(user());
  out_.stopStream(user());
  LOG_ERR("TTS", "Paused: output cause %u", static_cast<unsigned>(cause));
  revision_++;
}

}  // namespace readaloud

#endif
