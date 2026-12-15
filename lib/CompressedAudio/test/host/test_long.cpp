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
  uint64_t size,bytes=0;
  unsigned reads=0;
  bool fail=false;
  int read(uint64_t at,uint8_t* p,size_t n){
    ++reads;
    if(fail&&reads>2)return -1;
    if(at>size||n>size-at||fseek(f,long(at),SEEK_SET))return -1;
    auto got=fread(p,1,std::min<size_t>(n,4096),f);
    bytes+=got;return int(got);
  }
};
int main(int argc,char** argv){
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
