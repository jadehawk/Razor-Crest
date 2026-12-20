#pragma once

// The reader side of read-aloud (CROSSPOINT_TTS): which feature reads the open book, and where reading
// stands. The voice speaks sentences fed from the chapter cache (ReadAloudReader.h); a book with its own
// narration plays that instead (ReadAlongReader.h). The view follows either one (PageFollower.h).
//
// The reading position is {chapter, offset} and does not depend on the page on screen. Page turns
// only move the view. A session starts at the displayed page. A view that leaves the unit being read
// stops following until it lands there again or the user asks to go back. Reading goes on while another
// screen covers the page; the view catches up when the page is shown again.
//
// Everything runs on the main loop, under the render lock the caller holds.

#if CROSSPOINT_TTS

#include <Epub.h>
#include <ReadAloudText.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "PageFollower.h"
#include "ReadAlongReader.h"
#include "ReadAloudNarration.h"
#include "ReadAloudReader.h"
#include "audio/ReadAloudSettings.h"

class GfxRenderer;

namespace readaloud {

// The follower is a private base: the feeders reach it through the reference they are given, and the
// activity only through the calls named here.
class FeatureReader : private PageFollower {
 public:
  using PageFollower::Action;
  using PageFollower::Context;

  FeatureReader() : aloud_(*this), along_(*this, narration_) {}

  using PageFollower::active;
  using PageFollower::addHighlightRepaints;
  using PageFollower::countHighlightRepaint;
  using PageFollower::following;
  using PageFollower::highlight;
  using PageFollower::noteShown;
  using PageFollower::oweHighlightClean;
  using PageFollower::resumeFollowing;
  using PageFollower::settleShade;
  using PageFollower::shadeOwed;
  using PageFollower::shadeTarget;
  using PageFollower::shownUnit;
  using PageFollower::stopFollowing;
  using PageFollower::takeHighlightRepaints;

  // The last prepare() was for the book's narration, not the voice.
  bool narrated() const { return prepared_ == Feature::Narration; }
  Feature feature() const { return prepared_; }
  // The feature a start that names none uses (the control center's Play): readaloud::defaultFeature() for
  // this book. Reads the package once per book.
  Feature chooseFeature(const Epub& epub);
  // The highlight style of the last prepare()'s feature.
  HighlightStyle highlightStyle() const;
  // The narration of `epub`, read once per book.
  const NarrationInfo& narrationInfo(const Epub& epub) { return narration_.inspect(epub); }
  VoiceId voice() const { return aloud_.voice(); }
  // The session's speed, into audiobook::PLAYBACK_SPEEDS. Like voice(), it stays after the session ends.
  uint8_t speedIndex() const { return speedIndex_; }

  // Readies `feature`: the book's narration, which must play, or the voice for `epub` and the saved
  // choices, whose files it checks. `sampleWords` are the words of the displayed page, for choosing the
  // language of an untagged book.
  Error prepare(const Epub& epub, const std::vector<Word>& sampleWords, Feature feature);
  // Copies the English word list into flash with a progress popup drawn straight onto the frame. It
  // blocks the loop for about 20 s: the caller holds the render lock for it.
  // Claims the speaker for the last prepare()'s feature (a playing audiobook stops) and opens the audio
  // bus. Called without the render lock, before start().
  void takeSpeaker();
  // Opens a session with the feature of the last prepare(). It reads from `offset` in chapter
  // `spine`, not before page `minPage` of it. The view is what is on screen now.
  Error start(const std::shared_ptr<Epub>& epub, GfxRenderer& renderer, const Context& view, uint16_t spine,
              uint32_t offset, int minPage);
  // Ends the reading; the session (READ_ALOUD) stops too.
  void stop();

  // One loop pass: the external stop, the view check, the unit now playing, the feeder.
  Action tick(const Context& view);

  // The reading position: the unit being read, or the next one queued.
  bool readingPosition(uint16_t& spine, uint32_t& offset) const;
  // Reading goes on at the start of this paragraph or the one before (back), or the next one. The
  // voice stays loaded and a paused session stays paused. False when there is nowhere to go.
  bool skipParagraph(const Context& view, bool forward);

  // The text of a popup for a failed start or an unexpected stop.
  static std::string errorText(Error error, VoiceId voice);
  // The note that the voice could not keep up at the session's speed, so some sentences were not highlighted.
  std::string voiceNoteText() const;

 private:
  void finish();

  NarrationBook narration_;
  Feature prepared_ = Feature::Voice;
  uint8_t speedIndex_ = Config{}.speedIndex;
  bool started_ = false;  // a session started in this book: chooseFeature() keeps its feature
  Feature lastStarted_ = Feature::Voice;
  ReadAloudReader aloud_;
  ReadAlongReader along_;
};

}  // namespace readaloud

#endif
