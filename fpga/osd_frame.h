#pragma once
#include "dma_overlay_protocol.h"
#include <array>
#include <cstring>
#include <string>
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

namespace osd {
using Bytes = std::array<uint8_t,4096>;
constexpr uint32_t SimAck = 0x53494d31, HwAck=0x48573136; // SIM1 / HW16; never old loopback
inline uint32_t read32(const uint8_t *p){uint32_t v;std::memcpy(&v,p,4);return v;}
inline uint16_t read16(const uint8_t *p){uint16_t v;std::memcpy(&v,p,2);return v;}
inline bool newer(uint32_t a,uint32_t b){return a!=b && uint32_t(a-b)<0x80000000u;}
inline bool zero(const uint8_t *p, int n){while(n--)if(*p++)return false;return true;}
inline bool requestOK(const DmaOverlayFrame &q){
 const auto *p=reinterpret_cast<const uint8_t*>(&q);
 return q.status==0 && q.sequence!=0 && q.enemyCount<=19 &&
        read32(p+20)==0x344e4946 && dmaOverlayValid(q);
}
inline int verify(const Bytes &b,uint32_t seq,const DmaOverlayFrame *q=nullptr){
 auto h=b.data(),t=h+4064;
 if(!seq || read32(h)!=0x34474445 || read32(t)!=0x34444e45 ||
    read32(h+4)!=seq || read32(t+4)!=seq || read32(h+8)>19 ||
    !zero(h+12,20) || !zero(t+12,16) || dmaOverlayCrc32(h,4092)!=read32(t+28))return -1;
 auto count=read32(h+8);
 if(q && (!requestOK(*q)||q->sequence!=seq || count!=q->enemyCount || read32(t+8)!=q->crc32))return -1;
 int total=0;
 for(unsigned i=0;i<count;i++){
  auto r=h+128+32*i;
  if(zero(r,32))continue;
  if(r[31]!=165||read16(r)>=1280||read16(r+2)>=720||!read16(r+4)||read16(r+4)>4096||r[7]>2)return -1;
  if(q){
   auto src=reinterpret_cast<const uint8_t*>(q)+128+32*i;
   if(read32(r+8)!=read32(src+4)||read16(r+4)!=read16(src+16)||r[7]!=src[14])return -1;
  }
  ++total;
 }
 if(!total&&!zero(h+736,3328))return -1;
 return total;
}
inline uint64_t ns(){
 timespec t;clock_gettime(CLOCK_MONOTONIC,&t);
 return uint64_t(t.tv_sec)*1000000000ull+t.tv_nsec;
}
struct Slot {
 uint64_t when;
 uint32_t source,crc;
 Bytes tile;
};
inline uint32_t slotCrc(Slot v){v.crc=0;return dmaOverlayCrc32(&v,sizeof(v));}
inline std::string name(uint32_t seq){return "slot-"+std::to_string(seq%32);}
inline bool exact(int fd,void* buf,size_t count,bool send=false){
 auto p=static_cast<uint8_t*>(buf);
 while(count){
  ssize_t n=send ? ::write(fd,p,count) : ::read(fd,p,count);
  if(n<0&&errno==EINTR)continue;
  if(n<=0)return false;
  p+=n;count-=n;
 }
 return true;
}
inline int privateDir(const std::string &dir){
 int fd=open(dir.c_str(),O_DIRECTORY|O_RDONLY|O_NOFOLLOW|O_CLOEXEC);
 struct stat st{};
 if(fd<0)return -1;
 if(fstat(fd,&st)||st.st_uid!=geteuid()||(st.st_mode&0077)){close(fd);return -1;}
 return fd;
}
inline bool publish(int dir,uint32_t source,const DmaOverlayFrame &q,const Bytes &b){
 if(verify(b,q.sequence,&q)<0)return false;
 Slot s{ns(),source,0,b};s.crc=slotCrc(s);
 auto dst=name(q.sequence);std::string tmp=".pending-"+std::to_string(getpid());
 int fd=openat(dir,tmp.c_str(),O_CREAT|O_EXCL|O_NOFOLLOW|O_WRONLY|O_CLOEXEC,0600);
 if(fd<0)return false;
 bool ok=exact(fd,&s,sizeof s,true);if(close(fd))ok=false;
 if(ok && !renameat(dir,tmp.c_str(),dir,dst.c_str()))return true;
 unlinkat(dir,tmp.c_str(),0);return false;
}
inline uint32_t tag(const uint8_t *Y,int w,int h,int pitch){
 if(!Y||w!=1280||h!=720||pitch<w)return 0;
 uint64_t bits=0;
 for(int i=0;i<48;i++){
  int sum=0;
  for(int y=1;y<5;y++)for(int x=1;x<5;x++)sum+=Y[y*pitch+i*6+x];
  if(sum>16*88 && sum<16*168)return 0;
  bits=(bits<<1)|(sum>=16*168);
 }
 uint32_t seq=uint32_t(bits>>8);
 return bits>>40==0xb7 && (dmaOverlayCrc32(&seq,4)&255)==(bits&255)?seq:0;
}
struct View {
 int dir=-1;
 uint32_t source=0,last=0;
 uint64_t seen=0,matched=0,invalid=0,late=0,missing=0,expired=0;
 bool get(const uint8_t *y,int w,int h,int pitch,Bytes &out){
  out.fill(0);
  if(dir<0)return false;
  ++seen;
  auto seq=tag(y,w,h,pitch);
  if(!seq)return false;
  if(last && seq!=last && !newer(seq,last)){++late;return false;}
  last=seq;
  int f=openat(dir,name(seq).c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
  if(f<0){++missing;return false;}
  Slot s{};struct stat st{};
  bool ok=!fstat(f,&st)&&S_ISREG(st.st_mode)&&st.st_size==sizeof s&&
          st.st_uid==geteuid()&&!(st.st_mode&0077)&&exact(f,&s,sizeof s);
  close(f);
  if(!ok || source!=s.source || slotCrc(s)!=s.crc || verify(s.tile,seq)<0){++invalid;return false;}
  if(ns()-s.when>250000000ull){++expired;return false;}
  out=s.tile;++matched;return true;
 }
 ~View(){if(dir>=0)close(dir);}
};
// No camera, scene, or glyph model here. Emit only the returned non-zero pixels.
template<class Emit> void pixels(const Bytes &b,int width,int height,Emit emit){
 if(width<=0||height<=0)return;
 auto lit=[&](int x,int y){return unsigned(x)<128&&unsigned(y)<208&&(b[736+y*16+(x>>3)]&(1<<(x&7)));};
 for(int i=0;i<19;i++){
  auto r=b.data()+128+i*32;
  if(r[31]!=165)continue;
  int k=read16(r+4);
  auto X=[&](int u){return int((read16(r)+(u-63.5)*k*208/(256*128))*width/1280);};
  auto Y=[&](int v){return int((read16(r+2)+(v-103.5)*k/256)*height/720);};
  for(int v=0;v<208;v++)for(int j=0;j<16;j++){
   unsigned bits=b[736+16*v+j];
   while(bits){
    int u=8*j+__builtin_ctz(bits);bits&=bits-1;
    int x=X(u),y=Y(v);
    auto dot=[&](int a,int c){if(unsigned(a)<unsigned(width)&&unsigned(c)<unsigned(height))emit(a,c,a+1,c+1,0xff39e5ffu);};
    dot(x,y);
    if(k*width<=157*1280&&k*height<=256*720)continue;
    for(int d=-1;d<=2;d++){
     int du=d==2?1:d,dv=d==2?0:1;
     if(!lit(u+du,v+dv)||(du&&dv&&(lit(u+du,v)||lit(u,v+dv))))continue;
     int dx=X(u+du)-x,dy=Y(v+dv)-y,n=std::max(abs(dx),abs(dy));
     for(int a=1;a<n;a++)dot(x+dx*a/n,y+dy*a/n);
    }
   }
  }
 }
}
inline void bgra(const Bytes &tile,uint8_t *base,int width,int height,int pitch){
 pixels(tile,width,height,[&](int x,int y,int x1,int y1,uint32_t c){
  for(int j=y;j<y1;j++)for(int i=x;i<x1;i++)std::memcpy(base+j*pitch+4*i,&c,4);
 });
}
}
