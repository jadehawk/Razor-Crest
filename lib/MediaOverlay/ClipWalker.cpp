#include "ClipWalker.h"

namespace mediaoverlay {

void ClipWalker::start(const SpineClips& spine, const uint32_t clip) {
  running_ = true;
  cur_ = spine;
  index_ = clip;
  next_ = {};
  nextState_ = NextState::Unknown;
  ended_ = false;
  inClip_ = false;
  havePrev_ = false;  // the first clip seeks
  held_ = false;
  prerolling_ = false;
}

void ClipWalker::setNext(const SpineClips* next) {
  if (!running_ || nextState_ != NextState::Unknown) return;
  if (next) {
    next_ = *next;
    nextState_ = NextState::Ready;
  } else {
    nextState_ = NextState::Last;
  }
}

ClipWalker::Step ClipWalker::stop() {
  running_ = false;
  inClip_ = false;
  held_ = false;
  return Step::Stopped;
}

ClipWalker::Step ClipWalker::beginClip() {
  while (index_ >= cur_.count) {
    if (nextState_ == NextState::Unknown) return Step::NeedNext;
    if (nextState_ == NextState::Last) {
      if (!ended_) {
        if (!sink_.runEnd()) return stop();
        ended_ = true;
      }
      running_ = false;
      return Step::Done;
    }
    cur_ = next_;
    next_ = {};
    nextState_ = NextState::Unknown;
    index_ = 0;
  }

  const Clip& clip = cur_.clips[index_];
  const Clip* next = nullptr;
  bool nextSameChapter = true;
  if (index_ + 1 < cur_.count) {
    next = &cur_.clips[index_ + 1];
  } else if (nextState_ == NextState::Ready && next_.count > 0) {
    next = &next_.clips[0];
    nextSameChapter = false;
  }
  const bool prevSameChapter = havePrev_ && prevSpine_ == cur_.spine;
  const ClipStep plan = planClip(havePrev_ ? &prev_ : nullptr, prevSameChapter, clip, next, nextSameChapter);

  ClipStartEvent event;
  event.id = clipId(cur_.spine, index_);
  event.track = clip.track;
  event.seek = plan.seek || !reader_ || openTrack_ != clip.track;
  if (event.seek) {
    held_ = false;
    if (!reader_ || openTrack_ != clip.track) {
      openTrack_ = -1;
      reader_ = tracks_.open(clip.track);
      if (!reader_) return Step::Failed;
      openTrack_ = clip.track;
    }
    // Past the end of the track this positions at its end, and the clip has no audio.
    if (!reader_->seekMs(clip.beginMs, event.startMs)) return Step::Failed;
    // The packet found is the first heard; reading starts earlier. Its start time is exact, as
    // the readers' seeks are (an MP3 without its frame index can be a little off).
    prerolling_ = false;
    if (prerollMs_ > 0 && event.startMs > 0) {
      uint64_t from = 0;
      const uint64_t target = event.startMs > prerollMs_ ? event.startMs - prerollMs_ : 0;
      if (reader_->seekMs(target, from) && from < event.startMs) {
        prerolling_ = true;
        audibleFromMs_ = event.startMs;
      } else if (!reader_->seekMs(clip.beginMs, event.startMs)) {
        return Step::Failed;
      }
    }
  } else {
    event.startMs = held_ ? heldStartMs_ : prev_.endMs;
  }
  if (!sink_.clipStart(event, *reader_)) return stop();
  clipIdNow_ = event.id;
  playUntilMs_ = plan.playUntilMs;
  inClip_ = true;
  return Step::Busy;
}

ClipWalker::Step ClipWalker::step() {
  if (!running_) return Step::Stopped;
  if (!inClip_) return beginClip();

  size_t length = 0;
  uint64_t startMs = 0;
  if (held_) {
    held_ = false;
    length = heldLength_;
    startMs = heldStartMs_;
  } else {
    const int n = reader_->nextPacket(packet_, capacity_, startMs);
    if (n < 0) return Step::Failed;
    length = static_cast<size_t>(n);
    if (prerolling_ && length > 0 && startMs < audibleFromMs_) {
      if (!sink_.preroll(packet_, length, startMs)) return stop();
      return Step::Busy;
    }
  }
  prerolling_ = false;

  if (length == 0 || (playUntilMs_ != CLIP_TO_END && startMs >= playUntilMs_)) {
    if (length > 0) {
      held_ = true;
      heldLength_ = length;
      heldStartMs_ = startMs;
    }
    if (!sink_.clipEnd(clipIdNow_)) return stop();
    inClip_ = false;
    prev_ = cur_.clips[index_];
    havePrev_ = true;
    prevSpine_ = cur_.spine;
    ++index_;
    return Step::Busy;
  }
  if (!sink_.packet(clipIdNow_, packet_, length, startMs)) return stop();
  return Step::Busy;
}

}  // namespace mediaoverlay
