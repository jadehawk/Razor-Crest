#pragma once

// The output side of a read-aloud session (CROSSPOINT_TTS). A producer task (the voice's synthesis or the
// narration's decoder) sends each utterance as a Marker, its Pcm and an End into a message buffer. The output
// task writes the PCM to HalAudio while the stream is on, and records which utterance plays and which ended.
//
// Generations: a producer stops sending for a generation that went stale, and the output task drops what it
// receives from an older one. Every utterance counted in `pending` is retired exactly once: by its End, by the
// producer when its End is never sent, or by the main loop when it drops what is still queued.
//
// Ownership: the main loop allocates, starts and frees; `quit` and `revision` belong to the session.

#if CROSSPOINT_TTS

#include <AudioOwnerCore.h>
#include <freertos/FreeRTOS.h>
#include <freertos/message_buffer.h>
#include <freertos/task.h>

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace readaloud {

class MarkedPcmOutput {
 public:
  enum class MessageType : uint8_t { Marker, Pcm, End };
  // What the sends of one utterance cost its producer, for its log.
  struct SendStats {
    int64_t blockedUs;    // waiting for room in the message buffer
    uint32_t outSamples;  // Pcm samples sent
    int64_t firstOutUs;   // when its first Pcm went out; 0 before
  };
  using Allocator = uint8_t* (*)(size_t bytes);

  MarkedPcmOutput(const std::atomic<bool>& quit, std::atomic<uint32_t>& revision) : quit_(quit), revision_(revision) {}

  // The output task's copy of one message.
  static size_t receiveBytes();

  // --- main loop ---
  // Takes the message buffer's storage and the receive buffer with the session's allocator; allocated() says
  // whether both came.
  void allocate(Allocator allocator);
  bool allocated() const { return storage_ && receive_; }
  // Makes the message buffer in its storage. False without it.
  bool open();
  // Frees the buffers. The output task must have stopped.
  void free();
  // Clears the counters and the stream before a session's tasks start.
  void reset();
  bool startTask();
  bool taskAlive() const { return alive_.load(); }
  void forgetTask() { task_ = nullptr; }
  // Stops the stream of `user` once the output task is between writes.
  void stopStream(audiocore::AudioUser user);

  // --- producer task ---
  // Sends one message, waiting for room. False when its generation went stale or the session stops.
  bool send(MessageType type, uint32_t gen, uint32_t id, const int16_t* samples, size_t count, SendStats* stats);
  bool stale(uint32_t gen) const { return quit_.load() || gen != generation.load(); }
  // A visual-only lookahead, never moves the actual playback position.
  uint64_t preview(uint64_t current) const;

  // --- shared ---
  std::atomic<uint32_t> generation{0};
  std::atomic<int32_t> pending{0};
  std::atomic<uint64_t> playing{UINT64_MAX};  // generation << 32 | id: the utterance whose audio started last
  std::atomic<uint32_t> finishedId{0};        // the utterance played to its end last
  std::atomic<bool> streamOn{false};
  std::atomic<bool> producerBlocked{false};  // the producer waits for room in the message buffer
  std::atomic<int32_t> bufferedSamples{0};   // 16 kHz samples sent and not yet written or dropped
  std::atomic<int32_t> lowWaterSamples{INT32_MAX};
  std::atomic<uint32_t> underruns{0};
  std::atomic<uint32_t> sentEnds{0};  // producers count each End they send
  std::atomic<uint32_t> stackFree{0};
  uint32_t endsAtStreamOff = 0;  // main loop: sentEnds when the stream last stopped

 private:
  struct MessageHeader {
    MessageType type;
    uint8_t reserved;
    uint16_t samples;  // Pcm: 16-bit samples that follow
    uint32_t generation;
    uint32_t id;
  };

  static void entry(void* self);
  void loop();

  // Single producer publishes the start sample of each unit after its first PCM
  // message is accepted; the output counts all written or discarded samples.
  // The reader checks both key loads so a reused ring slot can't mix units.
  struct Boundary {
    std::atomic<uint64_t> key{UINT64_MAX};
    std::atomic<uint32_t> sample{0};
  };
  static constexpr size_t BOUNDARY_COUNT = 8;
  Boundary boundaries_[BOUNDARY_COUNT];
  uint32_t sentSamples_ = 0;  // producer only, reset before tasks start
  uint64_t firstPcmKey_ = UINT64_MAX;
  std::atomic<uint32_t> consumedSamples_{0};
  bool boundary(uint64_t key, uint32_t& sample) const;

  const std::atomic<bool>& quit_;
  std::atomic<uint32_t>& revision_;
  std::atomic<bool> busy_{false};
  std::atomic<bool> alive_{false};
  uint8_t* storage_ = nullptr;
  uint8_t* receive_ = nullptr;  // output task
  StaticMessageBuffer_t control_{};
  MessageBufferHandle_t messages_ = nullptr;
  TaskHandle_t task_ = nullptr;
};

}  // namespace readaloud

#endif
