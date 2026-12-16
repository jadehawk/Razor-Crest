#include "HalAudio.h"

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include <Logging.h>
#include <HalMemory.h>

#include <algorithm>
#include <new>

namespace {
// Two seconds of 400 Hz triangle-wave PCM, generated on demand, not buffered.
constexpr size_t SAMPLE_COUNT = 32000;
constexpr size_t DATA_BYTES = SAMPLE_COUNT * 2;
constexpr uint8_t TONE_HEADER[] = {
    'R','I','F','F', 0x24,0xfa,0,0, 'W','A','V','E',
    'f','m','t',' ', 16,0,0,0, 1,0, 1,0, 0x80,0x3e,0,0,
    0x00,0x7d,0,0, 2,0, 16,0, 'd','a','t','a', 0x00,0xfa,0,0};
static_assert(sizeof(TONE_HEADER) == 44);

uint8_t toneByte(size_t pos) {
  if (pos < sizeof(TONE_HEADER)) return TONE_HEADER[pos];
  pos -= sizeof(TONE_HEADER);
  const size_t sample = pos / 2;
  const int phase = static_cast<int>(sample % 40);
  const int triangle = phase < 20 ? phase * 800 - 8000 : 24000 - phase * 800;
  const auto ramp = static_cast<int>(std::min<size_t>(160, std::min(sample, SAMPLE_COUNT - 1 - sample)));
  const uint16_t pcm = static_cast<uint16_t>(triangle * ramp / 160);
  return static_cast<uint8_t>(pcm >> (pos % 2 ? 8 : 0));
}

void logHeap(const char* stage) {
  const auto internal = HalMemory::getInternalHeap();
  const auto psram = HalMemory::getPsramHeap();
  LOG_INF("AUDIO", "%s: internal free=%u largest=%u, PSRAM free=%u", stage,
          static_cast<unsigned>(internal.freeBytes), static_cast<unsigned>(internal.largestBlockBytes),
          static_cast<unsigned>(psram.freeBytes));
}
}  // namespace

HalAudio::~HalAudio() { stop(); }

bool HalAudio::playTone(uint8_t volume) {
  stop();
  logHeap("before tone");
  toneOffset = 0;
  manager.setVolume(volume);
  const AudioManager::WavSource source{
      [this](uint8_t* dst, size_t count) -> int {
        const auto n = std::min(count, sizeof(TONE_HEADER) + DATA_BYTES - toneOffset);
        for (size_t i = 0; i < n; ++i) dst[i] = toneByte(toneOffset++);
        return static_cast<int>(n);
      },
      [this](size_t pos) {
        if (pos > sizeof(TONE_HEADER) + DATA_BYTES) return false;
        toneOffset = pos;
        return true;
      }};
  if (!manager.play(source, false)) {
    LOG_ERR("AUDIO", "Tone start failed");
    stop();
    return false;
  }
  logHeap("tone started");
  return true;
}

bool HalAudio::playWav(const char* path, uint8_t volume) {
  stop();
  logHeap("before WAV");
  if (!Storage.openFileForRead("AUDIO", path, file)) return false;
  manager.setVolume(volume);
  const AudioManager::WavSource source{
      [this](uint8_t* dst, size_t count) { return file.read(dst, count); },
      [this](size_t pos) { return pos <= file.fileSize() && file.seekSet(pos); }};
  if (!manager.play(source, false)) {
    LOG_ERR("AUDIO", "WAV start failed");
    stop();
    return false;
  }
  logHeap("WAV started");
  return true;
}

bool HalAudio::openBook(const char* path, CompressedAudio::Format format, CompressedAudio::IndexProgress progress) {
  stop();
  logHeap("before compressed audio");
  if (!Storage.openFileForRead("AUDIO", path, file)) return false;
  openedSize = file.fileSize64();
  openedMtime = file.modificationTime();
  if (!decoder.open(format, openedSize, [this](uint64_t at, uint8_t* dst, size_t count) {
        if (file.position() != at && !file.seek64(at)) return -1;
        // Indexing long files must yield; compressed frame callbacks also
        // use the same bounded read path.
        if (count >= 4096) delay(1);
        return file.read(dst, count);
      }, std::move(progress))) {
    LOG_ERR("AUDIO", "Compressed audio open failed: %s", path);
    stop();
    return false;
  }
  LOG_INF("AUDIO", "Indexed %s: duration=%u ms chapters=%u", path,
          static_cast<unsigned>(decoder.durationMs()), static_cast<unsigned>(decoder.chapterCount()));
  return true;
}

bool HalAudio::preparePlaybackSpeed(unsigned percent) {
  if (!AudiobookTimeStretch::validSpeed(percent)) return false;
  if (percent == 100 || stretch) return true;
  stretch.reset(new (std::nothrow) AudiobookTimeStretch);
  if (!stretch) LOG_ERR("AUDIO", "Time-stretch allocation failed");
  return static_cast<bool>(stretch);
}

bool HalAudio::resumeBook(uint32_t positionMs, uint8_t volume, unsigned speedPercent) {
  if (!file || positionMs >= decoder.durationMs() || !preparePlaybackSpeed(speedPercent)) return false;
  if (bookRunning) pauseBook();
  if (!decoder.seekMs(positionMs)) return false;
  positionBaseMs = positionMs;
  activeSpeed = speedPercent;
  if (speedPercent != 100) stretch->reset(speedPercent);
  manager.setVolume(volume);
  if (!manager.playPcm16([this, speedPercent](uint8_t* dst, size_t count) {
        if (speedPercent == 100) return decoder.read(dst, count);
        return stretch->read(dst, count, &decoder, [](void* context, uint8_t* out, size_t len) {
          return static_cast<CompressedAudio*>(context)->read(out, len);
        });
      })) {
    LOG_ERR("AUDIO", "Compressed audio start failed");
    manager.powerDown();
    return false;
  }
  bookRunning = true;
  LOG_INF("AUDIO", "Compressed audio started at %u ms", static_cast<unsigned>(positionMs));
  logHeap("compressed started");
  return true;
}

uint32_t HalAudio::bookPositionMs() const {
  if (!bookRunning) return positionBaseMs;
  const uint64_t elapsed = AudiobookTimeStretch::sourceElapsedMs(manager.submittedFrames(), activeSpeed);
  return static_cast<uint32_t>(std::min<uint64_t>(decoder.durationMs(), uint64_t(positionBaseMs) + elapsed));
}

uint32_t HalAudio::pauseBook() {
  if (bookRunning) {
    manager.powerDown();
    const uint32_t startMs = positionBaseMs;
    positionBaseMs = bookPositionMs();
    // Submitted PCM may still be queued in DMA when playback is stopped.
    if (!manager.playbackSucceeded()) {
      const uint32_t queuedMs = activeSpeed;  // 100 ms of output, on the source timeline.
      positionBaseMs = std::max(startMs, positionBaseMs > queuedMs ? positionBaseMs - queuedMs : 0u);
    }
    bookRunning = false;
  }
  return positionBaseMs;
}

bool HalAudio::playCompressed(const char* path, CompressedAudio::Format format, uint8_t volume) {
  if (openBook(path, format) && resumeBook(0, volume)) return true;
  stop();
  return false;
}

void HalAudio::stop() {
  // Join playback before closing its SD file or destroying callback state.
  manager.powerDown();
  bookRunning = false;
  positionBaseMs = 0;
  openedSize = openedMtime = 0;
  decoder.close();
  stretch.reset();
  activeSpeed=100;
  if (file) file.close();
  logHeap("audio released");
}
#endif
