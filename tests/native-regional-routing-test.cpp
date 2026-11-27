#include "frozen_regional_routing.hpp"
#include "persistence/snapshot.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace mnm::game;
using mnm::sandbox::FrozenRegionalRouting;

void check(bool result,const char* message) {
    if(!result) throw std::runtime_error(message);
}

std::vector<std::byte> fixture(const char* path) {
    std::ifstream input(path,std::ios::binary|std::ios::ate);
    check(bool(input),"fixture open");
    const auto size=input.tellg();
    check(size>0 && size<100000,"fixture size");
    std::vector<std::byte> bytes(size);
    input.seekg(0);
    input.read(reinterpret_cast<char*>(bytes.data()),size);
    check(bool(input),"fixture read");
    return bytes;
}

void drain(FrozenRegionalRouting& graph) {
    for(int slice=0;slice<20000 && graph.repairPending();++slice) graph.repairSlice();
    check(!graph.repairPending(),"regional repair did not finish");
}

void checkGraph(const char* open,const char* closed) {
    const auto initial=fixture(open),edited=fixture(closed);
    const Point from{1,2,1},to{58,2,1};
    FrozenRegionalRouting graph(initial),same(initial);
    const auto path=graph.corridor(from,to);
    const auto revision=graph.revision();
    check(path.size()>=3 && path==same.corridor(from,to) && same.revision()==revision,
          "frozen input did not produce a deterministic long corridor");

    graph.replaceTerrain(edited);
    check(graph.repairPending() && graph.revision()!=revision && graph.corridor(from,to).empty(),
          "unfinished terrain repair exposed the old corridor");
    const auto pending=graph.revision();
    graph.repairSlice();
    check(graph.repairPending() && graph.revision()==pending,"one slice published a partial graph");
    graph.replaceTerrain(initial);
    check(!graph.repairPending() && graph.revision()==revision && graph.corridor(from,to)==path,
          "superseding edit continued to expose a superseded graph");
    graph.replaceTerrain(edited);
    drain(graph);
    check(graph.revision()!=pending && graph.revision()!=revision && graph.corridor(from,to).empty(),
          "repaired graph still crossed a closed terrain passage");
    graph.replaceTerrain(initial);
    check(graph.repairPending(),"reopening did not schedule repair");
    drain(graph);
    check(graph.corridor(from,to).size()>=3,"repaired graph did not reconnect the terrain passage");
}

class Hint final:public RegionalCorridors {
public:
    std::uint64_t stamp=7;
    std::uint64_t revision() const override {return stamp;}
    std::vector<Point> corridor(Point from,Point) const override {return {from};}
};

class Detour final:public Navigation {
public:
    mutable unsigned outside=0;

    NavigationBinding binding() const override {return {{100,9,1},123};}
    std::uint32_t creatureType() const override {return 7;}
    std::uint32_t maxMovingCreatures() const override {return 1;}
    RoutePlan plan(const Entity&,Point,std::uint32_t) const override {
        throw std::logic_error("regional session called the former planner");
    }
    static bool legal(Point from,Point to) {
        return (to.x!=60 || to.y==8) && std::abs(from.x-to.x)+std::abs(from.y-to.y)==1;
    }
    bool accepts(const Entity& e,const RoutePoint& to) const override {
        return legal({e.x,e.y,e.z},to.position);
    }
    TileSteps tileSteps(const Entity&) const override {
        return [this](Point from,Point to) -> std::optional<TileStep> {
            if(to.y>5) ++outside;
            if(!legal(from,to)) return std::nullopt;
            const auto direction=from.x<to.x?2:from.x>to.x?6:from.y<to.y?4:0;
            return TileStep{{to,direction,0,0,0},1};
        };
    }
};

MovementSession start(State state,const std::shared_ptr<const Detour>& nav,
                      std::shared_ptr<const RegionalCorridors> hint) {
    World world(0);
    world.restore(std::move(state));
    return {std::move(world),nav,makeTileMovementPlanner(std::move(hint))};
}

void checkFallback() {
    World world(2);
    auto state=world.state();
    const auto nav=std::make_shared<Detour>();
    const auto hint=std::make_shared<Hint>();
    state.map="regional-detour";
    state.navigation=nav->binding();
    auto whole=start(state,nav,hint);
    Entity creature;
    creature.type=7;
    creature.x=1;
    creature.y=3;
    const auto mover=whole.spawn(creature);
    const Point to{98,3,0};
    whole.move(mover,to);
    const auto snapshot=[&] {return encodeSnapshot(whole.world().state());};
    const auto motion=[&]() -> const CreatureMotion& {return *whole.world().find(mover)->motion;};
    check(whole.step().searchExpansions==53 && nav->outside==0 && motion().planning->work==53,
          "regional refinement did not start inside the corridor");
    const auto beforeEdit=snapshot();
    ++hint->stamp;
    bool rejected=false;
    try {
        (void)start(decodeSnapshot(beforeEdit),nav,hint);
    } catch(const std::invalid_argument&) {
        rejected=true;
    }
    check(rejected,"cold replay accepted a different regional revision");
    check(whole.step().searchExpansions==53 && motion().planning->work==53 && nav->outside==0,
          "regional revision reused stale tile work");
    for(int tick=0;tick<64 && !nav->outside;++tick) {
        check(whole.step().searchExpansions<=53,"corridor fallback exceeded the shared work allowance");
    }
    check(nav->outside>0 && motion().action==Action::planning && motion().planning->work>53,
          "exhausted corridor did not continue over the whole map");
    auto cold=start(decodeSnapshot(snapshot()),nav,hint);
    for(int tick=0;tick<600 && motion().action!=Action::arrived;++tick) {
        const auto a=whole.step();
        const auto b=cold.step();
        check(a.searchExpansions==b.searchExpansions && a.searchExpansions<=53 &&
              snapshot()==encodeSnapshot(cold.world().state()),"regional cold continuation differs across fallback");
    }
    const auto& actor=*whole.world().find(mover);
    check(motion().action==Action::arrived && Point{actor.x,actor.y,actor.z}==to,
          "fallback did not take the detour");
}
}

int main(int argc,char** argv) try {
    check(argc==3,"expected open and closed frozen terrain fixtures");
    checkGraph(argv[1],argv[2]);
    checkFallback();
    std::cout<<"Regional terrain repair and deterministic full-map fallback passed\n";
} catch(const std::exception& error) {
    std::cerr<<error.what()<<'\n';
    return 1;
}
