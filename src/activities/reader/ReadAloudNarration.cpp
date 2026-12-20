#include "ReadAloudNarration.h"

#if CROSSPOINT_TTS

#include <Arduino.h>
#include <HalMemory.h>
#include <Logging.h>
#include <MediaOverlay.h>
#include <PackageParser.h>
#include <SmilParser.h>
#include <SpanIndexer.h>
#include <Txt.h>
#include <ZipFile.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <cctype>

namespace readaloud {
namespace {

constexpr size_t READ_CHUNK_BYTES = 4096;
// The shortest <par> focus-readalong writes is longer than this; a smaller one only means the
// chapter is cut at its capacity (SmilParser reports TooManyClips).
constexpr size_t MIN_PAR_BYTES = 40;

enum class Kind : uint8_t { Mp3, Mp4, Other };

bool endsWith(const std::string& text, const char* suffix) {
  const size_t n = strlen(suffix);
  if (text.size() < n) return false;
  for (size_t i = 0; i < n; ++i) {
    if (std::tolower(static_cast<unsigned char>(text[text.size() - n + i])) != suffix[i]) return false;
  }
  return true;
}

Kind kindOf(const std::string& path, std::string mediaType) {
  std::transform(mediaType.begin(), mediaType.end(), mediaType.begin(),
                 [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
  if (mediaType == "audio/mpeg" || mediaType == "audio/mp3" || endsWith(path, ".mp3")) return Kind::Mp3;
  if (mediaType == "audio/mp4" || mediaType == "audio/m4a" || mediaType == "audio/x-m4a" || mediaType == "audio/m4b" ||
      mediaType == "audio/x-m4b" || endsWith(path, ".m4a") || endsWith(path, ".m4b") || endsWith(path, ".mp4")) {
    return Kind::Mp4;
  }
  return Kind::Other;  // Opus, Ogg, raw AAC, FLAC...
}

template <typename T>
T* allocatePsram(const size_t count) {
  return static_cast<T*>(heap_caps_malloc(count * sizeof(T), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
}

struct PsramFree {
  void operator()(void* p) const { heap_caps_free(p); }
};

}  // namespace

const NarrationInfo& NarrationBook::inspect(const Epub& epub) {
  if (bookPath_ == epub.getPath()) return info_;
  bookPath_ = epub.getPath();
  info_ = {};
  tracks_.clear();
  trackPaths_.clear();
  chapters_.clear();
  if (Txt::isTxtOrMd(bookPath_)) return info_;

  const unsigned long startMs = millis();
  std::string opfPath;
  if (!epub.getContentOpfPath(opfPath)) return info_;
  mediaoverlay::PackageInfo package;
  {
    mediaoverlay::PackageParser parser(opfPath);
    if (!parser.setup() || !epub.readItemContentsToStream(opfPath, parser, READ_CHUNK_BYTES) ||
        !parser.finish(package)) {
      LOG_ERR("TTS", "Narration: the package document could not be read");
      return info_;
    }
  }
  if (package.overlays.empty()) return info_;

  // Chapters are matched by path: the spine's hrefs are normalised as the package parser's.
  const int spineCount = epub.getSpineItemsCount();
  info_.chapters = static_cast<uint16_t>(std::min(spineCount, static_cast<int>(UINT16_MAX)));
  for (int spine = 0; spine < info_.chapters; ++spine) {
    const std::string href = epub.getSpineItem(spine).href;
    for (const auto& overlay : package.overlays) {
      if (overlay.contentPath == href) {
        chapters_.push_back({static_cast<uint16_t>(spine), overlay.smilPath, overlay.contentPath});
        break;
      }
    }
  }
  if (chapters_.empty()) return info_;
  info_.narratedChapters = static_cast<uint16_t>(chapters_.size());
  info_.narrator = std::move(package.narrator);
  info_.durationMs = package.durationMs;

  std::vector<std::string> mediaTypes;
  for (auto& audio : package.audio) {
    trackPaths_.push_back(std::move(audio.path));
    mediaTypes.push_back(std::move(audio.mediaType));
  }
  info_.status = findTracks(epub, trackPaths_, mediaTypes);
  for (const Chapter& chapter : chapters_) {
    if (info_.status == NarrationInfo::Status::Ready && epub.isItemEncrypted(chapter.smilPath)) {
      info_.status = NarrationInfo::Status::Protected;
    }
  }
  if (info_.status != NarrationInfo::Status::Ready) tracks_.clear();
  LOG_INF("TTS", "Narration: status %u, %u of %u chapters, tracks mp3 %u mp4 %u other %u, %u ms",
          static_cast<unsigned>(info_.status), static_cast<unsigned>(info_.narratedChapters),
          static_cast<unsigned>(info_.chapters), static_cast<unsigned>(info_.mp3Tracks),
          static_cast<unsigned>(info_.mp4Tracks), static_cast<unsigned>(info_.otherTracks),
          static_cast<unsigned>(millis() - startMs));
  return info_;
}

NarrationInfo::Status NarrationBook::findTracks(const Epub& epub, const std::vector<std::string>& paths,
                                                const std::vector<std::string>& mediaTypes) {
  for (size_t i = 0; i < paths.size(); ++i) {
    const Kind kind = kindOf(paths[i], mediaTypes[i]);
    if (kind == Kind::Mp3) ++info_.mp3Tracks;
    if (kind == Kind::Mp4) ++info_.mp4Tracks;
    if (kind == Kind::Other) ++info_.otherTracks;
  }
  if (paths.empty()) return NarrationInfo::Status::Unreadable;
  if (info_.otherTracks > 0) return NarrationInfo::Status::AudioUnsupported;

  ZipFile zip(epub.getPath());
  if (!zip.open()) return NarrationInfo::Status::Unreadable;
  NarrationInfo::Status status = NarrationInfo::Status::Ready;
  for (size_t i = 0; i < paths.size() && status == NarrationInfo::Status::Ready; ++i) {
    if (epub.isItemEncrypted(paths[i])) {
      status = NarrationInfo::Status::Protected;
      break;
    }
    // Played in place from the archive, so it must be stored, not compressed.
    ZipFile::EntryRange range{};
    if (!zip.entryDataRange(paths[i].c_str(), &range) || range.method != 0 ||
        range.compressedSize != range.uncompressedSize || range.compressedSize == 0) {
      LOG_ERR("TTS", "Narration: %s is missing or compressed in the book", paths[i].c_str());
      status = NarrationInfo::Status::Unreadable;
      break;
    }
    tracks_.push_back({range.dataOffset, range.compressedSize, kindOf(paths[i], mediaTypes[i]) == Kind::Mp4});
  }
  zip.close();
  return status;
}

void NarrationBook::markAudioUnsupported() {
  info_.status = NarrationInfo::Status::AudioUnsupported;
  tracks_.clear();
}

int NarrationBook::narratedFrom(const int spine) const {
  if (info_.status != NarrationInfo::Status::Ready) return -1;
  for (const Chapter& chapter : chapters_) {
    if (chapter.spine >= spine) return chapter.spine;
  }
  return -1;
}

NarrationSpinePtr NarrationBook::loadSpine(const Epub& epub, const int spine) const {
  if (info_.status != NarrationInfo::Status::Ready || epub.getPath() != bookPath_) return nullptr;
  const auto chapter =
      std::find_if(chapters_.begin(), chapters_.end(), [spine](const Chapter& c) { return c.spine == spine; });
  if (chapter == chapters_.end()) return nullptr;

  const unsigned long startMs = millis();
  const HalMemory::HeapStats internalBefore = HalMemory::getInternalHeap();
  size_t smilBytes = 0;
  if (!epub.getItemSize(chapter->smilPath, &smilBytes)) return nullptr;
  const size_t capacity = std::min(smilBytes / MIN_PAR_BYTES + 16, static_cast<size_t>(mediaoverlay::MAX_CLIPS));
  // Both in PSRAM: a long chapter has thousands of clips.
  std::unique_ptr<mediaoverlay::Clip, PsramFree> clips(allocatePsram<mediaoverlay::Clip>(capacity));
  std::unique_ptr<mediaoverlay::IdRef, PsramFree> ids(allocatePsram<mediaoverlay::IdRef>(capacity));
  if (!clips || !ids) {
    LOG_ERR("TTS", "Narration: no memory for %u clips of chapter %d", static_cast<unsigned>(capacity), spine);
    return nullptr;
  }
  std::fill_n(clips.get(), capacity, mediaoverlay::Clip{});

  size_t clipCount = 0;
  size_t idCount = 0;
  {
    mediaoverlay::SmilParser parser(chapter->smilPath, chapter->contentPath, trackPaths_, clips.get(), ids.get(),
                                    capacity);
    if (!parser.setup() || !epub.readItemContentsToStream(chapter->smilPath, parser, READ_CHUNK_BYTES) ||
        !parser.finish()) {
      LOG_ERR("TTS", "Narration: %s could not be read (error %u)", chapter->smilPath.c_str(),
              static_cast<unsigned>(parser.error()));
      return nullptr;
    }
    clipCount = parser.clipCount();
    idCount = parser.idCount();
  }
  if (clipCount == 0) return nullptr;

  std::sort(ids.get(), ids.get() + idCount);
  uint32_t found = 0;
  {
    mediaoverlay::SpanIndexer indexer(ids.get(), idCount, clips.get(), clipCount);
    // Without the text the audio still plays; the highlight stays off.
    if (!indexer.setup() || !epub.readItemContentsToStream(chapter->contentPath, indexer, READ_CHUNK_BYTES) ||
        !indexer.finish()) {
      LOG_ERR("TTS", "Narration: the text of chapter %d could not be read", spine);
      for (size_t i = 0; i < clipCount; ++i) clips.get()[i].flags = 0;
    }
    indexer.fillMissing();
  }
  ids.reset();
  for (size_t i = 0; i < clipCount; ++i) found += (clips.get()[i].flags & mediaoverlay::CLIP_FOUND) ? 1 : 0;

  // Only what is used stays allocated.
  NarrationSpinePtr result =
      NarrationSpine::copyOf(static_cast<uint16_t>(spine), clips.get(), static_cast<uint32_t>(clipCount));
  if (!result) return nullptr;
  // The parsers use internal RAM. When the heap's lowest point since boot drops during the parse, the parse
  // probably caused it.
  const HalMemory::HeapStats internalAfter = HalMemory::getInternalHeap();
  LOG_INF("TTS", "Narration: chapter %d: %u clips, %u in the text, %lu ms; internal free %u, low %u%s", spine,
          static_cast<unsigned>(clipCount), static_cast<unsigned>(found), millis() - startMs,
          static_cast<unsigned>(internalBefore.freeBytes), static_cast<unsigned>(internalAfter.minFreeBytes),
          internalAfter.minFreeBytes < internalBefore.minFreeBytes ? " (new, during this chapter)" : "");
  return result;
}

}  // namespace readaloud

#endif
