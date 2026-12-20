// Read-along sessions: a book's recorded narration (EPUB 3 Media Overlays) plays through the
// read-aloud output, one clip per utterance.
//
// The reader task walks the clips (ClipWalker) and copies their packets from the EPUB into a PSRAM
// ring, as the audiobook reader task does. The decoder task decodes them, applies the speed, and
// sends Marker, Pcm and End messages to the output task, as the synthesis task does. A clip's End
// waits for the next clip's start: only then is it known whether the pipeline must be drained
// first (a seek) or the audio runs on (the next clip follows).

#include "ReadAlongService.h"

#if CROSSPOINT_TTS

#include <AudioDecoder.h>
#include <ClipWalker.h>
#include <EntrySource.h>
#include <HalAudio.h>
#include <HalMemory.h>
#include <HalPowerManager.h>
#include <Logging.h>
#include <Memory.h>
#include <Mp3Reader.h>
#include <Mp4Reader.h>
#include <PcmPipeline.h>
#include <ReadAloudSpeed.h>
#include <esp_heap_caps.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <algorithm>
#include <cstring>

#include "audio/AudioOutput.h"
#include "audio/AudioOwner.h"

#include <BookModel.h>
#include "audio/HalFileSource.h"
#include "audio/ReadAloudSessionConfig.h"

namespace readaloud {
namespace {

constexpr size_t RING_BYTES = 256 * 1024;  // about 30 s of 64 kb/s audio, as the audiobook's ring
constexpr size_t READ_CACHE_BYTES = 16 * 1024;
// One entry a second: 64K entries cover 18 h of one MP3 file in 256 KB.
constexpr size_t MAX_MP3_INDEX_ENTRIES = 64 * 1024;
// A seek further than this past what the index has read uses the file's table (a few seconds off)
// rather than read the headers up to it: about 35 min of 64 kb/s audio, seconds of SD reads.
constexpr uint64_t MAX_MP3_SCAN_BYTES = 16 * 1024 * 1024;
// Inside a long index scan: the core-0 idle task, and so its watchdog, gets a turn this often.
constexpr TickType_t SCAN_YIELD_TICKS = pdMS_TO_TICKS(100);
constexpr uint16_t EMPTY_CLIP_SILENCE_MS = 20;  // so a clip with no audio still reaches the output
// Narration can be mastered quieter than the voice after its makeup gain: one measured book is about -21 LUFS with
// peaks at full scale. 3 dB more clips only its rare loudest samples.
constexpr float NARRATION_GAIN_DB = 3.0f;
// Decoded and dropped before a clip after a seek: an MP3 frame can use up to 511 bytes of the
// frames before it, which is 5 to 15 frames of a low-bitrate audiobook.
constexpr uint32_t PREROLL_MS = 500;

constexpr uint32_t READER_STACK = 6144;  // SD reads: internal RAM, as the audiobook reader task
// faad2 needs up to 57.8 KB of stack (AudiobookService.cpp). In PSRAM: no flash or NVS writes.
constexpr uint32_t DECODER_STACK = 64 * 1024;
constexpr UBaseType_t READER_PRIORITY = 4;
constexpr UBaseType_t DECODER_PRIORITY = 5;
constexpr TickType_t YIELD_EVERY_TICKS = pdMS_TO_TICKS(500);

enum class RingMessage : uint8_t { ClipStart, Packet, Preroll, RunEnd, Failed };

// ClipStart with a seek is followed by the track's AacConfig; Packet and Preroll by the packet.
struct RingHeader {
  RingMessage type;
  audiobook::Codec codec;
  uint8_t seek;
  uint8_t error;  // Failed: an Error
  uint16_t track;
  uint16_t reserved;
  uint32_t generation;
  uint32_t id;
};

constexpr size_t RING_PACKET_BYTES = sizeof(RingHeader) + audiobook::MAX_PACKET_BYTES;

const char* shortName(const audiocore::MemoryShort which) {
  switch (which) {
    case audiocore::MemoryShort::InternalFree:
      return "internal free";
    case audiocore::MemoryShort::InternalLargest:
      return "internal largest";
    case audiocore::MemoryShort::DmaFree:
      return "DMA free";
    case audiocore::MemoryShort::DmaLargest:
      return "DMA largest";
    case audiocore::MemoryShort::None:
      break;
  }
  return "none";
}

template <typename T>
T* allocatePsramArray(const size_t count) {
  return static_cast<T*>(heap_caps_malloc(count * sizeof(T), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
}

// The narration's tracks: stored entries read in place from the EPUB file.
class EpubTracks final : public mediaoverlay::TrackSource {
 public:
  EpubTracks(const std::vector<NarrationTrack>& tracks, bool (*cancelled)(void*), void* user)
      : tracks_(tracks), cancelled_(cancelled), user_(user) {}
  ~EpubTracks() override { closeTrack(); }

  bool init(const std::string& bookPath) {
    return file_.open(bookPath.c_str()) && cache_.init(&entry_, READ_CACHE_BYTES);
  }

  audiobook::TrackReader* open(const uint16_t track) override {
    closeTrack();
    if (track >= tracks_.size()) return nullptr;
    const NarrationTrack& t = tracks_[track];
    entry_.attach(&file_, t.offset, t.size);
    cache_.invalidate();
    if (t.mp4) {
      auto mp4 = makeUniqueNoThrow<audiobook::Mp4Reader>();
      if (!mp4 || !mp4->open(entry_, cache_, false)) return nullptr;
      aac_ = mp4->aacConfig();
      reader_ = std::move(mp4);
    } else {
      auto mp3 = makeUniqueNoThrow<audiobook::Mp3Reader>();
      if (!mp3 || !mp3->open(cache_)) return nullptr;
      // Without the index a seek in a long VBR file lands seconds away from the clip's words.
      const size_t entries = std::min(mp3->frameIndexCapacity(), MAX_MP3_INDEX_ENTRIES);
      index_ = allocatePsramArray<uint32_t>(entries);
      if (index_) {
        mp3->useFrameIndex(index_, entries, cancelled_, user_, MAX_MP3_SCAN_BYTES);
      } else {
        LOG_ERR("TTS", "Narration: no memory for the MP3 seek index; seeks are approximate");
      }
      reader_ = std::move(mp3);
    }
    return reader_.get();
  }

  const audiobook::AacConfig& aac() const { return aac_; }

 private:
  void closeTrack() {
    reader_.reset();
    if (index_) heap_caps_free(index_);
    index_ = nullptr;
  }

  const std::vector<NarrationTrack>& tracks_;
  bool (*cancelled_)(void*);
  void* user_;
  audiobook::HalFileSource file_;
  mediaoverlay::EntrySource entry_;
  audiobook::CachedReader cache_;
  std::unique_ptr<audiobook::TrackReader> reader_;
  uint32_t* index_ = nullptr;
  audiobook::AacConfig aac_;
};

// Puts the walker's events in the ring. A send gives up when the run is replaced or stopped.
class RingSink final : public mediaoverlay::ClipSink {
 public:
  RingSink(MessageBufferHandle_t ring, uint8_t* packet, const EpubTracks& tracks, const std::atomic<bool>& quit,
           const std::atomic<uint32_t>& generation)
      : ring_(ring), packet_(packet), tracks_(tracks), quit_(quit), current_(generation) {}

  uint32_t generation = 0;
  TickType_t waitTicks = 0;  // spent waiting for room in the ring: paused, or the decoder is behind

  bool clipStart(const mediaoverlay::ClipStartEvent& event, const audiobook::TrackReader& reader) override {
    alignas(4) uint8_t message[sizeof(RingHeader) + sizeof(audiobook::AacConfig)];
    const RingHeader header{RingMessage::ClipStart,
                            reader.codec(),
                            static_cast<uint8_t>(event.seek),
                            0,
                            event.track,
                            0,
                            generation,
                            event.id};
    memcpy(message, &header, sizeof(header));
    size_t length = sizeof(header);
    if (event.seek) {
      memcpy(message + length, &tracks_.aac(), sizeof(audiobook::AacConfig));
      length += sizeof(audiobook::AacConfig);
    }
    return send(message, length);
  }

  bool packet(const uint32_t id, const uint8_t* data, const size_t length, uint64_t) override {
    return sendPacket(RingMessage::Packet, id, data, length);
  }

  bool preroll(const uint8_t* data, const size_t length, uint64_t) override {
    return sendPacket(RingMessage::Preroll, 0, data, length);
  }

  bool clipEnd(uint32_t) override { return true; }  // the next clip's start, or the run's end, closes it

  bool runEnd() override { return control(RingMessage::RunEnd, Error::None); }

  bool failed(const Error error) { return control(RingMessage::Failed, error); }

 private:
  bool sendPacket(const RingMessage type, const uint32_t id, const uint8_t* data, const size_t length) {
    // The walker reads each packet into packet_ + sizeof(RingHeader): only the header is written.
    if (data != packet_ + sizeof(RingHeader)) return false;
    const RingHeader header{type, audiobook::Codec::Mp3, 0, 0, 0, 0, generation, id};
    memcpy(packet_, &header, sizeof(header));
    return send(packet_, sizeof(header) + length);
  }

  bool control(const RingMessage type, const Error error) {
    const RingHeader header{type, audiobook::Codec::Mp3, 0, static_cast<uint8_t>(error), 0, 0, generation, 0};
    return send(reinterpret_cast<const uint8_t*>(&header), sizeof(header));
  }

  bool send(const uint8_t* data, const size_t length) {
    const TickType_t start = xTaskGetTickCount();
    bool sent = false;
    while (!sent && !quit_.load() && current_.load() == generation) {
      sent = xMessageBufferSend(ring_, data, length, WAIT_TICKS) == length;
    }
    waitTicks += xTaskGetTickCount() - start;
    return sent;
  }

  MessageBufferHandle_t ring_;
  uint8_t* packet_;
  const EpubTracks& tracks_;
  const std::atomic<bool>& quit_;
  const std::atomic<uint32_t>& current_;
};

mediaoverlay::SpineClips clipsOf(const NarrationSpine& spine) { return {spine.spine, spine.clips, spine.count}; }

}  // namespace

NarrationSpinePtr NarrationSpine::copyOf(const uint16_t spine, const mediaoverlay::Clip* clips, const uint32_t count) {
  auto result = std::make_shared<NarrationSpine>();
  result->clips = allocatePsramArray<mediaoverlay::Clip>(count);
  if (!result->clips) return nullptr;
  std::copy_n(clips, count, result->clips);
  result->spine = spine;
  result->count = count;
  return result;
}

NarrationSpine::~NarrationSpine() {
  if (clips) heap_caps_free(clips);
}

struct ReadAlongService::NarrationShared {
  NarrationConfig config;
  std::atomic<uint32_t> signal{0};  // bumped by narrate() and queueNextSpine()

  // Under runMutex_.
  NarrationSpinePtr request;  // a new run; null stops the walk
  uint32_t requestClip = 0;
  uint32_t requestGeneration = 0;
  bool requestNew = false;
  NarrationSpinePtr next;  // null: the spine `nextAfter` is the last one
  int32_t nextAfter = -1;
  uint32_t nextGeneration = 0;
  bool nextReady = false;

  // Reader task -> decoder task.
  uint8_t* ringStorage = nullptr;
  StaticMessageBuffer_t ringControl{};
  MessageBufferHandle_t ring = nullptr;
  uint8_t* readerPacket = nullptr;   // PSRAM, the reader task's (as the audiobook's)
  uint8_t* decoderPacket = nullptr;  // PSRAM, the decoder task's
  int16_t* pcm = nullptr;
  int16_t* mono = nullptr;

  std::atomic<uint32_t> readerStackFree{0};
  std::atomic<uint32_t> seeks{0};
};

// ---------------------------------------------------------------------------
// Main loop

ReadAlongService& ReadAlongService::instance() {
  static ReadAlongService service;
  return service;
}

ReadAlongService::ReadAlongService()
    : out_(READ_ALOUD.out_),
      quit_(READ_ALOUD.quit_),
      revision_(READ_ALOUD.revision_),
      outputUp_(READ_ALOUD.outputUp_) {}

bool ReadAlongService::allocateNarration() {
  const auto internal = HalMemory::getInternalHeap();
  const auto psram = HalMemory::getPsramHeap();
  const size_t psramNeeded = RING_BYTES + MESSAGE_BYTES + MarkedPcmOutput::receiveBytes() + RING_PACKET_BYTES +
                             DECODER_STACK + (audiobook::MAX_DECODED_SAMPLES + SAMPLES_PER_MESSAGE) * sizeof(int16_t);
  const auto dma = HalMemory::getDmaHeap();
  LOG_INF(
      "TTS",
      "Narration memory before: PSRAM free %u largest %u need %u; internal free %u largest %u; DMA free %u largest %u",
      static_cast<unsigned>(psram.freeBytes), static_cast<unsigned>(psram.largestBlockBytes),
      static_cast<unsigned>(psramNeeded), static_cast<unsigned>(internal.freeBytes),
      static_cast<unsigned>(internal.largestBlockBytes), static_cast<unsigned>(dma.freeBytes),
      static_cast<unsigned>(dma.largestBlockBytes));
  const audiocore::HeapFigures have{internal.freeBytes, internal.largestBlockBytes, dma.freeBytes,
                                    dma.largestBlockBytes};
  const audiocore::Shortfall shortOf = audiocore::shortfall(have, NARRATION_FLOORS);
  if (shortOf.which != audiocore::MemoryShort::None) {
    // A session that started here would play under the reader's gates: the highlight and the page turns would only
    // catch up every few seconds.
    narrationShortfall_ = shortOf;
    LOG_ERR("TTS", "Not enough memory for the narration: %s %u KB, needs %u KB", shortName(shortOf.which),
            static_cast<unsigned>(shortOf.haveKb), static_cast<unsigned>(shortOf.needKb));
    return false;
  }
  if (psram.freeBytes < psramNeeded + PSRAM_MARGIN) {
    LOG_ERR("TTS", "Not enough PSRAM for the narration");
    return false;
  }

  narr_ = new (std::nothrow) NarrationShared;
  if (!narr_) return false;
  out_.allocate(allocatePsramArray<uint8_t>);
  narr_->ringStorage = allocatePsramArray<uint8_t>(RING_BYTES + 1);
  narr_->decoderPacket = allocatePsramArray<uint8_t>(RING_PACKET_BYTES);
  narr_->pcm = allocatePsramArray<int16_t>(audiobook::MAX_DECODED_SAMPLES);
  narr_->mono = allocatePsramArray<int16_t>(SAMPLES_PER_MESSAGE);
  narr_->readerPacket = allocatePsramArray<uint8_t>(RING_PACKET_BYTES);
  runMutex_ = xSemaphoreCreateMutex();
  if (!out_.allocated() || !narr_->ringStorage || !narr_->decoderPacket || !narr_->pcm || !narr_->mono ||
      !narr_->readerPacket || !runMutex_) {
    LOG_ERR("TTS", "OOM: narration buffers");
    return false;
  }
  const bool opened = out_.open();
  narr_->ring = xMessageBufferCreateStatic(RING_BYTES, narr_->ringStorage, &narr_->ringControl);
  return opened && narr_->ring;
}

void ReadAlongService::freeNarration() {
  if (!narr_) return;
  if (narr_->ring) vMessageBufferDelete(narr_->ring);
  heap_caps_free(narr_->readerPacket);
  heap_caps_free(narr_->mono);
  heap_caps_free(narr_->pcm);
  heap_caps_free(narr_->decoderPacket);
  heap_caps_free(narr_->ringStorage);
  delete narr_;
  narr_ = nullptr;
  narrWantAfter_ = -1;
}

void ReadAlongService::release() {
  freeNarration();
  if (runMutex_) vSemaphoreDelete(static_cast<SemaphoreHandle_t>(runMutex_));
  runMutex_ = nullptr;
  out_.free();
  OUTPUT_LINK.releaseChannel(audiocore::AudioUser::ReadAlong);  // also after a failed start; its tasks have stopped
}

void ReadAlongService::forgetTasks() {
  decoderTask_ = nullptr;
  narrReaderTask_ = nullptr;
}

void ReadAlongService::onOutputUp() {
  if (narrReaderAlive_.load() && narrReaderTask_) xTaskNotifyGive(narrReaderTask_);  // it may read now
}

Error ReadAlongService::startNarration(const NarrationConfig& requested) {
  const Error error = startNarrationSession(requested);
  // A session that did not open gives the speaker back.
  if (error != Error::None) READ_ALOUD.releaseSpeakerIfStopped();
  return error;
}

Error ReadAlongService::startNarrationSession(const NarrationConfig& requested) {
  const Error closed = READ_ALOUD.closeForStart();
  if (closed != Error::None) return closed;
  narrationShortfall_ = {};
  if (requested.tracks.empty() || requested.bookPath.empty()) return Error::NarrationUnreadable;
  // A start that cannot work leaves the audiobook playing.
  const Error refused = READ_ALOUD.checkOutput();
  if (refused != Error::None) return refused;

  // The audiobook stops first: the two never play together.
  AUDIO_OWNER.claim(audiocore::AudioUser::ReadAlong);
  READ_ALOUD.open(*this);
  const Error output = READ_ALOUD.holdOutput();
  if (output != Error::None) {
    READ_ALOUD.releaseEngine();
    return output;
  }
  if (!allocateNarration()) {
    READ_ALOUD.releaseEngine();
    return Error::NarrationNoMemory;
  }
  narr_->config = requested;
  if (narr_->config.speedIndex >= audiobook::PLAYBACK_SPEED_COUNT) {
    narr_->config.speedIndex = audiobook::DEFAULT_SPEED_INDEX;
  }

  batteryAtStart_ = static_cast<uint8_t>(powerManager.getBatteryPercentage());
  clipsLeft_ = false;
  totalClips_ = 0;
  decoderStackFree_ = 0;
  READ_ALOUD.resetSession();
  narrWantAfter_ = -1;
  if (!startNarrationTasks()) {
    // Tasks that started see quit_ and exit.
    if (READ_ALOUD.joinTasks()) READ_ALOUD.releaseEngine();
    return Error::EngineInitFailed;
  }
  READ_ALOUD.enter(State::Active);
  const auto psram = HalMemory::getPsramHeap();
  const auto internal = HalMemory::getInternalHeap();
  LOG_INF("TTS", "Narration start: %u tracks, speed %.2f, battery %u%%; PSRAM free %u; internal free %u largest %u",
          static_cast<unsigned>(narr_->config.tracks.size()), audiobook::playbackSpeed(narr_->config.speedIndex),
          static_cast<unsigned>(batteryAtStart_), static_cast<unsigned>(psram.freeBytes),
          static_cast<unsigned>(internal.freeBytes), static_cast<unsigned>(internal.largestBlockBytes));

  return Error::None;
}

bool ReadAlongService::startNarrationTasks() {
  decoderAlive_ = true;
  narrReaderAlive_ = true;
  if (!out_.startTask()) {
    decoderAlive_ = false;
    narrReaderAlive_ = false;
  } else if (xTaskCreatePinnedToCoreWithCaps(narrationDecoderEntry, "narr_dec", DECODER_STACK, this, DECODER_PRIORITY,
                                             &decoderTask_, AUDIO_CORE, MALLOC_CAP_SPIRAM) != pdPASS) {
    decoderAlive_ = false;
    narrReaderAlive_ = false;
  } else if (xTaskCreatePinnedToCore(narrationReaderEntry, "narr_rd", READER_STACK, this, READER_PRIORITY,
                                     &narrReaderTask_, AUDIO_CORE) != pdPASS) {
    narrReaderAlive_ = false;
  }
  if (!out_.taskAlive() || !decoderAlive_ || !narrReaderAlive_) {
    LOG_ERR("TTS", "Could not start the narration tasks");
    quit_ = true;
    return false;
  }
  return true;
}

uint32_t ReadAlongService::narrate(const NarrationSpinePtr& spine, const uint32_t clip) {
  if (!READ_ALOUD.narrating() || !narr_ || !runMutex_) return out_.generation.load();
  const SemaphoreHandle_t mutex = static_cast<SemaphoreHandle_t>(runMutex_);
  xSemaphoreTake(mutex, portMAX_DELAY);
  // A new generation makes both tasks drop the old run and the output task what it buffered.
  const uint32_t generation = ++out_.generation;
  narr_->request = spine && clip < spine->count ? spine : nullptr;
  narr_->requestClip = clip;
  narr_->requestGeneration = generation;
  narr_->requestNew = true;
  narr_->next.reset();
  narr_->nextReady = false;
  narrWantAfter_ = -1;
  clipsLeft_ = narr_->request != nullptr;
  narr_->signal++;
  if (narrReaderAlive_.load() && narrReaderTask_) xTaskNotifyGive(narrReaderTask_);
  xSemaphoreGive(mutex);
  revision_++;
  return generation;
}

void ReadAlongService::queueNextSpine(const uint32_t generation, const int32_t after, const NarrationSpinePtr& next) {
  if (!READ_ALOUD.narrating() || !narr_ || !runMutex_) return;
  const SemaphoreHandle_t mutex = static_cast<SemaphoreHandle_t>(runMutex_);
  xSemaphoreTake(mutex, portMAX_DELAY);
  if (generation == out_.generation.load() && after == narrWantAfter_.load()) {
    narr_->next = next;
    narr_->nextAfter = after;
    narr_->nextGeneration = generation;
    narr_->nextReady = true;
    narrWantAfter_ = -1;
    narr_->signal++;
    if (narrReaderAlive_.load() && narrReaderTask_) xTaskNotifyGive(narrReaderTask_);
  }
  xSemaphoreGive(mutex);
}

void ReadAlongService::logEnd() {
  LOG_INF("TTS",
          "Narration stop: %lu s, %u clips, %u seeks, underruns %u, stack free min dec %u rd %u out %u B, "
          "battery %u%% (start %u%%)",
          (millis() - READ_ALOUD.sessionStartedMs()) / 1000, static_cast<unsigned>(totalClips_.load()),
          static_cast<unsigned>(narr_ ? narr_->seeks.load() : 0), static_cast<unsigned>(out_.underruns.load()),
          static_cast<unsigned>(decoderStackFree_.load()),
          static_cast<unsigned>(narr_ ? narr_->readerStackFree.load() : 0),
          static_cast<unsigned>(out_.stackFree.load()), static_cast<unsigned>(powerManager.getBatteryPercentage()),
          static_cast<unsigned>(batteryAtStart_));
}

// ---------------------------------------------------------------------------
// Reader task: clips -> ring

void ReadAlongService::narrationReaderEntry(void* self) { static_cast<ReadAlongService*>(self)->narrationReaderLoop(); }

void ReadAlongService::narrationReaderLoop() {
  NarrationShared& shared = *narr_;
  {
    // Scoped so the destructors run before vTaskDelete, which never returns.
    struct Walk {
      ReadAlongService* service;
      uint32_t generation;
      TickType_t lastYield;
    } walk{this, 0, 0};
    // Called through an MP3 index scan, which reads megabytes without blocking: yields now and then,
    // and stops the scan when the run is replaced or the session stops.
    const auto cancelled = [](void* user) {
      auto* w = static_cast<Walk*>(user);
      if (xTaskGetTickCount() - w->lastYield >= SCAN_YIELD_TICKS) {
        vTaskDelay(1);
        w->lastYield = xTaskGetTickCount();
      }
      return w->service->quit_.load() || w->service->out_.generation.load() != w->generation;
    };
    EpubTracks tracks(shared.config.tracks, cancelled, &walk);
    RingSink sink(shared.ring, shared.readerPacket, tracks, quit_, out_.generation);
    mediaoverlay::ClipWalker walker(tracks, sink, shared.readerPacket + sizeof(RingHeader), audiobook::MAX_PACKET_BYTES,
                                    PREROLL_MS);
    NarrationSpinePtr current;
    NarrationSpinePtr next;
    bool walking = false;
    int32_t askedAfter = -1;
    uint32_t seenSignal = 0;
    const bool opened = tracks.init(shared.config.bookPath);
    if (!opened) LOG_ERR("TTS", "Narration: cannot open %s", shared.config.bookPath.c_str());

    while (!quit_.load()) {
      const uint32_t signal = shared.signal.load();
      if (signal != seenSignal) {
        seenSignal = signal;
        const SemaphoreHandle_t mutex = static_cast<SemaphoreHandle_t>(runMutex_);
        xSemaphoreTake(mutex, portMAX_DELAY);
        if (shared.requestNew) {
          shared.requestNew = false;
          current = std::move(shared.request);
          next.reset();
          walk.generation = shared.requestGeneration;
          sink.generation = walk.generation;
          askedAfter = -1;
          walking = current != nullptr;
          if (walking) walker.start(clipsOf(*current), shared.requestClip);
        }
        // Taken only while the walker still needs it, so a spine it walks is never replaced.
        if (shared.nextReady && walking && walker.wantsNext() && shared.nextGeneration == walk.generation &&
            shared.nextAfter == walker.spine()) {
          next = std::move(shared.next);
          shared.nextReady = false;
          if (next) {
            const mediaoverlay::SpineClips clips = clipsOf(*next);
            walker.setNext(&clips);
          } else {
            walker.setNext(nullptr);
          }
        }
        xSemaphoreGive(mutex);
      }
      // Nothing is read before the output is up: the speaker's step comes first.
      if (!walking || !outputUp_.load()) {
        ulTaskNotifyTake(pdTRUE, WAIT_TICKS);
        continue;
      }
      if (!opened) {
        sink.failed(Error::NarrationUnreadable);
        walking = false;
        continue;
      }
      // Ask for the next spine as soon as one is known, so the main loop builds it early.
      if (walker.wantsNext() && askedAfter != walker.spine()) {
        askedAfter = walker.spine();
        narrWantAfter_ = askedAfter;
        revision_++;
      }

      const TickType_t stepStart = xTaskGetTickCount();
      walk.lastYield = stepStart;
      sink.waitTicks = 0;
      const mediaoverlay::ClipWalker::Step step = walker.step();
      // Waiting on a full ring is not work: a paused session waits there.
      const TickType_t workTicks = xTaskGetTickCount() - stepStart - sink.waitTicks;
      if (workTicks >= pdMS_TO_TICKS(1000)) {
        LOG_INF("TTS", "Narration: one step read for %lu ms (a seek in a long MP3 file)",
                static_cast<unsigned long>(workTicks * portTICK_PERIOD_MS));
      }
      if (next && walker.spine() == next->spine) {
        current = std::move(next);  // the walker moved on; it keeps no pointer into the old spine
      }
      switch (step) {
        case mediaoverlay::ClipWalker::Step::Busy:
          break;
        case mediaoverlay::ClipWalker::Step::NeedNext:
          ulTaskNotifyTake(pdTRUE, WAIT_TICKS);
          break;
        case mediaoverlay::ClipWalker::Step::Done:
        case mediaoverlay::ClipWalker::Step::Stopped:
          walking = false;
          current.reset();
          next.reset();
          break;
        case mediaoverlay::ClipWalker::Step::Failed:
          LOG_ERR("TTS", "Narration: a track could not be read (spine %u)", static_cast<unsigned>(walker.spine()));
          sink.failed(Error::NarrationUnreadable);
          walking = false;
          current.reset();
          next.reset();
          break;
      }
    }
    shared.readerStackFree = uxTaskGetStackHighWaterMark(nullptr);
  }
  {
    // Under the run mutex, so a notify from the main loop never reaches a deleted task.
    const SemaphoreHandle_t mutex = static_cast<SemaphoreHandle_t>(runMutex_);
    xSemaphoreTake(mutex, portMAX_DELAY);
    narrReaderAlive_ = false;
    xSemaphoreGive(mutex);
  }
  vTaskDelete(nullptr);
}

// ---------------------------------------------------------------------------
// Decoder task: ring -> PCM -> output messages

void ReadAlongService::narrationDecoderEntry(void* self) {
  static_cast<ReadAlongService*>(self)->narrationDecoderLoop();
}

void ReadAlongService::narrationDecoderLoop() {
  NarrationShared& shared = *narr_;
  {
    // Scoped so the destructors run before vTaskDeleteWithCaps, which never returns.
    audiobook::AudioDecoder decoder;
    audiobook::PcmPipeline pipeline;
    const float speed = audiobook::playbackSpeed(shared.config.speedIndex);
    const float gain = gainFromDb(NARRATION_GAIN_DB);
    bool ready = false;
    audiobook::Codec activeCodec = audiobook::Codec::Mp3;
    uint16_t activeTrack = UINT16_MAX;
    // The clip whose Marker went out and whose End has not.
    bool open = false;
    uint32_t openGeneration = 0;
    uint32_t openId = 0;
    bool openHasAudio = false;
    TickType_t lastYield = xTaskGetTickCount();

    const auto drain = [&](const uint32_t generation, const uint32_t id) {
      for (;;) {
        const size_t n = pipeline.read(shared.mono, SAMPLES_PER_MESSAGE);
        if (n == 0) return true;
        scalePcm16(shared.mono, n, gain);
        if (!out_.send(MessageType::Pcm, generation, id, shared.mono, n, nullptr)) return false;
      }
    };
    // Each clip's Marker counts one in the output's pending; it is retired by the output task at its End, or
    // here when its End is never sent.
    const auto retire = [&] {
      out_.pending--;
      open = false;
      pipeline.reset();  // audio of a dropped run must not leak into the next
    };
    const auto close = [&](const bool finish) {
      bool sent = true;
      if (finish) {
        pipeline.finish();
        sent = drain(openGeneration, openId);
      }
      if (sent && !openHasAudio) {
        // A clip with no audio still needs a few samples to reach the output and retire.
        memset(shared.mono, 0, SAMPLES_PER_MESSAGE * sizeof(int16_t));
        constexpr size_t SILENCE = EMPTY_CLIP_SILENCE_MS * (16000 / 1000);
        static_assert(SILENCE <= SAMPLES_PER_MESSAGE, "one message");
        sent = out_.send(MessageType::Pcm, openGeneration, openId, shared.mono, SILENCE, nullptr);
      }
      if (sent && out_.send(MessageType::End, openGeneration, openId, nullptr, 0, nullptr)) {
        out_.sentEnds++;
        totalClips_++;
        open = false;
      } else {
        retire();
      }
    };
    const auto runOver = [&](const uint32_t generation) {
      const SemaphoreHandle_t mutex = static_cast<SemaphoreHandle_t>(runMutex_);
      xSemaphoreTake(mutex, portMAX_DELAY);
      if (generation == out_.generation.load()) clipsLeft_ = false;
      xSemaphoreGive(mutex);
      revision_++;
    };

    while (!quit_.load()) {
      if (xTaskGetTickCount() - lastYield >= YIELD_EVERY_TICKS) {
        vTaskDelay(1);  // keeps core 0's idle task running when decoding is slower than real time
        lastYield = xTaskGetTickCount();
      }
      if (open && openGeneration != out_.generation.load()) retire();
      const size_t n = xMessageBufferReceive(shared.ring, shared.decoderPacket, RING_PACKET_BYTES, WAIT_TICKS);
      if (n < sizeof(RingHeader)) continue;
      RingHeader header;
      memcpy(&header, shared.decoderPacket, sizeof(header));
      const uint8_t* payload = shared.decoderPacket + sizeof(header);
      const size_t payloadLength = n - sizeof(header);
      if (header.generation != out_.generation.load()) continue;  // from a replaced run
      if (open && openGeneration != header.generation) retire();

      switch (header.type) {
        case RingMessage::ClipStart: {
          const bool seek = header.seek != 0;
          if (open) close(seek);
          if (seek) {
            shared.seeks++;
            audiobook::AacConfig aac;
            if (payloadLength >= sizeof(aac)) memcpy(&aac, payload, sizeof(aac));
            const bool flushed = ready && header.track == activeTrack && header.codec == activeCodec;
            if (flushed) {
              ready = decoder.flush();
            } else {
              ready = decoder.begin(header.codec, aac);
              activeTrack = header.track;
              activeCodec = header.codec;
            }
            pipeline.reset();
            if (!ready) {
              // Short of memory, the book keeps its narration: only a format the decoder rejects is unsupported.
              const bool noMemory = decoder.failure() == audiobook::AudioDecoder::Failure::NoMemory;
              const auto internal = HalMemory::getInternalHeap();
              const auto psram = HalMemory::getPsramHeap();
              LOG_ERR("TTS",
                      "Narration: decoder start failed (%s), track %u; internal free %u largest %u; PSRAM free %u "
                      "largest %u",
                      noMemory ? "memory" : "format", header.track, static_cast<unsigned>(internal.freeBytes),
                      static_cast<unsigned>(internal.largestBlockBytes), static_cast<unsigned>(psram.freeBytes),
                      static_cast<unsigned>(psram.largestBlockBytes));
              READ_ALOUD.setError(noMemory ? Error::NarrationNoMemory
                                           : Error::NarrationAudioUnsupported);  // tick() stops it
              runOver(header.generation);
              break;
            }
            if (!flushed) {
              const auto internal = HalMemory::getInternalHeap();
              LOG_INF("TTS", "Narration decoder: %s, track %u; internal free %u largest %u low %u",
                      header.codec == audiobook::Codec::Aac ? "AAC" : "MP3", header.track,
                      static_cast<unsigned>(internal.freeBytes), static_cast<unsigned>(internal.largestBlockBytes),
                      static_cast<unsigned>(internal.minFreeBytes));
            }
          }
          out_.pending++;
          if (!out_.send(MessageType::Marker, header.generation, header.id, nullptr, 0, nullptr)) {
            out_.pending--;
            break;
          }
          open = true;
          openGeneration = header.generation;
          openId = header.id;
          openHasAudio = false;
          break;
        }

        case RingMessage::Packet: {
          if (!open || !ready) break;
          audiobook::PcmFormat format;
          const int frames = decoder.decode(payload, payloadLength, shared.pcm, audiobook::MAX_DECODED_SAMPLES, format);
          if (frames <= 0) break;  // damaged or warm-up frame
          if (pipeline.sourceRate() != format.sampleRate) {
            if (!pipeline.configure(format.sampleRate, speed)) {
              LOG_ERR("TTS", "OOM: narration speed pipeline at %u Hz", static_cast<unsigned>(format.sampleRate));
              READ_ALOUD.setError(Error::NarrationNoMemory);
              runOver(header.generation);
              break;
            }
            // Its buffers are each under the 4 KB malloc limit, so they come from internal RAM.
            const auto internal = HalMemory::getInternalHeap();
            LOG_INF("TTS", "Narration speed pipeline: %u Hz %u ch; internal free %u largest %u low %u",
                    static_cast<unsigned>(format.sampleRate), static_cast<unsigned>(format.channels),
                    static_cast<unsigned>(internal.freeBytes), static_cast<unsigned>(internal.largestBlockBytes),
                    static_cast<unsigned>(internal.minFreeBytes));
          }
          pipeline.write(shared.pcm, static_cast<size_t>(frames), format.channels);
          openHasAudio = true;
          drain(header.generation, openId);  // a stale run is retired at the top of the loop
          break;
        }

        case RingMessage::Preroll: {
          // Fills the decoder's history; the audio is not heard.
          if (!ready) break;
          audiobook::PcmFormat format;
          decoder.decode(payload, payloadLength, shared.pcm, audiobook::MAX_DECODED_SAMPLES, format);
          break;
        }

        case RingMessage::RunEnd:
          if (open) close(true);
          runOver(header.generation);
          break;

        case RingMessage::Failed:
          if (open) close(true);
          READ_ALOUD.setError(static_cast<Error>(header.error));  // tick() stops the session
          runOver(header.generation);
          break;
      }
    }
    if (open) out_.pending--;
    decoder.end();
    decoderStackFree_ = uxTaskGetStackHighWaterMark(nullptr);
  }
  out_.producerBlocked = false;
  {
    const SemaphoreHandle_t mutex = static_cast<SemaphoreHandle_t>(runMutex_);
    xSemaphoreTake(mutex, portMAX_DELAY);
    decoderAlive_ = false;
    xSemaphoreGive(mutex);
  }
  // A short-lived ESP-IDF helper task deletes this one and frees its stack.
  vTaskDeleteWithCaps(nullptr);
}

}  // namespace readaloud

#endif
