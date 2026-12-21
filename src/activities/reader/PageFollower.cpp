#include "PageFollower.h"

#if CROSSPOINT_TTS

#include <Logging.h>
#include <ReadAloudText.h>

namespace readaloud {
namespace {

bool known(const uint32_t offset) { return offset != UNKNOWN_OFFSET; }

}  // namespace

uint64_t PageFollower::shadeTarget() const {
  if (!active_) return audiocore::NO_UNIT;
  const Playing playing = READ_ALOUD.playing();
  const uint64_t target = audiocore::shadeTarget({playing.valid, playing.gen, playing.id, generation_, movedTo_});
  // A valid visual lookahead was already accepted by the reader on this page.
  if (previewed_ && playing.valid && playing.gen == generation_ && movedTo_ != audiocore::NO_UNIT &&
      static_cast<uint32_t>(movedTo_ >> 32) == generation_ && movedTo_ > target) return movedTo_;
  return target;
}

uint16_t PageFollower::takeHighlightRepaints() {
  const uint16_t count = highlightRepaints_;
  highlightRepaints_ = 0;
  return count;
}

void PageFollower::resumeFollowing(const int spine, const int page) {
  following_ = true;
  followSpine_ = spine;
  followPage_ = page;
  checkedSpine_ = checkedPage_ = -1;
}

// ---------------------------------------------------------------------------
// For the feeders

void PageFollower::startFollowing(const Context& view, const uint32_t generation) {
  active_ = true;
  following_ = true;
  followPending_ = false;
  paused_ = false;
  generation_ = generation;
  layout_ = readerRenderSpecSignature(view.spec);
  relayoutPending_ = false;
  havePlaying_ = false;
  highlight_ = {};
  previewed_ = false;
  movedTo_ = audiocore::NO_UNIT;
  settled_ = audiocore::NO_UNIT;
  shown_ = audiocore::NO_UNIT;  // unit ids start again with each session
  followSpine_ = view.spine;
  followPage_ = view.page;
  checkedSpine_ = checkedPage_ = -1;
  highlightRepaints_ = 0;
}

void PageFollower::endFollowing() {
  active_ = false;
  highlight_ = {};
  havePlaying_ = false;
}

void PageFollower::newGeneration(const uint32_t generation) {
  generation_ = generation;
  previewed_ = false;
  movedTo_ = audiocore::NO_UNIT;  // until the first unit of the new generation
  followPending_ = false;         // a turn that waited was for the old generation's unit
}

void PageFollower::adoptLayout(const Context& view) {
  if (view.spec.viewportWidth > 0) {
    const uint32_t layout = readerRenderSpecSignature(view.spec);
    if (layout != layout_) relayoutPending_ = true;
    layout_ = layout;
  }
  // A new layout (font, margins, orientation) renumbers the pages; the reader keeps the place,
  // so the page it shows once rebuilt is the follower's page, not the user browsing away.
  if (relayoutPending_ && view.section) {
    relayoutPending_ = false;
    if (following_) {
      followSpine_ = view.spine;
      followPage_ = view.page;
    }
  }
}

void PageFollower::checkView(const Context& view, Action& action) {
  // Paused from anywhere (the power button, the control center, the unattended limit): the page
  // that took the highlight repaints rests now, so it gets cleaned.
  const bool paused = READ_ALOUD.isPaused();
  if (paused && !paused_) action.clean = takeHighlightRepaints() > 0;
  paused_ = paused;

  // The user moved the view away from the speech: reading goes on, the view stays.
  if (following_ && view.section) {
    if (followSpine_ == view.spine && followPage_ < 0) {
      followPage_ = view.page;  // after a jump to another chapter: the page it landed on
    } else if (followSpine_ != view.spine || followPage_ != view.page) {
      following_ = false;
      LOG_INF("TTS", "The view moved to chapter %d page %d: not following", view.spine, view.page);
    }
  }
  resumeIfShowing(view);

  // A turn that waited for the chapter to be loaded again, for the page to be shown again, or for memory.
  if (followPending_ && following_ && havePlaying_ && view.section && !view.covered && !view.displayHeld) {
    followTo(playing_, view, action);
  }
}

void PageFollower::showPlaying(const Meta& meta, const Context& view, Action& action, bool preview) {
  previewed_ = preview;
  playing_ = meta;
  havePlaying_ = true;
  const Highlight before = highlight_;
  const uint64_t unit = audiocore::unitKey(generation_, meta.id);
  movedTo_ = unit;
  if (meta.silence || !known(meta.start) || !known(meta.end)) {
    highlight_ = Highlight{};
    settled_ = unit;
  } else {
    highlight_ = Highlight{true, meta.spine, meta.start, meta.end, unit};
  }
  if (following_) {
    if (view.covered || view.displayHeld) {
      followPending_ = true;  // the page turns once it is shown again, or memory allows
    } else {
      followTo(playing_, view, action);
    }
  } else {
    checkedSpine_ = checkedPage_ = -1;
    resumeIfShowing(view);
  }
  if (action.show == Action::Show::Keep) {
    action.repaintHighlight =
        action.repaintHighlight || (before.valid && touchesPage(before.spine, before.start, before.end, view)) ||
        (highlight_.valid && touchesPage(highlight_.spine, highlight_.start, highlight_.end, view));
  }
}

void PageFollower::moveSilently(const Meta& meta) {
  previewed_ = false;
  playing_ = meta;
  havePlaying_ = true;
  movedTo_ = settled_ = audiocore::unitKey(generation_, meta.id);
}

void PageFollower::showChapter(const int spine, Action& action) {
  action.show = Action::Show::Spine;
  action.spine = static_cast<uint16_t>(spine);
  action.offset = 0;
  followSpine_ = spine;
  followPage_ = -1;
}

// ---------------------------------------------------------------------------
// View helpers

int PageFollower::pageOf(const Meta& meta, const Context& view) const {
  if (meta.silence && meta.pageHint >= 0) return meta.pageHint;
  if (!view.section || !known(meta.start)) return -1;
  const auto page = view.section->getPageForVisibleTextOffset(meta.start);
  return page ? static_cast<int>(*page) : -1;
}

bool PageFollower::touchesPage(const uint16_t spine, const uint32_t start, const uint32_t end,
                               const Context& view) const {
  if (!view.section || view.page < 0 || spine != view.spine || !known(start) || !known(end)) return false;
  const uint32_t pageStart = view.section->getVisibleTextOffsetForPage(static_cast<uint16_t>(view.page)).value_or(0);
  const uint32_t pageEnd =
      view.section->getVisibleTextOffsetForPage(static_cast<uint16_t>(view.page + 1)).value_or(UINT32_MAX);
  return start < pageEnd && end > pageStart;
}

// Following: the view goes to the page of the sentence that starts now.
void PageFollower::followTo(const Meta& meta, const Context& view, Action& action) {
  followPending_ = false;
  if (meta.spine != view.spine) {
    action.show = Action::Show::Spine;
    action.spine = meta.spine;
    action.offset = known(meta.start) ? meta.start : 0;
    followSpine_ = meta.spine;
    followPage_ = -1;
  } else if (!view.section) {
    // The chapter is being loaded again: turn when it is there. Until then whatever page it shows
    // is the follower's page, not a move by the user.
    followPending_ = true;
    followSpine_ = view.spine;
    followPage_ = -1;
  } else {
    const int page = pageOf(meta, view);
    if (page >= 0 && page != view.page) {
      action.show = Action::Show::Page;
      action.page = page;
      followPage_ = page;
    }
  }
}

// Not following: the view may have come to the page of the sentence being spoken.
void PageFollower::resumeIfShowing(const Context& view) {
  if (following_ || !havePlaying_ || !view.section) return;
  if (view.spine == checkedSpine_ && view.page == checkedPage_) return;
  checkedSpine_ = view.spine;
  checkedPage_ = view.page;
  // A sentence that runs over the page end is visible on both pages.
  const bool showing = playing_.spine == view.spine &&
                       (pageOf(playing_, view) == view.page ||
                        (!playing_.silence && touchesPage(playing_.spine, playing_.start, playing_.end, view)));
  if (showing) {
    LOG_INF("TTS", "The view is on the spoken sentence again: following");
    resumeFollowing(view.spine, view.page);
  }
}

}  // namespace readaloud

#endif
