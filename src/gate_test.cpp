#include "world.h"
#include <iostream>
int main(){
 auto m=fps::Map::industrialRoad();m.installTables();
 if(!m.supply)return 2;
 for(auto s:m.spawns){
  auto p=s;fps::Command c{};c.forward=1;c.yaw=fps::gateYaw(s.z);
  for(int i=1;i<=360;++i){
   p=fps::move(m,p,c,fps::Step);
   if(i%15==0)std::cout<<i<<" "<<p.x<<" "<<p.z<<std::endl;
   if((p-s).length()<i*fps::Step*fps::Speed-.001)return 3;
  }
 }
}
