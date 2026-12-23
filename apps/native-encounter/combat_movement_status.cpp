#include "combat_internal.hpp"
#include "../command-session/native_facing.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../command-session/native_owner_task_inputs.hpp"
#include "../command-session/native_owner_visibility.hpp"
#include "../command-session/native_route.hpp"
#include "../../reconstruction/combat/autonomy_tables.hpp"
#include "../../reconstruction/rendering/creature_footprint.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace mnm::encounter::combat_detail {

void Combat::ensureArtifactSlots() {
  if (aux->actorArtifacts.size() < c.world.creatures.size())
    aux->actorArtifacts.resize(c.world.creatures.size());
}

void Combat::restoreGlassesSightIfNeeded(unsigned slot) {
  if (!c.native.ownerVisibility ||
      slot >= c.native.ownerVisibility->definitions.size())
    return;
  const auto it = aux->glassesSavedSightRange.find(slot);
  if (it == aux->glassesSavedSightRange.end())
    return;
  bool hasGlasses = false;
  if (slot < aux->actorArtifacts.size()) {
    for (const auto &eff : aux->actorArtifacts[slot]) {
      if (eff.objectId == 15u && eff.remainingTicks > 0u) {
        hasGlasses = true;
        break;
      }
    }
  }
  if (!hasGlasses) {
    c.native.ownerVisibility->definitions[slot].range = it->second;
    aux->glassesSavedSightRange.erase(it);
  }
}

void Combat::syncSlotArtifactsFromMaintenance(unsigned slot) {
  ensureArtifactSlots();
  if (slot >= c.world.creatures.size() || slot >= c.maintenance.size())
    return;
  auto &effects = aux->actorArtifacts[slot];
  if (!effects.empty()) {
    const auto &a = c.world.creatures[slot];
    const auto &mt = c.maintenance[slot];
    effects.erase(
        std::remove_if(effects.begin(), effects.end(),
                       [&](const game::ActiveArtifactEffect &eff) {
                         if (eff.objectId == 7u)
                           return mt.status81d == 0u;
                         if (eff.objectId == 8u)
                           return a.specialVision == 0u;
                         if (eff.objectId == 17u)
                           return mt.status821 == 0u;
                         if (eff.objectId == 21u)
                           return mt.status8c5 == 0u;
                         if (eff.objectId == 24u)
                           return a.protection8c9 == 0u;
                         if (eff.objectId == 26u)
                           return mt.status778 == 0u;
                         return false;
                       }),
        effects.end());
  }
  restoreGlassesSightIfNeeded(slot);
}

game::EffectiveUnitModifiers Combat::unitArtifactMods(unsigned slot) {
  syncSlotArtifactsFromMaintenance(slot);
  return game::evaluateUnitModifiers(aux->actorArtifacts[slot], p->artifactCatalog,
                                     game::CampaignDifficulty::apprentice, false);
}

void Combat::recordCorpse(const m::AutonomousCreature &a) {
  if (!isCombatCreature(a.ai.type) || a.ai.type == 6u || a.ai.type == 8u ||
      a.ai.type == 22u)
    return;
  // Exact Chaos.exe 0x0050d64b..0x0050d686: only Skeleton (11), Zombie (14),
  // and living physical creatures (!IsUndead && IsPhysical) leave corpses.
  if (a.ai.type != 11u && a.ai.type != 14u) {
    const auto &nt = p->native.types.at(a.ai.type);
    if (a.ai.physical != 0u || nt.isUndead || !nt.isPhysical)
      return;
  }
  if (a.ai.slot < c.maintenance.size() && c.maintenance[a.ai.slot].lifespan > 0)
    return; // Illusions leave no corpse
  const unsigned gen =
      a.ai.slot < c.generations.size() ? c.generations[a.ai.slot] : 0u;
  for (const auto &existing : aux->corpses) {
    if (existing.slot == a.ai.slot && existing.generation == gen)
      return; // Deduplicate between health->0 and deathBehavior::registerCorpse
  }
  if (aux->corpses.size() >= 128u)
    aux->corpses.erase(aux->corpses.begin());
  aux->corpses.push_back(
      RegisteredCorpse{a.ai.position, a.ai.type, a.ai.slot, gen, c.native.tick});
}

void Combat::unregisterCorpse(const m::AutonomousCreature &a) {
  // Exact Chaos.exe 0x0052af60 (CreatureManager::UnregisterCorpseListAndFlag):
  // remove decayed corpse (corpseB == 4) from the corpse registry.
  const unsigned gen =
      a.ai.slot < c.generations.size() ? c.generations[a.ai.slot] : 0u;
  auto it = std::find_if(aux->corpses.begin(), aux->corpses.end(),
                         [&](const RegisteredCorpse &rc) {
                           return rc.slot == a.ai.slot && rc.generation == gen;
                         });
  if (it != aux->corpses.end()) {
    aux->corpses.erase(it);
    return;
  }
  auto byPos = std::find_if(aux->corpses.begin(), aux->corpses.end(),
                            [&](const RegisteredCorpse &rc) {
                              return rc.position == a.ai.position && rc.species == a.ai.type;
                            });
  if (byPos != aux->corpses.end())
    aux->corpses.erase(byPos);
}

bool Combat::adjustDuplicateFlightAltitude(m::Cell &cell) const {
  // Exact Chaos.exe 0x00514630 (Creature::AdjustDuplicateFlightAltitude):
  // probe vertical z up then down for a legal non-solid layer when a flying
  // creature receives a duplicate queued move waypoint.
  const auto d = c.world.dimensions;
  if (d.x <= 0 || d.y <= 0 || d.z <= 1 || cell.x < 0 || cell.x >= d.x ||
      cell.y < 0 || cell.y >= d.y)
    return false;
  auto openLayer = [&](int z) -> bool {
    if (z < 0 || z >= d.z)
      return false;
    const auto idx = cellIndex(d, {cell.x, cell.y, z});
    if (idx >= c.native.cells.size())
      return false;
    const auto &tc = c.native.cells[idx];
    if ((tc.flags & 0x4000u) != 0u || tc.occupant != 0xffffu)
      return false;
    return tc.kind == 0u || tc.kind >= p->native.terrain.size() ||
           p->native.terrain[tc.kind].classification_94 < 16;
  };
  const int baseZ = std::clamp(cell.z, 0, d.z - 1);
  for (int z = baseZ + 1; z < d.z - 1; ++z) {
    if (openLayer(z)) {
      cell.z = z;
      return true;
    }
  }
  for (int z = baseZ - 1; z >= 0; --z) {
    if (openLayer(z)) {
      cell.z = z;
      return true;
    }
  }
  return false;
}

void Combat::checkStepTileFireAndCrush(m::AutonomousCreature &a) {
  // Exact Chaos.exe 0x0051aa30 (Creature::CheckStepTileFireAndCrush):
  // 1. Stepping onto an active SPELL_58 (EffectType 0x0e) fire tile ignites
  //    non-fire-immune creatures with species burnTime and SPELL_58.Data1 interval.
  // 2. Stepping onto a crushable terrain tile (+0xc8 morph kind != -1) invokes
  //    0x004eb820 to morph cell.kind and update cell.flags bits 0..1.
  if (!a.ai.active || !a.ai.health)
    return;
  if (a.protection8c9 == 0u && c.native.wizards) {
    const unsigned burnTime =
        a.ai.type < p->native.types.size() ? p->native.types[a.ai.type].burnTime : 0u;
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
          auto &mt = c.maintenance.at(a.ai.slot);
          mt.status744 = std::max(mt.status744, burnTime);
          mt.status748 =
              unsigned(std::max<std::int32_t>(1, p->pe32StatusTick.spell58FireData1));
          mt.status74c = ex.owner;
          break;
        }
      }
    }
  }
  const auto d = c.world.dimensions;
  if (d.x <= 0 || d.y <= 0 || d.z <= 0 || p->native.terrain.empty())
    return;
  const int x = r::normalize_coordinate(a.ai.position.x, d.x);
  const int y = r::normalize_coordinate(a.ai.position.y, d.y);
  const int z = a.ai.position.z;
  if (z < 0 || z >= d.z)
    return;
  std::size_t idx = cellIndex(d, {x, y, z});
  if (idx >= c.native.cells.size())
    return;
  std::uint16_t kind = c.native.cells[idx].kind;
  // 0x0051ab38..0x0051ab72: if cell at (x,y,z) has classification_94 == 16,
  // probe supporting tile at (x,y,z-1).
  if (kind < p->native.terrain.size() &&
      p->native.terrain[kind].classification_94 == 16u && z > 0) {
    idx = cellIndex(d, {x, y, z - 1});
    kind = c.native.cells[idx].kind;
  }
  if (kind >= p->native.terrain.size())
    return;
  std::int32_t morphKind = -1;
  // TerrainValidityRecord offset +0xc8 lies at unknown_b1[0x17..0x1a] (0xc8 - 0xb1).
  std::memcpy(&morphKind, p->native.terrain[kind].unknown_b1.data() + 0x17,
              sizeof(morphKind));
  if (morphKind < 0 || std::size_t(morphKind) >= p->native.terrain.size() ||
      std::uint16_t(morphKind) == kind)
    return;
  // Exact 0x004eb820: update cell.kind and classification_94 == 16 / kind == 0 flags.
  auto &cell = c.native.cells[idx];
  if (p->native.terrain[kind].classification_94 == 16u)
    cell.flags &= static_cast<std::uint16_t>(~0x0001u);
  cell.kind = static_cast<std::uint16_t>(morphKind);
  if (p->native.terrain[std::size_t(morphKind)].classification_94 == 16u)
    cell.flags |= 0x0001u;
  else if (morphKind == 0)
    cell.flags &= static_cast<std::uint16_t>(~0x0003u);
  ++c.native.cellEpoch;
  cs::NativeCreatureGeometry geometry(c, p->native);
  geometry.syncEditedCell(idx);
}

bool Combat::hasAdjacentHostileForRenewal(const m::AutonomousCreature &a) {
  // Exact Chaos.exe 0x00516fd0 (Creature::HasAdjacentHostileForRenewal):
  // returns true when a visible active living hostile is within melee reach (0x0050bd60)
  // and actor is not already block723 or Levitating (+0x798 -> status819).
  if (!a.ai.active || !a.ai.health || a.block723 != 0u)
    return false;
  if (a.ai.slot < c.maintenance.size() && c.maintenance[a.ai.slot].status819 != 0u)
    return false;
  if (a.ai.owner < 0 || a.ai.owner >= 8)
    return false;
  cs::NativeCreatureGeometry geometry(c, p->native);
  for (const auto &other : c.world.creatures) {
    if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
      continue;
    if (other.ai.owner < 0 || other.ai.owner >= 8)
      continue;
    if (c.world.relation.at(unsigned(a.ai.owner)).at(unsigned(other.ai.owner)) != 0)
      continue;
    if (other.ai.visible.at(unsigned(a.ai.owner)) == 0u)
      continue;
    if (geometry.reach(a, other, a.ai.position))
      return true;
  }
  return false;
}

m::Cell Combat::resolveSpiralDuplicateCell(const m::AutonomousCreature &a, m::Cell adjusted) {
  // Exact Chaos.exe 0x00517e80 (Creature::ResolveSpiralDuplicateCell):
  // scatters duplicate flying waypoints over the 16-entry 0x005e5408/0x005e53cc spiral
  // checking legal (0x00414940) and line reachability (0x00517db0 -> 0x004f4ba0).
  // Progression index is derived deterministically from persisted orders.back().destination.
  const auto d = c.world.dimensions;
  if (d.x <= 0 || d.y <= 0 || d.z <= 0 || adjusted.z < 0 || adjusted.z >= d.z)
    return adjusted;
  static constexpr std::array<std::pair<int, int>, 16> kSpiral{{
      {1, -1},  {1, 1},   {-1, 1},  {-1, -1}, // 1..4:  1x diag (0x005e5408[1..4])
      {0, -2},  {2, 0},   {0, 2},   {-2, 0},  // 5..8:  2x card (0x005e5408[5..8] * 2)
      {2, -2},  {2, 2},   {-2, 2},  {-2, -2}, // 9..12: 2x diag (0x005e53c8[9..12] * 2)
      {0, -4},  {4, 0},   {0, 4},   {-4, 0},  // 13..16:4x card (0x005e53c8[13..16] * 4)
  }};
  std::size_t start = 0u;
  if (a.ai.slot < c.execution.size() && !c.execution[a.ai.slot].orders.empty()) {
    const auto &prevDest = c.execution[a.ai.slot].orders.back().destination;
    const int curDx = r::wrapped_difference(prevDest.x, adjusted.x, d.x);
    const int curDy = r::wrapped_difference(prevDest.y, adjusted.y, d.y);
    for (std::size_t k = 0; k < kSpiral.size(); ++k) {
      if (kSpiral[k].first == curDx && kSpiral[k].second == curDy) {
        start = (k + 1u) % kSpiral.size();
        break;
      }
    }
  }
  cs::NativeCreatureGeometry geometry(c, p->native);
  for (std::size_t step = 0; step < kSpiral.size(); ++step) {
    const auto [dx, dy] = kSpiral[(start + step) % kSpiral.size()];
    const m::Cell cand{r::normalize_coordinate(adjusted.x + dx, d.x),
                       r::normalize_coordinate(adjusted.y + dy, d.y), adjusted.z};
    if (geometry.legal(a, cand) && geometry.line(a, adjusted, cand))
      return cand;
  }
  return adjusted;
}

bool Combat::tryAdjacentObstacleFallback(m::AutonomousCreature &a) {
  // Exact Chaos.exe 0x0050ed80 (Creature::TryAdjacentHazardOrObstacleInteract):
  // excludes species {0, 22, 24, 25, 26} (0x0050ef94 jump table); when blocked adjacent
  // to a flag-0x20 obstacle, destructible world object, or active Gooey Blob (SPELL_33 /
  // EffectType 0x1a), orients toward destination and either pauses (action 15, routePhase 1,
  // cooldown 10) if blob remainingTicks <= 10 or issues interact strike (action 18).
  if (!commands || !a.ai.active || !a.ai.health)
    return false;
  if (a.ai.type == 0u || a.ai.type == 22u || a.ai.type == 24u || a.ai.type == 25u ||
      a.ai.type == 26u)
    return false;
  const auto d = c.world.dimensions;
  if (d.x <= 0 || d.y <= 0 || d.z <= 0)
    return false;
  if (a.destination.z < 0 || a.destination.z >= d.z ||
      std::abs(a.destination.z - a.ai.position.z) > 1)
    return false;
  const m::Cell dest{r::normalize_coordinate(a.destination.x, d.x),
                     r::normalize_coordinate(a.destination.y, d.y), a.destination.z};
  const int dx = r::wrapped_difference(dest.x, a.ai.position.x, d.x);
  const int dy = r::wrapped_difference(dest.y, a.ai.position.y, d.y);
  const int span = std::max(1, int(a.width));
  if ((dx == 0 && dy == 0) || std::abs(dx) > span || std::abs(dy) > span)
    return false;
  const auto idx = cellIndex(d, dest);
  const bool hasFlag20 =
      idx < c.native.cells.size() && (c.native.cells[idx].flags & 0x30u) == 0x20u;
  bool hasBlob = false;
  unsigned blobRemaining = UINT32_MAX;
  if (c.native.wizards) {
    for (const auto &ef : c.native.wizards->effects) {
      if (!ef.active || ef.spell != 33u || !ef.extended ||
          ef.extended->kind != cs::NativeExtendedEffectKind::persistentZone)
        continue;
      const auto &ex = *ef.extended;
      const int r = int(std::max(1u, ex.radius));
      if (std::abs(dest.z - ex.aim.z) <= 2 &&
          m::creatureDistance(dest, ex.aim, d) <= r) {
        hasBlob = true;
        blobRemaining = std::min(blobRemaining, ex.remainingTicks);
      }
    }
  }
  bool hasDestructible = false;
  for (const auto &obj : c.native.worldObjects) {
    if (obj.active && obj.category == cs::NativeWorldObjectKind::destructible &&
        obj.position == dest) {
      hasDestructible = true;
      break;
    }
  }
  if (!hasFlag20 && !hasBlob && !hasDestructible)
    return false;
  orientActorToward(a, dest);
  if (hasBlob && blobRemaining <= 10u) {
    a.routePhase = 1u;
    a.cooldown = 10u;
    commands->action(a, 15u);
    return true;
  }
  commands->action(a, 18u);
  return true;
}

void Combat::runOwnerConversionAura(m::AutonomousCreature &a) {
  // Exact Chaos.exe 0x00514c60 (Creature::ScanOwnerConversion, bonusMode124 == 2):
  // Scans 10 creature slots per tick (cursor wrapping at 125 for full worlds) and
  // converts nearby hostile same-species living creatures within wrapped XY custom
  // distance max(dx, dy) + |dx - dy| / 2 <= 2 while the owner's wizard creature
  // count (+0x8f5) remains below their control limit (+0x8f1).
  if (!a.ai.active || !a.ai.health || a.ai.owner < 0 || a.ai.owner >= 8)
    return;
  const std::size_t n = c.world.creatures.size();
  if (n == 0u || a.ai.slot >= n)
    return;

  auto &state = aux->ownerConversion;
  if (state.cursor.size() < n)
    state.cursor.resize(n, 0);
  if (state.limits.size() < n)
    state.limits.resize(n);

  auto refreshOwnerLimit = [&](int owner) -> std::optional<unsigned> {
    const auto wizSlot = findOwnerWizardSlot(owner);
    if (!wizSlot || *wizSlot >= state.limits.size())
      return std::nullopt;
    std::int32_t current = 0;
    for (const auto &other : c.world.creatures) {
      if (other.ai.active && other.ai.health > 0u && other.ai.owner == owner &&
          !m::isWizardKind(other.ai.kind)) {
        ++current;
      }
    }
    std::int32_t maximum = 8;
    if (c.native.wizards) {
      for (const auto &ctrl : c.native.wizards->controllers) {
        if (ctrl.actor == *wizSlot) {
          maximum = static_cast<std::int32_t>(ctrl.spellbook.controlLimit);
          break;
        }
      }
    }
    state.limits[*wizSlot] = {current, maximum};
    return wizSlot;
  };

  m::OwnerConversionServices svc;
  svc.subject = [&](int owner) -> std::optional<unsigned> {
    return refreshOwnerLimit(owner);
  };
  svc.notify = [&](unsigned) { count(5); };
  svc.transfer = [&](m::AutonomousCreature &candidate, int newOwner) {
    if (candidate.ai.owner == newOwner)
      return;
    candidate.ai.owner = newOwner;
    if (candidate.ai.slot < c.execution.size())
      c.execution[candidate.ai.slot].dirtyValue = 1u;
    if (commands) {
      commands->reset(candidate);
      for (auto &peer : c.world.creatures) {
        if (peer.ai.active && peer.ai.target == int(candidate.ai.slot) &&
            peer.ai.owner >= 0 && peer.ai.owner < 8 && newOwner >= 0 &&
            newOwner < 8 &&
            c.world.relation.at(unsigned(peer.ai.owner)).at(unsigned(newOwner)) != 0) {
          commands->reset(peer);
        }
      }
    }
    if (c.native.ownerVisibility && newOwner >= 0 && newOwner < 8) {
      const auto &sharing = c.native.ownerVisibility->sharing;
      for (unsigned obs = 0; obs < 8u; ++obs) {
        candidate.ai.visible[obs] =
            (obs == unsigned(newOwner) ||
             (c.world.relation[unsigned(newOwner)][obs] &&
              sharing[unsigned(newOwner)][obs]))
                ? 30
                : 0;
      }
    }
    cs::updateNativeWorldPlannerSources(c);
    if (const auto wiz = findOwnerWizardSlot(newOwner);
        wiz && *wiz < state.limits.size()) {
      ++state.limits[*wiz].current;
    }
    if (c.native.wizards)
      ++c.native.wizards->subversions;
  };

  if (n >= 125u) {
    if (state.cursor[a.ai.slot] < 0 || state.cursor[a.ai.slot] >= 125)
      state.cursor[a.ai.slot] = 0;
    m::scanOwnerConversion(a, c.world, state, svc);
    return;
  }

  // Bounded equivalent of reconstruction::combat::scanOwnerConversion for compact
  // native skirmish/test arenas with fewer than 125 total creature slots.
  const auto subject = svc.subject(a.ai.owner);
  auto full = [&] {
    if (!subject)
      return false;
    const auto &limit = state.limits.at(*subject);
    return limit.current >= limit.maximum;
  };
  if (full())
    return;
  const unsigned bound = unsigned(n);
  int cursor = state.cursor.at(a.ai.slot);
  if (cursor < 0 || unsigned(cursor) >= bound)
    cursor = 0;
  const int stop = int(std::min(unsigned(cursor) + 10u, bound));
  auto axisDist = [](int u, int v, int size) {
    const int diff = u >= v ? u - v : v - u;
    return diff > size / 2 ? size - diff : diff;
  };
  while (cursor < stop) {
    auto &candidate = c.world.creatures.at(unsigned(cursor));
    if (candidate.ai.active && candidate.ai.health &&
        candidate.ai.owner >= 0 && candidate.ai.owner < 8 &&
        !c.world.relation[unsigned(a.ai.owner)][unsigned(candidate.ai.owner)] &&
        candidate.ai.type == a.ai.type) {
      const int x = axisDist(a.ai.position.x, candidate.ai.position.x,
                             c.world.dimensions.x);
      const int y = axisDist(a.ai.position.y, candidate.ai.position.y,
                             c.world.dimensions.y);
      const int distance = std::max(x, y) + (x >= y ? x - y : y - x) / 2;
      if (distance <= 2) {
        svc.notify(candidate.ai.slot);
        svc.transfer(candidate, a.ai.owner);
        if (full())
          break;
      }
    }
    ++cursor;
  }
  state.cursor.at(a.ai.slot) = unsigned(cursor) >= bound ? 0 : cursor;
}

void Combat::pulseLureAura(m::AutonomousCreature &a) {
  // Exact Chaos.exe 0x00514040 (Creature::PulseLureAura) + 0x00515270 (sight/LOS):
  // every tick while Lure (SPELL_50) status780 > 0, scans active living non-wizard
  // creatures and attracts those in sight/LOS passing (100 * S) / (S + this->intelligence),
  // calling orderTarget (0x0050ad10) and setting other.block784 = 1.
  if (!a.ai.active || !a.ai.health || !commands)
    return;
  const auto &mt = c.maintenance.at(a.ai.slot);
  if (c.native.wizards && mt.statusEffect != 50u)
    return;
  unsigned strength = 8u;
  if (c.native.wizards && 50u < c.native.wizards->spellMeta.size() &&
      c.native.wizards->spellMeta[50u].strength > 0) {
    strength = unsigned(c.native.wizards->spellMeta[50u].strength);
  }
  unsigned intelligence = 50u;
  if (const auto spIt = p->dynamicSpecies.find(a.ai.type);
      spIt != p->dynamicSpecies.end())
    intelligence = spIt->second.intelligence;
  const unsigned denom = std::max(1u, intelligence + strength);
  const unsigned threshold = (100u * strength) / denom;
  const m::Cell targetFine{a.ai.position.x * 32 + 16, a.ai.position.y * 32 + 16,
                           a.ai.position.z * 16 + 8};
  for (auto &other : c.world.creatures) {
    if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
      continue;
    if (other.ai.type == 0u || other.ai.type == 24u || other.ai.type == 25u ||
        other.ai.type == 26u || m::isWizardKind(other.ai.kind))
      continue;
    if (other.ai.target == int(a.ai.slot) || other.block784 != 0u ||
        other.blockDE3 != 0u)
      continue;
    const unsigned roll = (m::nextRandom(c.native.random) & 0x7fffffffu) % 100u;
    int sight = 8;
    if (const auto osp = p->dynamicSpecies.find(other.ai.type);
        osp != p->dynamicSpecies.end() && osp->second.sight.range > 0)
      sight = osp->second.sight.range;
    if (std::abs(other.ai.position.z - a.ai.position.z) > 4 ||
        m::creatureDistance(other.ai.position, a.ai.position, c.world.dimensions) > sight)
      continue;
    if (c.native.ownerVisibility &&
        !cs::nativePointSight(c, p->native, other.ai.slot, targetFine))
      continue;
    if (roll < threshold) {
      if (commands->target(other, int(a.ai.slot))) {
        other.block784 = 1u;
        if (aux)
          aux->subvertedOwnerBySlot[other.ai.slot] = a.ai.owner;
      }
    }
  }
}

void Combat::forceOrnithopterLanding(m::AutonomousCreature &a) {
  // Exact Chaos.exe 0x0051ef60 (Creature::ForceOrnithopterLanding):
  // when Ornithopter flight809 expires while airborne (animationKind == 3),
  // record starting Z for fall damage, clear flag104, latch block71c, and
  // transition to forced descent/landing (behavior 16 or legal ground stand).
  if (!a.ai.active || !a.ai.health)
    return;
  auto &mv = c.movement.at(a.ai.slot);
  mv.landingKind = unsigned(std::max(0, a.ai.position.z));
  a.flag104 = 0u;
  a.block71c = 1u;
  c.execution.at(a.ai.slot).dirtyValue = 1u;
  if (!commands)
    return;
  cs::NativeCreatureGeometry g(c, p->native);
  for (int z = a.ai.position.z; z >= 0; --z) {
    const m::Cell cand{a.ai.position.x, a.ai.position.y, z};
    if (g.legal(a, cand) && g.ground(a, cand)) {
      if (z == a.ai.position.z) {
        a.ai.flying = 0u;
        a.block71c = 0u;
      } else {
        commands->move(a, cand);
      }
      return;
    }
  }
  commands->transition(a, 16u);
}

void Combat::releaseUpkeepContribution(const m::AutonomousCreature &a) {
  // Exact Chaos.exe 0x0050d695..0x0050d6f8 (deathBehavior gateFC upkeep credit):
  // credit owner movement/upkeep contribution using manaPerPulse / manaGenDelay.
  if (!c.native.ownerPlanner || !c.native.ownerPlanner->grouped ||
      !c.native.ownerPlanner->grouped->replanning ||
      !c.native.ownerPlanner->grouped->replanning->eventInputs)
    return;
  const float den = float(std::max<std::int32_t>(1, p->pe32StatusTick.manaGenDelay));
  const float ratio = float(std::max<std::int32_t>(0, p->pe32StatusTick.manaPerPulse)) / den;
  const unsigned amount =
      m::contributionAccount(p->taskCredit, a.ai.type, 0, 0, 0, 0, ratio);
  if (amount > 0u)
    cs::creditNativeOwnerMovement(c, a.ai.slot, amount);
}

bool Combat::isEnemyOwner(int owner) const {
  return owner >= 0 && owner < 8 && !c.world.human[unsigned(owner)] &&
         c.world.relation[0][unsigned(owner)] == 0;
}

void Combat::count(unsigned i, unsigned n) {
  auto before = get(c.backend, statsOffset(c) + 4 * i);
  need(n <= 0xffffffffu - before, "encounter statistic overflow");
  put(c.backend, statsOffset(c) + 4 * i, before + n);
}

void Combat::aoeDeathBurst(m::AutonomousCreature &a, int power, DamageKind kind) {
  const auto origin = a.ai.position;
  const int attackerOwner = a.ai.owner;
  const unsigned attackerSlot = a.ai.slot;
  remove(a);
  for (auto &other : c.world.creatures) {
    if (!other.ai.active || !other.ai.health || other.ai.slot == attackerSlot)
      continue;
    if (c.world.relation.at(unsigned(attackerOwner))
            .at(unsigned(other.ai.owner)) != 0)
      continue;
    if (m::creatureDistance(origin, other.ai.position, c.world.dimensions) <= 6)
      typedDamage(other, power, kind, attackerOwner, int(attackerSlot), true);
  }
}

void Combat::releaseEffectToken(unsigned token) {
  if (!c.native.wizards || token >= c.native.wizards->effects.size())
    return;
  auto &ef = c.native.wizards->effects[token];
  if (ef.active) {
    ef.active = false;
    ef.extended.reset();
    count(5);
  }
}

void Combat::updateActorColor(unsigned slot, m::MaintenanceColor op, unsigned key) {
  if (slot >= c.world.creatures.size())
    return;
  if (aux->actorColorMasks.size() < c.world.creatures.size())
    aux->actorColorMasks.resize(c.world.creatures.size(), 0u);
  auto &mask = aux->actorColorMasks[slot];
  const std::uint32_t bit = 1u << (key & 31u);
  switch (op) {
  case m::MaintenanceColor::add:
    mask |= bit;
    break;
  case m::MaintenanceColor::remove:
  case m::MaintenanceColor::clear:
    mask &= ~bit;
    break;
  case m::MaintenanceColor::tick:
    // Retain persistent status tints (bits 0..16), clear transient flash bits (>16).
    mask &= 0x1ffffu;
    break;
  }
}

void Combat::restoreCreatureForm(m::AutonomousCreature &a, unsigned mode) {
  const unsigned slot = a.ai.slot;
  a.mode = mode;
  if (mode == 0u) {
    a.form = 0u;
    auto &maint = c.maintenance.at(slot);
    auto &exec = c.execution.at(slot);
    maint.status821 = 0u;
    maint.status8c5 = 0u;
    a.protection8c9 = 0u;
    exec.valueScale8ed =
        m::isWizardKind(a.ai.kind) ? p->wizardBaseCombatRating(slot) : 0u;
    const auto spIt = p->dynamicSpecies.find(a.ai.type);
    if (spIt != p->dynamicSpecies.end()) {
      a.rangedDistance = spIt->second.fireRange;
      a.flag104 = spIt->second.canFly ? 1u : 0u;
    } else {
      a.rangedDistance = (a.ai.type < p->native.types.size() &&
                          p->native.types[a.ai.type].rangedRecovery > 0u)
                             ? 8
                             : 0;
      a.flag104 = 0u;
    }
    exec.dirtyValue = 1u;
    if (commands && a.ai.active && a.ai.health > 0u && !a.ai.motion && a.ai.action != 15u)
      commands->action(a, 15u);
  } else {
    c.execution.at(slot).dirtyValue = 1u;
  }
}

void Combat::drainActorMana(m::AutonomousCreature &a, unsigned quantity) {
  if (quantity == 0u || !c.native.wizards)
    return;
  auto &ws = *c.native.wizards;
  unsigned wizSlot = UINT32_MAX;
  if (a.ai.slot < ws.admission.resource.size() && m::isWizardKind(a.ai.kind)) {
    wizSlot = a.ai.slot;
  } else {
    for (const auto &ctrl : ws.controllers) {
      if (ctrl.actor < c.world.creatures.size() &&
          c.world.creatures[ctrl.actor].ai.owner == a.ai.owner &&
          ctrl.actor < ws.admission.resource.size()) {
        wizSlot = ctrl.actor;
        break;
      }
    }
  }
  if (wizSlot == UINT32_MAX)
    return;
  const unsigned delta = quantity * 256u;
  auto &res = ws.admission.resource[wizSlot];
  if (res > 0u) {
    res = res > delta ? (res - delta) : 0u;
    ++ws.manaUses;
    count(5);
  }
}

bool Combat::isCellHazardous(const m::AutonomousCreature &a, m::Cell pt) const {
  const auto d = c.world.dimensions;
  if (d.x <= 0 || d.y <= 0 || d.z <= 0 || pt.z < 0 || pt.z >= d.z)
    return false;
  const unsigned span = std::max(1u, a.width);
  for (unsigned dy = 0; dy < span; ++dy) {
    for (unsigned dx = 0; dx < span; ++dx) {
      const int nx = r::normalize_coordinate(pt.x + int(dx), d.x);
      const int ny = r::normalize_coordinate(pt.y + int(dy), d.y);
      for (int z = pt.z; z >= pt.z - 1; --z) {
        if (z < 0 || z >= d.z)
          continue;
        const auto idx = cellIndex(d, {nx, ny, z});
        if (idx >= c.native.cells.size())
          continue;
        const auto &cell = c.native.cells[idx];
        if ((cell.flags & 0x10u) != 0u)
          return true;
        if (z == pt.z && !a.ai.flying && !a.protection8c9 &&
            cell.kind < p->native.terrain.size() &&
            (p->native.terrain[cell.kind].flags_b0 & 2u) != 0u)
          return true;
      }
    }
  }
  if (c.native.wizards) {
    const bool undead =
        a.ai.type < p->native.types.size() && p->native.types[a.ai.type].isUndead;
    for (const auto &ef : c.native.wizards->effects) {
      if (!ef.active || !ef.extended)
        continue;
      const auto &ex = *ef.extended;
      if (ex.kind != cs::NativeExtendedEffectKind::persistentZone &&
          ex.kind != cs::NativeExtendedEffectKind::bombardment)
        continue;
      if (ef.spell == 65u && undead)
        continue;
      const bool isHarmfulZone = ex.damage > 0 || ef.spell == 33u || ef.spell == 34u ||
                                 ef.spell == 35u || ef.spell == 58u || ef.spell == 65u ||
                                 ef.spell == 68u || ef.spell == 75u || ef.spell == 76u ||
                                 ef.spell == 77u || ef.spell == 81u || ef.spell == 88u;
      if (!isHarmfulZone)
        continue;
      const int radius = std::max(1, int(ex.radius));
      if (std::abs(pt.z - ex.aim.z) <= 2 &&
          m::creatureDistance(pt, ex.aim, d) <= radius)
        return true;
    }
  }
  return false;
}

bool Combat::threatReachesActor(const m::AutonomousCreature &a,
                        const m::AiThreat &threat) const {
  const auto d = c.world.dimensions;
  if (threat.spell == 70u && c.native.wizards && c.native.wizards->economy.originalRules) {
    // Exact Chaos.exe 0x00519619..0x0051966e (Guardian threat avoidance):
    // Uses 0x004e1400 3D fine distance <= SPELL[70].Range * 32 to (totem.x*32+16, totem.y*32+16, (totem.z+1)*16)
    // without ray-casting into the totem's own solid voxel.
    int rangeTiles = 10;
    if (p->spellCfg[70u].loaded && p->spellCfg[70u].data1 > 0)
      rangeTiles = p->spellCfg[70u].data1;
    const int ax = a.ai.position.x * 32 + 16;
    const int ay = a.ai.position.y * 32 + 16;
    const int az = (a.ai.position.z + 1) * 16;
    const int tx = threat.position.x * 32 + 16;
    const int ty = threat.position.y * 32 + 16;
    const int tz = (threat.position.z + 1) * 16;
    const int dx = game::pe32TorusSignedDelta(ax, tx, d.x * 32);
    const int dy = game::pe32TorusSignedDelta(ay, ty, d.y * 32);
    const int dz = az - tz;
    const std::int64_t distSq = std::int64_t(dx) * dx + std::int64_t(dy) * dy + std::int64_t(dz) * dz;
    const std::int64_t maxFine = std::int64_t(rangeTiles) * 32;
    return distSq <= maxFine * maxFine;
  }
  if (std::abs(a.ai.position.z - threat.position.z) > 3)
    return false;
  int radius = 6;
  if (c.native.wizards) {
    for (const auto &ef : c.native.wizards->effects) {
      if (ef.active && ef.extended &&
          ef.extended->kind == cs::NativeExtendedEffectKind::totem &&
          ef.spell == threat.spell && ef.extended->aim == threat.position) {
        radius = std::max(radius, int(ef.extended->radius));
        break;
      }
    }
  }
  if (m::creatureDistance(a.ai.position, threat.position, d) > radius)
    return false;
  if (c.native.ownerVisibility) {
    const m::Cell targetFine{threat.position.x * 32 + 16,
                             threat.position.y * 32 + 16,
                             threat.position.z * 16 + 8};
    return cs::nativePointSight(c, p->native, a.ai.slot, targetFine);
  }
  return true;
}

std::int32_t Combat::resolveActorRegion(const m::AutonomousCreature &a) const {
  if (c.native.regions.empty())
    return -1;
  std::int32_t best = -1;
  int bestDist = INT32_MAX;
  for (std::size_t i = 0; i < c.native.regions.size(); ++i) {
    const int dist =
        m::creatureDistance(a.ai.position, c.native.regions[i].position, c.world.dimensions);
    if (dist < bestDist) {
      bestDist = dist;
      best = std::int32_t(i);
    }
  }
  return best;
}

void Combat::orientActorToward(m::AutonomousCreature &a, m::Cell target) {
  const auto d = c.world.dimensions;
  const int dx = r::wrapped_difference(target.x, a.ai.position.x, d.x);
  const int dy = r::wrapped_difference(target.y, a.ai.position.y, d.y);
  if (!dx && !dy)
    return;
  auto &e = c.execution.at(a.ai.slot);
  if (const auto facing =
          cs::nativeFacingFromDelta(dx, dy, p->native.cameraTurn, e.block722 != 0)) {
    c.actions.motion.at(a.ai.slot).direction = facing->direction;
    e.animationFacing = facing->animation;
  }
}

} // namespace mnm::encounter::combat_detail
