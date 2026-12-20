#pragma once
// Which sentence or clip highlight the reader's page owes. Pure: the reader feeds it, the host tests every case
// in which no highlight is owed.
#include <cstdint>

namespace audiocore {

// A unit of a read-aloud session (a sentence or a clip) as one value; NO_UNIT is none.
inline constexpr uint64_t NO_UNIT = UINT64_MAX;
constexpr uint64_t unitKey(const uint32_t gen, const uint32_t id) { return (static_cast<uint64_t>(gen) << 32) | id; }

struct ShadeUnits {
  bool playing = false;  // the output has published a unit
  uint32_t playingGen = 0;
  uint32_t playingId = 0;
  uint32_t readerGen = 0;         // the generation the reader asked for last (a start or a skip)
  uint64_t readerUnit = NO_UNIT;  // the unit of that generation the reader moved to, or NO_UNIT
};

// The unit whose highlight is owed: the one read now. Before the sound, and right after a skip while the unit
// from before it still counts as read, the one the reader moved to. A generation newer than the reader's is a
// unit it does not know of: still owed, so a watch sees it.
constexpr uint64_t shadeTarget(const ShadeUnits& u) {
  if (u.playing && static_cast<int32_t>(u.playingGen - u.readerGen) >= 0) return unitKey(u.playingGen, u.playingId);
  return u.readerUnit;
}

// `shown`: the unit that was the highlight when the page was last painted. `settled`: the last unit that needs
// none (a silence, unknown offsets, the readiness wait, a picture page, the style Off).
constexpr bool shadeOwed(const uint64_t target, const uint64_t shown, const uint64_t settled) {
  return target != NO_UNIT && target != shown && target != settled;
}

// What the reader shows, for whether a highlight can be owed on it at all.
struct ShadeView {
  bool covered = false;   // another screen or the toolbar is over the page
  bool following = true;  // the view follows the speech
  bool paused = false;    // the session is paused
  bool starting = false;  // the session waits for its output, voice or narration
};

// No highlight need follow on this view.
constexpr bool shadeExempt(const ShadeView& v) { return v.covered || !v.following || v.paused || v.starting; }

// A start's sound, ready and held, may begin: the page cannot show a highlight (covered, browsed away), or the
// reader has moved to a unit that the page has shown or that needs none. Before the reader has a unit, it waits.
constexpr bool firstSoundFree(const ShadeView& v, const uint64_t target, const bool owed) {
  if (v.covered || !v.following) return true;
  return target != NO_UNIT && !owed;
}

}  // namespace audiocore
