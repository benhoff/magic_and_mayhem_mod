#include "pe32_dual_owner_brain1_internal.hpp"
#include "../../game/simulation/pe32_ballistic_solver.hpp"
#include "../../game/simulation/pe32_blast_wave.hpp"
#include "../../game/simulation/pe32_los_raycast.hpp"
#include "../../game/simulation/pe32_spell_ai_offense.hpp"
#include "../../game/simulation/pe32_spell_ai_spatial.hpp"
#include "../../game/simulation/pe32_spell_ai_tasks.hpp"
#include "../../game/simulation/pe32_terrain_placement_intel.hpp"
#include "../../reconstruction/creature-ai/owner_campaign_numeric.hpp"
#include "../../reconstruction/creature-ai/owner_campaign_summon_score.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_owner_planner.hpp"
#include "../command-session/native_wizards.hpp"
#include "encounter_profile.hpp"
#include "encounter_projectiles.hpp"
#include "species.hpp"
#include "spell_catalog.hpp"
#include "strategic_ai_internal.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace mnm::encounter::brain1_detail {
namespace {

namespace m = cs::model;

bool actorLiving(const m::AutonomousCreature &a) {
  return a.ai.active && a.ai.health > 0u;
}

bool isWizardSpecies(unsigned kind) {
  return kind == 0u || kind == 24u || kind == 25u || kind == 26u;
}

const cs::NativeWizardController *findWizardController(const cs::Continuation &c,
                                                       unsigned actorSlot) {
  if (!c.native.wizards)
    return nullptr;
  for (const auto &ctrl : c.native.wizards->controllers) {
    if (ctrl.actor == actorSlot)
      return &ctrl;
  }
  return nullptr;
}

unsigned activeBrain0TaskKindForActor(const Pe32DualOwnerBrain &brain,
                                      unsigned actorSlot) {
  const auto &b0 = brain.brains[0];
  if (actorSlot >= b0.storage.sources.roots.size() ||
      !b0.storage.sources.roots[actorSlot][0].has_value())
    return 0u;
  unsigned r0 = *b0.storage.sources.roots[actorSlot][0];
  while (r0 < b0.storage.sources.graph.size() &&
         b0.storage.sources.graph[r0].parent) {
    r0 = *b0.storage.sources.graph[r0].parent;
  }
  if (const auto tit = b0.sourceTasks.find(r0); tit != b0.sourceTasks.end()) {
    if (const auto kit = b0.tasks.find(tit->second); kit != b0.tasks.end())
      return kit->second.kind;
  }
  return 0u;
}

unsigned activeBrain1TaskKindForRoot(const Pe32DualOwnerBrain &brain,
                                     unsigned root) {
  const auto &b1 = brain.brains[1];
  if (const auto tit = b1.sourceTasks.find(root); tit != b1.sourceTasks.end()) {
    if (const auto kit = b1.tasks.find(tit->second); kit != b1.tasks.end())
      return kit->second.kind;
  }
  return 0u;
}

int wizardHeightDelay(const cs::Continuation &c, unsigned actorSlot) {
  if (actorSlot >= c.world.creatures.size())
    return 12;
  const auto &ta = c.world.creatures[actorSlot];
  // Exact Chaos.exe 0x0045d7ba..0x0045d7fd:
  // ((CreatureDef+0x19c [aimZ] - finePosition.z + dims.z * 16) / 12) + 10.
  const int aimZ = ta.aimZ > 0 ? int(ta.aimZ) : int(ta.height) * 8;
  return int((std::uint32_t(aimZ) - std::uint32_t(ta.finePosition.z) +
              std::uint32_t(c.world.dimensions.z) * 16u) /
             12u) +
         10;
}

int standRotationPenalty(const cs::Continuation &c, const Profile &profile,
                         unsigned casterSlot) {
  const auto &a = c.world.creatures.at(casterSlot);
  if (a.ai.action != 2u)
    return 0;
  const int spd =
      (a.ai.type < profile.native.types.size() &&
       profile.native.types[a.ai.type].scalar.type_3c > 0)
          ? int(profile.native.types[a.ai.type].scalar.type_3c)
          : 720;
  return spd > 0 ? (4608 / spd) : 0;
}

unsigned flightTicksBetween(const cs::Continuation &c, m::Cell stand,
                            unsigned targetSlot, unsigned speed) {
  if (speed == 0u || targetSlot >= c.world.creatures.size())
    return 1u;
  const auto &tgt = c.world.creatures[targetSlot];
  const int spanX = std::max(1, c.world.dimensions.x * 32);
  const int spanY = std::max(1, c.world.dimensions.y * 32);
  const int dx = game::pe32TorusSignedDelta(
      stand.x * 32 + 16, tgt.finePosition.x + int(tgt.aimXY), spanX);
  const int dy = game::pe32TorusSignedDelta(
      stand.y * 32 + 16, tgt.finePosition.y + int(tgt.aimXY), spanY);
  const int dz = (stand.z * 16) - (tgt.finePosition.z + int(tgt.aimZ));
  const double dist = std::sqrt(double(dx * dx + dy * dy + dz * dz));
  return unsigned(dist / double(speed));
}

bool isActorOnPowerPoint(const cs::Continuation &c, unsigned actorSlot) {
  if (!c.native.wizards || actorSlot >= c.world.creatures.size())
    return false;
  const auto dims = c.world.dimensions;
  const std::uint16_t want = static_cast<std::uint16_t>(actorSlot + 1u);
  if (dims.x > 0 && dims.y > 0 && dims.z > 0 && !c.native.cells.empty()) {
    for (const auto &pt : c.native.wizards->strategic.powerPoints) {
      int x = pt.x % dims.x;
      if (x < 0)
        x += dims.x;
      int y = pt.y % dims.y;
      if (y < 0)
        y += dims.y;
      if (pt.z < 0 || pt.z >= dims.z)
        continue;
      const std::size_t idx =
          (std::size_t(pt.z) * std::size_t(dims.y) + std::size_t(y)) *
              std::size_t(dims.x) +
          std::size_t(x);
      if (idx < c.native.cells.size() && c.native.cells[idx].occupant == want)
        return true;
    }
    return false;
  }
  const auto &pos = c.world.creatures[actorSlot].ai.position;
  for (const auto &pt : c.native.wizards->strategic.powerPoints) {
    if (pos.x == pt.x && pos.y == pt.y && pos.z == pt.z)
      return true;
  }
  return false;
}

int initialStandGrantForKind(unsigned kind) noexcept {
  switch (kind) {
  case 38u: // Magic Sphere
    return 25;
  case 23u: // Earthbind
  case 24u: // Gorgon Stare
  case 25u: // Lure
  case 27u: // Subversion
  case 32u: // Pestilence
  case 36u: // Fireball
  case 45u: // Levitate
    return 100;
  default:
    return 50;
  }
}

struct StandSearchStepResult {
  bool found = false;
  bool paused = false;
  m::Cell stand{};
  int travelTicks = 0;
};

// Exact Chaos.exe 0x0042ed60 resumable multi-tick stand search.
StandSearchStepResult advanceStandSearch(
    Pe32DualOwnerBrain::Brain1SpellScanState &st, const cs::Continuation &c,
    const Profile &profile, unsigned spellId, unsigned targetSlot,
    m::Cell aimCell, bool requireClearShot, bool currentClearShot,
    unsigned minSelfSafetyRadius, int initialGrant, int &budget,
    m::RandomState &brainRng) {
  const auto &wizard = c.world.creatures.at(st.caster);
  const auto &sWiz = *c.native.wizards;
  const auto dims = c.world.dimensions;
  const unsigned rng =
      spellId < sWiz.spells.size()
          ? unsigned(std::max(1, sWiz.spells[spellId].range))
          : 8u;
  const bool wrapToroidal = profile.navigationSeal.empty() && dims.x > 0 && dims.y > 0;
  const bool requireThrowArc =
      sWiz.economy.originalRules && !requireClearShot &&
      spellId < profile.spellCfg.size() && profile.spellCfg[spellId].loaded &&
      profile.spellCfg[spellId].lofType == 6u && targetSlot != st.caster;

  auto hasClearThrowFrom = [&](m::Cell cell) -> bool {
    if (!requireThrowArc)
      return true;
    const std::optional<unsigned> tgtOpt =
        (!cs::spellTargetsGround(spellId) && targetSlot < c.world.creatures.size())
            ? std::optional<unsigned>(targetSlot)
            : std::nullopt;
    return hasClearBallisticThrowArc(c, profile, st.caster, aimCell, spellId,
                                     tgtOpt, 0, std::nullopt, cell);
  };

  auto checkCell = [&](m::Cell cell) -> bool {
    if (unsigned(m::creatureDistance(cell, aimCell, dims)) > rng * 2u)
      return false;
    if (minSelfSafetyRadius > 0u) {
      const bool tooClose =
          wrapToroidal
              ? strategic_detail::withinRadiusWrapped(cell, aimCell,
                                                      minSelfSafetyRadius, dims)
              : strategic_detail::withinRadius(cell, aimCell, minSelfSafetyRadius);
      if (tooClose)
        return false;
    }
    if (!requireClearShot)
      return hasClearThrowFrom(cell);
    if (cell == wizard.ai.position)
      return currentClearShot;
    const int dir =
        game::pe32AiCompassDirection8(aimCell.x - cell.x, aimCell.y - cell.y);
    const m::Cell muzzleOff =
        (spellId == 73u)
            ? sWiz.admission.muzzle.at(wizard.ai.type).at(unsigned(dir & 7))
            : profile.native.types.at(wizard.ai.type)
                  .muzzleOffsets.at(unsigned(dir & 7));
    const std::array<std::int32_t, 3> originSub{
        cell.x * 32 + int(wizard.aimXY) + muzzleOff.x,
        cell.y * 32 + int(wizard.aimXY) + muzzleOff.y,
        cell.z * 16 + int(wizard.aimZ) + muzzleOff.z};
    const bool ballistic = game::pe32IsBallisticCreatureSpell(spellId);
    return hasClearProjectileShotFrom(c, profile, st.caster, targetSlot,
                                      spellId, originSub, ballistic);
  };

  if (!st.standActive) {
    // Exact 0x0042ee59 fast start-cell check (0 expansions, 0 budget, 0 RNG).
    if (checkCell(wizard.ai.position))
      return {true, false, wizard.ai.position, 0};

    // Exact Chaos.exe 0x0042ed60: does not pre-reject on behavior==3 or a
    // heuristic distance cap before starting the resumable Dijkstra stand search.
    if (initialGrant <= 0)
      return {false, false, {}, 0};
    if (budget <= 0)
      return {false, true, {}, 0};
    st.standState.reset();
    st.standActive = true;
    st.standGrantRemaining = initialGrant;
  }

  if (budget <= 0)
    return {false, true, {}, 0};

  const int grant = std::min(budget, st.standGrantRemaining);
  if (grant <= 0) {
    st.standActive = false;
    st.standState.reset();
    return {false, false, {}, 0};
  }

  const int motionSpeed =
      (wizard.ai.type < profile.native.types.size() &&
       profile.native.types[wizard.ai.type].scalar.type_3c > 0)
          ? int(profile.native.types[wizard.ai.type].scalar.type_3c)
          : 720;

  game::Pe32AiStandSearchInput sin;
  sin.start = {wizard.ai.position.x, wizard.ai.position.y, wizard.ai.position.z};
  sin.mapWidth = dims.x;
  sin.mapHeight = dims.y;
  sin.mapDepth = dims.z;
  sin.maxExpansions = grant;
  // Exact Chaos.exe 0x0042ed60: pure Dijkstra bounded only by expansion budget
  // (no artificial 5-tile radius cap) and toroidal wrap on unsealed maps.
  sin.maxRadiusTiles = std::max({dims.x, dims.y, dims.z, 64});
  sin.motionSpeed = motionSpeed;
  sin.wrapXY = wrapToroidal;

  cs::NativeCreatureGeometry geom(const_cast<cs::Continuation &>(c),
                                  profile.native);
  auto canCastFrom = [&](game::Pe32AiGridCell cand) -> bool {
    return checkCell(m::Cell{cand.x, cand.y, cand.z});
  };
  auto expandNeighbors = [&](game::Pe32AiGridCell from,
                             std::vector<game::Pe32AiStandNeighbor> &out) {
    // Exact Chaos.exe 0x004ebf0f..0x004ebf6e (0x005e178c 26-neighbor table):
    // allows full vertical range [0, dims.z) and wraps XY toroidally on unsealed maps.
    constexpr int kDirs[8][3] = {
        {0, -1, 10}, {1, -1, 14}, {1, 0, 10},  {1, 1, 14},
        {0, 1, 10},  {-1, 1, 14}, {-1, 0, 10}, {-1, -1, 14}};
    const m::Cell fromCell{from.x, from.y, from.z};
    for (int dz : {0, 1, -1}) {
      const int nz = from.z + dz;
      if (nz < 0 || nz >= dims.z)
        continue;
      if (dz != 0) {
        const m::Cell q{from.x, from.y, nz};
        unsigned cat = 0u;
        if (geom.move(wizard, fromCell, q, cat))
          out.push_back({{from.x, from.y, nz}, 10});
      }
      for (const auto &d : kDirs) {
        int nx = from.x + d[0];
        int ny = from.y + d[1];
        if (wrapToroidal && dims.x > 0 && dims.y > 0) {
          nx = ((nx % dims.x) + dims.x) % dims.x;
          ny = ((ny % dims.y) + dims.y) % dims.y;
        } else if (nx < 0 || nx >= dims.x || ny < 0 || ny >= dims.y) {
          continue;
        }
        const m::Cell q{nx, ny, nz};
        unsigned cat = 0u;
        if (geom.move(wizard, fromCell, q, cat))
          out.push_back({{nx, ny, nz}, d[2]});
      }
    }
  };

  std::int32_t slice = grant;
  const auto res = game::pe32AiAdvanceSpellCastStand(
      st.standState, sin, slice, canCastFrom, expandNeighbors,
      [&]() { return m::nextRandom(brainRng); });
  const int spent = std::max(0, grant - int(slice));
  budget -= spent;
  st.standGrantRemaining = std::max(0, st.standGrantRemaining - spent);

  if (res.paused && budget <= 0 && st.standGrantRemaining > 0)
    return {false, true, {}, 0};

  st.standActive = false;
  st.standState.reset();
  if (!res.found)
    return {false, false, {}, 0};
  return {true, false, m::Cell{res.stand.x, res.stand.y, res.stand.z},
          res.travelTicks};
}

void resetStandSearch(Pe32DualOwnerBrain::Brain1SpellScanState &st) {
  st.standActive = false;
  st.standGrantRemaining = 0;
  st.standState.reset();
}

void restoreSavedOrder(Pe32DualOwnerBrain::InstalledTask::Brain1SpellTask &bt,
                       cs::Continuation &c,
                       m::OwnedCreatureCommands &commands) {
  if (!bt.hasSavedOrder)
    return;
  bt.hasSavedOrder = false;
  const unsigned caster = bt.plan.caster;
  if (caster >= c.world.creatures.size() || !actorLiving(c.world.creatures[caster]))
    return;
  auto &wiz = c.world.creatures[caster];
  if (bt.savedBehavior == 1u) {
    commands.reset(wiz);
  } else if (bt.savedBehavior == 2u && !(wiz.ai.position == bt.savedDestination)) {
    commands.move(wiz, bt.savedDestination);
  } else if (bt.savedBehavior == 3u && bt.savedTarget >= 0 &&
             std::size_t(bt.savedTarget) < c.world.creatures.size() &&
             actorLiving(c.world.creatures[std::size_t(bt.savedTarget)])) {
    commands.target(wiz, bt.savedTarget);
  }
}

std::vector<game::Pe32AiUnitCluster> buildClustersForSlots(
    const cs::Continuation &c, const Profile &profile,
    const std::vector<unsigned> &slots, bool useMissingHpWeight) {
  std::vector<game::Pe32AiClusterUnit> units;
  units.reserve(slots.size());
  for (unsigned sid : slots) {
    const auto &a = c.world.creatures[sid];
    int weight = int(std::max(1u, a.ai.health));
    if (useMissingHpWeight) {
      const auto &maint = c.maintenance.at(sid);
      weight = int(a.ai.maximumHealth > a.ai.health
                       ? (a.ai.maximumHealth - a.ai.health)
                       : 0u) +
               ((maint.status8d5 > 0u || maint.status114 > 0u) ? 40 : 0);
      weight = std::max(1, weight);
    }
    const bool flier = a.flag104 != 0u || a.ai.flying != 0u ||
                       (a.ai.type < profile.native.types.size() &&
                        profile.native.types[a.ai.type].canFly);
    const int reg =
        (a.region >= 0 && std::size_t(a.region) < c.native.regions.size())
            ? a.region
            : -1;
    units.push_back(
        {sid, a.ai.position.x, a.ai.position.y, a.ai.position.z, flier, weight, reg});
  }
  return strategic_detail::clusterOwnerUnitsLive(c, profile, units);
}

game::Pe32AiCreatureMetrics buildSpeciesCandidateMetrics(const LoadedSpecies &sp,
                                                         bool forceUndead) {
  game::Pe32AiCreatureMetrics out;
  out.species = sp.type;
  out.health = int(sp.maximumHealth);
  out.maxSpeed = std::max(
      0, sp.nativeType.scalar.type_3c > 0
             ? int(sp.nativeType.scalar.type_3c)
             : std::max(0, sp.nativeType.routeCostFactor));
  out.magicResist = int(sp.magicResist);
  out.intelligence = int(sp.intelligence);
  out.bravery = sp.bravery;
  out.isUndead = forceUndead || sp.isUndead;
  out.canFly = sp.canFly;
  out.isWizard = false;
  out.hthRow = sp.hth;
  out.lrcRow = sp.lrc;
  return out;
}

bool spyEyeClearSightLine(const cs::Continuation &c, const Profile &profile,
                          m::Cell a, m::Cell b, std::int32_t maxSubRange) {
  const auto dims = c.world.dimensions;
  const bool wrapToroidal = profile.navigationSeal.empty();
  auto wrapAxis = [&](int vCoord, int span) -> int {
    if (!wrapToroidal || span <= 0)
      return vCoord;
    int r = vCoord % span;
    return r < 0 ? r + span : r;
  };
  auto isVoxelSolid = [&](std::int32_t tx, std::int32_t ty, std::int32_t tz,
                          std::int32_t vx, std::int32_t vy,
                          std::int32_t vz) -> bool {
    const int wx = wrapAxis(tx, dims.x);
    const int wy = wrapAxis(ty, dims.y);
    if (tz < 0 || tz >= dims.z || wx < 0 || wx >= dims.x || wy < 0 ||
        wy >= dims.y)
      return true;
    const std::size_t idx =
        (std::size_t(tz) * std::size_t(dims.y) + std::size_t(wy)) *
            std::size_t(dims.x) +
        std::size_t(wx);
    if (idx >= c.native.cells.size())
      return true;
    const unsigned kind = c.native.cells[idx].kind;
    if (kind == 0u || kind >= profile.native.terrain.size())
      return false;
    const auto byteVal = std::to_integer<std::uint8_t>(
        profile.native.terrain[kind].unknown_00[std::size_t(vy + vz * 8)]);
    return (byteVal & static_cast<std::uint8_t>(1u << vx)) != 0u;
  };
  const game::Pe32IntVec3 subStart{a.x * 32 + 16, a.y * 32 + 16, a.z * 16 + 8};
  const game::Pe32IntVec3 subEnd{b.x * 32 + 16, b.y * 32 + 16, b.z * 16 + 8};
  return game::pe32TraceLineOfSightQuarterSub(
      subStart, subEnd, maxSubRange, dims.x, dims.y, isVoxelSolid, {},
      wrapToroidal);
}

bool cellSolidForEye(const cs::Continuation &c, const Profile &profile, int x,
                     int y, int z) {
  const auto dims = c.world.dimensions;
  const bool wrapToroidal = profile.navigationSeal.empty();
  int wx = x, wy = y;
  if (wrapToroidal && dims.x > 0 && dims.y > 0) {
    wx = ((wx % dims.x) + dims.x) % dims.x;
    wy = ((wy % dims.y) + dims.y) % dims.y;
  }
  if (wx < 0 || wx >= dims.x || wy < 0 || wy >= dims.y || z < 0 || z >= dims.z)
    return true;
  const std::size_t idx =
      (std::size_t(z) * std::size_t(dims.y) + std::size_t(wy)) *
          std::size_t(dims.x) +
      std::size_t(wx);
  if (idx >= c.native.cells.size())
    return true;
  const unsigned t = c.native.cells[idx].kind;
  if (t == 0u || t >= profile.native.terrain.size())
    return false;
  return profile.native.terrain[t].classification_94 != 0;
}

std::vector<m::Cell> collectGraveyardCellsInRange(const cs::Continuation &c,
                                                  const Profile &profile,
                                                  m::Cell origin,
                                                  int searchRange) {
  std::vector<m::Cell> out;
  const auto dims = c.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return out;
  const auto &terrain = profile.native.terrain;
  bool anyGraveDef = false;
  for (std::size_t k = 1u; k < terrain.size(); ++k) {
    if ((terrain[k].flags_b0 & game::kPe32TerrainFlagGraveyard) != 0u) {
      anyGraveDef = true;
      break;
    }
  }
  if (!anyGraveDef)
    return out;
  const bool wrapToroidal = profile.navigationSeal.empty();
  const int r = std::max(1, searchRange);
  for (int dy = -r; dy <= r && out.size() < 100u; ++dy) {
    for (int dx = -r; dx <= r && out.size() < 100u; ++dx) {
      if (dx * dx + dy * dy > r * r)
        continue;
      int x = origin.x + dx;
      int y = origin.y + dy;
      if (wrapToroidal) {
        x = ((x % dims.x) + dims.x) % dims.x;
        y = ((y % dims.y) + dims.y) % dims.y;
      } else if (x < 0 || x >= dims.x || y < 0 || y >= dims.y) {
        continue;
      }
      for (int z = 0; z < dims.z && out.size() < 100u; ++z) {
        const std::size_t idx =
            (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) *
                std::size_t(dims.x) +
            std::size_t(x);
        if (idx >= c.native.cells.size())
          continue;
        const std::uint16_t k = c.native.cells[idx].kind;
        if (k != 0u && k < terrain.size() &&
            (terrain[k].flags_b0 & game::kPe32TerrainFlagGraveyard) != 0u) {
          out.push_back(m::Cell{x, y, z});
        }
      }
    }
  }
  return out;
}

game::Pe32AiAllyBuffInput makeAllyBuffInput(
    strategic_detail::WizardTacticalContext &ctx, const cs::Continuation &c,
    const Pe32DualOwnerBrain &brain, unsigned casterId, unsigned targetId,
    unsigned spellId, unsigned castDist, int delayTicks,
    const std::vector<game::Pe32AiCreatureMetrics> &areaAllies,
    const std::vector<game::Pe32AiCreatureMetrics> &areaEnemies) {
  const auto &sWiz = *c.native.wizards;
  const auto &a = c.world.creatures.at(targetId);
  const auto &am = c.maintenance.at(targetId);
  const auto &ae = c.execution.at(targetId);
  game::Pe32AiAllyBuffInput bi;
  bi.target = ctx.metricsOf(targetId);
  bi.targetIsCaster = (targetId == casterId);
  bi.regionalDanger = ctx.dangerForActor(a);
  bi.threats = ctx.threatsForAlly(targetId, 6u);
  bi.areaAllies = areaAllies;
  bi.areaEnemies = areaEnemies;
  const double ironDur =
      (sWiz.spells.size() > 74u && sWiz.spells[74].duration > 0)
          ? double(sWiz.spells[74].duration)
          : 0.0;
  const double hasteDur =
      (sWiz.spells.size() > 82u && sWiz.spells[82].duration > 0)
          ? double(sWiz.spells[82].duration)
          : 0.0;
  bi.defenseRemainingRatio =
      ae.mitigation90 > 0u
          ? (ironDur > 0.0 ? std::clamp(double(ae.mitigation90) / ironDur, 0.0, 1.0)
                           : 0.5)
          : 0.0;
  bi.secondaryRemainingRatio =
      am.status778 > 0u
          ? (hasteDur > 0.0 ? std::clamp(double(am.status778) / hasteDur, 0.0, 1.0)
                            : 0.5)
          : 0.0;
  bi.attackTaskActive = (activeBrain0TaskKindForActor(brain, casterId) == 6u);
  bi.ctx = ctx.groupCtx;
  bi.cast = ctx.makeCastCommon(spellId, castDist, delayTicks);
  return bi;
}

} // namespace

bool isBrain1SpellKind(unsigned kind) noexcept {
  return kind >= 16u && kind <= 58u;
}

unsigned spellIdForBrain1Kind(unsigned kind) noexcept {
  switch (kind) {
  case 16u: return 22u; // Spying Eye
  case 17u: return 33u; // Gooey Blob
  case 18u: return 34u; // Meteor Shower
  case 19u: return 35u; // Tangle Vine
  case 20u: return 38u; // Bury
  case 21u: return 41u; // Cure
  case 22u: return 43u; // Disenchant
  case 23u: return 44u; // Earthbind
  case 24u: return 46u; // Gorgon Stare
  case 25u: return 50u; // Lure
  case 26u: return 52u; // Raise Dead
  case 27u: return 54u; // Subversion
  case 28u: return 55u; // Teleport
  case 29u: return 58u; // Fire
  case 30u: return 60u; // Unsummon
  case 31u: return 62u; // Super Fireball
  case 32u: return 65u; // Pestilence
  case 33u: return 68u; // Sloth
  case 34u: return 69u; // Totem of Life
  case 35u: return 70u; // Guardian
  case 36u: return 71u; // Fireball
  case 37u: return 72u; // Lightning
  case 38u: return 73u; // Magic Sphere
  case 39u: return 74u; // Iron Skin
  case 40u: return 75u; // Tornado
  case 41u: return 76u; // Terror
  case 42u: return 77u; // Magic Mist
  case 43u: return 78u; // Scythian Bow
  case 44u: return 79u; // Lucifer's Farewell
  case 45u: return 80u; // Levitate
  case 46u: return 81u; // Judgement
  case 47u: return 83u; // Excalibur
  case 48u: return 84u; // Ornithopter
  case 49u: return 87u; // Chain Lightning
  case 50u: return 88u; // Storm Lightning
  case 51u: return 85u; // Invisibility
  case 52u: return 42u; // Blood Lust
  case 53u: return 82u; // Self Haste
  case 54u: return 82u; // Group Haste
  case 55u: return 91u; // Totem of Fear
  case 56u: return 92u; // Lorelei
  case 57u: return 86u; // Illusion
  default: return 0u;   // Kind 15 (multi-summon), Kind 58 (script cast), Kind 59 (mana reserve)
  }
}

void prepareBrain1Spell(Pe32DualOwnerBrain::Brain1SpellScanState &st,
                        unsigned kind, const cs::Continuation &c,
                        const Profile &profile, const Pe32DualOwnerBrain &brain,
                        int brainId, unsigned root, int tick,
                        const m::CampaignTaskSource &src,
                        const Pe32DualBrainCastCallbacks *castCallbacks) {
  st = {};
  if (brainId != 1 || !isBrain1SpellKind(kind) || src.hasParent ||
      !src.actor || !c.native.wizards || !castCallbacks || !castCallbacks->wait)
    return;

  const unsigned casterId = *src.actor;
  if (casterId >= c.world.creatures.size())
    return;
  const auto &caster = c.world.creatures[casterId];
  if (!actorLiving(caster) || !isWizardSpecies(caster.ai.kind) ||
      caster.block7c != 0u || caster.ai.owner < 0 || caster.ai.owner >= 8)
    return;
  const unsigned owner = unsigned(caster.ai.owner);
  const auto *ctrl = findWizardController(c, casterId);
  if (!ctrl)
    return;
  const auto &sWiz = *c.native.wizards;

  // Kind 58 (Script Cast) does NOT require a fixed spell ID or non-summonRestricted.
  if (kind == 58u) {
    if (!brain.scriptCastBridge || !brain.scriptCastBridge->candidates)
      return;
    if (activeBrain1TaskKindForRoot(brain, root) == 58u)
      return;
    auto reqs = brain.scriptCastBridge->candidates(c, casterId);
    if (reqs.empty())
      return;
    st.kind = 58u;
    st.caster = casterId;
    st.owner = owner;
    st.deadline = tick + 30;
    st.scriptRequests = std::move(reqs);
    st.eligible = true;
    return;
  }

  if (src.summonRestricted)
    return;

  const unsigned spellId = spellIdForBrain1Kind(kind);
  if (spellId == 0u || spellId >= ctrl->learned.size() || !ctrl->learned[spellId])
    return;

  const int waitTicks = castCallbacks->wait(casterId, spellId, 1u);
  if (waitTicks < 0 || waitTicks == std::numeric_limits<int>::max())
    return;

  st.kind = kind;
  st.spellId = spellId;
  st.caster = casterId;
  st.owner = owner;
  st.wait = waitTicks;
  st.deadline = tick + 30;

  const auto dims = c.world.dimensions;
  const bool wrapToroidal = profile.navigationSeal.empty();
  const int spellRange =
      (spellId < sWiz.spells.size() && sWiz.spells[spellId].range > 0)
          ? sWiz.spells[spellId].range
          : 8;
  // Exact Chaos.exe 0x0040ff50 -> 0x00419920 -> 0x0040a6b0 (areaInRange):
  // ((dx*32)^2 + (dy*32)^2 + (dz*16)^2) >> 10 <= range^2.
  auto inSpellRange = [&](m::Cell pt) -> bool {
    const int dx = (wrapToroidal
                        ? game::pe32TorusSignedDelta(caster.ai.position.x, pt.x, dims.x)
                        : (pt.x - caster.ai.position.x)) *
                   32;
    const int dy = (wrapToroidal
                        ? game::pe32TorusSignedDelta(caster.ai.position.y, pt.y, dims.y)
                        : (pt.y - caster.ai.position.y)) *
                   32;
    const int dz = (pt.z - caster.ai.position.z) * 16;
    const std::uint32_t distSq =
        (std::uint32_t(dx * dx) + std::uint32_t(dy * dy) + std::uint32_t(dz * dz)) >>
        10u;
    return int(distSq) <= spellRange * spellRange;
  };
  const unsigned summonCap =
      ctrl->spellbook.enabled ? ctrl->spellbook.controlLimit : 4u;
  unsigned ownedCombat = 0u;
  std::vector<unsigned> ownedAllies;
  std::vector<unsigned> alliedAll;
  std::vector<unsigned> visibleEnemies;
  for (const auto &cr : c.world.creatures) {
    if (!actorLiving(cr) || cr.ai.owner < 0 || cr.ai.owner >= 8)
      continue;
    const unsigned co = unsigned(cr.ai.owner);
    if (co == owner) {
      ownedAllies.push_back(cr.ai.slot);
      alliedAll.push_back(cr.ai.slot);
      if (isCombatCreature(cr.ai.type))
        ++ownedCombat;
    } else if (c.world.relation[owner][co] != 0u) {
      if (cr.ai.visible[owner] > 0 && cr.ai.type != 27u)
        alliedAll.push_back(cr.ai.slot);
    } else if (cr.ai.visible[owner] > 0 && cr.ai.type != 27u) {
      visibleEnemies.push_back(cr.ai.slot);
    }
  }

  auto collectHostileTotems = [&]() {
    for (std::size_t ei = 0u; ei < sWiz.effects.size(); ++ei) {
      const auto &ef = sWiz.effects[ei];
      if (!ef.active || !ef.extended || (ef.spell != 69u && ef.spell != 70u))
        continue;
      if (!strategic_detail::isAllied(c, int(owner), int(ef.extended->owner)))
        st.effectIndices.push_back(unsigned(ei));
    }
  };

  switch (kind) {
  case 16u: { // Spying Eye (spell 22)
    if (profile.dynamicSpecies.count(22u) == 0u)
      return;
    bool hasFreeSlot = false;
    for (const auto &member : c.world.creatures) {
      if (cs::nativeWorldSummonAvailable(c, member.ai.slot)) {
        hasFreeSlot = true;
        break;
      }
    }
    if (!hasFreeSlot)
      return;
    std::int32_t existingEyes = 0, otherOwned = 0;
    for (unsigned aid : ownedAllies) {
      if (c.world.creatures[aid].ai.type == 22u)
        ++existingEyes;
      else
        ++otherOwned;
    }
    if (!game::pe32AiSpyingEyeAdmits(std::int32_t(ownedCombat),
                                     std::int32_t(summonCap), existingEyes,
                                     otherOwned))
      return;
    // Exact 0x004536ad: reject if any hostile already in unobstructed sight.
    const std::int32_t casterSightTiles =
        strategic_detail::pe32SpeciesViewRange(c, profile, caster.ai.type, 12);
    const std::int32_t casterSightSub = std::max<std::int32_t>(32, casterSightTiles * 32);
    const m::Cell wizTop{
        caster.ai.position.x, caster.ai.position.y,
        std::min(dims.z - 1,
                 caster.ai.position.z + std::max(1, int(caster.height)) - 1)};
    for (unsigned eid : visibleEnemies) {
      const auto &e = c.world.creatures[eid];
      const m::Cell eTop{
          e.ai.position.x, e.ai.position.y,
          std::min(dims.z - 1,
                   e.ai.position.z + std::max(1, int(e.height)) - 1)};
      if (spyEyeClearSightLine(c, profile, wizTop, eTop, casterSightSub))
        return;
    }
    const int eyeRange =
        22u < sWiz.spells.size() ? std::max(1, sWiz.spells[22u].range) : 8;
    const int stride = std::max(1, (eyeRange * 2) / 5);
    for (int ox = -eyeRange; ox <= eyeRange; ox += stride) {
      for (int oy = -eyeRange; oy <= eyeRange; oy += stride) {
        if (ox == 0 && oy == 0)
          continue;
        int cx = caster.ai.position.x + ox;
        int cy = caster.ai.position.y + oy;
        if (wrapToroidal && dims.x > 0 && dims.y > 0) {
          cx = ((cx % dims.x) + dims.x) % dims.x;
          cy = ((cy % dims.y) + dims.y) % dims.y;
        } else if (cx < 1 || cx >= dims.x - 1 || cy < 1 || cy >= dims.y - 1) {
          continue;
        }
        int groundZ = -1;
        for (int z = 1; z < dims.z - 1; ++z) {
          if (!cellSolidForEye(c, profile, cx, cy, z) &&
              cellSolidForEye(c, profile, cx, cy, z - 1)) {
            groundZ = z;
            break;
          }
        }
        if (groundZ < 0)
          continue;
        const m::Cell aim{cx, cy, groundZ};
        if (unsigned(m::creatureDistance(caster.ai.position, aim, dims)) <=
            unsigned(eyeRange) * 2u) {
          st.cells.push_back(aim);
        }
      }
    }
    st.eligible = !st.cells.empty();
    return;
  }

  case 17u:   // Gooey Blob (33)
  case 19u: { // Tangle Vine (35)
    if (visibleEnemies.empty())
      return;
    if (kind == 19u) {
      // Exact owner_campaign_entangling.cpp:159: Tangle Vine skips when pressured.
      bool pressured = caster.ai.engaged != 0u;
      for (unsigned eid : visibleEnemies) {
        const unsigned d =
            wrapToroidal
                ? strategic_detail::cellChebyshevWrapped(
                      caster.ai.position, c.world.creatures[eid].ai.position, dims)
                : strategic_detail::cellChebyshev(
                      caster.ai.position, c.world.creatures[eid].ai.position);
        if (d <= 6u) {
          pressured = true;
          break;
        }
      }
      if (pressured)
        return;
    }
    st.clusters = buildClustersForSlots(c, profile, visibleEnemies, false);
    st.eligible = !st.clusters.empty();
    return;
  }

  case 18u:   // Meteor Shower (34)
  case 50u: { // Storm Lightning (88)
    collectHostileTotems();
    if (!visibleEnemies.empty())
      st.clusters = buildClustersForSlots(c, profile, visibleEnemies, false);
    st.eligible = !st.effectIndices.empty() || !st.clusters.empty();
    return;
  }

  case 20u: { // Bury (38) — exact 0x0040ff50 nearbyOpponents(range)
    for (unsigned eid : visibleEnemies) {
      const auto &e = c.world.creatures[eid];
      const bool undead =
          (e.ai.physical != 0u) ||
          (e.ai.type < profile.native.types.size() &&
           profile.native.types[e.ai.type].isUndead);
      if (undead && e.block723 == 0u && inSpellRange(e.ai.position))
        st.targets.push_back(eid);
    }
    st.eligible = !st.targets.empty();
    return;
  }

  case 21u: // Cure (41)
  case 39u: // Iron Skin (74)
  case 43u: // Scythian Bow (78)
  case 47u: // Excalibur (83)
  case 48u: // Ornithopter (84)
  case 51u: // Invisibility (85)
  case 52u: { // Blood Lust (42)
    st.targets = ctrl->canCastOnAllies ? alliedAll : ownedAllies;
    st.eligible = !st.targets.empty();
    return;
  }

  case 44u: { // Lucifer's Farewell (79)
    if (visibleEnemies.empty())
      return;
    for (unsigned aid : ownedAllies) {
      if (!isWizardSpecies(c.world.creatures[aid].ai.kind))
        st.targets.push_back(aid);
    }
    st.eligible = !st.targets.empty();
    return;
  }

  case 22u: { // Disenchant (43) — exact 0x0040ff50 nearbyOpponents(range)
    for (std::size_t ei = 0u; ei < sWiz.effects.size(); ++ei) {
      const auto &ef = sWiz.effects[ei];
      if (!ef.active || !ef.extended ||
          strategic_detail::isAllied(c, int(owner), int(ef.extended->owner)))
        continue;
      if ((ef.extended->kind == cs::NativeExtendedEffectKind::totem ||
           ef.extended->kind == cs::NativeExtendedEffectKind::persistentZone ||
           ef.extended->kind == cs::NativeExtendedEffectKind::bombardment) &&
          inSpellRange(ef.extended->aim)) {
        st.effectIndices.push_back(unsigned(ei));
      }
    }
    for (unsigned eid : visibleEnemies) {
      const auto &em = c.maintenance.at(eid);
      const auto &ee = c.execution.at(eid);
      const auto &e = c.world.creatures[eid];
      if (!inSpellRange(e.ai.position))
        continue;
      if (ee.mitigation90 > 0u || em.timer94 > 0u || em.status778 > 0u ||
          em.lifespan > 0 || e.specialVision > 0u ||
          strategic_detail::pe32OverlayMode(e, em) != 0u) {
        st.targets.push_back(eid);
      }
    }
    st.eligible = !st.effectIndices.empty() || !st.targets.empty();
    return;
  }

  case 23u: { // Earthbind (44)
    for (unsigned eid : visibleEnemies) {
      const auto &e = c.world.creatures[eid];
      const auto &em = c.maintenance.at(eid);
      if ((e.flag104 != 0u || e.ai.flying != 0u || em.status819 > 0u) &&
          inSpellRange(e.ai.position))
        st.targets.push_back(eid);
    }
    st.eligible = !st.targets.empty();
    return;
  }

  case 24u: // Gorgon Stare (46)
  case 25u: // Lure (50)
  case 45u: // Levitate (80)
  case 46u: { // Judgement (81)
    for (unsigned eid : visibleEnemies) {
      const auto &e = c.world.creatures[eid];
      if (!isWizardSpecies(e.ai.kind) && inSpellRange(e.ai.position))
        st.targets.push_back(eid);
    }
    st.eligible = !st.targets.empty();
    return;
  }

  case 27u: { // Subversion (54)
    if (ownedCombat >= summonCap)
      return;
    for (unsigned eid : visibleEnemies) {
      const auto &e = c.world.creatures[eid];
      if (!isWizardSpecies(e.ai.kind) && inSpellRange(e.ai.position))
        st.targets.push_back(eid);
    }
    st.eligible = !st.targets.empty();
    return;
  }

  case 26u: { // Raise Dead (52)
    if (ownedCombat >= summonCap)
      return;
    bool hasFreeSlot = false;
    for (const auto &member : c.world.creatures) {
      if (cs::nativeWorldSummonAvailable(c, member.ai.slot)) {
        hasFreeSlot = true;
        break;
      }
    }
    if (!hasFreeSlot)
      return;
    const unsigned rdRange =
        52u < sWiz.spells.size() ? unsigned(std::max(1, sWiz.spells[52u].range)) : 8u;
    if (const auto corpse =
            findNearestRegisteredCorpse(c, caster.ai.position, rdRange)) {
      st.cells.push_back(*corpse);
      st.phase = 0u; // phase 0 = corpse cells, phase 1 = graveyard sites
    }
    auto graves = collectGraveyardCellsInRange(c, profile, caster.ai.position,
                                               std::max(1, int(rdRange / 2u)));
    if (st.cells.empty() && graves.empty())
      return;
    // Encode corpse count in eyeProbes so next() knows which prefix are corpses.
    st.eyeProbes = int(st.cells.size());
    st.cells.insert(st.cells.end(), graves.begin(), graves.end());
    st.eligible = !st.cells.empty();
    return;
  }

  case 28u: { // Teleport (55)
    // Exact Chaos.exe 0x00451056: GetOrder() must strictly be 2 (Move).
    if (caster.ai.action == 9u || caster.ai.action == 10u)
      return;
    if (caster.ai.behavior != 2u || caster.destination == caster.ai.position)
      return;
    m::Cell dest = caster.destination;
    if (!adjustTeleportDestination(c, profile, casterId, dest))
      return;
    const unsigned rng55 =
        55u < sWiz.spells.size() ? unsigned(std::max(1, sWiz.spells[55u].range)) : 12u;
    if (unsigned(m::creatureDistance(caster.ai.position, dest, dims)) > rng55 * 2u)
      return;
    st.cells.push_back(dest);
    st.eligible = true;
    return;
  }

  case 29u:   // Fire (58)
  case 33u:   // Sloth (68)
  case 36u:   // Fireball (71)
  case 38u:   // Magic Sphere (73)
  case 40u:   // Tornado (75)
  case 41u:   // Terror (76)
  case 42u:   // Magic Mist (77)
  case 49u: { // Chain Lightning (87)
    for (unsigned eid : visibleEnemies) {
      if (inSpellRange(c.world.creatures[eid].ai.position))
        st.targets.push_back(eid);
    }
    st.eligible = !st.targets.empty();
    return;
  }

  case 30u: { // Unsummon (60)
    const int halfMax = int(ctrl->maximumMana) / 2;
    if (halfMax <= 0)
      return;
    const unsigned manaNow =
        casterId < sWiz.admission.resource.size()
            ? (sWiz.admission.resource[casterId] >> 8u)
            : 0u;
    if (int(manaNow) >= halfMax)
      return;
    for (unsigned aid : ownedAllies) {
      if (aid != casterId && !isWizardSpecies(c.world.creatures[aid].ai.kind))
        st.targets.push_back(aid);
    }
    st.eligible = !st.targets.empty();
    return;
  }

  case 31u:   // Super Fireball (62)
  case 37u: { // Lightning (72)
    collectHostileTotems();
    for (unsigned eid : visibleEnemies) {
      if (inSpellRange(c.world.creatures[eid].ai.position))
        st.targets.push_back(eid);
    }
    st.eligible = !st.effectIndices.empty() || !st.targets.empty();
    return;
  }

  case 32u: { // Pestilence (65)
    for (unsigned eid : visibleEnemies) {
      const auto &e = c.world.creatures[eid];
      const bool undead =
          (e.ai.physical != 0u) ||
          (e.ai.type < profile.native.types.size() &&
           profile.native.types[e.ai.type].isUndead);
      if (!undead && inSpellRange(e.ai.position))
        st.targets.push_back(eid);
    }
    st.eligible = !st.targets.empty();
    return;
  }

  case 34u: { // Totem of Life (69) — owned observations only (owner_campaign_summon_effects.cpp)
    if (ownedAllies.empty())
      return;
    st.clusters = buildClustersForSlots(c, profile, ownedAllies, true);
    st.eligible = !st.clusters.empty();
    return;
  }

  case 35u:   // Guardian (70) — regional (hostile) then owned clusters
  case 55u: { // Totem of Fear (91) — regional (hostile) then owned clusters
    if (!visibleEnemies.empty()) {
      auto enemyCl = buildClustersForSlots(c, profile, visibleEnemies, false);
      st.eyeProbes = int(enemyCl.size()); // prefix count of regional clusters
      st.clusters = std::move(enemyCl);
    }
    // Exact Chaos.exe owner_campaign_summon_effects.cpp:195-204:
    // Guardian (35) and Totem of Fear (55) scan regional observations AND
    // owned observations independently (owned clusters do not require visible enemies).
    if (!ownedAllies.empty()) {
      auto allyCl = buildClustersForSlots(c, profile, ownedAllies, false);
      st.clusters.insert(st.clusters.end(), allyCl.begin(), allyCl.end());
    }
    st.eligible = !st.clusters.empty();
    return;
  }

  case 56u: { // Lorelei (92) — hostile clusters only
    if (visibleEnemies.empty())
      return;
    st.clusters = buildClustersForSlots(c, profile, visibleEnemies, false);
    st.eligible = !st.clusters.empty();
    return;
  }

  case 53u: { // Self Haste (82)
    // Exact Chaos.exe 0x0045d432..0x0045d43c: GetOrder() must strictly be 2 (Move).
    if (c.maintenance.at(casterId).status778 != 0u)
      return;
    if (caster.ai.behavior != 2u || caster.destination == caster.ai.position)
      return;
    st.targets.push_back(casterId);
    st.eligible = true;
    return;
  }

  case 54u: { // Group Haste (82) — root groups from Brain 0 storage
    const auto &b0 = brain.brains[0];
    for (unsigned nid : b0.storage.manager.nodes) {
      if (nid >= b0.storage.sources.graph.size() ||
          b0.storage.sources.graph[nid].parent.has_value())
        continue;
      const auto mem = m::ownerSourceMembers(b0.storage.sources.graph, nid, 3);
      if (mem.empty())
        continue;
      if (c.world.creatures.at(mem.front()).ai.owner != int(owner))
        continue;
      st.groups.push_back(mem);
    }
    st.eligible = !st.groups.empty();
    return;
  }

  case 57u: { // Illusion (86) — Exact Chaos.exe 0x00461920..0x00461bff
    if (ownedCombat + 2u >= summonCap)
      return;
    unsigned wizIllusions = 0u;
    for (unsigned aid : ownedAllies) {
      const auto &a = c.world.creatures[aid];
      if (!isWizardSpecies(a.ai.kind))
        continue;
      if (a.block7c != 0u)
        ++wizIllusions;
    }
    const bool includeWizards = wizIllusions < 2u;
    // Exact Chaos.exe 0x00461a2e (0x40ff50 opponents) then 0x00461a96 (0x411ab0
    // same-owner allies), both using 0x00419920 inSpellRange(caster, target, [0x6c049e]).
    for (unsigned eid : visibleEnemies) {
      const auto &e = c.world.creatures[eid];
      if (!includeWizards && isWizardSpecies(e.ai.kind))
        continue;
      if (!inSpellRange(e.ai.position))
        continue;
      st.targets.push_back(eid);
    }
    for (unsigned aid : ownedAllies) {
      const auto &a = c.world.creatures[aid];
      if (!includeWizards && isWizardSpecies(a.ai.kind))
        continue;
      if (!inSpellRange(a.ai.position))
        continue;
      if (aid != casterId && a.ai.visible[owner] == 0u)
        continue;
      st.targets.push_back(aid);
    }
    st.eligible = !st.targets.empty();
    return;
  }

  default:
    return;
  }
}

std::optional<float> nextBrain1SpellCandidate(
    Pe32DualOwnerBrain::Brain1SpellScanState &st, const cs::Continuation &c,
    const Profile &profile, const Pe32DualOwnerBrain &brain, int tick,
    int &budget, m::RandomState &brainRng,
    const Pe32DualBrainCastCallbacks *castCallbacks) {
  if (!st.eligible || tick > st.deadline || !c.native.wizards || !castCallbacks)
    return std::nullopt;
  const auto *ctrl = findWizardController(c, st.caster);
  if (!ctrl)
    return std::nullopt;
  const auto &sWiz = *c.native.wizards;
  const auto &wizard = c.world.creatures.at(st.caster);
  if (!actorLiving(wizard))
    return std::nullopt;
  const auto dims = c.world.dimensions;
  const bool wrapToroidal = profile.navigationSeal.empty();
  const game::Pe32AiGridCell mapDims{dims.x, dims.y, dims.z};

  // Kind 58 Script Cast does not need WizardTacticalContext.
  if (st.kind == 58u) {
    while (st.cursor < st.scriptRequests.size()) {
      const auto &req = st.scriptRequests[st.cursor++];
      if (req.spellId == 0u || req.spellId >= ctrl->learned.size())
        continue;
      if (!req.fundCast && !ctrl->learned[req.spellId])
        continue;
      const int w = req.fundCast
                        ? 0
                        : (castCallbacks->wait
                               ? castCallbacks->wait(st.caster, req.spellId, 1u)
                               : 0);
      if (w < 0 || w == std::numeric_limits<int>::max())
        continue;
      Pe32DualOwnerBrain::Brain1SpellCandidate cand;
      cand.kind = 58u;
      cand.spellId = req.spellId;
      cand.caster = st.caster;
      cand.target = req.targetSlot.value_or(st.caster);
      cand.aim = req.aim;
      cand.stand = req.stand;
      cand.wait = w;
      cand.travelTicks = req.travelTicks;
      cand.groundAim = req.groundTarget || cs::spellTargetsGround(req.spellId);
      cand.usesStandSearch = !(req.stand == wizard.ai.position);
      cand.scriptCast = req;
      st.candidate = std::move(cand);
      return req.priority > 0.0f ? std::clamp(req.priority, -1.0f, 1.0f) : 0.0f;
    }
    return std::nullopt;
  }

  strategic_detail::WizardTacticalContext ctx(
      c, profile, *ctrl, castCallbacks->wait, castCallbacks->clearShot,
      &brainRng, 0);
  // Exact Chaos.exe 0x0040fc40(opponentContext) for Brain-1 offensive spells:
  // living creatures currently attacking any visible enemy in ctx.enemies.
  std::vector<game::Pe32AiCreatureMetrics> opponentAttackers;
  if (!ctx.enemies.empty()) {
    for (const auto &cr : c.world.creatures) {
      if (!actorLiving(cr))
        continue;
      const auto &ex = c.execution.at(cr.ai.slot);
      const m::CreatureOrder *curOrder = nullptr;
      if (ex.orderCursor) {
        for (const auto &ord : ex.orders) {
          if (ord.serial == *ex.orderCursor) {
            curOrder = &ord;
            break;
          }
        }
      }
      if (!curOrder && !ex.orders.empty())
        curOrder = &ex.orders.front();
      const bool orderAttack = curOrder && curOrder->kind == 3u;
      const bool behAttack =
          (cr.ai.behavior == 9u || cr.ai.behavior == 10u || cr.ai.behavior == 11u);
      if (!orderAttack && !behAttack)
        continue;
      for (unsigned eid : ctx.enemies) {
        if ((orderAttack && curOrder->target == int(eid)) ||
            cr.ai.target == int(eid)) {
          opponentAttackers.push_back(ctx.metricsOf(cr.ai.slot));
          break;
        }
      }
    }
  }
  const unsigned obsRange = strategic_detail::pe32ObservedAttackRange(sWiz);

  auto emitCandidate = [&](unsigned targetSlot, m::Cell aim, m::Cell stand,
                           int travelTicks, bool groundAim,
                           bool usesStandSearch, float score,
                           std::optional<unsigned> effectIdx = std::nullopt,
                           bool isCorpse = false,
                           std::deque<unsigned> grpTargets = {}) -> float {
    Pe32DualOwnerBrain::Brain1SpellCandidate cand;
    cand.kind = st.kind;
    cand.spellId = st.spellId;
    cand.caster = st.caster;
    cand.target = targetSlot;
    cand.aim = aim;
    cand.stand = stand;
    cand.wait = st.wait;
    cand.travelTicks = travelTicks;
    cand.groundAim = groundAim;
    cand.usesStandSearch = usesStandSearch;
    cand.effectIndex = effectIdx;
    cand.isCorpseTarget = isCorpse;
    cand.groupTargets = std::move(grpTargets);
    st.candidate = std::move(cand);
    return std::clamp(score, -1.0f, 1.0f);
  };

  switch (st.kind) {
  // -------------------------------------------------------------------------
  // Kind 21: Cure (41)
  // -------------------------------------------------------------------------
  case 21u: {
    const unsigned cureMag =
        (41u < sWiz.spells.size() && sWiz.spells[41u].magnitude > 0)
            ? unsigned(sWiz.spells[41u].magnitude)
            : 40u;
    while (st.cursor < st.targets.size()) {
      const unsigned tid = st.targets[st.cursor++];
      const auto &a = c.world.creatures.at(tid);
      if (!actorLiving(a) || a.block7c != 0u)
        continue;
      const auto &am = c.maintenance.at(tid);
      if (am.status78c != 0u)
        continue;
      const unsigned maxHp = std::max(1u, a.ai.maximumHealth);
      const unsigned missing = maxHp > a.ai.health ? (maxHp - a.ai.health) : 0u;
      const int effHp = int(a.ai.health) - int(am.status8d5 / 2u);
      const bool urgent = effHp < int(maxHp / 2u);
      if (!urgent && missing < cureMag)
        continue;
      if (tid != st.caster &&
          checkPe32CastAdmissible(c, profile, st.caster, 41u, tid,
                                  a.ai.position, std::nullopt) != 0)
        continue;
      const auto &tm = ctx.metricsOf(tid);
      game::Pe32AiCureInput ci;
      ci.target = tm;
      ci.maxHealth = std::int32_t(a.ai.maximumHealth);
      ci.healing = std::int32_t(cureMag);
      ci.recentDamage = std::int32_t(am.status8d5);
      ci.curePriority = (am.status114 > 0u && !tm.isUndead);
      ci.threats = ctx.threatsForAlly(tid, tid == st.caster ? 6u : 5u);
      ci.ctx = ctx.groupCtx;
      ci.cast = ctx.makeCastCommon(
          41u, strategic_detail::cellChebyshev(wizard.ai.position, a.ai.position));
      const auto ev = game::pe32AiScoreCure(ci, ctx.aiSlots);
      if (ev.admissible) {
        return emitCandidate(tid, a.ai.position, wizard.ai.position, 0, false,
                             false, float(ev.finalScore));
      }
    }
    return std::nullopt;
  }

  // -------------------------------------------------------------------------
  // Kinds 39 (Iron Skin 74), 43 (Scythian Bow 78), 47 (Excalibur 83),
  //       48 (Ornithopter 84), 51 (Invisibility 85), 52 (Blood Lust 42)
  // -------------------------------------------------------------------------
  case 39u:
  case 43u:
  case 47u:
  case 48u:
  case 51u:
  case 52u: {
    const unsigned obsRange78 =
        strategic_detail::pe32ObservedAttackRange(sWiz, 78u);
    while (st.cursor < st.targets.size()) {
      const unsigned tid = st.targets[st.cursor++];
      const auto &a = c.world.creatures.at(tid);
      if (!actorLiving(a) || a.block7c != 0u)
        continue;
      const auto &am = c.maintenance.at(tid);
      const auto &ae = c.execution.at(tid);
      const unsigned overlayMode = strategic_detail::pe32OverlayMode(a, am);
      if (st.kind == 39u && ae.mitigation90 != 0u)
        continue;
      if (st.kind == 51u &&
          (am.status78c != 0u || a.ai.behavior != 2u || a.specialVision != 0u))
        continue;
      // Exact Chaos.exe owner_campaign_enchant.cpp:17: Kind 52 (Blood Lust 42)
      // admits all living non-blocked allies (including wizards), excluding only
      // Spying Eyes (species 22) and actors already under Blood Lust (timer94 != 0).
      if (st.kind == 52u && (a.ai.type == 22u || am.timer94 != 0u))
        continue;
      if ((st.kind == 43u || st.kind == 47u) &&
          (overlayMode != 0u || am.status78c != 0u))
        continue;
      if (st.kind == 48u) {
        const bool alreadyFlying =
            a.flag104 != 0u || a.ai.flying != 0u ||
            (a.ai.type < profile.native.types.size() &&
             profile.native.types[a.ai.type].canFly);
        if (overlayMode != 0u || am.status78c != 0u || alreadyFlying ||
            a.ai.type == 22u || (a.ai.behavior != 2u && tid != st.caster) ||
            !strategic_detail::hasClearOverheadCell(c, a))
          continue;
      }
      if (checkPe32CastAdmissible(c, profile, st.caster, st.spellId, tid,
                                  a.ai.position, std::nullopt) != 0)
        continue;
      const unsigned rngUsed = (st.kind == 43u) ? obsRange78 : obsRange;
      const auto areaAllies = ctx.collectPe32ObsGroup(
          ctx.allies, a.ai.position, rngUsed,
          game::pe32AiObsFilterForStrictOwnedIn3DRange());
      const auto areaEnemies = ctx.collectPe32ObsGroup(
          ctx.enemies, a.ai.position, rngUsed,
          game::pe32AiObsFilterForHostilesIn3DRange());
      if (st.kind == 39u && areaEnemies.empty())
        continue;
      const auto bi = makeAllyBuffInput(
          ctx, c, brain, st.caster, tid, st.spellId,
          strategic_detail::cellChebyshev(wizard.ai.position, a.ai.position), 0,
          areaAllies, areaEnemies);
      const auto ev =
          st.kind == 39u   ? game::pe32AiScoreIronSkin(bi, ctx.aiSlots)
          : st.kind == 43u ? game::pe32AiScoreScythianBow(bi, ctx.aiSlots)
          : st.kind == 47u ? game::pe32AiScoreExcalibur(bi, ctx.aiSlots)
          : st.kind == 48u ? game::pe32AiScoreOrnithopter(bi, ctx.aiSlots)
          : st.kind == 51u ? game::pe32AiScoreInvisibility(bi, ctx.aiSlots)
                           : game::pe32AiScoreBloodLust(bi, ctx.aiSlots);
      if (ev.admissible) {
        return emitCandidate(tid, a.ai.position, wizard.ai.position, 0, false,
                             false, float(ev.finalScore));
      }
    }
    return std::nullopt;
  }

  // -------------------------------------------------------------------------
  // Kind 44: Lucifer's Farewell (79)
  // -------------------------------------------------------------------------
  case 44u: {
    const unsigned blastRad =
        (79u < sWiz.spellMeta.size() && sWiz.spellMeta[79u].radius > 0u)
            ? sWiz.spellMeta[79u].radius
            : 3u;
    const std::int32_t baseDmg =
        (79u < sWiz.spells.size() && sWiz.spells[79u].magnitude > 0)
            ? sWiz.spells[79u].magnitude
            : 50;
    while (st.cursor < st.targets.size()) {
      const unsigned tid = st.targets[st.cursor++];
      const auto &a = c.world.creatures.at(tid);
      if (!actorLiving(a) || a.block7c != 0u ||
          c.maintenance.at(tid).status78c != 0u)
        continue;
      if (checkPe32CastAdmissible(c, profile, st.caster, 79u, tid,
                                  a.ai.position, std::nullopt) != 0)
        continue;
      bool anyEnemyNear = false;
      for (unsigned eid : ctx.enemies) {
        if (strategic_detail::withinRadius(c.world.creatures[eid].ai.position,
                                           a.ai.position, blastRad)) {
          anyEnemyNear = true;
          break;
        }
      }
      if (!anyEnemyNear)
        continue;
      const auto wave = strategic_detail::propagateNativeBlastWaveCached(
          c, profile, a.ai.position, baseDmg, 10, false);
      const auto colEnemies =
          ctx.collectBlastExposedMetrics(ctx.enemies, a.ai.position, blastRad, wave);
      if (colEnemies.empty())
        continue;
      game::Pe32AiLucifersFarewellInput li;
      li.target = ctx.metricsOf(tid);
      li.baseDamage = baseDmg;
      li.healthScale = 1;
      li.ironSkinPct = ctx.spellIronSkinPct;
      li.collateralEnemies = colEnemies;
      li.collateralAllies = ctx.collectBlastExposedMetrics(
          ctx.allies, a.ai.position, blastRad, wave, tid);
      li.threats = ctx.threatsForAlly(tid, 5u);
      li.ctx = ctx.groupCtx;
      li.cast = ctx.makeCastCommon(
          79u, strategic_detail::cellChebyshev(wizard.ai.position, a.ai.position));
      const auto ev = game::pe32AiScoreLucifersFarewell(li, ctx.aiSlots);
      if (ev.admissible) {
        return emitCandidate(tid, a.ai.position, wizard.ai.position, 0, false,
                             false, float(ev.finalScore));
      }
    }
    return std::nullopt;
  }

  // -------------------------------------------------------------------------
  // Kind 53: Self Haste (82)
  // -------------------------------------------------------------------------
  case 53u: {
    while (st.cursor < st.targets.size()) {
      const unsigned tid = st.targets[st.cursor++];
      const auto &a = c.world.creatures.at(tid);
      if (!actorLiving(a) || a.block7c != 0u ||
          c.maintenance.at(tid).status778 != 0u || a.ai.behavior != 2u ||
          a.destination == a.ai.position)
        continue;
      const std::int32_t travel = strategic_detail::pe32WrappedTravelMetric(
          a.ai.position, a.destination, dims, wrapToroidal);
      const std::int32_t excess = travel - std::int32_t(obsRange);
      if (excess <= 0)
        continue;
      const unsigned activeKind = activeBrain0TaskKindForActor(brain, st.caster);
      const std::int32_t bonuses =
          std::int32_t(activeKind == 1u || activeKind == 12u) +
          std::int32_t(a.ai.incoming != 0u || a.ai.engaged != 0u);
      const auto areaAllies = ctx.collectPe32ObsGroup(
          ctx.allies, a.ai.position, obsRange,
          game::pe32AiObsFilterForStrictOwnedIn3DRange());
      const auto areaEnemies = ctx.collectPe32ObsGroup(
          ctx.enemies, a.ai.position, obsRange,
          game::pe32AiObsFilterForHostilesIn3DRange());
      game::Pe32AiHasteInput hi;
      hi.isSelfMoveHaste = true;
      hi.travelDistance = excess;
      hi.bonusCount = bonuses;
      hi.targetGroup =
          areaAllies.empty()
              ? std::vector<game::Pe32AiCreatureMetrics>{ctx.metricsOf(tid)}
              : areaAllies;
      hi.enemyGroup = areaEnemies;
      hi.ctx = ctx.groupCtx;
      hi.cast = ctx.makeCastCommon(82u, 0u, 0);
      const auto ev = game::pe32AiScoreHaste(hi, ctx.aiSlots);
      if (ev.admissible) {
        return emitCandidate(tid, a.ai.position, wizard.ai.position, 0, false,
                             false, float(ev.finalScore));
      }
    }
    return std::nullopt;
  }

  // -------------------------------------------------------------------------
  // Kind 54: Group Haste (82) — multi-target queue
  // -------------------------------------------------------------------------
  case 54u: {
    const unsigned hRange =
        82u < sWiz.spells.size() ? unsigned(std::max(1, sWiz.spells[82u].range)) : 8u;
    while (st.cursor < st.groups.size()) {
      const auto &grp = st.groups[st.cursor++];
      std::int32_t alreadyHurried = 0;
      std::int32_t unhurriedCount = 0;
      bool includesCaster = false;
      bool rejected = false;
      std::int32_t totalTravel = 0;
      std::vector<game::Pe32AiCreatureMetrics> groupMetrics;
      std::deque<unsigned> queue;
      for (unsigned aid : grp) {
        if (aid >= c.world.creatures.size())
          continue;
        const auto &a = c.world.creatures[aid];
        if (!actorLiving(a) || a.ai.owner != int(st.owner) || a.block7c != 0u)
          continue;
        groupMetrics.push_back(ctx.metricsOf(aid));
        if (c.maintenance.at(aid).status778 > 0u) {
          ++alreadyHurried;
          continue;
        }
        // Exact Chaos.exe 0x0045dcaf: Group Haste requires order.kind == 2 strictly.
        if (a.ai.behavior != 2u || a.destination == wizard.ai.position ||
            unsigned(m::creatureDistance(wizard.ai.position, a.ai.position, dims)) >
                hRange * 2u ||
            checkPe32CastAdmissible(c, profile, st.caster, 82u, aid,
                                    a.ai.position, std::nullopt) != 0) {
          rejected = true;
          break;
        }
        ++unhurriedCount;
        if (aid == st.caster)
          includesCaster = true;
        totalTravel += strategic_detail::pe32WrappedTravelMetric(
            a.ai.position, a.destination, dims, wrapToroidal);
        if (aid == st.caster)
          queue.push_front(aid);
        else
          queue.push_back(aid);
      }
      if (rejected || queue.empty() || unhurriedCount <= 0 ||
          (includesCaster && unhurriedCount == 1))
        continue;
      const int multiWait =
          castCallbacks->wait(st.caster, 82u, unsigned(unhurriedCount));
      if (multiWait < 0 || multiWait == std::numeric_limits<int>::max())
        continue;
      const unsigned firstTgt = queue.front();
      const m::Cell firstPos = c.world.creatures[firstTgt].ai.position;
      game::Pe32AiGroupHasteInput ghi;
      ghi.alreadyHurried = alreadyHurried;
      ghi.unhurriedCount = unhurriedCount;
      ghi.includesCaster = includesCaster;
      ghi.totalTravelMetric = totalTravel;
      ghi.maxRange = std::int32_t(obsRange);
      ghi.groupMembers = std::move(groupMetrics);
      ghi.enemyGroup = ctx.enemyMetrics;
      ghi.ctx = ctx.groupCtx;
      ghi.cast = ctx.makeCastCommon(
          82u, strategic_detail::cellChebyshev(wizard.ai.position, firstPos),
          multiWait);
      const auto ev = game::pe32AiScoreGroupHaste(ghi, ctx.aiSlots);
      if (ev.admissible) {
        st.wait = multiWait;
        return emitCandidate(firstTgt, firstPos, wizard.ai.position, 0, false,
                             false, float(ev.finalScore), std::nullopt, false,
                             std::move(queue));
      }
    }
    return std::nullopt;
  }

  // -------------------------------------------------------------------------
  // Kind 28: Teleport (55)
  // -------------------------------------------------------------------------
  case 28u: {
    if (st.cursor >= st.cells.size())
      return std::nullopt;
    const m::Cell dest = st.cells[st.cursor++];
    st.eligible = false;
    if (wizard.ai.action == 9u || wizard.ai.action == 10u)
      return std::nullopt;
    const std::int32_t travel = strategic_detail::pe32WrappedTravelMetric(
        wizard.ai.position, dest, dims, wrapToroidal);
    if (travel <= 4)
      return std::nullopt;
    const unsigned b0Kind = activeBrain0TaskKindForActor(brain, st.caster);
    std::int32_t bonuses = 0;
    if (b0Kind == 1u || b0Kind == 12u)
      ++bonuses;
    if (wizard.blockDE3 != 0u)
      ++bonuses;
    if (wizard.ai.behavior == 6u)
      ++bonuses;
    const auto areaAllies = ctx.collectPe32ObsGroup(
        ctx.allies, wizard.ai.position, obsRange,
        game::pe32AiObsFilterForStrictOwnedIn3DRange());
    const auto areaEnemies = ctx.collectPe32ObsGroup(
        ctx.enemies, wizard.ai.position, obsRange,
        game::pe32AiObsFilterForHostilesIn3DRange());
    game::Pe32AiTeleportInput ti;
    ti.caster = ctx.casterMetrics();
    ti.casterHealth = std::int32_t(wizard.ai.health);
    ti.casterMaxHealth = std::int32_t(std::max(1u, wizard.ai.maximumHealth));
    ti.travelDistance = travel;
    ti.departureDanger = ctx.casterDanger;
    ti.destinationDanger = ctx.dangerNearCell(dest);
    ti.bonusCount = bonuses;
    ti.directThreats = ctx.wizardThreats;
    ti.areaAllies = areaAllies;
    ti.areaEnemies = areaEnemies;
    ti.ctx = ctx.groupCtx;
    ti.cast = ctx.makeCastCommon(
        55u, strategic_detail::cellChebyshev(wizard.ai.position, dest));
    const auto ev = game::pe32AiScoreTeleport(ti, ctx.aiSlots);
    if (ev.admissible) {
      return emitCandidate(st.caster, dest, wizard.ai.position, 0, true, false,
                           float(ev.finalScore));
    }
    return std::nullopt;
  }

  // -------------------------------------------------------------------------
  // Kind 30: Unsummon (60)
  // -------------------------------------------------------------------------
  case 30u: {
    if (activeBrain0TaskKindForActor(brain, st.caster) == 8u) {
      st.cursor = st.targets.size();
      return std::nullopt;
    }
    while (st.cursor < st.targets.size()) {
      const unsigned tid = st.targets[st.cursor++];
      const auto &a = c.world.creatures.at(tid);
      if (!actorLiving(a) || a.block7c != 0u ||
          c.execution.at(tid).mitigation90 != 0u ||
          c.maintenance.at(tid).status78c != 0u ||
          isActorOnPowerPoint(c, tid))
        continue;
      const std::int32_t dist = strategic_detail::pe32WrappedTravelMetric(
          wizard.ai.position, a.ai.position, dims, wrapToroidal);
      const unsigned minDist =
          (a.ai.type < profile.native.types.size())
              ? unsigned(std::max(1, profile.native.types[a.ai.type].routeCostFactor))
              : 2u;
      if (unsigned(dist / 2) <= minDist * 2u && a.ai.behavior != 6u)
        continue;
      game::Pe32AiUnsummonInput ui;
      ui.maxMana = std::int32_t(ctrl->maximumMana);
      ui.casterDanger = ctx.casterDanger;
      ui.targetDistance =
          std::int32_t(strategic_detail::cellChebyshev(wizard.ai.position, a.ai.position));
      ui.targetHoldingOrIdle = (a.ai.behavior == 0u || a.ai.behavior == 6u);
      ui.ownedGroup = ctx.friendlyMetrics;
      ui.enemyGroup = ctx.enemyMetrics;
      ui.ctx = ctx.groupCtx;
      ui.cast = ctx.makeCastCommon(
          60u, strategic_detail::cellChebyshev(wizard.ai.position, a.ai.position));
      const auto ev = game::pe32AiScoreUnsummon(ui, ctx.aiSlots);
      if (ev.admissible) {
        return emitCandidate(tid, a.ai.position, wizard.ai.position, 0, false,
                             false, float(ev.finalScore));
      }
    }
    return std::nullopt;
  }

  // -------------------------------------------------------------------------
  // Kind 16: Spying Eye (22)
  // -------------------------------------------------------------------------
  case 16u: {
    const std::int32_t eyeSightTiles =
        strategic_detail::pe32SpeciesViewRange(c, profile, 22u, 12);
    const std::int32_t eyeSightSub = std::max<std::int32_t>(32, eyeSightTiles * 32);
    std::vector<m::Cell> existingEyes;
    for (unsigned aid : ctx.allies) {
      if (c.world.creatures[aid].ai.owner == int(st.owner) &&
          c.world.creatures[aid].ai.type == 22u) {
        existingEyes.push_back(c.world.creatures[aid].ai.position);
      }
    }
    constexpr int kSampleDirs[8][2] = {
        {0, -1}, {1, -1}, {1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}};
    while (st.cursor < st.cells.size() && st.eyeProbes < 30) {
      if (budget < 1)
        return std::nullopt;
      m::Cell aim = st.cells[st.cursor++];
      bool elevated = false;
      for (int uz = aim.z + 1; uz < dims.z - 1; ++uz) {
        if (!cellSolidForEye(c, profile, aim.x, aim.y, uz))
          continue;
        while (uz < dims.z - 1 && cellSolidForEye(c, profile, aim.x, aim.y, uz))
          ++uz;
        if (uz < dims.z - 1 && !cellSolidForEye(c, profile, aim.x, aim.y, uz)) {
          aim.z = uz;
          elevated = true;
        }
        break;
      }
      bool covered = false;
      for (const auto &ep : existingEyes) {
        if (spyEyeClearSightLine(c, profile, ep, aim, eyeSightSub)) {
          covered = true;
          break;
        }
      }
      if (covered)
        continue;
      ++st.eyeProbes;
      budget -= 2; // Exact owner_campaign_scout_raise.cpp:171,175
      if (checkPe32CastAdmissible(c, profile, st.caster, 22u, std::nullopt, aim,
                                  std::nullopt) != 0)
        continue;
      std::int32_t visibleSamples = 0;
      const m::Cell eyeTop{aim.x, aim.y, std::min(dims.z - 1, aim.z + 1)};
      for (const int rad : {4, 8}) {
        for (const auto &d : kSampleDirs) {
          int sx = aim.x + d[0] * rad;
          int sy = aim.y + d[1] * rad;
          if (wrapToroidal && dims.x > 0 && dims.y > 0) {
            sx = ((sx % dims.x) + dims.x) % dims.x;
            sy = ((sy % dims.y) + dims.y) % dims.y;
          } else {
            sx = std::clamp(sx, 1, std::max(1, dims.x - 2));
            sy = std::clamp(sy, 1, std::max(1, dims.y - 2));
          }
          const int sz = std::clamp(aim.z + 1, 1, std::max(1, dims.z - 2));
          if (spyEyeClearSightLine(c, profile, {sx, sy, sz}, eyeTop, eyeSightSub))
            ++visibleSamples;
        }
      }
      std::int32_t restrictedDirs = 0;
      if (!elevated) {
        for (const auto &d : kSampleDirs) {
          if (cellSolidForEye(c, profile, aim.x + d[0], aim.y + d[1], aim.z))
            ++restrictedDirs;
        }
      }
      game::Pe32AiSpyingEyeInput sei;
      sei.aimZ = aim.z;
      sei.elevated = elevated;
      sei.visibleSightSamples = visibleSamples;
      sei.restrictedDirs = restrictedDirs;
      sei.ownedGroup = ctx.friendlyMetrics;
      sei.enemyGroup = ctx.enemyMetrics;
      sei.ctx = ctx.groupCtx;
      sei.cast = ctx.makeCastCommon(
          22u, strategic_detail::cellChebyshev(wizard.ai.position, aim), 0);
      const auto ev = game::pe32AiScoreSpyingEye(sei, ctx.aiSlots);
      if (ev.admissible) {
        return emitCandidate(st.caster, aim, wizard.ai.position, 0, true, false,
                             float(ev.finalScore));
      }
    }
    return std::nullopt;
  }

  // -------------------------------------------------------------------------
  // Kind 26: Raise Dead (52) — corpses then graveyard sites
  // -------------------------------------------------------------------------
  case 26u: {
    while (st.cursor < st.cells.size()) {
      const bool isCorpse = int(st.cursor) < st.eyeProbes;
      const m::Cell aim = st.cells[st.cursor];
      const auto standRes = advanceStandSearch(
          st, c, profile, 52u, st.caster, aim, false, true, 0u, 50, budget,
          brainRng);
      if (standRes.paused)
        return std::nullopt;
      ++st.cursor;
      if (!standRes.found)
        continue;
      budget -= 1; // Exact owner_campaign_scout_raise.cpp:265
      unsigned pickSp = 11u;
      if (!isCorpse) {
        constexpr std::array<unsigned, 3> kProfiles{11u, 14u, 13u};
        pickSp = kProfiles[(m::nextRandom(brainRng) & 0x7fffffffu) %
                           kProfiles.size()];
      }
      const LoadedSpecies *rdSp = nullptr;
      for (unsigned spId : {pickSp, 11u, 14u, 13u}) {
        if (const auto it = profile.dynamicSpecies.find(spId);
            it != profile.dynamicSpecies.end()) {
          rdSp = &it->second;
          break;
        }
      }
      if (!rdSp && !profile.dynamicSpecies.empty())
        rdSp = &profile.dynamicSpecies.begin()->second;
      if (!rdSp)
        continue;
      const double summonBase = game::pe32AiComputeSummonBaseScore(
          ctx.friendlyMetrics, ctx.enemyMetrics, ctx.undeadMask, ctx.aiSlots,
          ctx.strengthMods);
      const auto prof = ctx.scoreCreatureProfile(
          buildSpeciesCandidateMetrics(*rdSp, true), summonBase,
          ctx.threatMetrics);
      const int rdDelay = std::max(standRes.travelTicks, std::max(0, st.wait));
      const double castVal = ctx.applySpellCastCostAndPrior(
          prof.finalScore, 55.0, 52u, unsigned(std::max(0, rdDelay)));
      if (!isCorpse)
        st.cursor = st.cells.size(); // Exact owner_campaign_scout_raise.cpp:303
      return emitCandidate(st.caster, aim, standRes.stand, standRes.travelTicks,
                           true, true, float(castVal), std::nullopt, isCorpse);
    }
    return std::nullopt;
  }

  // -------------------------------------------------------------------------
  // Kinds 18 (Meteor Shower 34) & 50 (Storm Lightning 88) — no stand search
  // -------------------------------------------------------------------------
  case 18u:
  case 50u: {
    const unsigned rad =
        (st.spellId < sWiz.spellMeta.size() && sWiz.spellMeta[st.spellId].radius > 0u)
            ? sWiz.spellMeta[st.spellId].radius
            : 4u;
    const unsigned safetyRad = rad + 1u;
    const unsigned overlapRad = std::max(1u, (rad + 1u) / 2u);
    const std::int32_t dmg =
        (st.spellId < sWiz.spells.size() && sWiz.spells[st.spellId].magnitude > 0)
            ? sWiz.spells[st.spellId].magnitude
            : 35;

    auto evalBombardAim = [&](m::Cell aoeAim, unsigned targetSlot,
                              bool observedTotem) -> std::optional<float> {
      if (!ctx.inRangeCell(st.spellId, aoeAim))
        return std::nullopt;
      if (strategic_detail::hasActiveEffectForSpell(
              sWiz, st.spellId, st.owner, aoeAim, overlapRad,
              wrapToroidal ? dims : m::Extent{0, 0, 0}))
        return std::nullopt;
      const bool tooClose =
          wrapToroidal
              ? strategic_detail::withinRadiusWrapped(wizard.ai.position, aoeAim,
                                                      safetyRad, dims)
              : strategic_detail::withinRadius(wizard.ai.position, aoeAim, safetyRad);
      if (tooClose ||
          game::pe32AiCasterWillEnterEffect(
              ctx.casterRouteState, {aoeAim.x, aoeAim.y, aoeAim.z},
              int(safetyRad), mapDims, wrapToroidal))
        return std::nullopt;
      budget -= 1; // Exact owner_campaign_bombardment.cpp:74,88
      std::vector<game::Pe32AiCreatureMetrics> affEnemies;
      std::vector<game::Pe32AiCreatureMetrics> affAllies;
      if (st.spellId == 34u) {
        const std::int32_t mDmg =
            (34u < sWiz.spellMeta.size() && sWiz.spellMeta[34u].damage > 0)
                ? sWiz.spellMeta[34u].damage
                : 80;
        const auto wave = strategic_detail::propagateNativeBlastWaveCached(
            c, profile, aoeAim, mDmg, 10, false);
        affEnemies = ctx.collectBlastExposedMetrics(ctx.enemies, aoeAim, rad, wave);
        affAllies = ctx.collectBlastExposedMetrics(ctx.allies, aoeAim, rad, wave);
      } else {
        affEnemies = ctx.collectPe32ObsGroup(
            ctx.enemies, aoeAim, rad, game::pe32AiObsFilterForOpenSky(false));
        affAllies = ctx.collectPe32ObsGroup(
            ctx.allies, aoeAim, rad, game::pe32AiObsFilterForOpenSky(true));
      }
      if (!observedTotem && affEnemies.empty())
        return std::nullopt;
      const std::int32_t hostileTotems = game::pe32AiCountTotemsInRange(
          ctx.activeTotemEntries, {aoeAim.x, aoeAim.y, aoeAim.z}, int(rad), true,
          mapDims, wrapToroidal);
      const std::int32_t alliedTotems = game::pe32AiCountTotemsInRange(
          ctx.activeTotemEntries, {aoeAim.x, aoeAim.y, aoeAim.z}, int(rad), false,
          mapDims, wrapToroidal);
      const std::int32_t wDmg = (3 * dmg) / 2;
      const unsigned castDist =
          wrapToroidal
              ? strategic_detail::cellChebyshevWrapped(wizard.ai.position, aoeAim, dims)
              : strategic_detail::cellChebyshev(wizard.ai.position, aoeAim);
      game::Pe32AiAreaSpellInput ai;
      ai.caster = ctx.casterMetrics();
      ai.primaryTarget = targetSlot < c.world.creatures.size()
                             ? ctx.metricsOf(targetSlot)
                             : ctx.casterMetrics();
      ai.distance = std::int32_t(castDist);
      ai.pressured = ctx.wizardPressured;
      ai.knowsCure = ctrl->learned[41u];
      ai.maxMana = std::int32_t(ctrl->maximumMana);
      ai.affectedAllies = std::move(affAllies);
      ai.affectedEnemies = std::move(affEnemies);
      ai.contextAllies = opponentAttackers;
      ai.contextEnemies = ctx.enemyMetrics;
      ai.ctx = ctx.groupCtx;
      ai.cast = ctx.makeCastCommon(st.spellId, castDist, 0);
      ai.netImpact = (hostileTotems - alliedTotems) * wDmg;
      const auto ev =
          game::pe32AiScoreBombardment(st.spellId == 34u, ai, ctx.aiSlots);
      if (ev.admissible) {
        return emitCandidate(targetSlot, aoeAim, wizard.ai.position, 0, true,
                             false, float(ev.finalScore));
      }
      return std::nullopt;
    };

    while (st.phase == 0u && st.cursor < st.effectIndices.size()) {
      const unsigned ei = st.effectIndices[st.cursor++];
      if (ei < sWiz.effects.size() && sWiz.effects[ei].active &&
          sWiz.effects[ei].extended) {
        if (auto sc = evalBombardAim(sWiz.effects[ei].extended->aim, st.caster,
                                     true))
          return sc;
      }
    }
    if (st.phase == 0u) {
      st.phase = 1u;
      st.cursor = 0u;
    }
    while (st.phase == 1u && st.cursor < st.clusters.size()) {
      const auto &cl = st.clusters[st.cursor++];
      const m::Cell clAim{cl.centroid.x, cl.centroid.y, cl.centroid.z};
      const unsigned targetSlot = cl.members.empty() ? st.caster : cl.members.front();
      if (auto sc = evalBombardAim(clAim, targetSlot, false))
        return sc;
    }
    return std::nullopt;
  }

  // -------------------------------------------------------------------------
  // Kind 37: Lightning (72) — direct cast (no stand search), totems then enemies
  // -------------------------------------------------------------------------
  case 37u: {
    auto probeSky = [&ctx](std::int32_t x, std::int32_t y, std::int32_t z) {
      return ctx.probeCellForAi(x, y, z);
    };
    const std::int32_t baseDmg =
        (72u < sWiz.spells.size() && sWiz.spells[72u].magnitude > 0)
            ? sWiz.spells[72u].magnitude
            : 40;
    while (st.phase == 0u && st.cursor < st.effectIndices.size()) {
      const unsigned ei = st.effectIndices[st.cursor++];
      if (ei >= sWiz.effects.size() || !sWiz.effects[ei].active ||
          !sWiz.effects[ei].extended)
        continue;
      const auto &ef = sWiz.effects[ei];
      const m::Cell tPos = ef.extended->aim;
      if (!ctx.inRangeCell(72u, tPos) ||
          !game::pe32AiHasOpenSky({tPos.x, tPos.y, tPos.z}, 2, dims.z, probeSky))
        continue;
      const auto areaAllies7 = ctx.collectPe32ObsGroup(
          ctx.allies, tPos, 7u, game::pe32AiObsFilterForStrictOwnedIn3DRange());
      const auto areaEnemies7 = ctx.collectPe32ObsGroup(
          ctx.enemies, tPos, 7u, game::pe32AiObsFilterForHostilesIn3DRange());
      const auto ev = game::pe32AiScoreLightningTotemEffect(
          ef.spell == 69u, baseDmg, areaAllies7, areaEnemies7, ctx.groupCtx,
          ctx.makeCastCommon(
              72u, strategic_detail::cellChebyshev(wizard.ai.position, tPos)),
          ctx.aiSlots);
      if (ev.admissible) {
        return emitCandidate(st.caster, tPos, wizard.ai.position, 0, true, false,
                             float(ev.finalScore), ei);
      }
    }
    if (st.phase == 0u) {
      st.phase = 1u;
      st.cursor = 0u;
    }
    while (st.phase == 1u && st.cursor < st.targets.size()) {
      const unsigned eid = st.targets[st.cursor++];
      const auto &e = c.world.creatures.at(eid);
      if (!actorLiving(e) || !ctx.inRangeCell(72u, e.ai.position) ||
          !game::pe32AiHasOpenSky(
              {e.ai.position.x, e.ai.position.y, e.ai.position.z},
              std::max<std::int32_t>(1, int(e.height)), dims.z, probeSky))
        continue;
      if (checkPe32CastAdmissible(c, profile, st.caster, 72u, eid,
                                  e.ai.position, std::nullopt) != 0)
        continue;
      game::Pe32AiBoltInput bi;
      bi.caster = ctx.casterMetrics();
      bi.target = ctx.metricsOf(eid);
      bi.baseDamage = baseDmg;
      bi.protectionPct = ctx.spellIronSkinPct;
      bi.targetProtected = (c.execution.at(eid).mitigation90 > 0u);
      bi.targetPetrified = (e.mode == 1u);
      bi.petrifiedThreshold = game::kPe32PetrifyShatterThreshold;
      bi.contextAllies = opponentAttackers;
      bi.contextEnemies = ctx.enemyMetrics;
      bi.ctx = ctx.groupCtx;
      bi.cast = ctx.makeCastCommon(
          72u, strategic_detail::cellChebyshev(wizard.ai.position, e.ai.position));
      const auto ev = game::pe32AiScoreLightning(bi, ctx.aiSlots);
      if (ev.admissible) {
        return emitCandidate(eid, e.ai.position, wizard.ai.position, 0, false,
                             false, float(ev.finalScore));
      }
    }
    return std::nullopt;
  }

  // -------------------------------------------------------------------------
  // Kinds 36 (Fireball 71), 38 (Magic Sphere 73), 49 (Chain Lightning 87)
  // -------------------------------------------------------------------------
  case 36u:
  case 38u:
  case 49u: {
    const bool needsLos = (st.kind == 36u || st.kind == 38u);
    const int grant = initialStandGrantForKind(st.kind);
    const std::int32_t baseDmg =
        (st.spellId < sWiz.spells.size() && sWiz.spells[st.spellId].magnitude > 0)
            ? sWiz.spells[st.spellId].magnitude
            : (st.kind == 38u ? 18 : (st.kind == 36u ? 30 : 45));
    while (st.cursor < st.targets.size()) {
      const unsigned eid = st.targets[st.cursor];
      const auto &e = c.world.creatures.at(eid);
      if (!actorLiving(e)) {
        resetStandSearch(st);
        ++st.cursor;
        continue;
      }
      const bool curLos =
          !needsLos ||
          (castCallbacks->clearShot && castCallbacks->clearShot(st.caster, eid));
      const auto standRes = advanceStandSearch(
          st, c, profile, st.spellId, eid, e.ai.position, needsLos, curLos, 0u,
          grant, budget, brainRng);
      if (standRes.paused)
        return std::nullopt;
      ++st.cursor;
      if (!standRes.found)
        continue;
      const unsigned castDist =
          strategic_detail::cellChebyshev(standRes.stand, e.ai.position);
      game::Pe32AiBoltInput bi;
      bi.caster = ctx.casterMetrics();
      bi.target = ctx.metricsOf(eid);
      bi.baseDamage = baseDmg;
      bi.protectionPct = ctx.spellIronSkinPct;
      bi.contextAllies = opponentAttackers;
      bi.contextEnemies = ctx.enemyMetrics;
      bi.ctx = ctx.groupCtx;
      bi.cast = ctx.makeCastCommon(st.spellId, castDist, standRes.travelTicks);
      game::Pe32AiSpellEvalResult ev{};
      if (st.kind == 36u) {
        ev = game::pe32AiScoreFireball(bi, ctx.aiSlots);
      } else if (st.kind == 38u) {
        budget -= 2; // Exact owner_campaign_wizard.cpp:86
        bi.netDamage = std::min(baseDmg, std::int32_t(e.ai.health * 2u));
        bi.wizardHits = isWizardSpecies(e.ai.kind) ? 1 : 0;
        ev = game::pe32AiScoreMagicSphere(bi, ctx.aiSlots);
      } else {
        budget -= 1; // Exact owner_campaign_bolts.cpp:203
        const std::int32_t decay = std::max<std::int32_t>(1, baseDmg / 4);
        const std::int32_t maxHops = std::min<std::int32_t>(baseDmg / decay, 8);
        std::vector<unsigned> seen{st.caster};
        std::optional<unsigned> cur = eid;
        std::int32_t power = baseDmg;
        std::int32_t netDmg = 0, wizHits = 0, affHits = 0;
        const std::int32_t cost87 =
            87u < sWiz.admission.spells.size()
                ? std::int32_t(sWiz.admission.spells[87u].cost)
                : 0;
        for (std::int32_t hop = 0; hop < maxHops && cur && power > 0;
             ++hop, power -= decay) {
          const auto &act = c.world.creatures[*cur];
          const bool isAlly =
              strategic_detail::isAllied(c, int(st.owner), act.ai.owner);
          const bool isWiz = isWizardSpecies(act.ai.kind);
          std::int32_t dmg = power;
          if (*cur < c.execution.size() && c.execution[*cur].mitigation90 > 0u)
            dmg = (dmg * std::max<std::int32_t>(0, 100 - ctx.spellIronSkinPct)) /
                  100;
          const std::int32_t hp = std::int32_t(act.ai.health);
          if (isAlly) {
            netDmg -= (dmg < hp ? dmg : hp * 4);
          } else if (isWiz && dmg > 0) {
            ++wizHits;
            if ((ctx.effectiveManaFp8 >> 8) >= (hp / dmg) * cost87)
              ++affHits;
            netDmg += dmg;
          } else {
            netDmg += std::min(dmg, hp * 2);
          }
          seen.push_back(*cur);
          std::optional<unsigned> nextSlot;
          unsigned bestHopD = 7u;
          for (const auto &other : c.world.creatures) {
            if (!actorLiving(other) || other.ai.visible[st.owner] == 0)
              continue;
            if (std::find(seen.begin(), seen.end(), other.ai.slot) != seen.end())
              continue;
            const unsigned hd =
                strategic_detail::cellChebyshev(act.ai.position, other.ai.position);
            if (hd < bestHopD) {
              bestHopD = hd;
              nextSlot = other.ai.slot;
            }
          }
          cur = nextSlot;
        }
        if (netDmg <= 0)
          continue;
        bi.netDamage = netDmg;
        bi.wizardHits = wizHits;
        bi.affordableHits = affHits;
        ev = game::pe32AiScoreChainLightning(bi, ctx.aiSlots);
      }
      if (ev.admissible) {
        return emitCandidate(eid, e.ai.position, standRes.stand,
                             standRes.travelTicks, false, true,
                             float(ev.finalScore));
      }
    }
    return std::nullopt;
  }

  // -------------------------------------------------------------------------
  // Kinds 23 (Earthbind 44), 24 (Gorgon Stare 46), 25 (Lure 50),
  //       27 (Subversion 54), 45 (Levitate 80)
  // -------------------------------------------------------------------------
  case 23u:
  case 24u:
  case 25u:
  case 27u:
  case 45u: {
    const int grant = initialStandGrantForKind(st.kind);
    while (st.cursor < st.targets.size()) {
      const unsigned eid = st.targets[st.cursor];
      const auto &e = c.world.creatures.at(eid);
      if (!actorLiving(e)) {
        resetStandSearch(st);
        ++st.cursor;
        continue;
      }
      const auto &em = c.maintenance.at(eid);
      const auto &ee = c.execution.at(eid);
      if (st.kind == 24u && em.status114 != 0u) {
        resetStandSearch(st);
        ++st.cursor;
        continue;
      }
      if (st.kind == 25u && em.status780 != 0u) {
        resetStandSearch(st);
        ++st.cursor;
        continue;
      }
      if (st.kind == 45u &&
          (em.status819 != 0u || e.block723 != 0u ||
           !strategic_detail::hasClearOverheadCell(c, e))) {
        resetStandSearch(st);
        ++st.cursor;
        continue;
      }
      const auto standRes = advanceStandSearch(
          st, c, profile, st.spellId, eid, e.ai.position, false, true, 0u,
          grant, budget, brainRng);
      if (standRes.paused)
        return std::nullopt;
      ++st.cursor;
      if (!standRes.found)
        continue;
      if (st.kind == 24u || st.kind == 25u || st.kind == 27u)
        budget -= 1; // Exact control/actor_utility budget charge
      const unsigned castDist =
          strategic_detail::cellChebyshev(standRes.stand, e.ai.position);
      const auto &eMetrics = ctx.metricsOf(eid);
      game::Pe32AiTargetDebuffInput di;
      di.caster = ctx.casterMetrics();
      di.target = eMetrics;
      di.distance = std::int32_t(castDist);
      di.pressured = ctx.wizardPressured;
      di.maxMana = std::int32_t(ctrl->maximumMana);
      di.ctx = ctx.groupCtx;
      di.cast = ctx.makeCastCommon(st.spellId, castDist, standRes.travelTicks);
      game::Pe32AiSpellEvalResult ev{};
      if (st.kind == 23u) {
        const std::int32_t dropTiles = std::max<std::int32_t>(0, e.ai.position.z - 2);
        di.targetAirborne = (dropTiles > 0 || em.status819 > 0u);
        di.expectedDamage = dropTiles > 1 ? dropTiles * 15 : 0;
        di.areaEnemies = ctx.enemyMetrics;
        ev = game::pe32AiScoreEarthbind(di, ctx.aiSlots);
      } else if (st.kind == 24u) {
        di.expectedDamage =
            (46u < sWiz.spells.size() && sWiz.spells[46u].magnitude > 0)
                ? sWiz.spells[46u].magnitude
                : 25;
        di.areaEnemies = ctx.enemyMetrics;
        ev = game::pe32AiScoreGorgonStare(di, ctx.aiSlots);
      } else if (st.kind == 25u) {
        auto lureAllyFilter = game::pe32AiObsFilterForLure(true);
        auto lureEnemyFilter = game::pe32AiObsFilterForLure(false);
        const std::int32_t headOff = std::max<std::int32_t>(0, int(e.height) - 1);
        lureAllyFilter.aimLosZOffset = headOff;
        lureEnemyFilter.aimLosZOffset = headOff;
        di.areaAllies = ctx.collectPe32ObsGroup(ctx.allies, e.ai.position, 20u,
                                                lureAllyFilter, eid);
        di.areaEnemies = ctx.collectPe32ObsGroup(ctx.enemies, e.ai.position, 20u,
                                                 lureEnemyFilter, eid);
        ev = game::pe32AiScoreLure(di, ctx.aiSlots);
      } else if (st.kind == 27u) {
        const auto &subvThreats =
            ctx.threatMetrics.empty() ? ctx.enemyMetrics : ctx.threatMetrics;
        const auto prof = ctx.scoreCreatureProfile(eMetrics, 0.0, subvThreats);
        const std::int32_t subvStr =
            (54u < sWiz.spellMeta.size() && sWiz.spellMeta[54u].strength > 0)
                ? sWiz.spellMeta[54u].strength
                : 30;
        const std::int32_t subvChance = std::int32_t(game::pe32SpellResistChancePct(
            unsigned(std::max<std::int32_t>(1, subvStr)),
            unsigned(std::max<std::int32_t>(0, eMetrics.magicResist))));
        std::int32_t statusBonus = 0;
        auto addBonus = [&](unsigned spId, std::int32_t fallbackCost) {
          const std::int32_t cost =
              spId < sWiz.admission.spells.size()
                  ? std::int32_t(sWiz.admission.spells[spId].cost)
                  : fallbackCost;
          statusBonus += (4 * cost * subvChance) / 100;
        };
        if (ee.mitigation90 > 0u) addBonus(74u, 20);
        if (e.specialVision > 0u) addBonus(85u, 20);
        if (em.timer94 > 0u) addBonus(42u, 20);
        if (em.status778 > 0u) addBonus(82u, 20);
        const unsigned ov = strategic_detail::pe32OverlayMode(e, em);
        if (ov != 0u)
          addBonus(ov == 1u ? 83u : (ov == 2u ? 78u : 84u), 30);
        di.areaAllies = opponentAttackers;
        di.areaEnemies = ctx.enemyMetrics;
        di.creatureProfileScore = prof.finalScore;
        di.spellStrength = subvStr;
        di.statusBonusValue = statusBonus;
        ev = game::pe32AiScoreSubversion(di, ctx.aiSlots);
      } else { // Kind 45 Levitate (80)
        di.expectedDamage = strategic_detail::computePe32DropDamage(
            c, profile, e, e.ai.position.z + 6, e.ai.position.z);
        di.areaAllies = ctx.collectPe32ObsGroup(
            ctx.allies, e.ai.position, 5u,
            game::pe32AiObsFilterForStrictOwnedIn3DRange());
        di.areaEnemies = ctx.collectPe32ObsGroup(
            ctx.enemies, e.ai.position, 5u,
            game::pe32AiObsFilterForNonLevitatingHostiles());
        ev = game::pe32AiScoreLevitate(di, ctx.aiSlots);
      }
      if (ev.admissible) {
        return emitCandidate(eid, e.ai.position, standRes.stand,
                             standRes.travelTicks, false, true,
                             float(ev.finalScore));
      }
    }
    return std::nullopt;
  }

  // -------------------------------------------------------------------------
  // Kind 57: Illusion (86)
  // -------------------------------------------------------------------------
  case 57u: {
    std::int32_t disenchantHostileCount = 0;
    if (43u < sWiz.admission.spells.size()) {
      for (unsigned eo = 0u; eo < 8u; ++eo) {
        if (strategic_detail::isAllied(c, int(st.owner), int(eo)) ||
            !strategic_detail::findOwnerWizardConst(c, int(eo)))
          continue;
        if (sWiz.admission.spells[43u].observed[st.owner][eo] != 0u)
          ++disenchantHostileCount;
      }
    }
    const double summonBase = game::pe32AiComputeSummonBaseScore(
        ctx.friendlyMetrics, ctx.enemyMetrics, ctx.undeadMask, ctx.aiSlots,
        ctx.strengthMods);
    // Exact Chaos.exe 0x00461b19 -> 0x0040f1b0: passes casterContext (threatMetrics)
    // directly without falling back to global enemyMetrics when empty.
    while (st.cursor < st.targets.size()) {
      const unsigned cid = st.targets[st.cursor];
      const auto &cand = c.world.creatures.at(cid);
      if (!actorLiving(cand)) {
        resetStandSearch(st);
        ++st.cursor;
        continue;
      }
      // Exact Chaos.exe 0x00461e24 -> 0x0040b130 -> 0x00415030 -> 0x0040ad00:
      // Spell 86 (Illusion) has LOFType = LOF_STRAIGHTCAST, so require clear shot
      // when targeting another creature.
      const bool needsLos = (cid != st.caster);
      const bool curLos =
          !needsLos ||
          (castCallbacks->clearShot && castCallbacks->clearShot(st.caster, cid));
      const auto standRes = advanceStandSearch(
          st, c, profile, 86u, cid, cand.ai.position, needsLos, curLos, 0u, 50,
          budget, brainRng);
      if (standRes.paused)
        return std::nullopt;
      ++st.cursor;
      if (!standRes.found)
        continue;
      budget -= 1; // Exact owner_campaign_actor_utility.cpp:179
      const unsigned castDist =
          strategic_detail::cellChebyshev(standRes.stand, cand.ai.position);
      const auto prof = ctx.scoreCreatureProfile(ctx.metricsOf(cid), summonBase,
                                                 ctx.threatMetrics);
      game::Pe32AiIllusionInput ii;
      ii.creatureProfileScore = prof.finalScore;
      ii.disenchantHostileCount = disenchantHostileCount;
      ii.ownedGroup = ctx.friendlyMetrics;
      ii.enemyGroup = ctx.enemyMetrics;
      ii.ctx = ctx.groupCtx;
      ii.cast = ctx.makeCastCommon(86u, castDist, standRes.travelTicks);
      const auto ev = game::pe32AiScoreIllusion(ii, ctx.aiSlots);
      if (ev.admissible) {
        return emitCandidate(cid, cand.ai.position, standRes.stand,
                             standRes.travelTicks, false, true,
                             float(ev.finalScore));
      }
    }
    return std::nullopt;
  }

  // -------------------------------------------------------------------------
  // Kinds 17 (Gooey Blob 33) & 19 (Tangle Vine 35)
  // -------------------------------------------------------------------------
  case 17u:
  case 19u: {
    const int entRadius =
        (st.spellId < sWiz.spellMeta.size() && sWiz.spellMeta[st.spellId].radius > 0u)
            ? int(sWiz.spellMeta[st.spellId].radius)
            : 4;
    cs::NativeCreatureGeometry geom(const_cast<cs::Continuation &>(c),
                                    profile.native);
    m::AutonomousCreature probe = wizard;
    probe.width = 1u;
    probe.height = 1u;
    probe.movementKind = 0u;
    auto stepPassable = [&](std::int32_t fx, std::int32_t fy, std::int32_t fz,
                            std::int32_t tx, std::int32_t ty,
                            std::int32_t tz) -> bool {
      if (tx < 1 || tx >= dims.x - 1 || ty < 1 || ty >= dims.y - 1 ||
          tz < 1 || tz >= dims.z - 1)
        return false;
      unsigned cat = 0u;
      const m::Cell from{fx, fy, fz}, to{tx, ty, tz};
      return geom.move(probe, from, to, cat) && geom.ground(probe, to);
    };
    while (st.cursor < st.clusters.size()) {
      const auto &cl = st.clusters[st.cursor];
      if (cl.canFly || cl.members.empty()) {
        resetStandSearch(st);
        ++st.cursor;
        continue;
      }
      const m::Cell clCell{cl.centroid.x, cl.centroid.y, cl.centroid.z};
      const auto approachPath =
          strategic_detail::traceLineCells(clCell, wizard.ai.position, 16u);
      const std::int32_t maxChokeWidth =
          std::max<std::int32_t>(2, (dims.x + dims.y) >> 1);
      const auto choke = game::pe32AiFindChokepointAlongPath(
          approachPath,
          {wizard.ai.position.x, wizard.ai.position.y, wizard.ai.position.z}, 2,
          maxChokeWidth, stepPassable, wrapToroidal ? dims.x : 0,
          wrapToroidal ? dims.y : 0);
      const bool useChoke = choke.found && choke.corridorWidth <= entRadius;
      const m::Cell spellAim =
          useChoke ? m::Cell{choke.cell.x, choke.cell.y, choke.cell.z} : clCell;
      bool allyNear = false;
      for (unsigned aid : ctx.allies) {
        if (strategic_detail::withinRadius(c.world.creatures[aid].ai.position,
                                           spellAim, 3u)) {
          allyNear = true;
          break;
        }
      }
      bool overlapsExisting = false;
      for (const auto &ef : sWiz.effects) {
        if (!ef.active || ef.spell != st.spellId || !ef.extended)
          continue;
        const unsigned dx =
            strategic_detail::cellChebyshev(ef.extended->aim, spellAim);
        const bool warming = (ef.extended->appliedCount == 0u);
        if (warming ? (int(dx) <= entRadius) : (dx <= 1u)) {
          overlapsExisting = true;
          break;
        }
      }
      if (allyNear || overlapsExisting ||
          game::pe32AiCasterWillEnterEffect(
              ctx.casterRouteState, {spellAim.x, spellAim.y, spellAim.z},
              entRadius, mapDims, wrapToroidal)) {
        resetStandSearch(st);
        ++st.cursor;
        continue;
      }
      unsigned targetActor = cl.members.front();
      bool occupiedByEnemy = false;
      for (unsigned mid : cl.members) {
        const auto &mPos = c.world.creatures[mid].ai.position;
        if (mPos.x == spellAim.x && mPos.y == spellAim.y &&
            std::abs(mPos.z - spellAim.z) <= 1) {
          targetActor = mid;
          occupiedByEnemy = true;
          break;
        }
      }
      const auto standRes = advanceStandSearch(
          st, c, profile, st.spellId, targetActor, spellAim, occupiedByEnemy,
          true, 0u, 50, budget, brainRng);
      if (standRes.paused)
        return std::nullopt;
      ++st.cursor;
      if (!standRes.found)
        continue;
      std::vector<game::Pe32AiCreatureMetrics> clMetrics;
      clMetrics.reserve(cl.members.size());
      for (unsigned mid : cl.members)
        clMetrics.push_back(ctx.metricsOf(mid));
      game::Pe32AiAreaSpellInput ai;
      ai.caster = ctx.casterMetrics();
      ai.affectedEnemies = std::move(clMetrics);
      ai.contextEnemies = ctx.enemyMetrics;
      ai.ctx = ctx.groupCtx;
      ai.cast = ctx.makeCastCommon(
          st.spellId,
          strategic_detail::cellChebyshev(standRes.stand, spellAim),
          standRes.travelTicks);
      const auto ev = game::pe32AiScoreEntangling(ai, ctx.aiSlots);
      if (ev.admissible) {
        return emitCandidate(targetActor, spellAim, standRes.stand,
                             standRes.travelTicks, true, true,
                             float(ev.finalScore));
      }
    }
    return std::nullopt;
  }

  // -------------------------------------------------------------------------
  // Kind 20: Bury (38)
  // -------------------------------------------------------------------------
  case 20u: {
    const int buryPower =
        (38u < sWiz.spellMeta.size() && sWiz.spellMeta[38u].damage > 0)
            ? sWiz.spellMeta[38u].damage
            : 35;
    const int buryFalloff =
        (38u < sWiz.spells.size() && sWiz.spells[38u].duration > 0)
            ? sWiz.spells[38u].duration
            : 3;
    const unsigned rad =
        std::min(unsigned(buryPower / std::max(1, buryFalloff)), 9u);
    while (st.cursor < st.targets.size()) {
      const unsigned eid = st.targets[st.cursor];
      const auto &e = c.world.creatures.at(eid);
      if (!actorLiving(e) || e.block723 != 0u ||
          strategic_detail::hasActiveEffectForSpell(
              sWiz, 38u, st.owner, e.ai.position, 4u,
              wrapToroidal ? dims : m::Extent{0, 0, 0})) {
        resetStandSearch(st);
        ++st.cursor;
        continue;
      }
      // Exact Chaos.exe owner_campaign_terrain_spells.cpp:142 (findAreaAim):
      // step 1 tile from target toward caster, probe z-1..z+1 for an open
      // unblocked/unoccupied air tile, and verify areaInRange(from, aim, range)
      // before entering stand search.
      const int buryRange =
          (38u < sWiz.spells.size() && sWiz.spells[38u].range > 0)
              ? sWiz.spells[38u].range
              : 8;
      auto findBuryAim = [&](m::Cell target, m::Cell from) -> std::optional<m::Cell> {
        const int dxRaw = wrapToroidal
                              ? game::pe32TorusSignedDelta(target.x, from.x, dims.x)
                              : (from.x - target.x);
        const int dyRaw = wrapToroidal
                              ? game::pe32TorusSignedDelta(target.y, from.y, dims.y)
                              : (from.y - target.y);
        int ax = target.x + ((dxRaw > 0) - (dxRaw < 0));
        int ay = target.y + ((dyRaw > 0) - (dyRaw < 0));
        if (wrapToroidal && dims.x > 0 && dims.y > 0) {
          ax = ((ax % dims.x) + dims.x) % dims.x;
          ay = ((ay % dims.y) + dims.y) % dims.y;
        } else if (ax < 0 || ax >= dims.x || ay < 0 || ay >= dims.y) {
          return std::nullopt;
        }
        for (int dz = -1; dz <= 1; ++dz) {
          const int az = target.z + dz;
          if (az < 1 || az >= dims.z)
            continue;
          const std::size_t idx =
              (std::size_t(az) * std::size_t(dims.y) + std::size_t(ay)) *
                  std::size_t(dims.x) +
              std::size_t(ax);
          if (idx >= c.native.cells.size())
            continue;
          const auto &cell = c.native.cells[idx];
          const bool blocked = (cell.flags & 0x4000u) != 0u;
          const bool solidCat =
              cell.kind < profile.native.terrain.size() &&
              profile.native.terrain[cell.kind].classification_94 == 0x10;
          if (!blocked && cell.occupant == 0xffffu && cell.kind == 0u && !solidCat) {
            const int rx = (wrapToroidal
                                ? game::pe32TorusSignedDelta(from.x, ax, dims.x)
                                : (ax - from.x)) *
                           32;
            const int ry = (wrapToroidal
                                ? game::pe32TorusSignedDelta(from.y, ay, dims.y)
                                : (ay - from.y)) *
                           32;
            const int rz = (az - from.z) * 16;
            const std::uint32_t dSq =
                (std::uint32_t(rx * rx) + std::uint32_t(ry * ry) + std::uint32_t(rz * rz)) >>
                10u;
            if (int(dSq) <= buryRange * buryRange)
              return m::Cell{ax, ay, az};
            return std::nullopt;
          }
        }
        return std::nullopt;
      };
      const auto aimOpt = findBuryAim(e.ai.position, wizard.ai.position);
      if (!aimOpt) {
        resetStandSearch(st);
        ++st.cursor;
        continue;
      }
      const m::Cell aim = *aimOpt;
      const auto standRes = advanceStandSearch(
          st, c, profile, 38u, st.caster, aim, false, true, 0u, 50, budget,
          brainRng);
      if (standRes.paused)
        return std::nullopt;
      ++st.cursor;
      if (!standRes.found)
        continue;
      const auto wave = strategic_detail::propagateNativeBlastWaveCached(
          c, profile, aim, buryPower, buryFalloff, true);
      std::vector<game::Pe32AiCreatureMetrics> affEnemies, affAllies;
      std::int32_t netImpact = 0;
      auto collectBury = [&](const std::vector<unsigned> &slots, bool allied,
                             std::vector<game::Pe32AiCreatureMetrics> &out) {
        for (unsigned sid : slots) {
          const auto &cr = c.world.creatures[sid];
          if (!actorLiving(cr) || cr.ai.type == 27u || cr.block723 != 0u)
            continue;
          if (allied && cr.ai.owner != int(st.owner))
            continue;
          if (!allied && cr.ai.visible[st.owner] == 0)
            continue;
          const bool undead =
              (cr.ai.physical != 0u) ||
              (cr.ai.type < profile.native.types.size() &&
               profile.native.types[cr.ai.type].isUndead);
          if (!undead || !strategic_detail::withinRadius(cr.ai.position, aim, rad))
            continue;
          const int dx = wrapToroidal
                             ? game::pe32TorusSignedDelta(aim.x, cr.ai.position.x, dims.x)
                             : (cr.ai.position.x - aim.x);
          const int dy = wrapToroidal
                             ? game::pe32TorusSignedDelta(aim.y, cr.ai.position.y, dims.y)
                             : (cr.ai.position.y - aim.y);
          const int dz = (cr.ai.position.z + int(cr.height >> 1)) - aim.z;
          const int exposed =
              (std::abs(dx) <= 9 && std::abs(dy) <= 9 && std::abs(dz) <= 9)
                  ? wave.atOffset(dx, dy, dz)
                  : 0;
          if (exposed <= 0)
            continue;
          const auto &cm = ctx.metricsOf(sid);
          out.push_back(cm);
          if (isWizardSpecies(cr.ai.kind))
            continue;
          const unsigned pct = game::pe32SpellResistChancePct(
              unsigned(exposed), unsigned(std::max(0, cm.magicResist)));
          const std::int32_t imp =
              std::int32_t((pct * unsigned(std::max(0, cm.health))) / 100u);
          netImpact = allied ? (netImpact - imp) : (netImpact + imp);
        }
      };
      collectBury(ctx.enemies, false, affEnemies);
      collectBury(ctx.allies, true, affAllies);
      if (affEnemies.empty())
        continue;
      const unsigned castDist =
          strategic_detail::cellChebyshev(standRes.stand, aim);
      game::Pe32AiAreaSpellInput ai;
      ai.caster = ctx.casterMetrics();
      ai.primaryTarget = ctx.metricsOf(eid);
      ai.distance = std::int32_t(castDist);
      ai.netImpact = netImpact;
      ai.affectedEnemies = std::move(affEnemies);
      ai.affectedAllies = std::move(affAllies);
      ai.contextAllies = opponentAttackers;
      ai.contextEnemies = ctx.enemyMetrics;
      ai.ctx = ctx.groupCtx;
      ai.cast = ctx.makeCastCommon(38u, castDist, standRes.travelTicks);
      const auto ev = game::pe32AiScoreTerrainSpell(true, ai, ctx.aiSlots);
      if (ev.admissible) {
        return emitCandidate(eid, aim, standRes.stand, standRes.travelTicks,
                             true, true, float(ev.finalScore));
      }
    }
    return std::nullopt;
  }

  // -------------------------------------------------------------------------
  // Kind 22: Disenchant (43) — hostile effects then buffed enemies
  // -------------------------------------------------------------------------
  case 22u: {
    const unsigned disPower =
        (43u < sWiz.spellMeta.size() && sWiz.spellMeta[43u].damage > 0)
            ? unsigned(sWiz.spellMeta[43u].damage)
            : ((43u < sWiz.spellMeta.size() && sWiz.spellMeta[43u].strength > 0)
                   ? unsigned(sWiz.spellMeta[43u].strength)
                   : 40u);
    const unsigned disFalloff =
        (43u < sWiz.spells.size() && sWiz.spells[43u].duration > 0)
            ? unsigned(sWiz.spells[43u].duration)
            : 0u;
    const unsigned fallbackRad =
        (43u < sWiz.spellMeta.size() && sWiz.spellMeta[43u].radius > 0u)
            ? sWiz.spellMeta[43u].radius
            : 4u;
    const unsigned disRad =
        disFalloff > 0u ? std::min<unsigned>(disPower / disFalloff, 9u)
                        : std::min<unsigned>(fallbackRad, 9u);
    const unsigned disStr =
        (43u < sWiz.spellMeta.size() && sWiz.spellMeta[43u].strength > 0)
            ? unsigned(sWiz.spellMeta[43u].strength)
            : disPower;
    auto spellCostWeight = [&](unsigned spId, unsigned fallback) -> unsigned {
      if (spId < sWiz.admission.spells.size() &&
          sWiz.admission.spells[spId].cost > 0u)
        return sWiz.admission.spells[spId].cost;
      return fallback;
    };
    unsigned obsIllusions = 0u;
    for (unsigned eid : ctx.enemies) {
      const auto &e = c.world.creatures[eid];
      const auto &em = c.maintenance.at(eid);
      if (e.block7c != 0u || (em.lifespan > 0 && e.block723 == 0u))
        ++obsIllusions;
    }
    const unsigned enemyHpPct = std::min<unsigned>(8u * obsIllusions, 32u);
    auto statusVal = [&](unsigned sid) -> std::int32_t {
      const auto &a = c.world.creatures[sid];
      const auto &am = c.maintenance.at(sid);
      const auto &ae = c.execution.at(sid);
      const auto mr = unsigned(std::max(0, ctx.metricsOf(sid).magicResist));
      const unsigned pct = game::pe32SpellResistChancePct(disStr, mr);
      std::int32_t val = 0;
      if (ae.mitigation90 > 0u) val += std::int32_t((pct * spellCostWeight(74u, 25u)) / 100u);
      if (a.specialVision > 0u) val += std::int32_t((pct * spellCostWeight(85u, 30u)) / 100u);
      if (am.timer94 > 0u) val += std::int32_t((pct * spellCostWeight(42u, 20u)) / 100u);
      if (am.status778 > 0u) val += std::int32_t((pct * spellCostWeight(82u, 20u)) / 100u);
      const unsigned ov = strategic_detail::pe32OverlayMode(a, am);
      if (ov == 1u) val += std::int32_t((pct * spellCostWeight(83u, 35u)) / 100u);
      else if (ov == 2u) val += std::int32_t((pct * spellCostWeight(78u, 35u)) / 100u);
      else if (ov == 3u) val += std::int32_t((pct * spellCostWeight(84u, 30u)) / 100u);
      if (am.status77c > 0u) val -= std::int32_t((pct * spellCostWeight(68u, 20u)) / 100u);
      if (am.flight110 > 0u) val -= std::int32_t((pct * spellCostWeight(44u, 20u)) / 100u);
      if (am.status780 > 0u) val -= std::int32_t((pct * spellCostWeight(50u, 25u)) / 100u);
      if (am.status114 > 0u) val -= std::int32_t((pct * spellCostWeight(46u, 30u)) / 100u);
      return val;
    };

    auto scoreDisenchant = [&](unsigned targetSlot, m::Cell aim,
                               std::optional<unsigned> primaryEnemy,
                               std::int32_t effectBonus,
                               const StandSearchStepResult &sr)
        -> std::optional<float> {
      std::int32_t net = effectBonus;
      for (unsigned eid : ctx.enemies) {
        const auto &e = c.world.creatures[eid];
        if (!strategic_detail::withinRadius(e.ai.position, aim, disRad))
          continue;
        if (enemyHpPct > 0u)
          net += std::int32_t((e.ai.health * enemyHpPct) / 100u);
        net += 2 * statusVal(eid);
      }
      for (unsigned aid : ctx.allies) {
        const auto &a = c.world.creatures[aid];
        const auto &am = c.maintenance.at(aid);
        if (!strategic_detail::withinRadius(a.ai.position, aim, disRad))
          continue;
        const bool alliedIllusion =
            (a.block7c != 0u) || (am.lifespan > 0 && a.block723 == 0u);
        if (alliedIllusion)
          net -= std::int32_t(a.ai.health);
        else
          net -= 2 * statusVal(aid);
      }
      game::Pe32AiAreaSpellInput ai;
      ai.caster = ctx.casterMetrics();
      if (primaryEnemy)
        ai.primaryTarget = ctx.metricsOf(*primaryEnemy);
      ai.netImpact = net;
      ai.contextAllies = ctx.wizardAreaAllies;
      ai.contextEnemies = ctx.enemyMetrics;
      ai.ctx = ctx.groupCtx;
      ai.cast = ctx.makeCastCommon(
          43u, strategic_detail::cellChebyshev(sr.stand, aim), sr.travelTicks);
      const auto ev = game::pe32AiScoreTerrainSpell(false, ai, ctx.aiSlots);
      if (ev.admissible) {
        return emitCandidate(targetSlot, aim, sr.stand, sr.travelTicks, true,
                             true, float(ev.finalScore));
      }
      return std::nullopt;
    };

    while (st.phase == 0u && st.cursor < st.effectIndices.size()) {
      const unsigned ei = st.effectIndices[st.cursor];
      if (ei >= sWiz.effects.size() || !sWiz.effects[ei].active ||
          !sWiz.effects[ei].extended) {
        resetStandSearch(st);
        ++st.cursor;
        continue;
      }
      const m::Cell aim = sWiz.effects[ei].extended->aim;
      const auto sr = advanceStandSearch(st, c, profile, 43u, st.caster, aim,
                                         false, true, 0u, 50, budget, brainRng);
      if (sr.paused)
        return std::nullopt;
      ++st.cursor;
      if (!sr.found)
        continue;
      if (auto sc = scoreDisenchant(st.caster, aim, std::nullopt, 60, sr))
        return sc;
    }
    if (st.phase == 0u) {
      st.phase = 1u;
      st.cursor = 0u;
      resetStandSearch(st);
    }
    while (st.phase == 1u && st.cursor < st.targets.size()) {
      const unsigned eid = st.targets[st.cursor];
      const auto &e = c.world.creatures.at(eid);
      if (!actorLiving(e)) {
        resetStandSearch(st);
        ++st.cursor;
        continue;
      }
      const auto sr = advanceStandSearch(st, c, profile, 43u, eid, e.ai.position,
                                         false, true, 0u, 50, budget, brainRng);
      if (sr.paused)
        return std::nullopt;
      ++st.cursor;
      if (!sr.found)
        continue;
      if (auto sc = scoreDisenchant(eid, e.ai.position, eid, 0, sr))
        return sc;
    }
    return std::nullopt;
  }

  // -------------------------------------------------------------------------
  // Kinds 29 (Fire 58) & 31 (Super Fireball 62)
  // -------------------------------------------------------------------------
  case 29u:
  case 31u: {
    const bool isFire = (st.kind == 29u);
    const unsigned rad =
        (st.spellId < sWiz.spellMeta.size() && sWiz.spellMeta[st.spellId].radius > 0u)
            ? sWiz.spellMeta[st.spellId].radius
            : 4u;
    const std::int32_t baseDmg =
        (st.spellId < sWiz.spells.size() && sWiz.spells[st.spellId].magnitude > 0)
            ? sWiz.spells[st.spellId].magnitude
            : (isFire ? 25 : 35);
    const unsigned safetyRad = isFire ? (rad + 1u) : 0u;

    auto scoreFireAim = [&](unsigned targetSlot, m::Cell aim,
                            std::optional<unsigned> primaryEnemy,
                            const StandSearchStepResult &sr)
        -> std::optional<float> {
      const unsigned castDist =
          strategic_detail::cellChebyshev(sr.stand, aim);
      if (isFire) {
        const auto affEnemies = ctx.collectPe32ObsGroup(
            ctx.enemies, aim, rad, game::pe32AiObsFilterForHostilesIn3DRange());
        const auto affAllies = ctx.collectPe32ObsGroup(
            ctx.allies, aim, rad, game::pe32AiObsFilterForStrictOwnedIn3DRange());
        if (affEnemies.empty())
          return std::nullopt;
        std::int32_t net = 0, wizHits = 0;
        for (const auto &ae : affEnemies) {
          net += baseDmg;
          if (ae.isWizard)
            ++wizHits;
        }
        for (const auto &aa : affAllies) {
          (void)aa;
          net -= (3 * baseDmg) / 2;
        }
        game::Pe32AiAreaSpellInput ai;
        ai.caster = ctx.casterMetrics();
        if (primaryEnemy)
          ai.primaryTarget = ctx.metricsOf(*primaryEnemy);
        ai.distance = std::int32_t(castDist);
        ai.netImpact = net;
        ai.wizardHits = wizHits;
        ai.affectedEnemies = affEnemies;
        ai.affectedAllies = affAllies;
        ai.contextAllies = ctx.wizardAreaAllies;
        ai.contextEnemies = ctx.enemyMetrics;
        ai.ctx = ctx.groupCtx;
        ai.cast = ctx.makeCastCommon(58u, castDist, sr.travelTicks);
        const auto ev = game::pe32AiScoreFire(ai, ctx.aiSlots);
        if (ev.admissible) {
          return emitCandidate(targetSlot, aim, sr.stand, sr.travelTicks, true,
                               true, float(ev.finalScore));
        }
        return std::nullopt;
      }

      // Super Fireball (62)
      const std::int32_t falloff =
          std::max<std::int32_t>(1, baseDmg / std::int32_t(std::max(1u, rad)));
      const auto wave = strategic_detail::propagateNativeBlastWaveCached(
          c, profile, aim, baseDmg, falloff, false);
      auto waveDmgAt = [&](m::Cell pos) -> std::int32_t {
        const int dx = game::pe32TorusSignedDelta(pos.x, aim.x, dims.x);
        const int dy = game::pe32TorusSignedDelta(pos.y, aim.y, dims.y);
        const int dz = pos.z - aim.z;
        if (std::abs(dx) <= 9 && std::abs(dy) <= 9 && std::abs(dz) <= 9)
          return wave.atOffset(dx, dy, dz);
        return 0;
      };
      std::int32_t netImpact = 0;
      for (unsigned oeid : ctx.enemies) {
        const auto &oe = c.world.creatures[oeid];
        if (strategic_detail::cellChebyshev(oe.ai.position, aim) > rad)
          continue;
        const std::int32_t dmg = waveDmgAt(oe.ai.position);
        if (dmg <= 0)
          continue;
        const std::int32_t hp = std::int32_t(oe.ai.health);
        netImpact += (hp < dmg) ? (2 * hp) : dmg;
      }
      for (unsigned aid : ctx.allies) {
        const auto &a = c.world.creatures[aid];
        const m::Cell pos = (aid == st.caster) ? sr.stand : a.ai.position;
        if (strategic_detail::cellChebyshev(pos, aim) > rad)
          continue;
        const std::int32_t dmg = waveDmgAt(pos);
        if (dmg <= 0)
          continue;
        const std::int32_t hp = std::int32_t(a.ai.health);
        if (aid == st.caster)
          netImpact -= dmg * ((hp / 2 <= dmg) ? 200 : 20);
        else
          netImpact -= (hp < dmg) ? (2 * hp) : dmg;
      }
      const std::int32_t hostileTotems = game::pe32AiCountTotemsInRange(
          ctx.activeTotemEntries, {aim.x, aim.y, aim.z}, int(rad), true,
          mapDims, wrapToroidal);
      const std::int32_t alliedTotems = game::pe32AiCountTotemsInRange(
          ctx.activeTotemEntries, {aim.x, aim.y, aim.z}, int(rad), false,
          mapDims, wrapToroidal);
      netImpact += (hostileTotems - alliedTotems) * baseDmg;
      if (netImpact <= 0)
        return std::nullopt;
      game::Pe32AiAreaSpellInput ai;
      ai.caster = ctx.casterMetrics();
      if (primaryEnemy)
        ai.primaryTarget = ctx.metricsOf(*primaryEnemy);
      ai.netImpact = netImpact;
      ai.contextAllies = opponentAttackers;
      ai.contextEnemies = ctx.enemyMetrics;
      ai.ctx = ctx.groupCtx;
      ai.cast = ctx.makeCastCommon(62u, castDist, sr.travelTicks);
      const auto ev = game::pe32AiScoreSuperFireball(ai, ctx.aiSlots);
      if (ev.admissible) {
        return emitCandidate(targetSlot, aim, sr.stand, sr.travelTicks, true,
                             true, float(ev.finalScore));
      }
      return std::nullopt;
    };

    if (!isFire) {
      while (st.phase == 0u && st.cursor < st.effectIndices.size()) {
        const unsigned ei = st.effectIndices[st.cursor];
        if (ei >= sWiz.effects.size() || !sWiz.effects[ei].active ||
            !sWiz.effects[ei].extended) {
          resetStandSearch(st);
          ++st.cursor;
          continue;
        }
        const m::Cell aim = sWiz.effects[ei].extended->aim;
        if (game::pe32AiCasterWillEnterEffect(
                ctx.casterRouteState, {aim.x, aim.y, aim.z}, int(rad + 1u),
                mapDims, wrapToroidal)) {
          resetStandSearch(st);
          ++st.cursor;
          continue;
        }
        const auto sr = advanceStandSearch(st, c, profile, 62u, st.caster, aim,
                                           false, true, rad + 1u, 50, budget,
                                           brainRng);
        if (sr.paused)
          return std::nullopt;
        ++st.cursor;
        if (!sr.found)
          continue;
        if (auto sc = scoreFireAim(st.caster, aim, std::nullopt, sr))
          return sc;
      }
      if (st.phase == 0u) {
        st.phase = 1u;
        st.cursor = 0u;
        resetStandSearch(st);
      }
    }
    while (st.cursor < st.targets.size()) {
      const unsigned eid = st.targets[st.cursor];
      const auto &e = c.world.creatures.at(eid);
      if (!actorLiving(e) ||
          (isFire && strategic_detail::hasActiveEffectForSpell(
                         sWiz, 58u, st.owner, e.ai.position, 4u,
                         wrapToroidal ? dims : m::Extent{0, 0, 0}))) {
        resetStandSearch(st);
        ++st.cursor;
        continue;
      }
      const m::Cell aim = e.ai.position;
      if (isFire &&
          game::pe32AiCasterWillEnterEffect(ctx.casterRouteState,
                                            {aim.x, aim.y, aim.z},
                                            int(safetyRad), mapDims, wrapToroidal)) {
        resetStandSearch(st);
        ++st.cursor;
        continue;
      }
      const auto sr = advanceStandSearch(st, c, profile, st.spellId, eid, aim,
                                         false, true, safetyRad, 50, budget,
                                         brainRng);
      if (sr.paused)
        return std::nullopt;
      ++st.cursor;
      if (!sr.found)
        continue;
      if (auto sc = scoreFireAim(eid, aim, eid, sr))
        return sc;
    }
    return std::nullopt;
  }

  // -------------------------------------------------------------------------
  // Kinds 32 (Pestilence 65), 40 (Tornado 75), 41 (Terror 76),
  //       42 (Magic Mist 77), 46 (Judgement 81)
  // -------------------------------------------------------------------------
  case 32u:
  case 40u:
  case 41u:
  case 42u:
  case 46u: {
    const unsigned rad =
        (st.spellId < sWiz.spellMeta.size() && sWiz.spellMeta[st.spellId].radius > 0u)
            ? sWiz.spellMeta[st.spellId].radius
            : 4u;
    const bool selfHarming = (st.kind == 32u || st.kind == 40u);
    const unsigned safetyRad = selfHarming ? (rad + 1u) : 0u;
    const int grant = initialStandGrantForKind(st.kind);
    while (st.cursor < st.targets.size()) {
      const unsigned eid = st.targets[st.cursor];
      const auto &e = c.world.creatures.at(eid);
      if (!actorLiving(e) ||
          strategic_detail::hasActiveEffectForSpell(
              sWiz, st.spellId, st.owner, e.ai.position, 4u,
              wrapToroidal ? dims : m::Extent{0, 0, 0})) {
        resetStandSearch(st);
        ++st.cursor;
        continue;
      }
      m::Cell aim = e.ai.position;
      if (st.kind == 32u) {
        const auto placed = ctx.tryFindTotemHazardCell(e.ai.position, 65u);
        if (!placed) {
          resetStandSearch(st);
          ++st.cursor;
          continue;
        }
        aim = *placed;
      }
      if (selfHarming &&
          game::pe32AiCasterWillEnterEffect(ctx.casterRouteState,
                                            {aim.x, aim.y, aim.z},
                                            int(safetyRad), mapDims, wrapToroidal)) {
        resetStandSearch(st);
        ++st.cursor;
        continue;
      }
      const auto sr = advanceStandSearch(st, c, profile, st.spellId, eid, aim,
                                         false, true, safetyRad, grant, budget,
                                         brainRng);
      if (sr.paused)
        return std::nullopt;
      ++st.cursor;
      if (!sr.found)
        continue;
      if (st.kind == 40u || st.kind == 41u || st.kind == 42u)
        budget -= 1; // Exact area / ground_effects budget charge
      std::vector<game::Pe32AiCreatureMetrics> affEnemies, affAllies;
      if (st.kind == 32u) {
        affEnemies = ctx.collectPe32ObsGroup(
            ctx.enemies, aim, rad, game::pe32AiObsFilterForPestilence(false));
        affAllies = ctx.collectPe32ObsGroup(
            ctx.allies, aim, rad, game::pe32AiObsFilterForPestilence(true));
      } else if (st.kind == 41u) {
        affEnemies = ctx.collectPe32ObsGroup(
            ctx.enemies, aim, rad, game::pe32AiObsFilterForTerror());
        affAllies = ctx.collectMetricsNear(ctx.allies, aim, rad);
      } else if (st.kind == 42u) {
        affEnemies = ctx.collectPe32ObsGroup(
            ctx.enemies, aim, rad, game::pe32AiObsFilterForMagicMist(false));
        affAllies = ctx.collectPe32ObsGroup(
            ctx.allies, aim, rad, game::pe32AiObsFilterForMagicMist(true));
      } else {
        affEnemies = ctx.collectPe32ObsGroup(
            ctx.enemies, aim, rad, game::pe32AiObsFilterForHostilesIn3DRange());
        affAllies = ctx.collectPe32ObsGroup(
            ctx.allies, aim, rad, game::pe32AiObsFilterForStrictOwnedIn3DRange());
      }
      if (affEnemies.empty())
        continue;
      const unsigned castDist =
          strategic_detail::cellChebyshev(sr.stand, aim);
      game::Pe32AiAreaSpellInput ai;
      ai.caster = ctx.casterMetrics();
      ai.primaryTarget = ctx.metricsOf(eid);
      ai.distance = std::int32_t(castDist);
      ai.pressured = ctx.wizardPressured;
      ai.knowsCure = ctrl->learned[41u];
      ai.maxMana = std::int32_t(ctrl->maximumMana);
      ai.affectedEnemies = std::move(affEnemies);
      ai.affectedAllies = std::move(affAllies);
      ai.contextAllies = opponentAttackers;
      ai.contextEnemies = ctx.enemyMetrics;
      ai.ctx = ctx.groupCtx;
      ai.cast = ctx.makeCastCommon(st.spellId, castDist, sr.travelTicks);
      game::Pe32AiSpellEvalResult ev{};
      if (st.kind == 32u) {
        ev = game::pe32AiScorePestilence(ai, ctx.aiSlots);
      } else if (st.kind == 40u) {
        ev = game::pe32AiScoreTornado(ai, ctx.aiSlots);
      } else if (st.kind == 41u) {
        ev = game::pe32AiScoreTerror(ai, ctx.aiSlots);
      } else if (st.kind == 42u) {
        ev = game::pe32AiScoreMagicMist(ai, ctx.aiSlots);
      } else { // Kind 46 Judgement (81)
        const unsigned power =
            (81u < sWiz.spellMeta.size() && sWiz.spellMeta[81u].strength > 0)
                ? unsigned(sWiz.spellMeta[81u].strength)
                : 40u;
        std::int32_t benefit = 0;
        for (const auto &ae : ai.affectedEnemies) {
          if (ae.isWizard)
            continue;
          const unsigned pct = game::pe32SpellResistChancePct(
              power, unsigned(std::max(0, ae.magicResist)));
          benefit +=
              std::int32_t((pct * unsigned(std::max(0, ae.health))) / 100u);
        }
        ai.netImpact = benefit;
        ev = game::pe32AiScoreJudgement(ai, ctx.aiSlots);
      }
      if (ev.admissible) {
        return emitCandidate(eid, aim, sr.stand, sr.travelTicks, true, true,
                             float(ev.finalScore));
      }
    }
    return std::nullopt;
  }

  // -------------------------------------------------------------------------
  // Kind 33: Sloth (68) — +-60 deg forward cone AoE
  // -------------------------------------------------------------------------
  case 33u: {
    const int slothRadius =
        int(68u < sWiz.spellMeta.size() && sWiz.spellMeta[68u].radius > 0u
                ? sWiz.spellMeta[68u].radius
                : 5u);
    std::vector<game::Pe32AiSlothCandidate> enemySlothCands, allySlothCands;
    for (unsigned eid : ctx.enemies) {
      const auto &e = c.world.creatures[eid];
      enemySlothCands.push_back(
          {eid, e.ai.position.x, e.ai.position.y, e.ai.position.z,
           c.maintenance.at(eid).status77c > 0u});
    }
    for (unsigned aid : ctx.allies) {
      if (aid == st.caster)
        continue;
      const auto &a = c.world.creatures[aid];
      allySlothCands.push_back(
          {aid, a.ai.position.x, a.ai.position.y, a.ai.position.z,
           c.maintenance.at(aid).status77c > 0u});
    }
    while (st.cursor < st.targets.size()) {
      const unsigned eid = st.targets[st.cursor];
      const auto &e = c.world.creatures.at(eid);
      if (!actorLiving(e) ||
          strategic_detail::hasActiveEffectForSpell(sWiz, 68u, st.owner,
                                                    e.ai.position, 4u)) {
        resetStandSearch(st);
        ++st.cursor;
        continue;
      }
      const auto sr = advanceStandSearch(st, c, profile, 68u, eid, e.ai.position,
                                         false, true, 0u, 50, budget, brainRng);
      if (sr.paused)
        return std::nullopt;
      ++st.cursor;
      if (!sr.found)
        continue;
      budget -= 1; // Exact owner_campaign_ground_effects.cpp
      const game::Pe32AiGridCell standCell{sr.stand.x, sr.stand.y, sr.stand.z};
      const game::Pe32AiGridCell aimCell{e.ai.position.x, e.ai.position.y,
                                         e.ai.position.z};
      const auto hitEnemies = game::pe32AiCollectSlothConeTargets(
          standCell, aimCell, slothRadius, enemySlothCands,
          wrapToroidal ? dims.x : 0, wrapToroidal ? dims.y : 0);
      if (hitEnemies.empty())
        continue;
      const auto hitAllies = game::pe32AiCollectSlothConeTargets(
          standCell, aimCell, slothRadius, allySlothCands,
          wrapToroidal ? dims.x : 0, wrapToroidal ? dims.y : 0);
      std::vector<game::Pe32AiCreatureMetrics> hitEnemyM, hitAllyM;
      for (unsigned sid : hitEnemies)
        hitEnemyM.push_back(ctx.metricsOf(sid));
      for (unsigned sid : hitAllies)
        hitAllyM.push_back(ctx.metricsOf(sid));
      const unsigned castDist =
          strategic_detail::cellChebyshev(sr.stand, e.ai.position);
      game::Pe32AiAreaSpellInput ai;
      ai.caster = ctx.casterMetrics();
      ai.distance = std::int32_t(castDist);
      ai.pressured = ctx.wizardPressured;
      ai.affectedAllies = std::move(hitAllyM);
      ai.affectedEnemies = std::move(hitEnemyM);
      ai.contextAllies = ctx.wizardAreaAllies;
      ai.contextEnemies = ctx.enemyMetrics;
      ai.ctx = ctx.groupCtx;
      ai.cast = ctx.makeCastCommon(68u, castDist, sr.travelTicks);
      const auto ev = game::pe32AiScoreSloth(ai, ctx.aiSlots);
      if (ev.admissible) {
        return emitCandidate(eid, e.ai.position, sr.stand, sr.travelTicks, true,
                             true, float(ev.finalScore));
      }
    }
    return std::nullopt;
  }

  // -------------------------------------------------------------------------
  // Kinds 34 (Totem of Life 69), 35 (Guardian 70),
  //       55 (Totem of Fear 91), 56 (Lorelei 92)
  // -------------------------------------------------------------------------
  case 34u:
  case 35u:
  case 55u:
  case 56u: {
    const unsigned tRad =
        (st.spellId < sWiz.spellMeta.size() && sWiz.spellMeta[st.spellId].radius > 0u)
            ? sWiz.spellMeta[st.spellId].radius
            : 6u;
    const unsigned exclRad =
        (st.kind == 34u) ? (tRad + 5u) : ((st.kind == 55u || st.kind == 56u) ? tRad * 2u : tRad);
    const unsigned safetyRad = (st.kind == 56u) ? tRad : 0u;
    const bool hasFollowup =
        ctrl->learned[34u] || ctrl->learned[58u] || ctrl->learned[62u] ||
        ctrl->learned[75u] || ctrl->learned[88u];

    const int castRange =
        (st.spellId < sWiz.spells.size() && sWiz.spells[st.spellId].range > 0)
            ? sWiz.spells[st.spellId].range
            : 8;
    auto inCastRange = [&](m::Cell pt) -> bool {
      const int dx = (wrapToroidal
                          ? game::pe32TorusSignedDelta(wizard.ai.position.x, pt.x, dims.x)
                          : (pt.x - wizard.ai.position.x)) *
                     32;
      const int dy = (wrapToroidal
                          ? game::pe32TorusSignedDelta(wizard.ai.position.y, pt.y, dims.y)
                          : (pt.y - wizard.ai.position.y)) *
                     32;
      const int dz = (pt.z - wizard.ai.position.z) * 16;
      const std::uint32_t distSq =
          (std::uint32_t(dx * dx) + std::uint32_t(dy * dy) + std::uint32_t(dz * dz)) >>
          10u;
      return int(distSq) <= castRange * castRange;
    };

    while (st.cursor < st.clusters.size()) {
      const bool regionalCluster =
          (st.kind == 56u) ||
          ((st.kind == 35u || st.kind == 55u) && int(st.cursor) < st.eyeProbes);
      const auto &cl = st.clusters[st.cursor];
      const m::Cell clCell{cl.centroid.x, cl.centroid.y, cl.centroid.z};
      // Exact Chaos.exe owner_campaign_summon_effects.cpp:250: areaInRange(from, origin, castRange)
      // before placement / stand search.
      if (!inCastRange(clCell)) {
        resetStandSearch(st);
        ++st.cursor;
        continue;
      }
      // Exact Chaos.exe 0x00412fc0 / owner_campaign_summon_effects.cpp:253:
      // skip cluster when no valid totem placement cell (headroom 6/7) exists.
      const auto placedOpt = ctx.tryFindTotemHazardCell(clCell, st.spellId);
      if (!placedOpt) {
        resetStandSearch(st);
        ++st.cursor;
        continue;
      }
      const m::Cell placeCell = *placedOpt;
      if (strategic_detail::hasActiveEffectForSpell(sWiz, st.spellId, st.owner,
                                                    placeCell, exclRad)) {
        resetStandSearch(st);
        ++st.cursor;
        continue;
      }
      if (st.kind == 56u &&
          strategic_detail::withinRadius(wizard.ai.position, placeCell, tRad)) {
        resetStandSearch(st);
        ++st.cursor;
        continue;
      }
      const auto sr = advanceStandSearch(st, c, profile, st.spellId, st.caster,
                                         placeCell, false, true, safetyRad, 50,
                                         budget, brainRng);
      if (sr.paused)
        return std::nullopt;
      ++st.cursor;
      if (!sr.found)
        continue;
      game::Pe32AiTotemInput ti;
      ti.kind = static_cast<game::Pe32AiTotemSpellKind>(st.spellId);
      ti.regionalPlacement = regionalCluster;
      ti.casterDanger = ctx.casterDanger;
      ti.maxMana = std::int32_t(ctrl->maximumMana);
      ti.hasFollowupSpell = hasFollowup;
      ti.pressured = ctx.wizardPressured;
      for (const auto &ef : sWiz.effects) {
        if (!ef.active || !ef.extended ||
            !strategic_detail::withinRadius(ef.extended->aim, placeCell, tRad))
          continue;
        const bool alliedEf =
            strategic_detail::isAllied(c, int(st.owner), int(ef.extended->owner));
        if (ef.spell == 92u) ti.overlapLorelei = true;
        else if (ef.spell == 70u && alliedEf) ti.overlapAlliedGuardian = true;
        else if (ef.spell == 70u && !alliedEf) ti.overlapEnemyGuardian = true;
        else if (ef.spell == 65u) ti.overlapPestilence = true;
      }
      if (st.kind == 56u && ti.overlapEnemyGuardian)
        continue;
      if (st.kind == 34u) {
        std::int32_t healBenefit = 0;
        for (unsigned aid : ctx.allies) {
          const auto &a = c.world.creatures[aid];
          if (!strategic_detail::withinRadius(a.ai.position, placeCell, tRad))
            continue;
          const auto &am = c.maintenance.at(aid);
          const bool isWiz = isWizardSpecies(a.ai.kind);
          if (a.ai.health < a.ai.maximumHealth) {
            const auto miss = std::int32_t(a.ai.maximumHealth - a.ai.health);
            healBenefit += isWiz ? miss : (miss / 2);
          }
          if (am.status8d5 > 0u || am.status114 > 0u)
            healBenefit += isWiz ? 20 : 10;
        }
        ti.totemHealingBenefit = healBenefit;
      }
      if (st.kind == 34u || st.kind == 35u) {
        ti.affectedAllies = ctx.collectPe32ObsGroup(
            ctx.allies, placeCell, tRad, game::pe32AiObsFilterForTotem(true));
        ti.affectedEnemies = ctx.collectPe32ObsGroup(
            ctx.enemies, placeCell, tRad, game::pe32AiObsFilterForTotem(false));
      } else {
        ti.affectedAllies = ctx.collectMetricsNear(ctx.allies, placeCell, tRad);
        ti.affectedEnemies = ctx.collectMetricsNear(ctx.enemies, placeCell, tRad);
      }
      if (st.kind == 56u && ti.affectedEnemies.empty())
        continue;
      if (ti.affectedEnemies.empty() && ti.affectedAllies.empty())
        continue;
      ti.ctx = ctx.groupCtx;
      ti.cast = ctx.makeCastCommon(
          st.spellId, strategic_detail::cellChebyshev(sr.stand, placeCell),
          sr.travelTicks);
      const auto ev = game::pe32AiScoreTotemEffect(ti, ctx.aiSlots);
      if (ev.admissible) {
        return emitCandidate(st.caster, placeCell, sr.stand, sr.travelTicks,
                             true, true, float(ev.finalScore));
      }
    }
    return std::nullopt;
  }

  default:
    return std::nullopt;
  }
}

void saveBrain1SpellWinner(
    const Pe32DualOwnerBrain::Brain1SpellScanState &st,
    std::optional<Pe32DualOwnerBrain::Brain1SpellCandidate> &winner) {
  winner = st.candidate;
}

int installBrain1SpellLifetime(
    Pe32DualOwnerBrain::InstalledTask::Brain1SpellTask &bt,
    cs::Continuation &c, const Profile &profile,
    m::OwnedCreatureCommands &commands) {
  const auto &plan = bt.plan;
  bt.issued = false;
  bt.cooldown = 0u;
  bt.hasSavedOrder = false;

  if (plan.caster >= c.world.creatures.size() ||
      !actorLiving(c.world.creatures[plan.caster]))
    return 1;

  auto &wiz = c.world.creatures[plan.caster];
  // Exact Chaos.exe 0x004620b0 / owner_campaign_summon_effects.cpp:289:
  // stand-search spell tasks unconditionally snapshot the previous order and
  // issue Creature::OrderMove(winner.stand) on install (even when already at
  // winner.stand, halting an in-progress move so Execute casts immediately).
  if (plan.usesStandSearch) {
    if (wiz.ai.behavior == 1u) {
      bt.hasSavedOrder = true;
      bt.savedBehavior = 1u;
    } else if (wiz.ai.behavior == 2u && !(wiz.destination == wiz.ai.position) &&
               !(wiz.destination == plan.stand)) {
      bt.hasSavedOrder = true;
      bt.savedBehavior = 2u;
      bt.savedDestination = wiz.destination;
    } else if (wiz.ai.behavior == 3u && wiz.ai.target >= 0) {
      bt.hasSavedOrder = true;
      bt.savedBehavior = 3u;
      bt.savedTarget = wiz.ai.target;
    }
    commands.move(wiz, plan.stand);
  }

  const int rot = plan.usesStandSearch
                      ? standRotationPenalty(c, profile, plan.caster)
                      : 0;
  const int moveTime = plan.travelTicks + rot;
  const int baseWait = std::max(moveTime, std::max(0, plan.wait));

  switch (plan.kind) {
  case 16u: // Spying Eye: max(move, wait) + 30
  case 26u: // Raise Dead: max(move, wait) + 30
  case 29u: // Fire: max(move, wait) + 30
  case 31u: // Super Fireball: max(move, wait) + 30
  case 33u: // Sloth: max(move, wait) + 30
  case 35u: // Guardian: max(move, wait) + 30
  case 41u: // Terror: max(move, wait) + 30
  case 42u: // Magic Mist: max(move, wait) + 30
  case 46u: // Judgement: max(move, wait) + 30
  case 57u: // Illusion: max(move, wait) + 30
    return std::max(1, baseWait + 30);
  case 17u: // Gooey Blob: max(move, wait) + 50
  case 20u: // Bury: max(move, wait) + 50
  case 32u: // Pestilence: max(move, wait) + 50
  case 34u: // Totem of Life: max(move, wait) + 50 (owner_campaign_summon_effects)
  case 40u: // Tornado: max(move, wait) + 50
  case 55u: // Totem of Fear: max(move, wait) + 50
  case 56u: // Lorelei: max(move, wait) + 50
    return std::max(1, baseWait + 50);
  case 19u: // Tangle Vine: max(move, wait) + 12
    return std::max(1, baseWait + 12);
  case 18u: // Meteor Shower: wait + 10
  case 50u: // Storm Lightning: wait + 10
    return std::max(1, std::max(0, plan.wait) + 10);
  case 22u: // Disenchant: max(move, wait) + 60
    return std::max(1, baseWait + 60);
  case 28u: // Teleport: wait + 25
    return std::max(1, std::max(0, plan.wait) + 25);
  case 37u: // Lightning: wait + interval * count + 10
    return std::max(1, std::max(0, plan.wait) + 20);
  case 36u: // Fireball: max(move, wait) + flight
  case 38u: // Magic Sphere: max(move, wait) + flight
    return std::max(
        1, baseWait + int(std::max(1u, flightTicksBetween(c, plan.stand,
                                                          plan.target, 22u))));
  case 49u: // Chain Lightning: max(move, wait) + 5 * jumpCount
    return std::max(1, baseWait + 20);
  case 23u: // Earthbind: max(move, wait) + 5 + flight
    return std::max(
        1, baseWait + 5 + int(flightTicksBetween(c, plan.stand, plan.target, 22u)));
  case 24u: // Gorgon Stare: max(move, wait) + flight + 18
    return std::max(
        1, baseWait + 18 + int(flightTicksBetween(c, plan.stand, plan.target, 22u)));
  case 27u: // Subversion: max(move, wait) + flight + 15
    return std::max(
        1, baseWait + 15 + int(flightTicksBetween(c, plan.stand, plan.target, 22u)));
  case 25u: // Lure: max(move, wait) + 15 + heightDelay
    return std::max(1, baseWait + 15 + wizardHeightDelay(c, plan.target));
  case 45u: // Levitate: max(move, wait) + 10 + heightDelay
    return std::max(1, baseWait + 10 + wizardHeightDelay(c, plan.target));
  case 39u: // Iron Skin: wait + 8 + heightDelay
    return std::max(1, std::max(0, plan.wait) + 8 + wizardHeightDelay(c, plan.target));
  case 21u: // Cure
  case 30u: // Unsummon
  case 43u: // Scythian Bow
  case 44u: // Lucifer's Farewell
  case 47u: // Excalibur
  case 48u: // Ornithopter
  case 51u: // Invisibility
  case 52u: // Blood Lust
  case 53u: // Self Haste
    return std::max(1, std::max(0, plan.wait) + 5 + wizardHeightDelay(c, plan.target));
  case 54u: // Group Haste: wait + targets.size() * 10 + 5 + heightDelay(caster)
    return std::max(1, std::max(0, plan.wait) +
                           int(plan.groupTargets.size()) * 10 + 5 +
                           wizardHeightDelay(c, plan.caster));
  case 58u: // Script Cast: max(travel, wait) + 20 + rotation
    return std::max(1, baseWait + 20);
  default:
    return std::max(1, baseWait + 20);
  }
}

void executeBrain1SpellTask(Pe32DualOwnerBrain::InstalledTask &task,
                            cs::Continuation &c, const Profile &profile,
                            m::OwnedCreatureCommands &commands,
                            const Pe32DualBrainCastCallbacks *castCallbacks,
                            const Pe32DualBrainScriptCastBridge *scriptCastBridge) {
  if (!task.brain1Spell || !castCallbacks || !castCallbacks->castSpell)
    return;
  auto &bt = *task.brain1Spell;
  auto &plan = bt.plan;
  if (plan.caster >= c.world.creatures.size() ||
      !actorLiving(c.world.creatures[plan.caster])) {
    task.complete = true;
    return;
  }

  auto &casterA = c.world.creatures[plan.caster];
  const auto dims = c.world.dimensions;
  const bool wrapToroidal = profile.navigationSeal.empty();

  // -------------------------------------------------------------------------
  // Kind 54: Group Haste multi-target queue (owner_campaign_group_haste.cpp)
  // -------------------------------------------------------------------------
  if (plan.kind == 54u) {
    if (bt.cooldown > 0u) {
      --bt.cooldown;
      return;
    }
    if (plan.groupTargets.empty()) {
      if (bt.issued)
        return; // Hold until expiry.
      task.complete = true;
      return;
    }
    if (castCallbacks->wait && castCallbacks->wait(plan.caster, 82u, 1u) != 0)
      return;
    const unsigned manaNow =
        (c.native.wizards &&
         plan.caster < c.native.wizards->admission.resource.size())
            ? (c.native.wizards->admission.resource[plan.caster] >> 8u)
            : 0u;
    if (castCallbacks->spellCost && manaNow < castCallbacks->spellCost(82u)) {
      if (castCallbacks->useMana)
        castCallbacks->useMana(plan.caster);
      return;
    }
    const unsigned tid = plan.groupTargets.front();
    plan.groupTargets.pop_front();
    if (tid >= c.world.creatures.size() || !actorLiving(c.world.creatures[tid]))
      return;
    if (c.maintenance.at(tid).status778 != 0u)
      return;
    const auto &ta = c.world.creatures[tid];
    if (checkPe32CastAdmissible(c, profile, plan.caster, 82u, tid,
                                ta.ai.position, std::nullopt) != 0) {
      plan.groupTargets.push_back(tid);
      return;
    }
    castCallbacks->castSpell(plan.caster, 82u, tid, ta.ai.position, std::nullopt);
    bt.issued = true;
    bt.cooldown = 10u;
    return;
  }

  // -------------------------------------------------------------------------
  // Actor-target liveness / already-applied early exits
  // -------------------------------------------------------------------------
  const bool actorTargeted = !plan.groundAim && plan.kind != 58u;
  if (actorTargeted) {
    if (plan.target >= c.world.creatures.size() ||
        !actorLiving(c.world.creatures[plan.target])) {
      restoreSavedOrder(bt, c, commands);
      task.complete = true;
      return;
    }
    const auto &targetA = c.world.creatures[plan.target];
    const auto &tm = c.maintenance.at(plan.target);
    const auto &te = c.execution.at(plan.target);
    const unsigned ov = strategic_detail::pe32OverlayMode(targetA, tm);
    const bool alreadyApplied =
        (plan.kind == 39u && te.mitigation90 != 0u) ||
        (plan.kind == 51u && targetA.specialVision != 0u) ||
        (plan.kind == 52u && tm.timer94 != 0u) ||
        (plan.kind == 53u && tm.status778 != 0u) ||
        ((plan.kind == 43u || plan.kind == 47u || plan.kind == 48u) && ov != 0u) ||
        (plan.kind == 44u && tm.status78c != 0u) ||
        (plan.kind == 21u && targetA.ai.health >= targetA.ai.maximumHealth &&
         tm.status8d5 == 0u && tm.status114 == 0u);
    if (alreadyApplied) {
      restoreSavedOrder(bt, c, commands);
      task.complete = true;
      return;
    }
  } else if (plan.kind == 37u && plan.effectIndex && c.native.wizards) {
    const unsigned ei = *plan.effectIndex;
    if (ei >= c.native.wizards->effects.size() ||
        !c.native.wizards->effects[ei].active) {
      task.complete = true;
      return;
    }
  }

  if (bt.issued)
    return; // Hold task until PE32 expiry tick.

  // -------------------------------------------------------------------------
  // Stand-search arrival gate (0x0042ed60 -> atStand -> cast -> restoreOrder)
  // -------------------------------------------------------------------------
  if (plan.usesStandSearch) {
    if (!(casterA.ai.position == plan.stand)) {
      const bool locked = casterA.block7c != 0u || casterA.block723 != 0u ||
                          casterA.ai.behavior == 8u;
      if (!locked && !casterA.ai.motion &&
          !(casterA.ai.behavior == 2u && casterA.destination == plan.stand)) {
        commands.move(casterA, plan.stand);
      }
      return;
    }
    if (casterA.ai.action == 2u)
      return;
  }

  // -------------------------------------------------------------------------
  // Kind 58 Script Cast ManaBoost funding (owner_campaign_script_cast.cpp:117)
  // -------------------------------------------------------------------------
  if (plan.kind == 58u && plan.scriptCast && plan.scriptCast->fundCast &&
      castCallbacks->spellCost) {
    const unsigned cost = castCallbacks->spellCost(plan.spellId);
    const unsigned manaNow =
        (c.native.wizards &&
         plan.caster < c.native.wizards->admission.resource.size())
            ? (c.native.wizards->admission.resource[plan.caster] >> 8u)
            : 0u;
    if (cost > 0u && manaNow < cost) {
      if (castCallbacks->fundCast) {
        castCallbacks->fundCast(plan.caster, cost << 8u);
      } else if (c.native.wizards &&
                 plan.caster < c.native.wizards->admission.resource.size()) {
        c.native.wizards->admission.resource[plan.caster] = cost << 8u;
      }
    }
  }

  if (castCallbacks->wait &&
      castCallbacks->wait(plan.caster, plan.spellId, 1u) != 0)
    return;

  // Mana sprite consumption if mana < spellCost.
  const unsigned manaNow =
      (c.native.wizards &&
       plan.caster < c.native.wizards->admission.resource.size())
          ? (c.native.wizards->admission.resource[plan.caster] >> 8u)
          : 0u;
  if (castCallbacks->spellCost &&
      manaNow < castCallbacks->spellCost(plan.spellId)) {
    if (castCallbacks->useMana)
      castCallbacks->useMana(plan.caster);
    return;
  }

  // Kind-specific pre-cast validation right before issuing.
  if (plan.kind == 53u) {
    if (casterA.ai.behavior != 2u || casterA.destination == casterA.ai.position)
      return;
  } else if (plan.kind == 28u) {
    if (casterA.ai.action == 9u || casterA.ai.action == 10u ||
        casterA.ai.behavior != 2u)
      return;
    const std::int32_t travel = strategic_detail::pe32WrappedTravelMetric(
        casterA.ai.position, plan.aim, dims, wrapToroidal);
    if (travel <= 4)
      return;
  }

  // LOS check on arrival for direct projectile bolts (71 Fireball, 73 Magic Sphere).
  if ((plan.spellId == 71u || plan.spellId == 73u) && actorTargeted &&
      castCallbacks->clearShot &&
      !castCallbacks->clearShot(plan.caster, plan.target)) {
    restoreSavedOrder(bt, c, commands);
    task.complete = true;
    return;
  }

  const unsigned prepTarget = plan.groundAim ? plan.caster : plan.target;
  if (castCallbacks->prepare &&
      castCallbacks->prepare(plan.caster, plan.spellId, prepTarget) != 0)
    return;

  const m::Cell castAim =
      (!plan.groundAim && plan.target < c.world.creatures.size())
          ? c.world.creatures[plan.target].ai.position
          : plan.aim;
  castCallbacks->castSpell(plan.caster, plan.spellId, plan.target, castAim,
                           std::nullopt);
  if (plan.kind == 58u && plan.scriptCast && scriptCastBridge &&
      scriptCastBridge->completeCast) {
    scriptCastBridge->completeCast(*plan.scriptCast, c);
  }
  restoreSavedOrder(bt, c, commands);
  bt.issued = true;
}

void retireBrain1SpellTask(Pe32DualOwnerBrain::InstalledTask &task,
                           cs::Continuation &c,
                           m::OwnedCreatureCommands &commands) {
  if (task.brain1Spell && !task.brain1Spell->issued)
    restoreSavedOrder(*task.brain1Spell, c, commands);
}

} // namespace mnm::encounter::brain1_detail
