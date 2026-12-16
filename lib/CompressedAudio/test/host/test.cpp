#include "CompressedAudio.h"
#include "AudiobookTimeStretch.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <vector>
static int16_t pcm(const uint8_t* p){return int16_t(uint16_t(p[0])|(uint16_t(p[1])<<8));}
static size_t decodeAll(CompressedAudio& decoder,size_t limit){
  uint8_t buf[256];size_t total=0;int n;int peak=0;
  while((n=decoder.read(buf,sizeof(buf)))>0){
    assert(!(n&1));total+=n;assert(total<limit);
    for(int j=0;j<n;j+=2)peak=std::max(peak,std::abs(int(pcm(buf+j))));
  }
  assert(n==0&&peak>100);
  return total;
}
int main(int argc,char** argv){
  assert(argc==3||argc==5||argc==6);
  const unsigned expected=argc>=5?unsigned(std::strtoul(argv[3],nullptr,10)):24000;
  const unsigned chapters=argc>=5?unsigned(std::strtoul(argv[4],nullptr,10)):0;
  const unsigned chapterTolerance=argc==6?unsigned(std::strtoul(argv[5],nullptr,10)):0;
  for(int i=1;i<=2;i++){
    FILE* f=fopen(argv[i],"rb");assert(f);
    assert(fseek(f,0,SEEK_END)==0);long size=ftell(f);assert(size>0);
    CompressedAudio decoder;
    assert(decoder.open(i==1?CompressedAudio::Format::Mp3:CompressedAudio::Format::Mp4,size,
      [f](uint64_t at,uint8_t* p,size_t n)->int{
        if(fseek(f,long(at),SEEK_SET))return -1;
        return int(fread(p,1,std::min<size_t>(n,347),f));
      }));
    const auto duration=decoder.durationMs();
    printf("%s: duration=%u chapters=%zu\n",argv[i],duration,decoder.chapterCount());fflush(stdout);
    assert(duration>=expected-200&&duration<=expected+200);
    assert(decoder.chapterCount()==chapters);
    if(chapters==3){
      assert(decoder.chapterMs(0)==0);
      assert(std::abs(int(decoder.chapterMs(1))-30000)<=int(chapterTolerance));
      assert(std::abs(int(decoder.chapterMs(2))-60000)<=int(chapterTolerance));
    }
    const size_t total=decodeAll(decoder,size_t(expected+1000)*32);
    assert(total>size_t(expected-200)*32&&total<size_t(expected+200)*32);
    assert(!decoder.seekMs(duration));
    // Forward, backward, then restart; the remaining PCM must match the
    // requested time within a few MP3 reservoir/codec priming frames.
    for(uint32_t at:{expected*2/3,expected/3,0u}){
      assert(decoder.seekMs(at));
      size_t remaining=decodeAll(decoder,size_t(expected+1000)*32);
      size_t target=total-size_t(at)*32;
      printf("  seek %u ms -> %zu bytes expected %zu\n",at,remaining,target);fflush(stdout);
      assert(remaining+6400>=target&&remaining<=target+6400);
    }
    // Restart the actual compressed source at a nonzero source position,
    // then verify the time-stretch output length for every preset.
    assert(decoder.seekMs(expected/3));
    const size_t sourceFrames=decodeAll(decoder,size_t(expected+1000)*32)/2;
    AudiobookTimeStretch stretch;
    for(unsigned speed:{100u,125u,150u,200u}){
      assert(decoder.seekMs(expected/3));stretch.reset(speed);
      uint8_t data[256];size_t frames=0;int n;
      while((n=stretch.read(data,sizeof(data),&decoder,[](void* source,uint8_t* dst,size_t count){
        return static_cast<CompressedAudio*>(source)->read(dst,count);
      }))>0){assert(!(n&1));frames+=n/2;assert(frames<=sourceFrames);}
      assert(n==0&&frames==(sourceFrames*100+speed/2)/speed);
      printf("  speed %u%% -> %zu frames from %zu source frames\n",speed,frames,sourceFrames);
    }
    assert(decoder.seekMs(expected/3));
    stretch.reset(100);
    constexpr unsigned liveSpeeds[]={100,125,200,150,100,200,125};
    uint8_t liveData[256];int liveRead;size_t blocks=0,frames=0;
    do {
      stretch.setSpeed(liveSpeeds[(blocks/37)%7]);
      liveRead=stretch.read(liveData,sizeof(liveData),&decoder,[](void* source,uint8_t* dst,size_t count){
        return static_cast<CompressedAudio*>(source)->read(dst,count);
      });
      assert(liveRead>=0&&!(liveRead&1));frames+=liveRead/2;++blocks;
      assert(frames<=sourceFrames);
    }while(liveRead);
    const auto sourceUnits=uint64_t(sourceFrames)*100;
    const auto delivered=stretch.deliveredSourceUnits();
    assert(delivered<=sourceUnits+100&&delivered+100>=sourceUnits);
    printf("  seamless speed changes: %zu output frames, %llu source units\n",frames,
           static_cast<unsigned long long>(delivered));
    if(chapters==3){
      // Verify actual distinct tones immediately after seeking to each
      // chapter, not just that the remaining byte count is correct.
      for(unsigned c=0;c<3;++c){
        assert(decoder.seekMs(decoder.chapterMs(c)+500));
        std::vector<uint8_t> block(32000);
        assert(decoder.read(block.data(),block.size())==int(block.size()));
        unsigned crossings=0;
        int16_t prev=pcm(block.data());
        for(size_t j=2;j<block.size();j+=2){auto v=pcm(block.data()+j);if(prev<=0&&v>0)++crossings;prev=v;}
        const unsigned expectedHz[]={440,523,659};
        printf("  chapter %u tone=%u Hz\n",c+1,crossings);fflush(stdout);
        assert(crossings>=expectedHz[c]-15&&crossings<=expectedHz[c]+15);
      }
    }
    decoder.close();fclose(f);
  }
  puts("MP3 and AAC MP4 stream decode, repeated seeking and chapters passed");
}
