#include "ReadAloudReader.h"

#if CROSSPOINT_TTS

#include <Arduino.h>
#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>
#include <Txt.h>

#include <algorithm>
#include <cstdio>
#include <optional>

#include "CrossPointSettings.h"
#include "ReadAloudPageWords.h"
#include "audio/AudioOwner.h"
#include "components/UITheme.h"

namespace readaloud {
namespace {

constexpr size_t SAMPLE_BYTES = 3000;  // enough text to tell the language of a page
constexpr uint8_t MAX_FAILED_LOADS = 3;
constexpr unsigned long MISS_RETRY_MS = 1000;
constexpr unsigned long FEED_RETRY_MS = 250;

bool known(const uint32_t offset) { return offset != UNKNOWN_OFFSET; }

const char* voiceName(const Voice voice) { return voice == Voice::Vi ? "vi" : voice == Voice::En ? "en" : "unknown"; }

// The words of the page, up to SAMPLE_BYTES of text, for language detection.
std::string sampleText(const std::vector<Word>& words) {
  std::string text;
  for (const Word& word : words) {
    if (word.flags & SKIP) continue;
    if (text.size() >= SAMPLE_BYTES) break;
    text += word.text;
    text += ' ';
  }
  return text;
}

// The language to speak: the book's tag when it has a usable one, else the page text.
Voice chooseLanguage(const Epub& epub, const std::vector<Word>& sampleWords) {
  const Voice tag = voiceForTag(epub.getLanguage());
  const Voice text = detectFromText(sampleText(sampleWords));
  Voice chosen = tag;
  // TXT and Markdown books always carry the tag "en", and a book may be tagged wrongly.
  if (tag == Voice::Unknown || Txt::isTxtOrMd(epub.getPath())) {
    chosen = text == Voice::Unknown ? Voice::En : text;
  } else if (tag == Voice::En && text == Voice::Vi) {
    chosen = Voice::Vi;
  }
  LOG_INF("TTS", "Language: book tag '%s' (%s), page text %s, speaking %s", epub.getLanguage().c_str(), voiceName(tag),
          voiceName(text), voiceName(chosen));
  return chosen;
}

VoiceId pickVoice(const VoiceChoice choice, const VoiceSize size, const Voice language) {
  const bool small = size == VoiceSize::S;
  switch (choice) {
    case VoiceChoice::English:
      return small ? VoiceId::EnS : VoiceId::EnM;
    case VoiceChoice::Vietnamese:
      return small ? VoiceId::ViS : VoiceId::ViM;
    case VoiceChoice::VietnameseEnglish:
      return small ? VoiceId::ViEnS : VoiceId::ViEnM;
    case VoiceChoice::Auto:
      break;
  }
  if (language == Voice::Vi) return small ? VoiceId::ViS : VoiceId::ViM;
  return small ? VoiceId::EnS : VoiceId::EnM;
}

}  // namespace

Error ReadAloudReader::prepare(const Epub& epub, const std::vector<Word>& sampleWords, const uint8_t speedIndex) {
  const ReadAloudSettings& settings = SETTINGS.readAloud;
  config_.speedIndex = speedIndex;
  const Voice language = settings.voiceChoice == VoiceChoice::Auto ? chooseLanguage(epub, sampleWords) : Voice::Unknown;
  voice_ = pickVoice(settings.voiceChoice, settings.size, language);
  config_.voice = voice_;
  config_.method = settings.method;
  config_.cores = settings.cores;
  const Error error = READ_ALOUD_VOICE.prepare(config_);
  if (error != Error::None) LOG_ERR("TTS", "Read aloud is not ready: error %u", static_cast<unsigned>(error));
  return error;
}


void ReadAloudReader::begin(const std::shared_ptr<Epub>& epub, GfxRenderer& renderer, const uint16_t spine,
                            const uint32_t offset, const int minPage) {
  epub_ = epub;
  renderer_ = &renderer;
  jumped_ = true;
  endOfBook_ = false;
  cursorSpine_ = spine;
  cursorOffset_ = offset;
  setPageMin(std::max(0, minPage));
  missSpine_ = -1;
  failedLoads_ = 0;
  feedWaiting_ = false;
  ringCount_ = ringNext_ = 0;
  lastPlayingId_ = 0;
  loggedWaitSpine_ = -1;
  loggedFailedPage_ = -1;
}

void ReadAloudReader::finish() {
  jumped_ = false;
  ringCount_ = ringNext_ = 0;
  endOfBook_ = false;
  epub_.reset();
  renderer_ = nullptr;
  std::vector<Word>().swap(words_);
  std::vector<Utterance>().swap(sentences_);
}

// ---------------------------------------------------------------------------
// Reading position

bool ReadAloudReader::position(uint16_t& spine, uint32_t& offset) const {
  if (ringCount_ > 0) {
    const Meta& oldest = ring_[(ringNext_ + META_RING - ringCount_) % META_RING];
    spine = oldest.spine;
    offset = oldest.start;
    return known(offset);
  }
  spine = cursorSpine_;
  offset = cursorOffset_;
  return true;
}

const ReadAloudReader::Meta* ReadAloudReader::find(const uint32_t id) const {
  for (size_t i = 0; i < ringCount_; ++i) {
    const Meta& meta = ring_[i];
    if (meta.id == id) return &meta;
  }
  return nullptr;
}

void ReadAloudReader::remember(const Meta& meta) {
  ring_[ringNext_] = meta;
  ringNext_ = (ringNext_ + 1) % META_RING;
  ringCount_ = std::min(ringCount_ + 1, META_RING);
}

// ---------------------------------------------------------------------------
// Tick

void ReadAloudReader::tick(const Context& view, Action& action) {
  // The sentence that is being spoken now.
  const Playing playing = READ_ALOUD.playing();
  if (playing.valid && playing.gen == follower_.generation() && playing.id != lastPlayingId_) {
    lastPlayingId_ = playing.id;
    if (const Meta* meta = find(playing.id)) follower_.showPlaying(*meta, view, action);
  }

  // The sentences after it.
  if (endOfBook_) {
    if (READ_ALOUD.outstanding() == 0) {
      LOG_INF("TTS", "End of the book");
      READ_ALOUD.stop();
      action.stopped = true;
      action.clean = follower_.takeHighlightRepaints() > 0;
    }
    return;
  }
  // A feed that had to wait (page not built, sentence runs on) loads pages from the card: not
  // again every frame.
  if (feedWaiting_ && millis() - feedWaitMs_ < FEED_RETRY_MS) return;
  feedWaiting_ = false;
  for (int pass = 0; pass < 4 && action.show != Action::Show::Spine; ++pass) {
    const int room = MAX_QUEUED - READ_ALOUD.outstanding();
    if (room <= 0) break;
    const Feed fed = feedOnce(view, action, room);
    if (fed == Feed::Queued) continue;
    if (fed == Feed::ChapterDone && advanceChapter(view, action)) continue;
    // Waiting for a page, a build or the next chapter's cache: back off.
    if (!endOfBook_) {
      feedWaiting_ = true;
      feedWaitMs_ = millis();
    }
    break;
  }
  // After a start or a skip the highlight and the view move at once, also while paused.
  if (jumped_ && ringCount_ > 0) {
    jumped_ = false;
    const Meta first = ring_[(ringNext_ + META_RING - ringCount_) % META_RING];
    lastPlayingId_ = first.id;
    action.jumped = true;
    follower_.showPlaying(first, view, action);
  }
}

// ---------------------------------------------------------------------------
// Paragraph skip

bool ReadAloudReader::skipTarget(const Context& view, const bool forward, const uint16_t spine, const uint32_t from,
                                 uint32_t& target, int& minPage) {
  std::optional<Section> other;
  Section* section = view.section && view.spine == spine ? view.section : nullptr;
  if (!section) {
    // A zero viewport means the layout is not known: the cache would be taken for stale.
    other.emplace(epub_, spine, *renderer_);
    if (view.spec.viewportWidth == 0 || !openCached(*other, spine, view.spec)) {
      LOG_INF("TTS", "Skip: chapter %u is not built", static_cast<unsigned>(spine));
      return false;
    }
    section = &*other;
  }
  const int pageCount = section->pageCount;
  if (pageCount <= 0) return false;
  const auto holder = section->getPageForVisibleTextOffset(from);
  const int at = holder ? static_cast<int>(*holder) : pageCount - 1;
  const int first = forward ? at : std::max(0, at - (MAX_SKIP_PAGES - 1));
  const int last = forward ? std::min(pageCount - 1, at + (MAX_SKIP_PAGES - 1)) : at;
  words_.clear();
  for (int page = first; page <= last; ++page) {
    const auto loaded = section->loadPage(page);
    if (!loaded) {
      LOG_ERR("TTS", "Skip: could not load chapter %u page %d", static_cast<unsigned>(spine), page);
      return false;
    }
    collectPageWords(*loaded, words_);
  }
  sentences_.clear();
  uint32_t ids = 0;  // the sentences are only looked at
  splitUtterances(words_.data(), words_.size(), /*inputEndsChapter=*/true, MAX_CODEPOINTS, spine, ids, sentences_);
  target = paragraphSkipTarget(sentences_, from, forward);
  minPage = 0;
  if (!known(target)) {
    if (forward && last + 1 >= pageCount && !section->isBuilding() && !section->isPartial()) {
      // The chapter's last paragraph: past its last page, so the feeder goes on to the next chapter.
      if (spine + 1 >= epub_->getSpineItemsCount()) return false;
      target = from;
      for (const Word& word : words_) {
        if (known(word.end)) target = std::max(target, word.end);
      }
      minPage = pageCount;
    } else {
      // No paragraph start in reach: the first page looked at (back) or the last one (forward).
      target = section->getVisibleTextOffsetForPage(static_cast<uint16_t>(forward ? last : first)).value_or(0);
      if (forward && target <= from) return false;
    }
  }
  LOG_INF("TTS", "Skip %s: chapter %u offset %u -> %u", forward ? "forward" : "back", static_cast<unsigned>(spine),
          static_cast<unsigned>(from), static_cast<unsigned>(target));
  return true;
}

bool ReadAloudReader::jumpTo(const uint16_t spine, const uint32_t offset, const int minPage) {
  follower_.newGeneration(READ_ALOUD_VOICE.flush());
  cursorSpine_ = spine;
  cursorOffset_ = offset;
  setPageMin(minPage);
  endOfBook_ = false;
  feedWaiting_ = false;
  failedLoads_ = 0;
  missSpine_ = -1;
  ringCount_ = ringNext_ = 0;
  // The highlight stays until the first new sentence replaces it, so its repaint clears it.
  jumped_ = true;
  return true;
}

// ---------------------------------------------------------------------------
// Feeder

bool ReadAloudReader::enqueueSentence(const Utterance& sentence, const int page) {
  SpeechItem item;
  item.id = sentence.id;
  item.text = sentence.text.c_str();
  if (!READ_ALOUD_VOICE.enqueue(item)) return false;
  Meta meta;
  meta.id = sentence.id;
  meta.spine = sentence.spine;
  meta.start = sentence.start;
  meta.end = sentence.end;
  meta.pageHint = page;
  remember(meta);
  return true;
}

bool ReadAloudReader::enqueueSilence(const uint32_t offset, const int page) {
  SpeechItem item;
  item.id = nextId_;
  item.silenceMs = SILENT_PAGE_MS;
  if (!READ_ALOUD_VOICE.enqueue(item)) return false;
  Meta meta;
  meta.id = nextId_++;
  meta.spine = cursorSpine_;
  meta.start = meta.end = offset;
  meta.pageHint = page;
  meta.silence = true;
  remember(meta);
  return true;
}

ReadAloudReader::Feed ReadAloudReader::feedOnce(const Context& view, Action& action, const int room) {
  if (cursorSpine_ >= epub_->getSpineItemsCount()) {
    endOfBook_ = true;
    return Feed::Wait;
  }
  if (view.section && view.spine == cursorSpine_) {
    const bool complete = !view.section->isBuilding() && !view.section->isPartial();
    return feedFrom(*view.section, complete, /*displayed=*/true, room, action);
  }
  // Not the chapter on screen: read its cache without building it. A zero viewport means the
  // layout is not known yet, and a section file would be taken for stale and deleted.
  if (view.spec.viewportWidth == 0) return Feed::Wait;
  Section other(epub_, cursorSpine_, *renderer_);
  if (!openCached(other, cursorSpine_, view.spec)) {
    if (loggedWaitSpine_ != cursorSpine_) {
      loggedWaitSpine_ = cursorSpine_;
      LOG_INF("TTS", "Waiting: chapter %u is not built and is not on screen", static_cast<unsigned>(cursorSpine_));
    }
    return Feed::Wait;
  }
  return feedFrom(other, !other.isPartial(), /*displayed=*/false, room, action);
}

ReadAloudReader::Feed ReadAloudReader::feedFrom(Section& section, const bool complete, const bool displayed,
                                                const int room, Action& action) {
  const int pageCount = section.pageCount;
  if (pageCount <= 0) return complete ? Feed::ChapterDone : Feed::Wait;
  // Page numbers from another layout (a font or orientation change) mean nothing here.
  if (cursorPageLayout_ != follower_.layout()) cursorPageMin_ = 0;

  // The page that holds the cursor. An offset past the built pages starts at the last built one.
  const auto holder = section.getPageForVisibleTextOffset(cursorOffset_);
  int page = std::max(cursorPageMin_, holder ? static_cast<int>(*holder) : pageCount - 1);

  words_.clear();
  bool anyLeft = false;
  int examined = 0;
  for (; page < pageCount && examined < MAX_FEED_PAGES; ++page, ++examined) {
    const auto loaded = section.loadPage(page);
    if (!loaded) {
      if (loggedFailedSpine_ != cursorSpine_ || loggedFailedPage_ != page) {
        loggedFailedSpine_ = cursorSpine_;
        loggedFailedPage_ = page;
        LOG_ERR("TTS", "Could not load chapter %u page %d", static_cast<unsigned>(cursorSpine_), page);
      }
      if (++failedLoads_ >= MAX_FAILED_LOADS) {
        failedLoads_ = 0;
        LOG_ERR("TTS", "Skipping chapter %u page %d", static_cast<unsigned>(cursorSpine_), page);
        setPageMin(page + 1);
      }
      return Feed::Failed;
    }
    failedLoads_ = 0;
    const size_t first = words_.size();
    collectPageWords(*loaded, words_);
    // Words before the cursor were read already.
    bool spoken = false;
    size_t kept = first;
    for (size_t i = first; i < words_.size(); ++i) {
      const bool speakable = (words_[i].flags & SKIP) == 0;
      spoken = spoken || speakable;
      if (known(words_[i].end) && words_[i].end <= cursorOffset_) continue;
      anyLeft = anyLeft || speakable;
      if (kept != i) words_[kept] = std::move(words_[i]);
      ++kept;
    }
    words_.resize(kept);

    if (!spoken && !anyLeft) {
      // A page with nothing to read (a picture, an empty page): a short silence keeps the view
      // moving with the speech.
      if (!enqueueSilence(loaded->visibleTextOffset, page)) return Feed::Wait;
      setPageMin(page + 1);
      return Feed::Queued;
    }
    if (!anyLeft) continue;

    const bool chapterEnds = page + 1 >= pageCount && complete;
    const bool giveUpWaiting = examined + 1 >= MAX_FEED_PAGES;
    sentences_.clear();
    uint32_t id = nextId_;
    splitUtterances(words_.data(), words_.size(), chapterEnds || giveUpWaiting, MAX_CODEPOINTS, cursorSpine_, id,
                    sentences_);
    if (sentences_.empty()) continue;  // the sentence goes on over the page end

    size_t queued = 0;
    while (queued < sentences_.size() && static_cast<int>(queued) < room && enqueueSentence(sentences_[queued], -1)) {
      ++queued;
    }
    if (queued == 0) return Feed::Wait;
    nextId_ += static_cast<uint32_t>(queued);
    const Utterance& last = sentences_[queued - 1];
    cursorOffset_ = known(last.end) ? last.end : known(last.start) ? last.start + 1 : cursorOffset_ + 1;
    cursorPageMin_ = 0;  // the offset moved on, so it finds the page again in any layout
    return Feed::Queued;
  }
  // A partial cache that ends mid-sentence must grow too, even far from the page on screen.
  if (page >= pageCount && !complete) action.extendBuild = action.extendBuild || displayed;
  if (anyLeft) return Feed::Wait;
  if (page < pageCount) {
    setPageMin(page);  // every page looked at was read already
    return Feed::Wait;
  }
  if (complete) return Feed::ChapterDone;
  // The chapter is a partial cache that ends here: the reader grows it, far from its own page too.
  action.extendBuild = action.extendBuild || displayed;
  return Feed::Wait;
}

// The cursor chapter is read to its end: go on in the next one, building it first if it has no cache.
bool ReadAloudReader::advanceChapter(const Context& view, Action& action) {
  const int next = cursorSpine_ + 1;
  if (next >= epub_->getSpineItemsCount()) {
    endOfBook_ = true;
    return false;
  }
  bool ready = view.section && view.spine == next;
  if (!ready && view.spec.viewportWidth > 0) {
    Section other(epub_, next, *renderer_);
    ready = openCached(other, next, view.spec);
  }
  if (!ready) {
    // The reader builds a chapter only for the page it shows. Following, the page goes to the
    // chapter once what was queued is read (the pause is the build); otherwise it waits. A covered
    // page cannot be shown, nor one that low memory holds: it waits too.
    if (follower_.following() && !view.covered && !view.displayHeld && view.section && view.spine == cursorSpine_ &&
        READ_ALOUD.outstanding() == 0) {
      LOG_INF("TTS", "Chapter %d is not built: showing it so it builds", next);
      follower_.showChapter(next, action);
    } else {
      if (loggedWaitSpine_ != next) {
        loggedWaitSpine_ = next;
        LOG_INF("TTS", "Waiting: chapter %d is not built", next);
      }
      return false;
    }
  }
  cursorSpine_ = static_cast<uint16_t>(next);
  cursorOffset_ = 0;
  cursorPageMin_ = 0;
  return true;
}

bool ReadAloudReader::openCached(Section& section, const int spine, const ReaderRenderSpec& spec) {
  // A failed open takes the storage lock and logs: do not repeat it every frame.
  if (missSpine_ == spine && missLayout_ == follower_.layout() && millis() - missMs_ < MISS_RETRY_MS) return false;
  if (section.loadSectionFile(spec)) {
    if (missSpine_ == spine) missSpine_ = -1;
    return true;
  }
  missSpine_ = spine;
  missLayout_ = follower_.layout();
  missMs_ = millis();
  return false;
}

void ReadAloudReader::setPageMin(const int page) {
  cursorPageMin_ = page;
  cursorPageLayout_ = follower_.layout();
}

}  // namespace readaloud

#endif
