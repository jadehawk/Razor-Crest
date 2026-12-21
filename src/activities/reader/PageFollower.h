#pragma once

// How the view follows the unit being read aloud (CROSSPOINT_TTS): a sentence of the voice or a clip of
// the narration. It keeps the highlight, turns the page when the next unit starts on another page, stops
// following when the user moves the view away and follows again when the view lands back on it, and says
// which unit's highlight the page owes.
//
// The feeders (the voice's sentences, the narration's clips) tell it which unit plays; it does not know
// where the units come from.
//
// Everything runs on the main loop, under the render lock the caller holds, except noteShown(): the
// render task's.

#if CROSSPOINT_TTS

#include <Epub/ReaderRenderSpec.h>
#include <Epub/Section.h>
#include <ShadeOwed.h>

#include <atomic>
#include <cstdint>

#include "audio/ReadAloudSession.h"

namespace readaloud {

class PageFollower {
 public:
  // What the reader shows while a tick runs.
  struct Context {
    Section* section = nullptr;  // the displayed chapter, if it is loaded
    int spine = 0;               // the displayed chapter's index
    int page = -1;               // section->currentPage, or -1 without a section
    ReaderRenderSpec spec;       // the layout of the displayed chapter, for a chapter that is not shown
    bool covered = false;        // another screen or the toolbar is over the page: the view must not move
    bool displayHeld = false;    // too little memory to move the view now: it moves later, to the unit read then
  };

  // The sentence being spoken, in chapter offsets. Words that overlap [start, end) are marked.
  struct Highlight {
    bool valid = false;
    uint16_t spine = 0;
    uint32_t start = 0;
    uint32_t end = 0;
    uint64_t unit = audiocore::NO_UNIT;  // the sentence or clip it marks (audiocore::unitKey)
  };

  // What the reader must do after a tick; it holds the render lock.
  struct Action {
    enum class Show : uint8_t { Keep, Page, Spine };
    Show show = Show::Keep;         // follow the speech: another page of this chapter, or another chapter
    int page = 0;                   // Show::Page
    uint16_t spine = 0;             // Show::Spine
    uint32_t offset = 0;            // Show::Spine
    bool repaintHighlight = false;  // the highlight moved on the displayed page
    bool jumped = false;            // a start or a skip moved it: show it at once
    bool extendBuild = false;       // the displayed chapter is a partial cache that must grow
    bool stopped = false;           // the session ended: clear the highlight and repaint
    bool clean = false;             // the speech went quiet after highlight repaints: clean the panel
    Error error = Error::None;      // why, when it was not on purpose
  };

  // A unit queued or playing, in chapter offsets.
  struct Meta {
    uint32_t id = 0;
    uint16_t spine = 0;
    uint32_t start = 0;
    uint32_t end = 0;
    int pageHint = -1;  // layout at queue time; only for a silent page
    bool silence = false;
  };

  bool active() const { return active_; }
  bool following() const { return following_; }
  // The view stays where the user put it (a restart after a settings change while browsing).
  void stopFollowing() { following_ = false; }
  const Highlight& highlight() const { return highlight_; }
  // The unit whose highlight the page owes (audiocore::shadeTarget), or audiocore::NO_UNIT.
  uint64_t shadeTarget() const;
  // The target was not the highlight of the last page paint, and is not a unit that needs none.
  bool shadeOwed() const { return audiocore::shadeOwed(shadeTarget(), shown_.load(), settled_); }
  // The unit the reader moved to last needs no highlight: the readiness wait, a picture page or the style Off.
  void settleShade() {
    if (movedTo_ != audiocore::NO_UNIT) settled_ = movedTo_;
  }
  // Render task, under the render lock: a page paint drew with `unit` as the highlight. Whether its words were
  // on that page or not, the page now shows what there is to show of it.
  void noteShown(const uint64_t unit) const { shown_ = unit; }
  // The highlight of the last page paint, for the log.
  uint64_t shownUnit() const { return shown_.load(); }
  // The view moves to the reading position and following starts again. The caller shows it.
  void resumeFollowing(int spine, int page);
  // The sentence highlight is repainted this many times on one page; read and cleared at a turn.
  uint16_t takeHighlightRepaints();
  void countHighlightRepaint() { ++highlightRepaints_; }
  // A highlight move the screen did not show: the page owes the clean a pause or stop gives it,
  // without counting toward the cleanup after many repaints.
  void oweHighlightClean() {
    if (highlightRepaints_ == 0) highlightRepaints_ = 1;
  }
  // A restart on the same page keeps the count the page has taken.
  void addHighlightRepaints(const uint16_t count) { highlightRepaints_ += count; }

  // --- for FeatureReader and the feeders ---
  // A session starts with `view` on screen; its units are of `generation`.
  void startFollowing(const Context& view, uint32_t generation);
  void endFollowing();
  // The units are of `generation` now; the reader has not moved to one of them yet.
  void newGeneration(uint32_t generation);
  uint32_t generation() const { return generation_; }
  // The displayed layout's signature, set each tick.
  uint32_t layout() const { return layout_; }
  // The unit playing, once the reader moved to one.
  bool hasPlaying() const { return havePlaying_; }
  const Meta& playing() const { return playing_; }
  // Tick, before the session check: a new layout renumbers the pages.
  void adoptLayout(const Context& view);
  // Tick, with a session: a pause cleans the page, the view moving away stops following, and a turn that
  // waited is made.
  void checkView(const Context& view, Action& action);
  // `meta` plays now: the highlight and the view move to it.
  void showPlaying(const Meta& meta, const Context& view, Action& action, bool preview = false);
  // `meta` plays now and has no highlight: the highlight stays on the unit before; the position moves on.
  void moveSilently(const Meta& meta);
  // Following, the view goes to chapter `spine` so it builds.
  void showChapter(int spine, Action& action);

 private:
  int pageOf(const Meta& meta, const Context& view) const;
  bool touchesPage(uint16_t spine, uint32_t start, uint32_t end, const Context& view) const;
  void followTo(const Meta& meta, const Context& view, Action& action);
  void resumeIfShowing(const Context& view);

  bool active_ = false;
  bool following_ = true;
  // A turn is owed: the chapter was not loaded, or the page was covered, when the sentence began.
  bool followPending_ = false;
  bool paused_ = false;           // the session was paused at the last tick
  uint32_t layout_ = 0;           // the displayed layout's signature, set each tick
  bool relayoutPending_ = false;  // the layout changed; the follower adopts the rebuilt page
  uint32_t generation_ = 0;
  Meta playing_;
  bool havePlaying_ = false;
  bool previewed_ = false;
  Highlight highlight_;
  uint64_t movedTo_ = audiocore::NO_UNIT;                    // the unit of generation_ the reader moved to last
  uint64_t settled_ = audiocore::NO_UNIT;                    // the last unit that needs no highlight
  mutable std::atomic<uint64_t> shown_{audiocore::NO_UNIT};  // render task writes (noteShown), loop task reads

  // The last page the follower showed, and the last view checked for a way back to the speech.
  int followSpine_ = -1;
  int followPage_ = -1;
  int checkedSpine_ = -1;
  int checkedPage_ = -1;
  uint16_t highlightRepaints_ = 0;
};

}  // namespace readaloud

#endif
