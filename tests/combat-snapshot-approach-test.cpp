#include "../compat/legacy/combat_approach.hpp"
#include <cstring>
#include <iostream>
#include <stdexcept>
namespace rec=mnm::reconstruction;
namespace cp=mnm::game::combat_positioning;
namespace ca=mnm::game::combat_approach;
namespace legacy=mnm::legacy::combat_approach;
namespace {
unsigned checks=0;
void require(bool v,const char* text){++checks;if(!v)throw std::runtime_error(text);}
template<class F> void invalid(F f){bool caught=false;try{f();}catch(const std::invalid_argument&){caught=true;}require(caught,"invalid binding/profile/map refused");}
template<class T> void write(void* p,unsigned at,T v){std::memcpy(static_cast<std::byte*>(p)+at,&v,sizeof(v));}
rec::RouteWorldSnapshot world(unsigned width=2,unsigned height=2,bool stairs=true){
 rec::RouteWorldSnapshot s;s.dimensions={8,8,6};s.plane_stride=64;s.boundary=1;s.budget=4096;
 s.object_token=0x1200000;s.cell_base=0x1000000;s.target={6,4,stairs?2:1};s.default_scalar=720;s.slope_global=.969F;
 for(int i=0;i<8;++i)s.rows.push_back(i*8);for(int i=0;i<6;++i)s.layers.push_back(i*64);
 s.cells.resize(384);s.terrain.resize(2);s.terrain[1].classification_94=16;s.terrain[1].flags_b0=8;
 for(int y=0;y<8;++y)for(int x=0;x<8;++x)write(&s.cells[(stairs&&x>=4?64:0)+y*8+x],0,std::uint16_t(1));
 write(&s.object,0,5);write(&s.object,4,1);write(&s.object,0xe4,100);write(&s.object,8,1);write(&s.object,12,3);write(&s.object,16,1);write(&s.object,0x1c,16);
 write(&s.object,0xa8,17);write(&s.object,0x5ec,3);write(s.scalar_type.data(),8,width);write(s.scalar_type.data(),12,height);
 write(s.scalar_type.data(),0x44,1);return s;
}
cp::Attacker actor(unsigned w=2,unsigned h=2){return {{5,1},1,{1,3,1},{w,h}};}
legacy::TargetSample enemy(int z=2){return {{{2,1},{6,4,z},{1,2}},z*16};}
void paths(){
 auto s=world();auto a=actor();auto t=enemy();legacy::Provider p(s,a,t);auto services=p.services();auto r=p.request(1,1,1);ca::Controller c;
 ca::Result result;unsigned charged=0;
 for(unsigned i=0;i<384;++i){result=c.update(r,services);charged+=result.routeWork;require(result.routeWork<=1,"one-expansion update allowance");if(result.intents[0].phase!=ca::Phase::planning)break;}
 require(result.intents[0].phase==ca::Phase::approaching,"large ground actor reaches higher fighting layer");
 const auto goal=*result.intents[0].destination;const auto path=p.path(goal);
 require(path.front()==a.position&&path.back()==goal&&goal.z==2,"complete endpoint certificate");
 bool changed=false;for(unsigned i=1;i<path.size();++i){changed|=path[i].z!=path[i-1].z;require(path[i].z>=1&&path[i].z<=2,"supported height range");
  const auto dx=std::abs(path[i].x-path[i-1].x),dy=std::abs(path[i].y-path[i-1].y),dz=std::abs(path[i].z-path[i-1].z);
  require((dx<=1||dx==7)&&(dy<=1||dy==7)&&dz<=1&&(dx||dy||dz),"certificate consists of adjacent toroidal moves");
 }
 require(changed&&charged==p.expanded(),"real stair transition and exact total charged work");
 require(services.standing(a,t.target,goal)&&services.attackReach(a,t.target,goal),"whole footprint and melee reach");
 require(c.update(r,services).reused,"completed controller result stable");
 auto known=services.approach(a,t.target,goal,0);require(known.verdict==ca::Verdict::reachable&&!known.work,"cached positive certificate needs no extra work");
 auto low=p.request(1,1);low.positions.crossLayerApproach=false;invalid([&]{c.update(low,services);});
 // Input bytes are owned; later caller mutation cannot alter services/proofs.
 for(auto& cell:s.cells){cell.flags_0a=3;cell.occupant_04=7;}
 require(services.standing(a,t.target,goal),"caller mutation cannot alter snapshot");
 auto bindings=a;++bindings.order;invalid([&]{services.standing(bindings,t.target,goal);});
 bindings=a;++bindings.identity.generation;invalid([&]{services.approach(bindings,t.target,goal,1);});
 auto other=t.target;++other.identity.generation;invalid([&]{services.attackReach(a,other,goal);});
 auto escaped=[](){legacy::Provider temporary(world(),actor(),enemy());return temporary.services();}();
 require(escaped.standing(a,t.target,a.position),"service closures retain map and search ownership");
}
void refusals(){
 auto s=world(2,2,false);auto a=actor();auto t=enemy(1);
 auto idle=world();write(&idle.object,0x5ec,1);
 invalid([&]{legacy::Provider p(idle,a,enemy());});
 legacy::Provider retained(idle,a,enemy(),true);ca::Controller shadow;
 require(shadow.update(retained.request(1,1),retained.services()).intents[0].destination.has_value(),"explicit observed attack intent survives original idle fallback");
 write(&idle.object,0x5ec,2);invalid([&]{legacy::Provider p(idle,a,enemy(),true);});
 // Impassable two-column toroidal wall bands divide the flat surface.
 for(int y=0;y<8;++y)for(int x:{0,4})s.cells[64+y*8+x].flags_0a=0x20;
 legacy::Provider blocked(s,a,t);auto services=blocked.services();ca::Controller c;auto r=blocked.request(1,1);
 auto result=c.update(r,services);require(result.intents[0].phase==ca::Phase::blocked&&!result.intents[0].destination,"closed real terrain footprint component has no admitted route");
 require(c.update(r,services).reused,"completed blocked search remains stable");
 auto missing=services.approach(a,t.target,{5,4,1},0);require(missing.verdict==ca::Verdict::blocked&&!missing.work,"queue exhaustion certifies absence within frozen graph");
 legacy::Provider pending(world(),a,enemy());auto ps=pending.services();auto zero=ps.approach(a,enemy().target,{4,4,2},0);
 require(zero.verdict==ca::Verdict::pending&&!zero.work&&pending.path({4,4,2}).empty(),"zero budget never certifies partial path");
 auto occupied=world(2,2,false);occupied.cells[64+4*8+4].flags_0a=3;occupied.cells[64+4*8+4].occupant_04=7;
 legacy::Provider occupancy(occupied,a,enemy(1));auto os=occupancy.services();require(!os.standing(a,enemy(1).target,{3,4,1}),"far column in wide footprint blocks occupied destination");
 auto ceiling=world(2,2,false);write(&ceiling.cells[2*64+4*8+4],0,std::uint16_t(1));
 legacy::Provider clearance(ceiling,a,enemy(1));require(!clearance.services().standing(a,enemy(1).target,{3,4,1}),"wide overhead clearance rejects endpoint");
 for(unsigned which=0;which<6;++which){auto bad=world();if(which==0)bad.rows[1]=0;if(which==1)write(&bad.object,0x104,1);if(which==2)write(bad.scalar_type.data(),8,3);if(which==3)bad.cells.pop_back();if(which==4)bad.layers[1]=0;if(which==5)write(&bad.object,0x723,std::uint8_t(1));invalid([&]{legacy::Provider p(bad,a,enemy());});}
 // One-wide profiles use the same recovered checks on the same stair map.
 legacy::Provider small(world(1,1),actor(1,1),enemy());ca::Controller one;
 auto simple=one.update(small.request(1,1),small.services());require(simple.intents[0].destination.has_value(),"small profile also gets a real route");
 legacy::Provider invalidated(world(),a,enemy());auto badServices=invalidated.services();
 invalid([&]{badServices.approach(a,enemy().target,{4,4,2},ca::maxRouteWork+1);});
 invalid([&]{invalidated.path(a.position);});
 invalid([&]{badServices.standing(a,enemy().target,a.position);});
 auto oversized=world();oversized.dimensions={256,256,32};invalid([&]{legacy::Provider p(oversized,a,enemy());});
}
}
int main(){try{paths();refusals();std::cout<<"{\"success\":true,\"checks\":"<<checks<<"}\n";return 0;}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
