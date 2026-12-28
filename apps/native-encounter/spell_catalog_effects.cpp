#include "spell_catalog_internal.hpp"
#include "../../game/simulation/pe32_spell_cast_rules.hpp"
#include "../../game/simulation/pe32_spell_mechanics.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../../reconstruction/creature-ai/ownership_helpers.hpp"
#include <algorithm>
#include <cmath>

namespace mnm::encounter::spell_detail {
namespace {

using MissingTargetRefundFn = unsigned (*)(const cs::Continuation &, unsigned spell,
                                           int manaCost, bool wizCaster);

unsigned refundLevitateMissing(const cs::Continuation &, unsigned, int manaCost,
                               bool wizCaster) {
  return game::pe32EvaluateLevitateCast({}, manaCost, wizCaster).manaRefundFp8;
}

unsigned refundLureMissing(const cs::Continuation &, unsigned, int manaCost,
                           bool wizCaster) {
  return game::pe32EvaluateLureCast(false, 200, manaCost, wizCaster).manaRefundFp8;
}

unsigned refundLucifersMissing(const cs::Continuation &c, unsigned, int manaCost,
                               bool wizCaster) {
  return game::pe32EvaluateLucifersFarewellArm(
             false, false, 0, c.native.tick, 1, manaCost, wizCaster)
      .manaRefundFp8;
}

unsigned refundWizardEquipMissing(const cs::Continuation &, unsigned spell,
                                  int manaCost, bool wizCaster) {
  const auto eqMode = game::pe32WizardEquipModeForSpell(spell);
  return game::pe32EvaluateWizardEquip(
             eqMode, false, false, game::Pe32WizardEquipMode::none, manaCost, wizCaster)
      .manaRefundFp8;
}

unsigned refundEarthbindMissing(const cs::Continuation &, unsigned, int manaCost,
                                bool wizCaster) {
  return wizCaster ? game::pe32ManaRefundFp8(manaCost) : 0u;
}

const std::array<MissingTargetRefundFn, kHandlerKindCount> &
missingTargetRefundTable() {
  static const auto table = [] {
    std::array<MissingTargetRefundFn, kHandlerKindCount> t{};
    t[kindIdx(Pe32SpellHandlerKind::earthbind)] = &refundEarthbindMissing;
    t[kindIdx(Pe32SpellHandlerKind::gorgonStare)] = &refundEarthbindMissing;
    t[kindIdx(Pe32SpellHandlerKind::subversion)] = &refundEarthbindMissing;
    t[kindIdx(Pe32SpellHandlerKind::hypnoticGaze)] = &refundEarthbindMissing;
    t[kindIdx(Pe32SpellHandlerKind::ironSkin)] = &refundEarthbindMissing;
    t[kindIdx(Pe32SpellHandlerKind::haste)] = &refundEarthbindMissing;
    t[kindIdx(Pe32SpellHandlerKind::sloth)] = &refundEarthbindMissing;
    t[kindIdx(Pe32SpellHandlerKind::invisibility)] = &refundEarthbindMissing;
    t[kindIdx(Pe32SpellHandlerKind::levitate)] = &refundLevitateMissing;
    t[kindIdx(Pe32SpellHandlerKind::lure)] = &refundLureMissing;
    t[kindIdx(Pe32SpellHandlerKind::lucifersFarewell)] = &refundLucifersMissing;
    t[kindIdx(Pe32SpellHandlerKind::excalibur)] = &refundWizardEquipMissing;
    t[kindIdx(Pe32SpellHandlerKind::scythianBow)] = &refundWizardEquipMissing;
    t[kindIdx(Pe32SpellHandlerKind::ornithopter)] = &refundWizardEquipMissing;
    t[kindIdx(Pe32SpellHandlerKind::unsummon)] = &refundEarthbindMissing;
    return t;
  }();
  return table;
}

// 2. Targeted buff / debuff / sacrifice dispatch (replaces switch(spell) in applyTargetedStatus)
struct TargetedApplyContext {
  cs::Continuation &c;
  const Profile &profile;
  m::OwnedCreatureCommands &commands;
  const cs::NativeConsequences &fx;
  cs::NativeWizardState &s;
  const Pe32SpellDescriptor &desc;
  const cs::NativeWizardSpell &sp;
  const cs::NativeSpellMetadata &meta;
  cs::NativeExtendedEffect &ex;
  m::AutonomousCreature &target;
  r::combat::CreatureMaintenance &maint;
  r::combat::CreatureExecution &exec;
  unsigned dur;
  int manaCost;
  bool wizCaster;

  bool passesPe32Resist() const {
    if (!s.economy.originalRules || (!meta.checkMR && !meta.checkIT && !meta.checkBR))
      return true;
    const unsigned str = unsigned(std::max(1, meta.strength > 0 ? meta.strength : 10));
    const unsigned targetMr = targetMagicResistFor(c, profile, ex.target);
    return game::pe32SpellLandsFromPrng(m::nextRandom(s.random), str, targetMr,
                                        meta.checkMR, meta.checkIT, meta.checkBR);
  }
};

// Returns false if the handler rejected the target (refunded mana and should not increment appliedCount).
using TargetedApplyFn = bool (*)(TargetedApplyContext &ctx);

bool handleIronSkin(TargetedApplyContext &ctx) {
  ctx.exec.mitigation90 =
      ctx.sp.duration > 0 ? unsigned(ctx.sp.duration) : ctx.desc.defaultDuration;
  ctx.exec.dirtyValue = 1;
  // Exact Chaos.exe 0x0048d848: Iron Skin delivery plays 714 at target.
  recordSimulationCue(
      ctx.c, {0u, ctx.c.native.tick, SimulationCueKind::effectCue, 714u,
              ctx.ex.target, 74u, ctx.target.ai.position});
  return true;
}

bool handleHaste(TargetedApplyContext &ctx) {
  // Exact Chaos.exe 0x0048c5ea -> 0x0051fb10: Haste is creature+0x778, clears Sloth (+0x77c).
  ctx.maint.status778 =
      ctx.sp.duration > 0 ? unsigned(ctx.sp.duration) : ctx.desc.defaultDuration;
  ctx.maint.status77c = 0;
  ctx.exec.dirtyValue = 1;
  // Exact Chaos.exe 0x0048c66c: Haste delivery plays 718 at target.
  recordSimulationCue(
      ctx.c, {0u, ctx.c.native.tick, SimulationCueKind::effectCue, 718u,
              ctx.ex.target, 82u, ctx.target.ai.position});
  return true;
}

bool handleSlothTarget(TargetedApplyContext &ctx) {
  if (!ctx.passesPe32Resist())
    return true;
  // Exact Chaos.exe 0x0051fb30 / 0x0052a2b3: Sloth is creature+0x77c, clears Haste (+0x778).
  ctx.maint.status77c = ctx.dur;
  ctx.maint.status778 = 0;
  ctx.exec.dirtyValue = 1;
  recordSimulationCue(
      ctx.c, {0u, ctx.c.native.tick, SimulationCueKind::effectCue, 729u,
              ctx.ex.target, 68u, ctx.target.ai.position});
  return true;
}

bool handleWizardEquip(TargetedApplyContext &ctx) {
  const auto reqMode = game::pe32WizardEquipModeForSpell(ctx.desc.spellId);
  const auto curMode =
      activeEquipModeFor(ctx.c, ctx.profile, ctx.target, ctx.exec, ctx.maint, reqMode);
  const auto eq = game::pe32EvaluateWizardEquip(
      reqMode, living(ctx.target), targetCanFly(ctx.profile, ctx.target),
      curMode, ctx.manaCost, ctx.wizCaster);
  if (!eq.equipped) {
    if (eq.manaRefundFp8 > 0)
      addWizardMana(ctx.s, ctx.ex.source, eq.manaRefundFp8);
    return false;
  }
  // Exact Chaos.exe 0x0051ff00..0x00520010 (Creature::EquipWizardMode):
  // Wizard equipment modes 1 (Excalibur), 2 (Scythian Bow), and 3 (Ornithopter)
  // are mutually exclusive. Tearing down a prior mode clears its active state
  // and destroys its hovering effect (e.g. ET 51/52 Scythian Bow & draw-delayed
  // SPELL_98 arrow) before equipping the new mode.
  if (reqMode != game::Pe32WizardEquipMode::excalibur &&
      ctx.target.animationKind == 1u) {
    ctx.maint.status821 = 0u;
    ctx.target.animationKind = 0u;
  }
  if (reqMode != game::Pe32WizardEquipMode::scythianBow &&
      ctx.target.animationKind == 2u) {
    if (!hasActiveArtifactEffect(ctx.c, ctx.target.ai.slot, 21u))
      ctx.maint.status8c5 = 0u;
    if (!ctx.target.ai.ranged)
      ctx.target.rangedDistance = 0u;
    ctx.target.animationKind = 0u;
    clearActiveTargetedSpellEffects(ctx.c, ctx.target.ai.slot, 78u);
    for (auto &pr : ctx.c.native.projectiles) {
      if (pr.active && pr.spell == game::kPe32ScythianBowArrowSpellId &&
          pr.attacker == ctx.target.ai.slot &&
          pr.placement.parameters[62] > 0u) {
        pr.active = false;
      }
    }
  }
  // Exact Chaos.exe 0x0051ff37..0x00520010: tearing down prior Ornithopter (mode 3)
  // clears flight capability (+0x104=0) and fuel (+0x809=0), and drops if airborne.
  if (reqMode != game::Pe32WizardEquipMode::ornithopter &&
      (ctx.target.animationKind == 3u || ctx.maint.flight809 > 0u)) {
    const bool nativeFlyer =
        ctx.target.ai.type < ctx.profile.native.types.size() &&
        ctx.profile.native.types[ctx.target.ai.type].canFly;
    if (!nativeFlyer)
      ctx.target.flag104 = 0u;
    ctx.maint.flight809 = 0u;
    if (ctx.target.animationKind == 3u)
      ctx.target.animationKind = 0u;
    clearActiveTargetedSpellEffects(ctx.c, ctx.target.ai.slot, 84u);
    if (ctx.target.ai.flying != 0u && ctx.s.economy.originalRules) {
      if (ctx.target.ai.type == 27u) {
        ctx.commands.reset(ctx.target);
      } else {
        ctx.c.movement.at(ctx.target.ai.slot).landingKind =
            unsigned(std::max(0, ctx.target.ai.position.z));
        ctx.target.ai.marker = 0u;
        ctx.target.blockDE3 = 0u;
        ctx.exec.block962 = 0u;
        ctx.exec.block963 = 0u;
        ctx.target.ai.readiness = 0u;
        ctx.commands.transition(ctx.target, 16u);
      }
    }
  }
  switch (reqMode) {
  case game::Pe32WizardEquipMode::excalibur: {
    const unsigned baseCombat = m::isWizardKind(ctx.target.ai.kind)
                                    ? ctx.profile.wizardBaseCombatRating(ctx.target.ai.slot)
                                    : 0u;
    const int bonus = ctx.meta.damage > 0 ? ctx.meta.damage : ctx.desc.defaultDamage;
    // Exact Chaos.exe 0x0051ff00(1): Excalibur equips melee overlay animationKind = 1
    // (event 2 deals SPELL[83].Damage = 15 via 0x0050e855) without mutating valueScale8ed (+0x8ed),
    // and immediately binds/starts [ANI_36] (regularOverlayAsset, regularOverlayOffset + facing)
    // on the creature's overlay channel (+0x7d5).
    ctx.target.animationKind = 1u;
    if (ctx.s.economy.originalRules &&
        ctx.target.ai.slot < ctx.c.native.animation.size() &&
        ctx.target.ai.type < ctx.profile.native.types.size()) {
      const auto &nt = ctx.profile.native.types[ctx.target.ai.type];
      const unsigned asset = nt.regularOverlayAsset;
      const unsigned seq = nt.regularOverlayOffset + (ctx.exec.animationFacing & 7u);
      if (asset < ctx.profile.native.animation.size()) {
        const auto &ani = ctx.profile.native.animation[asset];
        if (seq + 1u < ani.starts.size() &&
            ani.starts[seq] < ani.starts[seq + 1u] &&
            ani.starts[seq + 1u] <= ani.records.size()) {
          std::vector<assets::AnimationRecord> recs(
              ani.records.begin() + ani.starts[seq],
              ani.records.begin() + ani.starts[seq + 1u]);
          r::NoCdAnimationController player(std::move(recs));
          player.start(false);
          ctx.c.native.animation[ctx.target.ai.slot].overlay = {
              asset, seq, true, player.state()};
        }
      }
    }
    if (!ctx.s.economy.originalRules)
      ctx.exec.valueScale8ed = baseCombat + unsigned(std::max(1, bonus));
    ctx.maint.status821 = ctx.dur;
    break;
  }
  case game::Pe32WizardEquipMode::scythianBow:
    // Exact Chaos.exe 0x00491c76 & 0x00498c69: Scythian Bow turret uses SPELL[78].Damage (9)
    // as tile range and performs its first 0x00491b30 target scan on the next tick (t+1).
    ctx.target.rangedDistance =
        unsigned(std::max(1, ctx.meta.damage > 0 ? ctx.meta.damage
                                                 : game::kPe32ScythianBowDefaultRangeTiles));
    ctx.maint.status8c5 = std::max(ctx.desc.defaultDuration, ctx.dur);
    ctx.exec.rangedDeadline =
        ctx.s.economy.originalRules ? (ctx.c.native.tick + 1u) : 0u;
    ctx.target.animationKind = 2u;
    // Exact Chaos.exe ET 52 (Scythian Bow hovering turret): keep the effect slot
    // occupied for the duration of the equip so later casts follow exact slot reuse order.
    if (ctx.s.economy.originalRules)
      ctx.ex.remainingTicks = std::max(ctx.ex.remainingTicks, ctx.maint.status8c5);
    break;
  case game::Pe32WizardEquipMode::ornithopter:
    // Exact Chaos.exe 0x00520067..0x005200d6 (Creature::EquipWizardMode mode 3):
    // unconditionally grant flight capability (+0x104 = 1), set equip mode
    // (+0x7cd = 3), and initialize Ornithopter flight fuel (+0x809 = SPELL[84].Duration).
    // Does NOT grant fire immunity (+0x8c9).
    ctx.target.flag104 = 1u;
    ctx.target.animationKind = 3u;
    ctx.maint.flight110 = 0;
    ctx.maint.flight809 = ctx.dur;
    // Exact Chaos.exe 0x0048e3c5..0x0048e3d0 -> 0x0048ce8d -> 0x004943f0:
    // Ornithopter (mode 3) passes NULL effectPtr to Creature::EquipWizardMode
    // and destroys ET 30 immediately upon equipping (unlike Scythian Bow ET 52).
    break;
  case game::Pe32WizardEquipMode::none:
    break;
  }
  ctx.exec.dirtyValue = 1;
  // Exact Chaos.exe 0x0048e2e7 (Excalibur 748) / 0x0048e496 (Scythian Bow 751);
  // Ornithopter returns eq.soundId == 0.
  if (eq.soundId > 0u) {
    recordSimulationCue(
        ctx.c, {0u, ctx.c.native.tick, SimulationCueKind::effectCue,
                eq.soundId, ctx.ex.target, ctx.desc.spellId, ctx.target.ai.position});
  }
  return true;
}

bool handleInvisibility(TargetedApplyContext &ctx) {
  if (!game::pe32CanApplyInvisibility(ctx.maint.lifespan > 0))
    return true;
  ctx.target.specialVision =
      ctx.sp.duration > 0 ? unsigned(ctx.sp.duration) : ctx.desc.defaultDuration;
  ctx.exec.dirtyValue = 1;
  // Exact Chaos.exe 0x0048b716: Invisibility delivery plays 712 at target.
  recordSimulationCue(
      ctx.c, {0u, ctx.c.native.tick, SimulationCueKind::effectCue, 712u,
              ctx.ex.target, 85u, ctx.target.ai.position});
  return true;
}

bool handleEarthbind(TargetedApplyContext &ctx) {
  // Exact Chaos.exe 0x0048b722 -> 0x00520fe0 (Creature::Earthbind):
  // Zero PRNG roll, zero direct damage; sets flight110 = SPELL[44].Duration / target.MR,
  // clears flag104 = 0, and if currently airborne (ai.flying != 0), keeps ai.flying = 1
  // and transitions into forced-fall behavior 16 (action 24) (or resets Hermes species 27),
  // disengaging active melee first.
  if (living(ctx.target)) {
    const int mr = targetMagicResist(ctx.c, ctx.profile, ctx.target);
    const unsigned ebFrames = game::pe32EarthbindDurationFrames(
        ctx.sp.duration > 0 ? ctx.sp.duration : int(ctx.desc.defaultDuration), mr);
    const bool prevEarthbound = (ctx.maint.flight110 > 0u);
    const bool hadOrnithopter =
        (ctx.target.animationKind == 3u || ctx.maint.flight809 > 0u);
    ctx.maint.flight110 = std::max(1u, ebFrames);
    if (ctx.s.economy.originalRules && !prevEarthbound) {
      // Exact Chaos.exe 0x0048b858..0x0048b8a3: if target was not already
      // earthbound, ET 74 sets +0x1da = 1 and holds its EffectManager slot
      // until target->flight110 == 0 or target dies (0x00499a8c..0x00499ac6).
      ctx.ex.hopsRemaining = 0x4au;
    }
    ctx.target.flag104 = 0;
    ctx.maint.flight809 = 0;
    ctx.maint.status819 = 0;
    if (hadOrnithopter) {
      if (ctx.target.animationKind == 3u)
        ctx.target.animationKind = 0u;
      clearActiveTargetedSpellEffects(ctx.c, ctx.target.ai.slot, 84u);
    }
    if (ctx.s.economy.originalRules && ctx.target.ai.flying != 0u) {
      if (ctx.target.ai.type == 27u) {
        ctx.commands.reset(ctx.target);
      } else {
        ctx.c.movement.at(ctx.target.ai.slot).landingKind =
            unsigned(std::max(0, ctx.target.ai.position.z));
        ctx.target.ai.marker = 0u;
        ctx.target.blockDE3 = 0u;
        ctx.exec.block962 = 0u;
        ctx.exec.block963 = 0u;
        ctx.target.ai.readiness = 0u;
        if (ctx.target.ai.engaged) {
          const int oppSlot =
              ctx.target.ai.action == 10u ? ctx.target.ai.target
                                          : ctx.target.alternateTarget;
          ctx.target.ai.engaged = 0u;
          if (oppSlot >= 0 && unsigned(oppSlot) < ctx.c.world.creatures.size()) {
            auto &opp = ctx.c.world.creatures[unsigned(oppSlot)];
            if (opp.ai.incoming > 0u)
              --opp.ai.incoming;
          }
        }
        ctx.commands.transition(ctx.target, 16u);
      }
    } else {
      ctx.target.ai.flying = 0;
    }
    ctx.exec.dirtyValue = 1;
    // Exact Chaos.exe 0x0048b8a3: Earthbind delivery plays 0x2de (734) at target.
    recordSimulationCue(
        ctx.c, {0u, ctx.c.native.tick, SimulationCueKind::effectCue,
                game::kPe32SoundEarthbind, ctx.ex.target, 44u,
                ctx.target.ai.position});
  }
  return true;
}

bool handleGorgonStare(TargetedApplyContext &ctx) {
  // Exact Chaos.exe 0x0048c49a -> EffectType 0x43 (0x00499680..0x00499708) ->
  // Creature::Stun(SPELL[46].Duration / target.MR, mode=1, force=0) (0x0050d060):
  // Zero PRNG draws; enters stun behavior 8 / action 14 without touching status8cd.
  if (!m::isWizardKind(ctx.target.ai.kind) && living(ctx.target)) {
    const unsigned mr = unsigned(std::max(1, targetMagicResist(ctx.c, ctx.profile, ctx.target)));
    const unsigned rawDur =
        ctx.sp.duration > 0 ? unsigned(ctx.sp.duration) : ctx.desc.defaultDuration;
    const unsigned stunDur = std::max(1u, rawDur / mr);
    if (ctx.fx.callbacks.stun)
      ctx.fx.callbacks.stun(ctx.target, stunDur, 1u);
    ctx.exec.dirtyValue = 1;
    // Exact Chaos.exe 0x0049972e: Gorgon Stare petrify trigger plays 735 at target.
    recordSimulationCue(
        ctx.c, {0u, ctx.c.native.tick, SimulationCueKind::effectCue, 735u,
                ctx.ex.target, 46u, ctx.target.ai.position});
  }
  return true;
}

bool handleLevitate(TargetedApplyContext &ctx) {
  // Exact Chaos.exe 0x0048bd56..0x0048bd8b -> 0x00520c70: under originalRules,
  // Levitate (SPELL_80) applies to wizards as well as creatures (e.g. Celtic 6 traps).
  const bool targetEligible =
      living(ctx.target) &&
      (ctx.s.economy.originalRules || !m::isWizardKind(ctx.target.ai.kind));
  if (ctx.s.economy.originalRules && targetEligible &&
      ctx.maint.status819 > 0u && ctx.maint.flight110 == 0u &&
      ctx.target.block723 == 0u && ctx.maint.status114 == 0u &&
      ctx.maint.status8cd == 0) {
    // Exact Chaos.exe 0x0048bd8b -> 0x00522883..0x0052290a + 0x0048bda2:
    // Re-casting Levitate (SPELL_80) on an already-levitating target (+0x798 != 0)
    // skips the 13-tick platform warmup, overwrites status819 = SPELL[80].Duration /
    // Creature+0x84 (magicResist), and plays 716 (0x2cc) immediately.
    const unsigned baseDur =
        ctx.sp.duration > 0 ? unsigned(ctx.sp.duration) : ctx.desc.defaultDuration;
    const unsigned mr =
        unsigned(std::max(1, targetMagicResist(ctx.c, ctx.profile, ctx.target)));
    ctx.maint.status819 = baseDur / mr;
    ctx.exec.dirtyValue = 1;
    recordSimulationCue(
        ctx.c, {0u, ctx.c.native.tick, SimulationCueKind::effectCue, 716u,
                ctx.ex.target, 80u, ctx.target.ai.position});
    return true;
  }
  const bool postWarmupNaturalFlyer =
      ctx.s.economy.originalRules && ctx.ex.appliedCount > 0u &&
      targetCanFly(ctx.profile, ctx.target);
  const game::Pe32LevitateTargetState levState{
      targetEligible,
      ctx.maint.status819 > 0 ||
          (ctx.s.economy.originalRules
               ? (ctx.maint.flight110 != 0)
               : (ctx.target.ai.flying != 0 ||
                  (!postWarmupNaturalFlyer && ctx.target.flag104 != 0))),
      ctx.target.block723 != 0 || ctx.maint.status114 != 0 || ctx.maint.status8cd != 0,
      ctx.maint.status819 > 0,
  };
  const auto lev = game::pe32EvaluateLevitateCast(levState, ctx.manaCost, ctx.wizCaster);
  if (!lev.applied) {
    // Exact Chaos.exe 0x0048bd56 vs 0x0050a3af:
    // - If Levitate fails on ET 11 arrival (appliedCount == 0, e.g. target dead/flying/
    //   stoned), refund mana and emit kPe32SoundSpellFail (1011).
    // - If target died AFTER arming the 13-tick platform warmup (appliedCount > 0),
    //   0x0050a3af aborts silently with no mana refund.
    const bool postWarmupAbort = ctx.s.economy.originalRules && ctx.ex.appliedCount > 0u;
    if (!postWarmupAbort) {
      if (lev.manaRefundFp8 > 0)
        addWizardMana(ctx.s, ctx.ex.source, lev.manaRefundFp8);
      if (ctx.s.economy.originalRules) {
        recordSimulationCue(
            ctx.c, {0u, ctx.c.native.tick, SimulationCueKind::effectCue,
                    game::kPe32SoundSpellFail, ctx.ex.target, 80u,
                    ctx.target.ai.position});
      }
    }
    return false;
  }
  if (ctx.s.economy.originalRules) {
    // Exact Chaos.exe 0x0050a4e1 -> 0x00520c70 (Creature::ActivateLevitate):
    // Set airborne (+0x104 = 1), duration = SPELL[80].Duration / max(1, creature.weight)
    // (+1 because maintainCreature decrements status819 later on this same tick),
    // find highest legal stand cell at (x, y, z + Data1) down to z, and issue MoveTo.
    unsigned weight = 1u;
    if (const auto spIt = ctx.profile.dynamicSpecies.find(ctx.target.ai.type);
        spIt != ctx.profile.dynamicSpecies.end() && spIt->second.weight > 0u) {
      weight = spIt->second.weight;
    } else if (ctx.target.ai.type < ctx.profile.native.types.size() &&
               ctx.profile.native.types[ctx.target.ai.type].weight > 0u) {
      weight = ctx.profile.native.types[ctx.target.ai.type].weight;
    }
    const unsigned baseDur =
        ctx.sp.duration > 0 ? unsigned(ctx.sp.duration) : ctx.desc.defaultDuration;
    ctx.target.blockDE3 = 0u;
    ctx.maint.status114 = 0u;
    ctx.target.flag104 = 1u;
    const auto dims = ctx.c.world.dimensions;
    const m::Cell pos = ctx.target.ai.position;
    int liftDelta =
        spellData1(ctx.profile, 80u, ctx.desc.defaultData1 > 0 ? ctx.desc.defaultData1 : 3);
    if (ctx.target.movementKind == 3u || targetCanFly(ctx.profile, ctx.target)) {
      // Exact Chaos.exe 0x00520cf0..0x00520d82 -> 0x00514630: natural flyers
      // (movementKind == 3, e.g. Griffin) lift to groundZ + species->FlyingHeight
      // (+0x40) rather than pos.z + SPELL[80].Data1.
      const auto spIt = ctx.profile.dynamicSpecies.find(ctx.target.ai.type);
      if (spIt != ctx.profile.dynamicSpecies.end() && spIt->second.flyingHeight > 0u)
        liftDelta = int(spIt->second.flyingHeight);
    }
    const int topZ = std::min(dims.z - 1, pos.z + std::max(1, liftDelta));
    // Exact Chaos.exe 0x00520d2e..0x00520df5: resolve (pos.x, pos.y, topZ) via
    // Map::FindNearestValidPlacement (0x004f5230) with flag104=1 already set.
    const std::optional<m::Cell> liftDest = resolvePe32NearestStand(
        ctx.c, ctx.profile, ctx.target.ai.slot, m::Cell{pos.x, pos.y, topZ}, false);
    // Exact Chaos.exe 0x00520e38 -> 0x00520e58: issue MoveTo BEFORE setting
    // status819 (+0x798) so formActive/isLevitateBlocked does not reject the lift order!
    if (liftDest && !(*liftDest == pos))
      ctx.commands.move(ctx.target, *liftDest);
    ctx.maint.status819 = std::max(1u, baseDur / weight) + 1u;
    ctx.exec.dirtyValue = 1;
    return true;
  }
  ctx.commands.reset(ctx.target);
  ctx.maint.status819 = std::min(ctx.dur, ctx.desc.defaultDuration);
  ctx.target.block723 = 1;
  ctx.exec.dirtyValue = 1;
  if (lev.soundId > 0u) {
    recordSimulationCue(
        ctx.c, {0u, ctx.c.native.tick, SimulationCueKind::effectCue,
                lev.soundId, ctx.ex.target, 80u, ctx.target.ai.position});
  }
  return true;
}

void recordPe32SpellFriendlyBetrayal(cs::Continuation &c,
                                     const Profile &profile,
                                     cs::NativeWizardState &s,
                                     unsigned attackerOwner, int victimOwnerRaw,
                                     unsigned amount) {
  // Exact Chaos.exe 0x004656c0 (Army::RecordDamage): called with 100 (0x64) by
  // SPELL_50 Lure (0x0048d11d) and SPELL_54 Subversion (0x0048c07e).
  if (!s.economy.originalRules || victimOwnerRaw < 0)
    return;
  const unsigned victimOwner = unsigned(victimOwnerRaw);
  const bool teamLocked =
      attackerOwner < profile.wizardTeams.size() &&
      victimOwner < profile.wizardTeams.size() &&
      profile.wizardTeams[attackerOwner] == profile.wizardTeams[victimOwner];
  if (teamLocked || attackerOwner >= 8u || victimOwner >= 8u ||
      attackerOwner == victimOwner ||
      c.world.relation[attackerOwner][victimOwner] == 0) {
    return;
  }
  auto &accum = s.friendlyDamage[attackerOwner][victimOwner];
  accum += amount;
  if (accum >= 100u) {
    c.world.relation[attackerOwner][victimOwner] = 0;
    c.world.relation[victimOwner][attackerOwner] = 0;
  }
}

bool handleLure(TargetedApplyContext &ctx) {
  const bool validLureTarget = living(ctx.target) && !m::isWizardKind(ctx.target.ai.kind);
  const auto lure = game::pe32EvaluateLureCast(
      validLureTarget,
      ctx.sp.duration > 0 ? ctx.sp.duration : int(ctx.desc.defaultDuration),
      ctx.manaCost, ctx.wizCaster);
  if (!lure.applied) {
    if (lure.manaRefundFp8 > 0)
      addWizardMana(ctx.s, ctx.ex.source, lure.manaRefundFp8);
    return false;
  }
  ctx.maint.status780 = std::max(1u, lure.lureTimerFrames);
  ctx.maint.statusEffect = 50u;
  // Exact Chaos.exe 0x0048d143: Lure delivery plays 0x2da (730) at target.
  if (lure.soundId > 0u) {
    recordSimulationCue(
        ctx.c, {0u, ctx.c.native.tick, SimulationCueKind::effectCue,
                lure.soundId, ctx.ex.target, 50u, ctx.target.ai.position});
  }
  recordPe32SpellFriendlyBetrayal(ctx.c, ctx.profile, ctx.s, ctx.ex.owner,
                                  ctx.target.ai.owner, 100u);
  if (!ctx.s.economy.originalRules) {
    const m::Cell casterPos = ctx.c.world.creatures.at(ctx.ex.source).ai.position;
    cs::NativeCreatureGeometry geometry(ctx.c, ctx.profile.native);
    if (auto stand = findLegalStandNear(geometry, ctx.target, casterPos,
                                        ctx.c.world.dimensions, 4,
                                        ctx.profile.navigationSeal.empty()))
      ctx.commands.move(ctx.target, *stand);
  }
  return true;
}

bool handleHypnoticGaze(TargetedApplyContext &ctx) {
  if (!m::isWizardKind(ctx.target.ai.kind) && ctx.passesPe32Resist()) {
    ctx.maint.status780 = std::min(ctx.dur, 200u);
    const m::Cell casterPos = ctx.c.world.creatures.at(ctx.ex.source).ai.position;
    cs::NativeCreatureGeometry geometry(ctx.c, ctx.profile.native);
    if (auto stand = findLegalStandNear(geometry, ctx.target, casterPos,
                                        ctx.c.world.dimensions, 4,
                                        ctx.profile.navigationSeal.empty()))
      ctx.commands.move(ctx.target, *stand);
  }
  return true;
}

bool handleSubversion(TargetedApplyContext &ctx) {
  if (!m::isWizardKind(ctx.target.ai.kind) &&
      (ctx.s.economy.originalRules || ctx.target.ai.owner != int(ctx.ex.owner))) {
    const int mr = targetMagicResist(ctx.c, ctx.profile, ctx.target);
    const int str = ctx.meta.strength > 0 ? ctx.meta.strength : ctx.desc.defaultStrength;
    // Exact Chaos.exe 0x0048bfa1: draws from world simulation PRNG (0x006e1ac8 = c.native.random).
    const auto sub = game::pe32EvaluateSubversionCast(
        m::nextRandom(ctx.c.native.random), str, int(ctx.target.ai.type), mr, ctx.meta.checkMR);
    if (sub.succeeded) {
      recordPe32SpellFriendlyBetrayal(ctx.c, ctx.profile, ctx.s, ctx.ex.owner,
                                      ctx.target.ai.owner, 100u);
      // Exact Chaos.exe 0x0051ec88 (Creature::ChangeOwner): early-return when
      // newOwner == current owner (no behavior reset, peer reset, or visibility wipe).
      // Preserve stunned/petrified behavior (8) on owner change (0x005074f0), and
      // only reset peers actively engaged with the charmed creature (behaviors 3/9/10/11).
      if (!ctx.s.economy.originalRules || ctx.target.ai.owner != int(ctx.ex.owner)) {
        ctx.target.ai.owner = int(ctx.ex.owner);
        if (!ctx.s.economy.originalRules || ctx.target.ai.behavior != 8u)
          ctx.commands.reset(ctx.target);
        for (auto &peer : ctx.c.world.creatures) {
          const unsigned pb = peer.ai.behavior;
          const bool activeEngaged =
              !ctx.s.economy.originalRules ||
              (pb == 3u || pb == 9u || pb == 10u || pb == 11u);
          if (peer.ai.active && peer.ai.target == int(ctx.ex.target) &&
              activeEngaged && isAllied(ctx.c, peer.ai.owner, ctx.target.ai.owner))
            ctx.commands.reset(peer);
        }
        if (ctx.c.native.ownerVisibility) {
          const auto &sharing = ctx.c.native.ownerVisibility->sharing;
          for (unsigned obs = 0; obs < 8; ++obs)
            ctx.target.ai.visible[obs] =
                (obs == ctx.ex.owner ||
                 (ctx.c.world.relation[ctx.ex.owner][obs] && sharing[ctx.ex.owner][obs]))
                    ? 30
                    : 0;
        }
        cs::updateNativeWorldPlannerSources(ctx.c);
      }
      increment(ctx.s.subversions);
      // Exact Chaos.exe 0x0048c205: Subversion charm success plays 737 at target.
      recordSimulationCue(
          ctx.c, {0u, ctx.c.native.tick, SimulationCueKind::effectCue, 737u,
                  ctx.ex.target, 54u, ctx.target.ai.position});
    } else if (ctx.s.economy.originalRules) {
      // Exact Chaos.exe 0x0048c21d..0x0048c285 (SPELL_54 Subversion resist failure):
      // Reduce non-wizard target magic resistance (+0x84 = power84) by (Data1 * mr) / 100.
      const unsigned spType = ctx.target.ai.type;
      if (spType != 0u && spType != 24u && spType != 25u && spType != 26u) {
        const unsigned curMr = unsigned(std::max(0, mr));
        const unsigned data1 = unsigned(std::max(
            0, spellData1(ctx.profile, 54u, ctx.desc.defaultData1 > 0 ? ctx.desc.defaultData1 : 10)));
        const unsigned delta = (data1 * curMr) / 100u;
        ctx.exec.power84 = (curMr <= delta) ? 0u : (curMr - delta);
        ctx.exec.dirtyValue = 1u;
        // Exact Chaos.exe tick order: Creature::Update MR recovery (0x4f9e90) runs before
        // EffectManager::Update (handleSubversion), so do not recover +1 on this same tick.
        if (ctx.maint.powerDeadline < ctx.c.native.tick)
          ctx.maint.powerDeadline = ctx.c.native.tick;
      }
      // Exact Chaos.exe 0x0048c2a6: Subversion resist failure plays 0x3f3 (1011) at target.
      recordSimulationCue(
          ctx.c, {0u, ctx.c.native.tick, SimulationCueKind::effectCue,
                  game::kPe32SoundSpellFail, ctx.ex.target, 54u,
                  ctx.target.ai.position});
    } else {
      recordSimulationCue(
          ctx.c, {0u, ctx.c.native.tick, SimulationCueKind::effectCue,
                  game::kPe32SoundSpellFail, ctx.ex.target, 54u,
                  ctx.target.ai.position});
    }
  }
  return true;
}

bool handleUnsummon(TargetedApplyContext &ctx) {
  // Exact Chaos.exe 0x0048c4b1 -> 0x0051e820:
  // Reject if already unsummoning (status8cd == -1); otherwise mark status8cd = -1
  // (ColorEffect 8 fade-out), refund mana, and remove creature once fade completes.
  if (!m::isWizardKind(ctx.target.ai.kind) && ctx.target.ai.owner == int(ctx.ex.owner) &&
      ctx.maint.status8cd != -1) {
    const unsigned baseCost =
        ctx.target.ai.type < ctx.s.admission.spells.size()
            ? ctx.s.admission.spells[ctx.target.ai.type].cost
            : 10u;
    const unsigned illusionCost =
        (game::kPe32IllusionSpellId < ctx.s.admission.spells.size() &&
         ctx.s.admission.spells[game::kPe32IllusionSpellId].cost > 0u)
            ? ctx.s.admission.spells[game::kPe32IllusionSpellId].cost
            : game::kPe32DefaultIllusionManaCost;
    const bool isIllusion = (ctx.maint.lifespan > 0 || ctx.target.block7c != 0u);
    const unsigned refundFp8 =
        ctx.s.economy.originalRules
            ? game::pe32UnsummonManaRefundFp8(baseCost, ctx.target.ai.health,
                                              ctx.target.ai.maximumHealth, isIllusion,
                                              illusionCost)
            : (((baseCost * 50u) / 100u) * 256u);
    addWizardMana(ctx.s, ctx.ex.source, refundFp8);
    ctx.maint.status8cd = -1;
    // Exact Chaos.exe 0x0051e820 -> ColorEffect 8 (PRINTFX_8) 9-tick fade-out:
    // under originalRules, PRINTFX_8 ticks per-creature in Phase 6 (updateActorColor)
    // so lower-slot unsummoned creatures vanish and reset higher-slot peers on the
    // exact vanish tick before those peers run s.action(a); non-originalRules keeps
    // Phase 11 removal (remainingTicks 10 -> 1).
    ctx.ex.remainingTicks = ctx.s.economy.originalRules ? 9u : 10u;
    // Exact Chaos.exe 0x0048c554: Unsummon execution plays 728 at target.
    recordSimulationCue(
        ctx.c, {0u, ctx.c.native.tick, SimulationCueKind::effectCue, 728u,
                ctx.ex.target, 60u, ctx.target.ai.position});
  }
  return true;
}

bool handleLucifersFarewell(TargetedApplyContext &ctx) {
  const bool eligibleAlly =
      living(ctx.target) && !m::isWizardKind(ctx.target.ai.kind) &&
      ctx.target.ai.owner == int(ctx.ex.owner);
  const bool alreadyArmed =
      ctx.maint.status78c != 0u && ctx.maint.damageEffect.has_value();
  // Exact Chaos.exe 0x0048e35f -> 0x00520690 (Creature::ArmLucifersFarewell):
  // re-casting Lucifer's Farewell on an already-armed non-wizard creature re-arms
  // status78c = currentHp and status790 = tick + Duration without refunding mana
  // (and skips re-playing 719 if sound handle +0x794 is already active).
  const auto lf = game::pe32EvaluateLucifersFarewellArm(
      eligibleAlly, ctx.s.economy.originalRules ? false : alreadyArmed,
      int(ctx.target.ai.health), ctx.c.native.tick,
      ctx.sp.duration > 0 ? ctx.sp.duration : int(ctx.desc.defaultDuration),
      ctx.manaCost, ctx.wizCaster, ctx.maint.damageEffect.has_value());
  if (!lf.armed) {
    if (lf.manaRefundFp8 > 0)
      addWizardMana(ctx.s, ctx.ex.source, lf.manaRefundFp8);
    return false;
  }
  ctx.maint.status78c = unsigned(lf.armedPayloadHp);
  ctx.maint.status790 = lf.detonateTick;
  ctx.maint.damageEffect = ctx.ex.source;
  // Exact Chaos.exe 0x005206da: Lucifer's Farewell arm plays 0x2cf (719) at target.
  if (lf.soundId > 0u) {
    recordSimulationCue(
        ctx.c, {0u, ctx.c.native.tick, SimulationCueKind::effectCue,
                lf.soundId, ctx.ex.target, 79u, ctx.target.ai.position});
  }
  return true;
}

bool handleCreatureExplode(TargetedApplyContext &ctx) {
  if (living(ctx.target) && !m::isWizardKind(ctx.target.ai.kind) &&
      ctx.target.ai.owner == int(ctx.ex.owner)) {
    // Exact Chaos.exe 0x0052018c: SPELL_90 Creature Explode has Damage=0 in spells.cfg
    // (vanish-only, no AoE blast); only apply defaultDamage outside originalRules.
    const int dmg = ctx.s.economy.originalRules
                        ? std::max(0, ctx.meta.damage)
                        : (ctx.meta.damage > 0 ? ctx.meta.damage : ctx.desc.defaultDamage);
    const int falloff = ctx.meta.strength > 0 ? ctx.meta.strength : 0;
    performCreatureExplosion(ctx.c, ctx.profile, ctx.fx, ctx.ex.source, ctx.ex.target,
                             dmg, std::max(ctx.desc.defaultRadius, ctx.meta.radius),
                             falloff);
  } else if (ctx.s.economy.originalRules && !m::isWizardKind(ctx.target.ai.kind)) {
    // Exact Chaos.exe 0x0057c5ee..0x0057c613 -> 0x00520174: SPELL_90 does not guard
    // target->health > 0 or target->active; re-casting on an already-exploded slot
    // still plays 1023 (0x3ff) without refunding mana.
    recordSimulationCue(
        ctx.c, {0u, ctx.c.native.tick, SimulationCueKind::effectCue,
                1023u, ctx.ex.target, 90u, ctx.target.ai.position});
  }
  return true;
}

bool handleUnusedSpell102(TargetedApplyContext &ctx) {
  const auto res = game::pe32ResolveSpell102(
      living(ctx.target), ctx.meta.damage > 0 ? ctx.meta.damage : ctx.desc.defaultDamage);
  if (res.branch == game::Pe32Spell102Branch::areaDamageTail && res.areaDamage > 0) {
    applyAreaDamage(ctx.c, ctx.fx, ctx.s, ctx.ex.source, ctx.ex.owner, ctx.ex.aim,
                    std::max(1u, ctx.ex.radius), res.areaDamage, false, true,
                    false, false, false, &ctx.profile);
  }
  return true;
}

bool handleTeleport(TargetedApplyContext &ctx) {
  if (!performTeleport(ctx.c, ctx.profile, ctx.commands, ctx.ex.source, ctx.ex.aim)) {
    if (ctx.ex.damage > 0)
      addWizardMana(ctx.s, ctx.ex.source, unsigned(ctx.ex.damage) * 256u);
    return false;
  }
  return true;
}

const std::array<TargetedApplyFn, kHandlerKindCount> &targetedApplyTable() {
  static const auto table = [] {
    std::array<TargetedApplyFn, kHandlerKindCount> t{};
    t[kindIdx(Pe32SpellHandlerKind::teleport)] = &handleTeleport;
    t[kindIdx(Pe32SpellHandlerKind::ironSkin)] = &handleIronSkin;
    t[kindIdx(Pe32SpellHandlerKind::haste)] = &handleHaste;
    t[kindIdx(Pe32SpellHandlerKind::sloth)] = &handleSlothTarget;
    t[kindIdx(Pe32SpellHandlerKind::excalibur)] = &handleWizardEquip;
    t[kindIdx(Pe32SpellHandlerKind::scythianBow)] = &handleWizardEquip;
    t[kindIdx(Pe32SpellHandlerKind::ornithopter)] = &handleWizardEquip;
    t[kindIdx(Pe32SpellHandlerKind::invisibility)] = &handleInvisibility;
    t[kindIdx(Pe32SpellHandlerKind::earthbind)] = &handleEarthbind;
    t[kindIdx(Pe32SpellHandlerKind::gorgonStare)] = &handleGorgonStare;
    t[kindIdx(Pe32SpellHandlerKind::levitate)] = &handleLevitate;
    t[kindIdx(Pe32SpellHandlerKind::lure)] = &handleLure;
    t[kindIdx(Pe32SpellHandlerKind::hypnoticGaze)] = &handleHypnoticGaze;
    t[kindIdx(Pe32SpellHandlerKind::subversion)] = &handleSubversion;
    t[kindIdx(Pe32SpellHandlerKind::unsummon)] = &handleUnsummon;
    t[kindIdx(Pe32SpellHandlerKind::lucifersFarewell)] = &handleLucifersFarewell;
    t[kindIdx(Pe32SpellHandlerKind::creatureExplode)] = &handleCreatureExplode;
    t[kindIdx(Pe32SpellHandlerKind::unusedSpell102)] = &handleUnusedSpell102;
    return t;
  }();
  return table;
}

} // namespace

void applyTargetedStatus(cs::Continuation &c, const Profile &profile,
                         m::OwnedCreatureCommands &commands,
                         const cs::NativeConsequences &fx,
                         cs::NativeWizardState &s, unsigned spell,
                         cs::NativeExtendedEffect &ex) {
  const auto &desc = pe32SpellDescriptor(spell);
  const bool wizCaster = isWizardCaster(c, ex.source);
  const int manaCost = spellManaCost(s, spell);
  const bool targetInBounds = ex.target < c.world.creatures.size();
  const bool targetAlive = targetInBounds && living(c.world.creatures.at(ex.target));
  if (!targetAlive) {
    if (s.economy.originalRules && desc.kind == Pe32SpellHandlerKind::creatureExplode &&
        (!targetInBounds || !m::isWizardKind(c.world.creatures.at(ex.target).ai.kind))) {
      // Exact Chaos.exe 0x0057c5ee..0x0057c613 -> 0x00520174: SPELL_90 does not guard
      // target->health > 0 or target->active; re-casting on an already-exploded slot
      // still plays 1023 (0x3ff) without refunding mana.
      const m::Cell boomCell =
          targetInBounds ? c.world.creatures.at(ex.target).ai.position : ex.aim;
      recordSimulationCue(
          c, {0u, c.native.tick, SimulationCueKind::effectCue,
              1023u, targetInBounds ? ex.target : ex.source, spell, boomCell});
      ex.resolved = true;
      return;
    }
    // Exact Chaos.exe 0x0050a3af vs 0x0048bd56 / 0x0048b697 -> 0x0048cbb0 /
    // 0x0048c671 -> ET 72 (0x00499a4a..0x00499bcf):
    // - If a Levitate target dies AFTER arming the 13-tick platform warmup
    //   (ex.appliedCount > 0), 0x0050a3af aborts silently with no mana refund.
    // - Haste (82) morphs ET 11 -> ET 72 (0x48) on arrival and ET 72 checks
    //   target->active && target->health at 0x00499a4a, aborting silently with
    //   no mana refund and no 1011 cue when the target is dead/removed.
    // - If Levitate (ET 11) or Invisibility (ET 30) arrives at a dead/missing
    //   target (0x0048cbb0), refund mana and emit kPe32SoundSpellFail (1011).
    const bool postWarmupSilentAbort =
        s.economy.originalRules &&
        ((desc.kind == Pe32SpellHandlerKind::levitate && ex.appliedCount > 0u) ||
         desc.kind == Pe32SpellHandlerKind::haste ||
         desc.kind == Pe32SpellHandlerKind::earthbind ||
         desc.kind == Pe32SpellHandlerKind::ironSkin);
    if (!postWarmupSilentAbort) {
      if (const auto refundFn = missingTargetRefundTable()[kindIdx(desc.kind)]) {
        const unsigned refundFp8 = refundFn(c, spell, manaCost, wizCaster);
        if (refundFp8 > 0u)
          addWizardMana(s, ex.source, refundFp8);
      }
      if (s.economy.originalRules &&
          (desc.kind == Pe32SpellHandlerKind::levitate ||
           desc.kind == Pe32SpellHandlerKind::invisibility ||
           desc.kind == Pe32SpellHandlerKind::unsummon ||
           desc.kind == Pe32SpellHandlerKind::lure)) {
        const m::Cell failCell =
            targetInBounds ? c.world.creatures.at(ex.target).ai.position : ex.aim;
        recordSimulationCue(
            c, {0u, c.native.tick, SimulationCueKind::effectCue,
                game::kPe32SoundSpellFail, ex.source, spell, failCell});
      }
    }
    ex.resolved = true;
    return;
  }

  if (desc.immuneBlockedDebuff && isTargetMagicImmune(c, ex.target)) {
    ex.resolved = true;
    return;
  }

  auto &target = c.world.creatures.at(ex.target);
  const auto &sp = s.spells.at(spell);
  const auto &meta = spellMetaFor(s, spell);
  const unsigned dur = unsigned(std::max(1, sp.duration > 0 ? sp.duration : 200));
  auto &maint = c.maintenance.at(ex.target);
  auto &exec = c.execution.at(ex.target);

  if (const auto applyFn = targetedApplyTable()[kindIdx(desc.kind)]) {
    TargetedApplyContext ctx{c, profile, commands, fx, s, desc, sp, meta, ex,
                             target, maint, exec, dur, manaCost, wizCaster};
    if (!applyFn(ctx)) {
      ex.resolved = true;
      return;
    }
  }
  ++ex.appliedCount;
  ex.resolved = true;
}

} // namespace mnm::encounter::spell_detail
