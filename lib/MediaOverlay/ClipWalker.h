#pragma once

// Walks the clips of a narration run and reads their audio: for each clip it opens or seeks its
// track when needed, then hands out the clip's packets between a start and an end event. One step
// does one packet or one clip boundary, so the task that drives it can check for a new run between
// steps. It has no tasks or locks of its own.

#include <TrackReader.h>

#include <cstddef>
#include <cstdint>

#include "MediaOverlay.h"

namespace mediaoverlay {

// A chapter's clips. The caller keeps the storage alive while the walker may use it.
struct SpineClips {
  uint16_t spine = 0;
  const Clip* clips = nullptr;
  uint32_t count = 0;
};

// An utterance id: never 0, which means "none".
inline uint32_t clipId(const uint16_t spine, const uint32_t clip) {
  return static_cast<uint32_t>(spine) << 16 | (clip + 1);
}
inline uint16_t clipIdSpine(const uint32_t id) { return static_cast<uint16_t>(id >> 16); }
inline uint32_t clipIdIndex(const uint32_t id) { return (id & 0xFFFFu) - 1; }

// Opens a book's tracks. The reader returned stays valid until the next open().
class TrackSource {
 public:
  virtual ~TrackSource() = default;
  virtual audiobook::TrackReader* open(uint16_t track) = 0;  // null when the track cannot be read
};

struct ClipStartEvent {
  uint32_t id = 0;
  uint16_t track = 0;
  bool seek = false;     // the audio does not follow the previous clip's: the decoder starts over
  uint64_t startMs = 0;  // where the audio starts in the track
};

// Each call returns false when the run was replaced: the walk stops until start().
class ClipSink {
 public:
  virtual ~ClipSink() = default;
  virtual bool clipStart(const ClipStartEvent& event, const audiobook::TrackReader& reader) = 0;
  virtual bool packet(uint32_t id, const uint8_t* data, size_t length, uint64_t startMs) = 0;
  // After a seek, a packet before the clip: decoded so the decoder can start, never heard.
  virtual bool preroll(const uint8_t* data, size_t length, uint64_t startMs) = 0;
  virtual bool clipEnd(uint32_t id) = 0;
  // After the last clip of the spine marked last.
  virtual bool runEnd() = 0;
};

class ClipWalker {
 public:
  enum class Step : uint8_t {
    Busy,      // call again
    NeedNext,  // the spine is done and the next one is not known yet
    Done,      // the run ended
    Stopped,   // the sink refused, or no run
    Failed,    // a track could not be opened, sought or read
  };

  // `packet` holds one packet of up to `capacity` bytes. A seek starts reading up to `prerollMs`
  // before the clip: an MP3 frame can need the data of the frames before it, so the first frames
  // after a seek decode to nothing.
  ClipWalker(TrackSource& tracks, ClipSink& sink, uint8_t* packet, size_t capacity, uint32_t prerollMs = 0)
      : tracks_(tracks), sink_(sink), packet_(packet), capacity_(capacity), prerollMs_(prerollMs) {}

  // A new run from clip `clip` of `spine`, which starts with a seek.
  void start(const SpineClips& spine, uint32_t clip);
  // The spine after the current one, or null when the current one is the last.
  void setNext(const SpineClips* next);
  // The current spine is known and the one after it is not.
  bool wantsNext() const { return running_ && nextState_ == NextState::Unknown; }
  uint16_t spine() const { return cur_.spine; }

  Step step();

 private:
  enum class NextState : uint8_t { Unknown, Ready, Last };

  Step beginClip();
  Step stop();

  TrackSource& tracks_;
  ClipSink& sink_;
  uint8_t* packet_;
  size_t capacity_;
  uint32_t prerollMs_;

  bool running_ = false;
  SpineClips cur_;
  uint32_t index_ = 0;  // the clip being played, or the next one to start
  SpineClips next_;
  NextState nextState_ = NextState::Unknown;
  bool ended_ = false;  // runEnd was sent

  audiobook::TrackReader* reader_ = nullptr;
  int openTrack_ = -1;
  bool inClip_ = false;
  uint32_t clipIdNow_ = 0;
  uint32_t playUntilMs_ = CLIP_TO_END;
  Clip prev_;
  bool havePrev_ = false;
  uint16_t prevSpine_ = 0;
  bool prerolling_ = false;  // packets before audibleFromMs_ are preroll
  uint64_t audibleFromMs_ = 0;
  // The packet that ended the previous clip: the first of the next one when no seek comes between.
  bool held_ = false;
  size_t heldLength_ = 0;
  uint64_t heldStartMs_ = 0;
};

}  // namespace mediaoverlay
