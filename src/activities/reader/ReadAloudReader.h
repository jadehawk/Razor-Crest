#pragma once

// The voice's side of the reader (CROSSPOINT_TTS): which sentences are queued. A session feeds whole
// sentences to the voice (ReadAloudService) from the chapter cache, from the displayed page on, and tells
// the page follower (PageFollower.h) which one is spoken. Its text tools also find where a paragraph skip
// goes, for the narration too (FeatureReader::skipParagraph): a change to them moves the narration's skips.
//
// Everything runs on the main loop, under the render lock the caller holds.

#if CROSSPOINT_TTS

#include <Epub.h>
#include <Epub/ReaderRenderSpec.h>
#include <Epub/Section.h>
#include <ReadAloudText.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "PageFollower.h"
#include "audio/ReadAloudService.h"
#include "audio/ReadAloudSettings.h"

class GfxRenderer;

namespace readaloud {

class ReadAloudReader {
 public:
  using Context = PageFollower::Context;
  using Action = PageFollower::Action;

  explicit ReadAloudReader(PageFollower& follower) : follower_(follower) {}

  VoiceId voice() const { return voice_; }
  // Picks the voice for `epub` and the saved choices, and checks its files. `sampleWords` are the words of
  // the displayed page, for choosing the language of an untagged book.
  Error prepare(const Epub& epub, const std::vector<Word>& sampleWords, uint8_t speedIndex);
  // Opens a session with the voice of the last prepare().
  Error startSession() { return READ_ALOUD_VOICE.start(config_); }
  // A session starts: reading goes from `offset` in chapter `spine`, not before page `minPage` of it.
  // Before a narration session too, whose paragraph skips use the text tools.
  void begin(const std::shared_ptr<Epub>& epub, GfxRenderer& renderer, uint16_t spine, uint32_t offset, int minPage);
  void finish();

  // One loop pass of a voice session: the sentence now speaking, and the feeder. At the end of the book it
  // stops the session and sets action.stopped.
  void tick(const Context& view, Action& action);
  // Before the first sentence plays: the oldest one queued, or where the next words come from.
  bool position(uint16_t& spine, uint32_t& offset) const;
  // Where a paragraph skip from `from` in chapter `spine` goes: `target`, not before page `minPage` of its
  // chapter. False when there is nowhere to go.
  bool skipTarget(const Context& view, bool forward, uint16_t spine, uint32_t from, uint32_t& target, int& minPage);
  // Reading goes on at `offset` in chapter `spine`, not before page `minPage` of it.
  bool jumpTo(uint16_t spine, uint32_t offset, int minPage);

 private:
  using Meta = PageFollower::Meta;
  enum class Feed : uint8_t { Queued, Wait, ChapterDone, Failed };

  Feed feedOnce(const Context& view, Action& action, int room);
  Feed feedFrom(Section& section, bool complete, bool displayed, int room, Action& action);
  // Opens the cache of `spine` in the displayed layout, remembering a miss for a while.
  bool openCached(Section& section, int spine, const ReaderRenderSpec& spec);
  void setPageMin(int page);
  bool advanceChapter(const Context& view, Action& action);
  bool enqueueSentence(const Utterance& sentence, int page);
  bool enqueueSilence(uint32_t offset, int page);
  void remember(const Meta& meta);
  const Meta* find(uint32_t id) const;

  static constexpr size_t META_RING = 16;
  static constexpr int MAX_QUEUED = 3;
  static constexpr int MAX_FEED_PAGES = 4;
  static constexpr int MAX_SKIP_PAGES = 4;  // pages searched for a paragraph start
  static constexpr uint16_t MAX_CODEPOINTS = 400;
  static constexpr uint16_t SILENT_PAGE_MS = 1500;

  PageFollower& follower_;
  std::shared_ptr<Epub> epub_;
  GfxRenderer* renderer_ = nullptr;
  VoiceId voice_ = VoiceId::Emma;
  Config config_;
  // After a start or a skip the first sentence queued stands in as playing, so the highlight shows
  // it while the voice loads or the session is paused.
  bool jumped_ = false;
  bool endOfBook_ = false;
  uint32_t nextId_ = 1;

  // Where the next words come from.
  uint16_t cursorSpine_ = 0;
  uint32_t cursorOffset_ = 0;
  int cursorPageMin_ = 0;          // never read pages before this one in the cursor chapter
  uint32_t cursorPageLayout_ = 0;  // the layout cursorPageMin_ counts pages in; another layout drops it

  // A chapter cache that was not there: not opened again for MISS_RETRY_MS in the same layout.
  int missSpine_ = -1;
  uint32_t missLayout_ = 0;
  unsigned long missMs_ = 0;
  uint8_t failedLoads_ = 0;   // consecutive failed loads of one page
  bool feedWaiting_ = false;  // the last feed had to wait; retried after FEED_RETRY_MS
  unsigned long feedWaitMs_ = 0;

  Meta ring_[META_RING];
  size_t ringCount_ = 0;
  size_t ringNext_ = 0;
  uint32_t lastPlayingId_ = 0;
  int loggedWaitSpine_ = -1;
  int loggedFailedSpine_ = -1;
  int loggedFailedPage_ = -1;

  std::vector<Word> words_;
  std::vector<Utterance> sentences_;
};

}  // namespace readaloud

#endif
