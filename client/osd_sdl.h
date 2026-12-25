#pragma once
#include "osd_frame.h"
#include <SDL2/SDL.h>
namespace osd {
inline bool sdl(SDL_Renderer *r,const Bytes &tile,int w,int h){
 bool ok=true;
 pixels(tile,w,h,[&](int x,int y,int x1,int y1,uint32_t c){
  if(x1<=x||y1<=y)return;
  SDL_Rect rect{x,y,x1-x,y1-y};
  if(SDL_SetRenderDrawColor(r,uint8_t(c>>16),uint8_t(c>>8),uint8_t(c),255)||SDL_RenderFillRect(r,&rect))ok=false;
 });
 return ok;
}
}
