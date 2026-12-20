#pragma once

// The narration's side of the reader (CROSSPOINT_TTS): a book with its own narration (ReadAloudNarration.h)
// plays that instead of a voice. Its engine (ReadAlongService) walks the clips of whole chapters; this
// tells the page follower (PageFollower.h) which clip plays, mapped to its sentence, and hands the engine
// the next chapter's clips when asked.
//
// Everything runs on the main loop, under the render lock the caller holds.

#if CROSSPOINT_TTS

#include <Epub.h>

#include <cstdint>
#include <memory>
#include <vector>

#include "PageFollower.h"
#include "ReadAloudNarration.h"
#include "audio/ReadAlongService.h"

namespace readaloud {

class ReadAlongReader {
 public:
  using Context = PageFollower::Context;
  using Action = PageFollower::Action;

  ReadAlongReader(PageFollower& follower, NarrationBook& narration) : follower_(follower), narration_(narration) {}

  // Opens a session with the narration of `epub`, at `speedIndex`.
  Error startSession(const Epub& epub, uint8_t speedIndex);
  // A session starts: reading goes from `offset` in chapter `spine`. Before a voice session too.
  void begin(const std::shared_ptr<Epub>& epub, uint16_t spine, uint32_t offset);
  void finish();

  // One loop pass of a narration session: the clip now playing, the next chapter asked for, and the end.
  // When the last clip was heard or the narration failed, it stops the session and sets action.stopped.
  void tick(const Context& view, Action& action);
  // Before the first clip plays: where the last run started.
  bool position(uint16_t& spine, uint32_t& offset) const;
  // A new run from the clip at `offset` of `spine`, or from the next narrated chapter. False when
  // no narration is left.
  bool narrateFrom(uint16_t spine, uint32_t offset);

 private:
  using Meta = PageFollower::Meta;

  NarrationSpinePtr heldSpine(int spine) const;
  static Meta clipMeta(const NarrationSpine& spine, uint32_t clip);

  PageFollower& follower_;
  NarrationBook& narration_;
  std::shared_ptr<Epub> epub_;
  // After a start or a skip the first clip stands in as playing, so the highlight shows it while the
  // output comes up or the session is paused.
  bool jumped_ = false;
  uint32_t lastPlayingId_ = 0;
  // Where the last run started: the start's position until a run starts.
  uint16_t cursorSpine_ = 0;
  uint32_t cursorOffset_ = 0;
  // The chapters the narration may still play: the one playing up to the last one queued.
  std::vector<NarrationSpinePtr> held_;
  int32_t answeredAfter_ = -1;  // the service's last request for a next chapter, answered
  int32_t nextSearch_ = -1;     // the chapter to try next for that request; -1 when none is open
  Meta jumpMeta_;               // the first clip of a start or a skip
};

}  // namespace readaloud

#endif
