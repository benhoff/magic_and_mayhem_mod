#include "wizards_internal.hpp"
#include "species.hpp"
#include "../../game/simulation/pe32_los_projectile.hpp"
#include "../command-session/native_facing.hpp"
#include "../command-session/native_owner_planner.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../command-session/native_wizards.hpp"
#include <algorithm>
#include <cmath>

namespace mnm::encounter::detail {

bool WizardFrame::summonCellInRange(m::Cell a, m::Cell b, m::Extent dims,
                                    unsigned rangeTiles) {
  int dx = std::abs(a.x - b.x);
  int dy = std::abs(a.y - b.y);
  const int dz = std::abs(a.z - b.z);
  if (dims.x > 0 && dx > dims.x / 2)
    dx = dims.x - dx;
  if (dims.y > 0 && dy > dims.y / 2)
    dy = dims.y - dy;
  // Matches PE32 0x4e1400: spells.cfg Range is in full tiles (1 XY tile = 32 fine, 1 Z layer = 16 fine).
  const std::int64_t fdx = std::int64_t(dx) * 32;
  const std::int64_t fdy = std::int64_t(dy) * 32;
  const std::int64_t fdz = std::int64_t(dz) * 16;
  const std::int64_t fr = std::int64_t(rangeTiles) * 32;
  return fdx * fdx + fdy * fdy + fdz * fdz <= fr * fr;
}

std::optional<m::Cell> WizardFrame::summonPoint(unsigned actor, const m::AutonomousCreature &probe,
                                                std::optional<m::Cell> preferredAim,
                                                unsigned maxRange) {
  const auto casterPos = c.world.creatures.at(actor).ai.position;
  const auto dims = c.world.dimensions;
  // INTENTIONAL NATIVE FIX (RBF-07, see docs/retail-bug-fixes.md):
  // Wall-summoning exploit guard — when an explicit aim tile is requested on a real
  // voxel map, every candidate landing cell (including snapped ring/radius neighbors)
  // must have a clear ballistic throw arc from the caster so clicking a solid wall
  // cannot teleport a summon across it.
  const auto clearSummonArc = [&](const m::Cell &cell) -> bool {
    if (!preferredAim.has_value() || c.native.cells.empty())
      return true;
    return hasClearBallisticThrowArc(c, profile, actor, cell, probe.ai.type);
  };
  const auto tryPe32RingPlacement = [&](m::Cell anchor, bool enforceRange) -> std::optional<m::Cell> {
    if (!s.economy.originalRules || !isRealmBattle(profile.bytes) ||
        dims.x <= 0 || dims.y <= 0 || dims.z <= 0)
      return std::nullopt;
    // Exact Chaos.exe 0x004f5230 concentric ring search (cardinal-before-diagonal
    // with local R250 seeded by cell index).
    const std::uint32_t seedCell = std::uint32_t(
        (std::clamp(anchor.z, 0, dims.z - 1) * dims.y +
         std::clamp(anchor.y, 0, dims.y - 1)) *
            dims.x +
        std::clamp(anchor.x, 0, dims.x - 1));
    auto localRng = m::seedRandom(seedCell);
    game::Pe32NearestPlacementInput pin{};
    pin.anchor = {anchor.x, anchor.y, anchor.z};
    pin.speciesId = int(probe.ai.type);
    pin.canFly = probe.flag104 != 0u || probe.ai.flying != 0u;
    pin.movementKind = int(probe.movementKind);
    pin.waterLevel = int(profile.waterLevel);
    pin.mapWidthTiles = dims.x;
    pin.mapHeightTiles = dims.y;
    pin.mapDepthTiles = dims.z;
    pin.wrapToroidal = profile.navigationSeal.empty();
    auto cellOk = [&](game::Pe32IntVec3 q) -> bool {
      const m::Cell cell{q.x, q.y, q.z};
      return (!enforceRange || summonCellInRange(casterPos, cell, dims, maxRange)) &&
             geometry.legal(probe, cell) &&
             clearSummonArc(cell);
    };
    const auto placed = game::pe32FindNearestValidPlacement(
        pin,
        [&]() { return m::nextRandom(localRng); },
        cellOk,
        [&](game::Pe32IntVec3 q) { return !cellOk(q); },
        [&](game::Pe32IntVec3 q) { return geometry.ground(probe, {q.x, q.y, q.z}); },
        cellOk);
    if (placed.found)
      return m::Cell{placed.cell.x, placed.cell.y, placed.cell.z};
    return std::nullopt;
  };
  if (preferredAim) {
    const auto target = *preferredAim;
    const auto withinRange = [&](const m::Cell &q) {
      return summonCellInRange(casterPos, q, dims, maxRange);
    };
    const auto tryCell = [&](int nx, int ny, int baseZ) -> std::optional<m::Cell> {
      if (isRealmBattle(profile.bytes)) {
        const bool sealed = !profile.navigationSeal.empty();
        const int maxX = std::max(1, dims.x - int(probe.width));
        const int maxY = std::max(1, dims.y - int(probe.width));
        if (sealed && (nx < 1 || nx > maxX || ny < 1 || ny > maxY))
          return std::nullopt;
        const int wx = sealed ? nx : wrap(nx, dims.x);
        const int wy = sealed ? ny : wrap(ny, dims.y);
        for (int dz : {0, 1, -1, 2, -2}) {
          const int nz = baseZ + dz;
          if (nz < 1 || nz >= dims.z - 1)
            continue;
          const m::Cell q{wx, wy, nz};
          if (withinRange(q) && geometry.legal(probe, q) && geometry.ground(probe, q) &&
              clearSummonArc(q))
            return q;
        }
        return std::nullopt;
      }
      const bool sealed = isRosterBattle(profile.bytes);
      if (sealed && (nx < 0 || nx >= dims.x || ny < 0 || ny >= dims.y))
        return std::nullopt;
      const int wx = sealed ? nx : wrap(nx, dims.x);
      const int wy = sealed ? ny : wrap(ny, dims.y);
      for (int dz : {0, 1, -1}) {
        const int nz = baseZ + dz;
        if (nz < 0 || nz >= dims.z)
          continue;
        const m::Cell q{wx, wy, nz};
        if (withinRange(q) && geometry.legal(probe, q) && geometry.ground(probe, q) &&
            clearSummonArc(q))
          return q;
      }
      return std::nullopt;
    };
    if (const auto exact = tryCell(target.x, target.y, target.z))
      return exact;
    if (const auto ring = tryPe32RingPlacement(target, true))
      return ring;
    for (int radius = 1; radius <= 3; ++radius) {
      for (int dy = -radius; dy <= radius; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
          if (std::max(std::abs(dx), std::abs(dy)) != radius)
            continue;
          if (const auto near = tryCell(target.x + dx, target.y + dy, target.z))
            return near;
        }
      }
    }
    return std::nullopt;
  }
  const auto origin = casterPos;
  if (s.economy.originalRules && isRealmBattle(profile.bytes) && origin.z > 1) {
    // When an AI wizard casts a summon at its own finePosition (x*32, y*32, z*16)
    // from an elevated dais (e.g. Place of Power), the ballistic throw from
    // (x*32+16, y*32+16) through the NW tile corner (x*32, y*32) drops off the
    // edge into (x-1, y-1, z-1) before hitting ground.
    const bool sealed = !profile.navigationSeal.empty();
    const int nwX = sealed ? (origin.x - 1) : wrap(origin.x - 1, dims.x);
    const int nwY = sealed ? (origin.y - 1) : wrap(origin.y - 1, dims.y);
    const bool nwInBounds =
        !sealed || (nwX >= 1 && nwX <= std::max(1, dims.x - int(probe.width)) &&
                    nwY >= 1 && nwY <= std::max(1, dims.y - int(probe.width)));
    if (nwInBounds &&
        !geometry.ground(probe, {nwX, nwY, origin.z}) &&
        geometry.legal(probe, {nwX, nwY, origin.z - 1}) &&
        geometry.ground(probe, {nwX, nwY, origin.z - 1})) {
      return m::Cell{nwX, nwY, origin.z - 1};
    }
  }
  if (const auto ring = tryPe32RingPlacement(origin, false))
    return ring;
  if (isRealmBattle(profile.bytes)) {
    const bool sealed = !profile.navigationSeal.empty();
    const int maxX = std::max(1, dims.x - int(probe.width));
    const int maxY = std::max(1, dims.y - int(probe.width));
    for (int radius = 1; radius <= 6; ++radius) {
      for (int dy = -radius; dy <= radius; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
          if (std::max(std::abs(dx), std::abs(dy)) != radius)
            continue;
          const int nx = origin.x + dx;
          const int ny = origin.y + dy;
          if (sealed && (nx < 1 || nx > maxX || ny < 1 || ny > maxY))
            continue;
          const int wx = sealed ? nx : wrap(nx, dims.x);
          const int wy = sealed ? ny : wrap(ny, dims.y);
          for (int dz : {0, 1, -1}) {
            const int nz = origin.z + dz;
            if (nz < 1 || nz >= dims.z - 1)
              continue;
            const m::Cell q{wx, wy, nz};
            if (geometry.legal(probe, q) && geometry.ground(probe, q))
              return q;
          }
        }
      }
    }
    // Fallback for elevated/sloped wizard positions (e.g. authored MPS hills)
    // where surrounding open ground within spell range lies >1 Z layer away.
    for (int radius = 1; radius <= 6; ++radius) {
      for (int dy = -radius; dy <= radius; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
          if (std::max(std::abs(dx), std::abs(dy)) != radius)
            continue;
          const int nx = origin.x + dx;
          const int ny = origin.y + dy;
          if (sealed && (nx < 1 || nx > maxX || ny < 1 || ny > maxY))
            continue;
          const int wx = sealed ? nx : wrap(nx, dims.x);
          const int wy = sealed ? ny : wrap(ny, dims.y);
          for (int dz : {2, -2, 3, -3, 4, -4}) {
            const int nz = origin.z + dz;
            if (nz < 1 || nz >= dims.z - 1)
              continue;
            const m::Cell q{wx, wy, nz};
            if (summonCellInRange(origin, q, dims, maxRange) &&
                geometry.legal(probe, q) && geometry.ground(probe, q))
              return q;
          }
        }
      }
    }
    return std::nullopt;
  }
  const bool sealed = isRosterBattle(profile.bytes);
  for (int radius = 2; radius <= 5; ++radius)
    for (int x = -radius; x <= radius; ++x)
      for (int y = -radius; y <= radius; ++y) {
        if (std::abs(x) != radius && std::abs(y) != radius)
          continue;
        const int nx = origin.x + x, ny = origin.y + y;
        if (sealed && (nx < 0 || nx >= c.world.dimensions.x ||
                       ny < 0 || ny >= c.world.dimensions.y))
          continue;
        m::Cell q{wrap(nx, c.world.dimensions.x),
                  wrap(ny, c.world.dimensions.y), origin.z};
        if (geometry.legal(probe, q) && geometry.ground(probe, q))
          return q;
      }
  return std::nullopt;
}

bool WizardFrame::summon(unsigned actor, unsigned spell, m::Cell aim) {
  const auto &caster = c.world.creatures.at(actor);
  const auto owner = caster.ai.owner;
  const bool hasExplicitAim = aim.x != caster.ai.position.x ||
                              aim.y != caster.ai.position.y ||
                              aim.z != caster.ai.position.z;
  const std::optional<m::Cell> preferred =
      hasExplicitAim ? std::optional<m::Cell>(aim) : std::nullopt;
  const unsigned spellRange =
      spell < s.spells.size() && s.spells[spell].range > 0
          ? unsigned(s.spells[spell].range)
          : 7u;
  if (!profile.dynamicSpecies.empty()) {
    const auto spIt = profile.dynamicSpecies.find(spell);
    if (spIt == profile.dynamicSpecies.end())
      return false;
    const auto &sp = spIt->second;
    auto at = std::find_if(
        c.world.creatures.begin(), c.world.creatures.end(), [&](const auto &a) {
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
    const auto point = summonPoint(actor, *at, preferred, spellRange);
    *at = savedDormant;
    if (!point)
      return false;
    cs::reuseNativeWorldSummon(c, profile.initial, slot);
    at = c.world.creatures.begin() + std::ptrdiff_t(slot);
    applyLoadedSpeciesToActor(c, slot, owner, sp);
    if (c.native.ownerVisibility) {
      c.native.ownerVisibility->definitions.at(slot) = sp.sight;
      const auto &sharing = c.native.ownerVisibility->sharing;
      const unsigned actorOwner = unsigned(owner);
      for (unsigned observer = 0; observer < 8; ++observer) {
        at->ai.visible[observer] =
            (observer == actorOwner ||
             (c.world.relation[actorOwner][observer] &&
              sharing[actorOwner][observer]))
                ? 30
                : 0;
      }
    }
    if (c.native.worldSummonGenerations)
      c.native.worldSummonGenerations->at(slot) = c.generations.at(slot);
    resetCombatSlot(c, slot, sp.maximumHealth);
    at->ai.active = true;
    s.usedSummonSlots.at(slot) = 1;
    if (!c.native.pe32PhaseSlots.empty() && slot < c.native.pe32PhaseSlots.size() &&
        c.native.pe32PhaseSlots[slot] == UINT32_MAX) {
      c.native.pe32PhaseSlots[slot] = c.native.nextPe32PhaseSlot++;
    }
    at->ai.position = *point;
    at->ai.home = at->destination = *point;
    c.execution.at(slot).roamHome = *point;
    geometry.snap(*at, *point);
    geometry.reserve(*at, *point, true);
    if (s.economy.originalRules && slot < c.actions.motion.size()) {
      // Exact Chaos.exe 0x00506ac9..0x00506af2 (Creature::Init):
      // If the owner has a wizard, face toward the wizard's cell (0x00508250);
      // otherwise default to direction = 3 (SE).
      unsigned initDir = 3u;
      const auto dims = c.world.dimensions;
      for (const auto &w : c.world.creatures) {
        if (w.ai.active && w.ai.health && w.ai.owner == owner &&
            m::isWizardKind(w.ai.kind)) {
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
  auto at = std::find_if(
      c.world.creatures.begin(), c.world.creatures.end(), [&](const auto &a) {
        return a.ai.owner == owner && a.ai.type == spell &&
               cs::nativeWorldSummonAvailable(c, a.ai.slot);
      });
  if (at == c.world.creatures.end())
    return false;
  const auto point = summonPoint(actor, *at, preferred, spellRange);
  if (!point)
    return false;
  cs::reuseNativeWorldSummon(c, profile.initial, at->ai.slot);
  if (isVeterancyBattle(profile.bytes))
    resetVeterancy(c, at->ai.slot);
  at->ai.health = at->ai.maximumHealth;
  at->ai.active = true;
  s.usedSummonSlots.at(at->ai.slot) = 1;
  if (!c.native.pe32PhaseSlots.empty() &&
      at->ai.slot < c.native.pe32PhaseSlots.size() &&
      c.native.pe32PhaseSlots[at->ai.slot] == UINT32_MAX) {
    c.native.pe32PhaseSlots[at->ai.slot] = c.native.nextPe32PhaseSlot++;
  }
  at->ai.position = *point;
  at->ai.home = at->destination = *point;
  c.execution.at(at->ai.slot).roamHome = *point;
  geometry.snap(*at, *point);
  geometry.reserve(*at, *point, true);
  commands.reset(*at);
  if (!c.native.worldSummonGenerations && c.native.mixedSummonSources &&
      !c.world.human.at(unsigned(owner))) {
    auto &sources = *c.native.mixedSummonSources;
    const auto slot = at->ai.slot;
    const auto atSource = std::lower_bound(
        sources.begin(), sources.end(), slot,
        [](const auto &source, unsigned id) { return source.actor < id; });
    sources.insert(atSource, cs::makeNativeOwnerSingleton(
                                unsigned(owner), slot, c.seed + slot));
  }
  increment(s.summons);
  return true;
}

void WizardFrame::setSummonThrowPlacement(const cs::Continuation &c,
                                          cs::NativeWizardEffect &e,
                                          int fx, int fy, int fz) {
  const auto dims = c.world.dimensions;
  const unsigned w = unsigned(std::max(1, dims.x));
  const unsigned h = unsigned(std::max(1, dims.y));
  const unsigned l = unsigned(std::max(1, dims.z));
  const unsigned ux = unsigned(wrap(fx, int(w * 32u)));
  const unsigned uy = unsigned(wrap(fy, int(h * 32u)));
  const unsigned uz = unsigned(std::clamp(fz, 0, int(l * 16u - 1u)));
  e.placement.active = true;
  e.placement.initialized = true;
  e.placement.type = 6u; // PE32 THROWCAST
  e.placement.units = {ux, uy, uz};
  e.placement.position = {ux >> 5, uy >> 5, uz >> 4};
  e.placement.cell =
      (e.placement.position[2] * h + e.placement.position[1]) * w +
      e.placement.position[0];
  e.placement.parameters[0] = ux;
  e.placement.parameters[1] = uy;
  e.placement.parameters[2] = uz;
  e.placement.next = r::NoEffect;
}

std::array<int, 3> WizardFrame::evaluateSummonArcFine(const m::Cell &origin,
                                                      const m::Cell &aim,
                                                      m::Extent dims,
                                                      double t) {
  const double u = std::clamp(t, 0.0, 1.0);
  // Authentic Chaos.exe THROWCAST (Effect 6) trajectory observed via MnmOracle.dll v2:
  // launches from wizard staff height (origin.z*16 + 16), arcs gently (~1.0-1.5 tiles
  // above ground so it clears creatures without shooting off-screen), and lands at aim.z*16.
  const int spanFx = std::max(1, dims.x * 32);
  const int spanFy = std::max(1, dims.y * 32);
  const int dxTiles = game::pe32TorusSignedDelta(aim.x, origin.x, dims.x);
  const int dyTiles = game::pe32TorusSignedDelta(aim.y, origin.y, dims.y);
  const double sx = double(origin.x * 32 + 16);
  const double sy = double(origin.y * 32 + 16);
  const double sz = double(origin.z * 16 + 28);
  const double ez = double(aim.z * 16 + 4);
  const double distTiles = std::hypot(double(dxTiles), double(dyTiles));
  const double arcPeak = 16.0 + std::min(10.0, distTiles * 1.5);
  const double fx = sx + double(dxTiles * 32) * u;
  const double fy = sy + double(dyTiles * 32) * u;
  const double fz = sz + (ez - sz) * u + 4.0 * arcPeak * u * (1.0 - u);
  return {wrap(int(std::lround(fx)), spanFx),
          wrap(int(std::lround(fy)), spanFy),
          int(std::lround(fz))};
}

std::optional<m::Cell> WizardFrame::resolveSummonDestination(unsigned actor, unsigned spell,
                                                             m::Cell aim) {
  const auto &caster = c.world.creatures.at(actor);
  const auto owner = caster.ai.owner;
  const bool hasExplicitAim = aim.x != caster.ai.position.x ||
                              aim.y != caster.ai.position.y ||
                              aim.z != caster.ai.position.z;
  const std::optional<m::Cell> preferred =
      hasExplicitAim ? std::optional<m::Cell>(aim) : std::nullopt;
  const unsigned spellRange =
      spell < s.spells.size() && s.spells[spell].range > 0
          ? unsigned(s.spells[spell].range)
          : 7u;
  unsigned inFlightForOwner = 0u;
  unsigned inFlightForSpell = 0u;
  for (const auto &ef : s.effects) {
    if (ef.active && ef.extended &&
        ef.extended->kind == cs::NativeExtendedEffectKind::summonThrow &&
        ef.extended->owner == unsigned(owner)) {
      ++inFlightForOwner;
      if (ef.spell == spell)
        ++inFlightForSpell;
    }
  }
  if (!profile.dynamicSpecies.empty()) {
    const auto spIt = profile.dynamicSpecies.find(spell);
    if (spIt == profile.dynamicSpecies.end())
      return std::nullopt;
    const auto &sp = spIt->second;
    unsigned freeSlots = 0u;
    auto firstFree = c.world.creatures.end();
    for (auto it = c.world.creatures.begin(); it != c.world.creatures.end(); ++it) {
      if (cs::nativeWorldSummonAvailable(c, it->ai.slot)) {
        if (firstFree == c.world.creatures.end())
          firstFree = it;
        ++freeSlots;
      }
    }
    if (firstFree == c.world.creatures.end() || freeSlots <= inFlightForOwner)
      return std::nullopt;
    const unsigned slot = firstFree->ai.slot;
    const auto savedDormant = *firstFree;
    firstFree->ai.slot = slot;
    firstFree->ai.type = sp.type;
    firstFree->ai.kind = 1;
    firstFree->ai.owner = owner;
    firstFree->width = unsigned(sp.nativeType.width);
    firstFree->height = unsigned(sp.nativeType.height);
    firstFree->movementKind = unsigned(sp.nativeType.movementKind);
    const auto point = summonPoint(actor, *firstFree, preferred, spellRange);
    *firstFree = savedDormant;
    return point;
  }
  unsigned freeSlots = 0u;
  auto firstFree = c.world.creatures.end();
  for (auto it = c.world.creatures.begin(); it != c.world.creatures.end(); ++it) {
    if (it->ai.owner == owner && it->ai.type == spell &&
        cs::nativeWorldSummonAvailable(c, it->ai.slot)) {
      if (firstFree == c.world.creatures.end())
        firstFree = it;
      ++freeSlots;
    }
  }
  if (firstFree == c.world.creatures.end() || freeSlots <= inFlightForSpell)
    return std::nullopt;
  return summonPoint(actor, *firstFree, preferred, spellRange);
}

bool WizardFrame::launchSummonThrow(unsigned actor, unsigned spell, m::Cell aim) {
  const auto dest = resolveSummonDestination(actor, spell, aim);
  if (!dest)
    return false;
  unsigned slot = UINT32_MAX;
  for (unsigned i = 0; i < s.effects.size(); ++i) {
    if (!s.effects[i].active) {
      slot = i;
      break;
    }
  }
  if (slot == UINT32_MAX) {
    if (s.effects.size() < s.effectCapacity) {
      slot = unsigned(s.effects.size());
      s.effects.emplace_back();
    } else {
      // Pool full: fall back cleanly to immediate summon so cast is never dropped.
      return summon(actor, spell, *dest);
    }
  }
  const auto &caster = c.world.creatures.at(actor);
  auto &e = s.effects.at(slot);
  const unsigned nextGen = e.generation ? e.generation + 1u : 1u;
  e = {};
  e.active = true;
  e.generation = nextGen;
  e.spell = spell;
  e.movement = {};
  cs::NativeExtendedEffect ex;
  ex.kind = cs::NativeExtendedEffectKind::summonThrow;
  ex.source = actor;
  ex.target = UINT32_MAX;
  ex.owner = unsigned(caster.ai.owner);
  ex.origin = caster.ai.position;
  ex.aim = *dest;
  ex.radius = 1u;
  ex.damage = int(std::min<unsigned>(costs.at(spell), 100000u));
  // Exact Chaos.exe THROWCAST -> SUMMON_CREATURE timing: SpellDef[spell].Speed
  // (16 fine units/tick = 0.5 tiles/tick) plus launch & materialization frames.
  const int dxTiles =
      game::pe32TorusSignedDelta(dest->x, ex.origin.x, c.world.dimensions.x);
  const int dyTiles =
      game::pe32TorusSignedDelta(dest->y, ex.origin.y, c.world.dimensions.y);
  const double distFine =
      std::hypot(double(dxTiles) * 32.0, double(dyTiles) * 32.0);
  const double spellSpeed =
      (spell < s.spells.size() && s.spells[spell].speed > 0)
          ? double(s.spells[spell].speed)
          : 16.0;
  unsigned travelTicks =
      (distFine <= 48.0)
          ? 3u
          : (spell == 22u && spellSpeed >= 20.0)
                ? unsigned(std::clamp(int(std::floor(distFine / spellSpeed)) + 1, 3, 24))
                : unsigned(std::clamp(int(std::ceil(distFine / spellSpeed)) + 2, 5, 24));
  m::Cell finalDest = *dest;
  if (s.economy.originalRules && !c.native.cells.empty() &&
      c.world.dimensions.x > 0 && c.world.dimensions.y > 0 &&
      c.world.dimensions.z > 0) {
    const auto dims = c.world.dimensions;
    const int spanFx = dims.x * 32;
    const int spanFy = dims.y * 32;
    const int maxFz = std::max(0, dims.z * 16 - 1);
    const bool hasExplicitAim = aim.x != caster.ai.position.x ||
                                aim.y != caster.ai.position.y ||
                                aim.z != caster.ai.position.z;
    const m::Cell targetVoxelCell = hasExplicitAim ? aim : *dest;
    const game::Pe32IntVec3 bOrigin{
        wrap(caster.finePosition.x + int(caster.aimXY), spanFx),
        wrap(caster.finePosition.y + int(caster.aimXY), spanFy),
        std::clamp(caster.finePosition.z + int(caster.aimZ > 0 ? caster.aimZ : int(caster.height) * 8), 0, maxFz)};
    const game::Pe32IntVec3 bAim{
        wrap(targetVoxelCell.x * 32 + 16, spanFx),
        wrap(targetVoxelCell.y * 32 + 16, spanFy),
        std::clamp(targetVoxelCell.z * 16 + 8, 0, maxFz)};
    const std::size_t terrainCount = profile.native.terrain.size();
    auto voxelProbe = [&](std::int32_t tx, std::int32_t ty, std::int32_t tz,
                          std::int32_t vx, std::int32_t vy,
                          std::int32_t vz) -> bool {
      if (tz < 0 || tz >= dims.z)
        return true;
      const int wx = wrap(tx, dims.x);
      const int wy = wrap(ty, dims.y);
      const std::size_t idx =
          (std::size_t(tz) * std::size_t(dims.y) + std::size_t(wy)) *
              std::size_t(dims.x) +
          std::size_t(wx);
      if (idx >= c.native.cells.size())
        return false;
      const auto &cell = c.native.cells[idx];
      if (cell.kind == 0u || cell.kind >= terrainCount)
        return false;
      game::Pe32VoxelMask32 mask{};
      for (std::size_t bi = 0u; bi < 32u; ++bi)
        mask[bi] = std::to_integer<std::uint8_t>(profile.native.terrain[cell.kind].unknown_00[bi]);
      return game::pe32IsTerrainVoxelSolid(mask, vx, vy, vz);
    };
    const auto sol = game::pe32SolveBallisticThrowVelocity(
        bOrigin, bAim, std::clamp(int(spellSpeed), 4, 64), dims.x, dims.y,
        dims.z, voxelProbe, true, game::kPe32BallisticGravity);
    if (sol.clear || sol.vx != 0.0f || sol.vy != 0.0f || sol.vz != 0.0f) {
      std::int32_t x = bOrigin.x, y = bOrigin.y, z = bOrigin.z;
      std::int32_t lastFreeX = x, lastFreeY = y, lastFreeZ = z;
      unsigned hitFrame = 0u;
      for (std::int32_t frame = 1; frame <= 60 && hitFrame == 0u; ++frame) {
        const auto arc = game::pe32EvalBallisticArcStep(
            bOrigin, sol.vx, sol.vy, sol.vz, frame, dims.z);
        if (arc.outOfZBounds) {
          hitFrame = unsigned(frame);
          break;
        }
        const std::int32_t nx = wrap(arc.nextSubPos.x, spanFx);
        const std::int32_t ny = wrap(arc.nextSubPos.y, spanFy);
        const std::int32_t nz = arc.nextSubPos.z;
        std::int32_t dummy = 0;
        auto ray = game::Pe32Ray3D::init(x, y, z, nx, ny, nz, dims.x, dims.y, 32, &dummy);
        for (unsigned st = 0u; st < 128u; ++st) {
          if (x == nx && y == ny && z == nz)
            break;
          const std::int32_t px = x, py = y, pz = z;
          ray.step(x, y, z, dummy);
          x = wrap(x, spanFx);
          y = wrap(y, spanFy);
          if (z < 0 || z >= dims.z * 16 ||
              voxelProbe(x >> 5, y >> 5, z >> 4, (x >> 2) & 7, (y >> 2) & 7, (z >> 2) & 3)) {
            lastFreeX = px;
            lastFreeY = py;
            lastFreeZ = pz;
            hitFrame = unsigned(frame);
            break;
          }
          lastFreeX = x;
          lastFreeY = y;
          lastFreeZ = z;
        }
      }
      if (hitFrame > 0u) {
        travelTicks = std::clamp(hitFrame, 3u, 60u);
        if (hasExplicitAim) {
          const m::Cell impactCell{
              wrap(lastFreeX >> 5, dims.x),
              wrap(lastFreeY >> 5, dims.y),
              std::clamp(lastFreeZ >> 4, 0, dims.z - 1)};
          if (const auto impactDest = resolveSummonDestination(actor, spell, impactCell))
            finalDest = *impactDest;
        }
      }
    }
  }
  ex.aim = finalDest;
  ex.pulseInterval = travelTicks;
  ex.pulseCounter = 0u;
  ex.remainingTicks = travelTicks;
  const auto p0 = evaluateSummonArcFine(ex.origin, ex.aim, c.world.dimensions, 0.0);
  setSummonThrowPlacement(c, e, p0[0], p0[1], p0[2]);
  ex.trailCells.push_back(ex.origin);
  e.extended = std::move(ex);
  return true;
}

void WizardFrame::advanceSummonThrows() {
  bool summonedAny = false;
  for (unsigned i = 0; i < s.effects.size(); ++i) {
    auto &e = s.effects[i];
    if (!e.active || !e.extended ||
        e.extended->kind != cs::NativeExtendedEffectKind::summonThrow)
      continue;
    auto &ex = *e.extended;
    ++ex.pulseCounter;
    const unsigned total = std::max(1u, ex.pulseInterval);
    const double t = double(std::min(ex.pulseCounter, total)) / double(total);
    const auto pt = evaluateSummonArcFine(ex.origin, ex.aim, c.world.dimensions, t);
    setSummonThrowPlacement(c, e, pt[0], pt[1], pt[2]);
    const m::Cell curCell{int(e.placement.position[0]),
                          int(e.placement.position[1]),
                          int(e.placement.position[2])};
    if (ex.trailCells.size() < 64 &&
        (ex.trailCells.empty() || !(ex.trailCells.back() == curCell)))
      ex.trailCells.push_back(curCell);
    if (ex.remainingTicks > 1u)
      --ex.remainingTicks;
    if (ex.pulseCounter >= total) {
      const unsigned source = ex.source;
      const unsigned spell = e.spell;
      const m::Cell dest = ex.aim;
      const unsigned refundMana = unsigned(std::max(0, ex.damage)) * 256u;
      e.active = false;
      e.extended.reset();
      if (source < c.world.creatures.size() && living(c.world.creatures.at(source))) {
        if (summon(source, spell, dest))
          summonedAny = true;
        else if (refundMana > 0u)
          mana(source, refundMana);
      }
    }
  }
  if (summonedAny)
    cs::updateNativeWorldPlannerSources(c);
}

} // namespace mnm::encounter::detail
