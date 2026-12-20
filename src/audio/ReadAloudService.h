#pragma once

// Read-aloud (CROSSPOINT_TTS, Metalio only): speaks sentences with the vtts engine through the
// same audio output as audiobooks. The two never play together.
//
// The session (ReadAloudSession.h, READ_ALOUD) holds the state, the transport and the output; this
// engine (READ_ALOUD_VOICE) starts it and produces its audio. While a session is open two FreeRTOS
// tasks run. The synthesis task takes queued utterances, turns text into speech, runs it through the
// speed pipeline and puts 16 kHz PCM in a message buffer. The output task takes it out and writes it
// to HalAudio.
//
// The caller (the reader) owns the text and the position. It keeps a few utterances queued and
// reads the session's playing() to follow the sentence being spoken, also while another screen is on top. After
// a jump it calls flush() and queues the new text; ids from an older generation are stale.
//
// A book with its own narration plays that instead of a voice (ReadAlongService.h).
//
// Ownership: the main loop calls every method, except the SessionEngine status ones (ReadAloudSession.h).

#if CROSSPOINT_TTS

#include <HalStorage.h>
#include <ReadAloudSpeed.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "MarkedPcmOutput.h"
#include "ReadAloudSession.h"
#include "ReadAloudSettings.h"

namespace audiobook {
class PcmPipeline;
}

namespace readaloud {

enum class VoiceId : uint8_t { EnS, EnM, ViS, ViM, ViEnS, ViEnM };
inline constexpr uint8_t VOICE_COUNT = 6;
// The larger voice of each language: Voice size M.
inline constexpr bool isVoiceSizeM(const VoiceId voice) {
  return voice == VoiceId::EnM || voice == VoiceId::ViM || voice == VoiceId::ViEnM;
}

struct Config {
  VoiceId voice = VoiceId::EnS;
  Method method = Method::Sonic;
  uint8_t speedIndex = 1;  // into audiobook::PLAYBACK_SPEEDS
  uint8_t cores = 2;       // 1 or 2
};

struct SpeechItem {
  uint32_t id = 0;
  const char* text = "";   // UTF-8; copied by enqueue()
  uint16_t silenceMs = 0;  // with empty text: this much silence (a page with nothing to read)
};


class ReadAloudService final : public SessionEngine {
 public:
  static ReadAloudService& instance();

  // Logs which engine kernels are linked. Once, at boot.
  static void logBoot();
  // The file `voice` needs in the /voices/ folder of the card, without the folder. For messages.
  static const char* voiceFileName(VoiceId voice);

  Error prepare(const Config& config);

  // Opens a session: closes an open audiobook, takes the audio channel, allocates, and waits in
  // state Loading for the output; the model is read once it is up, in tick(). Returns None when the
  // session opened. An output that cannot work (no bus, no headphones paired) refuses with
  // OutputFailed before the audiobook is closed. Later problems show in the session's state() (back to
  // Idle) and lastError().
  Error start(const Config& config);

  // Queues text to speak. False when the queue is full or no voice session is open. Copies the text.
  bool enqueue(const SpeechItem& utterance);
  // Drops everything queued and buffered. Returns the new generation.
  uint32_t flush();

  // Logs the hash of one fixed sentence at one and at two cores. Runs between utterances.
  void selfTestRequest();

  // Percent of the model read while Loading.
  uint8_t loadPercent() const;

  // --- SessionEngine ---
  Feature feature() const override { return Feature::Voice; }
  bool tasksAlive() const override { return synthAlive_.load(); }
  void forgetTasks() override { synthTask_ = nullptr; }
  void loadStep() override;
  void release() override;
  void logEnd() override;
  bool working() const override { return synthWorking_.load(); }
  bool moreComing() const override { return synthWorking_.load() || slotQueued_.load() > 0; }
  int held() const override { return 0; }  // the output's pending counts its utterances
  void onOutputUp() override {}            // tick() loads the model once the output is up
  Step waitStep() const override;

 private:
  Error startTts(const Config& config);
  ReadAloudService();

  using MessageType = MarkedPcmOutput::MessageType;
  struct Slot;
  struct Engine;
  struct UtteranceRun;

  // --- main loop ---
  bool allocateSession();
  void freeSession();
  void resetSessionCounters();
  void finishLoading();
  bool startTasks();
  void fail(Error error);

  static void synthEntry(void* self);
  void synthLoop();

  // --- synthesis task ---
  bool takeSlot(Slot*& slot);
  void releaseSlot();
  bool sendSamples(const int16_t* samples, size_t count, UtteranceRun& run);
  bool feedEngine(const float* pcm, size_t count, UtteranceRun& run);
  bool feedSilence(uint32_t engineSamples, UtteranceRun& run);
  bool drainPipeline(UtteranceRun& run);
  bool speakText(const Slot& slot, UtteranceRun& run);
  void speakUtterance(const Slot& slot, audiobook::PcmPipeline& pipeline);
  void logUtterance(const UtteranceRun& run, bool completed, const Slot& slot);
  void runSelfTest();
  static int onIds(const int32_t* ids, int count, void* user);
  static int onPcm(const float* pcm, long count, void* user);

  // The session's, shared with this engine's tasks.
  MarkedPcmOutput& out_;
  std::atomic<bool>& quit_;
  std::atomic<uint32_t>& revision_;

  // --- main loop state ---
  Config config_;
  unsigned long loadStartedMs_ = 0;
  unsigned long loadChunkMaxMs_ = 0;  // the slowest voice chunk of this load
  HalFile modelFile_;
  uint8_t* loadBuffer_ = nullptr;  // internal-RAM bounce buffer for the card reads, while loading
  size_t modelBytes_ = 0;
  size_t modelLoaded_ = 0;
  size_t arenaBytes_ = 0;
  size_t arenaReserve_ = 0;
  size_t runtimeBytes_ = 0;
  HalFile lexFile_;
  uint8_t* lexData_ = nullptr;
  size_t lexLoaded_ = 0;
  size_t lexBytes_ = 0;
  float lengthScale_ = 1.0f;
  float pipelineSpeed_ = 1.0f;
  float gain_ = 1.0f;
  bool parOk_ = false;
  bool outStage_ = false;
  bool fastScratch_ = false;
  uint8_t batteryAtStart_ = 0;

  // --- shared with the tasks ---
  uint8_t silentFailures_ = 0;           // synth task only: utterances in a row that failed with no sound
  std::atomic<bool> synthAlive_{false};  // the synthesis task
  // Holds a slot.
  std::atomic<bool> synthWorking_{false};
  std::atomic<bool> selfTest_{false};
  std::atomic<uint32_t> totalUtterances_{0};
  std::atomic<uint32_t> totalEngineMs_{0};
  std::atomic<uint32_t> totalSynthMs_{0};
  std::atomic<uint32_t> synthStackFree_{0};
  uint32_t loggedUnderruns_ = 0;  // synthesis task only

  // Slot ring, under slotMutex_.
  uint8_t slotRead_ = 0;
  uint8_t slotWrite_ = 0;
  std::atomic<int> slotQueued_{0};
  int8_t slotTaken_ = -1;

  Engine* engine_ = nullptr;
  uint8_t* model_ = nullptr;
  uint8_t* arena_ = nullptr;
  uint8_t* runtime_ = nullptr;
  uint8_t* fast_ = nullptr;
  uint8_t* stage_ = nullptr;
  Slot* slots_ = nullptr;
  void* slotMutex_ = nullptr;  // SemaphoreHandle_t
  TaskHandle_t synthTask_ = nullptr;
};

}  // namespace readaloud

#define READ_ALOUD_VOICE readaloud::ReadAloudService::instance()

#endif
