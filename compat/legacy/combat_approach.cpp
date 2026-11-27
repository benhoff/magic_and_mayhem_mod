#include "combat_approach.hpp"
#include "../../reconstruction/combat/control.hpp"
#include "../../reconstruction/pathfinding/route_boundary.hpp"
#include "../../reconstruction/pathfinding/route_cell_support.hpp"
#include "../../reconstruction/pathfinding/route_clearance.hpp"
#include "../../reconstruction/pathfinding/route_line.hpp"
#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace mnm::legacy::combat_approach {
namespace rec = reconstruction;
namespace {
template<class T> T load(const void* p, unsigned at) {
    T value; std::memcpy(&value, static_cast<const std::byte*>(p) + at, sizeof(value)); return value;
}
void require(bool value, const char* reason) { if (!value) throw std::invalid_argument(reason); }
rec::Coordinates coords(cp::Cell p) { return {p.x,p.y,p.z}; }
bool sameTarget(const cp::Target& a, const cp::Target& b) {
    return a.identity == b.identity && a.position == b.position && a.footprint == b.footprint;
}
}
bool supports_ground_attacker(const void* object, const void* profile, MnmCombatAttackerScope scope,
                              bool retainedAttackIntent) {
    const auto behavior = load<int>(object, 0x5ec);
    return load<unsigned>(object, 4) && load<int>(object, 0xe4) > 0 &&
        !load<int>(object, 0x104) && !load<std::uint8_t>(object, 0x723) && !load<int>(object, 0x798) &&
        (behavior == 3 || (retainedAttackIntent && behavior == 1)) &&
        mnm_combat_ground_profile_supported(scope, {load<unsigned>(object, 0xa8),
            load<unsigned>(profile, 8), load<unsigned>(profile, 12),
            load<unsigned>(profile, 0x3c), load<unsigned>(profile, 0x44)});
}
struct Provider::Impl {
    std::shared_ptr<const rec::RouteWorldSnapshot> world;
    cp::Attacker actor;
    TargetSample enemy;
    cp::Cell dims;
    rec::NeighborHelpers neighbors;
    rec::MovementHelpers movement;
    rec::NeighborDescriptor descriptor;
    std::vector<int> parent;
    std::vector<std::size_t> queue;
    std::size_t head = 0;
    unsigned expansions = 0;
    bool failed = false;
    template<class F> auto checked(F&& f) {
        require(!failed, "snapshot provider invalidated by prior failure");
        try { return f(); } catch (...) { failed=true; throw; }
    }
    bool valid(cp::Cell p, cp::Footprint f) const {
        return p.x>=0 && p.x<dims.x && p.y>=0 && p.y<dims.y && p.z>=0 &&
            f.width>=1 && f.width<=2 && f.height>=1 && f.height<=5 && p.z+int(f.height)<=dims.z;
    }
    std::size_t index(cp::Cell p) const { return std::size_t((p.z*dims.y+p.y)*dims.x+p.x); }
    cp::Cell position(std::size_t i) const { return {int(i % dims.x), int(i / dims.x % dims.y), int(i / (dims.x*dims.y))}; }
    bool targetOverlap(cp::Cell p) const {
        const auto& t = enemy.target;
        if (p.z+int(actor.footprint.height)<=t.position.z || t.position.z+int(t.footprint.height)<=p.z) return false;
        for (unsigned y=0;y<actor.footprint.width;++y) for(unsigned x=0;x<actor.footprint.width;++x)
            for(unsigned ty=0;ty<t.footprint.width;++ty) for(unsigned tx=0;tx<t.footprint.width;++tx)
                if ((p.x+int(x))%dims.x==(t.position.x+int(tx))%dims.x &&
                    (p.y+int(y))%dims.y==(t.position.y+int(ty))%dims.y) return true;
        return false;
    }
    bool move(cp::Cell from, cp::Cell to) const {
        if (!valid(to,actor.footprint) || targetOverlap(to)) return false;
        int category = 5;
        // Full fixed occupancy even at the goal; no original special exemption.
        return neighbors.accept(descriptor,coords(from),coords(to),{},false,category);
    }
    void bind(const cp::Attacker& a, const cp::Target& t) const {
        require(a.identity==actor.identity && a.order==actor.order && a.position==actor.position &&
                a.footprint==actor.footprint && sameTarget(t,enemy.target), "snapshot actor/target binding mismatch");
    }
    bool reach(cp::Cell p) const {
        if (!valid(p,actor.footprint)) return false;
        const auto fine=p==actor.position ? load<int>(&world->object,0x1c) : p.z*16;
        rec::combat::ReachActor a{{p.x,p.y,p.z},fine,int(actor.footprint.width),int(actor.footprint.height),{},0};
        const auto& t=enemy.target;
        rec::combat::ReachActor b{{t.position.x,t.position.y,t.position.z},enemy.fineHeight,
                                int(t.footprint.width),int(t.footprint.height),{},0};
        return rec::combat::meleeReach(a,b,{dims.x,dims.y,dims.z},[&](auto from, auto to) {
            return rec::test_creature_line({from.x,from.y,from.z},{to.x,to.y,to.z},
                rec::CreatureMovementParameters{1,1,1,3,0,0,0},
                {world->dimensions,[&](auto x, auto y, const auto& parameters, int& category, int record) {
                    return rec::test_movement(x,y,parameters,category,record,movement);
                }});
        }).admitted;
    }
    ca::RouteResult route(cp::Cell goal, unsigned offer) {
        require(valid(goal,actor.footprint) && offer<=ca::maxRouteWork, "snapshot route goal/budget invalid");
        const auto end=index(goal); unsigned used=0;
        while (parent[end]<0 && head<queue.size() && used<offer) {
            const auto current=queue[head]; const auto from=position(current);
            for (auto p : rec::adjacent_cells(coords(from),world->dimensions)) {
                cp::Cell to{p.x,p.y,p.z}; const auto i=index(to);
                if (parent[i]<0 && move(from,to)) { parent[i]=int(current); queue.push_back(i); }
            }
            ++head; ++used; ++expansions;
        }
        return {parent[end]>=0 ? ca::Verdict::reachable : head==queue.size() ? ca::Verdict::blocked : ca::Verdict::pending, used};
    }
};
Provider::Provider(rec::RouteWorldSnapshot snapshot, cp::Attacker actor, TargetSample enemy,
                   bool retainedAttackIntent, MnmCombatAttackerScope attackerScope) {
    const auto d=snapshot.dimensions;
    require(d.x>=4 && d.x<=256 && d.y>=4 && d.y<=256 && d.z>=1 && d.z<=32 &&
            std::uint64_t(d.x)*d.y*d.z<=maxCells, "snapshot map outside bounded provider domain");
    require(snapshot.plane_stride==d.x*d.y && snapshot.cells.size()==std::size_t(d.x*d.y*d.z), "noncanonical snapshot storage");
    require(snapshot.rows.size()==std::size_t(d.y) && snapshot.layers.size()==std::size_t(d.z), "snapshot offset extent");
    for(int y=0;y<d.y;++y) require(snapshot.rows[y]==y*d.x, "noncanonical snapshot row");
    for(int z=0;z<d.z;++z) require(snapshot.layers[z]==z*d.x*d.y, "noncanonical snapshot layer");
    const auto* o=&snapshot.object; const auto* t=snapshot.scalar_type.data();
    require(actor.identity.generation && actor.order && actor.identity.slot<256 &&
            actor.identity.slot==load<std::uint32_t>(o,0) &&
            supports_ground_attacker(o,t,attackerScope,retainedAttackIntent) &&
            int(actor.footprint.width)==load<int>(t,8) && int(actor.footprint.height)==load<int>(t,12) &&
            actor.position==cp::Cell{load<int>(o,8),load<int>(o,12),load<int>(o,16)}, "unsupported snapshot actor/profile");
    auto p=std::make_shared<Impl>(); p->world=std::make_shared<const rec::RouteWorldSnapshot>(std::move(snapshot));
    p->actor=actor; p->enemy=enemy; p->dims={d.x,d.y,d.z};
    require(enemy.target.identity.generation && enemy.target.identity.slot<256 &&
            enemy.target.identity.slot!=actor.identity.slot && p->valid(actor.position,actor.footprint) &&
            p->valid(enemy.target.position,enemy.target.footprint) && !p->targetOverlap(actor.position) &&
            enemy.fineHeight>=0 && enemy.fineHeight<d.z*16+16, "unsupported snapshot target/bounds");
    p->neighbors=rec::snapshot_neighbors(p->world);
    p->descriptor=rec::creature_descriptor(p->world->object,p->world->object_token,0,p->world->target);
    const rec::OccupancyMapView map{d,p->world->cells.data(),p->world->cells.size(),p->world->rows.data(),p->world->rows.size(),
        p->world->layers.data(),p->world->layers.size(),d.x*d.y,d.z};
    const rec::CellValidityMapView view{map,p->world->terrain.data(),p->world->terrain.size()};
    p->movement.dimensions=d; p->movement.boundary=[w=p->world]{return w->boundary;}; p->movement.layer_count=[d]{return d.z;};
    rec::RecordQueryHelpers query; query.dimensions=d; query.boundary=p->movement.boundary;
    p->movement=rec::with_clearance_tests(p->movement,view);
    p->movement=rec::with_record_query(p->movement,rec::with_cell_support(query,view));
    rec::ValidityHelpers validity; validity.dimensions=d;
    p->movement=rec::with_validity_test(p->movement,rec::with_cell_validity_test(validity,view));
    p->movement=rec::with_boundary_test(p->movement);
    require(p->move(actor.position,actor.position), "snapshot start is not an admitted standing footprint");
    p->parent.assign(p->world->cells.size(),-1); p->queue.reserve(p->parent.size());
    const auto start=p->index(actor.position); p->parent[start]=int(start); p->queue.push_back(start); impl_=std::move(p);
}
ca::Services Provider::services() const {
    const auto p=impl_;
    return {[p](const auto& a,const auto& t,auto goal){p->bind(a,t);return p->checked([&]{return p->move(goal,goal);});},
            [p](const auto& a,const auto& t,auto goal){p->bind(a,t);return p->checked([&]{return p->reach(goal);});},
            [p](const auto& a,const auto& t,auto goal,unsigned offer){p->bind(a,t);return p->checked([&]{return p->route(goal,offer);});}};
}
ca::Request Provider::request(std::uint64_t session,std::uint64_t environment,unsigned budget) const {
    ca::Request r; r.environment=environment; r.routeBudget=budget; r.positions.session=session;
    r.positions.dimensions=impl_->dims; r.positions.target=impl_->enemy.target;
    r.positions.attackers={impl_->actor}; r.positions.crossLayerApproach=true; return r;
}
std::vector<cp::Cell> Provider::path(cp::Cell goal) const {
    require(!impl_->failed, "snapshot provider invalidated by prior failure");
    require(impl_->valid(goal,impl_->actor.footprint), "snapshot path goal invalid");
    auto i=impl_->index(goal); if(impl_->parent[i]<0)return {};
    std::vector<cp::Cell> result;
    for(std::size_t n=0;;++n) {
        require(n<=impl_->parent.size(), "invalid snapshot predecessor chain"); result.push_back(impl_->position(i));
        const auto previous=std::size_t(impl_->parent[i]); if(previous==i)break; i=previous;
    }
    std::reverse(result.begin(),result.end()); return result;
}
std::size_t Provider::discovered() const { return impl_->queue.size(); }
unsigned Provider::expanded() const { return impl_->expansions; }
}
