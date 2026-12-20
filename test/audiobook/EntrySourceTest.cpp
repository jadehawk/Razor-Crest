// A narration track is a stored entry read in place from the EPUB: these check that the readers
// see the entry as a whole file, never read outside it, and that clips decode to their length.
#include <AudioDecoder.h>
#include <ClipWalker.h>
#include <EntrySource.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <vector>

#include "Mp3Reader.h"
#include "Mp4Reader.h"
#include "ReaderTestSupport.h"

using namespace audiobook;

namespace {

constexpr size_t LEAD = 1000;

// The fixture between other bytes. MP3 frames follow it, so a read past the entry would find more audio.
struct Archive {
  std::vector<uint8_t> track;
  std::unique_ptr<MemorySource> source;
  uint64_t maxEnd = 0;

  explicit Archive(const char* fixture) : track(loadFixture(fixture)) {
    std::vector<uint8_t> bytes(LEAD, 0);
    bytes.insert(bytes.end(), track.begin(), track.end());
    const std::vector<uint8_t> mp3 = loadFixture("tone_cbr.mp3");
    bytes.insert(bytes.end(), mp3.begin(), mp3.end());
    source = std::make_unique<MemorySource>(std::move(bytes));
  }
};

// Records the furthest byte read.
class Watched final : public ByteSource {
 public:
  explicit Watched(ByteSource& inner) : inner_(inner) {}
  int readAt(const uint64_t pos, uint8_t* dst, const size_t len) override {
    const int n = inner_.readAt(pos, dst, len);
    if (n > 0) maxEnd = std::max<uint64_t>(maxEnd, pos + static_cast<uint64_t>(n));
    return n;
  }
  uint64_t size() const override { return inner_.size(); }
  uint64_t maxEnd = 0;

 private:
  ByteSource& inner_;
};

std::vector<std::vector<uint8_t>> packets(TrackReader& reader) {
  std::vector<std::vector<uint8_t>> out;
  uint8_t buf[MAX_PACKET_BYTES];
  uint64_t startMs = 0;
  int n = 0;
  while ((n = reader.nextPacket(buf, sizeof(buf), startMs)) > 0) out.emplace_back(buf, buf + n);
  EXPECT_EQ(n, 0);
  return out;
}

}  // namespace

TEST(EntrySource, ClampsReadsToTheEntry) {
  Archive archive("tone_vbr.mp3");
  mediaoverlay::EntrySource entry;
  entry.attach(archive.source.get(), LEAD, archive.track.size());
  EXPECT_EQ(entry.size(), archive.track.size());
  uint8_t buf[16];
  EXPECT_EQ(entry.readAt(archive.track.size(), buf, sizeof(buf)), 0);
  EXPECT_EQ(entry.readAt(UINT64_MAX, buf, sizeof(buf)), 0);
  ASSERT_EQ(entry.readAt(archive.track.size() - 3, buf, sizeof(buf)), 3);
  EXPECT_TRUE(std::equal(buf, buf + 3, archive.track.end() - 3));
  ASSERT_EQ(entry.readAt(0, buf, 4), 4);
  EXPECT_TRUE(std::equal(buf, buf + 4, archive.track.begin()));
}

TEST(EntrySource, AnMp3EntryReadsAsTheFileAndStaysInside) {
  Archive archive("tone_vbr.mp3");
  Watched watched(*archive.source);
  mediaoverlay::EntrySource entry;
  entry.attach(&watched, LEAD, archive.track.size());
  CachedReader cache;
  ASSERT_TRUE(cache.init(&entry, 4096));
  Mp3Reader inPlace;
  ASSERT_TRUE(inPlace.open(cache));

  MemorySource plainSource(archive.track);
  CachedReader plainCache;
  ASSERT_TRUE(plainCache.init(&plainSource, 4096));
  Mp3Reader plain;
  ASSERT_TRUE(plain.open(plainCache));

  EXPECT_EQ(packets(inPlace), packets(plain));
  EXPECT_LE(watched.maxEnd, LEAD + archive.track.size());
}

TEST(EntrySource, AnMp4EntryReadsAsTheFileAndStaysInside) {
  Archive archive("tone.m4a");
  Watched watched(*archive.source);
  mediaoverlay::EntrySource entry;
  entry.attach(&watched, LEAD, archive.track.size());
  CachedReader cache;
  ASSERT_TRUE(cache.init(&entry, 4096));
  Mp4Reader inPlace;
  ASSERT_TRUE(inPlace.open(entry, cache, false));

  MemorySource plainSource(archive.track);
  CachedReader plainCache;
  ASSERT_TRUE(plainCache.init(&plainSource, 4096));
  Mp4Reader plain;
  ASSERT_TRUE(plain.open(plainSource, plainCache, false));

  const auto got = packets(inPlace);
  EXPECT_FALSE(got.empty());
  EXPECT_EQ(got, packets(plain));
  EXPECT_LE(watched.maxEnd, LEAD + archive.track.size());
}

namespace {

// One track in place, as the narration reader task opens it.
class InPlaceTracks final : public mediaoverlay::TrackSource {
 public:
  InPlaceTracks(Archive& archive, const bool mp4) : archive_(archive), mp4_(mp4) {}
  TrackReader* open(const uint16_t track) override {
    if (track != 0) return nullptr;
    entry_.attach(archive_.source.get(), LEAD, archive_.track.size());
    if (!cache_.init(&entry_, 4096)) return nullptr;
    if (mp4_) {
      auto mp4 = std::make_unique<Mp4Reader>();
      if (!mp4->open(entry_, cache_, false)) return nullptr;
      aac = mp4->aacConfig();
      reader_ = std::move(mp4);
    } else {
      auto mp3 = std::make_unique<Mp3Reader>();
      if (!mp3->open(cache_)) return nullptr;
      index_.assign(mp3->frameIndexCapacity(), 0);
      mp3->useFrameIndex(index_.data(), index_.size());
      reader_ = std::move(mp3);
    }
    return reader_.get();
  }
  AacConfig aac;

 private:
  Archive& archive_;
  bool mp4_;
  mediaoverlay::EntrySource entry_;
  CachedReader cache_;
  std::unique_ptr<TrackReader> reader_;
  std::vector<uint32_t> index_;
};

// Decodes each clip's packets and adds up its audio, as the narration decoder task does.
class Decoding final : public mediaoverlay::ClipSink {
 public:
  explicit Decoding(InPlaceTracks& tracks) : tracks_(tracks) {}
  bool clipStart(const mediaoverlay::ClipStartEvent& event, const TrackReader& reader) override {
    if (event.seek) ready_ = started_ ? decoder_.flush() : decoder_.begin(reader.codec(), tracks_.aac);
    started_ = true;
    ms.push_back(0);
    return ready_;
  }
  bool packet(uint32_t, const uint8_t* data, const size_t length, uint64_t) override {
    PcmFormat format;
    const int frames = decoder_.decode(data, length, pcm_.data(), pcm_.size(), format);
    if (frames > 0) ms.back() += frames * 1000.0 / format.sampleRate;
    return true;
  }
  bool preroll(const uint8_t* data, const size_t length, uint64_t) override {
    PcmFormat format;
    decoder_.decode(data, length, pcm_.data(), pcm_.size(), format);
    return true;
  }
  bool clipEnd(uint32_t) override { return true; }
  bool runEnd() override { return ended = true; }
  std::vector<double> ms;
  bool ended = false;

 private:
  InPlaceTracks& tracks_;
  AudioDecoder decoder_;
  std::vector<int16_t> pcm_ = std::vector<int16_t>(MAX_DECODED_SAMPLES);
  bool ready_ = false;
  bool started_ = false;
};

mediaoverlay::Clip clip(const uint32_t begin, const uint32_t end) {
  mediaoverlay::Clip c;
  c.beginMs = begin;
  c.endMs = end;
  return c;
}

void expectClipLengths(const char* fixture, const bool mp4, const double packetMs) {
  Archive archive(fixture);
  InPlaceTracks tracks(archive, mp4);
  Decoding sink(tracks);
  std::vector<uint8_t> packet(MAX_PACKET_BYTES);
  // As the narration reader task: without the preroll the MP3 fixture loses 7 frames after a seek.
  mediaoverlay::ClipWalker walker(tracks, sink, packet.data(), packet.size(), 500);
  // Two clips that follow on, then one back near the start: a seek.
  const mediaoverlay::Clip clips[] = {clip(500, 900), clip(900, 1400), clip(200, 600)};
  walker.start(mediaoverlay::SpineClips{2, clips, 3}, 0);
  walker.setNext(nullptr);
  mediaoverlay::ClipWalker::Step step;
  while ((step = walker.step()) == mediaoverlay::ClipWalker::Step::Busy) {
  }
  ASSERT_EQ(step, mediaoverlay::ClipWalker::Step::Done) << fixture;
  ASSERT_TRUE(sink.ended);
  ASSERT_EQ(sink.ms.size(), 3u);
  // Each clip starts with the packet that holds its begin and ends at the first packet that starts
  // at or after its end: up to a packet more at each end.
  EXPECT_NEAR(sink.ms[0], 400.0, 2 * packetMs) << fixture;
  EXPECT_NEAR(sink.ms[1], 500.0, 2 * packetMs) << fixture;
  EXPECT_NEAR(sink.ms[2], 400.0, 2 * packetMs) << fixture;
  // Without the preroll the first packet after a seek is lost (7 for this MP3): more than a packet.
  EXPECT_GE(sink.ms[0], 400.0 - packetMs) << fixture;
  EXPECT_GE(sink.ms[2], 400.0 - packetMs) << fixture;
}

}  // namespace

TEST(EntrySource, Mp3ClipsDecodeToTheirLength) { expectClipLengths("tone_vbr.mp3", false, 1152 * 1000.0 / 44100); }

TEST(EntrySource, AacClipsDecodeToTheirLength) { expectClipLengths("tone.m4a", true, 1024 * 1000.0 / 22050); }
