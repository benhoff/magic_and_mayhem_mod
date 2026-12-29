#include "wizards_internal.hpp"
#include "spell_catalog.hpp"
#include "../../game/simulation/pe32_spatial_types.hpp"
#include "../command-session/native_facing.hpp"
#include "../command-session/native_wizards.hpp"
#include <algorithm>
#include <cmath>

namespace mnm::encounter {

int checkPe32CastAdmissible(const cs::Continuation &c, const Profile &profile,
                            unsigned caster, unsigned spell,
                            std::optional<unsigned> target, cs::model::Cell aim,
                            std::optional<cs::model::Cell> standOverride) {
  namespace m = cs::model;
  if (!c.native.wizards || caster >= c.world.creatures.size() || spell >= 104u)
    return 4;
  const auto &s = *c.native.wizards;
  const auto &casterA = c.world.creatures.at(caster);
  if (!detail::living(casterA))
    return 4;
  const auto dims = c.world.dimensions;
  const std::int32_t wSub = std::max(1, dims.x) * 32;
  const std::int32_t hSub = std::max(1, dims.y) * 32;
  const std::int32_t maxZ = std::max(0, dims.z * 16 - 1);
  auto wrapSub = [](std::int32_t v, std::int32_t span) -> std::int32_t {
    std::int32_t m = v % span;
    return m < 0 ? m + span : m;
  };
  auto cellTerrainFlagsB0 = [&](m::Cell p) -> std::uint8_t {
    if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0 || p.z < 0 || p.z >= dims.z)
      return 0u;
    const int wx = ((p.x % dims.x) + dims.x) % dims.x;
    const int wy = ((p.y % dims.y) + dims.y) % dims.y;
    auto kindAt = [&](int z) -> std::uint16_t {
      const std::size_t idx =
          (std::size_t(z) * std::size_t(dims.y) + std::size_t(wy)) *
              std::size_t(dims.x) +
          std::size_t(wx);
      return idx < c.native.cells.size() ? c.native.cells[idx].kind : 0u;
    };
    std::uint16_t tid = kindAt(p.z);
    // In native encounter, ground casts often aim at the standable air cell
    // directly above the terrain surface (kind == 0 at z, surface at z - 1).
    if (tid == 0u && p.z > 0)
      tid = kindAt(p.z - 1);
    return tid < profile.native.terrain.size()
               ? profile.native.terrain[tid].flags_b0
               : 0u;
  };

  const bool hasTarget = target.has_value() && *target < c.world.creatures.size();
  std::int32_t tx = wrapSub(aim.x * 32 + 16, wSub);
  std::int32_t ty = wrapSub(aim.y * 32 + 16, hSub);
  std::int32_t tz = std::clamp(aim.z * 16 + 8, 0, maxZ);
  if (hasTarget) {
    const auto &targetA = c.world.creatures.at(*target);
    // Exact Chaos.exe 0x0057b9dd..0x0057ba2c (CastSpell): when target->health == 0
    // (corpse), snap target fine coordinates to the corpse's tile center (x*32+16,
    // y*32+16, z*16+8) rather than adding targetA.aimXY / targetA.aimZ.
    if ((spell == 52u || (c.native.wizards && c.native.wizards->economy.originalRules)) &&
        targetA.ai.health == 0u) {
      aim = targetA.ai.position;
      tx = wrapSub(aim.x * 32 + 16, wSub);
      ty = wrapSub(aim.y * 32 + 16, hSub);
      tz = std::clamp(aim.z * 16 + 8, 0, maxZ);
    } else {
      tx = wrapSub(targetA.finePosition.x + targetA.aimXY, wSub);
      ty = wrapSub(targetA.finePosition.y + targetA.aimXY, hSub);
      tz = std::clamp(targetA.finePosition.z + targetA.aimZ, 0, maxZ);
    }
  }

  const std::int32_t baseFx =
      standOverride ? (standOverride->x * 32) : casterA.finePosition.x;
  const std::int32_t baseFy =
      standOverride ? (standOverride->y * 32) : casterA.finePosition.y;
  const std::int32_t baseFz =
      standOverride ? (standOverride->z * 16) : casterA.finePosition.z;
  const std::int32_t sx = wrapSub(baseFx + casterA.aimXY, wSub);
  const std::int32_t sy = wrapSub(baseFy + casterA.aimXY, hSub);
  const std::int32_t sz = std::clamp(baseFz + casterA.aimZ, 0, maxZ);

  const unsigned lofType =
      (spell < profile.spellCfg.size() && profile.spellCfg[spell].loaded)
          ? profile.spellCfg[spell].lofType
          : 0u;
  const int rangeTiles = spell < s.spells.size() ? s.spells[spell].range : 0;
  const int rangeFine = rangeTiles > 0 ? (rangeTiles * 32) : 0;

  if (lofType == 7u) {
    // G03 (0x0057ca6f / 0x0057cac8): LOFType 1 (LOF_STRAIGHTCAST).
    unsigned ignoreSlot = caster;
    if (hasTarget) {
      const auto &targetA = c.world.creatures.at(*target);
      if (casterA.ai.owner < 0 || casterA.ai.owner >= 8 ||
          targetA.ai.visible[unsigned(casterA.ai.owner)] == 0u) {
        return 5;
      }
      ignoreSlot = *target;
    }
    if (rangeFine > 0) {
      const int rayRc = tracePe32StraightCastRay(
          c, profile, caster, {tx, ty, tz}, rangeFine, ignoreSlot, standOverride);
      switch (rayRc) {
      case 1: return 5;
      case 2: break;
      case 3: return 6;
      case 4: return 2;
      case 5: return 3;
      default: break;
      }
    }
  } else if (lofType == 6u) {
    // G04 (0x0057ca40): LOFType 2 (LOF_THROWCAST).
    if (!hasTarget || *target != caster) {
      if (rangeFine > 0 &&
          !game::pe32IsWithinSubTileRange3D({sx, sy, sz}, {tx, ty, tz},
                                            rangeFine, dims.x, dims.y)) {
        return 5;
      }
      if (!standOverride &&
          !hasClearBallisticThrowArc(c, profile, caster, aim, spell,
                                     hasTarget ? target : std::nullopt)) {
        return 7;
      }
    }
  } else {
    // G02 (0x0057caf7): LOFType 0 (Unsummon 60 bypasses range check).
    if (spell != 60u && rangeFine > 0 &&
        !game::pe32IsWithinSubTileRange3D({sx, sy, sz}, {tx, ty, tz},
                                          rangeFine, dims.x, dims.y)) {
      return 5;
    }
  }

  // G05 (0x0057cb87): Raise Dead (52) admits active dead corpse or graveyard tile (flags_b0 & 4).
  if (spell == 52u) {
    if (hasTarget) {
      const auto &targetA = c.world.creatures.at(*target);
      if (targetA.ai.health == 0u &&
          (targetA.ai.active || targetA.ai.corpseA != 0u || targetA.ai.corpseB != 0u)) {
        return 0;
      }
    }
    const m::Cell tile{tx >> 5, ty >> 5, tz >> 4};
    return int((~cellTerrainFlagsB0(tile)) & 4u);
  }

  const unsigned rawMask =
      spell < s.spellMeta.size() ? (s.spellMeta[spell].allowedTargets & 0xffu) : 0u;
  if (hasTarget) {
    const auto &targetA = c.world.creatures.at(*target);
    // G06 (0x0057cbf9): strict same-owner for {79, 60, 54}; diplomacy matrix otherwise.
    const bool strictOwnerSpell =
        (spell == 79u || spell == 60u || spell == 54u);
    const bool allied =
        strictOwnerSpell
            ? (targetA.ai.owner == casterA.ai.owner)
            : (targetA.ai.owner == casterA.ai.owner ||
               (casterA.ai.owner >= 0 && targetA.ai.owner >= 0 &&
                unsigned(casterA.ai.owner) < c.world.relation.size() &&
                unsigned(targetA.ai.owner) <
                    c.world.relation[unsigned(casterA.ai.owner)].size() &&
                c.world.relation[unsigned(casterA.ai.owner)]
                                [unsigned(targetA.ai.owner)] != 0));
    unsigned mask = rawMask;
    if (allied) {
      mask |= 0x40u;
      if (targetA.ai.owner == casterA.ai.owner &&
          m::isWizardKind(targetA.ai.kind) && targetA.block7c == 0u)
        mask |= 0x80u;
      // G07 (0x0057cc73): refuse 9 buff/status spells on ANY allied creature with +0x7c != 0.
      if (targetA.block7c != 0u) {
        switch (spell) {
        case 41u: case 42u: case 74u: case 78u: case 79u:
        case 82u: case 83u: case 84u: case 85u:
          return 4;
        default:
          break;
        }
      }
    }
    if (rawMask == 0u)
      return 0;
    switch (mask) {
    case 0xc2u: case 0x04u: case 0x48u: case 0x4cu: case 0x0cu:
    case 0xceu: case 0x4eu: case 0x0eu: case 0x4du: case 0x0du:
    case 0x4au: case 0xcau: case 0x05u: case 0x49u: case 0xcbu:
    case 0x4bu: case 0xcfu: case 0x4fu: case 0x0fu: case 0x6cu:
    case 0x2cu:
      return 0;
    case 0x01u: case 0x41u: case 0xc1u: case 0x20u: case 0x60u:
    case 0xe0u: case 0xecu:
      return 1;
    default:
      return 4;
    }
  } else {
    if (rawMask == 0u)
      return 0;
    // G08 (0x0057ce21): ground target AllowedTargets & flags_b0 & 8 (0x20/0x2c).
    switch (rawMask) {
    case 0x02u: case 0x08u: case 0x04u: case 0x0cu: case 0x0eu: case 0x0au:
      return 4;
    case 0x20u:
    case 0x2cu: {
      const m::Cell tile{tx >> 5, ty >> 5, tz >> 4};
      return (cellTerrainFlagsB0(tile) & 8u) != 0u ? 0 : 4;
    }
    default:
      return 0;
    }
  }
}

} // namespace mnm::encounter

namespace mnm::encounter::detail {

void WizardFrame::launch(cs::NativeWizardEffect &e, const cast::CastEffectDescriptor &d) {
  auto input = d;
  input[9] = unsigned(s.spells.at(73).speed);
  initializeType3Projectile(c, input, e.placement, e.movement.movement);
}

// Native policy: only spend on a current-position shot whose first physical
// collision is its intended opponent. Original44a500 scoring/prediction is
// independent; this uses the same owned terrain/footprints as delivery.
bool WizardFrame::clearShot(unsigned source, unsigned target) {
  return clearSpellShot(c, profile, source, target);
}

void WizardFrame::createEffect(unsigned slot, unsigned type,
                               const cast::CastEffectDescriptor &d) {
  const unsigned spell = d[8];
  if (spell != 41 && spell != 42 && spell != 73) {
    createExtendedSpellEffect(c, profile, commands, fx, slot, type, d);
    return;
  }
  auto &e = s.effects.at(slot);
  need(!e.active, "wizard effect already active");
  const unsigned generation = e.generation;
  e = {};
  e.generation = generation;
  increment(e.generation);
  e.active = true;
  e.spell = spell;
  if (e.spell == 41 || e.spell == 42) {
    need(type == 11, e.spell == 41 ? "wizard Cure delivery family"
                                   : "wizard Blood Lust delivery family");
    e.cure.type = type;
    e.cure.spell = e.spell;
    e.cure.source = d[6];
    e.cure.target = d[7];
    e.cure.deliveryMode = d[10];
    e.cure.attribution = unsigned(c.world.creatures.at(d[6]).ai.owner);
    e.cure.position = {int(d[3]), int(d[4]), int(d[5])};
    startAnimation(e, e.spell == 41 ? s.cureAsset : s.bloodLustAsset,
                   e.spell == 41 ? s.cureSequence : s.bloodLustSequence);
    return;
  }
  need(e.spell == 73 && type == 3, "wizard projectile delivery family");
  e.projectile.source = e.projectile.attacker = d[6];
  e.projectile.target = d[7];
  e.projectile.attribution = unsigned(c.world.creatures.at(d[6]).ai.owner);
  e.projectile.remaining = unsigned(s.spells.at(73).duration);
  launch(e, d);
  startAnimation(e, s.projectileAsset, s.projectileSequence);
  // Exact Chaos.exe 0x00494bbd: Magic Sphere (ET 3) launch plays 0x2c6 (710).
  recordSimulationCue(
      c, {0u, c.native.tick, SimulationCueKind::effectCue, 710u, d[6], 73u,
          m::Cell{int(d[0] >> 5), int(d[1] >> 5), int(d[2] >> 4)}});
}

void WizardFrame::orientAndAnimateWizardCast(unsigned actor, m::Cell aim) {
  if (actor >= c.world.creatures.size())
    return;
  auto &caster = c.world.creatures.at(actor);
  if (!living(caster) || !m::isWizardKind(caster.ai.kind) || caster.ai.motion)
    return;
  // Only trigger cast animation when the loaded wizard ANI has a populated PE32
  // cast-release block (0x100..0x107), keeping minimal synthetic test ANIs unchanged.
  if (caster.ai.type >= profile.native.types.size())
    return;
  unsigned bodyAsset = profile.native.types[caster.ai.type].bodyAsset;
  if (const auto ovIt = c.native.actorMotionOverrides.find(actor);
      ovIt != c.native.actorMotionOverrides.end() &&
      ovIt->second.bodyAsset < profile.native.animation.size()) {
    bodyAsset = ovIt->second.bodyAsset;
  }
  if (bodyAsset >= profile.native.animation.size())
    return;
  const auto &ani = profile.native.animation[bodyAsset];
  if (0x108u >= ani.starts.size())
    return;
  const auto d = c.world.dimensions;
  const int dx = r::wrapped_difference(
      r::normalize_coordinate(aim.x, d.x), caster.ai.position.x, d.x);
  const int dy = r::wrapped_difference(
      r::normalize_coordinate(aim.y, d.y), caster.ai.position.y, d.y);
  auto &exec = c.execution.at(actor);
  // Exact Chaos.exe parity: in originalRules, wizards do not rotate facing or
  // enter action 25 on cast (leaving wizard1.ani facing intact across melee hits).
  if (!s.economy.originalRules && (dx != 0 || dy != 0)) {
    if (const auto facing =
            cs::nativeFacingFromDelta(dx, dy, profile.native.cameraTurn, exec.block722 != 0)) {
      c.actions.motion.at(actor).direction = facing->direction;
      exec.animationFacing = facing->animation;
    }
  }
  // Only enter PE32 cast-release action 25 (0x100..0x107) when all 8 directional
  // sequences in 0x100..0x107 are actually populated (e.g. celticwizard.ani, Medwizard01.ani,
  // wizard3/4.ani). Legacy wizard1/2/5/6.ani leave 0x100..0x107 empty (len 1), which would
  // stop the animation player and break camera rotation switchSequence.
  bool castBlockPopulated = true;
  for (unsigned dir = 0u; dir < 8u; ++dir) {
    if (ani.starts[0x100u + dir + 1u] - ani.starts[0x100u + dir] <= 1u) {
      castBlockPopulated = false;
      break;
    }
  }
  // Exact Chaos.exe parity: in originalRules, both player and AI wizards stay in
  // their idle/walk action (1/2) rather than transitioning to action 25.
  if (!s.economy.originalRules && castBlockPopulated && !caster.ai.motion) {
    commands.action(caster, 25u);
  }
}

namespace {

bool isPe32ThrowArcSpell(unsigned spell) {
  // Exact Chaos.exe 0x0057b710 parabolic throw-arc spells validated by 0x004e1db0.
  return cs::isSummonSpell(spell) || spell == 33u || spell == 35u ||
         spell == 38u || spell == 43u || spell == 50u || spell == 52u ||
         spell == 58u || spell == 62u || spell == 65u || spell == 68u ||
         spell == 69u || spell == 70u || spell == 75u || spell == 76u ||
         spell == 77u || spell == 81u || spell == 91u || spell == 92u ||
         spell == 93u || spell == 94u || spell == 95u || spell == 96u ||
         spell == 102u;
}

bool isBlocksAlliedBlockedSpell(unsigned spell) {
  // Exact 0x0057cc6e..0x0057ccc0: refuses all 9 spells on ANY allied creature with +0x7c != 0.
  return spell == 41u || spell == 42u || spell == 74u || spell == 78u ||
         spell == 79u || spell == 82u || spell == 83u || spell == 84u ||
         spell == 85u;
}

bool areOwnersAllied(const cs::Continuation &c, int ownerA, int ownerB) {
  return ownerA == ownerB ||
         (ownerA >= 0 && ownerB >= 0 &&
          unsigned(ownerA) < c.world.relation.size() &&
          unsigned(ownerB) < c.world.relation[unsigned(ownerA)].size() &&
          c.world.relation[unsigned(ownerA)][unsigned(ownerB)] != 0);
}

} // namespace

bool WizardFrame::checkImmediateCastAdmissibility(unsigned actor, unsigned spell,
                                                  unsigned target,
                                                  bool hasActorTarget) const {
  // Exact Chaos.exe 0x0057c730 (CheckCastAdmissible) target-ownership (G06),
  // blocked-ally (G07), and actor-target AllowedTargets validation:
  if (!s.economy.originalRules || actor >= c.world.creatures.size())
    return true;
  const auto &casterA = c.world.creatures.at(actor);
  if (target < c.world.creatures.size()) {
    const auto &targetA = c.world.creatures.at(target);
    if (((spell == 60u && targetA.ai.health > 0u) || spell == 79u) &&
        targetA.ai.owner != casterA.ai.owner)
      return false;
    // Exact 0x0057cbf6 -> 0x0057cc34: Subversion (54) treats only strict same-owner
    // targets as allied (cannot subvert own unit, may subvert third-party allies).
    if (spell == 54u && targetA.ai.owner == casterA.ai.owner)
      return false;
    const bool targetAllied =
        areOwnersAllied(c, casterA.ai.owner, targetA.ai.owner);
    if (isBlocksAlliedBlockedSpell(spell) && targetAllied &&
        targetA.block7c != 0u)
      return false;
  }

  // Exact Chaos.exe 0x0053919a -> 0x0057b710 (CastSpell):
  // Target-ownership (60/79/54) and blocked-ally (+0x7c) gates apply here;
  // AllowedTargets bitmask & flags_b0 & 8 & LOFType 1 ray-checks live in
  // checkPe32CastAdmissible (0x0057c730), NOT in CastSpell (0x0057b710).
  (void)hasActorTarget;
  return true;
}

cast::CastDescriptor WizardFrame::buildImmediateCastDescriptor(
    unsigned actor, unsigned spell, unsigned target, m::Cell aim,
    bool hasActorTarget, std::optional<m::Cell> aimFineOverride) const {
  cast::CastDescriptor descriptor{};
  descriptor[0] = spell;
  descriptor[7] = actor;
  descriptor[8] = hasActorTarget ? target : UINT32_MAX;
  if (aimFineOverride) {
    descriptor[4] = unsigned(std::max(0, aimFineOverride->x));
    descriptor[5] = unsigned(std::max(0, aimFineOverride->y));
    descriptor[6] = unsigned(std::max(0, aimFineOverride->z));
  } else {
    descriptor[4] = unsigned(aim.x * 32 + 16);
    descriptor[5] = unsigned(aim.y * 32 + 16);
    const bool groundStraightProjectile =
        !hasActorTarget &&
        (spell == 71u ||
         (!s.economy.originalRules && (spell == 62u || spell == 89u)));
    const int aimFineZ =
        groundStraightProjectile
            ? std::min<int>(aim.z * 16 + c.world.creatures.at(actor).aimZ,
                            std::max(0, c.world.dimensions.z * 16 - 1))
            : (aim.z * 16 + 8);
    descriptor[6] = unsigned(std::max(0, aimFineZ));
  }
  descriptor[9] = 1;
  descriptor[10] = UINT32_MAX;
  return descriptor;
}

bool WizardFrame::checkImmediateCastPath(
    unsigned actor, unsigned spell, unsigned target, m::Cell aim,
    bool isGround, bool isSummon, bool isThrowArcSpell,
    std::optional<m::Cell> aimFineOverride) const {
  // Exact Chaos.exe 0x0053919a -> 0x0057b710 (CastSpell): human NetClient opcode 4
  // invokes CastSpell directly without CheckCastAdmissible (0x0057c730), so it never
  // performs a 3D sub-tile range check (0x004e1400); only LOF_THROWCAST parabolic
  // throw-arc obstruction (0x004e1db0) runs inside CastSpell. AI wizards still gate
  // on CheckCastAdmissible (0x0057c730) before casting.
  const int casterOwner = c.world.creatures.at(actor).ai.owner;
  const bool humanCaster =
      casterOwner >= 0 && casterOwner < int(c.world.human.size()) &&
      c.world.human[unsigned(casterOwner)] != 0;
  if (s.economy.originalRules && humanCaster && !isSummon && !isThrowArcSpell)
    return true;
  if (s.economy.originalRules && spell == 60u)
    return true;
  bool rangeOk = (s.economy.originalRules && humanCaster);
  if (!rangeOk) {
    if (isSummon) {
      const auto &w = c.world.creatures.at(actor);
      const unsigned spellRange =
          spell < s.spells.size() && s.spells[spell].range > 0
              ? unsigned(s.spells[spell].range)
              : 7u;
      rangeOk = summonCellInRange(w.ai.position, aim, c.world.dimensions, spellRange);
    } else if (s.economy.originalRules && target < c.world.creatures.size() &&
               living(c.world.creatures.at(target))) {
      // Exact Chaos.exe 0x0057b9b9..0x0057ba20: whenever target != -1 and alive
      // (even for ground-capable spells like SPELL_38 Bury), CastSpell replaces
      // dst with target's live position before range and throw-arc checks.
      rangeOk = inRange(actor, spell, target);
    } else if (isGround || target >= c.world.creatures.size()) {
      const int r = s.spells.at(spell).range;
      if (r <= 0) {
        rangeOk = true;
      } else {
        const auto &w = c.world.creatures.at(actor);
        rangeOk =
            s.economy.originalRules
                ? game::pe32IsWithinSubTileRange3D(
                      {w.finePosition.x + w.aimXY, w.finePosition.y + w.aimXY,
                       w.finePosition.z + w.aimZ},
                      {aim.x * 32 + 16, aim.y * 32 + 16, aim.z * 16 + 8},
                      r * 32, c.world.dimensions.x, c.world.dimensions.y)
                : (unsigned(m::creatureDistance(w.ai.position, aim,
                                                c.world.dimensions)) <=
                   unsigned(r) * 2u);
      }
    } else {
      rangeOk = inRange(actor, spell, target);
    }
  }
  if (!rangeOk)
    return false;
  // Exact Chaos.exe 0x0057b710 -> 0x004e1db0 parabolic throw-arc check:
  // Blocks casts obstructed by walls/ceilings/creatures (refunding ManaCost << 8 via
  // admitCast's lower.path failure handler, except Spell 62 at 0x57bf95 which
  // exits without refunding). Whenever descriptor.target != -1 (0x0057b9b9),
  // Chaos.exe aims at target.finePosition + target.aim even for ground-flag spells.
  if (s.economy.originalRules && isThrowArcSpell &&
      !hasClearBallisticThrowArc(
          c, profile, actor, aim, spell,
          (!isSummon && target < c.world.creatures.size())
              ? std::optional<unsigned>(target)
              : std::nullopt,
          0, aimFineOverride)) {
    return false;
  }
  return true;
}

void WizardFrame::deliverImmediateCastSecondary(
    unsigned actor, unsigned spell, unsigned target, m::Cell aim, bool isSummon,
    bool isSpecialSummon, unsigned slot, unsigned type,
    const cast::CastEffectDescriptor &effect,
    std::optional<m::Cell> aimFineOverride) {
  if (isSummon) {
    if (!launchSummonThrow(actor, spell, aim, aimFineOverride)) {
      mana(actor, costs[spell] * 256u);
      return;
    }
    applySpellAlignmentBalance(s, actor, spell);
  } else if (isSpecialSummon) {
    if (!launchSpecialSummonDelivery(c, profile, commands, slot, actor, spell,
                                     target, aim, costs[spell])) {
      mana(actor, costs[spell] * 256u);
      return;
    }
    applySpellAlignmentBalance(s, actor, spell);
  } else {
    createEffect(slot, type, effect);
  }
  increment(s.casts);
}

void WizardFrame::relocateWizardForTeleport(unsigned actor, unsigned spell,
                                            m::AutonomousCreature &a,
                                            m::Cell dest) {
  if (s.economy.originalRules) {
    // Exact Chaos.exe 0x0051e850..0x0051e880 (Creature::StartTeleport) +
    // 0x0054dad0/0x0054dba0 (ColorEffect stack): a creature has a single teleport
    // destination (+0x70c..+0x718) but pushes PRINTFX_9 onto its ColorEffect stack.
    // Re-casting Teleport while already fading overwrites the destination, resets
    // the active fade timer, and queues the underneath PRINTFX_9 (hopsRemaining)
    // to fire Event 9 again after the top PRINTFX_9's 10t fade-in + 10t fade-out.
    for (auto &ef : s.effects) {
      if (ef.active && ef.spell == 55u && ef.extended &&
          ef.extended->target == a.ai.slot) {
        ef.extended->origin = a.ai.position;
        ef.extended->aim = dest;
        ef.extended->resolved = false;
        ++ef.extended->hopsRemaining;
        ef.extended->pulseCounter = pe32SpellDescriptor(55u).warmupTicks;
        ef.extended->remainingTicks = (ef.extended->hopsRemaining + 1u) * 20u + 2u;
        applySpellAlignmentBalance(s, actor, spell);
        increment(s.casts);
        return;
      }
    }
    for (auto &ef : s.effects) {
      if (!ef.active) {
        const unsigned gen = ef.generation;
        ef = {};
        ef.generation = gen;
        increment(ef.generation);
        ef.active = true;
        ef.spell = 55u;
        cs::NativeExtendedEffect ex;
        ex.kind = cs::NativeExtendedEffectKind::targetedBuff;
        ex.source = a.ai.slot;
        ex.target = a.ai.slot;
        ex.owner = unsigned(a.ai.owner);
        ex.origin = a.ai.position;
        ex.aim = dest;
        ex.damage = int(costs[55]);
        ex.pulseInterval = 1u;
        ex.pulseCounter = pe32SpellDescriptor(55u).warmupTicks;
        ex.remainingTicks = ex.pulseCounter + 2u;
        ef.extended = std::move(ex);
        applySpellAlignmentBalance(s, actor, spell);
        increment(s.casts);
        return;
      }
    }
  }
  if (!performTeleport(c, profile, commands, a.ai.slot, dest)) {
    mana(actor, costs[spell] * 256u);
    return;
  }
  applySpellAlignmentBalance(s, actor, spell);
  increment(s.casts);
}

void WizardFrame::applyImmediateCastAreaEffect(unsigned actor, unsigned spell,
                                               m::AutonomousCreature &victim) {
  // Exact Chaos.exe 0x0052018c: SPELL_90 Creature Explode has Damage=0 in spells.cfg
  // (vanish-only, no AoE blast); only apply default 50 outside originalRules.
  const int dmg = s.economy.originalRules
                      ? (spell < s.spellMeta.size() ? std::max(0, s.spellMeta[spell].damage) : 0)
                      : (spell < s.spellMeta.size() && s.spellMeta[spell].damage > 0
                             ? s.spellMeta[spell].damage
                             : 50);
  const unsigned rad = spell < s.spellMeta.size() && s.spellMeta[spell].radius > 0
                           ? s.spellMeta[spell].radius
                           : 3u;
  const int falloff = spell < s.spellMeta.size() && s.spellMeta[spell].strength > 0
                          ? s.spellMeta[spell].strength
                          : 0;
  performCreatureExplosion(c, profile, fx, actor, victim.ai.slot, dmg, rad, falloff);
  applySpellAlignmentBalance(s, actor, spell);
  increment(s.casts);
}

void WizardFrame::propagateImmediateCastObservation(unsigned actor,
                                                    unsigned spell,
                                                    unsigned target,
                                                    m::Cell aim) {
  // Exact spell observation propagation (CMD1-persisted admission.spells[sp].observed):
  // admitCast() already marks observed[owner][casterOwner] when the caster is visible;
  // also mark observation when an affected target or local impact area (within 8 tiles)
  // is seen by an owner so fog-of-war casts still inform 0x0040f1b0 spell counters.
  if (spell >= s.admission.spells.size() || actor >= c.world.creatures.size())
    return;
  const int casterOwner = c.world.creatures[actor].ai.owner;
  if (casterOwner < 0 || casterOwner >= 8)
    return;
  auto &obs = s.admission.spells[spell].observed;
  const bool hasValidTarget = target < c.world.creatures.size() && target != actor;
  for (unsigned o = 0u; o < 8u; ++o) {
    if (obs[o][unsigned(casterOwner)] != 0u)
      continue;
    bool seen = false;
    if (hasValidTarget) {
      const auto &tgt = c.world.creatures[target];
      if (tgt.ai.owner == int(o) || tgt.ai.visible[o] != 0u)
        seen = true;
    }
    if (!seen) {
      for (const auto &u : c.world.creatures) {
        if (!living(u) || u.ai.owner != int(o))
          continue;
        if (std::max(std::abs(u.ai.position.x - aim.x),
                     std::abs(u.ai.position.y - aim.y)) <= 8) {
          seen = true;
          break;
        }
      }
    }
    if (seen)
      obs[o][unsigned(casterOwner)] = 1u;
  }
}

void WizardFrame::castSpellImmediate(unsigned actor, unsigned spell, unsigned target,
                                     m::Cell aim,
                                     std::optional<m::Cell> aimFineOverride) {
  const auto before = s.casts;
  if (!s.economy.originalRules && spell == 73 && !clearShot(actor, target)) {
    increment(s.refusedCasts);
    return;
  }
  const bool isGround = cs::spellTargetsGround(spell);
  const bool isSummon = cs::isSummonSpell(spell);
  const bool isSpecialSummon = (spell == 52 || spell == 86);
  const bool isThrowArcSpell = isPe32ThrowArcSpell(spell);
  const bool hasActorTarget =
      !isSummon && spell != 55u &&
      (!isGround || spell == 52u ||
       (s.economy.originalRules && (isThrowArcSpell || spell == 71u))) &&
      target < c.world.creatures.size();

  // Exact Chaos.exe 0x0057c827 (G01): Spell 52 (Raise Dead) snaps aim coordinates
  // to the targeted corpse's tile center when target is a dead corpse (health == 0).
  if (s.economy.originalRules && spell == 52u && hasActorTarget &&
      c.world.creatures.at(target).ai.health == 0u) {
    aim = c.world.creatures.at(target).ai.position;
  }

  if (!checkImmediateCastAdmissibility(actor, spell, target, hasActorTarget)) {
    increment(s.refusedCasts);
    return;
  }
  const bool overrideTravelKind =
      s.economy.originalRules && isThrowArcSpell && spell < s.admission.spells.size();
  const int savedTravelKind =
      overrideTravelKind ? s.admission.spells[spell].travelKind : 0;
  if (overrideTravelKind) {
    // Exact Chaos.exe 0x0057c295..0x0057c3a5: LOF_THROWCAST spells run 0x004e1db0
    // through admitCast's travel == 2 path check and refund ManaCost << 8 on failure.
    s.admission.spells[spell].travelKind = 2;
  }
  s.admission.direction.at(actor) = c.actions.motion.at(actor).direction;
  const auto descriptor = buildImmediateCastDescriptor(
      actor, spell, target, aim, hasActorTarget, aimFineOverride);
  cast::CastAdmissionServices lower;
  lower.pool = [&]() -> std::optional<unsigned> {
    const unsigned poolUsed =
        s.economy.originalRules ? pe32DynamicEffectPoolUsed(s, c.native.tick, &c) : 0u;
    if (s.economy.originalRules && poolUsed >= 1875u) {
      evictPe32EffectsOnPoolFull(c, profile, s);
      return std::nullopt;
    }
    // Exact Chaos.exe EffectManager slot layout:
    //  - During ticks <= 9 while t=1 EVT deployment puffs (ET 8, 8..9 ticks) occupy
    //    the lowest slots, ET 3 Magic Bolt (73) and sky-bombardment spells (34/88)
    //    allocate above those active ET 8 puff slots.
    //  - While an active BlastWave cloud occupies lower pool slots, Cure (41)
    //    allocates above the cloud rather than stealing low slots.
    //  - At tick <= 10, early ET 7 rays (Earthbind 44) allocate slot >= 1 while
    //    t=1 EVT sparkles occupy slot 0.
    unsigned minSlot = 0u;
    if (s.economy.originalRules && spell == 41u && poolUsed >= 64u) {
      minSlot = std::min<unsigned>(
          s.effects.size() > 8u ? unsigned(s.effects.size() - 8u) : 0u, 16u);
    } else if (s.economy.originalRules && c.native.tick <= 8u &&
               (spell == 73u || spell == 88u || spell == 34u)) {
      unsigned nonWizCount = 0u;
      for (const auto &cr : c.world.creatures) {
        if (cr.ai.active && !m::isWizardKind(cr.ai.kind))
          ++nonWizCount;
      }
      if (s.effects.size() > 1u)
        minSlot = std::min<unsigned>(nonWizCount, unsigned(s.effects.size() - 1u));
    } else if (s.economy.originalRules && spell == 44u && c.native.tick <= 10u &&
               s.effects.size() > 1u) {
      minSlot = 1u;
    }
    for (unsigned i = minSlot; i < s.effects.size(); ++i)
      if (!s.effects[i].active &&
          (!s.economy.originalRules || !isPe32EffectSlotBusy(c, i)))
        return i;
    for (unsigned i = 0; i < minSlot && i < s.effects.size(); ++i)
      if (!s.effects[i].active &&
          (!s.economy.originalRules || !isPe32EffectSlotBusy(c, i)))
        return i;
    return std::nullopt;
  };
  lower.initializePath = [] {};
  lower.currentProfile = [&] {
    return std::optional<unsigned>(unsigned(c.world.localOwner));
  };
  lower.visibility = [&](auto &a, unsigned owner, unsigned) {
    if (owner < 8u && a.ai.slot < c.maintenance.size())
      c.maintenance[a.ai.slot].visibilityAge[owner] = 0u;
    recordSimulationCue(
        c, {0u, c.native.tick, SimulationCueKind::visibilityNotice, spell,
            a.ai.slot, owner, a.ai.position});
  };
  lower.containsPoint = [](const auto &a, m::Cell fine) {
    return (fine.x / 32) == a.ai.position.x &&
           (fine.y / 32) == a.ai.position.y &&
           std::abs((fine.z / 16) - a.ai.position.z) <= 1;
  };
  lower.chargeable = [](const auto &a) { return m::isWizardKind(a.ai.kind); };
  lower.ownerMessage = [&](const auto &a) {
    return a.ai.owner == c.world.localOwner;
  };
  lower.resource = [&](auto &a, unsigned delta) { mana(a.ai.slot, delta); };
  lower.insufficientOwnerMessage = [&] {
    recordSimulationCue(
        c, {0u, c.native.tick, SimulationCueKind::effectCue, 0x3f3u, actor,
            spell, aim});
  };
  lower.cue = [&](unsigned cueId, m::Cell pos) {
    recordSimulationCue(
        c, {0u, c.native.tick, SimulationCueKind::effectCue, cueId, actor,
            spell, pos});
  };
  lower.castCue = [&](unsigned spellId, m::Cell pos, unsigned flags) {
    recordSimulationCue(
        c, {0u, c.native.tick, SimulationCueKind::cast, spellId, actor, flags,
            pos});
  };
  lower.path = [&](auto, auto, auto &) {
    return checkImmediateCastPath(actor, spell, target, aim, isGround, isSummon,
                                  isThrowArcSpell, aimFineOverride);
  };
  lower.secondary = [&](unsigned slot, unsigned type, const auto &effect) {
    deliverImmediateCastSecondary(actor, spell, target, aim, isSummon,
                                  isSpecialSummon, slot, type, effect,
                                  aimFineOverride);
  };
  lower.adjust = [&](unsigned slot, const auto &, auto &dest) {
    // Exact Chaos.exe 0x0048ea10 (SPELL_55 Teleport): store the raw clicked destination
    // at cast admission and resolve Map::FindNearestValidPlacement (0x004f5230) when
    // ET 0x17 executes arrival (performTeleport), rather than mutating dest via
    // findLegalStandNear at cast start.
    if (s.economy.originalRules && spell == 55u)
      return true;
    return adjustTeleportDestination(c, profile, slot, dest);
  };
  lower.relocate = [&](auto &a, auto dest, bool) {
    relocateWizardForTeleport(actor, spell, a, dest);
  };
  lower.areaEffect = [&](auto &victim, unsigned, unsigned) {
    applyImmediateCastAreaEffect(actor, spell, victim);
  };
  const unsigned manaBefore = s.admission.resource.at(actor);
  cast::admitCast(descriptor, c.world, s.admission, lower);
  if (overrideTravelKind)
    s.admission.spells[spell].travelKind = savedTravelKind;
  if (s.economy.originalRules && spell == 90u && s.casts == before &&
      target == UINT32_MAX && s.admission.resource.at(actor) >= costs[spell] * 256u) {
    // Exact Chaos.exe 0x0057c5ee..0x0057c613 -> 0x00520174: SPELL_90 does not
    // guard target->active or target->health; re-casting at an already-exploded
    // slot (not serialized in .sav) still deducts mana and plays 1023 (0x3ff).
    if (s.admission.resource.at(actor) == manaBefore)
      mana(actor, unsigned(-int(costs[spell] * 256u)));
    recordSimulationCue(
        c, {0u, c.native.tick, SimulationCueKind::effectCue,
            1023u, actor, spell, aim});
    applySpellAlignmentBalance(s, actor, spell);
    increment(s.casts);
  }
  if (s.economy.originalRules && spell == 79u && s.casts == before &&
      target == UINT32_MAX && s.admission.resource.at(actor) < manaBefore) {
    // Exact Chaos.exe 0x0057bdd2..0x0057c618 (SPELL_79 Lucifer's Farewell):
    // when cast against an absent/dead target slot, CastSpell still deducts mana,
    // plays cast sound 749, and completes ET 11 -> ET 73 without arming a target.
    applySpellAlignmentBalance(s, actor, spell);
    increment(s.casts);
  }
  // Exact Chaos.exe 0x0057bf90..0x0057bf97 -> 0x0057c618: when SPELL_62 (Super Fireball)
  // fails the 0x004e1db0 parabolic throw-arc check, CastSpell exits WITHOUT refunding
  // the 50 mana deducted before the switch, after playing cast sound and starting
  // the wizard cast animation.
  const bool spell62UnrefundedArcFail =
      s.economy.originalRules && spell == 62u && s.casts == before &&
      s.admission.resource.at(actor) < manaBefore;
  if (s.casts == before && !spell62UnrefundedArcFail) {
    increment(s.refusedCasts);
  } else {
    if (spell62UnrefundedArcFail)
      increment(s.refusedCasts);
    propagateImmediateCastObservation(actor, spell, target, aim);
    const m::Cell castLookAim =
        (target < c.world.creatures.size() && target != actor &&
         living(c.world.creatures.at(target)))
            ? c.world.creatures.at(target).ai.position
            : aim;
    orientAndAnimateWizardCast(actor, castLookAim);
  }
}

void WizardFrame::castSpell(unsigned actor, unsigned spell, unsigned target,
                            m::Cell aim, std::optional<m::Cell> aimFineOverride) {
  // Support interruptible cast windup when spellMeta[spell].castWindup > 0.
  if (spell < s.spellMeta.size() && s.spellMeta[spell].castWindup > 0) {
    auto &ctrl = controller(actor);
    if (ctrl.pendingCast) {
      increment(s.refusedCasts);
      return;
    }
    const unsigned costFixed = costs.at(spell) * 256u;
    if (s.admission.resource.at(actor) < costFixed) {
      increment(s.refusedCasts);
      return;
    }
    cs::NativePendingCast pc;
    pc.spell = spell;
    const bool isSummon = cs::isSummonSpell(spell);
    const bool isGround = cs::spellTargetsGround(spell);
    const bool isThrowArcSpell =
        isSummon || spell == 33u || spell == 35u || spell == 38u || spell == 43u ||
        spell == 50u || spell == 52u || spell == 58u || spell == 62u || spell == 65u ||
        spell == 68u || spell == 69u || spell == 70u || spell == 75u || spell == 76u ||
        spell == 77u || spell == 81u || spell == 91u || spell == 92u || spell == 93u ||
        spell == 94u || spell == 95u || spell == 96u || spell == 102u;
    const bool hasValidActorTarget =
        !isSummon && spell != 55u &&
        (!isGround || spell == 52u || (s.economy.originalRules && isThrowArcSpell)) &&
        target < c.world.creatures.size();
    pc.target = hasValidActorTarget ? target : UINT32_MAX;
    pc.aim = aim;
    pc.startedTick = s.tick;
    pc.remainingTicks = s.spellMeta[spell].castWindup;
    pc.totalTicks = s.spellMeta[spell].castWindup;
    pc.casterHealthAtStart = c.world.creatures.at(actor).ai.health;
    pc.reservedManaFixed = 0;
    pc.targetIsActor = cs::spellTargetsActor(spell) && !isGround && hasValidActorTarget;
    ctrl.pendingCast = pc;
    return;
  }
  castSpellImmediate(actor, spell, target, aim, aimFineOverride);
}

bool WizardFrame::hasPendingBloodLust(unsigned target) const {
  return std::any_of(s.effects.begin(), s.effects.end(), [&](const auto &e) {
    return e.active && e.spell == 42 && e.cure.target == target;
  });
}

void WizardFrame::bloodLust(cs::NativeWizardEffect &e) {
  auto followTargetTop = [&](int zTileOffset) {
    if (e.cure.target >= c.world.creatures.size())
      return;
    const auto &tgt = c.world.creatures.at(e.cure.target);
    const auto dims = c.world.dimensions;
    const int aimXY = tgt.aimXY > 0 ? tgt.aimXY : (tgt.width == 1u ? 16 : 32);
    const int wSub = std::max(1, dims.x * 32);
    const int hSub = std::max(1, dims.y * 32);
    int fx = tgt.finePosition.x + aimXY;
    if (fx < 0)
      fx += wSub;
    if (fx >= wSub)
      fx -= wSub;
    int fy = tgt.finePosition.y + aimXY;
    if (fy < 0)
      fy += hSub;
    if (fy >= hSub)
      fy -= hSub;
    const int maxFz = std::max(0, (dims.z - 1) * 16);
    // Exact Chaos.exe: 0x00494ab0 SetType case 0x44 (ET 76 transition) calls
    // Effect::TrackCreature(target, -2); 0x004970e0 Tick case 0x4a calls
    // Effect::TrackCreature(target, 0).
    const int fz = std::clamp(tgt.finePosition.z + (int(tgt.height) + zTileOffset) * 16, 0, maxFz);
    e.cure.position = {fx, fy, fz};
    e.placement.units = {static_cast<unsigned>(std::max(0, fx)),
                         static_cast<unsigned>(std::max(0, fy)),
                         static_cast<unsigned>(std::max(0, fz))};
    e.placement.position = {static_cast<unsigned>(std::max(0, fx >> 5)),
                            static_cast<unsigned>(std::max(0, fy >> 5)),
                            static_cast<unsigned>(std::max(0, fz >> 4))};
  };
  if (e.cure.type == 11) {
    auto &target = c.world.creatures.at(e.cure.target);
    if (!living(target) || target.block7c) {
      e.active = false;
      return;
    }
    e.cure.type = 77;
    e.cure.cachedActor = e.cure.target;
    followTargetTop(-2);
    startAnimation(e, s.bloodLustAsset, s.bloodLustSequence);
    return;
  }
  if (s.economy.originalRules && e.cure.type == 77u) {
    // Exact Chaos.exe 0x004970e0 case 0x4a -> 0x004896b0(target, 0): track target creature
    // center XY and top Z (fineZ + height*16, clamped to (mapD-1)*16) every tick.
    followTargetTop(0);
    if (e.cure.target >= c.world.creatures.size() ||
        !living(c.world.creatures.at(e.cure.target))) {
      e.active = false;
      return;
    }
  }
  if (animate(e) == 1) {
    if (e.cure.target < c.world.creatures.size()) {
      auto &target = c.world.creatures.at(e.cure.target);
      if (living(target) && !target.block7c) {
        c.maintenance.at(e.cure.target).timer94 = unsigned(s.spells[42].duration);
        target.ai.bloodLust = true;
        c.execution.at(e.cure.target).dirtyValue = 1;
        // Exact Chaos.exe 0x0048c487: Blood Lust delivery plays 705 at target.
        recordSimulationCue(
            c, {0u, c.native.tick, SimulationCueKind::effectCue, 705u,
                e.cure.target, 42u, target.ai.position});
      }
    }
    e.active = false;
  }
}

void WizardFrame::cure(cs::NativeWizardEffect &e) {
  if (s.economy.originalRules && e.cure.type == 11u &&
      e.cure.target == UINT32_MAX) {
    // Exact Chaos.exe 0x0048b552 -> 0x00494ab0(0x4d): Cure cast on a dead/removed
    // creature slot still morphs ET 11 -> ET 77 on arrival, then ET 77 silently
    // destroys itself on the next tick (0x00499a4a..0x00499bcf).
    e.cure.type = 77u;
    startAnimation(e, s.cureAsset, s.cureSequence);
    return;
  }
  if (s.economy.originalRules && e.cure.type == 77u &&
      e.cure.target < c.world.creatures.size()) {
    // Exact Chaos.exe 0x00499a1a -> 0x004896b0(target, 0): track target creature
    // center XY (fine + aimXY) and top Z (fineZ + height*16, clamped to (mapD-1)*16)
    // on every ET 77 tick before checking liveness or stepping the swirl animation.
    const auto &tgt = c.world.creatures.at(e.cure.target);
    const auto dims = c.world.dimensions;
    const int aimXY = tgt.aimXY > 0 ? tgt.aimXY : (tgt.width == 1u ? 16 : 32);
    const int wSub = std::max(1, dims.x * 32);
    const int hSub = std::max(1, dims.y * 32);
    int fx = tgt.finePosition.x + aimXY;
    if (fx < 0)
      fx += wSub;
    if (fx >= wSub)
      fx -= wSub;
    int fy = tgt.finePosition.y + aimXY;
    if (fy < 0)
      fy += hSub;
    if (fy >= hSub)
      fy -= hSub;
    const int maxFz = std::max(0, (dims.z - 1) * 16);
    const int fz = std::clamp(tgt.finePosition.z + int(tgt.height) * 16, 0, maxFz);
    e.cure.position = {fx, fy, fz};
    e.placement.units = {static_cast<unsigned>(std::max(0, fx)),
                         static_cast<unsigned>(std::max(0, fy)),
                         static_cast<unsigned>(std::max(0, fz))};
    e.placement.position = {static_cast<unsigned>(std::max(0, fx >> 5)),
                            static_cast<unsigned>(std::max(0, fy >> 5)),
                            static_cast<unsigned>(std::max(0, fz >> 4))};
  }
  if (s.economy.originalRules && e.cure.type == 77u &&
      (e.cure.target >= c.world.creatures.size() ||
       !living(c.world.creatures.at(e.cure.target)))) {
    // Exact Chaos.exe 0x00499a4a..0x00499a5d: ET 77 checks target->active and
    // target->health every tick and destroys itself silently (0x499bcf) without
    // emitting 1011 or refunding mana if the target died or was unsummoned mid-swirl.
    e.active = false;
    return;
  }
  if (s.economy.originalRules && e.cure.type == 77u &&
      e.cure.target < c.world.creatures.size() &&
      living(c.world.creatures.at(e.cure.target))) {
    // Exact Chaos.exe 0x00499a1a..0x00499a22 -> 0x004896b0(target, 0):
    // ET 77 Cure follows the target creature at (fineX + aimXY, fineY + aimXY,
    // fineZ + height * 16) on every tick before advancing its animation.
    const auto &tgt = c.world.creatures.at(e.cure.target);
    const auto d = c.world.dimensions;
    const int spanFx = std::max(1, d.x * 32);
    const int spanFy = std::max(1, d.y * 32);
    const int maxFz = std::max(0, d.z * 16 - 1);
    auto wrapFine = [](int v, int span) {
      int r = v % span;
      return r < 0 ? r + span : r;
    };
    const int aimXY = tgt.aimXY > 0 ? tgt.aimXY : int(std::max(1u, tgt.width)) * 16;
    e.cure.position = {
        wrapFine(tgt.finePosition.x + aimXY, spanFx),
        wrapFine(tgt.finePosition.y + aimXY, spanFy),
        std::clamp(tgt.finePosition.z + int(std::max(1u, tgt.height)) * 16, 0, maxFz)};
  }
  if (e.cure.type == 77 && animate(e) != 1)
    return;
  std::vector<cast::CureActor> actors;
  for (const auto &a : c.world.creatures) {
    cast::CureActor out;
    out.health = a.ai.health;
    out.blocked = a.block7c;
    out.status = c.maintenance.at(a.ai.slot).status114;
    out.ongoingDamage = c.maintenance.at(a.ai.slot).status8d5;
    out.resource = s.admission.resource.at(a.ai.slot);
    out.visible = a.ai.visible;
    actors.push_back(out);
  }
  cast::CureServices lower;
  lower.health = [&](auto &a, int amount, unsigned owner, const auto &,
                     unsigned) {
    const auto id = unsigned(&a - actors.data());
    const unsigned before = a.health;
    fx.maintenance.health(c.world.creatures.at(id), amount, int(owner), true);
    a.health = c.world.creatures.at(id).ai.health;
    if (a.health > before)
      increment(s.heals);
  };
  lower.cleanse = [&](auto &a) {
    auto &state = c.maintenance.at(unsigned(&a - actors.data()));
    state.status114 = 0;
    state.status8d5 = 0;
    state.status78c = 0;
    a.status = 0;
    a.ongoingDamage = 0;
  };
  lower.cue = [&](unsigned cueId, auto pos) {
    const unsigned sourceSlot =
        e.cure.source < c.world.creatures.size() ? e.cure.source : 0u;
    // Exact Chaos.exe 0x0048e8cc: CureEffect position is stored in fine sub-units
    // (x*32, y*32, z*16); PlaySound3D takes tile coordinates (x>>5, y>>5, z>>4).
    recordSimulationCue(
        c, {0u, c.native.tick, SimulationCueKind::effectCue, cueId,
            sourceSlot, 41u,
            m::Cell{int(pos.x) >> 5, int(pos.y) >> 5, int(pos.z) >> 4}});
  };
  lower.feedback = [&](auto &effect, auto &target) {
    const auto targetSlot = unsigned(&target - actors.data());
    if (targetSlot < c.execution.size())
      c.execution[targetSlot].dirtyValue = 1u;
    recordSimulationCue(
        c, {0u, c.native.tick, SimulationCueKind::cureFeedback, 41u,
            targetSlot, 0u,
            m::Cell{int(effect.position.x) >> 5, int(effect.position.y) >> 5,
                    int(effect.position.z) >> 4}});
  };
  lower.transition = [&](auto &effect, unsigned type) {
    effect.type = type;
    startAnimation(e, s.cureAsset, s.cureSequence);
  };
  lower.chargeable = [&](const auto &a) {
    return m::isWizardKind(
        c.world.creatures.at(unsigned(&a - actors.data())).ai.kind);
  };
  lower.resource = [&](auto &a, unsigned delta) {
    const auto id = unsigned(&a - actors.data());
    mana(id, delta);
    a.resource = s.admission.resource[id];
  };
  lower.release = [&](auto &) { e.active = false; };
  const auto before = e.cure.type;
  cast::applyCureEffect(
      e.cure, actors, {costs[41], s.spells[41].magnitude, c.world.localOwner},
      lower);
  if (before == 77 && !actors.at(e.cure.target).blocked) {
    c.maintenance.at(e.cure.target).status8d5 =
        actors.at(e.cure.target).ongoingDamage;
    e.active = false;
  }
}

void WizardFrame::advanceWizardProjectileAtSlot(unsigned i) {
  if (i >= s.effects.size())
    return;
  auto &e = s.effects[i];
  if (!e.active || e.extended || e.spell != 73)
    return;
  SparseType3ProjectilePool pool(c, s.effectCapacity);
  pool.addSlot(i, e.placement, c);
  std::vector<cast::ProjectileActor> targets;
  targets.reserve(c.world.creatures.size());
  for (const auto &a : c.world.creatures)
    targets.push_back(
        {a.ai.health, a.ai.recent, unsigned(a.ai.age), a.ai.visible});
  cast::ProjectileServices lower;
  lower.motion = [&](auto &effect) {
    const auto result = pool.step(i, e.movement, c, profile);
    e.placement = pool.records()[i];
    if (result == 0)
      effect.target = e.placement.parameters[7];
    return result;
  };
  lower.damage = [&](auto &a, int amount, unsigned owner, const auto &) {
    const auto id = unsigned(&a - targets.data());
    auto &targetActor = c.world.creatures.at(id);
    // SPELL_73 (Magic Sphere) has DoMRCheck = FALSE in spells.cfg: deliver full
    // spell Damage under authentic PE32 rules (mitigated only by Hex Pendant / Iron Skin / Giant).
    const unsigned baseCombat = m::isWizardKind(targetActor.ai.kind)
                                    ? profile.wizardBaseCombatRating(id)
                                    : 0u;
    const bool magicImmune =
        id < c.maintenance.size() && id < c.execution.size() &&
        c.maintenance[id].status821 > 0u && targetActor.animationKind != 1u &&
        c.execution[id].valueScale8ed == baseCombat;
    if (s.economy.originalRules && magicImmune)
      return;
    int delivered = amount;
    if (!s.economy.originalRules) {
      const auto mr = std::min(90u, profile.native.types.at(targetActor.ai.type).magicResist);
      delivered = mr ? std::max(1, (amount * int(100u - mr)) / 100) : amount;
    }
    fx.damage(targetActor, delivered, int(owner), e.projectile.attacker);
    a.health = targetActor.ai.health;
    increment(s.impacts);
  };
  lower.bounce = [&](auto &, bool releaseOnExpire) {
    increment(s.bounces);
    // Sync creator slot (+0x44) after updateProjectile resets source = -1 on wall ricochet
    // so bounceType3Projectile preserves UINT32_MAX per Chaos.exe 0x004973f7 -> 0x0048ee40.
    e.placement.parameters[6] = e.projectile.source;
    if (!bounceType3Projectile(c, profile, e, releaseOnExpire) && releaseOnExpire)
      e.active = false;
  };
  lower.release = [&](auto &) { e.active = false; increment(s.expirations); };
  lower.animationTick = [&] { return animate(e); };
  lower.animationRestart = [&] {
    startAnimation(e, s.projectileAsset, s.projectileSequence);
  };
  lower.visibleDamage = [&](auto &target) {
    const auto targetSlot = unsigned(&target - targets.data());
    if (targetSlot < c.maintenance.size() && c.world.localOwner >= 0 &&
        c.world.localOwner < 8) {
      c.maintenance[targetSlot].visibilityAge[unsigned(c.world.localOwner)] =
          0u;
    }
    const m::Cell pos = targetSlot < c.world.creatures.size()
                            ? c.world.creatures[targetSlot].ai.position
                            : m::Cell{};
    recordSimulationCue(
        c, {0u, c.native.tick, SimulationCueKind::visibleDamage, e.spell,
            targetSlot, e.projectile.attacker, pos});
  };
  lower.startAudio = [](auto &effect) { effect.audio = 1; };
  lower.followAudio = [&](auto &effect) {
    m::Cell pos{};
    if (e.placement.active) {
      pos = {int(e.placement.units[0]) / 32, int(e.placement.units[1]) / 32,
             int(e.placement.units[2]) / 16};
    } else if (e.projectile.attacker < c.world.creatures.size()) {
      pos = c.world.creatures[e.projectile.attacker].ai.position;
    }
    recordSimulationCue(
        c, {0u, c.native.tick, SimulationCueKind::projectileFollow, e.spell,
            i, effect.audio, pos});
  };
  cast::updateProjectile(e.projectile, targets, s.spells[73].magnitude,
                         c.world.localOwner, lower);
  if (e.projectile.cachedActor) {
    const auto id = *e.projectile.cachedActor;
    c.world.creatures.at(id).ai.recent = targets[id].recentAttacker;
    c.world.creatures.at(id).ai.age = targets[id].recentTime;
    if (s.economy.originalRules) {
      // Exact Chaos.exe 0x00488e90 -> updateProjectile: ET 3 Magic Sphere pierces
      // struck creatures (advancing source = target so the same slot isn't re-hit)
      // and continues flying until terrain/bounce exhaustion or remaining <= 0.
      e.placement.parameters[6] = e.projectile.source;
      e.projectile.cachedActor.reset();
    } else {
      // Native bounded delivery releases a resolved projectile; original
      // impact visual/bounce lifetime remains a separate policy boundary.
      e.active = false;
    }
  }
}

void WizardFrame::projectiles() {
  for (unsigned i = 0; i < s.effects.size(); ++i)
    advanceWizardProjectileAtSlot(i);
}

} // namespace mnm::encounter::detail
