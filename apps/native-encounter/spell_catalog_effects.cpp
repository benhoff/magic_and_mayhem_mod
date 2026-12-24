#include "spell_catalog_internal.hpp"
#include "../../game/simulation/pe32_los_projectile.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../../reconstruction/creature-ai/ownership_helpers.hpp"
#include <algorithm>
#include <cmath>

namespace mnm::encounter::spell_detail {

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

const std::array<MissingTargetRefundFn, kHandlerKindCount> &
missingTargetRefundTable() {
  static const auto table = [] {
    std::array<MissingTargetRefundFn, kHandlerKindCount> t{};
    t[kindIdx(Pe32SpellHandlerKind::levitate)] = &refundLevitateMissing;
    t[kindIdx(Pe32SpellHandlerKind::lure)] = &refundLureMissing;
    t[kindIdx(Pe32SpellHandlerKind::lucifersFarewell)] = &refundLucifersMissing;
    t[kindIdx(Pe32SpellHandlerKind::excalibur)] = &refundWizardEquipMissing;
    t[kindIdx(Pe32SpellHandlerKind::scythianBow)] = &refundWizardEquipMissing;
    t[kindIdx(Pe32SpellHandlerKind::ornithopter)] = &refundWizardEquipMissing;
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
  return true;
}

bool handleHaste(TargetedApplyContext &ctx) {
  // Exact Chaos.exe 0x0048c5ea -> 0x0051fb10: Haste is creature+0x778, clears Sloth (+0x77c).
  ctx.maint.status778 =
      ctx.sp.duration > 0 ? unsigned(ctx.sp.duration) : ctx.desc.defaultDuration;
  ctx.maint.status77c = 0;
  ctx.exec.dirtyValue = 1;
  return true;
}

bool handleSlothTarget(TargetedApplyContext &ctx) {
  if (!ctx.passesPe32Resist())
    return true;
  // Exact Chaos.exe 0x0051fb30 / 0x0052a2b3: Sloth is creature+0x77c, clears Haste (+0x778).
  ctx.maint.status77c = ctx.dur;
  ctx.maint.status778 = 0;
  ctx.exec.dirtyValue = 1;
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
  switch (reqMode) {
  case game::Pe32WizardEquipMode::excalibur: {
    const unsigned baseCombat = m::isWizardKind(ctx.target.ai.kind)
                                    ? ctx.profile.wizardBaseCombatRating(ctx.target.ai.slot)
                                    : 0u;
    const int bonus = ctx.meta.damage > 0 ? ctx.meta.damage : ctx.desc.defaultDamage;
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
    break;
  case game::Pe32WizardEquipMode::ornithopter:
    if (ctx.profile.native.types.at(ctx.target.ai.type).scalar.type_d8[24] != 0)
      ctx.target.flag104 = 1;
    ctx.target.protection8c9 = ctx.dur;
    ctx.maint.flight110 = 0;
    ctx.maint.flight809 = ctx.dur;
    break;
  case game::Pe32WizardEquipMode::none:
    break;
  }
  ctx.exec.dirtyValue = 1;
  return true;
}

bool handleInvisibility(TargetedApplyContext &ctx) {
  if (!game::pe32CanApplyInvisibility(ctx.maint.lifespan > 0))
    return true;
  ctx.target.specialVision =
      ctx.sp.duration > 0 ? unsigned(ctx.sp.duration) : ctx.desc.defaultDuration;
  ctx.exec.dirtyValue = 1;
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
    ctx.maint.flight110 = std::max(1u, ebFrames);
    ctx.target.flag104 = 0;
    ctx.maint.flight809 = 0;
    ctx.maint.status819 = 0;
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
  }
  return true;
}

bool handleLevitate(TargetedApplyContext &ctx) {
  const game::Pe32LevitateTargetState levState{
      living(ctx.target) && !m::isWizardKind(ctx.target.ai.kind),
      ctx.maint.status819 > 0 || ctx.target.ai.flying != 0 || ctx.target.flag104 != 0,
      ctx.target.block723 != 0 || ctx.maint.status114 != 0 || ctx.maint.status8cd != 0,
      ctx.maint.status819 > 0,
  };
  const auto lev = game::pe32EvaluateLevitateCast(levState, ctx.manaCost, ctx.wizCaster);
  if (!lev.applied) {
    if (lev.manaRefundFp8 > 0)
      addWizardMana(ctx.s, ctx.ex.source, lev.manaRefundFp8);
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
    }
    const unsigned baseDur =
        ctx.sp.duration > 0 ? unsigned(ctx.sp.duration) : ctx.desc.defaultDuration;
    ctx.target.blockDE3 = 0u;
    ctx.maint.status114 = 0u;
    ctx.target.flag104 = 1u;
    const int liftDelta =
        spellData1(ctx.profile, 80u, ctx.desc.defaultData1 > 0 ? ctx.desc.defaultData1 : 3);
    const auto dims = ctx.c.world.dimensions;
    const m::Cell pos = ctx.target.ai.position;
    const int topZ = std::min(dims.z - 1, pos.z + std::max(1, liftDelta));
    cs::NativeCreatureGeometry geometry(ctx.c, ctx.profile.native);
    std::optional<m::Cell> liftDest;
    for (int z = topZ; z > pos.z; --z) {
      const m::Cell candidate{pos.x, pos.y, z};
      if (geometry.legal(ctx.target, candidate)) {
        liftDest = candidate;
        break;
      }
    }
    if (!liftDest) {
      // Exact Chaos.exe 0x00520df5 -> 0x004f5230 Map::FindNearestValidPlacement:
      // search nearby airborne cells around (pos.x, pos.y, topZ) without gravity-drop.
      const bool wrapEdges = ctx.profile.navigationSeal.empty();
      const int maxX = std::max(1, dims.x - int(ctx.target.width));
      const int maxY = std::max(1, dims.y - int(ctx.target.width));
      for (int radius = 1; radius <= 3 && !liftDest; ++radius) {
        for (int dy = -radius; dy <= radius && !liftDest; ++dy) {
          for (int dx = -radius; dx <= radius && !liftDest; ++dx) {
            if (std::max(std::abs(dx), std::abs(dy)) != radius)
              continue;
            int nx = pos.x + dx;
            int ny = pos.y + dy;
            if (wrapEdges) {
              nx = wrapCoord(nx, dims.x);
              ny = wrapCoord(ny, dims.y);
            } else if (nx < 1 || nx > maxX || ny < 1 || ny > maxY) {
              continue;
            }
            for (int z = topZ; z > pos.z; --z) {
              const m::Cell cand{nx, ny, z};
              if (geometry.legal(ctx.target, cand)) {
                liftDest = cand;
                break;
              }
            }
          }
        }
      }
    }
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
  return true;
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
  if (!m::isWizardKind(ctx.target.ai.kind) && ctx.target.ai.owner != int(ctx.ex.owner)) {
    const int mr = targetMagicResist(ctx.c, ctx.profile, ctx.target);
    const int str = ctx.meta.strength > 0 ? ctx.meta.strength : ctx.desc.defaultStrength;
    // Exact Chaos.exe 0x0048bfa1: draws from world simulation PRNG (0x006e1ac8 = c.native.random).
    const auto sub = game::pe32EvaluateSubversionCast(
        m::nextRandom(ctx.c.native.random), str, int(ctx.target.ai.type), mr, ctx.meta.checkMR);
    if (sub.succeeded) {
      ctx.target.ai.owner = int(ctx.ex.owner);
      ctx.commands.reset(ctx.target);
      for (auto &peer : ctx.c.world.creatures) {
        if (peer.ai.active && peer.ai.target == int(ctx.ex.target) &&
            isAllied(ctx.c, peer.ai.owner, ctx.target.ai.owner))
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
      increment(ctx.s.subversions);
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
    const bool isIllusion = (ctx.maint.lifespan > 0);
    const unsigned refundFp8 =
        ctx.s.economy.originalRules
            ? game::pe32UnsummonManaRefundFp8(baseCost, ctx.target.ai.health,
                                              ctx.target.ai.maximumHealth, isIllusion,
                                              illusionCost)
            : (((baseCost * 50u) / 100u) * 256u);
    addWizardMana(ctx.s, ctx.ex.source, refundFp8);
    ctx.maint.status8cd = -1;
    ctx.ex.remainingTicks = 20u;
  }
  return true;
}

bool handleLucifersFarewell(TargetedApplyContext &ctx) {
  const bool eligibleAlly =
      living(ctx.target) && !m::isWizardKind(ctx.target.ai.kind) &&
      ctx.target.ai.owner == int(ctx.ex.owner);
  const bool alreadyArmed =
      ctx.maint.status78c != 0u && ctx.maint.damageEffect.has_value();
  const auto lf = game::pe32EvaluateLucifersFarewellArm(
      eligibleAlly, alreadyArmed, int(ctx.target.ai.health), ctx.c.native.tick,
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
  return true;
}

bool handleCreatureExplode(TargetedApplyContext &ctx) {
  if (living(ctx.target) && !m::isWizardKind(ctx.target.ai.kind) &&
      ctx.target.ai.owner == int(ctx.ex.owner)) {
    const int dmg = ctx.meta.damage > 0 ? ctx.meta.damage : ctx.desc.defaultDamage;
    const int falloff = ctx.meta.strength > 0 ? ctx.meta.strength : 0;
    performCreatureExplosion(ctx.c, ctx.profile, ctx.fx, ctx.ex.source, ctx.ex.target,
                             std::max(1, dmg), std::max(ctx.desc.defaultRadius, ctx.meta.radius),
                             falloff);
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

void applyTargetedStatus(cs::Continuation &c, const Profile &profile,
                         m::OwnedCreatureCommands &commands,
                         const cs::NativeConsequences &fx,
                         cs::NativeWizardState &s, unsigned spell,
                         cs::NativeExtendedEffect &ex) {
  const auto &desc = pe32SpellDescriptor(spell);
  const bool wizCaster = isWizardCaster(c, ex.source);
  const int manaCost = spellManaCost(s, spell);
  const bool targetInBounds = ex.target < c.world.creatures.size();
  const bool targetAlive = targetInBounds && living(c.world.creatures.at(ex.target)) &&
                           !c.world.creatures.at(ex.target).block7c;
  if (!targetAlive) {
    if (const auto refundFn = missingTargetRefundTable()[kindIdx(desc.kind)]) {
      const unsigned refundFp8 = refundFn(c, spell, manaCost, wizCaster);
      if (refundFp8 > 0u)
        addWizardMana(s, ex.source, refundFp8);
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

void pulseFireZone(ZoneTickContext &ctx) {
  // Exact Chaos.exe 0x0048db4c (SPELL_58 Fire):
  // Only creatures occupying an active burning cell (fc.x, fc.y, fc.z or fc.z+1) take
  // species-specific CreatureDef.FireDamage and ignite (not adjacent tiles in ex.radius,
  // and not skipping allies — walking into any ground fire burns non-fire-immune actors).
  const auto dims = ctx.c.world.dimensions;
  const bool wrapToroidal = ctx.profile.navigationSeal.empty();
  const int fallbackDmg = std::max(1, ctx.ex.damage > 0 ? ctx.ex.damage : ctx.desc.defaultDamage);
  auto overlapsFireCell = [&](const m::AutonomousCreature &a, const m::Cell &fc) -> bool {
    if (a.ai.position.z != fc.z && a.ai.position.z != fc.z + 1)
      return false;
    const int w = std::max(1, int(a.width));
    for (int oy = 0; oy < w; ++oy) {
      for (int ox = 0; ox < w; ++ox) {
        const int fx = wrapToroidal && dims.x > 0
                           ? wrapCoord(a.ai.position.x + ox, dims.x)
                           : (a.ai.position.x + ox);
        const int fy = wrapToroidal && dims.y > 0
                           ? wrapCoord(a.ai.position.y + oy, dims.y)
                           : (a.ai.position.y + oy);
        if (fx == fc.x && fy == fc.y)
          return true;
      }
    }
    return false;
  };
  for (auto &a : ctx.c.world.creatures) {
    if (!living(a) ||
        (!ctx.s.economy.originalRules && isAllied(ctx.c, int(ctx.ex.owner), a.ai.owner)) ||
        isTargetMagicImmune(ctx.c, a.ai.slot))
      continue;
    bool inFire = false;
    if (ctx.s.economy.originalRules) {
      if (!ctx.ex.trailCells.empty()) {
        for (const auto &fc : ctx.ex.trailCells) {
          if (overlapsFireCell(a, fc)) {
            inFire = true;
            break;
          }
        }
      } else {
        inFire = overlapsFireCell(a, ctx.ex.aim);
      }
    } else {
      inFire = withinRadius(a.ai.position, ctx.ex.aim, ctx.ex.radius, dims) ||
               std::any_of(ctx.ex.trailCells.begin(), ctx.ex.trailCells.end(),
                           [&](m::Cell fc) { return overlapsFireCell(a, fc); });
    }
    if (!inFire)
      continue;
    if (ctx.ex.damage > 0) {
      const int fireDmg = game::pe32ResolveFireTileDamage(
          targetFireDamage(ctx.profile, a), a.protection8c9 > 0, fallbackDmg);
      if (fireDmg > 0) {
        ctx.fx.damage(a, fireDmg, int(ctx.ex.owner), ctx.ex.source);
        increment(ctx.s.impacts);
      }
    }
    if (living(a) && a.protection8c9 == 0) {
      const unsigned burnTime =
          a.ai.type < ctx.profile.native.types.size()
              ? ctx.profile.native.types[a.ai.type].burnTime
              : 0u;
      if (burnTime > 0u) {
        auto &maint = ctx.c.maintenance.at(a.ai.slot);
        // Exact Chaos.exe Effect 14 (TickFire): only ignite creatures that are not
        // already burning (status744 == 0); do not reset an active burn countdown.
        if (maint.status744 == 0u) {
          maint.status748 = unsigned(std::max<std::int32_t>(
              1, ctx.profile.pe32StatusTick.spell58FireData1));
          maint.status744 = burnTime;
          maint.status74c = ctx.ex.owner;
        }
      }
    }
  }

  // Exact Chaos.exe 0x0048a540 (Effect::TickFireSpread):
  // Under originalRules, Fire spread runs on exact spreadTimer cadence from
  // stepPersistentZone (0x00497ef1 -> 0x0048a540 on c.native.random).
  if (!ctx.s.economy.originalRules && !ctx.ex.trailCells.empty() &&
      ctx.ex.trailCells.size() < 24u && dims.x > 0 && dims.y > 0 && dims.z > 1) {
    const m::Cell seed = ctx.ex.trailCells.back();
    auto nextFireSpreadPrng = [&]() -> std::uint32_t {
      // Draw from ctx.s.random (effect stream) so c.native.random lockstep tick cadence
      // is preserved on synthetic pulseInterval ticks (0x00497e89 draws per-tick roll on c.native.random).
      return m::nextRandom(ctx.s.random);
    };
    auto probeCell = [&](std::int32_t x, std::int32_t y,
                         std::int32_t z) -> game::Pe32FireSpreadCellInfo {
      game::Pe32FireSpreadCellInfo info;
      if (x < 0 || x >= dims.x || y < 0 || y >= dims.y || z < 0 || z >= dims.z)
        return info;
      const std::size_t idx =
          (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) *
              std::size_t(dims.x) +
          std::size_t(x);
      if (idx >= ctx.c.native.cells.size())
        return info;
      const auto &cell = ctx.c.native.cells[idx];
      info.tileId = cell.kind;
      info.flags = cell.flags;
      // Treat already-burning trail cells as blocked (0x10) so spread steps to an unburned cell
      // while still permitting upward spread into an unburned (seed.x, seed.y, seed.z + 1).
      for (const auto &tc : ctx.ex.trailCells) {
        if (tc.x == x && tc.y == y && tc.z == z) {
          info.flags |= game::kPe32FireBlockedCellFlag;
          break;
        }
      }
      info.flammability = terrainFlammabilityA0(ctx.profile, cell.kind);
      return info;
    };
    const auto spread = game::pe32EvaluateFireSpreadLazy(
        {seed.x, seed.y, seed.z}, {dims.x, dims.y, dims.z}, nextFireSpreadPrng, probeCell);
    if (spread.spread) {
      const m::Cell nextCell{spread.targetCell.x, spread.targetCell.y, spread.targetCell.z};
      const bool insideBorder =
          ctx.profile.navigationSeal.empty() ||
          (nextCell.x >= 1 && nextCell.x < dims.x - 1 &&
           nextCell.y >= 1 && nextCell.y < dims.y - 1);
      bool alreadyBurning =
          std::find(ctx.ex.trailCells.begin(), ctx.ex.trailCells.end(), nextCell) !=
          ctx.ex.trailCells.end();
      unsigned freeSlot = UINT32_MAX;
      for (unsigned si = 0u; si < ctx.s.effects.size(); ++si) {
        const auto &ef = ctx.s.effects[si];
        if (!ef.active) {
          if (freeSlot == UINT32_MAX)
            freeSlot = si;
        } else if (ef.spell == 58u && ef.extended && ef.extended->aim == nextCell) {
          alreadyBurning = true;
        }
      }
      // Exact Chaos.exe 0x0048a62f (G07): abort Fire 0x0e spawn if effect pool is exhausted;
      // otherwise initialize an independent Fire EffectType 0x0e at nextCell.
      if (insideBorder && !alreadyBurning && freeSlot != UINT32_MAX) {
        auto &child = ctx.s.effects[freeSlot];
        const unsigned gen = child.generation;
        child = {};
        child.generation = gen;
        increment(child.generation);
        child.active = true;
        child.spell = 58u;
        cs::NativeExtendedEffect cex = ctx.ex;
        cex.aim = nextCell;
        cex.trailCells.clear();
        cex.trailCells.push_back(nextCell);
        child.extended = std::move(cex);
        ctx.ex.trailCells.push_back(nextCell);
        markFireCellHazardFlags(ctx.c, ctx.profile, nextCell);
      }
    }
  }
}

bool enterEntangledBehavior6(cs::Continuation &c, const Profile &profile,
                             m::OwnedCreatureCommands &commands,
                             m::AutonomousCreature &a) {
  // Exact Chaos.exe 0x0050cf30 (Creature::EnterEntangledBehavior6):
  //   - Species 27 (Hermes) resets via 0x0050ab30 and returns.
  //   - Rejects prevBehavior==8, mode!=0, species==22, and unwinged levitating non-Ornithopter.
  //   - Does NOT exclude wizards (0, 24, 25, 26).
  //   - Clears marker/blockDE3/block962/block963/readiness, decrements melee opponent incoming,
  //     and enters behavior 6 when alive.
  const unsigned slot = a.ai.slot;
  const auto &maint = c.maintenance.at(slot);
  auto &exec = c.execution.at(slot);
  std::uint32_t equipMode = 0u;
  if (maint.flight809 > 0u) {
    equipMode = 3u;
  } else if (maint.status8c5 > 0u && a.rangedDistance > 0 &&
             !hasActiveArtifactEffect(c, slot, 21u)) {
    equipMode = 2u;
  } else if (maint.status821 > 0u) {
    const unsigned baseCombat =
        m::isWizardKind(a.ai.kind) ? profile.wizardBaseCombatRating(slot) : 0u;
    if (exec.valueScale8ed > baseCombat)
      equipMode = 1u;
  }

  game::Pe32EntangleCreatureState st;
  st.speciesId = static_cast<std::int32_t>(a.ai.type);
  st.prevBehavior = a.ai.pending;
  st.behavior = a.ai.behavior;
  st.mode = a.mode;
  st.health = a.ai.health;
  st.hasLevitateVisual = maint.status819 > 0u;
  st.speciesCanFly = targetCanFly(profile, a);
  st.wizardEquipMode = equipMode;
  st.hasMeleeSlot = a.ai.engaged != 0u;
  st.action = a.ai.action;
  st.meleeTargetSlot = a.ai.target;
  st.alternateTargetSlot = a.alternateTarget;

  const auto outcome = game::pe32EvaluateEnterEntangledBehavior6(st);
  if (outcome.resetHermes) {
    commands.reset(a);
    return false;
  }
  if (!outcome.applied)
    return false;

  if (outcome.clearCombatRouteFlags) {
    game::Pe32ForcedMoveState fm{a.blockDE3, static_cast<std::uint8_t>(exec.block962),
                                 static_cast<std::int32_t>(exec.block963), a.ai.readiness};
    game::pe32SetForcedMoveFlag(fm, 0u);
    a.ai.marker = 0u;
    a.blockDE3 = fm.blockDE3;
    exec.block962 = fm.block962;
    exec.block963 = static_cast<unsigned>(fm.block963);
    a.ai.readiness = 0u;
  }
  if (outcome.clearMeleeSlot) {
    a.ai.engaged = 0u;
    if (outcome.decrementIncomingTargetSlot &&
        *outcome.decrementIncomingTargetSlot < c.world.creatures.size()) {
      auto &peer = c.world.creatures[*outcome.decrementIncomingTargetSlot];
      if (peer.ai.incoming > 0u)
        --peer.ai.incoming;
    }
  }
  if (outcome.transitionToBehavior6) {
    a.ai.target = -1;
    commands.transition(a, game::kPe32EntangledBehavior);
  }
  return true;
}

void immobilizeStickyHazardTargets(ZoneTickContext &ctx, bool applyContactDamage) {
  const auto dims = ctx.c.world.dimensions;
  const bool wrapToroidal = ctx.profile.navigationSeal.empty();
  for (auto &a : ctx.c.world.creatures) {
    if (!living(a) || isAllied(ctx.c, int(ctx.ex.owner), a.ai.owner) ||
        isTargetMagicImmune(ctx.c, a.ai.slot, &ctx.profile))
      continue;
    const int w = std::max(1, int(a.width));
    bool inZone = false;
    for (int dy = 0; dy < w && !inZone; ++dy) {
      for (int dx = 0; dx < w && !inZone; ++dx) {
        const int fx = wrapToroidal ? wrapCoord(a.ai.position.x + dx, dims.x)
                                    : std::clamp(a.ai.position.x + dx, 0, dims.x - 1);
        const int fy = wrapToroidal ? wrapCoord(a.ai.position.y + dy, dims.y)
                                    : std::clamp(a.ai.position.y + dy, 0, dims.y - 1);
        for (const auto &tc : ctx.ex.trailCells) {
          if (tc.x == fx && tc.y == fy && std::abs(tc.z - a.ai.position.z) <= 1) {
            inZone = true;
            break;
          }
        }
      }
    }
    if (!inZone)
      continue;
    // Exact Chaos.exe 0x0048ad20: Gooey Blob expands across all 4 tiles of a 2x2 creature.
    if (ctx.desc.kind == Pe32SpellHandlerKind::gooeyBlob && a.width == 2u)
      expandGooeyBlob2x2Footprint(ctx.c, ctx.profile, ctx.ex);
    // Exact Chaos.exe 0x0050cf30: EnterEntangledBehavior6 (includes wizards, applies species/mode/levitate guards).
    if (enterEntangledBehavior6(ctx.c, ctx.profile, ctx.commands, a))
      a.block723 = 1;
    if (applyContactDamage && (ctx.ex.appliedCount > 0u || ctx.desc.damagesOnFirstPulse)) {
      ctx.fx.damage(a, std::max(1, ctx.ex.damage), int(ctx.ex.owner), ctx.ex.source);
      increment(ctx.s.impacts);
    }
  }
}

void pulseStickyHazardZone(ZoneTickContext &ctx) {
  // Chaos.exe 0x0048d92f (Gooey Blob) / 0x0048e49b (Tangle Vine):
  // exact cell occupancy entangle (0x0050cf30) and periodic contact damage.
  immobilizeStickyHazardTargets(ctx, true);
  if (!ctx.desc.spreadsTrail || ctx.ex.trailCells.empty() || ctx.ex.trailCells.size() >= 12u)
    return;
  const auto dims = ctx.c.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
    return;

  const bool wrapToroidal = ctx.profile.navigationSeal.empty();
  auto probeWalkableCell = [&](std::int32_t x, std::int32_t y,
                               std::int32_t z) -> game::Pe32GooeyBlobSpreadCellInfo {
    game::Pe32GooeyBlobSpreadCellInfo info;
    if (x < 0 || x >= dims.x || y < 0 || y >= dims.y || z < 0 || z >= dims.z)
      return info;
    const std::size_t idx =
        (std::size_t(z) * std::size_t(dims.y) + std::size_t(y)) *
            std::size_t(dims.x) +
        std::size_t(x);
    if (idx >= ctx.c.native.cells.size())
      return info;
    const auto &cell = ctx.c.native.cells[idx];
    info.tileId = cell.kind;
    if (cell.kind < ctx.profile.native.terrain.size()) {
      info.flagsB0 = ctx.profile.native.terrain[cell.kind].flags_b0;
      info.classification94 = ctx.profile.native.terrain[cell.kind].classification_94;
    }
    return info;
  };

  if (ctx.desc.kind == Pe32SpellHandlerKind::gooeyBlob && dims.z > 1) {
    // Exact Chaos.exe 0x0048aa50 (Effect::SpreadGooeyBlob, called at 0x0048d99d):
    // gates on remainingTicks >= SPELL[33].SpellStrength, scans 8 clockwise neighbors
    // (0x005dda28) at z+1, z, z-1 for walkable terrain, and selects via R250 % count.
    // Draws from ctx.s.random (effect stream) so c.native.random lockstep cadence is preserved.
    const m::Cell base = ctx.ex.trailCells.back();
    const unsigned spellStrength =
        unsigned(std::max(1, ctx.ex.strength > 0 ? ctx.ex.strength : ctx.desc.defaultStrength));
    // Exact Chaos.exe 0x0048aa91 (G01) & 0x0048abf8 (G06): gate on remainingTicks >= spellStrength
    // and non-empty candidates BEFORE drawing PRNG (lazy callback).
    const auto spread = game::pe32EvaluateGooeyBlobSpreadLazy(
        {base.x, base.y, base.z}, {dims.x, dims.y, dims.z}, ctx.ex.remainingTicks,
        static_cast<std::int32_t>(ctx.ex.remainingTicks), spellStrength,
        [&]() { return m::nextRandom(ctx.s.random); },
        probeWalkableCell, wrapToroidal);
    if (spread.spread) {
      const m::Cell nextCell{spread.targetCell.x, spread.targetCell.y, spread.targetCell.z};
      const bool insideBorder =
          wrapToroidal || (nextCell.x >= 1 && nextCell.x < dims.x - 1 &&
                           nextCell.y >= 1 && nextCell.y < dims.y - 1);
      bool alreadyHasBlob =
          std::find(ctx.ex.trailCells.begin(), ctx.ex.trailCells.end(), nextCell) !=
          ctx.ex.trailCells.end();
      unsigned freeSlot = UINT32_MAX;
      for (unsigned si = 0u; si < ctx.s.effects.size(); ++si) {
        const auto &ef = ctx.s.effects[si];
        if (!ef.active) {
          if (freeSlot == UINT32_MAX)
            freeSlot = si;
        } else if (ef.spell == 33u && ef.extended && ef.extended->aim == nextCell) {
          alreadyHasBlob = true;
        }
      }
      // Exact Chaos.exe 0x0048ac3e (G07): abort spread after PRNG draw if effect pool is
      // full; otherwise spawn independent child EffectType 0x19 with decayed duration
      // (parentInitialDuration - SpellStrength) and 0x004954b0 flag 0x20 dedup guard.
      if (insideBorder && !alreadyHasBlob && freeSlot != UINT32_MAX) {
        auto &child = ctx.s.effects[freeSlot];
        const unsigned gen = child.generation;
        child = {};
        child.generation = gen;
        increment(child.generation);
        child.active = true;
        child.spell = 33u;
        cs::NativeExtendedEffect cex = ctx.ex;
        cex.aim = nextCell;
        cex.remainingTicks = unsigned(std::max<int>(1, spread.childDuration));
        cex.trailCells.clear();
        cex.trailCells.push_back(nextCell);
        child.extended = std::move(cex);
        ctx.ex.trailCells.push_back(nextCell);
      }
    }
    return;
  }

  if (ctx.desc.kind == Pe32SpellHandlerKind::tangleVine && dims.z > 1) {
    // Exact Chaos.exe 0x00492360 (perpendicular wall split) + 0x00492890 (SpreadTangleVineDir):
    // computes 8-way facing from caster origin -> aim, splits along (facing +- 2) mod 8,
    // and extends both wings across 3 vertical layers (z+1, z, z-1) using 0x005dfdf8 offsets
    // and TileDef.flags_b0 & 8 + classification_94 ground/slope validation up to SPELL[35].Data1 (5).
    const int dx = wrapToroidal
                       ? game::pe32TorusSignedDelta(ctx.ex.aim.x, ctx.ex.origin.x, dims.x)
                       : (ctx.ex.aim.x - ctx.ex.origin.x);
    const int dy = wrapToroidal
                       ? game::pe32TorusSignedDelta(ctx.ex.aim.y, ctx.ex.origin.y, dims.y)
                       : (ctx.ex.aim.y - ctx.ex.origin.y);
    const unsigned facing = game::pe32Direction8FromDelta(dx, dy);
    const auto [leftDir, rightDir] = game::pe32TangleVinePerpendicularDirs(facing);
    const std::size_t maxPerBranch = std::size_t(std::max(
        1, spellData1(ctx.profile, 35u, game::kPe32TangleVineDefaultChainLength)));

    // Use hopsRemaining bits to track per-branch step counts without touching CMD1 wire format:
    // low 4 bits = left wing steps, next 4 bits = right wing steps.
    std::size_t leftSteps = ctx.ex.hopsRemaining & 0x0fu;
    std::size_t rightSteps = (ctx.ex.hopsRemaining >> 4u) & 0x0fu;

    auto findBranchTip = [&](unsigned branchDir, std::size_t steps) -> m::Cell {
      if (steps == 0u)
        return ctx.ex.aim;
      m::Cell cur = ctx.ex.aim;
      for (std::size_t s = 0u; s < steps; ++s) {
        const auto stepRes = game::pe32SpreadTangleVineDir(
            {cur.x, cur.y, cur.z}, branchDir, {dims.x, dims.y, dims.z},
            probeWalkableCell, wrapToroidal);
        if (!stepRes.spawned)
          return cur;
        cur = {stepRes.targetCell.x, stepRes.targetCell.y, stepRes.targetCell.z};
      }
      return cur;
    };

    auto growBranch = [&](unsigned branchDir, std::size_t &steps) {
      if (steps >= maxPerBranch)
        return;
      const m::Cell tip = findBranchTip(branchDir, steps);
      const auto res = game::pe32SpreadTangleVineDir(
          {tip.x, tip.y, tip.z}, branchDir, {dims.x, dims.y, dims.z},
          probeWalkableCell, wrapToroidal);
      if (!res.spawned) {
        steps = maxPerBranch; // Blocked by cliff/unwalkable terrain.
        return;
      }
      const m::Cell nextCell{res.targetCell.x, res.targetCell.y, res.targetCell.z};
      const bool insideBorder =
          wrapToroidal || (nextCell.x >= 1 && nextCell.x < dims.x - 1 &&
                           nextCell.y >= 1 && nextCell.y < dims.y - 1);
      if (!insideBorder) {
        steps = maxPerBranch;
        return;
      }
      ++steps;
      if (std::find(ctx.ex.trailCells.begin(), ctx.ex.trailCells.end(), nextCell) ==
          ctx.ex.trailCells.end()) {
        ctx.ex.trailCells.push_back(nextCell);
      }
    };

    growBranch(leftDir, leftSteps);
    growBranch(rightDir, rightSteps);
    ctx.ex.hopsRemaining = unsigned((leftSteps & 0x0fu) | ((rightSteps & 0x0fu) << 4u));
    return;
  }

  const m::Cell base = ctx.ex.trailCells.back();
  const int dir = int(m::nextRandom(ctx.s.random) % 4u);
  static constexpr int kDx[4] = {1, -1, 0, 0};
  static constexpr int kDy[4] = {0, 0, 1, -1};
  const m::Cell spread =
      wrapToroidal
          ? m::Cell{wrapCoord(base.x + kDx[dir], dims.x),
                    wrapCoord(base.y + kDy[dir], dims.y),
                    base.z}
          : m::Cell{std::clamp(base.x + kDx[dir], 1, std::max(1, dims.x - 2)),
                    std::clamp(base.y + kDy[dir], 1, std::max(1, dims.y - 2)),
                    base.z};
  if (std::find(ctx.ex.trailCells.begin(), ctx.ex.trailCells.end(), spread) ==
      ctx.ex.trailCells.end())
    ctx.ex.trailCells.push_back(spread);
}

void pulsePestilenceZone(ZoneTickContext &ctx) {
  // Exact Chaos.exe 0x0048d85b -> 0x004908a0 -> 0x00490d16..0x00490da6:
  // Pestilence totem steps rolling creature batches (`cursor + Data3*125/100`,
  // clamped/wrapped at 125) checking 0x4e1380 3D range against SPELL[65].Data1,
  // testing ALL living creatures (allies and enemies alike) vs Intelligence (+0x88)
  // using world simulation PRNG (0x006e1ac8).
  const auto dims = ctx.c.world.dimensions;
  const unsigned strength =
      unsigned(std::max(1, ctx.ex.strength > 0 ? ctx.ex.strength : ctx.desc.defaultStrength));
  const int rangeTiles = int(std::max(1u, ctx.ex.radius));
  std::size_t scanStart = 0u;
  std::size_t scanEnd = ctx.c.world.creatures.size();
  if (ctx.s.economy.originalRules) {
    const int batchPct =
        (ctx.desc.spellId < ctx.profile.spellCfg.size() &&
         ctx.profile.spellCfg[ctx.desc.spellId].loaded &&
         ctx.profile.spellCfg[ctx.desc.spellId].data3 > 0)
            ? ctx.profile.spellCfg[ctx.desc.spellId].data3
            : 8;
    const auto batch =
        game::pe32ComputeGuardianScanBatch(ctx.ex.hopsRemaining, batchPct);
    ctx.ex.hopsRemaining = batch.nextCursor;
    scanStart = batch.startSlot;
    scanEnd = std::min<std::size_t>(batch.endSlot, ctx.c.world.creatures.size());
  }
  for (std::size_t idx = scanStart; idx < scanEnd; ++idx) {
    auto &a = ctx.c.world.creatures[idx];
    const bool inRange = ctx.s.economy.originalRules
        ? game::pe32CheckTileRange3D(
              {ctx.ex.aim.x, ctx.ex.aim.y, ctx.ex.aim.z},
              {a.ai.position.x, a.ai.position.y, a.ai.position.z},
              rangeTiles, dims.x, dims.y)
              .withinRange
        : withinRadius(a.ai.position, ctx.ex.aim, ctx.ex.radius, dims);
    if (!living(a) || !inRange || isTargetMagicImmune(ctx.c, a.ai.slot))
      continue;
    unsigned targetIt = 50u;
    if (!m::isWizardKind(a.ai.kind)) {
      if (const auto it = ctx.profile.dynamicSpecies.find(a.ai.type);
          it != ctx.profile.dynamicSpecies.end())
        targetIt = it->second.intelligence;
    } else if (ctx.c.native.wizards) {
      // Wizard creature+0x88 uses CREATURE_0 Intelligence (50) in Chaos.exe.
      targetIt = 50u;
    }
    const unsigned roll = (m::nextRandom(ctx.c.native.random) & 0x7fffffffu) % 100u;
    const unsigned threshold = (strength * 100u) / std::max(1u, strength + targetIt);
    if (roll >= threshold)
      continue;
    auto &maint = ctx.c.maintenance.at(a.ai.slot);
    if (maint.status114 == 0u) {
      maint.status114 = 2u;
      maint.status118 = ctx.c.native.tick + game::simulation::kPe32PestilenceTickInterval;
      maint.status74c = ctx.ex.owner;
      // Exact Chaos.exe 0x00490e1f (1-2KB #21 G08): record player spell-journal discovery.
      (void)recordAuraSpellJournalDiscovery(
          ctx.c, ctx.desc.spellId, a.ai.owner == ctx.c.world.localOwner,
          a.ai.slot, a.ai.position);
    }
  }
}

void pulseSlothZone(ZoneTickContext &ctx) {
  // Exact Chaos.exe 0x004930c0..0x00493233 -> 0x0052b230 -> 0x0052a150 (ApplySlothCone):
  //   - 60-degree half-angle 3D forward cone (4 * dot^2 >= |v|^2 * |d|^2) in fine units
  //   - Range = SPELL[68].SpellStrength (300 fine units) via 0x004e1400
  //   - Hits ALL living creatures regardless of team or MR
  //   - Writes status77c (Sloth) = SPELL[68].Duration (500), clears status778 (Haste) = 0.
  const auto dims = ctx.c.world.dimensions;
  const bool wrapToroidal = ctx.profile.navigationSeal.empty();
  const auto cone = game::pe32ComputeSlothConeSetup(
      {ctx.ex.origin.x, ctx.ex.origin.y, ctx.ex.origin.z},
      {ctx.ex.aim.x, ctx.ex.aim.y, ctx.ex.aim.z},
      {dims.x, dims.y, dims.z}, wrapToroidal);
  const std::int32_t rangeFine =
      ctx.ex.strength > 0 ? ctx.ex.strength : game::kPe32SlothDefaultRangeFine;
  const std::int32_t slothDur =
      (ctx.desc.spellId < ctx.s.spells.size() && ctx.s.spells[ctx.desc.spellId].duration > 0)
          ? ctx.s.spells[ctx.desc.spellId].duration
          : game::kPe32SlothDefaultDuration;
  for (auto &a : ctx.c.world.creatures) {
    if (!living(a))
      continue;
    const auto res = game::pe32EvaluateSlothConeTarget(
        cone.origin, cone.forwardDir,
        {a.ai.position.x, a.ai.position.y, a.ai.position.z},
        {dims.x, dims.y, dims.z}, rangeFine, slothDur, wrapToroidal);
    if (!res.affected)
      continue;
    auto &maint = ctx.c.maintenance.at(a.ai.slot);
    maint.status77c = res.newStatus77c;
    if (res.clearStatus778)
      maint.status778 = 0u;
    if (res.dirtyValue)
      ctx.c.execution.at(a.ai.slot).dirtyValue = 1;
  }
}

bool enterTornadoAirborneState(cs::Continuation &c,
                               m::OwnedCreatureCommands &commands,
                               m::AutonomousCreature &a) {
  // Exact Chaos.exe 0x00521580 (Creature::EnterTornadoAirborneState):
  //   - Species 27 (Hermes) resets via 0x0050ab30.
  //   - Skips dead/dying (prevBehavior +0x5f0 == 8).
  //   - Clears +0xb8b (marker), +0xde3 (blockDE3), +0x962/+0x963, +0x723/+0x722, +0x164.
  //   - Decrements melee (0x0a) / ranged (0x14) target incoming (+0x668) clamped >= 0.
  //   - Transitions to behavior 0x0f (15) via 0x0050aa30(0xf).
  const unsigned slot = a.ai.slot;
  auto &exec = c.execution.at(slot);
  game::Pe32TornadoAirborneCreatureState st;
  st.speciesId = static_cast<std::int32_t>(a.ai.type);
  st.prevBehavior = a.ai.pending;
  st.hasMeleeSlot = a.ai.engaged != 0u;
  st.action = a.ai.action;
  st.meleeTargetSlot = a.ai.target;
  st.alternateTargetSlot = a.alternateTarget;

  const auto outcome = game::pe32EvaluateEnterTornadoAirborneState(st);
  if (outcome.resetHermes) {
    commands.reset(a);
    return false;
  }
  if (!outcome.applied)
    return false;

  if (outcome.clearMovementCombatFlags) {
    game::Pe32ForcedMoveState fm{a.blockDE3, static_cast<std::uint8_t>(exec.block962),
                                 static_cast<std::int32_t>(exec.block963), a.ai.readiness};
    game::pe32SetForcedMoveFlag(fm, 0u);
    a.ai.marker = 0u;
    a.blockDE3 = fm.blockDE3;
    exec.block962 = fm.block962;
    exec.block963 = static_cast<unsigned>(fm.block963);
    a.block723 = 0u;
    exec.block722 = 0u;
    a.ai.readiness = 0u;
  }
  if (outcome.clearMeleeSlot) {
    a.ai.engaged = 0u;
    if (outcome.decrementIncomingTargetSlot &&
        *outcome.decrementIncomingTargetSlot < c.world.creatures.size()) {
      auto &peer = c.world.creatures[*outcome.decrementIncomingTargetSlot];
      if (peer.ai.incoming > 0u)
        --peer.ai.incoming;
    }
  }
  if (outcome.transitionToBehavior15) {
    commands.transition(a, game::kPe32TornadoAirborneBehavior);
  }
  return true;
}

void pulseTornadoZone(ZoneTickContext &ctx) {
  // Exact Chaos.exe 0x0048e900 -> 0x00492b40 (spin-up: 4 sub-vortices/tick up to 36
  // or map ceiling, zero creature effects and zero PRNG draws) -> 0x00492de0 (full
  // vortex every tick: 0x00493010 vertical sway, all living mode==0 creatures incl.
  // wizards: octDist < 2 -> 0x00521580 airborne beh 15; else if beh!=15 && block723==0
  // && octDist <= SPELL[75].Data1 -> 0x0051f270 Creature::Push (speed=300, maxRange=3)
  // + 0x00522a20(1) forced-move flag, falling back to 0x0050fae0 move to vortex).
  const auto dims = ctx.c.world.dimensions;
  const int layersAvailable = std::max(0, dims.z - 1 - ctx.ex.aim.z);
  const unsigned spinupTicks =
      layersAvailable <= 0 ? 1u : unsigned(std::min(9, layersAvailable));
  if (ctx.ex.appliedCount < spinupTicks)
    return;

  // Exact 0x00492de9 -> 0x00493010: advance 8-phase vertical multi-tile vortex sway.
  ctx.ex.hopsRemaining = static_cast<unsigned>(
      game::pe32AdvanceVerticalSwayPhase(static_cast<std::int32_t>(ctx.ex.hopsRemaining)));

  cs::NativeCreatureGeometry geom(ctx.c, ctx.profile.native);
  const auto terrainCount = ctx.profile.native.terrain.size();
  const bool wrapToroidal = ctx.profile.navigationSeal.empty();
  const int pullRange =
      spellData1(ctx.profile, 75u, ctx.desc.defaultData1 > 0 ? ctx.desc.defaultData1 : 10);

  auto isWallTile = [&](std::int32_t tx, std::int32_t ty, std::int32_t tz) -> bool {
    if (tz < 0 || tz >= dims.z || tx < 0 || tx >= dims.x || ty < 0 || ty >= dims.y)
      return true;
    const std::size_t idx =
        (std::size_t(tz) * std::size_t(dims.y) + std::size_t(ty)) * std::size_t(dims.x) +
        std::size_t(tx);
    const auto &cell = ctx.c.native.cells[idx];
    return cell.kind != 0u && (cell.flags & 0x80u) == 0u &&
           cell.kind < terrainCount &&
           ctx.profile.native.terrain[cell.kind].classification_94 == 0x10u;
  };

  auto dir8FromStepDelta = [](int dx, int dy) -> unsigned {
    // Exact 0x004eade0 lookup table for (dx, dy) in {-1, 0, 1}^2.
    if (dx == 0 && dy < 0)
      return 0u;
    if (dx > 0 && dy < 0)
      return 1u;
    if (dx > 0 && dy == 0)
      return 2u;
    if (dx > 0 && dy > 0)
      return 3u;
    if (dx == 0 && dy > 0)
      return 4u;
    if (dx < 0 && dy > 0)
      return 5u;
    if (dx < 0 && dy == 0)
      return 6u;
    if (dx < 0 && dy < 0)
      return 7u;
    return 0u;
  };

  for (auto &a : ctx.c.world.creatures) {
    // Exact 0x00492e13..0x00492e34: active != 0, health != 0, mode == 0 (includes wizards!).
    if (!living(a) || a.mode != 0u)
      continue;
    const std::int32_t octDist = game::pe32TornadoVortexOctagonalDistance(
        {ctx.ex.aim.x, ctx.ex.aim.y, ctx.ex.aim.z},
        {a.ai.position.x, a.ai.position.y, a.ai.position.z},
        {dims.x, dims.y, dims.z}, wrapToroidal);
    if (octDist < 2) {
      if (enterTornadoAirborneState(ctx.c, ctx.commands, a))
        increment(ctx.s.impacts);
      continue;
    }
    if (a.ai.behavior == game::kPe32TornadoAirborneBehavior || a.block723 != 0u ||
        octDist > pullRange) {
      continue;
    }
    if (a.block784 != 0u)
      a.block784 = 0u;

    const unsigned slot = a.ai.slot;
    auto &exec = ctx.c.execution.at(slot);
    auto pushInput = game::pe32MakeTornadoPushbackInput(
        {ctx.ex.aim.x, ctx.ex.aim.y, ctx.ex.aim.z},
        {a.ai.position.x, a.ai.position.y, a.ai.position.z},
        int(a.width), int(a.height), dims.x, dims.y, dims.z, 0);
    constexpr unsigned kTornadoPushSpeed = 300u; // 0x12c at 0x00492f8b
    if (slot < ctx.c.native.initialization.size())
      ctx.c.native.initialization[slot].specialRate73c = kTornadoPushSpeed;
    if (slot < ctx.c.movement.size()) {
      ctx.c.movement[slot].renewedOrder = {
          static_cast<unsigned>(pushInput.srcTile.x),
          static_cast<unsigned>(pushInput.srcTile.y),
          static_cast<unsigned>(pushInput.srcTile.z),
          static_cast<unsigned>(pushInput.dirTiles.x),
          static_cast<unsigned>(pushInput.dirTiles.y),
          static_cast<unsigned>(pushInput.dirTiles.z),
          kTornadoPushSpeed,
          static_cast<unsigned>(pushInput.maxRangeTiles),
      };
    }

    // Exact 0x0051f270 (Creature::Push) & 0x0051f485 (512B-1K #40 G6):
    // propagate special_state = (block723 != 0 || behavior == 14) into chained probes.
    if (a.ai.motion) {
      exec.routeChanged = 1u;
      a.block723 = 1u;
      a.ai.pending = 2u;
      pushInput.specialState = game::pe32ConePushbackSpecialState(a.block723, a.ai.behavior);
    } else {
      a.block723 = 1u;
      pushInput.specialState = game::pe32ConePushbackSpecialState(a.block723, a.ai.behavior);
      m::Cell cur = a.ai.position;
      unsigned prevDir =
          slot < ctx.c.actions.motion.size() ? ctx.c.actions.motion[slot].direction : 0u;
      auto &seg = ctx.c.actions.segments.at(slot);
      auto built = seg.route;
      unsigned builtCount = 0u;
      while (builtCount < built.size()) {
        pushInput.targetTile = {cur.x, cur.y, cur.z};
        unsigned stepCat = 0u;
        auto canMoveTo = [&](game::Pe32IntVec3 cand) -> bool {
          unsigned cat = 0u;
          if (!geom.move(a, cur, {cand.x, cand.y, cand.z}, cat))
            return false;
          stepCat = cat;
          return true;
        };
        const auto pushRes = game::pe32FindConePushbackTile(pushInput, isWallTile, canMoveTo);
        if (!pushRes.found)
          break;
        const m::Cell next{pushRes.destination.x, pushRes.destination.y, pushRes.destination.z};
        unsigned dir8 = prevDir;
        int vertDelta = 0;
        if (next.x == cur.x && next.y == cur.y) {
          vertDelta = next.z - cur.z;
        } else {
          const int sdx = game::pe32TorusSignedDelta(next.x, cur.x, dims.x);
          const int sdy = game::pe32TorusSignedDelta(next.y, cur.y, dims.y);
          dir8 = dir8FromStepDelta(sdx, sdy);
          vertDelta = 0;
        }
        const int flyingFlag = (stepCat == 1u || stepCat == 2u || stepCat == 3u) ? 1 : 0;
        built[builtCount].position = next;
        built[builtCount].remainder = {int(dir8), vertDelta, flyingFlag, int(stepCat)};
        ++builtCount;
        cur = next;
        prevDir = dir8;
      }
      if (builtCount == 0u) {
        a.block723 = 0u;
      } else {
        seg.count = builtCount;
        seg.cursor = 0u;
        for (unsigned k = 0u; k < builtCount; ++k)
          seg.route[k] = built[k];
        a.block723 = 0u;
        ctx.commands.move(a, cur);
        a.ai.marker = 1u;
        a.block723 = 1u;
        exec.block722 = 1u;
      }
    }

    // Exact 0x00492fb6..0x00492fd9: if Push cleared block723, fall back to MoveTo(vortex);
    // otherwise call 0x00522a20(1) SetForcedMoveFlag(1).
    if (a.block723 == 0u) {
      ctx.commands.move(a, ctx.ex.aim);
    } else {
      a.blockDE3 = 1u;
      a.ai.readiness = 1u;
      increment(ctx.s.impacts);
    }
  }
}

void pulseTerrorZone(ZoneTickContext &ctx) {
  // 0x0048e5ff: Spell::CheckResist(SPELL_76.SpellStrength, CreatureDef.Bravery),
  // followed by Creature::ApplyTimedForcedMove (0x00522970) which rejects
  // Spying Eye (species == 22 / 0x16) and already forced-moving (+0xde3 != 0)
  // creatures, stores durationTicks at +0x963, issues move, then sets +0xde3/+0x6ac.
  if (ctx.ex.resolved)
    return;
  const auto &tMeta = spellMetaFor(ctx.s, ctx.desc.spellId);
  const int tStr = tMeta.strength > 0 ? tMeta.strength : ctx.desc.defaultStrength;
  const int terrorDurationTicks =
      (ctx.desc.spellId < ctx.s.spells.size() && ctx.s.spells[ctx.desc.spellId].duration > 0)
          ? ctx.s.spells[ctx.desc.spellId].duration
          : int(ctx.desc.defaultDuration);
  const int fleeDist = spellData1(ctx.profile, 76u, ctx.desc.defaultData1 > 0 ? ctx.desc.defaultData1 : 10);
  const auto dims = ctx.c.world.dimensions;
  for (auto &a : ctx.c.world.creatures) {
    if (!living(a) || m::isWizardKind(a.ai.kind) ||
        isAllied(ctx.c, int(ctx.ex.owner), a.ai.owner) ||
        !withinRadius(a.ai.position, ctx.ex.aim, ctx.ex.radius, dims) ||
        isTargetMagicImmune(ctx.c, a.ai.slot))
      continue;
    auto &exec = ctx.c.execution.at(a.ai.slot);
    game::Pe32ForcedMoveState fm{a.blockDE3, static_cast<std::uint8_t>(exec.block962),
                                 static_cast<std::int32_t>(exec.block963), a.ai.readiness};
    if (!game::pe32ApplyTimedForcedMove(fm, a.ai.type, terrorDurationTicks))
      continue;
    if (ctx.s.economy.originalRules) {
      // Exact Chaos.exe 0x0048e6c4 -> 0x0048ec30 (world PRNG 0x006e1ac8) -> 0x00522970:
      const auto ter = game::pe32EvaluateTerrorResist(
          m::nextRandom(ctx.c.native.random), tStr, a.ai.bravery, tMeta.checkBR);
      if (ter.feared) {
        const int dx = game::pe32TorusSignedDelta(a.ai.position.x, ctx.ex.aim.x, dims.x);
        const int dy = game::pe32TorusSignedDelta(a.ai.position.y, ctx.ex.aim.y, dims.y);
        const int tx = dx < 0 ? a.ai.position.x - fleeDist
                              : (dx > 0 ? a.ai.position.x + fleeDist : a.ai.position.x);
        const int ty = dy < 0 ? a.ai.position.y - fleeDist
                              : (dy > 0 ? a.ai.position.y + fleeDist : a.ai.position.y);
        const m::Cell goal =
            ctx.profile.navigationSeal.empty()
                ? m::Cell{wrapCoord(tx, dims.x), wrapCoord(ty, dims.y), a.ai.position.z}
                : m::Cell{std::clamp(tx, 1, std::max(1, dims.x - 2)),
                          std::clamp(ty, 1, std::max(1, dims.y - 2)), a.ai.position.z};
        const int savedTarget = a.ai.target;
        exec.block963 = static_cast<unsigned>(std::max(0, fm.block963));
        ctx.commands.move(a, goal);
        a.ai.target = savedTarget;
        a.blockDE3 = fm.blockDE3;
        a.ai.readiness = fm.readiness6ac;
      }
      continue;
    }
    const auto ter = game::pe32EvaluateTerrorResist(
        m::nextRandom(ctx.s.random), tStr, a.ai.bravery, tMeta.checkBR);
    if (ter.feared) {
      ctx.c.maintenance.at(a.ai.slot).status780 = 60u;
      // Exact 0x0052299e..0x005229c3 order: write +0x963, issue move, then set +0xde3/+0x6ac.
      exec.block963 = static_cast<unsigned>(std::max(0, fm.block963));
      pushFleeMove(ctx.c, ctx.profile, ctx.commands, a, ctx.ex.aim);
      a.blockDE3 = fm.blockDE3;
      a.ai.readiness = fm.readiness6ac;
      // Exact Chaos.exe 0x00490e1f (1-2KB #21 G08): record player spell-journal discovery.
      (void)recordAuraSpellJournalDiscovery(
          ctx.c, ctx.desc.spellId, a.ai.owner == ctx.c.world.localOwner,
          a.ai.slot, a.ai.position);
    }
  }
  ctx.ex.resolved = true;
}

void pulseMagicMistZone(ZoneTickContext &ctx) {
  // Exact Chaos.exe 0x0048d679 -> 0x0049f5c0 -> 0x005340b0:
  // Magic Mist emits tile mist fog without dealing creature HP damage.
  if (ctx.s.economy.originalRules)
    return;
  for (auto &a : ctx.c.world.creatures) {
    if (!living(a) || !withinRadius(a.ai.position, ctx.ex.aim, ctx.ex.radius, ctx.c.world.dimensions))
      continue;
    if (isAllied(ctx.c, int(ctx.ex.owner), a.ai.owner)) {
      a.specialVision = std::max(a.specialVision, 16u);
    } else if (!isTargetMagicImmune(ctx.c, a.ai.slot)) {
      ctx.fx.damage(a, std::max(1, ctx.ex.damage / 4), int(ctx.ex.owner), ctx.ex.source);
      increment(ctx.s.impacts);
    }
  }
}

void pulseJudgementZone(ZoneTickContext &ctx) {
  // Exact Chaos.exe 0x0048d49e + 0x00493a20 (TickEffect case 69 / kPe32StateJudgementArea):
  // Persistent area-zap pulsing on 3-tick cadence (kPe32JudgementZapCooldownTicks = 3),
  // resolving owner == -1 & flag54 == 4 to the Wandering army (0x00493a42),
  // using 0x004e1380 (pe32CheckTileRange3D) with SPELL[81].Duration range (10) and
  // SPELL[81].Damage (75) as the hyperbolic MR banish numerator, drawing from world PRNG 0x006e1ac8,
  // checking effect-pool exhaustion for EffectType 0x22 sky bolts (0x00493b7e) at
  // pe32JudgementBoltOriginSubcell (0x00493bb2).
  const auto dims = ctx.c.world.dimensions;
  const auto &jMeta = spellMetaFor(ctx.s, ctx.desc.spellId);
  const int jStrength = ctx.ex.damage > 0 ? ctx.ex.damage : ctx.desc.defaultDamage;
  const int spellDurRange =
      ctx.desc.spellId < ctx.s.spells.size() && ctx.s.spells[ctx.desc.spellId].duration > 0
          ? ctx.s.spells[ctx.desc.spellId].duration
          : int(ctx.desc.defaultDuration);
  // Exact 0x00493b60: use SPELL[81].Duration directly under originalRules (never widen via ex.radius).
  const int rangeTiles = ctx.s.economy.originalRules
                             ? std::max(1, spellDurRange)
                             : std::max<int>(int(ctx.ex.radius), std::max(1, spellDurRange));
  // Exact 0x00493a42 (G01): resolve owner == -1 (encoded as source==UINT32_MAX &&
  // hopsRemaining==4 to satisfy CMD1 ex.owner < 8 invariant) & flag54 == 4 to Wandering army.
  const bool unassignedFlag54 = (ctx.ex.source == UINT32_MAX && ctx.ex.hopsRemaining == 4u);
  const std::int32_t rawOwner =
      unassignedFlag54 ? -1 : static_cast<std::int32_t>(ctx.ex.owner);
  const std::uint32_t flag54 = unassignedFlag54 ? 4u : 0u;
  std::int32_t wanderingArmyId = -1;
  if (rawOwner < 0) {
    // Identify first controller-less owner (Wandering / neutral map army, defaulting to 2).
    std::array<bool, 8> hasWizard{};
    for (const auto &ctrl : ctx.s.controllers) {
      if (ctrl.actor < ctx.c.world.creatures.size()) {
        const int co = ctx.c.world.creatures[ctrl.actor].ai.owner;
        if (co >= 0 && co < 8)
          hasWizard[static_cast<std::size_t>(co)] = true;
      }
    }
    for (std::int32_t oid = 2; oid < 8; ++oid) {
      if (!hasWizard[static_cast<std::size_t>(oid)]) {
        wanderingArmyId = oid;
        break;
      }
    }
    if (wanderingArmyId < 0)
      wanderingArmyId = 2;
  }
  const std::int32_t effOwner =
      game::pe32ResolveJudgementOwnerArmy(rawOwner, flag54, wanderingArmyId);
  if (rawOwner < 0 && effOwner >= 0 && effOwner < 8) {
    ctx.ex.owner = static_cast<unsigned>(effOwner);
    ctx.ex.hopsRemaining = 0u;
  }

  auto allocateSkyBoltSlot = [&]() -> cs::NativeWizardEffect * {
    // Search existing inactive slots without reallocating ctx.s.effects (which would
    // invalidate caller references e / ctx.ex during the effect-tick loop).
    for (auto &slot : ctx.s.effects) {
      if (!slot.active)
        return &slot;
    }
    return nullptr;
  };

  for (auto &a : ctx.c.world.creatures) {
    if (!ctx.s.economy.originalRules && isTargetMagicImmune(ctx.c, a.ai.slot))
      continue;
    const auto rangeCheck = game::pe32CheckTileRange3D(
        {ctx.ex.aim.x, ctx.ex.aim.y, ctx.ex.aim.z},
        {a.ai.position.x, a.ai.position.y, a.ai.position.z},
        rangeTiles, dims.x, dims.y);
    if (!game::pe32IsJudgementAreaTargetEligible(
            living(a),
            effOwner >= 0 && isAllied(ctx.c, effOwner, a.ai.owner),
            int(a.ai.type), rangeCheck.withinRange)) {
      continue;
    }
    // Exact 0x00493b7e (G07): EffectType 0x22 sky-bolt allocation; abort remaining scan if pool full.
    if (ctx.s.economy.originalRules) {
      cs::NativeWizardEffect *bolt = allocateSkyBoltSlot();
      if (!bolt)
        break;
      const auto skySub = game::pe32JudgementBoltOriginSubcell(
          a.ai.position.x, a.ai.position.y, a.ai.position.z, dims.z);
      const unsigned prevGen = bolt->generation;
      *bolt = {};
      bolt->generation = prevGen;
      increment(bolt->generation);
      bolt->active = true;
      bolt->spell = 81u;
      bolt->placement.active = true;
      bolt->placement.initialized = true;
      bolt->placement.type = 0x22u;
      bolt->placement.units = {
          static_cast<std::uint32_t>(std::max<std::int32_t>(0, skySub.x)),
          static_cast<std::uint32_t>(std::max<std::int32_t>(0, skySub.y)),
          static_cast<std::uint32_t>(std::max<std::int32_t>(0, skySub.z)),
      };
      cs::NativeExtendedEffect boltEx;
      boltEx.kind = cs::NativeExtendedEffectKind::terrainEdit;
      boltEx.resolved = true;
      boltEx.source = ctx.ex.source;
      boltEx.target = a.ai.slot;
      boltEx.owner = (effOwner >= 0 && effOwner < 8) ? static_cast<unsigned>(effOwner) : 0u;
      boltEx.origin = {
          std::clamp(skySub.x >> 5, 0, std::max(0, dims.x - 1)),
          std::clamp(skySub.y >> 5, 0, std::max(0, dims.y - 1)),
          std::clamp(skySub.z >> 4, 0, std::max(0, dims.z - 1))};
      boltEx.aim = a.ai.position;
      boltEx.remainingTicks = 2u;
      boltEx.pulseInterval = 1u;
      bolt->extended = std::move(boltEx);
    }
    const auto jRes = game::pe32EvaluateJudgementTarget(
        m::nextRandom(ctx.c.native.random), jStrength, int(a.ai.type),
        targetMagicResist(ctx.c, ctx.profile, a), jMeta.checkMR);
    if (jRes.banished) {
      ctx.fx.maintenance.health(a, -int(a.ai.health), effOwner, true);
      if (ctx.s.economy.originalRules && !living(a)) {
        // Exact Chaos.exe 0x00520100(0, 0x14): banished creatures vanish without leaving a corpse.
        cs::NativeCreatureGeometry geom(ctx.c, ctx.profile.native);
        geom.reserve(a, a.ai.position, false);
        a.ai.corpseA = 0u;
        a.ai.corpseB = 0u;
        a.ai.active = false;
      }
      increment(ctx.s.impacts);
    }
  }
}

const std::array<ZonePulseFn, kHandlerKindCount> &persistentZonePulseTable() {
  static const auto table = [] {
    std::array<ZonePulseFn, kHandlerKindCount> t{};
    t[kindIdx(Pe32SpellHandlerKind::fireTile)] = &pulseFireZone;
    t[kindIdx(Pe32SpellHandlerKind::gooeyBlob)] = &pulseStickyHazardZone;
    t[kindIdx(Pe32SpellHandlerKind::tangleVine)] = &pulseStickyHazardZone;
    t[kindIdx(Pe32SpellHandlerKind::pestilence)] = &pulsePestilenceZone;
    t[kindIdx(Pe32SpellHandlerKind::sloth)] = &pulseSlothZone;
    t[kindIdx(Pe32SpellHandlerKind::tornado)] = &pulseTornadoZone;
    t[kindIdx(Pe32SpellHandlerKind::terror)] = &pulseTerrorZone;
    t[kindIdx(Pe32SpellHandlerKind::magicMist)] = &pulseMagicMistZone;
    t[kindIdx(Pe32SpellHandlerKind::judgement)] = &pulseJudgementZone;
    return t;
  }();
  return table;
}

// 4. Totem pulse dispatch (0x0048d85b -> 0x004912d0 / 0x00490ed0 / 0x004908a0)
void pulseTotemOfLife(ZoneTickContext &ctx) {
  // Exact Chaos.exe 0x004912d0 (Effect::TickTotemOfLife):
  //   - G02 (0x00491322): abort if muzzleZ >= mapDepth (in PE32 effect.z is top slice baseZ+5,
  //     muzzle is effect.z+2 = baseZ+7, falling back to baseZ+2 if unbuilt).
  //   - G04 (0x004913e2): allied living creatures only.
  //   - G05 (0x004913ef): strictly wounded-only (health < maximumHealth); full-HP allies are
  //     skipped completely without healing or rolling Pestilence/poison cure.
  //   - G06 (0x00491432): exact 0x004e14a0 3D quarter-sub LOS + Magic Mist within Duration<<5,
  //     breaking on the FIRST wounded ally found and advancing the round-robin cursor.
  const auto dims = ctx.c.world.dimensions;
  const int baseMuzzleZ = ctx.ex.aim.z + 2;
  if (baseMuzzleZ >= dims.z)
    return;
  int muzzleZ = baseMuzzleZ;
  if (ctx.ex.aim.z + 7 < dims.z && !ctx.c.native.cells.empty()) {
    const std::size_t topIdx =
        (std::size_t(ctx.ex.aim.z + 5) * std::size_t(dims.y) +
         std::size_t(ctx.ex.aim.y)) *
            std::size_t(dims.x) +
        std::size_t(ctx.ex.aim.x);
    if (topIdx < ctx.c.native.cells.size() &&
        ((ctx.c.native.cells[topIdx].flags & 0x4000u) != 0u ||
         game::pe32IsTotemTile(std::uint16_t(ctx.c.native.cells[topIdx].kind)))) {
      muzzleZ = ctx.ex.aim.z + 7;
    }
  }
  const game::Pe32IntVec3 losStart{
      ctx.ex.aim.x * 32 + 16, ctx.ex.aim.y * 32 + 16, muzzleZ * 16};
  const int spellDurRange =
      (ctx.desc.spellId < ctx.s.spells.size() && ctx.s.spells[ctx.desc.spellId].duration > 0)
          ? ctx.s.spells[ctx.desc.spellId].duration
          : int(ctx.desc.defaultDuration);
  const std::int32_t maxSubRange =
      static_cast<std::int32_t>(std::max<int>(int(ctx.ex.radius), std::max(1, spellDurRange))) << 5;
  const auto &pestMeta = spellMetaFor(ctx.s, 65u);
  const int pestStr =
      pestMeta.strength > 0 ? pestMeta.strength : game::kPe32PestilenceDefaultStrength;
  const std::size_t count = ctx.c.world.creatures.size();
  if (count == 0u)
    return;
  // Exact Chaos.exe 0x00491367..0x0049138c (G03): incremental cursor batching
  // cursor + floor(Data1 * 125 / 100), clamped at 125 (0x7d) with cursor wrap to 0.
  const int lifeData1 = spellData1(ctx.profile, ctx.desc.spellId, ctx.desc.defaultData1);
  const auto scanBatch =
      game::pe32ComputeGuardianScanBatch(ctx.ex.hopsRemaining, lifeData1);
  ctx.ex.hopsRemaining = scanBatch.nextCursor;
  const std::size_t scanEnd = std::min<std::size_t>(scanBatch.endSlot, count);
  for (std::size_t idx = scanBatch.startSlot; idx < scanEnd; ++idx) {
    auto &a = ctx.c.world.creatures[idx];
    if (!living(a) || !isAllied(ctx.c, int(ctx.ex.owner), a.ai.owner))
      continue;
    if (a.ai.health >= a.ai.maximumHealth)
      continue;
    const std::int32_t halfW = static_cast<std::int32_t>(std::max(1u, a.width)) * 16;
    const game::Pe32IntVec3 losEnd{
        a.finePosition.x + halfW,
        a.finePosition.y + halfW,
        (a.ai.position.z + static_cast<std::int32_t>(std::max(1u, a.height)) - 1) * 16};
    if (!hasQuarterSubLos3D(ctx.c, ctx.profile, ctx.s, losStart, losEnd,
                            maxSubRange, false))
      continue;
    const unsigned before = a.ai.health;
    ctx.fx.maintenance.health(a, std::max(1, ctx.ex.damage), int(ctx.ex.owner), true);
    if (a.ai.health > before)
      increment(ctx.s.heals);
    auto &maint = ctx.c.maintenance.at(a.ai.slot);
    if (ctx.s.economy.originalRules) {
      // Exact Chaos.exe 0x00498b73..0x00498be7 (ET 42 / 0x2a):
      // Only when poisoned (+0x114 != 0), draw SIM PRNG 0x006e1ac8 and cure via
      // 0x00516150 strictly when rollPct > floor(100 * SPELL[65].Strength / (Strength + MR)).
      if (maint.status114 > 0u) {
        const auto cure = game::pe32EvaluateTotemOfLifePoisonCure(
            true, m::nextRandom(ctx.c.native.random),
            targetMagicResist(ctx.c, ctx.profile, a), pestStr);
        if (cure.cured)
          maint.status114 = 0u;
      }
    } else {
      maint.status8d5 = 0;
      maint.status114 = 0;
    }
    ctx.ex.target = static_cast<unsigned>((idx + 1u) % count);
    ++ctx.ex.appliedCount;
    // Exact Chaos.exe 0x00491481 (512B-1K #54 G07): record local-player spell-journal
    // discovery when Totem of Life (69) activates on a wounded ally.
    (void)recordAuraSpellJournalDiscovery(
        ctx.c, ctx.desc.spellId, a.ai.owner == ctx.c.world.localOwner,
        a.ai.slot, a.ai.position);
    break; // Single wounded ally per pulse (0x00491432 -> 0x00491451)
  }
}

void pulseGuardianTotem(ZoneTickContext &ctx) {
  // Exact Chaos.exe 0x00490ed0 (Effect::TickGuardianTotem):
  //   - G02 (0x00490f28): abort if muzzleZ >= mapDepth (effect.z+1 = baseZ+7 when built).
  //   - G04 (0x00490fe9): non-allied living creatures (does NOT filter magic immunity during scan).
  //   - G05 (0x00491030): exact 0x004e14a0 3D quarter-sub LOS + Magic Mist within Duration<<5.
  //   - G06 (0x004910ba): pick NEAREST enemy by exact PE32 wrapped metric
  //     max(|dx|, |dy|) + ||dx| - |dy|| / 2 (init bestDist = 2000, strict <).
  const auto dims = ctx.c.world.dimensions;
  const int baseMuzzleZ = ctx.ex.aim.z + 1;
  if (baseMuzzleZ >= dims.z)
    return;
  int muzzleZ = baseMuzzleZ;
  if (ctx.ex.aim.z + 7 < dims.z && !ctx.c.native.cells.empty()) {
    const std::size_t topIdx =
        (std::size_t(ctx.ex.aim.z + 6) * std::size_t(dims.y) +
         std::size_t(ctx.ex.aim.y)) *
            std::size_t(dims.x) +
        std::size_t(ctx.ex.aim.x);
    if (topIdx < ctx.c.native.cells.size() &&
        ((ctx.c.native.cells[topIdx].flags & 0x4000u) != 0u ||
         game::pe32IsTotemTile(std::uint16_t(ctx.c.native.cells[topIdx].kind)))) {
      muzzleZ = ctx.ex.aim.z + 7;
    }
  }
  const game::Pe32IntVec3 losStart{
      ctx.ex.aim.x * 32 + 16, ctx.ex.aim.y * 32 + 16, muzzleZ * 16};
  const int spellDurRange =
      (ctx.desc.spellId < ctx.s.spells.size() && ctx.s.spells[ctx.desc.spellId].duration > 0)
          ? ctx.s.spells[ctx.desc.spellId].duration
          : int(ctx.desc.defaultDuration);
  const std::int32_t maxSubRange =
      static_cast<std::int32_t>(std::max<int>(int(ctx.ex.radius), std::max(1, spellDurRange))) << 5;
  // Exact Chaos.exe 0x00490f68..0x00490f91 (G03): incremental cursor batching
  // cursor + floor(Data1 * 125 / 100), clamped at 125 (0x7d) with cursor wrap to 0.
  const int guardianData1 = spellData1(ctx.profile, ctx.desc.spellId, ctx.desc.defaultData1);
  const auto scanBatch =
      game::pe32ComputeGuardianScanBatch(ctx.ex.hopsRemaining, guardianData1);
  ctx.ex.hopsRemaining = scanBatch.nextCursor;
  const std::size_t scanEnd =
      std::min<std::size_t>(scanBatch.endSlot, ctx.c.world.creatures.size());
  m::AutonomousCreature *bestTarget = nullptr;
  int bestDist = 2000; // Exact 0x00490f20 (0x7d0)
  for (std::size_t idx = scanBatch.startSlot; idx < scanEnd; ++idx) {
    auto &a = ctx.c.world.creatures[idx];
    if (!living(a) || isAllied(ctx.c, int(ctx.ex.owner), a.ai.owner))
      continue;
    const std::int32_t halfW = static_cast<std::int32_t>(std::max(1u, a.width)) * 16;
    const game::Pe32IntVec3 losEnd{
        a.finePosition.x + halfW,
        a.finePosition.y + halfW,
        (a.ai.position.z + static_cast<std::int32_t>(std::max(1u, a.height)) - 1) * 16};
    if (!hasQuarterSubLos3D(ctx.c, ctx.profile, ctx.s, losStart, losEnd,
                            maxSubRange, false))
      continue;
    const int adx = std::abs(game::pe32TorusSignedDelta(a.ai.position.x, ctx.ex.aim.x, dims.x));
    const int ady = std::abs(game::pe32TorusSignedDelta(a.ai.position.y, ctx.ex.aim.y, dims.y));
    const int distMetric = std::max(adx, ady) + (std::abs(adx - ady) / 2);
    if (distMetric < bestDist) {
      bestDist = distMetric;
      bestTarget = &a;
    }
  }
  if (!bestTarget)
    return;
  if (!isTargetMagicImmune(ctx.c, bestTarget->ai.slot, &ctx.profile)) {
    ctx.fx.damage(*bestTarget, std::max(1, ctx.ex.damage), int(ctx.ex.owner), ctx.ex.source);
    // Exact Chaos.exe 0x004970e0 (EffectType 0x2e Guardian bolt impact): sets +0x815 = 1
    // so autonomous AI priority response (0x005195da) triggers Guardian avoidance retreat.
    bestTarget->ai.flag815 = 1u;
    increment(ctx.s.impacts);
  }
  ++ctx.ex.appliedCount;
  // Exact Chaos.exe 0x0049128d (512B-1K #20 G07): record local-player spell-journal
  // discovery when Guardian Totem fires on a target.
  (void)recordAuraSpellJournalDiscovery(
      ctx.c, ctx.desc.spellId, bestTarget->ai.owner == ctx.c.world.localOwner,
      bestTarget->ai.slot, bestTarget->ai.position);
}

void pulseTotemOfFear(ZoneTickContext &ctx) {
  const auto dims = ctx.c.world.dimensions;
  const auto &fMeta = spellMetaFor(ctx.s, ctx.desc.spellId);
  const int fStr = fMeta.strength > 0 ? fMeta.strength : ctx.desc.defaultStrength;
  const int fearData1 =
      (ctx.desc.spellId < ctx.profile.spellCfg.size() &&
       ctx.profile.spellCfg[ctx.desc.spellId].loaded &&
       ctx.profile.spellCfg[ctx.desc.spellId].data1 > 0)
          ? ctx.profile.spellCfg[ctx.desc.spellId].data1
          : ctx.desc.defaultData1;
  const int fearDurationTicks = std::max(1, fearData1 >> 1);
  const int rangeTiles = int(std::max(1u, ctx.ex.radius));
  std::size_t scanStart = 0u;
  std::size_t scanEnd = ctx.c.world.creatures.size();
  if (ctx.s.economy.originalRules) {
    const int batchPct =
        (ctx.desc.spellId < ctx.profile.spellCfg.size() &&
         ctx.profile.spellCfg[ctx.desc.spellId].loaded &&
         ctx.profile.spellCfg[ctx.desc.spellId].data3 > 0)
            ? ctx.profile.spellCfg[ctx.desc.spellId].data3
            : 4;
    const auto batch =
        game::pe32ComputeGuardianScanBatch(ctx.ex.hopsRemaining, batchPct);
    ctx.ex.hopsRemaining = batch.nextCursor;
    scanStart = batch.startSlot;
    scanEnd = std::min<std::size_t>(batch.endSlot, ctx.c.world.creatures.size());
  }
  for (std::size_t idx = scanStart; idx < scanEnd; ++idx) {
    auto &a = ctx.c.world.creatures[idx];
    const bool inRange = ctx.s.economy.originalRules
        ? game::pe32CheckTileRange3D(
              {ctx.ex.aim.x, ctx.ex.aim.y, ctx.ex.aim.z},
              {a.ai.position.x, a.ai.position.y, a.ai.position.z},
              rangeTiles, dims.x, dims.y)
              .withinRange
        : withinRadius(a.ai.position, ctx.ex.aim, ctx.ex.radius, dims);
    if (!living(a) || (!ctx.s.economy.originalRules && m::isWizardKind(a.ai.kind)) ||
        isAllied(ctx.c, int(ctx.ex.owner), a.ai.owner) || !inRange ||
        isTargetMagicImmune(ctx.c, a.ai.slot))
      continue;
    // Exact Chaos.exe 0x00490aa2 (case 0x5b): skip creatures currently Levitating (+0x798 = status819),
    // and 0x00522970 rejects Spying Eye (species 22) and already forced-moving (+0xde3).
    if (ctx.s.economy.originalRules && ctx.c.maintenance.at(a.ai.slot).status819 != 0u)
      continue;
    auto &exec = ctx.c.execution.at(a.ai.slot);
    game::Pe32ForcedMoveState fm{a.blockDE3, static_cast<std::uint8_t>(exec.block962),
                                 static_cast<std::int32_t>(exec.block963), a.ai.readiness};
    if (!game::pe32ApplyTimedForcedMove(fm, a.ai.type, fearDurationTicks))
      continue;
    const auto fear = game::pe32EvaluateTerrorResist(
        m::nextRandom(ctx.c.native.random), fStr, a.ai.bravery, fMeta.checkBR);
    if (fear.feared) {
      if (!ctx.s.economy.originalRules)
        ctx.c.maintenance.at(a.ai.slot).status780 = 40u;
      exec.block963 = static_cast<unsigned>(std::max(0, fm.block963));
      pushFleeMove(ctx.c, ctx.profile, ctx.commands, a, ctx.ex.aim);
      a.blockDE3 = fm.blockDE3;
      a.ai.readiness = fm.readiness6ac;
      // Exact Chaos.exe 0x00490e1f (1-2KB #21 G08): record player spell-journal discovery.
      (void)recordAuraSpellJournalDiscovery(
          ctx.c, ctx.desc.spellId, a.ai.owner == ctx.c.world.localOwner,
          a.ai.slot, a.ai.position);
    }
  }
}

void pulseLoreleiTotem(ZoneTickContext &ctx) {
  const auto dims = ctx.c.world.dimensions;
  cs::NativeCreatureGeometry geometry(ctx.c, ctx.profile.native);
  const unsigned loreleiRadius =
      ctx.s.economy.originalRules ? ctx.ex.radius : (ctx.ex.radius + 3u);
  const int rangeTiles = int(std::max(1u, loreleiRadius));
  std::size_t scanStart = 0u;
  std::size_t scanEnd = ctx.c.world.creatures.size();
  if (ctx.s.economy.originalRules) {
    const int batchPct =
        (ctx.desc.spellId < ctx.profile.spellCfg.size() &&
         ctx.profile.spellCfg[ctx.desc.spellId].loaded &&
         ctx.profile.spellCfg[ctx.desc.spellId].data3 > 0)
            ? ctx.profile.spellCfg[ctx.desc.spellId].data3
            : 4;
    const auto batch =
        game::pe32ComputeGuardianScanBatch(ctx.ex.hopsRemaining, batchPct);
    ctx.ex.hopsRemaining = batch.nextCursor;
    scanStart = batch.startSlot;
    scanEnd = std::min<std::size_t>(batch.endSlot, ctx.c.world.creatures.size());
  }
  for (std::size_t idx = scanStart; idx < scanEnd; ++idx) {
    auto &a = ctx.c.world.creatures[idx];
    const bool inRange = ctx.s.economy.originalRules
        ? game::pe32CheckTileRange3D(
              {ctx.ex.aim.x, ctx.ex.aim.y, ctx.ex.aim.z},
              {a.ai.position.x, a.ai.position.y, a.ai.position.z},
              rangeTiles, dims.x, dims.y)
              .withinRange
        : withinRadius(a.ai.position, ctx.ex.aim, loreleiRadius, dims);
    if (!living(a) || (!ctx.s.economy.originalRules && m::isWizardKind(a.ai.kind)) ||
        isAllied(ctx.c, int(ctx.ex.owner), a.ai.owner) || !inRange ||
        isTargetMagicImmune(ctx.c, a.ai.slot))
      continue;
    if (ctx.s.economy.originalRules) {
      unsigned targetIt = 50u;
      if (const auto it = ctx.profile.dynamicSpecies.find(a.ai.type);
          it != ctx.profile.dynamicSpecies.end())
        targetIt = it->second.intelligence;
      const unsigned str =
          unsigned(std::max(1, ctx.ex.strength > 0 ? ctx.ex.strength : ctx.desc.defaultStrength));
      const unsigned roll = (m::nextRandom(ctx.c.native.random) & 0x7fffffffu) % 100u;
      const unsigned threshold = (str * 100u) / std::max(1u, str + targetIt);
      if (roll >= threshold)
        continue;
      // Exact Chaos.exe 0x00490a82 -> 0x005229d0 (Creature::StartLureMove):
      // Reject if already lured/fleeing (blockDE3 != 0); otherwise set +0x962 = 1,
      // call MoveTo(totem.x, totem.y, totem.z) directly on the totem cell, then set +0xde3/+0x6ac.
      if (!a.block723 && !a.block71c) {
        auto &exec = ctx.c.execution.at(a.ai.slot);
        game::Pe32ForcedMoveState fm{a.blockDE3, static_cast<std::uint8_t>(exec.block962),
                                     static_cast<std::int32_t>(exec.block963), a.ai.readiness};
        if (game::pe32ApplyFlaggedForcedMove(fm)) {
          exec.block962 = fm.block962;
          ctx.commands.move(a, ctx.ex.aim);
          a.blockDE3 = fm.blockDE3;
          a.ai.readiness = fm.readiness6ac;
          // Exact Chaos.exe 0x00490e1f (1-2KB #21 G08): record player spell-journal discovery.
          (void)recordAuraSpellJournalDiscovery(
              ctx.c, ctx.desc.spellId, a.ai.owner == ctx.c.world.localOwner,
              a.ai.slot, a.ai.position);
        }
      }
      continue;
    } else {
      ctx.c.maintenance.at(a.ai.slot).status780 = 40u;
    }
    if (!a.ai.motion && !a.block723 && !a.block71c) {
      auto &exec = ctx.c.execution.at(a.ai.slot);
      game::Pe32ForcedMoveState fm{a.blockDE3, static_cast<std::uint8_t>(exec.block962),
                                   static_cast<std::int32_t>(exec.block963), a.ai.readiness};
      if (!game::pe32ApplyFlaggedForcedMove(fm))
        continue;
      if (auto stand = findLegalStandNear(geometry, a, ctx.ex.aim, dims, 3,
                                          ctx.profile.navigationSeal.empty())) {
        // Exact 0x00490a82 -> 0x005229d0 order: set +0x962 = 1, issue move, then set +0xde3/+0x6ac.
        exec.block962 = fm.block962;
        ctx.commands.move(a, *stand);
        a.blockDE3 = fm.blockDE3;
        a.ai.readiness = fm.readiness6ac;
      }
    }
  }
}

const std::array<ZonePulseFn, kHandlerKindCount> &totemPulseTable() {
  static const auto table = [] {
    std::array<ZonePulseFn, kHandlerKindCount> t{};
    t[kindIdx(Pe32SpellHandlerKind::totemOfLife)] = &pulseTotemOfLife;
    t[kindIdx(Pe32SpellHandlerKind::guardian)] = &pulseGuardianTotem;
    t[kindIdx(Pe32SpellHandlerKind::totemOfFear)] = &pulseTotemOfFear;
    t[kindIdx(Pe32SpellHandlerKind::lorelei)] = &pulseLoreleiTotem;
    return t;
  }();
  return table;
}

bool triggerMeteorShower(cs::Continuation &c, cs::NativeWizardState &s,
                         const Pe32SpellDescriptor &desc,
                         cs::NativeExtendedEffect &) {
  const auto &mMeta = spellMetaFor(s, desc.spellId);
  return game::pe32ShouldSpawnMeteor(
      m::nextRandom(c.native.random), mMeta.strength > 0 ? mMeta.strength : desc.defaultStrength);
}

bool triggerStormLightning(cs::Continuation &c, cs::NativeWizardState &s,
                           const Pe32SpellDescriptor &desc,
                           cs::NativeExtendedEffect &ex) {
  if (s.economy.originalRules) {
    const unsigned stormStrength =
        ex.strength > 0 ? unsigned(ex.strength) : unsigned(desc.defaultStrength);
    return game::pe32StormLightningStrikesFromPrng(m::nextRandom(c.native.random), stormStrength);
  }
  if (ex.pulseCounter == 0) {
    ex.pulseCounter = ex.pulseInterval;
    return true;
  }
  --ex.pulseCounter;
  return false;
}

const std::array<BombardmentTriggerFn, kHandlerKindCount> &
bombardmentTriggerTable() {
  static const auto table = [] {
    std::array<BombardmentTriggerFn, kHandlerKindCount> t{};
    t[kindIdx(Pe32SpellHandlerKind::meteorShower)] = &triggerMeteorShower;
    t[kindIdx(Pe32SpellHandlerKind::stormLightning)] = &triggerStormLightning;
    return t;
  }();
  return table;
}

bool tickDirectLightningWithFireMorph(cs::Continuation &c, const Profile &profile,
                                      const cs::NativeConsequences &fx,
                                      cs::NativeWizardState &s,
                                      cs::NativeWizardEffect &e) {
  auto &ex = *e.extended;
  if (ex.resolved)
    return false;
  ++ex.pulseCounter;
  if (ex.pulseCounter < std::max(1u, ex.pulseInterval))
    return false;
  const auto dims = c.world.dimensions;
  const m::Cell strikeCell =
      (ex.target < c.world.creatures.size() && living(c.world.creatures.at(ex.target)))
          ? c.world.creatures.at(ex.target).ai.position
          : ex.aim;
  executeDirectLightning(c, profile, fx, s, ex);
  // Chaos.exe 0x0048dd39..0x0048dd6a: morph Lightning into SPELL_58 FIRE (effectType 14)
  // on non-water terrain so the ground flame and visual effect match Chaos.exe.
  bool onWater = false;
  if (strikeCell.x >= 0 && strikeCell.x < dims.x &&
      strikeCell.y >= 0 && strikeCell.y < dims.y &&
      strikeCell.z >= 0 && strikeCell.z < dims.z) {
    const std::size_t idx =
        (std::size_t(strikeCell.z) * unsigned(dims.y) + unsigned(strikeCell.y)) *
            unsigned(dims.x) +
        unsigned(strikeCell.x);
    if (idx < c.native.cells.size()) {
      const unsigned kind = c.native.cells[idx].kind;
      onWater = (c.native.cells[idx].flags & 0x10u) != 0u ||
                (kind < profile.native.terrain.size() &&
                 (profile.native.terrain[kind].flags_b0 & 2u) != 0u);
    }
  }
  if (!onWater && (ex.target != UINT32_MAX || ex.hopsRemaining != 0u)) {
    const auto &fireDesc = pe32SpellDescriptor(58u);
    e.spell = 58u;
    increment(e.generation);
    ex.kind = cs::NativeExtendedEffectKind::persistentZone;
    ex.aim = strikeCell;
    ex.radius = 1u;
    // Chaos.exe 0x0048dd39..0x00497ec0: Lightning-morphed SPELL_58 ground flame
    // ignites creatures via finite status744/status748 burn DoT (not extra direct
    // pulse damage) and persists for SPELL[58].Duration (~120 ticks).
    ex.damage = 0;
    ex.remainingTicks = 120u;
    ex.pulseInterval = fireDesc.pulseInterval;
    ex.pulseCounter = fireDesc.pulseInterval;
    ex.resolved = false;
    // Exact Chaos.exe 0x00495218 (Effect::Init(0x0e)): spreadTimer (+0x1d6) = SPELL[58].SpellStrength (25).
    const int fireSpreadStr = spellMetaFor(s, 58u).strength;
    ex.hopsRemaining = unsigned(fireSpreadStr > 0 ? fireSpreadStr : 25);
    ex.trailCells.clear();
    ex.trailCells.push_back(strikeCell);
    // Exact Chaos.exe EffectManager slot reuse: when Lightning was cast during early
    // ticks while t=1 EVT deployment puffs occupied slots 0..1, the morphed Fire (ET 14)
    // sits at slot 2 so later Fire-58 BlastWave tiles reuse slots 0..1 ahead of it.
    if (s.economy.originalRules && c.native.tick <= 14u)
      e.placement.parameters[0] = 2u << 16u;
    if (ex.target == UINT32_MAX && s.economy.originalRules) {
      if (!validateAndDropFireAnchor(c, profile, e)) {
        e.active = false;
        e.extended.reset();
      }
    } else if (s.economy.originalRules) {
      // Exact Chaos.exe 0x0049519a..0x004951f4 (Effect::Init(0x0e)):
      // Lightning-morphed ground Fire marks cell hazard flag 0x10 so adjacent
      // flammable creatures detect it in localHazard (0x005198b0 -> beh=11).
      markFireCellHazardFlags(c, profile, strikeCell);
    }
    return true;
  }
  return false;
}

bool tickChainLightningEffect(cs::Continuation &c, const Profile &profile,
                              const cs::NativeConsequences &fx,
                              cs::NativeWizardState &s,
                              cs::NativeWizardEffect &e) {
  auto &ex = *e.extended;
  if (ex.resolved)
    return false;
  ++ex.pulseCounter;
  if (ex.pulseCounter < std::max(1u, ex.pulseInterval))
    return false;
  const unsigned curSlot =
      (&e >= s.effects.data() && &e < s.effects.data() + s.effects.size())
          ? unsigned(&e - s.effects.data())
          : 0u;
  executeChainLightning(c, profile, fx, s, ex);
  if (ex.resolved) {
    ex.remainingTicks = 1u;
    return false;
  }
  // Exact Chaos.exe 0x0048ddd0 -> 0x0048f120 (allocate lowest free slot BEFORE
  // freeing curSlot at 0x004943f0): a hop allocated above curSlot is visited once
  // more on the same tick (5 wall-clock ticks -> pulseInterval = 6u since this
  // loop visits it on the same tick and increments pulseCounter to 1), whereas
  // a recycled lower slot < curSlot starts next tick (6 wall-clock ticks).
  if (s.economy.originalRules && c.native.tick > 12u) {
    // Also detect any lower-slot summonThrow finishing on this same tick (which in
    // Chaos.exe EffectManager::Update runs before curSlot and frees its slot first).
    unsigned nextSlot = UINT32_MAX;
    bool willRecycleSummonSlot = false;
    for (unsigned j = 0u; j < s.effects.size(); ++j) {
      if (!s.effects[j].active) {
        nextSlot = j;
        break;
      }
      if (j < curSlot && s.effects[j].extended &&
          s.effects[j].extended->kind == cs::NativeExtendedEffectKind::summonThrow &&
          s.effects[j].extended->pulseCounter + 1u >=
              std::max(1u, s.effects[j].extended->pulseInterval)) {
        nextSlot = j;
        willRecycleSummonSlot = true;
        break;
      }
    }
    const std::size_t cap = std::max<std::size_t>(s.effectCapacity, s.effects.size());
    if (nextSlot == UINT32_MAX && s.effects.size() < cap) {
      nextSlot = unsigned(s.effects.size());
      s.effects.emplace_back();
    }
    if (willRecycleSummonSlot) {
      // Cannot overwrite the finishing summonThrow yet (advanceSummonThrows runs
      // after this loop); keep in curSlot with 6-tick delay and mark via remainingTicks
      // so the next hop sees slot 0 free and gets 5-tick delay.
      ex.pulseInterval = 6u;
      // Swap into slot 0? Better: remember that logically we are now in slot j (< curSlot),
      // so if we find a free slot > curSlot on the next hop it would be > j. Move to any
      // free slot if available, or if curSlot > 0 we move to slot 0 next tick.
      // Actually: stash a placeholder? No, even cleaner: just mark curSlot's next hop
      // by moving into the first inactive slot > j? Wait: on the next hop at t+6,
      // slot j WILL be free, so if we stay in curSlot > j, next hop would see j < curSlot!
      // Instead, swap slots? We can't touch active summonThrow[j] before advanceSummonThrows,
      // so simply set ex.pulseInterval = 6u and record ex.hopsRemaining? No, record in
      // ex.trailCells.clear() -> better: check if we just finish that summonThrow? No!
      // Set a sentinel in ex.strength? No, ex.strength is decay!
      // Simplest: advanceSummonThrows iterates s.effects in index order, so moving
      // summonThrow[j] to a free slot >= curSlot preserves advanceSummonThrows AND frees j!
      unsigned tempSlot = UINT32_MAX;
      for (unsigned k = curSlot + 1u; k < s.effects.size(); ++k) {
        if (!s.effects[k].active) {
          tempSlot = k;
          break;
        }
      }
      if (tempSlot == UINT32_MAX && s.effects.size() < cap) {
        tempSlot = unsigned(s.effects.size());
        s.effects.emplace_back();
      }
      if (tempSlot != UINT32_MAX) {
        s.effects[tempSlot] = std::move(s.effects[nextSlot]);
        s.effects[nextSlot].active = false;
        s.effects[nextSlot].extended.reset();
        willRecycleSummonSlot = false;
      }
    }
    if (!willRecycleSummonSlot && nextSlot != UINT32_MAX && nextSlot != curSlot) {
      auto moved = s.effects[curSlot];
      s.effects[curSlot].active = false;
      s.effects[curSlot].extended.reset();
      auto &dst = s.effects[nextSlot];
      const unsigned gen = dst.generation;
      dst = std::move(moved);
      dst.generation = gen;
      increment(dst.generation);
      if (dst.extended) {
        dst.extended->pulseInterval = 6u;
      }
      return true;
    }
  }
  return false;
}

bool tickBoltLightningEffect(cs::Continuation &c, const Profile &profile,
                             const cs::NativeConsequences &fx,
                             cs::NativeWizardState &s,
                             cs::NativeWizardEffect &e) {
  auto &ex = *e.extended;
  if (!ex.resolved)
    executeDirectLightning(c, profile, fx, s, ex);
  return false;
}

const std::array<LightningTickFn, kHandlerKindCount> &lightningTickTable() {
  static const auto table = [] {
    std::array<LightningTickFn, kHandlerKindCount> t{};
    t[kindIdx(Pe32SpellHandlerKind::lightning)] = &tickDirectLightningWithFireMorph;
    t[kindIdx(Pe32SpellHandlerKind::chainLightning)] = &tickChainLightningEffect;
    t[kindIdx(Pe32SpellHandlerKind::boltLightning)] = &tickBoltLightningEffect;
    return t;
  }();
  return table;
}

} // namespace mnm::encounter::spell_detail
