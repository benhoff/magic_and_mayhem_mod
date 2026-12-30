#pragma once
#include "spell_catalog.hpp"
#include "species.hpp"
#include "../../game/simulation/pe32_los_raycast.hpp"
#include "../../game/simulation/pe32_spell_cast_rules.hpp"
#include "../../reconstruction/animation/controller.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_wizard_state.hpp"
#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <optional>
#include <stdexcept>
#include <vector>

namespace mnm::encounter::spell_detail {

namespace m = cs::model;
namespace r = reconstruction;
namespace cast = reconstruction::casting;

constexpr std::size_t kHandlerKindCount =
    static_cast<std::size_t>(Pe32SpellHandlerKind::count);

constexpr std::size_t kindIdx(Pe32SpellHandlerKind k) {
  return static_cast<std::size_t>(k);
}

inline void need(bool ok, const char *why) {
  if (!ok)
    throw std::invalid_argument(why);
}

inline unsigned increment(unsigned &n) {
  need(n != UINT32_MAX, "spell catalog counter exhausted");
  return ++n;
}

inline bool living(const m::AutonomousCreature &a) {
  return a.ai.active && a.ai.health != 0;
}

// Exact Chaos.exe 0x005227ff..0x00522820 (Creature::Shock):
// sets Creature+0x855 (block855 = 1, suppressing melee strikes while shocked) and
// starts the secondary response animation (+0x825) on bodyAsset at animationFacing + 8.
inline void applyPe32CreatureShock(cs::Continuation &c, const Profile &profile,
                                   unsigned targetSlot) {
  if (!c.native.wizards || !c.native.wizards->economy.originalRules ||
      targetSlot >= c.world.creatures.size() ||
      targetSlot >= c.execution.size() ||
      targetSlot >= c.native.animation.size()) {
    return;
  }
  const auto &target = c.world.creatures[targetSlot];
  if (!living(target) || target.ai.type >= profile.native.types.size())
    return;
  auto &exec = c.execution[targetSlot];
  unsigned asset = profile.native.types[target.ai.type].bodyAsset;
  if (const auto ovIt = c.native.actorMotionOverrides.find(targetSlot);
      ovIt != c.native.actorMotionOverrides.end() &&
      ovIt->second.bodyAsset < profile.native.animation.size()) {
    asset = ovIt->second.bodyAsset;
  }
  const unsigned seq = (exec.animationFacing & 7u) + 8u;
  if (asset < profile.native.animation.size()) {
    const auto &ani = profile.native.animation[asset];
    if (seq + 1u < ani.starts.size()) {
      const unsigned first = ani.starts[seq];
      const unsigned last = ani.starts[seq + 1u];
      if (first < last && last <= ani.records.size()) {
        const std::vector<typename std::decay_t<decltype(ani.records)>::value_type>
            span(ani.records.begin() + first, ani.records.begin() + last);
        r::NoCdAnimationController player(span);
        auto &ch = c.native.animation[targetSlot].auxiliary.at(
            unsigned(m::MaintenanceAnimation::response));
        r::AnimationControllerState prior;
        prior.reverseCursor = ch.state.reverseCursor;
        prior.reverseLength = ch.state.reverseLength;
        player.restore(prior);
        player.start(false);
        ch = {asset, seq, true, player.state()};
        exec.block855 = 1u;
      }
    }
  }
}

inline int spellData1(const Profile &profile, unsigned spell, int fallback) {
  if (spell < profile.spellCfg.size() && profile.spellCfg[spell].loaded)
    return profile.spellCfg[spell].data1;
  return fallback;
}

inline std::uint16_t worldObjectOccupantAt(const cs::Continuation &c,
                                           m::Cell cell) noexcept {
  for (std::size_t i = 0u; i < c.native.worldObjects.size(); ++i) {
    const auto &obj = c.native.worldObjects[i];
    if (obj.active && obj.position == cell)
      return static_cast<std::uint16_t>(std::min<std::size_t>(i, 0xfffeu));
  }
  return 0xffffu;
}

inline int wrapCoord(int v, int span) {
  if (span <= 0)
    return 0;
  int r = v % span;
  return r < 0 ? r + span : r;
}

// Exact TTD record (+0xa0) flammability uint32 stored in unknown_98[8..11].
inline std::uint32_t terrainFlammabilityA0(const Profile &profile, unsigned kind) {
  if (kind == 0u || kind >= profile.native.terrain.size())
    return 0u;
  std::uint32_t val = 0u;
  std::memcpy(&val, profile.native.terrain[kind].unknown_98.data() + 8, sizeof(val));
  return val;
}

// Exact TTD record (+0xa4) replacement tile ID uint32 stored in unknown_98[12..15].
inline std::uint16_t terrainReplacementA4(const Profile &profile, unsigned kind) {
  if (kind >= profile.native.terrain.size())
    return 0u;
  std::uint32_t val = 0u;
  std::memcpy(&val, profile.native.terrain[kind].unknown_98.data() + 12, sizeof(val));
  return static_cast<std::uint16_t>(val & 0xffffu);
}

// Exact TTD record (+0xc4) Fire burnTime uint32 stored in unknown_b1[0x13..0x16] (0xc4 - 0xb1).
inline std::uint32_t terrainBurnTimeC4(const Profile &profile, unsigned kind) {
  if (kind >= profile.native.terrain.size())
    return 0u;
  std::uint32_t val = 0u;
  std::memcpy(&val, profile.native.terrain[kind].unknown_b1.data() + 0x13, sizeof(val));
  return val;
}

inline unsigned cellChebyshev(m::Cell a, m::Cell b, m::Extent dims) {
  const int dx = std::abs(game::pe32TorusSignedDelta(a.x, b.x, dims.x));
  const int dy = std::abs(game::pe32TorusSignedDelta(a.y, b.y, dims.y));
  return unsigned(std::max(dx, dy));
}

inline bool withinRadius(m::Cell a, m::Cell b, unsigned radius, m::Extent dims) {
  const int dx = game::pe32TorusSignedDelta(a.x, b.x, dims.x);
  const int dy = game::pe32TorusSignedDelta(a.y, b.y, dims.y);
  return dx * dx + dy * dy <= int(radius * radius) && std::abs(a.z - b.z) <= 3;
}

inline bool isAllied(const cs::Continuation &c, int ownerA, int ownerB) {
  if (ownerA < 0 || ownerA >= 8 || ownerB < 0 || ownerB >= 8)
    return false;
  return c.world.relation[unsigned(ownerA)][unsigned(ownerB)] != 0;
}

inline const cs::NativeSpellMetadata &spellMetaFor(const cs::NativeWizardState &s,
                                                   unsigned spell) {
  static const cs::NativeSpellMetadata kEmpty{};
  if (spell < s.spellMeta.size())
    return s.spellMeta[spell];
  return kEmpty;
}

inline void addWizardMana(cs::NativeWizardState &s, unsigned actor, unsigned deltaFixed) {
  auto it = std::find_if(s.controllers.begin(), s.controllers.end(),
                         [actor](const auto &v) { return v.actor == actor; });
  if (it == s.controllers.end())
    return;
  auto &value = s.admission.resource.at(actor);
  value = game::pe32AddManaFp8(static_cast<std::int32_t>(value),
                               static_cast<std::int32_t>(deltaFixed),
                               it->maximumMana);
}

inline unsigned targetMagicResistFor(const cs::Continuation &c, const Profile &profile,
                                     unsigned slot) {
  if (slot >= c.world.creatures.size())
    return 0u;
  const auto &a = c.world.creatures[slot];
  if (m::isWizardKind(a.ai.kind) && c.native.wizards) {
    for (const auto &ctrl : c.native.wizards->controllers) {
      if (ctrl.actor == slot)
        return ctrl.spellbook.magicResistance;
    }
  }
  unsigned baseMr =
      a.ai.type < profile.native.types.size() ? profile.native.types[a.ai.type].magicResist : 0u;
  if (isCombatCreature(a.ai.type)) {
    const unsigned rank =
        (profile.strictPe32KingDeathSuccession && slot < c.execution.size())
            ? c.execution[slot].bonusMode124
            : pe32CreatureRank(c, profile, {slot, c.generations.at(slot)});
    if (rank > 0u) {
      baseMr = unsigned(std::max<std::int32_t>(
          0, game::pe32ApplyCreatureRankBooster(int(baseMr), rank, profile.pe32ManaSystemRules)));
    }
    if (slot < c.execution.size() &&
        (c.execution[slot].power84 > 0u ||
         (c.native.wizards && c.native.wizards->economy.originalRules)))
      return c.execution[slot].power84;
  }
  return baseMr;
}

inline int targetMagicResist(const cs::Continuation &c, const Profile &profile,
                             const m::AutonomousCreature &target) {
  return int(targetMagicResistFor(c, profile, target.ai.slot));
}

inline int targetFireDamage(const Profile &profile, const m::AutonomousCreature &target) {
  if (target.ai.type < profile.native.types.size())
    return int(profile.native.types[target.ai.type].burnDamage);
  return 0;
}

inline bool targetCanFly(const Profile &profile, const m::AutonomousCreature &target) {
  return target.ai.type < profile.native.types.size() &&
         profile.native.types[target.ai.type].canFly;
}

inline int spellManaCost(const cs::NativeWizardState &s, unsigned spell) {
  if (spell < s.admission.spells.size())
    return int(s.admission.spells[spell].cost);
  return 0;
}

inline bool isWizardCaster(const cs::Continuation &c, unsigned actor) {
  return actor < c.world.creatures.size() &&
         m::isWizardKind(c.world.creatures.at(actor).ai.kind);
}

inline bool isTargetMagicImmune(const cs::Continuation &c, unsigned slot,
                                const Profile *profile = nullptr) {
  if (slot >= c.maintenance.size() || slot >= c.execution.size())
    return false;
  if (hasActiveArtifactEffect(c, slot, 17u))
    return true;
  const unsigned baseCombat =
      (profile && slot < c.world.creatures.size() &&
       m::isWizardKind(c.world.creatures[slot].ai.kind))
          ? profile->wizardBaseCombatRating(slot)
          : 0u;
  return c.maintenance[slot].status821 > 0u &&
         (slot >= c.world.creatures.size() || c.world.creatures[slot].animationKind != 1u) &&
         c.execution[slot].valueScale8ed == baseCombat;
}

inline void triggerPe32ElectricShock(cs::Continuation &c, const Profile &profile,
                                     unsigned targetSlot, unsigned spellId) {
  if (targetSlot >= c.world.creatures.size())
    return;
  const auto &tgt = c.world.creatures[targetSlot];
  if (!living(tgt) || isTargetMagicImmune(c, targetSlot, &profile))
    return;
  // Exact Chaos.exe 0x005227e0 (Creature::Shock): plays 743 (0x2e7 Shocker),
  // sets block855 = 1, and starts the creature's secondary shock overlay ANI
  // (+0x825 = auxiliary[MaintenanceAnimation::response]) on bodyAsset sequence
  // (animationFacing & 7) + 8. Maintenance clears block855 on completion.
  recordSimulationCue(
      c, {0u, c.native.tick, SimulationCueKind::effectCue, 743u,
          targetSlot, spellId, tgt.ai.position});
  if (c.native.wizards && c.native.wizards->economy.originalRules &&
      targetSlot < c.execution.size() && targetSlot < c.native.animation.size() &&
      tgt.ai.type < profile.native.types.size()) {
    unsigned asset = profile.native.types[tgt.ai.type].bodyAsset;
    if (const auto ovIt = c.native.actorMotionOverrides.find(targetSlot);
        ovIt != c.native.actorMotionOverrides.end() &&
        ovIt->second.bodyAsset < profile.native.animation.size()) {
      asset = ovIt->second.bodyAsset;
    }
    const unsigned seq = (c.execution[targetSlot].animationFacing & 7u) + 8u;
    if (asset < profile.native.animation.size()) {
      const auto &ani = profile.native.animation[asset];
      if (seq + 1u < ani.starts.size() &&
          ani.starts[seq] < ani.starts[seq + 1u] &&
          ani.starts[seq + 1u] <= ani.records.size()) {
        std::vector<assets::AnimationRecord> recs(
            ani.records.begin() + ani.starts[seq],
            ani.records.begin() + ani.starts[seq + 1u]);
        r::NoCdAnimationController player(std::move(recs));
        player.start(false);
        c.native.animation[targetSlot]
            .auxiliary[unsigned(m::MaintenanceAnimation::response)] = {
            asset, seq, true, player.state()};
        c.execution[targetSlot].block855 = 1u;
      }
    }
  }
}

inline game::Pe32WizardEquipMode activeEquipModeFor(const cs::Continuation &c,
                                                    const Profile &profile,
                                                    const m::AutonomousCreature &target,
                                                    const r::combat::CreatureExecution &exec,
                                                    const r::combat::CreatureMaintenance &maint,
                                                    game::Pe32WizardEquipMode requested) {
  const unsigned baseCombat =
      m::isWizardKind(target.ai.kind) ? profile.wizardBaseCombatRating(target.ai.slot) : 0u;
  if (requested == game::Pe32WizardEquipMode::excalibur &&
      maint.status821 > 0 && (target.animationKind == 1u || exec.valueScale8ed > baseCombat))
    return game::Pe32WizardEquipMode::excalibur;
  if (requested == game::Pe32WizardEquipMode::scythianBow &&
      maint.status8c5 > 0 && target.rangedDistance > 0 &&
      !hasActiveArtifactEffect(c, target.ai.slot, 21u))
    return game::Pe32WizardEquipMode::scythianBow;
  if (requested == game::Pe32WizardEquipMode::ornithopter &&
      static_cast<std::int32_t>(maint.flight809) > 0)
    return game::Pe32WizardEquipMode::ornithopter;
  return game::Pe32WizardEquipMode::none;
}

inline void notifySpellAttackRetaliation(cs::Continuation &c,
                                         m::AutonomousCreature &victim,
                                         unsigned sourceSlot) {
  if (!living(victim) || sourceSlot >= c.world.creatures.size() ||
      sourceSlot == victim.ai.slot)
    return;
  victim.ai.recent = sourceSlot + 1u;
  victim.ai.age = 100;
}

inline bool spellTracksTargetActor(unsigned spell) {
  return pe32SpellDescriptor(spell).tracksTargetActor;
}

inline void refundSpecialSummonMana(cs::Continuation &c, unsigned actor,
                                    unsigned refundFp8) {
  if (!c.native.wizards || refundFp8 == 0u ||
      actor >= c.native.wizards->admission.resource.size())
    return;
  auto &s = *c.native.wizards;
  for (auto &ctrl : s.controllers) {
    if (ctrl.actor != actor)
      continue;
    auto &value = s.admission.resource.at(actor);
    value = game::pe32AddManaFp8(static_cast<std::int32_t>(value),
                                 static_cast<std::int32_t>(refundFp8),
                                 ctrl.maximumMana);
    return;
  }
}

struct ZoneTickContext {
  cs::Continuation &c;
  const Profile &profile;
  m::OwnedCreatureCommands &commands;
  const cs::NativeConsequences &fx;
  cs::NativeWizardState &s;
  const Pe32SpellDescriptor &desc;
  cs::NativeExtendedEffect &ex;
  unsigned effectSlot = 0u;
  unsigned generation = 0u;
};

using ZonePulseFn = void (*)(ZoneTickContext &ctx);
using TerrainEditFn = void (*)(cs::Continuation &c, const Profile &profile,
                               const cs::NativeConsequences &fx, unsigned effectIdx);
using BombardmentTriggerFn = bool (*)(cs::Continuation &c,
                                      cs::NativeWizardState &s,
                                      const Pe32SpellDescriptor &desc,
                                      cs::NativeExtendedEffect &ex);
using LightningTickFn = bool (*)(cs::Continuation &c, const Profile &profile,
                                 const cs::NativeConsequences &fx,
                                 cs::NativeWizardState &s,
                                 cs::NativeWizardEffect &e);

std::optional<m::Cell> findLegalStandNear(cs::NativeCreatureGeometry &geometry,
                                          const m::AutonomousCreature &probe,
                                          m::Cell center, m::Extent dims,
                                          int maxRadius,
                                          bool wrapEdges = false);
void applyAreaDamageWithCallback(
    cs::Continuation &c,
    const std::function<void(m::AutonomousCreature &, int, int, unsigned)> &applyDmg,
    cs::NativeWizardState &s, unsigned source, unsigned owner,
    m::Cell center, unsigned radius, int damage,
    bool affectAllies, bool affectWizards, bool applyBurn,
    bool applyPoison, bool applyFear,
    const Profile *profile = nullptr);
void applyAreaDamage(cs::Continuation &c, const cs::NativeConsequences &fx,
                     cs::NativeWizardState &s, unsigned source, unsigned owner,
                     m::Cell center, unsigned radius, int damage,
                     bool affectAllies, bool affectWizards, bool applyBurn,
                     bool applyPoison, bool applyFear,
                     const Profile *profile = nullptr);
void pushFleeMove(cs::Continuation &c, const Profile &profile,
                  m::OwnedCreatureCommands &commands, m::AutonomousCreature &a,
                  m::Cell awayFrom);

void applyDisenchant(cs::Continuation &c, const Profile &profile,
                     const cs::NativeConsequences &fx,
                     cs::NativeWizardState &s, unsigned owner, m::Cell center,
                     unsigned radius, unsigned currentEffectSlot);
bool applyDisenchantToSlot(cs::Continuation &c, const Profile &profile,
                           const cs::NativeConsequences &fx,
                           cs::NativeWizardState &s, unsigned owner,
                           unsigned slot, unsigned effectiveStrength);
std::vector<m::Cell> applyBuryTerrainEdit(cs::Continuation &c,
                                          const Profile &profile,
                                          const cs::NativeConsequences &fx,
                                          unsigned source, unsigned owner,
                                          m::Cell center, unsigned radius,
                                          int damage);
inline bool hasQuarterSubLos3D(const cs::Continuation &c, const Profile &profile,
                               const cs::NativeWizardState &s,
                               game::Pe32IntVec3 subStart,
                               game::Pe32IntVec3 subEnd,
                               std::int32_t maxSubRange,
                               bool ignoreMist = false) {
  const auto dims = c.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return false;
  auto isVoxelBlocked = [&](std::int32_t tx, std::int32_t ty, std::int32_t tz,
                            std::int32_t vx, std::int32_t vy,
                            std::int32_t vz) -> bool {
    if (tz < 0 || tz >= dims.z)
      return true;
    if (c.native.cells.empty() || profile.native.terrain.empty())
      return false;
    const int wx = wrapCoord(tx, dims.x);
    const int wy = wrapCoord(ty, dims.y);
    const std::size_t idx =
        (std::size_t(tz) * std::size_t(dims.y) + std::size_t(wy)) *
            std::size_t(dims.x) +
        std::size_t(wx);
    if (idx >= c.native.cells.size())
      return true;
    const auto &cell = c.native.cells[idx];
    if (cell.kind == 0u || cell.kind >= profile.native.terrain.size())
      return false;
    game::Pe32VoxelMask32 mask{};
    for (std::size_t i = 0u; i < 32u; ++i)
      mask[i] = std::to_integer<std::uint8_t>(profile.native.terrain[cell.kind].unknown_00[i]);
    return game::pe32IsTerrainVoxelSolid(mask, vx, vy, vz);
  };
  auto hasMist = [&](std::int32_t tx, std::int32_t ty, std::int32_t tz) -> bool {
    const m::Cell q{wrapCoord(tx, dims.x), wrapCoord(ty, dims.y), tz};
    for (std::size_t si = 0u; si < s.effects.size(); ++si) {
      const auto &ef = s.effects[si];
      if (!ef.active || !ef.extended || ef.spell != 77u)
        continue;
      const auto &mex = *ef.extended;
      if (mex.kind != cs::NativeExtendedEffectKind::persistentZone ||
          mex.appliedCount == 0u) {
        continue;
      }
      const std::uint64_t mistKey =
          (std::uint64_t(si) << 32u) | std::uint64_t(ef.generation);
      const auto mit = s.magicMistColumns.find(mistKey);
      if (mit != s.magicMistColumns.end()) {
        const std::uint32_t colKey =
            (std::uint32_t(q.y & 0xffff) << 16u) | std::uint32_t(q.x & 0xffff);
        const auto cit = mit->second.find(colKey);
        if (cit != mit->second.end() && q.z >= cit->second.first &&
            q.z <= cit->second.second) {
          return true;
        }
        continue;
      }
      if (mex.trailCells.size() > 1u) {
        for (const auto &tc : mex.trailCells) {
          if (tc.x == q.x && tc.y == q.y &&
              (tc.z == q.z || (q.z >= tc.z && q.z <= tc.z + 1))) {
            return true;
          }
        }
      } else if (withinRadius(q, mex.aim, std::max(1u, mex.radius), dims) &&
                 q.z >= mex.aim.z && q.z <= mex.aim.z + 2) {
        return true;
      }
    }
    return false;
  };
  return game::pe32TraceLineOfSightQuarterSub(
      subStart, subEnd, maxSubRange, dims.x, dims.y, isVoxelBlocked, hasMist,
      ignoreMist);
}

void executeChainLightning(cs::Continuation &c, const Profile &profile,
                           const cs::NativeConsequences &fx,
                           cs::NativeWizardState &s, cs::NativeExtendedEffect &ex);
void executeDirectLightning(cs::Continuation &c, const Profile &profile,
                            const cs::NativeConsequences &fx,
                            cs::NativeWizardState &s, cs::NativeExtendedEffect &ex);

void applyTargetedStatus(cs::Continuation &c, const Profile &profile,
                         m::OwnedCreatureCommands &commands,
                         const cs::NativeConsequences &fx,
                         cs::NativeWizardState &s, unsigned spell,
                         cs::NativeExtendedEffect &ex);
const std::array<ZonePulseFn, kHandlerKindCount> &persistentZonePulseTable();
bool enterEntangledBehavior6(cs::Continuation &c, const Profile &profile,
                             m::OwnedCreatureCommands &commands,
                             m::AutonomousCreature &a);
void immobilizeStickyHazardTargets(ZoneTickContext &ctx, bool applyContactDamage);
void applyTotemOfLifeBoltImpact(cs::Continuation &c, const Profile &profile,
                                const cs::NativeConsequences &fx,
                                cs::NativeWizardState &s, unsigned owner,
                                int healAmount, unsigned targetSlot);
void applyGuardianTotemBoltImpact(cs::Continuation &c, const Profile &profile,
                                  const cs::NativeConsequences &fx,
                                  cs::NativeWizardState &s, unsigned owner,
                                  unsigned sourceSlot, int damage,
                                  unsigned targetSlot);
const std::array<ZonePulseFn, kHandlerKindCount> &totemPulseTable();
void executeRaiseDeadGraveyardCollapse(cs::Continuation &c, const Profile &profile,
                                       const cs::NativeConsequences &fx,
                                       unsigned effectIdx);
const std::array<TerrainEditFn, kHandlerKindCount> &terrainEditTable();
const std::array<BombardmentTriggerFn, kHandlerKindCount> &bombardmentTriggerTable();
const std::array<LightningTickFn, kHandlerKindCount> &lightningTickTable();

void configureLightningEffect(const cs::Continuation &c,
                              const Profile &profile,
                              const Pe32SpellDescriptor &desc,
                              const cs::NativeWizardSpell &sp,
                              cs::NativeExtendedEffect &ex,
                              reconstruction::EffectPlacementRecord *placement = nullptr);
void resolvePe32SkyLightningColumn(const cs::Continuation &c,
                                   const Profile &profile,
                                   cs::NativeExtendedEffect &ex,
                                   reconstruction::EffectPlacementRecord *placement = nullptr);
void configureBombardmentEffect(const Pe32SpellDescriptor &desc,
                                const cs::NativeWizardSpell &sp,
                                cs::NativeExtendedEffect &ex);
void setCastDeliveryPlacement(const cs::Continuation &c,
                              cs::NativeWizardEffect &e, int fx, int fy, int fz,
                              std::array<int, 3> startFine,
                              std::array<int, 3> endFine, int arcPeakZ);
bool initCastDeliveryFlight(const cs::Continuation &c,
                            const Profile &profile,
                            const cs::NativeWizardState &s,
                            cs::NativeWizardEffect &e,
                            unsigned deliveryType,
                            bool useOriginCell = false);
bool activateExtendedSpellPayload(const cs::NativeWizardState &s,
                                  cs::NativeWizardEffect &e);
bool validateAndDropFireAnchor(cs::Continuation &c, const Profile &profile,
                               cs::NativeWizardEffect &e);
void markFireCellHazardFlags(cs::Continuation &c, const Profile &profile,
                             m::Cell fc);
void clearFireHazardFlags(cs::Continuation &c, const Profile &profile,
                          const cs::NativeWizardEffect &expiring);
// Exact Chaos.exe 0x004906f0 (placement headroom 6/7/8, stacking [0x14d..0x16e],
// creature/z=0 guards -> mana refund on fail) + 0x0048fdd0 (cancels overlapping
// Fire / Gooey Blob at totem cell on valid placement).
bool validateTotemPlacementAndClearHazards(cs::Continuation &c, const Profile &profile,
                                           cs::NativeWizardState &s,
                                           cs::NativeWizardEffect &e);
bool snapGroundSpellAnchor25(cs::Continuation &c, const Profile &profile,
                             cs::NativeWizardEffect &e);
void expandGooeyBlob2x2Footprint(cs::Continuation &c, const Profile &profile,
                                 cs::NativeExtendedEffect &ex);

void clearTotemPillarCell(cs::Continuation &c, const Profile &profile,
                          std::size_t idx);
void setTotemColumnBlocked(cs::Continuation &c, const Profile &profile,
                           m::Cell base, bool blocked, unsigned spellId = 0u);
void tickTotemEffect(cs::Continuation &c, const Profile &profile,
                     m::OwnedCreatureCommands &commands,
                     const cs::NativeConsequences &fx,
                     cs::NativeWizardState &s,
                     const Pe32SpellDescriptor &desc,
                     unsigned slotIdx,
                     cs::NativeWizardEffect &e);
void advanceSecondaryStatusesAndAlignment(cs::Continuation &c,
                                          const Profile &profile,
                                          m::OwnedCreatureCommands &commands,
                                          const cs::NativeConsequences &fx);
void tickTargetedExtendedEffect(cs::Continuation &c, const Profile &profile,
                                m::OwnedCreatureCommands &commands,
                                const cs::NativeConsequences &fx,
                                cs::NativeWizardState &s,
                                const Pe32SpellDescriptor &desc,
                                unsigned slotIdx,
                                cs::NativeWizardEffect &e);
void tickAreaProjectileEffect(cs::Continuation &c, const Profile &profile,
                              const cs::NativeConsequences &fx,
                              cs::NativeWizardState &s,
                              const Pe32SpellDescriptor &desc, unsigned slotIdx,
                              cs::NativeWizardEffect &e,
                              SparseType3ProjectilePool &pool);
void tickBombardmentEffect(cs::Continuation &c, const Profile &profile,
                           const cs::NativeConsequences &fx,
                           cs::NativeWizardState &s,
                           const Pe32SpellDescriptor &desc, unsigned slotIdx,
                           cs::NativeWizardEffect &e);
void tickPersistentZoneEffect(cs::Continuation &c, const Profile &profile,
                              m::OwnedCreatureCommands &commands,
                              const cs::NativeConsequences &fx,
                              cs::NativeWizardState &s,
                              const Pe32SpellDescriptor &desc, unsigned slotIdx,
                              cs::NativeWizardEffect &e,
                              std::vector<bool> *alreadyTicked = nullptr,
                              const std::function<void(unsigned)> *stepProjectilesAtSlot = nullptr,
                              const std::function<void(unsigned)> *stepSummonThrowAtSlot = nullptr);
void stepTangleVinePillar(cs::Continuation &c, const Profile &profile,
                          cs::NativeWizardState &s, unsigned slotIdx,
                          bool initialRootTick);
bool tickFireTileZone(cs::Continuation &c, const Profile &profile,
                      m::OwnedCreatureCommands &commands,
                      const cs::NativeConsequences &fx,
                      cs::NativeWizardState &s,
                      const Pe32SpellDescriptor &desc, unsigned slotIdx,
                      cs::NativeWizardEffect &e,
                      std::vector<bool> *alreadyTicked = nullptr,
                      const std::function<void(unsigned)> *stepProjectilesAtSlot = nullptr,
                      const std::function<void(unsigned)> *stepSummonThrowAtSlot = nullptr);
void igniteActorFromFireTile(cs::Continuation &c, const Profile &profile,
                             m::AutonomousCreature &victim, unsigned ownerId);
void unlinkGooeyActionObject(cs::Continuation &c, const Profile &profile, m::Cell pos,
                             bool clearFlag20 = true);
void applyPe32LightningGooeyCounterAtSpawn(cs::Continuation &c, const Profile &profile,
                                           cs::NativeWizardState &s, m::Cell to);
inline constexpr std::size_t kInlineFireTileMetaCap = 63u;

inline unsigned fireTileMetaAt(const cs::NativeWizardEffect &e, std::size_t k) {
  if (k < kInlineFireTileMetaCap)
    return e.placement.parameters[k];
  const std::size_t ov = k - kInlineFireTileMetaCap;
  return (e.extended && ov < e.extended->fireTileMeta.size())
             ? e.extended->fireTileMeta[ov]
             : 0u;
}

inline void setFireTileMetaAt(cs::NativeWizardEffect &e, std::size_t k, unsigned val) {
  if (k < kInlineFireTileMetaCap) {
    e.placement.parameters[k] = val;
    return;
  }
  if (!e.extended)
    return;
  const std::size_t ov = k - kInlineFireTileMetaCap;
  if (ov >= e.extended->fireTileMeta.size())
    e.extended->fireTileMeta.resize(ov + 1u, 0u);
  e.extended->fireTileMeta[ov] = val;
}

inline void resizeFireTileMeta(cs::NativeWizardEffect &e, std::size_t count) {
  if (!e.extended)
    return;
  if (count <= kInlineFireTileMetaCap)
    e.extended->fireTileMeta.clear();
  else
    e.extended->fireTileMeta.resize(count - kInlineFireTileMetaCap, 0u);
  if (e.extended->fireTileBirthTicks.size() > count)
    e.extended->fireTileBirthTicks.resize(count);
}

inline unsigned fireTileBirthTickAt(const cs::NativeWizardEffect &e, std::size_t k) {
  if (e.extended && k < e.extended->fireTileBirthTicks.size())
    return e.extended->fireTileBirthTicks[k];
  const unsigned raw = fireTileMetaAt(e, k) & 0x7ffu;
  return raw == 0x7ffu ? UINT32_MAX : raw;
}

inline void setFireTileBirthTickAt(cs::NativeWizardEffect &e, std::size_t k,
                                   std::uint32_t birthTick) {
  if (!e.extended)
    return;
  auto &bt = e.extended->fireTileBirthTicks;
  if (k >= bt.size()) {
    const std::size_t oldSz = bt.size();
    bt.resize(k + 1u, 0u);
    for (std::size_t i = oldSz; i < k; ++i) {
      const unsigned raw = fireTileMetaAt(e, i) & 0x7ffu;
      bt[i] = (raw == 0x7ffu) ? UINT32_MAX : raw;
    }
  }
  bt[k] = birthTick;
}

inline bool isFireTileCancelledAt(const cs::NativeWizardEffect &e, std::size_t k) {
  if (e.extended && k < e.extended->fireTileBirthTicks.size())
    return e.extended->fireTileBirthTicks[k] == UINT32_MAX;
  return (fireTileMetaAt(e, k) & 0x7ffu) == 0x7ffu;
}

inline void cancelFireTileAt(cs::NativeWizardEffect &e, std::size_t k) {
  setFireTileMetaAt(e, k, (fireTileMetaAt(e, k) & ~0x7ffu) | 0x7ffu);
  setFireTileBirthTickAt(e, k, UINT32_MAX);
}

inline thread_local const std::vector<unsigned> *gActivePendingFireSpreadOrds = nullptr;
inline thread_local const cs::NativeWizardEffect *gActiveTickingFireCluster = nullptr;

inline unsigned allocatePe32FireClusterOrd(
    const cs::NativeWizardState &s,
    unsigned /*tick*/ = 0u,
    unsigned minOrd = 2u,
    const std::vector<cs::NativeCreatureProjectile> *projectiles = nullptr,
    unsigned callerOrd = UINT32_MAX) {
  constexpr std::size_t kOrdParam = 58u;
  if (!s.economy.originalRules)
    return 0u;
  const cs::NativeWizardEffect *fire = nullptr;
  for (const auto &ef : s.effects) {
    if (ef.active && ef.extended && ef.spell == 58u &&
        ef.extended->kind == cs::NativeExtendedEffectKind::persistentZone &&
        ef.extended->hopsRemaining == 64u && ef.extended->damage > 0 &&
        !ef.extended->trailCells.empty()) {
      fire = &ef;
      break;
    }
  }
  if (!fire)
    return 0u;
  const auto &fex = *fire->extended;
  for (unsigned ord = minOrd; ord < 1023u; ++ord) {
    bool used = false;
    for (std::size_t k = 0u; k < fex.trailCells.size(); ++k) {
      if (((fireTileMetaAt(*fire, k) >> 22u) & 0x3ffu) == ord) {
        used = true;
        break;
      }
    }
    if (used)
      continue;
    if (gActivePendingFireSpreadOrds) {
      for (unsigned pOrd : *gActivePendingFireSpreadOrds) {
        if (pOrd == ord) {
          used = true;
          break;
        }
      }
      if (used)
        continue;
    }
    if (projectiles) {
      for (const auto &pr : *projectiles) {
        if (pr.active &&
            pr.placement.parameters[kPe32ProjectileFireClusterOrdParam] == ord + 1u) {
          used = true;
          break;
        }
      }
      if (used)
        continue;
    }
    for (const auto &ef : s.effects) {
      if (!ef.active || &ef == fire)
        continue;
      if (ef.spell == 75u && ef.extended &&
          ef.extended->kind == cs::NativeExtendedEffectKind::persistentZone) {
        for (unsigned sv = 0u; sv < 36u; ++sv) {
          if (ef.placement.parameters[sv] == ord) {
            used = true;
            break;
          }
        }
        if (used)
          break;
      }
      if (ef.placement.parameters[kOrdParam] == 0u ||
          ef.placement.parameters[kOrdParam] != ord)
        continue;
      if ((ef.spell == 62u || ef.spell == 89u) && ef.extended &&
          ef.extended->kind == cs::NativeExtendedEffectKind::persistentZone &&
          ef.extended->appliedCount + 1u >= 12u) {
        continue;
      }
      if (((ef.spell == 34u && ef.extended &&
            ef.extended->kind == cs::NativeExtendedEffectKind::lightning &&
            ef.extended->resolved) ||
           ((ef.placement.type == 19u || ef.placement.type == 81u ||
             ef.placement.type == 0x58u) &&
            ef.extended)) &&
          ef.extended->remainingTicks <= 1u &&
          &ef > fire &&
          ord < callerOrd) {
        continue;
      }
      used = true;
      break;
    }
    if (!used)
      return ord;
  }
  return 0u;
}

inline unsigned assignPe32FireClusterLowOrd(
    cs::NativeWizardState &s, unsigned /*slot*/, unsigned tick, unsigned minOrd,
    const std::vector<cs::NativeCreatureProjectile> *projectiles = nullptr,
    unsigned callerOrd = UINT32_MAX) {
  constexpr std::size_t kOrdParam = 58u;
  if (!s.economy.originalRules)
    return 0u;
  for (unsigned fi = 0u; fi < s.effects.size(); ++fi) {
    auto &fe = s.effects[fi];
    if (!fe.active || !fe.extended || fe.spell != 58u ||
        fe.extended->kind != cs::NativeExtendedEffectKind::persistentZone ||
        fe.extended->hopsRemaining != 64u || fe.extended->damage <= 0 ||
        fe.extended->trailCells.empty()) {
      continue;
    }
    const bool useLow = (fe.placement.units[1] > fe.placement.units[0]);
    if (useLow) {
      if (fe.placement.units[1] > fe.placement.units[0])
        --fe.placement.units[1];
      if (fe.placement.units[0] == 0u)
        return 1023u;
      // Exact Chaos.exe 0x0049cdb0: Fire spreads have already recycled `units[0]`
      // lower slots (ord 0..units[0]-1); place this new effect strictly after them
      // and strictly before the original Fire BlastWave tiles.
      auto &fex = *fe.extended;
      const unsigned insertOrd = std::max(fe.placement.units[0], fex.pulseInterval);
      if (insertOrd < 1022u) {
        fex.pulseInterval = std::min(insertOrd + 1u, 0x3ffu);
        for (std::size_t k = 0u; k < fex.trailCells.size(); ++k) {
          const unsigned meta = fireTileMetaAt(fe, k);
          const unsigned curOrd = (meta >> 22u) & 0x3ffu;
          if (curOrd >= insertOrd) {
            const unsigned nextOrd = std::min(curOrd + 1u, 0x3ffu);
            setFireTileMetaAt(fe, k, (meta & 0x3fffffu) | (nextOrd << 22u));
          }
        }
        for (auto &other : s.effects) {
          if (!other.active || &other == &fe)
            continue;
          const unsigned curOtherOrd = other.placement.parameters[kOrdParam];
          if (curOtherOrd >= insertOrd && curOtherOrd < 1023u) {
            other.placement.parameters[kOrdParam] =
                std::min(curOtherOrd + 1u, 1022u);
          }
        }
        return insertOrd;
      }
      return 1023u;
    }
    // Exact Chaos.exe 0x0049cdb0: when ET 6 Fire BlastWave detonated at slot 125
    // (ex.radius == 0), slot 125 (ord 0 / sentinel 1023) is freed below Fire tile #1.
    // If slot 125 is currently unoccupied by any Fire tile or ord-1023 effect,
    // a new cast recycles slot 125 before touching interior BlastWave holes.
    if (fe.extended->radius == 0u && fe.extended->appliedCount >= 16u &&
        fe.placement.units[0] == 0u) {
      const unsigned lowCap = std::max(1u, fi);
      unsigned ordZeroUsed = 0u;
      bool lowSlotPluggedBySiblingBlast = false;
      for (std::size_t k = 0u; k < fe.extended->trailCells.size(); ++k) {
        if (((fireTileMetaAt(fe, k) >> 22u) & 0x3ffu) == 0u)
          ++ordZeroUsed;
      }
      for (const auto &other : s.effects) {
        if (!other.active || &other == &fe)
          continue;
        if (other.spell == 58u && other.extended &&
            other.extended->kind == cs::NativeExtendedEffectKind::persistentZone &&
            other.extended->hopsRemaining == 64u &&
            other.extended->radius > 0u && other.extended->appliedCount < 16u) {
          ordZeroUsed += other.extended->radius;
          lowSlotPluggedBySiblingBlast = true;
          continue;
        }
        if (other.placement.parameters[kOrdParam] == 1023u) {
          if ((other.placement.type == 19u || other.placement.type == 81u ||
               other.placement.type == 0x58u) &&
              other.extended && other.extended->remainingTicks <= 1u &&
              &other > &fe)
            continue;
          ++ordZeroUsed;
        }
      }
      if (ordZeroUsed < lowCap)
        return lowSlotPluggedBySiblingBlast ? ordZeroUsed : 1023u;
    }
    break;
  }
  return allocatePe32FireClusterOrd(s, tick, minOrd, projectiles, callerOrd);
}

inline unsigned countFreePe32FireClusterOrdsBelow(const cs::NativeWizardState &s,
                                                  unsigned maxOrd) {
  constexpr std::size_t kOrdParam = 58u;
  if (!s.economy.originalRules || maxOrd == 0u)
    return 0u;
  const cs::NativeWizardEffect *fire = nullptr;
  for (const auto &ef : s.effects) {
    if (ef.active && ef.extended && ef.spell == 58u &&
        ef.extended->kind == cs::NativeExtendedEffectKind::persistentZone &&
        ef.extended->hopsRemaining == 64u && ef.extended->damage > 0 &&
        !ef.extended->trailCells.empty()) {
      fire = &ef;
      break;
    }
  }
  if (!fire)
    return 0u;
  const auto &fex = *fire->extended;
  unsigned freeCount = 0u;
  for (unsigned ord = 0u; ord < maxOrd; ++ord) {
    bool used = false;
    for (std::size_t k = 0u; k < fex.trailCells.size(); ++k) {
      if (((fireTileMetaAt(*fire, k) >> 22u) & 0x3ffu) == ord) {
        used = true;
        break;
      }
    }
    if (used)
      continue;
    for (const auto &ef : s.effects) {
      if (!ef.active || &ef == fire)
        continue;
      if (ef.spell == 75u && ef.extended &&
          ef.extended->kind == cs::NativeExtendedEffectKind::persistentZone) {
        for (unsigned sv = 0u; sv < 36u; ++sv) {
          if (ef.placement.parameters[sv] == ord) {
            used = true;
            break;
          }
        }
        if (used)
          break;
      }
      if (ef.placement.parameters[kOrdParam] == 0u ||
          ef.placement.parameters[kOrdParam] != ord)
        continue;
      if ((ef.spell == 62u || ef.spell == 89u) && ef.extended &&
          ef.extended->kind == cs::NativeExtendedEffectKind::persistentZone &&
          ef.extended->appliedCount + 1u >= 12u) {
        continue;
      }
      if (ef.spell == 34u && ef.extended &&
          ef.extended->kind == cs::NativeExtendedEffectKind::lightning &&
          ef.extended->resolved && ef.extended->remainingTicks <= 1u) {
        continue;
      }
      used = true;
      break;
    }
    if (!used)
      ++freeCount;
  }
  return freeCount;
}

constexpr std::size_t kPe32FireClusterOrdParam = 58u;
constexpr std::size_t kPe32CastPoolUsedParam = 57u;
constexpr std::size_t kPe32BlastLeaseParentFreedParam = 56u;
constexpr std::size_t kPe32BlastLeaseAvailParam = 55u;
constexpr std::size_t kPe32CastDeferTickParam = 53u;

unsigned registerPe32BlastPoolLease(cs::Continuation &c, const Profile &profile,
                                    cs::NativeWizardState &s,
                                    const game::Pe32BlastWaveGrid &wave,
                                    unsigned et45LifeTicks);
void prepareSuperFireballDetonation(cs::Continuation &c, const Profile &profile,
                                    m::OwnedCreatureCommands &commands,
                                    const cs::NativeConsequences &fx,
                                    cs::NativeWizardState &s, unsigned slotIdx,
                                    cs::NativeWizardEffect &e);
void stepFallingTerrainCollapse(cs::Continuation &c, const Profile &profile,
                                m::OwnedCreatureCommands &commands,
                                const cs::NativeConsequences &fx,
                                cs::NativeWizardEffect &e);
void stepFallingWorldObject(cs::Continuation &c, const Profile &profile,
                            cs::NativeWizardEffect &e);
void tickCastDeliveryEffect(cs::Continuation &c, const Profile &profile,
                            m::OwnedCreatureCommands &commands,
                            const cs::NativeConsequences &fx,
                            cs::NativeWizardState &s,
                            const Pe32SpellDescriptor &desc, unsigned slotIdx,
                            cs::NativeWizardEffect &e);
void tickLightningEffect(cs::Continuation &c, const Profile &profile,
                         const cs::NativeConsequences &fx, cs::NativeWizardState &s,
                         const Pe32SpellDescriptor &desc, cs::NativeWizardEffect &e);

} // namespace mnm::encounter::spell_detail
