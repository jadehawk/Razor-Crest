#include <MediaOverlay.h>
#include <PackageParser.h>
#include <SmilParser.h>
#include <SpanIndexer.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

using mediaoverlay::Clip;
using mediaoverlay::CLIP_FOUND;
using mediaoverlay::CLIP_TO_END;
using mediaoverlay::IdRef;

namespace {

uint32_t clock(const char* text) {
  uint32_t ms = 12345678;
  EXPECT_TRUE(mediaoverlay::parseClockValue(text, ms)) << text;
  return ms;
}

bool badClock(const char* text) {
  uint32_t ms = 0;
  return !mediaoverlay::parseClockValue(text, ms);
}

// Feeds `text` in small pieces, as a zip stream would.
template <typename Sink>
void feed(Sink& sink, const std::string& text, size_t piece = 7) {
  for (size_t i = 0; i < text.size(); i += piece) {
    const size_t n = std::min(piece, text.size() - i);
    ASSERT_EQ(sink.write(reinterpret_cast<const uint8_t*>(text.data() + i), n), n);
  }
}

Clip clip(uint16_t track, uint32_t begin, uint32_t end) {
  Clip c;
  c.track = track;
  c.beginMs = begin;
  c.endMs = end;
  return c;
}

}  // namespace

// --- clock values ---

TEST(MediaOverlayClock, TimecountsInEveryUnit) {
  EXPECT_EQ(clock("12.345s"), 12345u);
  EXPECT_EQ(clock("0.124s"), 124u);
  EXPECT_EQ(clock("7"), 7000u);
  EXPECT_EQ(clock("2.5"), 2500u);
  EXPECT_EQ(clock("850ms"), 850u);
  EXPECT_EQ(clock("1.5min"), 90000u);
  EXPECT_EQ(clock("2h"), 7200000u);
  EXPECT_EQ(clock(".5s"), 500u);
  EXPECT_EQ(clock(" 3s\n"), 3000u);
}

TEST(MediaOverlayClock, FullAndPartialClocks) {
  EXPECT_EQ(clock("0:22:22.162"), 1342162u);
  EXPECT_EQ(clock("12:19:03.120"), 44343120u);
  EXPECT_EQ(clock("01:02"), 62000u);
  EXPECT_EQ(clock("01:02.5"), 62500u);
  EXPECT_EQ(clock("100:00:00"), 360000000u);
}

TEST(MediaOverlayClock, RejectsMalformedValues) {
  EXPECT_TRUE(badClock(""));
  EXPECT_TRUE(badClock("s"));
  EXPECT_TRUE(badClock("1.s"));
  EXPECT_TRUE(badClock("-1s"));
  EXPECT_TRUE(badClock("3sec"));
  EXPECT_TRUE(badClock("1:2"));
  EXPECT_TRUE(badClock("0:61:00"));
  EXPECT_TRUE(badClock("1:00:60"));
  EXPECT_TRUE(badClock("1.5:00:00"));
  EXPECT_TRUE(badClock("99999999999s"));
  EXPECT_TRUE(badClock("2000h"));
}

// --- hrefs ---

TEST(MediaOverlayHref, ResolvesAgainstTheReferringFile) {
  std::string fragment;
  EXPECT_EQ(mediaoverlay::resolveHref("OEBPS/readalong/0001.smil", "../Text/ch%201.xhtml#fr-s12", &fragment),
            "OEBPS/Text/ch 1.xhtml");
  EXPECT_EQ(fragment, "fr-s12");
  EXPECT_EQ(mediaoverlay::resolveHref("OEBPS/readalong/0001.smil", "audio/0001.mp3", &fragment),
            "OEBPS/readalong/audio/0001.mp3");
  EXPECT_EQ(fragment, "");
  // As ContentOpfParser resolves manifest hrefs, so overlay documents match spine hrefs.
  EXPECT_EQ(mediaoverlay::resolveHref("content.opf", "readalong/0001.smil"), "readalong/0001.smil");
  EXPECT_EQ(mediaoverlay::resolveHref("a/b.xhtml", "#x", &fragment), "a/b.xhtml");
  EXPECT_EQ(fragment, "x");
}

// --- package document ---

const char* const OPF = R"(<?xml version="1.0" encoding="UTF-8"?>
<package xmlns="http://www.idpf.org/2007/opf" version="3.0">
  <metadata xmlns:dc="http://purl.org/dc/elements/1.1/">
    <dc:title>Book</dc:title>
    <meta property="media:duration" refines="#mo-0001">0:10:00.000</meta>
    <meta property="media:duration">0:22:22.162</meta>
    <meta property="media:narrator"> Jane Reader </meta>
    <meta property="media:active-class">-epub-media-overlay-active</meta>
  </metadata>
  <manifest>
    <item id="c1" href="Text/ch1.xhtml" media-type="application/xhtml+xml" media-overlay="mo-0002"/>
    <item id="c0" href="Text/ch0.xhtml" media-type="application/xhtml+xml"/>
    <item id="c2" href="Text/ch%202.xhtml" media-type="application/xhtml+xml" media-overlay="mo-0001"/>
    <item id="mo-0001" href="readalong/0001.smil" media-type="application/smil+xml"/>
    <item id="mo-0002" href="readalong/0002.smil" media-type="application/smil+xml"/>
    <item id="au1" href="readalong/audio/0001.m4a" media-type="audio/mp4"/>
    <item id="au2" href="readalong/audio/0002.mp3" media-type="audio/mpeg"/>
  </manifest>
  <spine><itemref idref="c0"/><itemref idref="c1"/><itemref idref="c2"/></spine>
</package>)";

TEST(MediaOverlayPackage, FindsOverlaysAudioAndBookMetadataInAnyOrder) {
  mediaoverlay::PackageParser parser("OEBPS/content.opf");
  ASSERT_TRUE(parser.setup());
  feed(parser, OPF);
  mediaoverlay::PackageInfo info;
  ASSERT_TRUE(parser.finish(info));
  ASSERT_EQ(info.overlays.size(), 2u);
  EXPECT_EQ(info.overlays[0].contentPath, "OEBPS/Text/ch1.xhtml");
  EXPECT_EQ(info.overlays[0].smilPath, "OEBPS/readalong/0002.smil");
  EXPECT_EQ(info.overlays[1].contentPath, "OEBPS/Text/ch 2.xhtml");
  EXPECT_EQ(info.overlays[1].smilPath, "OEBPS/readalong/0001.smil");
  ASSERT_EQ(info.audio.size(), 2u);
  EXPECT_EQ(info.audio[0].path, "OEBPS/readalong/audio/0001.m4a");
  EXPECT_EQ(info.audio[0].mediaType, "audio/mp4");
  EXPECT_EQ(info.audio[1].mediaType, "audio/mpeg");
  EXPECT_EQ(info.durationMs, 1342162u);
  EXPECT_EQ(info.narrator, "Jane Reader");
}

TEST(MediaOverlayPackage, PrefixedElementsAndAPlainBook) {
  const std::string prefixed =
      R"(<opf:package xmlns:opf="http://www.idpf.org/2007/opf"><opf:metadata/><opf:manifest>)"
      R"(<opf:item id="a" href="a.xhtml" media-type="application/xhtml+xml" media-overlay="s"/>)"
      R"(<opf:item id="s" href="a.smil" media-type="application/smil+xml"/></opf:manifest></opf:package>)";
  mediaoverlay::PackageParser parser("content.opf");
  ASSERT_TRUE(parser.setup());
  feed(parser, prefixed);
  mediaoverlay::PackageInfo info;
  ASSERT_TRUE(parser.finish(info));
  ASSERT_EQ(info.overlays.size(), 1u);
  EXPECT_EQ(info.overlays[0].smilPath, "a.smil");

  mediaoverlay::PackageParser plain("content.opf");
  ASSERT_TRUE(plain.setup());
  feed(plain,
       R"(<package><manifest><item id="a" href="a.xhtml" media-type="application/xhtml+xml"/></manifest></package>)");
  mediaoverlay::PackageInfo none;
  ASSERT_TRUE(plain.finish(none));
  EXPECT_TRUE(none.overlays.empty());
  EXPECT_TRUE(none.audio.empty());
  EXPECT_EQ(none.durationMs, 0u);
}

TEST(MediaOverlayPackage, AnOverlayNamingNoSmilItemIsDroppedAndBadXmlFails) {
  mediaoverlay::PackageParser parser("content.opf");
  ASSERT_TRUE(parser.setup());
  feed(parser,
       R"(<package><manifest><item id="a" href="a.xhtml" media-type="x" media-overlay="nope"/></manifest></package>)");
  mediaoverlay::PackageInfo info;
  ASSERT_TRUE(parser.finish(info));
  EXPECT_TRUE(info.overlays.empty());

  mediaoverlay::PackageParser broken("content.opf");
  ASSERT_TRUE(broken.setup());
  const std::string bad = "<package><manifest></package>";
  broken.write(reinterpret_cast<const uint8_t*>(bad.data()), bad.size());
  EXPECT_FALSE(broken.finish(info));
}

TEST(MediaOverlayPackage, TooManyAudioItemsFails) {
  std::string opf = "<package><manifest>";
  for (size_t i = 0; i <= mediaoverlay::MAX_TRACKS; ++i) {
    opf +=
        "<item id=\"a" + std::to_string(i) + "\" href=\"a" + std::to_string(i) + ".mp3\" media-type=\"audio/mpeg\"/>";
  }
  opf += "</manifest></package>";
  mediaoverlay::PackageParser parser("content.opf");
  ASSERT_TRUE(parser.setup());
  parser.write(reinterpret_cast<const uint8_t*>(opf.data()), opf.size());
  mediaoverlay::PackageInfo info;
  EXPECT_FALSE(parser.finish(info));
}

// --- SMIL ---

const char* const SMIL = R"(<?xml version="1.0" encoding="UTF-8"?>
<smil xmlns="http://www.w3.org/ns/SMIL" xmlns:epub="http://www.idpf.org/2007/ops" version="3.0"><body>
<seq id="s1" epub:textref="../Text/ch1.xhtml">
<par id="p1"><text src="../Text/ch1.xhtml#fr-s1"/><audio src="audio/0001.mp3" clipBegin="0.124s" clipEnd="0.984s"/></par>
<seq><par id="p2"><text src="../Text/ch1.xhtml#fr-s2"/><audio src="audio/0001.mp3" clipBegin="0:00:02.396" clipEnd="5.308s"/></par></seq>
<par id="p3"><audio src="audio/0002.mp3" clipBegin="1s"/><text src="../Text/ch1.xhtml#fr-s3"/></par>
<par id="p4"><text src="../Text/other.xhtml#fr-s4"/><audio src="audio/0002.mp3" clipEnd="9s"/></par>
<par id="p5"><text src="../Text/ch1.xhtml#fr-s5"/></par>
</seq></body></smil>)";

class SmilTest : public ::testing::Test {
 protected:
  std::vector<std::string> tracks{"OEBPS/readalong/audio/0001.mp3", "OEBPS/readalong/audio/0002.mp3"};
  std::vector<Clip> clips = std::vector<Clip>(16);
  std::vector<IdRef> ids = std::vector<IdRef>(16);
};

TEST_F(SmilTest, ParsGiveClipsInDocumentOrder) {
  mediaoverlay::SmilParser parser("OEBPS/readalong/0001.smil", "OEBPS/Text/ch1.xhtml", tracks, clips.data(), ids.data(),
                                  clips.size());
  ASSERT_TRUE(parser.setup());
  feed(parser, SMIL);
  ASSERT_TRUE(parser.finish());
  ASSERT_EQ(parser.clipCount(), 4u);  // p5 has no audio
  EXPECT_EQ(clips[0].track, 0);
  EXPECT_EQ(clips[0].beginMs, 124u);
  EXPECT_EQ(clips[0].endMs, 984u);
  EXPECT_EQ(clips[1].beginMs, 2396u);
  EXPECT_EQ(clips[1].endMs, 5308u);
  EXPECT_EQ(clips[2].track, 1);
  EXPECT_EQ(clips[2].beginMs, 1000u);
  EXPECT_EQ(clips[2].endMs, CLIP_TO_END);
  EXPECT_EQ(clips[3].beginMs, 0u);
  EXPECT_EQ(clips[3].endMs, 9000u);
  // p4's sentence is in another document: its clip keeps the sound but names no sentence.
  ASSERT_EQ(parser.idCount(), 3u);
  EXPECT_EQ(ids[0].hash, mediaoverlay::idHash("fr-s1"));
  EXPECT_EQ(ids[0].clip, 0u);
  EXPECT_EQ(ids[2].hash, mediaoverlay::idHash("fr-s3"));
  EXPECT_EQ(ids[2].clip, 2u);
}

TEST_F(SmilTest, UnknownAudioBadClocksAndOverflowFail) {
  {
    mediaoverlay::SmilParser parser("a.smil", "a.xhtml", tracks, clips.data(), ids.data(), clips.size());
    ASSERT_TRUE(parser.setup());
    const std::string smil = R"(<smil><body><par><text src="a.xhtml#x"/><audio src="nope.mp3"/></par></body></smil>)";
    parser.write(reinterpret_cast<const uint8_t*>(smil.data()), smil.size());
    EXPECT_FALSE(parser.finish());
    EXPECT_EQ(parser.error(), mediaoverlay::SmilParser::Error::UnknownAudio);
  }
  {
    std::vector<std::string> local{"audio.mp3"};
    mediaoverlay::SmilParser parser("a.smil", "a.xhtml", local, clips.data(), ids.data(), clips.size());
    ASSERT_TRUE(parser.setup());
    const std::string smil = R"(<smil><par><audio src="audio.mp3" clipBegin="soon"/></par></smil>)";
    parser.write(reinterpret_cast<const uint8_t*>(smil.data()), smil.size());
    EXPECT_FALSE(parser.finish());
    EXPECT_EQ(parser.error(), mediaoverlay::SmilParser::Error::BadClock);
  }
  {
    std::vector<std::string> local{"audio.mp3"};
    mediaoverlay::SmilParser parser("a.smil", "a.xhtml", local, clips.data(), ids.data(), 2);
    ASSERT_TRUE(parser.setup());
    std::string smil = "<smil>";
    for (int i = 0; i < 3; ++i) smil += R"(<par><audio src="audio.mp3"/></par>)";
    smil += "</smil>";
    parser.write(reinterpret_cast<const uint8_t*>(smil.data()), smil.size());
    EXPECT_FALSE(parser.finish());
    EXPECT_EQ(parser.error(), mediaoverlay::SmilParser::Error::TooManyClips);
  }
}

TEST_F(SmilTest, AClipThatEndsBeforeItBeginsIsEmpty) {
  std::vector<std::string> local{"audio.mp3"};
  mediaoverlay::SmilParser parser("a.smil", "a.xhtml", local, clips.data(), ids.data(), clips.size());
  ASSERT_TRUE(parser.setup());
  feed(parser, R"(<smil><par><audio src="audio.mp3" clipBegin="5s" clipEnd="4s"/></par></smil>)");
  ASSERT_TRUE(parser.finish());
  ASSERT_EQ(parser.clipCount(), 1u);
  EXPECT_EQ(clips[0].beginMs, 5000u);
  EXPECT_EQ(clips[0].endMs, 5000u);
}

// --- sentence offsets ---

// Runs the indexer for clips naming `names` in order, and returns the clips.
std::vector<Clip> indexSpans(const std::string& html, const std::vector<std::string>& names) {
  std::vector<Clip> clips(names.size());
  std::vector<IdRef> ids;
  for (size_t i = 0; i < names.size(); ++i)
    ids.push_back(IdRef{mediaoverlay::idHash(names[i]), static_cast<uint32_t>(i)});
  std::sort(ids.begin(), ids.end());
  mediaoverlay::SpanIndexer indexer(ids.data(), ids.size(), clips.data(), clips.size());
  EXPECT_TRUE(indexer.setup());
  feed(indexer, html, 5);
  EXPECT_TRUE(indexer.finish());
  indexer.fillMissing();
  return clips;
}

TEST(MediaOverlaySpans, OffsetsCountBodyTextOnly) {
  const std::string html =
      "<?xml version=\"1.0\"?><html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>T</title>"
      "<style>p{}</style></head><body><p><span id=\"a\">Hé said.</span> <span id=\"b\">Go <em>now</em>!</span></p>"
      "<p><span id=\"c\"></span><span id=\"d\">Ünder</span></p></body></html>";
  const auto clips = indexSpans(html, {"a", "b", "missing", "c", "d"});
  EXPECT_EQ(clips[0].start, 0u);
  EXPECT_EQ(clips[0].end, 8u);  // "Hé said." is eight codepoints
  EXPECT_TRUE(clips[0].flags & CLIP_FOUND);
  EXPECT_EQ(clips[1].start, 9u);
  EXPECT_EQ(clips[1].end, 16u);
  // Not found: an empty range at the end of the clip before it.
  EXPECT_FALSE(clips[2].flags & CLIP_FOUND);
  EXPECT_EQ(clips[2].start, 16u);
  EXPECT_EQ(clips[2].end, 16u);
  EXPECT_EQ(clips[3].start, 16u);
  EXPECT_EQ(clips[3].end, 16u);
  EXPECT_EQ(clips[4].start, 16u);
  EXPECT_EQ(clips[4].end, 21u);
}

TEST(MediaOverlaySpans, ARepeatedIdNamesItsFirstElement) {
  const auto clips = indexSpans("<html><body><span id=\"a\">one</span><span id=\"a\">two</span></body></html>", {"a"});
  EXPECT_EQ(clips[0].start, 0u);
  EXPECT_EQ(clips[0].end, 3u);
}

// --- planner ---

TEST(MediaOverlayPlan, FollowingClipsPlayOnAndTheGapStaysWithTheEarlierClip) {
  const Clip a = clip(0, 1000, 2000);
  const Clip b = clip(0, 2500, 3000);
  const auto first = mediaoverlay::planClip(nullptr, true, a, &b, true);
  EXPECT_TRUE(first.seek);
  EXPECT_EQ(first.playUntilMs, 2500u);
  const auto second = mediaoverlay::planClip(&a, true, b, nullptr, true);
  EXPECT_FALSE(second.seek);
  EXPECT_EQ(second.playUntilMs, 3000u);
}

TEST(MediaOverlayPlan, BackwardsOtherTrackAndLongChapterGapsSeek) {
  const Clip a = clip(0, 1000, 2000);
  EXPECT_FALSE(mediaoverlay::followsOn(a, clip(0, 1500, 1800), true));   // starts inside a
  EXPECT_FALSE(mediaoverlay::followsOn(a, clip(1, 2000, 2500), true));   // another track
  EXPECT_TRUE(mediaoverlay::followsOn(a, clip(0, 60000, 61000), true));  // a long gap in one chapter plays
  EXPECT_TRUE(mediaoverlay::followsOn(a, clip(0, 7000, 8000), false));   // 5 s between chapters plays
  EXPECT_FALSE(mediaoverlay::followsOn(a, clip(0, 7001, 8000), false));  // longer is skipped
  EXPECT_FALSE(mediaoverlay::followsOn(clip(0, 1000, CLIP_TO_END), clip(0, 9000, 9500), true));
  const Clip far = clip(0, 60000, 61000);
  const auto step = mediaoverlay::planClip(&a, false, far, nullptr, false);
  EXPECT_TRUE(step.seek);
  EXPECT_EQ(mediaoverlay::planClip(nullptr, true, a, &far, false).playUntilMs, 2000u);
}

TEST(MediaOverlayPlan, ReadingStartsAtTheSentenceThatHoldsTheOffset) {
  using mediaoverlay::Clip;
  Clip clips[4];
  // An unmatched intro at 0, then sentences [0,10) [10,25), an unmatched clip at 25, nothing after.
  clips[0].start = clips[0].end = 0;
  clips[1].start = 0;
  clips[1].end = 10;
  clips[2].start = 10;
  clips[2].end = 25;
  clips[3].start = clips[3].end = 25;
  EXPECT_EQ(mediaoverlay::clipAtOffset(clips, 4, 0), 0u);   // the chapter start keeps the intro
  EXPECT_EQ(mediaoverlay::clipAtOffset(clips, 4, 4), 1u);   // inside a sentence
  EXPECT_EQ(mediaoverlay::clipAtOffset(clips, 4, 10), 2u);  // a sentence ends where the next begins
  EXPECT_EQ(mediaoverlay::clipAtOffset(clips, 4, 25), 3u);
  EXPECT_EQ(mediaoverlay::clipAtOffset(clips, 4, 26), 4u);  // past the last clip
  EXPECT_EQ(mediaoverlay::clipAtOffset(clips, 0, 0), 0u);
}
