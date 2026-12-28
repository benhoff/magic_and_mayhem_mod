#include "native_geometry.hpp"
#include "../../game/simulation/pe32_terrain_placement_intel.hpp"
#include "../../reconstruction/pathfinding/route_footprint_height.hpp"
#include "../../reconstruction/pathfinding/route_world.hpp"
#include "../../reconstruction/pathfinding/route_boundary.hpp"
#include "../../reconstruction/pathfinding/route_cell_support.hpp"
#include "../../reconstruction/pathfinding/route_clearance.hpp"
#include <atomic>
#include <cstring>
#include <stdexcept>
namespace mnm::command_session {
namespace {
std::uint64_t nextOccupancyCacheInstanceId() noexcept {
  static std::atomic<std::uint64_t> counter{1u};
  return counter.fetch_add(1u, std::memory_order_relaxed);
}
reconstruction::Coordinates coordinates(model::Cell p){return {p.x,p.y,p.z};}
std::size_t index(const Continuation &s,model::Cell p){auto d=s.world.dimensions;if(p.x<0||p.x>=d.x||p.y<0||p.y>=d.y||p.z<0||p.z>=d.z)throw std::invalid_argument("native geometry coordinates");return (std::size_t(p.z)*d.y+p.y)*d.x+p.x;}
template<class T>void put(void *p,unsigned at,T value){std::memcpy(static_cast<unsigned char*>(p)+at,&value,sizeof(value));}
}
NativeCreatureGeometry::NativeCreatureGeometry(Continuation &s,const NativeCreatureProfile &p):state_(s),profile_(p){}
void NativeCreatureGeometry::syncCell(NativeProviderState::NativeOccupancyCache &cache, std::size_t idx){
  const auto &v=state_.native.cells[idx];
  auto &c=cache.cells[idx];
  put(&c,0,v.kind);
  c.occupant_04=v.occupant;
  put(&c,8,v.links);
  c.flags_0a=v.flags&255;
  c.unknown_0b=std::byte(v.flags>>8);
}
NativeProviderState::NativeOccupancyCache &NativeCreatureGeometry::ensureCache(){
  const auto d=state_.world.dimensions;
  auto &slot=state_.native.geometryCache;
  if(slot && slot->valid && slot->cellEpoch==state_.native.cellEpoch &&
     slot->dx==d.x && slot->dy==d.y && slot->dz==d.z &&
     slot->cells.size()==state_.native.cells.size())
    return *slot;
  if(!slot || slot.use_count()>1){
    slot=std::make_shared<NativeProviderState::NativeOccupancyCache>();
    slot->instanceId=nextOccupancyCacheInstanceId();
  }else if(slot->instanceId==0u){
    slot->instanceId=nextOccupancyCacheInstanceId();
  }
  auto &cache=*slot;
  if(cache.dx!=d.x || cache.dy!=d.y || cache.dz!=d.z){
    cache.rows.resize(d.y);
    cache.layers.resize(d.z);
    for(int y=0;y<d.y;++y)cache.rows[y]=y*d.x;
    for(int z=0;z<d.z;++z)cache.layers[z]=z*d.x*d.y;
    cache.dx=d.x; cache.dy=d.y; cache.dz=d.z;
  }
  cache.cells.resize(state_.native.cells.size());
  bool allTerrainValid = !profile_.terrain.empty();
  const auto terrainCount = profile_.terrain.size();
  for(std::size_t i=0;i<cache.cells.size();++i){
    syncCell(cache,i);
    if(state_.native.cells[i].kind>=terrainCount)allTerrainValid=false;
  }
  cache.cellEpoch=state_.native.cellEpoch;
  cache.valid=true;
  cache.terrainValid=allTerrainValid;
  return cache;
}
reconstruction::CellValidityMapView NativeCreatureGeometry::view(){
  auto &cache=ensureCache();
  auto d=state_.world.dimensions;
  return {{ {d.x,d.y,d.z},cache.cells.data(),cache.cells.size(),cache.rows.data(),cache.rows.size(),cache.layers.data(),cache.layers.size(),d.x*d.y,d.z},profile_.terrain.data(),profile_.terrain.size()};
}
reconstruction::CreatureAcceptanceState NativeCreatureGeometry::actor(unsigned slot) const{
  const auto &a=state_.world.creatures.at(slot);const auto &t=profile_.types.at(a.ai.type);
  if(a.width!=unsigned(t.width)||a.height!=unsigned(t.height))throw std::invalid_argument("native actor definition shape differs");
  return {int(slot+1),int(a.ai.type),int(a.flag104),int(a.ai.behavior),std::uint8_t(a.block723),t.width,t.height,t.movementKind};
}
reconstruction::MovementHelpers NativeCreatureGeometry::movement(){
  ensureHelpers();
  return *cachedMovement_;
}
reconstruction::CreatureAcceptanceHelpers NativeCreatureGeometry::acceptance(){
  ensureHelpers();
  return *cachedAcceptance_;
}
void NativeCreatureGeometry::invalidateHelpers() noexcept{
  cachedCachePtr_=nullptr;
  cachedCacheId_=0u;
  cachedCellsData_=nullptr;
  cachedRowsData_=nullptr;
  cachedLayersData_=nullptr;
  cachedCellsSize_=0u;
  cachedCellEpoch_=0u;
  cachedTerrainData_=nullptr;
  cachedTerrainSize_=0u;
  cachedAcceptance_.reset();
  cachedMovement_.reset();
  cachedView_.reset();
}
void NativeCreatureGeometry::ensureHelpers(){
  auto &cache=ensureCache();
  const void *cellsData=cache.cells.data();
  const void *rowsData=cache.rows.data();
  const void *layersData=cache.layers.data();
  const std::size_t cellsSize=cache.cells.size();
  const void *terrainData=profile_.terrain.data();
  const std::size_t terrainSize=profile_.terrain.size();
  if(cachedAcceptance_.has_value() &&
     cachedCachePtr_==&cache &&
     cachedCacheId_==cache.instanceId &&
     cachedCellsData_==cellsData &&
     cachedRowsData_==rowsData &&
     cachedLayersData_==layersData &&
     cachedCellsSize_==cellsSize &&
     cachedCellEpoch_==cache.cellEpoch &&
     cachedTerrainData_==terrainData &&
     cachedTerrainSize_==terrainSize){
    return;
  }
  const auto d=state_.world.dimensions;
  reconstruction::CellValidityMapView v{
      {{d.x,d.y,d.z},cache.cells.data(),cache.cells.size(),cache.rows.data(),cache.rows.size(),cache.layers.data(),cache.layers.size(),d.x*d.y,d.z},
      profile_.terrain.data(),profile_.terrain.size()};
  reconstruction::MovementHelpers h;
  h.dimensions={d.x,d.y,d.z};
  const auto boundary=profile_.boundary;
  h.boundary=[boundary]{return boundary;};
  h.layer_count=[d]{return d.z;};
  reconstruction::RecordQueryHelpers q;
  q.dimensions=h.dimensions;
  q.boundary=h.boundary;
  h=reconstruction::with_clearance_tests(h,v);
  h=reconstruction::with_record_query(h,reconstruction::with_cell_support(q,v));
  reconstruction::ValidityHelpers valid;
  valid.dimensions=h.dimensions;
  h=reconstruction::with_validity_test(h,reconstruction::with_cell_validity_test(valid,v));
  h=reconstruction::with_boundary_test(h);
  reconstruction::CreatureAcceptanceHelpers a;
  a.dimensions=h.dimensions;
  a.object_state=[this](unsigned token){if(!token)throw std::invalid_argument("native actor token");return actor(token-1);};
  a=reconstruction::with_movement_test(a,h);
  reconstruction::CellHelpers ch;
  ch.dimensions=a.dimensions;
  a=reconstruction::with_cell_test(a,reconstruction::with_occupancy_test(ch,v.map));
  cachedView_=v;
  cachedMovement_=std::move(h);
  cachedAcceptance_=std::move(a);
  cachedCachePtr_=&cache;
  cachedCacheId_=cache.instanceId;
  cachedCellsData_=cellsData;
  cachedRowsData_=rowsData;
  cachedLayersData_=layersData;
  cachedCellsSize_=cellsSize;
  cachedCellEpoch_=cache.cellEpoch;
  cachedTerrainData_=terrainData;
  cachedTerrainSize_=terrainSize;
}
std::vector<model::Cell> NativeCreatureGeometry::initialStands(unsigned slot) {
  // No reservations can change during this scan. Reuse one occupancy image
  // for the same legal() and ground() predicates across the interior.
  const auto movementTest = movement();
  const auto cellTest = acceptance();
  const auto parameters = reconstruction::creature_movement_parameters(actor(slot));
  const auto d = state_.world.dimensions;
  std::vector<model::Cell> result;
  for (int z = 1; z < d.z - 1; ++z)
    for (int y = 1; y < d.y - 2; ++y)
      for (int x = 1; x < d.x - 2; ++x) {
        const model::Cell point{x, y, z};
        const auto q = coordinates(point);
        if (reconstruction::test_creature_cell(slot + 1, q, cellTest) &&
            movementTest.check(reconstruction::MovementCheck::check_46b0, q, parameters) &&
            movementTest.record(q, parameters) != 0u)
          result.push_back(point);
      }
  return result;
}
bool NativeCreatureGeometry::cell(const model::AutonomousCreature &a,model::Cell p){(void)index(state_,p);ensureHelpers();return reconstruction::test_creature_cell(a.ai.slot+1,coordinates(p),*cachedAcceptance_);}
bool NativeCreatureGeometry::legal(const model::AutonomousCreature &a,model::Cell p){(void)index(state_,p);ensureHelpers();const auto parameters=reconstruction::creature_movement_parameters(actor(a.ai.slot));const auto q=coordinates(p);return reconstruction::test_creature_cell(a.ai.slot+1,q,*cachedAcceptance_)&&cachedMovement_->check(reconstruction::MovementCheck::check_46b0,q,parameters);}
bool NativeCreatureGeometry::terrainPassable(const model::AutonomousCreature &a,model::Cell p){(void)index(state_,p);ensureHelpers();return cachedMovement_->check(reconstruction::MovementCheck::check_46b0,coordinates(p),reconstruction::creature_movement_parameters(actor(a.ai.slot)));}
bool NativeCreatureGeometry::ground(const model::AutonomousCreature &a,model::Cell p){(void)index(state_,p);ensureHelpers();return cachedMovement_->record(coordinates(p),reconstruction::creature_movement_parameters(actor(a.ai.slot)))!=0u;}
bool NativeCreatureGeometry::move(const model::AutonomousCreature &a,model::Cell from,model::Cell to,unsigned &category){int out=int(category);ensureHelpers();const auto ok=reconstruction::accept_creature_move(a.ai.slot+1,coordinates(from),coordinates(to),false,out,*cachedAcceptance_);category=unsigned(out);return ok;}
bool NativeCreatureGeometry::terrainMove(const model::AutonomousCreature &a,model::Cell from,model::Cell to,unsigned &category){int out=int(category);ensureHelpers();const auto ok=reconstruction::test_movement(coordinates(from),coordinates(to),reconstruction::creature_movement_parameters(actor(a.ai.slot)),out,-1,*cachedMovement_);category=unsigned(out);return ok;}
int NativeCreatureGeometry::height(model::Cell p,unsigned width){

  if(width!=2){const auto kind=state_.native.cells.at(index(state_,p)).kind;return kind?profile_.terrain.at(kind).classification_94:0;}
  const auto d=state_.world.dimensions;std::array<std::uint16_t,4> kinds{};
  if(state_.native.wizards&&state_.native.wizards->economy.originalRules){
    // Exact Chaos.exe 0x004f3260 (Map::GetLargeFootprintHeight): reads raw
    // Cell* offsets {0, +1, +width, +width+1} linearly without toroidal wrap
    // (on y == d.y - 1, +width reads row 0 of z+1 which is air -> height 0).
    const std::size_t base=index(state_,p);
    const std::size_t n=state_.native.cells.size();
    const std::size_t row=std::size_t(d.x);
    const std::size_t offs[4]={0u,1u,row,row+1u};
    for(unsigned k=0u;k<4u;++k)
      kinds[k]=(base+offs[k]<n)?state_.native.cells[base+offs[k]].kind:0u;
  }else{
    unsigned cursor=0;
    for(int y=0;y<2;++y)for(int x=0;x<2;++x){auto q=p;q.x=(q.x+x)%d.x;q.y=(q.y+y)%d.y;kinds[cursor++]=state_.native.cells.at(index(state_,q)).kind;}
  }
  return reconstruction::large_footprint_height(kinds,[this](auto kind){return profile_.terrain.at(kind).classification_94;});
}
bool NativeCreatureGeometry::line(const model::AutonomousCreature &a,model::Cell from,model::Cell to){
  ensureHelpers();
  const auto &h=*cachedMovement_;
  auto p=reconstruction::creature_movement_parameters(actor(a.ai.slot));
  return reconstruction::test_creature_line(coordinates(from),coordinates(to),p,{h.dimensions,[&h](auto x,auto y,const auto &parameters,int &category,int original){return reconstruction::test_movement(x,y,parameters,category,original,h);}});
}
bool NativeCreatureGeometry::bresenhamPath(const model::AutonomousCreature &a,model::Cell from,model::Cell to){
  // Exact Chaos.exe 0x0050efc0 -> 0x004f61f0 (3D toroidal Bresenham path check):
  // steps tile-space 3D Bresenham (0x004df6e0 + 0x004df500) calling 0x004f3990
  // (reconstruction::test_movement) on each step.
  const auto d=state_.world.dimensions;
  ensureHelpers();
  const auto &h=*cachedMovement_;
  auto p=reconstruction::creature_movement_parameters(actor(a.ai.slot));
  p.special_state=(a.block723!=0||a.ai.behavior==14u)?1u:0u;
  return game::pe32CheckBresenhamPath3D(
      {from.x,from.y,from.z},{to.x,to.y,to.z},d.x,d.y,
      [&](game::Pe32IntVec3 prev,game::Pe32IntVec3 next){
        int category=-1;
        return reconstruction::test_movement(
            {prev.x,prev.y,prev.z},{next.x,next.y,next.z},p,category,-1,h);
      });
}
bool NativeCreatureGeometry::reach(const model::AutonomousCreature &a,const model::AutonomousCreature &b,model::Cell source){
  auto projection=[&](const auto &v){model::ReachActor r{v.ai.position,v.finePosition.z,int(v.width),int(v.height),{},0};if(v.ai.motion){const auto &route=state_.actions.segments.at(v.ai.slot);if(route.cursor>=route.count)throw std::invalid_argument("native reach endpoint missing");r.endpoint=route.route.at(route.cursor).position;r.endpointTerrainHeight=height(*r.endpoint,v.width);}return r;};
  auto attacker=projection(a);attacker.position=source;auto target=projection(b);
  // 0x50c03d..0x50c05e builds a one-cell probe, independently of the
  // attacker's footprint and movement flags, before calling 0x4f4ba0.
  ensureHelpers();
  const auto &h=*cachedMovement_;
  return model::meleeReach(attacker,target,state_.world.dimensions,[&h](auto from,auto to){
    const reconstruction::CreatureMovementParameters p{1,1,1,3,0,0,0};
    return reconstruction::test_creature_line(coordinates(from),coordinates(to),p,{h.dimensions,[&h](auto x,auto y,const auto &parameters,int &category,int original){return reconstruction::test_movement(x,y,parameters,category,original,h);}});
  }).admitted;
}
void NativeCreatureGeometry::reserve(const model::AutonomousCreature &a,model::Cell p,bool add){
  auto d=state_.world.dimensions;
  auto &slot=state_.native.geometryCache;
  const bool keepSynced=slot && slot.use_count()==1 && slot->valid &&
      slot->cellEpoch==state_.native.cellEpoch &&
      slot->dx==d.x && slot->dy==d.y && slot->dz==d.z &&
      slot->cells.size()==state_.native.cells.size();
  if(!keepSynced){slot.reset();invalidateHelpers();}
  for(unsigned y=0;y<a.width;++y)for(unsigned x=0;x<a.width;++x)for(unsigned z=0;z<a.height&&p.z+int(z)<d.z;++z){
    auto q=p;q.x=(p.x+int(x))%d.x;q.y=(p.y+int(y))%d.y;q.z+=z;
    const auto idx=index(state_,q);
    auto &c=state_.native.cells.at(idx);
    if(add){if((c.flags&3)&&c.occupant!=0xffff&&c.occupant!=a.ai.slot+1)throw std::invalid_argument("native occupancy reservation conflicts");c.flags|=(x==0&&y==0&&z==0)?1u:2u;c.occupant=a.ai.slot+1;}
    else if(y==0){
      // Exact Chaos.exe 0x00509435 / 0x005094d5 (512B-1K #116 G02/G05):
      // y==0 columns require occupant == actorId AND (flags_0a & 0x83) != 0,
      // restoring classification_94 == 16 bit on clear.
      if(c.occupant==a.ai.slot+1&&(c.flags&0x83u)){
        c.flags&=std::uint16_t(~3u);c.occupant=0xffff;
        if(c.kind&&profile_.terrain.at(c.kind).classification_94==16)c.flags|=1;
      }
    }else{
      // Exact Chaos.exe 0x0050951b..0x005095eb (G05): y==1 columns of 2x2
      // footprints clear flags &= ~3 and occupant = 0xffff unconditionally.
      c.flags&=std::uint16_t(~3u);c.occupant=0xffff;
    }
    if(keepSynced)syncCell(*slot,idx);
  }
  const auto baseIdx=index(state_,p);
  auto &base=state_.native.cells.at(baseIdx);
  if(add)base.links&=0xff7f;
  // Exact Chaos.exe 0x005095ec..0x00509623 (512B-1K #116 G06/G07):
  // set open-cell bit 0x80 only when base cell is air, unoccupied, has no
  // corpse bit (0x2000), no attached effect/object head (+2), no active
  // WorldObject at p (+6), and no active Magic Mist / smoke column (0x534520).
  else if(!base.kind&&base.occupant==0xffff&&!(base.flags&0x2000)&&state_.actions.objects.heads.at(baseIdx)==0xffff){
    bool clearOfObjectsAndSmoke=true;
    for(const auto &obj:state_.native.worldObjects){
      if(obj.active&&obj.position==p){clearOfObjectsAndSmoke=false;break;}
    }
    if(clearOfObjectsAndSmoke&&state_.native.wizards){
      for(const auto &ef:state_.native.wizards->effects){
        if(!ef.active||!ef.extended||ef.spell!=77u)continue;
        if(ef.extended->kind!=NativeExtendedEffectKind::persistentZone)continue;
        const int rad=int(std::max(1u,ef.extended->radius));
        const int dx=mnm::game::pe32TorusSignedDelta(p.x,ef.extended->aim.x,d.x);
        const int dy=mnm::game::pe32TorusSignedDelta(p.y,ef.extended->aim.y,d.y);
        if(dx*dx+dy*dy<=rad*rad&&std::abs(p.z-ef.extended->aim.z)<=3){
          clearOfObjectsAndSmoke=false;break;
        }
      }
    }
    if(clearOfObjectsAndSmoke)base.links|=0x80;
  }
  if(keepSynced){
    syncCell(*slot,baseIdx);
    if(base.kind>=profile_.terrain.size())slot->terrainValid=false;
  }
  ++state_.native.cellEpoch;
  if(keepSynced)slot->cellEpoch=state_.native.cellEpoch;
}
void NativeCreatureGeometry::syncEditedCell(std::size_t idx){
  auto &slot=state_.native.geometryCache;
  const auto d=state_.world.dimensions;
  if(slot && slot.use_count()==1 && slot->valid &&
     slot->cellEpoch+1==state_.native.cellEpoch &&
     slot->dx==d.x && slot->dy==d.y && slot->dz==d.z &&
     slot->cells.size()==state_.native.cells.size() &&
     idx<slot->cells.size()){
    syncCell(*slot,idx);
    if(state_.native.cells[idx].kind>=profile_.terrain.size())slot->terrainValid=false;
    slot->cellEpoch=state_.native.cellEpoch;
  } else {
    slot.reset();
  }
}
void NativeCreatureGeometry::snap(model::AutonomousCreature &a,model::Cell p){model::snapCreaturePosition(a,p,unsigned(profile_.types.at(a.ai.type).width),{[this](auto q){return state_.native.cells.at(index(state_,q)).kind;},[this](unsigned kind){return profile_.terrain.at(kind).classification_94;},[this](auto q){return height(q,2);}});}
void NativeCreatureGeometry::relocateDead(model::AutonomousCreature &a,model::Cell p){
  // Exact Chaos.exe 0x00509630 (Creature::RelocateDead):
  // 1. Count active actors at oldPos; if count == 1, clear corpse bit 0x2000 on
  //    oldCell.flags and (when cell is empty & open) set bit 0x0080 on oldCell.links.
  // 2. Snap corpse to newPos (0x005070e0).
  // 3. Set corpse bit 0x2000 on newCell.flags and clear bit 0x0080 on newCell.links.
  const auto d=state_.world.dimensions;
  auto wrapPos=[&](model::Cell q)->model::Cell{
    int x=q.x%d.x; if(x<0)x+=d.x;
    int y=q.y%d.y; if(y<0)y+=d.y;
    return {x,y,q.z};
  };
  const model::Cell oldPos=wrapPos(a.ai.position);
  const model::Cell newPos=wrapPos(p);
  const std::size_t oldIdx=index(state_,oldPos);
  const std::size_t newIdx=index(state_,newPos);
  std::uint32_t actorsAtOld=0u;
  for(const auto &other:state_.world.creatures){
    if(!other.ai.active)continue;
    if(wrapPos(other.ai.position)==oldPos)++actorsAtOld;
  }
  auto &oldCell=state_.native.cells.at(oldIdx);
  const std::uint16_t oldObjSlot=
      oldIdx<state_.actions.objects.heads.size()?state_.actions.objects.heads[oldIdx]:0xffffu;
  const auto oldUpd=game::pe32RelocateDeadOldCellFlags({
      oldCell.kind,oldObjSlot,oldCell.occupant,0xffffu,
      oldCell.links,oldCell.flags,actorsAtOld,true});
  oldCell.links=oldUpd.links;
  oldCell.flags=oldUpd.flags;
  snap(a,newPos);
  auto &newCell=state_.native.cells.at(newIdx);
  const auto newUpd=game::pe32RelocateDeadNewCellFlags(newCell.links,newCell.flags);
  newCell.links=newUpd.links;
  newCell.flags=newUpd.flags;
  ++state_.native.cellEpoch;
  auto &cacheSlot=state_.native.geometryCache;
  if(cacheSlot && cacheSlot.use_count()==1 && cacheSlot->valid &&
     cacheSlot->cellEpoch+1==state_.native.cellEpoch &&
     cacheSlot->dx==d.x && cacheSlot->dy==d.y && cacheSlot->dz==d.z &&
     cacheSlot->cells.size()==state_.native.cells.size()){
    syncCell(*cacheSlot,oldIdx);
    syncCell(*cacheSlot,newIdx);
    cacheSlot->cellEpoch=state_.native.cellEpoch;
  } else {
    cacheSlot.reset();
  }
}
reconstruction::ObjectPrefix NativeCreatureGeometry::routeObject(const model::AutonomousCreature &a) const{
  reconstruction::ObjectPrefix obj{};
  put(&obj,0,int(a.ai.slot+1));
  put(&obj,8,a.ai.position.x);
  put(&obj,12,a.ai.position.y);
  put(&obj,16,a.ai.position.z);
  put(&obj,0xa8,a.ai.type);
  put(&obj,0x104,a.flag104);
  put(&obj,0x5ec,a.ai.behavior);
  put(&obj,0x723,std::uint8_t(a.block723));
  put(&obj,0x608,state_.actions.motion.at(a.ai.slot).direction);
  put(&obj,0x778,state_.maintenance.at(a.ai.slot).status778);
  put(&obj,0x77c,state_.maintenance.at(a.ai.slot).status77c);
  return obj;
}
reconstruction::NeighborHelpers NativeCreatureGeometry::neighbors(const model::AutonomousCreature &a){
  auto &cache=ensureCache();
  const auto d=state_.world.dimensions;
  const reconstruction::MapDimensions dims{d.x,d.y,d.z};
  const int plane=dims.x*dims.y;
  const auto count=static_cast<std::size_t>(plane)*dims.z;
  constexpr std::uint32_t cellBase=0x20000000u;
  if(dims.x<=0||dims.x>1024||dims.y<=0||dims.y>1024||dims.z<=0||dims.z>32)
    throw std::invalid_argument("snapshot dimensions exceed table bounds");
  if(cache.rows.size()!=std::size_t(dims.y)||cache.layers.size()!=std::size_t(dims.z)||
     plane<=0||cache.cells.empty()||profile_.terrain.empty())
    throw std::invalid_argument("snapshot tables incomplete");
  if(std::uint64_t(cellBase)+cache.cells.size()*12>0x100000000ULL)
    throw std::invalid_argument("snapshot tokens out of range");
  if(!cache.terrainValid)
    throw std::invalid_argument("snapshot terrain index out of bounds");
  const auto objectToken=static_cast<std::uint32_t>(a.ai.slot+1);
  const auto &t=profile_.types.at(a.ai.type);
  const auto motionOvIt=state_.native.actorMotionOverrides.find(a.ai.slot);
  const auto *motionOv=motionOvIt!=state_.native.actorMotionOverrides.end()?&motionOvIt->second:nullptr;
  const auto acceptState=actor(a.ai.slot);
  const auto routeCostFactor=motionOv?motionOv->routeCostFactor:t.routeCostFactor;
  const bool routeFlagPenalty=t.routeFlagPenalty!=0;
  reconstruction::CreatureScalarState scalarState{};
  const auto effType3c=motionOv?motionOv->type_3c:t.scalar.type_3c;
  scalarState.type_3c=t.canFly?effType3c:0;
  scalarState.type_10=t.scalar.type_10;
  scalarState.type_d8=motionOv?motionOv->type_d8:t.scalar.type_d8;
  scalarState.object_778=state_.maintenance.at(a.ai.slot).status778;
  scalarState.object_77c=state_.maintenance.at(a.ai.slot).status77c;
  scalarState.default_scalar=profile_.defaultScalar;
  scalarState.slope_global=t.scalar.slope_global;
  // Exact Chaos.exe 0x00505857..0x00505865: non-flyers (!canFly => type_3c == 0)
  // flying via Ornithopter or Levitate use default_scalar (SPELL_84.Data1 = 400).
  // Only fall back to copying ground banks when default_scalar is unset in a synthetic test.
  if (a.flag104 != 0 || a.ai.flying != 0 || state_.maintenance.at(a.ai.slot).status819 > 0) {
    bool hasFlightSamples = false;
    for (unsigned idx = 24u; idx < 48u; ++idx) {
      if (scalarState.type_d8[idx] != 0u) {
        hasFlightSamples = true;
        break;
      }
    }
    if (!hasFlightSamples && scalarState.default_scalar == 0u) {
      scalarState.type_3c = t.scalar.type_3c;
      for (unsigned idx = 0u; idx < 24u; ++idx)
        scalarState.type_d8[24u + idx] = scalarState.type_d8[idx];
    }
  }
  const reconstruction::OccupancyMapView map{
      dims,cache.cells.data(),cache.cells.size(),
      cache.rows.data(),cache.rows.size(),
      cache.layers.data(),cache.layers.size(),
      plane,dims.z};
  ensureHelpers();
  const auto &m=*cachedMovement_;
  reconstruction::CreatureAcceptanceHelpers acc;
  acc.dimensions=dims;
  acc.object_state=[objectToken,acceptState](std::uint32_t token){
    if(token!=objectToken)throw std::invalid_argument("snapshot contains only one creature");
    return acceptState;
  };
  acc=reconstruction::with_movement_test(acc,m);
  reconstruction::CellHelpers ch;
  ch.dimensions=dims;
  acc=reconstruction::with_cell_test(acc,reconstruction::with_occupancy_test(ch,map));
  reconstruction::NeighborHelpers n;
  n.dimensions=dims;
  n.node_at=[dims,plane,count](reconstruction::Coordinates p){
    if(p.x<0||p.x>=dims.x||p.y<0||p.y>=dims.y||p.z<0||p.z>=dims.z)
      throw std::invalid_argument("snapshot coordinates out of bounds");
    const auto idx=static_cast<std::size_t>(p.z)*plane+static_cast<std::size_t>(p.y)*dims.x+static_cast<std::size_t>(p.x);
    if(idx>=count)throw std::invalid_argument("snapshot cell offset out of bounds");
    return static_cast<reconstruction::NodeId>(cellBase+idx*12);
  };
  n.coordinates=[count,plane,width=dims.x](reconstruction::NodeId token){
    if(token<cellBase||(token-cellBase)%12||(token-cellBase)/12>=count)
      throw std::out_of_range("invalid snapshot coordinate token");
    const int offset=static_cast<int>((token-cellBase)/12);
    return reconstruction::Coordinates{offset%width,(offset%plane)/width,offset/plane};
  };
  n.cell=[map](reconstruction::NodeId token){
    if(token<cellBase||(token-cellBase)%12!=0)
      throw std::invalid_argument("invalid snapshot cell token");
    const auto &cell=reconstruction::occupancy_cell(map,(token-cellBase)/12);
    std::uint16_t terrainKind=0,cellLinks=0;
    std::memcpy(&terrainKind,reinterpret_cast<const unsigned char*>(&cell),2);
    std::memcpy(&cellLinks,reinterpret_cast<const unsigned char*>(&cell)+8,2);
    return reconstruction::NeighborCell{terrainKind,cellLinks,cell.flags_0a};
  };
  n.record=[objectToken,routeCostFactor,routeFlagPenalty](const reconstruction::NeighborDescriptor &desc,reconstruction::Coordinates){
    if(desc.mode||desc.object!=objectToken)
      throw std::invalid_argument("snapshot supports creature descriptor only");
    return reconstruction::NeighborRecord{routeCostFactor,routeFlagPenalty,0};
  };
  const std::int32_t regionPendingFlag =
      (a.ai.slot < state_.actions.segments.size() &&
       state_.actions.segments[a.ai.slot].regionPending)
          ? 1
          : 0;
  n.object_d03=[objectToken,regionPendingFlag](std::uint32_t token){
    if(token!=objectToken)throw std::invalid_argument("unknown snapshot creature token");
    return regionPendingFlag;
  };
  n=reconstruction::with_creature_acceptance(n,acc);
  n=reconstruction::with_creature_scalar(n,[objectToken,scalarState](std::uint32_t token){
    if(token!=objectToken)throw std::invalid_argument("unknown scalar creature token");
    return scalarState;
  });
  // Guard against integer truncation to 0 on very slow/sloth-affected creatures
  // climbing uphill slopes (which would divide by zero in route_neighbors).
  if (auto baseScalar = std::move(n.scalar)) {
    n.scalar = [baseScalar = std::move(baseScalar)](
                   const reconstruction::NeighborDescriptor &desc,
                   reconstruction::Coordinates from,
                   reconstruction::Coordinates to,
                   std::int32_t category,
                   std::uint32_t &prior,
                   std::int32_t argument) {
      baseScalar(desc, from, to, category, prior, argument);
      if (prior == 0u)
        prior = 1u;
    };
  }
  return n;
}
std::shared_ptr<reconstruction::RouteWorldSnapshot> NativeCreatureGeometry::snapshot(const model::AutonomousCreature &a,model::Cell target){
  auto &cache=ensureCache();auto s=std::make_shared<reconstruction::RouteWorldSnapshot>();auto d=state_.world.dimensions;const auto &t=profile_.types.at(a.ai.type);const auto motionOvIt=state_.native.actorMotionOverrides.find(a.ai.slot);const auto *motionOv=motionOvIt!=state_.native.actorMotionOverrides.end()?&motionOvIt->second:nullptr;const auto &effD8=motionOv?motionOv->type_d8:t.scalar.type_d8;const auto eff3c=motionOv?motionOv->type_3c:t.scalar.type_3c;const int effRcf=motionOv?motionOv->routeCostFactor:t.routeCostFactor;s->dimensions={d.x,d.y,d.z};s->rows=cache.rows;s->layers=cache.layers;s->plane_stride=d.x*d.y;s->boundary=profile_.boundary;s->object_token=a.ai.slot+1;s->cell_base=0x20000000;s->default_scalar=profile_.defaultScalar;s->slope_global=t.scalar.slope_global;s->target=coordinates(target);s->cells=cache.cells;s->terrain=profile_.terrain;
  put(&s->object,0,int(a.ai.slot+1));put(&s->object,8,a.ai.position.x);put(&s->object,12,a.ai.position.y);put(&s->object,16,a.ai.position.z);put(&s->object,0xa8,a.ai.type);put(&s->object,0x104,a.flag104);put(&s->object,0x5ec,a.ai.behavior);put(&s->object,0x723,std::uint8_t(a.block723));put(&s->object,0x608,state_.actions.motion.at(a.ai.slot).direction);put(&s->object,0x778,state_.maintenance.at(a.ai.slot).status778);put(&s->object,0x77c,state_.maintenance.at(a.ai.slot).status77c);
  put(s->scalar_type.data(),8,t.width);put(s->scalar_type.data(),12,t.height);put(s->scalar_type.data(),0x44,t.movementKind);put(s->scalar_type.data(),0x3c,eff3c);put(s->scalar_type.data(),0x10,t.scalar.type_10);std::memcpy(s->scalar_type.data()+0xd8,effD8.data(),48*4);
  put(s->generator_type.data(),0x589,effRcf);put(s->generator_type.data(),0x5ad,unsigned(t.routeFlagPenalty));return s;
}
} // namespace mnm::command_session
