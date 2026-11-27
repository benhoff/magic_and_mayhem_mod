#include "navigation/tile-search/tile_search.hpp"
#include "route_world.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {
namespace g=mnm::game;
namespace r=mnm::reconstruction;

template<class T>
T read(const void* p,std::size_t offset) {
    T value;
    std::memcpy(&value,static_cast<const std::byte*>(p)+offset,sizeof(value));
    return value;
}

int number(std::string_view value) {
    int result=0;
    const auto end=value.data()+value.size();
    const auto parsed=std::from_chars(value.data(),end,result);
    if(parsed.ec!=std::errc{} || parsed.ptr!=end) throw std::invalid_argument("expected an integer");
    return result;
}

bool fits(g::Point p,r::MapDimensions d,int height) {
    return p.x>=0 && p.x<d.x && p.y>=0 && p.y<d.y && p.z>=0 && p.z<=d.z-height;
}

void position(g::Point p) {
    std::cout<<'['<<p.x<<','<<p.y<<','<<p.z<<']';
}

void admit(const r::RouteWorldSnapshot& world,g::Point from,g::Point to) {
    const auto d=world.dimensions;
    if(d.x<4 || d.x>256 || d.y<4 || d.y>256 || d.z<1 || d.z>32 ||
       world.plane_stride!=d.x*d.y || world.cells.size()!=std::size_t(d.x)*d.y*d.z ||
       world.boundary<0 || world.boundary>d.z || !std::isfinite(world.slope_global))
        throw std::invalid_argument("captured terrain outside the bounded canonical World domain");
    for(int y=0;y<d.y;++y) if(world.rows.at(y)!=y*d.x)
        throw std::invalid_argument("captured row offsets are not canonical");
    for(int z=0;z<d.z;++z) if(world.layers.at(z)!=z*world.plane_stride)
        throw std::invalid_argument("captured layer offsets are not canonical");

    const auto* object=&world.object;
    const auto* type=world.scalar_type.data();
    const auto species=read<int>(object,0xa8);
    const auto width=read<int>(type,8);
    const auto height=read<int>(type,12);
    if((species!=10 && species!=17) || read<int>(object,0xe4)<=0 || !read<int>(object,4) ||
       width<1 || width>2 || height<1 || height>5 || read<unsigned>(type,0x44)>3 ||
       read<int>(type,0x3c) || read<int>(object,0x104) || read<int>(object,0x108) ||
       read<unsigned char>(object,0x722) || read<unsigned char>(object,0x723) || read<int>(object,0x798))
        throw std::invalid_argument("captured actor is outside the supported ground profile");
    if(!fits(from,d,height) || !fits(to,d,height))
        throw std::invalid_argument("movement endpoint outside the captured footprint bounds");
}

class CapturedSteps {
public:
    explicit CapturedSteps(std::shared_ptr<const r::RouteWorldSnapshot> world):
        neighbors_(r::snapshot_neighbors(world)),
        descriptor_(r::creature_descriptor(world->object,world->object_token,0,{-1,-1,-1})) {}

    std::uint32_t cost(g::Point from,g::Point to) {
        const auto token=[&](g::Point p) {return neighbors_.node_at({p.x,p.y,p.z});};
        if(!from_ || *from_!=from) {
            edges_=r::generate_neighbors(token(from),{},descriptor_,neighbors_);
            from_=from;
        }
        const auto end=token(to);
        for(const auto& edge:edges_) {
            if(edge.node!=end || (edge.movement.category!=0 && edge.movement.category!=4)) continue;
            if(edge.edge_cost<0) throw std::invalid_argument("captured movement cost is negative");
            return static_cast<std::uint32_t>(std::max(1,edge.edge_cost));
        }
        return 0;
    }

private:
    r::NeighborHelpers neighbors_;
    r::NeighborDescriptor descriptor_;
    std::optional<g::Point> from_;
    std::vector<r::Candidate> edges_;
};
}

int main(int argc,char** argv) try {
    if(argc!=5 && argc!=6)
        throw std::invalid_argument("usage: mnm-live-movement-replay SNAPSHOT TX TY TZ [MAX_SLICES]");
    const g::Point to{number(argv[2]),number(argv[3]),number(argv[4])};
    const int limit=argc==6?number(argv[5]):128;
    if(limit<1 || limit>128) throw std::invalid_argument("slice count outside 1..128");
    const auto world=r::read_route_world(argv[1]);
    const auto d=world->dimensions;
    const auto& actor=world->object;
    const g::Point from{read<int>(&actor,8),read<int>(&actor,12),read<int>(&actor,16)};
    admit(*world,from,to);

    CapturedSteps steps(world);
    g::TileSearch search({d.x,d.y,d.z},true,from,to,[&](auto a,auto b){return steps.cost(a,b);});
    constexpr auto budget=53;
    const char* status="pending";
    std::vector<std::uint32_t> work;
    std::vector<g::Point> route;
    for(int slice=0;slice<limit;++slice) {
        const auto result=search.advance(budget);
        work.push_back(result.work);
        if(result.status==g::TileSearchStatus::pending) continue;
        if(result.status==g::TileSearchStatus::reached) {
            status="reached";
            route=search.route();
        } else {
            status="blocked";
        }
        break;
    }

    auto origin=from;
    std::uint64_t cost=0;
    for(const auto step:route) {
        const auto edge=steps.cost(origin,step);
        if(!edge) throw std::logic_error("route failed its recorded edge check");
        cost+=edge;
        origin=step;
    }

    std::cout<<"{\"status\":\""<<status<<"\",\"start\":";
    position(from);
    std::cout<<",\"destination\":";
    position(to);
    std::cout<<",\"cost\":"<<cost<<",\"work_per_slice\":[";
    for(std::size_t i=0;i<work.size();++i) {
        if(i) std::cout<<',';
        std::cout<<work[i];
    }
    std::cout<<"],\"path\":[";
    for(std::size_t i=0;i<route.size();++i) {
        if(i) std::cout<<',';
        position(route[i]);
    }
    std::cout<<"]}\n";
} catch(const std::exception& error) {
    std::cerr<<error.what()<<'\n';
    return 1;
}
