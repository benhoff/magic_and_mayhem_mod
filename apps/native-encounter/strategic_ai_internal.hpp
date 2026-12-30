#pragma once
#include "strategic_ai.hpp"
#include "spell_catalog.hpp"
#include "../../game/simulation/pe32_blast_wave.hpp"
#include "../../game/simulation/pe32_spatial_types.hpp"
#include "../../game/simulation/pe32_spell_ai_spatial.hpp"
#include "../../game/simulation/pe32_spell_ai_tasks.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_owner_planner.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../command-session/native_owner_visibility.hpp"
#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <optional>
#include <unordered_map>
#include <vector>

namespace mnm::encounter::strategic_detail {

namespace m = cs::model;

// High-bit tag in NativeStrategicOrder::targetIndex for Kind-9 orders
// targeting an active worldObject (Mana Sprite / food) rather than strat.items.
inline constexpr unsigned kWorldObjectItemTag = 0x40000000u;

inline m::RandomState &brainRandom(cs::Continuation &c) {
  if (c.native.ownerSources)
    return c.native.ownerSources->storage.sources.random;
  if (c.native.ownerPlanner)
    return c.native.ownerPlanner->random;
  return c.native.wizards->random;
}

inline bool living(const m::AutonomousCreature &a) {
  return a.ai.active && a.ai.health != 0;
}

inline bool isAllied(const cs::Continuation &c, int ownerA, int ownerB) {
  if (ownerA < 0 || ownerA >= 8 || ownerB < 0 || ownerB >= 8)
    return false;
  return c.world.relation[unsigned(ownerA)][unsigned(ownerB)] != 0;
}

inline unsigned cellChebyshev(m::Cell a, m::Cell b) {
  return unsigned(std::max(std::abs(a.x - b.x), std::abs(a.y - b.y)));
}

inline unsigned cellChebyshevWrapped(m::Cell a, m::Cell b, m::Extent dims) {
  const int dx = dims.x > 0 ? game::pe32TorusSignedDelta(a.x, b.x, dims.x) : (b.x - a.x);
  const int dy = dims.y > 0 ? game::pe32TorusSignedDelta(a.y, b.y, dims.y) : (b.y - a.y);
  return unsigned(std::max(std::abs(dx), std::abs(dy)));
}

inline bool withinRadius(m::Cell a, m::Cell b, unsigned radius) {
  const int dx = a.x - b.x;
  const int dy = a.y - b.y;
  return dx * dx + dy * dy <= int(radius * radius) && std::abs(a.z - b.z) <= 3;
}

inline bool withinRadiusWrapped(m::Cell a, m::Cell b, unsigned radius,
                                m::Extent dims) {
  const int dx = dims.x > 0 ? game::pe32TorusSignedDelta(a.x, b.x, dims.x) : (b.x - a.x);
  const int dy = dims.y > 0 ? game::pe32TorusSignedDelta(a.y, b.y, dims.y) : (b.y - a.y);
  return dx * dx + dy * dy <= int(radius * radius) && std::abs(a.z - b.z) <= 3;
}

inline bool actorBusyOrLocked(const m::AutonomousCreature &a) {
  return !living(a) || a.ai.motion || a.mode || a.form || a.ai.behavior == 8 ||
         a.block7c || a.blockDE3 || a.block71c || a.block723;
}

inline bool isOnExactPowerPoint(m::Cell pos, m::Cell pt) {
  return pos.x == pt.x && pos.y == pt.y && std::abs(pos.z - pt.z) <= 1;
}

inline bool membersOverlap(const std::vector<unsigned> &a,
                           const std::vector<unsigned> &b) {
  for (unsigned slot : a) {
    if (std::find(b.begin(), b.end(), slot) != b.end())
      return true;
  }
  return false;
}

inline cs::NativeWizardController *findOwnerWizard(cs::Continuation &c, int owner) {
  if (!c.native.wizards)
    return nullptr;
  for (auto &ctrl : c.native.wizards->controllers) {
    const auto &w = c.world.creatures.at(ctrl.actor);
    if (living(w) && w.ai.owner == owner)
      return &ctrl;
  }
  return nullptr;
}

inline const cs::NativeWizardController *
findOwnerWizardConst(const cs::Continuation &c, int owner) {
  if (!c.native.wizards)
    return nullptr;
  for (const auto &ctrl : c.native.wizards->controllers) {
    const auto &w = c.world.creatures.at(ctrl.actor);
    if (living(w) && w.ai.owner == owner)
      return &ctrl;
  }
  return nullptr;
}

inline bool hasActiveEffectForSpell(const cs::NativeWizardState &s,
                                    unsigned spell, unsigned owner,
                                    m::Cell near, unsigned radius,
                                    m::Extent dims = {0, 0, 0}) {
  const auto inRad = [&](m::Cell a) {
    return (dims.x > 0 && dims.y > 0)
               ? withinRadiusWrapped(a, near, radius, dims)
               : withinRadius(a, near, radius);
  };
  for (const auto &e : s.effects) {
    if (!e.active || e.spell != spell || !e.extended)
      continue;
    if (e.extended->owner == owner && inRad(e.extended->aim))
      return true;
  }
  // Bury (38) and restored Disenchant (43) release their parent ET 6 slot on
  // detonation and track their in-flight BlastWave arrival cells in
  // holyWaterNodes / disenchantNodes, so check those too to prevent re-casting
  // over an already in-flight wave.
  if (spell == 38u) {
    for (const auto &node : s.holyWaterNodes) {
      if (inRad(node.cell))
        return true;
    }
  } else if (spell == 43u) {
    for (const auto &node : s.disenchantNodes) {
      if (node.owner == owner && inRad(node.cell))
        return true;
    }
  }
  return false;
}

inline bool hasPendingTargetedSpell(const cs::NativeWizardState &s,
                                    unsigned spell, unsigned target) {
  for (const auto &e : s.effects) {
    if (!e.active || e.spell != spell)
      continue;
    if (e.extended && e.extended->target == target)
      return true;
    if (!e.extended && (spell == 41 || spell == 42) && e.cure.target == target)
      return true;
  }
  return false;
}

inline double spellAiAdjustment(const Profile &profile, unsigned spellId) {
  if (spellId < profile.spellCfg.size() && profile.spellCfg[spellId].loaded)
    return profile.spellCfg[spellId].aiAdjustment;
  return 1.0;
}

// Exact Chaos.exe 0x0051fef0 (Creature::GetOverlayMode7cd):
//   0 = none, 1 = Excalibur (83), 2 = Scythian Bow (78), 3 = Ornithopter (84).
template <typename Maint>
inline unsigned pe32OverlayMode(const m::AutonomousCreature &a, const Maint &am) {
  if (a.animationKind == 1u || am.status821 > 0u)
    return 1u;
  if (a.animationKind == 2u || am.status8c5 > 0u)
    return 2u;
  if (a.animationKind == 3u || am.flight809 > 0u)
    return 3u;
  return 0u;
}

// Exact Chaos.exe 0x0044c8a5 (Levitate) / 0x00450ac1 (Ornithopter):
// verifies cell (x, y, z+1) is in Z bounds, air terrain (kind == 0), and unoccupied
// by any other creature.
inline bool hasClearOverheadCell(const cs::Continuation &c,
                                 const m::AutonomousCreature &a) {
  const auto dims = c.world.dimensions;
  const int az = a.ai.position.z + 1;
  if (az < 0 || az >= dims.z || a.ai.position.x < 0 || a.ai.position.x >= dims.x ||
      a.ai.position.y < 0 || a.ai.position.y >= dims.y)
    return false;
  const std::size_t idx =
      (std::size_t(az) * std::size_t(dims.y) + std::size_t(a.ai.position.y)) *
          std::size_t(dims.x) +
      std::size_t(a.ai.position.x);
  if (idx >= c.native.cells.size())
    return false;
  const auto &cell = c.native.cells[idx];
  return cell.kind == 0u &&
         (cell.occupant == 0xffffu ||
          cell.occupant == static_cast<std::uint16_t>(a.ai.slot + 1u));
}

// Exact Chaos.exe 0x004eac10 (distance_metric): 2*max + mid + min.
inline std::int32_t pe32OctMetric3(int a, int b, int cc) {
  int v0 = std::abs(a), v1 = std::abs(b), v2 = std::abs(cc);
  if (v0 < v1) std::swap(v0, v1);
  if (v0 < v2) std::swap(v0, v2);
  if (v1 < v2) std::swap(v1, v2);
  return std::int32_t(2 * v0 + v1 + v2);
}

inline std::int32_t pe32WrappedTravelMetric(m::Cell from, m::Cell to,
                                            m::Extent dims, bool wrapToroidal) {
  const int dx = wrapToroidal ? game::pe32TorusSignedDelta(from.x, to.x, dims.x)
                              : (to.x - from.x);
  const int dy = wrapToroidal ? game::pe32TorusSignedDelta(from.y, to.y, dims.y)
                              : (to.y - from.y);
  return pe32OctMetric3(dx * 2, dy * 2, to.z - from.z);
}

// Exact Chaos.exe 0x00520790 (Creature::GetCurrentOrder, jump table 0x520a94):
// behaviors 2 (Move), 11 (autonomous return/move-to-home), and 13 (move-to-target-cell)
// all report order command == 2 (MoveOrder) to Self Haste (0x0045d4d0), Group Haste
// (0x0045db60), and Teleport (0x004511a0).
inline bool isPe32MoveOrderBehavior(unsigned behavior) noexcept {
  return behavior == 2u || behavior == 11u || behavior == 13u;
}

// Exact Chaos.exe 0x00423a18 -> 0x00466980 (ArmyManager::HasActiveHostileArmy):
// scans Army[0..7] for an active human army ([+0x00] != 0 && [+0x04] isHuman != 0)
// hostile to `owner`. Allied AI wizards (e.g. Medieval_R3 Ariadne, Greek_R1 Lucan)
// have no hostile human army and therefore never roll AIRandomness (0x00423a2b).
inline bool hasActiveHostileHumanArmy(const cs::Continuation &c, int owner) noexcept {
  if (owner < 0 || owner >= 8)
    return false;
  std::array<game::Pe32ArmyHostilityEntry, game::kPe32ArmySlotCount> armies{};
  for (std::size_t a = 0; a < game::kPe32ArmySlotCount; ++a) {
    bool hasLiving = false;
    for (const auto &cr : c.world.creatures) {
      if (living(cr) && cr.ai.owner == int(a)) {
        hasLiving = true;
        break;
      }
    }
    // Exact Chaos.exe 0x00466980 (ArmyManager::HasActiveHostileHumanArmy):
    // tests Army[a].active (+0x00) != 0 && Army[a].human (+0x04) != 0 &&
    // !Army[a].allied[owner]. A human army remains active (+0x00=1, +0x04=1)
    // even after all human creatures/wizard die.
    armies[a].active = hasLiving || c.world.human.at(a);
    armies[a].initialized4 = c.world.human.at(a);
    for (std::size_t b = 0; b < game::kPe32ArmySlotCount; ++b)
      armies[a].alliedWith[b] = isAllied(c, int(a), int(b));
  }
  return game::pe32ArmyManagerHasActiveHostileArmy(owner, armies);
}

// Exact Chaos.exe max(SPELL[93].Range, SPELL[94].Range, SPELL[95].Range)
// (plus SPELL[78].Range when extraSpell == 78u for Scythian Bow 0x004505d6).
inline unsigned pe32ObservedAttackRange(const cs::NativeWizardState &s,
                                        std::optional<unsigned> extraSpell = std::nullopt) {
  int r = 0;
  for (unsigned sid : {93u, 94u, 95u}) {
    if (sid < s.spells.size())
      r = std::max(r, s.spells[sid].range);
  }
  if (extraSpell && *extraSpell < s.spells.size())
    r = std::max(r, s.spells[*extraSpell].range);
  return r > 0 ? unsigned(r) : 8u;
}

// Exact Chaos.exe 0x00513c20 (Creature::ComputeFallDamage) for Levitate (0x0044ca6f)
// and Earthbind drop-damage forecasting.
inline std::int32_t computePe32DropDamage(const cs::Continuation &c,
                                          const Profile &profile,
                                          const m::AutonomousCreature &actor,
                                          int startZ, int landZ) {
  if (landZ <= profile.native.environment.waterline || startZ <= landZ)
    return 0;
  const int drop = std::min(10, startZ - landZ);
  const unsigned weight =
      actor.ai.type < profile.native.types.size()
          ? profile.native.types[actor.ai.type].weight
          : 10u;
  unsigned dmg = weight * unsigned(drop);
  const auto dims = c.world.dimensions;
  auto cellKindAt = [&](int z) -> unsigned {
    if (z < 0 || z >= dims.z || actor.ai.position.x < 0 ||
        actor.ai.position.x >= dims.x || actor.ai.position.y < 0 ||
        actor.ai.position.y >= dims.y)
      return 0u;
    const std::size_t idx =
        (std::size_t(z) * std::size_t(dims.y) + std::size_t(actor.ai.position.y)) *
            std::size_t(dims.x) +
        std::size_t(actor.ai.position.x);
    return idx < c.native.cells.size() ? c.native.cells[idx].kind : 0u;
  };
  unsigned kind = cellKindAt(landZ);
  if (kind == 0u && landZ > 0)
    kind = cellKindAt(landZ - 1);
  if (kind < profile.native.terrain.size()) {
    std::uint32_t groundProp = 0u;
    static_assert(0xf0 - 0xb1 + sizeof(groundProp) <=
                  sizeof(profile.native.terrain[0].unknown_b1));
    std::memcpy(&groundProp,
                profile.native.terrain[kind].unknown_b1.data() + (0xf0 - 0xb1),
                sizeof(groundProp));
    if (groundProp != 1u)
      dmg *= 2u;
  }
  return std::int32_t(dmg);
}

// Exact Chaos.exe CreatureDef[species].VIEW_RANGE (+0x38) lookup from
// ownerVisibility definitions or dynamicSpecies (fallback when unpopulated).
inline std::int32_t pe32SpeciesViewRange(const cs::Continuation &c,
                                         const Profile &profile,
                                         unsigned species,
                                         std::int32_t fallback = 12) {
  if (c.native.ownerVisibility &&
      species < c.native.ownerVisibility->definitions.size() &&
      c.native.ownerVisibility->definitions[species].range > 0) {
    return std::int32_t(c.native.ownerVisibility->definitions[species].range);
  }
  if (const auto it = profile.dynamicSpecies.find(species);
      it != profile.dynamicSpecies.end() && it->second.sight.range > 0) {
    return std::int32_t(it->second.sight.range);
  }
  return fallback;
}

// Exact Chaos.exe 0x00522770(0) active task-kind lookup (1 = attack, 12 = retreat, etc.).
inline unsigned activeTaskKindForActor(const cs::Continuation &c,
                                       const cs::NativeWizardState &s,
                                       int owner, unsigned actorSlot) {
  for (const auto &ord : s.strategic.orders) {
    if (ord.complete || int(ord.owner) != owner)
      continue;
    if (std::find(ord.members.begin(), ord.members.end(), actorSlot) !=
        ord.members.end())
      return ord.kind;
  }
  if (c.native.ownerSources) {
    for (const auto &sp : c.native.ownerSources->planners) {
      if (!sp.planner || int(sp.planner->owner) != owner)
        continue;
      const bool inGroup =
          sp.planner->actor == actorSlot ||
          std::find(sp.planner->members.begin(), sp.planner->members.end(),
                    actorSlot) != sp.planner->members.end();
      if (!inGroup)
        continue;
      if (sp.planner->active)
        return 1u;
      if (sp.planner->grouped && sp.planner->grouped->active)
        return 6u;
    }
  }
  return 0u;
}

// Implemented in strategic_ai_geometry.cpp
std::optional<m::Cell> findStandNear(cs::NativeCreatureGeometry &geometry,
                                     const m::AutonomousCreature &probe,
                                     m::Cell target, m::Extent dims,
                                     int maxRadius);
std::vector<game::Pe32AiGridCell> traceLineCells(m::Cell from, m::Cell to,
                                                 unsigned maxSteps = 16u);
std::vector<game::Pe32AiUnitCluster>
clusterOwnerUnitsLive(const cs::Continuation &c, const Profile &profile,
                      const std::vector<game::Pe32AiClusterUnit> &units);
bool cellObservedByAnyHostile(const cs::Continuation &c, const Profile &profile,
                              unsigned owner, m::Cell cell);
bool isActorDetectedByHostile(const cs::Continuation &c, const Profile &profile,
                              unsigned slot, unsigned owner);
std::optional<unsigned> findStationedPoP(const cs::Continuation &c,
                                         const cs::NativeStrategicState &strat,
                                         const std::vector<unsigned> &members);
bool powerPointHeldByOtherFriendly(const cs::Continuation &c, unsigned owner,
                                   const std::vector<unsigned> &members,
                                   m::Cell pt);
// Exact Chaos.exe 0x00414eb0: checks whether another allied owner's living
// creature stationed on a Place of Power is within 0x004e1380 3D radius 3 of popIdx.
bool powerPointOccupiedByAlly(const cs::Continuation &c, const Profile &profile,
                              unsigned owner, unsigned popIdx);
// Exact Chaos.exe 0x00417350: steps 1 cell toroidally toward target and selects
// an unoccupied, non-void, non-full-block air cell across z-1..z+1.
std::optional<m::Cell> stepOneCellTowardCreature(const cs::Continuation &c,
                                                 const Profile &profile,
                                                 m::Cell from, m::Cell target);
game::AiWizardArmySnapshot buildAiArmySnapshot(
    const cs::Continuation &c, int owner,
    const cs::NativeWizardController *wizCtrl);

// Implemented in strategic_ai_orders.cpp
void collectMapItems(cs::Continuation &c, const cs::NativeConsequences &fx);
bool isStrategicOrderInvalidOrDone(const cs::Continuation &c,
                                   const Profile &profile,
                                   const cs::NativeWizardState &ws,
                                   cs::NativeStrategicOrder &ord);
bool executeStrategicOrderTick(cs::Continuation &c, const Profile &profile,
                               m::OwnedCreatureCommands &commands,
                               cs::NativeStrategicOrder &ord);
void installStrategicOrderRecord(cs::Continuation &c, const Profile &profile,
                                 m::OwnedCreatureCommands &commands,
                                 unsigned source, unsigned owner,
                                 const std::vector<unsigned> &members,
                                 unsigned serial,
                                 const cs::NativeStrategicCandidate &cand);
bool strategicSquadPrefersSplit(const cs::Continuation &c, unsigned owner,
                                const std::vector<unsigned> &members);
void cleanupStrategicOrdersAndUrgentRoots(
    cs::Continuation &c, const Profile &profile,
    std::vector<unsigned> &completedSerials,
    std::vector<unsigned> &urgentRoots);

// Implemented in strategic_ai_candidates.cpp
std::vector<cs::NativeStrategicCandidate> evaluateStrategicCandidatesForMembers(
    cs::Continuation &c, const Profile &profile, unsigned owner,
    const std::vector<unsigned> &members, bool wizardOnly,
    bool allowPassive = false);

// Implemented in strategic_ai_wizard_tactics.cpp
game::Pe32BlastWaveGrid propagateNativeBlastWaveCached(
    const cs::Continuation &c, const Profile &profile, m::Cell center,
    int initialPower, int falloffPerTile, bool ignoreResistance);

// Shared tactical wizard spell evaluation context
// (implemented in strategic_ai_wizard_tactics.cpp, offense in strategic_ai_wizard_offense.cpp)
struct ResolvedStand {
  bool found = false;
  m::Cell stand{};
  int travelTicks = 0;
};

struct WizardTacticalContext {
  const cs::Continuation &c;
  const Profile &profile;
  const cs::NativeWizardController &v;
  const cs::NativeWizardState &s;
  const m::AutonomousCreature &wizard;
  int owner = 0;
  std::int32_t effectiveManaFp8 = 0;
  const std::function<int(unsigned actor, unsigned spell, unsigned count)> &waitFn;
  const std::function<bool(unsigned source, unsigned target)> &clearShotFn;

  std::optional<cs::NativeWizardPlan> best;
  std::optional<cs::NativeWizardPlan> runnerUp;
  m::RandomState *brainRng = nullptr;
  bool weightedDecision = false;
  float bestScore = -2.0f;
  unsigned tieCount = 0u;
  float weightSum = 0.0f;
  mutable std::array<int, 104> cachedSpellWait{};
  static constexpr int kMaxManaWaitTicks = 45;

  bool wizardCanStepToStand = false;
  int standSearchBudget = 160;
  int brainCostUnits = 0;
  std::optional<cs::NativeCreatureGeometry> standGeom;
  std::unordered_map<std::uint64_t, std::vector<game::Pe32AiStandNeighbor>>
      standNeighborCache;
  int wizardMotionSpeed = 720;

  std::vector<unsigned> allies;
  std::vector<unsigned> enemies;
  unsigned ownedCombatCount = 0u;

  std::uint32_t undeadMask = 0u;
  game::Pe32AiStrengthModifiers strengthMods;
  const game::Pe32AiSlotTable &aiSlots;
  std::vector<game::Pe32AiEnemySpellCounters> hostileEnemySpells;

  std::vector<std::optional<game::Pe32AiCreatureMetrics>> metricsCache;
  std::vector<game::Pe32AiCreatureMetrics> friendlyMetrics;
  std::vector<game::Pe32AiCreatureMetrics> enemyMetrics;
  std::vector<game::Pe32AiCreatureMetrics> threatMetrics;
  game::Pe32AiGroupEvalContext groupCtx;
  std::int32_t ownedManaGain = 0;
  std::int32_t casterDanger = 0;

  int wEvade = 0;
  int offPref = 100;
  int defPref = 100;
  int evadePref = 100;
  unsigned closestEnemyDist = UINT32_MAX;
  m::Cell closestEnemyPos{};
  bool wizardPressured = false;
  std::vector<game::Pe32AiCreatureMetrics> wizardThreats;
  std::vector<game::Pe32AiCreatureMetrics> wizardAreaAllies;
  std::vector<game::Pe32AiCreatureMetrics> wizardAreaEnemies;
  std::int32_t spellIronSkinPct = 50;
  std::vector<game::Pe32AiTotemEffectEntry> activeTotemEntries;
  game::Pe32AiCasterRouteState casterRouteState{};

  WizardTacticalContext(
      const cs::Continuation &cIn, const Profile &profileIn,
      const cs::NativeWizardController &vIn,
      const std::function<int(unsigned actor, unsigned spell, unsigned count)> &waitFnIn,
      const std::function<bool(unsigned source, unsigned target)> &clearShotFnIn,
      m::RandomState *brainRngIn = nullptr,
      int maxStandSearchExpansions = -1);

  int spellWaitOf(unsigned spell) const;
  void considerBaseline(float score);
  void consider(unsigned spell, unsigned target, m::Cell aim, float score,
                int summonWait = 0,
                std::optional<m::Cell> customStand = std::nullopt);
  bool readyNow(unsigned spell) const;
  unsigned spellRangeOf(unsigned spell) const;
  bool inRangeCell(unsigned spell, m::Cell targetPos) const;
  ResolvedStand resolveSpellStand(unsigned spell, unsigned targetSlot,
                                  m::Cell aimCell, bool requireClearShot,
                                  bool currentClearShot,
                                  unsigned minSelfSafetyRadius = 0u,
                                  int grant = 50);
  const game::Pe32AiCreatureMetrics &metricsOf(unsigned slot);
  const game::Pe32AiCreatureMetrics &casterMetrics() { return metricsOf(v.actor); }
  std::int32_t localEnemyDangerAt(m::Cell cell) const;
  std::int32_t dangerForActor(const m::AutonomousCreature &actor) const;
  std::int32_t dangerNearCell(m::Cell cell) const;
  std::vector<game::Pe32AiCreatureMetrics>
  collectMetricsNear(const std::vector<unsigned> &slots, m::Cell center,
                     unsigned radius,
                     std::optional<unsigned> excludeSlot = std::nullopt);
  std::vector<game::Pe32AiCreatureMetrics>
  collectPe32ObsGroup(const std::vector<unsigned> &slots, m::Cell center,
                      unsigned radius, const game::Pe32AiObsGroupFilter &filter,
                      std::optional<unsigned> excludeSlot = std::nullopt);
  game::Pe32AiTotemCellInfo probeCellForAi(std::int32_t x, std::int32_t y,
                                            std::int32_t z) const;
  m::Cell findTotemHazardCell(m::Cell targetPos, unsigned spellId) const;
  std::optional<m::Cell> tryFindTotemHazardCell(m::Cell targetPos,
                                                unsigned spellId) const;
  std::vector<game::Pe32AiCreatureMetrics>
  collectBlastExposedMetrics(const std::vector<unsigned> &slots, m::Cell center,
                             unsigned radius, const game::Pe32BlastWaveGrid &wave,
                             std::optional<unsigned> excludeSlot = std::nullopt);
  std::vector<game::Pe32AiCreatureMetrics> threatsForAlly(unsigned aid,
                                                          unsigned radius);
  game::Pe32AiSpellCastCommon makeCastCommon(unsigned spellId,
                                             unsigned spatialDist,
                                             int delayTicks = 0) const;
  game::Pe32AiCreatureProfileBreakdown
  scoreCreatureProfile(const game::Pe32AiCreatureMetrics &cand, double baseScore,
                       const std::vector<game::Pe32AiCreatureMetrics> &threats) const;
  double applySpellCastCostAndPrior(double initialScore, double initialWeight,
                                    unsigned spellId, unsigned castRange) const;
  float biased(double pe32Score, int prefPct) const {
    // Exact Chaos.exe 0x0040edb0: personality preference bias applies only to
    // Brain-0 strategic tasks (Kinds 6..14), never to Brain-1 spell evaluations.
    if (s.economy.originalRules)
      return float(pe32Score);
    return float(game::pe32AiApplyPersonalityBias(pe32Score, prefPct));
  }
};

void evaluateWizardSurvivalSpells(WizardTacticalContext &ctx, unsigned cureMag);
void evaluateWizardHealingAndDisenchant(WizardTacticalContext &ctx,
                                        unsigned cureMag);
void evaluateWizardAllyBuffs(WizardTacticalContext &ctx);
void evaluateWizardSacrificeSpells(WizardTacticalContext &ctx);
void evaluateWizardSummonSpells(WizardTacticalContext &ctx);
void evaluateWizardSpyingEye(WizardTacticalContext &ctx);
void evaluateWizardOffenseAndSpatialSpells(WizardTacticalContext &ctx);

} // namespace mnm::encounter::strategic_detail
