#include "frozen_regional_routing.hpp"
#include "frozen_navigation.hpp"

#include "regional_maintenance.hpp"
#include "route_boundary.hpp"
#include "route_cell_support.hpp"
#include "route_clearance.hpp"
#include "route_line.hpp"
#include "route_world.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

namespace mnm::sandbox {
namespace {
namespace r=mnm::reconstruction;
namespace model=r::combat;
using Snapshot=std::shared_ptr<const r::RouteWorldSnapshot>;

r::Coordinates xyz(model::Cell p) {return {p.x,p.y,p.z};}
model::Cell cell(r::Coordinates p) {return {p.x,p.y,p.z};}
std::size_t offset(const r::RouteWorldSnapshot& map,r::Coordinates p) {
    return std::int64_t(map.rows.at(p.y))+map.layers.at(p.z)+p.x;
}
template<class T> T read(const std::byte* bytes) {
    T value;
    std::memcpy(&value,bytes,sizeof(value));
    return value;
}
bool fits(r::Coordinates q,r::MapDimensions d,const r::CreatureMovementParameters& p) {
    return q.x>=0 && q.x<=d.x-p.type_08 && q.y>=0 && q.y<=d.y-p.type_08 &&
           q.z>=0 && q.z<=d.z-p.type_0c;
}
bool local(r::Coordinates from,r::Coordinates to) {
    return std::abs(from.x-to.x)<=1 && std::abs(from.y-to.y)<=1 && std::abs(from.z-to.z)<=1;
}

r::MovementHelpers movement(const Snapshot& s) {
    const auto d=s->dimensions;
    const r::CellValidityMapView view{{d,s->cells.data(),s->cells.size(),s->rows.data(),s->rows.size(),
        s->layers.data(),s->layers.size(),s->plane_stride,d.z},s->terrain.data(),s->terrain.size()};
    r::MovementHelpers h;
    h.dimensions=d;
    h.boundary=[s] {return s->boundary;};
    h.layer_count=[s] {return s->dimensions.z;};
    r::RecordQueryHelpers record;
    record.dimensions=d;
    record.boundary=h.boundary;
    r::ValidityHelpers validity;
    validity.dimensions=d;
    h=r::with_clearance_tests(h,view);
    h=r::with_record_query(h,r::with_cell_support(record,view));
    h=r::with_validity_test(h,r::with_cell_validity_test(validity,view));
    return r::with_boundary_test(h);
}

std::vector<model::Cell> probe(const r::MovementHelpers& h,model::Cell from,model::Cell to,
    const r::CreatureMovementParameters& p,int& budget,bool reset,model::NavigationProbeState* saved) {
    const auto d=h.dimensions;
    if(!fits(xyz(from),d,p) || !fits(xyz(to),d,p)) return {};
    const auto node=[d](auto q) {return unsigned((q.z*d.y+q.y)*d.x+q.x+1);};
    const auto coordinates=[d](unsigned id) {
        const int i=id-1;
        return r::Coordinates{i%d.x,i/d.x%d.y,i/(d.x*d.y)};
    };
    r::NeighborHelpers n;
    n.dimensions=d;
    n.node_at=node;
    n.coordinates=coordinates;
    n.record=[&h,&p](const auto&,auto q) {return r::NeighborRecord{0,false,h.record(q,p)};};
    struct AcceptCtx {
        const r::MovementHelpers& h;
        const r::CreatureMovementParameters& p;
        r::MapDimensions d;
    } acceptCtx{h,p,d};
    n.accept=[&acceptCtx](const auto&,auto a,auto b,const auto& record,bool,int& category) {
        if(!local(a,b) || !fits(b,acceptCtx.d,acceptCtx.p)) return false;
        const auto override_rec=record.engine_token<=0x7fffffffU
            ? static_cast<std::int32_t>(record.engine_token)
            : -1-static_cast<std::int32_t>(~record.engine_token);
        return r::test_movement(a,b,acceptCtx.p,category,override_rec,acceptCtx.h);
    };
    r::NeighborDescriptor descriptor;
    descriptor.mode=1;
    descriptor.start=xyz(from);
    descriptor.target=xyz(to);
    std::memcpy(descriptor.unknown_18.data(),&p,sizeof(p));
    const r::SearchWorld world{d,n.node_at,n.coordinates,{},
        [&n,&descriptor](auto current,const auto& prior,const auto&,unsigned,std::vector<r::Candidate>& out) {
            r::generate_neighbors_into(current,prior,descriptor,n,out);
        }};
    r::ObjectPrefix object{};
    const auto start=xyz(from);
    std::memcpy(reinterpret_cast<std::byte*>(&object)+8,&start,sizeof(start));
    r::RouteContextPrefix context{};
    context.unknown_route_flag=reset;
    r::ScopedSearchState scoped;
    auto& state=scoped.state;
    if(!reset && saved) {
        state.best_node=saved->best;
        state.best_heuristic=saved->heuristic;
        state.initialized=saved->initialized;
        state.open.reserve(saved->open.size());
        for(const auto& v:saved->open) state.open.emplace(v.priority,v.node);
        state.records.reserve(saved->records.size());
        for(const auto& v:saved->records) state.records.emplace(v.node,v.record);
    }
    const auto result=r::route_search(context,object,0,xyz(to),budget,state,world);
    if(saved) {
        saved->open.clear();
        saved->records.clear();
        saved->best=state.best_node;
        saved->heuristic=state.best_heuristic;
        saved->initialized=state.initialized;
        saved->open.reserve(state.open.size());
        for(const auto& v:state.open) saved->open.push_back({v.first,v.second});
        saved->records.reserve(state.records.size());
        for(const auto& v:state.records) saved->records.push_back({v.first,v.second});
    }
    std::vector<model::Cell> path;
    path.reserve(result.path.size());
    for(const auto id:result.path) path.push_back(cell(coordinates(id)));
    return path;
}

model::RegionalGraphServices services(const Snapshot& s) {
    const auto h=movement(s);
    const auto d=h.dimensions;
    model::RegionalGraphServices result;
    result.dimensions={d.x,d.y,d.z};
    result.boundary=s->boundary;
    result.kind=[s](auto q) {return read<std::uint16_t>(s->cells.at(offset(*s,xyz(q))).unknown_00.data());};
    result.valid=[h,d](auto q,auto p) {
        p.type_08=1;
        return fits(xyz(q),d,p) && h.check(r::MovementCheck::check_46b0,xyz(q),p);
    };
    result.legal=[h,d](auto q,const auto& p) {
        return fits(xyz(q),d,p) && h.check(r::MovementCheck::check_46b0,xyz(q),p) &&
            !h.check(r::MovementCheck::check_41a0,xyz(q),p) &&
            (h.record(xyz(q),p) || (p.type_44==2 && q.z<h.boundary()) || p.object_104);
    };
    const auto move=[h,d](auto from,auto to,const auto& p,int& category,int record) {
        if(!local(from,to) || !fits(from,d,p) || !fits(to,d,p)) {
            category=5;
            return false;
        }
        return r::test_movement(from,to,p,category,record,h);
    };
    result.move=[move](auto from,auto to,const auto& p) {
        int category=5;
        return move(xyz(from),xyz(to),p,category,-1);
    };
    result.line=[d,move](auto from,auto to,const auto& p) {
        return fits(xyz(from),d,p) && fits(xyz(to),d,p) &&
            r::test_creature_line(xyz(from),xyz(to),p,{d,move});
    };
    result.resumeRoute=[h](auto from,auto to,const auto& p,int& budget,bool reset,auto& saved) {
        return probe(h,from,to,p,budget,reset,&saved);
    };
    result.route=[h](auto from,auto to,const auto& p,int& budget) {
        return probe(h,from,to,p,budget,true,nullptr);
    };
    return result;
}

model::RegionalServices lookupServices(const model::RegionalGraphServices& s,
                                       const r::CreatureMovementParameters& p) {
    return {
        [legal=s.legal,p](auto q) {return legal(q,p);},
        [line=s.line,p](auto a,auto b) {return line(a,b,p);},
        [route=s.route,p](auto a,auto b) {
            int budget=12;
            const auto path=route(a,b,p,budget);
            return !path.empty() && path.back()==b;
        },{}};
}

Snapshot decode(const std::vector<std::byte>& bytes,std::uint64_t maxCells=4096) {
    auto s=r::decode_route_world(bytes);
    const auto d=s->dimensions;
    if(std::uint64_t(d.x)*d.y*d.z>maxCells || s->cells.size()>maxCells ||
       s->boundary<0 || s->boundary>d.z)
        throw std::invalid_argument("regional routing requires bounded frozen terrain");
    if(std::any_of(s->cells.begin(),s->cells.end(),[](const auto& c) {
        return (c.flags_0a&3) && c.occupant_04!=0xffff;
    })) throw std::invalid_argument("regional routing requires occupancy-free terrain");
    (void)r::snapshot_neighbors(s); // Verify the full row/layer ownership.
    return s;
}

r::CreatureMovementParameters profile(const r::RouteWorldSnapshot& s) {
    const auto* type=s.scalar_type.data();
    return {read<int>(type+12),read<int>(type+8),0,read<int>(type+0x44),1,0,0};
}

// FNV-1a over explicit little-endian words. The pending graph declines hints,
// so tiles can continue while a staged view repairs its edges.
void hash(std::uint64_t& stamp,std::uint32_t value) {
    for(unsigned shift=0;shift<32;shift+=8) {
        stamp^=(value>>shift)&0xffU;
        stamp*=1099511628211ULL;
    }
}
std::uint64_t bytesStamp(const std::vector<std::byte>& bytes) {
    std::uint64_t stamp=14695981039346656037ULL;
    for(const auto byte:bytes) {
        stamp^=std::to_integer<unsigned>(byte);
        stamp*=1099511628211ULL;
    }
    return stamp;
}
std::uint64_t graphStamp(std::uint64_t stamp,const std::vector<model::NavigationRegion>& regions) {
    hash(stamp,1);
    hash(stamp,regions.size());
    for(const auto& region:regions) {
        hash(stamp,region.position.x);
        hash(stamp,region.position.y);
        hash(stamp,region.position.z);
        for(const auto& edge:region.connections) {
            hash(stamp,edge.cost);
            if(!edge.cost) continue;
            hash(stamp,edge.destination);
            for(const auto clearance:edge.clearance) hash(stamp,clearance);
        }
    }
    return stamp;
}
}

struct FrozenRegionalRouting::Graph {
    struct View {
        Snapshot terrain;
        std::uint64_t source,revision;
        std::vector<model::NavigationRegion> regions;
    };
    struct Repair {
        View next;
        model::NavigationMaintenance frontier;
    };

    View current;
    std::optional<Repair> repair;
    std::array<model::RegionalCreatureShape,28> shapes;

    explicit Graph(const std::vector<std::byte>& bytes):current{decode(bytes),bytesStamp(bytes),0,{}} {
        const auto p=profile(*current.terrain);
        if(p.type_08<1 || p.type_08>2 || p.type_0c<1 || p.type_0c>5 || p.type_44<0 || p.type_44>3)
            throw std::invalid_argument("regional routing creature profile outside supported domain");
        shapes.fill({p.type_0c,p.type_08,p.type_44});
        const auto s=services(current.terrain);
        if(s.dimensions.x>=4 && s.dimensions.y>=4) {
            constexpr unsigned capacity=128;
            current.regions=model::buildNavigationNodes(capacity,s);
            model::sortNavigationNodes(current.regions,capacity,s.dimensions);
            model::buildNavigationConnections(current.regions,shapes,false,s);
        }
        current.revision=graphStamp(current.source,current.regions);
    }

    void publish() {
        repair->next.revision=graphStamp(repair->next.source,repair->next.regions);
        current=std::move(repair->next);
        repair.reset();
    }
};

model::RegionalServices bindFrozenRegionalLookup(const std::vector<std::byte>& bytes,
    model::Extent extent,int boundary,const r::CreatureMovementParameters& movement) {
    const auto terrain=decode(bytes,std::uint64_t(extent.x)*extent.y*extent.z);
    const auto d=terrain->dimensions;
    if(d.x!=extent.x || d.y!=extent.y || d.z!=extent.z || terrain->boundary!=boundary)
        throw std::invalid_argument("regional lookup terrain dimensions or boundary mismatch");
    return lookupServices(services(terrain),movement);
}

model::RegionalServices bindOwnedRegionalLookup(Snapshot terrain,
    const r::CreatureMovementParameters& movement) {
    if (!terrain)
        throw std::invalid_argument("Missing owned regional lookup terrain");
    const auto d = terrain->dimensions;
    if (d.x < 1 || d.x > 128 || d.y < 1 || d.y > 128 || d.z < 1 || d.z > 32 ||
        terrain->boundary < 0 || terrain->boundary > d.z || terrain->window.side ||
        terrain->plane_stride != d.x*d.y || terrain->cells.size() != unsigned(d.x*d.y*d.z) ||
        terrain->rows.size() != unsigned(d.y) || terrain->layers.size() != unsigned(d.z))
        throw std::invalid_argument("Invalid owned regional lookup terrain extent");
    for (int y = 0; y < d.y; ++y)
        if (terrain->rows[y] != y*d.x)
            throw std::invalid_argument("Invalid owned regional lookup row offsets");
    for (int z = 0; z < d.z; ++z)
        if (terrain->layers[z] != z*d.x*d.y)
            throw std::invalid_argument("Invalid owned regional lookup layer offsets");
    for (const auto& c : terrain->cells)
        if (((c.flags_0a & 3) && c.occupant_04 != 0xffff) ||
            read<std::uint16_t>(c.unknown_00.data()) >= terrain->terrain.size())
            throw std::invalid_argument("Invalid owned regional lookup cell");
    return lookupServices(services(terrain), movement);
}

FrozenRegionalBinding bindFrozenRegionalRouting(const std::vector<std::byte>& bytes,
    const std::optional<game::AnimationBinding>& animation) {
    return {loadFrozenNavigationBytes(bytes,animation,true,true),
        game::makeTileMovementPlanner(std::make_shared<FrozenRegionalRouting>(bytes))};
}

FrozenRegionalRouting::FrozenRegionalRouting(const std::vector<std::byte>& bytes):graph_(std::make_unique<Graph>(bytes)) {}
FrozenRegionalRouting::~FrozenRegionalRouting()=default;

std::uint64_t FrozenRegionalRouting::revision() const {
    return graph_->repair?graph_->repair->next.revision:graph_->current.revision;
}

std::vector<game::Point> FrozenRegionalRouting::corridor(game::Point from,game::Point to) const {
    auto& view=graph_->current;
    if(repairPending() || view.regions.empty()) return {};
    const auto s=services(view.terrain);
    const auto p=profile(*view.terrain);
    const model::RegionalQuery query{p,false,false,false};
    const auto lookup=lookupServices(s,p);
    const auto start=model::lookupNavigationRegion(view.regions,{from.x,from.y,from.z},query,s.dimensions,s.boundary,0,0,lookup);
    const auto end=model::lookupNavigationRegion(view.regions,{to.x,to.y,to.z},query,s.dimensions,s.boundary,0,0,lookup);
    if(start<0 || end<0 || start==end) return {};
    std::array<int,50> chain;
    chain.fill(-1);
    model::RegionalSearchState state;
    int budget=static_cast<int>(view.regions.size())+1;
    if(!model::searchNavigationRegions(view.regions,start,end,query,s.dimensions,chain,budget,true,state,lookup))
        return {};
    std::vector<game::Point> path;
    for(const auto id:chain) {
        if(id<0) break;
        const auto q=view.regions.at(id).position;
        // Recovered repair can retain a connection to a node whose standing
        // cell disappeared. Decline the chain if an endpoint became unusable.
        if(!lookup.legal(q)) return {};
        path.push_back({q.x,q.y,q.z});
        if(id==end) return path;
    }
    return {};
}

void FrozenRegionalRouting::replaceTerrain(const std::vector<std::byte>& bytes) {
    auto next=decode(bytes);
    const auto source=bytesStamp(bytes);
    const auto& view=graph_->current;
    const auto& old=*view.terrain;
    const auto d=old.dimensions;
    if(next->dimensions.x!=d.x || next->dimensions.y!=d.y || next->dimensions.z!=d.z ||
       next->boundary!=old.boundary || next->plane_stride!=old.plane_stride || next->rows!=old.rows ||
       next->layers!=old.layers || next->cells.size()!=old.cells.size() ||
       next->scalar_type!=old.scalar_type || next->generator_type!=old.generator_type ||
       next->terrain.size()!=old.terrain.size() ||
       std::memcmp(next->terrain.data(),old.terrain.data(),old.terrain.size()*sizeof(old.terrain.front()))!=0)
        throw std::invalid_argument("regional terrain edit changed the map or creature profile");
    if(source==view.source) {
        graph_->repair.reset();
        return;
    }
    if(graph_->repair && source==graph_->repair->next.source) return;

    Graph::Repair staged{{next,source,source,view.regions},{}};
    hash(staged.next.revision,0);
    const auto before=services(view.terrain);
    const auto after=services(next);
    for(int z=0;z<d.z;++z) for(int y=0;y<d.y;++y) for(int x=0;x<d.x;++x) {
        const auto at=offset(old,{x,y,z});
        const auto& a=old.cells.at(at);
        const auto& b=next->cells.at(at);
        if(a.occupant_04!=b.occupant_04 || ((a.flags_0a^b.flags_0a)&3))
            throw std::invalid_argument("regional terrain edit changed frozen occupancy");
        if(std::memcmp(&a,&b,sizeof(a))==0) continue;
        const model::Cell p{x,y,z};
        const auto oldState=model::navigationChangeSignature(p,before);
        const auto newState=model::navigationChangeSignature(p,after);
        const auto mode=model::navigationChangeMode(oldState,newState);
        model::enqueueNavigationRepair(staged.next.regions,p,std::max(0,mode),after.dimensions,staged.frontier);
    }
    graph_->repair=std::move(staged);
    if(!model::navigationMaintenancePending(graph_->repair->frontier)) graph_->publish();
}

bool FrozenRegionalRouting::repairPending() const {return graph_->repair.has_value();}
void FrozenRegionalRouting::repairSlice() {
    if(!repairPending()) return;
    auto& repair=*graph_->repair;
    model::maintainNavigationGraph(repair.next.regions,graph_->shapes,repair.frontier,false,services(repair.next.terrain));
    if(!model::navigationMaintenancePending(repair.frontier)) graph_->publish();
}
}
