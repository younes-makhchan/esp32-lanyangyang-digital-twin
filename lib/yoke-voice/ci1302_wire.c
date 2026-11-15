/* CIAS wire format from rootmaker1d54 robot 9d385cb. Explicit little-endian
 * encoding, bounded incremental parsing; no packed-struct alignment assumptions. */
#include "ci1302_wire.h"
#include <string.h>
static uint16_t u16(const uint8_t *p){return p[0]|((uint16_t)p[1]<<8);}
static uint32_t u32(const uint8_t *p){return u16(p)|((uint32_t)u16(p+2)<<16);}
size_t ci_pack(uint8_t *out,size_t cap,uint16_t cmd,const uint8_t *data,size_t len){
 if(!out||len>CI_MAX_PAYLOAD||cap<len+16||(len&&!data))return 0;
 const uint8_t header[16]={0xa5,0xa5,0x5a,0x5a,0,0,0,0,0,0,0,0,0x78,0x56,0x34,0x12};
 memcpy(out,header,16);out[6]=cmd;out[7]=cmd>>8;out[8]=len;out[9]=len>>8;
 uint16_t sum=0;for(size_t i=0;i<len;++i)sum+=data[i];out[4]=sum;out[5]=sum>>8;
 if(len)memcpy(out+16,data,len);
 return len+16;
}
static void discard(ci_parser_t *p,size_t n){p->used-=n;memmove(p->data,p->data+n,p->used);}
void ci_feed(ci_parser_t *p,const uint8_t *data,size_t len,ci_frame_cb cb,void *ctx){
 const uint8_t magic[]={0xa5,0xa5,0x5a,0x5a};
 for(size_t i=0;i<len;++i){
  p->data[p->used++]=data[i];
  while(p->used>=4){
   if(memcmp(p->data,magic,4)){discard(p,1);continue;}
   if(p->used<16)break;
   size_t size=u16(p->data+8);
   if(size>CI_MAX_PAYLOAD){p->bad_frames++;discard(p,1);continue;}
   if(p->used<size+16)break;
   uint16_t sum=0;for(size_t k=0;k<size;++k)sum+=p->data[k+16];
   if(sum!=u16(p->data+4)){p->bad_frames++;discard(p,1);continue;}
   if(cb)cb(u16(p->data+6),p->data+16,size,ctx);
   discard(p,size+16);
  }
 }
}
bool ci_wav_pcm(const uint8_t *w,size_t len,const uint8_t **pcm,size_t *pcm_len){
 if(!w||!pcm||!pcm_len||len<44||len>CI_WAV_MAX||memcmp(w,"RIFF",4)||memcmp(w+8,"WAVE",4)||u32(w+4)!=len-8)return false;
 bool format=false,found=false;const uint8_t *samples=NULL;size_t sample_len=0;
 for(size_t pos=12;pos<len;){
  if(len-pos<8)return false;
  size_t n=u32(w+pos+4);const uint8_t *chunk=w+pos+8;
  if(n>len-pos-8)return false;
  if(!memcmp(w+pos,"fmt ",4)){
   if(format||n<16||u16(chunk)!=1||u16(chunk+2)!=1||u32(chunk+4)!=16000||u32(chunk+8)!=32000||u16(chunk+12)!=2||u16(chunk+14)!=16)return false;
   format=true;
  }else if(!memcmp(w+pos,"data",4)){
   if(found||!n||(n&1))return false;
   found=true;samples=chunk;sample_len=n;
  }
  size_t step=8+n+(n&1);if(step>len-pos)return false;pos+=step;
 }
 if(!format||!found)return false;
 *pcm=samples;*pcm_len=sample_len;return true;
}
