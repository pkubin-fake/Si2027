#pragma once
#include "world.h"
#include "dma_overlay_protocol.h"
#include <cstring>
#include <cmath>
#include <algorithm>
namespace boardaim {
// FIN4 reserves byte zero for dead actors. Never round a living actor down to zero.
inline unsigned healthByte(double hp){
 return hp>0 ? unsigned(std::ceil(std::min(255.,hp))) : 0u;
}
inline void position(unsigned char *out,fps::Vec3 v){
 int32_t a[]={int32_t(std::lround(v.x*256)),int32_t(std::lround(v.y*256)),int32_t(std::lround(v.z*256))};
 std::memcpy(out,a,12);
}
struct Result {
 uint32_t id=0;int kind=0,zone=0;double yaw=0,pitch=0;
 bool decode(const DmaOverlayFrame& f,int mode){
  *this={};auto b=reinterpret_cast<const unsigned char*>(&f);
  if(!dmaOverlayValid(f)||f.status!=0x48573136||!mode||std::memcmp(b+20,"AIM1",4)||b[29]!=mode||f.enemyCount!=1||b[28]<1||b[28]>2||b[30]>1)return false;
  int32_t d[3];std::memcpy(d,b+32,12);
  if(!(d[0]||d[1]||d[2]))return false;
  std::memcpy(&id,b+24,4);kind=b[28];zone=b[30];
  yaw=std::atan2(double(d[0]),-double(d[2]))*180/fps::Pi;
  pitch=std::clamp(std::atan2(double(d[1]),std::hypot(double(d[0]),double(d[2])))*180/fps::Pi,-85.,85.);
  return true;
 }
 void apply(fps::Command& c,int mode,double blend)const{
  if(!kind||!c.fire||c.melee)return;
  if(mode==1){c.yaw=std::remainder(c.yaw+blend*std::remainder(yaw-c.yaw,360.),360.);c.pitch+=blend*(pitch-c.pitch);}
  if(mode==2){c.boardId=id;c.boardKind=kind;}
 }
};
}

