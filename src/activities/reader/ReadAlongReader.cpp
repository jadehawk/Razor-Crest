#include "ReadAlongReader.h"

#if CROSSPOINT_TTS

#include <ClipWalker.h>
#include <Logging.h>
#include <MediaOverlay.h>

#include <algorithm>

namespace readaloud {

Error ReadAlongReader::startSession(const Epub& epub, const uint8_t speedIndex) {
  NarrationConfig narration;
  narration.bookPath = epub.getPath();
  narration.tracks = narration_.tracks();
  narration.speedIndex = speedIndex;
  return READ_ALONG.startNarration(narration);
}

void ReadAlongReader::begin(const std::shared_ptr<Epub>& epub, const uint16_t spine, const uint32_t offset) {
  epub_ = epub;
  jumped_ = true;
  lastPlayingId_ = 0;
  cursorSpine_ = spine;
  cursorOffset_ = offset;
}

void ReadAlongReader::finish() {
  jumped_ = false;
  epub_.reset();
  held_.clear();
}

bool ReadAlongReader::position(uint16_t& spine, uint32_t& offset) const {
  spine = cursorSpine_;
  offset = cursorOffset_;
  return true;
}

ReadAlongReader::Meta ReadAlongReader::clipMeta(const NarrationSpine& spine, const uint32_t clip) {
  const mediaoverlay::Clip& c = spine.clips[clip];
  Meta meta;
  meta.id = mediaoverlay::clipId(spine.spine, clip);
  meta.spine = spine.spine;
  meta.start = c.start;
  meta.end = c.end;
  // Audio that matched no sentence: a position to follow, never a highlight.
  meta.silence = (c.flags & mediaoverlay::CLIP_FOUND) == 0;
  return meta;
}

NarrationSpinePtr ReadAlongReader::heldSpine(const int spine) const {
  for (const auto& held : held_) {
    if (held->spine == spine) return held;
  }
  return nullptr;
}

bool ReadAlongReader::narrateFrom(const uint16_t spine, const uint32_t offset) {
  for (int s = narration_.narratedFrom(spine); s >= 0; s = narration_.narratedFrom(s + 1)) {
    NarrationSpinePtr clips = heldSpine(s);
    if (!clips) clips = narration_.loadSpine(*epub_, s);
    if (!clips) continue;  // a chapter whose narration cannot be read is skipped
    const uint32_t clip = s == spine ? mediaoverlay::clipAtOffset(clips->clips, clips->count, offset) : 0;
    if (clip >= clips->count) continue;  // past the chapter's last clip
    // Only this chapter and the next narrated one are kept: a skip within the chapter keeps both.
    const int next = narration_.narratedFrom(s + 1);
    held_.erase(std::remove_if(held_.begin(), held_.end(),
                               [s, next](const NarrationSpinePtr& h) { return h->spine != s && h->spine != next; }),
                held_.end());
    if (!heldSpine(s)) held_.insert(held_.begin(), clips);
    answeredAfter_ = -1;
    nextSearch_ = -1;
    follower_.newGeneration(READ_ALONG.narrate(clips, clip));
    jumpMeta_ = clipMeta(*clips, clip);
    cursorSpine_ = jumpMeta_.spine;
    cursorOffset_ = jumpMeta_.start;
    jumped_ = true;
    LOG_INF("TTS", "Narration from chapter %d clip %u (offset %u)", s, static_cast<unsigned>(clip),
            static_cast<unsigned>(jumpMeta_.start));
    return true;
  }
  LOG_INF("TTS", "No narration from chapter %u offset %u on", static_cast<unsigned>(spine),
          static_cast<unsigned>(offset));
  return false;
}

void ReadAlongReader::tick(const Context& view, Action& action) {
  // After a start or a skip the highlight and the view move at once, also while paused.
  if (jumped_) {
    jumped_ = false;
    lastPlayingId_ = jumpMeta_.id;
    action.jumped = true;
    follower_.showPlaying(jumpMeta_, view, action);
  }

  const Playing playing = READ_ALOUD.playing();
  if (playing.valid && playing.gen == follower_.generation() && playing.id != lastPlayingId_) {
    lastPlayingId_ = playing.id;
    const uint16_t spine = mediaoverlay::clipIdSpine(playing.id);
    const uint32_t clip = mediaoverlay::clipIdIndex(playing.id);
    // The chapters before the one playing are done.
    held_.erase(
        std::remove_if(held_.begin(), held_.end(), [spine](const NarrationSpinePtr& s) { return s->spine < spine; }),
        held_.end());
    const NarrationSpinePtr held = heldSpine(spine);
    if (held && clip < held->count) {
      const Meta meta = clipMeta(*held, clip);
      if (meta.silence) {
        follower_.moveSilently(meta);
      } else {
        follower_.showPlaying(meta, view, action);
      }
    }
  }

  // The service asks for the chapter after the one it started: built now, minutes ahead. One
  // chapter is parsed per tick, so chapters that fail to load do not hold up the main loop.
  const int32_t after = READ_ALONG.narrationWantsNextAfter();
  if (after >= 0 && after != answeredAfter_) {
    if (nextSearch_ <= after) nextSearch_ = after + 1;
    const int s = narration_.narratedFrom(nextSearch_);
    NarrationSpinePtr next = s >= 0 ? heldSpine(s) : nullptr;
    if (s >= 0 && !next) next = narration_.loadSpine(*epub_, s);
    if (next || s < 0) {
      answeredAfter_ = after;
      nextSearch_ = -1;
      if (next && !heldSpine(next->spine)) held_.push_back(next);
      READ_ALONG.queueNextSpine(follower_.generation(), after, next);
    } else {
      nextSearch_ = s + 1;  // that chapter is skipped
    }
  }

  // The last clip of the last chapter was heard, or the narration failed (its error is shown).
  if (READ_ALOUD.outstanding() == 0) {
    const Error error = READ_ALOUD.lastError();
    if (error != Error::None && !isPauseReason(error)) {
      action.error = error;
      if (error == Error::NarrationAudioUnsupported) narration_.markAudioUnsupported();
    }
    LOG_INF("TTS", "End of the narration (error %u)", static_cast<unsigned>(action.error));
    READ_ALOUD.stop();
    action.stopped = true;
    action.clean = follower_.takeHighlightRepaints() > 0;
  }
}

}  // namespace readaloud

#endif
