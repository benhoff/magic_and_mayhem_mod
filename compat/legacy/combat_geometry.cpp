#include "combat_geometry.hpp"
#include "../../reconstruction/combat/control.hpp"
#include "../../reconstruction/pathfinding/route_boundary.hpp"
#include "../../reconstruction/pathfinding/route_cell_support.hpp"
#include "../../reconstruction/pathfinding/route_clearance.hpp"
#include "../../reconstruction/pathfinding/route_line.hpp"
#include <algorithm>
#include <cstring>
#include <deque>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>
namespace mnm::legacy::combat_geometry {
namespace {
namespace cp=game::combat_positioning;
namespace rec=reconstruction;
void require(bool b,const char* text){if(!b)throw std::invalid_argument(text);}
Word word(const std::byte* p){Word n=0;for(unsigned i=0;i<4;++i)n|=Word(std::to_integer<unsigned>(p[i]))<<(8*i);return n;}
int integer(Word w){return w<=0x7fffffff?int(w):-1-int(~w);}
cp::Cell position(const Actor& a,unsigned offset=8){return {integer(a[offset]),integer(a[offset+1]),integer(a[offset+2])};}
rec::Coordinates coords(cp::Cell p){return {p.x,p.y,p.z};}
int wrap(int n,int d){return (n%d+d)%d;}
bool same(cp::Cell a,cp::Cell b){return a==b;}
bool valid(cp::Cell p,cp::Footprint f,cp::Cell d){return p.x>=0&&p.x<d.x&&p.y>=0&&p.y<d.y&&p.z>=0&&p.z+int(f.height)<=d.z;}
cp::Footprint footprint(const Actor& a){return {a[6],a[7]};}
bool profile(const Actor& a){return a[6]>=1&&a[6]<=2&&a[7]>=1&&a[7]<=5;}
bool ground(const Actor& a){return profile(a)&&!a[50]&&!a[53]&&!a[54]&&!a[55]&&a[52]<=3&&a[1]!=22;}
bool overlap(cp::Cell a,cp::Footprint af,cp::Cell b,cp::Footprint bf,cp::Cell d){
    if(a.z+int(af.height)<=b.z||b.z+int(bf.height)<=a.z)return false;
    bool x=false,y=false;
    for(unsigned i=0;i<af.width;++i)for(unsigned j=0;j<bf.width;++j){x|=wrap(a.x+int(i),d.x)==wrap(b.x+int(j),d.x);y|=wrap(a.y+int(i),d.y)==wrap(b.y+int(j),d.y);}
    return x&&y;
}
rec::CreatureMovementParameters parameters(const Actor& a){return rec::creature_movement_parameters({int(a[0]),int(a[1]),int(a[53]),int(a[14]),std::uint8_t(a[54]),int(a[6]),int(a[7]),int(a[52])});}
std::string cell(cp::Cell p){return "["+std::to_string(p.x)+","+std::to_string(p.y)+","+std::to_string(p.z)+"]";}
std::vector<cp::Cell> perimeter(cp::Cell t,unsigned aw,unsigned tw,cp::Cell d){
    std::set<std::tuple<int,int,int>> seen;std::vector<cp::Cell> out;
    for(int y=t.y-int(aw);y<=t.y+int(tw);++y)for(int x=t.x-int(aw);x<=t.x+int(tw);++x){
        if(x!=t.x-int(aw)&&x!=t.x+int(tw)&&y!=t.y-int(aw)&&y!=t.y+int(tw))continue;
        cp::Cell q{wrap(x,d.x),wrap(y,d.y),t.z};if(seen.emplace(q.x,q.y,q.z).second)out.push_back(q);
    }
    return out;
}
}
std::vector<Snapshot> decode(const std::vector<std::byte>& data){
    const Word expected[]={0x434d4e4d,0x31304d47,1,16,8,12,0x164,0x40209ca7,64,32,0,0,0,0,0,0};
    require(data.size()>=128&&data.size()<=64u*1024*1024,"geometry file extent");
    for(unsigned i=0;i<16;++i)require(word(data.data()+4*i)==expected[i],"geometry header");
    std::vector<Snapshot> out;std::size_t cursor=64;Word previous=0;
    while(cursor+64<=data.size()){
        const auto* start=data.data()+cursor;
        if(word(start)==3){
            Word f[16];for(unsigned i=0;i<16;++i)f[i]=word(start+i*4);
            require(cursor+64==data.size()&&f[1]==out.size()&&f[2]<=8&&f[2]==f[1]+f[4]+f[5]&&(f[3]==1||f[3]==2),"geometry footer");
            require(f[3]!=1||f[2]==8,"geometry incomplete sampling attempts");
            for(unsigned i=6;i<16;++i)require(!f[i],"geometry failed/reserved footer");return out;
        }
        require(cursor+128<=data.size()&&out.size()<8,"geometry record bound");Snapshot s;
        auto& h=s.header;for(unsigned i=0;i<32;++i)h[i]=word(start+i*4);
        require(h[0]==1&&h[1]>=144&&h[1]<=32u*1024*1024&&h[1]<=data.size()-cursor,"geometry packet length");
        const std::set<Word> samples{1,64,78,79,80,128,256,512};
        require(samples.count(h[2])&&h[2]>previous&&h[3]&&h[5]&&h[6]&&h[7]&&h[8]>=1&&h[8]<=256&&h[9]<=h[8],"geometry identity");
        require(h[10]>=4&&h[10]<=256&&h[11]>=4&&h[11]<=256&&h[12]>=1&&h[12]<=32&&h[13]<8&&h[14]<256,"geometry dimensions/owner");
        require(h[15]==h[10]*h[11]&&h[16]<=h[12]&&h[17]&&h[18]>=1&&h[18]<=4096&&h[24]==1,"geometry map contract");
        require(std::uint64_t(h[7])+std::uint64_t(h[21])<=0x100000000ULL&&std::uint64_t(h[17])+std::uint64_t(h[22])<=0x100000000ULL,"geometry x86 spans");
        for(unsigned i=25;i<32;++i)require(!h[i],"geometry reserved words");
        require(h[19]==h[11]*4&&h[20]==h[12]*4&&h[21]==h[15]*h[12]*12&&h[22]==h[18]*0x164&&h[23]==h[9]*256,"geometry block sizes");
        require(std::uint64_t(144)+h[19]+h[20]+h[21]+h[22]+h[23]==h[1],"geometry block sum");
        Word hash=2166136261u;for(unsigned i=0;i<h[1]-16;++i)hash=(hash^std::to_integer<unsigned>(start[i]))*16777619u;
        const auto* end=start+h[1]-16;require(word(end)==2&&word(end+4)==h[2]&&word(end+8)==h[1]&&word(end+12)==hash,"geometry checksum/trailer");
        std::size_t at=128;s.rows.resize(h[11]);s.layers.resize(h[12]);
        for(unsigned i=0;i<h[11];++i){s.rows[i]=integer(word(start+at));at+=4;require(s.rows[i]==int(i*h[10]),"geometry row layout");}
        for(unsigned i=0;i<h[12];++i){s.layers[i]=integer(word(start+at));at+=4;require(s.layers[i]==int(i*h[15]),"geometry layer layout");}
        // Raw recovered records use the host's verified little-endian integer ABI.
        const Word endian=1;require(*reinterpret_cast<const unsigned char*>(&endian)==1,"little endian host required");
        s.cells.resize(h[21]/12);std::memcpy(s.cells.data(),start+at,h[21]);at+=h[21];
        s.terrain.resize(h[18]);std::memcpy(s.terrain.data(),start+at,h[22]);at+=h[22];
        for(const auto& c:s.cells){unsigned id=std::to_integer<unsigned>(c.unknown_00[0])|(std::to_integer<unsigned>(c.unknown_00[1])<<8);require(id<h[18],"geometry terrain index");}
        std::set<Word> slots;s.actors.resize(h[9]);
        for(auto& a:s.actors){for(unsigned i=0;i<64;++i){a[i]=word(start+at);at+=4;}require(a[0]<h[8]&&slots.insert(a[0]).second&&a[3]&&a[5],"geometry actor identity");}
        previous=h[2];out.push_back(std::move(s));cursor+=h[1];
    }throw std::invalid_argument("geometry missing complete footer");
}
std::string evaluate(const Snapshot& s,Word targetSlot,unsigned budget){
    require(budget<=4096,"geometry search budget");const auto& h=s.header;
    cp::Cell dims{int(h[10]),int(h[11]),int(h[12])};const Actor* target=nullptr;
    for(const auto& a:s.actors)if(a[0]==targetSlot)target=&a;
    require(target&&integer((*target)[4])>0&&(*target)[2]<8&&(*target)[2]!=h[13]&&(h[14]&(1u<<(*target)[2]))&&ground(*target)&&!(*target)[34]&&!(*target)[35],"unsupported stationary hostile target");
    const auto tf=footprint(*target);const auto tp=position(*target);require(valid(tp,tf,dims),"target footprint bounds");
    // Nonzero allocator binding fields are evaluation-local frame tokens, not
    // recovered generations/orders. previous=nullptr always; tokens never escape
    // into another allocation request or the running game.
    cp::Request request;request.session=(std::uint64_t(h[3])<<32)|h[2];request.dimensions=dims;request.target={{targetSlot,h[2]},tp,tf};
    std::map<Word,const Actor*> actors;std::map<Word,std::string> excluded;
    for(const auto& a:s.actors){
        if(a[2]!=h[13]||integer(a[4])<=0||a[14]!=3||a[17]!=targetSlot||a[51]!=0)continue;
        std::string reason;
        if(a[1]!=17)reason="unsupported_melee_type";else if(!ground(a))reason="unsupported_profile";else if(a[34]||a[35])reason="movement_active";else if(a[10]!=(*target)[10])reason="different_layer";else if(!valid(position(a),footprint(a),dims))reason="footprint_bounds";
        if(!reason.empty()){excluded[a[0]]=reason;continue;}
        request.attackers.push_back({{a[0],h[2]},h[2],position(a),footprint(a)});actors[a[0]]=&a;
    }
    require(request.attackers.size()<=32,"geometry cohort exceeds32");
    rec::OccupancyMapView map{{dims.x,dims.y,dims.z},s.cells.data(),s.cells.size(),s.rows.data(),s.rows.size(),s.layers.data(),s.layers.size(),int(h[15]),dims.z};
    rec::CellValidityMapView view{map,s.terrain.data(),s.terrain.size()};
    rec::MovementHelpers movement;movement.dimensions=map.dimensions;movement.boundary=[&]{return int(h[16]);};movement.layer_count=[&]{return dims.z;};
    movement=rec::with_clearance_tests(movement,view);
    rec::RecordQueryHelpers query;query.dimensions=map.dimensions;query.boundary=movement.boundary;
    movement=rec::with_record_query(movement,rec::with_cell_support(query,view));
    rec::ValidityHelpers validity;validity.dimensions=map.dimensions;
    movement=rec::with_validity_test(movement,rec::with_cell_validity_test(validity,view));movement=rec::with_boundary_test(movement);
    rec::CreatureAcceptanceHelpers acceptance;acceptance.dimensions=map.dimensions;
    acceptance.object_state=[&](Word slot){const auto& a=*actors.at(slot);return rec::CreatureAcceptanceState{int(a[0]),int(a[1]),int(a[53]),int(a[14]),std::uint8_t(a[54]),int(a[6]),int(a[7]),int(a[52])};};
    acceptance=rec::with_movement_test(acceptance,movement);
    rec::CellHelpers cells;cells.dimensions=map.dimensions;acceptance=rec::with_cell_test(acceptance,rec::with_occupancy_test(cells,map));
    const auto free=[&](Word slot,cp::Cell p){
        auto f=footprint(*actors.at(slot));if(!valid(p,f,dims))return false;
        for(const auto& a:s.actors){
            if(a[0]==slot||integer(a[4])<=0)continue;
            // Occupancy remains frozen for ALL peers. Moving actors also reserve
            // their observed next footprint; unknown reservation geometry refuses.
            if(!profile(a)||!valid(position(a),footprint(a),dims))return false;
            if(overlap(p,f,position(a),footprint(a),dims))return false;
            if(a[34]||a[35]){auto next=position(a,a[29]?26:21);if(!valid(next,footprint(a),dims)||overlap(p,f,next,footprint(a),dims))return false;}
        }return rec::test_creature_cell(slot,coords(p),acceptance);
    };
    cp::Services services;
    services.standing=[&](const auto& a,const auto&,cp::Cell p){if(!free(a.identity.slot,p))return false;int category;return rec::test_movement(coords(p),coords(p),parameters(*actors.at(a.identity.slot)),category,-1,movement);};
    services.attackReach=[&](const auto& a,const auto&,cp::Cell p){
        rec::combat::ReachActor av{{p.x,p.y,p.z},p.z*16,int(a.footprint.width),int(a.footprint.height),{},0};
        rec::combat::ReachActor tv{{tp.x,tp.y,tp.z},integer((*target)[13]),int(tf.width),int(tf.height),{},0};
        return rec::combat::meleeReach(av,tv,{dims.x,dims.y,dims.z},[&](auto from,auto to){return rec::test_creature_line({from.x,from.y,from.z},{to.x,to.y,to.z},rec::CreatureMovementParameters{1,1,1,3,0,0,0},{map.dimensions,[&](auto x,auto y,const auto& p,int& c,int record){return rec::test_movement(x,y,p,c,record,movement);}});}).admitted;
    };
    struct Search{unsigned expanded=0;bool exhausted=false;std::map<std::pair<int,int>,cp::Cell> parent;};
    std::map<Word,Search> searches;
    const auto search=[&](const cp::Attacker& a)->Search&{
        auto [it,inserted]=searches.emplace(a.identity.slot,Search{});auto& tree=it->second;if(!inserted)return tree;
        std::deque<cp::Cell> queue{a.position};tree.parent[{a.position.x,a.position.y}]=a.position;
        while(!queue.empty()&&tree.expanded<budget){
            auto from=queue.front();queue.pop_front();++tree.expanded;
            for(int dy=-1;dy<=1;++dy)for(int dx=-1;dx<=1;++dx){
                if(!dx&&!dy)continue;cp::Cell to{wrap(from.x+dx,dims.x),wrap(from.y+dy,dims.y),from.z};
                if(tree.parent.count({to.x,to.y})||!free(a.identity.slot,to))continue;int category;
                if(!rec::accept_creature_move(a.identity.slot,coords(from),coords(to),false,category,acceptance))continue;
                tree.parent[{to.x,to.y}]=from;queue.push_back(to);
            }
        }tree.exhausted=!queue.empty();return tree;
    };
    services.approach=[&](const auto& a,const auto&,cp::Cell p){auto& tree=search(a);return tree.parent.count({p.x,p.y})!=0;};
    std::ostringstream out;out<<"{\"sequence\":"<<h[2]<<",\"target\":"<<targetSlot<<",\"excluded\":[";bool comma=false;
    for(const auto& [slot,reason]:excluded){if(comma)out<<',';comma=true;out<<"{\"slot\":"<<slot<<",\"reason\":\""<<reason<<"\"}";}out<<"],\"candidates\":[";comma=false;
    for(const auto& a:request.attackers)for(auto p:perimeter(tp,a.footprint.width,tf.width,dims)){
        const bool standing=services.standing(a,request.target,p),reach=standing&&services.attackReach(a,request.target,p),route=reach&&services.approach(a,request.target,p);
        if(comma)out<<',';comma=true;out<<"{\"slot\":"<<a.identity.slot<<",\"position\":"<<cell(p)<<",\"standing\":"<<(standing?"true":"false")<<",\"reach\":"<<(standing?(reach?"true":"false"):"null")<<",\"route_certified\":"<<(reach?(route?"true":"false"):"null")<<",\"path\":[";
        if(route){std::vector<cp::Cell> path;auto q=p;const auto& tree=searches.at(a.identity.slot);
            for(unsigned n=0;;++n){require(n<=tree.parent.size(),"geometry predecessor cycle");path.push_back(q);if(same(q,a.position))break;q=tree.parent.at({q.x,q.y});}
            std::reverse(path.begin(),path.end());for(unsigned n=0;n<path.size();++n){if(n)out<<',';out<<cell(path[n]);}
        }out<<"]}";
    }
    out<<"],\"assignments\":[";
    if(!request.attackers.empty()){
        const auto plan=cp::allocate(request,services,nullptr);comma=false;
        for(const auto& a:plan.assignments){if(comma)out<<',';comma=true;const char* status=a.status==cp::Status::holding?"holding":a.status==cp::Status::assigned?"assigned":"waiting";
            out<<"{\"slot\":"<<a.actor.slot<<",\"status\":\""<<status<<"\",\"position\":"<<(a.position?cell(*a.position):"null")<<",\"observed_chosen\":"<<cell(position(*actors.at(a.actor.slot),18))<<"}";
        }
    }out<<"],\"searches\":[";comma=false;
    for(const auto& [slot,tree]:searches){if(comma)out<<',';comma=true;out<<"{\"slot\":"<<slot<<",\"expanded\":"<<tree.expanded<<",\"budget_exhausted\":"<<(tree.exhausted?"true":"false")<<"}";}
    out<<"]}";return out.str();
}
}
