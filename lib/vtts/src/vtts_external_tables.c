#include "vtts_external_tables.h"
#include <string.h>
const uint8_t *vtts_ext_payload;
static vtts_lang active;
struct entry {vtts_lang lang; char a,b; uint32_t bytes,crc;};
static const struct entry expected[]={
 {VTTS_LANG_TH, 't','h', 72232u, 0xb0b942abu},
};
static const struct entry *find(vtts_lang lang) {
 for(size_t i=0;i<sizeof(expected)/sizeof(expected[0]);i++)if(expected[i].lang==lang)return &expected[i];
 return NULL;
}
static uint32_t rd32(const uint8_t*p){return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
static uint32_t crc32(const uint8_t*p,size_t n){
 uint32_t crc=~0u;
 for(size_t i=0;i<n;i++){crc^=p[i];for(int j=0;j<8;j++)crc=(crc>>1)^(0xedb88320u & (0u-(crc&1u)));}
 return ~crc;
}
void vtts_ext_unbind(void){vtts_ext_payload=NULL;}
int vtts_ext_ready(vtts_lang lang){return !find(lang)||(vtts_ext_payload&&active==lang);}
int vtts_ext_bind(vtts_lang lang,const void*data,size_t bytes){
 vtts_ext_unbind();
 const struct entry*e=find(lang);
 const uint8_t*p=data;
 if(!e||!p||((uintptr_t)p&3u)||bytes!=16u+e->bytes)return -1;
 if(memcmp(p,"VTXP",4)||p[4]!=1||p[5]!=0||p[6]!=(uint8_t)e->a||p[7]!=(uint8_t)e->b||
    rd32(p+8)!=e->bytes||rd32(p+12)!=e->crc||crc32(p+16,e->bytes)!=e->crc)return -1;
 active=lang;vtts_ext_payload=p+16;return 0;
}
