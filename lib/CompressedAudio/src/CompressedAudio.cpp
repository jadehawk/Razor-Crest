#include "CompressedAudio.h"
#include <algorithm>
#include <cassert>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <utility>
#ifdef ARDUINO
#include <esp_heap_caps.h>
#endif
namespace {
void* codecAlloc(size_t n) {
  if (!n || n>4u*1024u*1024u) return nullptr;
#ifdef ARDUINO
  return heap_caps_malloc(n,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
#else
  return std::malloc(n);
#endif
}
void* codecRealloc(void* p,size_t n) {
  if (!n) {std::free(p);return nullptr;}
  if (n>4u*1024u*1024u) return nullptr;
#ifdef ARDUINO
  return heap_caps_realloc(p,n,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
#else
  return std::realloc(p,n);
#endif
}
void* codecCalloc(size_t n,size_t s) {
  if (!s||n>SIZE_MAX/s)return nullptr;
  void* p=codecAlloc(n*s);if(p)memset(p,0,n*s);return p;
}
}
extern "C" void* helix_malloc(int n){return n>0?codecAlloc(n):nullptr;}
extern "C" void helix_free(void* p){std::free(p);}
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3
#define MINIMP3_NO_SIMD
#include "minimp3.h"
#define malloc codecAlloc
#define calloc codecCalloc
#define realloc codecRealloc
#define MINIMP4_IMPLEMENTATION
#define bs_t minimp4_bs_t
#include "minimp4.h"
#undef bs_t
#undef malloc
#undef calloc
#undef realloc
#include "helix-aac/aacdec.h"
namespace {
constexpr unsigned OUT_RATE=16000;
constexpr size_t INPUT_CAP=16384;
constexpr unsigned INDEX_STRIDE=128;
constexpr size_t MAX_INDEX=16384;
constexpr size_t MAX_CHAPTERS=256;
constexpr uint64_t MP3_EXACT_LIMIT=2u*1024u*1024u;
constexpr unsigned MP3_PROBE_BINS=12;
constexpr unsigned MP3_RECENT_LIMIT=40;
constexpr unsigned MP3_LOCAL_SECONDS=48;
uint32_t be32(const uint8_t* p) { return (uint32_t(p[0])<<24)|(uint32_t(p[1])<<16)|(uint32_t(p[2])<<8)|p[3]; }
uint64_t be64(const uint8_t* p) { return (uint64_t(be32(p))<<32)|be32(p+4); }
uint32_t syncsafe(const uint8_t* p) {
  if ((p[0]|p[1]|p[2]|p[3])&0x80) return UINT32_MAX;
  return (uint32_t(p[0])<<21)|(uint32_t(p[1])<<14)|(uint32_t(p[2])<<7)|p[3];
}
constexpr unsigned AAC_RATES[]={96000,88200,64000,48000,44100,32000,24000,22050,16000,12000,11025,8000,7350};
}
struct CompressedAudio::Impl {
  Format format=Format::Mp3;
  ReadAt source;
  IndexProgress progress;
  unsigned lastProgress=0;
  void report(unsigned pct) { if(progress&&(pct==100||pct>=lastProgress+5)){lastProgress=pct;progress(pct);} }
  uint64_t size=0,pos=0;
  uint64_t skipBytes=0,totalFrames=0;
  unsigned sourceRate=0;
  struct Anchor { uint64_t frame,offset; };
  Anchor* anchors=nullptr;
  size_t anchorCount=0,anchorCapacity=0;
  // Long MP3s use the existing anchor allocation for a coarse seek map.
  bool fastMp3=false;
  uint64_t mp3Cursor=0;
  Anchor recent[MP3_RECENT_LIMIT]{};
  size_t recentCount=0;
  uint32_t chapters[MAX_CHAPTERS]{};
  size_t chapterCount=0;
  size_t buffered=0;
  bool decoded=false,failed=false;
  uint8_t input[INPUT_CAP]{};
  int16_t pcm[4096]{};
  uint8_t output[8192]{};
  size_t outPos=0,outSize=0;
  unsigned rate=0,weight=0;
  int64_t sum=0;
  mp3dec_t mp3{};
  MP4D_demux_t mp4{};
  // Separate cache for metadata, leaving the audio frame buffer untouched.
  uint8_t tableCache[8192]{};
  uint64_t cacheAt=UINT64_MAX;
  size_t cacheLen=0;
  uint32_t run=0,runFirstChunk=0,runEndChunk=0,runSamples=0;
  uint64_t runFirstSample=0,runEndSample=0;
  uint32_t nextSample=UINT32_MAX,currentChunk=UINT32_MAX;
  uint64_t nextOffset=0;
  bool mp4Open=false;
  HAACDecoder aac=nullptr;
  unsigned track=0,sample=0,count=0;
  ~Impl(){if(aac)AACFreeDecoder(aac);if(mp4Open)MP4D_close(&mp4);std::free(anchors);}
  bool addAnchor(uint64_t frame,uint64_t offset) {
    if(anchorCount==anchorCapacity) {
      size_t next=std::min(MAX_INDEX,anchorCapacity?anchorCapacity*2:size_t(128));
      if(next==anchorCapacity)return false;
      void* p=codecRealloc(anchors,next*sizeof(Anchor));
      if(!p)return false;
      anchors=static_cast<Anchor*>(p);anchorCapacity=next;
    }
    anchors[anchorCount++]={frame,offset};return true;
  }
  uint32_t durationMs() const {
    return sourceRate?uint32_t(std::min<uint64_t>(UINT32_MAX,totalFrames*1000/sourceRate)):0;
  }
  void addChapter(uint64_t ms) {
    if(chapterCount<MAX_CHAPTERS && ms<=UINT32_MAX) chapters[chapterCount++]=uint32_t(ms);
  }
  void finishChapters() {
    std::sort(chapters,chapters+chapterCount);
    chapterCount=std::unique(chapters,chapters+chapterCount)-chapters;
    while(chapterCount && chapters[chapterCount-1]>=durationMs()) --chapterCount;
    if(chapterCount && chapters[0]!=0 && chapterCount<MAX_CHAPTERS) {
      std::memmove(chapters+1,chapters,chapterCount*sizeof(uint32_t));chapters[0]=0;++chapterCount;
    }
  }
  // ID3v2.3/v2.4 CHAP: support ordinary, uncompressed and non-unsynchronized tags.
  void readId3Chapters(const uint8_t* tag,uint64_t end) {
    if((tag[3]!=3&&tag[3]!=4)||(tag[5]&0xc0))return;
    uint64_t at=10;
    end=std::min<uint64_t>(end,10+8u*1024u*1024u);
    for(unsigned i=0;i<4096&&at+10<=end;++i) {
      uint8_t h[10];if(!exact(at,h,10)||!h[0])break;
      uint32_t n=tag[3]==4?syncsafe(h+4):be32(h+4);
      if(!n||n>end-at-10)break;
      if(!memcmp(h,"CHAP",4)&&!h[9]&&n>=17) {
        uint8_t b[272];size_t take=std::min<size_t>(n,sizeof(b));
        if(exact(at+10,b,take)) {
          size_t j=0;while(j<take&&b[j])++j;
          if(j+17<=take)addChapter(be32(b+j+1));
        }
      }
      at+=10+n;
    }
  }
  // Nero chpl chapter list in moov/udta. Bound atom traversal and reads.
  void readMp4Chapters(uint64_t start,uint64_t end,unsigned depth) {
    if(depth>4)return;
    for(unsigned boxes=0;boxes<4096&&end-start>=8;++boxes) {
      uint8_t h[16];if(!exact(start,h,8))return;
      uint64_t len=be32(h);unsigned header=8;
      if(len==1){if(end-start<16||!exact(start+8,h+8,8))return;len=be64(h+8);header=16;}
      else if(!len)len=end-start;
      if(len<header||len>end-start)return;
      uint64_t at=start+header,last=start+len;
      if(!memcmp(h+4,"moov",4)||!memcmp(h+4,"udta",4))readMp4Chapters(at,last,depth+1);
      else if(!memcmp(h+4,"chpl",4)&&last-at>=9) {
        uint8_t pre[9];if(!exact(at,pre,9))return;at+=9;
        for(unsigned i=0;i<pre[8]&&last-at>=9;++i) {
          uint8_t e[9];if(!exact(at,e,9)||e[8]>last-at-9)return;
          addChapter(be64(e)/10000);at+=9+e[8];
        }
      }
      start+=len;
    }
  }
  // Use MiniMP3's existing header validation, length and resynchronization helpers.
  static int findMp3Frame(const uint8_t* h, size_t available, bool aligned, int& frameBytes) {
    frameBytes = 0;
    if (available < 4) return 0;
    if (aligned && hdr_valid(h) && HDR_GET_LAYER(h) == 1 && hdr_bitrate_kbps(h)) {
      frameBytes = hdr_frame_bytes(h, 0) + hdr_padding(h);
      if (frameBytes >= 4 && size_t(frameBytes) <= available) return 0;
      frameBytes = 0;
    }
    int freeBytes = 0;
    return mp3d_find_frame(h, int(available), &freeBytes, &frameBytes);
  }

  struct Mp3Scan {
    uint64_t first = 0, next = 0, samples = 0, bytes = 0;
  };

  // Shared header walker for exact short-file indexing, bounded probes and nearby seeks.
  bool walkMp3(uint64_t start, uint64_t end, uint64_t stopSamples, bool index, Mp3Scan& result) {
    uint64_t at = start, loaded = start;
    size_t filled = 0, used = 0;
    unsigned frameNo = 0;
    result = {};
    while (at < end && result.samples < stopSamples) {
      if (filled - used < 4096 && loaded < end) {
        filled -= used;
        memmove(input, input + used, filled);
        used = 0;
        size_t n = size_t(std::min<uint64_t>(INPUT_CAP - filled, end - loaded));
        if (!exact(loaded, input + filled, n)) return false;
        filled += n;
        loaded += n;
      }
      if (filled - used < 4) break;
      int frameBytes = 0;
      const uint8_t* h = input + used;
      int offset = findMp3Frame(h, filled - used, frameNo != 0, frameBytes);
      if (!frameBytes) {
        if (loaded == end) break;
        // Keep lookahead for a header straddling the next refill.
        size_t n = filled - used > 4096 ? filled - used - 4096 : 0;
        if (!n) return false;
        used += n;
        at += n;
        continue;
      }
      h += offset;
      if (HDR_GET_LAYER(h) != 1 || !hdr_bitrate_kbps(h)) return false;
      unsigned hz = hdr_sample_rate_hz(h), samples = hdr_frame_samples(h);
      if (!sourceRate) sourceRate = hz;
      if (hz != sourceRate || !samples) return false;
      if (!frameNo) result.first = at + offset;
      if (index && frameNo % INDEX_STRIDE == 0 && !addAnchor(result.samples, at + offset)) return false;
      result.samples += samples;
      result.bytes += frameBytes;
      ++frameNo;
      used += offset + frameBytes;
      at += offset + frameBytes;
      result.next = at;
      if (index && (frameNo & 1023) == 0) report(unsigned(at * 95 / size));
    }
    return result.samples != 0;
  }

  bool scanMp3(uint64_t start) {
    Mp3Scan result;
    if (!walkMp3(start, size, UINT64_MAX, true, result) || !anchorCount) return false;
    totalFrames = result.samples;
    pos = anchors[0].offset;
    buffered = 0;
    return true;
  }

  // Map a byte span to samples without overflowing a 64-bit intermediate.
  static uint64_t scale(uint64_t value, uint64_t numerator, uint64_t denominator) {
    if (!denominator || !numerator) return 0;
    if (value <= UINT64_MAX / numerator) return value * numerator / denominator;
    const double result = double(value) * double(numerator) / double(denominator);
    return result >= double(UINT64_MAX) ? UINT64_MAX : uint64_t(result);
  }

  bool prepareFastMp3(uint64_t start) {
    const size_t n = size_t(std::min<uint64_t>(INPUT_CAP, size - start));
    if (!exact(start, input, n)) return false;
    int frameBytes = 0;
    const int offset = findMp3Frame(input, n, false, frameBytes);
    if (!frameBytes) return false;
    const uint8_t* h = input + offset;
    if (HDR_GET_LAYER(h) != 1 || !hdr_bitrate_kbps(h)) return false;
    sourceRate = hdr_sample_rate_hz(h);
    const uint64_t frameSamples = hdr_frame_samples(h);
    if (!sourceRate || !frameSamples) return false;
    start += offset;
    uint64_t end = size, known = 0;
    uint8_t tail[3];
    if (size >= 128) {
      if (!exact(size - 128, tail, sizeof(tail))) return false;
      if (!memcmp(tail, "TAG", 3)) end -= 128;
    }
    if (end <= start) return false;
    const uint64_t audioEnd = end;
    uint32_t tagBytes = 0;
    const size_t tagAt =
        4 + (HDR_IS_CRC(h) ? 2 : 0) + (HDR_TEST_MPEG1(h) ? (HDR_IS_MONO(h) ? 17 : 32) : (HDR_IS_MONO(h) ? 9 : 17));
    // The Info/Xing frame was counted by the original scanner; retain that timeline.
    bool infoTag = false, hasToc = false;
    const uint8_t* toc = nullptr;
    if (size_t(frameBytes) >= tagAt + 8) {
      const uint8_t* tag = h + tagAt;
      infoTag = !memcmp(tag, "Info", 4);
      if (infoTag || !memcmp(tag, "Xing", 4)) {
        const uint32_t flags = be32(tag + 4);
        size_t at = tagAt + 8;
        const size_t required = at + ((flags & 1) ? 4 : 0) + ((flags & 2) ? 4 : 0) + ((flags & 4) ? 100 : 0);
        if (required <= size_t(frameBytes) && (flags & 1)) {
          uint32_t frames = be32(h + at);
          at += 4;
          if (frames) known = (uint64_t(frames) + 1) * frameSamples;
        }
        if (required <= size_t(frameBytes) && (flags & 2)) {
          tagBytes = be32(h + at);
          at += 4;
        }
        if (required <= size_t(frameBytes) && (flags & 4)) {
          toc = h + at;
          hasToc = std::is_sorted(toc, toc + 100) && toc[99] > toc[0];
        }
      }
    }
    // Copy nothing: consume the embedded TOC before reusing the input buffer.
    if (tagBytes) {
      // Reject inconsistent counts rather than trusting a truncated or stale tag.
      if (tagBytes >= uint32_t(frameBytes) && tagBytes <= audioEnd - start &&
          audioEnd - start - tagBytes <= MP3_EXACT_LIMIT)
        end = start + tagBytes;
      else
        known = 0;
    }
    const uint64_t averageBitrate = known ? scale(end - start, uint64_t(sourceRate) * 8, known) : 0;
    if (averageBitrate < 7000 || averageBitrate > 321000) known = 0;
    if (known && (infoTag || hasToc)) {
      if (!addAnchor(0, start)) return false;
      if (!infoTag) {
        for (unsigned i = 1; i < 100; ++i) {
          const uint64_t at = start + scale(end - start, toc[i], 256);
          if (!addAnchor(scale(known, i, 100), at)) return false;
        }
      }
      if (!addAnchor(known, end)) return false;
      totalFrames = known;
    } else {
      // Keep startup I/O bounded even for tagless VBR: sample twelve windows.
      end = audioEnd;
      if (!addAnchor(0, start)) return false;
      uint64_t estimated = 0;
      for (unsigned i = 0; i < MP3_PROBE_BINS; ++i) {
        uint64_t a = start + scale(end - start, i, MP3_PROBE_BINS);
        uint64_t b = start + scale(end - start, i + 1, MP3_PROBE_BINS);
        uint64_t mid = a + (b - a) / 2;
        uint64_t off = mid - start > INPUT_CAP / 2 ? mid - INPUT_CAP / 2 : start;
        Mp3Scan probe;
        if (!walkMp3(off, off + std::min<uint64_t>(end - off, INPUT_CAP), UINT64_MAX, false, probe) || !probe.bytes)
          return false;
        const uint64_t samples = scale(b - a, probe.samples, probe.bytes);
        if (samples > UINT64_MAX / 1000 - estimated) return false;
        estimated += samples;
        if (!addAnchor(estimated, b)) return false;
      }
      if (!estimated) return false;
      if (known)
        for (size_t i = 1; i < anchorCount; ++i) anchors[i].frame = scale(anchors[i].frame, known, estimated);
      totalFrames = known ? known : estimated;
    }
    if (!totalFrames || totalFrames > UINT64_MAX / 1000) return false;
    fastMp3 = true;
    mp3Cursor = 0;
    pos = start;
    buffered = 0;
    recent[0] = {0, start};
    recentCount = 1;
    return true;
  }

  void rememberMp3Point(uint64_t frame, uint64_t offset) {
    if (!fastMp3 || offset >= size) return;
    if (recentCount &&
        (frame <= recent[recentCount - 1].frame || frame - recent[recentCount - 1].frame < uint64_t(sourceRate) * 2))
      return;
    if (recentCount == MP3_RECENT_LIMIT) {
      memmove(recent, recent + 1, (MP3_RECENT_LIMIT - 1) * sizeof(Anchor));
      --recentCount;
    }
    recent[recentCount++] = {frame, offset};
  }

  size_t anchorAtOrBefore(uint64_t frame) const {
    size_t i = 0, lo = 0, hi = anchorCount;
    while (lo < hi) {
      size_t mid = lo + (hi - lo) / 2;
      if (anchors[mid].frame <= frame) {
        i = mid;
        lo = mid + 1;
      } else
        hi = mid;
    }
    return i;
  }

  bool fastMp3Seek(uint64_t warm, uint64_t target, Anchor& point) {
    point = anchors[0];
    bool local = warm == 0;
    // The recent frame boundaries share the playback clock, including after an approximate seek.
    for (size_t i = recentCount; !local && i > 0; --i) {
      const Anchor anchor = recent[i - 1];
      if (anchor.frame > warm) continue;
      if (warm - anchor.frame > uint64_t(sourceRate) * MP3_LOCAL_SECONDS) break;
      if (anchor.frame == warm) {
        point = anchor;
        local = true;
        break;
      }
      Mp3Scan scan;
      if (walkMp3(anchor.offset, anchor.offset + std::min(size - anchor.offset, MP3_EXACT_LIMIT), warm - anchor.frame,
                  false, scan) &&
          scan.first == anchor.offset && scan.samples >= warm - anchor.frame && anchor.frame + scan.samples <= target &&
          scan.next < size) {
        point = {anchor.frame + scan.samples, scan.next};
        local = true;
      }
      break;
    }
    if (!local) {
      const size_t i = anchorAtOrBefore(warm);
      const Anchor a = anchors[i], b = anchors[std::min(i + 1, anchorCount - 1)];
      uint64_t off = a.offset;
      if (b.frame > a.frame) off += scale(b.offset - a.offset, warm - a.frame, b.frame - a.frame);
      // Resync to a real MPEG frame; the distant timestamp is approximate.
      if (off >= size) return false;
      const size_t n = size_t(std::min<uint64_t>(INPUT_CAP, size - off));
      if (!exact(off, input, n)) return false;
      int bytes = 0;
      const int offset = findMp3Frame(input, n, false, bytes);
      const uint8_t* h = input + offset;
      if (!bytes || HDR_GET_LAYER(h) != 1 || !hdr_bitrate_kbps(h) || hdr_sample_rate_hz(h) != sourceRate) return false;
      point = {warm, off + offset};
      recentCount = 0;
    } else {
      while (recentCount && recent[recentCount - 1].frame > point.frame) --recentCount;
    }
    rememberMp3Point(point.frame, point.offset);
    return true;
  }
  bool exact(uint64_t at,void* dst,size_t n){
    if(at>size||n>size-at)return false;
    auto* p=static_cast<uint8_t*>(dst);
    while(n){int r=source(at,p,n);if(r<=0||size_t(r)>n)return false;at+=r;p+=r;n-=r;}
    return true;
  }
  bool tableRead(uint64_t at,void* dst,size_t n) {
    if(at>size||n>size-at)return false;
    auto* out=static_cast<uint8_t*>(dst);
    while(n){
      if(cacheAt==UINT64_MAX||at<cacheAt||at-cacheAt>=cacheLen){
        cacheAt=at-at%sizeof(tableCache);
        cacheLen=size_t(std::min<uint64_t>(sizeof(tableCache),size-cacheAt));
        if(!exact(cacheAt,tableCache,cacheLen)){cacheAt=UINT64_MAX;return false;}
      }
      size_t off=size_t(at-cacheAt),take=std::min(n,cacheLen-off);
      memcpy(out,tableCache+off,take);out+=take;at+=take;n-=take;
    }
    return true;
  }
  static int readMp4(int64_t at,void* dst,size_t n,void* ctx){
    return at<0||!static_cast<Impl*>(ctx)->tableRead(uint64_t(at),dst,n)?1:0;
  }
  bool sampleSize(const MP4D_track_t& t,uint32_t index,uint32_t& bytes){
    if(index>=t.sample_count)return false;
    if(!t.sd_size_bits){bytes=t.sd_constant_size;return bytes>0;}
    uint8_t b[4]{};
    uint64_t bit=uint64_t(index)*t.sd_size_bits;
    unsigned n=t.sd_size_bits==4?1:t.sd_size_bits/8;
    if(!tableRead(t.sd_size_at+bit/8,b,n))return false;
    if(t.sd_size_bits==4)bytes=(index&1)?b[0]&15:b[0]>>4;
    else if(n==1)bytes=b[0];
    else if(n==2)bytes=(unsigned(b[0])<<8)|b[1];
    else bytes=be32(b);
    return bytes>0;
  }
  bool mapEntry(const MP4D_track_t& t,uint32_t i,uint32_t& first,uint32_t& per){
    uint8_t b[12];
    if(i>=t.sample_to_chunk_count||!tableRead(t.sd_map_at+uint64_t(i)*12,b,sizeof(b)))return false;
    first=be32(b);per=be32(b+4);
    return first>0&&first<=t.chunk_count&&per>0&&be32(b+8)==1;
  }
  bool selectRun(const MP4D_track_t& t,uint32_t index){
    if(runSamples&&index>=runFirstSample&&index<runEndSample)return true;
    if(!runSamples||index<runFirstSample){run=0;runFirstSample=0;}
    else {++run;runFirstSample=runEndSample;}
    runSamples=0;
    for(;run<t.sample_to_chunk_count;++run){
      uint32_t first,per,end=t.chunk_count+1,unused;
      if(t.chunk_count==UINT32_MAX||!mapEntry(t,run,first,per))return false;
      if(!run&&first!=1)return false;
      if(run+1<t.sample_to_chunk_count&&!mapEntry(t,run+1,end,unused))return false;
      if(end<=first)return false;
      uint64_t span=uint64_t(end-first)*per;
      if(runFirstSample>t.sample_count||span>t.sample_count-runFirstSample)return false;
      runEndSample=runFirstSample+span;
      if(index<runEndSample){
        runFirstChunk=first-1;runEndChunk=end-1;runSamples=per;return true;
      }
      runFirstSample=runEndSample;
    }
    return false;
  }
  bool frameOffset(uint32_t index,uint64_t& at,uint32_t& bytes){
    const auto& t=mp4.track[track];
    if(index>=count||!selectRun(t,index)||!sampleSize(t,index,bytes))return false;
    uint64_t relative=index-runFirstSample;
    uint32_t chunk=runFirstChunk+uint32_t(relative/runSamples);
    uint32_t first=uint32_t(runFirstSample+(relative/runSamples)*runSamples);
    if(chunk>=runEndChunk||chunk>=t.chunk_count)return false;
    if(chunk==currentChunk&&index==nextSample)at=nextOffset;
    else {
      uint8_t b[8];
      if(!tableRead(t.sd_chunk_at+uint64_t(chunk)*t.sd_chunk_bytes,b,t.sd_chunk_bytes))return false;
      at=t.sd_chunk_bytes==8?be64(b):be32(b);
      if(!t.sd_size_bits){
        uint64_t skip=uint64_t(index-first)*t.sd_constant_size;
        if(at>size||skip>size-at)return false;
        at+=skip;
      }else for(uint32_t j=first;j<index;++j){
        uint32_t n;
        if(!sampleSize(t,j,n)||at>size||n>size-at)return false;
        at+=n;
      }
    }
    if(at>size||bytes>size-at)return false;
    currentChunk=chunk;nextSample=index+1;nextOffset=at+bytes;
    return true;
  }
  bool openMp3(){
    mp3dec_init(&mp3);
    uint8_t tag[10]{};
    if(size>=10&&exact(0,tag,10)&&!memcmp(tag,"ID3",3)){
      if((tag[6]|tag[7]|tag[8]|tag[9])&0x80)return false;
      pos=10u+(uint32_t(tag[6])<<21)+(uint32_t(tag[7])<<14)+(uint32_t(tag[8])<<7)+tag[9]+((tag[3]==4&&(tag[5]&0x10))?10u:0u);
      if(pos>size)return false;
      readId3Chapters(tag,pos);
    }
    return pos<size&&(size-pos>MP3_EXACT_LIMIT?prepareFastMp3(pos):scanMp3(pos));
  }
  bool openMp4(){
    if(size>INT64_MAX)return false;
    // MP4D_close is idempotent; also clean partially parsed objects.
    mp4Open=true;report(10);
    if(!MP4D_open(&mp4,readMp4,this,int64_t(size))){std::printf("AUDIO MP4: container parse failed\n");return false;}
    report(40);
    for(unsigned i=0;i<mp4.track_count;++i){
      const auto& t=mp4.track[i];
      if(t.handler_type!=MP4D_HANDLER_TYPE_SOUN||t.object_type_indication!=MP4_OBJECT_TYPE_AUDIO_ISO_IEC_14496_3||!t.dsi||t.dsi_bytes<2||!t.sample_count)continue;
      unsigned aot=t.dsi[0]>>3,idx=((t.dsi[0]&7)<<1)|(t.dsi[1]>>7),ch=(t.dsi[1]>>3)&15;
      if(aot!=2||idx>=sizeof(AAC_RATES)/sizeof(AAC_RATES[0])||ch<1||ch>2||(t.dsi[1]&4)){
        std::printf("AUDIO MP4: unsupported AAC configuration profile=%u rate_index=%u channels=%u\n",aot,idx,ch);continue;
      }
      aac=AACInitDecoder();if(!aac){std::printf("AUDIO MP4: AAC allocation failed\n");return false;}
      AACFrameInfo params{};params.profile=AAC_PROFILE_LC;params.nChans=ch;params.sampRateCore=AAC_RATES[idx];
      if(AACSetRawBlockParams(aac,0,&params)!=ERR_AAC_NONE){std::printf("AUDIO MP4: AAC setup failed\n");return false;}
      track=i;count=t.sample_count;sourceRate=AAC_RATES[idx];
      totalFrames=uint64_t(count)*1024;
      if(!t.sd_sizes_present||!t.sd_chunks_present||!t.sd_map_present){std::printf("AUDIO MP4: missing sample tables\n");return false;}
      report(60);
      uint64_t at;uint32_t bytes;
      if(!frameOffset(0,at,bytes)||bytes>INPUT_CAP||!frameOffset(count-1,at,bytes)||bytes>INPUT_CAP){
        std::printf("AUDIO MP4: invalid sample mapping\n");return false;
      }
      runSamples=0;currentChunk=nextSample=UINT32_MAX;
      std::printf("AUDIO MP4: samples=%u chunks=%u map=%u size_bits=%u cache=%u rate=%u\n",
        count,t.chunk_count,t.sample_to_chunk_count,t.sd_size_bits,unsigned(sizeof(tableCache)),sourceRate);
      report(85);readMp4Chapters(0,size,0);return true;
    }
    return false;
  }
  bool convert(unsigned frames,unsigned channels,unsigned hz){
    if(!frames||channels<1||channels>2||hz<7350||hz>96000||(rate&&rate!=hz)||uint64_t(frames)*channels>4096)return false;
    rate=hz;outPos=outSize=0;
    for(unsigned i=0;i<frames;++i){
      int32_t mono=channels==1?pcm[i]:(int32_t(pcm[2*i])+pcm[2*i+1])/2;
      unsigned left=OUT_RATE;
      while(left){
        unsigned take=std::min(left,rate-weight);
        sum+=int64_t(mono)*take;weight+=take;left-=take;
        if(weight==rate){
          if(outSize+2>sizeof(output))return false;
          uint16_t value=uint16_t(int16_t(sum/rate));
          output[outSize++]=uint8_t(value);output[outSize++]=uint8_t(value>>8);sum=0;weight=0;
        }
      }
    }
    decoded=true;return true;
  }
  bool seekMs(uint32_t ms) {
    if(!sourceRate||ms>=durationMs())return false;
    const uint64_t target=uint64_t(ms)*sourceRate/1000;
    uint64_t base=0;
    if(format==Format::Mp3) {
      // Start at least one second before the target to refill MP3 reservoir.
      uint64_t warm=target>sourceRate?target-sourceRate:0;
      if(fastMp3) {
        Anchor point;
        if(!fastMp3Seek(warm,target,point)) {
          // Probing may have overwritten compressed input from the previous position.
          failed=true;buffered=outPos=outSize=0;return false;
        }
        base=point.frame;pos=point.offset;mp3Cursor=base;
      } else {
        const size_t i=anchorAtOrBefore(warm);
        base=anchors[i].frame;pos=anchors[i].offset;
      }
      buffered=0;
      mp3dec_init(&mp3);
    } else {
      uint64_t frame=target/1024;
      sample=unsigned(frame>2?frame-2:0);base=uint64_t(sample)*1024;
      if(AACFlushCodec(aac)!=ERR_AAC_NONE)return false;
      currentChunk=nextSample=UINT32_MAX;
    }
    outPos=outSize=0;rate=weight=0;sum=0;decoded=failed=false;
    skipBytes=((target-base)*OUT_RATE/sourceRate)*2;
    return true;
  }
  int decodeMp3(){
    for(unsigned attempt=0;attempt<32;++attempt){
      if(pos<size&&buffered<INPUT_CAP){
        size_t want=size_t(std::min<uint64_t>(INPUT_CAP-buffered,size-pos));
        if(!exact(pos,input+buffered,want))return -1;
        buffered+=want;pos+=want;
      }
      if(!buffered)return decoded?0:-1;
      mp3dec_frame_info_t info{};
      int frames=mp3dec_decode_frame(&mp3,input,int(buffered),pcm,&info);
      if(info.frame_bytes<0||size_t(info.frame_bytes)>buffered)return -1;
      // Reservoir-dependent frames may produce no PCM after a seek. Count
      // their nominal time during pre-roll, or the skip would overshoot.
      if(!frames&&skipBytes&&info.layer==3&&info.hz==int(sourceRate)&&
         info.channels>=1&&info.channels<=2&&info.frame_offset>=0&&
         info.frame_bytes-info.frame_offset>=4&&
         hdr_valid(input+info.frame_offset)) {
        frames=hdr_frame_samples(input+info.frame_offset);
        if(frames>0&&frames*info.channels<=int(sizeof(pcm)/sizeof(pcm[0])))
          memset(pcm,0,frames*info.channels*sizeof(int16_t));
        else return -1;
      }
      if(info.frame_bytes){buffered-=info.frame_bytes;memmove(input,input+info.frame_bytes,buffered);}
      if(frames>0) {
        if(info.hz!=int(sourceRate)||!convert(frames,info.channels,info.hz))return -1;
        if(fastMp3) {
          mp3Cursor+=frames;
          rememberMp3Point(mp3Cursor,pos-buffered);
        }
        return 1;
      }
      if(pos==size&&(!buffered||!info.frame_bytes))return decoded?0:-1;
      if(!info.frame_bytes&&buffered==INPUT_CAP)return -1;
    }
    return -1;
  }
  int decodeMp4(){
    if(sample==count)return decoded?0:-1;
    uint64_t at=0;uint32_t bytes=0;
    if(!frameOffset(sample,at,bytes)||bytes>INPUT_CAP||!exact(at,input,bytes))return -1;
    ++sample;unsigned char* ptr=input;int left=int(bytes);
    if(AACDecode(aac,&ptr,&left,pcm)!=ERR_AAC_NONE)return -1;
    AACFrameInfo info{};AACGetLastFrameInfo(aac,&info);
    if(info.nChans<1||info.nChans>2||info.outputSamps<=0||info.outputSamps%info.nChans)return -1;
    return convert(info.outputSamps/info.nChans,info.nChans,info.sampRateOut)?1:-1;
  }
};
CompressedAudio::~CompressedAudio(){close();}
void CompressedAudio::close(){if(impl_){impl_->~Impl();std::free(impl_);impl_=nullptr;}}
bool CompressedAudio::open(Format f,uint64_t size,ReadAt read,IndexProgress progress){
  close();if(!read||!size)return false;
  void* p=codecAlloc(sizeof(Impl));if(!p)return false;
  impl_=new(p) Impl;impl_->format=f;impl_->size=size;impl_->source=std::move(read);impl_->progress=std::move(progress);
  if(!(f==Format::Mp3?impl_->openMp3():impl_->openMp4())){close();return false;}
  impl_->finishChapters();impl_->report(100);impl_->progress={};return true;
}
int CompressedAudio::read(uint8_t* dst,size_t bytes){
  if(!impl_||!dst||bytes>INT_MAX||impl_->failed)return -1;
  auto& d=*impl_;size_t done=0;
  while(done<bytes){
    if(d.outPos==d.outSize){
      int r=d.format==Format::Mp3?d.decodeMp3():d.decodeMp4();
      if(r<0){d.failed=true;return done?int(done):-1;}
      if(!r){if(d.skipBytes){d.failed=true;return done?int(done):-1;}break;}
    }
    if(d.skipBytes) {
      size_t skip=size_t(std::min<uint64_t>(d.skipBytes,d.outSize-d.outPos));
      d.outPos+=skip;d.skipBytes-=skip;
      if(d.outPos==d.outSize)continue;
    }
    size_t n=std::min(bytes-done,d.outSize-d.outPos);
    memcpy(dst+done,d.output+d.outPos,n);done+=n;d.outPos+=n;
  }
  return int(done);
}
bool CompressedAudio::seekMs(uint32_t ms){return impl_&&impl_->seekMs(ms);}
uint32_t CompressedAudio::durationMs() const{return impl_?impl_->durationMs():0;}
size_t CompressedAudio::chapterCount() const{return impl_?impl_->chapterCount:0;}
uint32_t CompressedAudio::chapterMs(size_t i) const{return impl_&&i<impl_->chapterCount?impl_->chapters[i]:0;}
