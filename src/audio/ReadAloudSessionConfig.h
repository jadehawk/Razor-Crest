#pragma once

#if CROSSPOINT_TTS

#include <NarrationMemory.h>
#include <freertos/FreeRTOS.h>

#include <cstddef>
#include <cstdint>

// Shared by the read-aloud engines (ReadAloudService.cpp, ReadAlongService.cpp) and their output
// (MarkedPcmOutput.cpp): the voice and the narration feed the same message buffer and output task.
namespace readaloud {

constexpr size_t SAMPLES_PER_MESSAGE = 512;
// About 6 s of 16 kHz audio plus message headers.
constexpr size_t MESSAGE_BYTES = 200 * 1024;

// In PSRAM, as the audiobook's decoder task, which also runs halAudio.write: internal RAM is short
// during narration. The task does no flash or card access.
constexpr uint32_t OUT_STACK = 6144;
constexpr UBaseType_t OUT_PRIORITY = 6;
constexpr BaseType_t AUDIO_CORE = 0;
constexpr TickType_t WAIT_TICKS = pdMS_TO_TICKS(50);

// Memory gates of the voice, checked after the audio channel is held. Also the reserve kept when the
// voice takes its fast scratch and out stage.
constexpr size_t MIN_INTERNAL_FREE = 48 * 1024;
constexpr size_t MIN_INTERNAL_LARGEST = 16 * 1024;
constexpr size_t PSRAM_MARGIN = 256 * 1024;
// The DMA-capable part of internal RAM, after the audio channel took its buffers (about 13.5 KB).
constexpr size_t MIN_DMA_FREE = 24 * 1024;
constexpr size_t MIN_DMA_LARGEST = 8 * 1024;

// Memory gates of the narration, checked at the same point. NarrationMemory.h has what a session takes on the
// E-Ink 4 Plus.
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
constexpr audiocore::MemoryFloors NARRATION_FLOORS = audiocore::NARRATION_FLOORS_PLUS;
#else
constexpr audiocore::MemoryFloors NARRATION_FLOORS = audiocore::NARRATION_FLOORS_EINK4;
#endif

}  // namespace readaloud

#endif
