#include "../src/activities/settings/AudiobookCoverCache.h"
#include <array>
#include <cassert>
#include <cstdio>
#include <vector>

int main() {
  using namespace audiobookcache;
  assert(!validDimensions(0,1) && !validDimensions(1,0));
  assert(!validDimensions(401,400) && !validDimensions(400,401));
  assert(validDimensions(400,400) && grayStride(400)*400==80000);
  assert(monoStride(400)*400==20000);
  assert(ink(0)==15 && ink(255)==0 && ink(127)==8 && ink(128)==7);
  // Odd-width rows must not share a nibble, and the low padding nibble
  // must not leak into the next row. Black is ink 15, white is ink 0.
  constexpr unsigned w=5,h=2;
  std::array<uint8_t,6> gray{};
  const uint8_t expected[h][w]={{15,0,8,7,15},{0,15,7,8,0}};
  for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x)
    pack(gray.data()+y*grayStride(w),x,expected[y][x]);
  assert(gray[0]==0xf0 && gray[1]==0x87 && gray[2]==0xf0);
  assert(gray[3]==0x0f && gray[4]==0x78 && gray[5]==0);
  for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x)
    assert(unpack(gray.data()+y*grayStride(w),x)==expected[y][x]);
  std::array<uint8_t,2> mono{255,255};
  toMono(gray.data(),mono.data(),w,h);
  assert(mono[0]==0xa8 && mono[1]==0x50);
  const auto digest=checksum(gray.data(),gray.size());
  for(size_t i=0;i<gray.size();++i){
    auto corrupt=gray;corrupt[i]^=1;
    assert(checksum(corrupt.data(),corrupt.size())!=digest);
  }
  // All 256 luminance values agree with the original monochrome fallback.
  for(unsigned v=0;v<256;++v)assert((ink(v)>=8)==(v<128));
  std::vector<uint8_t> maxGray(grayStride(400)*400,0xff),maxMono(monoStride(400)*400,0);
  toMono(maxGray.data(),maxMono.data(),400,400);
  for(auto b:maxMono)assert(b==0xff);
  std::puts("Audiobook cover cache: dimensions, nibble ordering, mono fallback and corruption checks passed");
}
