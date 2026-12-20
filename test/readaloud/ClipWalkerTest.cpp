#include <ClipWalker.h>
#include <gtest/gtest.h>

#include <string>
#include <vector>

using mediaoverlay::Clip;
using mediaoverlay::CLIP_TO_END;
using mediaoverlay::ClipWalker;
using mediaoverlay::SpineClips;
using Step = ClipWalker::Step;

namespace {

constexpr uint64_t PACKET_MS = 100;

// A track of `packets` packets of 100 ms; each packet holds its track and index.
class FakeTrack final : public audiobook::TrackReader {
 public:
  FakeTrack(uint8_t track, uint32_t packets) : track_(track), packets_(packets) {}
  audiobook::Codec codec() const override { return audiobook::Codec::Mp3; }
  uint32_t sampleRate() const override { return 16000; }
  uint8_t channels() const override { return 1; }
  uint64_t durationMs() const override { return packets_ * PACKET_MS; }
  bool seekMs(const uint64_t ms, uint64_t& actualMs) override {
    ++seeks;
    next_ = static_cast<uint32_t>(std::min<uint64_t>(ms / PACKET_MS, packets_));
    actualMs = next_ * PACKET_MS;
    return true;
  }
  int nextPacket(uint8_t* dst, size_t capacity, uint64_t& startMs) override {
    if (next_ >= packets_) return 0;
    if (capacity < 2) return -1;
    dst[0] = track_;
    dst[1] = static_cast<uint8_t>(next_);
    startMs = next_ * PACKET_MS;
    ++next_;
    return 2;
  }
  int seeks = 0;

 private:
  uint8_t track_;
  uint32_t packets_;
  uint32_t next_ = 0;
};

class FakeTracks final : public mediaoverlay::TrackSource {
 public:
  audiobook::TrackReader* open(const uint16_t track) override {
    ++opens;
    if (track >= tracks.size()) return nullptr;
    return &tracks[track];
  }
  std::vector<FakeTrack> tracks{FakeTrack(0, 100), FakeTrack(1, 50)};
  int opens = 0;
};

// Records the events as text: "S<id>@<ms>" (a seek), "C<id>@<ms>" (no seek), the packet start
// times, "E<id>" and "R".
class Recorder final : public mediaoverlay::ClipSink {
 public:
  bool clipStart(const mediaoverlay::ClipStartEvent& e, const audiobook::TrackReader&) override {
    log.push_back((e.seek ? "S" : "C") + id(e.id) + "@" + std::to_string(e.startMs));
    return accept();
  }
  bool packet(const uint32_t clipId, const uint8_t*, size_t, const uint64_t startMs) override {
    log.push_back(id(clipId) + ":" + std::to_string(startMs));
    return accept();
  }
  bool preroll(const uint8_t*, size_t, const uint64_t startMs) override {
    log.push_back("P" + std::to_string(startMs));
    return accept();
  }
  bool clipEnd(const uint32_t clipId) override {
    log.push_back("E" + id(clipId));
    return accept();
  }
  bool runEnd() override {
    log.push_back("R");
    return accept();
  }
  static std::string id(const uint32_t clipId) {
    return std::to_string(mediaoverlay::clipIdSpine(clipId)) + "." + std::to_string(mediaoverlay::clipIdIndex(clipId));
  }
  int refuseAfter = -1;
  std::vector<std::string> log;

 private:
  bool accept() { return refuseAfter < 0 || static_cast<int>(log.size()) <= refuseAfter; }
};

Clip clip(const uint16_t track, const uint32_t begin, const uint32_t end) {
  Clip c;
  c.track = track;
  c.beginMs = begin;
  c.endMs = end;
  return c;
}

class ClipWalkerTest : public ::testing::Test {
 protected:
  // Steps until the walker stops being busy.
  Step run(int limit = 10000) {
    Step step = Step::Busy;
    while (step == Step::Busy && limit-- > 0) step = walker.step();
    return step;
  }
  std::string joined() const {
    std::string out;
    for (const auto& s : sink.log) out += (out.empty() ? "" : " ") + s;
    return out;
  }

  FakeTracks tracks;
  Recorder sink;
  uint8_t packet[16] = {};
  ClipWalker walker{tracks, sink, packet, sizeof(packet)};
};

}  // namespace

TEST(ClipIds, AreNeverZeroAndRoundTrip) {
  EXPECT_EQ(mediaoverlay::clipId(0, 0), 1u);
  const uint32_t id = mediaoverlay::clipId(7, 65533);
  EXPECT_EQ(mediaoverlay::clipIdSpine(id), 7u);
  EXPECT_EQ(mediaoverlay::clipIdIndex(id), 65533u);
}

TEST_F(ClipWalkerTest, FollowingClipsShareOneSeekAndTheGapGoesToTheEarlierClip) {
  const Clip clips[] = {clip(0, 100, 300), clip(0, 400, 500)};
  walker.start(SpineClips{3, clips, 2}, 0);
  EXPECT_EQ(run(), Step::NeedNext);
  EXPECT_TRUE(walker.wantsNext());
  walker.setNext(nullptr);
  EXPECT_EQ(run(), Step::Done);
  // The packet at 400 ended the first clip and starts the second.
  EXPECT_EQ(joined(), "S3.0@100 3.0:100 3.0:200 3.0:300 E3.0 C3.1@400 3.1:400 E3.1 R");
  EXPECT_EQ(tracks.tracks[0].seeks, 1);
  EXPECT_EQ(walker.step(), Step::Stopped);
}

TEST_F(ClipWalkerTest, ATrackChangeOrABackwardClipSeeks) {
  const Clip clips[] = {clip(0, 0, 200), clip(1, 100, 200), clip(1, 0, 100)};
  walker.start(SpineClips{0, clips, 3}, 0);
  walker.setNext(nullptr);
  EXPECT_EQ(run(), Step::Done);
  EXPECT_EQ(joined(), "S0.0@0 0.0:0 0.0:100 E0.0 S0.1@100 0.1:100 E0.1 S0.2@0 0.2:0 E0.2 R");
  EXPECT_EQ(tracks.opens, 2);
}

TEST_F(ClipWalkerTest, ASpineQueuedInTimeFollowsOnAcrossTheChapter) {
  const Clip first[] = {clip(0, 0, 200)};
  const Clip second[] = {clip(0, 400, 500)};
  walker.start(SpineClips{1, first, 1}, 0);
  const SpineClips next{2, second, 1};
  walker.setNext(&next);
  EXPECT_EQ(run(), Step::NeedNext);
  walker.setNext(nullptr);
  EXPECT_EQ(run(), Step::Done);
  // A gap of up to 5 s between chapters plays, with the earlier chapter's clip.
  EXPECT_EQ(joined(), "S1.0@0 1.0:0 1.0:100 1.0:200 1.0:300 E1.0 C2.0@400 2.0:400 E2.0 R");
}

TEST_F(ClipWalkerTest, ASpineQueuedLateStillFollowsOnWithoutASeek) {
  const Clip first[] = {clip(0, 0, 200)};
  const Clip second[] = {clip(0, 400, 500)};
  walker.start(SpineClips{1, first, 1}, 0);
  EXPECT_EQ(run(), Step::NeedNext);
  const SpineClips next{2, second, 1};
  walker.setNext(&next);
  walker.step();  // the spine moves on
  walker.setNext(nullptr);
  EXPECT_EQ(run(), Step::Done);
  // The first clip stopped at its own end; the gap is heard with the next chapter's clip.
  EXPECT_EQ(joined(), "S1.0@0 1.0:0 1.0:100 E1.0 C2.0@200 2.0:200 2.0:300 2.0:400 E2.0 R");
  EXPECT_EQ(tracks.tracks[0].seeks, 1);
}

TEST_F(ClipWalkerTest, ALongGapBetweenChaptersIsSkipped) {
  const Clip first[] = {clip(0, 0, 100)};
  const Clip second[] = {clip(0, 8000, 8100)};
  walker.start(SpineClips{1, first, 1}, 0);
  const SpineClips next{2, second, 1};
  walker.setNext(&next);
  run();
  walker.setNext(nullptr);
  EXPECT_EQ(run(), Step::Done);
  EXPECT_EQ(joined(), "S1.0@0 1.0:0 E1.0 S2.0@8000 2.0:8000 E2.0 R");
}

TEST_F(ClipWalkerTest, AClipToTheEndAndAClipPastTheEndOfTheTrack) {
  const Clip clips[] = {clip(1, 4800, CLIP_TO_END), clip(1, 9000, 9500)};
  walker.start(SpineClips{0, clips, 2}, 0);
  walker.setNext(nullptr);
  EXPECT_EQ(run(), Step::Done);
  // The second clip is beyond the 5 s track: it starts and ends with no audio.
  EXPECT_EQ(joined(), "S0.0@4800 0.0:4800 0.0:4900 E0.0 S0.1@5000 E0.1 R");
}

TEST_F(ClipWalkerTest, ARefusedEventStopsTheWalkUntilANewRun) {
  const Clip clips[] = {clip(0, 0, 300)};
  sink.refuseAfter = 1;
  walker.start(SpineClips{0, clips, 1}, 0);
  EXPECT_EQ(run(), Step::Stopped);
  EXPECT_FALSE(walker.wantsNext());
  sink.refuseAfter = -1;
  sink.log.clear();
  walker.start(SpineClips{0, clips, 1}, 0);
  walker.setNext(nullptr);
  EXPECT_EQ(run(), Step::Done);
  EXPECT_EQ(joined(), "S0.0@0 0.0:0 0.0:100 0.0:200 E0.0 R");
}

TEST_F(ClipWalkerTest, AMissingTrackFails) {
  const Clip clips[] = {clip(5, 0, 100)};
  walker.start(SpineClips{0, clips, 1}, 0);
  EXPECT_EQ(run(), Step::Failed);
}

TEST_F(ClipWalkerTest, StartingMidSpineSeeksToThatClip) {
  const Clip clips[] = {clip(0, 0, 100), clip(0, 100, 200), clip(0, 200, 300)};
  walker.start(SpineClips{4, clips, 3}, 2);
  walker.setNext(nullptr);
  EXPECT_EQ(run(), Step::Done);
  EXPECT_EQ(joined(), "S4.2@200 4.2:200 E4.2 R");
}

TEST_F(ClipWalkerTest, ASeekReadsThePrerollBeforeTheClip) {
  ClipWalker prerolled{tracks, sink, packet, sizeof(packet), 250};
  const Clip clips[] = {clip(0, 350, 500), clip(0, 500, 600), clip(1, 100, 200)};
  prerolled.start(SpineClips{0, clips, 3}, 0);
  prerolled.setNext(nullptr);
  ClipWalker::Step step = ClipWalker::Step::Busy;
  for (int limit = 1000; step == ClipWalker::Step::Busy && limit-- > 0;) step = prerolled.step();
  EXPECT_EQ(step, ClipWalker::Step::Done);
  // The clip is heard from the packet at 300, as without preroll; reading starts at the packet
  // that holds 50. The clip that follows on reads none; the other track's starts at its start.
  EXPECT_EQ(joined(), "S0.0@300 P0 P100 P200 0.0:300 0.0:400 E0.0 C0.1@500 0.1:500 E0.1 S0.2@100 P0 0.2:100 E0.2 R");
}
