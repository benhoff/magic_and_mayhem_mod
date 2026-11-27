#include "frozen_navigation.hpp"
#include "navigation/tile-movement/tile_movement.hpp"
#include "persistence/snapshot.hpp"

#include <charconv>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {
using namespace mnm::game;

int number(std::string_view text) {
    int result=0;
    const auto end=text.data()+text.size();
    const auto parsed=std::from_chars(text.data(),end,result);
    if(parsed.ec!=std::errc{} || parsed.ptr!=end) throw std::invalid_argument("invalid integer");
    return result;
}

Point position(char** words) {return {number(words[0]),number(words[1]),number(words[2])};}

std::shared_ptr<const Navigation> load(const std::string& map) {
    return mnm::sandbox::loadFrozenNavigation(map,{},true,true);
}

MovementSession session(State saved,std::shared_ptr<const Navigation> navigation) {
    World world(0);
    world.restore(std::move(saved));
    return MovementSession(std::move(world),std::move(navigation),makeTileMovementPlanner());
}

Handle firstMover(const State& state) {
    for(std::uint32_t i=0;i<state.slots.size();++i) {
        const auto& slot=state.slots[i];
        if(slot.entity && !slot.entity->cleaned && slot.entity->motion) return {i,slot.generation};
    }
    throw std::invalid_argument("checkpoint has no live mover");
}

void finish(MovementSession& movement,const char* output,const char* tickText) {
    const auto ticks=number(tickText);
    if(ticks<0 || ticks>8192) throw std::invalid_argument("tick count outside sandbox limit");
    for(int i=0;i<ticks;++i) movement.step();
    const auto& world=movement.world();
    const auto& actor=*world.find(firstMover(world.state()));
    const auto result=writeSnapshot(output,world.state());
    if(!result.durable) throw std::runtime_error(result.detail);
    std::cout<<world.state().tick<<' '<<actor.x<<' '<<actor.y<<' '<<actor.z<<' '
             <<static_cast<unsigned>(actor.motion->action)<<' '<<actor.motion->planning->work<<'\n';
}
}

int main(int argc,char** argv) try {
    const std::string_view command=argc>1?argv[1]:"";
    if(command=="move" && argc==11) {
        World initial(8);
        auto state=initial.state();
        state.map=std::filesystem::absolute(argv[2]).string();
        auto navigation=load(state.map);
        state.navigation=navigation->binding();
        auto movement=session(std::move(state),navigation);
        const auto start=position(argv+4);
        navigation->validateSpawnPosition(start);
        Entity creature;
        creature.type=navigation->creatureType();
        creature.x=start.x;creature.y=start.y;creature.z=start.z;
        const auto actor=movement.spawn(std::move(creature));
        movement.move(actor,position(argv+7));
        finish(movement,argv[3],argv[10]);
        return 0;
    }
    if((command=="resume" || command=="stop") && argc==5) {
        auto state=readSnapshot(argv[2]);
        auto navigation=load(state.map);
        auto movement=session(std::move(state),std::move(navigation));
        if(command=="stop") movement.stop(firstMover(movement.world().state()));
        finish(movement,argv[3],argv[4]);
        return 0;
    }
    std::cerr<<"usage: mnm-native-tile-sandbox move MAP OUTPUT SX SY SZ TX TY TZ TICKS | resume INPUT OUTPUT TICKS | stop INPUT OUTPUT TICKS\n";
    return 2;
} catch(const std::exception& error) {
    std::cerr<<error.what()<<'\n';
    return 1;
}
