#pragma once

// Read-aloud (CROSSPOINT_TTS, Metalio only): the one session of the features that read a book aloud
// through the same audio output as audiobooks. A session and an audiobook never play together, and only
// one feature's session is open at a time.
//
// The session (READ_ALOUD) owns what the features share: its state, the transport, the output and its
// stream, the requests other screens make of the open reader, and the status the screens show. The
// engine that opened it (a SessionEngine) produces the audio.
//
// Ownership: the main loop calls every method except the status getters, which any task may call.

#if CROSSPOINT_TTS

#if !CROSSPOINT_AUDIOBOOK
#error "CROSSPOINT_TTS needs CROSSPOINT_AUDIOBOOK (read-aloud shares the audio output)"
#endif

#include <AudioOwnerCore.h>
#include <OutputPolicy.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>

#include "MarkedPcmOutput.h"
#include "ReadAloudSettings.h"

namespace readaloud {

// The speaker user a feature plays as.
constexpr audiocore::AudioUser userOf(const Feature feature) {
  return feature == Feature::Narration ? audiocore::AudioUser::ReadAlong : audiocore::AudioUser::ReadAloud;
}

enum class Error : uint8_t {
  None,
  VoiceFileMissing,
  LexiconFileMissing,
  LexiconImportFailed,
  NotEnoughMemory,
  EngineInitFailed,
  OutputFailed,  // paused, or refused at start, for an output cause (outputCause())
  NarrationNoMemory,
  NarrationUnreadable,        // the narration's audio or clips could not be read
  NarrationAudioUnsupported,  // a codec the player has no decoder for
  NarrationEnded,             // no narration from the reading position on
};

// The reason a session paused, not why it failed: it keeps the session, and resume() or stop() clears it.
inline bool isPauseReason(const Error error) { return error == Error::OutputFailed; }

// Loading: the model is read from the card across tick() calls. Active: the tasks run.
enum class State : uint8_t { Idle, Loading, Active };

struct Playing {
  uint32_t gen = 0;
  uint32_t id = 0;
  bool valid = false;
};

// What a start or a resume waits for until its first audio plays: the output, the voice's model or the
// narration's track.
enum class Step : uint8_t { None, Output, Voice, Narration };

// What differs between the features in a session. The session calls it from the main loop, except the
// three status getters, which follow its own getters' rule.
class SessionEngine {
 public:
  virtual Feature feature() const = 0;
  // Its tasks, other than the output task, still run.
  virtual bool tasksAlive() const = 0;
  // Its tasks have ended: forgets their handles.
  virtual void forgetTasks() = 0;
  // Loading: reads the next part of the voice. A feature that never loads does nothing.
  virtual void loadStep() = 0;
  // Frees what its start took and gives the audio channel back. Its tasks have ended.
  virtual void release() = 0;
  // Logs the end of its session.
  virtual void logEnd() = 0;
  // Status: it is producing audio.
  virtual bool working() const = 0;
  // Status: more audio is coming, being produced or queued.
  virtual bool moreComing() const = 0;
  // Status: utterances it counts beyond the output's pending ones.
  virtual int held() const = 0;
  // The output came up: what waited for it may start.
  virtual void onOutputUp() = 0;
  // With the output up, what its first audio still waits for.
  virtual Step waitStep() const = 0;

 protected:
  ~SessionEngine() = default;
};

class ReadAloudSession {
 public:
  static ReadAloudSession& instance();

  // Stops the tasks and the stream and frees everything. Safe in any state. Blocks up to about 3 s.
  // Gives the speaker back once the tasks have stopped: a task that would not stop keeps it, so the
  // next claim by another feature tries the stop again.
  void stop();
  // A task did not stop and still holds the session's buffers and audio channel.
  bool tasksStuck() const { return tasksStuck_; }
  bool narrating() const { return feature() == Feature::Narration; }
  // The feature of the open session; the voice while none is open.
  Feature feature() const;

  // A session paused while loading stays silent until resume().
  void pause();
  void resume();
  void toggle();
  // Pauses for `cause` (a search, an output change) with OutputFailed, so the reason shows until
  // resume(). A session already paused for an output reason takes the newer one; an Idle session, or
  // one the user paused, is left alone.
  void pauseFor(audiocore::OutputCause cause);
  // A start keeps its sound, once ready, until the reader lets it go: the page has shown the first unit's
  // highlight, or owes none. A resume clears the hold; the session's own stream restarts never wait. Main loop.
  bool waitsForShade() const { return heldForShade_; }
  void releaseFirstSound();
  // Idle only: keeps why a start was refused (OutputFailed with `cause`) for the control center.
  void noteRefusedStart(audiocore::OutputCause cause);
  // Gives the speaker back unless a session is open or a task that would not stop still holds its
  // buffers and audio channel.
  void releaseSpeakerIfStopped();

  // What other screens (the control center) ask of the open reader, which acts on it in its next
  // tick. The latest request wins.
  enum class ReaderRequest : uint8_t { None, Start, Back, Forward };
  // A reader that can read aloud is open, also under another screen. Clears the request.
  void setReaderOpen(bool open);
  bool readerOpen() const { return readerOpen_; }
  void request(ReaderRequest r) { request_ = r; }
  ReaderRequest pendingRequest() const { return request_; }
  ReaderRequest takeRequest() {
    const ReaderRequest r = request_;
    request_ = ReaderRequest::None;
    return r;
  }

  // Loading, output bring-up, prebuffering, stream start and stop. Main loop, every pass.
  void tick();

  // What a start or a resume waits for until its first audio plays. None without a session, while
  // paused, and once the audio plays. Main loop.
  Step step() const;
  // The step as the status popup and the control center say it; Output is the output's progress
  // with its seconds left. Returns the length written.
  static size_t stepText(Step step, char* out, size_t cap);
  // A session waits for its first audio (the voice loads, the output comes up) and is not paused: the panels
  // offer no start then. A session paused while loading is paused, not starting. Main loop.
  bool isStarting() const { return isActive() && !isPaused() && (state() == State::Loading || step() != Step::None); }

  // --- status, readable from any task ---
  State state() const { return state_.load(); }
  // A session exists: loading, playing or paused.
  bool isActive() const { return state_.load() != State::Idle; }
  // The session's output came up since it started. A pause or an output failure may have stopped it since.
  bool outputUp() const { return isActive() && outputUp_.load(); }
  // The book being read, so a change to another book leaves the session alone. Main loop only.
  void setBookPath(const std::string& path) { bookPath_ = path; }
  // True when changing `path` (a file or folder) changes the book being read.
  bool isAffectedBy(const std::string& path) const;
  bool isPaused() const { return userPaused_.load(); }
  uint32_t generation() const { return out_.generation.load(); }
  // The utterance whose audio started last. Valid only for the current generation.
  Playing playing() const;
  Playing highlightPlaying(Playing actual) const;
  // The id of the utterance that was played to its end last.
  uint32_t finishedId() const { return out_.finishedId.load(); }
  // Queued, being synthesized, or buffered utterances; with narration, also while clips remain.
  int outstanding() const;
  // Writing PCM, or synthesizing; false while paused with a full buffer.
  bool isSynthesizingOrPlaying() const;
  // Synthesis is working or has sentences queued, and less than `ms` of speech is ready to play.
  // False while synthesis waits for the reader to queue more (at its queue limit).
  bool speechBufferBelow(uint32_t ms) const;
  Error lastError() const { return static_cast<Error>(lastError_.load()); }
  // Why the output failed or refused, for the text of an OutputFailed error. A
  // start, resume() and stop() clear it.
  audiocore::OutputCause outputCause() const { return outputCause_.load(); }
  // Changes on every observable change.
  bool consumeListClean() { return listClean_.exchange(false); }
  uint32_t revision() const { return revision_.load(); }

 private:
  friend class ReadAloudService;
  friend class ReadAlongService;
  ReadAloudSession() = default;

  // --- for the engines, main loop ---
  // Before a start: stops the open session, and frees one whose task would not stop. Then clears the
  // last error and output cause. EngineInitFailed while that task still runs.
  Error closeForStart();
  // Before the speaker claim: opens the bus and checks the settings. OutputFailed with the cause.
  Error checkOutput();
  // After the speaker claim: `engine` plays this session.
  void open(SessionEngine& engine);
  // After open(), before the session's buffers: takes the audio channel.
  Error holdOutput();
  // Before the session's tasks start.
  void resetSession();
  void enter(State state);
  unsigned long sessionStartedMs() const { return sessionStartedMs_; }
  bool joinTasks();
  void releaseEngine();
  void setError(Error error);  // also the engines' tasks

  // The feature this session plays as: ReadAlong for a narration, else ReadAloud.
  audiocore::AudioUser user() const;
  void tickOutput();
  void pauseForOutput(audiocore::OutputCause cause);

  // --- main loop state ---
  bool tasksStuck_ = false;
  bool waiting_ = false;        // bringing the output up
  bool awaitingAudio_ = false;  // a start or resume whose first audio has not played yet
  // The next output request: Start for a new session, Play after a resume, Continue for the
  // session's own stream restarts.
  audiocore::RequestKind nextKind_ = audiocore::RequestKind::Start;
  bool holdForShade_ = false;  // a start's sound waits for its first highlight (releaseFirstSound())
  bool heldForShade_ = false;  // the sound is ready and waits only for that
  unsigned long drainedSinceMs_ = 0;
  unsigned long shadeHeldSinceMs_ = 0;
  unsigned long sessionStartedMs_ = 0;
  std::string bookPath_;
  bool readerOpen_ = false;
  ReaderRequest request_ = ReaderRequest::None;
  // The engine of the session, from open() until releaseEngine(): set in every state but Idle, and while
  // tasksStuck_. A voice start that fails after open() leaves it set while Idle. The last engine opened
  // stays for the status getters that read its queue.
  std::atomic<SessionEngine*> engine_{nullptr};
  std::atomic<SessionEngine*> lastEngine_{nullptr};

  // --- shared with the tasks ---
  std::atomic<State> state_{State::Idle};
  std::atomic<bool> userPaused_{false};
  std::atomic<uint8_t> lastError_{static_cast<uint8_t>(Error::None)};
  std::atomic<audiocore::OutputCause> outputCause_{audiocore::OutputCause::None};
  std::atomic<bool> listClean_{false};
  std::atomic<uint32_t> revision_{0};
  std::atomic<bool> quit_{false};
  // The output came up in this session. Until then nothing loads: the voice model waits, and the
  // narration reader task reads nothing.
  std::atomic<bool> outputUp_{false};
  // Utterances queued, being synthesized or buffered are counted in its `pending`. Each is retired
  // exactly once: by the engine that queued it (dropped, stale or stopped), or by the output task (its
  // End message, of any generation).
  MarkedPcmOutput out_{quit_, revision_};
};

}  // namespace readaloud

#define READ_ALOUD readaloud::ReadAloudSession::instance()

#endif
