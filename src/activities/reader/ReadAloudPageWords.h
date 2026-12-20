#pragma once

// Words of one laid-out page, ready for the read-aloud sentence splitter (CROSSPOINT_TTS).

#if CROSSPOINT_TTS

#include <Epub/Page.h>
#include <ReadAloudText.h>

#include <vector>

namespace readaloud {

// Scratch flags a collector sets on a word for orderPageWords(), which clears them again.
constexpr uint8_t PAGE_SUPERSCRIPT = 8;  // the word is in superscript style
constexpr uint8_t PAGE_IN_LINK = 16;     // the word lies inside the rectangle of an internal link

// Puts the words from index `first` on, the words of one page, in source order (a right-to-left
// line is stored in visual order), and marks the ones that are not spoken as SKIP: list markers,
// image alt text, footnote references. A paragraph start on a skipped word moves to the next
// spoken word. A page with a word of unknown source offset keeps the order it came in.
void orderPageWords(std::vector<Word>& words, size_t first);

// Appends the words of `page`, spoken or not, in source order. A drop cap letter is glued to the
// first word of its paragraph; a drop cap that is a separate word in the source ("I" + "was") is
// read as one word ("Iwas").
void collectPageWords(const Page& page, std::vector<Word>& out);

}  // namespace readaloud

#endif
