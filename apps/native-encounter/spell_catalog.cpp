#include "spell_catalog_internal.hpp"
#include "wizards_projectiles_internal.hpp"
#include "../../game/simulation/pe32_ballistic_solver.hpp"
#include "../../game/simulation/pe32_spell_effects.hpp"
#include "../../game/simulation/pe32_spell_hazards.hpp"
#include "../command-session/native_owner_sources.hpp"
#include <algorithm>
#include <cmath>

namespace mnm::encounter {
using namespace spell_detail;
namespace {

std::array<Pe32SpellDescriptor, 104> buildPe32SpellTable() {
  std::array<Pe32SpellDescriptor, 104> tbl{};
  for (unsigned i = 0; i < 104u; ++i) {
    auto &d = tbl[i];
    d.spellId = i;
    d.pe32EffectHandlerVa = (i < 103u) ? 0x0048ea10u : 0x00000000u;
    d.kind = Pe32SpellHandlerKind::unusedNoop;
    d.category = cs::classifyWizardSpell(i);
  }

  auto reg = [&](unsigned id, std::uint32_t va, Pe32SpellHandlerKind kind) -> Pe32SpellDescriptor & {
    auto &d = tbl[id];
    d.pe32EffectHandlerVa = va;
    d.kind = kind;
    return d;
  };

  // Creature summons (0..26 share 0x0048b4ee; 1..23 are playable summons, 0/24..26 unused).
  for (unsigned i = 0; i <= 26u; ++i) {
    reg(i, 0x0048b4eeu, Pe32SpellHandlerKind::summon);
  }

  // Direct fire / projectile / splash spells
  {
    auto &d = reg(71u, 0x0048b191u, Pe32SpellHandlerKind::fireball);
    d.isFireDamage = true;
    d.defaultDamage = 20;
    d.defaultDuration = 60u;
  }
  {
    auto &d = reg(99u, 0x0048b1f0u, Pe32SpellHandlerKind::fireAttack);
    d.isFireDamage = true;
    d.ignitesTarget = true;
    d.defaultDamage = 20;
    d.defaultDuration = 60u;
  }
  for (unsigned id : {62u, 89u}) {
    auto &d = reg(id, 0x0048b306u, Pe32SpellHandlerKind::superFireball);
    d.isFireDamage = true;
    d.ignitesTarget = true;
    d.isSplashProjectile = true;
    d.defaultDamage = (id == 62u) ? 100 : 75;
    d.defaultDuration = (id == 62u) ? 10u : 25u;
  }
  for (unsigned id : {93u, 94u, 95u, 96u}) {
    auto &d = reg(id, 0x0048b38du, Pe32SpellHandlerKind::creatureMissile);
    d.defaultDuration = 60u;
  }
  {
    auto &d = reg(98u, 0x0048b449u, Pe32SpellHandlerKind::magicArrow);
    d.defaultDamage = 10;
    d.defaultDuration = 60u;
  }
  {
    auto &d = reg(73u, 0x0048ea10u, Pe32SpellHandlerKind::magicSphere);
    d.defaultDamage = 20;
    d.defaultDuration = 100u;
  }
  {
    auto &d = reg(102u, 0x0048b3eeu, Pe32SpellHandlerKind::unusedSpell102);
    d.defaultDamage = 20;
  }

  // Healing, cleansing, necromancy, illusion, relocation, sacrifice
  {
    auto &d = reg(41u, 0x0048b532u, Pe32SpellHandlerKind::cure);
    d.defaultStrength = 100;
  }
  {
    auto &d = reg(42u, 0x0048c3f3u, Pe32SpellHandlerKind::bloodLust);
    d.defaultDuration = 600u;
    d.defaultStrength = 10;
  }
  {
    auto &d = reg(43u, 0x0048b8c6u, Pe32SpellHandlerKind::disenchant);
    d.defaultDamage = 250;
    d.defaultStrength = int(game::kPe32DefaultDisenchantStrength);
    d.defaultDuration = 25u;
    d.minDuration = 2u;
    d.maxDuration = 60u;
    d.pulseInterval = 1u;
    d.warmupTicks = 14u; // Exact Chaos.exe ET 44 delay=(d3>>1)+1 + ET 45 13 ticks before 0x0048ba74
  }
  {
    auto &d = reg(38u, 0x0048d198u, Pe32SpellHandlerKind::bury);
    d.defaultDamage = 35;
    d.defaultDuration = 3u;
    d.minDuration = 2u;
    d.maxDuration = 60u;
    d.pulseInterval = 1u;
  }
  {
    auto &d = reg(52u, 0x0048c67fu, Pe32SpellHandlerKind::raiseDead);
    d.defaultStrength = 15;
    d.defaultData1 = 75;
  }
  {
    auto &d = reg(86u, 0x0048cba9u, Pe32SpellHandlerKind::illusion);
    d.tracksTargetActor = true;
    d.defaultStrength = 70;
    d.defaultDuration = 300u;
  }
  {
    auto &d = reg(55u, 0x0048ea10u, Pe32SpellHandlerKind::teleport);
    d.warmupTicks = 9u; // Exact Chaos.exe 9-tick Teleport vanish/materialize animation (t+9)
  }
  {
    auto &d = reg(60u, 0x0048c4b1u, Pe32SpellHandlerKind::unsummon);
    d.tracksTargetActor = true;
    d.warmupTicks = 23u; // LOF_PARTICLE travel/effect animation before 0x0051e820
  }
  {
    auto &d = reg(79u, 0x0048e2f3u, Pe32SpellHandlerKind::lucifersFarewell);
    d.defaultDamage = 50;
    d.defaultDuration = 1u;
    d.defaultStrength = 8;
    d.defaultData1 = 2;
    d.warmupTicks = 19u; // Exact Chaos.exe EffectType 0x49 animation before 0x00520690 (t+18)
  }
  {
    auto &d = reg(90u, 0x0048ea10u, Pe32SpellHandlerKind::creatureExplode);
    d.defaultDamage = 60;
    d.defaultRadius = 3u;
  }

  // Targeted ally buffs & wizard equipment
  {
    auto &d = reg(74u, 0x0048d767u, Pe32SpellHandlerKind::ironSkin);
    d.defaultDuration = game::kPe32DefaultIronSkinDuration;
    d.defaultStrength = 66;
    d.warmupTicks = 18u; // Exact Chaos.exe Iron Skin animation before 0x005180c0 (t+17 -> tick 23)
  }
  {
    auto &d = reg(82u, 0x0048c5eau, Pe32SpellHandlerKind::haste);
    d.defaultDuration = game::kPe32DefaultHasteDuration;
    d.warmupTicks = 35u; // Exact Chaos.exe EffectType 0x48 animation before 0x0051fb10 (t+34)
  }
  {
    auto &d = reg(83u, 0x0048e25fu, Pe32SpellHandlerKind::excalibur);
    d.tracksTargetActor = true;
    d.defaultDamage = 15;
    d.defaultDuration = 200u;
    d.warmupTicks = 28u; // Exact Chaos.exe EffectType 0x1e -> 0x0048e2e7 equip warmup
  }
  {
    auto &d = reg(78u, 0x0048e3e9u, Pe32SpellHandlerKind::scythianBow);
    d.tracksTargetActor = true;
    d.defaultDamage = 9;
    d.defaultDuration = 200u;
    d.warmupTicks = 28u; // Exact Chaos.exe EffectType 0x1e -> 0x34 equip warmup (+1t when cast <= t=12)
  }
  {
    auto &d = reg(84u, 0x0048e37du, Pe32SpellHandlerKind::ornithopter);
    d.tracksTargetActor = true;
    d.defaultDuration = 900u;
    d.defaultData1 = 400;
  }
  {
    auto &d = reg(85u, 0x0048b697u, Pe32SpellHandlerKind::invisibility);
    d.tracksTargetActor = true;
    d.defaultDuration = game::kPe32DefaultInvisibilityDuration;
    d.warmupTicks = 23u; // Exact Chaos.exe LOF_PARTICLE Invisibility animation before 0x00518080 (t+23)
  }

  // Targeted enemy debuffs & control
  {
    auto &d = reg(44u, 0x0048b722u, Pe32SpellHandlerKind::earthbind);
    d.tracksTargetActor = true;
    d.immuneBlockedDebuff = true;
    d.defaultDamage = 50;
    d.defaultDuration = 12000u;
    d.defaultStrength = 60;
    d.warmupTicks = 6u; // Exact Chaos.exe EffectType 0x4a morph animation before 0x00520fe0 (6 ticks)
  }
  {
    auto &d = reg(46u, 0x0048c49au, Pe32SpellHandlerKind::gorgonStare);
    d.tracksTargetActor = true;
    d.immuneBlockedDebuff = true;
    d.defaultDamage = 80;
    d.defaultDuration = 5000u;
    d.defaultStrength = 50;
    d.defaultData1 = 30;
    d.warmupTicks = 18u; // Exact Chaos.exe ET 67 (8t) + ET 68 (10t; +1t when ET 68 recycles lower slot) before 0x0050d060
  }
  {
    auto &d = reg(80u, 0x0048bcd6u, Pe32SpellHandlerKind::levitate);
    d.immuneBlockedDebuff = true;
    d.defaultDuration = 700u;
    d.defaultStrength = 60;
    d.defaultData1 = 3;
    d.warmupTicks = 14u; // Exact Chaos.exe 0x00522880 -> 0x0050a3af (+0x7cc) 13-tick platform anim before 0x00520c70 at t=19
  }
  {
    auto &d = reg(50u, 0x0048d033u, Pe32SpellHandlerKind::lure);
    d.tracksTargetActor = true;
    d.immuneBlockedDebuff = true;
    d.defaultDuration = 200u;
    d.defaultStrength = 8;
  }
  {
    auto &d = reg(54u, 0x0048be83u, Pe32SpellHandlerKind::subversion);
    d.tracksTargetActor = true;
    d.immuneBlockedDebuff = true;
    d.defaultStrength = 8;
    d.defaultData1 = 10;
    d.warmupTicks = 16u; // Exact Chaos.exe EffectType 0x50 animation before 0x0048bfa1 resist roll (16 ticks)
  }
  {
    auto &d = reg(97u, 0x0048e5cau, Pe32SpellHandlerKind::hypnoticGaze);
    d.immuneBlockedDebuff = true;
    d.defaultDuration = 30u;
    d.defaultStrength = 20;
  }
  {
    auto &d = reg(101u, 0x0048e5cau, Pe32SpellHandlerKind::hypnoticGaze);
    d.immuneBlockedDebuff = true;
    d.defaultDamage = 20;
    d.defaultDuration = 2400u;
    d.defaultData1 = 60;
  }

  // Lightning & bombardment spells
  {
    auto &d = reg(72u, 0x0048dc89u, Pe32SpellHandlerKind::lightning);
    d.defaultDamage = 90;
    d.defaultDuration = 1u;
    d.defaultStrength = 3;
    d.pulseInterval = 6u;
  }
  {
    auto &d = reg(87u, 0x0048dd6fu, Pe32SpellHandlerKind::chainLightning);
    d.defaultDamage = 70;
    d.defaultDuration = 4u;
    d.defaultStrength = 10;
    d.pulseInterval = 1u;
  }
  {
    auto &d = reg(100u, 0x0048ea10u, Pe32SpellHandlerKind::boltLightning);
    d.defaultDamage = 20;
    d.defaultDuration = 4u;
    d.pulseInterval = 1u;
  }
  {
    auto &d = reg(34u, 0x0048e014u, Pe32SpellHandlerKind::meteorShower);
    d.isFireDamage = true;
    d.defaultDamage = 80;
    d.defaultDuration = 250u;
    d.minDuration = 10u;
    d.maxDuration = 600u;
    d.pulseInterval = 12u;
    d.defaultStrength = 15;
  }
  {
    auto &d = reg(88u, 0x0048dde1u, Pe32SpellHandlerKind::stormLightning);
    d.defaultDamage = 90;
    d.defaultDuration = game::kPe32DefaultStormLightningDuration;
    d.minDuration = 10u;
    d.maxDuration = 600u;
    d.pulseInterval = 1u;
    d.defaultStrength = int(game::kPe32DefaultStormLightningStrength);
  }

  // Area hazards (persistentZone)
  {
    auto &d = reg(33u, 0x0048d92fu, Pe32SpellHandlerKind::gooeyBlob);
    d.isStickyHazard = true;
    d.spreadsTrail = true;
    d.damagesOnFirstPulse = false;
    d.defaultDamage = 4;
    d.defaultDuration = 440u;
    d.minDuration = 20u;
    d.maxDuration = 600u;
    d.pulseInterval = 18u; // Exact Chaos.exe 0x0048d941 SPELL[33].Data1 = 18 ticks
    d.warmupTicks = 14u;   // Exact 14-tick GOOEY_BLOBSTART warmup -> GOOEY_BLOBNORM at t+14
    d.defaultStrength = 60;
    d.defaultData1 = 18;
  }
  {
    auto &d = reg(35u, 0x0048e49bu, Pe32SpellHandlerKind::tangleVine);
    d.isStickyHazard = true;
    d.spreadsTrail = true; // Exact 0x00492360 / 0x00492890 perpendicular wall spread
    d.damagesOnFirstPulse = false;
    d.defaultDamage = 5;
    d.defaultDuration = 1200u;
    d.minDuration = 20u;
    d.maxDuration = 600u;
    d.pulseInterval = 12u;
    d.defaultStrength = 5;
    d.defaultData1 = 5;
  }
  {
    auto &d = reg(58u, 0x0048db4cu, Pe32SpellHandlerKind::fireTile);
    d.isFireDamage = true;
    d.ignitesTarget = true;
    d.defaultDamage = 10;
    d.defaultDuration = 120u;
    d.minDuration = 20u;
    d.maxDuration = 600u;
    d.pulseInterval = 12u;
    d.defaultStrength = 25;
    d.defaultData1 = 10;
  }
  {
    auto &d = reg(65u, 0x0048d85bu, Pe32SpellHandlerKind::pestilence);
    d.defaultDamage = 10;
    d.defaultDuration = 6u;
    d.durationScale = 25u;
    d.minDuration = 40u;
    d.maxDuration = 600u;
    d.pulseInterval = 12u; // Exact 13-tick cadence (t=19, 32, 45) via 0x004908a0
    d.warmupTicks = 8u;    // Exact 7-tick ET 0x20 totem rise + 1st ET 0x21 tick (8 ticks after ET 6 impact)
    d.defaultStrength = 15;
    d.defaultData1 = 10;
  }
  {
    auto &d = reg(68u, 0x0048e986u, Pe32SpellHandlerKind::sloth);
    d.tracksTargetActor = true;
    d.immuneBlockedDebuff = true;
    d.defaultDuration = 500u;
    d.minDuration = 20u;
    d.maxDuration = 600u;
    d.pulseInterval = 12u;
    d.warmupTicks = 22u; // Exact Chaos.exe EffectType 0x54/0x4b -> 0x51 -> 0x4f (t+22)
    d.defaultStrength = 300;
  }
  {
    auto &d = reg(75u, 0x0048e8f3u, Pe32SpellHandlerKind::tornado);
    d.defaultDuration = 200u;
    d.minDuration = 20u;
    d.maxDuration = 600u;
    d.pulseInterval = 1u;
    d.defaultStrength = 5;
    d.defaultData1 = 10;
  }
  {
    auto &d = reg(76u, 0x0048e5ffu, Pe32SpellHandlerKind::terror);
    d.defaultDuration = 12u;
    d.minDuration = 2u;
    d.maxDuration = 40u;
    d.pulseInterval = 1u;
    d.warmupTicks = 14u; // Exact Chaos.exe EffectType 0x12 Terror animation before 0x0049961f (t+14)
    d.defaultStrength = 25;
    d.defaultData1 = 10;
  }
  {
    auto &d = reg(77u, 0x0048d679u, Pe32SpellHandlerKind::magicMist);
    d.defaultDamage = 40;
    d.defaultDuration = 600u;
    d.minDuration = 20u;
    d.maxDuration = 600u;
    d.pulseInterval = 12u;
    d.warmupTicks = 18u; // Exact Chaos.exe 0x0048d679 -> ET 44 + 17-tick ET 45 anim before 0x005340b0
    d.defaultStrength = 3;
    d.defaultData1 = 100;
  }
  {
    auto &d = reg(81u, 0x0048d49eu, Pe32SpellHandlerKind::judgement);
    d.defaultDamage = 75;
    d.defaultDuration = 10u;
    d.minDuration = 6u;
    d.maxDuration = 40u;
    d.pulseInterval = game::kPe32JudgementZapCooldownTicks; // Exact 0x00493b6b (3 ticks)
    d.warmupTicks = 20u; // Exact Chaos.exe EffectType 0x45 (ET 69) 20-tick rise before ET 34 (0x0048d52e)
  }

  // Totems (shared PE32 handler 0x0048d85b)
  {
    auto &d = reg(69u, 0x0048d85bu, Pe32SpellHandlerKind::totemOfLife);
    d.defaultDamage = 12;
    d.defaultDuration = 7u;
    d.durationScale = 30u;
    d.minDuration = 60u;
    d.maxDuration = 600u;
    d.pulseInterval = 50u; // Exact SPELL[69].SpellStrength cooldown between heals (0x004912d0)
    d.warmupTicks = 7u;    // Exact 6-tick EffectType 0x20 rise + 1st ET 0x21 scan on t+7 (0x2a heal beam t=18 -> hp t=19)
    d.defaultStrength = 50;
    d.defaultData1 = 10;
  }
  {
    auto &d = reg(70u, 0x0048d85bu, Pe32SpellHandlerKind::guardian);
    d.defaultDamage = 24;
    d.defaultDuration = 7u;
    d.durationScale = 30u;
    d.minDuration = 60u;
    d.maxDuration = 600u;
    d.pulseInterval = 100u; // Exact SPELL[70].SpellStrength cooldown between bolts (0x00490ed0)
    d.warmupTicks = 8u;     // Exact 7-tick EffectType 0x20 rise + 1st ET 0x21 scan on t+8 after ballistic throw
    d.defaultStrength = 100;
    d.defaultData1 = 10;
  }
  {
    auto &d = reg(91u, 0x0048d85bu, Pe32SpellHandlerKind::totemOfFear);
    d.defaultDuration = 6u;
    d.durationScale = 30u;
    d.minDuration = 60u;
    d.maxDuration = 600u;
    d.pulseInterval = 25u;
    d.warmupTicks = 6u; // Exact 6-tick EffectType 0x20 rise -> 1st ET 0x21 scan on t+6 after ballistic throw
    d.defaultStrength = 11;
    d.defaultData1 = 5;
  }
  {
    auto &d = reg(92u, 0x0048d85bu, Pe32SpellHandlerKind::lorelei);
    d.defaultDuration = 6u;
    d.durationScale = 30u;
    d.minDuration = 60u;
    d.maxDuration = 600u;
    d.pulseInterval = 24u; // Exact 25-tick cadence (t=19, t=44; 24 decrements + 1 pulse) via 0x00490a2c
    d.warmupTicks = 8u;    // Exact 7-tick EffectType 0x20 rise + 1st ET 0x21 tick after ballistic throw
    d.defaultStrength = 11;
    d.defaultData1 = 5;
  }

  return tbl;
}

} // namespace

const std::array<Pe32SpellDescriptor, 104> &pe32SpellDescriptorTable() {
  static const auto kTable = buildPe32SpellTable();
  return kTable;
}

const Pe32SpellDescriptor &pe32SpellDescriptor(unsigned spellId) {
  static const Pe32SpellDescriptor kInvalid{};
  const auto &tbl = pe32SpellDescriptorTable();
  return spellId < tbl.size() ? tbl[spellId] : kInvalid;
}

unsigned pe32DecodeAllowedTargetsMask(int rawAllowedTargets) noexcept {
  // Exact Chaos.exe 0x0057a9f3..0x0057aac7 (jump table 0x0057b608):
  // clamp raw to [1, 44] (0x2c), then map 1..14 -> SpellDef+0x154 bitmask.
  const int clamped = std::clamp(rawAllowedTargets, 1, 44);
  static constexpr std::array<unsigned, 14> kTable{{
      0x01u, // 1
      0x02u, // 2
      0x04u, // 3
      0x08u, // 4
      0x0cu, // 5
      0x0eu, // 6
      0x0du, // 7
      0x0au, // 8
      0x05u, // 9
      0x09u, // 10
      0x0bu, // 11
      0x0fu, // 12
      0x20u, // 13
      0x2cu, // 14
  }};
  const unsigned idx = static_cast<unsigned>(clamped - 1);
  return idx < kTable.size() ? kTable[idx] : 0u;
}

void advanceExtendedTargetedBuffs(cs::Continuation &c, const Profile &profile,
                                  m::OwnedCreatureCommands &commands,
                                  const cs::NativeConsequences &fx) {
  if (!c.native.wizards)
    return;
  for (unsigned i = 0; i < c.native.wizards->effects.size(); ++i) {
    auto &s = *c.native.wizards;
    auto &e = s.effects[i];
    if (!e.active || !e.extended)
      continue;
    const auto &desc = pe32SpellDescriptor(e.spell);
    if (e.extended->kind == cs::NativeExtendedEffectKind::targetedBuff &&
        e.spell != 55u) {
      tickTargetedExtendedEffect(c, profile, commands, fx, s, desc, i, e);
    } else if (e.extended->kind == cs::NativeExtendedEffectKind::castDelivery &&
               desc.category == cs::NativeSpellCategory::specialSummon) {
      tickCastDeliveryEffect(c, profile, commands, fx, s, desc, i, e);
    }
  }
}

namespace {

std::optional<SparseType3ProjectilePool> buildAreaProjectilePool(cs::Continuation &c) {
  const bool hasProj = std::any_of(
      c.native.wizards->effects.begin(), c.native.wizards->effects.end(),
      [](const auto &e) {
        return e.active && e.extended &&
               e.extended->kind == cs::NativeExtendedEffectKind::areaProjectile;
      });
  std::optional<SparseType3ProjectilePool> pool;
  if (!hasProj)
    return pool;

  const auto &sInit = *c.native.wizards;
  pool.emplace(c, sInit.effectCapacity);
  for (unsigned i = 0; i < sInit.effects.size(); ++i) {
    if (sInit.effects[i].active && sInit.effects[i].extended &&
        sInit.effects[i].extended->kind == cs::NativeExtendedEffectKind::areaProjectile) {
      pool->addSlot(i, sInit.effects[i].placement, c);
    }
  }
  return pool;
}

} // namespace

namespace spell_detail {

void tickLightningEffect(cs::Continuation &c, const Profile &profile,
                         const cs::NativeConsequences &fx, cs::NativeWizardState &s,
                         const Pe32SpellDescriptor &desc, cs::NativeWizardEffect &e) {
  auto &ex = *e.extended;
  bool morphed = false;
  if (const auto tickFn = lightningTickTable()[kindIdx(desc.kind)])
    morphed = tickFn(c, profile, fx, s, e);
  if (morphed)
    return;
  if (ex.remainingTicks <= 1) {
    e.active = false;
    e.extended.reset();
  } else {
    --ex.remainingTicks;
  }
}

} // namespace spell_detail

namespace {

void tickTerrainEditEffect(cs::Continuation &c, const Profile &profile,
                           m::OwnedCreatureCommands &commands,
                           const cs::NativeConsequences &fx, const Pe32SpellDescriptor &desc,
                           unsigned slotIdx) {
  auto &e = c.native.wizards->effects[slotIdx];
  auto &ex = *e.extended;
  if (ex.resolved &&
      (ex.hopsRemaining == 8u || ex.hopsRemaining == 13u || ex.hopsRemaining == 0x11u ||
       ex.hopsRemaining == 0x22u || ex.hopsRemaining == 0x26u ||
       ex.hopsRemaining == 0x28u || ex.hopsRemaining == 0x31u ||
       ex.hopsRemaining == 0x3bu || ex.hopsRemaining == 0x3cu ||
       ex.hopsRemaining == 0x45u || ex.hopsRemaining == 0x52u ||
       ex.hopsRemaining == 0x55u || ex.hopsRemaining == 0x58u)) {
    // Exact Chaos.exe EffectType 8 (summon puff) / 13 (ET 13 EXPLODE smoke) /
    // 0x22 (ET 34 gaze beam) / 0x3b (ET 59 melee hit spark) / 0x52 (ET 82 XP digit):
    // hold EffectManager slot for the animation lifetime.
    if ((ex.hopsRemaining == 8u || ex.hopsRemaining == 13u || ex.hopsRemaining == 0x52u) &&
        ex.appliedCount == c.native.tick + 1u)
      return;
    if (ex.remainingTicks <= 1u) {
      e.active = false;
      e.extended.reset();
    } else {
      --ex.remainingTicks;
    }
    return;
  }
  if (ex.resolved && ex.radius == 0x17u) {
    stepFallingTerrainCollapse(c, profile, commands, fx, e);
    return;
  }
  if (ex.resolved && ex.hopsRemaining == game::kPe32EffectTypeFallingWorldObject) {
    stepFallingWorldObject(c, profile, e);
    return;
  }
  if (ex.resolved && e.placement.type == 71u && ex.hopsRemaining == 71u) {
    if (ex.appliedCount != 0u && c.native.tick < ex.appliedCount)
      return;
    if (ex.remainingTicks <= 1u) {
      e.active = false;
      e.extended.reset();
    } else {
      --ex.remainingTicks;
    }
    return;
  }
  if (ex.resolved && e.placement.type == 22u && ex.hopsRemaining == 22u) {
    // Exact Chaos.exe ET 22 WIZARD_DIE -> ET 71 FIREWORKS (0x00493c40..0x00493e08):
    // On ET 22 update ticks 7, 12, 17, 23, 29, draws 2 main PRNG words for (dx, dy)
    // (0x00493cd7, 0x00493d1d), solves ballistic arc via 0x004e1db0 (speed 20, fineCheck=1)
    // to (wrap(x+dx), wrap(y+dy), min(z+5, dims.z-1)), and ONLY when 0x004e1db0 succeeds
    // calls Effect::Init(0x47 / ET 71) which draws the 3rd PRNG word (0x004969f3) and
    // allocates an ET 71 firework slot.
    ++ex.pulseCounter;
    if (ex.pulseCounter == 7u || ex.pulseCounter == 12u || ex.pulseCounter == 17u ||
        ex.pulseCounter == 23u || ex.pulseCounter == 29u) {
      const int dx = int((m::nextRandom(c.native.random) & 0x7fffffffu) % 12u) - 6;
      const int dy = int((m::nextRandom(c.native.random) & 0x7fffffffu) % 12u) - 6;
      auto &ws = *c.native.wizards;
      const auto dims = c.world.dimensions;
      const int maxZ = std::max(0, dims.z - 1);
      const int targetZTile = std::min(ex.aim.z + 5, maxZ);
      const auto wrapTile = [](int v, int span) -> int {
        if (span <= 0)
          return 0;
        int r = v % span;
        return r < 0 ? r + span : r;
      };
      const game::Pe32IntVec3 startSub{ex.aim.x * 32, ex.aim.y * 32, ex.aim.z * 16};
      const game::Pe32IntVec3 targetSub{
          wrapTile(ex.aim.x + dx, dims.x) * 32,
          wrapTile(ex.aim.y + dy, dims.y) * 32,
          targetZTile * 16};
      bool canLaunchFirework = true;
      if (ws.economy.originalRules) {
        const auto voxelProbe = projectile_detail::makeProjectileVoxelProbe(c, profile);
        // Exact Chaos.exe 0x00493d86..0x00493d88: passes -1, -1, -1 for
        // casterSlot/targetSlot/ignoreSlot (does NOT exclude the dead wizard).
        const auto creatureProbe = projectile_detail::makeBallisticCreatureProbe(
            c, UINT32_MAX, UINT32_MAX, targetSub);
        canLaunchFirework = game::pe32SolveBallisticThrowVelocity(
                                startSub, targetSub, 20, dims.x, dims.y, dims.z,
                                voxelProbe, true, game::kPe32BallisticGravity,
                                nullptr, creatureProbe)
                                .clear;
      }
      if (canLaunchFirework) {
        (void)m::nextRandom(c.native.random);
        if (ws.economy.originalRules) {
          const unsigned fwOwner = ex.owner;
          const unsigned fwSource = ex.source;
          const m::Cell fwAim = ex.aim;
          unsigned fwSlot = UINT32_MAX;
          for (unsigned j = 0u; j < ws.effects.size(); ++j) {
            if (j != slotIdx && !ws.effects[j].active && !isPe32EffectSlotBusy(c, j)) {
              fwSlot = j;
              break;
            }
          }
          const std::size_t cap = std::max<std::size_t>(ws.effectCapacity, ws.effects.size());
          if (fwSlot == UINT32_MAX && ws.effects.size() < cap) {
            fwSlot = unsigned(ws.effects.size());
            ws.effects.emplace_back();
          }
          if (fwSlot != UINT32_MAX && fwSlot != slotIdx) {
            const int dz = targetZTile - fwAim.z;
            const double distFine = std::hypot(double(dx * 32), double(dy * 32), double(dz * 16));
            const unsigned travelTicks = std::max(10u, unsigned(distFine / 20.0) + 5u);
            auto &fw = ws.effects[fwSlot];
            const unsigned fgen = fw.generation;
            fw = {};
            fw.generation = fgen + 1u;
            if (fw.generation == 0u)
              fw.generation = 1u;
            fw.active = true;
            fw.spell = 99u;
            fw.placement.active = true;
            fw.placement.initialized = true;
            fw.placement.type = 71u;
            cs::NativeExtendedEffect fex{};
            fex.kind = cs::NativeExtendedEffectKind::terrainEdit;
            fex.resolved = true;
            fex.owner = fwOwner;
            fex.source = fwSource;
            fex.origin = fwAim;
            fex.aim = fwAim;
            fex.hopsRemaining = 71u;
            fex.appliedCount = (fwSlot < slotIdx) ? (c.native.tick + 1u) : 0u;
            fex.remainingTicks = travelTicks;
            fw.extended = std::move(fex);
          }
        }
      }
    }
    auto &ef = c.native.wizards->effects[slotIdx];
    auto &eex = *ef.extended;
    if (eex.remainingTicks <= 1u) {
      ef.active = false;
      ef.extended.reset();
    } else {
      --eex.remainingTicks;
    }
    return;
  }
  if (!ex.resolved) {
    auto &s = *c.native.wizards;
    if (ex.pulseCounter > 0u) {
      --ex.pulseCounter;
    } else if (e.spell == 81u && e.placement.type == 0x22u && s.economy.originalRules) {
      // Exact Chaos.exe 0x00493b75 -> EffectType 0x22 (ET 34 Judgement sky bolt):
      // executes 0x0048d52e MR banish roll on its first update tick (same tick if
      // allocated above ET 69 parent slot, next tick if recycled below parent slot).
      if (ex.target < c.world.creatures.size()) {
        auto &victim = c.world.creatures[ex.target];
        const auto &jMeta = spellMetaFor(s, 81u);
        const int jStrength = ex.damage > 0 ? ex.damage : desc.defaultDamage;
        if (living(victim)) {
          const auto jRes = game::pe32EvaluateJudgementTarget(
              m::nextRandom(c.native.random), jStrength, int(victim.ai.type),
              targetMagicResist(c, profile, victim), jMeta.checkMR);
          if (jRes.banished) {
            // Exact Chaos.exe 0x00520183: Judgement banish plays 0x3ff (1023) except Phoenix (6).
            if (victim.ai.type != 6u) {
              recordSimulationCue(
                  c, {0u, c.native.tick, SimulationCueKind::effectCue, 1023u,
                      victim.ai.slot, 81u, victim.ai.position});
            }
            const unsigned savedMode = victim.mode;
            fx.maintenance.health(victim, -int(victim.ai.health), -1, true);
            if (!living(victim)) {
              victim.ai.corpseA = 0u;
              victim.ai.corpseB = 0u;
              if (fx.death.releaseReference)
                fx.death.releaseReference(victim);
              if (fx.death.remove) {
                fx.death.remove(victim);
              } else {
                unreserveOwnedActorOccupancy(c, profile, victim);
                victim.ai.motion = false;
                victim.ai.active = false;
              }
              // Exact Chaos.exe 0x00520100 -> 0x00506d30 (Creature::Release):
              // Judgement banish releases the slot without clearing Creature.mode (+0xa0),
              // so a subsequent Chain Lightning targeting the stale frozen/petrified slot
              // still enters Creature::Shatter (0x00513e40, SFX 1024).
              victim.mode = savedMode;
            }
            increment(s.impacts);
          }
        }
      }
      ex.resolved = true;
      ++ex.appliedCount;
    } else if ((e.spell == 38u || e.spell == 18u) && e.placement.type == 0x0bu &&
               e.placement.parameters[0] == 0x26u && s.economy.originalRules) {
      // Exact Chaos.exe 0x00468ea2 -> Effect 0x0b first tick (Phase 2) -> 0x0049f68f:
      // Holy Water BlastWave detonation plays PlaySound3D(0x3f5 = 1013).
      recordSimulationCue(
          c, {0u, c.native.tick, SimulationCueKind::effectCue, 1013u,
              ex.source, 38u, ex.aim});
      ex.resolved = true;
      ++ex.appliedCount;
    } else if (const auto editFn = terrainEditTable()[kindIdx(desc.kind)]) {
      editFn(c, profile, fx, slotIdx);
    } else {
      ++ex.appliedCount;
      ex.resolved = true;
    }
  }
  // Re-acquire after potential editNativeTerrain move-assignment of c.
  auto &eAfter = c.native.wizards->effects[slotIdx];
  if (eAfter.extended) {
    if (eAfter.extended->remainingTicks <= 1) {
      eAfter.active = false;
      eAfter.extended.reset();
    } else {
      --eAfter.extended->remainingTicks;
    }
  }
}

} // namespace

std::optional<cs::model::Cell> unreserveOwnedActorOccupancy(
    cs::Continuation &c, const cs::NativeCreatureProfile &nativeProfile,
    const cs::model::AutonomousCreature &a) {
  const auto dims = c.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0 || c.native.cells.empty())
    return std::nullopt;
  auto ownsCell = [&](m::Cell p) -> bool {
    if (p.z < 0 || p.z >= dims.z)
      return false;
    const int x = ((p.x % dims.x) + dims.x) % dims.x;
    const int y = ((p.y % dims.y) + dims.y) % dims.y;
    const std::size_t idx =
        (std::size_t(p.z) * std::size_t(dims.y) + std::size_t(y)) *
            std::size_t(dims.x) +
        std::size_t(x);
    return idx < c.native.cells.size() &&
           c.native.cells[idx].occupant == std::uint16_t(a.ai.slot + 1u);
  };
  cs::NativeCreatureGeometry geom(c, nativeProfile);
  std::optional<m::Cell> released;
  // Release mid-segment destination footprint FIRST: for a 2x2 creature moving
  // 1 tile North (dy = -1), segPos's y == 1 row overlaps a.ai.position while its
  // stale a.ai.position y == 1 row may already belong to another actor.
  if (a.ai.motion && a.ai.slot < c.actions.segments.size()) {
    const auto &seg = c.actions.segments[a.ai.slot];
    if (seg.cursor < seg.count && seg.cursor < seg.route.size()) {
      const auto segPos = seg.route[seg.cursor].position;
      if (ownsCell(segPos)) {
        geom.reserve(a, segPos, false);
        released = segPos;
      }
    }
  }
  if (ownsCell(a.ai.position)) {
    geom.reserve(a, a.ai.position, false);
    if (!released)
      released = a.ai.position;
  }
  return released;
}

std::optional<cs::model::Cell> unreserveOwnedActorOccupancy(
    cs::Continuation &c, const Profile &profile,
    const cs::model::AutonomousCreature &a) {
  return unreserveOwnedActorOccupancy(c, profile.native, a);
}

void advanceExtendedWizardEffects(
    cs::Continuation &c, const Profile &profile,
    m::OwnedCreatureCommands &commands,
    const cs::NativeConsequences &fx,
    const std::function<void(unsigned)> &stepProjectilesAtSlot,
    const std::function<void(unsigned)> &stepSummonThrowAtSlot,
    const std::function<void(unsigned)> &stepWizardProjectileAtSlot) {
  // 1. Secondary status timer expirations, Lucifer's Farewell DOT pacing, & alignment drift.
  advanceSecondaryStatusesAndAlignment(c, profile, commands, fx);

  struct InEffectLoopGuard {
    cs::NativeWizardState *ws = nullptr;
    bool prev = false;
    explicit InEffectLoopGuard(cs::NativeWizardState *w) : ws(w) {
      if (ws) {
        prev = ws->inEffectAdvanceLoop;
        ws->inEffectAdvanceLoop = true;
      }
    }
    ~InEffectLoopGuard() {
      if (ws)
        ws->inEffectAdvanceLoop = prev;
    }
  } effectLoopGuard(c.native.wizards ? &*c.native.wizards : nullptr);

  // 1a. Exact Chaos.exe 0x0051e850 / 0x0051e890(9) delayed fade-teleports
  // (Drum of Convocation 13 & Shifting Sands 9) and Holy Water 18 ET 0x2c->0x2d
  // BlastWave mode=2 Bury/Banish nodes (0x0048d198..0x0048d412).
  if (c.native.wizards) {
    auto &ws = *c.native.wizards;
    if (!ws.pendingTeleports.empty()) {
      if (ws.economy.originalRules) {
        // Under originalRules, living actors tick their ColorEffect 9 fade-teleport
        // per-actor inside Creature::Maintain (pool-slot order); only prune dead entries here.
        ws.pendingTeleports.erase(
            std::remove_if(ws.pendingTeleports.begin(), ws.pendingTeleports.end(),
                           [&](const auto &pt) {
                             return pt.actor >= c.world.creatures.size() ||
                                    !living(c.world.creatures.at(pt.actor));
                           }),
            ws.pendingTeleports.end());
      } else {
        std::vector<cs::NativeWizardState::Pe32PendingTeleport> remaining;
        remaining.reserve(ws.pendingTeleports.size());
        for (auto pt : ws.pendingTeleports) {
          if (pt.remainingTicks > 1u) {
            --pt.remainingTicks;
            remaining.push_back(pt);
          } else {
            if (pt.actor < c.world.creatures.size() && living(c.world.creatures.at(pt.actor))) {
              (void)performTeleport(c, profile, commands, pt.actor, pt.destination,
                                    pt.airborneDrop);
            }
          }
        }
        ws.pendingTeleports = std::move(remaining);
      }
    }
  }

  // 1b. Exact Chaos.exe ET 17 (0x11) Place-of-Power glow slot lifecycle & +0xfc gateFC:
  // track live PoP occupancy for Creature+0xfc (gateFC), emit ET 17 0x405 (1029) SFX
  // during its 3-tick animation (0x00496228 + 0x0049907d), and record freed low slots.
  if (c.native.wizards && c.native.wizards->economy.originalRules &&
      isRealmBattle(profile.bytes)) {
    auto &ws = *c.native.wizards;
    const auto sites = realmPowerSites(c, profile);
    if (ws.popEffectAllocTick.size() < sites.size())
      ws.popEffectAllocTick.resize(sites.size(), 0u);
    std::vector<std::uint8_t> onPopNow(c.world.creatures.size(), 0u);
    std::vector<std::uint8_t> overlapsPopNow(c.world.creatures.size(), 0u);
    for (std::size_t si = 0u; si < sites.size(); ++si) {
      bool occupied = false;
      for (auto &a : c.world.creatures) {
        if (!living(a))
          continue;
        const int span = std::max(1, int(a.width));
        if (sites[si].position.x >= a.ai.position.x &&
            sites[si].position.x < a.ai.position.x + span &&
            sites[si].position.y >= a.ai.position.y &&
            sites[si].position.y < a.ai.position.y + span &&
            sites[si].position.z == a.ai.position.z &&
            (!a.ai.motion || a.ai.gateFC != 0u ||
             a.finePosition.z >= sites[si].position.z * 16)) {
          if (a.ai.slot < overlapsPopNow.size())
            overlapsPopNow[a.ai.slot] = 1u;
          if (a.block7c != 0u)
            continue;
          if (a.ai.slot < onPopNow.size())
            onPopNow[a.ai.slot] = 1u;
          occupied = true;
          break;
        }
      }
      if (occupied) {
        if (ws.popEffectAllocTick[si] == 0u)
          ws.popEffectAllocTick[si] = std::max(1u, c.native.tick);
        const unsigned allocTick = ws.popEffectAllocTick[si];
        if (c.native.tick >= allocTick && c.native.tick < allocTick + 3u) {
          recordSimulationCue(
              c, {0u, c.native.tick, SimulationCueKind::effectCue,
                  1029u, 0u, 0u, sites[si].position});
        }
      } else if (ws.popEffectAllocTick[si] != 0u) {
        if (ws.popEffectAllocTick[si] <= 12u) {
          const bool hasActiveFireCluster = std::any_of(
              ws.effects.begin(), ws.effects.end(), [](const auto &ef) {
                return ef.active && ef.extended && ef.spell == 58u &&
                       ef.extended->kind == cs::NativeExtendedEffectKind::persistentZone &&
                       ef.extended->hopsRemaining == 64u && ef.extended->damage > 0;
              });
          if (hasActiveFireCluster)
            ++ws.preClusterLowSlotCredits;
        }
        ws.popEffectAllocTick[si] = 0u;
      }
    }
    for (auto &a : c.world.creatures) {
      if (!living(a))
        continue;
      const bool now = (a.ai.slot < onPopNow.size() && onPopNow[a.ai.slot] != 0u);
      const bool overlapping =
          (a.ai.slot < overlapsPopNow.size() && overlapsPopNow[a.ai.slot] != 0u);
      if (now) {
        if (a.ai.gateFC == 0u) {
          a.ai.gateFC = 1u;
          if (a.ai.slot < c.maintenance.size()) {
            c.maintenance[a.ai.slot].upkeepDeadline =
                std::max(1u, c.native.tick) + profile.native.maintenance.upkeepInterval;
          }
        } else if (a.ai.gateFC == 2u) {
          a.ai.gateFC = 1u;
        }
      } else if (!overlapping) {
        if (!ws.economy.originalRules || a.ai.gateFC != 2u || a.ai.motion ||
            a.ai.action == 2u || a.ai.behavior == 5u || a.ai.health == 0u) {
          a.ai.gateFC = 0u;
        }
      }
    }
  }

  // 2. Build shared collision pool only if any extended projectile is in flight.
  auto pool = buildAreaProjectilePool(c);

  // 3. Tick every active extended effect via data-driven dispatch tables.
  std::vector<bool> alreadyTicked(c.native.wizards->effects.size(), false);
  for (unsigned i = 0; i < c.native.wizards->effects.size(); ++i) {
    const bool wasActiveBeforeProj = c.native.wizards->effects[i].active;
    if (stepProjectilesAtSlot && c.native.wizards->economy.originalRules)
      stepProjectilesAtSlot(i);
    if (!wasActiveBeforeProj && c.native.wizards->effects[i].active)
      continue;
    if (i < alreadyTicked.size() && alreadyTicked[i])
      continue;
    auto &s = *c.native.wizards;
    auto &e = s.effects[i];
    if (!e.active)
      continue;
    if (!e.extended) {
      if (stepWizardProjectileAtSlot && e.spell == 73u) {
        stepWizardProjectileAtSlot(i);
        if (i < alreadyTicked.size())
          alreadyTicked[i] = true;
      }
      continue;
    }
    const auto &desc = pe32SpellDescriptor(e.spell);

    switch (e.extended->kind) {
    case cs::NativeExtendedEffectKind::targetedBuff:
      // Teleport (55) is ET 0x17 (not ET 0x42): tick at its natural EffectManager slot
      // order so subsequent higher-slot zones (e.g. Tornado 75) see the teleported actor
      // on the same tick. Other targeted buffs stay deferred to advanceExtendedTargetedBuffs()
      // so lower-slot creature projectiles resolve before newly allocated ET 0x42 buffs.
      if (e.spell == 55u)
        tickTargetedExtendedEffect(c, profile, commands, fx, s, desc, i, e);
      break;
    case cs::NativeExtendedEffectKind::targetedDebuff:
      tickTargetedExtendedEffect(c, profile, commands, fx, s, desc, i, e);
      break;
    case cs::NativeExtendedEffectKind::lightning:
      tickLightningEffect(c, profile, fx, s, desc, e);
      break;
    case cs::NativeExtendedEffectKind::areaProjectile:
      if (e.placement.active &&
          e.placement.parameters[kPe32CastDeferTickParam] > c.native.tick)
        break;
      tickAreaProjectileEffect(c, profile, fx, s, desc, i, e, *pool);
      break;
    case cs::NativeExtendedEffectKind::bombardment:
      if (s.economy.originalRules &&
          e.placement.parameters[kPe32FireClusterOrdParam] > 0u) {
        bool deferToLaterFireCluster = false;
        for (unsigned j = i + 1u; j < s.effects.size(); ++j) {
          const auto &fe = s.effects[j];
          if (fe.active && fe.extended && fe.spell == 58u &&
              fe.extended->kind == cs::NativeExtendedEffectKind::persistentZone &&
              fe.extended->hopsRemaining == 64u && fe.extended->damage > 0 &&
              !fe.extended->trailCells.empty()) {
            deferToLaterFireCluster = true;
            break;
          }
        }
        if (deferToLaterFireCluster)
          break;
      }
      tickBombardmentEffect(c, profile, fx, s, desc, i, e);
      if (i < alreadyTicked.size())
        alreadyTicked[i] = true;
      break;
    case cs::NativeExtendedEffectKind::persistentZone:
      if (s.economy.originalRules &&
          (e.spell == 75u || e.spell == 35u || e.spell == 65u || e.spell == 68u ||
           (e.spell == 58u && e.extended->damage == 0)) &&
          e.placement.parameters[kPe32FireClusterOrdParam] > 0u) {
        bool deferToLaterFireCluster = false;
        for (unsigned j = i + 1u; j < s.effects.size(); ++j) {
          const auto &fe = s.effects[j];
          if (fe.active && fe.extended && fe.spell == 58u &&
              fe.extended->kind == cs::NativeExtendedEffectKind::persistentZone &&
              fe.extended->hopsRemaining == 64u && fe.extended->damage > 0 &&
              !fe.extended->trailCells.empty()) {
            deferToLaterFireCluster = true;
            break;
          }
        }
        if (deferToLaterFireCluster)
          break;
      }
      if (s.economy.originalRules && (e.spell == 62u || e.spell == 89u) &&
          e.extended->appliedCount > 0u) {
        // Exact Chaos.exe EffectManager slot order: a BlastWave (ET 44/45) spawned
        // after an older SPELL_58 Fire cluster allocates its blast rings above those
        // existing ET 14 slots, so older Fire tiles tick before ET 45 blasts them.
        const unsigned blastStartTick =
            c.native.tick > e.extended->appliedCount
                ? (c.native.tick - e.extended->appliedCount)
                : 0u;
        for (unsigned j = i + 1u; j < s.effects.size(); ++j) {
          if (j < alreadyTicked.size() && alreadyTicked[j])
            continue;
          auto &fe = s.effects[j];
          if (!fe.active || !fe.extended || fe.spell != 58u ||
              fe.extended->kind != cs::NativeExtendedEffectKind::persistentZone ||
              fe.extended->hopsRemaining != 64u || fe.extended->trailCells.empty())
            continue;
          unsigned minBirth = UINT32_MAX;
          for (std::size_t k = 0u; k < fe.extended->trailCells.size(); ++k) {
            minBirth = std::min(minBirth, fireTileBirthTickAt(fe, k));
          }
          if (minBirth < blastStartTick) {
            alreadyTicked[j] = true;
            tickPersistentZoneEffect(
                c, profile, commands, fx, s, pe32SpellDescriptor(fe.spell), j, fe,
                &alreadyTicked, stepProjectilesAtSlot ? &stepProjectilesAtSlot : nullptr,
                stepSummonThrowAtSlot ? &stepSummonThrowAtSlot : nullptr);
          }
        }
      }
      tickPersistentZoneEffect(
          c, profile, commands, fx, s, desc, i, e, &alreadyTicked,
          stepProjectilesAtSlot ? &stepProjectilesAtSlot : nullptr,
          stepSummonThrowAtSlot ? &stepSummonThrowAtSlot : nullptr);
      if (i < alreadyTicked.size())
        alreadyTicked[i] = true;
      break;
    case cs::NativeExtendedEffectKind::totem:
      if (s.economy.originalRules &&
          e.placement.parameters[kPe32FireClusterOrdParam] > 0u) {
        bool deferToLaterFireCluster = false;
        for (unsigned j = i + 1u; j < s.effects.size(); ++j) {
          const auto &fe = s.effects[j];
          if (fe.active && fe.extended && fe.spell == 58u &&
              fe.extended->kind == cs::NativeExtendedEffectKind::persistentZone &&
              fe.extended->hopsRemaining == 64u && fe.extended->damage > 0 &&
              !fe.extended->trailCells.empty()) {
            deferToLaterFireCluster = true;
            break;
          }
        }
        if (deferToLaterFireCluster)
          break;
      }
      tickTotemEffect(c, profile, commands, fx, s, desc, i, e);
      if (i < alreadyTicked.size())
        alreadyTicked[i] = true;
      break;
    case cs::NativeExtendedEffectKind::terrainEdit:
      tickTerrainEditEffect(c, profile, commands, fx, desc, i);
      break;
    case cs::NativeExtendedEffectKind::summonThrow:
      if (stepSummonThrowAtSlot && s.economy.originalRules) {
        stepSummonThrowAtSlot(i);
        if (i < alreadyTicked.size())
          alreadyTicked[i] = true;
      }
      break;
    case cs::NativeExtendedEffectKind::castDelivery:
      if (desc.category == cs::NativeSpellCategory::specialSummon) {
        // Stepped in advanceExtendedTargetedBuffs() after creature projectiles
        // so earlier-slot creature projectiles resolve before newly cast Clone/RaiseDead.
        break;
      }
      if (s.economy.originalRules &&
          (e.spell == 75u || e.spell == 35u || e.spell == 65u || e.spell == 68u) &&
          e.placement.parameters[kPe32FireClusterOrdParam] > 0u) {
        bool deferToLaterFireCluster = false;
        for (unsigned j = i + 1u; j < s.effects.size(); ++j) {
          const auto &fe = s.effects[j];
          if (fe.active && fe.extended && fe.spell == 58u &&
              fe.extended->kind == cs::NativeExtendedEffectKind::persistentZone &&
              fe.extended->hopsRemaining == 64u && fe.extended->damage > 0 &&
              !fe.extended->trailCells.empty()) {
            deferToLaterFireCluster = true;
            break;
          }
        }
        if (deferToLaterFireCluster)
          break;
      }
      tickCastDeliveryEffect(c, profile, commands, fx, s, desc, i, e);
      if (i < alreadyTicked.size())
        alreadyTicked[i] = true;
      break;
    default:
      e.active = false;
      e.extended.reset();
      break;
    }
  }
  // Exact Chaos.exe 0x0048d313..0x0048d412: process delayed Bury / Holy Water ET 45
  // arrival nodes AFTER earlier EffectManager slots (e.g. Meteor Shower) so PRNG
  // draws interleave in authentic PE32 effect-slot order.
  if (c.native.wizards && !c.native.wizards->holyWaterNodes.empty()) {
    auto &ws = *c.native.wizards;
    std::vector<cs::NativeWizardState::Pe32HolyWaterNode> keep;
    keep.reserve(ws.holyWaterNodes.size());
    const unsigned nowTick = c.native.tick;
    const auto &buryMeta = spellMetaFor(ws, 38u);
    for (const auto &node : ws.holyWaterNodes) {
      if (node.fireTick > nowTick) {
        keep.push_back(node);
        continue;
      }
      for (auto &a : c.world.creatures) {
        if (!living(a) || m::isWizardKind(a.ai.kind) || a.ai.type == 27u)
          continue;
        const bool summoned = a.ai.slot < c.maintenance.size() &&
                              c.maintenance.at(a.ai.slot).random98 != 0u;
        if (a.ai.physical == 0 && !summoned)
          continue;
        if (a.ai.position.x != node.cell.x || a.ai.position.y != node.cell.y ||
            a.ai.position.z + int(a.height >> 1) != node.cell.z) {
          continue;
        }
        bool buried = true;
        if (buryMeta.checkMR) {
          const int mr = targetMagicResist(c, profile, a);
          const unsigned roll = (m::nextRandom(c.native.random) & 0x7fffffffu) % 100u;
          const int denom = node.power + mr;
          const unsigned pct = (node.power > 0 && denom > 0)
                                   ? unsigned((node.power * 100) / denom)
                                   : 0u;
          buried = (roll < pct);
        }
        if (buried) {
          auto &maint = c.maintenance.at(a.ai.slot);
          maint.marker750 = 0u;
          maint.lifespan = int(a.height + 3u) * 10;
          if (!ws.economy.originalRules)
            a.block723 = 1u;
          recordSimulationCue(c, {0u, nowTick, SimulationCueKind::effectCue,
                                  731u, a.ai.slot, 38u, node.cell});
          increment(ws.impacts);
        }
        break;
      }
    }
    ws.holyWaterNodes = std::move(keep);
  }
  // Restored mid-wave Disenchant (SPELL_43) ET 44/45 arrival nodes from .sav:
  // test any living creature occupying node.cell (at z + (height >> 1)) in exact
  // saved EffectManager slot order on node.fireTick.
  if (c.native.wizards && !c.native.wizards->disenchantNodes.empty()) {
    auto &ws = *c.native.wizards;
    std::vector<cs::NativeWizardState::Pe32DisenchantNode> keep;
    keep.reserve(ws.disenchantNodes.size());
    const unsigned nowTick = c.native.tick;
    for (const auto &node : ws.disenchantNodes) {
      if (node.fireTick > nowTick) {
        keep.push_back(node);
        continue;
      }
      for (auto &a : c.world.creatures) {
        if (!living(a))
          continue;
        if (a.ai.position.x != node.cell.x || a.ai.position.y != node.cell.y ||
            a.ai.position.z + int(std::max(1u, a.height) >> 1) != node.cell.z) {
          continue;
        }
        const unsigned effStr =
            node.power > 0 ? unsigned(node.power) : unsigned(game::kPe32DefaultDisenchantStrength);
        if (spell_detail::applyDisenchantToSlot(c, profile, fx, ws, node.owner,
                                                a.ai.slot, effStr)) {
          increment(ws.dispels);
        }
        break;
      }
    }
    ws.disenchantNodes = std::move(keep);
  }
  // Exact Chaos.exe 0x0046f800: drain any pending CollapseManager deque cells across ticks.
  if (!c.native.collapseDeque.empty())
    (void)drainPendingTerrainCollapses(c, profile, &commands);
  // Keep auxiliary spell/collapse caches pruned and strictly within codec serialization caps
  // so sustained late-game multi-wizard spell chaos can never crash quick-save or replay.
  if (c.native.collapseDeque.size() > 8192u)
    c.native.collapseDeque.resize(8192u);
  if (c.native.wizards) {
    auto &ws = *c.native.wizards;
    if (ws.magicMistColumns.size() > 16u) {
      for (auto it = ws.magicMistColumns.begin(); it != ws.magicMistColumns.end();) {
        const std::size_t mSlot = static_cast<std::size_t>(it->first >> 32u);
        const unsigned mGen = static_cast<unsigned>(it->first & 0xffffffffu);
        const bool activeMist =
            mSlot < ws.effects.size() && ws.effects[mSlot].active &&
            ws.effects[mSlot].extended && ws.effects[mSlot].spell == 77u &&
            ws.effects[mSlot].generation == mGen;
        if (!activeMist)
          it = ws.magicMistColumns.erase(it);
        else
          ++it;
      }
      if (ws.magicMistColumns.size() > 64u) {
        std::vector<std::uint64_t> keys;
        keys.reserve(ws.magicMistColumns.size());
        for (const auto &kv : ws.magicMistColumns)
          keys.push_back(kv.first);
        std::sort(keys.begin(), keys.end());
        const std::size_t excess = keys.size() - 64u;
        for (std::size_t i = 0u; i < excess; ++i)
          ws.magicMistColumns.erase(keys[i]);
      }
    }
    for (auto &[_, cols] : ws.magicMistColumns) {
      if (cols.size() > 1024u) {
        std::vector<std::uint32_t> cKeys;
        cKeys.reserve(cols.size());
        for (const auto &kv : cols)
          cKeys.push_back(kv.first);
        std::sort(cKeys.begin(), cKeys.end());
        const std::size_t excess = cKeys.size() - 1024u;
        for (std::size_t i = 0u; i < excess; ++i)
          cols.erase(cKeys[i]);
      }
    }
    if (ws.fireTileCullTicks.size() > 1024u) {
      for (auto it = ws.fireTileCullTicks.begin(); it != ws.fireTileCullTicks.end();) {
        const std::size_t fSlot = static_cast<std::size_t>((it->first >> 40u) & 0xffu);
        const unsigned fGen = static_cast<unsigned>((it->first >> 24u) & 0xffffu);
        const bool activeFire =
            fSlot < ws.effects.size() && ws.effects[fSlot].active &&
            ws.effects[fSlot].extended && ws.effects[fSlot].spell == 58u &&
            (ws.effects[fSlot].generation & 0xffffu) == fGen;
        if (!activeFire)
          it = ws.fireTileCullTicks.erase(it);
        else
          ++it;
      }
    }
    if (ws.fallingFireTiles.size() > 128u) {
      for (auto it = ws.fallingFireTiles.begin(); it != ws.fallingFireTiles.end();) {
        const std::size_t fSlot = static_cast<std::size_t>((it->first >> 40u) & 0xffu);
        const unsigned fGen = static_cast<unsigned>((it->first >> 24u) & 0xffffu);
        const bool activeFire =
            fSlot < ws.effects.size() && ws.effects[fSlot].active &&
            ws.effects[fSlot].extended && ws.effects[fSlot].spell == 58u &&
            (ws.effects[fSlot].generation & 0xffffu) == fGen;
        if (!activeFire)
          it = ws.fallingFireTiles.erase(it);
        else
          ++it;
      }
      if (ws.fallingFireTiles.size() > 512u) {
        std::vector<std::uint64_t> fKeys;
        fKeys.reserve(ws.fallingFireTiles.size());
        for (const auto &kv : ws.fallingFireTiles)
          fKeys.push_back(kv.first);
        std::sort(fKeys.begin(), fKeys.end());
        const std::size_t excess = fKeys.size() - 512u;
        for (std::size_t i = 0u; i < excess; ++i)
          ws.fallingFireTiles.erase(fKeys[i]);
      }
    }
    if (ws.fireTileSpawnKinds.size() > 1024u) {
      for (auto it = ws.fireTileSpawnKinds.begin(); it != ws.fireTileSpawnKinds.end();) {
        const std::size_t fSlot = static_cast<std::size_t>((it->first >> 40u) & 0xffu);
        const unsigned fGen = static_cast<unsigned>((it->first >> 24u) & 0xffffu);
        const bool activeFire =
            fSlot < ws.effects.size() && ws.effects[fSlot].active &&
            ws.effects[fSlot].extended && ws.effects[fSlot].spell == 58u &&
            (ws.effects[fSlot].generation & 0xffffu) == fGen;
        if (!activeFire)
          it = ws.fireTileSpawnKinds.erase(it);
        else
          ++it;
      }
      if (ws.fireTileSpawnKinds.size() > 4096u) {
        std::vector<std::uint64_t> fKeys;
        fKeys.reserve(ws.fireTileSpawnKinds.size());
        for (const auto &kv : ws.fireTileSpawnKinds)
          fKeys.push_back(kv.first);
        std::sort(fKeys.begin(), fKeys.end());
        const std::size_t excess = fKeys.size() - 4096u;
        for (std::size_t i = 0u; i < excess; ++i)
          ws.fireTileSpawnKinds.erase(fKeys[i]);
      }
    }
    if (ws.vineEntangleHeadCells.size() > 512u) {
      const auto dims = c.world.dimensions;
      auto keepEnd = std::remove_if(
          ws.vineEntangleHeadCells.begin(), ws.vineEntangleHeadCells.end(),
          [&](const m::Cell &vc) {
            if (vc.x < 0 || vc.x >= dims.x || vc.y < 0 || vc.y >= dims.y ||
                vc.z < 0 || vc.z >= dims.z)
              return true;
            const std::size_t cIdx =
                (std::size_t(vc.z) * std::size_t(dims.y) + std::size_t(vc.y)) *
                    std::size_t(dims.x) +
                std::size_t(vc.x);
            if (cIdx >= c.native.cells.size())
              return true;
            const std::uint16_t k = c.native.cells[cIdx].kind;
            return k < 0x75u || k > 0x89u;
          });
      ws.vineEntangleHeadCells.erase(keepEnd, ws.vineEntangleHeadCells.end());
      if (ws.vineEntangleHeadCells.size() > 4096u) {
        const std::size_t excess = ws.vineEntangleHeadCells.size() - 4096u;
        ws.vineEntangleHeadCells.erase(
            ws.vineEntangleHeadCells.begin(),
            ws.vineEntangleHeadCells.begin() + static_cast<std::ptrdiff_t>(excess));
      }
    }
    if (ws.blastPoolLeases.size() > 256u) {
      const std::size_t excess = ws.blastPoolLeases.size() - 256u;
      ws.blastPoolLeases.erase(
          ws.blastPoolLeases.begin(),
          ws.blastPoolLeases.begin() + static_cast<std::ptrdiff_t>(excess));
    }
    for (auto &lease : ws.blastPoolLeases) {
      if (lease.freedFireOrds.size() > 1024u)
        lease.freedFireOrds.resize(1024u);
    }
    if (ws.holyWaterNodes.size() > 16384u)
      ws.holyWaterNodes.resize(16384u);
    if (ws.disenchantNodes.size() > 16384u)
      ws.disenchantNodes.resize(16384u);
  }
}

void advancePreCreatureWizardEffects(cs::Continuation &c, const Profile &profile,
                                     m::OwnedCreatureCommands &commands,
                                     const cs::NativeConsequences &fx) {
  if (!c.native.wizards || !c.native.wizards->economy.originalRules)
    return;
  auto &s = *c.native.wizards;
  for (auto &e : s.effects) {
    if (!e.active || !e.extended)
      continue;
    const auto &desc = pe32SpellDescriptor(e.spell);
    if (desc.kind != Pe32SpellHandlerKind::levitate)
      continue;
    auto &ex = *e.extended;
    if (!ex.resolved) {
      // Exact Chaos.exe 0x0050a3af: wait until ET 11 has delivered StartLevitate
      // (appliedCount == 1, post-creature in tickTargetedExtendedEffect), then tick
      // the +0x7cc platform animation pre-creature before Creature::Update.
      if (ex.appliedCount == 0u)
        continue;
      if (ex.pulseCounter > 0u) {
        --ex.pulseCounter;
      } else {
        applyTargetedStatus(c, profile, commands, fx, s, e.spell, ex);
      }
    }
    if (ex.remainingTicks <= 1u) {
      e.active = false;
      e.extended.reset();
    } else {
      --ex.remainingTicks;
    }
  }
}

void advancePendingWizardCasts(
    cs::Continuation &c, const Profile &profile,
    const std::function<void(unsigned actor, unsigned spell, unsigned target,
                             m::Cell aim)> &commitCast) {
  (void)profile;
  for (unsigned ci = 0; ci < c.native.wizards->controllers.size(); ++ci) {
    auto &s = *c.native.wizards;
    auto &ctrl = s.controllers[ci];
    if (!ctrl.pendingCast)
      continue;
    auto pc = *ctrl.pendingCast;
    const unsigned actorId = ctrl.actor;
    const auto &caster = c.world.creatures.at(actorId);
    const bool stoppingToCast =
        caster.ai.motion && caster.ai.pending == 1u;
    bool interrupted = false;
    if (!living(caster) || caster.ai.behavior == 8 ||
        (caster.ai.behavior == 2 && !stoppingToCast) ||
        (caster.ai.motion && !stoppingToCast) ||
        caster.block7c || caster.blockDE3 ||
        caster.block71c || caster.block723 ||
        caster.ai.health < pc.casterHealthAtStart) {
      interrupted = true;
    }
    if (!interrupted && pc.targetIsActor &&
        (pc.target >= c.world.creatures.size() ||
         !living(c.world.creatures.at(pc.target)))) {
      interrupted = true;
    }
    if (interrupted) {
      ctrl.pendingCast.reset();
      increment(s.interruptions);
      continue;
    }
    if (ctrl.pendingCast->remainingTicks > 1) {
      --ctrl.pendingCast->remainingTicks;
      continue;
    }
    if (stoppingToCast) {
      // Wait for the wizard's already-cancelling micro-step to settle before releasing.
      continue;
    }
    ctrl.pendingCast.reset();
    commitCast(actorId, pc.spell, pc.target, pc.aim);
  }
}

bool spellIsHostileActorTarget(unsigned spell) {
  const auto cat = pe32SpellDescriptor(spell).category;
  return cat == cs::NativeSpellCategory::enemyDebuff ||
         cat == cs::NativeSpellCategory::projectile ||
         cat == cs::NativeSpellCategory::lightning;
}

bool spellIsFriendlyActorTarget(unsigned spell) {
  const auto &desc = pe32SpellDescriptor(spell);
  return desc.category == cs::NativeSpellCategory::allyBuff ||
         desc.category == cs::NativeSpellCategory::sacrifice ||
         desc.kind == Pe32SpellHandlerKind::illusion;
}

bool isActorInsideHostileHazard(const cs::Continuation &c, unsigned actor,
                                m::Cell pos) {
  if (!c.native.wizards)
    return false;
  const int owner = c.world.creatures.at(actor).ai.owner;
  for (const auto &e : c.native.wizards->effects) {
    if (!e.active || !e.extended)
      continue;
    const auto &ex = *e.extended;
    if (isAllied(c, owner, int(ex.owner)))
      continue;
    if (ex.kind == cs::NativeExtendedEffectKind::bombardment ||
        (ex.kind == cs::NativeExtendedEffectKind::persistentZone &&
         e.spell != 62u && e.spell != 89u && e.spell != 69u &&
         e.spell != 70u && e.spell != 77u)) {
      if (withinRadius(pos, ex.aim, ex.radius, c.world.dimensions))
        return true;
    }
  }
  return false;
}

} // namespace mnm::encounter
