#include "ReadAloudService.h"

#if CROSSPOINT_TTS

#include <BookModel.h>
#include <HalAudio.h>
#include <HalMemory.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>
#include <PcmPipeline.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <vtts.h>
#include <vtts_lex.h>
#include <vtts_par.h>
#include <vtts_runtime.h>
#include <vtts_text.h>
#include <vtts_external_tables.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "CrossPointSettings.h"
#include "audio/AudioOutput.h"
#include "audio/AudioOwner.h"

#include <BookModel.h>
#include "audio/ReadAloudSessionConfig.h"
#include "util/TaskWatchdog.h"

namespace readaloud {
namespace {

// --- engine ---
constexpr int STREAM_IDS = VTTS_TEXT_MAX_IDS;
constexpr int CHUNK_FRAMES = 128;
constexpr int FIRST_CHUNK_FRAMES = 12;  // a short first chunk starts the sound sooner
constexpr uint32_t ENGINE_GAP_MS = VTTS_CHUNK_GAP_MS;
constexpr size_t SLOT_COUNT = 8;
constexpr size_t SLOT_BYTES = 1700;
// Utterance text is cut at this many bytes, on a code point boundary.
constexpr size_t SLOT_TEXT_BYTES = SLOT_BYTES - 16;
// Size of the arena vtts_stream_arena_bytes() asks for, per model size, reserved before the model
// is read; the exact value is known only once the model is parsed.
constexpr size_t ARENA_RESERVE_S = 1300 * 1024;
constexpr size_t ARENA_RESERVE_M = 1700 * 1024;
constexpr size_t MODEL_M_THRESHOLD = 2 * 1024 * 1024;

// --- memory gates ---
constexpr size_t FAST_SCRATCH_BYTES = 40 * 1024;
// Output staging (vtts.h) was upstream's v0.7 work-around for wrong two-core sums on the S3. The
// cause was the loopnez kernel loop; v0.13 kernels use branch loops and upstream dropped staging
// (docs/reports/performance.md). Off: CMD:TTS_SELFTEST compares one and two cores instead.
constexpr size_t OUT_STAGE_BYTES = 32 * 1024;
constexpr bool USE_OUT_STAGE = false;

// --- tasks and timing ---
constexpr uint32_t SYNTH_STACK = 24 * 1024;  // in PSRAM: it must not write flash or NVS
constexpr uint8_t MAX_SILENT_FAILURES = 3;
constexpr UBaseType_t SYNTH_PRIORITY = 5;
constexpr size_t LOAD_CHUNK_BYTES = 64 * 1024;
constexpr size_t LOAD_IO_BYTES = 8 * 1024;

uint8_t* allocatePsram(const size_t bytes) {
  return static_cast<uint8_t*>(heap_caps_aligned_alloc(16, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
}

uint8_t* allocateInternal(const size_t bytes) {
  return static_cast<uint8_t*>(heap_caps_aligned_alloc(16, bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
}


size_t utf8Boundary(const char* text, size_t limit) {
  // Cuts at most `limit` bytes without splitting a code point.
  size_t length = strnlen(text, limit + 1);
  if (length <= limit) return length;
  while (limit > 0 && (static_cast<uint8_t>(text[limit]) & 0xC0) == 0x80) limit--;
  return limit;
}

uint32_t codepoints(const char* text) {
  uint32_t count = 0;
  for (; *text; text++) {
    if ((static_cast<uint8_t>(*text) & 0xC0) != 0x80) count++;
  }
  return count;
}

int64_t nowUs() { return esp_timer_get_time(); }

}  // namespace

// One queued utterance. The text is read in place by the synthesis task while the slot is taken.
struct ReadAloudService::Slot {
  uint32_t generation;
  uint32_t id;
  uint16_t silenceMs;
  uint16_t textLength;
  char text[SLOT_BYTES - 12];
};

// Engine state in one PSRAM block, so the C structs never sit in internal RAM.
struct ReadAloudService::Engine {
  vtts_model model;
  vtts_lex lex;
  vtts_jlex ja;
  vtts_zlex zh;
  vtts_text_opts options;
  vtts_text_ws* workspace;
};

// What the synthesis task tracks for one utterance, for the log and for aborting.
struct ReadAloudService::UtteranceRun : MarkedPcmOutput::SendStats {
  ReadAloudService* service;
  audiobook::PcmPipeline* pipeline;
  uint32_t generation;
  uint32_t id;
  bool aborted;  // stale or quit: stop without an End message
  bool failed;   // the engine returned an error
  int engineError;
  int chunks;
  int idCount;
  uint32_t engineSamples;
  int64_t startUs;
  int16_t pcm[1024];
  int16_t out[SAMPLES_PER_MESSAGE];
};

ReadAloudService& ReadAloudService::instance() {
  static ReadAloudService service;
  return service;
}

ReadAloudService::ReadAloudService()
    : out_(READ_ALOUD.out_), quit_(READ_ALOUD.quit_), revision_(READ_ALOUD.revision_) {}

void ReadAloudService::logBoot() {
  LOG_INF("TTS", "Read-aloud build: kernels %s, parallel runner %s", vtts_port_name(), vtts_par_name());
}

const char* ReadAloudService::voiceFileName(const VoiceId voice) {
  return voiceInfo(voice).file;
}

// ---------------------------------------------------------------------------
// Voice and word list checks

Error ReadAloudService::prepare(const Config& config) {
  if (!voiceEnabled(config.voice)) return Error::VoiceFileMissing;
  if (!Storage.exists(voicePath(config.voice))) return Error::VoiceFileMissing;
  const char* aux = voiceAuxPath(config.voice);
  return Storage.exists(englishLexPath()) && (!aux || Storage.exists(aux)) ? Error::None : Error::LexiconFileMissing;
}

// ---------------------------------------------------------------------------
// Session: start, load, stop

bool ReadAloudService::allocateSession() {
  static_assert(sizeof(Slot) == SLOT_BYTES, "slot layout");
  const bool large = modelBytes_ > MODEL_M_THRESHOLD;
  arenaReserve_ = large ? ARENA_RESERVE_M : ARENA_RESERVE_S;
  runtimeBytes_ = vtts_runtime_bytes();

  const auto internal = HalMemory::getInternalHeap();
  const auto psram = HalMemory::getPsramHeap();
  const size_t psramNeeded = lexBytes_ + auxBytes_ + modelBytes_ + arenaReserve_ + MESSAGE_BYTES + MarkedPcmOutput::receiveBytes() +
                             sizeof(vtts_text_ws) + runtimeBytes_ + SLOT_COUNT * SLOT_BYTES + sizeof(Engine) +
                             SYNTH_STACK;
  LOG_INF("TTS", "Memory before: PSRAM free %u largest %u need %u; internal free %u largest %u",
          static_cast<unsigned>(psram.freeBytes), static_cast<unsigned>(psram.largestBlockBytes),
          static_cast<unsigned>(psramNeeded), static_cast<unsigned>(internal.freeBytes),
          static_cast<unsigned>(internal.largestBlockBytes));
  const auto dma = HalMemory::getDmaHeap();
  LOG_INF("TTS", "DMA RAM with the audio channel held: free %u largest %u", static_cast<unsigned>(dma.freeBytes),
          static_cast<unsigned>(dma.largestBlockBytes));
  if (psram.largestBlockBytes < std::max(std::max(lexBytes_, auxBytes_), std::max(modelBytes_, arenaReserve_)) || psram.freeBytes < psramNeeded + PSRAM_MARGIN ||
      internal.freeBytes < MIN_INTERNAL_FREE || internal.largestBlockBytes < MIN_INTERNAL_LARGEST ||
      dma.freeBytes < MIN_DMA_FREE || dma.largestBlockBytes < MIN_DMA_LARGEST) {
    LOG_ERR("TTS", "Not enough memory for this voice");
    return false;
  }

  // Largest first, so a fragmented heap fails early.
  model_ = allocatePsram(modelBytes_);
  if (model_ && (reinterpret_cast<uintptr_t>(model_) & 15) != 0) {
    LOG_ERR("TTS", "Model block is not 16-byte aligned: %p", static_cast<void*>(model_));
    return false;
  }
  lexData_ = allocatePsram(lexBytes_);
  if (auxBytes_) auxData_ = allocatePsram(auxBytes_);
  arena_ = allocatePsram(arenaReserve_);
  out_.allocate(allocatePsram);
  engine_ = reinterpret_cast<Engine*>(allocatePsram(sizeof(Engine)));
  slots_ = reinterpret_cast<Slot*>(allocatePsram(SLOT_COUNT * SLOT_BYTES));
  runtime_ = allocatePsram(runtimeBytes_);
  if (engine_) memset(engine_, 0, sizeof(Engine));
  if (slots_) memset(slots_, 0, SLOT_COUNT * SLOT_BYTES);
  if (engine_) engine_->workspace = reinterpret_cast<vtts_text_ws*>(allocatePsram(sizeof(vtts_text_ws)));
  slotMutex_ = xSemaphoreCreateMutex();
  if (!lexData_ || (auxBytes_ && !auxData_) || !model_ || !arena_ || !out_.allocated() || !engine_ || !slots_ || !runtime_ || !engine_->workspace ||
      !slotMutex_) {
    LOG_ERR("TTS", "OOM: session buffers");
    return false;
  }
  if (!out_.open()) return false;
  LOG_INF("TTS", "Alloc: model %p %u B, arena %p %u B, runtime %u B, workspace %u B", static_cast<void*>(model_),
          static_cast<unsigned>(modelBytes_), static_cast<void*>(arena_), static_cast<unsigned>(arenaReserve_),
          static_cast<unsigned>(runtimeBytes_), static_cast<unsigned>(sizeof(vtts_text_ws)));
  return true;
}

void ReadAloudService::freeSession() {
  // Reverse of the allocation order.
  vtts_ext_unbind();
  if (auxFile_) auxFile_.close();
  if (auxData_) heap_caps_free(auxData_);
  auxData_ = nullptr;
  auxBytes_ = auxLoaded_ = 0;
  if (lexFile_) lexFile_.close();
  if (lexData_) heap_caps_free(lexData_);
  lexData_ = nullptr;
  if (stage_) heap_caps_free(stage_);
  if (fast_) heap_caps_free(fast_);
  stage_ = nullptr;
  fast_ = nullptr;
  if (slotMutex_) vSemaphoreDelete(static_cast<SemaphoreHandle_t>(slotMutex_));
  slotMutex_ = nullptr;
  out_.free();
  if (engine_ && engine_->workspace) heap_caps_free(engine_->workspace);
  if (runtime_) heap_caps_free(runtime_);
  if (slots_) heap_caps_free(slots_);
  if (engine_) heap_caps_free(engine_);
  if (arena_) heap_caps_free(arena_);
  if (model_) heap_caps_free(model_);
  runtime_ = nullptr;
  slots_ = nullptr;
  engine_ = nullptr;
  arena_ = nullptr;
  model_ = nullptr;
  // Open only while the model loads; close() asserts on a file never opened.
  if (modelFile_) modelFile_.close();
  if (loadBuffer_) heap_caps_free(loadBuffer_);
  loadBuffer_ = nullptr;
  OUTPUT_LINK.releaseChannel(
      audiocore::AudioUser::ReadAloud);  // also after a failed start; the session's tasks have stopped
}

Error ReadAloudService::start(const Config& requested) {
  const Error error = startTts(requested);
  // A session that did not open gives the speaker back.
  if (error != Error::None) READ_ALOUD.releaseSpeakerIfStopped();
  return error;
}

Error ReadAloudService::startTts(const Config& requested) {
  const Error closed = READ_ALOUD.closeForStart();
  if (closed != Error::None) return closed;
  Config config = requested;
  if (static_cast<uint8_t>(config.voice) >= VOICE_COUNT) config.voice = VoiceId::Emma;
  if (config.speedIndex >= audiobook::PLAYBACK_SPEED_COUNT) config.speedIndex = audiobook::DEFAULT_SPEED_INDEX;
  config.method = automaticMethod(audiobook::playbackSpeed(config.speedIndex));
  if (config.cores != 1) config.cores = 2;

  silentFailures_ = 0;  // no synth task runs yet
  Error error = prepare(config);
  if (error != Error::None) return error;
  // A start that cannot work leaves the audiobook playing.
  error = READ_ALOUD.checkOutput();
  if (error != Error::None) return error;

  // The audiobook stops first: the two never play together.
  AUDIO_OWNER.claim(audiocore::AudioUser::ReadAloud);
  READ_ALOUD.open(*this);

  const VoiceInfo& voice = VOICES[static_cast<uint8_t>(config.voice)];
  if (!Storage.openFileForRead("TTS", voicePath(config.voice), modelFile_)) return Error::VoiceFileMissing;
  // Preserve the Plus OTA layout. The SD lexicon lives only for this voice session.
  if (!Storage.openFileForRead("TTS", englishLexPath(), lexFile_)) {
    modelFile_.close();
    return Error::LexiconFileMissing;
  }
  if (!lexFile_.fileSize64() || lexFile_.fileSize64() > 2 * 1024 * 1024 ||
      !modelFile_.fileSize64() || modelFile_.fileSize64() > 8 * 1024 * 1024) {
    freeSession();
    return Error::EngineInitFailed;
  }
  auxBytes_ = auxLoaded_ = 0;
  if (const char* aux = voiceAuxPath(config.voice)) {
    if (!Storage.openFileForRead("TTS", aux, auxFile_) || !auxFile_.fileSize64() ||
        auxFile_.fileSize64() > MAX_VOICE_AUX_BYTES) {
      freeSession();
      return Error::LexiconFileMissing;
    }
    auxBytes_ = static_cast<size_t>(auxFile_.fileSize64());
    LOG_INF("TTS", "Voice auxiliary data: %s, %u B", aux, static_cast<unsigned>(auxBytes_));
  }
  lexBytes_ = static_cast<size_t>(lexFile_.fileSize64());
  lexLoaded_ = 0;
  modelBytes_ = static_cast<size_t>(modelFile_.fileSize64());
  modelLoaded_ = 0;
  config_ = config;
  batteryAtStart_ = static_cast<uint8_t>(powerManager.getBatteryPercentage());

  const Error output = READ_ALOUD.holdOutput();
  if (output != Error::None) {
    freeSession();
    return output;
  }
  if (!allocateSession()) {
    freeSession();
    return Error::NotEnoughMemory;
  }
  // After the memory check, which it would count against. SD reads go through internal RAM; freed
  // after loading.
  loadBuffer_ = allocateInternal(LOAD_IO_BYTES);
  if (!loadBuffer_) {
    freeSession();
    return Error::NotEnoughMemory;
  }
  const float label = audiobook::playbackSpeed(config.speedIndex);
  speedPlan(config.method, effectiveSpeed(label), voice.calibration, lengthScale_, pipelineSpeed_);
  gain_ = gainFromDb(voice.gainDb);
  resetSessionCounters();
  loadStartedMs_ = READ_ALOUD.sessionStartedMs();
  READ_ALOUD.enter(State::Loading);
  LOG_INF("TTS",
          "Start: voice %u (%s) method %u speed %.2f (%.3f) cores %u, length scale %.3f, pipeline speed %.3f, "
          "battery %u%%",
          static_cast<unsigned>(config.voice), voice.file, static_cast<unsigned>(config.method), label,
          effectiveSpeed(label), static_cast<unsigned>(config.cores), lengthScale_, pipelineSpeed_,
          static_cast<unsigned>(batteryAtStart_));
  return Error::None;
}

// Before the tasks of a new session start.
void ReadAloudService::resetSessionCounters() {
  loadChunkMaxMs_ = 0;
  synthWorking_ = false;
  selfTest_ = false;
  loggedUnderruns_ = 0;
  totalUtterances_ = 0;
  totalEngineMs_ = 0;
  totalSynthMs_ = 0;
  synthStackFree_ = 0;
  slotRead_ = slotWrite_ = 0;
  slotQueued_ = 0;
  slotTaken_ = -1;
  READ_ALOUD.resetSession();
}

void ReadAloudService::loadStep() {
  const unsigned long chunkStartMs = millis();
  const bool readingLex = lexLoaded_ < lexBytes_;
  const bool readingAux = !readingLex && auxLoaded_ < auxBytes_;
  auto& file = readingLex ? lexFile_ : (readingAux ? auxFile_ : modelFile_);
  auto& loaded = readingLex ? lexLoaded_ : (readingAux ? auxLoaded_ : modelLoaded_);
  auto* destination = readingLex ? lexData_ : (readingAux ? auxData_ : model_);
  const size_t total = readingLex ? lexBytes_ : (readingAux ? auxBytes_ : modelBytes_);
  const size_t chunk = std::min(LOAD_CHUNK_BYTES, total - loaded);
  size_t done = 0;
  while (done < chunk) {
    const size_t want = std::min(LOAD_IO_BYTES, chunk - done);
    const int n = file.read(loadBuffer_, want);
    if (n <= 0) {
      LOG_ERR("TTS", "Voice file read failed at %u of %u", static_cast<unsigned>(modelLoaded_ + done),
              static_cast<unsigned>(modelBytes_));
      fail((readingLex || readingAux) ? Error::LexiconFileMissing : Error::VoiceFileMissing);
      return;
    }
    memcpy(destination + loaded + done, loadBuffer_, static_cast<size_t>(n));
    done += static_cast<size_t>(n);
  }
  loadChunkMaxMs_ = std::max(loadChunkMaxMs_, millis() - chunkStartMs);
  loaded += done;
  if (readingLex && loaded == total) {
    lexFile_.close();
    if (vtts_lex_init(&engine_->lex, lexData_, lexBytes_) != 0) {
      fail(Error::LexiconImportFailed);
      return;
    }
  }
  if (readingAux && loaded == total) auxFile_.close();
  revision_++;
  if (modelLoaded_ >= modelBytes_) finishLoading();
}

uint8_t ReadAloudService::loadPercent() const {
  if (READ_ALOUD.state() != State::Loading || modelBytes_ == 0) return READ_ALOUD.state() == State::Active ? 100 : 0;
  return static_cast<uint8_t>((modelLoaded_ + lexLoaded_ + auxLoaded_) * 100 / (modelBytes_ + lexBytes_ + auxBytes_));
}

void ReadAloudService::fail(const Error error) {
  READ_ALOUD.setError(error);
  READ_ALOUD.stop();
}

void ReadAloudService::finishLoading() {
  modelFile_.close();
  heap_caps_free(loadBuffer_);
  loadBuffer_ = nullptr;
  Engine& e = *engine_;
  const VoiceInfo& voice = VOICES[static_cast<uint8_t>(config_.voice)];
  const unsigned long loadMs = millis() - loadStartedMs_;

  if (vtts_init(&e.model, model_, modelBytes_) != 0 || e.model.sample_rate <= 0) {
    LOG_ERR("TTS", "Voice file is not a valid model");
    fail(Error::EngineInitFailed);
    return;
  }
  // The runtime block first: the arena dry run uses it.
  if (vtts_runtime_bind(runtime_, runtimeBytes_) != 0) {
    LOG_ERR("TTS", "Runtime block rejected");
    fail(Error::EngineInitFailed);
    return;
  }
  vtts_lang lang;
  if (vtts_text_lang_for(vtts_token_set(&e.model), voice.mode, &lang) != 0) {
    LOG_ERR("TTS", "Voice does not support text mode %s", voice.mode);
    fail(Error::EngineInitFailed);
    return;
  }
  e.options.lang = lang;
  e.options.lex = &e.lex;
  if (lang == VTTS_LANG_JA) {
    if (vtts_jlex_init(&e.ja, auxData_, auxBytes_) != 0) { fail(Error::LexiconImportFailed); return; }
    e.options.ja = &e.ja;
  } else if (lang == VTTS_LANG_ZH) {
    if (vtts_zlex_init(&e.zh, auxData_, auxBytes_) != 0) { fail(Error::LexiconImportFailed); return; }
    e.options.zh = &e.zh;
  } else if (lang == VTTS_LANG_TH) {
    if (vtts_ext_bind(lang, auxData_, auxBytes_) != 0) { fail(Error::LexiconImportFailed); return; }
  }
  const size_t arenaNeeded = vtts_stream_arena_bytes(&e.model, STREAM_IDS, CHUNK_FRAMES);
  if (arenaNeeded == 0) {
    LOG_ERR("TTS", "Arena size unavailable");
    fail(Error::EngineInitFailed);
    return;
  }
  if (arenaNeeded > arenaReserve_) {
    heap_caps_free(arena_);
    arena_ = allocatePsram(arenaNeeded);
    if (!arena_) {
      LOG_ERR("TTS", "OOM: arena %u B", static_cast<unsigned>(arenaNeeded));
      fail(Error::NotEnoughMemory);
      return;
    }
  }
  arenaBytes_ = arenaNeeded;

  // Second core and fast scratch, only while internal RAM keeps its reserve.
  parOk_ = vtts_par_init() == 0;
  if (!parOk_) LOG_ERR("TTS", "Second core worker did not start; using one core");
  const bool twoCores = config_.cores == 2 && parOk_;
  vtts_par_enable(twoCores ? 1 : 0);
  size_t largest = HalMemory::getInternalHeap().largestBlockBytes;
  fastScratch_ = largest >= FAST_SCRATCH_BYTES + MIN_INTERNAL_FREE;
  if (fastScratch_) fast_ = allocateInternal(FAST_SCRATCH_BYTES);
  fastScratch_ = fast_ != nullptr;
  vtts_set_fast_scratch(fast_, fast_ ? FAST_SCRATCH_BYTES : 0);
  largest = HalMemory::getInternalHeap().largestBlockBytes;
  outStage_ = USE_OUT_STAGE && twoCores && largest >= OUT_STAGE_BYTES + MIN_INTERNAL_FREE;
  if (outStage_) stage_ = allocateInternal(OUT_STAGE_BYTES);
  outStage_ = stage_ != nullptr;
  vtts_set_out_stage(stage_, stage_ ? OUT_STAGE_BYTES : 0);

  if (!startTasks()) {
    fail(Error::EngineInitFailed);
    return;
  }
  READ_ALOUD.enter(State::Active);
  const auto internal = HalMemory::getInternalHeap();
  const auto psram = HalMemory::getPsramHeap();
  LOG_INF("TTS",
          "Ready: load %lu ms (slowest %u KB chunk %lu ms), model %u B, arena %u B, runtime %u B, cores %u (par %s), "
          "fast scratch %s, out stage %s, lexicon mmap %u B, kernels %s",
          loadMs, static_cast<unsigned>(LOAD_CHUNK_BYTES / 1024), loadChunkMaxMs_, static_cast<unsigned>(modelBytes_),
          static_cast<unsigned>(arenaBytes_), static_cast<unsigned>(runtimeBytes_), twoCores ? 2u : 1u,
          parOk_ ? "ok" : "failed", fastScratch_ ? "on" : "off", outStage_ ? "on" : "off",
          static_cast<unsigned>(lexBytes_), vtts_port_name());
  LOG_INF("TTS", "Memory after: PSRAM free %u largest %u; internal free %u largest %u",
          static_cast<unsigned>(psram.freeBytes), static_cast<unsigned>(psram.largestBlockBytes),
          static_cast<unsigned>(internal.freeBytes), static_cast<unsigned>(internal.largestBlockBytes));

}

bool ReadAloudService::startTasks() {
  synthAlive_ = true;
  if (!out_.startTask()) {
    synthAlive_ = false;
  } else if (xTaskCreatePinnedToCoreWithCaps(synthEntry, "tts_syn", SYNTH_STACK, this, SYNTH_PRIORITY, &synthTask_,
                                             AUDIO_CORE, MALLOC_CAP_SPIRAM) != pdPASS) {
    synthAlive_ = false;
  }
  if (!synthAlive_ || !out_.taskAlive()) {
    LOG_ERR("TTS", "Could not start the tasks");
    return false;
  }
  return true;
}

void ReadAloudService::release() {
  vtts_set_fast_scratch(nullptr, 0);
  vtts_set_out_stage(nullptr, 0);
  if (parOk_) vtts_par_deinit();
  parOk_ = false;
  vtts_runtime_bind(nullptr, 0);
  freeSession();
}

void ReadAloudService::logEnd() {
  LOG_INF("TTS",
          "Stop: %lu s, %u utterances, engine %u ms, synth %u ms, underruns %u, stack free min synth %u out %u B, "
          "battery %u%% (start %u%%)",
          (millis() - READ_ALOUD.sessionStartedMs()) / 1000, static_cast<unsigned>(totalUtterances_.load()),
          static_cast<unsigned>(totalEngineMs_.load()), static_cast<unsigned>(totalSynthMs_.load()),
          static_cast<unsigned>(out_.underruns.load()), static_cast<unsigned>(synthStackFree_.load()),
          static_cast<unsigned>(out_.stackFree.load()), static_cast<unsigned>(powerManager.getBatteryPercentage()),
          static_cast<unsigned>(batteryAtStart_));
}

Step ReadAloudService::waitStep() const {
  // The model loads once; later the voice waits only for its next sentence.
  return READ_ALOUD.state() == State::Loading ? Step::Voice : Step::None;
}

// ---------------------------------------------------------------------------
// Queue

bool ReadAloudService::enqueue(const SpeechItem& utterance) {
  if (READ_ALOUD.state() == State::Idle || !slotMutex_ || READ_ALOUD.narrating()) return false;
  const char* text = utterance.text ? utterance.text : "";
  bool queued = false;
  const SemaphoreHandle_t mutex = static_cast<SemaphoreHandle_t>(slotMutex_);
  xSemaphoreTake(mutex, portMAX_DELAY);
  // After a flush the write index can catch up with the slot the synth task still reads in place.
  const bool full = slotQueued_.load() + (slotTaken_ >= 0 ? 1 : 0) >= static_cast<int>(SLOT_COUNT) ||
                    (slotTaken_ >= 0 && slotWrite_ == static_cast<uint8_t>(slotTaken_));
  if (!full) {
    Slot& slot = slots_[slotWrite_];
    const size_t length = utf8Boundary(text, SLOT_TEXT_BYTES - 1);
    slot.generation = out_.generation.load();
    slot.id = utterance.id;
    slot.silenceMs = utterance.silenceMs;
    slot.textLength = static_cast<uint16_t>(length);
    memcpy(slot.text, text, length);
    slot.text[length] = '\0';
    slotWrite_ = static_cast<uint8_t>((slotWrite_ + 1) % SLOT_COUNT);
    slotQueued_++;
    out_.pending++;
    queued = true;
  }
  // Under the mutex: the synth task clears synthAlive_ under it before deleting itself.
  if (queued && synthAlive_.load() && synthTask_) xTaskNotifyGive(synthTask_);
  xSemaphoreGive(mutex);
  return queued;
}

uint32_t ReadAloudService::flush() {
  if (!slotMutex_) return out_.generation.load();
  const SemaphoreHandle_t mutex = static_cast<SemaphoreHandle_t>(slotMutex_);
  xSemaphoreTake(mutex, portMAX_DELAY);
  // Bumping the generation makes the running synthesis abort and the output task drop what is
  // buffered. The message buffer is not reset: a task may be blocked on it.
  const uint32_t generation = ++out_.generation;
  out_.pending -= slotQueued_.load();
  slotRead_ = slotWrite_;
  slotQueued_ = 0;
  xSemaphoreGive(mutex);
  revision_++;
  return generation;
}

bool ReadAloudService::takeSlot(Slot*& slot) {
  bool found = false;
  const SemaphoreHandle_t mutex = static_cast<SemaphoreHandle_t>(slotMutex_);
  xSemaphoreTake(mutex, portMAX_DELAY);
  while (slotQueued_.load() > 0) {
    const uint8_t index = slotRead_;
    slotRead_ = static_cast<uint8_t>((slotRead_ + 1) % SLOT_COUNT);
    slotQueued_--;
    if (slots_[index].generation != out_.generation.load()) {
      out_.pending--;
      continue;
    }
    slotTaken_ = static_cast<int8_t>(index);
    synthWorking_ = true;  // under the mutex, so the queue never looks empty and idle at once
    slot = &slots_[index];
    found = true;
    break;
  }
  xSemaphoreGive(mutex);
  return found;
}

void ReadAloudService::releaseSlot() {
  const SemaphoreHandle_t mutex = static_cast<SemaphoreHandle_t>(slotMutex_);
  xSemaphoreTake(mutex, portMAX_DELAY);
  slotTaken_ = -1;
  synthWorking_ = false;
  xSemaphoreGive(mutex);
}

// ---------------------------------------------------------------------------
// Synthesis task

void ReadAloudService::synthEntry(void* self) { static_cast<ReadAloudService*>(self)->synthLoop(); }

bool ReadAloudService::sendSamples(const int16_t* samples, size_t count, UtteranceRun& run) {
  while (count > 0) {
    const size_t n = std::min(count, SAMPLES_PER_MESSAGE);
    if (!out_.send(MessageType::Pcm, run.generation, run.id, samples, n, &run)) return false;
    samples += n;
    count -= n;
  }
  return true;
}

bool ReadAloudService::drainPipeline(UtteranceRun& run) {
  for (;;) {
    const size_t n = run.pipeline->read(run.out, SAMPLES_PER_MESSAGE);
    if (n == 0) return true;
    if (!sendSamples(run.out, n, run)) return false;
  }
}

bool ReadAloudService::feedEngine(const float* pcm, size_t count, UtteranceRun& run) {
  while (count > 0) {
    const size_t n = std::min<size_t>(count, sizeof(run.pcm) / sizeof(run.pcm[0]));
    toPcm16(pcm, run.pcm, n, gain_);
    run.pipeline->write(run.pcm, n, 1);
    if (!drainPipeline(run)) return false;
    pcm += n;
    count -= n;
  }
  return true;
}

bool ReadAloudService::feedSilence(uint32_t engineSamples, UtteranceRun& run) {
  while (engineSamples > 0) {
    const size_t n = std::min<size_t>(engineSamples, sizeof(run.pcm) / sizeof(run.pcm[0]));
    memset(run.pcm, 0, n * sizeof(run.pcm[0]));  // write() filters in place
    run.pipeline->write(run.pcm, n, 1);
    if (!drainPipeline(run)) return false;
    engineSamples -= static_cast<uint32_t>(n);
  }
  return true;
}

int ReadAloudService::onPcm(const float* pcm, const long count, void* user) {
  auto* run = static_cast<UtteranceRun*>(user);
  ReadAloudService& self = *run->service;
  if (self.out_.stale(run->generation)) {
    run->aborted = true;
    return 1;
  }
  run->engineSamples += static_cast<uint32_t>(count);
  if (!self.feedEngine(pcm, static_cast<size_t>(count), *run)) {
    run->aborted = true;
    return 1;
  }
  vTaskDelay(1);  // keeps core 0's idle task running when synthesis is slower than real time
  return 0;
}

int ReadAloudService::onIds(const int32_t* ids, const int count, void* user) {
  auto* run = static_cast<UtteranceRun*>(user);
  ReadAloudService& self = *run->service;
  if (self.out_.stale(run->generation)) {
    run->aborted = true;
    return 1;
  }
  const uint32_t rate = static_cast<uint32_t>(self.engine_->model.sample_rate);
  if (run->chunks++ > 0 && !self.feedSilence(ENGINE_GAP_MS * rate / 1000, *run)) {
    run->aborted = true;
    return 1;
  }
  run->idCount += count;
  // A short first chunk starts the sound sooner, but only when nothing is buffered to cover it.
  const int first = self.out_.bufferedSamples.load() <= 0 ? FIRST_CHUNK_FRAMES : CHUNK_FRAMES;
  const long result = vtts_synthesize_stream_ex(&self.engine_->model, ids, count, self.lengthScale_, first,
                                                CHUNK_FRAMES, onPcm, run, self.arena_, self.arenaBytes_);
  if (result < 0 && !run->aborted) {
    run->failed = true;
    run->engineError = static_cast<int>(result);
    return 1;
  }
  return run->aborted ? 1 : 0;
}

bool ReadAloudService::speakText(const Slot& slot, UtteranceRun& run) {
  const int chunks = vtts_text_to_ids_ex(slot.text, engine_->workspace, &engine_->options, onIds, &run);
  if (chunks < 0 && !run.aborted && !run.failed) {
    run.failed = true;
    run.engineError = chunks;
  }
  // An engine that keeps failing without a sound would race the highlight through the book in
  // silence: end the session so the reader shows why. One odd sentence is only skipped.
  if (run.failed && run.engineSamples == 0) {
    if (++silentFailures_ >= MAX_SILENT_FAILURES) READ_ALOUD.setError(Error::EngineInitFailed);
  } else if (!run.aborted) {
    silentFailures_ = 0;
  }
  return !run.aborted;
}

void ReadAloudService::speakUtterance(const Slot& slot, audiobook::PcmPipeline& pipeline) {
  UtteranceRun run{};
  run.service = this;
  run.pipeline = &pipeline;
  run.generation = slot.generation;
  run.id = slot.id;
  run.startUs = nowUs();
  if (out_.stale(run.generation)) {
    out_.pending--;
    return;
  }
  if (!out_.send(MessageType::Marker, run.generation, run.id, nullptr, 0, &run)) {
    out_.pending--;
    return;
  }

  bool completed = false;
  if (slot.textLength == 0) {
    // A page with nothing to read: silence, so the reader's position keeps moving.
    memset(run.out, 0, sizeof(run.out));
    // At least a few samples, so the utterance still reaches the output and retires.
    constexpr uint16_t MIN_SILENCE_MS = 20;
    uint32_t remaining =
        static_cast<uint32_t>(std::max(slot.silenceMs, MIN_SILENCE_MS)) * (16000 / 1000);
    completed = true;
    while (remaining > 0 && completed) {
      const size_t n = std::min<size_t>(remaining, SAMPLES_PER_MESSAGE);
      completed = out_.send(MessageType::Pcm, run.generation, run.id, run.out, n, &run);
      remaining -= static_cast<uint32_t>(n);
    }
  } else if (speakText(slot, run)) {
    // vtts joins its text chunks with a gap; the same gap ends the utterance.
    const uint32_t rate = static_cast<uint32_t>(engine_->model.sample_rate);
    completed = feedSilence(ENGINE_GAP_MS * rate / 1000, run);
    if (completed) {
      pipeline.finish();
      completed = drainPipeline(run);
    }
  }
  if (completed && out_.send(MessageType::End, run.generation, run.id, nullptr, 0, &run)) {
    out_.sentEnds++;
  } else {
    completed = false;
    pipeline.reset();  // audio of a stale or stopped utterance must not leak into the next
    out_.pending--;
  }
  logUtterance(run, completed, slot);
}

void ReadAloudService::logUtterance(const UtteranceRun& run, const bool completed, const Slot& slot) {
  const int64_t endUs = nowUs();
  const uint32_t rate = static_cast<uint32_t>(engine_->model.sample_rate);
  const uint32_t engineMs = static_cast<uint32_t>(static_cast<uint64_t>(run.engineSamples) * 1000 / rate);
  const uint32_t outMs = run.outSamples / (16000 / 1000);
  // Time spent waiting for room in the message buffer is not synthesis time.
  const int64_t synthUs = std::max<int64_t>(endUs - run.startUs - run.blockedUs, 0);
  const uint32_t synthMs = static_cast<uint32_t>(synthUs / 1000);
  const float rtf = engineMs > 0 ? static_cast<float>(synthMs) / static_cast<float>(engineMs) : 0.0f;
  const uint32_t firstMs = run.firstOutUs ? static_cast<uint32_t>((run.firstOutUs - run.startUs) / 1000) : 0;
  const int32_t low = out_.lowWaterSamples.exchange(INT32_MAX);
  const int lowMs = low == INT32_MAX ? -1 : low / static_cast<int32_t>(16000 / 1000);
  const uint32_t underruns = out_.underruns.load();
  const uint32_t newUnderruns = underruns - loggedUnderruns_;
  loggedUnderruns_ = underruns;
  vtts_par_stats_t par{};
  vtts_par_get_stats(&par, 1);
  totalUtterances_++;
  totalEngineMs_ += engineMs;
  totalSynthMs_ += synthMs;
  LOG_INF("TTS",
          "u%u %s cp=%u ids=%d eng=%ums out=%ums syn=%ums rtf=%.2f req=%.2f first=%ums low=%dms und=%u wait=%ums",
          static_cast<unsigned>(run.id),
          run.failed  ? "err"
          : completed ? "ok"
                      : "abort",
          codepoints(slot.text), run.idCount, static_cast<unsigned>(engineMs), static_cast<unsigned>(outMs),
          static_cast<unsigned>(synthMs), rtf, rtf * pipelineSpeed_, static_cast<unsigned>(firstMs), lowMs,
          static_cast<unsigned>(newUnderruns), static_cast<unsigned>(par.wait_us / 1000));
  if (run.failed) LOG_ERR("TTS", "u%u engine error %d", static_cast<unsigned>(run.id), run.engineError);
}

void ReadAloudService::runSelfTest() {
  constexpr const char* TEXT =
      "The quick brown fox jumps over the lazy dog. Reading aloud turns every sentence into speech.";
  struct Run {
    ReadAloudService* service;
    uint32_t hash;
    uint32_t samples;
    bool failed;
    int16_t pcm[1024];
  };
  static_assert(sizeof(Run) < 4096, "self-test state is on the task stack");
  Run run{this, FNV1A_SEED, 0, false, {}};
  uint32_t hashes[2] = {}, counts[2] = {}, millisUsed[2] = {};
  for (int pass = 0; pass < 2; pass++) {
    vtts_par_enable(pass == 1 && parOk_ ? 1 : 0);
    run.hash = FNV1A_SEED;
    run.samples = 0;
    run.failed = false;
    const int64_t startUs = nowUs();
    vtts_text_to_ids_ex(
        TEXT, engine_->workspace, &engine_->options,
        [](const int32_t* ids, const int count, void* user) -> int {
          auto* r = static_cast<Run*>(user);
          ReadAloudService& self = *r->service;
          const long result = vtts_synthesize_stream_ex(
              &self.engine_->model, ids, count, self.lengthScale_, FIRST_CHUNK_FRAMES, CHUNK_FRAMES,
              [](const float* pcm, const long n, void* u) -> int {
                auto* rr = static_cast<Run*>(u);
                for (long done = 0; done < n;) {
                  const size_t k =
                      std::min<size_t>(static_cast<size_t>(n - done), sizeof(rr->pcm) / sizeof(rr->pcm[0]));
                  toPcm16(pcm + done, rr->pcm, k, rr->service->gain_);
                  rr->hash = fnv1a(rr->hash, rr->pcm, k);
                  rr->samples += static_cast<uint32_t>(k);
                  done += static_cast<long>(k);
                }
                vTaskDelay(1);
                return rr->service->quit_.load() ? 1 : 0;
              },
              r, self.arena_, self.arenaBytes_);
          if (result < 0) r->failed = true;
          return result < 0 ? 1 : 0;
        },
        &run);
    hashes[pass] = run.hash;
    counts[pass] = run.samples;
    millisUsed[pass] = static_cast<uint32_t>((nowUs() - startUs) / 1000);
    if (run.failed) LOG_ERR("TTS", "Selftest: synthesis failed on pass %d", pass + 1);
  }
  vtts_par_enable(config_.cores == 2 && parOk_ ? 1 : 0);
  const float seconds = static_cast<float>(counts[1]) / static_cast<float>(engine_->model.sample_rate);
  LOG_INF("TTS", "Selftest: 1 core hash %08x %u samples %u ms; 2 cores hash %08x %u samples %u ms (rtf %.2f); %s%s",
          static_cast<unsigned>(hashes[0]), static_cast<unsigned>(counts[0]), static_cast<unsigned>(millisUsed[0]),
          static_cast<unsigned>(hashes[1]), static_cast<unsigned>(counts[1]), static_cast<unsigned>(millisUsed[1]),
          seconds > 0 ? millisUsed[1] / 1000.0f / seconds : 0.0f,
          hashes[0] == hashes[1] && counts[0] == counts[1] ? "MATCH" : "MISMATCH",
          parOk_ ? "" : " (second core unavailable)");
}

void ReadAloudService::selfTestRequest() {
  if (READ_ALOUD.state() != State::Active || READ_ALOUD.narrating()) {
    LOG_INF("TTS", "Selftest: start read-aloud first");
    return;
  }
  selfTest_ = true;
  const SemaphoreHandle_t mutex = static_cast<SemaphoreHandle_t>(slotMutex_);
  xSemaphoreTake(mutex, portMAX_DELAY);
  if (synthAlive_.load() && synthTask_) xTaskNotifyGive(synthTask_);
  xSemaphoreGive(mutex);
}

void ReadAloudService::synthLoop() {
  {
    // Scoped so the destructor runs before vTaskDeleteWithCaps, which never returns.
    audiobook::PcmPipeline pipeline;
    if (!pipeline.configure(static_cast<uint32_t>(engine_->model.sample_rate), pipelineSpeed_)) {
      LOG_ERR("TTS", "OOM: speed pipeline");
      READ_ALOUD.setError(Error::NotEnoughMemory);  // tick() stops the session
    } else {
      while (!quit_.load()) {
        if (selfTest_.exchange(false)) {
          runSelfTest();
          continue;
        }
        Slot* slot = nullptr;
        if (!takeSlot(slot)) {
          ulTaskNotifyTake(pdTRUE, WAIT_TICKS);
          continue;
        }
        speakUtterance(*slot, pipeline);
        releaseSlot();
      }
    }
    synthStackFree_ = uxTaskGetStackHighWaterMark(nullptr);
  }
  out_.producerBlocked = false;
  {
    // Under the slot mutex, so a notify from the main loop never reaches a deleted task.
    const SemaphoreHandle_t mutex = static_cast<SemaphoreHandle_t>(slotMutex_);
    xSemaphoreTake(mutex, portMAX_DELAY);
    synthAlive_ = false;
    xSemaphoreGive(mutex);
  }
  // A short-lived ESP-IDF helper task deletes this one and frees its stack.
  vTaskDeleteWithCaps(nullptr);
}

}  // namespace readaloud

#endif
