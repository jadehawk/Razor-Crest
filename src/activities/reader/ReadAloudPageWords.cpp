#include "ReadAloudPageWords.h"

#if CROSSPOINT_TTS

#include <Epub/blocks/TextBlock.h>

#include <algorithm>
#include <iterator>

#include "clippings/ClippingText.h"

namespace readaloud {
namespace {

bool known(const uint32_t offset) { return offset != UNKNOWN_OFFSET; }

// Bullets the parser adds in front of a list item that has no text of its own.
bool isBullet(const std::string& text) {
  static constexpr const char* BULLETS[] = {"\xE2\x80\xA2", "\xE2\x97\xA6", "\xE2\x96\xAA", "\xE2\x80\xA3"};
  return std::any_of(std::begin(BULLETS), std::end(BULLETS), [&text](const char* bullet) { return text == bullet; });
}

// "12", "[12]", "(3)", "*": what a footnote reference looks like when it is not a superscript.
bool isNoteLabel(const std::string& text) {
  size_t begin = 0;
  size_t end = text.size();
  while (begin < end && (text[begin] == '[' || text[begin] == '(')) ++begin;
  while (end > begin && (text[end - 1] == ']' || text[end - 1] == ')')) --end;
  if (begin == end) return false;
  const std::string core = text.substr(begin, end - begin);
  if (core == "*" || core == "\xE2\x80\xA0" || core == "\xE2\x80\xA1") return true;  // * dagger double-dagger
  if (core.size() > 3) return false;
  return std::all_of(core.begin(), core.end(), [](const char c) { return c >= '0' && c <= '9'; });
}

}  // namespace

void orderPageWords(std::vector<Word>& words, const size_t first) {
  const auto begin = words.begin() + static_cast<std::ptrdiff_t>(first);
  const size_t n = words.size() - first;
  if (n == 0) return;
  Word* w = words.data() + first;

  // Source order. With an unknown start the order is not known, so the page is left as it is.
  const bool sortable = std::none_of(begin, words.end(), [](const Word& word) { return !known(word.start); });
  if (sortable) {
    std::stable_sort(begin, words.end(), [](const Word& a, const Word& b) { return a.start < b.start; });
  }

  // Words that share a start offset are synthetic: a list marker shares it with the first word of
  // its item, and the words of "[Image: alt]" all share one, which is also the start of the text
  // after the image. In a group the last word is the real one, except in an image group, where the
  // alt text ends at the word with the closing bracket.
  for (size_t i = 0; i < n;) {
    size_t j = i + 1;
    while (j < n && known(w[i].start) && w[j].start == w[i].start) ++j;
    if (j - i >= 2) {
      size_t skipEnd = j - 1;
      if (w[i].text.compare(0, 7, "[Image:") == 0) {
        skipEnd = i + 1;
        while (skipEnd < j && w[skipEnd - 1].text.back() != ']') ++skipEnd;
      }
      for (size_t k = i; k < skipEnd; ++k) w[k].flags |= SKIP;
    } else if (isBullet(w[i].text)) {
      w[i].flags |= SKIP;
    }
    i = j;
  }

  // Footnote references: a superscript inside a link, or a bracketed or numeric link glued to the
  // word before it.
  for (size_t i = 0; i < n; ++i) {
    if (!(w[i].flags & PAGE_IN_LINK)) continue;
    const bool glued = i > 0 && known(w[i].start) && w[i - 1].end == w[i].start;
    if ((w[i].flags & PAGE_SUPERSCRIPT) || (glued && isNoteLabel(w[i].text))) w[i].flags |= SKIP;
  }

  bool carryParagraph = false;
  for (size_t i = 0; i < n; ++i) {
    if (w[i].flags & SKIP) {
      carryParagraph = carryParagraph || (w[i].flags & PARAGRAPH_START);
    } else if (carryParagraph) {
      w[i].flags |= PARAGRAPH_START;
      carryParagraph = false;
    }
    w[i].flags &= static_cast<uint8_t>(~(PAGE_SUPERSCRIPT | PAGE_IN_LINK));
  }
}

void collectPageWords(const Page& page, std::vector<Word>& out) {
  const size_t first = out.size();
  size_t count = 0;
  for (const auto& element : page.elements) {
    if (element->getTag() != TAG_PageLine) continue;
    if (const TextBlock* block = static_cast<const PageLine&>(*element).getBlock()) count += block->wordCount();
  }
  out.reserve(first + count);  // exactly: a doubling vector would ask for twice the page

  std::string dropCap;
  for (const auto& element : page.elements) {
    if (element->getTag() == TAG_PageDropCap) {
      dropCap = static_cast<const PageDropCap&>(*element).getText();
      continue;
    }
    if (element->getTag() != TAG_PageLine) continue;
    const auto& line = static_cast<const PageLine&>(*element);
    const TextBlock* block = line.getBlock();
    if (!block || !block->valid()) continue;

    const size_t lineFirst = out.size();
    for (uint16_t i = 0; i < block->wordCount(); ++i) {
      const char* text = clippingText::cleanWordStart(block->wordText(i));
      if (!clippingText::hasVisibleText(text)) continue;
      Word word;
      word.text = text;
      const auto range = block->wordSourceRange(i);
      word.start = range.start;
      word.end = range.end;
      if (block->wordStartsParagraph(i)) word.flags |= PARAGRAPH_START;
      if (block->wordHasDiscretionaryHyphen(i)) word.flags |= DISC_HYPHEN;
      if (block->wordStyle(i) & EpdFontFamily::SUP) word.flags |= PAGE_SUPERSCRIPT;
      const int x = line.xPos + block->wordXpos(i) + 1;
      const int y = line.yPos + 1;
      if (std::any_of(page.links.begin(), page.links.end(),
                      [x, y](const PageLink& link) { return link.contains(x, y, 0, 0); })) {
        word.flags |= PAGE_IN_LINK;
      }
      out.push_back(std::move(word));
    }
    if (!dropCap.empty() && out.size() > lineFirst) {
      // The first word of the paragraph is the one earliest in the source.
      size_t firstWord = lineFirst;
      for (size_t k = lineFirst + 1; k < out.size(); ++k) {
        if (known(out[k].start) && (!known(out[firstWord].start) || out[k].start < out[firstWord].start)) {
          firstWord = k;
        }
      }
      out[firstWord].text.insert(0, dropCap);
      dropCap.clear();
    }
  }
  orderPageWords(out, first);
}

}  // namespace readaloud

#endif
