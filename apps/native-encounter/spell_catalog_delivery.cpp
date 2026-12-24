#include "spell_catalog_internal.hpp"
#include "../../reconstruction/animation/controller.hpp"
#include "../../reconstruction/rendering/creature_footprint.hpp"
#include "../../reconstruction/rendering/effect_motion_initializer.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../command-session/native_regional.hpp"
#include "../command-session/native_regional_graph.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace mnm::encounter {
using namespace spell_detail;

bool spawnTangleSeedTrap(cs::Continuation &c, const Profile &profile,
                         unsigned actor, unsigned durationTicks) {
  if (!c.native.wizards || actor >= c.world.creatures.size())
    return false;
  auto &s = *c.native.wizards;
  auto freeIt = std::find_if(s.effects.begin(), s.effects.end(),
                             [](const auto &ef) { return !ef.active; });
  if (freeIt == s.effects.end())
    return false;
  const auto &caster = c.world.creatures.at(actor);
  const auto dims = c.world.dimensions;
  // Chaos.exe 0x00467d5f..0x00467da4: 1 tile behind caster facing direction (dir - 4) mod 8.
  constexpr int kDx[8] = {0, 1, 1, 1, 0, -1, -1, -1};
  constexpr int kDy[8] = {-1, -1, 0, 1, 1, 1, 0, -1};
  const unsigned behindDir = (c.actions.motion.at(actor).direction + 4u) & 7u;
  auto wrapAxis = [](int v, int span) {
    if (span <= 0)
      return 0;
    int r = v % span;
    return r < 0 ? r + span : r;
  };
  const int bx = profile.navigationSeal.empty()
                     ? wrapAxis(caster.ai.position.x + kDx[behindDir], dims.x)
                     : std::clamp(caster.ai.position.x + kDx[behindDir], 0,
                                  std::max(0, dims.x - 1));
  const int by = profile.navigationSeal.empty()
                     ? wrapAxis(caster.ai.position.y + kDy[behindDir], dims.y)
                     : std::clamp(caster.ai.position.y + kDy[behindDir], 0,
                                  std::max(0, dims.y - 1));
  int bz = std::clamp(caster.ai.position.z, 0, std::max(0, dims.z - 1));
  const bool hasCells =
      dims.x > 0 && dims.y > 0 && dims.z > 0 &&
      c.native.cells.size() ==
          std::size_t(dims.x) * std::size_t(dims.y) * std::size_t(dims.z);
  auto cellKindAt = [&](int z) -> std::uint16_t {
    if (!hasCells || z < 0 || z >= dims.z)
      return 0u;
    const std::size_t idx =
        (std::size_t(z) * std::size_t(dims.y) + std::size_t(by)) *
            std::size_t(dims.x) +
        std::size_t(bx);
    return idx < c.native.cells.size() ? c.native.cells[idx].kind : 0u;
  };
  auto isFullSolidAt = [&](int z) -> bool {
    const std::uint16_t k = cellKindAt(z);
    return k != 0u && k < profile.native.terrain.size() &&
           profile.native.terrain[k].classification_94 == 0x10;
  };
  // Exact Chaos.exe 0x00467e0e (G04): drop downward through air (tileId == 0).
  while (bz > 0 && cellKindAt(bz) == 0u)
    --bz;
  // Exact Chaos.exe 0x00467e4e / 0x00467e9b (G05/G06): climb above full-height 0x10 solid blocks.
  while (bz + 1 < dims.z && isFullSolidAt(bz))
    ++bz;
  const m::Cell behind{bx, by, bz};
  const auto &desc35 = pe32SpellDescriptor(35u);
  const auto &meta35 = spellMetaFor(s, 35u);
  const int chainLen =
      spellData1(profile, 35u, desc35.defaultData1 > 0 ? desc35.defaultData1 : 5);
  const unsigned gen = freeIt->generation;
  *freeIt = {};
  freeIt->generation = gen;
  increment(freeIt->generation);
  freeIt->active = true;
  freeIt->spell = 35u; // Tangle Vine (EffectType 0x38)
  cs::NativeExtendedEffect ex;
  ex.kind = cs::NativeExtendedEffectKind::persistentZone;
  ex.source = actor;
  ex.owner = unsigned(caster.ai.owner);
  ex.origin = caster.ai.position;
  ex.aim = behind;
  ex.radius = 2u;
  // Exact 0x00467ee5..0x00467ef9: root vine (wingDir=-1 => damage=0), chain length = SPELL[35].Data1.
  ex.damage = 0;
  ex.strength = std::max(1, meta35.strength > 0 ? meta35.strength : desc35.defaultStrength);
  ex.hopsRemaining = unsigned(std::max(0, chainLen));
  ex.appliedCount = 0u;
  ex.remainingTicks = durationTicks > 0u ? durationTicks : 100u;
  ex.pulseInterval = s.economy.originalRules ? 1u : 5u;
  ex.pulseCounter = 0u;
  ex.trailCells = {behind};
  freeIt->extended = std::move(ex);

  // Exact Chaos.exe 0x00467f1e..0x00467f36 (G07): optional secondary EffectType 0x28 burst (param 0x1f).
  auto fxIt = std::find_if(s.effects.begin(), s.effects.end(),
                           [](const auto &ef) { return !ef.active; });
  if (fxIt != s.effects.end()) {
    const unsigned fxGen = fxIt->generation;
    *fxIt = {};
    fxIt->generation = fxGen;
    increment(fxIt->generation);
    fxIt->active = true;
    fxIt->spell = 35u;
    fxIt->placement.active = true;
    fxIt->placement.initialized = true;
    fxIt->placement.type = 0x28u;
    fxIt->placement.units = {
        static_cast<std::uint32_t>(behind.x * 32 + 16),
        static_cast<std::uint32_t>(behind.y * 32 + 16),
        static_cast<std::uint32_t>(behind.z * 16),
    };
    fxIt->placement.parameters[0] = 0x1fu;
    cs::NativeExtendedEffect burst;
    burst.kind = cs::NativeExtendedEffectKind::terrainEdit;
    burst.resolved = true;
    burst.source = actor;
    burst.owner = unsigned(caster.ai.owner);
    burst.origin = behind;
    burst.aim = behind;
    burst.damage = 0x1f;
    burst.remainingTicks = 8u;
    burst.pulseInterval = 1u;
    fxIt->extended = std::move(burst);
  }
  return true;
}

bool launchSpecialSummonDelivery(cs::Continuation &c, const Profile &profile,
                                 m::OwnedCreatureCommands &commands,
                                 unsigned slot, unsigned actor, unsigned spell,
                                 unsigned target, m::Cell aim,
                                 unsigned refundCost) {
  if (!c.native.wizards || profile.dynamicSpecies.empty())
    return false;
  const auto &desc = pe32SpellDescriptor(spell);
  if (desc.tracksTargetActor &&
      (target >= c.world.creatures.size() || !living(c.world.creatures.at(target))))
    return false;
  const bool isCorpseRaiseDead =
      spell == 52u && target < c.world.creatures.size() &&
      c.world.creatures[target].ai.active &&
      c.world.creatures[target].ai.health == 0u &&
      (c.world.creatures[target].ai.corpseA != 0u ||
       c.world.creatures[target].ai.corpseB != 0u);
  const bool hasFreeSlot = isCorpseRaiseDead || std::any_of(
      c.world.creatures.begin(), c.world.creatures.end(),
      [&](const auto &a) { return cs::nativeWorldSummonAvailable(c, a.ai.slot); });
  if (!hasFreeSlot)
    return false;

  const unsigned castDeliv = cs::pe32SpellCastDeliveryType(spell, actor, target);
  auto &s = *c.native.wizards;
  if (castDeliv != 0u && slot < s.effects.size() && !s.effects[slot].active) {
    auto &e = s.effects[slot];
    const unsigned generation = e.generation;
    e = {};
    e.generation = generation;
    increment(e.generation);
    e.active = true;
    e.spell = spell;
    cs::NativeExtendedEffect ex;
    ex.source = actor;
    ex.target = (desc.tracksTargetActor || isCorpseRaiseDead) ? target : UINT32_MAX;
    ex.owner = unsigned(c.world.creatures.at(actor).ai.owner);
    ex.origin = c.world.creatures.at(actor).ai.position;
    ex.aim = ((desc.tracksTargetActor || isCorpseRaiseDead) &&
              target < c.world.creatures.size())
                 ? c.world.creatures.at(target).ai.position
                 : aim;
    ex.radius = 1u;
    ex.damage = int(std::min<unsigned>(refundCost, 100000u));
    e.extended = std::move(ex);
    if (initCastDeliveryFlight(c, profile, s, e, castDeliv))
      return true;
    e.active = false;
    e.extended.reset();
  }
  return performSpecialSummon(c, profile, commands, actor, spell, target, aim);
}

void createExtendedSpellEffect(cs::Continuation &c, const Profile &profile,
                               m::OwnedCreatureCommands &commands,
                               const cs::NativeConsequences &fx, unsigned slot,
                               unsigned deliveryType,
                               const cast::CastEffectDescriptor &d) {
  (void)deliveryType;
  auto &s = *c.native.wizards;
  auto &e = s.effects.at(slot);
  need(!e.active, "extended wizard effect slot busy");
  const unsigned generation = e.generation;
  e = {};
  e.generation = generation;
  increment(e.generation);
  e.active = true;
  e.spell = d[8];

  const unsigned spell = e.spell;
  const unsigned source = d[6];
  const unsigned target = d[7];
  const unsigned owner = unsigned(c.world.creatures.at(source).ai.owner);
  const auto dims = c.world.dimensions;
  const m::Cell aimCell{
      std::clamp(int(d[3]) / 32, 0, std::max(0, dims.x - 1)),
      std::clamp(int(d[4]) / 32, 0, std::max(0, dims.y - 1)),
      std::clamp(int(d[5]) / 16, 0, std::max(0, dims.z - 1))};
  const auto &desc = pe32SpellDescriptor(spell);
  const auto &sp = s.spells.at(spell);
  const auto &meta = spellMetaFor(s, spell);
  const auto cat = desc.category;

  cs::NativeExtendedEffect ex;
  ex.source = source;
  ex.target = target;
  ex.owner = owner;
  ex.origin = c.world.creatures.at(source).ai.position;
  ex.aim = (target < c.world.creatures.size() &&
            (desc.tracksTargetActor || living(c.world.creatures.at(target))))
               ? c.world.creatures.at(target).ai.position
               : aimCell;
  ex.radius = std::max(1u, meta.radius > 0 ? meta.radius : desc.defaultRadius);
  ex.damage = meta.damage > 0 ? meta.damage : sp.magnitude;
  ex.strength = meta.strength > 0 ? meta.strength : sp.magnitude;

  const unsigned pe32Delivery = cs::pe32SpellCastDeliveryType(spell, source, target);
  if (pe32Delivery != 0u) {
    e.extended = std::move(ex);
    if (initCastDeliveryFlight(c, profile, s, e, pe32Delivery)) {
      applySpellAlignmentBalance(s, source, spell);
      return;
    }
    if (activateExtendedSpellPayload(s, e) &&
        validateAndDropFireAnchor(c, profile, e) &&
        validateTotemPlacementAndClearHazards(c, profile, s, e) &&
        snapGroundSpellAnchor25(c, profile, e)) {
      if (desc.kind == Pe32SpellHandlerKind::gooeyBlob && e.extended)
        expandGooeyBlob2x2Footprint(c, profile, *e.extended);
      applySpellAlignmentBalance(s, source, spell);
      return;
    }
    e.active = false;
    e.extended.reset();
    return;
  }

  if (cat == cs::NativeSpellCategory::projectile) {
    ex.kind = cs::NativeExtendedEffectKind::areaProjectile;
    ex.remainingTicks = unsigned(std::max(12, sp.duration > 0 ? sp.duration : 60));
    ex.pulseInterval = 1;
    auto input = d;
    input[8] = 73u; // Reuse recovered type3 projectile creature-collision kernel.
    input[9] = unsigned(std::clamp(sp.speed > 0 ? sp.speed : 24, 4, 64));
    initializeType3Projectile(c, input, e.placement, e.movement.movement);
    e.extended = std::move(ex);
    applySpellAlignmentBalance(s, source, spell);
    return;
  }

  if (cat == cs::NativeSpellCategory::lightning) {
    configureLightningEffect(desc, sp, ex);
    e.extended = std::move(ex);
    applySpellAlignmentBalance(s, source, spell);
    return;
  }

  if (cat == cs::NativeSpellCategory::bombardment) {
    configureBombardmentEffect(desc, sp, ex);
    if (desc.kind == Pe32SpellHandlerKind::stormLightning && s.economy.originalRules &&
        c.native.tick <= 12u) {
      // Exact Chaos.exe 0x0048dde1: during ticks <= 12 while t=1 EVT spawn effects
      // occupy lower slots, Storm Lightning spawns its persistent cloud (EffectType 0x16)
      // in the next free pool slot above slot so it ticks once on its spawn tick;
      // after t=12 it reuses slot 0 directly.
      unsigned cloudSlot = UINT32_MAX;
      for (unsigned j = slot + 1u; j < s.effects.size(); ++j) {
        if (!s.effects[j].active) {
          cloudSlot = j;
          break;
        }
      }
      const std::size_t cap = std::max<std::size_t>(s.effectCapacity, s.effects.size());
      if (cloudSlot == UINT32_MAX && s.effects.size() < cap) {
        cloudSlot = unsigned(s.effects.size());
        s.effects.emplace_back();
      }
      if (cloudSlot != UINT32_MAX) {
        auto &orig = s.effects.at(slot);
        orig.active = false;
        orig.extended.reset();
        auto &ce = s.effects.at(cloudSlot);
        const unsigned cgen = ce.generation;
        ce = {};
        ce.generation = cgen;
        increment(ce.generation);
        ce.active = true;
        ce.spell = spell;
        ce.extended = std::move(ex);
        applySpellAlignmentBalance(s, source, spell);
        return;
      }
    }
    e.extended = std::move(ex);
    applySpellAlignmentBalance(s, source, spell);
    return;
  }

  e.extended = std::move(ex);
  if (activateExtendedSpellPayload(s, e) &&
      validateAndDropFireAnchor(c, profile, e) &&
      validateTotemPlacementAndClearHazards(c, profile, s, e) &&
      snapGroundSpellAnchor25(c, profile, e)) {
    if (desc.kind == Pe32SpellHandlerKind::gooeyBlob && e.extended)
      expandGooeyBlob2x2Footprint(c, profile, *e.extended);
    applySpellAlignmentBalance(s, source, spell);
    return;
  }

  (void)profile;
  (void)commands;
  (void)fx;
  e.active = false;
  e.extended.reset();
}

bool launchScriptedTrapSpell(cs::Continuation &c, const Profile &profile,
                             unsigned spell, m::Cell srcCell, m::Cell targetCell,
                             std::optional<unsigned> targetActorSlot,
                             unsigned trapAttacker, int trapOwner) {
  if (!c.native.wizards || spell == 0u || spell >= c.native.wizards->spells.size())
    return false;
  auto &s = *c.native.wizards;
  const auto &desc = pe32SpellDescriptor(spell);
  const auto cat = desc.category;
  const bool isSummon = (desc.kind == Pe32SpellHandlerKind::summon) || (spell >= 1u && spell <= 27u);
  const bool isCureOrBlood =
      (desc.kind == Pe32SpellHandlerKind::cure || desc.kind == Pe32SpellHandlerKind::bloodLust);
  const bool isExtendedTrap =
      (cat == cs::NativeSpellCategory::lightning ||
       cat == cs::NativeSpellCategory::bombardment ||
       cat == cs::NativeSpellCategory::allyBuff ||
       cat == cs::NativeSpellCategory::enemyDebuff ||
       cat == cs::NativeSpellCategory::areaHazard ||
       cat == cs::NativeSpellCategory::totem ||
       cat == cs::NativeSpellCategory::terrain);
  if (!isSummon && !isCureOrBlood && !isExtendedTrap)
    return false;

  const std::size_t maxSlots = std::max<std::size_t>(s.effectCapacity, s.effects.size());
  unsigned slot = UINT32_MAX;
  for (unsigned i = 0; i < s.effects.size(); ++i) {
    if (!s.effects[i].active) {
      slot = i;
      break;
    }
  }
  if (slot == UINT32_MAX) {
    if (s.effects.size() < maxSlots) {
      slot = unsigned(s.effects.size());
      s.effects.emplace_back();
    } else {
      // Spell belongs to launchScriptedTrapSpell; do NOT fall through to
      // firing a fallback hostile projectile at slot 0 when effect pool is full.
      return true;
    }
  }

  auto &e = s.effects.at(slot);
  const unsigned generation = e.generation;
  e = {};
  e.generation = generation;
  increment(e.generation);
  e.active = true;
  e.spell = spell;

  const auto dims = c.world.dimensions;
  const int spanFx = std::max(1, dims.x * 32);
  const int spanFy = std::max(1, dims.y * 32);
  const int maxFz = std::max(0, dims.z * 16 - 1);

  if (isSummon) {
    cs::NativeExtendedEffect ex;
    ex.kind = cs::NativeExtendedEffectKind::summonThrow;
    ex.source = 0u;
    ex.target = UINT32_MAX;
    ex.owner = 0u;
    ex.origin = srcCell;
    ex.aim = targetCell;
    ex.radius = 1u;
    ex.damage = 0;
    const int dxTiles = game::pe32TorusSignedDelta(targetCell.x, srcCell.x, dims.x);
    const int dyTiles = game::pe32TorusSignedDelta(targetCell.y, srcCell.y, dims.y);
    const double distTiles = std::hypot(double(dxTiles), double(dyTiles));
    const unsigned travelTicks =
        unsigned(std::clamp(int(std::lround(distTiles * 2.2)) + 4, 5, 16));
    ex.pulseInterval = travelTicks;
    ex.pulseCounter = 0u;
    ex.remainingTicks = travelTicks;
    const int p0x = wrapCoord(srcCell.x * 32 + 16, spanFx);
    const int p0y = wrapCoord(srcCell.y * 32 + 16, spanFy);
    const int p0z = std::clamp(srcCell.z * 16 + 20, 0, maxFz);
    e.placement.active = true;
    e.placement.initialized = true;
    e.placement.type = 6u; // THROWCAST
    e.placement.units = {std::uint32_t(p0x), std::uint32_t(p0y), std::uint32_t(p0z)};
    e.placement.position = {std::uint32_t(p0x >> 5), std::uint32_t(p0y >> 5),
                            std::uint32_t(p0z >> 4)};
    e.placement.cell =
        (e.placement.position[2] * unsigned(dims.y) + e.placement.position[1]) *
            unsigned(dims.x) +
        e.placement.position[0];
    ex.trailCells.push_back(srcCell);
    e.extended = std::move(ex);
    return true;
  }

  if (isCureOrBlood) {
    const unsigned targetSlot = targetActorSlot.value_or(0u);
    if (targetSlot >= c.world.creatures.size()) {
      e.active = false;
      return false;
    }
    const auto &tgt = c.world.creatures.at(targetSlot);
    e.cure.type = 11u;
    e.cure.spell = spell;
    e.cure.source = 0u;
    e.cure.target = targetSlot;
    e.cure.deliveryMode = 0u;
    e.cure.attribution = 0u;
    e.cure.position = {tgt.finePosition.x + tgt.aimXY, tgt.finePosition.y + tgt.aimXY,
                       tgt.finePosition.z + tgt.aimZ};
    const bool isCure = (desc.kind == Pe32SpellHandlerKind::cure);
    const unsigned asset = isCure ? s.cureAsset : s.bloodLustAsset;
    const unsigned seqIdx = isCure ? s.cureSequence : s.bloodLustSequence;
    if (asset < profile.native.animation.size()) {
      const auto &a = profile.native.animation[asset];
      if (seqIdx + 1u < a.starts.size()) {
        std::vector<assets::AnimationRecord> recs(
            a.records.begin() + a.starts[seqIdx],
            a.records.begin() + a.starts[seqIdx + 1u]);
        r::NoCdAnimationController player(std::move(recs));
        player.start();
        e.animationAsset = asset;
        e.animationSequence = seqIdx;
        e.animation = player.state();
      }
    }
    return true;
  }

  const auto &sp = s.spells.at(spell);
  const auto &meta = spellMetaFor(s, spell);
  const bool friendlySpell = (cat == cs::NativeSpellCategory::allyBuff);
  const unsigned effSource = friendlySpell ? 0u : trapAttacker;
  const unsigned effOwner =
      friendlySpell ? 0u : static_cast<unsigned>(std::max(0, trapOwner));
  const unsigned effTarget = targetActorSlot.value_or(UINT32_MAX);

  cs::NativeExtendedEffect ex;
  ex.source = effSource;
  ex.target = effTarget;
  ex.owner = effOwner;
  ex.origin = srcCell;
  ex.aim = (effTarget < c.world.creatures.size())
               ? c.world.creatures.at(effTarget).ai.position
               : targetCell;
  ex.radius = std::max(1u, meta.radius > 0 ? meta.radius : desc.defaultRadius);
  ex.damage = meta.damage > 0 ? meta.damage : sp.magnitude;
  ex.strength = meta.strength > 0 ? meta.strength : sp.magnitude;

  const unsigned pe32Delivery = cs::pe32SpellCastDeliveryType(spell, effSource, effTarget);
  if (pe32Delivery != 0u) {
    e.extended = std::move(ex);
    if (initCastDeliveryFlight(c, profile, s, e, pe32Delivery, true))
      return true;
    if (activateExtendedSpellPayload(s, e) &&
        validateAndDropFireAnchor(c, profile, e) &&
        validateTotemPlacementAndClearHazards(c, profile, s, e) &&
        snapGroundSpellAnchor25(c, profile, e)) {
      if (desc.kind == Pe32SpellHandlerKind::gooeyBlob && e.extended)
        expandGooeyBlob2x2Footprint(c, profile, *e.extended);
      return true;
    }
    e.active = false;
    e.extended.reset();
    return true;
  }

  if (cat == cs::NativeSpellCategory::lightning) {
    configureLightningEffect(desc, sp, ex);
    e.extended = std::move(ex);
    return true;
  }

  if (cat == cs::NativeSpellCategory::bombardment) {
    configureBombardmentEffect(desc, sp, ex);
    e.extended = std::move(ex);
    return true;
  }

  e.extended = std::move(ex);
  if (activateExtendedSpellPayload(s, e) &&
      validateAndDropFireAnchor(c, profile, e) &&
      snapGroundSpellAnchor25(c, profile, e))
    return true;
  e.active = false;
  e.extended.reset();
  return true;
}

} // namespace mnm::encounter

namespace mnm::encounter::spell_detail {
namespace {

bool advanceCastDeliveryFlight(const cs::Continuation &c,
                               const cs::NativeWizardState &s,
                               const Pe32SpellDescriptor &desc,
                               cs::NativeWizardEffect &e) {
  auto &ex = *e.extended;
  const unsigned spell = e.spell;
  const auto dims = c.world.dimensions;
  const unsigned total = std::max(1u, ex.pulseInterval);
  const int spanFx = std::max(1, dims.x * 32);
  const int spanFy = std::max(1, dims.y * 32);
  const int maxFz = std::max(0, dims.z * 16 - 1);
  const std::array<int, 3> startFine{
      int(e.placement.parameters[0]), int(e.placement.parameters[1]),
      int(e.placement.parameters[2])};
  std::array<int, 3> endFine{
      int(e.placement.parameters[3]), int(e.placement.parameters[4]),
      int(e.placement.parameters[5])};
  const int arcPeakZ = int(e.placement.parameters[6]);
  const bool isTotemBolt =
      e.placement.active && (e.placement.type == 0x2au || e.placement.type == 0x2eu);
  const unsigned savedBoltType = isTotemBolt ? e.placement.type : 0u;
  if ((desc.tracksTargetActor || isTotemBolt) &&
      ex.target < c.world.creatures.size() &&
      living(c.world.creatures.at(ex.target))) {
    const auto &tgt = c.world.creatures.at(ex.target);
    endFine = {wrapCoord(tgt.finePosition.x + 16, spanFx),
               wrapCoord(tgt.finePosition.y + 16, spanFy),
               std::clamp(tgt.finePosition.z + 12, 0, maxFz)};
    ex.aim = tgt.ai.position;
    // Exact Chaos.exe ET 30 (e.g. SPELL_85 Invisibility) tracks a moving target:
    // if the target walked farther away during flight, extend travelTicks to ceil(dist / speed).
    if (spell == 85u && s.economy.originalRules && ex.pulseCounter + 1u == total) {
      const auto &sp = s.spells.at(spell);
      const int speed = std::clamp(sp.speed > 0 ? sp.speed : 20, 10, 48);
      const double curDist = std::hypot(
          double(game::pe32TorusSignedDelta(endFine[0], startFine[0], spanFx)),
          double(game::pe32TorusSignedDelta(endFine[1], startFine[1], spanFy)));
      const unsigned dynTotal =
          unsigned(std::clamp(int(std::ceil(curDist / double(speed))), 2, 20));
      if (dynTotal > total) {
        ex.pulseInterval = dynTotal;
        ex.remainingTicks = std::max(ex.remainingTicks, dynTotal - ex.pulseCounter + 1u);
      }
    }
  }
  const unsigned effTotal = std::max(1u, ex.pulseInterval);
  ++ex.pulseCounter;
  const double t = double(std::min(ex.pulseCounter, effTotal)) / double(effTotal);
  const int dxFine = game::pe32TorusSignedDelta(endFine[0], startFine[0], spanFx);
  const int dyFine = game::pe32TorusSignedDelta(endFine[1], startFine[1], spanFy);
  const int fxPos = wrapCoord(
      int(std::lround(double(startFine[0]) + double(dxFine) * t)), spanFx);
  const int fyPos = wrapCoord(
      int(std::lround(double(startFine[1]) + double(dyFine) * t)), spanFy);
  const int baseZ = int(std::lround(
      double(startFine[2]) + double(endFine[2] - startFine[2]) * t));
  const int arcZ =
      arcPeakZ > 0 ? int(std::lround(4.0 * t * (1.0 - t) * double(arcPeakZ))) : 0;
  setCastDeliveryPlacement(c, e, fxPos, fyPos, baseZ + arcZ, startFine,
                           endFine, arcPeakZ);
  if (isTotemBolt)
    e.placement.type = savedBoltType;
  const m::Cell curCell{int(e.placement.position[0]),
                        int(e.placement.position[1]),
                        int(e.placement.position[2])};
  if (ex.trailCells.size() < 64 &&
      (ex.trailCells.empty() || !(ex.trailCells.back() == curCell)))
    ex.trailCells.push_back(curCell);
  if (ex.pulseCounter < effTotal) {
    if (ex.remainingTicks > 1u)
      --ex.remainingTicks;
    return false;
  }
  return true;
}

void activateSpecialSummonDelivery(cs::Continuation &c, const Profile &profile,
                                   m::OwnedCreatureCommands &commands,
                                   const cs::NativeWizardState &s,
                                   unsigned spell, cs::NativeWizardEffect &e) {
  auto &ex = *e.extended;
  const auto dims = c.world.dimensions;
  const unsigned source = ex.source;
  const unsigned target = ex.target;
  m::Cell aim = ex.aim;
  // Exact Chaos.exe 0x0048cc47..0x0048cd21 (SPELL_86 Illusion): ET 7 keeps its
  // (x, y) cell where the straight ray enters the target's 3D footprint and
  // adopts only target.z before calling 0x0048f490 -> 0x004f5230.
  if (spell == 86u && s.economy.originalRules &&
      target < c.world.creatures.size() && living(c.world.creatures.at(target))) {
    const auto &tgt = c.world.creatures.at(target);
    const std::int32_t wSub = dims.x * 32;
    const std::int32_t hSub = dims.y * 32;
    const std::int32_t dSub = dims.z * 16;
    if (wSub > 0 && hSub > 0 && dSub > 0) {
      std::int32_t sx = ex.origin.x * 32 + 16;
      std::int32_t sy = ex.origin.y * 32 + 16;
      std::int32_t sz = ex.origin.z * 16 + 32;
      if (source < c.world.creatures.size()) {
        const auto &src = c.world.creatures.at(source);
        const unsigned dir = source < c.actions.motion.size()
                                 ? (c.actions.motion[source].direction & 7u)
                                 : 0u;
        const m::Cell off =
            src.ai.type < profile.native.types.size()
                ? profile.native.types[src.ai.type].muzzleOffsets.at(dir)
                : m::Cell{};
        sx = wrapCoord(src.finePosition.x + src.aimXY + off.x, wSub);
        sy = wrapCoord(src.finePosition.y + src.aimXY + off.y, hSub);
        sz = std::clamp<std::int32_t>(src.finePosition.z + src.aimZ + off.z, 0, dSub - 1);
      }
      const std::int32_t tx = wrapCoord(tgt.finePosition.x + tgt.aimXY, wSub);
      const std::int32_t ty = wrapCoord(tgt.finePosition.y + tgt.aimXY, hSub);
      const std::int32_t tz = std::clamp<std::int32_t>(tgt.finePosition.z + tgt.aimZ, 0, dSub - 1);
      if (sx != tx || sy != ty || sz != tz) {
        std::int32_t x = sx, y = sy, z = sz, dist = 0, dummy = 0;
        auto ray = game::Pe32Ray3D::init(x, y, z, tx, ty, tz, dims.x, dims.y, 32, &dummy);
        const auto hb = game::Pe32CreatureHitbox::init(int(tgt.height), tgt.width == 2u);
        for (unsigned stepIdx = 0u; stepIdx < 4096u; ++stepIdx) {
          ray.step(x, y, z, dist);
          if (z < 0 || z >= dSub)
            break;
          x = wrapCoord(x, wSub);
          y = wrapCoord(y, hSub);
          const int odx = game::pe32TorusSignedDelta(x, tgt.finePosition.x, wSub);
          const int ody = game::pe32TorusSignedDelta(y, tgt.finePosition.y, hSub);
          const int odz = z - tgt.finePosition.z;
          if (hb.contains(odx, ody, odz)) {
            aim = {x >> 5, y >> 5, tgt.ai.position.z};
            break;
          }
          if (x == tx && y == ty && z == tz)
            break;
        }
      }
    }
  }
  const int manaCost = std::max(0, ex.damage);
  e.active = false;
  e.extended.reset();
  const bool casterValid =
      source < c.world.creatures.size() && living(c.world.creatures.at(source));
  if (!casterValid)
    return;
  const bool summoned =
      performSpecialSummon(c, profile, commands, source, spell, target, aim);
  if (summoned) {
    cs::updateNativeWorldPlannerSources(c);
  } else {
    // Exact Chaos.exe 0x00495aac..0x00495b58 (ET 64 cast-commit failure & refund gates):
    const std::uint32_t flag5c = (manaCost <= 0) ? 4u : 0u;
    const std::int32_t casterSpecies =
        static_cast<std::int32_t>(c.world.creatures.at(source).ai.type);
    const auto failOut = game::pe32EvaluateEffect64CastFailure(
        true, false, true, flag5c, casterSpecies, manaCost);
    if (failOut.manaRefundFp8 > 0u)
      refundSpecialSummonMana(c, source, failOut.manaRefundFp8);
  }
}

void resolveSuperFireballImpactCell(const cs::Continuation &c,
                                    const Profile &profile,
                                    cs::NativeExtendedEffect &ex) {
  // Exact Chaos.exe 0x0048b306 -> 0x0049f5c0 impact voxel: EffectType 2
  // (EXPLODINGMISSILE) steps along the 3D ray from caster muzzle to target
  // aim center and detonates at Effect+0x1f6/+0x1fa/+0x1fe (the last map
  // cell occupied by the missile before entering the target's 3D footprint).
  const auto dims = c.world.dimensions;
  const auto &tgt = c.world.creatures.at(ex.target);
  const std::int32_t wSub = dims.x * 32;
  const std::int32_t hSub = dims.y * 32;
  const std::int32_t dSub = dims.z * 16;
  auto wrapSub = [](std::int32_t v, std::int32_t span) -> std::int32_t {
    if (span <= 0)
      return v;
    std::int32_t rem = v % span;
    return rem < 0 ? rem + span : rem;
  };
  std::int32_t sx = ex.origin.x * 32 + 16;
  std::int32_t sy = ex.origin.y * 32 + 16;
  std::int32_t sz = ex.origin.z * 16 + 32;
  if (ex.source < c.world.creatures.size()) {
    const auto &src = c.world.creatures.at(ex.source);
    const unsigned dir = ex.source < c.actions.motion.size()
                             ? (c.actions.motion[ex.source].direction & 7u)
                             : 0u;
    const m::Cell off =
        src.ai.type < profile.native.types.size()
            ? profile.native.types[src.ai.type].muzzleOffsets.at(dir)
            : m::Cell{};
    sx = wrapSub(src.finePosition.x + src.aimXY + off.x, wSub);
    sy = wrapSub(src.finePosition.y + src.aimXY + off.y, hSub);
    sz = std::clamp<std::int32_t>(src.finePosition.z + src.aimZ + off.z, 0,
                                  std::max<std::int32_t>(0, dSub - 1));
  }
  const std::int32_t tx = wrapSub(tgt.finePosition.x + tgt.aimXY, wSub);
  const std::int32_t ty = wrapSub(tgt.finePosition.y + tgt.aimXY, hSub);
  const std::int32_t tz = std::clamp<std::int32_t>(
      tgt.finePosition.z + tgt.aimZ, 0, std::max<std::int32_t>(0, dSub - 1));
  const auto footprint =
      reconstruction::initializeCreatureFootprint(tgt.height, tgt.width == 2);
  const std::int32_t boundXY = std::min<std::int32_t>(64, int(tgt.width) * 32);
  const std::int32_t boundZ = int(tgt.height) * 16;
  bool foundImpact = false;
  if (wSub > 0 && hSub > 0 && dSub > 0 && (sx != tx || sy != ty || sz != tz)) {
    std::int32_t x = sx, y = sy, z = sz, dist = 0, dummy = 0;
    auto ray = game::Pe32Ray3D::init(x, y, z, tx, ty, tz, dims.x, dims.y, 32, &dummy);
    m::Cell curCell{x >> 5, y >> 5, z >> 4};
    m::Cell prevCell = curCell;
    for (unsigned stepIdx = 0; stepIdx < 4096u; ++stepIdx) {
      ray.step(x, y, z, dist);
      if (z < 0 || z >= dSub)
        break;
      x = wrapSub(x, wSub);
      y = wrapSub(y, hSub);
      const m::Cell nextCell{x >> 5, y >> 5, z >> 4};
      if (nextCell.x != curCell.x || nextCell.y != curCell.y ||
          nextCell.z != curCell.z) {
        prevCell = curCell;
        curCell = nextCell;
      }
      const std::int32_t fdx =
          game::pe32TorusSignedDelta(x, tgt.finePosition.x, wSub);
      const std::int32_t fdy =
          game::pe32TorusSignedDelta(y, tgt.finePosition.y, hSub);
      const std::int32_t fdz = z - tgt.finePosition.z;
      if (fdx >= 0 && fdx < boundXY && fdy >= 0 && fdy < boundXY &&
          fdz >= 0 && fdz < boundZ && footprint.occupied(fdx, fdy, fdz)) {
        ex.aim = prevCell;
        foundImpact = true;
        break;
      }
      if (x == tx && y == ty && z == tz)
        break;
    }
  }
  if (!foundImpact) {
    const int dx = game::pe32TorusSignedDelta(ex.origin.x, tgt.ai.position.x, dims.x);
    const int dy = game::pe32TorusSignedDelta(ex.origin.y, tgt.ai.position.y, dims.y);
    int cx = tgt.ai.position.x;
    int cy = tgt.ai.position.y;
    if (std::abs(dy) >= std::abs(dx) && dy != 0)
      cy += (dy > 0 ? int(tgt.width) : -1);
    else if (dx != 0)
      cx += (dx > 0 ? int(tgt.width) : -1);
    if (profile.navigationSeal.empty()) {
      cx = wrapCoord(cx, dims.x);
      cy = wrapCoord(cy, dims.y);
    } else {
      cx = std::clamp(cx, 0, std::max(0, dims.x - 1));
      cy = std::clamp(cy, 0, std::max(0, dims.y - 1));
    }
    const int cz = std::clamp(tgt.ai.position.z + int(tgt.height >> 1),
                              0, std::max(0, dims.z - 1));
    ex.aim = {cx, cy, cz};
  }
}

void activateTangleVineDelivery(cs::Continuation &c, const Profile &profile,
                                cs::NativeWizardState &s,
                                const Pe32SpellDescriptor &desc,
                                unsigned slotIdx, cs::NativeWizardEffect &e) {
  // Exact Chaos.exe 0x0048e49b (case 0x23) -> EffectType 0x38 (0x00492450):
  // Step 1 cell back toward caster if aimed at an occupied creature cell,
  // arm root pillar (wingDir = -1, chainRem = Data1 - 1, maxHeight = SpellStrength),
  // and execute the initial z+0 growth step on the landing tick.
  auto &ex = *e.extended;
  const auto dims = c.world.dimensions;
  if (ex.target < c.world.creatures.size() &&
      living(c.world.creatures.at(ex.target))) {
    const auto &tgt = c.world.creatures.at(ex.target);
    const int dx = game::pe32TorusSignedDelta(ex.origin.x, tgt.ai.position.x, dims.x);
    const int dy = game::pe32TorusSignedDelta(ex.origin.y, tgt.ai.position.y, dims.y);
    int cx = tgt.ai.position.x;
    int cy = tgt.ai.position.y;
    if (std::abs(dy) >= std::abs(dx) && dy != 0)
      cy += (dy > 0 ? 1 : -1);
    else if (dx != 0)
      cx += (dx > 0 ? 1 : -1);
    if (profile.navigationSeal.empty()) {
      cx = wrapCoord(cx, dims.x);
      cy = wrapCoord(cy, dims.y);
    } else {
      cx = std::clamp(cx, 0, std::max(0, dims.x - 1));
      cy = std::clamp(cy, 0, std::max(0, dims.y - 1));
    }
    ex.aim = {cx, cy, tgt.ai.position.z};
  }
  if (!activateExtendedSpellPayload(s, e)) {
    e.active = false;
    e.extended.reset();
    return;
  }
  auto &ex2 = *s.effects[slotIdx].extended;
  const int chainLen = spellData1(profile, 35u, desc.defaultData1 > 0 ? desc.defaultData1 : 5);
  ex2.hopsRemaining = unsigned(std::max(0, chainLen - 2));
  ex2.damage = 0; // Root pillar sentinel (decoded as wingDir = damage - 1 = -1)
  ex2.strength = std::max(1, ex2.strength > 0 ? ex2.strength : desc.defaultStrength);
  ex2.appliedCount = 0u;
  ex2.pulseInterval = 1u;
  ex2.pulseCounter = 0u;
  ex2.remainingTicks = 40u;
  stepTangleVinePillar(c, profile, s, slotIdx, true);
}

void activateFireTileBlastWaveDelivery(const cs::Continuation &c,
                                       const Profile &profile,
                                       const cs::NativeWizardState &s,
                                       cs::NativeWizardEffect &e) {
  // Exact Chaos.exe 0x0048dc0f..0x0048dc7f (SPELL_58 Fire THROWCAST arrival):
  // launches BlastWave(mode=1, power=(SPELL[58].Duration*5+15)*4, falloff=20, ignoreResistance=true)
  // from the impact cell (lifting onto z+1 if aimed into a full solid block class94==16).
  auto &ex = *e.extended;
  const auto dims = c.world.dimensions;
  if (!c.native.cells.empty() && ex.aim.x >= 0 && ex.aim.x < dims.x &&
      ex.aim.y >= 0 && ex.aim.y < dims.y && ex.aim.z >= 0 &&
      ex.aim.z + 1 < dims.z) {
    const std::size_t idx =
        (std::size_t(ex.aim.z) * std::size_t(dims.y) + std::size_t(ex.aim.y)) *
            std::size_t(dims.x) +
        std::size_t(ex.aim.x);
    if (idx < c.native.cells.size()) {
      const unsigned kind = c.native.cells[idx].kind;
      if (kind != 0u && kind < profile.native.terrain.size() &&
          profile.native.terrain[kind].classification_94 == 16) {
        ++ex.aim.z;
      }
    }
  }
  // Count free EffectManager slots before ET=6's slot (plus 3 slots when ET=6
  // spawned during the t=1..12 initial arena summon-effect window in Chaos.exe).
  unsigned freeSlotsBefore = 0u;
  if (!s.effects.empty() && &e >= s.effects.data() &&
      &e < s.effects.data() + s.effects.size()) {
    const std::size_t myIdx = static_cast<std::size_t>(&e - s.effects.data());
    for (std::size_t idx = 0u; idx < myIdx; ++idx) {
      if (!s.effects[idx].active)
        ++freeSlotsBefore;
    }
  }
  const unsigned castTick =
      c.native.tick > ex.pulseInterval ? (c.native.tick - ex.pulseInterval) : 0u;
  const unsigned delayedBlastSlots =
      std::max(freeSlotsBefore, castTick <= 12u ? 3u : 0u);
  e.placement = {};
  ex.kind = cs::NativeExtendedEffectKind::persistentZone;
  // Exact Chaos.exe 0x0048dc31..0x0048dc56: reads SPELL[58].Radius enum (0=SMALL, 1=MEDIUM, 2=LARGE;
  // NativeSpellMetadata stores tile radius 3/5/7), computing initialPower = (enum * 5 + 15) * 4 = 80
  // with falloffPerTile = 20 (0x14).
  const unsigned metaRad = spellMetaFor(s, 58u).radius;
  const int fireRadEnum = metaRad >= 3u ? int((metaRad - 3u) / 2u) : 0;
  ex.damage = (fireRadEnum * 5 + 15) * 4;
  ex.strength = 20;              // Exact 0x0048dc54 falloffPerTile = 0x14
  ex.radius = delayedBlastSlots; // Free EffectManager slots < ET=6 slot
  ex.hopsRemaining = 64u;        // Fire BlastWave cluster sentinel (<= 64 wire bound)
  ex.appliedCount = 0u;
  ex.pulseInterval = 1u;
  ex.pulseCounter = 0u;
  ex.remainingTicks = 600u;
  ex.resolved = false;
  ex.trailCells.clear();
}

void activateGooeyBlobDelivery(cs::Continuation &c, const Profile &profile,
                               m::OwnedCreatureCommands &commands,
                               cs::NativeExtendedEffect &ex) {
  const auto dims = c.world.dimensions;
  expandGooeyBlob2x2Footprint(c, profile, ex);
  // Exact Chaos.exe 0x004955f2 (InitEffect 0x19 GOOEY_BLOBSTART):
  // immediately mark map-cell hazard bit 0x20 on the blob cell(s) so nearby
  // creatures' localHazard (0x005198b0) sees the blob during warmup.
  if (!c.native.cells.empty() && dims.x > 0 && dims.y > 0 && dims.z > 0) {
    cs::NativeCreatureGeometry geom(c, profile.native);
    for (const auto &tc : ex.trailCells) {
      if (tc.x >= 0 && tc.x < dims.x && tc.y >= 0 && tc.y < dims.y &&
          tc.z >= 0 && tc.z < dims.z) {
        const std::size_t idx =
            (std::size_t(tc.z) * std::size_t(dims.y) + std::size_t(tc.y)) *
                std::size_t(dims.x) +
            std::size_t(tc.x);
        if (idx < c.native.cells.size() &&
            (c.native.cells[idx].flags & 0x20u) == 0u) {
          c.native.cells[idx].flags |= 0x20u;
          ++c.native.cellEpoch;
          geom.syncEditedCell(idx);
        }
      }
    }
  }
  // Chaos.exe 0x0048d9a7 / 0x004954f2 -> 0x0050cf30: THROWCAST impact enters
  // entangled behavior 6 (including wizards) without locking block723 yet so
  // GOOEY_BLOBSTART warmup runs before GOOEY_BLOBNORM entangles.
  for (auto &a : c.world.creatures) {
    if (!living(a) || isAllied(c, int(ex.owner), a.ai.owner) ||
        isTargetMagicImmune(c, a.ai.slot, &profile))
      continue;
    if (a.ai.position.x == ex.aim.x && a.ai.position.y == ex.aim.y &&
        std::abs(a.ai.position.z - ex.aim.z) <= 1) {
      (void)enterEntangledBehavior6(c, profile, commands, a);
    }
  }
}

} // namespace

void tickCastDeliveryEffect(cs::Continuation &c, const Profile &profile,
                            m::OwnedCreatureCommands &commands,
                            const cs::NativeConsequences &fx,
                            cs::NativeWizardState &s,
                            const Pe32SpellDescriptor &desc, unsigned slotIdx,
                            cs::NativeWizardEffect &e) {
  auto &ex = *e.extended;
  const unsigned spell = e.spell;
  const auto dims = c.world.dimensions;
  const int spanFx = std::max(1, dims.x * 32);
  const int spanFy = std::max(1, dims.y * 32);
  const int maxFz = std::max(0, dims.z * 16 - 1);
  bool liveBallisticArrived = false;
  if ((spell == 50u || spell == 58u || spell == 65u) &&
      s.economy.originalRules && e.placement.active &&
      e.placement.parameters[7] == 1u && dims.x > 0 && dims.y > 0 && dims.z > 0 &&
      !c.native.cells.empty()) {
    // Exact Chaos.exe 0x004970e0 case 6 -> 0x00489080 -> 0x004883f0(1):
    // Live per-tick ballistic orb step for ET 6 spells (Lure 50, Fire 58, Pestilence 65).
    auto bitsToFloat = [](std::uint32_t u) -> float {
      float v = 0.0f;
      std::memcpy(&v, &u, sizeof(v));
      return v;
    };
    const game::Pe32IntVec3 bOrigin{
        static_cast<std::int32_t>(e.placement.parameters[0]),
        static_cast<std::int32_t>(e.placement.parameters[1]),
        static_cast<std::int32_t>(e.placement.parameters[2])};
    const float vx = bitsToFloat(e.placement.parameters[3]);
    const float vy = bitsToFloat(e.placement.parameters[4]);
    const float vz = bitsToFloat(e.placement.parameters[5]);
    std::int32_t accDist = static_cast<std::int32_t>(e.placement.parameters[6]);
    std::int32_t x = static_cast<std::int32_t>(e.placement.units[0]);
    std::int32_t y = static_cast<std::int32_t>(e.placement.units[1]);
    std::int32_t z = static_cast<std::int32_t>(e.placement.units[2]);

    const std::int32_t frame = static_cast<std::int32_t>(++ex.pulseCounter);
    const auto arc = game::pe32EvalBallisticArcStep(bOrigin, vx, vy, vz, frame, dims.z);
    if (arc.outOfZBounds || frame > 80) {
      // Exact 0x004970e0 case 6 return 2: Z out-of-bounds destroys ET 6 without refund.
      e.active = false;
      e.extended.reset();
      return;
    }

    const std::int32_t nx = wrapCoord(arc.nextSubPos.x, spanFx);
    const std::int32_t ny = wrapCoord(arc.nextSubPos.y, spanFy);
    const std::int32_t nz = arc.nextSubPos.z;
    const auto &sp = s.spells.at(spell);
    const std::int32_t spellSubRange =
        static_cast<std::int32_t>(sp.range > 0 ? sp.range : 12) * 32;
    const std::size_t terrainCount = profile.native.terrain.size();
    std::int32_t dummy = 0;
    auto ray = game::Pe32Ray3D::init(x, y, z, nx, ny, nz, dims.x, dims.y, 32, &dummy);

    bool hitTerrain = false;
    unsigned hitCreatureSlot = UINT32_MAX;
    m::Cell curCell{x >> 5, y >> 5, z >> 4};
    // Exact Chaos.exe 0x004886bf..0x004886e9: Effect+0x202/+0x206/+0x20a (prevCell)
    // persists across ticks via ex.trailCells so crossing into a cell on tick N and
    // hitting ground inside that cell on tick N+1 preserves the prior cell.
    m::Cell prevCell = curCell;
    for (auto it = ex.trailCells.rbegin(); it != ex.trailCells.rend(); ++it) {
      if (!(*it == curCell)) {
        prevCell = *it;
        break;
      }
    }
    m::Cell hitCell = curCell;
    for (unsigned st = 0u; st < 1000u; ++st) {
      if (x == nx && y == ny && z == nz)
        break;
      ray.step(x, y, z, accDist);
      if (z < 0 || z >= dims.z * 16) {
        // Exact 0x004883f0 return 2: Z out-of-bounds -> destroy without refund.
        e.active = false;
        e.extended.reset();
        return;
      }
      x = wrapCoord(x, spanFx);
      y = wrapCoord(y, spanFy);
      const int cx = x >> 5;
      const int cy = y >> 5;
      const int cz = z >> 4;
      if (cx != curCell.x || cy != curCell.y || cz != curCell.z) {
        prevCell = curCell;
        curCell = {cx, cy, cz};
        if (ex.trailCells.empty() || !(ex.trailCells.back() == prevCell)) {
          if (ex.trailCells.size() >= 64u)
            ex.trailCells.erase(ex.trailCells.begin());
          ex.trailCells.push_back(prevCell);
        }
      }
      const std::size_t cIdx =
          (std::size_t(cz) * std::size_t(dims.y) + std::size_t(cy)) *
              std::size_t(dims.x) +
          std::size_t(cx);
      if (cIdx < c.native.cells.size()) {
        const auto &cell = c.native.cells[cIdx];
        if ((cell.flags & 0x4000u) != 0u) {
          hitTerrain = true;
          hitCell = {cx, cy, cz};
          break;
        }
        if (cell.kind != 0u && cell.kind < terrainCount) {
          game::Pe32VoxelMask32 mask{};
          for (std::size_t i = 0u; i < 32u; ++i)
            mask[i] = std::to_integer<std::uint8_t>(
                profile.native.terrain[cell.kind].unknown_00[i]);
          if (game::pe32IsTerrainVoxelSolid(mask, (x >> 2) & 7, (y >> 2) & 7,
                                            (z >> 2) & 3)) {
            hitTerrain = true;
            hitCell = {cx, cy, cz};
            break;
          }
        }
        // Exact Chaos.exe 0x00488a02..0x00488a4c: check all 27 neighbor cells
        // (kPe32NeighborOffsets27[0..26]) so moving creatures straddling cells are hit.
        for (std::size_t n = 0u; n < 27u && hitCreatureSlot == UINT32_MAX; ++n) {
          const game::Pe32IntVec3 off =
              (n == 0u) ? game::Pe32IntVec3{0, 0, 0} : game::kPe32NeighborOffsets27[n];
          const int nzCell = cz + off.z;
          if (nzCell < 0 || nzCell >= dims.z)
            continue;
          const int nxCell = wrapCoord(cx + off.x, dims.x);
          const int nyCell = wrapCoord(cy + off.y, dims.y);
          const std::size_t nIdx =
              (std::size_t(nzCell) * std::size_t(dims.y) + std::size_t(nyCell)) *
                  std::size_t(dims.x) +
              std::size_t(nxCell);
          if (nIdx >= c.native.cells.size())
            continue;
          const std::uint16_t occVal = c.native.cells[nIdx].occupant;
          if (occVal == 0xffffu)
            continue;
          const unsigned occSlot = unsigned(occVal - 1u);
          if (occSlot >= c.world.creatures.size() || occSlot == ex.source)
            continue;
          const auto &occ = c.world.creatures[occSlot];
          if (!living(occ) || occ.ai.type == 27u)
            continue;
          const int odx =
              game::pe32TorusSignedDelta(x, occ.finePosition.x, spanFx);
          const int ody =
              game::pe32TorusSignedDelta(y, occ.finePosition.y, spanFy);
          const int odz = z - occ.finePosition.z;
          const auto hb = game::Pe32CreatureHitbox::init(
              int(occ.height), occ.width == 2u);
          if (hb.contains(odx, ody, odz)) {
            hitCreatureSlot = occSlot;
            hitCell = occ.ai.position;
            break;
          }
        }
        if (hitCreatureSlot != UINT32_MAX)
          break;
      }
      if ((accDist / 2) > (spellSubRange + 32)) {
        // Exact 0x00488b32 -> return 4: max range exceeded -> destroy without refund.
        e.active = false;
        e.extended.reset();
        return;
      }
    }

    if (hitTerrain || hitCreatureSlot < c.world.creatures.size()) {
      ex.pulseInterval = unsigned(frame);
      if (spell == 50u) {
        ex.target = hitCreatureSlot;
        ex.aim = hitCell;
        if (!activateExtendedSpellPayload(s, e)) {
          e.active = false;
          e.extended.reset();
          return;
        }
        if (desc.warmupTicks == 0u)
          applyTargetedStatus(c, profile, commands, fx, s, spell, ex);
        return;
      }
      if (spell == 58u) {
        ex.aim = prevCell;
      } else if (spell == 33u) {
        ex.aim = curCell;
      } else {
        ex.aim = hitTerrain ? curCell : hitCell;
      }
      liveBallisticArrived = true;
    } else {
      const unsigned uFx = unsigned(wrapCoord(x, spanFx));
      const unsigned uFy = unsigned(wrapCoord(y, spanFy));
      const unsigned uFz = unsigned(std::clamp(z, 0, maxFz));
      const unsigned cx = uFx >> 5;
      const unsigned cy = uFy >> 5;
      const unsigned cz = uFz >> 4;
      e.placement.units = {uFx, uFy, uFz};
      e.placement.position = {cx, cy, cz};
      e.placement.cell = (cz * unsigned(dims.y) + cy) * unsigned(dims.x) + cx;
      e.placement.parameters[6] = static_cast<std::uint32_t>(accDist);
      const m::Cell trailCell{int(cx), int(cy), int(cz)};
      if (ex.trailCells.empty() || !(ex.trailCells.back() == trailCell)) {
        if (ex.trailCells.size() >= 64u)
          ex.trailCells.erase(ex.trailCells.begin());
        ex.trailCells.push_back(trailCell);
      }
      ex.remainingTicks = std::max(ex.remainingTicks, 2u);
      return;
    }
  }
  if (!liveBallisticArrived && !advanceCastDeliveryFlight(c, s, desc, e))
    return;
  // Cast orb / totem bolt arrived at target/destination: activate payload!
  if (e.placement.active &&
      (e.placement.type == 0x2au || e.placement.type == 0x2eu)) {
    const unsigned boltType = e.placement.type;
    const unsigned owner = ex.owner;
    const unsigned source = ex.source;
    const unsigned target = ex.target;
    const int amount = ex.damage;
    e.active = false;
    e.extended.reset();
    if (boltType == 0x2au) {
      applyTotemOfLifeBoltImpact(c, profile, fx, s, owner, amount, target);
    } else if (boltType == 0x2eu) {
      applyGuardianTotemBoltImpact(c, profile, fx, s, owner, source, amount, target);
    }
    return;
  }
  if (desc.category == cs::NativeSpellCategory::specialSummon) {
    activateSpecialSummonDelivery(c, profile, commands, s, spell, e);
    return;
  }
  if (desc.kind == Pe32SpellHandlerKind::superFireball &&
      ex.target < c.world.creatures.size() &&
      living(c.world.creatures.at(ex.target))) {
    resolveSuperFireballImpactCell(c, profile, ex);
  }
  if (desc.kind == Pe32SpellHandlerKind::tangleVine && s.economy.originalRules) {
    activateTangleVineDelivery(c, profile, s, desc, slotIdx, e);
    return;
  }
  if (desc.kind == Pe32SpellHandlerKind::fireTile && s.economy.originalRules) {
    activateFireTileBlastWaveDelivery(c, profile, s, e);
    return;
  }
  if (!activateExtendedSpellPayload(s, e) ||
      !validateAndDropFireAnchor(c, profile, e) ||
      !validateTotemPlacementAndClearHazards(c, profile, s, e) ||
      !snapGroundSpellAnchor25(c, profile, e)) {
    e.active = false;
    e.extended.reset();
    return;
  }
  if (ex.kind == cs::NativeExtendedEffectKind::targetedBuff ||
      ex.kind == cs::NativeExtendedEffectKind::targetedDebuff) {
    if (desc.warmupTicks == 0u)
      applyTargetedStatus(c, profile, commands, fx, s, spell, ex);
  } else if (desc.kind == Pe32SpellHandlerKind::tornado && s.economy.originalRules) {
    // Exact Chaos.exe 0x0048e945..0x0048e955: Tornado impact draws 1 SIM PRNG
    // (0x0048eb40(2, 0) on 0x006e1ac8) for spin direction, spawns EffectType 9 in a
    // new EffectManager slot, and frees the ET 6 cast-delivery slot.
    (void)game::pe32RollTornadoDirection(m::nextRandom(c.native.random));
    unsigned newSlot = UINT32_MAX;
    for (unsigned j = 0u; j < s.effects.size(); ++j) {
      if (j != slotIdx && !s.effects[j].active) {
        newSlot = j;
        break;
      }
    }
    const std::size_t cap = std::max<std::size_t>(s.effectCapacity, s.effects.size());
    if (newSlot == UINT32_MAX && s.effects.size() < cap) {
      newSlot = unsigned(s.effects.size());
      s.effects.emplace_back();
    }
    if (newSlot != UINT32_MAX && newSlot != slotIdx) {
      auto movedEx = std::move(s.effects[slotIdx].extended);
      const unsigned movedSpell = s.effects[slotIdx].spell;
      const auto movedPlacement = s.effects[slotIdx].placement;
      s.effects[slotIdx].active = false;
      s.effects[slotIdx].extended.reset();
      auto &ne = s.effects[newSlot];
      const unsigned ngen = ne.generation;
      ne = {};
      ne.generation = ngen;
      increment(ne.generation);
      ne.active = true;
      ne.spell = movedSpell;
      ne.placement = movedPlacement;
      ne.extended = std::move(movedEx);
      if (newSlot > slotIdx && ne.extended)
        ne.extended->pulseCounter = 1u;
    }
  } else if (ex.kind == cs::NativeExtendedEffectKind::terrainEdit) {
    if (desc.warmupTicks == 0u) {
      if (const auto editFn = terrainEditTable()[kindIdx(desc.kind)])
        editFn(c, profile, fx, slotIdx);
    }
  } else if (desc.kind == Pe32SpellHandlerKind::gooeyBlob) {
    activateGooeyBlobDelivery(c, profile, commands, ex);
  }
}

} // namespace mnm::encounter::spell_detail
