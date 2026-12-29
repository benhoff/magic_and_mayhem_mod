#include "../../assets/creature_movement.hpp"
#include "../../reconstruction/creature-ai/regional_seed_graph.hpp"
#include "../../reconstruction/creature-ai/regional_startup_graph.hpp"
#include "../../reconstruction/motion/creature_profile.hpp"
#include "../command-session/native_regional_danger.hpp"
#include "../command-session/native_regional_graph.hpp"
#include "../command-session/native_owner_visibility.hpp"
#include "../command-session/native_regional.hpp"
#include "region_stitch.hpp"
#include <algorithm>
#include <charconv>
#include <sstream>
#include "encounter_combat_api.hpp"
#include "encounter_profile.hpp"
#include <stdexcept>
namespace mnm::encounter {
namespace {
assets::Config encounterConfig(const Profile &p) {
  const auto &b = p.bytes;
  auto word = [&](std::size_t offset, std::size_t end) {
    if (offset > end || end - offset < 4)
      throw std::invalid_argument("regional input word extent");
    unsigned value = 0;
    for (unsigned i = 0; i < 4; ++i)
      value |= unsigned(b[offset + i]) << (8 * i);
    return value;
  };
  std::size_t begin = 0, end = b.size();
  if (isManaBattle(b) || (b.size() >= 8 && std::equal(b.begin(), b.begin() + 8, "MNMWIZ01"))) {
    const auto length = word(8, end);
    begin = 12;
    if (length > end - begin)
      throw std::invalid_argument("regional wizard base input extent");
    end = begin + length;
  }
  std::size_t at = 0;
  if (isRealmBattle(b)) {
    const unsigned labelLen = word(20, end);
    if (labelLen > 256 || 24 + std::size_t(labelLen) > end)
      throw std::invalid_argument("regional realm battle label extent");
    const std::size_t rosterAt = 24 + std::size_t(labelLen);
    const unsigned rosterCount = word(rosterAt, end);
    const std::size_t guardAt = rosterAt + 4 + std::size_t(rosterCount) * 4;
    const unsigned guardCount = word(guardAt, end);
    at = guardAt + 4 + std::size_t(guardCount) * 8;
  } else if (isRealmMapSkirmish(b)) {
    const unsigned labelLen = word(36, end);
    if (labelLen > 256 || 40 + std::size_t(labelLen) > end)
      throw std::invalid_argument("regional realm map label extent");
    const std::size_t unitsAt = 40 + std::size_t(labelLen);
    const unsigned unitCount = word(unitsAt, end);
    at = unitsAt + 4 + std::size_t(unitCount) * 8;
  } else if (isSpeciesSkirmish(b)) {
    const unsigned unitCount = word(24, end);
    at = 28 + std::size_t(unitCount) * 8;
  } else {
    if (end - begin < 8 || !std::equal(b.begin() + begin, b.begin() + begin + 7, "MNMENC0") ||
        (b[begin + 7] != '1' && b[begin + 7] != '2'))
      throw std::invalid_argument("regional encounter input version");
    at = begin + (b[begin + 7] == '2' ? 28 : 24);
  }
  const auto n = word(at, end);
  if (n > end - at - 4)
    throw std::invalid_argument("regional CFG blob extent");
  std::vector<std::uint8_t> input(b.begin() + at + 4, b.begin() + at + 4 + n);
  auto decoded = assets::decodePackedContainer(input);
  if (!std::holds_alternative<assets::PackedContainer>(decoded))
    throw std::invalid_argument("regional packed CFG");
  auto config =
      assets::decodeConfig(std::get<assets::PackedContainer>(decoded).decoded);
  if (!std::holds_alternative<assets::Config>(config))
    throw std::invalid_argument("regional CFG");
  return std::get<assets::Config>(std::move(config));
}
int decimal(const std::string &s){int n=0;const auto r=std::from_chars(s.data(),s.data()+s.size(),n);if(r.ec!=std::errc{}||r.ptr!=s.data()+s.size())throw std::invalid_argument("visibility CFG integer");return n;}
}
std::array<cs::model::RegionalCreatureShape, 28>
navigationShapes(const Profile &p) {
  const auto config=encounterConfig(p);
  std::array<cs::model::RegionalCreatureShape, 28> out;
  for (unsigned i = 0; i < 28; ++i) {
    auto v = reconstruction::normalizeCreatureMovementConfig(
        assets::creatureMovementConfig(config, i));
    out[i] = {v.height, v.width, v.swimming};
  }
  return out;
}
void enableRegionalNavigation(Profile &p, unsigned capacity) {
  cs::prepareNativeRegionalGraph(p.initial, p.native, navigationShapes(p),
                                 capacity);
  // GAP-512B-44 (0x0052454b): ensure CreatureDef[0..27].IsUndead (+0x58 /
  // 0x6a5fd8) is populated across all 28 species from creature.cfg even for
  // species not in the current battle's summon roster (realm battles only so
  // legacy MNMWIZ01/BattleMode::roster profileStamp stays invariant across
  // decodeInputs vs enableRegionalNavigation).
  if (p.initial.native.wizards && isRealmBattle(p.bytes)) {
    const auto cfg = encounterConfig(p);
    for (unsigned i = 0u; i < 28u; ++i) {
      if (const auto *v = cfg.find("CREATURE_" + std::to_string(i), "IsUndead")) {
        std::string s = *v;
        std::transform(s.begin(), s.end(), s.begin(),
                       [](unsigned char ch) { return char(std::toupper(ch)); });
        p.native.types[i].isUndead = (s == "TRUE" || s == "1" || s == "YES");
      }
    }
  }
  // GAP-512B-49 (0x0053f710): finalize startup regional graph with Places of
  // Power (classification_94 == 0x10 Z-offset, node reconnect, maintenance
  // drain, and post-finalization PoP region-ID binding).
  const std::vector<cs::model::Cell> *powerPoints = nullptr;
  if (p.mps && !p.mps->powerPoints.empty()) {
    powerPoints = &p.mps->powerPoints;
  } else if (p.initial.native.wizards &&
             !p.initial.native.wizards->strategic.powerPoints.empty()) {
    powerPoints = &p.initial.native.wizards->strategic.powerPoints;
  }
  if (powerPoints) {
    (void)cs::finalizeNativeRegionalGraph(p.initial, p.native, *powerPoints,
                                          capacity);
  }
  cs::prepareNativeContinuation(p.initial, p.native);
}

bool applyStitchedNodNavigationGraph(
    Profile &p,
    const reconstruction::FixedRegionPlan &plan,
    const assets::RegionRecipe &recipe,
    const std::unordered_map<unsigned, StitchedSectionAssets> &sections) {
  auto &c = p.initial;
  const auto d = c.world.dimensions;
  if (d.x < 2 || d.x > 128 || d.y < 2 || d.y > 128 || d.z < 2 || d.z > 32 ||
      plan.blocks.empty()) {
    return false;
  }
  const int side = 20;
  const int mapCols = std::max(1, d.x / side);
  const int mapRows = std::max(1, d.y / side);
  auto wrapCoord = [](int v, int span) -> int {
    if (span <= 0)
      return 0;
    int r = v % span;
    return r < 0 ? r + span : r;
  };
  auto sourceSectionId = [&](std::size_t sourceIndex) -> unsigned {
    if (sourceIndex < recipe.specific.size())
      return recipe.specific[sourceIndex].section;
    const std::size_t rnd = sourceIndex - recipe.specific.size();
    return rnd < recipe.random.size() ? recipe.random[rnd].section : 0u;
  };

  std::vector<cs::model::NodSectionPlacement> seed;
  std::vector<cs::model::RegionalStartupSection> bounds;
  for (const auto &b : plan.blocks) {
    if (b.sourceX != 0u || b.sourceY != 0u)
      continue;
    const unsigned secId = sourceSectionId(b.source);
    const auto it = sections.find(secId);
    if (it == sections.end() || !it->second.nod || it->second.nod->nodes.empty())
      return false;
    const int secW = int(it->second.map.width);
    const int secH = int(it->second.map.height);
    const int blkCols = std::max(1, secW / side);
    const int blkRows = std::max(1, secH / side);
    const unsigned rot = b.rotation % 4u;
    int orgCol = int(b.column);
    int orgRow = int(b.row);
    if (blkCols > 1 || blkRows > 1) {
      if (rot == 1u) {
        orgCol = int(b.column) - blkRows + 1;
      } else if (rot == 2u) {
        orgCol = int(b.column) - blkCols + 1;
        orgRow = int(b.row) - blkRows + 1;
      } else if (rot == 3u) {
        orgRow = int(b.row) - blkCols + 1;
      }
      orgCol = wrapCoord(orgCol, mapCols);
      orgRow = wrapCoord(orgRow, mapRows);
    }
    const int ox = orgCol * side;
    const int oy = orgRow * side;
    seed.push_back({*it->second.nod, secW, secH, ox, oy, rot});

    const int effW = (rot % 2u) ? secH : secW;
    const int effH = (rot % 2u) ? secW : secH;
    // Exact Chaos.exe 0x0053faf0 / 0x0053f980 / 0x0053fa30: preserve toroidal
    // seam-wrapping multi-block sections as a single RegionalStartupSection so
    // reconnectRegionalBoundaries (0x0053bb40) does not synthesize a fake
    // cross-section boundary across the section's interior seam.
    bounds.push_back({ox, oy, effW, effH, rot});
  }
  if (seed.empty() || bounds.empty())
    return false;

  const unsigned mapArea = unsigned(d.x) * unsigned(d.y);
  const unsigned capacity =
      mapArea <= 1600u ? 1024u : (mapArea <= 6400u ? 2048u : 4096u);
  const auto shapes = navigationShapes(p);
  auto graph = cs::model::importRegionalSeed(seed, d, capacity);

  std::vector<cs::model::Cell> adjustedPoints;
  const std::vector<cs::model::Cell> *rawPoints = nullptr;
  if (p.mps && !p.mps->powerPoints.empty()) {
    rawPoints = &p.mps->powerPoints;
  } else if (c.native.wizards && !c.native.wizards->strategic.powerPoints.empty()) {
    rawPoints = &c.native.wizards->strategic.powerPoints;
  }
  if (rawPoints) {
    adjustedPoints.reserve(rawPoints->size());
    for (const auto &pt : *rawPoints) {
      if (pt.x < 0 || pt.x >= d.x || pt.y < 0 || pt.y >= d.y ||
          pt.z < 0 || pt.z >= d.z)
        continue;
      const auto idx =
          (std::size_t(pt.z) * std::size_t(d.y) + std::size_t(pt.y)) *
              std::size_t(d.x) +
          std::size_t(pt.x);
      unsigned cls94 = 0u;
      if (idx < c.native.cells.size()) {
        const auto kind = c.native.cells[idx].kind;
        if (kind < p.native.terrain.size())
          cls94 = p.native.terrain[kind].classification_94;
      }
      adjustedPoints.push_back(
          cs::model::adjustStartupPowerPointCell(pt, cls94, d.z));
    }
  }

  cs::NativeCreatureGeometry geometry(c, p.native);
  const auto services = cs::nativeRegionalGraphServices(c, p.native, geometry);
  cs::model::NavigationMaintenance maintenance;
  std::vector<int> boundRegions;
  cs::model::finalizeRegionalGraph(
      graph, capacity, bounds, adjustedPoints, shapes, maintenance, services,
      &boundRegions, /*skipOnFullCapacity=*/true);

  c.native.regions = std::move(graph);
  c.native.regionalSearch = {};
  c.native.regionalMaintenance.emplace();
  c.native.regionalMaintenance->shapes = shapes;
  c.native.regionalMaintenance->state = std::move(maintenance);
  c.native.route.useRegions = true;
  if (c.native.wizards)
    c.native.wizards->strategic.powerPointRegions = std::move(boundRegions);
  for (auto &actor : c.world.creatures) {
    if (!actor.ai.active)
      continue;
    const auto q = cs::nativeRegionalQuery(geometry, actor, {actor.ai.slot, actor.ai.owner, 0, 0});
    const auto ls = cs::nativeRegionalServices(c, p.native, geometry, actor);
    const int reg = cs::model::lookupNavigationRegion(
        c.native.regions, actor.ai.position, q, d, p.native.boundary, 0, 0, ls);
    actor.region = reg;
  }
  if (c.native.regionalDanger) {
    auto savedInputs = std::move(c.native.regionalDanger->inputs);
    for (auto &da : savedInputs.actors) {
      if (da.slot >= 0 && unsigned(da.slot) < c.world.creatures.size())
        da.region = c.world.creatures[unsigned(da.slot)].region;
    }
    c.native.regionalDanger.reset();
    cs::prepareNativeRegionalDanger(c, p.native, std::move(savedInputs));
  }
  return true;
}
void enableRegionalDanger(Profile &p) {
  cs::model::RegionalDangerInputs inputs;
  for (const auto &a : p.initial.world.creatures) {
    if (!a.ai.active)
      continue;
    if (inputs.commander.at(unsigned(a.ai.owner)) < 0) {
      inputs.commander.at(unsigned(a.ai.owner)) = int(a.ai.slot);
      // Exact Chaos.exe 0x0041a1d4 & 0x0041d2fb: human armies (Army+0x04 != 0)
      // do not run Brain-1 regional danger / deduction passes.
      inputs.enabled.at(unsigned(a.ai.owner)) =
          p.initial.world.ownerEligible.at(unsigned(a.ai.owner)) &&
          !p.initial.world.human.at(unsigned(a.ai.owner));
    }
  }
  for (unsigned i = 0; i < 8; ++i)
    inputs.shared[i][i] = 1;
  // GAP-512B-24: seed observationPoints and regionalRiskPowers (SPELL_91/92
  // SpellStrength) when MPS / wizard catalog state is present.
  const std::vector<cs::model::Cell> *powerPoints = nullptr;
  if (p.mps && !p.mps->powerPoints.empty()) {
    powerPoints = &p.mps->powerPoints;
  } else if (p.initial.native.wizards &&
             !p.initial.native.wizards->strategic.powerPoints.empty()) {
    powerPoints = &p.initial.native.wizards->strategic.powerPoints;
  }
  if (powerPoints) {
    const std::size_t n = std::min<std::size_t>(powerPoints->size(), 128u);
    inputs.observationPoints.assign(powerPoints->begin(),
                                    powerPoints->begin() + std::ptrdiff_t(n));
  }
  if (p.initial.native.wizards) {
    const auto &ws = *p.initial.native.wizards;
    if (ws.spellMeta.size() > 92u &&
        p.initial.native.regionalRiskPowers[0] == 0u &&
        p.initial.native.regionalRiskPowers[1] == 0u) {
      p.initial.native.regionalRiskPowers[0] =
          unsigned(std::max(0, ws.spellMeta[91].strength));
      p.initial.native.regionalRiskPowers[1] =
          unsigned(std::max(0, ws.spellMeta[92].strength));
    }
  }
  cs::prepareNativeRegionalDanger(p.initial, p.native, std::move(inputs));
}
void enableOwnerKnowledge(Profile &p) {
  enableRegionalDanger(p);
  cs::prepareNativeOwnerKnowledge(p.initial);
}
void enableOwnerVisibility(Profile &p) {
  if(!p.initial.native.regionalDanger)enableOwnerKnowledge(p);
  else if(!p.initial.native.ownerKnowledge)cs::prepareNativeOwnerKnowledge(p.initial);
  const auto config=encounterConfig(p);
  std::vector<cs::model::SightDefinition> definitions;
  for(auto &a:p.initial.world.creatures){
    const auto section="CREATURE_"+std::to_string(a.ai.type);
    auto field=[&](const char *key)->const std::string&{const auto *s=config.find(section,key);if(!s)throw std::invalid_argument("visibility CFG field");return *s;};
    cs::model::SightDefinition d;
    d.range=decimal(field("ViewRange"));d.aimXY=a.width==1?16:32;d.aimZ=int(a.height)*8;
    std::istringstream stream(field("LRCOffsets"));std::string v;unsigned count=0;
    while(std::getline(stream,v,',')){
      if(count>=24)throw std::invalid_argument("visibility CFG eye count");
      const auto first=v.find_first_not_of(" \t"),last=v.find_last_not_of(" \t");
      if(first==std::string::npos)throw std::invalid_argument("visibility CFG eye value");
      const int n=decimal(v.substr(first,last-first+1));auto &offset=d.offsets[count/3];
      if(count%3==0)offset.x=n;else if(count%3==1)offset.y=n;else offset.z=n;
      ++count;
    }
    if(count!=24)throw std::invalid_argument("visibility CFG eye count");
    a.aimXY=d.aimXY;a.aimZ=d.aimZ;definitions.push_back(d);
  }
  cs::prepareNativeOwnerVisibility(p.initial,std::move(definitions));
}
void placeOwnerPlannerEncounter(Profile &p) {
  auto staged=p.initial;
  if(p.scenario==9){
    if(staged.native.regions.empty() || staged.native.tick)throw std::invalid_argument("skirmish setup requires fresh regions");
    for(auto &cell:staged.native.cells)cell.occupant=0xffff;
  ++staged.native.cellEpoch;
  staged.native.geometryCache.reset();
    cs::NativeCreatureGeometry geometry(staged,p.native);
    std::vector<cs::model::Cell> points;
    for(const auto &region:staged.native.regions){
      if(!region.parameter)continue;
      points.clear();const auto center=region.position;
      for(int x=-6;x<=6 && points.size()<6;x+=3)for(int y=-6;y<=6 && points.size()<6;y+=3){
        cs::model::Cell q{center.x+x,center.y+y,center.z};
        if(q.x<0 || q.y<0 || q.x>=staged.world.dimensions.x || q.y>=staged.world.dimensions.y || !geometry.legal(staged.world.creatures[0],q) || !geometry.ground(staged.world.creatures[0],q))continue;
        points.push_back(q);
      }
      if(points.size()==6)break;
    }
    if(points.size()!=6)throw std::invalid_argument("crop has no six legal skirmish stands");
    for(unsigned i=0;i<6;++i){auto &a=staged.world.creatures[i];a.ai.position=points[i];a.ai.home=a.destination=a.ai.position;staged.execution[i].roamHome=a.ai.position;
      const auto query=cs::nativeRegionalQuery(geometry,a,{i,a.ai.owner,0,0});
      a.region=cs::model::lookupNavigationRegion(staged.native.regions,a.ai.position,query,staged.world.dimensions,p.native.boundary,0,0,cs::nativeRegionalServices(staged,p.native,geometry,a));
      if(a.region<0)throw std::invalid_argument("skirmish stand has no assigned region");}
    cs::prepareNativeContinuation(staged,p.native);p.initial=std::move(staged);return;
  }
  if((staged.world.creatures.size()!=2&&staged.world.creatures.size()!=3)||staged.native.regions.empty()||staged.native.tick)
    throw std::invalid_argument("owner planner encounter setup domain");
  for(auto &cell:staged.native.cells)cell.occupant=0xffff;
  ++staged.native.cellEpoch;
  staged.native.geometryCache.reset();
  cs::NativeCreatureGeometry geometry(staged,p.native);
  auto &a=staged.world.creatures[0];
  const auto query=cs::nativeRegionalQuery(geometry,a,{0,0,0,0});
  auto region=[&](cs::model::Cell point){return cs::model::lookupNavigationRegion(staged.native.regions,point,query,staged.world.dimensions,p.native.boundary,0,0,cs::nativeRegionalServices(staged,p.native,geometry,a));};
  const auto d=staged.world.dimensions;
  auto inside=[&](cs::model::Cell q){return q.x>=0&&q.y>=0&&q.z>=0&&q.x<d.x&&q.y<d.y&&q.z<d.z;};
  bool found=false;
  for(unsigned id=0;id<staged.native.regions.size()&&!found;++id){
    if(!staged.native.regions[id].parameter)continue;
    const auto center=staged.native.regions[id].position;
    for(int dx=-2;dx<=2&&!found;++dx)for(int dy=-2;dy<=2&&!found;++dy){
      cs::model::Cell first{center.x+dx,center.y+dy,center.z};
      if(!inside(first)||!geometry.legal(a,first)||!geometry.ground(a,first)||region(first)!=int(id))continue;
      for(auto offset:std::array<cs::model::Cell,4>{{{4,0,0},{-4,0,0},{0,4,0},{0,-4,0}}}){
        cs::model::Cell second{first.x+offset.x,first.y+offset.y,first.z};
        if(!inside(second)||!geometry.legal(a,second)||!geometry.ground(a,second)||region(second)!=int(id))continue;
        if(staged.world.creatures.size()==3) {
          bool thirdFound=false;
          for(auto offset3:std::array<cs::model::Cell,8>{{{0,4,0},{0,-4,0},{4,4,0},{-4,4,0},{4,-4,0},{-4,-4,0},{8,0,0},{0,8,0}}}) {
            cs::model::Cell third{first.x+offset3.x,first.y+offset3.y,first.z};
            if((std::abs(third.x-second.x)<2 && std::abs(third.y-second.y)<2) ||
               !inside(third)||!geometry.legal(a,third)||!geometry.ground(a,third)||region(third)!=int(id))continue;
            staged.world.creatures[2].ai.position=third;thirdFound=true;break;
          }
          if(!thirdFound)continue;
        }
        staged.world.creatures[0].ai.position=first;staged.world.creatures[1].ai.position=second;
        for(auto &actor:staged.world.creatures){actor.region=int(id);actor.ai.home=actor.ai.position;actor.destination=actor.ai.position;staged.execution[actor.ai.slot].roamHome=actor.ai.position;}
        found=true;break;
      }
    }
  }
  if(!found)throw std::invalid_argument("crop has no admitted same-region planner encounter");
  cs::prepareNativeContinuation(staged,p.native);p.initial=std::move(staged);
}
void editTerrain(game::CreatureRuleSession &session, const Profile &p,
                 const std::vector<cs::NativeTerrainEdit> &edits) {
  auto state = session.world().state();
  auto c = cs::decode(state.systems);
  cs::editNativeTerrain(c, p.native, edits);
  state.systems = cs::encode(c);
  game::World world(0);
  world.restore(std::move(state));
  auto staged = game::CreatureRuleSession(std::move(world), runtime(p));
  session = std::move(staged);
}
unsigned addWorldObject(game::CreatureRuleSession &session, const Profile &p,
                        cs::NativeWorldObject object) {
  auto state = session.world().state();
  auto c = cs::decode(state.systems);
  const unsigned id = addWorldObject(c, std::move(object));
  state.systems = cs::encode(c);
  game::World world(0);
  world.restore(std::move(state));
  auto staged = game::CreatureRuleSession(std::move(world), runtime(p));
  session = std::move(staged);
  return id;
}
bool damageWorldObject(game::CreatureRuleSession &session, const Profile &p,
                       unsigned objectId, unsigned amount) {
  auto state = session.world().state();
  auto c = cs::decode(state.systems);
  const bool destroyed = damageWorldObject(c, objectId, amount);
  state.systems = cs::encode(c);
  game::World world(0);
  world.restore(std::move(state));
  auto staged = game::CreatureRuleSession(std::move(world), runtime(p));
  session = std::move(staged);
  return destroyed;
}
} // namespace mnm::encounter
