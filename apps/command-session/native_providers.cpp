#include "native_facing.hpp"
#include "../../game/simulation/pe32_terrain_placement_intel.hpp"
#include "../../game/simulation/pe32_world_tick.hpp"
#include "native_owner_visibility.hpp"
#include "native_owner_planner.hpp"
#include "native_owner_sources.hpp"
#include "native_owner_task_inputs.hpp"
#include "native_regional_danger.hpp"
#include "native_geometry.hpp"
#include "native_route.hpp"
#include "native_regional.hpp"
#include "native_regional_graph.hpp"
#include "../../reconstruction/creature-ai/friendly_displacement.hpp"
#include "../../reconstruction/creature-ai/cached_attack.hpp"
#include "../../reconstruction/creature-ai/actor_route_request.hpp"
#include "../../reconstruction/creature-ai/idle_gesture.hpp"
#include "../../reconstruction/creature-ai/motion_response.hpp"
#include "../../reconstruction/creature-ai/coarse_route.hpp"
#include "../../reconstruction/creature-ai/attack_selection.hpp"
#include "../../reconstruction/pathfinding/route_world.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
namespace mnm::command_session {
namespace {
namespace r=reconstruction;
void need(bool ok,const char *why){if(!ok)throw std::invalid_argument(why);}
std::array<unsigned,2> stamp(const NativeCreatureProfile &p){
  std::uint64_t h=1469598103934665603ull;
  auto word=[&](unsigned v){for(unsigned i=0;i<4;++i)h=(h^((v>>(8*i))&255))*1099511628211ull;};
  word(p.cameraTurn);word(p.defaultScalar);word(p.boundary);word(p.recovery);
  const std::size_t animCount =
      (p.stampedAnimationCount > 0u && p.stampedAnimationCount <= p.animation.size())
          ? p.stampedAnimationCount
          : p.animation.size();
  word(animCount);word(p.terrain.size());word(p.terrainPropertyA0.size());for(bool v:p.terrainPropertyA0)word(v);
  for(std::size_t ai=0u;ai<animCount;++ai){const auto &a=p.animation[ai];word(a.version);word(a.opaqueHeader);for(auto v:a.spriteName)word(v);word(a.starts.size());word(a.records.size());for(auto v:a.starts)word(v);for(const auto &v:a.records){word(v.opcode);word(v.argument);for(auto m:v.metadata)word(m);}}
  for(const auto &t:p.types){if(t.regularOverlayOffset!=64u||t.meleeOverlayOffset!=32u){word(0x4f564c59u);word(t.regularOverlayOffset);word(t.meleeOverlayOffset);}if(t.regionalFlightClearance){word(0x5245474eu);word(t.regionalFlightClearance);}if(t.canFly||t.isUndead||!t.isPhysical||t.rangedRecovery||t.rangedSpell||t.magicResist||t.burnTime||t.burnDamage||t.weight||t.artifactUseMask){word(0x53355350u);word(t.rangedRecovery);word(t.rangedSpell);word(t.magicResist);word(t.burnTime);word(t.burnDamage);word(t.weight);word(t.artifactUseMask);word(t.canFly);word(t.isUndead);word(t.isPhysical);for(auto v:t.lrc)word(unsigned(v));for(auto m:t.muzzleOffsets){word(unsigned(m.x));word(unsigned(m.y));word(unsigned(m.z));}}word(t.bodyAsset);word(t.regularOverlayAsset);word(t.meleeOverlayAsset);word(t.width);word(t.height);word(t.movementKind);word(t.scalar.type_3c);word(t.scalar.type_10);word(t.periodicResistance);word(t.routeCostFactor);word(t.routeFlagPenalty);for(auto v:t.gestureScores)word(v);for(auto v:t.scalar.type_d8)word(v);unsigned bits;std::memcpy(&bits,&t.scalar.slope_global,4);word(bits);}
  for(const auto &v:p.terrain){for(auto b:v.unknown_00)word(std::to_integer<unsigned>(b));word(v.classification_94);for(auto b:v.unknown_98)word(std::to_integer<unsigned>(b));word(v.flags_b0);for(auto b:v.unknown_b1)word(std::to_integer<unsigned>(b));}
  const auto &m=p.maintenance;
  for(auto v:{m.tick,m.upkeepInterval,m.upkeepCost,m.statusDamage,m.statusInterval,m.poisonInterval,m.powerInterval,m.powerMaximum,m.restoreMode,m.drainQuantity,unsigned(m.localOwner),unsigned(m.drainDivisor),unsigned(m.effectDamage),unsigned(m.diagnostic)})word(v);
  word(p.environment.waterline);word(p.environment.damage);
  for(auto v:p.valuation.configured)word(v);
  for(auto v:p.valuation.response)word(v);
  for(auto v:p.valuation.statusBonus)word(v);
  for(auto v:{p.valuation.hthBonus,p.valuation.responseBonus,p.valuation.factor5a9,p.valuation.factor5ad,p.valuation.factor5c5,p.valuation.factor589})word(v);
  word(p.periodic.terrainHasRegions);word(p.periodic.relocationStrength);word(p.periodic.regionCapacity);word(p.periodic.regions.size());for(auto v:p.periodic.regions){word(v.x);word(v.y);word(v.z);}
  if(p.corpseLifetime){word(0x43525053u);word(p.corpseLifetime);}
  return {unsigned(h),unsigned(h>>32)};
}
std::vector<assets::AnimationRecord> records(const NativeCreatureProfile &p,unsigned asset,unsigned sequence){
  const auto &a=p.animation.at(asset);need(sequence+1<a.starts.size(),"native ANI sequence unavailable");
  const auto first=a.starts[sequence],last=a.starts[sequence+1];need(first<last&&last<=a.records.size(),"native ANI sequence extent");
  return {a.records.begin()+first,a.records.begin()+last};
}
class NativeContext {
  Continuation &c_;
  std::shared_ptr<const NativeCreatureProfile> p_;
  NativeConsequences fx_;
  NativeCreatureGeometry geometry_;
  std::function<void()> postMaintain_;
  void bind(model::OwnedCreatureCommands &commands){if(fx_.bindCommands)fx_.bindCommands(commands);}
  NativeAnimationChannel &channel(model::AutonomousCreature &a,bool overlay){auto &v=c_.native.animation.at(a.ai.slot);return overlay?v.overlay:v.body;}
  void start(NativeAnimationChannel &v,unsigned asset,unsigned sequence,unsigned reverse){
    need(reverse<=1,"native ANI reverse mode");r::NoCdAnimationController player(records(*p_,asset,sequence));
    r::AnimationControllerState prior;prior.reverseCursor=v.state.reverseCursor;prior.reverseLength=v.state.reverseLength;player.restore(prior);
    player.start(reverse!=0);v={asset,sequence,true,player.state()};
  }
  int poll(NativeAnimationChannel &v,bool requestBreak=false){
    if(!v.bound)return 0;
    r::NoCdAnimationController player(records(*p_,v.asset,v.sequence));player.restore(v.state);if(requestBreak)player.requestBreak();
    const auto event=player.tick();v.state=player.state();return event;
  }
  int poll(model::AutonomousCreature &a,bool overlay){auto &v=channel(a,overlay);auto &state=c_.actions.callbacks.at(a.ai.slot);const auto event=poll(v,!overlay&&state.animationBreak);if(!overlay){state.animationBreak=v.state.forward.breakFlag!=0;state.sequence=v.sequence;}return event;}
  void play(model::AutonomousCreature &a,unsigned sequence,unsigned reverse){
    unsigned asset=p_->types.at(a.ai.type).bodyAsset;
    if(const auto it=c_.native.actorMotionOverrides.find(a.ai.slot);
       it!=c_.native.actorMotionOverrides.end()&&it->second.bodyAsset<p_->animation.size()){
      asset=it->second.bodyAsset;
    }
    const auto &ani=p_->animation.at(asset);
    if(sequence+1>=ani.starts.size()){
      const unsigned fallback=0x120+(sequence&7u);
      sequence=(fallback+1<ani.starts.size())?fallback:0u;
    } else if((sequence&~7u)==0x100u &&
              ani.starts[sequence+1]-ani.starts[sequence]<=1u){
      const unsigned castAlt=0x018u+(sequence&7u);
      if(castAlt+1<ani.starts.size() &&
         ani.starts[castAlt+1]-ani.starts[castAlt]>1u)
        sequence=castAlt;
    }
    start(channel(a,false),asset,sequence,reverse);
    c_.actions.callbacks.at(a.ai.slot).sequence=sequence;
    c_.actions.callbacks.at(a.ai.slot).animationBreak=false;
  }
  void rewind(model::AutonomousCreature &a){auto &v=channel(a,false);if(!v.bound)return;r::NoCdAnimationController player(records(*p_,v.asset,v.sequence));player.restore(v.state);player.rewind();v.state=player.state();}
  unsigned random(){return model::nextRandom(c_.native.random);}
  model::AiGeometry aiGeometry(){auto g=fx_.autonomy.geometry;
    g.cell=[this](model::Cell p){p=normalized(p);auto d=c_.world.dimensions;const auto &cell=c_.native.cells.at((std::size_t(p.z)*d.y+p.y)*d.x+p.x);return model::AiTerrainCell{cell.occupant==0xffff?std::uint16_t(0xffff):std::uint16_t(cell.occupant-1),cell.flags,p_->terrainPropertyA0.at(cell.kind)};};
    g.legal=[this](const auto &a,model::Cell from,model::Cell to,unsigned ignore){int category=5;from=normalized(from);to=normalized(to);return r::accept_creature_move(a.ai.slot+1,{from.x,from.y,from.z},{to.x,to.y,to.z},ignore!=0,category,geometry_.acceptance());};
    g.reach=[this](const auto &a,const auto &b,model::Cell p){return geometry_.reach(a,b,normalized(p));};return g;
  }
  const std::array<std::uint32_t, 48> &actorTypeD8(const model::AutonomousCreature &a) const {
    if (const auto it = c_.native.actorMotionOverrides.find(a.ai.slot);
        it != c_.native.actorMotionOverrides.end()) {
      return it->second.type_d8;
    }
    return p_->types.at(a.ai.type).scalar.type_d8;
  }
  r::CreatureScalarState scalar(const model::AutonomousCreature &a){auto s=p_->types.at(a.ai.type).scalar;if(const auto it=c_.native.actorMotionOverrides.find(a.ai.slot);it!=c_.native.actorMotionOverrides.end()){s.type_d8=it->second.type_d8;s.type_3c=it->second.type_3c;}if(!p_->types.at(a.ai.type).canFly)s.type_3c=0;s.default_scalar=p_->defaultScalar;s.object_778=int(c_.maintenance.at(a.ai.slot).status778);s.object_77c=int(c_.maintenance.at(a.ai.slot).status77c);if(a.flag104!=0||a.ai.flying!=0||c_.maintenance.at(a.ai.slot).status819>0){bool hasFlight=false;for(unsigned idx=24u;idx<48u;++idx){if(s.type_d8[idx]!=0u){hasFlight=true;break;}}if(!hasFlight&&s.default_scalar==0u){for(unsigned idx=0u;idx<24u;++idx)s.type_d8[24u+idx]=s.type_d8[idx];}}return s;}
  model::Cell normalized(model::Cell point){auto d=c_.world.dimensions;point.x=r::normalize_coordinate(point.x,d.x);point.y=r::normalize_coordinate(point.y,d.y);need(point.z>=0&&point.z<d.z,"native route layer unavailable");return point;}
  void facing(model::AutonomousCreature &a,model::Cell target){
    auto d=c_.world.dimensions;target=normalized(target);
    const int x=r::wrapped_difference(target.x,a.ai.position.x,d.x),y=r::wrapped_difference(target.y,a.ai.position.y,d.y);
    if(!x && !y)return;
    auto &e=c_.execution.at(a.ai.slot);
    const auto facing=nativeFacingFromDelta(x,y,p_->cameraTurn,e.block722!=0);
    if(!facing)return;
    c_.actions.motion.at(a.ai.slot).direction=facing->direction;e.animationFacing=facing->animation;
  }
  bool isLevitateBlocked(const model::AutonomousCreature &a, bool allowFliers) const {
    if (a.ai.slot >= c_.maintenance.size() || c_.maintenance[a.ai.slot].status819 == 0u)
      return false;
    if (allowFliers && (a.formCapability != 0u || a.animationKind == 3u))
      return false;
    return true;
  }
  void syncAttachmentFacing(model::AutonomousCreature &a, const model::CreatureExecution &e) {
    // Exact Chaos.exe 0x00508776..0x00508804 (Creature::OrientToFineCoord):
    // animationKind == 3 syncs overlay (+0x7d5) via 0x464ca0/0x464cb0;
    // animationKind == 2 syncs Scythian Bow attachment (+0x7d1) via 0x494a50;
    // block855 != 0 syncs secondary ANI (+0x825) via 0x464e20(animationFacing + 8).
    // Logical direction and animationFacing are updated in-place; renderer derives
    // secondary/bow/mount sprites from direction & animationFacing.
    if (a.animationKind == 3u) {
      auto &ov = channel(a, true);
      if (ov.bound && ov.asset < p_->animation.size()) {
        const unsigned baseSeq = ov.sequence & ~7u;
        const unsigned nextSeq = baseSeq + (e.animationFacing & 7u);
        if (nextSeq + 1u < p_->animation[ov.asset].starts.size())
          start(ov, ov.asset, nextSeq, 0u);
      }
    }
    if (e.block855 != 0u) {
      auto &resp = c_.native.animation.at(a.ai.slot)
                       .auxiliary.at(unsigned(model::MaintenanceAnimation::response));
      if (resp.bound && resp.asset < p_->animation.size()) {
        const unsigned nextSeq = (e.animationFacing & 7u) + 8u;
        const auto &ani = p_->animation[resp.asset];
        if (nextSeq != resp.sequence && nextSeq + 1u < ani.starts.size() &&
            ani.starts[nextSeq] < ani.starts[nextSeq + 1u]) {
          resp.sequence = nextSeq;
        }
      }
    }
  }
  void fineFacing(model::AutonomousCreature &a,model::Cell point){
    if(!c_.native.ownerVisibility){facing(a,{int(unsigned(point.x)>>5),int(unsigned(point.y)>>5),a.ai.position.z});return;}
    const auto direction=model::fineCoordinateFacing(a.finePosition,a.aimXY,point,c_.world.dimensions);
    if(!direction)return;
    c_.actions.motion.at(a.ai.slot).direction=*direction;
    auto &e=c_.execution.at(a.ai.slot);e.animationFacing=(*direction-2*p_->cameraTurn-(e.block722?4:0))&7;
    syncAttachmentFacing(a,e);
  }
  void facingOpponent(model::AutonomousCreature &a,const model::AutonomousCreature &b){
    auto direction=model::opponentFacing(a,b,c_.world.dimensions);if(!direction)return;
    auto &e=c_.execution.at(a.ai.slot);
    c_.actions.motion.at(a.ai.slot).direction=*direction;e.animationFacing=(*direction-2*p_->cameraTurn-(e.block722?4:0))&7;
    syncAttachmentFacing(a,e);
  }
  unsigned computeFallDamage(const model::AutonomousCreature &actor, unsigned startZ, int landZ) {
    // Exact Chaos.exe 0x00513c20..0x00513cbc (Creature::ComputeFallDamage):
    // Landing at or below waterline deals 0 fall damage.
    if (landZ <= p_->environment.waterline)
      return 0u;
    if (int(startZ) <= landZ)
      return 0u;
    const int drop = std::min(10, int(startZ) - landZ);
    const unsigned weight = p_->types.at(actor.ai.type).weight;
    unsigned dmg = weight * unsigned(drop);
    const auto d = c_.world.dimensions;
    auto cellKindAt = [&](int z) -> unsigned {
      if (z < 0 || z >= d.z)
        return 0u;
      auto q = normalized({actor.ai.position.x, actor.ai.position.y, z});
      return c_.native.cells.at((std::size_t(q.z) * std::size_t(d.y) + std::size_t(q.y)) * std::size_t(d.x) + std::size_t(q.x)).kind;
    };
    unsigned kind = cellKindAt(landZ);
    if (kind == 0u && landZ > 0)
      kind = cellKindAt(landZ - 1);
    if (kind < p_->terrain.size()) {
      std::uint32_t groundProp = 0u;
      static_assert(0xf0 - 0xb1 + sizeof(groundProp) <= sizeof(p_->terrain[0].unknown_b1));
      std::memcpy(&groundProp, p_->terrain[kind].unknown_b1.data() + (0xf0 - 0xb1), sizeof(groundProp));
      if (groundProp != 1u)
        dmg *= 2u;
    }
    return dmg;
  }
  bool checkFallShatter(model::AutonomousCreature &actor) {
    // Exact Chaos.exe 0x00513af0 (Creature::CheckFallShatter) + 0x00513e40:
    // Called from tickDescendingAction (0x00522187) when a.mode != 0 on landing.
    const int landZ = actor.ai.position.z;
    const int startZ = actor.ai.slot < c_.movement.size()
                           ? int(c_.movement[actor.ai.slot].landingKind)
                           : landZ;
    bool softGround = false;
    if (landZ > p_->environment.waterline) {
      const auto d = c_.world.dimensions;
      auto cellKindAt = [&](int z) -> unsigned {
        if (z < 0 || z >= d.z)
          return 0u;
        auto q = normalized({actor.ai.position.x, actor.ai.position.y, z});
        return c_.native.cells.at((std::size_t(q.z) * std::size_t(d.y) + std::size_t(q.y)) * std::size_t(d.x) + std::size_t(q.x)).kind;
      };
      unsigned kind = cellKindAt(landZ);
      if (kind == 0u && landZ > 0)
        kind = cellKindAt(landZ - 1);
      if (kind < p_->terrain.size()) {
        std::uint32_t groundProp = 0u;
        static_assert(0xf0 - 0xb1 + sizeof(groundProp) <= sizeof(p_->terrain[0].unknown_b1));
        std::memcpy(&groundProp, p_->terrain[kind].unknown_b1.data() + (0xf0 - 0xb1), sizeof(groundProp));
        softGround = (groundProp == 1u);
      }
    }
    std::int32_t petrifyThreshold = game::kPe32PetrifyShatterThreshold;
    std::int32_t freezeThreshold = game::kPe32FreezeShatterThreshold;
    if (c_.native.wizards && c_.native.wizards->spellMeta.size() > 101u) {
      if (c_.native.wizards->spellMeta[46u].data1 > 0)
        petrifyThreshold = c_.native.wizards->spellMeta[46u].data1;
      if (c_.native.wizards->spellMeta[101u].data1 > 0)
        freezeThreshold = c_.native.wizards->spellMeta[101u].data1;
    }
    const auto outcome = game::pe32EvaluateFallShatter(
        {int(actor.ai.type), int(actor.mode), startZ, landZ,
         p_->environment.waterline, softGround},
        [this] { return random(); },
        petrifyThreshold, freezeThreshold);
    if (!outcome.triggered)
      return false;
    if (outcome.shattered) {
      // Exact 0x00513e40 shatter destruction: clears HP/corpse/action/behavior/mode,
      // removes actor from world & releases occupancy without leaving a corpse.
      actor.ai.health = 0u;
      actor.ai.corpseA = 0u;
      actor.ai.corpseB = 0u;
      actor.ai.action = 0u;
      actor.ai.behavior = 0u;
      actor.mode = 0u;
      if (actor.ai.slot < c_.execution.size()) {
        auto &ex = c_.execution[actor.ai.slot];
        ex.actionCallback = 0u;
        ex.absorptionTimer = 0u;
      }
      if (actor.ai.slot < c_.maintenance.size()) {
        auto &mt = c_.maintenance[actor.ai.slot];
        mt.animation889 = 0u;
        mt.animation8bd = 0u;
      }
      if (fx_.callbacks.effect)
        fx_.callbacks.effect(actor, 0x400u, actor.ai.position);
      if (fx_.movement.remove) {
        fx_.movement.remove(actor);
      } else {
        releaseOwned(actor, actor.ai.position);
        if (actor.ai.motion && actor.ai.slot < c_.actions.segments.size()) {
          const auto &seg = c_.actions.segments[actor.ai.slot];
          if (seg.cursor < seg.count && seg.cursor < seg.route.size())
            releaseOwned(actor, seg.route[seg.cursor].position);
        }
        actor.ai.active = false;
        actor.ai.motion = false;
      }
    }
    return true;
  }
  void releaseOwned(const model::AutonomousCreature &actor, model::Cell point) {
    const auto q = normalized(point);
    const auto d = c_.world.dimensions;
    if (d.x <= 0 || d.y <= 0 || d.z <= 0 || q.z < 0 || q.z >= d.z)
      return;
    auto ownsCell = [&](model::Cell n) -> bool {
      if (n.z < 0 || n.z >= d.z)
        return false;
      const std::size_t idx =
          (std::size_t(n.z) * std::size_t(d.y) + std::size_t(n.y)) * std::size_t(d.x) +
          std::size_t(n.x);
      return idx < c_.native.cells.size() &&
             c_.native.cells[idx].occupant == std::uint16_t(actor.ai.slot + 1u);
    };
    if (actor.ai.motion && actor.ai.slot < c_.actions.segments.size()) {
      const auto &seg = c_.actions.segments[actor.ai.slot];
      if (seg.cursor < seg.count && seg.cursor < seg.route.size()) {
        const auto nSeg = normalized(seg.route[seg.cursor].position);
        const auto nPos = normalized(actor.ai.position);
        if (q == nPos && !(nSeg == nPos) && ownsCell(nSeg))
          return;
      }
    }
    if (ownsCell(q))
      geometry_.reserve(actor, q, false);
  }
  void complete(model::AutonomousCreature &a,model::OwnedCreatureCommands &commands){
    auto slot=a.ai.slot;
    auto &seg=c_.actions.segments.at(slot);
    if(seg.count>seg.route.size()||seg.cursor>=seg.count){
      a.ai.motion=false;
      geometry_.snap(a,a.ai.position);
      commands.action(a,a.ai.behavior==1u?1u:15u);
      return;
    }
    auto s=fx_.completion;
    s.stopOverlay=[this](auto &actor){channel(actor,true)={};};s.releaseOverlay=fx_.callbacks.releaseEffect;
    s.fallDamage=fx_.flight.fallDamage?fx_.flight.fallDamage:[this](auto &actor,unsigned startZ,int landZ){
      return computeFallDamage(actor,startZ,landZ);
    };
    s.defended=fx_.flight.defended?fx_.flight.defended:[this](auto &actor,unsigned dmg,int owner,bool){
      if(dmg&&fx_.damage)fx_.damage(actor,int(dmg),owner,actor.ai.slot);
    };
    s.snap=[this](auto &actor,model::Cell p,unsigned){geometry_.snap(actor,p);};
    s.reset=[&commands](auto &actor){commands.reset(actor);};
    if(c_.native.ownerPlanner&&c_.native.ownerPlanner->grouped&&
       c_.native.ownerPlanner->grouped->replanning&&
       c_.native.ownerPlanner->grouped->replanning->eventInputs){
      auto score=s.score;
      s.score=[this,score,slot](unsigned type,float ratio){
        need(bool(score),"native task completion account missing");
        auto amount=score(type,ratio);
        creditNativeOwnerMovement(c_,slot,amount);
        return amount;
      };
    }

    // Exact Chaos.exe 0x005127ac: calls 0x004f4900 (Map::IsCellTerrainLegal, without
    // creature occupancy check 0x004f47d0) to decide whether to advance regionCursor
    // vs clear regionPending on segment completion.
    s.legal=[this](const auto &actor,model::Cell p){return nativeRegionalLegal(geometry_,actor,normalized(p),p_->boundary);};
    s.regionCandidate=[this](auto &actor,auto &candidate,unsigned parameter,auto desired){nativeRegionalCandidate(c_,*p_,geometry_,actor,candidate,parameter,desired);};
    model::completeMotionSegment(a,c_.execution.at(slot),c_.actions.motion.at(slot),c_.movement.at(slot),c_.actions.segments.at(slot),nativeRegionalEnvironment(c_),s);
  }
  void begin(model::AutonomousCreature &a,model::OwnedCreatureCommands &commands){
    const auto slot=a.ai.slot;auto &initial=c_.native.initialization.at(slot);auto &motion=c_.actions.motion.at(slot);
    bool selectedSamples=false;
    initial.slow778=int(c_.maintenance.at(slot).status778);initial.fast77c=int(c_.maintenance.at(slot).status77c);
    auto s=fx_.segment;s.precheck=[this](auto &a){return model::cachedMotionOpponent(a,c_.world,aiGeometry());};
    s.immediate=[this,&commands](auto &actor){return model::attackCachedOpponent(actor,c_.maintenance.at(actor.ai.slot),c_.world,{[this](const auto &a,const auto &b,auto p){return geometry_.reach(a,b,p);},[this](const auto &a,auto p){return model::footprintObstacle(a,p,c_.world.dimensions,[this](auto q){const auto d=c_.world.dimensions;const auto &v=c_.native.cells.at((q.z*d.y+q.y)*d.x+q.x);return model::ObstacleCell{v.flags,v.occupant==0xffff?0u:unsigned(v.occupant)};});},[&commands](auto &a,unsigned kind){commands.action(a,kind);},[this](auto &a,const auto &b){facingOpponent(a,b);}});};
    s.fallback=[this,&commands](auto &a){const auto &route=c_.actions.segments.at(a.ai.slot);return model::displacementWait(a,c_.execution.at(a.ai.slot),route.route.at(route.cursor).position,c_.world,c_.execution,[this](auto p){auto d=c_.world.dimensions;auto v=c_.native.cells.at((p.z*d.y+p.y)*d.x+p.x);return model::ObstacleCell{v.flags,v.occupant==0xffff?0u:unsigned(v.occupant)};},friendly(commands));};
    s.base=[this](const auto &actor,unsigned mode,model::Cell delta){return r::base_movement_scalar(int(mode),{delta.x,delta.y,delta.z},scalar(actor));};
    s.scalar=[this](const auto &actor,unsigned argument,unsigned mode,model::Cell delta,int,unsigned &rate,int &length){auto value=r::creature_movement_scalar(int(argument),int(mode),{delta.x,delta.y,delta.z},rate,scalar(actor));rate=value.scalar;length=12;};
    s.accept=[this](auto &actor,model::Cell from,model::Cell to,unsigned &mode){return geometry_.move(actor,normalized(from),normalized(to),mode);};
    s.release=[this](auto &actor,model::Cell p){releaseOwned(actor,p);};s.reserve=[this](auto &actor,model::Cell p){geometry_.reserve(actor,normalized(p),true);};
    s.turn=[](unsigned old,unsigned now){auto d=int(now)-int(old);if(d>4)d-=8;if(d<-4)d+=8;return d;};
    s.scalarArgument=[](model::Cell,model::Cell){return 4u;};
    s.distance=[](model::Cell p){return unsigned(r::distance_metric(p.x*2,p.y*2,p.z));};
    s.tileKind=[this](model::Cell p){const auto d=c_.world.dimensions;return c_.native.cells.at((std::size_t(p.z)*d.y+p.y)*d.x+p.x).kind;};
    s.tileHeight=[this](unsigned kind){return p_->terrain.at(kind).classification_94;};
    s.animation=[this,&selectedSamples](auto &actor,unsigned sequence,unsigned reverse){selectedSamples=true;play(actor,sequence,reverse);};
    s.sample=[this,&initial](const auto &actor,unsigned bank,unsigned index){if(bank==0x71e)return initial.inlineSample;need(bank>=0xd8&&bank<0xd8+48*4,"native motion profile bank unavailable");return int(actorTypeD8(actor).at((bank-0xd8)/4+index));};
    s.attack=[&commands](auto &actor,const auto &target){commands.target(actor,std::int32_t(target.ai.slot));};
    s.action=[&commands](auto &actor,unsigned kind){commands.action(actor,kind);};
    const bool actorLevitating = slot < c_.maintenance.size() && c_.maintenance.at(slot).status819 > 0u;
    model::initializeMotionSegment(a,c_.execution.at(slot),motion,initial,c_.actions.segments.at(slot),c_.world,{p_->cameraTurn,p_->defaultScalar,actorLevitating},s);
    if(!selectedSamples)return;
    if(initial.sampleBank==0x71e)motion.samples.fill(initial.inlineSample);
    else {need(initial.sampleBank>=0xd8&&initial.sampleBank<0xd8+48*4,"native sample bank unavailable");const auto base=(initial.sampleBank-0xd8)/4;const auto &values=actorTypeD8(a);for(unsigned i=0;i<48;++i)motion.samples[i]=int(values[i]);
      unsigned span=0;for(unsigned i=0;i<12;++i)span+=values[i];
      const auto &markers=p_->types.at(a.ai.type).markerOffsets;
      const bool hasMarkers=std::any_of(markers.begin(),markers.end(),[](int v){return v!=0;});
      if(c_.execution.at(slot).block722 && base==0 && hasMarkers){
        // Exact Chaos.exe CreatureType + 0x78..0xd7 (MarkerHoriz/Vert/Diag)
        // immediately precedes walk bank 0xd8. Keep the trailing 12 markers
        // (MarkerVert[4..7] + MarkerDiag[0..7]) before values[0..35] so both
        // reverse cardinal walks (decrementing into MarkerDiag[7..]) AND
        // forward continuation if block722 clears mid-walk (reading values[24]
        // past diagonal bank 0x108) stay in exact Chaos.exe memory layout.
        for(unsigned i=0;i<12;++i)motion.samples[i]=markers[12+i];
        for(unsigned i=0;i<36;++i)motion.samples[12+i]=int(values[i]);
        motion.sampleCursor+=12;motion.initialCursor+=12;
      }else if(c_.execution.at(slot).block722 && base==0 && span<192u){
        // Synthetic unit-test fallback when Marker* arrays are not populated.
        for(unsigned i=0;i<48;++i)motion.samples[i]=int(values[i%12]);
        motion.sampleCursor+=24;motion.initialCursor+=24;
      }else if(!c_.execution.at(slot).block722 && base==36){
        // Forward diagonal flight (bank 0x168 -> base 36) advances one step past
        // the 12-entry bank before the flight ANI emits event 2 across consecutive
        // segments. In Chaos.exe (0x0050344a..0x00503450), CreatureType + 0x198
        // immediately follows bank 0x168 and holds aimXY (16 for 1x1, 32 for 2x2),
        // so index 12 reads aimXY before event 2 rewinds sampleCursor to 0.
        for(unsigned i=0;i<48;++i)motion.samples[i]=int(values[36+(i%12)]);
        motion.samples[12]=int(a.aimXY);
      }else{motion.sampleCursor+=base;motion.initialCursor+=base;}}
  }
  model::ActorRouteSnapshot actorSnapshot(const model::AutonomousCreature &a){
    const auto &m=c_.actions.motion.at(a.ai.slot);const auto &r=c_.actions.segments.at(a.ai.slot);const auto &e=c_.execution.at(a.ai.slot);
    return {a.destination,r.cursor,r.count,r.route,{unsigned(m.progress),unsigned(m.step),unsigned(m.travelX),unsigned(m.travelY),unsigned(m.deltaX),unsigned(m.deltaY),unsigned(m.heightDelta),unsigned(m.heightStep),unsigned(m.heightOrigin),e.moveVariant,unsigned(m.duration),unsigned(m.accumulator),e.routeChanged,e.markerB73}};
  }
  static std::array<unsigned,131> routeWords(const model::ActorRouteSnapshot &s){
    std::array<unsigned,131> v{};v[0]=unsigned(s.destination.x);v[1]=unsigned(s.destination.y);v[2]=unsigned(s.destination.z);v[3]=s.cursor;v[4]=s.count;
    for(unsigned i=0;i<16;++i){auto &q=s.points[i];auto at=5+7*i;v[at]=unsigned(q.position.x);v[at+1]=unsigned(q.position.y);v[at+2]=unsigned(q.position.z);for(unsigned j=0;j<4;++j)v[at+3+j]=unsigned(q.remainder[j]);}
    std::copy(s.motionWords.begin(),s.motionWords.end(),v.begin()+117);return v;
  }
  static model::ActorRouteSnapshot routeSnapshot(const r::RouteSnapshot &raw){
    std::array<unsigned,131> v{};std::memcpy(v.data(),&raw,sizeof(raw));model::ActorRouteSnapshot s;
    auto bits=[](unsigned n){return n<=0x7fffffffu?int(n):-1-int(~n);};
    s.destination={bits(v[0]),bits(v[1]),bits(v[2])};s.cursor=v[3];s.count=v[4];need(s.count<=16,"native shared route extent");
    for(unsigned i=0;i<16;++i){auto at=5+7*i;s.points[i].position={bits(v[at]),bits(v[at+1]),bits(v[at+2])};for(unsigned j=0;j<4;++j)s.points[i].remainder[j]=bits(v[at+3+j]);}
    std::copy(v.begin()+117,v.end(),s.motionWords.begin());return s;
  }
  unsigned request(model::AutonomousCreature &a,model::Cell target,unsigned mode,unsigned regions){
    auto &shared=c_.native.route;shared.budget=c_.scheduler.budget;
    if(c_.native.routeMetadata.empty())c_.native.routeMetadata.resize(c_.world.creatures.size());
    model::ActorRouteRequestServices services;
    services.regionAt=[this,&a](auto point,const auto &query,int dx,int dy){auto lower=nativeRegionalServices(c_,*p_,geometry_,a);return model::lookupNavigationRegion(c_.native.regions,point,nativeRegionalQuery(geometry_,a,query),c_.world.dimensions,p_->boundary,dx,dy,lower);};
    services.regionRoute=[this,&a](int from,int to,const auto &query,auto &path,unsigned limit,bool reset){int budget=int(limit);return model::searchNavigationRegions(c_.native.regions,from,to,nativeRegionalQuery(geometry_,a,query),c_.world.dimensions,path,budget,reset,c_.native.regionalSearch,nativeRegionalServices(c_,*p_,geometry_,a));};
    services.regionDistance=[this](int from,int to){return model::regionEdgeDistance(c_.native.regions,from,to);};
    services.regionCandidate=[this](auto &actor,auto &candidate,unsigned parameter,auto desired){nativeRegionalCandidate(c_,*p_,geometry_,actor,candidate,parameter,desired);};
    services.legal=[this](const auto &actor,auto point){return nativeRegionalLegal(geometry_,actor,point,p_->boundary);};
    services.adjustLegal=[this](const auto &actor,auto &point){nativeRegionalAdjust(c_,geometry_,actor,point,p_->boundary);};
    services.coarse=[this](auto &actor,auto to,auto &out){out=actorSnapshot(actor);return model::coarseCreatureRoute(actor,c_.actions.motion.at(actor.ai.slot).direction,c_.world.dimensions,to,out,[this,&actor](auto from,auto end,unsigned &category){return geometry_.terrainMove(actor,from,end,category);},[this,&actor](auto q){return fx_.autonomy.geometry.hazardous(actor,q);});};
    services.search=[this](auto &actor,unsigned mode,auto target,auto &request,int &budget){
      auto &saved=c_.native.search.at(0);r::ScopedSearchState scoped;auto &search=scoped.state;r::RouteContextPrefix context{};
      if(!request.scratchDirty){need(saved.initialized,"native shared search absent");search.open.reserve(saved.open.size());for(const auto &v:saved.open)search.open.emplace(v.priority,v.node);search.records.reserve(saved.records.size());for(const auto &v:saved.records)search.records.emplace(v.node,v.record);search.best_node=saved.bestNode;search.best_heuristic=saved.bestHeuristic;search.initialized=true;std::memcpy(&context,saved.context.data(),sizeof(context));}
      else {saved.open.clear();saved.records.clear();saved.bestNode=0;saved.bestHeuristic=0;saved.initialized=false;saved.destination={};saved.context.fill(0);context.unknown_route_flag=1;}
      auto object=geometry_.routeObject(actor);auto words=routeWords(actorSnapshot(actor));std::memcpy(&object.route,words.data(),sizeof(object.route));
      auto neighbors=geometry_.neighbors(actor);
      const r::Coordinates targetCoord{target.x,target.y,target.z};
      struct ExpandCtx {
        const r::NeighborHelpers &neighbors;
        r::Coordinates target;
        std::uint32_t token;
      } expandCtx{neighbors,targetCoord,static_cast<std::uint32_t>(actor.ai.slot+1)};
      r::SearchWorld world{neighbors.dimensions,neighbors.node_at,neighbors.coordinates,{},
        [&expandCtx](auto current,const auto &prior,const auto &obj,unsigned unknown,std::vector<r::Candidate> &out){
          r::generate_neighbors_into(current,prior,r::creature_descriptor(obj,expandCtx.token,unknown,expandCtx.target),expandCtx.neighbors,out);
        }};
      r::route_search(context,object,mode,targetCoord,budget,search,world);
      saved.open.clear();saved.records.clear();saved.open.reserve(search.open.size());saved.records.reserve(search.records.size());for(const auto &v:search.open)saved.open.push_back({v.first,v.second});for(const auto &v:search.records)saved.records.push_back({v.first,v.second});saved.bestNode=search.best_node;saved.bestHeuristic=search.best_heuristic;saved.initialized=search.initialized;saved.destination=target;std::memcpy(saved.context.data(),&context,sizeof(context));
      request.scratchDirty=context.unknown_route_flag!=0;request.scratch=routeSnapshot(context.route);
    };
    auto result=model::requestCreatureRoute(a,c_.execution.at(a.ai.slot),c_.actions.motion.at(a.ai.slot),c_.actions.segments.at(a.ai.slot),c_.native.routeMetadata.at(a.ai.slot),shared,nativeRegionalEnvironment(c_),c_.world.dimensions,target,mode,regions!=0,services);
    c_.scheduler.budget=shared.budget;c_.scheduler.continuation=shared.active!=0;return result;
  }
  unsigned obstacle(const model::AutonomousCreature &a,model::Cell point){return model::footprintObstacle(a,point,c_.world.dimensions,[this](auto q){const auto d=c_.world.dimensions;const auto &v=c_.native.cells.at((q.z*d.y+q.y)*d.x+q.x);return model::ObstacleCell{v.flags,v.occupant==0xffff?0u:unsigned(v.occupant)};});}
  model::FriendlyDisplacementServices friendly(model::OwnedCreatureCommands &commands){
    model::FriendlyDisplacementServices s;
    s.move=[this](const auto &a,auto from,auto to,bool ignore){int category=5;return r::accept_creature_move(a.ai.slot+1,{from.x,from.y,from.z},{to.x,to.y,to.z},ignore,category,geometry_.acceptance());};
    s.flags=[this](auto p){auto d=c_.world.dimensions;return unsigned(c_.native.cells.at((p.z*d.y+p.y)*d.x+p.x).flags);};
    s.obstacle=[this](const auto &a,auto p){return obstacle(a,p);};
    s.hazard=[this](const auto &a,auto p){auto d=c_.world.dimensions;for(unsigned y=0;y<a.width;++y)for(unsigned x=0;x<a.width;++x)for(int z=p.z;z>=p.z-1;--z)if(z>=0&&z<d.z){auto q=normalized({p.x+int(x),p.y+int(y),z});if(c_.native.cells.at((q.z*d.y+q.y)*d.x+q.x).flags&0x10)return true;}return false;};
    s.action=[&commands](auto &a,unsigned n){commands.action(a,n);};
    s.order=[this,&commands](auto &a,auto p){
      auto &e=c_.execution.at(a.ai.slot);
      if(a.ai.type==27){commands.reset(a);return;}
      if(a.ai.type==22||a.ai.pending==8||a.ai.behavior==15||a.ai.behavior==6||a.ai.behavior==8||a.ai.behavior==16||a.mode||((a.form||isLevitateBlocked(a,false))&&!p_->types.at(a.ai.type).scalar.type_3c&&a.animationKind!=3))return;
      a.ai.marker=a.ai.readiness=0;
      if(a.ai.engaged&&(a.ai.action==10||a.ai.action==20)){auto &peer=c_.world.creatures.at(unsigned(a.ai.action==10?a.ai.target:a.alternateTarget));a.ai.engaged=0;peer.ai.incoming=peer.ai.incoming?peer.ai.incoming-1:0;}
      if(a.ai.motion)return;
      a.destination=p;commands.action(a,15);a.routePhase=1;e.displacementActive=0;commands.transition(a,13);
      if(e.routeEffect){release(*e.routeEffect);e.routeEffect.reset();}for(auto &o:e.orders)if(o.kind==2&&o.effect){release(*o.effect);o.effect.reset();}
      if(e.marker68)fx_.callbacks.updateOrders(a);
    };
    return s;
  }
  bool displace(model::AutonomousCreature &a,model::OwnedCreatureCommands &commands){
    auto lower=friendly(commands);auto &shared=c_.native.route;

    model::ActorDisplacementServices s;
    s.meleeReached=[this](const auto &a,const auto *b,auto p){return b&&geometry_.reach(a,*b,p);};
    s.rangedReached=[this](const auto &a,const auto *b){return b&&geometry_.reach(a,*b,a.ai.position);};
    s.blocker=[this,&lower](auto &a){const auto &r=c_.actions.segments.at(a.ai.slot);if(r.cursor>=r.count||r.cursor>=r.route.size())return 0u;return model::displacementBlocker(a,r.route.at(r.cursor).position,lower);};
    s.canDisplace=[this](auto &a,unsigned slot){return model::canDisplaceCreature(a,c_.world.creatures.at(slot),c_.execution.at(slot),c_.world);};
    s.issue=[this,&lower](auto &a,unsigned slot){return model::issueFriendlyDisplacement(a,c_.world.creatures.at(slot),c_.world,c_.execution,c_.actions.segments,c_.actions.motion,c_.native.displacementOwners,lower);};
    s.obstacle=lower.obstacle;
    s.update=[this](auto &a,auto &shared){
      const auto slot=a.ai.slot;auto &route=c_.actions.segments.at(slot);
      const auto next=route.route.at(route.cursor).position;
      if(next==a.destination&&(a.ai.position.x==a.destination.x||a.ai.position.y==a.destination.y||obstacle(a,a.destination))){shared.active=0;return 0u;}
      // 51b300 probes with a temporary route, restores all131 actor words,
      // region bookkeeping and marker; shared search/budget mutations persist.
      const auto actor=a;const auto execution=c_.execution.at(slot);const auto motion=c_.actions.motion.at(slot);const auto saved=route;
      const auto contains=[](const auto &route,auto point){for(unsigned i=0;i<route.count;++i)if(route.route.at(i).position==point)return true;return false;};
      bool priorGoal=contains(saved,a.destination);auto target=a.destination;
      if(route.regionPending){
        priorGoal=true;const auto candidate=[&](unsigned cursor){need(cursor<=50,"native displacement region cursor");
          //51b300 reads one DWORD beyond the50-entry path: actor+dcf is
          //the saved regional cursor itself. Model that alias explicitly.
          int id=cursor==50?int(route.regionCursor):route.regionPath.at(cursor);need(id>=0,"native displacement region reference");const auto &v=c_.native.regions.at(unsigned(id));auto point=v.position;nativeRegionalCandidate(c_,*p_,geometry_,a,point,v.parameter,a.destination);return point;};
        target=candidate(route.regionCursor);
        if(next==target||route.count<=route.cursor+2){
          if(route.regionCursor+1<50&&route.regionPath.at(route.regionCursor+1)==-1){target=a.destination;++route.regionCursor;}
          else {target=candidate(route.regionCursor+1);route.regionPending=false;}
        }
      }
      a.routeMode=0;const auto result=request(a,target,0,0);
      const bool reached=result==1&&contains(route,target);
      const bool pending=route.regionPending;const unsigned cursor=route.regionCursor;
      const auto mode=a.routeMode;a.destination=actor.destination;a.ai.marker=actor.ai.marker;a.routeMode=mode;
      c_.execution.at(slot)=execution;c_.actions.motion.at(slot)=motion;route=saved;
      if(saved.regionPending&&(reached||!priorGoal)){route.regionPending=pending;route.regionCursor=cursor;}
      return reached||!priorGoal?1u:0u;
    };
    s.random=[this]{return random();};
    // Exact Chaos.exe 0x0051a763 (0x485b10 debug trace code 0x333b): never throw when diagnostic is active.
    s.diagnostic=[this](unsigned code){if(fx_.callbacks.diagnostic)fx_.callbacks.diagnostic(code);};
    s.action=lower.action;s.reset=[&commands](auto &a){commands.reset(a);};
    return model::displaceCreatureRoute(a,c_.world,c_.native.displacementOwners,c_.execution,shared,s);
  }
  model::AutonomousServices autonomy(model::OwnedCreatureCommands &commands){
    auto s=fx_.autonomy;s.geometry=aiGeometry();s.random=[this]{return random();};
    if(!c_.native.worldObjects.empty()){
      for(const auto &o:c_.native.worldObjects){
        if(!o.active)continue;
        if(o.objectType==61u)
          s.objects.push_back({o.position,61u});
        else if(o.category==NativeWorldObjectKind::food)
          s.objects.push_back({o.position,o.objectType<=6?o.objectType:0u});
        else if(o.category==NativeWorldObjectKind::manaArtifact)
          s.objects.push_back({o.position,19u});
      }
    }
    if(c_.native.wizards){
      for(const auto &ef:c_.native.wizards->effects){
        if(!ef.active||!ef.extended||ef.extended->kind!=NativeExtendedEffectKind::totem)
          continue;
        s.threats.push_back({ef.extended->aim,ef.spell,std::int32_t(ef.extended->owner)});
      }
    }
    if(!c_.native.regions.empty()){
      s.regions.reserve(c_.native.regions.size());
      for(const auto &nr:c_.native.regions){
        model::AiRegion ar;
        ar.position=nr.position;
        for(std::size_t ei=0;ei<nr.connections.size()&&ei<ar.edges.size();++ei){
          const auto &conn=nr.connections[ei];
          if(conn.cost!=0&&conn.destination>=0&&std::size_t(conn.destination)<c_.native.regions.size()){
            ar.edges[ei].active=1u;
            ar.edges[ei].destination=conn.destination;
            for(std::size_t k=0;k<conn.clearance.size()&&8u+k<ar.edges[ei].bounds.size();++k)
              ar.edges[ei].bounds[8u+k]=conn.clearance[k];
          }
        }
        s.regions.push_back(ar);
      }
    }
    s.action=[&commands](auto &a,unsigned n){commands.action(a,n);};s.behavior=[&commands](auto &a,unsigned n){commands.transition(a,n);};s.reset=[&commands](auto &a){commands.reset(a);};
    s.formActive=[this](const auto &a){return isLevitateBlocked(a,false);};
    s.beginMotion=[this,&commands](auto &a){begin(a,commands);};s.faceTarget=[this](auto &a,const auto &b){facingOpponent(a,b);};s.move=[&commands](auto &a,model::Cell p){commands.move(a,p);};
    s.rangedAttack=[this,&commands](auto &a){
      if(a.ai.target<0||unsigned(a.ai.target)>=c_.world.creatures.size())return;
      auto bs=behavior(commands);
      auto rs=fx_.ranged;
      rs.orient=[this](auto &actor,model::Cell point){fineFacing(actor,point);};
      rs.action=[&commands](auto &actor,unsigned n){commands.action(actor,n);};
      rs.maintainTarget=[this,bs](auto &actor){model::maintainTargetBehavior(actor,c_.execution.at(actor.ai.slot),c_.world,p_->maintenance.restoreMode,bs);};
      model::rangedTactic(a,c_.execution.at(a.ai.slot),c_.world,model::rangedStyle(a.ai.type),c_.native.tick,rs);
    };
    s.routeMove=[this](auto &a,model::Cell p){return immediateNativeRoute(c_,*p_,a,normalized(p),a.routeMode);};return s;
  }
  bool adjustNearestLegalCell(const model::AutonomousCreature &a, model::Cell &cand,
                              std::optional<unsigned> overrideMovementKind = std::nullopt,
                              bool allowRestricted = false) {
    // Exact Chaos.exe 0x0052206a..0x00522077 -> 0x004f5230 (Map::FindFreeCellNear):
    // concentric (r <= 5, k <= r) ring search with local R250 seeded by cell index,
    // using overridden movementKind (type_44 = 3) and allowRestricted (unknown_10 = 1)
    // across every validity (46b0), boundary (41a0), support (4330), occupancy (47d0),
    // and line-connectivity (4ba0) check; dzLimit is fixed at 3 (0x004f5500).
    const auto d = c_.world.dimensions;
    if (d.x <= 0 || d.y <= 0 || d.z <= 0)
      return false;
    const int maxR = 5;
    const int dzLimit = 3;
    const model::Cell origin = normalized(cand);
    const std::uint32_t seedCell = std::uint32_t(
        (std::clamp(origin.z, 0, d.z - 1) * d.y + std::clamp(origin.y, 0, d.y - 1)) * d.x +
        std::clamp(origin.x, 0, d.x - 1));
    auto localRng = model::seedRandom(seedCell);
    auto h = geometry_.movement();
    auto acc = geometry_.acceptance();
    auto params = reconstruction::creature_movement_parameters(geometry_.actor(a.ai.slot));
    if (overrideMovementKind.has_value())
      params.type_44 = int(*overrideMovementKind);
    params.unknown_10 = allowRestricted ? 1u : 0u;
    auto validAndClear = [&](int nx, int ny, int nz) -> bool {
      if (nz < 0 || nz >= d.z)
        return false;
      const model::Cell p = normalized({nx, ny, nz});
      const reconstruction::Coordinates q{p.x, p.y, p.z};
      return h.check(reconstruction::MovementCheck::check_46b0, q, params) &&
             !h.check(reconstruction::MovementCheck::check_41a0, q, params);
    };
    auto hasGround = [&](int nx, int ny, int nz) -> bool {
      if (nz < 0 || nz >= d.z)
        return false;
      const model::Cell p = normalized({nx, ny, nz});
      const reconstruction::Coordinates q{p.x, p.y, p.z};
      return h.record(q, params) != 0u;
    };
    auto cellUnoccupied = [&](model::Cell test) -> bool {
      const reconstruction::Coordinates q{test.x, test.y, test.z};
      return acc.cell_test(q, int(a.ai.slot + 1u), params);
    };
    auto lineClear = [&](model::Cell from, model::Cell to) -> bool {
      return reconstruction::test_creature_line(
          {from.x, from.y, from.z}, {to.x, to.y, to.z}, params,
          {h.dimensions, [&h](reconstruction::Coordinates f, reconstruction::Coordinates t,
                              const reconstruction::CreatureMovementParameters &mp,
                              int &category, int original) {
             return reconstruction::test_movement(f, t, mp, category, original, h);
           }});
    };
    bool hasBlockedAnchor = false;
    model::Cell blockedAnchor{};
    for (int r = 0; r <= maxR; ++r) {
      for (int k = 0; k <= r; ++k) {
        int count = (r != 0) ? 4 : 2;
        if (k != 0)
          count *= 2;
        if (r == k)
          count /= 2;
        std::array<int, 8> bag{{0, 1, 2, 3, 4, 5, 6, 7}};
        int rem = count;
        while (rem > 0) {
          const int pick = int((model::nextRandom(localRng) & 0x7fffffffu) % unsigned(rem));
          const int cIdx = bag[unsigned(pick)];
          bag[unsigned(pick)] = bag[unsigned(rem - 1)];
          --rem;
          int ox = 0, oy = 0;
          switch (cIdx) {
          case 0: ox = r; oy = k; break;
          case 1: ox = -k; oy = r; break;
          case 2: ox = -r; oy = -k; break;
          case 3: ox = k; oy = -r; break;
          case 4: ox = k; oy = r; break;
          case 5: ox = -r; oy = k; break;
          case 6: ox = -k; oy = -r; break;
          case 7: ox = r; oy = -k; break;
          default: break;
          }
          const int nx = origin.x + ox;
          const int ny = origin.y + oy;
          int nz = origin.z;
          for (int dz = 0; dz <= dzLimit; ++dz) {
            if (origin.z + dz < d.z && validAndClear(nx, ny, origin.z + dz)) {
              nz = origin.z + dz;
              break;
            }
            if (origin.z - dz >= 0 && validAndClear(nx, ny, origin.z - dz)) {
              nz = origin.z - dz;
              break;
            }
          }
          const bool needGround =
              (params.object_104 == 0) &&
              !(params.type_44 == 2 && nz < p_->environment.waterline);
          if (needGround) {
            while (nz > 0 && !hasGround(nx, ny, nz) &&
                   validAndClear(nx, ny, nz - 1)) {
              --nz;
            }
            if (!hasGround(nx, ny, nz))
              continue;
          }
          if (!validAndClear(nx, ny, nz))
            continue;
          const model::Cell test = normalized({nx, ny, nz});
          if (cellUnoccupied(test)) {
            if (!hasBlockedAnchor || lineClear(blockedAnchor, test)) {
              cand = test;
              return true;
            }
          } else if (!hasBlockedAnchor && a.ai.type != 22u) {
            blockedAnchor = test;
            hasBlockedAnchor = true;
          }
        }
      }
    }
    return false;
  }
  model::BehaviorExecutionServices behavior(model::OwnedCreatureCommands &commands){
    auto s=fx_.behavior;
    s.formActive=[this](const auto &a){return isLevitateBlocked(a,false);};
    s.immediate=[this](auto &a){if(isLevitateBlocked(a,true))return false;return model::immediateOpponent(a,c_.world,aiGeometry(),[this]{return random();});};s.interaction=[this](auto &a){if(isLevitateBlocked(a,true))return false;return model::idleGesture(a,c_.world,aiGeometry(),p_->types.at(a.ai.type).gestureScores,[this]{return random();},[this](auto &actor,model::Cell point){fineFacing(actor,point);});};
    s.action=[&commands](auto &a,unsigned n){commands.action(a,n);};s.behavior=[&commands](auto &a,unsigned n){commands.transition(a,n);};s.reset=[&commands](auto &a){commands.reset(a);};
    s.formActive=[this](const auto &a){return isLevitateBlocked(a,false);};
    s.beginMotion=[this,&commands](auto &a){begin(a,commands);};s.reach=[this](const auto &a,const auto &b,model::Cell p){return geometry_.reach(a,b,p);};
    s.face=[this](auto &a,const auto &b){facingOpponent(a,b);};s.coordinateFace=[this](auto &a,model::Cell p){facing(a,p);};
    if(!s.coordinateRange)s.coordinateRange=[this](auto &a,model::Cell targetFine,unsigned rangeSub){
      const auto d=c_.world.dimensions;
      if(rangeSub==0u||d.x<=0||d.y<=0)return false;
      const game::Pe32IntVec3 src{a.finePosition.x+int(a.aimXY),a.finePosition.y+int(a.aimXY),a.finePosition.z+a.aimZ};
      const game::Pe32IntVec3 dst{targetFine.x,targetFine.y,targetFine.z};
      return game::pe32IsWithinSubTileRange3D(src,dst,int(rangeSub),d.x,d.y);
    };

    return s;
  }
public:
  NativeContext(Continuation &c,std::shared_ptr<const NativeCreatureProfile> p,std::array<unsigned,2> expectedStamp,NativeConsequences fx):c_(c),p_(std::move(p)),fx_(std::move(fx)),geometry_(c_,*p_){
    need(c_.native.present&&c_.native.profileStamp==expectedStamp,"native immutable profile differs");
    if(!c_.native.randomSeeded){c_.native.random=model::seedRandom(c_.seed);c_.native.randomSeeded=true;}
  }
  void release(unsigned value){need(bool(fx_.callbacks.releaseEffect),"native release service unavailable");fx_.callbacks.releaseEffect(value);}
  model::ExecutionServices execution(unsigned slot){auto s=fx_.execution;s.orient=[this](auto &a,model::Cell p){fineFacing(a,p);};s.terrainHeight=[this](model::Cell p){return geometry_.height(normalized(p));};s.formActive=[this](const auto &a){return isLevitateBlocked(a,false);};if(!s.restoreColor)s.restoreColor=[this,slot](unsigned key){if(fx_.maintenance.color&&slot<c_.world.creatures.size())fx_.maintenance.color(c_.world.creatures[slot],model::MaintenanceColor::clear,key);};return s;}
  model::ExecutionServices queueExecution(unsigned){model::ExecutionServices s;s.formActive=[this](const auto &a){return isLevitateBlocked(a,false);};return s;}
  model::BehaviorExecutionServices idle(){auto s=fx_.behavior;s.immediate=[this](auto &a){if(isLevitateBlocked(a,true))return false;return model::immediateOpponent(a,c_.world,aiGeometry(),[this]{return random();});};s.interaction=[this](auto &a){if(isLevitateBlocked(a,true))return false;return model::idleGesture(a,c_.world,aiGeometry(),p_->types.at(a.ai.type).gestureScores,[this]{return random();},[this](auto &actor,model::Cell point){fineFacing(actor,point);});};s.queue=[this](auto &a){if(isLevitateBlocked(a,true))return false;if(c_.native.wizards&&!c_.native.wizards->spellMeta.empty()){for(const auto &v:c_.native.wizards->controllers){if(v.actor==a.ai.slot&&((v.active&&!v.active->issued&&a.ai.position==v.active->stand)||v.pendingCast))return false;}}return true;};return s;}
  model::FollowServices follow(){return {[this](const auto &a,model::Cell &p){p=normalized(p);return geometry_.legal(a,p);},{}};}
  model::CommandActionProviders selection(){model::CommandActionProviders p;
    p.selection=[this](unsigned){model::ActionExecutionServices s;s.random=[this]{return random();};s.animation=[this](auto &a,unsigned seq,unsigned rev){play(a,seq,rev);};
      s.overlay=[this](auto &a,unsigned asset){channel(a,true).asset=asset;};s.overlayAnimation=[this](auto &a,unsigned seq,unsigned rev){auto &v=channel(a,true);start(v,v.asset,seq,rev);};
      s.attackAnimation=[this](auto &a,const auto *target){auto &e=c_.execution.at(a.ai.slot);auto &motion=c_.actions.motion.at(a.ai.slot);
        const bool hasAttachment=a.ai.slot<c_.maintenance.size()&&(c_.maintenance[a.ai.slot].animation889!=0u||c_.maintenance[a.ai.slot].animation8bd!=0u);
        model::AttackSelectionState state{a.ai.position,a.width,motion.direction,e.animationFacing,a.animationKind,e.animationOffset,e.block722!=0,hasAttachment,e.block855!=0};
        std::optional<model::AttackSelectionTarget> other;if(target)other=model::AttackSelectionTarget{target->ai.position,target->width};
        std::optional<model::AttackSelectionObject> obj;
        if(!target && c_.native.wizards){
          const auto d=c_.world.dimensions;
          for(const auto &ef:c_.native.wizards->effects){
            if(!ef.active||!ef.extended||ef.spell!=33u)continue;
            const auto bp=ef.extended->aim;
            if(bp.z!=a.ai.position.z)continue;
            const int dx=std::abs(r::wrapped_difference(bp.x,a.ai.position.x,d.x));
            const int dy=std::abs(r::wrapped_difference(bp.y,a.ai.position.y,d.y));
            if(dx<=2&&dy<=2){obj=model::AttackSelectionObject{bp,26u};break;}
          }
        }
        if(!target && !obj && !c_.actions.objects.heads.empty()){
          const auto d=c_.world.dimensions;
          if(d.x>0 && d.y>0 && d.z>0 && a.destination.z>=0 && a.destination.z<d.z){
            const auto dest=normalized(a.destination);
            const std::size_t cellIdx=(std::size_t(dest.z)*std::size_t(d.y)+std::size_t(dest.y))*std::size_t(d.x)+std::size_t(dest.x);
            if(cellIdx<c_.actions.objects.heads.size()){
              unsigned guard=0u;
              for(std::uint16_t cur=c_.actions.objects.heads[cellIdx];
                  cur!=0xffffu && cur<c_.actions.objects.objects.size() && guard++<128u;
                  cur=c_.actions.objects.objects[cur].next){
                if(c_.actions.objects.objects[cur].kind==26u){
                  obj=model::AttackSelectionObject{dest,26u};
                  break;
                }
              }
            }
          }
        }
        const auto result=model::selectAttackAnimation(state,c_.world.dimensions,p_->cameraTurn,other,obj);
        motion.direction=result.state.direction;e.animationFacing=result.state.facing;e.animationOffset=result.state.offset;
        for(auto effect:result.events){
          if(effect.kind==model::AttackSelectionEffect::play)play(a,effect.argument,0);
          else if(effect.kind==model::AttackSelectionEffect::visualRepair)syncAttachmentFacing(a,e);
          // attachmentFacing (0x494a50) & secondarySwitch (0x464e20) derive from updated direction/animationFacing.
        }};
      s.flightAnimation=[](auto &a){return model::corpseFlightAnimation(a.ai.health,a.ai.corpseA,a.ai.corpseB);};
      s.repairOverlay=[this](auto &a){
        if(a.animationKind==1u){
          auto &ov=channel(a,true);
          if(!ov.bound&&a.ai.type<p_->types.size()&&p_->types[a.ai.type].meleeOverlayAsset){
            const unsigned asset=p_->types[a.ai.type].meleeOverlayAsset;
            if(asset<p_->animation.size()&&p_->animation[asset].starts.size()>1u)
              start(ov,asset,0u,0u);
          }
        }
      };return s;};
    p.animation=[this](unsigned){model::AnimationActionServices s;s.poll=[this](auto &a,bool overlay){return poll(a,overlay);};s.animation=[this](auto &a,unsigned seq,unsigned rev){play(a,seq,rev);};s.cast=fx_.callbacks.interactionHit;s.restoreForm=fx_.behavior.restoreForm;return s;};return p;
  }
  void action(model::AutonomousCreature &a,unsigned kind,model::OwnedCreatureCommands &commands){bind(commands);auto p=selection();const auto &t=p_->types.at(a.ai.type);const unsigned rec=t.rangedSpell?t.rangedRecovery:(t.rangedRecovery?t.rangedRecovery:p_->recovery);model::OwnedCommandActions actions(c_.world,c_.execution,commands,{{t.regularOverlayAsset,t.regularOverlayOffset,t.meleeOverlayAsset,t.meleeOverlayOffset},c_.native.tick,rec,p_->maintenance.restoreMode},p);actions.transition(a,kind);}
  void tickAction(model::AutonomousCreature &a,model::OwnedCreatureCommands &commands){bind(commands);auto p=selection();p.remaining=[this](auto &actor,unsigned handler,auto &context){auto body=bodyProviders(context);unsigned overlayDamage=0u;if(c_.native.wizards){const auto &meta=c_.native.wizards->spellMeta;overlayDamage=(meta.size()>83u&&meta[83u].damage>0)?unsigned(meta[83u].damage):15u;}model::OwnedCommandActionBodies bodies(c_.world,c_.execution,c_.maintenance,c_.movement,c_.actions,context,{{overlayDamage,false},{c_.world.dimensions,unsigned(p_->environment.waterline),false}},body);bodies.tick(actor,handler);};const auto &t=p_->types.at(a.ai.type);const unsigned rec=t.rangedSpell?t.rangedRecovery:(t.rangedRecovery?t.rangedRecovery:p_->recovery);model::OwnedCommandActions actions(c_.world,c_.execution,commands,{{t.regularOverlayAsset,t.regularOverlayOffset,t.meleeOverlayAsset,t.meleeOverlayOffset},c_.native.tick,rec,p_->maintenance.restoreMode},p);actions.tick(a);
    // If tickMotionAction completed a segment (!a.ai.motion) and the post-segment
    // behavior callback returned without starting new motion or leaving action 2
    // (e.g. pending behavior cleared ai.marker while seg.cursor < seg.count, or
    // advanceOrders consumed an obsolete order on an exhausted route), transition
    // cleanly out of action 2 so the next tick NEVER re-enters tickMotionAction /
    // completeMotionSegment on an unstarted, unreserved route segment.
    if(a.ai.active&&a.ai.health&&!a.ai.motion&&a.ai.action==2u&&
       a.ai.slot<c_.execution.size()&&c_.execution[a.ai.slot].actionCallback==2u){
      commands.action(a,a.ai.behavior==1u?1u:15u);
    }
  }
  model::CommandActionBodyProviders bodyProviders(model::OwnedCreatureCommands &commands){model::CommandActionBodyProviders p;
    p.callbacks=[this](unsigned){auto s=fx_.callbacks;s.immediate=[this](auto &a){if(isLevitateBlocked(a,true))return false;return model::immediateOpponent(a,c_.world,aiGeometry(),[this]{return random();});};s.poll=[this](auto &a,bool overlay){return poll(a,overlay);};s.random=[this]{return random();};s.rewind=[this](auto &a){rewind(a);};if(!s.defendedDamage)s.defendedDamage=[this](auto &target,unsigned dmg,int owner,const std::array<int,2> &){if(dmg&&fx_.damage)fx_.damage(target,int(dmg),owner,target.ai.slot);};if(!s.cue)s.cue=[](auto &,model::ActionCue,unsigned){};return s;};
    p.motion=[this,&commands](unsigned){auto s=fx_.motion;s.response=[this](auto &a){return model::motionOpponentResponse(a,c_.world,aiGeometry());};s.poll=[this](auto &a,bool overlay){return poll(a,overlay);};s.rewind=[this](auto &a){rewind(a);};s.completeSegment=[this,&commands](auto &a){complete(a,commands);};s.updateOrders=fx_.callbacks.updateOrders;s.legal=[this](const auto &a,model::Cell p){return nativeRegionalLegal(geometry_,a,normalized(p),p_->boundary);};s.stun=fx_.callbacks.stun;s.effect=fx_.callbacks.effect;s.releaseEffect=fx_.callbacks.releaseEffect;s.negativeSample=[this](const auto &a,int negCursor)->int{if(a.ai.type>=p_->types.size())return 0;const auto &nt=p_->types[a.ai.type];if(!nt.hasHeaderWords)return 0;const int idx=30+negCursor;if(idx>=0&&idx<30)return nt.headerWords[unsigned(idx)];return 0;};s.cameraTurn=p_->cameraTurn;return s;};
    p.flight=[this,&commands](unsigned){
      auto s=fx_.flight;
      s.poll=[this](auto &a,bool overlay){return poll(a,overlay);};
      s.rewind=[this](auto &a){rewind(a);};
      s.completeSegment=[this,&commands](auto &a){complete(a,commands);};
      s.animation=[this](auto &a,unsigned seq,unsigned rev){play(a,seq,rev);};
      s.occupied=[this](const auto &a,model::Cell p){return !geometry_.cell(a,normalized(p));};
      // Exact Chaos.exe 0x00414940 -> 0x004f46b0: terrain-only passability (no creature
      // occupancy check; 0x004f13f0 is invoked separately via s.occupied where needed,
      // and Tornado descendColumn at 0x00521acb descends past creatures standing below).
      s.passable=[this](const auto &a,model::Cell p){return geometry_.terrainPassable(a,normalized(p));};
      s.ground=[this](const auto &a,model::Cell p){return geometry_.ground(a,normalized(p));};
      s.random=[this]{return random();};
      s.release=[this](auto &a,model::Cell p){releaseOwned(a,p);};
      s.reserve=[this](auto &a,model::Cell p){geometry_.reserve(a,normalized(p),true);};
      s.snap=[this](auto &a,model::Cell p,unsigned){geometry_.snap(a,normalized(p));};
      s.relocateDead=[this](auto &a,model::Cell p){geometry_.relocateDead(a,normalized(p));};
      if(!s.facing)s.facing=[this](auto &a){auto &e=c_.execution.at(a.ai.slot);const auto dir=c_.actions.motion.at(a.ai.slot).direction;e.animationFacing=(dir-2*p_->cameraTurn-(e.block722?4:0))&7;};
      if(!s.environment)s.environment=[](auto &){};
      if(!s.animationUpdate)s.animationUpdate=[](auto &){};
      if(!s.terrain)s.terrain=fx_.completion.terrain?fx_.completion.terrain:[](auto &){};
      if(!s.stun)s.stun=[this](auto &a,unsigned dur,unsigned mode,unsigned){if(fx_.callbacks.stun)fx_.callbacks.stun(a,dur,mode);};
      if(!s.regionAt)s.regionAt=[this](const auto &a,model::Cell p){if(!c_.native.route.useRegions||c_.native.regions.empty())return -1;return model::lookupNavigationRegion(c_.native.regions,normalized(p),nativeRegionalQuery(geometry_,a,{a.ai.slot,a.ai.owner,0,0}),c_.world.dimensions,p_->boundary,0,0,nativeRegionalServices(c_,*p_,geometry_,a));};
      if(!s.regionRoute)s.regionRoute=[this](const auto &a,int from,int to){if(!c_.native.route.useRegions||c_.native.regions.empty())return true;std::array<int,50> path{};path.fill(-1);int budget=100;auto copy=c_.native.regionalSearch;return model::searchNavigationRegions(c_.native.regions,from,to,nativeRegionalQuery(geometry_,a,{a.ai.slot,a.ai.owner,0,0}),c_.world.dimensions,path,budget,true,copy,nativeRegionalServices(c_,*p_,geometry_,a))==1;};
      if(!s.diagnostic)s.diagnostic=[](unsigned){};
      if(!s.adjustedLanding)s.adjustedLanding=[this](const auto &a,model::Cell &cand,unsigned mode,bool allowRestricted){
        return adjustNearestLegalCell(a,cand,mode,allowRestricted);
      };
      if(!s.response)s.response=[this](auto &a){return checkFallShatter(a);};
      if(!s.fallDamage)s.fallDamage=[this](auto &a,unsigned startZ,int landZ){
        return computeFallDamage(a,startZ,landZ);
      };
      if(!s.defended)s.defended=[this](auto &a,unsigned dmg,int owner,bool){if(dmg&&fx_.damage)fx_.damage(a,int(dmg),owner,a.ai.slot);};
      return s;
    };
    p.objects=[this](unsigned slot){model::ObjectActionServices s;s.poll=[this](auto &a,bool overlay){return poll(a,overlay);};s.cue=[this,slot](unsigned cue,model::Cell p){auto &a=c_.world.creatures.at(slot);fx_.callbacks.effect(a,cue,p);};return s;};return p;
  }
  bool wizardShouldYieldAutonomyToCast(const model::AutonomousCreature &a) const {
    if (!model::isWizardKind(a.ai.kind) || a.ai.owner < 0 || a.ai.owner >= 8 ||
        c_.world.human.at(unsigned(a.ai.owner)) || !c_.native.wizards ||
        c_.native.wizards->spellMeta.empty())
      return false;
    const auto &ws = *c_.native.wizards;
    for (const auto &v : ws.controllers) {
      if (v.actor != a.ai.slot)
        continue;
      const bool activeReady =
          v.active && !v.active->issued &&
          v.active->spell < ws.admission.spells.size() &&
          v.actor < ws.admission.resource.size() &&
          ws.admission.resource[v.actor] >=
              ws.admission.spells[v.active->spell].cost * 256u;
      if (activeReady || v.pendingCast)
        return true;
    }
    return false;
  }
  void body(model::AutonomousCreature &a,unsigned kind,model::OwnedCreatureCommands &commands){bind(commands);
    auto s=behavior(commands);
    s.coordinateFace=[this](auto &actor,model::Cell point){fineFacing(actor,point);};
    model::CommandBehaviorProviders p;
    p.behavior=[s](unsigned){return s;};
    p.ranged=[this,s,&commands](unsigned){
      auto out=fx_.ranged;
      out.orient=[this](auto &actor,model::Cell point){fineFacing(actor,point);};
      out.action=[&commands](auto &actor,unsigned n){commands.action(actor,n);};
      out.maintainTarget=[this,s](auto &actor){model::maintainTargetBehavior(actor,c_.execution.at(actor.ai.slot),c_.world,p_->maintenance.restoreMode,s);};
      // Exact Chaos.exe 0x0050bd0e..0x0050bd19: ranged kite step calls
      // RequestLocalStepRoute (0x00512800) + BeginMotion (0x00510e80), staying
      // in behavior 3 (Attack) while entering action 2 (Walk).
      if (c_.native.wizards && c_.native.wizards->economy.originalRules) {
        out.prepareResponse = [this, &commands](auto &actor) {
          if (actor.chosenDestination == actor.ai.position)
            return false;
          if (!request(actor, actor.chosenDestination, actor.routeMode, 0u))
            return false;
          begin(actor, commands);
          return true;
        };
      }
      return out;
    };
    p.movement=[this,&commands](unsigned){auto out=fx_.movement;out.beginMotion=[this,&commands](auto &actor){begin(actor,commands);};out.move=[&commands](auto &actor,model::Cell point){commands.move(actor,point);};out.relocate=[this](auto &actor,model::Cell point){const auto p=normalized(point);geometry_.snap(actor,p);actor.ai.motion=false;if(actor.ai.active&&actor.ai.health>0u)geometry_.reserve(actor,p,true);};out.releaseOccupancy=[this](auto &actor,model::Cell point){releaseOwned(actor,point);};out.adjust=[this](const auto &actor,model::Cell &point){point=normalized(point);return geometry_.legal(actor,point);};out.clearOverlay=[this](auto &actor){channel(actor,true)={};};if(!out.landingHealth)out.landingHealth=[this](auto &actor,unsigned startZ,int landZ){return computeFallDamage(actor,startZ,landZ);};if(!out.setHealth)out.setHealth=[this](auto &actor,unsigned dmg){if(dmg&&fx_.damage)fx_.damage(actor,int(dmg),-1,actor.ai.slot);};return out;};
    if(kind>=2&&kind<=4){model::OwnedCommandBehaviors bodies(c_.world,c_.execution,c_.maintenance,c_.movement,commands,{c_.native.tick,p_->maintenance.restoreMode},p);bodies.dispatch(a,kind);}
    else if(kind==5){auto d=fx_.death;d.action=[&commands](auto &actor,unsigned n){commands.action(actor,n);};model::DeathEnvironment env{};if(c_.native.wizards){const auto &ws=*c_.native.wizards;env.explosionBase=(ws.spellMeta.size()>79u&&ws.spellMeta[79u].damage>0)?ws.spellMeta[79u].damage:50;env.explosionScale=2;env.explosionMode=(ws.spellMeta.size()>79u&&ws.spellMeta[79u].strength>0)?unsigned(ws.spellMeta[79u].strength):8u;}else{env.explosionBase=50;env.explosionScale=2;env.explosionMode=8u;}if(p_->corpseLifetime>0u){const bool isIllusion=a.ai.slot<c_.maintenance.size()&&c_.maintenance[a.ai.slot].lifespan>0&&a.block723==0u;env.corpseLifetime=p_->corpseLifetime;env.corpseConfigured=!isIllusion&&a.ai.type<p_->types.size()&&p_->types[a.ai.type].isPhysical;}model::deathBehavior(a,c_.maintenance.at(a.ai.slot),c_.movement.at(a.ai.slot),env,d);}
    else if(kind==9)model::immediateAttackBehavior(a,c_.world,s);
    else if(kind==10){model::standingRangedBehavior(a,c_.execution.at(a.ai.slot),c_.world,c_.native.tick,s);}
    else if(kind==13)model::displacementBehavior(a,c_.execution.at(a.ai.slot),s);
    else if(kind==11){
      if(a.substate==2u&&wizardShouldYieldAutonomyToCast(a)){commands.reset(a);}
      else{auto services=autonomy(commands);services.orient=[this,&a](model::Cell point){fineFacing(a,point);};model::autonomousBehavior(a,c_.world,services);}
    }
    else model::specialBehavior(a,c_.execution.at(a.ai.slot),kind,s);
  }
  std::vector<game::CreatureRuleEvent> frame(model::OwnedCreatureCommands &commands){
    bind(commands);
    ++c_.native.sequence;
    if (c_.native.alternate) {
      if (c_.native.regionalMaintenance && c_.native.regionalMaintenance->pausedCatchup) {
        (void)maintainNativeRegionalGraphSteps(
            c_, *p_, /*simPaused=*/true, /*regionalEnabled=*/false,
            /*pausedCatchup=*/true);
      }
      return {};
    }
    ++c_.native.tick;
    if(fx_.periodic512Work&&game::pe32ShouldRunPeriodic512Hook(c_.native.tick))
      fx_.periodic512Work(c_.native.tick);
    if(!fx_.deferOwnerVisibility)
      updateNativeOwnerVisibility(c_, *p_);
    updateNativeRegionalDanger(c_, *p_);
    if (!c_.native.wizards || !c_.native.wizards->mixed)
      updateNativeOwnerPlanner(c_, *p_, commands,fx_.verifyOwnerTask);
    if(fx_.worldWork)fx_.worldWork(commands);
    updateNativeWorldPlannerSources(c_);
    // Exact Chaos.exe 0x0052a780 (CreatureManager::Update): per-creature maintenance
    // (animations, tickAction, idle fidget PRNG 0x0050dbee, combat) iterates in PE32
    // CreatureManager pool-slot order so .sav slot compaction (wizards placed before
    // non-wizards) never reorders same-tick PRNG draws or action completions.
    std::vector<unsigned> maintOrder;
    maintOrder.reserve(c_.world.creatures.size());
    if (const auto phaseSlot = nativePhaseSlotIndex(c_)) {
      std::vector<std::pair<unsigned, unsigned>> keyed;
      keyed.reserve(c_.world.creatures.size());
      for (unsigned i = 0u; i < c_.world.creatures.size(); ++i)
        keyed.emplace_back(phaseSlot(i), i);
      std::sort(keyed.begin(), keyed.end());
      for (const auto &kv : keyed)
        maintOrder.push_back(kv.second);
    } else {
      for (unsigned i = 0u; i < c_.world.creatures.size(); ++i)
        maintOrder.push_back(i);
    }
    for(const unsigned maintSlot : maintOrder){
      if(maintSlot>=c_.world.creatures.size()||!c_.world.creatures[maintSlot].ai.active)continue;
      auto &a=c_.world.creatures[maintSlot];
      if(!channel(a,false).bound&&c_.execution.at(a.ai.slot).actionCallback)commands.action(a,a.ai.action);
      auto env=p_->maintenance;env.tick=c_.native.tick;
      if(a.ai.type<p_->types.size()&&p_->types[a.ai.type].burnDamage>0u)env.effectDamage=p_->types[a.ai.type].burnDamage;
      auto s=fx_.maintenance;s.random=[this]{return random();};
      s.action=[this,&commands,envRestoreMode=env.restoreMode](auto &actor){
        // Exact Chaos.exe 0x0050a351..0x0050a3aa: Levitate wind drift runs inside
        // maintainCreature BEFORE tickAction (which may finish a move and set behavior=1).
        if (c_.native.wizards && c_.native.wizards->economy.originalRules &&
            actor.ai.active && actor.ai.health > 0u && !actor.form &&
            c_.maintenance.at(actor.ai.slot).status819 > 0u &&
            !actor.block723 && !actor.formCapability && actor.animationKind != 3u &&
            !actor.mode && actor.ai.behavior == 1u && fx_.maintenance.restoreMode) {
          fx_.maintenance.restoreMode(actor, envRestoreMode);
        }
        const bool wasStunned =
            actor.ai.active && actor.ai.health > 0u &&
            actor.ai.behavior == 8u && actor.ai.action == 14u;
        commands.tickAction(actor);
        // Exact Chaos.exe 0x0050f6ca..0x0050f6e2 (tickStunAction exit):
        // when stun finishes (exiting action 14) while Levitate (+0x798) is active,
        // clear +0x798 and invoke Creature::ActivateLevitate (0x00520c70).
        if (wasStunned && c_.native.wizards && c_.native.wizards->economy.originalRules &&
            actor.ai.active && actor.ai.health > 0u && actor.ai.action != 14u &&
            c_.maintenance.at(actor.ai.slot).status819 > 0u && fx_.maintenance.restoreMode) {
          fx_.maintenance.restoreMode(actor, UINT32_MAX);
        }
      };
      s.poll=[this](auto &actor,model::MaintenanceAnimation which){
        auto &ch = c_.native.animation.at(actor.ai.slot).auxiliary.at(unsigned(which));
        if (ch.bound)
          return poll(ch);
        if (which == model::MaintenanceAnimation::owner) {
          auto &timer = c_.maintenance.at(actor.ai.slot).animation8bd;
          if (timer > 1u) {
            --timer;
            return timer == 1u ? 2 : 0;
          }
          if (timer == 1u)
            return 1;
        }
        return 0;
      };
      model::maintainCreature(a,c_.execution.at(a.ai.slot),c_.maintenance.at(a.ai.slot),c_.world,env,s);
      // Exact Chaos.exe 0x0050a3af -> 0x0050a440 (Creature::Maintain):
      // ColorEffect 9 (0x0051e890(9) delayed teleport) runs AFTER tickAction on
      // this actor (so post-teleport idle anim starts on the next tick) and BEFORE
      // higher-slot actors run maintainCreature on the same tick.
      if (fx_.tickPendingTeleport && a.ai.active && a.ai.health > 0u)
        fx_.tickPendingTeleport(a);
    }
    for(auto &v:c_.native.worldAnimation)poll(v);
    if(postMaintain_)postMaintain_();
    model::SchedulerServices schedule;
    schedule.route=[this,&commands](unsigned slot,auto &scheduler){c_.native.route.active=scheduler.continuation?1u:0u;c_.native.route.budget=scheduler.budget;auto &a=c_.world.creatures.at(slot);model::RouteExecutionServices s;s.request=[this](auto &actor,model::Cell point,unsigned mode,unsigned regions){return request(actor,point,mode,regions);};s.resumeDisplacement=[this,&commands,&s](auto &a){const auto result=displace(a,commands);s.displacementPending=c_.native.route.displacementContinuation!=0;return result;};s.queueFallback=[&commands](auto &actor){return commands.queue(actor);};s.reach=[this](const auto &actor,const auto &target,model::Cell point){return geometry_.reach(actor,target,point);};s.localReach=[this](const auto &actor,model::Cell point){point=normalized(point);auto acc=geometry_.acceptance();auto params=reconstruction::creature_movement_parameters(geometry_.actor(actor.ai.slot));return acc.cell_test({point.x,point.y,point.z},int(actor.ai.slot+1u),params);};s.adjust=[this,&s](const auto &actor,const auto &,model::Cell &point){point=normalized(point);if(geometry_.cell(actor,point)&&nativeRegionalLegal(geometry_,actor,point,p_->boundary)&&s.localReach(actor,point))return true;return adjustNearestLegalCell(actor,point);};s.legal=[this](const auto &actor,model::Cell point){point=normalized(point);return geometry_.cell(actor,point)&&nativeRegionalLegal(geometry_,actor,point,p_->boundary);};s.beginMotion=[this,&commands](auto &actor){begin(actor,commands);};s.reset=[&commands](auto &actor){commands.reset(actor);};s.action=[&commands](auto &actor,unsigned n){commands.action(actor,n);};const auto yielded=model::continueCreatureRoute(a,c_.execution.at(slot),c_.world,s);scheduler.continuation=c_.native.route.active!=0;return yielded;};
    schedule.preDecision=[this,&commands](unsigned slot){
      auto &a=c_.world.creatures.at(slot);
      auto &exec=c_.execution.at(slot);
      if (c_.native.wizards && !p_->periodic.terrainHasRegions) {
        // GAP-512B-22 (0x00522ad0 / 0x00534490): live Magic Mist cloud relocation
        // using active SPELL_77 persistent zones and SPELL_77.SpellStrength (0x6beb51).
        const bool hasMist = nativeMagicMistSightAttenuation(c_) > 0u && c_.native.regions.size() > 1u;
        if (hasMist || exec.terrainRelocation != 0u) {
          model::PeriodicEnvironment livePeriodic;
          livePeriodic.terrainHasRegions = hasMist;
          livePeriodic.relocationStrength =
              (77u < c_.native.wizards->spellMeta.size() && c_.native.wizards->spellMeta[77u].strength > 0)
                  ? unsigned(c_.native.wizards->spellMeta[77u].strength)
                  : 50u;
          livePeriodic.regions.reserve(c_.native.regions.size());
          for (const auto &nr : c_.native.regions)
            livePeriodic.regions.push_back(nr.position);
          livePeriodic.regionCapacity = std::int32_t(livePeriodic.regions.size());
          const auto &type = p_->types.at(a.ai.type);
          // Exact Chaos.exe 0x00522d4c: Magic Mist relocation divides by CreatureDef.Intelligence (+0x14),
          // falling back to periodicResistance when intelligence is not populated in synthetic profiles.
          const unsigned mistResist =
              type.intelligence > 0u ? type.intelligence : type.periodicResistance;
          model::periodicTerrain(
              a, exec, mistResist, livePeriodic,
              {[this](model::Cell cell) { return nativeCellHasMagicMist(c_, normalized(cell)); },
               [this] { return random(); },
               [&commands](auto &actor) { commands.reset(actor); },
               [&commands](auto &actor, model::Cell cell) { commands.move(actor, cell); }});
        }
      } else {
        model::periodicTerrain(a,exec,p_->types.at(a.ai.type).periodicResistance,p_->periodic,{[this,slot](model::Cell p){return geometry_.ground(c_.world.creatures.at(slot),normalized(p));},[this]{return random();},[&commands](auto &actor){commands.reset(actor);},[&commands](auto &actor,model::Cell p){commands.move(actor,p);}});
      }
      if(fx_.preDecision)fx_.preDecision(a);
    };
    schedule.decision=[this,&commands](unsigned slot){auto &a=c_.world.creatures.at(slot);if(wizardShouldYieldAutonomyToCast(a))return;auto services=autonomy(commands);services.orient=[this,&a](model::Cell point){fineFacing(a,point);};model::autonomousDecision(a,c_.world,services);};
    schedule.valuation=[this](unsigned slot){auto &a=c_.world.creatures.at(slot);auto valuation=p_->valuation;
      // The regional-danger composition reads the same CFG words as route aging.
      // Keep the older explicit valuation environment for danger-disabled sessions.
      const bool defaultValuation =
          std::none_of(valuation.configured.begin(), valuation.configured.end(), [](bool v) { return v; }) &&
          valuation.statusBonus[0] == 0 && valuation.statusBonus[1] == 0 &&
          valuation.factor5c5 == 0 && valuation.factor5a9 == 0;
      if (defaultValuation && c_.native.wizards) {
        // GAP-512B-44 (0x005244f0): populate authentic per-species CreatureDef
        // valuation tables (undead /3 flag, LRC[28], Lord/King +50%/+100%, MR, burn, speed).
        const auto &type = p_->types.at(a.ai.type);
        for (unsigned i = 0u; i < 28u; ++i)
          valuation.configured[i] = p_->types[i].isUndead;
        valuation.response = type.lrc;
        valuation.statusBonus = {50, 100};
        // Exact Chaos.exe 0x005245da & 0x00524700:
        //   animationKind == 1 adds SPELL[83].Damage (0x6bfd88) to HTH values;
        //   animationKind == 2 adds SPELL[98].Damage (0x6c27c7) to LRC values.
        if (c_.native.wizards->spellMeta.size() > 83u)
          valuation.hthBonus = std::max(0, c_.native.wizards->spellMeta[83].damage);
        if (c_.native.wizards->spellMeta.size() > 98u)
          valuation.responseBonus = std::max(0, c_.native.wizards->spellMeta[98].damage);
        // Exact Chaos.exe 0x00504bf5 / 0x00524862: CreatureDef+0x5c5 is Bravery (not MagicResist).
        valuation.factor5c5 = int(a.ai.bravery);
        valuation.factor5a9 = int(type.burnTime);
        valuation.factor5ad = type.burnDamage > 0u ? int(type.burnDamage) : int(type.routeFlagPenalty);
        valuation.factor589 = type.routeCostFactor;
        if (const auto ovIt = c_.native.actorMotionOverrides.find(slot);
            ovIt != c_.native.actorMotionOverrides.end() && ovIt->second.routeCostFactor > 0) {
          valuation.factor589 = ovIt->second.routeCostFactor;
        }
      } else if(c_.native.regionalDanger){
        const auto &type=p_->types.at(a.ai.type);valuation.factor589=type.routeCostFactor;valuation.factor5ad=type.routeFlagPenalty;
        if (const auto ovIt = c_.native.actorMotionOverrides.find(slot);
            ovIt != c_.native.actorMotionOverrides.end() && ovIt->second.routeCostFactor > 0) {
          valuation.factor589 = ovIt->second.routeCostFactor;
        }
      }
      model::updateCreatureValue(a,c_.execution.at(slot),valuation);};schedule.region=[this](unsigned slot){auto &a=c_.world.creatures.at(slot);if(c_.native.route.useRegions)return model::lookupNavigationRegion(c_.native.regions,a.ai.position,nativeRegionalQuery(geometry_,a,{slot,a.ai.owner,0,0}),c_.world.dimensions,p_->boundary,0,0,nativeRegionalServices(c_,*p_,geometry_,a));need(bool(fx_.region),"native region service unavailable");return fx_.region(a);};schedule.ownerWork=[this](unsigned slot){need(bool(fx_.ownerWork),"native owner service unavailable");fx_.ownerWork(c_.world.creatures.at(slot));};
    if (c_.native.wizards) {
      // Exact Chaos.exe 0x0051dbc0 / 0x0051d850 (Owner+0x0c != -1):
      // autonomous PoP camping (chooseDestination) and item pickup (chooseInteraction)
      // are eligible only for owners that currently have an active living wizard.
      c_.world.ownerEligible.fill(false);
      for (const auto &cr : c_.world.creatures) {
        if (cr.ai.active && cr.ai.health > 0 && model::isWizardKind(cr.ai.kind) &&
            cr.ai.owner >= 0 && cr.ai.owner < 8) {
          c_.world.ownerEligible[unsigned(cr.ai.owner)] = true;
        }
      }
    }
    schedule.phaseSlotIndex = nativePhaseSlotIndex(c_);
    model::scheduleCreatures(c_.world,c_.scheduler,c_.environment,schedule);
    c_.native.route.budget=c_.scheduler.budget;
    // Manager+0x22c and shared request active both name original 0x6df184.
    // Scheduling may clear it after a non-yielding or removed actor.
    c_.native.route.active=c_.scheduler.continuation?1u:0u;
    model::creatureEnvironmentPass(c_.world,c_.native.environment,p_->environment,{[this](const auto &,model::Cell p){auto point=normalized(p);const auto d=c_.world.dimensions;auto kind=c_.native.cells.at((std::size_t(point.z)*d.y+point.y)*d.x+point.x).kind;return kind&&(p_->terrain.at(kind).flags_b0&2);},fx_.maintenance.health});
    (void)maintainNativeRegionalGraphSteps(
        c_, *p_, /*simPaused=*/false, /*regionalEnabled=*/c_.native.route.useRegions,
        /*pausedCatchup=*/false);
    if(fx_.postCreatureWorldWork)fx_.postCreatureWorldWork(commands);
    updateNativeWorldPlannerSources(c_);
    if(!fx_.deferOwnerVisibility && fx_.refreshVisibilityAfterPostWork)
      refreshNativeOwnerVisibilitySight(c_, *p_);
    return {{{0,c_.generations[0]},"native-creature-frame",{},std::int32_t(c_.native.tick)}};
  }
  void setPostMaintain(std::function<void()> fn){postMaintain_=std::move(fn);}
};
}
std::array<std::uint32_t,2> nativeProfileStamp(const NativeCreatureProfile &p){
  return stamp(p);
}
void prepareNativeContinuation(Continuation &c,const NativeCreatureProfile &p){
  need(!p.animation.empty()&&!p.terrain.empty()&&p.terrainPropertyA0.size()==p.terrain.size(),"native profile assets are missing");
  if(c.native.route.useRegions)c.environment.updateRegions=true;
  const auto n=c.world.creatures.size();c.originalBehaviorBindings=true;c.maintenance.resize(n);c.movement.resize(n);c.actions.callbacks.resize(n);c.actions.motion.resize(n);c.actions.segments.resize(n);
  c.actions.objects.dimensions=c.world.dimensions;if(c.actions.objects.heads.empty())c.actions.objects.heads.assign(std::size_t(c.world.dimensions.x)*c.world.dimensions.y*c.world.dimensions.z,0xffff);
  c.native.present=true;c.native.profileStamp=stamp(p);c.native.animation.resize(n);c.native.search.resize(n);c.native.displacementOwners.resize(n);c.native.initialization.resize(n);
  need(c.native.cells.size()==c.actions.objects.heads.size(),"native terrain inputs are missing");
  NativeCreatureGeometry geometry(c,p);for(auto &a:c.world.creatures)if(a.ai.active){geometry.snap(a,a.ai.position);geometry.reserve(a,a.ai.position,true);}
}
HookFactory nativeProviders(NativeCreatureProfile profile,NativeConsequenceFactory lower){
  need(bool(lower),"native consequence factory missing");auto p=std::make_shared<const NativeCreatureProfile>(std::move(profile));
  const auto expectedStamp=stamp(*p);
  return [p,expectedStamp,lower](Continuation &c){auto context=std::make_shared<NativeContext>(c,p,expectedStamp,lower(c));Hooks h;h.originalBehaviorBindings=true;
    h.execution=[context](unsigned slot){return context->execution(slot);};h.queue=[context](unsigned slot){return context->queueExecution(slot);};h.idle=[context](unsigned){return context->idle();};h.follow=[context](unsigned){return context->follow();};
    h.commandBodies=[context](auto &a,unsigned kind,auto &commands){context->body(a,kind,commands);};h.actionTransition=[context](auto &a,unsigned kind,auto &commands){context->action(a,kind,commands);};h.actionTick=[context](auto &a,auto &commands){context->tickAction(a,commands);};
    h.supplied=[](auto &){throw std::invalid_argument("native supplied behavior descriptor unavailable");};h.release=[context](unsigned value){context->release(value);};h.peer=[](auto &a,bool){if(a.ai.incoming)--a.ai.incoming;};h.advance=[context](auto &,auto &commands,game::TickInput){return context->frame(commands);};h.setPostMaintain=[context](std::function<void()> fn){context->setPostMaintain(std::move(fn));};return h;};
}
} // namespace mnm::command_session
