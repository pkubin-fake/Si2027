#include "world.h"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
using namespace fps;
namespace {
int checks = 0;
void check(bool value, const char *message) {
    ++checks;
    if (!value)
        throw std::runtime_error(message);
}
Map arena(std::vector<Vec3> targets = {{0, 0, -1.25}}) {
    Map map;
    map.width = map.depth = 40;
    map.spawns = {{0, 0, 0}, {0, 0, -1.25}, {7, 0, 7}, {-7, 0, 7}};
    map.targets = std::move(targets);
    return map;
}
void ticks(World &world, int count, const std::map<Id, Command> &commands = {}) {
    while (count-- > 0)
        world.step(commands);
}
int tickCount(double seconds) {
    return int(std::ceil(seconds / Step - 1e-9));
}
void equip(World &world, Id player) {
    Command command;
    command.melee = true;
    ticks(world, 17, {{player, command}});
    check(world.state().players.at(player).melee && !world.state().players.at(player).meleeAttacking,
          "independent melee equipment after switch lock");
}
Command attack() {
    Command command;
    command.melee = true;
    command.fire = command.primaryPressed = true;
    return command;
}
Command tap() {
    auto command = attack();
    command.fire = false;
    command.primaryPressed = command.primaryReleased = true;
    return command;
}
void pauseBetween(World &world) {
    ticks(world, tickCount(MeleeLinkPauseSeconds) - 1);
}
void finish(World &world, Id player) {
    int limit = 100;
    while (world.state().players.at(player).meleeAttacking && limit-- > 0)
        world.step();
    check(limit > 0, "attack completes without more input packets");
}
} // namespace
int main(){
 for(int stage=0;stage<3;++stage){
  int n=tickCount(meleeDuration(stage));
  for(int offset=-n+1;offset<=14;++offset){
   World w(arena({}));auto a=w.join("edge");w.control("start");equip(w,a);
   auto hit=[&](){w.step({{a,tap()}});};
   hit();
   for(int k=0;k<stage;k++){finish(w,a);hit();}
   auto state=[&](){return w.state().players.at(a);};
   auto serial=state().meleeSerial;
   check(state().meleeStage==stage,"start stage");
   ticks(w,n+offset-1);hit();
   if(offset<0 && stage<2 && meleeDuration(stage)-(n+offset)*Step <= .100000001){
    check(state().meleeSerial==serial,"interrupted swing");
    ticks(w,-offset);
    check(state().meleeSerial==serial+1 && state().meleeStage==stage+1,"lost preinput");
    ticks(w,55);check(state().meleeSerial==serial+1,"double fire");
   }else if(offset<0){
    ticks(w,-offset+16);check(state().meleeSerial==serial&&!state().meleeAttacking,"buffered!");
   }else{
    check(state().meleeSerial!=serial,"lost boundary");
    check(state().meleeStage==(offset<=10?(stage+1)%3:0),"wrong continuation");
   }
  }
  std::cout<<"stage "<<stage+1<<" ticks "<<n<<" PASS\n";
 }
 World w(arena({}));auto a=w.join("held");w.control("start");equip(w,a);
 w.step({{a,attack()}});auto serial=w.state().players.at(a).meleeSerial;
 auto held=attack();held.primaryPressed=false;ticks(w,90,{{a,held}});
 check(w.state().players.at(a).meleeSerial==serial,"hold repeat");
 check(meleeReturnWeight(meleeDuration(1)+.181)==0,"return");
 std::cout<<checks<<" checks PASS\n";
}
