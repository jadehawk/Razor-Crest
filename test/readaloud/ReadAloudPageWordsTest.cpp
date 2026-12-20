#include <Epub.h>
#include <Epub/Page.h>
#include <GfxRenderer.h>
#include <MediaOverlay.h>
#include <SpanIndexer.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "src/activities/reader/ReadAloudPageWords.h"

#define class struct
#define private public
#include "Epub/parsers/ChapterHtmlSlimParser.h"
#undef private
#undef class

using readaloud::Word;

namespace {

Word word(const char* text, uint32_t start, uint32_t end, uint8_t flags = 0, bool sup = false, bool inLink = false) {
  Word w;
  w.text = text;
  w.start = start;
  w.end = end;
  w.flags = flags | (sup ? readaloud::PAGE_SUPERSCRIPT : 0) | (inLink ? readaloud::PAGE_IN_LINK : 0);
  return w;
}

// The spoken words, joined with spaces.
std::string spoken(const std::vector<Word>& words) {
  std::string out;
  for (const auto& w : words) {
    if (w.flags & readaloud::SKIP) continue;
    if (!out.empty()) out += ' ';
    out += w.text;
  }
  return out;
}

std::vector<Word> order(std::vector<Word> words) {
  readaloud::orderPageWords(words, 0);
  return words;
}

}  // namespace

TEST(OrderPageWords, VisualOrderOfARightToLeftLineBecomesSourceOrder) {
  const auto out = order({word("three", 12, 17), word("two", 8, 11), word("one", 0, 7)});
  ASSERT_EQ(out.size(), 3u);
  EXPECT_EQ(spoken(out), "one two three");
}

TEST(OrderPageWords, APageWithAnUnknownOffsetKeepsItsOrder) {
  const auto out =
      order({word("b", 2, 3), word("lost", readaloud::UNKNOWN_OFFSET, readaloud::UNKNOWN_OFFSET), word("a", 0, 1)});
  EXPECT_EQ(spoken(out), "b lost a");
}

TEST(OrderPageWords, WordsBeforeFirstAreNotTouched) {
  std::vector<Word> words = {word("later", 50, 55), word("z", 9, 10), word("y", 8, 9)};
  readaloud::orderPageWords(words, 1);
  EXPECT_EQ(spoken(words), "later y z");
}

TEST(OrderPageWords, ScratchFlagsAreCleared) {
  const auto out = order({word("1", 0, 1, 0, true, true), word("is", 2, 4)});
  for (const auto& w : out) EXPECT_EQ(w.flags & (readaloud::PAGE_SUPERSCRIPT | readaloud::PAGE_IN_LINK), 0);
}

TEST(OrderPageWords, EqualStartsKeepTheirPageOrder) {
  // Words that share a start are a synthetic group; the sort must not shuffle it.
  const auto out = order({word("1.", 0, 2, readaloud::PARAGRAPH_START), word("First", 0, 5), word("item.", 6, 11)});
  EXPECT_EQ(spoken(out), "First item.");
}

TEST(OrderPageWords, ListMarkerSharingTheItemStartIsSkipped) {
  const auto out = order({word("1.", 10, 11, readaloud::PARAGRAPH_START), word("First", 10, 15), word("item.", 16, 21),
                          word("2.", 30, 31, readaloud::PARAGRAPH_START), word("Second", 30, 36)});
  EXPECT_EQ(spoken(out), "First item. Second");
  // The paragraph start moves from the marker to the item's first word.
  ASSERT_EQ(out.size(), 5u);
  EXPECT_TRUE(out[1].flags & readaloud::PARAGRAPH_START);
  EXPECT_TRUE(out[4].flags & readaloud::PARAGRAPH_START);
  EXPECT_TRUE(out[0].flags & readaloud::SKIP);
}

TEST(OrderPageWords, ImageAltTextIsSkippedWhole) {
  const auto out = order(
      {word("Before.", 0, 7), word("[Image:", 8, 20), word("a", 8, 20), word("cat]", 8, 20), word("After.", 20, 26)});
  EXPECT_EQ(spoken(out), "Before. After.");
}

TEST(OrderPageWords, LoneBulletIsSkipped) {
  const auto out = order({word("\xE2\x80\xA2", 5, 6), word("Next", 20, 24)});
  EXPECT_EQ(spoken(out), "Next");
}

TEST(OrderPageWords, SuperscriptNoterefInsideALinkIsSkipped) {
  const auto out = order({word("claim", 0, 5), word("1", 5, 6, 0, /*sup=*/true, /*inLink=*/true), word("is", 7, 9)});
  EXPECT_EQ(spoken(out), "claim is");
}

TEST(OrderPageWords, SuperscriptOutsideALinkIsKept) {
  // The 1st or an exponent: not a footnote reference.
  const auto out = order({word("the", 0, 3), word("1st", 4, 7, 0, /*sup=*/true, /*inLink=*/false)});
  EXPECT_EQ(spoken(out), "the 1st");
}

TEST(OrderPageWords, BracketedLinkGluedToThePreviousWordIsSkipped) {
  const auto out = order({word("claim", 0, 5), word("[12]", 5, 9, 0, false, /*inLink=*/true), word("is", 10, 12)});
  EXPECT_EQ(spoken(out), "claim is");
}

TEST(OrderPageWords, LinkWordsThatAreRealTextAreKept) {
  const auto out =
      order({word("see", 0, 3), word("Chapter", 4, 11, 0, false, true), word("3", 12, 13, 0, false, true)});
  // "3" is not glued to "Chapter", so it is a number in the sentence.
  EXPECT_EQ(spoken(out), "see Chapter 3");
}

TEST(OrderPageWords, GluedLinkNumberWithMoreThanThreeDigitsIsKept) {
  const auto out = order({word("in", 0, 2), word("1984", 2, 6, 0, false, true)});
  EXPECT_EQ(spoken(out), "in 1984");
}

TEST(OrderPageWords, HyphenatedWordSplitAcrossLinesIsOneWordForTheSplitter) {
  // Line one ends "exam-", line two starts "ple.": the second part starts where the first ends.
  const auto out = order({word("A", 0, 1, readaloud::PARAGRAPH_START), word("good", 2, 6),
                          word("exam-", 7, 12, readaloud::DISC_HYPHEN), word("ple.", 12, 16)});
  ASSERT_EQ(out.size(), 4u);
  EXPECT_TRUE(out[2].flags & readaloud::DISC_HYPHEN);
  std::vector<readaloud::Utterance> utterances;
  uint32_t nextId = 1;
  EXPECT_EQ(readaloud::splitUtterances(out.data(), out.size(), false, 400, 0, nextId, utterances), 4u);
  ASSERT_EQ(utterances.size(), 1u);
  EXPECT_EQ(utterances[0].text, "A good example.");
}

TEST(OrderPageWords, ImageAltGroupSharingTheStartOfTheNextTextOnlyDropsTheAlt) {
  const auto out = order({word("picture.", 11, 19), word("[Image:", 19, 26), word("A", 19, 20), word("cat]", 19, 23),
                          word("After.", 19, 25, readaloud::PARAGRAPH_START)});
  EXPECT_EQ(spoken(out), "picture. After.");
  EXPECT_TRUE(out[4].flags & readaloud::PARAGRAPH_START);
}

// --- real pages from the chapter parser ---

class PageWordsParserTest : public ::testing::Test {
 protected:
  GfxRenderer renderer;
  CssParser cssParser{"/tmp"};
  std::string filepath = "unused.xhtml";
  ChapterHtmlSlimParser parser{nullptr,
                               filepath,
                               renderer,
                               0,
                               1.0f,
                               false,
                               0,
                               static_cast<uint16_t>(renderer.getScreenWidth()),
                               static_cast<uint16_t>(renderer.getScreenHeight()),
                               false,
                               false,
                               {},
                               true,
                               "",
                               "",
                               0,
                               {},
                               nullptr,
                               &cssParser};
  std::vector<std::unique_ptr<Page>> pages;

  void SetUp() override { parser.currentTextBlock = std::make_unique<ParsedText>(); }

  // Lays out a body fragment through the same one-shot parse the section build uses, which also
  // assigns the source offsets, and returns the words of all its pages in order.
  std::vector<Word> parse(const std::string& body) { return parseDocument("<html><body>" + body + "</body></html>"); }

  std::vector<Word> parseDocument(const std::string& html) {
    filepath = (std::filesystem::temp_directory_path() /
                ("readaloud-page-words-" + std::to_string(std::hash<std::string>{}(html)) + ".xhtml"))
                   .string();
    {
      HalFile file;
      EXPECT_TRUE(file.open(filepath.c_str(), "wb"));
      EXPECT_EQ(file.write(html.data(), html.size()), html.size());
    }
    parser.completePageFn = [this](std::unique_ptr<Page> page, uint16_t, uint16_t, uint32_t) {
      pages.push_back(std::move(page));
    };
    parser.paragraphIndentSpaces = 0;
    EXPECT_TRUE(parser.parseAndBuildPages());
    std::filesystem::remove(filepath);
    std::vector<Word> out;
    for (const auto& page : pages) readaloud::collectPageWords(*page, out);
    return out;
  }
  size_t countElements(const PageElementTag tag) const {
    size_t n = 0;
    for (const auto& page : pages) {
      for (const auto& element : page->elements) n += element->getTag() == tag ? 1 : 0;
    }
    return n;
  }
};

TEST_F(PageWordsParserTest, ParagraphsStartAndWordsRunInSourceOrder) {
  const auto words = parse("<p>It was late. Nobody came.</p><p>Next day.</p>");
  EXPECT_EQ(spoken(words), "It was late. Nobody came. Next day.");
  ASSERT_EQ(words.size(), 7u);
  EXPECT_TRUE(words[0].flags & readaloud::PARAGRAPH_START);
  EXPECT_FALSE(words[1].flags & readaloud::PARAGRAPH_START);
  EXPECT_TRUE(words[5].flags & readaloud::PARAGRAPH_START);
  for (size_t i = 1; i < words.size(); ++i) EXPECT_LT(words[i - 1].start, words[i].start);
}

TEST_F(PageWordsParserTest, ParagraphsAreSeparateSentencesEvenThoughTheirOffsetsTouch) {
  // The parser gives the first word of a paragraph the end offset of the last word before it.
  const auto words = parse("<p>It was late. Nobody came</p><p>Next day.</p>");
  std::vector<readaloud::Utterance> utterances;
  uint32_t nextId = 1;
  readaloud::splitUtterances(words.data(), words.size(), true, 400, 0, nextId, utterances);
  ASSERT_EQ(utterances.size(), 3u);
  EXPECT_EQ(utterances[0].text, "It was late.");
  EXPECT_EQ(utterances[1].text, "Nobody came");
  EXPECT_EQ(utterances[2].text, "Next day.");
}

TEST_F(PageWordsParserTest, FootnoteSuperscriptLinkIsNotSpoken) {
  const auto words = parse(R"(<p>The claim<a href="notes.xhtml#n1"><sup>1</sup></a> is made.</p>)");
  EXPECT_EQ(spoken(words), "The claim is made.");
  // The reference is on the page, marked and not missing.
  EXPECT_EQ(words.size(), 5u);
}

TEST_F(PageWordsParserTest, OrderedListMarkersAreNotSpoken) {
  const auto words = parse("<ol><li>First item.</li><li>Second item.</li></ol>");
  EXPECT_EQ(spoken(words), "First item. Second item.");
  size_t skipped = 0;
  for (const auto& w : words) skipped += (w.flags & readaloud::SKIP) ? 1 : 0;
  EXPECT_EQ(skipped, 2u);
}

TEST_F(PageWordsParserTest, ImageAltTextIsNotSpoken) {
  const auto words = parse(R"(<p>Before the picture.</p><img src="missing.png" alt="A cat on a mat"/><p>After.</p>)");
  EXPECT_EQ(spoken(words), "Before the picture. After.");
}

TEST_F(PageWordsParserTest, DropCapLetterIsGluedToTheFirstWord) {
  std::string body = "<p><span style=\"float: left; font-size: 3em\">T</span>he old house stood alone.";
  for (int i = 0; i < 60; ++i) body += " word";
  body += "</p>";
  const auto words = parse(body);
  ASSERT_EQ(countElements(TAG_PageDropCap), 1u);
  ASSERT_GE(words.size(), 2u);
  EXPECT_EQ(words[0].text, "The");
  EXPECT_EQ(words[1].text, "old");
}

// --- Media Overlay sentence offsets against the parser's word offsets ---

// The words the read-aloud highlight marks for a clip: those overlapping [start, end).
std::string markedWords(const std::vector<Word>& words, const mediaoverlay::Clip& clip) {
  std::string out;
  uint32_t previousEnd = 0;
  for (const auto& w : words) {
    if (w.end <= clip.start || w.start >= clip.end) continue;
    // Razor-Crest tokenizes the em dash separately. A contiguous source range
    // after that break is still part of the same printed word.
    if (!out.empty() && !(out.ends_with("\u2014") && previousEnd == w.start)) out += ' ';
    out += w.text;
    previousEnd = w.end;
  }
  return out;
}

std::vector<mediaoverlay::Clip> indexSentences(const std::string& html, const std::vector<std::string>& names) {
  std::vector<mediaoverlay::Clip> clips(names.size());
  std::vector<mediaoverlay::IdRef> ids;
  for (size_t i = 0; i < names.size(); ++i) {
    ids.push_back(mediaoverlay::IdRef{mediaoverlay::idHash(names[i]), static_cast<uint32_t>(i)});
  }
  std::sort(ids.begin(), ids.end());
  mediaoverlay::SpanIndexer indexer(ids.data(), ids.size(), clips.data(), clips.size());
  EXPECT_TRUE(indexer.setup());
  EXPECT_EQ(indexer.write(reinterpret_cast<const uint8_t*>(html.data()), html.size()), html.size());
  EXPECT_TRUE(indexer.finish());
  indexer.fillMissing();
  return clips;
}

// The sentence spans a read-along book wraps: each marks exactly its own words on the page.
TEST_F(PageWordsParserTest, MediaOverlaySentenceOffsetsMarkExactlyTheirWords) {
  const std::string html =
      "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
      "<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.1//EN\" \"http://www.w3.org/TR/xhtml11/DTD/xhtml11.dtd\">\n"
      "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>Chapter</title>"
      "<style>p { margin: 0 }</style></head>\n<body class=\"calibre1\">\n"
      "<h2 id=\"section-2\"><span id=\"fr-s1\">3</span></h2>\n"
      "<p><span id=\"fr-s2\">Akio had married Yaeko about eighteen years ago.</span> <span id=\"fr-s3\">They had been\n"
      "introduced by his superior at work.</span></p>\n"
      "<p><span id=\"fr-s4\">Tom &amp; Jerry&#8217;s day&nbsp;out&mdash;finally.</span> "
      "<em><span id=\"fr-s5\">Half in italics</span> and</em><span id=\"fr-s6\"> half out.</span></p>\n"
      "<ul><li><span id=\"fr-s7\">First item.</span></li><li><span id=\"fr-s8\">Second item.</span></li></ul>\n"
      "<p><span id=\"fr-s9\">A note<a href=\"n.xhtml#n1\"><sup>1</sup></a> here.</span> <span id=\"fr-s10\">Last "
      "one.</span></p>\n"
      "</body></html>";
  const auto words = parseDocument(html);
  const auto clips = indexSentences(
      html, {"fr-s1", "fr-s2", "fr-s3", "fr-s4", "fr-s5", "fr-s6", "fr-s7", "fr-s8", "fr-s9", "fr-s10", "fr-s99"});
  for (size_t i = 0; i + 1 < clips.size(); ++i) EXPECT_TRUE(clips[i].flags & mediaoverlay::CLIP_FOUND) << i;
  EXPECT_EQ(markedWords(words, clips[0]), "3");
  EXPECT_EQ(markedWords(words, clips[1]), "Akio had married Yaeko about eighteen years ago.");
  EXPECT_EQ(markedWords(words, clips[2]), "They had been introduced by his superior at work.");
  // The parser breaks words at a no-break space.
  EXPECT_EQ(markedWords(words, clips[3]), "Tom & Jerry\u2019s day out\u2014finally.");
  EXPECT_EQ(markedWords(words, clips[4]), "Half in italics");
  EXPECT_EQ(markedWords(words, clips[5]), "half out.");
  // A list marker takes its item's first offset, so it is marked with the item, as for the voice.
  EXPECT_EQ(markedWords(words, clips[6]), "\u2022 First item.");
  EXPECT_EQ(markedWords(words, clips[7]), "\u2022 Second item.");
  EXPECT_EQ(markedWords(words, clips[8]), "A note 1 here.");
  EXPECT_EQ(markedWords(words, clips[9]), "Last one.");
  // Not in the chapter: nothing to mark.
  EXPECT_EQ(markedWords(words, clips[10]), "");
}

// The parser's special cases inside sentence spans: each is counted the same way by both.
TEST_F(PageWordsParserTest, MediaOverlayOffsetsMatchTheParserAroundSpecialContent) {
  std::string dropCap =
      "<p><span id=\"d1\"><span style=\"float: left; font-size: 3em\">T</span>he old house stood alone.</span>";
  for (int i = 0; i < 60; ++i) dropCap += " word";
  dropCap += " <span id=\"d2\">After the drop cap.</span></p>";
  const std::string html =
      "<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.1//EN\" \"http://www.w3.org/TR/xhtml11/DTD/xhtml11.dtd\">"
      "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>T</title></head><body>" +
      dropCap +
      "<p><span id=\"i1\">Look at <img src=\"missing.png\" alt=\"a cat\"/> this.</span> <span id=\"i2\">Then "
      "on.</span></p>"
      "<p><span id=\"e1\">An &zzz; entity.</span> <span id=\"r1\">The "
      "<ruby>word<rp>(</rp><rt>gloss</rt><rp>)</rp></ruby> "
      "here.</span></p><script>var x = 1;</script><p><span id=\"s1\">After the script.</span></p></body></html>";
  const auto words = parseDocument(html);
  const auto clips = indexSentences(html, {"d1", "d2", "i1", "i2", "e1", "r1", "s1"});
  for (size_t i = 0; i < clips.size(); ++i) EXPECT_TRUE(clips[i].flags & mediaoverlay::CLIP_FOUND) << i;
  ASSERT_EQ(countElements(TAG_PageDropCap), 1u);
  EXPECT_EQ(markedWords(words, clips[0]), "The old house stood alone.");
  EXPECT_EQ(markedWords(words, clips[1]), "After the drop cap.");
  EXPECT_EQ(markedWords(words, clips[3]), "Then on.");
  EXPECT_EQ(markedWords(words, clips[4]), "An &zzz; entity.");
  EXPECT_EQ(markedWords(words, clips[6]), "After the script.");
  // An image without a decoder is shown as its alt text, inside the sentence; ruby text is not drawn.
  EXPECT_EQ(markedWords(words, clips[2]), "Look at [Image: a cat] this.");
  EXPECT_EQ(markedWords(words, clips[5]), "The word here.");
}
