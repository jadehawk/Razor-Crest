#pragma once

// Read-along (CROSSPOINT_TTS, Metalio only): a book with its own narration (EPUB 3 Media Overlays)
// plays that instead of a voice, through the same read-aloud session and output (ReadAloudSession.h).
//
// This engine (READ_ALONG) starts the session and produces its audio. A narration session has no voice
// to load: it is Active at once. Its reader task walks the clips of whole chapters and reads their audio
// from the EPUB; its decoder task decodes it and feeds the session's output task, utterance by utterance,
// one clip each. The reader hands it a chapter's clips and, when asked, the next one.
//
// Ownership: the main loop calls every method, except the SessionEngine status ones (ReadAloudSession.h).

#if CROSSPOINT_TTS

#include <NarrationMemory.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "MarkedPcmOutput.h"
#include "ReadAloudSession.h"
#include "ReadAloudSettings.h"

namespace mediaoverlay {
struct Clip;
}

namespace readaloud {

// A chapter's narration clips, in SMIL order, in PSRAM. Shared by the reader and the narration
// tasks, so a chapter stays loaded while either still uses it.
struct NarrationSpine {
  uint16_t spine = 0;
  uint32_t count = 0;
  mediaoverlay::Clip* clips = nullptr;  // PSRAM, owned
  // A copy of `count` clips in PSRAM; null without the memory.
  static std::shared_ptr<const NarrationSpine> copyOf(uint16_t spine, const mediaoverlay::Clip* clips, uint32_t count);
  NarrationSpine() = default;
  NarrationSpine(const NarrationSpine&) = delete;
  NarrationSpine& operator=(const NarrationSpine&) = delete;
  ~NarrationSpine();
};
using NarrationSpinePtr = std::shared_ptr<const NarrationSpine>;

// One audio file of the narration: a stored entry of the EPUB, read in place.
struct NarrationTrack {
  uint32_t offset = 0;  // of its data in the EPUB file
  uint32_t size = 0;
  bool mp4 = false;  // MP4 (AAC); otherwise MP3
};

struct NarrationConfig {
  std::string bookPath;  // the EPUB file
  std::vector<NarrationTrack> tracks;
  uint8_t speedIndex = 1;  // into audiobook::PLAYBACK_SPEEDS; 1x is the narrator's own pace
};

class ReadAlongService final : public SessionEngine {
 public:
  static ReadAlongService& instance();

  // Opens a narration session (closes an open audiobook, takes the audio channel), with the session's
  // output check. It is Active at once; the reader task reads nothing before the output is up, and
  // nothing plays before narrate().
  Error startNarration(const NarrationConfig& config);
  // Plays from clip `clip` of `spine`, dropping what was playing; null stops. Returns the new
  // generation.
  uint32_t narrate(const NarrationSpinePtr& spine, uint32_t clip);
  // The chapter whose successor the narration needs next, or -1. Main loop.
  int32_t narrationWantsNextAfter() const { return narrWantAfter_.load(); }
  // The chapter that follows chapter `after` (as asked), or null when `after` is the last one with
  // narration. Ignored when the generation or the request has moved on.
  void queueNextSpine(uint32_t generation, int32_t after, const NarrationSpinePtr& next);
  // Which memory figure stopped the last narration start, and by how much, for its message. Its `which`
  // is None when no floor was short: a PSRAM shortage, or a failure while playing. Main loop.
  audiocore::Shortfall narrationShortfall() const { return narrationShortfall_; }

  // --- SessionEngine ---
  Feature feature() const override { return Feature::Narration; }
  bool tasksAlive() const override { return decoderAlive_.load() || narrReaderAlive_.load(); }
  void forgetTasks() override;
  void loadStep() override {}  // never Loading: Active at once
  void release() override;
  void logEnd() override;
  bool working() const override { return clipsLeft_.load(); }
  bool moreComing() const override { return clipsLeft_.load(); }
  int held() const override { return clipsLeft_.load() ? 1 : 0; }
  void onOutputUp() override;
  Step waitStep() const override { return Step::Narration; }  // a track opens, and may seek

 private:
  ReadAlongService();
  Error startNarrationSession(const NarrationConfig& config);

  using MessageType = MarkedPcmOutput::MessageType;
  struct NarrationShared;

  // --- main loop ---
  bool allocateNarration();
  void freeNarration();
  bool startNarrationTasks();

  static void narrationReaderEntry(void* self);
  static void narrationDecoderEntry(void* self);
  void narrationReaderLoop();
  void narrationDecoderLoop();

  // The session's, shared with this engine's tasks.
  MarkedPcmOutput& out_;
  std::atomic<bool>& quit_;
  std::atomic<uint32_t>& revision_;
  const std::atomic<bool>& outputUp_;

  // --- main loop state ---
  uint8_t batteryAtStart_ = 0;
  audiocore::Shortfall narrationShortfall_;

  // --- shared with the tasks ---
  std::atomic<bool> decoderAlive_{false};
  std::atomic<bool> narrReaderAlive_{false};
  // Clips remain in this generation: narrate() sets it, the decoder clears it after the last clip, under
  // runMutex_.
  std::atomic<bool> clipsLeft_{false};
  std::atomic<uint32_t> totalClips_{0};
  std::atomic<uint32_t> decoderStackFree_{0};
  void* runMutex_ = nullptr;  // SemaphoreHandle_t
  TaskHandle_t decoderTask_ = nullptr;

  // What narrate() and queueNextSpine() hand the reader task, under runMutex_.
  NarrationShared* narr_ = nullptr;
  std::atomic<int32_t> narrWantAfter_{-1};
  TaskHandle_t narrReaderTask_ = nullptr;
};

}  // namespace readaloud

#define READ_ALONG readaloud::ReadAlongService::instance()

#endif
