#include "native_regional.hpp"
#include <algorithm>
#include <cstring>
namespace mnm::command_session {
namespace r=reconstruction;
bool nativeRegionalLegal(NativeCreatureGeometry &geometry,const model::AutonomousCreature &a,model::Cell p,int boundary){
  auto h=geometry.movement();auto parameters=r::creature_movement_parameters(geometry.actor(a.ai.slot));const r::Coordinates q{p.x,p.y,p.z};
  return h.check(r::MovementCheck::check_46b0,q,parameters)&&!h.check(r::MovementCheck::check_41a0,q,parameters)&&
    (h.record(q,parameters)||(parameters.type_44==2&&p.z<boundary)||parameters.object_104);
}
void nativeRegionalAdjust(Continuation &c,NativeCreatureGeometry &g,const model::AutonomousCreature &a,model::Cell &p,int boundary){
  const auto d=c.world.dimensions;
  const auto kind=[&](model::Cell p){return c.native.cells.at((p.z*d.y+p.y)*d.x+p.x).kind;};
  bool lowered=false;
  if(!a.flag104&&!kind(p)){while(p.z>1){--p.z;lowered=true;if(kind(p))break;}}
  auto parameters=r::creature_movement_parameters(g.actor(a.ai.slot));
  if(parameters.type_44==2&&p.z<boundary)p.z=boundary-parameters.type_0c;
  if(nativeRegionalLegal(g,a,p,boundary))return;
  auto h=g.movement();auto point=r::Coordinates{p.x,p.y,p.z};auto probe=parameters;probe.type_0c=probe.type_08=probe.object_104=1;probe.type_44=3;probe.type_index=0;probe.special_state=0;
  // The one-cell probe has flag104=1, so4f4900 bypasses support.
  bool free=!h.check(r::MovementCheck::check_46b0,point,probe)||h.check(r::MovementCheck::check_41a0,point,probe);
  auto wrapStep=[](int value,int offset,int dim){auto sum=std::int64_t(value)+offset;if(sum<0)sum+=dim;if(sum>=dim)sum-=dim;return int(sum);};
  for(const auto offset:r::kAdjacentOffsets){
    const auto z=std::int64_t(point.z)+offset.z;
    if(z<0||z>=d.z)continue;
    const r::Coordinates q{wrapStep(point.x,offset.x,d.x),wrapStep(point.y,offset.y,d.y),int(z)};
    model::Cell candidate{q.x,q.y,q.z};int category=5;
    if(!free&&!r::test_movement(point,q,probe,category,-1,h))continue;
    if(nativeRegionalLegal(g,a,candidate,boundary)){p=candidate;return;}
  }
  (void)lowered; // Original return flag is not consumed by5128a0.
}
void nativeRegionalCandidate(Continuation &c,const NativeCreatureProfile &p,NativeCreatureGeometry &g,const model::AutonomousCreature &a,model::Cell &candidate,unsigned parameter,model::Cell desired){
  const auto &t=p.types.at(a.ai.type);auto h=g.movement();const auto parameters=r::creature_movement_parameters(g.actor(a.ai.slot));
  model::regionalCandidate(a,candidate,parameter,desired,t.scalar.type_3c!=0,t.regionalFlightClearance,t.movementKind,p.boundary,c.world.dimensions.z,
    [h,parameters](auto q){return h.check(r::MovementCheck::check_46b0,{q.x,q.y,q.z},parameters);});
}
model::RegionalQuery nativeRegionalQuery(const NativeCreatureGeometry &g,const model::AutonomousCreature &a,const model::ActorRegionQuery &q){
  return {r::creature_movement_parameters(g.actor(a.ai.slot)),true,q.command!=0,q.marker69c!=0};
}
model::RegionalServices nativeRegionalServices(Continuation &c,const NativeCreatureProfile &p,NativeCreatureGeometry &g,const model::AutonomousCreature &a){
  model::RegionalServices s;
  s.legal=[&g,&a,&p](auto q){return nativeRegionalLegal(g,a,q,p.boundary);};
  s.line=[&g,&a](auto from,auto to){return g.line(a,from,to);};
  s.danger=[&c,&a](int id){return model::regionDanger(a,c.native.regions.at(unsigned(id)),c.native.regionalRiskPowers);};
  s.boundedRoute=[&g,&a](auto from,auto to){
    auto object=g.routeObject(a);std::memcpy(reinterpret_cast<unsigned char *>(&object)+8,&from.x,4);std::memcpy(reinterpret_cast<unsigned char *>(&object)+12,&from.y,4);std::memcpy(reinterpret_cast<unsigned char *>(&object)+16,&from.z,4);
    auto neighbors=g.neighbors(a);
    const r::Coordinates targetCoord{to.x,to.y,to.z};
    struct ExpandCtx {
      const r::NeighborHelpers &neighbors;
      model::Cell from;
      r::Coordinates target;
      std::uint32_t token;
    } expandCtx{neighbors,from,targetCoord,static_cast<std::uint32_t>(a.ai.slot+1)};
    r::SearchWorld world{neighbors.dimensions,neighbors.node_at,neighbors.coordinates,{},
      [&expandCtx](auto current,const auto &prior,const auto &object,unsigned,std::vector<r::Candidate> &out){
        auto desc=r::creature_descriptor(object,expandCtx.token,0,expandCtx.target);
        desc.start={expandCtx.from.x,expandCtx.from.y,expandCtx.from.z};
        r::generate_neighbors_into(current,prior,desc,expandCtx.neighbors,out);
      }};
    r::RouteContextPrefix context{};context.unknown_route_flag=1;r::ScopedSearchState scoped;int budget=12;
    const auto result=r::route_search(context,object,0,targetCoord,budget,scoped.state,world);
    const auto endpoint=world.node_at(targetCoord);return std::find(result.path.begin(),result.path.end(),endpoint)!=result.path.end();
  };
  return s;
}
model::RegionalPortalSnapResult nativeSnapPortalToReachableRegion(
    Continuation &c, const NativeCreatureProfile &p, NativeCreatureGeometry &g,
    const model::AutonomousCreature &referenceActor, model::Cell targetPos,
    const std::function<std::optional<model::Cell>(model::Cell)> &snapLegal,
    int budget) {
  const auto movement =
      r::creature_movement_parameters(g.actor(referenceActor.ai.slot));
  const auto services = nativeRegionalServices(c, p, g, referenceActor);
  return model::snapToReachableNavigationRegion(
      c.native.regions, referenceActor.ai.position, targetPos, movement,
      c.world.dimensions, p.boundary, services, snapLegal, budget);
}
model::SegmentCompletionEnvironment nativeRegionalEnvironment(const Continuation &c){
  model::SegmentCompletionEnvironment env;env.regionContinuation=c.native.route.useRegions;for(const auto &r:c.native.regions)env.regions.push_back({r.position,r.parameter});return env;
}
} // namespace mnm::command_session
