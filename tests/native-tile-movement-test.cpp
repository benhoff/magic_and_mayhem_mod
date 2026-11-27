#include "navigation/tile-movement/tile_movement.hpp"
#include "persistence/snapshot.hpp"
#include "simulation/occupancy.hpp"

#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace mnm::game;

void check(bool condition,const char* message) {
    if(!condition) throw std::runtime_error(message);
}

class Corridor final:public Navigation {
public:
    std::uint64_t revision=1;
    mutable unsigned probes=0;
    bool interruptSecond=false;

    NavigationBinding binding() const override {return {{100,5,1},123};}
    std::uint64_t tileTerrainRevision() const override {return revision;}
    std::uint32_t creatureType() const override {return 7;}
    std::uint32_t maxMovingCreatures() const override {return 4;}
    bool supportsStationaryOccupants() const override {return true;}
    RoutePlan plan(const Entity&,Point,std::uint32_t) const override {
        throw std::logic_error("tile session called the former planner");
    }
    static bool legal(Point from,Point to) {
        return to.x>=1 && to.x<99 && to.y==from.y && to.z==0 &&
            std::abs(to.x-from.x)==1;
    }
    bool accepts(const Entity& actor,const RoutePoint& to) const override {
        return legal({actor.x,actor.y,actor.z},to.position);
    }
    bool acceptsInWorld(const State& state,Handle self,const RoutePoint& to) const override {
        return accepts(*state.slots.at(self.slot).entity,to) &&
            !Occupancy(state,binding().dimensions,creatureType(),creatureFootprint()).blocked(to.position,self);
    }
    void validateOccupants(const State& state) const override {
        (void)Occupancy(state,binding().dimensions,creatureType(),creatureFootprint());
    }
    TileSteps tileSteps(const Entity&) const override {
        return [this](Point from,Point to) -> std::optional<TileStep> {
            ++probes;
            if(interruptSecond && from.y==3) throw std::runtime_error("fixture interrupted");
            if(!legal(from,to)) return std::nullopt;
            return TileStep{{to,to.x>from.x?2:6,0,0,0},1};
        };
    }
};

MovementSession session(std::shared_ptr<const Corridor> navigation,State state) {
    World world(0);
    world.restore(std::move(state));
    return {std::move(world),std::move(navigation),makeTileMovementPlanner()};
}

MovementSession session(std::shared_ptr<const Corridor> navigation) {
    World world(4);
    auto state=world.state();
    state.map="tile-corridor";
    state.navigation=navigation->binding();
    return session(std::move(navigation),std::move(state));
}

Entity creature(int x,int y) {
    Entity result;
    result.type=7;result.x=x;result.y=y;
    return result;
}

const Entity& actor(const MovementSession& movement,Handle handle) {
    const auto* e=movement.world().find(handle);
    if(!e) throw std::runtime_error("missing test actor");
    return *e;
}

Bytes checkpoint(const MovementSession& movement) {
    return encodeSnapshot(movement.world().state());
}

void checkArrivalAndSave() {
    const auto nav=std::make_shared<Corridor>();
    auto whole=session(nav);
    const auto first=whole.spawn(creature(1,1));
    const auto second=whole.spawn(creature(1,3));
    whole.move(first,{90,1,0});
    whole.move(second,{90,3,0});
    const auto firstTick=whole.step();
    check(firstTick.searchExpansions==53 && actor(whole,first).motion->planning->work==53,
          "shared planning did not consume the initial slice");
    check(actor(whole,second).motion->planning->work==0,"shared planning exceeded the tick budget");
    const auto saved=checkpoint(whole);
    check(saved.at(8)==9,"tile planning did not select the v9 wire format");
    const auto beforeCold=nav->probes;
    auto cold=session(nav,decodeSnapshot(saved));
    check(nav->probes-beforeCold==53*8,"cold rebound did not replay exactly the saved work");
    check(checkpoint(cold)==saved,"cold rebound changed committed planning state");
    auto invalid=decodeSnapshot(saved);
    invalid.slots[first.slot].entity->motion->planning->work=std::numeric_limits<std::uint32_t>::max();
    bool refused=false;
    try {
        (void)session(nav,std::move(invalid));
    } catch(const std::invalid_argument&) {
        refused=true;
    }
    check(refused,"cold rebound accepted impossible frontier work");
    for(unsigned i=0;i<150;++i) {
        const auto beforeWarm=nav->probes;
        const auto a=whole.step();
        check(nav->probes-beforeWarm<=8*a.searchExpansions+32,"warm tick replayed earlier work");
        const auto b=cold.step();
        check(a.searchExpansions==b.searchExpansions && a.searchExpansions<=53 &&
              a.movementWaits==b.movementWaits && checkpoint(whole)==checkpoint(cold),
              "cold continuation differs from uninterrupted execution");
    }
    check(actor(whole,first).motion->action==Action::arrived && actor(whole,second).motion->action==Action::arrived,
          "long sliced movement did not arrive");
}

void checkOrdersAndRevision() {
    const auto nav=std::make_shared<Corridor>();
    auto movement=session(nav);
    const auto handle=movement.spawn(creature(1,1));
    movement.move(handle,{90,1,0});
    movement.step();
    const auto old=actor(movement,handle).motion->planning->order;
    movement.move(handle,{90,1,0});
    movement.step();
    check(actor(movement,handle).motion->planning->order!=old &&
          actor(movement,handle).motion->planning->work==53,"same-destination Move reused an older order");

    const auto former=checkpoint(movement);
    nav->revision=2;
    bool refused=false;
    try {
        (void)session(nav,decodeSnapshot(former));
    } catch(const std::invalid_argument&) {
        refused=true;
    }
    check(refused,"cold restore accepted a different terrain revision");
    movement.step();
    check(actor(movement,handle).motion->planning->work==53 &&
          actor(movement,handle).motion->planning->terrainRevision==2,
          "live terrain revision was not replanned from the start");

    movement.stop(handle);
    check(!movement.step({false,false,false}).advanced,"paused world consumed Stop");
    check(actor(movement,handle).motion->planning->work==53,"paused world discarded a pending search");
    check(movement.step().searchExpansions==0 && actor(movement,handle).motion->action==Action::cancelled &&
          actor(movement,handle).motion->planning->work==0 && actor(movement,handle).x==1,
          "Stop failed to discard the pending route");
    movement.move(handle,{5,1,0});
    for(int i=0;i<8;++i) movement.step();
    check(actor(movement,handle).x==5 && actor(movement,handle).motion->action==Action::arrived,
          "replacement Move did not reach its own target");

    movement.move(handle,{5,2,0});
    for(int i=0;i<4;++i) movement.step();
    check(actor(movement,handle).x==5 && actor(movement,handle).motion->action==Action::blocked,
          "exhausted frontier did not report an unreachable Move");

    movement.move(handle,{90,1,0});
    movement.step();
    movement.enqueue({Operation::release,handle,{}});
    movement.step();
    const auto replacement=movement.spawn(creature(1,1));
    check(replacement.slot==handle.slot && replacement.generation!=handle.generation,
          "released slot did not get a new lifetime");
    movement.move(replacement,{90,1,0});
    movement.step();
    check(actor(movement,replacement).motion->planning->work==53,
          "new lifetime reused stale search work");
}

void checkOccupancyAndRollback() {
    const auto nav=std::make_shared<Corridor>();
    auto movement=session(nav);
    const auto mover=movement.spawn(creature(1,1));
    movement.move(mover,{5,1,0});
    movement.step(); // Plan on terrain before a live blocker enters.
    const auto blocker=movement.spawnBlocker(creature(2,1));
    check(movement.step().movementWaits==1 && actor(movement,mover).x==1,
          "live occupancy allowed a blocked step");
    movement.enqueue({Operation::release,blocker,{}});
    for(int i=0;i<6;++i) movement.step();
    check(actor(movement,mover).x==5 && actor(movement,mover).motion->action==Action::arrived,
          "mover failed to resume after the blocker left");

    auto seeded=session(nav);
    const auto first=seeded.spawn(creature(1,1));
    const auto second=seeded.spawn(creature(1,3));
    auto state=seeded.world().state();
    for(auto& slot:state.slots) if(slot.entity) slot.entity->motion->budget=8;
    auto rollback=session(nav,std::move(state));
    rollback.move(first,{90,1,0});
    rollback.move(second,{90,3,0});
    const auto before=checkpoint(rollback);
    nav->interruptSecond=true;
    bool interrupted=false;
    try {
        rollback.step();
    } catch(const std::runtime_error&) {
        interrupted=true;
    }
    check(interrupted && checkpoint(rollback)==before,"failed tick committed search state");
    nav->interruptSecond=false;
    auto control=session(nav,decodeSnapshot(before));
    check(rollback.step().searchExpansions==16 && control.step().searchExpansions==16 &&
          checkpoint(rollback)==checkpoint(control),"retry reused uncommitted work or lost commands");
}
}

int main() try {
    checkArrivalAndSave();
    checkOrdersAndRevision();
    checkOccupancyAndRollback();
    std::cout<<"Native tile orders, occupancy, rollback and v9 continuation passed\n";
} catch(const std::exception& error) {
    std::cerr<<error.what()<<'\n';
    return 1;
}
