#pragma once

// The one audio card the control center shows, chosen once when it opens so its layout does not change
// while it is up.

#include <cstdint>

namespace audiocore {

enum class NowPlayingCard : uint8_t { Audiobook, ReadAloud };

// What is open when the control center opens.
struct NowPlayingFacts {
  bool readAloudSession = false;  // a read-aloud session is open: the voice or the book's narration
  bool audiobookOpen = false;     // playing or paused: an open audiobook holds the speaker
  bool readerOpen = false;        // an EPUB book that can be read aloud is open, also under the control center
};

// The feature that holds the speaker shows its card: an open read-aloud session, else an open audiobook,
// also a paused one. With neither, an open EPUB book shows the read-aloud card; else the audiobook card
// (the latest audiobook, or the file browser). So the read-aloud card's Play never stops an audiobook.
constexpr NowPlayingCard nowPlayingCard(const NowPlayingFacts& facts) {
  if (facts.readAloudSession) return NowPlayingCard::ReadAloud;
  if (facts.audiobookOpen) return NowPlayingCard::Audiobook;
  if (facts.readerOpen) return NowPlayingCard::ReadAloud;
  return NowPlayingCard::Audiobook;
}

}  // namespace audiocore
