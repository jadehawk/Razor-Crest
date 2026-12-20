#include "MarkedPcmOutput.h"

#if CROSSPOINT_TTS

#include <Arduino.h>
#include <HalAudio.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>

#include <cstring>

#include "CrossPointSettings.h"
#include "audio/AudioOutput.h"
#include "audio/ReadAloudSessionConfig.h"

namespace readaloud {
namespace {

// The audio buffer measured in the DMA ring: a gap longer than this is heard.
constexpr int64_t UNDERRUN_GAP_US = 100 * 1000;
constexpr int64_t UNDERRUN_GAP_MAX_US = 2000 * 1000;
constexpr uint32_t PAUSE_WAIT_MS = 500;

int64_t nowUs() { return esp_timer_get_time(); }

}  // namespace

size_t MarkedPcmOutput::receiveBytes() { return sizeof(MessageHeader) + SAMPLES_PER_MESSAGE * sizeof(int16_t); }

void MarkedPcmOutput::allocate(const Allocator allocator) {
  storage_ = allocator(MESSAGE_BYTES + 1);  // the buffer API needs one spare byte
  receive_ = allocator(receiveBytes());
}

bool MarkedPcmOutput::open() {
  messages_ = xMessageBufferCreateStatic(MESSAGE_BYTES, storage_, &control_);
  return messages_ != nullptr;
}

void MarkedPcmOutput::free() {
  if (messages_) vMessageBufferDelete(messages_);
  messages_ = nullptr;
  if (receive_) heap_caps_free(receive_);
  if (storage_) heap_caps_free(storage_);
  receive_ = nullptr;
  storage_ = nullptr;
}

void MarkedPcmOutput::reset() {
  streamOn = false;
  busy_ = false;
  producerBlocked = false;
  generation = 0;
  pending = 0;
  playing = UINT64_MAX;
  finishedId = 0;
  bufferedSamples = 0;
  lowWaterSamples = INT32_MAX;
  underruns = 0;
  sentEnds = 0;
  stackFree = 0;
  endsAtStreamOff = 0;
}

bool MarkedPcmOutput::startTask() {
  alive_ = true;
  if (xTaskCreatePinnedToCoreWithCaps(entry, "tts_out", OUT_STACK, this, OUT_PRIORITY, &task_, AUDIO_CORE,
                                      MALLOC_CAP_SPIRAM) != pdPASS) {
    alive_ = false;
  }
  return alive_.load();
}

void MarkedPcmOutput::stopStream(const audiocore::AudioUser user) {
  if (!streamOn.load()) return;
  // The output task finishes its current write first; the stream must not stop under it.
  streamOn = false;
  const unsigned long start = millis();
  while (busy_.load() && millis() - start < PAUSE_WAIT_MS) vTaskDelay(pdMS_TO_TICKS(5));
  OUTPUT_LINK.stopStream(user);
  endsAtStreamOff = sentEnds.load();
  revision_++;
}

bool MarkedPcmOutput::send(const MessageType type, const uint32_t gen, const uint32_t id, const int16_t* samples,
                           const size_t count, SendStats* stats) {
  alignas(4) uint8_t buffer[sizeof(MessageHeader) + SAMPLES_PER_MESSAGE * sizeof(int16_t)];
  const MessageHeader header{type, 0, static_cast<uint16_t>(count), gen, id};
  memcpy(buffer, &header, sizeof(header));
  if (count) memcpy(buffer + sizeof(header), samples, count * sizeof(int16_t));
  const size_t length = sizeof(header) + count * sizeof(int16_t);
  int64_t blockedAt = 0;
  for (;;) {
    if (stale(gen)) {
      producerBlocked = false;
      if (blockedAt && stats) stats->blockedUs += nowUs() - blockedAt;
      return false;
    }
    if (xMessageBufferSend(messages_, buffer, length, WAIT_TICKS) == length) break;
    if (!blockedAt) {
      blockedAt = nowUs();
      producerBlocked = true;  // the buffer is full: not working until the output task takes some
    }
  }
  const int64_t now = nowUs();
  if (blockedAt) {
    producerBlocked = false;
    if (stats) stats->blockedUs += now - blockedAt;
  }
  if (type == MessageType::Pcm) {
    bufferedSamples += static_cast<int32_t>(count);
    if (stats) {
      stats->outSamples += static_cast<uint32_t>(count);
      if (stats->firstOutUs == 0) stats->firstOutUs = now;
    }
  }
  return true;
}

// ---------------------------------------------------------------------------
// Output task: message buffer -> HalAudio

void MarkedPcmOutput::entry(void* self) { static_cast<MarkedPcmOutput*>(self)->loop(); }

// Never logs: its stack is small. It only updates counters.
void MarkedPcmOutput::loop() {
  uint8_t* const receive = receive_;
  MessageHeader header{};
  bool havePending = false;
  size_t offset = 0;  // samples of the pending Pcm message already written
  int64_t lastWriteUs = 0;
  while (!quit_.load()) {
    if (!havePending) {
      busy_ = false;
      const size_t n = xMessageBufferReceive(messages_, receive, receiveBytes(), WAIT_TICKS);
      if (n < sizeof(MessageHeader)) continue;
      memcpy(&header, receive, sizeof(header));
      havePending = true;
      offset = 0;
    }
    if (header.generation != generation.load()) {
      // Left over from before a flush. An End still retires its utterance.
      // Only the unwritten part: the written part was subtracted as it went out.
      if (header.type == MessageType::Pcm) bufferedSamples -= static_cast<int32_t>(header.samples - offset);
      if (header.type == MessageType::End) pending--;
      havePending = false;
      continue;
    }
    if (header.type == MessageType::End) {
      finishedId = header.id;
      pending--;
      revision_++;
      havePending = false;
      continue;
    }

    // Marker and Pcm wait for the stream. Busy is raised before streamOn is read, and
    // stopStream() clears streamOn before reading busy, so one of them always sees the other.
    busy_ = true;
    if (!streamOn.load()) {
      busy_ = false;
      lastWriteUs = 0;
      vTaskDelay(pdMS_TO_TICKS(10));
      continue;
    }
    if (header.type == MessageType::Marker) {
      playing = (static_cast<uint64_t>(header.generation) << 32) | header.id;
      revision_++;
      havePending = false;
      continue;
    }

    if (offset == 0) {
      const int64_t gap = lastWriteUs ? nowUs() - lastWriteUs : 0;
      if (gap > UNDERRUN_GAP_US && gap < UNDERRUN_GAP_MAX_US) underruns++;
      const int32_t left = bufferedSamples.load() - header.samples;
      if (left < lowWaterSamples.load()) lowWaterSamples = left;
    }
    const int16_t* samples = reinterpret_cast<const int16_t*>(receive + sizeof(MessageHeader)) + offset;
    // The control center changes the volume live.
    const size_t wrote = OUTPUT_LINK.write(samples, header.samples - offset);
    lastWriteUs = nowUs();
    offset += wrote;
    bufferedSamples -= static_cast<int32_t>(wrote);
    // A short write means the module stopped clocking: the rest is retried, and the output counts
    // the stall.
    if (offset >= header.samples) havePending = false;
  }
  busy_ = false;
  stackFree = uxTaskGetStackHighWaterMark(nullptr);
  alive_ = false;
  vTaskDeleteWithCaps(nullptr);
}

}  // namespace readaloud

#endif
