#pragma once

// EPUB 3 Media Overlays: a read-along book pairs each sentence of a chapter (an element with an id)
// with a clip of an audio file through one SMIL file per chapter. This library reads the package's
// narration, the clips of a SMIL file, and where each clip's sentence lies in its chapter's text;
// ClipWalker.h reads the clips' audio. No device code: the caller streams the book's files in and
// owns the storage.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace mediaoverlay {

// clipEnd was absent: the clip runs to the end of its track.
inline constexpr uint32_t CLIP_TO_END = UINT32_MAX;
inline constexpr size_t MAX_TRACKS = 999;
// Utterance ids carry the clip index in 16 bits, with 0 kept for "none".
inline constexpr size_t MAX_CLIPS = 65534;
inline constexpr size_t MAX_HREF_BYTES = 512;
// Between chapters a gap in the audio up to this long still plays; a longer one is skipped.
inline constexpr uint32_t MAX_CHAPTER_GAP_MS = 5000;

// One clip of a chapter, in SMIL order.
struct Clip {
  uint32_t start = 0;  // the sentence in chapter text offsets, [start, end)
  uint32_t end = 0;
  uint32_t beginMs = 0;
  uint32_t endMs = CLIP_TO_END;
  uint16_t track = 0;
  uint16_t flags = 0;
};
inline constexpr uint16_t CLIP_FOUND = 1;  // the sentence was found in the chapter

// A SMIL clock value (SMIL 3.0): "h:mm:ss.fff", "mm:ss.fff", or a number with an optional "h",
// "min", "s" or "ms" (seconds when bare). False for anything else or a value past CLIP_TO_END.
bool parseClockValue(std::string_view text, uint32_t& ms);

// The archive path an href in the file at `fromPath` names: relative to that file's folder,
// percent-decoded, with ".." resolved as ContentOpfParser resolves manifest hrefs, so the paths
// match the book's spine hrefs. The fragment, if any, is cut off into `fragment`.
std::string resolveHref(const std::string& fromPath, std::string_view href, std::string* fragment = nullptr);

// FNV-1a 64-bit, for looking up element ids without keeping their names.
inline uint64_t idHash(std::string_view id) {
  uint64_t hash = 14695981039346656037ull;
  for (const char c : id) {
    hash ^= static_cast<uint8_t>(c);
    hash *= 1099511628211ull;
  }
  return hash;
}

// What a player does at a clip, given the clips around it. Clips that follow each other in one
// track play on without a seek, and the gap between them (narration that matched no sentence)
// belongs to the earlier clip, so the highlight stays on it. Between chapters only a short gap
// plays.
struct ClipStep {
  bool seek = true;
  uint32_t playUntilMs = CLIP_TO_END;
};
// Whether `b` plays on from `a` without a seek.
bool followsOn(const Clip& a, const Clip& b, bool sameChapter);
// `prev` is the clip played before in the same run, or null after a start, skip or flush.
ClipStep planClip(const Clip* prev, bool prevSameChapter, const Clip& cur, const Clip* next, bool nextSameChapter);

// Where reading from `offset` starts: the first clip, in SMIL order, whose sentence ends after it,
// or an unmatched clip (an empty range) at or after it. `count` when there is none.
uint32_t clipAtOffset(const Clip* clips, uint32_t count, uint32_t offset);

}  // namespace mediaoverlay
