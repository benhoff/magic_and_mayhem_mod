#include "../../compat/legacy/combat_approach.hpp"
#include <charconv>
#include <cstring>
#include <iostream>
#include <string_view>
namespace legacy=mnm::legacy::combat_approach;
namespace cp=mnm::game::combat_positioning;
namespace ca=mnm::game::combat_approach;
template<class T> T load(const void* p,unsigned at){T v;std::memcpy(&v,static_cast<const std::byte*>(p)+at,sizeof(v));return v;}
int integer(const char* p){int v;auto s=std::string_view(p);auto r=std::from_chars(s.data(),s.data()+s.size(),v);if(r.ec!=std::errc{}||r.ptr!=s.data()+s.size())throw std::invalid_argument("integer argument");return v;}
void cell(cp::Cell p){std::cout<<'['<<p.x<<','<<p.y<<','<<p.z<<']';}
const char* phase(ca::Phase p){switch(p){case ca::Phase::holding:return "holding";case ca::Phase::approaching:return "approaching";case ca::Phase::blocked:return "blocked";case ca::Phase::waitingForSpace:return "waiting_for_space";case ca::Phase::planning:return "planning";}throw std::logic_error("phase");}
int main(int argc,char** argv){
 try{
    if(argc!=10)throw std::invalid_argument("Usage: combat-approach-replay WORLD TARGET_SLOT X Y Z WIDTH HEIGHT FINE_HEIGHT WORK_BUDGET");
    auto s=mnm::reconstruction::read_route_world(argv[1]);const auto* o=&s->object;const auto* t=s->scalar_type.data();
    cp::Attacker a{{load<unsigned>(o,0),1},1,{load<int>(o,8),load<int>(o,12),load<int>(o,16)},
        {load<unsigned>(t,8),load<unsigned>(t,12)}};
    legacy::TargetSample target{{{unsigned(integer(argv[2])),1},{integer(argv[3]),integer(argv[4]),integer(argv[5])},
        {unsigned(integer(argv[6])),unsigned(integer(argv[7]))}},integer(argv[8])};
    const auto budget=integer(argv[9]);if(budget<0||budget>int(ca::maxRouteWork))throw std::invalid_argument("work budget");
    legacy::Provider provider(*s,a,target);auto request=provider.request(1,1,unsigned(budget));auto services=provider.services();ca::Controller controller;
    const auto result=controller.update(request,services);const auto& intent=result.intents.at(0);
    std::cout<<"{\"success\":true,\"identity_scope\":\"single_snapshot_evaluation_local\",\"phase\":\""<<phase(intent.phase)<<"\",\"work\":"<<result.routeWork
        <<",\"expanded\":"<<provider.expanded()<<",\"discovered\":"<<provider.discovered()<<",\"destination\":";
    if(intent.destination)cell(*intent.destination);else std::cout<<"null";
    std::cout<<",\"path\":[";bool comma=false;
    if(intent.destination)for(auto p:provider.path(*intent.destination)){if(comma)std::cout<<',';comma=true;cell(p);}
    std::cout<<"],\"candidates\":[";comma=false;
    const auto d=request.positions.dimensions;const auto wrap=[](int v,int n){return (v%n+n)%n;};
    for(int y=-int(a.footprint.width);y<=int(target.target.footprint.width);++y)
     for(int x=-int(a.footprint.width);x<=int(target.target.footprint.width);++x){
        if(x!=-int(a.footprint.width)&&x!=int(target.target.footprint.width)&&y!=-int(a.footprint.width)&&y!=int(target.target.footprint.width))continue;
        cp::Cell p{wrap(target.target.position.x+x,d.x),wrap(target.target.position.y+y,d.y),target.target.position.z};
        const bool standing=services.standing(a,target.target,p),reach=standing&&services.attackReach(a,target.target,p);
        if(comma)std::cout<<',';comma=true;std::cout<<"{\"position\":";cell(p);std::cout<<",\"standing\":"<<(standing?"true":"false")<<",\"reach\":"<<(standing?(reach?"true":"false"):"null")<<",\"route\":";
        if(!reach)std::cout<<"null";else{const auto v=services.approach(a,target.target,p,0).verdict;std::cout<<'"'<<(v==ca::Verdict::reachable?"reachable":v==ca::Verdict::blocked?"blocked":"pending")<<'"';}
        std::cout<<'}';
     }
    std::cout<<"]}\n";return 0;
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
