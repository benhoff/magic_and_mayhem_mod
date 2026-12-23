#pragma once
#include "strategic_ai.hpp"
#include "spell_catalog.hpp"
#include "../../game/simulation/pe32_los_projectile.hpp"
#include "../../game/simulation/pe32_spell_ai_scoring.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_owner_planner.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../command-session/native_owner_visibility.hpp"
#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace mnm::encounter::strategic_detail {

namespace m = cs::model;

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

inline bool withinRadius(m::Cell a, m::Cell b, unsigned radius) {
  const int dx = a.x - b.x;
  const int dy = a.y - b.y;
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
                                    m::Cell near, unsigned radius) {
  for (const auto &e : s.effects) {
    if (!e.active || e.spell != spell || !e.extended)
      continue;
    if (e.extended->owner == owner && withinRadius(e.extended->aim, near, radius))
      return true;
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

// Implemented in strategic_ai.cpp
std::optional<m::Cell> findStandNear(cs::NativeCreatureGeometry &geometry,
                                     const m::AutonomousCreature &probe,
                                     m::Cell target, m::Extent dims,
                                     int maxRadius);
std::vector<game::Pe32AiGridCell> traceLineCells(m::Cell from, m::Cell to,
                                                 unsigned maxSteps = 16u);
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

// Implemented in strategic_ai_candidates.cpp
std::vector<cs::NativeStrategicCandidate> evaluateStrategicCandidatesForMembers(
    cs::Continuation &c, const Profile &profile, unsigned owner,
    const std::vector<unsigned> &members, bool wizardOnly);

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
  mutable std::array<int, 104> cachedSpellWait{};
  static constexpr int kMaxManaWaitTicks = 45;

  bool wizardCanStepToStand = false;
  int standSearchBudget = 160;
  std::optional<cs::NativeCreatureGeometry> standGeom;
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
      const std::function<bool(unsigned source, unsigned target)> &clearShotFnIn);

  int spellWaitOf(unsigned spell) const;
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
  static float biased(double pe32Score, int prefPct) {
    return float(game::pe32AiApplyPersonalityBias(pe32Score, prefPct));
  }
};

void evaluateWizardOffenseAndSpatialSpells(WizardTacticalContext &ctx);

} // namespace mnm::encounter::strategic_detail
