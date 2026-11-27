#include "frozen_navigation.hpp"
#include "frozen_regional_routing.hpp"
#include "navigation/tile-movement/tile_movement.hpp"
#include "persistence/snapshot.hpp"

#include <charconv>
#include <fstream>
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

struct Routing {
    std::shared_ptr<const Navigation> navigation;
    std::shared_ptr<const MovementPlanner> planner;
};

Routing load(const std::string& path,bool regional) {
    if(!regional) return {mnm::sandbox::loadFrozenNavigation(path,{},true,true),makeTileMovementPlanner()};
    if(path.find('\0')!=std::string::npos) throw std::invalid_argument("map path contains NUL");
    std::ifstream input(path,std::ios::binary|std::ios::ate);
    if(!input) throw std::runtime_error("cannot open frozen movement map");
    const auto size=input.tellg();
    if(size<92 || size>64*1024*1024) throw std::invalid_argument("invalid frozen map size");
    input.seekg(0);
    std::vector<std::byte> bytes(static_cast<std::size_t>(size));
    input.read(reinterpret_cast<char*>(bytes.data()),size);
    if(!input) throw std::runtime_error("cannot read frozen movement map");
    return {mnm::sandbox::loadFrozenNavigationBytes(bytes,{},true,true),
        makeTileMovementPlanner(std::make_shared<mnm::sandbox::FrozenRegionalRouting>(bytes))};
}

MovementSession session(State saved,const Routing& routing) {
    World world(0);
    world.restore(std::move(saved));
    return MovementSession(std::move(world),routing.navigation,routing.planner);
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
    const bool regional=argc>1 && std::string_view(argv[1])=="--regional";
    if(regional) {++argv;--argc;}
    const std::string_view command=argc>1?argv[1]:"";
    if(command=="move" && argc==11) {
        World initial(8);
        auto state=initial.state();
        state.map=std::filesystem::absolute(argv[2]).string();
        auto routing=load(state.map,regional);
        state.navigation=routing.navigation->binding();
        auto movement=session(std::move(state),routing);
        const auto start=position(argv+4);
        routing.navigation->validateSpawnPosition(start);
        Entity creature;
        creature.type=routing.navigation->creatureType();
        creature.x=start.x;creature.y=start.y;creature.z=start.z;
        const auto actor=movement.spawn(std::move(creature));
        movement.move(actor,position(argv+7));
        finish(movement,argv[3],argv[10]);
        return 0;
    }
    if((command=="resume" || command=="stop") && argc==5) {
        auto state=readSnapshot(argv[2]);
        auto routing=load(state.map,regional);
        auto movement=session(std::move(state),routing);
        if(command=="stop") movement.stop(firstMover(movement.world().state()));
        finish(movement,argv[3],argv[4]);
        return 0;
    }
    std::cerr<<"usage: mnm-native-tile-sandbox [--regional] move MAP OUTPUT SX SY SZ TX TY TZ TICKS | resume INPUT OUTPUT TICKS | stop INPUT OUTPUT TICKS\n";
    return 2;
} catch(const std::exception& error) {
    std::cerr<<error.what()<<'\n';
    return 1;
}
