#include "AudiobookMetadata.h"
#include <algorithm>
#include <cstring>
#include <utility>

namespace {
using Meta=AudiobookMetadata;
constexpr uint32_t MaxCover=4*1024*1024;
uint32_t be32(const uint8_t* p){return uint32_t(p[0])<<24|uint32_t(p[1])<<16|uint32_t(p[2])<<8|p[3];}
uint32_t safe32(const uint8_t* p){return (p[0]|p[1]|p[2]|p[3])&128?UINT32_MAX:uint32_t(p[0])<<21|uint32_t(p[1])<<14|uint32_t(p[2])<<7|p[3];}
struct Parser {
  const CompressedAudio::ReadAt& read;
  uint64_t size;
  Meta result;
  unsigned boxes=0;
  bool exact(uint64_t at,void* dst,size_t n){
    if(at>size||n>size-at)return false;
    auto* out=static_cast<uint8_t*>(dst);
    while(n){int k=read(at,out,n);if(k<=0||size_t(k)>n)return false;at+=k;out+=k;n-=k;}
    return true;
  }
  void cover(uint64_t at,uint64_t n){
    if(result.coverBytes||n<8||n>MaxCover)return;
    uint8_t h[8];if(!exact(at,h,8))return;
    if(h[0]==0xff&&h[1]==0xd8)result.cover=Meta::Cover::Jpeg;
    else if(!memcmp(h,"\x89PNG\r\n\x1a\n",8))result.cover=Meta::Cover::Png;
    else return;
    result.coverOffset=at;result.coverBytes=uint32_t(n);
  }
  static void utf8(std::string& out,unsigned c){
    if(c<32||c==127)return;
    if(c<128)out+=char(c);
    else if(c<2048){out+=char(0xc0|(c>>6));out+=char(0x80|(c&63));}
    else if(c<65536){out+=char(0xe0|(c>>12));out+=char(0x80|((c>>6)&63));out+=char(0x80|(c&63));}
    else if(c<=0x10ffff){out+=char(0xf0|(c>>18));out+=char(0x80|((c>>12)&63));out+=char(0x80|((c>>6)&63));out+=char(0x80|(c&63));}
  }
  std::string text(uint64_t at,uint64_t len,bool id3){
    uint8_t b[512];size_t n=size_t(std::min<uint64_t>(len,sizeof(b)));
    if(!n||!exact(at,b,n))return {};
    std::string out;size_t i=0;unsigned enc=id3?b[i++]:3;
    if(enc==1||enc==2){
      bool le=false;
      if(enc==1){if(n-i<2)return {};le=b[i]==0xff&&b[i+1]==0xfe;if(!le&&!(b[i]==0xfe&&b[i+1]==0xff))return {};i+=2;}
      auto get=[&](size_t j){return le?unsigned(b[j])|(unsigned(b[j+1])<<8):(unsigned(b[j])<<8)|b[j+1];};
      while(i+1<n){unsigned c=get(i);i+=2;if(!c)break;if(c>=0xd800&&c<=0xdbff&&i+1<n){unsigned d=get(i);if(d>=0xdc00&&d<=0xdfff){c=0x10000+((c-0xd800)<<10)+d-0xdc00;i+=2;}}if(c<0xd800||c>0xdfff)utf8(out,c);}
    }else if(enc==0||enc==3){
      for(;i<n&&b[i];++i){if(enc==0)utf8(out,b[i]);else if(b[i]>=32&&b[i]!=127)out+=char(b[i]);}
    }
    return out;
  }
  void apic(uint64_t at,uint32_t n){
    // MIME and description are bounded independently of the image payload.
    uint8_t b[1024];size_t take=std::min<size_t>(n,sizeof(b));
    if(take<8||!exact(at,b,take)||b[0]>3)return;
    size_t i=1;while(i<take&&b[i])++i;
    if(i+2>=take)return;
    ++i;const unsigned type=b[i++];
    if(type!=3&&type!=0)return;
    if(b[0]==1||b[0]==2){while(i+1<take&&(b[i]||b[i+1]))i+=2;i+=2;}
    else {while(i<take&&b[i])++i;++i;}
    if(i<take&&i<n)cover(at+i,n-i);
  }
  void id3UserText(uint64_t at,uint32_t n){
    uint8_t b[512];const size_t take=std::min<size_t>(n,sizeof(b));
    if(take<4||!exact(at,b,take)||(b[0]!=0&&b[0]!=3))return;
    size_t i=1;while(i<take&&b[i])++i;
    if(i==take)return;
    std::string name(reinterpret_cast<char*>(b+1),i-1);
    for(char& c:name)if(c>='A'&&c<='Z')c+=('a'-'A');
    if(name!="narrator")return;
    std::string value;
    for(++i;i<take&&b[i];++i){if(b[0]==0)utf8(value,b[i]);else if(b[i]>=32&&b[i]!=127)value+=char(b[i]);}
    result.narrator=std::move(value);
  }
  void id3(){
    uint8_t h[10];if(!exact(0,h,10)||memcmp(h,"ID3",3)||(h[3]!=3&&h[3]!=4)||(h[5]&0xc0))return;
    const unsigned version=h[3];uint64_t end=10ull+safe32(h+6);
    if(end>size||end>16*1024*1024)return;
    for(uint64_t at=10;at+10<=end&&boxes++<4096;){
      if(!exact(at,h,10)||!h[0])break;
      uint32_t n=version==4?safe32(h+4):be32(h+4);
      if(!n||n>end-at-10)break;
      if(!h[9]){
        if(!memcmp(h,"TIT2",4))result.title=text(at+10,n,true);
        else if(!memcmp(h,"TPE1",4))result.author=text(at+10,n,true);
        else if(!memcmp(h,"APIC",4))apic(at+10,n);
        else if(!memcmp(h,"TXXX",4))id3UserText(at+10,n);
      }
      at+=10+n;
    }
  }
  void freeform(uint64_t at,uint64_t end){
    std::string name,value;
    for(unsigned i=0;i<16&&end-at>=8;++i){
      uint8_t h[8];if(!exact(at,h,8))return;
      const uint32_t n=be32(h),type=be32(h+4);
      if(n<8||n>end-at)return;
      if(type==0x6e616d65&&n>=12)name=text(at+12,n-12,false);
      else if(type==0x64617461&&n>=16)value=text(at+16,n-16,false);
      at+=n;
    }
    for(char& c:name)if(c>='A'&&c<='Z')c+=('a'-'A');
    if(name=="narrator"&&!value.empty())result.narrator=std::move(value);
  }
  void atoms(uint64_t at,uint64_t end,unsigned depth,uint32_t item=0){
    if(depth>7)return;
    while(end-at>=8&&boxes++<8192){
      uint8_t h[16];if(!exact(at,h,8))return;
      uint64_t n=be32(h);unsigned header=8;uint32_t type=be32(h+4);
      if(n==1){if(end-at<16||!exact(at+8,h+8,8))return;n=(uint64_t(be32(h+8))<<32)|be32(h+12);header=16;}
      else if(!n)n=end-at;
      if(n<header||n>end-at)return;
      const auto body=at+header,last=at+n;
      if(type==0x6d6f6f76||type==0x75647461||type==0x696c7374)atoms(body,last,depth+1);
      else if(type==0x6d657461&&last-body>=4)atoms(body+4,last,depth+1);
      else if(type==0x2d2d2d2d)freeform(body,last);
      else if(type==0xa96e616d||type==0xa9415254||type==0x61415254||type==0xa96e7274||type==0xa9616c62||type==0xa9777274||type==0x636f7672)
        atoms(body,last,depth+1,type);
      else if(type==0x64617461&&item&&last-body>=8){
        uint64_t start=body+8,len=last-start;
        if(item==0x636f7672)cover(start,len);
        else if(item==0xa96e616d)result.title=text(start,len,false);
        else if(item==0xa9616c62&&result.title.empty())result.title=text(start,len,false);
        else if(item==0x61415254||(item==0xa9415254&&result.author.empty()))result.author=text(start,len,false);
        else if(item==0xa9777274&&result.narrator.empty())result.narrator=text(start,len,false);
        else if(item==0xa96e7274)result.narrator=text(start,len,false);
      }
      at=last;
    }
  }
};
}
AudiobookMetadata AudiobookMetadata::read(CompressedAudio::Format format,uint64_t size,const CompressedAudio::ReadAt& source){
  Parser p{source,size,{}};
  if(format==CompressedAudio::Format::Mp3)p.id3();else p.atoms(0,size,0);
  return p.result;
}
