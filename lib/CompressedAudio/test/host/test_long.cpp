#include "CompressedAudio.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>
struct Source {
  FILE* f;
  uint64_t size, bytes = 0;
  unsigned reads = 0;
  bool fail = false, corruptTag = false, corrupted = false;
  int read(uint64_t at, uint8_t* p, size_t n) {
    ++reads;
    if (fail && reads > 2) return -1;
    if (at > size || n > size - at || fseek(f, long(at), SEEK_SET)) return -1;
    auto got = fread(p, 1, std::min<size_t>(n, 4096), f);
    if (corruptTag && at < 65536)
      for (size_t i = 0; i + 16 <= got; ++i) {
        if (!memcmp(p + i, "Info", 4) || !memcmp(p + i, "Xing", 4)) {
          // Make the frame and byte counts inconsistent with the actual file.
          memset(p + i + 8, 0xff, 8);
          corrupted = true;
          break;
        }
      }
    bytes += got;
    return int(got);
  }
};
static unsigned tone(const std::vector<uint8_t>& pcm) {
  auto sample = [&](size_t i) { return int16_t(uint16_t(pcm[i]) | (uint16_t(pcm[i + 1]) << 8)); };
  unsigned crossings = 0;
  for (size_t i = 2; i < pcm.size(); i += 2)
    if (sample(i - 2) <= 0 && sample(i) > 0) ++crossings;
  return crossings;
}

static void testMp3(const char* path, uint32_t expected, uint32_t tolerance, bool tones, size_t expectedChapters) {
  FILE* f = fopen(path, "rb");
  assert(f);
  assert(fseek(f, 0, SEEK_END) == 0);
  Source src{f, uint64_t(ftell(f))};
  assert(src.size > 2u * 1024u * 1024u);
  auto read = [&](uint64_t at, uint8_t* p, size_t n) { return src.read(at, p, n); };
  CompressedAudio dec;
  std::vector<uint8_t> pcm(32000);
  for (unsigned round = 0; round < 2; ++round) {
    src.fail = true;
    src.reads = 0;
    assert(!dec.open(CompressedAudio::Format::Mp3, src.size, read));
    src.fail = false;
    src.bytes = 0;
    src.reads = 0;
    unsigned progress = 0;
    assert(dec.open(CompressedAudio::Format::Mp3, src.size, read, [&](unsigned pct) {
      assert(pct >= progress && pct <= 100);
      progress = pct;
    }));
    assert(progress == 100);
    const uint32_t duration = dec.durationMs();
    printf("%s: %llu-byte MP3, opened %u ms with %llu bytes read, %u reads\n", path, (unsigned long long)src.size,
           duration, (unsigned long long)src.bytes, src.reads);
    fflush(stdout);
    assert(duration >= expected - tolerance && duration <= expected + tolerance);
    assert(src.bytes < 256u * 1024u);
    assert(dec.chapterCount() == expectedChapters);
    for (size_t i = 1; i < dec.chapterCount(); ++i)
      assert(dec.chapterMs(i) > dec.chapterMs(i - 1) && dec.chapterMs(i) < duration);
    if (expectedChapters) printf("  preserved %zu chapters\n", dec.chapterCount());
    if (expectedChapters == 3 && expected == 360000) {
      assert(dec.chapterMs(0) == 0 && dec.chapterMs(1) == 120000 && dec.chapterMs(2) == 240000);
    }
    assert(!dec.seekMs(duration));
    // Deliver the first PCM without reading the rest of the book.
    assert(dec.seekMs(0));
    assert(dec.read(pcm.data(), pcm.size()) == int(pcm.size()));
    assert(src.bytes < 320u * 1024u);
    if (tones) assert(std::abs(int(tone(pcm)) - 440) < 15);
    const uint32_t targets[] = {
        duration / 6, duration / 2, duration / 2 + 15000, duration / 2 + 1000, duration * 5 / 6, duration - 10000, 0};
    const unsigned hz[] = {440, 523, 523, 523, 659, 659, 440};
    for (size_t i = 0; i < sizeof(targets) / sizeof(targets[0]); ++i) {
      src.bytes = 0;
      src.reads = 0;
      assert(dec.seekMs(targets[i]));
      assert(dec.read(pcm.data(), pcm.size()) == int(pcm.size()));
      printf("  seek %u ms: %llu source bytes", targets[i], (unsigned long long)src.bytes);
      if (tones) {
        const unsigned actual = tone(pcm);
        printf(", tone=%u Hz", actual);
        assert(std::abs(int(actual) - int(hz[i])) < 15);
      }
      puts("");
      fflush(stdout);
      assert(src.bytes < 3u * 1024u * 1024u);
    }
    // Failed far-seek I/O must not prevent a subsequent successful seek.
    src.fail = true;
    src.reads = 3;
    assert(!dec.seekMs(duration * 5 / 6));
    assert(dec.read(pcm.data(), pcm.size()) < 0);
    src.fail = false;
    assert(dec.seekMs(0));
    assert(dec.read(pcm.data(), pcm.size()) == int(pcm.size()));
    if (expectedChapters > 2) {
      assert(dec.seekMs(dec.chapterMs(expectedChapters / 2)));
      assert(dec.read(pcm.data(), pcm.size()) == int(pcm.size()));
    }
    dec.close();
  }
  if (tones) {
    src.corruptTag = true;
    src.bytes = 0;
    src.reads = 0;
    assert(dec.open(CompressedAudio::Format::Mp3, src.size, read));
    if (src.corrupted) {
      const uint32_t duration = dec.durationMs();
      assert(duration >= expected - 8000 && duration <= expected + 8000);
      assert(src.bytes < 256u * 1024u);
      assert(dec.seekMs(duration / 2));
      assert(dec.read(pcm.data(), pcm.size()) == int(pcm.size()));
      assert(std::abs(int(tone(pcm)) - 523) < 15);
      puts("  malformed seek metadata: bounded fallback passed");
    }
    dec.close();
  }
  fclose(f);
}

int main(int argc, char** argv) {
  // --mp3 <file> <expected ms> <tolerance ms> <tones|chapter count> ...
  if (argc >= 6 && !strcmp(argv[1], "--mp3")) {
    assert((argc - 2) % 4 == 0);
    // Reject a large non-MP3 without scanning it.
    CompressedAudio invalid;
    size_t bytes = 0;
    assert(!invalid.open(CompressedAudio::Format::Mp3, 16u * 1024u * 1024u, [&](uint64_t, uint8_t* p, size_t n) {
      memset(p, 0, n);
      bytes += n;
      return int(n);
    }));
    assert(bytes < 64u * 1024u);
    for (int i = 2; i < argc; i += 4)
      testMp3(argv[i], uint32_t(std::strtoul(argv[i + 1], nullptr, 10)),
              uint32_t(std::strtoul(argv[i + 2], nullptr, 10)), !strcmp(argv[i + 3], "tones"),
              size_t(std::strtoul(argv[i + 3], nullptr, 10)));
    puts("Long MP3 bounded startup, playback, seeking and failed-I/O recovery passed");
    return 0;
  }
  assert(argc==4);
  const unsigned hours[]={1,10,20};
  for(int i=1;i<argc;++i){
    FILE* f=fopen(argv[i],"rb");assert(f);assert(fseek(f,0,SEEK_END)==0);
    Source src{f,uint64_t(ftell(f))};
    auto read=[&](uint64_t at,uint8_t* p,size_t n){return src.read(at,p,n);};
    CompressedAudio dec;
    unsigned progress=0;
    for(unsigned round=0;round<3;++round){
      src.fail=true;src.reads=0;
      assert(!dec.open(CompressedAudio::Format::Mp4,src.size,read));
      src.fail=false;src.reads=0;src.bytes=0;progress=0;
      assert(dec.open(CompressedAudio::Format::Mp4,src.size,read,[&](unsigned pct){assert(pct>=progress&&pct<=100);progress=pct;}));
      assert(progress==100);
      unsigned duration=dec.durationMs(),expected=hours[i-1]*3600000u;
      assert(duration>=expected-1000&&duration<=expected+1000);
      printf("%u h round %u: indexed %u ms with %llu bytes read, %u reads\n",hours[i-1],round+1,duration,(unsigned long long)src.bytes,src.reads);
      assert(src.bytes<1024u*1024u);
      for(uint32_t at:{0u,duration/2,duration-2000u,duration/4}){
        src.bytes=0;src.reads=0;
        assert(dec.seekMs(at));
        std::vector<uint8_t> pcm(32000);
        assert(dec.read(pcm.data(),pcm.size())==int(pcm.size()));
        printf("  seek %u ms: decoded one second, %llu source bytes\n",at,(unsigned long long)src.bytes);
        assert(src.bytes<1024u*1024u);
      }
      dec.close();
    }
    fclose(f);
  }
  puts("Long M4B random seeks, progress and repeated failed-open recovery passed");
}
