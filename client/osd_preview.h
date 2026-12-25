#pragma once
#include "osd_sdl.h"
namespace osd {
// Fit a 16:9 copy below the upper-left HUD. Pool lit pixels so 1px strokes survive downscaling.
template<class Fill> void preview(const Bytes& data,int width,int height,Fill fill){
 const int unit=std::min(width/64,height/36);
 if(unit<1)return;
 const int w=16*unit,h=9*unit,x=std::max(2,width/100),y=std::max(2,height*23/100);
 fill(x-1,y-1,w+2,h+2,0xff66c7bbu);
 fill(x,y,w,h,0xff000000u);
 pixels(data,1280,720,[&](int u,int v,int u1,int v1,uint32_t color){
  int l=u*w/1280,t=v*h/720;
  fill(x+l,y+t,std::max(1,u1*w/1280-l),std::max(1,v1*h/720-t),color);
 });
}
inline void previewBgra(const Bytes& data,uint8_t* base,int w,int h,int pitch){
 preview(data,w,h,[&](int x,int y,int rw,int rh,uint32_t color){
  for(int j=y;j<y+rh;++j){
   auto row=reinterpret_cast<uint32_t*>(base+j*pitch)+x;
   std::fill_n(row,rw,color);
  }
 });
}
inline void previewSDL(const Bytes& data,SDL_Renderer* r,int w,int h){
 preview(data,w,h,[&](int x,int y,int rw,int rh,uint32_t color){
  SDL_Rect rect{x,y,rw,rh};
  SDL_SetRenderDrawColor(r,color>>16&255,color>>8&255,color&255,255);
  SDL_RenderFillRect(r,&rect);
 });
}
}

