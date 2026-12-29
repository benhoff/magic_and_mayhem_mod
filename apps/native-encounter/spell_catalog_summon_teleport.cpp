#include "spell_catalog_internal.hpp"
#include "../../game/simulation/pe32_ballistic_solver.hpp"
#include "../../game/simulation/pe32_spell_cast_rules.hpp"
#include "../../game/simulation/pe32_spell_hazards.hpp"
#include "../../game/simulation/pe32_terrain_placement_intel.hpp"
#include "../../reconstruction/animation/controller.hpp"
#include "../../reconstruction/rendering/creature_footprint.hpp"
#include "../../reconstruction/rendering/effect_motion_initializer.hpp"
#include "../command-session/native_facing.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../command-session/native_regional.hpp"
#include "../command-session/native_regional_graph.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace mnm::encounter::spell_detail {

struct SpecialSummonSelection {
  bool valid = false;
  unsigned speciesType = 0u;
  bool prefersCorpse = false;
  int lifespanTicks = 0;
  bool cloneWizard = false;
};

using SpecialSummonSelectFn = SpecialSummonSelection (*)(
    cs::Continuation &c, const Profile &profile,
    cs::NativeWizardState &s, unsigned target);

SpecialSummonSelection selectIllusionSpecies(cs::Continuation &c,
                                             const Profile &profile,
                                             cs::NativeWizardState &s,
                                             unsigned target) {
  if (target >= c.world.creatures.size() || !living(c.world.creatures.at(target)))
    return {};
  const auto &tgt = c.world.creatures.at(target);
  const unsigned targetSpecies = tgt.ai.type;
  // Exact Chaos.exe 0x0048cd3e (SPELL_86 Illusion): illusions have no finite
  // lifespan timer (0x0050a198 lifespan == 0); they persist until killed or dispelled.
  const int illusionLife =
      s.economy.originalRules ? 0 : int(pe32SpellDescriptor(86u).defaultDuration);
  if (profile.dynamicSpecies.count(targetSpecies) != 0)
    return {true, targetSpecies, false, illusionLife, false};
  if (m::isWizardKind(tgt.ai.kind))
    return {true, targetSpecies, false, illusionLife, true};
  return {true, profile.dynamicSpecies.begin()->first, false, illusionLife, false};
}

SpecialSummonSelection selectRaiseDeadSpecies(cs::Continuation &c,
                                              const Profile &profile,
                                              cs::NativeWizardState &,
                                              unsigned) {
  // Exact Chaos.exe 0x0048c763: draws from world simulation PRNG (0x006e1ac8 = c.native.random).
  const unsigned rolled = game::pe32RollRaiseDeadSpecies(m::nextRandom(c.native.random));
  if (profile.dynamicSpecies.count(rolled) != 0)
    return {true, rolled, true, 0};
  for (unsigned undeadId : {game::kPe32SpeciesSkeleton, game::kPe32SpeciesZombie,
                            game::kPe32SpeciesWraith}) {
    if (profile.dynamicSpecies.count(undeadId) != 0)
      return {true, undeadId, true, 0};
  }
  return {true, profile.dynamicSpecies.begin()->first, true, 0};
}

const std::array<SpecialSummonSelectFn, kHandlerKindCount> &
specialSummonSelectTable() {
  static const auto table = [] {
    std::array<SpecialSummonSelectFn, kHandlerKindCount> t{};
    t[kindIdx(Pe32SpellHandlerKind::illusion)] = &selectIllusionSpecies;
    t[kindIdx(Pe32SpellHandlerKind::raiseDead)] = &selectRaiseDeadSpecies;
    return t;
  }();
  return table;
}

} // namespace mnm::encounter::spell_detail

namespace mnm::encounter {
using namespace spell_detail;

bool adjustTeleportDestination(const cs::Continuation &c, const Profile &profile,
                               unsigned actor, m::Cell &destination) {
  auto &mutableC = const_cast<cs::Continuation &>(c);
  cs::NativeCreatureGeometry geometry(mutableC, profile.native);
  const auto &a = c.world.creatures.at(actor);
  if (auto stand = findLegalStandNear(geometry, a, destination,
                                      c.world.dimensions, 6,
                                      profile.navigationSeal.empty())) {
    destination = *stand;
    return true;
  }
  return false;
}

bool dispatchCreatureEffectCallback(
    cs::Continuation &c, const Profile &profile,
    cs::model::OwnedCreatureCommands &commands,
    unsigned actor, unsigned event,
    cs::model::Cell destination, bool airborneDrop,
    int localOwner) {
  if (actor >= c.world.creatures.size())
    return false;
  // Exact Chaos.exe 0x0051e8d5 (G1): cmp (event - 5), 9; ja 0x0051ec4d.
  if (event < 5u || event > 14u)
    return false;
  auto &a = c.world.creatures[actor];
  switch (event) {
  case 5u:
  case 14u:
    // Exact Chaos.exe 0x0051e8ef (G2): test [ebp+0x7c], eax; check localOwner match;
    // push color 12 (species 13) or 7 (others) via 0x54dad0.
    if (a.block7c != 0u && a.ai.owner == localOwner) {
      pushActorColorBit(c, actor, a.ai.type == 13u ? 12u : 7u);
      return true;
    }
    return false;
  case 8u: {
    // Exact Chaos.exe 0x0051e930: clear +0x8cd, force death/removal (0x51f5e0 + 0x506d30).
    unreserveOwnedActorOccupancy(c, profile, a);
    a.ai.active = false;
    a.ai.health = 0u;
    a.ai.motion = false;
    commands.reset(a);
    return true;
  }
  case 9u:
    return performTeleport(c, profile, commands, actor, destination, airborneDrop);
  default:
    return false;
  }
}

std::optional<cs::model::Cell> resolvePe32NearestStand(
    cs::Continuation &c, const Profile &profile, unsigned actorSlot,
    cs::model::Cell anchor, bool allowOccupiedFallback) {
  if (actorSlot >= c.world.creatures.size())
    return std::nullopt;
  const auto &a = c.world.creatures.at(actorSlot);
  const auto d = c.world.dimensions;
  if (d.x <= 0 || d.y <= 0 || d.z <= 0)
    return std::nullopt;
  cs::NativeCreatureGeometry geometry(c, profile.native);
  const std::uint32_t seedCell = std::uint32_t(
      (std::clamp(anchor.z, 0, std::max(0, d.z - 1)) * d.y +
       std::clamp(anchor.y, 0, std::max(0, d.y - 1))) *
          d.x +
      std::clamp(anchor.x, 0, std::max(0, d.x - 1)));
  // Exact Chaos.exe 0x004f52c3: seeds local R250 (0x006e8968) with cellIndex.
  auto localRng = m::seedRandom(seedCell);
  game::Pe32NearestPlacementInput pin{};
  pin.anchor = {anchor.x, anchor.y, anchor.z};
  pin.speciesId = int(a.ai.type);
  pin.canFly = a.ai.flying != 0u || a.flag104 != 0u;
  pin.movementKind = int(a.movementKind);
  pin.waterLevel = int(profile.waterLevel);
  pin.mapWidthTiles = d.x;
  pin.mapHeightTiles = d.y;
  pin.mapDepthTiles = d.z;
  pin.wrapToroidal = profile.navigationSeal.empty();
  auto mh = geometry.movement();
  const auto params = r::creature_movement_parameters(geometry.actor(actorSlot));
  const auto placed = game::pe32FindNearestValidPlacement(
      pin,
      [&]() { return m::nextRandom(localRng); },
      [&](game::Pe32IntVec3 q) {
        return mh.check(r::MovementCheck::check_46b0, {q.x, q.y, q.z}, params);
      },
      [&](game::Pe32IntVec3 q) {
        return mh.check(r::MovementCheck::check_41a0, {q.x, q.y, q.z}, params);
      },
      [&](game::Pe32IntVec3 q) { return geometry.ground(a, {q.x, q.y, q.z}); },
      [&](game::Pe32IntVec3 q) { return geometry.cell(a, {q.x, q.y, q.z}); },
      [&](game::Pe32IntVec3 pa, game::Pe32IntVec3 pb) {
        return geometry.line(a, {pa.x, pa.y, pa.z}, {pb.x, pb.y, pb.z});
      });
  if (placed.found && (allowOccupiedFallback || !placed.usedOccupiedFallback))
    return m::Cell{placed.cell.x, placed.cell.y, placed.cell.z};
  return std::nullopt;
}

void scheduleDelayedTeleport(cs::Continuation &c, unsigned actorSlot,
                             cs::model::Cell destination,
                             unsigned delayTicks, bool airborneDrop) {
  if (!c.native.wizards || actorSlot >= c.world.creatures.size())
    return;
  auto &list = c.native.wizards->pendingTeleports;
  for (auto &pt : list) {
    if (pt.actor == actorSlot) {
      pt.remainingTicks = delayTicks;
      pt.destination = destination;
      pt.airborneDrop = airborneDrop;
      return;
    }
  }
  list.push_back({actorSlot, delayTicks, destination, airborneDrop});
}

bool performTeleport(cs::Continuation &c, const Profile &profile,
                     m::OwnedCreatureCommands &commands, unsigned actor,
                     m::Cell destination, bool airborneDrop) {
  auto &a = c.world.creatures.at(actor);
  if (!living(a))
    return false;
  cs::NativeCreatureGeometry geometry(c, profile.native);
  // Exact Chaos.exe 0x0051e890 Event 9 (0x0051e952..0x0051ec40):
  // Save flag104; when airborneDrop (+0x718) is active, temporarily force flag104 = 1
  // so 0x4f5230 placement admits mid-air landing cells.
  unsigned savedFlag104 = a.flag104;
  if (airborneDrop)
    a.flag104 = 1u;
  std::optional<m::Cell> stand;
  if (c.native.wizards && c.native.wizards->economy.originalRules)
    stand = resolvePe32NearestStand(c, profile, actor, destination, false);
  if (!stand) {
    stand = findLegalStandNear(geometry, a, destination, c.world.dimensions, 6,
                               profile.navigationSeal.empty());
  }
  bool relocated = false;
  if (stand) {
    relocated = true;
    unreserveOwnedActorOccupancy(c, profile, a);
    a.ai.position = *stand;
    a.destination = *stand;
    a.ai.home = *stand;
    c.execution.at(actor).roamHome = *stand;
    geometry.snap(a, *stand);
    geometry.reserve(a, *stand, true);

    // Exact 0x0051ea19 -> 0x0051aa30 (Creature::CheckStepTileFireAndCrush):
    // 1. Ignite non-fire-immune creatures landing on an active SPELL_58 fire tile.
    if (a.protection8c9 == 0u && c.native.wizards && actor < c.maintenance.size()) {
      const unsigned burnTime =
          a.ai.type < profile.native.types.size() ? profile.native.types[a.ai.type].burnTime : 0u;
      if (burnTime > 0u) {
        for (const auto &ef : c.native.wizards->effects) {
          if (!ef.active || ef.spell != 58u || !ef.extended ||
              ef.extended->kind != cs::NativeExtendedEffectKind::persistentZone)
            continue;
          const auto &ex = *ef.extended;
          const int dx = a.ai.position.x - ex.aim.x;
          const int dy = a.ai.position.y - ex.aim.y;
          const int r = int(std::max(1u, ex.radius));
          if (dx * dx + dy * dy <= r * r && std::abs(a.ai.position.z - ex.aim.z) <= 2) {
            auto &mt = c.maintenance[actor];
            if (mt.status744 == 0u) {
              mt.status744 = burnTime;
              mt.status748 = unsigned(std::max<std::int32_t>(1, profile.pe32StatusTick.spell58FireData1));
              mt.status74c = ex.owner;
            }
            break;
          }
        }
      }
    }
    // 2. Crushable terrain morph (+0xc8 morph kind != -1 -> 0x004eb820).
    {
      const auto d = c.world.dimensions;
      if (d.x > 0 && d.y > 0 && d.z > 0 && !profile.native.terrain.empty()) {
        const int tx = r::normalize_coordinate(a.ai.position.x, d.x);
        const int ty = r::normalize_coordinate(a.ai.position.y, d.y);
        const int tz = a.ai.position.z;
        if (tz >= 0 && tz < d.z) {
          std::size_t idx =
              (std::size_t(tz) * std::size_t(d.y) + std::size_t(ty)) * std::size_t(d.x) +
              std::size_t(tx);
          if (idx < c.native.cells.size()) {
            std::uint16_t kind = c.native.cells[idx].kind;
            if (kind < profile.native.terrain.size() &&
                profile.native.terrain[kind].classification_94 == 16u && tz > 0) {
              idx = (std::size_t(tz - 1) * std::size_t(d.y) + std::size_t(ty)) *
                        std::size_t(d.x) +
                    std::size_t(tx);
              kind = c.native.cells[idx].kind;
            }
            if (kind < profile.native.terrain.size()) {
              std::int32_t morphKind = -1;
              std::memcpy(&morphKind, profile.native.terrain[kind].unknown_b1.data() + 0x17,
                          sizeof(morphKind));
              if (morphKind >= 0 && std::size_t(morphKind) < profile.native.terrain.size() &&
                  std::uint16_t(morphKind) != kind) {
                auto &cell = c.native.cells[idx];
                if (profile.native.terrain[kind].classification_94 == 16u)
                  cell.flags &= static_cast<std::uint16_t>(~0x0001u);
                cell.kind = static_cast<std::uint16_t>(morphKind);
                if (profile.native.terrain[std::size_t(morphKind)].classification_94 == 16u)
                  cell.flags |= 0x0001u;
                else if (morphKind == 0)
                  cell.flags &= static_cast<std::uint16_t>(~0x0003u);
                ++c.native.cellEpoch;
                geometry.syncEditedCell(idx);
              }
            }
          }
        }
      }
    }
    // Exact 0x0051ea24: if the actor deactivated during landing hazard, return
    // immediately without restoring flag104 or resetting behavior.
    if (!a.ai.active || !a.ai.health)
      return true;

    // Exact Chaos.exe 0x0051ea32 -> 0x0051a880 (Creature::ResetVisibilityAfterTeleport):
    // reset visibility to 30 for self and allied vision-sharers, 0 for hostiles, and clear ages.
    if (c.native.ownerVisibility && a.ai.owner >= 0 && a.ai.owner < 8) {
      const unsigned owner = unsigned(a.ai.owner);
      const auto &sharing = c.native.ownerVisibility->sharing;
      for (unsigned obs = 0u; obs < 8u; ++obs) {
        a.ai.visible[obs] =
            (obs == owner ||
             (c.world.relation[owner][obs] && sharing[owner][obs]))
                ? 30u
                : 0u;
        if (actor < c.maintenance.size())
          c.maintenance[actor].visibilityAge[obs] = 0u;
      }
    }

    // Exact Chaos.exe 0x0051ea39 -> 0x005178c0 (Creature::DisengageMelee):
    // disengage teleported actor's own melee lock AND every active creature engaged
    // with or targeting it in melee/interact (actions 10, 20, 8), transitioning them
    // to action 15 (0x0050db60) so attackers re-evaluate on the teleport tick.
    if (a.ai.engaged && (a.ai.action == 10u || a.ai.action == 20u)) {
      const int peerSlot = (a.ai.action == 10u) ? a.ai.target : a.alternateTarget;
      a.ai.engaged = 0u;
      if (peerSlot >= 0 && unsigned(peerSlot) < c.world.creatures.size()) {
        auto &peer = c.world.creatures[unsigned(peerSlot)];
        if (peer.ai.incoming > 0u)
          --peer.ai.incoming;
      }
    }
    for (auto &other : c.world.creatures) {
      if (!other.ai.active)
        continue;
      if (other.ai.engaged &&
          ((other.ai.action == 10u && other.ai.target == int(actor)) ||
           (other.ai.action == 20u && other.alternateTarget == int(actor)))) {
        other.ai.engaged = 0u;
        if (a.ai.incoming > 0u)
          --a.ai.incoming;
        commands.action(other, 15u);
      }
      if (other.ai.action == 8u && other.ai.target == int(actor)) {
        commands.action(other, 15u);
      }
    }
    if (a.ai.action == 10u || a.ai.action == 20u)
      commands.action(a, 15u);

    a.ai.motion = false;
    if (actor < c.actions.segments.size()) {
      c.actions.segments[actor].cursor = 0u;
      c.actions.segments[actor].count = 0u;
    }
    auto &exec = c.execution.at(actor);
    // Exact 0x0051ea46: clear active stun mode (+0xa0) & timer (+0x9c).
    if (a.mode != 0u) {
      a.mode = 0u;
      exec.absorptionTimer = 0u;
    }
    // Exact 0x0051ea6f: clear airborne flag (+0x108).
    a.ai.flying = 0u;
    // Exact 0x0051ea7d: drain active form (+0x798 / Levitate status819) and clear saved flag104.
    const bool hasLevitate =
        actor < c.maintenance.size() && c.maintenance[actor].status819 > 0u;
    if (a.form != 0u || hasLevitate) {
      a.form = 0u;
      if (actor < c.maintenance.size())
        c.maintenance[actor].status819 = 0u;
      savedFlag104 = 0u;
    }
    commands.reset(a);
    // Exact 0x0051eaa1..0x0051eab9: clear forced-move & pushback flags.
    a.blockDE3 = 0u;
    exec.block963 = 0u;
    exec.block962 = 0u;
    a.block723 = 0u;

    if (c.native.route.useRegions && !c.native.regions.empty()) {
      const auto query = cs::nativeRegionalQuery(geometry, a, {actor, a.ai.owner, 0, 0});
      a.region = m::lookupNavigationRegion(
          c.native.regions, a.ai.position, query, c.world.dimensions,
          profile.native.boundary, 0, 0,
          cs::nativeRegionalServices(c, profile.native, geometry, a));
    }
    if (c.native.wizards)
      increment(c.native.wizards->teleports);
  }

  // Exact 0x0051ead6: always restore saved flag104 (even if placement was refused).
  a.flag104 = savedFlag104;

  // Exact 0x0051eae0..0x0051ec40: when airborneDrop (+0x718) is set, re-check
  // landing-cell legality (0x004f4900) under restored flag104; if illegal, type 27
  // resets while all others disengage and enter falling behavior 16 (0x50aa30(16)).
  if (airborneDrop) {
    const bool legalNow =
        geometry.legal(a, a.ai.position) &&
        (a.flag104 != 0u || geometry.ground(a, a.ai.position));
    if (!legalNow) {
      if (a.ai.type == 27u) {
        commands.reset(a);
      } else {
        auto &exec = c.execution.at(actor);
        a.ai.marker = 0u;
        if (actor < c.movement.size())
          c.movement[actor].landingKind = unsigned(std::max(0, a.ai.position.z));
        a.blockDE3 = 0u;
        exec.block962 = 0u;
        exec.block963 = 0u;
        a.ai.readiness = 0u;
        if (a.ai.engaged && (a.ai.action == 10u || a.ai.action == 20u)) {
          const int peerSlot = (a.ai.action == 10u) ? a.ai.target : a.alternateTarget;
          a.ai.engaged = 0u;
          if (peerSlot >= 0 && unsigned(peerSlot) < c.world.creatures.size()) {
            auto &peer = c.world.creatures[unsigned(peerSlot)];
            if (peer.ai.incoming > 0u)
              --peer.ai.incoming;
          }
        }
        commands.transition(a, 16u);
      }
    }
  }
  return relocated;
}

void triggerSpellAreaBlast(
    cs::Continuation &c,
    const std::function<void(m::AutonomousCreature &, int, int, unsigned)> &applyDmg,
    unsigned source, unsigned owner, m::Cell center, unsigned radius,
    int damage, bool affectAllies, bool affectWizards, bool applyBurn,
    const Profile *profile) {
  if (!c.native.wizards || !applyDmg)
    return;
  applyAreaDamageWithCallback(c, applyDmg, *c.native.wizards, source, owner,
                              center, std::max(2u, radius), std::max(1, damage),
                              affectAllies, affectWizards, applyBurn, false, false,
                              profile);
}

void performCreatureExplosion(cs::Continuation &c, const Profile &profile,
                              const cs::NativeConsequences &fx, unsigned source,
                              unsigned victim, int damage, unsigned radius,
                              int falloff) {
  if (victim >= c.world.creatures.size() || !c.native.wizards)
    return;
  auto &target = c.world.creatures.at(victim);
  auto &s = *c.native.wizards;
  // Exact Chaos.exe 0x0052012a: species 27 (0x1b, Hermes) cannot be exploded or banished.
  if (!living(target) || target.ai.type == 27u ||
      (!s.economy.originalRules && m::isWizardKind(target.ai.kind)))
    return;
  const unsigned owner = unsigned(c.world.creatures.at(source).ai.owner);
  const m::Cell center = target.ai.position;
  const auto dims = c.world.dimensions;
  const std::int32_t wSub = std::max(1, dims.x) * 32;
  const std::int32_t hSub = std::max(1, dims.y) * 32;
  const std::int32_t dSub = std::max(1, dims.z) * 16;
  auto wrapSub = [](std::int32_t v, std::int32_t span) -> std::int32_t {
    const std::int32_t m = v % span;
    return m < 0 ? m + span : m;
  };
  const game::Pe32IntVec3 originSub{
      wrapSub(target.finePosition.x + target.aimXY, wSub),
      wrapSub(target.finePosition.y + target.aimXY, hSub),
      std::clamp<std::int32_t>(target.finePosition.z + target.aimZ, 0,
                               std::max(0, dSub - 1))};
  // Exact Chaos.exe 0x00520160: play explosion sound 0x3ff (1023) for every
  // species except species 6 (Phoenix).
  if (target.ai.type != 6u) {
    SimulationAudioCue cue;
    cue.tick = c.native.tick;
    cue.kind = SimulationCueKind::actionAudio;
    cue.spellOrCueId = 0x3ffu;
    cue.actorSlot = victim;
    cue.auxArg = 0u;
    cue.position = center;
    recordSimulationCue(c, cue);
  }
  if (victim < c.maintenance.size()) {
    c.maintenance[victim].status78c = 0u;
    c.maintenance[victim].status790 = 0u;
    c.maintenance[victim].damageEffect.reset();
  }
  // Exact Chaos.exe 0x00520100 (Creature::Explode): vanishes the target without
  // awarding a killer death mana refund to the caster.
  fx.maintenance.health(target, -int(target.ai.health),
                        s.economy.originalRules ? -1 : int(owner), true);
  // Exact Chaos.exe 0x00520100 (Creature::Explode): plays 0x3ff (1023) without
  // calling TakeDamage's PlayCreatureDeathSound (0x00514ab3 -> 0x00570bd0).
  cancelPendingDeathCue(c, victim);
  if (s.economy.originalRules && !living(target)) {
    // Exact Chaos.exe 0x00520100 -> 0x00506d30: exploded creature is removed without leaving a corpse.
    target.ai.corpseA = 0u;
    target.ai.corpseB = 0u;
    if (fx.death.releaseReference)
      fx.death.releaseReference(target);
    if (fx.death.remove) {
      fx.death.remove(target);
    } else {
      unreserveOwnedActorOccupancy(c, profile, target);
      target.ai.motion = false;
      target.ai.active = false;
    }
  }
  // Exact Chaos.exe 0x0052018c (G03): damage <= 0 is vanish-only (no AoE blast).
  if (damage <= 0)
    return;

  if (s.economy.originalRules && dims.x > 0 && dims.y > 0 && dims.z > 0 &&
      !c.native.cells.empty()) {
    // Exact Chaos.exe 0x005202b0..0x00520468 (G04/G05/G06):
    // Scan all other living creatures (allies and wizards included); compute
    // 0x4eaca0 toroidal 3D octile distance, steps = dist3D / 4; skip if
    // steps >= damage / falloff; trace 0x4e1db0 parabolic LOS (speed = 28,
    // fineCheck = true) between centers; deal linear damage - steps * falloff.
    const int effFalloff =
        falloff > 0 ? falloff : std::max(1, damage / int(std::max(1u, radius)));
    const int maxSteps = damage / std::max(1, effFalloff);
    if (maxSteps <= 0)
      return;
    const auto terrainCount = profile.native.terrain.size();
    const bool wrapToroidal = profile.navigationSeal.empty();
    auto octMetric3 = [](int a, int b, int cc) -> int {
      int v0 = std::abs(a), v1 = std::abs(b), v2 = std::abs(cc);
      if (v0 < v1) std::swap(v0, v1);
      if (v0 < v2) std::swap(v0, v2);
      if (v1 < v2) std::swap(v1, v2);
      return v0 + (v1 >> 1) + (v2 >> 2);
    };
    const game::Pe32VoxelSolidProbe voxelProbe =
        [&c, &profile, dims, terrainCount](std::int32_t tx, std::int32_t ty,
                                           std::int32_t tz, std::int32_t vx,
                                           std::int32_t vy,
                                           std::int32_t vz) -> bool {
      if (tz < 0 || tz >= dims.z || tx < 0 || tx >= dims.x || ty < 0 ||
          ty >= dims.y)
        return false;
      const std::size_t idx =
          (std::size_t(tz) * std::size_t(dims.y) + std::size_t(ty)) *
              std::size_t(dims.x) +
          std::size_t(tx);
      if (idx >= c.native.cells.size())
        return false;
      const auto &cell = c.native.cells[idx];
      if ((cell.flags & 0x4000u) != 0u)
        return true;
      if (cell.kind == 0u || (cell.flags & 0x80u) != 0u || cell.kind >= terrainCount)
        return false;
      const auto byte = std::to_integer<std::uint8_t>(
          profile.native.terrain[cell.kind]
              .unknown_00[unsigned(vy & 7) + unsigned(vz & 3) * 8u]);
      return (byte & (0x80u >> unsigned(vx & 7))) != 0u;
    };

    std::vector<std::pair<unsigned, int>> hits;
    for (const auto &cand : c.world.creatures) {
      if (!living(cand) || cand.ai.slot == victim)
        continue;
      const int dx = wrapToroidal
                         ? r::wrapped_difference(cand.ai.position.x, center.x, dims.x)
                         : (cand.ai.position.x - center.x);
      const int dy = wrapToroidal
                         ? r::wrapped_difference(cand.ai.position.y, center.y, dims.y)
                         : (cand.ai.position.y - center.y);
      const int dz = cand.ai.position.z - center.z;
      const int dist3D = octMetric3(dx * 2, dy * 2, dz);
      const int steps = dist3D / 4;
      if (steps >= maxSteps)
        continue;
      const int dealt = damage - steps * effFalloff;
      if (dealt <= 0)
        continue;
      const game::Pe32IntVec3 aimSub{
          wrapSub(cand.finePosition.x + cand.aimXY, wSub),
          wrapSub(cand.finePosition.y + cand.aimXY, hSub),
          std::clamp<std::int32_t>(cand.finePosition.z + cand.aimZ, 0,
                                   std::max(0, dSub - 1))};
      bool losClear = true;
      if (!(originSub.x == aimSub.x && originSub.y == aimSub.y &&
            originSub.z == aimSub.z)) {
        const auto sol = game::pe32SolveBallisticThrowVelocity(
            originSub, aimSub, /*speed=*/28, dims.x, dims.y, dims.z, voxelProbe,
            /*fineCheck=*/true, game::kPe32BallisticGravity);
        losClear = sol.clear;
      }
      if (!losClear)
        continue;
      hits.emplace_back(cand.ai.slot, dealt);
    }
    for (const auto &[hitSlot, dealt] : hits) {
      if (hitSlot >= c.world.creatures.size())
        continue;
      auto &h = c.world.creatures[hitSlot];
      if (!living(h))
        continue;
      if (fx.damage)
        fx.damage(h, dealt, int(owner), source);
      notifySpellAttackRetaliation(c, h, source);
    }
    return;
  }

  // Non-originalRules fallback:
  applyAreaDamageWithCallback(c, fx.damage, s, source, owner, center,
                              std::max(2u, radius), std::max(1, damage), false,
                              true, true, false, false, &profile);
}

bool performSpecialSummon(cs::Continuation &c, const Profile &profile,
                          m::OwnedCreatureCommands &commands, unsigned actor,
                          unsigned spell, unsigned target, m::Cell aim) {
  if (!c.native.wizards || profile.dynamicSpecies.empty())
    return false;
  auto &s = *c.native.wizards;
  const auto &caster = c.world.creatures.at(actor);
  const int owner = caster.ai.owner;
  const auto &desc = pe32SpellDescriptor(spell);
  // Exact Chaos.exe SPELL_52 Raise Dead (0x0048c748 -> 0x0048ca26 -> 0x00518140):
  // On non-graveyard tiles (TTD.flags_b0 & 4 == 0), a targeted corpse with
  // hp == 0 && (corpseA != 0 || corpseB != 0) is resurrected in-place via
  // Creature::Resurrect Phase 1 (owner transfer + 12-tick animation8bd).
  bool isGraveyardTile = false;
  if (spell == 52u) {
    const auto d = c.world.dimensions;
    if (d.x > 0 && d.y > 0 && d.z > 0 && aim.x >= 0 && aim.x < d.x &&
        aim.y >= 0 && aim.y < d.y && aim.z >= 0 && aim.z < d.z) {
      const std::size_t idx =
          (std::size_t(aim.z) * std::size_t(d.y) + std::size_t(aim.y)) *
              std::size_t(d.x) +
          std::size_t(aim.x);
      if (idx < c.native.cells.size()) {
        const unsigned kind = c.native.cells[idx].kind;
        if (kind < profile.native.terrain.size()) {
          isGraveyardTile =
              (profile.native.terrain[kind].flags_b0 & game::kPe32GraveyardTileFlag) != 0u;
        }
      }
    }
    if (target < c.world.creatures.size()) {
      auto &corpse = c.world.creatures.at(target);
      if (!isGraveyardTile && corpse.ai.active && corpse.ai.health == 0u &&
          (corpse.ai.corpseA != 0u || corpse.ai.corpseB != 0u)) {
        if (c.maintenance.at(target).animation8bd != 0u)
          return false;
        cs::NativeCreatureGeometry geometry(c, profile.native);
        if (!geometry.cell(corpse, corpse.ai.position))
          return false;
        corpse.ai.owner = owner;
        // 12-tick resurrection animation (t+12 fires MaintenanceAnimation::owner ev=2).
        c.maintenance.at(target).animation8bd = 13u;
        c.execution.at(target).dirtyValue = 1u;
        increment(s.summons);
        // Exact Chaos.exe 0x0048cb4b: Raise Dead resurrection plays 736.
        recordSimulationCue(
            c, {0u, c.native.tick, SimulationCueKind::effectCue, 736u,
                target, 52u, corpse.ai.position});
        return true;
      }
      // Exact Chaos.exe 0x00518183 -> 0x0051830c..0x005183cf (Creature::Resurrect
      // living-target undead conversion branch): when targeting a living non-wizard
      // creature on a non-graveyard tile, destroy & return false if another actor
      // overlaps its cell (0x004f13f0 != 0); otherwise set +0x98/+0xf8 = 1, scale
      // current HP by SPELL_52.Data1% (min 1), and play stand-up action 22 except
      // undead species {11, 13, 14}.
      if (!isGraveyardTile && target != actor && corpse.ai.active &&
          corpse.ai.health > 0u && !m::isWizardKind(corpse.ai.kind)) {
        cs::NativeCreatureGeometry geometry(c, profile.native);
        if (!geometry.cell(corpse, corpse.ai.position)) {
          unreserveOwnedActorOccupancy(c, profile, corpse);
          corpse.ai.active = false;
          corpse.ai.health = 0u;
          corpse.ai.motion = false;
          return false;
        }
        const int basePct =
            (profile.spellCfg.size() > 52u && profile.spellCfg[52].loaded &&
             profile.spellCfg[52].data1 > 0)
                ? profile.spellCfg[52].data1
                : 75;
        if (target < c.maintenance.size())
          c.maintenance[target].random98 = 1u;
        corpse.ai.physical = 1u;
        const unsigned scaledHp =
            std::max(1u, (corpse.ai.health * unsigned(basePct)) / 100u);
        corpse.ai.health = scaledHp;
        c.execution.at(target).dirtyValue = 1u;
        if (corpse.ai.type != 11u && corpse.ai.type != 13u &&
            corpse.ai.type != 14u) {
          commands.action(corpse, 22u);
        }
        increment(s.summons);
        recordSimulationCue(
            c, {0u, c.native.tick, SimulationCueKind::effectCue, 736u,
                target, 52u, corpse.ai.position});
        return true;
      }
    }
    // Exact Chaos.exe 0x0048c748 -> 0x0048ca26..0x0048ca4e: when SPELL_52 Raise Dead
    // lands on a non-graveyard tile (flags_b0 & 4 == 0) and did not directly target a
    // resurrectable corpse or living creature (effect->target == -1 or already handled
    // above), fail immediately with 0x3f3 (1011) and refund mana via 0x0048cbe0.
    if (s.economy.originalRules && !isGraveyardTile)
      return false;
  }
  SpecialSummonSelection sel{true, profile.dynamicSpecies.begin()->first, false, 0};
  if (const auto selectFn = specialSummonSelectTable()[kindIdx(desc.kind)]) {
    sel = selectFn(c, profile, s, target);
    if (!sel.valid)
      return false;
  }
  const LoadedSpecies *spPtr =
      sel.cloneWizard ? nullptr : &profile.dynamicSpecies.at(sel.speciesType);
  const auto *origWizard =
      (sel.cloneWizard && target < c.world.creatures.size())
          ? &c.world.creatures.at(target)
          : nullptr;
  if (!spPtr && !origWizard)
    return false;
  auto at = std::find_if(c.world.creatures.begin(), c.world.creatures.end(),
                         [&](const auto &a) {
                           return cs::nativeWorldSummonAvailable(c, a.ai.slot);
                         });
  if (at == c.world.creatures.end())
    return false;
  const unsigned slot = at->ai.slot;
  const auto savedDormant = *at;
  at->ai.slot = slot;
  if (spPtr) {
    at->ai.type = spPtr->type;
    at->ai.kind = 1;
    at->ai.owner = owner;
    at->width = unsigned(spPtr->nativeType.width);
    at->height = unsigned(spPtr->nativeType.height);
    at->movementKind = unsigned(spPtr->nativeType.movementKind);
    // Exact Chaos.exe 0x0048f490 -> 0x00491280 -> 0x004f5230: populate Creature+0x104
    // (canFly) on the placement probe so airborne cells are accepted for flying species.
    at->flag104 = spPtr->canFly ? 1u : 0u;
  } else {
    at->ai.type = origWizard->ai.type;
    at->ai.kind = origWizard->ai.kind;
    at->ai.owner = owner;
    at->width = origWizard->width;
    at->height = origWizard->height;
    at->movementKind = origWizard->movementKind;
    at->flag104 = origWizard->flag104;
  }
  std::optional<m::Cell> consumedCorpseCell;
  m::Cell spawnAnchor = aim;
  if (sel.prefersCorpse) {
    const auto &rdMeta = spellMetaFor(s, spell);
    const unsigned corpseRadius = std::max(8u, rdMeta.radius * 2u);
    if (auto corpse = findNearestRegisteredCorpse(c, aim, corpseRadius)) {
      consumedCorpseCell = *corpse;
      spawnAnchor = *corpse;
    }
  }
  cs::NativeCreatureGeometry geometry(c, profile.native);
  std::optional<m::Cell> point;
  if (spell == 86u || s.economy.originalRules) {
    // Exact Chaos.exe 0x004f5230 (1-2KB #01 G01/G02/G07) concentric ring search (r = 0..5)
    // across 8 octant symmetries with local R250 seeded by cell index (0x004f5291..0x004f52c3),
    // dz in 0..3, flying/aquatic waterline bypass, gravity-drop settle, and species-22 rule.
    const auto d = c.world.dimensions;
    const std::uint32_t seedCell = std::uint32_t(
        (std::clamp(spawnAnchor.z, 0, std::max(0, d.z - 1)) * d.y +
         std::clamp(spawnAnchor.y, 0, std::max(0, d.y - 1))) *
            d.x +
        std::clamp(spawnAnchor.x, 0, std::max(0, d.x - 1)));
    auto localRng = m::seedRandom(seedCell);
    game::Pe32NearestPlacementInput pin{};
    pin.anchor = {spawnAnchor.x, spawnAnchor.y, spawnAnchor.z};
    pin.speciesId = int(at->ai.type);
    pin.canFly = at->ai.flying != 0u || (spPtr && spPtr->canFly);
    pin.movementKind = int(at->movementKind);
    pin.waterLevel = int(profile.waterLevel);
    pin.mapWidthTiles = d.x;
    pin.mapHeightTiles = d.y;
    pin.mapDepthTiles = d.z;
    pin.wrapToroidal = profile.navigationSeal.empty();
    auto mh = geometry.movement();
    const auto params = r::creature_movement_parameters(geometry.actor(slot));
    const auto placed = game::pe32FindNearestValidPlacement(
        pin,
        [&]() { return m::nextRandom(localRng); },
        [&](game::Pe32IntVec3 q) {
          return mh.check(r::MovementCheck::check_46b0, {q.x, q.y, q.z}, params);
        },
        [&](game::Pe32IntVec3 q) {
          return mh.check(r::MovementCheck::check_41a0, {q.x, q.y, q.z}, params);
        },
        [&](game::Pe32IntVec3 q) { return geometry.ground(*at, {q.x, q.y, q.z}); },
        [&](game::Pe32IntVec3 q) { return geometry.cell(*at, {q.x, q.y, q.z}); },
        [&](game::Pe32IntVec3 a, game::Pe32IntVec3 b) {
          return geometry.line(*at, {a.x, a.y, a.z}, {b.x, b.y, b.z});
        });
    if (placed.found && !placed.usedOccupiedFallback)
      point = m::Cell{placed.cell.x, placed.cell.y, placed.cell.z};
  }
  if (!point && (!s.economy.originalRules || spell == 86u))
    point = findLegalStandNear(geometry, *at, spawnAnchor, c.world.dimensions, 6,
                               profile.navigationSeal.empty());
  *at = savedDormant;
  if (!point)
    return false;
  if (consumedCorpseCell)
    consumeRegisteredCorpse(c, *consumedCorpseCell, &commands);
  cs::reuseNativeWorldSummon(c, profile.initial, slot);
  if (spPtr) {
    c.native.actorMotionOverrides.erase(slot);
    applyLoadedSpeciesToActor(c, slot, owner, *spPtr);
  } else {
    auto &clone = c.world.creatures.at(slot);
    const auto &src = c.world.creatures.at(target);
    clone.ai.type = src.ai.type;
    clone.ai.kind = src.ai.kind;
    clone.ai.owner = owner;
    clone.width = src.width;
    clone.height = src.height;
    clone.movementKind = src.movementKind;
    clone.aimXY = src.aimXY;
    clone.aimZ = src.aimZ;
    clone.ai.health = src.ai.health;
    clone.ai.maximumHealth = src.ai.maximumHealth;
    clone.ai.bravery = src.ai.bravery;
    clone.intelligence = src.intelligence;
    clone.ai.hth = src.ai.hth;
    clone.ai.enemyRadius = src.ai.enemyRadius;
    clone.ai.allyRadius = src.ai.allyRadius;
    clone.ai.retaliateThreshold = src.ai.retaliateThreshold;
    clone.block7c = 1u;
    if (const auto ovIt = c.native.actorMotionOverrides.find(target);
        ovIt != c.native.actorMotionOverrides.end()) {
      c.native.actorMotionOverrides[slot] = ovIt->second;
      if (slot < c.native.animation.size() && !c.native.animation[slot].body.bound)
        c.native.animation[slot].body.asset = ovIt->second.bodyAsset;
    } else {
      c.native.actorMotionOverrides.erase(slot);
    }
  }
  at = c.world.creatures.begin() + std::ptrdiff_t(slot);
  if (c.native.ownerVisibility) {
    if (spPtr) {
      c.native.ownerVisibility->definitions.at(slot) = spPtr->sight;
    } else if (target < c.native.ownerVisibility->definitions.size()) {
      c.native.ownerVisibility->definitions.at(slot) =
          c.native.ownerVisibility->definitions.at(target);
    }
    const auto &sharing = c.native.ownerVisibility->sharing;
    const unsigned actorOwner = unsigned(owner);
    for (unsigned observer = 0; observer < 8; ++observer) {
      at->ai.visible[observer] =
          (observer == actorOwner ||
           (c.world.relation[actorOwner][observer] && sharing[actorOwner][observer]))
              ? 30
              : 0;
    }
  }
  const bool nonOrdinaryClone =
      m::isWizardKind(at->ai.kind) || !cs::isOrdinaryCombatType(at->ai.type);
  if (c.native.worldSummonGenerations)
    c.native.worldSummonGenerations->at(slot) =
        nonOrdinaryClone ? 0u : c.generations.at(slot);
  resetCombatSlot(c, slot, spPtr ? spPtr->maximumHealth : at->ai.maximumHealth);
  if (sel.lifespanTicks > 0) {
    c.maintenance.at(slot).lifespan = sel.lifespanTicks;
    c.maintenance.at(slot).marker750 = 0;
  }
  if (spell == 86u) {
    // Exact Chaos.exe 0x0048ce99..0x0048cf56 (SPELL_86 Illusion): mark Creature+0x7c = 1
    // so melee/ranged disbelief checks (0x0050c123 / 0x00515a06) execute.
    at->block7c = 1u;
    // Exact Chaos.exe 0x0048cd9b..0x0048cdce (SPELL_86 Illusion): copy Blood Lust (+0x94),
    // Iron Skin (+0x90), Haste (+0x778), and Invisibility (+0x8c) timers from target to clone.
    if (s.economy.originalRules && target < c.world.creatures.size() && target != slot) {
      const auto &srcActor = c.world.creatures.at(target);
      const auto &srcExec = c.execution.at(target);
      const auto &srcMaint = c.maintenance.at(target);
      auto &dstExec = c.execution.at(slot);
      auto &dstMaint = c.maintenance.at(slot);
      dstMaint.timer94 = srcMaint.timer94;
      at->ai.bloodLust = (dstMaint.timer94 != 0u);
      dstExec.mitigation90 = srcExec.mitigation90;
      dstMaint.status778 = srcMaint.status778;
      at->specialVision = srcActor.specialVision;
      dstExec.dirtyValue = 1u;
    }
  }
  at->ai.active = true;
  refreshPe32CreatureValuation(c, profile, slot);
  s.usedSummonSlots.at(slot) = nonOrdinaryClone ? 0u : 1u;
  if (!c.native.pe32PhaseSlots.empty() && slot < c.native.pe32PhaseSlots.size()) {
    unsigned cand = 0u;
    for (;;) {
      bool inUse = false;
      for (unsigned i = 0u; i < c.world.creatures.size() && i < c.native.pe32PhaseSlots.size(); ++i) {
        if (i != slot && c.world.creatures[i].ai.active && c.native.pe32PhaseSlots[i] == cand) {
          inUse = true;
          break;
        }
      }
      if (!inUse)
        break;
      ++cand;
    }
    c.native.pe32PhaseSlots[slot] = cand;
    if (cand + 1u > c.native.nextPe32PhaseSlot)
      c.native.nextPe32PhaseSlot = cand + 1u;
  }
  at->ai.position = *point;
  at->ai.home = at->destination = *point;
  c.execution.at(slot).roamHome = *point;
  // Exact Chaos.exe 0x0048f74c -> 0x005070e0 (Creature::Init): a flying creature
  // spawned/cloned on an unsupported mid-air cell enters airborne flight immediately.
  if (s.economy.originalRules && at->flag104 != 0u && !geometry.ground(*at, *point))
    at->ai.flying = 1u;
  geometry.snap(*at, *point);
  geometry.reserve(*at, *point, true);
  if (s.economy.originalRules && slot < c.actions.motion.size()) {
    // Exact Chaos.exe 0x00506ac9..0x00506af2 (Creature::Init):
    // Face newly summoned/cloned/raised creature toward its owner's wizard
    // (0x00508250 leaves initial direction = 0 if dx == 0 && dy == 0; default 3 SE only without wizard).
    unsigned initDir = 3u;
    const auto dims = c.world.dimensions;
    for (const auto &w : c.world.creatures) {
      if (w.ai.active && w.ai.health && w.ai.owner == owner &&
          m::isWizardKind(w.ai.kind)) {
        initDir = 0u;
        const int dx = game::pe32TorusSignedDelta(w.ai.position.x, point->x, dims.x);
        const int dy = game::pe32TorusSignedDelta(w.ai.position.y, point->y, dims.y);
        if (const auto f = cs::nativeFacingFromDelta(
                dx, dy, profile.native.cameraTurn, false)) {
          initDir = f->direction;
        }
        break;
      }
    }
    c.actions.motion[slot].direction = initDir;
    c.execution.at(slot).animationFacing =
        (initDir - 2u * profile.native.cameraTurn) & 7u;
  }
  commands.reset(*at);
  increment(s.summons);
  // Exact Chaos.exe 0x0048cd9b (Illusion 86 -> 726) / 0x0048cb4b (Raise Dead 52 -> 736).
  if (spell == 86u || spell == 52u) {
    recordSimulationCue(
        c, {0u, c.native.tick, SimulationCueKind::effectCue,
            spell == 86u ? 726u : 736u, slot, spell, *point});
  }
  // Exact Chaos.exe 0x0048c9b0 -> 0x00492090 (EffectType 0x18): raising undead from
  // a graveyard tile (TileDef.flags_b0 & 4) spawns a staggered 3-step EffectType 0x18
  // column collapse (interval = 3 ticks): step 1 discovers baseZ, links respecting
  // 0x4000, blasts 0xff, and shifts baseZ+2 -> baseZ+1; step 2 shifts baseZ+1 -> baseZ;
  // step 3 replaces baseZ with TileDef[466].replacement (+0xa4).
  if (spell == 52u && isGraveyardTile && !consumedCorpseCell) {
    unsigned effSlot = UINT32_MAX;
    for (unsigned i = 0u; i < s.effects.size(); ++i) {
      if (!s.effects[i].active) {
        effSlot = i;
        break;
      }
    }
    if (effSlot != UINT32_MAX) {
      auto &ef = s.effects[effSlot];
      const unsigned nextGen = ef.generation + 1u;
      ef = {};
      ef.active = true;
      ef.generation = nextGen ? nextGen : 1u;
      ef.spell = 52u;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::terrainEdit;
      ex.source = actor;
      ex.owner = unsigned(std::max(0, owner));
      ex.aim = aim;
      ex.origin = aim;
      ex.hopsRemaining = game::kPe32GraveyardSinkTotalSteps; // 3 -> 2 -> 1 -> 0
      ex.appliedCount = 0u; // firstStepFlag != 0
      ex.pulseInterval = game::kPe32GraveyardSinkStepInterval;
      ex.pulseCounter = 0u;
      ex.remainingTicks = 12u;
      ex.resolved = false;
      ef.extended = ex;
      const cs::NativeConsequences dummyFx{};
      executeRaiseDeadGraveyardCollapse(c, profile, dummyFx, effSlot);
    } else {
      const auto d = c.world.dimensions;
      const std::uint16_t replKind =
          game::kPe32GraveyardReplacementTileIndex < profile.native.terrain.size()
              ? terrainReplacementA4(profile, game::kPe32GraveyardReplacementTileIndex)
              : std::uint16_t(0u);
      auto hasGraveFlag = [&](std::int32_t z) -> bool {
        if (z < 0 || z >= d.z)
          return false;
        const std::size_t idx =
            (std::size_t(z) * std::size_t(d.y) + std::size_t(aim.y)) *
                std::size_t(d.x) +
            std::size_t(aim.x);
        if (idx >= c.native.cells.size())
          return false;
        const unsigned k = c.native.cells[idx].kind;
        return k < profile.native.terrain.size() &&
               (profile.native.terrain[k].flags_b0 & game::kPe32GraveyardTileFlag) != 0u;
      };
      const auto sink =
          game::pe32ComputeGraveyardColumnSink(aim.z, d.z, replKind, hasGraveFlag);
      if (sink.collapsed && sink.editCount > 0u) {
        std::vector<cs::NativeTerrainEdit> edits;
        edits.reserve(sink.editCount);
        for (std::uint32_t ei = 0u; ei < sink.editCount; ++ei) {
          edits.push_back(
              {{aim.x, aim.y, sink.finalEdits[ei].z}, sink.finalEdits[ei].newTileId, 0u, 0u});
        }
        cs::editNativeTerrain(c, profile.native, edits);
        if (c.native.wizards)
          increment(c.native.wizards->terrainEdits);
      }
    }
  }
  return true;
}

bool performArtifactSummon(cs::Continuation &c, const Profile &profile,
                           m::OwnedCreatureCommands &commands, unsigned actor,
                           unsigned speciesId, m::Cell aim) {
  if (!c.native.wizards || profile.dynamicSpecies.empty() ||
      actor >= c.world.creatures.size())
    return false;
  auto &s = *c.native.wizards;
  const auto &caster = c.world.creatures.at(actor);
  const int owner = caster.ai.owner;
  unsigned chosenSpecies = speciesId;
  if (profile.dynamicSpecies.count(chosenSpecies) == 0)
    chosenSpecies = profile.dynamicSpecies.begin()->first;
  const auto &sp = profile.dynamicSpecies.at(chosenSpecies);
  auto at = std::find_if(c.world.creatures.begin(), c.world.creatures.end(),
                         [&](const auto &a) {
                           return cs::nativeWorldSummonAvailable(c, a.ai.slot);
                         });
  if (at == c.world.creatures.end())
    return false;
  const unsigned slot = at->ai.slot;
  const auto savedDormant = *at;
  at->ai.slot = slot;
  at->ai.type = sp.type;
  at->ai.kind = 1;
  at->ai.owner = owner;
  at->width = unsigned(sp.nativeType.width);
  at->height = unsigned(sp.nativeType.height);
  at->movementKind = unsigned(sp.nativeType.movementKind);
  cs::NativeCreatureGeometry geometry(c, profile.native);
  std::optional<m::Cell> point;
  if (s.economy.originalRules) {
    point = resolvePe32NearestStand(c, profile, slot, aim, false);
  }
  if (!point) {
    point = findLegalStandNear(geometry, *at, aim, c.world.dimensions, 6,
                               profile.navigationSeal.empty());
  }
  *at = savedDormant;
  if (!point)
    return false;
  cs::reuseNativeWorldSummon(c, profile.initial, slot);
  applyLoadedSpeciesToActor(c, slot, owner, sp);
  at = c.world.creatures.begin() + std::ptrdiff_t(slot);
  if (c.native.ownerVisibility) {
    c.native.ownerVisibility->definitions.at(slot) = sp.sight;
    const auto &sharing = c.native.ownerVisibility->sharing;
    const unsigned actorOwner = unsigned(owner);
    for (unsigned observer = 0; observer < 8; ++observer) {
      at->ai.visible[observer] =
          (observer == actorOwner ||
           (c.world.relation[actorOwner][observer] && sharing[actorOwner][observer]))
              ? 30
              : 0;
    }
  }
  if (c.native.worldSummonGenerations)
    c.native.worldSummonGenerations->at(slot) = c.generations.at(slot);
  resetCombatSlot(c, slot, sp.maximumHealth);
  at->ai.active = true;
  s.usedSummonSlots.at(slot) = 1;
  if (!c.native.pe32PhaseSlots.empty() && slot < c.native.pe32PhaseSlots.size()) {
    unsigned cand = 0u;
    for (;;) {
      bool inUse = false;
      for (unsigned i = 0u; i < c.world.creatures.size() && i < c.native.pe32PhaseSlots.size(); ++i) {
        if (i != slot && c.world.creatures[i].ai.active && c.native.pe32PhaseSlots[i] == cand) {
          inUse = true;
          break;
        }
      }
      if (!inUse)
        break;
      ++cand;
    }
    c.native.pe32PhaseSlots[slot] = cand;
    if (cand + 1u > c.native.nextPe32PhaseSlot)
      c.native.nextPe32PhaseSlot = cand + 1u;
  }
  at->ai.position = *point;
  at->ai.home = at->destination = *point;
  c.execution.at(slot).roamHome = *point;
  // Exact Chaos.exe 0x0048f74c -> 0x005070e0 (Creature::Init): a flying creature
  // spawned/cloned on an unsupported mid-air cell enters airborne flight immediately.
  if (s.economy.originalRules && at->flag104 != 0u && !geometry.ground(*at, *point))
    at->ai.flying = 1u;
  geometry.snap(*at, *point);
  geometry.reserve(*at, *point, true);
  // Exact Chaos.exe 0x00494f28 (Effect 0x32 summon puff): Dragon's Teeth & Summoning
  // Statues play PlaySound3D(0x2d6 = 726) when owner == localOwner ([0x644520]).
  if (owner == c.world.localOwner) {
    recordSimulationCue(
        c, {0u, c.native.tick, SimulationCueKind::effectCue, 726u, slot, 0u,
            *point});
  }
  if (s.economy.originalRules && slot < c.actions.motion.size()) {
    // Exact Chaos.exe 0x00506ac9..0x00506af2 (Creature::Init):
    // Face newly summoned creature toward its owner's wizard
    // (0x00508250 leaves initial direction = 0 if dx == 0 && dy == 0; default 3 SE only without wizard).
    unsigned initDir = 3u;
    const auto dims = c.world.dimensions;
    for (const auto &w : c.world.creatures) {
      if (w.ai.active && w.ai.health && w.ai.owner == owner &&
          m::isWizardKind(w.ai.kind)) {
        initDir = 0u;
        const int dx = game::pe32TorusSignedDelta(w.ai.position.x, point->x, dims.x);
        const int dy = game::pe32TorusSignedDelta(w.ai.position.y, point->y, dims.y);
        if (const auto f = cs::nativeFacingFromDelta(
                dx, dy, profile.native.cameraTurn, false)) {
          initDir = f->direction;
        }
        break;
      }
    }
    c.actions.motion[slot].direction = initDir;
    c.execution.at(slot).animationFacing =
        (initDir - 2u * profile.native.cameraTurn) & 7u;
  }
  commands.reset(*at);
  increment(s.summons);
  return true;
}

} // namespace mnm::encounter
