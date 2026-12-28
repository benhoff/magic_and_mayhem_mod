#include "combat_internal.hpp"
#include "../../game/simulation/pe32_ballistic_solver.hpp"
#include "../../game/simulation/pe32_kinematics_pushback.hpp"
#include "../../game/simulation/pe32_terrain_placement_intel.hpp"
#include "../../reconstruction/combat/autonomy_tables.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../command-session/native_regional.hpp"
#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <vector>

namespace mnm::encounter::combat_detail {

void Combat::handleInteractionHit(m::AutonomousCreature &a) {
  if (a.ai.action == 8 || a.ai.action == 9) {
    fireCreatureProjectile(a);
    return;
  }
  // Interactive/destructible melee strike against adjacent world object.
  const auto dObj = c.world.dimensions;
  for (const auto &obj : c.native.worldObjects) {
    if (obj.active && obj.category == cs::NativeWorldObjectKind::destructible &&
        std::max(std::abs(r::wrapped_difference(a.ai.position.x, obj.position.x, dObj.x)),
                 std::abs(r::wrapped_difference(a.ai.position.y, obj.position.y, dObj.y))) <= 1 &&
        std::abs(a.ai.position.z - obj.position.z) <= 1) {
      damageWorldObject(c, obj.id, unsigned(std::max(1, a.ai.hth.at(a.ai.type))));
      count(0);
      return;
    }
  }
  // Exact Chaos.exe 0x0050ec80 (Creature::StrikeGooeyBlob):
  // Target cell (a.destination, fallback adjacent) with (flags & 0x30) == 0x20 and
  // active Gooey Blob (EffectType 0x1a / SPELL_33) takes damage =
  // ((rand() & 0x7fffffff) % hth22) + hth22 using CreatureDef+0x1f8 (HTH[22]);
  // when remaining HP < 11 (<= 10), subtracts an extra 10, destroys the blob, and
  // latches actor+0x688 = 1 (a.routePhase = 1) so action 18 completion sets cooldown = 10.
  if (c.native.wizards) {
    const auto d = c.world.dimensions;
    auto wrapCell = [&](m::Cell q) -> m::Cell {
      return {r::normalize_coordinate(q.x, d.x),
              r::normalize_coordinate(q.y, d.y), q.z};
    };
    const m::Cell targetCell = wrapCell(a.destination);
    const bool targetInZ = targetCell.z >= 0 && targetCell.z < d.z;
    const std::size_t targetIdx =
        targetInZ ? cellIndex(d, targetCell) : c.native.cells.size();
    const std::uint16_t targetFlags =
        targetIdx < c.native.cells.size() ? c.native.cells[targetIdx].flags : 0u;
    const bool targetHasKind26 = [&]() {
      if (targetIdx >= c.actions.objects.heads.size())
        return false;
      unsigned guard = 0u;
      for (std::uint16_t cur = c.actions.objects.heads[targetIdx];
           cur != 0xffffu && cur < c.actions.objects.objects.size() && guard++ < 128u;
           cur = c.actions.objects.objects[cur].next) {
        if (c.actions.objects.objects[cur].kind == 26u)
          return true;
      }
      return false;
    }();
    const auto matchesBlob = [&](const cs::NativeExtendedEffect &ex) -> bool {
      if (targetInZ) {
        for (const auto &tc : ex.trailCells) {
          if (wrapCell(tc) == targetCell)
            return true;
        }
        if (wrapCell(ex.aim) == targetCell)
          return true;
      }
      const int rad = int(std::max(1u, ex.radius)) + 1;
      return std::abs(a.ai.position.z - ex.aim.z) <= 2 &&
             m::creatureDistance(a.ai.position, ex.aim, d) <= rad;
    };
    for (auto &ef : c.native.wizards->effects) {
      if (!ef.active || ef.spell != 33u || !ef.extended ||
          ef.extended->kind != cs::NativeExtendedEffectKind::persistentZone)
        continue;
      auto &ex = *ef.extended;
      if (!matchesBlob(ex))
        continue;
      std::uint16_t effectiveFlags = targetFlags;
      if ((effectiveFlags & 0x30u) == 0u && targetHasKind26)
        effectiveFlags |= 0x20u;
      else if ((effectiveFlags & 0x30u) == 0u)
        effectiveFlags |= 0x20u;
      const std::int32_t hth22 =
          a.ai.hth.at(game::kPe32GooeyBlobHthColumn);
      const auto strike = game::pe32EvaluateGooeyBlobStrike(
          effectiveFlags, true, static_cast<std::int32_t>(ex.remainingTicks),
          hth22, [&] { return m::nextRandom(c.native.random); });
      if (!strike.struck)
        return;
      if (strike.destroyed) {
        a.routePhase = 1u;
        for (const auto &tc : ex.trailCells) {
          unlinkActionObject(c, tc, 26u);
          const auto wt = wrapCell(tc);
          if (wt.z >= 0 && wt.z < d.z) {
            const auto idx = cellIndex(d, wt);
            if (idx < c.native.cells.size()) {
              c.native.cells[idx].flags &= static_cast<std::uint16_t>(~0x20u);
              ++c.native.cellEpoch;
              cs::NativeCreatureGeometry geom(c, p->native);
              geom.syncEditedCell(idx);
            }
          }
        }
        ex.remainingTicks = 0u;
        ef.active = false;
        ef.extended.reset();
      } else {
        ex.remainingTicks = static_cast<unsigned>(std::max<std::int32_t>(1, strike.newHp));
      }
      count(0);
      return;
    }
  }
  // Melee fallback when an interaction strike lands against an adjacent live target.
  if (a.ai.target >= 0 && unsigned(a.ai.target) < c.world.creatures.size()) {
    const auto &tgt = c.world.creatures.at(unsigned(a.ai.target));
    if (tgt.ai.active && tgt.ai.health > 0u &&
        m::creatureDistance(a.ai.position, tgt.ai.position, c.world.dimensions) <= 2) {
      hit(a);
      return;
    }
  }
  count(5);
}

bool Combat::prepareRangedKiteResponse(m::AutonomousCreature &a) {
  if (!commands || (a.chosenDestination == a.ai.position))
    return false;
  const bool wasAttacking = (a.ai.behavior == 3u && a.ai.target >= 0);
  const int savedTarget = a.ai.target;
  const m::Cell kiteDest = a.chosenDestination;
  const m::Cell startPos = a.ai.position;
  commands->move(a, kiteDest);
  // Exact Chaos.exe 0x0050bd15 (1-2KB #09 G07): verify immediate 1-step route
  // & motion segment start succeeded; return false if the route was refused.
  const bool segmentStarted =
      a.ai.motion || !(a.ai.position == startPos) ||
      (a.ai.slot < c.actions.segments.size() && c.actions.segments[a.ai.slot].count > 0u);
  if (!segmentStarted)
    return false;
  if (wasAttacking && a.ai.slot < c.execution.size()) {
    // Preserve the active attack order after stepping back so kiting archers
    // (Brownie/Elf) resume engaging their target rather than dropping to idle/flee.
    auto &exec = c.execution[a.ai.slot];
    if (exec.orders.empty()) {
      m::CreatureOrder resume;
      resume.kind = 3u;
      resume.serial = exec.nextOrderSerial++;
      resume.target = savedTarget;
      exec.orders.push_back(resume);
      exec.orderCursor.reset();
      exec.queuedCount = 1u;
      exec.queuedFlag = 1u;
    }
  }
  return true;
}

void Combat::renewMovementOrder(m::AutonomousCreature &a,
                                const std::array<unsigned, 8> &order) {
  if (!commands || !a.ai.active || a.ai.health == 0u)
    return;
  const auto dims = c.world.dimensions;
  auto validCell = [&](int x, int y, int z) {
    return dims.x > 0 && dims.y > 0 && dims.z > 0 &&
           x >= 0 && x < dims.x && y >= 0 && y < dims.y &&
           z >= 0 && z < dims.z;
  };
  // Exact Chaos.exe 0x00510010 -> 0x0051f270 (Creature::Push renewal):
  // pulseTornadoZone stores push-back descriptor {srcX, srcY, srcZ, dirX, dirY, dirZ, speed=300, maxRange}
  // in movement[slot].renewedOrder when deferring a push while a.ai.motion != 0. Never misinterpret
  // push source coordinates (e.g. srcX == 2/3/4) as a CreatureOrder::kind!
  constexpr unsigned kTornadoPushSpeed = 300u;
  if (order[6] == kTornadoPushSpeed && order[7] > 0u && order[7] <= 16u) {
    const m::Cell src{int(order[0]), int(order[1]), int(order[2])};
    if (validCell(src.x, src.y, src.z)) {
      const bool wrapToroidal = p->navigationSeal.empty();
      const auto terrainCount = p->native.terrain.size();
      cs::NativeCreatureGeometry geom(c, p->native);
      auto isWallTile = [&](std::int32_t tx, std::int32_t ty, std::int32_t tz) -> bool {
        if (tz < 0 || tz >= dims.z || tx < 0 || tx >= dims.x || ty < 0 || ty >= dims.y)
          return true;
        const std::size_t idx =
            (std::size_t(tz) * std::size_t(dims.y) + std::size_t(ty)) * std::size_t(dims.x) +
            std::size_t(tx);
        const auto &cell = c.native.cells[idx];
        return cell.kind != 0u && (cell.flags & 0x80u) == 0u &&
               cell.kind < terrainCount &&
               p->native.terrain[cell.kind].classification_94 == 0x10u;
      };
      game::Pe32ConePushbackInput pushInput{};
      pushInput.srcTile = {src.x, src.y, src.z};
      pushInput.dirTiles = {static_cast<std::int32_t>(order[3]),
                            static_cast<std::int32_t>(order[4]),
                            static_cast<std::int32_t>(order[5])};
      pushInput.maxRangeTiles = static_cast<std::int32_t>(order[7]);
      pushInput.footprintWidth = std::max<std::int32_t>(1, int(a.width));
      pushInput.footprintHeight = std::max<std::int32_t>(1, int(a.height));
      pushInput.targetTile = {a.ai.position.x, a.ai.position.y, a.ai.position.z};
      pushInput.mapWidthTiles = dims.x;
      pushInput.mapHeightTiles = dims.y;
      pushInput.mapDepthTiles = dims.z;
      pushInput.minLayerZ = 0;
      const unsigned slot = a.ai.slot;
      if (slot < c.native.initialization.size())
        c.native.initialization[slot].specialRate73c = kTornadoPushSpeed;
      a.block723 = 1u;
      m::Cell cur = a.ai.position;
      unsigned prevDir =
          slot < c.actions.motion.size() ? c.actions.motion[slot].direction : 0u;
      auto &seg = c.actions.segments.at(slot);
      auto built = seg.route;
      unsigned builtCount = 0u;
      while (builtCount < built.size()) {
        pushInput.targetTile = {cur.x, cur.y, cur.z};
        unsigned stepCat = 0u;
        auto canMoveTo = [&](game::Pe32IntVec3 cand) -> bool {
          unsigned cat = 0u;
          if (!geom.terrainMove(a, cur, {cand.x, cand.y, cand.z}, cat))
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
          const int sdx = wrapToroidal ? game::pe32TorusSignedDelta(next.x, cur.x, dims.x)
                                       : (next.x - cur.x);
          const int sdy = wrapToroidal ? game::pe32TorusSignedDelta(next.y, cur.y, dims.y)
                                       : (next.y - cur.y);
          dir8 = game::pe32DirectionFromDelta(sdx, sdy);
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
        // Exact Chaos.exe 0x0051f598: clear block723 and return without MoveTo so
        // movementBehavior (0x005100c6) falls through to normal movement resumption.
        a.block723 = 0u;
      } else {
        seg.count = builtCount;
        seg.cursor = 0u;
        for (unsigned k = 0u; k < builtCount; ++k)
          seg.route[k] = built[k];
        a.block723 = 0u;
        commands->move(a, cur);
        a.routePhase = 0u;
        a.ai.marker = 1u;
        a.block723 = 1u;
        c.execution.at(slot).block722 = 1u;
      }
      return;
    }
  }
  if (order[0] == 2u || order[0] == 4u) {
    const m::Cell dest{int(order[1]), int(order[2]), int(order[3])};
    if (validCell(dest.x, dest.y, dest.z)) {
      m::CreatureOrder o;
      o.kind = order[0];
      o.destination = dest;
      o.serial = order[7];
      commands->deliver(a, o);
      return;
    }
  } else if (order[0] == 3u) {
    const unsigned tgt = order[4];
    if (tgt < c.world.creatures.size() &&
        c.world.creatures[tgt].ai.active &&
        c.world.creatures[tgt].ai.health > 0u) {
      m::CreatureOrder o;
      o.kind = 3u;
      o.target = std::int32_t(tgt);
      o.serial = order[7];
      commands->deliver(a, o);
      return;
    }
  }
  if (!(a.destination == a.ai.position) &&
      validCell(a.destination.x, a.destination.y, a.destination.z)) {
    commands->move(a, a.destination);
  }
}

void Combat::applyLevitateWindDrift(m::AutonomousCreature &a, unsigned spell80Strength) {
  // Exact Chaos.exe 0x0050a3aa -> 0x005142b0 -> 0x0051f270 (Creature::Push):
  // Idle Levitating non-fliers drift downwind along global windDirection (0x6a291c),
  // computing maxRange = (levitateTimer * spell80Strength) / 2304 + 2 and temporarily
  // clearing +0x798 (status819), +0x784 (block784), and +0x723 (block723) around Push.
  if (!commands || !p)
    return;
  const auto dims = c.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0 || c.native.cells.empty())
    return;
  const unsigned slot = a.ai.slot;
  if (slot >= c.maintenance.size() || slot >= c.execution.size() ||
      slot >= c.actions.segments.size())
    return;
  auto &mt = c.maintenance[slot];
  if (mt.status819 == 0u)
    return;

  constexpr std::array<std::pair<int, int>, 8> kWindSrcOff = {{
      {0, 2}, {-2, 2}, {-2, 0}, {-2, -2}, {0, -2}, {2, -2}, {2, 0}, {2, 2}}};
  constexpr std::array<std::pair<int, int>, 8> kWindDirVec = {{
      {0, -1}, {1, -1}, {1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}}};

  const unsigned windDir = p->windDirection & 7u;
  const unsigned savedLev = mt.status819;
  const unsigned savedBlock784 = a.block784;
  const unsigned speed = spell80Strength > 0u ? spell80Strength : 60u;
  const unsigned maxRange = static_cast<unsigned>(
      (std::uint64_t(savedLev) * std::uint64_t(speed)) / 2304u + 2u);
  const bool wrapToroidal = p->navigationSeal.empty();
  auto normCoord = [&](int v, int span) -> int {
    return wrapToroidal ? r::normalize_coordinate(v, span)
                        : std::clamp(v, 0, std::max(0, span - 1));
  };

  const int srcX = normCoord(a.ai.position.x + kWindSrcOff[windDir].first, dims.x);
  const int srcY = normCoord(a.ai.position.y + kWindSrcOff[windDir].second, dims.y);
  const int srcZ = a.ai.position.z;

  mt.status819 = 0u;
  a.block784 = 0u;
  a.block723 = 0u;

  if (slot < c.native.initialization.size())
    c.native.initialization[slot].specialRate73c = speed;

  if (a.ai.motion) {
    c.execution[slot].routeChanged = 1u;
    a.block723 = 1u;
    a.ai.pending = 2u;
  } else {
    const auto terrainCount = p->native.terrain.size();
    cs::NativeCreatureGeometry geom(c, p->native);
    auto isWallTile = [&](std::int32_t tx, std::int32_t ty, std::int32_t tz) -> bool {
      if (tz < 0 || tz >= dims.z || tx < 0 || tx >= dims.x || ty < 0 || ty >= dims.y)
        return true;
      const std::size_t idx =
          (std::size_t(tz) * std::size_t(dims.y) + std::size_t(ty)) * std::size_t(dims.x) +
          std::size_t(tx);
      const auto &cell = c.native.cells[idx];
      return cell.kind != 0u && (cell.flags & 0x80u) == 0u &&
             cell.kind < terrainCount &&
             p->native.terrain[cell.kind].classification_94 == 0x10u;
    };

    game::Pe32ConePushbackInput pushInput{};
    pushInput.srcTile = {srcX, srcY, srcZ};
    pushInput.dirTiles = {kWindDirVec[windDir].first, kWindDirVec[windDir].second, 0};
    pushInput.maxRangeTiles = static_cast<std::int32_t>(maxRange);
    pushInput.footprintWidth = std::max<std::int32_t>(1, int(a.width));
    pushInput.footprintHeight = std::max<std::int32_t>(1, int(a.height));
    pushInput.targetTile = {a.ai.position.x, a.ai.position.y, a.ai.position.z};
    pushInput.mapWidthTiles = dims.x;
    pushInput.mapHeightTiles = dims.y;
    pushInput.mapDepthTiles = dims.z;
    pushInput.minLayerZ = 0;

    a.block723 = 1u;
    m::Cell cur = a.ai.position;
    unsigned prevDir =
        slot < c.actions.motion.size() ? c.actions.motion[slot].direction : 0u;
    auto &seg = c.actions.segments[slot];
    auto built = seg.route;
    unsigned builtCount = 0u;
    while (builtCount < built.size()) {
      pushInput.targetTile = {cur.x, cur.y, cur.z};
      unsigned stepCat = 0u;
      auto canMoveTo = [&](game::Pe32IntVec3 cand) -> bool {
        unsigned cat = 0u;
        // Exact Chaos.exe 0x004f6390 -> 0x004f3990: terrain movement test (not occupancy-checked).
        if (!geom.terrainMove(a, cur, {cand.x, cand.y, cand.z}, cat))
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
        const int sdx = wrapToroidal ? game::pe32TorusSignedDelta(next.x, cur.x, dims.x)
                                     : (next.x - cur.x);
        const int sdy = wrapToroidal ? game::pe32TorusSignedDelta(next.y, cur.y, dims.y)
                                     : (next.y - cur.y);
        dir8 = game::pe32DirectionFromDelta(sdx, sdy);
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
      commands->move(a, cur);
      a.routePhase = 0u;
      a.ai.marker = 1u;
      a.block723 = 1u;
      c.execution[slot].block722 = 1u;
    }
  }

  mt.status819 = savedLev;
  a.block784 = savedBlock784;
}

void Combat::reactivateLevitate(m::AutonomousCreature &a) {
  // Exact Chaos.exe 0x0050f6ca..0x0050f6e2 -> 0x00520c70 (Creature::ActivateLevitate):
  // Called on tickStunAction exit when status819 (+0x798) > 0. Clears +0x798,
  // clears blockDE3 (+0xde3) and flight110 (+0x110), sets flag104 (+0x104) = 1
  // for non-flyers, resolves lift target via 0x004f5230 (Map::FindNearestValidPlacement)
  // + 0x00517e80(reset=1), calls MoveTo (0x0050fae0), and restores +0x798.
  if (!commands || !p)
    return;
  const auto dims = c.world.dimensions;
  if (dims.x <= 0 || dims.y <= 0 || dims.z <= 0 || c.native.cells.empty())
    return;
  const unsigned slot = a.ai.slot;
  if (slot >= c.maintenance.size() || slot >= c.execution.size())
    return;
  auto &mt = c.maintenance[slot];
  if (mt.status819 == 0u)
    return;
  const unsigned savedLev = mt.status819;
  mt.status819 = 0u;
  if (a.ai.action == 6u)
    return;
  if (a.blockDE3 != 0u)
    a.blockDE3 = 0u;
  if (a.form != 0u) {
    mt.status819 = savedLev;
    return;
  }
  mt.status114 = 0u;
  bool canFly = (a.movementKind == 3u || a.animationKind == 3u);
  unsigned flyingHeight = 0u;
  if (const auto spIt = p->dynamicSpecies.find(a.ai.type);
      spIt != p->dynamicSpecies.end()) {
    if (spIt->second.canFly != 0u)
      canFly = true;
    flyingHeight = spIt->second.flyingHeight;
  } else if (a.ai.type < p->native.types.size()) {
    if (p->native.types[a.ai.type].canFly != 0u)
      canFly = true;
  }
  const m::Cell pos = a.ai.position;
  int liftDelta =
      (80u < p->spellCfg.size() && p->spellCfg[80u].loaded)
          ? p->spellCfg[80u].data1
          : 3;
  if (!canFly) {
    a.flag104 = 1u;
  } else if (flyingHeight > 0u) {
    liftDelta = int(flyingHeight);
  }
  const int topZ = std::min(dims.z - 1, pos.z + std::max(1, liftDelta));
  const std::optional<m::Cell> liftDest =
      resolvePe32NearestStand(c, *p, slot, m::Cell{pos.x, pos.y, topZ}, false);
  if (liftDest && !(*liftDest == pos))
    commands->move(a, *liftDest);
  mt.status819 = savedLev;
  c.execution[slot].dirtyValue = 1u;
}

void Combat::expireCreatureStatus(m::AutonomousCreature &a) {
  auto &mt = c.maintenance.at(a.ai.slot);
  if (mt.status114 == 2u) {
    // Native fix for Chaos.exe 0x00507d69 / 0x00507e85..0x00507ea4:
    // hyperbolic cure vs. ImmuneSystem (+0x2c), no damage on cure tick,
    // 8/12-neighbor contagion vs. each neighbor's ImmuneSystem (+0x2c), and +50-tick reload.
    const auto &nt = p->native.types.at(a.ai.type);
    game::simulation::Pe32CreatureSpeciesTraits traits{};
    traits.speciesId = int(a.ai.type);
    traits.tileSizeXY = std::max(1, nt.width);
    traits.immuneSystem = int(nt.periodicResistance);
    const auto spIt = p->dynamicSpecies.find(a.ai.type);
    traits.intelligence =
        spIt != p->dynamicSpecies.end() ? int(spIt->second.intelligence) : 50;

    game::simulation::Pe32CreatureStatusState st{};
    st.alive = a.ai.active && a.ai.health > 0u;
    st.invulnerableDamageFlag = (a.ai.physical != 0u);
    st.pestilenceActive = true;
    st.pestilenceNextTick = mt.status118;
    st.pestilenceSourceHandle = int(mt.status74c);

    // Exact Chaos.exe 0x00507ce7..0x00507d41: draw cureRoll FIRST (only while living)
    // with & 0x7fffffff before scanning the 8/12 same-Z neighbor ring cells.
    const int cureRoll =
        st.alive ? int((m::nextRandom(c.native.random) & 0x7fffffffu) % 100u) : 0;

    const bool strictPest = p->pe32StatusTick.strictPe32PestilenceQuirks;
    const std::uint32_t pestStrength =
        static_cast<std::uint32_t>(std::max<std::int32_t>(0, p->pe32StatusTick.spell65Strength));
    // Exact Chaos.exe 0x00507d4b -> 0x00507e7b -> 0x00507ee0: cure clears [self+0x114]
    // BEFORE the 8/12-cell contagion scan runs, so under strictPe32PestilenceQuirks a
    // self-occupying ring cell (e.g. mid-move or 2x2 creature) sees status114 == 0 and
    // can immediately re-infect itself on the same tick.
    const std::uint32_t selfStayDenom =
        pestStrength + static_cast<std::uint32_t>(std::max<std::int32_t>(0, traits.immuneSystem));
    const int selfStayChance =
        (selfStayDenom > 0u) ? int((pestStrength * 100u) / selfStayDenom) : 0;
    const bool selfCuredPreScan = strictPest && st.alive && (cureRoll > selfStayChance);
    auto neighborSpreadChance = [&](int neighborImmune) -> int {
      const std::int32_t resist = strictPest ? traits.intelligence : neighborImmune;
      const std::uint32_t denom =
          pestStrength + static_cast<std::uint32_t>(std::max<std::int32_t>(0, resist));
      return (denom > 0u) ? int((pestStrength * 100u) / denom) : 0;
    };

    std::vector<unsigned> neighborSlots;
    std::vector<game::simulation::Pe32PestilenceNeighbor> neighbors;
    const auto dPest = c.world.dimensions;
    const bool hasGrid =
        dPest.x > 0 && dPest.y > 0 && dPest.z > 0 &&
        a.ai.position.z >= 0 && a.ai.position.z < dPest.z &&
        c.native.cells.size() >=
            std::size_t(dPest.x) * std::size_t(dPest.y) * std::size_t(dPest.z);

    if (hasGrid) {
      // Probe 8-cell (0x005e4e70) or 12-cell (0x005e4eb0) same-Z neighbor ring via
      // cell.occupant (skipping 0xffff with no PRNG draw), using each neighbor's
      // ImmuneSystem (+0x2c) and stopping once ONE uninfected neighbor gets infected.
      const game::simulation::Pe32GridOffset2D *ringData =
          (traits.tileSizeXY == 2) ? game::simulation::kPe32PestilenceRing2x2.data()
                                   : game::simulation::kPe32PestilenceRing1x1.data();
      const std::size_t ringCount =
          (traits.tileSizeXY == 2) ? game::simulation::kPe32PestilenceRing2x2.size()
                                   : game::simulation::kPe32PestilenceRing1x1.size();
      for (std::size_t ri = 0; ri < ringCount; ++ri) {
        const int nx = r::normalize_coordinate(a.ai.position.x + ringData[ri].dx, dPest.x);
        const int ny = r::normalize_coordinate(a.ai.position.y + ringData[ri].dy, dPest.y);
        const std::size_t idx = cellIndex(dPest, {nx, ny, a.ai.position.z});
        const std::uint16_t occ = c.native.cells[idx].occupant;
        if (occ == 0xffffu || occ == 0u)
          continue;
        const unsigned otherSlot = unsigned(occ - 1u);
        if (otherSlot >= c.world.creatures.size() ||
            (!strictPest && otherSlot == a.ai.slot))
          continue;
        const bool alreadyInf =
            (otherSlot == a.ai.slot && selfCuredPreScan)
                ? false
                : (c.maintenance.at(otherSlot).status114 != 0u);
        const auto otherType = c.world.creatures.at(otherSlot).ai.type;
        const int otherImmune =
            (otherType < p->native.types.size())
                ? int(p->native.types.at(otherType).periodicResistance)
                : traits.immuneSystem;
        const int spreadRoll =
            int((m::nextRandom(c.native.random) & 0x7fffffffu) % 100u);
        neighborSlots.push_back(otherSlot);
        neighbors.push_back(
            game::simulation::Pe32PestilenceNeighbor{alreadyInf, spreadRoll, otherImmune});
        if (!alreadyInf && spreadRoll < neighborSpreadChance(otherImmune))
          break; // Exact 0x00507ea4 -> 0x00507ed7 early return (do not consume more PRNG)
      }
    } else {
      // Fallback when running without a populated cell grid (synthetic test harness).
      const std::size_t maxNeighbors = (traits.tileSizeXY == 2) ? 12u : 8u;
      for (const auto &other : c.world.creatures) {
        if (neighbors.size() >= maxNeighbors)
          break;
        if (!other.ai.active || other.ai.slot == a.ai.slot ||
            other.ai.position.z != a.ai.position.z)
          continue;
        const int dxy = std::max(
            std::abs(r::wrapped_difference(a.ai.position.x, other.ai.position.x, dPest.x)),
            std::abs(r::wrapped_difference(a.ai.position.y, other.ai.position.y, dPest.y)));
        if (dxy > traits.tileSizeXY)
          continue;
        const bool alreadyInf = c.maintenance.at(other.ai.slot).status114 != 0u;
        const int otherImmune =
            (other.ai.type < p->native.types.size())
                ? int(p->native.types.at(other.ai.type).periodicResistance)
                : traits.immuneSystem;
        const int spreadRoll =
            int((m::nextRandom(c.native.random) & 0x7fffffffu) % 100u);
        neighborSlots.push_back(other.ai.slot);
        neighbors.push_back(
            game::simulation::Pe32PestilenceNeighbor{alreadyInf, spreadRoll, otherImmune});
        if (!alreadyInf && spreadRoll < neighborSpreadChance(otherImmune))
          break;
      }
    }

    const auto pest = game::simulation::StepPe32PestilenceTick(
        st, traits, p->pe32StatusTick, c.native.tick, cureRoll, neighbors,
        strictPest);
    mt.status114 = st.pestilenceActive ? 2u : 0u;
    mt.status118 = pest.nextTick;
    if (!st.pestilenceActive && mt.statusEffect == 0x2c9u)
      mt.statusEffect.reset();
    if (pest.damageDealt > 0 && a.ai.active && a.ai.health)
      health(a, m::Entry::signedHealth, -pest.damageDealt, int(mt.status74c), -1, true);
    for (const std::size_t idx : pest.newlyInfectedIndices) {
      auto &nm = c.maintenance.at(neighborSlots[idx]);
      nm.status114 = 2u;
      nm.status118 = c.native.tick + game::simulation::kPe32PestilenceTickInterval;
      nm.status74c = mt.status74c;
      // Exact Chaos.exe 0x00516104..0x00516134: Pestilence contagion plays 713
      // only when creature+0x120 (Pestilence audio handle) is 0.
      if (neighborSlots[idx] < c.world.creatures.size() &&
          nm.statusEffect != 0x2c9u) {
        if (!nm.statusEffect.has_value())
          nm.statusEffect = 0x2c9u;
        recordSimulationCue(
            c, {0u, c.native.tick, SimulationCueKind::effectCue, 713u,
                neighborSlots[idx], 65u, c.world.creatures[neighborSlots[idx]].ai.position});
      }
    }
    c.execution.at(a.ai.slot).dirtyValue = 1;
    return;
  }
  mt.status114 = 0;
  mt.status118 = 0;
  if (!mt.status819 && !mt.status744 && mt.status8cd == 0)
    a.block723 = 0;
  if (!mt.flight110 && mt.status8cd == 0)
    a.block71c = 0;
  c.execution.at(a.ai.slot).dirtyValue = 1;
}

void Combat::handleMaintenanceOwnerEvent(m::AutonomousCreature &a, unsigned owner) {
  const unsigned slot = a.ai.slot;
  auto &exec = c.execution.at(slot);
  auto &mt = c.maintenance.at(slot);
  // Exact Chaos.exe 0x00518174: read SPELL[52].Data1 ([0x6ba65d]), default 75.
  const int basePct =
      (p && p->spellCfg[52].loaded && p->spellCfg[52].data1 > 0)
          ? p->spellCfg[52].data1
          : 75;

  // Exact Chaos.exe 0x00518183 -> 0x0051830c..0x005183bf (living-target undead conversion):
  // When animation8bd != 0 on a living creature (health != 0), verify cell occupancy
  // via 0x004f13f0; if blocked, destroy via 0x00506d30 and return; else mark +0x98=1 /
  // +0xf8=1, scale HP by SPELL[52].Data1% (min 1), and play stand-up action 22 unless
  // species in {11, 13, 14}.
  if (a.ai.active && a.ai.health != 0u && mt.animation8bd != 0u) {
    cs::NativeCreatureGeometry g(c, p->native);
    if (!g.cell(a, a.ai.position)) {
      remove(a);
      mt.animation8bd = 0u;
      return;
    }
    mt.random98 = 1u;
    a.ai.physical = 1u; // +0xf8 raised/undead flag (0x0051836e)
    const unsigned maxHp = std::max(1u, a.ai.maximumHealth);
    const unsigned scaledHp =
        std::max(1u, (a.ai.health * static_cast<unsigned>(std::max(1, basePct))) / 100u);
    a.ai.health = std::min(maxHp, scaledHp);
    auto hs = healthState(a);
    hs.health = a.ai.health;
    hs.bar = std::min(14u, (a.ai.health * 15u) / maxHp);
    store(a, hs);
    if (commands && a.ai.type != 11u && a.ai.type != 13u && a.ai.type != 14u)
      commands->action(a, 22u);
    if (owner < 8u && a.ai.visible[owner] == 0u)
      a.ai.visible[owner] = 1u;
    exec.dirtyValue = 1u;
    count(5);
    return;
  }

  // Exact Chaos.exe 0x00518214..0x005183cf (Creature::Resurrect Phase 2):
  // When animation8bd reaches event 2 on a dead corpse, revive in-place.
  if (a.ai.active && a.ai.health == 0u &&
      (a.ai.corpseA != 0u || a.ai.corpseB != 0u)) {
    cs::NativeCreatureGeometry g(c, p->native);
    if (!g.cell(a, a.ai.position)) {
      mt.animation8bd = 0u;
      return;
    }
    // Exact Chaos.exe 0x00518174..0x005182ae: SPELL_52.Data1 ([0x6ba65d], default 75%)
    // minus decay quarter per corpseB stage.
    int pct = basePct;
    if (a.ai.corpseB == 1u)
      pct -= basePct / 4;
    else if (a.ai.corpseB == 2u)
      pct -= 2 * (basePct / 4);
    else if (a.ai.corpseB == 3u)
      pct -= 3 * (basePct / 4);
    pct = std::max(1, pct);

    // Exact Chaos.exe 0x00518220..0x0051824d: only run owner-change cleanup when
    // oldOwner != newOwner, and preserve stunned behavior == 8 (0x0051823b..0x0051823e).
    const bool ownerChanged = (a.ai.owner != int(owner));
    const bool preserveStun = (a.ai.behavior == 8u);
    const unsigned savedMode = a.mode;
    const unsigned savedAbsorptionTimer = exec.absorptionTimer;

    g.reserve(a, a.ai.position, true);
    unregisterCorpse(a);
    if (ownerChanged) {
      a.ai.owner = int(owner);
      a.ai.pending = 0u;
    }
    a.ai.corpseA = 0u;
    a.ai.corpseB = 0u;
    a.ai.history = 0u;
    a.ai.recent = 0u;
    a.ai.target = -1;
    a.ai.marker = 0u;
    a.ai.motion = 0u;
    a.ai.engaged = 0u;
    a.ai.incoming = 0u;
    if (!preserveStun)
      a.ai.pending = 0u;
    a.ai.physical = 1u; // +0xf8 raised flag (0x0051836e): no second corpse
    a.block71c = 0u;
    a.block723 = 0u;
    a.block784 = 0u;
    a.mode = preserveStun ? savedMode : 0u;
    a.protection8c9 = 0u;

    const auto savedHome = exec.roamHome;
    const auto savedRange = exec.roamRange;
    const auto savedKind = exec.roamKind;
    const auto savedFacing = exec.animationFacing;
    exec = {};
    exec.roamHome = savedHome;
    exec.roamRange = savedRange;
    exec.roamKind = savedKind;
    exec.animationFacing = savedFacing;
    if (preserveStun)
      exec.absorptionTimer = savedAbsorptionTimer;
    if (a.ai.type < p->native.types.size())
      exec.power84 = p->native.types[a.ai.type].magicResist;
    exec.dirtyValue = 1u;

    mt = {};
    mt.random98 = 1u;     // 0x00518363: raised creatures draw 1 main PRNG/tick (0x00509ec9)
    mt.animation8bd = 1u; // cleared on next tick via MaintenanceAnimation::owner ev=1

    const unsigned maxHp = std::max(1u, a.ai.maximumHealth);
    const unsigned revivedHp = std::max(1u, (maxHp * unsigned(pct)) / 100u);
    resetCombatSlot(c, slot, maxHp);
    a.ai.health = revivedHp;
    auto hs = healthState(a);
    hs.health = revivedHp;
    hs.bar = std::min(14u, (revivedHp * 15u) / maxHp);
    hs.cacheB = mt.animation8bd;
    store(a, hs);

    if (c.native.ownerVisibility && owner < 8u) {
      const auto &sharing = c.native.ownerVisibility->sharing;
      for (unsigned observer = 0u; observer < 8u; ++observer) {
        a.ai.visible[observer] =
            (observer == owner ||
             (c.world.relation[owner][observer] && sharing[owner][observer]))
                ? 30u
                : 0u;
      }
    } else if (owner < 8u && a.ai.visible[owner] == 0u) {
      a.ai.visible[owner] = 1u;
    }

    // Exact 0x00518220..0x00518242: preserve stunned behavior == 8 on owner transfer; otherwise reset to idle (1).
    if (!preserveStun && commands)
      commands->transition(a, 1u);
    // 0x0051839d..0x005183b6: non-Skeleton/Zombie/Wraith plays reverse death stand-up (action 22).
    if (commands && a.ai.type != 11u && a.ai.type != 13u && a.ai.type != 14u)
      commands->action(a, 22u);
    cs::updateNativeWorldPlannerSources(c);
    count(5);
    return;
  }
  exec.dirtyValue = 1u;
  if (owner < 8u && a.ai.visible[owner] == 0u)
    a.ai.visible[owner] = 1u;
  count(5);
}

void Combat::runStrategicCreatureWork(m::AutonomousCreature &a) {
  // Exact Chaos.exe 0x0052a94f..0x0052a998 -> 0x00523470 (Creature::StrategicCreatureWork)
  // -> 0x00523860 (Creature::ChooseRoamRegion) delegated directly to portable strategy.cpp:
  // 0x0052a94f only gates on active + health + owner controller before calling 0x00523470.
  // In particular, stunned (beh==8) and forced-move (blockDE3!=0) creatures still run
  // 0x00523470 so the flee branch writes a.ai.target (0x0052370d) before 0x0051c3a0
  // (sv.substate) or 0x0050ad10 (sv.attack) applies its own behavior/flag guards.
  if (!commands || !a.ai.active || !a.ai.health ||
      m::isWizardKind(a.ai.kind) || a.ai.type == 22u) {
    return;
  }
  if (a.ai.owner < 0 || a.ai.owner >= 8)
    return;
  auto &exec = c.execution.at(a.ai.slot);
  if (a.region < 0 && !c.native.regions.empty())
    a.region = resolveActorRegion(a);

  cs::NativeCreatureGeometry geom(c, p->native);
  const auto dims = c.world.dimensions;
  m::StrategyEnvironment env;
  env.regions.reserve(c.native.regions.size());
  for (const auto &nr : c.native.regions)
    env.regions.push_back(nr.position);
  env.regionCapacity = std::int32_t(env.regions.size());
  env.waterline = p->native.environment.waterline;
  if (!c.native.pe32PhaseSlots.empty()) {
    env.phaseSlotIndex = [this](unsigned slot) -> unsigned {
      if (slot < c.native.pe32PhaseSlots.size() &&
          c.native.pe32PhaseSlots[slot] != UINT32_MAX) {
        return c.native.pe32PhaseSlots[slot];
      }
      return slot;
    };
  }

  // GAP-512B-57 (0x005239d5): populate blocked columns from Places of Power (0x6c5c84).
  if (c.native.wizards && !c.native.wizards->strategic.powerPoints.empty()) {
    env.blockedColumns.reserve(c.native.wizards->strategic.powerPoints.size());
    for (const auto &pt : c.native.wizards->strategic.powerPoints)
      env.blockedColumns.push_back(pt);
  } else if (c.native.regionalDanger &&
             !c.native.regionalDanger->inputs.observationPoints.empty()) {
    env.blockedColumns.reserve(c.native.regionalDanger->inputs.observationPoints.size());
    for (const auto &pt : c.native.regionalDanger->inputs.observationPoints)
      env.blockedColumns.push_back(pt);
  }

  // GAP-512B-20 (0x00523484 / 0x005234da): honor strategyGuard (+0x8e5) scenario suppression.
  if (exec.strategyGuard != 0u) {
    env.scenarios.push_back({1u, 1u, 1u, a.ai.slot});
    env.scenarioActor = [](const m::StrategicScenario &sc) -> std::optional<unsigned> {
      return sc.key;
    };
  }

  auto regionReachable = [this, &geom, dims](const m::AutonomousCreature &actor,
                                             int fromRegion, int toRegion,
                                             unsigned budgetLimit) -> bool {
    if (fromRegion < 0 || toRegion < 0 ||
        unsigned(fromRegion) >= c.native.regions.size() ||
        unsigned(toRegion) >= c.native.regions.size())
      return false;
    if (fromRegion == toRegion)
      return true;
    std::array<int, 50> path{};
    path.fill(-1);
    int budget = int(budgetLimit);
    auto searchCopy = c.native.regionalSearch;
    const auto query = cs::nativeRegionalQuery(geom, actor, {actor.ai.slot, actor.ai.owner, 0, 0});
    const auto lower = cs::nativeRegionalServices(c, p->native, geom, actor);
    const auto res = m::searchNavigationRegions(c.native.regions, fromRegion, toRegion,
                                      query, dims, path, budget, true, searchCopy,
                                      lower);
    return res == 1;
  };

  m::StrategyServices sv;
  sv.random = [this] { return m::nextRandom(c.native.random); };
  // Exact Chaos.exe 0x005235f8 -> 0x00524910 (Creature::TargetAdmitted):
  // greedy local reachability walk using originalRouteOffsets, accept_creature_move
  // (ignoreOccupants = true), and melee reach.
  m::AiGeometry admitGeom;
  admitGeom.routeOffsets = m::originalRouteOffsets;
  admitGeom.reach = [&geom, dims](const m::AutonomousCreature &a,
                                  const m::AutonomousCreature &b,
                                  m::Cell pCell) {
    pCell.x = r::normalize_coordinate(pCell.x, dims.x);
    pCell.y = r::normalize_coordinate(pCell.y, dims.y);
    return geom.reach(a, b, pCell);
  };
  admitGeom.legal = [&geom, dims](const m::AutonomousCreature &a,
                                  m::Cell from, m::Cell to, unsigned ignore) {
    int category = 5;
    from.x = r::normalize_coordinate(from.x, dims.x);
    from.y = r::normalize_coordinate(from.y, dims.y);
    to.x = r::normalize_coordinate(to.x, dims.x);
    to.y = r::normalize_coordinate(to.y, dims.y);
    return r::accept_creature_move(a.ai.slot + 1, {from.x, from.y, from.z},
                                   {to.x, to.y, to.z}, ignore != 0, category,
                                   geom.acceptance());
  };
  sv.admit = [dims, admitGeom](const m::AutonomousCreature &self,
                               const m::AutonomousCreature &cand) -> bool {
    // Exact Chaos.exe 0x005235f8: calls Creature::TargetAdmitted (0x00524910)
    // unconditionally for both melee and ranged creatures (no ranged bypass).
    return m::targetAdmitted(self, cand, dims, admitGeom);
  };
  sv.attack = [this](m::AutonomousCreature &actor, const m::AutonomousCreature &target) {
    // Exact Chaos.exe 0x0052364f -> 0x0050ad10 (Creature::Attack): only skips when
    // already in behavior 3 targeting the same slot (behavior 9 -> 3 must transition).
    if (!(actor.ai.behavior == 3u &&
          actor.ai.target == std::int32_t(target.ai.slot))) {
      (void)commands->target(actor, std::int32_t(target.ai.slot));
    }
  };
  sv.releaseAlternate = [this](m::AutonomousCreature &, const m::AutonomousCreature &alt) {
    if (alt.ai.slot < c.world.creatures.size()) {
      auto &mutAlt = c.world.creatures.at(alt.ai.slot);
      if (mutAlt.ai.incoming > 0u)
        --mutAlt.ai.incoming;
    }
  };
  sv.action = [this](m::AutonomousCreature &actor, unsigned act) {
    commands->action(actor, act);
  };
  sv.substate = [this](m::AutonomousCreature &actor, unsigned sub) {
    // Exact Chaos.exe 0x00523715 -> 0x0051c3a0 (SetAutonomousSubstate):
    // honor all 0x0051c3a0 guards including Levitate (+0x798 = status819), clear
    // readiness/marker, set substate/countdown, and unconditionally call
    // SetBehaviour(11) (0x0050aa30) even when already in behavior 11 (e.g. sub 1 -> 2).
    if (actor.ai.type == 27u) {
      commands->reset(actor);
      return;
    }
    const bool levitating = actor.ai.slot < c.maintenance.size() &&
                            c.maintenance[actor.ai.slot].status819 > 0u;
    const bool inForm = (actor.form != 0u) || levitating;
    if (actor.ai.type == 22u || actor.ai.pending == 8u ||
        actor.ai.behavior == 15u || actor.ai.behavior == 6u ||
        actor.ai.behavior == 8u || actor.ai.behavior == 16u ||
        actor.mode != 0u || actor.block784 != 0u || actor.blockDE3 != 0u ||
        (inForm && !actor.formCapability && actor.animationKind != 3u) ||
        actor.block71c != 0u || actor.block723 != 0u) {
      return;
    }
    actor.ai.readiness = 0u;
    actor.ai.marker = 0u;
    actor.substate = sub;
    actor.ai.countdown = sub;
    commands->transition(actor, 11u);
  };
  sv.insideInnerRadius = [dims](m::Cell pCell, m::Cell qCell, int radius) {
    int dx = std::abs(pCell.x - qCell.x);
    int dy = std::abs(pCell.y - qCell.y);
    if (dims.x > 0 && dx > dims.x / 2)
      dx = dims.x - dx;
    if (dims.y > 0 && dy > dims.y / 2)
      dy = dims.y - dy;
    const int dz = pCell.z - qCell.z;
    const int d2 = ((dx * 32) * (dx * 32) + (dy * 32) * (dy * 32) +
                    (dz * 16) * (dz * 16)) >> 10;
    return d2 <= radius * radius;
  };
  sv.legal = [&geom, boundary = p->native.boundary](const m::AutonomousCreature &actor,
                                                   m::Cell cell) {
    // Exact Chaos.exe 0x00523a78 -> 0x004f4900 (Map::IsLegalCell):
    // tests terrain + water-depth (!check_41a0) + support without creature occupancy.
    return cs::nativeRegionalLegal(geom, actor, cell, boundary);
  };
  sv.water = [&geom](const m::AutonomousCreature &actor, m::Cell cell) {
    // Exact Chaos.exe 0x00523a9b..0x00523b3c -> 0x00414890 -> 0x004f4330:
    // chooseRoamRegion's predicate tests whether the candidate cell has supported
    // ground (roamKind 1 = land roam, roamKind 2 = airborne !ground above waterline,
    // roamKind 3 = supported underwater cell below waterline).
    return geom.ground(actor, cell);
  };
  sv.regionReach = regionReachable;
  sv.move = [this](m::AutonomousCreature &actor, m::Cell dest) {
    commands->move(actor, dest);
  };

  // chooseRoamRegion requires regionCapacity > 1; suppress roaming cleanly on
  // 0/1-region maps without disabling hostile target acquisition or flee/evade.
  const int savedRoamRange = exec.roamRange;
  if (env.regionCapacity <= 1)
    exec.roamRange = 0;
  m::strategicCreatureWork(a, exec, c.world, env, sv);
  if (env.regionCapacity <= 1)
    exec.roamRange = savedRoamRange;
}

void Combat::recordActionCue(const m::AutonomousCreature &a, m::ActionCue cueKind) {
  count(5);
  // Exact Chaos.exe vocalization cues:
  //   interaction (0x0050f090 action 6 event 3 -> 0x00570a90 taunt, auxArg = 1)
  //   strike      (0x0050e90a / 0x005170e0 event 3 melee vocalization, auxArg = 2)
  //   pain        (0x0050f71c stun action event 3 pain vocalization, auxArg = 3)
  //   idle        (0x0050f090 action 1 event 3 -> 0x005705e0 idle sound, auxArg = 4)
  //   remove      (0x0050f090 action 19 event 3 -> 0x00570bd0 remove/death sound, auxArg = 5)
  unsigned auxKind = 0u;
  if (cueKind == m::ActionCue::interaction)
    auxKind = 1u;
  else if (cueKind == m::ActionCue::strike)
    auxKind = 2u;
  else if (cueKind == m::ActionCue::pain)
    auxKind = 3u;
  else if (cueKind == m::ActionCue::idle)
    auxKind = 4u;
  else if (cueKind == m::ActionCue::remove)
    auxKind = 5u;
  if (auxKind != 0u) {
    recordSimulationCue(c, {0u, c.native.tick, SimulationCueKind::actionAudio, unsigned(a.ai.type),
                            a.ai.slot, auxKind, a.ai.position});
  }
}

void Combat::handleHellHoundDeathBlast(m::AutonomousCreature &a, int power, unsigned dropoff) {
  // Exact Chaos.exe 0x0050d601..0x0050d62e -> 0x00520100(min(150, status78c*Data1+Damage), SpellStrength):
  // Hell Hound (type == 8) death blast damages living creatures (including allies under originalRules)
  // and removes the exploded creature without a corpse.
  if (c.native.wizards) {
    const auto &ws = *c.native.wizards;
    const auto origin = a.ai.position;
    const int owner = a.ai.owner;
    const unsigned slot = a.ai.slot;
    const int effPower = std::min(150, std::max(0, power));
    const unsigned effDropoff = std::max<unsigned>(1u, dropoff);
    if (ws.economy.originalRules) {
      // Exact Chaos.exe 0x00520100..0x00520468 (Creature::Explode):
      //   maxRadius = effPower / effDropoff
      //   dist      = pe32Octant3DDist(2*|dx|, 2*|dy|, |dz|) / 4  (0x004eaca0 -> 0x004eac10)
      //   if dist < maxRadius && LOS -> TakeSpellDamage(effPower - dist * effDropoff)
      // Note: 0x00520468 calls 0x00514860 without burn ignition.
      const int maxRadius = effPower / int(effDropoff);
      const auto dims = c.world.dimensions;
      if (a.ai.type != 6u) {
        recordSimulationCue(
            c, {0u, c.native.tick, SimulationCueKind::effectCue,
                1023u, slot, 0u, origin});
      }
      if (maxRadius > 0) {
        const auto terrainCount = p ? p->native.terrain.size() : 0u;
        const bool wrapToroidal = !p || p->navigationSeal.empty();
        const int wSub = std::max(1, dims.x * 32);
        const int hSub = std::max(1, dims.y * 32);
        const int dSub = std::max(1, dims.z * 16);
        auto wrapSub = [](int v, int span) -> int {
          int r = v % span;
          return r < 0 ? r + span : r;
        };
        const game::Pe32IntVec3 originSub{
            wrapSub(a.finePosition.x + a.aimXY, wSub),
            wrapSub(a.finePosition.y + a.aimXY, hSub),
            std::clamp<std::int32_t>(a.finePosition.z + a.aimZ, 0,
                                     std::max(0, dSub - 1))};
        const game::Pe32VoxelSolidProbe voxelProbe =
            [this, dims, terrainCount](std::int32_t tx, std::int32_t ty,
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
          if (cell.kind == 0u || (cell.flags & 0x80u) != 0u ||
              !p || cell.kind >= terrainCount)
            return false;
          const auto byte = std::to_integer<std::uint8_t>(
              p->native.terrain[cell.kind]
                  .unknown_00[unsigned(vy & 7) + unsigned(vz & 3) * 8u]);
          return (byte & (0x80u >> unsigned(vx & 7))) != 0u;
        };
        for (auto &other : c.world.creatures) {
          if (!other.ai.active || !other.ai.health || other.ai.slot == slot)
            continue;
          const int adx = std::abs(
              wrapToroidal ? r::wrapped_difference(other.ai.position.x, origin.x, dims.x)
                           : (other.ai.position.x - origin.x));
          const int ady = std::abs(
              wrapToroidal ? r::wrapped_difference(other.ai.position.y, origin.y, dims.y)
                           : (other.ai.position.y - origin.y));
          const int adz = std::abs(other.ai.position.z - origin.z);
          int v0 = adx * 2;
          int v1 = ady * 2;
          int v2 = adz;
          if (v0 < v1) std::swap(v0, v1);
          if (v1 < v2) std::swap(v1, v2);
          if (v0 < v1) std::swap(v0, v1);
          const int dist = (2 * v0 + v1 + v2) / 4;
          if (dist >= maxRadius)
            continue;
          const int dmg = effPower - dist * int(effDropoff);
          if (dmg <= 0)
            continue;
          if (p && !c.native.cells.empty()) {
            const game::Pe32IntVec3 aimSub{
                wrapSub(other.finePosition.x + other.aimXY, wSub),
                wrapSub(other.finePosition.y + other.aimXY, hSub),
                std::clamp<std::int32_t>(other.finePosition.z + other.aimZ, 0,
                                         std::max(0, dSub - 1))};
            if (!(originSub.x == aimSub.x && originSub.y == aimSub.y &&
                  originSub.z == aimSub.z)) {
              const auto sol = game::pe32SolveBallisticThrowVelocity(
                  originSub, aimSub, /*speed=*/28, dims.x, dims.y, dims.z,
                  voxelProbe, /*fineCheck=*/true, game::kPe32BallisticGravity);
              if (!sol.clear)
                continue;
            }
          }
          health(other, m::Entry::defendedDamage, dmg, owner, int(slot), true);
        }
      }
      remove(a);
      return;
    }
    const unsigned rad = std::max<unsigned>(2u, unsigned(effPower) / effDropoff);
    triggerSpellAreaBlast(
        c,
        [this](m::AutonomousCreature &victim, int d, int own, unsigned src) {
          health(victim, m::Entry::defendedDamage, d, own, int(src), true);
        },
        slot, owner, origin, rad, effPower,
        /*affectAllies=*/ws.economy.originalRules, /*affectWizards=*/true,
        /*applyBurn=*/true, p.get());
    remove(a);
  } else {
    aoeDeathBurst(a, std::max(1, power), DamageKind::magic);
  }
}

void Combat::handlePhoenixDeathFireWave(m::AutonomousCreature &a) {
  // Exact Chaos.exe 0x0050d63c -> 0x005141e0 (Phoenix type == 6 death fire wave):
  // banishes Phoenix (0x00520100(0, 0x14)), then launches mode-1 Fire blast wave at
  // (x, y, z+1) with power = (SPELL[58].Radius * 5 + 15) * 4 and dropoff = 20 (0x14).
  const auto origin = a.ai.position;
  const int owner = a.ai.owner;
  const unsigned slot = a.ai.slot;
  const auto dims = c.world.dimensions;
  remove(a);
  if (c.native.wizards) {
    auto &ws = *c.native.wizards;
    const unsigned spell58Rad =
        (ws.spellMeta.size() > 58u && ws.spellMeta[58u].radius > 0u) ? ws.spellMeta[58u].radius
                                                                     : 3u;
    const int wavePower = int((spell58Rad * 5u + 15u) << 2);
    constexpr unsigned waveDropoff = 20u;
    const unsigned rad = std::max<unsigned>(2u, unsigned(wavePower) / waveDropoff);
    const m::Cell center{origin.x, origin.y, std::min(dims.z - 1, origin.z + 1)};
    if (ws.economy.originalRules) {
      // Exact Chaos.exe 0x005141e0..0x00514280: Phoenix death launches a mode-1
      // SPELL_58 Fire BlastWave (ET 44 -> ET 14 terrain ignition only, no direct
      // instant blast damage loop) and plays 0x3f5 (1013) via 0x0049f68f.
      recordSimulationCue(
          c, {0u, c.native.tick, SimulationCueKind::effectCue,
              1013u, slot, 58u, center});
      auto freeIt = std::find_if(ws.effects.begin(), ws.effects.end(),
                                 [](const auto &ef) { return !ef.active; });
      if (freeIt != ws.effects.end()) {
        const unsigned prevGen = freeIt->generation;
        *freeIt = {};
        freeIt->generation = prevGen + 1u;
        if (freeIt->generation == 0u)
          freeIt->generation = 1u;
        freeIt->active = true;
        freeIt->spell = 58u;
        freeIt->movement.candidate = reconstruction::NoCreature;
        const int fireRadEnum = spell58Rad >= 3u ? int((spell58Rad - 3u) / 2u) : 0;
        cs::NativeExtendedEffect ex{};
        ex.kind = cs::NativeExtendedEffectKind::persistentZone;
        ex.source = UINT32_MAX;
        ex.target = UINT32_MAX;
        ex.owner = unsigned(std::max(0, owner));
        ex.origin = center;
        ex.aim = center;
        ex.damage = (fireRadEnum * 5 + 15) * 4;
        ex.strength = 20;
        ex.radius = 0u;
        ex.hopsRemaining = 64u;
        ex.appliedCount = 0u;
        ex.pulseInterval = 1u;
        ex.pulseCounter = 1u;
        ex.remainingTicks = 600u;
        ex.resolved = false;
        freeIt->extended = std::move(ex);
      }
      return;
    }
    for (auto &other : c.world.creatures) {
      if (!other.ai.active || !other.ai.health || other.ai.slot == slot)
        continue;
      if (!ws.economy.originalRules &&
          c.world.relation.at(unsigned(owner)).at(unsigned(other.ai.owner)) != 0) {
        continue;
      }
      const int dist = m::creatureDistance(center, other.ai.position, dims);
      if (dist <= int(rad)) {
        const int dmg = std::max(1, wavePower - dist * int(waveDropoff));
        typedDamage(other, dmg, DamageKind::fire, owner, int(slot), true, /*igniteOnFire=*/true);
      }
    }
    // Spawn ground SPELL_58 Fire hazard at Phoenix death cell when an effect slot is available.
    auto freeIt = std::find_if(ws.effects.begin(), ws.effects.end(),
                               [](const auto &ef) { return !ef.active; });
    if (freeIt != ws.effects.end()) {
      const unsigned prevGen = freeIt->generation;
      *freeIt = {};
      freeIt->generation = prevGen + 1u;
      if (freeIt->generation == 0u)
        freeIt->generation = 1u;
      freeIt->active = true;
      freeIt->spell = 58u;
      freeIt->movement.candidate = reconstruction::NoCreature;
      cs::NativeExtendedEffect ex{};
      ex.kind = cs::NativeExtendedEffectKind::persistentZone;
      ex.source = slot;
      ex.target = UINT32_MAX;
      ex.owner = unsigned(std::max(0, owner));
      ex.origin = origin;
      ex.aim = origin;
      ex.radius = spell58Rad;
      ex.damage = (ws.spellMeta.size() > 58u && ws.spellMeta[58u].damage > 0)
                      ? ws.spellMeta[58u].damage
                      : 10;
      ex.strength = (ws.spellMeta.size() > 58u && ws.spellMeta[58u].strength > 0)
                        ? ws.spellMeta[58u].strength
                        : 25;
      ex.remainingTicks = 120u;
      ex.pulseInterval = 12u;
      ex.trailCells.push_back(origin);
      freeIt->extended = std::move(ex);
    }
  } else {
    for (auto &other : c.world.creatures) {
      if (!other.ai.active || !other.ai.health || other.ai.slot == slot)
        continue;
      if (c.world.relation.at(unsigned(owner)).at(unsigned(other.ai.owner)) != 0)
        continue;
      if (m::creatureDistance(origin, other.ai.position, dims) <= 6)
        typedDamage(other, 35, DamageKind::fire, owner, int(slot), true);
    }
  }
}

void Combat::prepareAutonomyInteraction(m::AutonomousCreature &a) {
  // Exact Chaos.exe 0x00517820 -> 0x0050eb60 (512B-1K #90 G2): disengage any prior
  // melee engagement and decrement the engaged opponent's incoming counter.
  if (a.ai.engaged && (a.ai.action == 10u || a.ai.action == 20u)) {
    a.ai.engaged = 0u;
    if (a.ai.target >= 0 && unsigned(a.ai.target) < c.world.creatures.size()) {
      auto &prevTarget = c.world.creatures.at(unsigned(a.ai.target));
      if (prevTarget.ai.incoming > 0u)
        --prevTarget.ai.incoming;
    }
  }
  a.ai.marker = 0u;
  a.routePhase = 0u;
  c.execution.at(a.ai.slot).displacementActive = 0u;
  // Exact Chaos.exe 0x0050eb60: ClearMovementAndEngagement does NOT rotate actor
  // facing toward a.ai.target (wizards keep their facing when entering behavior 9 / action 15).
}

void Combat::useAutonomyInventoryItem(m::AutonomousCreature &a, m::InventoryEntry &entry) {
  if (!entry.available || !entry.count)
    return;
  if (entry.kind <= 6 && entry.magnitude > 0) {
    health(a, m::Entry::signedHealth, int(entry.magnitude), a.ai.owner, int(a.ai.slot), false);
  } else if (entry.kind == 19 && entry.magnitude > 0) {
    grantOwnerMana(a.ai.owner, entry.magnitude, 0);
  }
  --entry.count;
  count(5);
}

void Combat::refreshAutonomyInventory(unsigned slot) {
  if (slot >= c.world.creatures.size())
    return;
  auto &actor = c.world.creatures[slot];
  std::uint32_t liveItems = 0u;
  for (auto &entry : actor.inventory) {
    if (entry.available && entry.count > 0u)
      ++liveItems;
    else if (entry.count == 0u)
      entry.available = 0u;
  }
  actor.inventoryCount = liveItems;
  c.execution.at(slot).dirtyValue = 1u;
}

} // namespace mnm::encounter::combat_detail
