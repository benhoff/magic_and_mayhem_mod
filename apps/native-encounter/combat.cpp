#include "../../game/simulation/pe32_los_projectile.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../command-session/native_owner_visibility.hpp"
#include "../command-session/native_owner_task_inputs.hpp"
#include "../../reconstruction/combat/autonomy_tables.hpp"
#include "../../reconstruction/combat/health.hpp"
#include "../../reconstruction/rendering/creature_footprint.hpp"
#include "../../reconstruction/rendering/effect_creature_collision.hpp"
#include "../../reconstruction/rendering/effect_motion_initializer.hpp"
#include "../command-session/native_facing.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_route.hpp"
#include "encounter.hpp"
#include "spell_catalog.hpp"
#include "wizards.hpp"
#include <algorithm>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <unordered_map>
namespace mnm::encounter {
namespace {
namespace m = cs::model;
namespace r = reconstruction;
constexpr unsigned healthWords = 31;
enum class DamageKind : unsigned {
  physical = 0,
  magic = 1,
  fire = 2,
  gaze = 3,
  poison = 4,
  fall = 5
};
std::size_t cellIndex(const m::Extent &d, m::Cell p) {
  return (std::size_t(p.z) * std::size_t(d.y) + std::size_t(p.y)) *
             std::size_t(d.x) +
         std::size_t(p.x);
}
void unlinkActionObject(cs::Continuation &c, m::Cell pos, unsigned kind) {
  const auto d = c.world.dimensions;
  if (pos.x < 0 || pos.x >= d.x || pos.y < 0 || pos.y >= d.y || pos.z < 0 ||
      pos.z >= d.z)
    return;
  const auto idx = cellIndex(d, pos);
  if (idx >= c.actions.objects.heads.size())
    return;
  std::uint16_t prev = 0xffff;
  std::uint16_t cur = c.actions.objects.heads[idx];
  unsigned guard = 0;
  while (cur != 0xffff && cur < c.actions.objects.objects.size() &&
         guard++ < 128) {
    auto &node = c.actions.objects.objects[cur];
    if (node.kind == kind) {
      if (prev == 0xffff)
        c.actions.objects.heads[idx] = node.next;
      else
        c.actions.objects.objects[prev].next = node.next;
      node.next = 0xffff;
      node.kind = 0;
      return;
    }
    prev = cur;
    cur = node.next;
  }
}
unsigned statsOffset(const cs::Continuation &c){return 8+unsigned(c.world.creatures.size())*healthWords*4;}
void need(bool b, const char *s) {
  if (!b)
    throw std::invalid_argument(s);
}
unsigned get(const game::Bytes &b, unsigned at) {
  need(at <= b.size() && b.size() - at >= 4, "encounter backend extent");
  unsigned n = 0;
  for (unsigned i = 0; i < 4; ++i)
    n |= unsigned(b[at + i]) << (8 * i);
  return n;
}
void put(game::Bytes &b, unsigned at, unsigned n) {
  need(at <= b.size() && b.size() - at >= 4, "encounter backend extent");
  for (unsigned i = 0; i < 4; ++i)
    b[at + i] = std::uint8_t(n >> (8 * i));
}
// MNMECB02 appends one little-endian (generation, XP) pair per fixed slot.
// The original health rank and AI task accounting remain independent.
unsigned xpOffset(const cs::Continuation &c, unsigned slot) {
  return statsOffset(c) + 24 + 8 * slot;
}
void applyPe32CreatureRankPromotion(cs::Continuation &c, const Profile &p,
                                    unsigned slot, unsigned oldRank, unsigned newRank) {
  if (newRank <= oldRank || slot >= c.world.creatures.size())
    return;
  auto &a = c.world.creatures[slot];
  if (!a.ai.active || !a.ai.health || !isCombatCreature(a.ai.type))
    return;
  unsigned baseMaxHp = a.ai.maximumHealth;
  if (const auto spIt = p.dynamicSpecies.find(a.ai.type); spIt != p.dynamicSpecies.end())
    baseMaxHp = spIt->second.maximumHealth;
  const unsigned baseMr =
      a.ai.type < p.native.types.size() ? p.native.types[a.ai.type].magicResist : 0u;
  // Exact Chaos.exe 0x00514e9a..0x00515087: promote stage by stage (0->1 Lord +50%, 1->2 King +100%).
  for (unsigned r = oldRank + 1u; r <= std::min(newRank, 2u); ++r) {
    const unsigned newMaxHp = unsigned(std::max<std::int32_t>(
        1, game::pe32ApplyCreatureRankBooster(int(baseMaxHp), r, p.pe32ManaSystemRules)));
    const unsigned boostedHp = unsigned(std::max<std::int32_t>(
        1, game::pe32ApplyCreatureRankBooster(int(a.ai.health), r, p.pe32ManaSystemRules)));
    a.ai.maximumHealth = newMaxHp;
    a.ai.health = std::min(newMaxHp, boostedHp);
    if (8u + (slot + 1u) * healthWords * 4u <= c.backend.size())
      put(c.backend, 8u + slot * healthWords * 4u, a.ai.health);
    if (slot < c.execution.size()) {
      const unsigned newMaxMr = unsigned(std::max<std::int32_t>(
          0, game::pe32ApplyCreatureRankBooster(int(baseMr), r, p.pe32ManaSystemRules)));
      const unsigned curMr =
          c.execution[slot].power84 > 0u ? c.execution[slot].power84 : baseMr;
      const unsigned boostedMr = unsigned(std::max<std::int32_t>(
          0, game::pe32ApplyCreatureRankBooster(int(curMr), r, p.pe32ManaSystemRules)));
      c.execution[slot].power84 = std::min(newMaxMr, boostedMr);
      c.execution[slot].dirtyValue = 1u;
    }
  }
}
void checkBackend(const cs::Continuation &c, bool enabled) {
  const auto count = unsigned(c.world.creatures.size());
  need(c.backend.size() == xpOffset(c, enabled ? count : 0) &&
           std::equal(c.backend.begin(), c.backend.begin() + 8, enabled ? "MNMECB02" : "MNMECB01"),
       "encounter backend version");
  if (!enabled)
    return;
  for (unsigned i = 0; i < count; ++i) {
    const auto at = xpOffset(c, i);
    const auto xp = get(c.backend, at + 4);
    need(get(c.backend, at) == c.generations.at(i), "stale encounter experience");
    need(!xp || isCombatCreature(c.world.creatures[i].ai.type), "experience on a wizard");
    need(!xp || !c.native.worldSummonGenerations || !c.native.worldSummonGenerations->at(i) ||
             (c.native.wizards && c.native.wizards->usedSummonSlots.at(i)),
         "experience on an unused summon");
  }
}
struct RegisteredCorpse {
  m::Cell position;
  unsigned species = 0;
  unsigned slot = 0;
  unsigned generation = 0;
  unsigned tick = 0;
};
struct EncounterSessionAux {
  std::vector<std::vector<game::ActiveArtifactEffect>> actorArtifacts;
  std::unordered_map<unsigned, int> glassesSavedSightRange;
  std::vector<RegisteredCorpse> corpses;
  std::vector<CollectedScrollEvent> scrollEvents;
  std::vector<std::uint32_t> actorColorMasks;
  std::vector<SimulationAudioCue> simulationCues;
  std::uint64_t nextCueSeq = 1u;
  std::uint32_t lastTick = 0u;
  std::uint64_t lastTouchSeq = 0u;
};
std::mutex &auxRegistryMutex() {
  static std::mutex mu;
  return mu;
}
std::unordered_map<std::uint64_t, std::shared_ptr<EncounterSessionAux>> &
auxRegistryMap() {
  static std::unordered_map<std::uint64_t, std::shared_ptr<EncounterSessionAux>> map;
  return map;
}
std::uint64_t &auxTouchCounter() {
  static std::uint64_t seq = 0u;
  return seq;
}
std::shared_ptr<EncounterSessionAux> getOrCreateAux(const cs::Continuation *c) {
  std::lock_guard<std::mutex> lock(auxRegistryMutex());
  auto &map = auxRegistryMap();
  const std::uint64_t key = c ? c->auxSessionId : 0u;
  const std::uint32_t tick = c ? c->native.tick : 0u;
  const std::uint64_t seq = ++auxTouchCounter();
  auto it = map.find(key);
  if (it != map.end() && it->second) {
    auto &existing = it->second;
    if (tick < existing->lastTick || (tick == 0u && existing->lastTick > 0u)) {
      existing = std::make_shared<EncounterSessionAux>();
    }
    existing->lastTick = tick;
    existing->lastTouchSeq = seq;
    return existing;
  }
  if (map.size() >= 128u) {
    auto oldest = map.begin();
    for (auto cur = map.begin(); cur != map.end(); ++cur) {
      if (!cur->second || cur->second->lastTouchSeq < oldest->second->lastTouchSeq)
        oldest = cur;
    }
    if (oldest != map.end())
      map.erase(oldest);
  }
  auto created = std::make_shared<EncounterSessionAux>();
  created->lastTick = tick;
  created->lastTouchSeq = seq;
  map[key] = created;
  return created;
}
std::shared_ptr<EncounterSessionAux> findAux(const cs::Continuation *c) {
  std::lock_guard<std::mutex> lock(auxRegistryMutex());
  auto &map = auxRegistryMap();
  const std::uint64_t key = c ? c->auxSessionId : 0u;
  auto it = map.find(key);
  if (it == map.end() || !it->second)
    return {};
  const std::uint32_t tick = c ? c->native.tick : 0u;
  if (tick < it->second->lastTick)
    return {};
  return it->second;
}
class Combat {
  cs::Continuation &c;
  std::shared_ptr<const Profile> p;
  m::OwnedCreatureCommands *commands = nullptr;
  std::shared_ptr<EncounterSessionAux> aux;
  bool reflecting = false;
  void ensureArtifactSlots() {
    if (aux->actorArtifacts.size() < c.world.creatures.size())
      aux->actorArtifacts.resize(c.world.creatures.size());
  }
  void restoreGlassesSightIfNeeded(unsigned slot) {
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
  void syncSlotArtifactsFromMaintenance(unsigned slot) {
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
                             return mt.status77c == 0u;
                           return false;
                         }),
          effects.end());
    }
    restoreGlassesSightIfNeeded(slot);
  }
  game::EffectiveUnitModifiers unitArtifactMods(unsigned slot) {
    syncSlotArtifactsFromMaintenance(slot);
    return game::evaluateUnitModifiers(aux->actorArtifacts[slot], p->artifactCatalog,
                                       game::CampaignDifficulty::apprentice, false);
  }
  void recordCorpse(const m::AutonomousCreature &a) {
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
  void unregisterCorpse(const m::AutonomousCreature &a) {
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
  bool adjustDuplicateFlightAltitude(m::Cell &cell) const {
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
  void checkStepTileFireAndCrush(m::AutonomousCreature &a) {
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
  bool hasAdjacentHostileForRenewal(const m::AutonomousCreature &a) {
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
  m::Cell resolveSpiralDuplicateCell(const m::AutonomousCreature &a, m::Cell adjusted) {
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
  bool tryAdjacentObstacleFallback(m::AutonomousCreature &a) {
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
  void pulseLureAura(m::AutonomousCreature &a) {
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
        if (commands->target(other, int(a.ai.slot)))
          other.block784 = 1u;
      }
    }
  }
  void forceOrnithopterLanding(m::AutonomousCreature &a) {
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
  void releaseUpkeepContribution(const m::AutonomousCreature &a) {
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
  bool isEnemyOwner(int owner) const {
    return owner >= 0 && owner < 8 && !c.world.human[unsigned(owner)] &&
           c.world.relation[0][unsigned(owner)] == 0;
  }
  void count(unsigned i, unsigned n = 1) {
    auto before = get(c.backend, statsOffset(c) + 4 * i);
    need(n <= 0xffffffffu - before, "encounter statistic overflow");
    put(c.backend, statsOffset(c) + 4 * i, before + n);
  }
  m::State healthState(const m::AutonomousCreature &a) {
    m::State s;
    unsigned at = 8 + a.ai.slot * healthWords * 4;
    auto word = [&] {
      auto n = get(c.backend, at);
      at += 4;
      return n;
    };
    s.health = word();
    s.bar = word();
    s.dirty = word();
    s.cooldown = word();
    s.target = word();
    s.gate9c = word();
    s.expiry = word();
    s.timer = word();
    s.cacheA = word();
    s.cacheB = word();
    s.marker = word();
    s.flag104 = word();
    s.rank = word();
    for (auto &v : s.incoming)
      v = word();
    for (auto &v : s.ages)
      v = word();
    for (auto &v : s.credit)
      v = word();
    const auto &e = c.execution.at(a.ai.slot);
    const auto &m = c.maintenance.at(a.ai.slot);
    s.health = a.ai.health;
    s.dirty = e.dirtyValue;
    s.marker = a.ai.marker;
    s.ages = m.visibilityAge;
    s.gate9c = e.absorptionTimer;
    s.cooldown = m.timer660;
    s.target = unsigned(a.ai.target);
    s.expiry = m.status778;
    s.timer = m.status780;
    s.cacheA = m.animation889;
    s.cacheB = m.animation8bd;
    s.flag104 = a.flag104;
    s.rank = e.bonusMode124;
    return s;
  }
  void store(m::AutonomousCreature &a, const m::State &s) {
    unsigned at = 8 + a.ai.slot * healthWords * 4;
    auto word = [&](unsigned n) {
      put(c.backend, at, n);
      at += 4;
    };
    for (auto n :
         {s.health, s.bar, s.dirty, s.cooldown, s.target, s.gate9c, s.expiry,
          s.timer, s.cacheA, s.cacheB, s.marker, s.flag104, s.rank})
      word(n);
    for (auto n : s.incoming)
      word(n);
    for (auto n : s.ages)
      word(n);
    for (auto n : s.credit)
      word(n);
    auto &e = c.execution.at(a.ai.slot);
    auto &m = c.maintenance.at(a.ai.slot);
    a.ai.health = s.health;
    a.ai.target = int(s.target);
    m.timer660 = s.cooldown;
    m.status778 = s.expiry;
    m.status780 = s.timer;
    m.animation889 = s.cacheA;
    m.animation8bd = s.cacheB;
    a.flag104 = s.flag104;
    e.bonusMode124 = s.rank;
    e.absorptionTimer = s.gate9c;
    e.dirtyValue = s.dirty;
    a.ai.marker = s.marker;
    m.visibilityAge = s.ages;
  }
  void remove(m::AutonomousCreature &a) {
    cs::NativeCreatureGeometry g(c, p->native);
    g.reserve(a, a.ai.position, false);
    if (a.ai.motion) {
      const auto &r = c.actions.segments.at(a.ai.slot);
      if (r.cursor < r.count)
        g.reserve(a, r.route.at(r.cursor).position, false);
    }
    a.ai.active = false;
    a.ai.motion = false;
    if (a.ai.slot < c.maintenance.size() &&
        c.maintenance[a.ai.slot].statusEffect == 50u)
      c.maintenance[a.ai.slot].statusEffect.reset();
    // Native fixed-pool lifetime policy retains the identity and dead
    // descriptor.
    for (auto &peer : c.world.creatures)
      if (peer.ai.active && peer.ai.target == int(a.ai.slot))
        commands->reset(peer);
  }
  void repairPeers(unsigned removed) {
    m::ExecutionServices services;
    services.action = [this](auto &a, unsigned kind) {
      commands->action(a, kind);
    };
    services.behavior = [this](auto &a, unsigned kind) {
      commands->bindOriginal(a, kind);
      commands->dispatch(a);
    };
    services.releaseEffect = [this](unsigned token) {
      releaseEffectToken(token);
    };
    services.peerEngagement = [](auto &a, unsigned) {
      if (a.ai.incoming)
        --a.ai.incoming;
    };
    for (auto &peer : c.world.creatures)
      if (peer.ai.active && peer.ai.slot != removed)
        m::repairCreatureReference(peer, c.execution.at(peer.ai.slot), c.world,
                                   int(removed), services);
  }
  m::StunState controlState(const m::AutonomousCreature &a) {
    m::StunState s;
    const auto &e = c.execution.at(a.ai.slot);
    s.type = a.ai.type;
    s.health = a.ai.health;
    s.mode = a.mode;
    s.behavior = a.ai.behavior;
    s.pending = a.ai.pending;
    s.action = a.ai.action;
    s.engaged = a.ai.engaged;
    s.incoming = a.ai.target >= 0
                     ? c.world.creatures.at(unsigned(a.ai.target)).ai.incoming
                     : 0;
    s.marker = a.ai.marker;
    s.readiness = a.ai.readiness;
    s.animationDirty = 0;
    s.animationKind = a.animationKind;
    s.configFlag = a.configFlags;
    s.form = a.form;
    s.flight = a.ai.flying;
    s.savedHeight = 0;
    s.blockDE3 = a.blockDE3;
    s.block962 = e.block962;
    s.block963 = e.block963;
    s.block71c = a.block71c;
    s.block723 = a.block723;
    s.timer = int(e.absorptionTimer);
    s.target = a.ai.target;
    s.position = a.ai.position;
    s.attachment = false;
    s.queueEffects = false;
    s.surface = false;
    return s;
  }
  void applyControl(m::AutonomousCreature &a, const m::StunResult &r) {
    const auto &s = r.state;
    auto &e = c.execution.at(a.ai.slot);
    if (a.ai.engaged && a.ai.target >= 0)
      c.world.creatures.at(unsigned(a.ai.target)).ai.incoming = s.incoming;
    a.ai.engaged = s.engaged;
    a.ai.pending = s.pending;
    a.ai.marker = s.marker;
    a.ai.readiness = s.readiness;
    a.mode = s.mode;
    e.absorptionTimer = unsigned(s.timer);
    a.blockDE3 = s.blockDE3;
    e.block962 = s.block962;
    e.block963 = s.block963;
    for (auto event : r.events) {
      if (event.kind == m::ControlEffect::behavior)
        commands->transition(a, unsigned(event.argument));
      else if (event.kind == m::ControlEffect::reset)
        commands->reset(a);
      else
        throw std::invalid_argument(
            "unsupported ordinary encounter control consequence");
    }
  }
  bool knockback(m::AutonomousCreature &a,
                 const m::AutonomousCreature &source) {
    m::KnockbackInput input;
    input.actor = controlState(a);
    input.motion = a.ai.motion;
    input.facing = c.actions.motion.at(a.ai.slot).direction;
    input.response = unsigned(m::relativeDirection(
        source.ai.position, a.ai.position, input.facing, c.world.dimensions));
    input.dimensions = c.world.dimensions;
    std::copy_n(m::originalRouteOffsets.begin(), 8, input.offsets.begin());
    cs::NativeCreatureGeometry g(c, p->native);
    auto r = m::admitKnockback(
        input, m::nextRandom(c.native.random),
        [&](auto q) { return g.legal(a, q); },
        [&](auto q) {
          return cs::immediateNativeRoute(c,p->native,a,q,a.routeMode);
        });
    return r.admitted;
  }

public:
  Combat(cs::Continuation &state, std::shared_ptr<const Profile> profile)
      : c(state), p(std::move(profile)), aux(getOrCreateAux(&state)) {
    checkBackend(c, isVeterancyBattle(p->bytes));
    need(c.world.creatures.size() == p->initial.world.creatures.size() &&
             c.world.creatures.size() <= (isRealmBattle(p->bytes) ? 32u : 16u),
         "encounter fixed actor pool");
    const bool realmBattle = isRealmBattle(p->bytes);
    const bool multiSpecies =
        isSpeciesSkirmish(p->bytes) || isRealmMapSkirmish(p->bytes) || realmBattle;
    for (const auto &a : c.world.creatures) {
      bool admitted = false;
      if (multiSpecies) {
        const auto &nt = p->native.types.at(a.ai.type);
        const bool isWizard = realmBattle && a.ai.type == 0 && a.ai.kind == 0;
        const bool isCreature = isSupportedSpecies(a.ai.type) && a.ai.kind == 1;
        admitted = (isWizard || isCreature) &&
                   int(a.width) == nt.width && int(a.height) == nt.height &&
                   int(a.movementKind) == nt.movementKind;
      } else {
        admitted = (a.ai.type == 17 && a.ai.kind == 1 && a.width == 2 && a.height == 2) ||
                   (isRosterBattle(p->bytes) && a.ai.type == 19 && a.ai.kind == 1 && a.width == 1 && a.height == 4) ||
                   (p->scenario == 10 && a.ai.type == 0 && a.ai.kind == 0 && a.width == 1 && a.height == 4);
      }
      need(admitted && !a.form &&
               (multiSpecies || (!a.mode && !a.ai.flying)) &&
               !c.execution.at(a.ai.slot).bonusMode124,
           "encounter ordinary actor domain");
    }
  }
  void health(m::AutonomousCreature &a, m::Entry entry, int amount,
              int source = -1, int sourceSlot = -1, bool notify = true) {
    need(commands != nullptr, "encounter operation context missing");
    m::Inputs input;
    input.baseMaximum =
        (p->scenario == 10 || isSpeciesSkirmish(p->bytes) || isRealmMapSkirmish(p->bytes))
            ? a.ai.maximumHealth
            : p->maximum;
    input.slot = a.ai.slot;
    input.owner = unsigned(a.ai.owner);
    input.selectedOwner = 0;
    input.attributionOwner = source;
    input.notify = notify;
    input.visibleMask = 0;
    for (unsigned i = 0; i < 8; ++i)
      if (a.ai.visible[i])
        input.visibleMask |= 1u << i;
    input.contributions = true;
    input.contributionIds = {0xffffffffu, 0xffffffffu};
    input.creditAvailable = {false, false};
    input.status = 0;
    input.blocked = a.block7c;
    // Iron Skin (spell 74, mitigation90 > 0) reduces incoming combat/spell damage
    // by SpellStrength% (default 66% from spells.cfg) when Stage S6 metadata is loaded.
    int effectiveAmount = amount;
    const bool isDamage = (entry == m::Entry::defendedDamage && amount > 0) ||
                          (entry == m::Entry::signedHealth && amount < 0);
    if (isDamage && sourceSlot >= 0 &&
        unsigned(sourceSlot) < c.world.creatures.size() &&
        c.native.wizards && c.native.wizards->economy.originalRules &&
        c.backend.size() > xpOffset(c, 0)) {
      const auto &srcActor = c.world.creatures[unsigned(sourceSlot)];
      if (isCombatCreature(srcActor.ai.type)) {
        const game::Handle srcHandle{srcActor.ai.slot, c.generations.at(srcActor.ai.slot)};
        unsigned rank = pe32CreatureRank(c, *p, srcHandle);
        if (rank == 0u &&
            (srcActor.ai.type >= p->pe32SpeciesRankThresholds.size() ||
             p->pe32SpeciesRankThresholds[srcActor.ai.type].lordXp == 0)) {
          if (const auto vet = veterancy(c, srcHandle))
            rank = std::min(vet->rank, 2u);
        }
        if (rank > 0u) {
          const int mag = std::abs(effectiveAmount);
          const int boosted = game::pe32ApplyCreatureRankBooster(
              mag, std::min(rank, 2u), p->pe32ManaSystemRules);
          effectiveAmount = effectiveAmount < 0 ? -boosted : boosted;
        }
      }
    }
    if (isDamage && isEnemyOwner(source) &&
        !(c.native.wizards && c.native.wizards->economy.originalRules) &&
        p->difficulty != game::CampaignDifficulty::apprentice) {
      const int dmgPct = game::difficultyModifiers(p->difficulty).enemyDamagePct;
      if (dmgPct != 100) {
        const int mag = std::abs(effectiveAmount);
        const int scaled = std::max(1, game::scaleByPercent(mag, dmgPct));
        effectiveAmount = effectiveAmount < 0 ? -scaled : scaled;
      }
    }
    if (isDamage) {
      const auto defMods = unitArtifactMods(a.ai.slot);
      // Chaos.exe 0x00514884: Amulet of Protection (+0x8c5) grants 100% damage invulnerability.
      if (defMods.damageImmune)
        return;
      const bool ironSkinActive =
          c.execution.at(a.ai.slot).mitigation90 > 0 &&
          c.native.wizards && !c.native.wizards->spellMeta.empty();
      const bool defenderGiant =
          defMods.incomingDamageDivisor >= 4 ||
          (a.ai.slot < c.maintenance.size() && c.maintenance[a.ai.slot].status81d > 0u);
      if (ironSkinActive || defenderGiant) {
        const int mag = std::abs(effectiveAmount);
        if (c.native.wizards && c.native.wizards->economy.originalRules) {
          // Exact 0x00514892..0x005148de ApplyDamage order: Iron Skin then Gauntlet (/4).
          const int pct = ironSkinActive
                              ? std::clamp(c.native.wizards->spellMeta[74].strength, 0, 100)
                              : 0;
          const auto mitigated =
              game::pe32ApplyDamageMitigation(mag, ironSkinActive, pct,
                                              defenderGiant,
                                              /*invulnerable=*/false);
          if (mitigated.finalDamage <= 0)
            return;
          effectiveAmount =
              effectiveAmount < 0 ? -mitigated.finalDamage : mitigated.finalDamage;
        } else {
          int reduced = mag;
          if (ironSkinActive) {
            const int pct = std::clamp(c.native.wizards->spellMeta[74].strength, 0, 95);
            reduced = std::max(1, (reduced * (100 - pct) + 50) / 100);
          }
          if (defenderGiant)
            reduced /= 4;
          if (reduced <= 0)
            return;
          effectiveAmount = effectiveAmount < 0 ? -reduced : reduced;
        }
      }
    }
    auto before = a.ai.health;
    auto r = m::apply(healthState(a), input, entry, effectiveAmount);
    store(a, r.state);
    // Interrupt pending cast windup if the casting wizard takes damage.
    if (a.ai.health < before && c.native.wizards) {
      auto &ws = *c.native.wizards;
      for (auto &ctrl : ws.controllers) {
        if (ctrl.actor == a.ai.slot && ctrl.pendingCast) {
          ctrl.pendingCast.reset();
          ++ws.interruptions;
          break;
        }
      }
    }
    if (before && !a.ai.health) {
      if (a.ai.slot < aux->actorArtifacts.size())
        aux->actorArtifacts[a.ai.slot].clear();
      restoreGlassesSightIfNeeded(a.ai.slot);
      bool triggerLucifer = false;
      unsigned luciferSrc = a.ai.slot;
      unsigned luciferOwner = unsigned(std::max(0, a.ai.owner));
      const m::Cell deathPos = a.ai.position;
      if (a.ai.slot < c.maintenance.size()) {
        auto &mt = c.maintenance[a.ai.slot];
        if (mt.status78c > 0u && mt.damageEffect.has_value() && c.native.wizards) {
          triggerLucifer = true;
          luciferSrc = *mt.damageEffect < c.world.creatures.size()
                           ? *mt.damageEffect
                           : a.ai.slot;
          luciferOwner =
              unsigned(std::max(0, c.world.creatures.at(luciferSrc).ai.owner));
          mt.status78c = 0u;
          mt.status790 = 0u;
          mt.damageEffect.reset();
        }
      }
      if (!triggerLucifer && p->native.corpseLifetime == 0u)
        recordCorpse(a);
      repairPeers(a.ai.slot);
      // Original mana economy (chaos.cfg [MANA_SYSTEM]): refund ManaGeneration%
      // of summon cost on combat creature death to its owner's living wizard.
      // Exclude self-banish/Unsummon (source == owner && sourceSlot < 0) which
      // already pays its own proportional HP refund (0x0048c589).
      if (isCombatCreature(a.ai.type) && c.native.wizards &&
          c.native.wizards->economy.originalRules &&
          !(source == a.ai.owner && sourceSlot < 0)) {
        auto &ws = *c.native.wizards;
        const unsigned cost =
            a.ai.type < ws.admission.spells.size() ? ws.admission.spells[a.ai.type].cost : 0u;
        const unsigned refundFixed = unsigned(std::max(
            0, game::pe32DeathManaRefundFp8(int(cost), p->pe32ManaSystemRules)));
        for (const auto &ctrl : ws.controllers) {
          const auto &wiz = c.world.creatures.at(ctrl.actor);
          if (wiz.ai.active && wiz.ai.health && wiz.ai.owner == a.ai.owner) {
            if (refundFixed > 0) {
              auto &res = ws.admission.resource.at(ctrl.actor);
              const unsigned maxMana = ctrl.maximumMana * 256u;
              const unsigned added = std::min(maxMana - std::min(res, maxMana), refundFixed);
              res = std::min(maxMana, res + refundFixed);
              ws.economy.manaRefundedFixed += added;
              ++ws.economy.creatureDeathsRefunded;
            }
            if (ws.economy.healthReductionPercent > 0 && a.ai.maximumHealth > 0) {
              const int loss = int((a.ai.maximumHealth * ws.economy.healthReductionPercent) / 100u);
              if (loss > 0)
                health(c.world.creatures.at(ctrl.actor), m::Entry::signedHealth, -loss, -1, -1, false);
            }
            break;
          }
        }
      }
      if (triggerLucifer && c.native.wizards) {
        const auto &ws = *c.native.wizards;
        const int dmg = (ws.spellMeta.size() > 79u && ws.spellMeta[79].damage > 0)
                            ? ws.spellMeta[79].damage
                            : 50;
        const unsigned rad = (ws.spellMeta.size() > 79u && ws.spellMeta[79].radius > 0)
                                 ? std::max(3u, ws.spellMeta[79].radius)
                                 : 3u;
        triggerSpellAreaBlast(
            c,
            [this](m::AutonomousCreature &victim, int d, int own, unsigned src) {
              health(victim, m::Entry::defendedDamage, d, own, int(src), true);
            },
            luciferSrc, luciferOwner, deathPos, rad, dmg,
            /*affectAllies=*/false, /*affectWizards=*/true, /*applyBurn=*/true);
        remove(a);
      }
    }
    if (a.ai.health < before && isDamage && !reflecting && sourceSlot >= 0 &&
        unsigned(sourceSlot) < c.world.creatures.size() &&
        unsigned(sourceSlot) != a.ai.slot) {
      const auto defMods = unitArtifactMods(a.ai.slot);
      if (defMods.reflectedDamage > 0) {
        auto &attacker = c.world.creatures[unsigned(sourceSlot)];
        if (attacker.ai.active && attacker.ai.health) {
          reflecting = true;
          health(attacker, m::Entry::defendedDamage, defMods.reflectedDamage,
                 a.ai.owner, int(a.ai.slot), false);
          reflecting = false;
        }
      }
    }
    count(1, before >= a.ai.health ? before - a.ai.health : 0);
    for (auto event : r.events) {
      if (event.kind == m::Effect::feedback && isCombatCreature(a.ai.type) &&
          c.native.ownerPlanner && c.native.ownerPlanner->grouped &&
          c.native.ownerPlanner->grouped->replanning &&
          c.native.ownerPlanner->grouped->replanning->eventInputs) {
        // Ordinary empty-mana/rank0 feedback. Lethal cleanup has already
        // zeroed health and emits quantity0; do not credit pre-cleanup HP.
        const auto credited = m::contributionAccount(
            p->taskCredit, a.ai.type, 0, int(event.a), 0, 0, 0);
        if (amount < 0 || entry != m::Entry::signedHealth)
          cs::creditNativeOwnerDamage(c, a.ai.slot, sourceSlot, credited);
        else {
          auto &planner = *c.native.ownerPlanner;
          auto &previous = planner.grouped->replanning->previous;
          if (previous && planner.actor == a.ai.slot)
            m::addOwnerTaskReward(*previous, credited);
        }
      }
      if (event.kind == m::Effect::behavior) {
        count(4);
        a.ai.marker = 0;
        c.native.search.at(a.ai.slot) = {};
        if (a.ai.active)
          commands->transition(a, event.a);
      } else if (event.kind == m::Effect::pain)
        count(5);
    }
  }
  void typedDamage(m::AutonomousCreature &target, int amount, DamageKind kind,
                   int sourceOwner = -1, int sourceSlot = -1,
                   bool notify = true) {
    if (!target.ai.active || !target.ai.health)
      return;
    const auto &nt = p->native.types.at(target.ai.type);
    const auto defMods = unitArtifactMods(target.ai.slot);
    if (defMods.damageImmune)
      return; // Amulet of Protection (+0x8c5) blocks all damage & gaze.
    const unsigned targetBaseCombat = m::isWizardKind(target.ai.kind)
                                          ? p->wizardBaseCombatRating(target.ai.slot)
                                          : 0u;
    const bool magicImmune =
        defMods.magicImmune ||
        (target.ai.slot < c.maintenance.size() &&
         target.ai.slot < c.execution.size() &&
         c.maintenance[target.ai.slot].status821 > 0u &&
         c.execution[target.ai.slot].valueScale8ed == targetBaseCombat);
    if (kind == DamageKind::gaze) {
      if (nt.isUndead || magicImmune)
        return;
      const unsigned resist = std::min(90u, nt.magicResist);
      const unsigned duration = std::max(10u, (30u * (100u - resist)) / 100u);
      count(0);
      stun(target, duration, 0);
      return;
    }
    if (amount <= 0)
      return;
    if (kind == DamageKind::fire) {
      if ((nt.burnTime == 0 && nt.burnDamage == 0) || defMods.fireImmune ||
          target.protection8c9 > 0u)
        return; // Phoenix, Wraith, and Salamander's Skin (+0x8c9) are fire-immune.
      count(0);
      health(target, m::Entry::defendedDamage, amount, sourceOwner, sourceSlot,
             notify);
      if (target.ai.active && target.ai.health && nt.burnTime > 0) {
        // Exact PE32 on-fire timer (+0x744/+0x748/+0x74c), which counts down to 0
        // in maintenance (never status78c, which is Lucifer's Farewell).
        auto &mt = c.maintenance.at(target.ai.slot);
        mt.status744 = std::max(mt.status744, nt.burnTime);
        mt.status748 = 0u;
        mt.status74c = unsigned(std::max(0, sourceOwner));
      }
      return;
    }
    if (kind == DamageKind::poison) {
      if (nt.isUndead)
        return; // Undead are immune to poison.
      count(0);
      health(target, m::Entry::defendedDamage, amount, sourceOwner, sourceSlot,
             notify);
      return;
    }
    if (kind == DamageKind::magic) {
      if (magicImmune)
        return; // Hex Pendant (+0x821 -> IsMagicImmune 0x004937b0).
      int kept = amount;
      if (!(c.native.wizards && c.native.wizards->economy.originalRules)) {
        const unsigned resist =
            std::min(95u, nt.magicResist + unsigned(std::max(0, defMods.bonusMagicResist)));
        kept = resist ? std::max(1, (amount * int(100u - resist)) / 100) : amount;
      }
      count(0);
      health(target, m::Entry::defendedDamage, kept, sourceOwner, sourceSlot,
             notify);
      return;
    }
    if (kind == DamageKind::physical) {
      const bool targetIsPhysical = nt.isPhysical;
      const bool sourceIsPhysical =
          sourceSlot >= 0 && unsigned(sourceSlot) < c.world.creatures.size() &&
          c.world.creatures[unsigned(sourceSlot)].ai.type < p->native.types.size() &&
          p->native.types[c.world.creatures[unsigned(sourceSlot)].ai.type].isPhysical;
      if (!targetIsPhysical && sourceIsPhysical) {
        // Non-physical targets (Skeleton, Black Dog, Eye) resist mundane physical missiles.
        return;
      }
      count(0);
      health(target, m::Entry::defendedDamage, amount, sourceOwner, sourceSlot,
             notify);
      return;
    }
    // DamageKind::fall
    health(target, m::Entry::defendedDamage, amount, sourceOwner, sourceSlot,
           notify);
  }
  void stun(m::AutonomousCreature &a, unsigned duration, unsigned mode) {
    need(mode == 0, "encounter only ordinary stun");
    auto r = m::beginStun(controlState(a), int(duration), mode);
    bool admitted = std::any_of(r.events.begin(), r.events.end(), [](auto e) {
      return e.kind == m::ControlEffect::behavior && e.argument == 8;
    });
    applyControl(a, r);
    if (admitted) {
      count(2);
      if (c.native.wizards) {
        auto &ws = *c.native.wizards;
        for (auto &ctrl : ws.controllers) {
          if (ctrl.actor == a.ai.slot && ctrl.pendingCast) {
            ctrl.pendingCast.reset();
            ++ws.interruptions;
            break;
          }
        }
      }
    }
  }
  void hit(m::AutonomousCreature &a) {
    need(a.ai.target >= 0, "encounter hit target");
    auto &b = c.world.creatures.at(unsigned(a.ai.target));
    auto parameters = p->melee;
    if (p->scenario == 10 || isSpeciesSkirmish(p->bytes) || isRealmMapSkirmish(p->bytes)) {
      parameters.base = a.ai.hth.at(b.ai.type);
      parameters.stunThreshold = p->stun.at(a.ai.type).at(b.ai.type);
    }
    auto &e = c.execution.at(a.ai.slot);
    need(!a.block7c && !b.block7c, "encounter no evasion domain");
    // Attacking breaks cast Invisibility (spell 85), preserving Wraith innate stealth.
    if (a.specialVision > 0 && a.ai.type != 13)
      a.specialVision = 0;
    const auto &targetNt = p->native.types.at(b.ai.type);
    parameters.charge = e.previousMove != 0;
    parameters.chargeScalar = int(e.previousMoveVariant);
    e.previousMove = 0;
    parameters.power = int(e.valueScale8ed);
    if (a.ai.type == 20 && targetNt.isUndead)
      parameters.power += 50; // Champion of Law holy smite bonus vs Undead.
    const bool usePe32Rules = c.native.wizards && c.native.wizards->economy.originalRules;
    parameters.height = a.ai.position.z - b.ai.position.z;
    const unsigned relDir = unsigned(m::relativeDirection(
        a.ai.position, b.ai.position, c.actions.motion.at(b.ai.slot).direction,
        c.world.dimensions)) & 7u;
    if (usePe32Rules) {
      // Exact [COMBAT_MODIFIERS] fixed-point 1/256th values from Chaos.exe (0x004e576e..0x0050c5f0).
      parameters.heightBonus = p->pe32CombatModifiers.relativeHeightFp;
      parameters.chargeBonus = p->pe32CombatModifiers.impetusFp;
      parameters.responseModifier = p->pe32CombatModifiers.relativeFacingFp[relDir];
      parameters.attackerPhysical = a.ai.flying != 0;
      parameters.targetPhysical = b.ai.flying != 0;
    } else {
      parameters.heightBonus = 25;
      parameters.chargeBonus = 62;
      constexpr int response[8] = {0, 0, 25, 50, 75, 50, 25, 0};
      parameters.responseModifier = response[relDir];
      parameters.attackerPhysical = a.ai.physical != 0;
      parameters.targetPhysical = b.ai.physical != 0;
    }
    parameters.targetResponse = c.execution.at(b.ai.slot).routeRenewal != 0 ||
                                c.maintenance.at(b.ai.slot).recent6b0 != 0;
    parameters.bloodLust = a.ai.bloodLust;
    m::MeleeDispatch dispatch;
    dispatch.event = [&](const auto &event) {
      if (event.kind == m::MeleeEffect::damage) {
        count(0);
        int meleeDmg = event.value;
        if (meleeDmg > 0) {
          const auto atkMods = unitArtifactMods(a.ai.slot);
          if (atkMods.meleeDamagePct != 100) {
            meleeDmg = std::max(1, game::scaleByPercent(meleeDmg, atkMods.meleeDamagePct));
          } else if (a.ai.slot < c.maintenance.size() &&
                     c.maintenance[a.ai.slot].status81d > 0u) {
            meleeDmg = game::pe32ApplyArtifactOutgoingMelee(meleeDmg, true);
          }
        }
        health(b, m::Entry::defendedDamage, meleeDmg, a.ai.owner, int(a.ai.slot));
        // Vampire (12) life drain: exact PE32 0x0050c75c heals +2 HP against non-flying targets.
        if (a.ai.type == 12 && event.value > 0 && a.ai.active && a.ai.health &&
            a.ai.health < a.ai.maximumHealth) {
          if (usePe32Rules) {
            if (!b.ai.flying)
              health(a, m::Entry::signedHealth, 2, a.ai.owner, int(a.ai.slot), false);
          } else if (!targetNt.isUndead) {
            health(a, m::Entry::signedHealth, std::max(1, event.value / 2),
                   a.ai.owner, int(a.ai.slot), false);
          }
        }
        // Basilisk (16) venom poison: exact PE32 0x0050c6d5 accumulates hit into status8d5
        // and schedules next tick using [POISON_POINTS] PoisonDelay (4 ticks).
        if (a.ai.type == 16 && !targetNt.isUndead && b.ai.active && b.ai.health) {
          auto &bm = c.maintenance.at(b.ai.slot);
          bm.status8d5 += usePe32Rules ? unsigned(std::max(1, event.value)) : 6u;
          bm.status8d9 =
              c.native.tick + unsigned(std::max<std::int32_t>(1, p->pe32StatusTick.poisonDelay));
          bm.status8dd = unsigned(a.ai.owner);
        }
      } else if (event.kind == m::MeleeEffect::hostileCredit &&
                 isVeterancyBattle(p->bytes) && isCombatCreature(a.ai.type) &&
                 a.ai.health && a.ai.owner != b.ai.owner && event.value > 0) {
        // 515ef6 passes the requested amount, even on overkill. Spell damage
        // and AI task valuation never enter this melee callback.
        const game::Handle atkHandle{a.ai.slot, c.generations.at(a.ai.slot)};
        const unsigned oldRank = pe32CreatureRank(c, *p, atkHandle);
        const auto at = xpOffset(c, a.ai.slot) + 4;
        const auto xp = get(c.backend, at);
        need(unsigned(event.value) <= UINT32_MAX - xp, "encounter experience overflow");
        put(c.backend, at, xp + unsigned(event.value));
        const unsigned newRank = pe32CreatureRank(c, *p, atkHandle);
        if (newRank > oldRank)
          applyPe32CreatureRankPromotion(c, *p, a.ai.slot, oldRank, newRank);
      } else if (event.kind == m::MeleeEffect::stunHandled) {
        applyControl(b, m::knockbackResponse(controlState(b)));
        count(3);
      } else if (event.kind == m::MeleeEffect::stunFallback)
        stun(b, unsigned(event.value), 0);
      else if (event.kind == m::MeleeEffect::attackSound)
        count(5);
    };
    dispatch.tryStun = [&](int) { return knockback(b, a); };
    m::resolveMelee(
        parameters, [&] { return m::nextRandom(c.native.random); }, dispatch);
  }
  unsigned effectiveRangedSpell(const m::AutonomousCreature &a) const {
    const auto &nt = p->native.types.at(a.ai.type);
    if (nt.rangedSpell >= 93u && nt.rangedSpell <= 100u)
      return nt.rangedSpell;
    if (a.ai.slot < c.maintenance.size() &&
        c.maintenance[a.ai.slot].status8c5 > 0u && a.rangedDistance > 0)
      return 98u; // SPELL_78 Scythian Bow -> SPELL_98 Magic Arrow
    return 0u;
  }
  int bestRangedOpponentSlot(const m::AutonomousCreature &a,
                             unsigned spell) const {
    const int maxDist = a.rangedDistance;
    int bestSlot = -1;
    int bestDist = 1 << 30;
    for (const auto &b : c.world.creatures) {
      if (!b.ai.active || !b.ai.health || b.ai.slot == a.ai.slot)
        continue;
      if (c.world.relation.at(unsigned(a.ai.owner)).at(unsigned(b.ai.owner)) != 0)
        continue;
      if (!b.ai.visible.at(unsigned(a.ai.owner)))
        continue;
      const int dist = m::creatureDistance(a.ai.position, b.ai.position,
                                           c.world.dimensions);
      if (dist > maxDist * 2 || dist >= bestDist)
        continue;
      if (!hasClearProjectileShot(c, *p, a.ai.slot, b.ai.slot, spell))
        continue;
      bestDist = dist;
      bestSlot = int(b.ai.slot);
    }
    return bestSlot;
  }
  bool findRangedOpponent(m::AutonomousCreature &a) {
    const unsigned spell = effectiveRangedSpell(a);
    if (!spell || !canPe32ActorFireRanged(c, *p, a.ai.slot))
      return false;
    const int bestSlot = bestRangedOpponentSlot(a, spell);
    if (bestSlot < 0)
      return false;
    a.ai.target = bestSlot;
    return true;
  }
  bool rangedInRange(const m::AutonomousCreature &a,
                     const m::AutonomousCreature &target, unsigned rangeFine) {
    const unsigned spell = effectiveRangedSpell(a);
    if (!spell || !target.ai.active || !target.ai.health)
      return false;
    const int dist = m::creatureDistance(a.ai.position, target.ai.position,
                                         c.world.dimensions);
    if (unsigned(dist) * 16u > rangeFine)
      return false;
    return hasClearProjectileShot(c, *p, a.ai.slot, target.ai.slot, spell);
  }
  bool tryKiteStep(m::AutonomousCreature &a, m::Cell threat) {
    cs::NativeCreatureGeometry g(c, p->native);
    const auto d = c.world.dimensions;
    const int curDist = m::creatureDistance(a.ai.position, threat, d);
    bool found = false;
    int bestDist = curDist;
    m::Cell bestCell = a.ai.position;
    for (int dy = -1; dy <= 1; ++dy) {
      for (int dx = -1; dx <= 1; ++dx) {
        if (dx == 0 && dy == 0)
          continue;
        const int nx = a.ai.position.x + dx;
        const int ny = a.ai.position.y + dy;
        if (nx < 1 || nx >= d.x - int(a.width) || ny < 1 ||
            ny >= d.y - int(a.width))
          continue;
        const m::Cell q{nx, ny, a.ai.position.z};
        if (!g.legal(a, q) || (!a.flag104 && !g.ground(a, q)))
          continue;
        const int nd = m::creatureDistance(q, threat, d);
        if (nd > bestDist) {
          bestDist = nd;
          bestCell = q;
          found = true;
        }
      }
    }
    if (!found)
      return false;
    a.chosenDestination = bestCell;
    return true;
  }
  void fireCreatureProjectile(m::AutonomousCreature &a,
                              std::optional<unsigned> overrideTarget = std::nullopt) {
    const auto &nt = p->native.types.at(a.ai.type);
    const unsigned spell = effectiveRangedSpell(a);
    if (spell < 93u || spell > 100u)
      return;
    const bool scythianBowShot = (nt.rangedSpell == 0u && spell == 98u);
    const auto dims = c.world.dimensions;
    const unsigned dir = c.actions.motion.at(a.ai.slot).direction & 7u;
    const auto offset = nt.muzzleOffsets.at(dir);
    auto clampFine = [](int v, int limit) -> unsigned {
      return unsigned(std::clamp(v, 0, std::max(0, limit - 1)));
    };
    const unsigned sx = clampFine(a.finePosition.x + a.aimXY + offset.x, dims.x * 32);
    const unsigned sy = clampFine(a.finePosition.y + a.aimXY + offset.y, dims.y * 32);
    const unsigned sz = clampFine(a.finePosition.z + a.aimZ + offset.z, dims.z * 16);
    unsigned tx = sx, ty = sy, tz = sz;
    unsigned targetSlot = UINT32_MAX;
    int damage = 6;
    DamageKind kind = DamageKind::physical;
    const int chosenTarget =
        overrideTarget ? int(*overrideTarget) : a.ai.target;
    if (chosenTarget >= 0 && unsigned(chosenTarget) < c.world.creatures.size() &&
        c.world.creatures[unsigned(chosenTarget)].ai.active &&
        c.world.creatures[unsigned(chosenTarget)].ai.health) {
      const auto &b = c.world.creatures[unsigned(chosenTarget)];
      targetSlot = b.ai.slot;
      tx = clampFine(b.finePosition.x + b.aimXY, dims.x * 32);
      ty = clampFine(b.finePosition.y + b.aimXY, dims.y * 32);
      tz = clampFine(b.finePosition.z + b.aimZ, dims.z * 16);
      const int rawLrc = nt.lrc.at(b.ai.type);
      const bool targetUndead = p->native.types.at(b.ai.type).isUndead;
      if (spell == 97u) {
        damage = 0;
        kind = DamageKind::gaze;
      } else if (spell == 98u) {
        if (scythianBowShot) {
          const int bowBase = (c.native.wizards &&
                               c.native.wizards->spellMeta.size() > 78u &&
                               c.native.wizards->spellMeta[78].damage > 0)
                                  ? c.native.wizards->spellMeta[78].damage
                                  : 9;
          damage = bowBase + (targetUndead ? 15 : 0);
        } else {
          damage = (rawLrc >= 1000 || rawLrc <= 0 ? 20 : rawLrc) +
                   (targetUndead ? 15 : 0);
        }
        kind = DamageKind::magic;
      } else if (spell == 99u) {
        damage = rawLrc > 0 ? rawLrc : 20;
        kind = DamageKind::fire;
      } else if (spell == 100u) {
        damage = rawLrc > 0 ? rawLrc : 20;
        kind = DamageKind::magic;
      } else {
        damage = rawLrc > 0 ? rawLrc : 6;
        kind = DamageKind::physical;
      }
      // Exact 0x00515d05..0x00515dc0 LRC roll & ground-vs-flying /3 (rank booster applied in health()).
      if (kind != DamageKind::gaze && damage > 0 && c.native.wizards &&
          c.native.wizards->economy.originalRules) {
        game::Pe32RangedDamageInput rIn;
        rIn.baseLrc = damage;
        rIn.attackerFlying = a.ai.flying != 0;
        rIn.defenderFlying = b.ai.flying != 0;
        rIn.attackerRank = 0u;
        damage = game::pe32ComputeRangedDamageFromPrng(
            rIn, m::nextRandom(c.native.random), p->pe32ManaSystemRules);
      }
    } else if (a.ai.action == 9) {
      const auto &aim = c.execution.at(a.ai.slot).castAim;
      tx = clampFine(aim.x, dims.x * 32);
      ty = clampFine(aim.y, dims.y * 32);
      tz = clampFine(aim.z, dims.z * 16);
      if (spell == 99u) {
        damage = 20;
        kind = DamageKind::fire;
      } else if (spell == 98u || spell == 100u) {
        damage = scythianBowShot ? 9 : 20;
        kind = DamageKind::magic;
      }
    } else {
      return;
    }
    if (sx == tx && sy == ty && sz == tz)
      return;
    const std::size_t startIdx =
        (std::size_t(sz >> 4) * std::size_t(dims.y) + std::size_t(sy >> 5)) *
            std::size_t(dims.x) +
        std::size_t(sx >> 5);
    if (c.native.cells.at(startIdx).flags & 0x4000u)
      return;
    cs::NativeCreatureProjectile *slotPtr = nullptr;
    for (auto &pr : c.native.projectiles) {
      if (!pr.active) {
        slotPtr = &pr;
        break;
      }
    }
    if (!slotPtr) {
      if (c.native.projectiles.size() >= 64)
        return;
      c.native.projectiles.emplace_back();
      slotPtr = &c.native.projectiles.back();
    }
    const unsigned nextGen = slotPtr->generation + 1u;
    *slotPtr = {};
    slotPtr->active = true;
    slotPtr->generation = nextGen ? nextGen : 1u;
    slotPtr->spell = spell;
    slotPtr->attacker = a.ai.slot;
    slotPtr->target = targetSlot;
    slotPtr->owner = a.ai.owner;
    slotPtr->damage = damage;
    slotPtr->damageKind = unsigned(kind);
    slotPtr->remaining = 48u;

    const unsigned speed =
        (c.native.wizards && spell < c.native.wizards->spells.size() &&
         c.native.wizards->spells[spell].speed > 0)
            ? unsigned(std::clamp(c.native.wizards->spells[spell].speed, 4, 64))
            : (spell == 94u ? 16u : 28u);
    unsigned rangeTiles = unsigned(game::pe32DefaultCreatureProjectileRangeTiles(spell));
    if (c.native.wizards && spell < c.native.wizards->spells.size() &&
        c.native.wizards->spells[spell].range > 0) {
      rangeTiles = unsigned(c.native.wizards->spells[spell].range);
    } else if (a.rangedDistance > 0) {
      rangeTiles = unsigned(a.rangedDistance);
    }

    std::array<std::uint32_t, 63> input{};
    input[0] = sx;
    input[1] = sy;
    input[2] = sz;
    input[3] = tx;
    input[4] = ty;
    input[5] = tz;
    input[6] = a.ai.slot;
    input[7] = targetSlot;
    input[8] = 73; // Type-3 projectile collision kind in transitionEffectCreatureCatalog.
    input[9] = speed;
    initializeCreatureProjectile(c, *p, spell, rangeTiles, input,
                                 slotPtr->placement,
                                 slotPtr->movement.movement);
    count(5);
  }
  void advanceScythianBow() {
    for (auto &a : c.world.creatures) {
      if (!a.ai.active || !a.ai.health || a.block7c || a.block723)
        continue;
      const auto &nt = p->native.types.at(a.ai.type);
      if (nt.rangedSpell != 0u || a.rangedDistance <= 0)
        continue;
      if (a.ai.slot >= c.maintenance.size() ||
          c.maintenance[a.ai.slot].status8c5 == 0u)
        continue;
      if (!canPe32ActorFireRanged(c, *p, a.ai.slot))
        continue;
      const int targetSlot = bestRangedOpponentSlot(a, 98u);
      if (targetSlot < 0)
        continue;
      fireCreatureProjectile(a, unsigned(targetSlot));
      c.execution.at(a.ai.slot).rangedDeadline =
          c.native.tick + std::max(12u, p->native.recovery);
    }
  }
  void advanceCreatureProjectiles() {
    if (std::none_of(c.native.projectiles.begin(), c.native.projectiles.end(),
                     [](const auto &pr) { return pr.active; }))
      return;
    const unsigned cap = unsigned(c.native.projectiles.size());
    SparseType3ProjectilePool pool(c, cap);
    for (unsigned i = 0; i < cap; ++i) {
      if (!c.native.projectiles[i].active)
        continue;
      const auto &saved = c.native.projectiles[i].placement;
      if (saved.cell >= c.native.cells.size() ||
          (c.native.cells[saved.cell].flags & 0x4000u)) {
        c.native.projectiles[i].active = false;
        continue;
      }
      pool.addSlot(i, saved, c);
    }
    for (unsigned i = 0; i < cap; ++i) {
      auto &pr = c.native.projectiles[i];
      if (!pr.active)
        continue;
      const auto code = pool.step(i, pr.movement, c, *p);
      pr.placement = pool.records()[i];
      if (pr.remaining)
        --pr.remaining;
      // Check hit against active destructible world objects at projectile cell.
      bool hitObject = false;
      if (!c.native.worldObjects.empty()) {
        const m::Cell pCell{int(pr.placement.position[0]),
                            int(pr.placement.position[1]),
                            int(pr.placement.position[2])};
        for (const auto &obj : c.native.worldObjects) {
          if (obj.active && obj.category == cs::NativeWorldObjectKind::destructible &&
              obj.position == pCell) {
            damageWorldObject(c, obj.id, unsigned(std::max(1, pr.damage)));
            pr.active = false;
            hitObject = true;
            break;
          }
        }
      }
      if (hitObject)
        continue;
      if (code == 0) {
        const unsigned hitSlot = pr.placement.parameters[7];
        if (hitSlot < c.world.creatures.size() && hitSlot != pr.attacker) {
          auto &target = c.world.creatures[hitSlot];
          typedDamage(target, pr.damage, static_cast<DamageKind>(pr.damageKind),
                      pr.owner, int(pr.attacker), true);
          // Exact 0x00515ef6 AddCreatureExperience(attacker, hit) on ranged damage to non-allies.
          if (pr.damage > 0 && isVeterancyBattle(p->bytes) &&
              pr.attacker < c.world.creatures.size() &&
              c.backend.size() >= xpOffset(c, unsigned(c.world.creatures.size()))) {
            const auto &atk = c.world.creatures[pr.attacker];
            if (atk.ai.active && atk.ai.health && isCombatCreature(atk.ai.type) &&
                atk.ai.owner != target.ai.owner &&
                c.world.relation.at(unsigned(atk.ai.owner)).at(unsigned(target.ai.owner)) == 0) {
              const game::Handle atkHandle{atk.ai.slot, c.generations.at(atk.ai.slot)};
              const unsigned oldRank = pe32CreatureRank(c, *p, atkHandle);
              const auto at = xpOffset(c, atk.ai.slot) + 4;
              const auto xp = get(c.backend, at);
              if (unsigned(pr.damage) <= UINT32_MAX - xp)
                put(c.backend, at, xp + unsigned(pr.damage));
              const unsigned newRank = pe32CreatureRank(c, *p, atkHandle);
              if (newRank > oldRank)
                applyPe32CreatureRankPromotion(c, *p, atk.ai.slot, oldRank, newRank);
            }
          }
          if (target.ai.active && target.ai.health) {
            target.ai.recent = pr.attacker + 1u;
            target.ai.age = 100;
            // Exact 0x005194e6 ResponsetoLRC_Matrix reaction for idle non-wizard targets.
            if (c.native.wizards && c.native.wizards->economy.originalRules &&
                commands != nullptr && !m::isWizardKind(target.ai.kind) &&
                !target.ai.motion && !target.ai.engaged && target.ai.behavior == 0 &&
                !target.block7c && !target.block723 && !target.block71c &&
                pr.attacker < c.world.creatures.size()) {
              const auto &atk = c.world.creatures[pr.attacker];
              const auto spIt = p->dynamicSpecies.find(target.ai.type);
              if (spIt != p->dynamicSpecies.end() && atk.ai.active && atk.ai.health &&
                  atk.ai.type < spIt->second.lrcResponse.size()) {
                const int respVal = spIt->second.lrcResponse[atk.ai.type];
                const bool canEngage = !atk.ai.flying || target.flag104 != 0 || target.ai.ranged != 0;
                const auto mode = game::pe32AiLrcResponseMode(
                    respVal, target.ai.health, target.ai.maximumHealth, canEngage);
                if (mode == game::Pe32LrcResponseMode::engage) {
                  commands->target(target, int(pr.attacker));
                } else if (mode == game::Pe32LrcResponseMode::flee &&
                           tryKiteStep(target, atk.ai.position)) {
                  commands->move(target, target.chosenDestination);
                }
              }
            }
          }
        }
        pr.active = false;
      } else if (code == 1 || code == 2 || code == 4 || pr.remaining == 0) {
        pr.active = false;
      }
    }
  }
  void grantOwnerMana(int owner, unsigned manaAmount, unsigned spellGrant) {
    if (!c.native.wizards)
      return;
    auto &ws = *c.native.wizards;
    for (auto &ctrl : ws.controllers) {
      const auto &wiz = c.world.creatures.at(ctrl.actor);
      if (wiz.ai.active && wiz.ai.health && wiz.ai.owner == owner) {
        if (manaAmount > 0) {
          auto &res = ws.admission.resource.at(ctrl.actor);
          const unsigned cap = ctrl.maximumMana * 256u;
          res = std::min(cap, res + manaAmount * 256u);
        }
        if (spellGrant > 0 && spellGrant < 104)
          ctrl.learned[spellGrant] = true;
        return;
      }
    }
  }
  bool addToInventory(m::AutonomousCreature &a, unsigned kind,
                      unsigned magnitude, unsigned charges = 1u) {
    if (charges == 0u)
      return true;
    for (auto &slot : a.inventory) {
      if (slot.available && slot.kind == kind && slot.magnitude == magnitude) {
        slot.count += charges;
        return true;
      }
    }
    if (a.inventoryCount >= a.inventory.size())
      return false;
    for (auto &slot : a.inventory) {
      if (!slot.available) {
        slot.kind = kind;
        slot.magnitude = magnitude;
        slot.count = charges;
        slot.available = 1;
        ++a.inventoryCount;
        return true;
      }
    }
    return false;
  }
  bool consumeLockedChestKey(m::AutonomousCreature &a) {
    for (auto &slot : a.inventory) {
      if (slot.available && slot.count > 0u &&
          game::pe32UnlocksLockedChest(slot.kind)) {
        --slot.count;
        if (slot.count == 0u) {
          slot.available = 0u;
          slot.kind = 0u;
          slot.magnitude = 0u;
          if (a.inventoryCount > 0u)
            --a.inventoryCount;
        }
        return true;
      }
    }
    return false;
  }
  void grantWeightedChestLoot(m::AutonomousCreature &a) {
    unsigned totalWeight = 0u;
    std::vector<const game::ArtifactRuleSpec *> pool;
    for (const auto &spec : p->artifactCatalog.artifacts) {
      if (spec.weighting <= 0)
        continue;
      if (spec.dispatchKind == game::Pe32ObjectDispatchKind::noOp ||
          spec.dispatchKind == game::Pe32ObjectDispatchKind::errorBuzzer ||
          spec.dispatchKind == game::Pe32ObjectDispatchKind::chest)
        continue;
      totalWeight += unsigned(spec.weighting);
      pool.push_back(&spec);
    }
    if (totalWeight == 0u || pool.empty()) {
      grantOwnerMana(a.ai.owner, 25u, 0u);
      return;
    }
    const unsigned rngWord =
        c.native.wizards ? m::nextRandom(c.native.wizards->random)
                         : m::nextRandom(c.native.random);
    unsigned pick = rngWord % totalWeight;
    const game::ArtifactRuleSpec *chosen = pool.front();
    for (const auto *spec : pool) {
      const unsigned w = unsigned(spec->weighting);
      if (pick < w) {
        chosen = spec;
        break;
      }
      pick -= w;
    }
    if (chosen->dispatchKind == game::Pe32ObjectDispatchKind::food) {
      const unsigned healAmt =
          chosen->healthRestore > 0 ? unsigned(chosen->healthRestore) : 40u;
      if (a.ai.health < a.ai.maximumHealth)
        health(a, m::Entry::signedHealth, int(healAmt), a.ai.owner,
               int(a.ai.slot), false);
      else
        addToInventory(a, chosen->objectId, healAmt, 1u);
      grantOwnerMana(a.ai.owner, 15u, 0u);
    } else if (chosen->dispatchKind == game::Pe32ObjectDispatchKind::manaSprite) {
      grantOwnerMana(a.ai.owner,
                     chosen->manaRestore > 0 ? unsigned(chosen->manaRestore) : 30u,
                     0u);
    } else {
      addToInventory(a, chosen->objectId, 1u, std::max(1u, chosen->initialCharges));
      grantOwnerMana(a.ai.owner, 15u, 0u);
    }
  }
  void spawnTalismanFireballVisual(const m::AutonomousCreature &caster,
                                   const m::AutonomousCreature &target) {
    if (!c.native.wizards || caster.ai.position == target.ai.position)
      return;
    const auto dims = c.world.dimensions;
    auto clampFine = [](int v, int limit) -> unsigned {
      return unsigned(std::clamp(v, 0, std::max(0, limit - 1)));
    };
    const unsigned sx = clampFine(caster.finePosition.x + caster.aimXY, dims.x * 32);
    const unsigned sy = clampFine(caster.finePosition.y + caster.aimXY, dims.y * 32);
    const unsigned sz = clampFine(caster.finePosition.z + caster.aimZ, dims.z * 16);
    const unsigned tx = clampFine(target.finePosition.x + target.aimXY, dims.x * 32);
    const unsigned ty = clampFine(target.finePosition.y + target.aimXY, dims.y * 32);
    const unsigned tz = clampFine(target.finePosition.z + target.aimZ, dims.z * 16);
    if (sx == tx && sy == ty && sz == tz)
      return;
    const std::size_t startIdx =
        (std::size_t(sz >> 4) * std::size_t(dims.y) + std::size_t(sy >> 5)) *
            std::size_t(dims.x) +
        std::size_t(sx >> 5);
    if (startIdx >= c.native.cells.size() || (c.native.cells[startIdx].flags & 0x4000u))
      return;
    auto &ws = *c.native.wizards;
    for (auto &e : ws.effects) {
      if (e.active)
        continue;
      const unsigned prevGen = e.generation;
      e = {};
      e.generation = prevGen + 1u;
      if (e.generation == 0u)
        e.generation = 1u;
      e.active = true;
      e.spell = 71u; // SPELL_71 Fireball
      e.movement.candidate = reconstruction::NoCreature;
      cs::NativeExtendedEffect ex;
      ex.kind = cs::NativeExtendedEffectKind::areaProjectile;
      ex.source = caster.ai.slot;
      ex.target = target.ai.slot;
      ex.owner = unsigned(std::max(0, caster.ai.owner));
      ex.origin = caster.ai.position;
      ex.aim = target.ai.position;
      ex.radius = 2u;
      ex.damage = 0; // Hit damage already resolved cleanly; visual Fireball projectile flight
      ex.strength = 20;
      ex.remainingTicks = 8u;
      ex.pulseInterval = 1u;
      std::array<std::uint32_t, 63> input{};
      input[0] = sx;
      input[1] = sy;
      input[2] = sz;
      input[3] = tx;
      input[4] = ty;
      input[5] = tz;
      input[6] = caster.ai.slot;
      input[7] = target.ai.slot;
      input[8] = 73u;
      input[9] = 28u;
      initializeType3Projectile(c, input, e.placement, e.movement.movement);
      e.extended = std::move(ex);
      break;
    }
  }
  enum class ArtifactUseOutcome { notTriggered, triggered, errorBuzzer };
  ArtifactUseOutcome executeArtifactEffect(m::AutonomousCreature &a,
                                           const game::ArtifactRuleSpec &artSpec,
                                           unsigned objMagnitude,
                                           unsigned objSpellGrant,
                                           bool fromInventory) {
    ensureArtifactSlots();
    const auto act = game::activateArtifact(
        artSpec, a.ai.type == 0, aux->actorArtifacts[a.ai.slot]);
    if (act.playedErrorBuzzer) {
      count(5);
      return ArtifactUseOutcome::errorBuzzer;
    }
    if (!act.applied)
      return ArtifactUseOutcome::notTriggered;
    switch (artSpec.dispatchKind) {
    case game::Pe32ObjectDispatchKind::food: {
      const unsigned healAmt =
          objMagnitude > 0u
              ? objMagnitude
              : (artSpec.healthRestore > 0 ? unsigned(artSpec.healthRestore) : 40u);
      health(a, m::Entry::signedHealth, int(healAmt), a.ai.owner,
             int(a.ai.slot), false);
      return ArtifactUseOutcome::triggered;
    }
    case game::Pe32ObjectDispatchKind::manaSprite: {
      const unsigned manaAmt =
          objMagnitude > 0u
              ? objMagnitude
              : (artSpec.manaRestore > 0 ? unsigned(artSpec.manaRestore) : 30u);
      grantOwnerMana(a.ai.owner, manaAmt, objSpellGrant);
      return ArtifactUseOutcome::triggered;
    }
    case game::Pe32ObjectDispatchKind::gauntletOfMight:
    case game::Pe32ObjectDispatchKind::cloakOfInvisibility:
    case game::Pe32ObjectDispatchKind::glassesOfVision:
    case game::Pe32ObjectDispatchKind::hexPendant:
    case game::Pe32ObjectDispatchKind::amuletOfProtection:
    case game::Pe32ObjectDispatchKind::salamanderSkin:
    case game::Pe32ObjectDispatchKind::sevenLeagueBoots:
      if (artSpec.durationTicks > 0u) {
        auto &mt = c.maintenance.at(a.ai.slot);
        if (artSpec.dispatchKind == game::Pe32ObjectDispatchKind::gauntletOfMight) {
          // Exact PE32 +0x81d (do NOT overwrite +0x821 Hex Pendant!).
          mt.status81d = std::max(mt.status81d, artSpec.durationTicks);
        } else if (artSpec.dispatchKind == game::Pe32ObjectDispatchKind::cloakOfInvisibility) {
          a.specialVision = std::max(a.specialVision, artSpec.durationTicks);
        } else if (artSpec.dispatchKind == game::Pe32ObjectDispatchKind::hexPendant) {
          // Exact PE32 +0x821 magic immunity.
          mt.status821 = std::max(mt.status821, artSpec.durationTicks);
        } else if (artSpec.dispatchKind == game::Pe32ObjectDispatchKind::amuletOfProtection) {
          // Exact PE32 +0x8c5 damage invulnerability (does not set rangedDistance).
          mt.status8c5 = std::max(mt.status8c5, artSpec.durationTicks);
        } else if (artSpec.dispatchKind == game::Pe32ObjectDispatchKind::salamanderSkin) {
          // Exact PE32 +0x8c9 fire immunity (read by spell_catalog.cpp + typedDamage).
          a.protection8c9 = std::max(a.protection8c9, artSpec.durationTicks);
        } else if (artSpec.dispatchKind == game::Pe32ObjectDispatchKind::sevenLeagueBoots) {
          mt.status77c = std::max(mt.status77c, artSpec.durationTicks);
        } else if (artSpec.dispatchKind == game::Pe32ObjectDispatchKind::glassesOfVision) {
          // Do NOT touch mt.status819 (used for Levitate); expand live sight radius cleanly.
          if (c.native.ownerVisibility &&
              a.ai.slot < c.native.ownerVisibility->definitions.size() &&
              artSpec.viewRangeBonus > 0) {
            auto &def = c.native.ownerVisibility->definitions[a.ai.slot];
            if (aux->glassesSavedSightRange.find(a.ai.slot) ==
                aux->glassesSavedSightRange.end()) {
              aux->glassesSavedSightRange[a.ai.slot] = def.range;
            }
            def.range = std::min(128, aux->glassesSavedSightRange[a.ai.slot] +
                                          artSpec.viewRangeBonus);
          }
        }
        c.execution.at(a.ai.slot).dirtyValue = 1;
      }
      return ArtifactUseOutcome::triggered;
    case game::Pe32ObjectDispatchKind::thorsHammer: {
      // Chaos.exe 0x00466f40: strike nearest living hostile within Data2 (20) tiles.
      m::AutonomousCreature *nearest = nullptr;
      int bestDist = act.areaRadius + 1;
      for (auto &other : c.world.creatures) {
        if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
          continue;
        if (c.world.relation.at(unsigned(a.ai.owner))
                .at(unsigned(other.ai.owner)) != 0)
          continue;
        const int dist = m::creatureDistance(
            a.ai.position, other.ai.position, c.world.dimensions);
        if (dist <= act.areaRadius && dist < bestDist) {
          bestDist = dist;
          nearest = &other;
        }
      }
      if (nearest) {
        typedDamage(*nearest, act.areaDamage > 0 ? act.areaDamage : 29,
                    DamageKind::magic, a.ai.owner, int(a.ai.slot), true);
        return ArtifactUseOutcome::triggered;
      }
      if (fromInventory)
        count(5);
      return ArtifactUseOutcome::notTriggered;
    }
    case game::Pe32ObjectDispatchKind::campaniformBell: {
      // Chaos.exe 0x004671c0: stun living creatures within Data1 (20) tiles for Data2 (200) ticks.
      const unsigned stunTicks =
          act.stunDurationTicks > 0u ? act.stunDurationTicks : 200u;
      for (auto &other : c.world.creatures) {
        if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
          continue;
        if (m::isWizardKind(other.ai.kind))
          continue;
        if (m::creatureDistance(a.ai.position, other.ai.position,
                                c.world.dimensions) <= act.areaRadius) {
          stun(other, stunTicks, 0);
        }
      }
      return ArtifactUseOutcome::triggered;
    }
    case game::Pe32ObjectDispatchKind::holyWater: {
      // Chaos.exe 0x00468e48: damage nearby living undead hostiles.
      const int radius = act.areaRadius > 0 ? act.areaRadius : 6;
      for (auto &other : c.world.creatures) {
        if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
          continue;
        if (c.world.relation.at(unsigned(a.ai.owner))
                .at(unsigned(other.ai.owner)) != 0)
          continue;
        if (!p->native.types.at(other.ai.type).isUndead)
          continue;
        if (m::creatureDistance(a.ai.position, other.ai.position,
                                c.world.dimensions) <= radius) {
          typedDamage(other, act.areaDamage > 0 ? act.areaDamage : 100,
                      DamageKind::magic, a.ai.owner, int(a.ai.slot), true);
        }
      }
      return ArtifactUseOutcome::triggered;
    }
    case game::Pe32ObjectDispatchKind::talismanOfSpite: {
      // Chaos.exe 0x00467610: cast SPELL_71 Fireball at up to 8 hostiles within Data1 (8) tiles.
      const unsigned maxTargets =
          act.maxProjectileTargets > 0u ? act.maxProjectileTargets : 8u;
      const int fbDmg = (c.native.wizards &&
                         c.native.wizards->spellMeta.size() > 71u &&
                         c.native.wizards->spellMeta[71].damage > 0)
                            ? c.native.wizards->spellMeta[71].damage
                            : 20;
      unsigned hits = 0;
      for (auto &other : c.world.creatures) {
        if (hits >= maxTargets)
          break;
        if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
          continue;
        if (c.world.relation.at(unsigned(a.ai.owner))
                .at(unsigned(other.ai.owner)) != 0)
          continue;
        if (m::creatureDistance(a.ai.position, other.ai.position,
                                c.world.dimensions) <= act.areaRadius) {
          spawnTalismanFireballVisual(a, other);
          typedDamage(other, fbDmg, DamageKind::fire, a.ai.owner,
                      int(a.ai.slot), true);
          ++hits;
        }
      }
      return hits > 0u ? ArtifactUseOutcome::triggered
                       : ArtifactUseOutcome::notTriggered;
    }
    case game::Pe32ObjectDispatchKind::syrinxPipes: {
      // Chaos.exe 0x004677f0: permanent charm within Data1 (5) tiles using
      // hyperbolic threshold floor((Data2 * 100) / (Data2 + stat_0x84)).
      const int strength = act.charmStrength > 0 ? act.charmStrength : 80;
      const int casterStat84 = int(p->native.types.at(a.ai.type).magicResist);
      const int threshold =
          game::pe32SyrinxPipesCharmChancePct(strength, casterStat84);
      for (auto &other : c.world.creatures) {
        if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
          continue;
        if (m::isWizardKind(other.ai.kind))
          continue;
        if (c.world.relation.at(unsigned(a.ai.owner))
                .at(unsigned(other.ai.owner)) != 0)
          continue;
        if (m::creatureDistance(a.ai.position, other.ai.position,
                                c.world.dimensions) > act.areaRadius)
          continue;
        const unsigned roll =
            c.native.wizards
                ? (m::nextRandom(c.native.wizards->random) % 100u)
                : ((c.native.tick * 37u + other.ai.slot * 17u) % 100u);
        if (int(roll) <= threshold) {
          other.ai.owner = a.ai.owner;
          if (commands)
            commands->reset(other);
          for (auto &peer : c.world.creatures) {
            if (peer.ai.active && peer.ai.target == int(other.ai.slot) &&
                c.world.relation.at(unsigned(peer.ai.owner))
                        .at(unsigned(other.ai.owner)) != 0) {
              if (commands)
                commands->reset(peer);
            }
          }
          if (c.native.ownerVisibility) {
            const auto &sharing = c.native.ownerVisibility->sharing;
            const unsigned newOwner = unsigned(other.ai.owner);
            for (unsigned obs = 0; obs < 8; ++obs) {
              other.ai.visible[obs] =
                  (obs == newOwner ||
                   (c.world.relation[newOwner][obs] &&
                    sharing[newOwner][obs]))
                      ? 30
                      : 0;
            }
          }
          cs::updateNativeWorldPlannerSources(c);
          if (c.native.wizards)
            ++c.native.wizards->subversions;
        }
      }
      return ArtifactUseOutcome::triggered;
    }
    case game::Pe32ObjectDispatchKind::dragonsTeeth:
    case game::Pe32ObjectDispatchKind::summoningStatue: {
      // Chaos.exe 0x004672c0 (Skeleton 11) & 0x00467b60 (28..49 -> 1..22, 58 -> 23).
      if (commands && act.summonSpeciesId &&
          performArtifactSummon(c, *p, *commands, a.ai.slot,
                                *act.summonSpeciesId, a.ai.position)) {
        return ArtifactUseOutcome::triggered;
      }
      return ArtifactUseOutcome::notTriggered;
    }
    case game::Pe32ObjectDispatchKind::creatureEffigy: {
      // Chaos.exe 0x00468d6b: hit all living actors of species (id - 61) with atoi(Data1).
      if (act.effigySpeciesId && act.areaDamage > 0) {
        for (auto &other : c.world.creatures) {
          if (!other.ai.active || !other.ai.health)
            continue;
          if (other.ai.type == *act.effigySpeciesId) {
            typedDamage(other, act.areaDamage, DamageKind::magic,
                        a.ai.owner, int(a.ai.slot), true);
          }
        }
      }
      return ArtifactUseOutcome::triggered;
    }
    case game::Pe32ObjectDispatchKind::drumOfConvocation: {
      // Chaos.exe 0x00468c4d: recall all living friendly non-wizard creatures.
      if (commands) {
        for (auto &other : c.world.creatures) {
          if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
            continue;
          if (other.ai.owner != a.ai.owner || m::isWizardKind(other.ai.kind))
            continue;
          performTeleport(c, *p, *commands, other.ai.slot, a.ai.position);
        }
      }
      return ArtifactUseOutcome::triggered;
    }
    case game::Pe32ObjectDispatchKind::shiftingSands: {
      // Chaos.exe 0x00466d70: random teleport within +/-Data1 (20) tiles clamped to map.
      if (commands) {
        const int radius = act.areaRadius > 0 ? act.areaRadius : 20;
        const auto dims = c.world.dimensions;
        const int minX = std::max(1, a.ai.position.x - radius);
        const int maxX = std::min(std::max(1, dims.x - 2), a.ai.position.x + radius);
        const int minY = std::max(1, a.ai.position.y - radius);
        const int maxY = std::min(std::max(1, dims.y - 2), a.ai.position.y + radius);
        const unsigned spanX = unsigned(std::max(1, maxX - minX + 1));
        const unsigned spanY = unsigned(std::max(1, maxY - minY + 1));
        const unsigned rx =
            c.native.wizards ? m::nextRandom(c.native.wizards->random)
                             : (c.native.tick * 1103515245u + 12345u);
        const unsigned ry =
            c.native.wizards ? m::nextRandom(c.native.wizards->random)
                             : (rx * 1103515245u + 12345u);
        m::Cell dest{minX + int(rx % spanX), minY + int(ry % spanY),
                     a.ai.position.z};
        if (performTeleport(c, *p, *commands, a.ai.slot, dest))
          return ArtifactUseOutcome::triggered;
      }
      return ArtifactUseOutcome::notTriggered;
    }
    case game::Pe32ObjectDispatchKind::tangleSeed: {
      // Chaos.exe 0x00467ce0: place Tangle Vine trap 1 tile behind caster.
      if (spawnTangleSeedTrap(c, *p, a.ai.slot, act.trapDurationTicks))
        return ArtifactUseOutcome::triggered;
      return ArtifactUseOutcome::notTriggered;
    }
    case game::Pe32ObjectDispatchKind::scroll: {
      const unsigned scrollId =
          artSpec.objectId >= 53u && artSpec.objectId <= 56u
              ? (artSpec.objectId - 52u)
              : 1u;
      if (aux->scrollEvents.size() < 128u) {
        aux->scrollEvents.push_back(
            CollectedScrollEvent{scrollId, a.ai.slot, a.ai.owner, c.native.tick});
      }
      if (objMagnitude > 0u || objSpellGrant > 0u)
        grantOwnerMana(a.ai.owner, objMagnitude, objSpellGrant);
      return ArtifactUseOutcome::triggered;
    }
    case game::Pe32ObjectDispatchKind::campaignRelic:
      if (objMagnitude > 0u || objSpellGrant > 0u)
        grantOwnerMana(a.ai.owner, objMagnitude, objSpellGrant);
      return ArtifactUseOutcome::triggered;
    case game::Pe32ObjectDispatchKind::keyUnlock:
    case game::Pe32ObjectDispatchKind::chest:
    case game::Pe32ObjectDispatchKind::errorBuzzer:
    case game::Pe32ObjectDispatchKind::noOp:
      return ArtifactUseOutcome::notTriggered;
    }
    return ArtifactUseOutcome::notTriggered;
  }
  void setCommands(m::OwnedCreatureCommands *cmd) { commands = cmd; }
  bool activateInventorySlot(unsigned actorSlot, unsigned invIndex) {
    if (actorSlot >= c.world.creatures.size())
      return false;
    auto &a = c.world.creatures[actorSlot];
    if (!a.ai.active || !a.ai.health || invIndex >= a.inventory.size())
      return false;
    auto &slot = a.inventory[invIndex];
    if (!slot.available || slot.count == 0u)
      return false;
    const game::ArtifactRuleSpec *artSpec =
        slot.kind <= 122u ? p->artifactCatalog.find(slot.kind) : nullptr;
    if (!artSpec)
      return false;
    const auto outcome = executeArtifactEffect(
        a, *artSpec, slot.magnitude, /*objSpellGrant=*/0u, /*fromInventory=*/true);
    if (outcome != ArtifactUseOutcome::triggered)
      return false;
    --slot.count;
    if (slot.count == 0u) {
      slot.available = 0u;
      slot.kind = 0u;
      slot.magnitude = 0u;
      if (a.inventoryCount > 0u)
        --a.inventoryCount;
    }
    count(5);
    return true;
  }
  void advanceWorldObjects() {
    if (c.native.worldObjects.empty())
      return;
    for (int maxDist : {0, 1}) {
      for (auto &a : c.world.creatures) {
        if (!a.ai.active || !a.ai.health)
          continue;
        const auto &nt = p->native.types.at(a.ai.type);
        const unsigned mask = nt.artifactUseMask;
        if (!mask)
          continue;
        for (auto &obj : c.native.worldObjects) {
          if (!obj.active)
            continue;
          const int dxy = std::max(std::abs(a.ai.position.x - obj.position.x),
                                   std::abs(a.ai.position.y - obj.position.y));
          const int dz = std::abs(a.ai.position.z - obj.position.z);
          if (dxy > maxDist || dz > maxDist)
            continue;
          const game::ArtifactRuleSpec *artSpec =
              obj.objectType <= 122u ? p->artifactCatalog.find(obj.objectType) : nullptr;
          const bool specialWorldKind =
              obj.category == cs::NativeWorldObjectKind::talisman ||
              obj.category == cs::NativeWorldObjectKind::chest ||
              obj.category == cs::NativeWorldObjectKind::destructible;
          const bool pe32ActiveArtifact =
              !specialWorldKind && artSpec != nullptr &&
              artSpec->dispatchKind != game::Pe32ObjectDispatchKind::food &&
              artSpec->dispatchKind != game::Pe32ObjectDispatchKind::manaSprite &&
              artSpec->dispatchKind != game::Pe32ObjectDispatchKind::chest &&
              artSpec->dispatchKind != game::Pe32ObjectDispatchKind::noOp;
          if (pe32ActiveArtifact) {
            if (mask & (ArtifactUsePickup | ArtifactUseCollect)) {
              auto markConsumed = [&] {
                obj.active = false;
                if (c.native.wizards)
                  ++c.native.wizards->strategic.itemsCollected;
                count(5);
              };
              if (artSpec->dispatchKind == game::Pe32ObjectDispatchKind::keyUnlock) {
                if (addToInventory(a, obj.objectType, 1u,
                                   std::max(1u, artSpec->initialCharges))) {
                  markConsumed();
                }
                continue;
              }
              const auto outcome = executeArtifactEffect(
                  a, *artSpec, obj.magnitude, obj.spellGrant, /*fromInventory=*/false);
              if (outcome == ArtifactUseOutcome::errorBuzzer)
                continue;
              if (outcome == ArtifactUseOutcome::triggered) {
                // Preserve remaining Data4 multi-charges (initialCharges - 1) in inventory.
                if (artSpec->initialCharges > 1u &&
                    artSpec->dispatchKind != game::Pe32ObjectDispatchKind::scroll &&
                    artSpec->dispatchKind != game::Pe32ObjectDispatchKind::campaignRelic) {
                  addToInventory(a, artSpec->objectId, 1u,
                                 artSpec->initialCharges - 1u);
                }
                markConsumed();
              } else if (artSpec->dispatchKind == game::Pe32ObjectDispatchKind::thorsHammer ||
                         artSpec->dispatchKind == game::Pe32ObjectDispatchKind::talismanOfSpite ||
                         artSpec->dispatchKind == game::Pe32ObjectDispatchKind::dragonsTeeth ||
                         artSpec->dispatchKind == game::Pe32ObjectDispatchKind::summoningStatue) {
                // Store full Data4 charges in inventory when carrying for on-demand activation.
                if (addToInventory(a, artSpec->objectId, 1u,
                                   std::max(1u, artSpec->initialCharges))) {
                  markConsumed();
                }
              }
            }
          } else if (obj.category == cs::NativeWorldObjectKind::food) {
            const unsigned healAmt =
                obj.magnitude > 0
                    ? obj.magnitude
                    : (artSpec && artSpec->healthRestore > 0
                           ? unsigned(artSpec->healthRestore)
                           : 15u);
            if ((mask & ArtifactUseEat) && a.ai.health < a.ai.maximumHealth) {
              health(a, m::Entry::signedHealth, int(healAmt), a.ai.owner,
                     int(a.ai.slot), false);
              obj.active = false;
              if (c.native.wizards)
                ++c.native.wizards->strategic.itemsCollected;
              count(5);
            } else if ((mask & ArtifactUsePickup) &&
                       addToInventory(a, obj.objectType <= 6 ? obj.objectType : 1u,
                                      healAmt)) {
              obj.active = false;
              if (c.native.wizards)
                ++c.native.wizards->strategic.itemsCollected;
              count(5);
            }
          } else if (obj.category == cs::NativeWorldObjectKind::manaArtifact) {
            const unsigned manaAmt =
                obj.magnitude > 0
                    ? obj.magnitude
                    : (artSpec && artSpec->manaRestore > 0
                           ? unsigned(artSpec->manaRestore)
                           : 30u);
            if (mask & (ArtifactUsePickup | ArtifactUseCollect)) {
              if (a.ai.type == 0 && c.native.wizards) {
                grantOwnerMana(a.ai.owner, manaAmt, obj.spellGrant);
                obj.active = false;
                ++c.native.wizards->strategic.itemsCollected;
                count(5);
              } else if (addToInventory(a, 19u, manaAmt)) {
                grantOwnerMana(a.ai.owner, manaAmt, obj.spellGrant);
                obj.active = false;
                if (c.native.wizards)
                  ++c.native.wizards->strategic.itemsCollected;
                count(5);
              }
            }
          } else if (obj.category == cs::NativeWorldObjectKind::talisman) {
            if (mask & (ArtifactUsePickup | ArtifactUseCollect)) {
              if (addToInventory(a, 20u, obj.spellGrant)) {
                grantOwnerMana(a.ai.owner, obj.magnitude, obj.spellGrant);
                obj.active = false;
                if (c.native.wizards)
                  ++c.native.wizards->strategic.itemsCollected;
                count(5);
              }
            }
          } else if (obj.category == cs::NativeWorldObjectKind::chest) {
            if (mask & ArtifactUseOpenChest) {
              // Locked chest (health > 0 or empty-reward chest object 50): requires
              // Chest Key (52) or Hand of Glory (16) per Chaos.exe OpenChest 0x004681f0.
              const bool locked =
                  obj.health > 0u || (obj.spellGrant == 0u && obj.magnitude == 0u);
              if (locked) {
                if (!consumeLockedChestKey(a))
                  continue;
                obj.health = 0u;
              }
              if (obj.magnitude > 0u || obj.spellGrant > 0u) {
                grantOwnerMana(a.ai.owner, obj.magnitude, obj.spellGrant);
                if (obj.magnitude > 0u && a.ai.health < a.ai.maximumHealth)
                  health(a, m::Entry::signedHealth, int(obj.magnitude), a.ai.owner,
                         int(a.ai.slot), false);
              } else {
                grantWeightedChestLoot(a);
              }
              unlinkActionObject(c, obj.position,
                                 obj.objectType ? obj.objectType : 62u);
              obj.active = false;
              if (c.native.wizards)
                ++c.native.wizards->strategic.itemsCollected;
              count(5);
            }
          }
        }
      }
    }
  }
  void advancePreCreatureSystems() {
    ensureArtifactSlots();
    for (unsigned slot = 0; slot < aux->actorArtifacts.size(); ++slot) {
      auto &effects = aux->actorArtifacts[slot];
      if (!effects.empty())
        game::tickActiveArtifactEffects(effects, 1u);
      syncSlotArtifactsFromMaintenance(slot);
    }
  }
  void advanceCreatureDrowning() {
    if (p->waterLevel == 0u || p->pe32WaterDrowning.rateOfDrowning <= 0)
      return;
    const std::int32_t waterLevel = static_cast<std::int32_t>(p->waterLevel);
    const std::int32_t rate = p->pe32WaterDrowning.rateOfDrowning;
    const auto dims = c.world.dimensions;
    const bool hasCells =
        dims.x > 0 && dims.y > 0 && dims.z > 0 &&
        c.native.cells.size() ==
            std::size_t(dims.x) * std::size_t(dims.y) * std::size_t(dims.z);
    auto hasSurfaceSupport = [&](const auto &pos) -> bool {
      if (!hasCells || pos.x < 0 || pos.x >= dims.x || pos.y < 0 ||
          pos.y >= dims.y)
        return false;
      const int checkZ = pos.z - 1;
      if (checkZ < 0 || checkZ >= dims.z)
        return false;
      const auto &cell =
          c.native.cells[cellIndex(dims, {pos.x, pos.y, checkZ})];
      return cell.kind != 0u;
    };
    for (auto &a : c.world.creatures) {
      if (!a.ai.active || !a.ai.health || a.ai.flying)
        continue;
      const std::int32_t height =
          static_cast<std::int32_t>(std::max(1u, a.height));
      const std::int32_t swim = static_cast<std::int32_t>(a.movementKind);
      const std::int32_t delta = game::pe32ComputeDrowningHealthDelta(
          a.ai.position.z, height, waterLevel, swim,
          hasSurfaceSupport(a.ai.position), rate);
      if (delta < 0)
        health(a, m::Entry::signedHealth, delta, -1, -1, true);
    }
  }
  void advanceCreatureMrRecovery() {
    if (!c.native.wizards)
      return;
    const unsigned delay =
        unsigned(std::max<std::int32_t>(1, p->pe32StatusTick.mrRecoveryDelay));
    for (auto &a : c.world.creatures) {
      if (!a.ai.active || !a.ai.health || a.ai.type >= p->native.types.size())
        continue;
      unsigned maxMr = p->native.types[a.ai.type].magicResist;
      if (m::isWizardKind(a.ai.kind) && a.ai.slot < p->wizardPe32ScaledStats.size()) {
        maxMr = unsigned(std::clamp(p->wizardPe32ScaledStats[a.ai.slot].magicResist, 0, 1000));
      } else if (isCombatCreature(a.ai.type) && isVeterancyBattle(p->bytes) &&
                 c.backend.size() > xpOffset(c, 0)) {
        const unsigned rank =
            pe32CreatureRank(c, *p, {a.ai.slot, c.generations.at(a.ai.slot)});
        if (rank > 0u) {
          maxMr = unsigned(std::max<std::int32_t>(
              0, game::pe32ApplyCreatureRankBooster(int(maxMr), rank, p->pe32ManaSystemRules)));
        }
      }
      auto &e = c.execution.at(a.ai.slot);
      auto &m = c.maintenance.at(a.ai.slot);
      if (e.power84 < maxMr && c.native.tick > m.powerDeadline) {
        ++e.power84;
        m.powerDeadline = c.native.tick + delay;
      }
    }
  }
  void advanceActiveArtifactTimers() {
    ensureArtifactSlots();
    const std::size_t countSlots =
        std::min(aux->actorArtifacts.size(), c.world.creatures.size());
    for (std::size_t slot = 0u; slot < countSlots; ++slot) {
      if (!aux->actorArtifacts[slot].empty()) {
        game::tickActiveArtifactEffects(aux->actorArtifacts[slot], 1u);
      }
      syncSlotArtifactsFromMaintenance(static_cast<unsigned>(slot));
    }
  }
  void advancePostCreatureSystems() {
    for (auto &mt : c.maintenance) {
      if (mt.status780 == 0u && mt.statusEffect == 50u)
        mt.statusEffect.reset();
    }
    advanceActiveArtifactTimers();
    advanceCreatureMrRecovery();
    advanceCreatureDrowning();
    advanceScythianBow();
    advanceCreatureProjectiles();
    advanceWorldObjects();
  }
  void advanceWorldSystems() {
    advancePreCreatureSystems();
    advancePostCreatureSystems();
  }
  void aoeDeathBurst(m::AutonomousCreature &a, int power, DamageKind kind) {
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
  void releaseEffectToken(unsigned token) {
    if (!c.native.wizards || token >= c.native.wizards->effects.size())
      return;
    auto &ef = c.native.wizards->effects[token];
    if (ef.active) {
      ef.active = false;
      ef.extended.reset();
      count(5);
    }
  }
  void updateActorColor(unsigned slot, m::MaintenanceColor op, unsigned key) {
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
  void restoreCreatureForm(m::AutonomousCreature &a, unsigned mode) {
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
  void drainActorMana(m::AutonomousCreature &a, unsigned quantity) {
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
  bool isCellHazardous(const m::AutonomousCreature &a, m::Cell pt) const {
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
  bool threatReachesActor(const m::AutonomousCreature &a,
                          const m::AiThreat &threat) const {
    const auto d = c.world.dimensions;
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
  std::int32_t resolveActorRegion(const m::AutonomousCreature &a) const {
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
  void orientActorToward(m::AutonomousCreature &a, m::Cell target) {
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
  cs::NativeConsequences services(const std::shared_ptr<Combat> &self) {
    // Top-down Chaos.exe VA provider matrix (see research/runtime/native-encounter-provider-spell-matrix.md):
    // Every callback below is mapped to its exact Chaos.exe VA and classified as:
    //   [IMPL]        implemented directly here or unconditionally bound in apps/command-session/native_providers.cpp
    //   [ALT-PHASE]   implemented in an explicit encounter/campaign phase (advanceWorldObjects / DoorGateSystem)
    //   [OMITTED]     intentionally omitted with static PE32 proof (pure VFX / UI marker / debug log / legacy AI cache)
    //   (0 remaining gameplay gaps in Combat::services().)
    cs::NativeConsequences f;
    f.bindCommands = [self](auto &context) { self->commands = &context; };
    auto noop = [](auto &) {};
    auto no = [](auto &) { return false; };
    // [IMPL] 0x00516fd0 (Creature::HasAdjacentHostileForRenewal): orderMove (0x0050fc2e) &
    // orderTarget (0x0050aea6) check visible adjacent hostiles within 0x0050bd60 reach to set
    // routeRenewal + 10-tick disengage turn cooldown.
    f.execution.movementRenewal = [self](auto &a) {
      return self->hasAdjacentHostileForRenewal(a);
    };
    // [IMPL] 0x00514630 (Creature::AdjustDuplicateFlightAltitude): vertical layer probe on duplicate flying waypoints.
    f.execution.adjustDuplicate = [self](m::Cell &cell) {
      return self->adjustDuplicateFlightAltitude(cell);
    };
    // [IMPL] 0x00517e80 (Creature::ResolveSpiralDuplicateCell) + 0x00517db0 (line reachability):
    // scatters duplicate flying waypoints over the 16-entry 0x005e5408/0x005e53cc spiral table.
    f.execution.duplicateMove = [self](auto &a, auto q) {
      return self->resolveSpiralDuplicateCell(a, q);
    };
    f.callbacks.hit = [self](auto &a) { self->hit(a); };
    f.damage = [self](auto &a, int amount, int owner, unsigned source) {
      self->health(a,m::Entry::defendedDamage,amount,owner,int(source));
    };
    f.callbacks.stun = [self](auto &a, unsigned d, unsigned mode) {
      self->stun(a, d, mode);
    };
    f.callbacks.rangedOpponent = [self](auto &a) {
      return self->findRangedOpponent(a);
    };
    f.callbacks.cue = [self](auto &, auto, unsigned) { self->count(5); };
    f.callbacks.effect = [self](auto &, unsigned, auto) { self->count(5); };
    // [OMITTED] 0x0049d310 (EffectManager::SpawnMeleeOverlayHitVfx): spawns pure visual EffectType 0x28 (spell 0x35)
    // at target fine center on melee overlay event 2 (0x0050e860); zero simulation state change.
    f.callbacks.notifyHit = noop;
    // [OMITTED] 0x005120c0 (Creature::RefreshMoveMarkerVfx): local-player destination beacon VFX (+0x6e8).
    // The encounter owns logical orders without command marker effects.
    f.callbacks.updateOrders = noop;
    // [OMITTED] 0x00512220 (Creature::RefreshQueuedOrderMarkersVfx): local-player queued kind-2 waypoint VFX.
    f.execution.deliverQueue = f.callbacks.updateOrders;
    f.callbacks.releaseEngagement = [](auto &a) {
      if (a.ai.incoming)
        --a.ai.incoming;
    };
    f.callbacks.clearColor = [self](auto &a, unsigned key) {
      self->updateActorColor(a.ai.slot, m::MaintenanceColor::clear, key);
    };
    f.callbacks.pollColor = [self](auto &a, unsigned key) {
      self->updateActorColor(a.ai.slot, m::MaintenanceColor::add, key);
    };
    f.callbacks.releaseEffect = [self](unsigned token) {
      self->releaseEffectToken(token);
    };
    f.callbacks.interactionHit = [self](auto &a) {
      if (a.ai.action == 8 || a.ai.action == 9) {
        self->fireCreatureProjectile(a);
        return;
      }
      // Interactive/destructible melee strike against adjacent world object.
      for (const auto &obj : self->c.native.worldObjects) {
        if (obj.active && obj.category == cs::NativeWorldObjectKind::destructible &&
            std::max(std::abs(a.ai.position.x - obj.position.x),
                     std::abs(a.ai.position.y - obj.position.y)) <= 1 &&
            std::abs(a.ai.position.z - obj.position.z) <= 1) {
          damageWorldObject(self->c, obj.id,
                            unsigned(std::max(1, a.ai.hth.at(a.ai.type))));
          self->count(0);
          return;
        }
      }
      // Chip adjacent Gooey Blob (SPELL_33 / EffectType 0x1a) struck via action 18 fallback.
      if (self->c.native.wizards) {
        const auto d = self->c.world.dimensions;
        for (auto &ef : self->c.native.wizards->effects) {
          if (!ef.active || ef.spell != 33u || !ef.extended ||
              ef.extended->kind != cs::NativeExtendedEffectKind::persistentZone)
            continue;
          auto &ex = *ef.extended;
          const int r = int(std::max(1u, ex.radius)) + 1;
          if (std::abs(a.ai.position.z - ex.aim.z) <= 2 &&
              m::creatureDistance(a.ai.position, ex.aim, d) <= r) {
            const unsigned chip =
                std::max(10u, unsigned(std::max(1, a.ai.hth.at(a.ai.type))) * 4u);
            if (ex.remainingTicks <= chip) {
              ex.remainingTicks = 0u;
              ef.active = false;
              ef.extended.reset();
            } else {
              ex.remainingTicks -= chip;
            }
            self->count(0);
            return;
          }
        }
      }
      // Melee fallback when an interaction strike lands against an adjacent live target.
      if (a.ai.target >= 0 && unsigned(a.ai.target) < self->c.world.creatures.size()) {
        const auto &tgt = self->c.world.creatures.at(unsigned(a.ai.target));
        if (tgt.ai.active && tgt.ai.health > 0u &&
            m::creatureDistance(a.ai.position, tgt.ai.position, self->c.world.dimensions) <= 2) {
          self->hit(a);
          return;
        }
      }
      self->count(5);
    };
    f.behavior.blocked = [](auto &a) { return a.ai.incoming != 0; };
    f.behavior.rangedOpponent = [self](auto &a) {
      return self->findRangedOpponent(a);
    };
    f.behavior.restoreForm = [self](auto &a, unsigned mode) {
      self->restoreCreatureForm(a, mode);
    };
    f.ranged.blocked = [](auto &a) { return a.ai.incoming != 0; };
    f.ranged.inRange = [self](auto &a, const auto &target, unsigned range) {
      return self->rangedInRange(a, target, range);
    };
    f.ranged.closeResponse = [self](auto &a, auto, auto threat) {
      return self->tryKiteStep(a, threat);
    };
    f.ranged.prepareResponse = [self](auto &a) {
      if (self->commands && !(a.chosenDestination == a.ai.position)) {
        self->commands->move(a, a.chosenDestination);
        return true;
      }
      return false;
    };
    f.flight.fallDamage = [self](auto &a, unsigned startZ, int landZ) {
      const int drop = int(startZ) - landZ;
      if (drop <= 2)
        return 0u;
      const unsigned w = std::max(1u, self->p->native.types.at(a.ai.type).weight);
      return unsigned(drop - 2) * std::max(10u, w * 8u);
    };
    f.flight.defended = [self](auto &a, unsigned damage, int owner, bool notify) {
      if (damage)
        self->typedDamage(a, int(damage), DamageKind::fall, owner, -1, notify);
    };
    if (c.native.wizards) {
      f.worldWork = [self](auto &) { self->advancePreCreatureSystems(); };
      f.postCreatureWorldWork = [self](auto &) { self->advancePostCreatureSystems(); };
    } else {
      f.worldWork = [self](auto &) { self->advanceWorldSystems(); };
    }
    // [IMPL] 0x00517580 (Creature::CheckMotionOpponentResponse): unconditionally overridden by
    // NativeContext::bodyProviders (apps/command-session/native_providers.cpp) with model::motionOpponentResponse.
    f.motion.response = no;
    // [OMITTED] 0x005109b0..0x00510a48 (0x00464ca0/0x00464cb0/0x00494a50/0x00464e20): pure secondary sprite/bow/aux
    // ANI facing sync on behavior-14 reverse flip; logical direction & animationFacing are already updated.
    f.motion.visualFacing = noop;
    f.motion.footstep = [self](auto &) { self->count(5); };
    // [IMPL] 0x00516ee0 (Creature::HasCachedMotionOpponent): unconditionally overridden in native_providers.cpp.
    f.segment.precheck = no;
    // [IMPL] 0x00516d60 (Creature::AttackCachedOpponent): unconditionally overridden in native_providers.cpp.
    f.segment.immediate = no;
    // [IMPL] 0x00514360 (Creature::CheckDisplacementWait): unconditionally overridden in native_providers.cpp.
    f.segment.fallback = no;
    // [OMITTED] 0x00510f70..0x00510fea (0x00464ca0/0x00464cb0/0x00494a50/0x00464e20): pure visual attachment
    // ANI facing sync on segment setup; logical direction & animationFacing are already updated.
    f.segment.visualFacing = noop;
    f.segment.hazard = [self](const auto &a, auto q) {
      return self->isCellHazardous(a, q);
    };
    // [ALT-PHASE] 0x0051a8f0 -> 0x00468470 (Creature::TriggerTileWorldObject): world-object pickup/activation
    // runs every tick in advancePostCreatureSystems() -> advanceWorldObjects() (Phase 14..19).
    f.completion.environment = noop;
    // [ALT-PHASE] 0x0050f850 -> 0x004f35d0 (Creature::CheckAdjacentDoorsAndKeys): adjacent door/gate auto-open
    // and Door Key (51) / Hand of Glory (16) unlock runs in CampaignMissionSession::step() -> DoorGateSystem.
    f.completion.animation = noop;
    // [IMPL] 0x0051aa30 (Creature::CheckStepTileFireAndCrush) + 0x004eb820 (TerrainCell::MorphKind):
    // stepping onto active SPELL_58 fire tile ignites creature (+0x744/+0x748/+0x74c), and
    // stepping onto a crushable terrain tile (+0xc8 != -1) morphs cell.kind + flags in-place.
    f.completion.terrain = [self](auto &a) { self->checkStepTileFireAndCrush(a); };
    if (c.native.ownerPlanner && c.native.ownerPlanner->grouped &&
        c.native.ownerPlanner->grouped->replanning &&
        c.native.ownerPlanner->grouped->replanning->eventInputs)
      f.completion.score = [self](unsigned type, float ratio) {
        return m::contributionAccount(self->p->taskCredit, type, 0, 0, 0, 0, ratio);
      };
    // [IMPL] 0x0050ed80 (Creature::TryAdjacentHazardOrObstacleInteract) + 0x0050ef94 species table:
    // checks adjacent flag-0x20 obstacle / destructible / Gooey Blob (EffectType 0x1a) to pause 10 or strike (action 18).
    f.movement.fallback = [self](auto &a) {
      return self->tryAdjacentObstacleFallback(a);
    };
    f.movement.renew = [self](auto &a, const std::array<unsigned, 8> &order) {
      if (!self->commands || !a.ai.active || a.ai.health == 0u)
        return;
      const auto dims = self->c.world.dimensions;
      auto validCell = [&](int x, int y, int z) {
        return dims.x > 0 && dims.y > 0 && dims.z > 0 &&
               x >= 0 && x < dims.x && y >= 0 && y < dims.y &&
               z >= 0 && z < dims.z;
      };
      if (order[0] == 2u || order[0] == 4u) {
        const m::Cell dest{int(order[1]), int(order[2]), int(order[3])};
        if (validCell(dest.x, dest.y, dest.z)) {
          m::CreatureOrder o;
          o.kind = order[0];
          o.destination = dest;
          o.serial = order[7];
          self->commands->deliver(a, o);
          return;
        }
      } else if (order[0] == 3u) {
        const unsigned tgt = order[4];
        if (tgt < self->c.world.creatures.size() &&
            self->c.world.creatures[tgt].ai.active &&
            self->c.world.creatures[tgt].ai.health > 0u) {
          m::CreatureOrder o;
          o.kind = 3u;
          o.target = std::int32_t(tgt);
          o.serial = order[7];
          self->commands->deliver(a, o);
          return;
        }
      }
      if (!(a.destination == a.ai.position) &&
          validCell(a.destination.x, a.destination.y, a.destination.z)) {
        self->commands->move(a, a.destination);
      }
    };
    // [IMPL] 0x00464c80 (AniController::Reset on +0x7d5 overlay): unconditionally bound by NativeContext::body
    // (apps/command-session/native_providers.cpp) to clear channel(actor, true).
    f.movement.clearOverlay = noop;
    // [IMPL] Dual VA in movementBehavior (0x00510010):
    //   - type == 27 finish (0x0051042d -> 0x0051f5e0): clear auxiliary anim flags (animation889/animation8bd).
    //   - post-landing (0x005103df -> 0x0051aa30 + 0x004eb820): fire ignition + terrain crush morph.
    f.movement.invalidate = [self](auto &a) {
      if (a.ai.type == 27u) {
        auto &mt = self->c.maintenance.at(a.ai.slot);
        mt.animation889 = 0u;
        mt.animation8bd = 0u;
        return;
      }
      self->checkStepTileFireAndCrush(a);
    };
    // [ALT-PHASE] 0x0051a8f0 (0x005103d1 -> 0x00468470): post-landing world-object pickup handled by advanceWorldObjects().
    f.movement.settle = noop;
    // [ALT-PHASE] 0x0050f850 (0x005103d8 -> 0x004f35d0): post-landing adjacent door/key unlock handled by DoorGateSystem.
    f.movement.refresh = noop;
    f.movement.remove = [self](auto &a) { self->remove(a); };
    // [OMITTED] 0x00509e59..0x00509eb3 (0x00464b30/0x00464c10/0x00464d70): raw ANI frame-pointer bounds guard;
    // NoCdAnimationController in native_providers.cpp maintains valid bounds on every tick.
    f.maintenance.repairAnimation = noop;
    // [OMITTED] 0x00508040 (Creature::UpdateAiPerceivedWizardMana): updates Chaos.exe legacy AI perceived enemy mana
    // array (+0xe2b); native strategic AI reads economy state directly (see wizards.cpp).
    f.maintenance.refresh = noop;
    f.maintenance.expireStatus = [self](auto &a) {
      auto &m = self->c.maintenance.at(a.ai.slot);
      if (m.status114 == 2u) {
        // Exact PE32 Creature::TickDiseaseOrPoison (0x00507cd0..0x00507ee5):
        // hyperbolic cure vs. ImmuneSystem (+0x2c), cure-tick damage quirk (-SPELL_65.Damage),
        // 8/12-neighbor contagion vs. self.species.Intelligence (+0x14), and +50-tick reload.
        const auto &nt = self->p->native.types.at(a.ai.type);
        game::simulation::Pe32CreatureSpeciesTraits traits{};
        traits.speciesId = int(a.ai.type);
        traits.tileSizeXY = std::max(1, nt.width);
        traits.immuneSystem = int(nt.periodicResistance);
        const auto spIt = self->p->dynamicSpecies.find(a.ai.type);
        traits.intelligence = spIt != self->p->dynamicSpecies.end()
                                  ? int(spIt->second.intelligence)
                                  : 50;

        game::simulation::Pe32CreatureStatusState st{};
        st.alive = a.ai.active && a.ai.health > 0u;
        st.pestilenceActive = true;
        st.pestilenceNextTick = m.status118;
        st.pestilenceSourceHandle = int(m.status74c);

        std::vector<unsigned> neighborSlots;
        std::vector<game::simulation::Pe32PestilenceNeighbor> neighbors;
        const std::size_t maxNeighbors = (traits.tileSizeXY == 2) ? 12u : 8u;
        for (const auto &other : self->c.world.creatures) {
          if (neighbors.size() >= maxNeighbors)
            break;
          if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
            continue;
          const int dxy = std::max(std::abs(a.ai.position.x - other.ai.position.x),
                                   std::abs(a.ai.position.y - other.ai.position.y));
          if (dxy > traits.tileSizeXY)
            continue;
          neighborSlots.push_back(other.ai.slot);
          neighbors.push_back(game::simulation::Pe32PestilenceNeighbor{
              self->c.maintenance.at(other.ai.slot).status114 != 0u,
              int(m::nextRandom(self->c.native.random) % 100u)});
        }
        const int cureRoll = int(m::nextRandom(self->c.native.random) % 100u);
        const auto pest = game::simulation::StepPe32PestilenceTick(
            st, traits, self->p->pe32StatusTick, self->c.native.tick, cureRoll, neighbors);
        m.status114 = st.pestilenceActive ? 2u : 0u;
        m.status118 = pest.nextTick;
        if (pest.damageDealt > 0 && a.ai.active && a.ai.health)
          self->health(a, m::Entry::signedHealth, -pest.damageDealt, int(m.status74c), -1, true);
        for (const std::size_t idx : pest.newlyInfectedIndices) {
          auto &nm = self->c.maintenance.at(neighborSlots[idx]);
          nm.status114 = 2u;
          nm.status118 = self->c.native.tick + game::simulation::kPe32PestilenceTickInterval;
          nm.status74c = m.status74c;
        }
        self->c.execution.at(a.ai.slot).dirtyValue = 1;
        return;
      }
      m.status114 = 0;
      m.status118 = 0;
      if (!m.status819 && !m.status744 && m.status8cd == 0)
        a.block723 = 0;
      if (!m.flight110 && m.status8cd == 0)
        a.block71c = 0;
      self->c.execution.at(a.ai.slot).dirtyValue = 1;
    };
    f.maintenance.bonusWork = [self](auto &a) {
      auto &exec = self->c.execution.at(a.ai.slot);
      exec.bonusMode124 = 0u;
      exec.dirtyValue = 1u;
      self->count(5);
    };
    f.maintenance.expireForm = [self](auto &a) {
      self->restoreCreatureForm(a, 0u);
    };
    // [IMPL] 0x00514040 (Creature::PulseLureAura) + 0x00515270 (sight/LOS):
    // pulses SPELL_50.SpellStrength (8) vs target intelligence every tick while Lure
    // (status780 > 0 with statusEffect == 50) is active to attract nearby non-wizard creatures.
    f.maintenance.repairStatus = [self](auto &a) { self->pulseLureAura(a); };
    // [IMPL] 0x0051ef60 (Creature::ForceOrnithopterLanding): forces landing when Ornithopter flight809 expires airborne.
    f.maintenance.repairFlight = [self](auto &a) { self->forceOrnithopterLanding(a); };
    // [OMITTED] 0x0049d070 (EffectManager::SpawnLifespanExpireVfx): pure vanish VFX when lifespan <= 30;
    // marker750 latch is already managed by maintainCreature.
    f.maintenance.activate = noop;
    // [OMITTED] 0x00485b10 (DebugLog::WriteRandomSeedTrace): developer debug trace guarded by 0x6e1f30.
    f.maintenance.diagnostic = noop;
    f.maintenance.color = [self](auto &a, auto op, unsigned key) {
      self->updateActorColor(a.ai.slot, op, key);
    };
    f.maintenance.upkeep = [self](auto &a) {
      if (a.ai.owner >= 0) {
        self->grantOwnerMana(
            a.ai.owner,
            unsigned(std::max<std::int32_t>(0, self->p->pe32StatusTick.manaPerPulse)), 0u);
      }
    };
    f.maintenance.health = [self](auto &a, int n, int owner, bool notify) {
      self->health(a, m::Entry::signedHealth, n, owner, -1, notify);
    };
    f.maintenance.drain = [self](auto &a, unsigned quantity) {
      self->drainActorMana(a, quantity);
    };
    f.maintenance.restoreMode = [self](auto &a, unsigned mode) {
      a.mode = mode;
      self->c.execution.at(a.ai.slot).dirtyValue = 1u;
    };
    f.maintenance.ownerEvent = [self](auto &a, unsigned owner) {
      self->c.execution.at(a.ai.slot).dirtyValue = 1u;
      if (owner < 8u && a.ai.visible[owner] == 0u)
        a.ai.visible[owner] = 1u;
      self->count(5);
    };
    f.maintenance.effect = [self](auto &, std::optional<unsigned> &, unsigned) {
      self->count(5);
    };
    f.maintenance.releaseEffect = [self](unsigned token) {
      self->releaseEffectToken(token);
    };
    f.maintenance.repairReference = [self](unsigned slot) {
      for (auto &mt : self->c.maintenance) {
        if (mt.status780 == 0u && mt.statusEffect == 50u)
          mt.statusEffect.reset();
      }
      self->repairPeers(slot);
    };
    f.maintenance.remove = [self](auto &a) { self->remove(a); };
    // [OMITTED] Dual VA in maintainCreature (0x00509e50):
    //   - lifespan == 0 (0x0050a20b -> 0x0051f5e0): clears animation889/8bd + Win32 wizard-defeat HUD/VFX (0x4da720/0x49d640).
    //   - Ornithopter expire (0x0050a631 -> 0x0049d400): pure smoke/poof VFX at creature fine center.
    f.maintenance.removeFromWorld = [self](auto &a) {
      auto &mt = self->c.maintenance.at(a.ai.slot);
      mt.animation889 = 0u;
      mt.animation8bd = 0u;
    };
    f.death.remove = [self](auto &a) { self->remove(a); };
    f.death.explode = [self](auto &a, int power, unsigned) {
      self->aoeDeathBurst(a, std::max(20, power), DamageKind::magic);
    };
    f.death.specialRemoval = [self](auto &a) {
      self->aoeDeathBurst(a, 35, DamageKind::fire);
    };
    f.death.registerCorpse = [self](auto &a) { self->recordCorpse(a); };
    // [IMPL] 0x0052af60 (CreatureManager::UnregisterCorpseListAndFlag): remove decayed corpse (corpseB == 4).
    f.death.releaseReference = [self](auto &a) { self->unregisterCorpse(a); };
    // [IMPL] 0x0050d695..0x0050d6f8 (deathBehavior gateFC upkeep contribution accounting via 0x00416d80).
    f.death.releaseUpkeep = [self](auto &a) { self->releaseUpkeepContribution(a); };
    f.death.releaseOccupancy = [self](auto &a, auto q) {
      cs::NativeCreatureGeometry g(self->c, self->p->native);
      g.reserve(a, q, false);
    };
    f.autonomy.geometry.hazardOffsets = m::originalHazardOffsets;
    f.autonomy.geometry.escapeOffsets = m::originalEscapeOffsets;
    f.autonomy.geometry.retreatOffsets = m::originalRetreatOffsets;
    f.autonomy.geometry.routeOffsets = m::originalRouteOffsets;
    f.autonomy.geometry.hazardous = [self](const auto &a, auto q) {
      return self->isCellHazardous(a, q);
    };
    f.autonomy.geometry.objectReachable = [self](const auto &a, auto from, auto to) {
      if (m::creatureDistance(from, to, self->c.world.dimensions) > 24)
        return false;
      cs::NativeCreatureGeometry g(self->c, self->p->native);
      return g.legal(a, to);
    };
    f.autonomy.geometry.lineOfSight = [self](const auto &a, auto target) {
      if(!self->c.native.ownerVisibility)return true;
      return cs::nativePointSight(self->c,self->p->native,a.ai.slot,target);
    };
    f.autonomy.geometry.threatReaches = [self](const auto &a, const auto &threat) {
      return self->threatReachesActor(a, threat);
    };
    f.autonomy.prepareInteraction = [self](auto &a) {
      a.ai.marker = 0u;
      a.routePhase = 0u;
      self->c.execution.at(a.ai.slot).displacementActive = 0u;
      if (a.ai.target >= 0 && unsigned(a.ai.target) < self->c.world.creatures.size()) {
        self->orientActorToward(a, self->c.world.creatures.at(unsigned(a.ai.target)).ai.position);
      }
    };
    f.autonomy.useInventory = [self](auto &a, auto &entry) {
      if (!entry.available || !entry.count)
        return;
      if (entry.kind <= 6 && entry.magnitude > 0) {
        self->health(a, m::Entry::signedHealth, int(entry.magnitude),
                     a.ai.owner, int(a.ai.slot), false);
      } else if (entry.kind == 19 && entry.magnitude > 0) {
        self->grantOwnerMana(a.ai.owner, entry.magnitude, 0);
      }
      --entry.count;
      self->count(5);
    };
    f.autonomy.refreshInventory = [self](unsigned slot) {
      if (slot >= self->c.world.creatures.size())
        return;
      auto &actor = self->c.world.creatures[slot];
      std::uint32_t liveItems = 0u;
      for (auto &entry : actor.inventory) {
        if (entry.available && entry.count > 0u)
          ++liveItems;
        else if (entry.count == 0u)
          entry.available = 0u;
      }
      actor.inventoryCount = liveItems;
      self->c.execution.at(slot).dirtyValue = 1u;
    };
    f.autonomy.orient = [self](m::Cell target) {
      if (!self->c.world.creatures.empty()) {
        auto &w0 = self->c.world.creatures.front();
        if (w0.ai.active)
          self->orientActorToward(w0, target);
      }
    };
    f.autonomy.changeHealth = [self](auto &a, int n) {
      self->health(a, m::Entry::signedHealth, n);
    };
    f.region = [self](const auto &a) { return self->resolveActorRegion(a); };
    f.ownerWork = [self](auto &a) {
      // Chaos.exe strategicCreatureWork (0x005210e0): periodic autonomous target
      // acquisition (enemyRadius * 2 / ranged range) and idle roaming (roamRange / roamInterval)
      // for Wandering / controller-less creatures.
      if (!self->commands || !a.ai.active || !a.ai.health ||
          m::isWizardKind(a.ai.kind) || a.ai.type == 22u ||
          a.ai.motion || a.block7c || a.block723 || a.block71c || a.blockDE3 ||
          a.ai.behavior == 5u || a.ai.behavior == 6u ||
          a.ai.behavior == 8u || a.ai.behavior == 15u || a.ai.behavior == 16u) {
        return;
      }
      if (a.ai.owner < 0 || a.ai.owner >= 8)
        return;
      auto &exec = self->c.execution.at(a.ai.slot);
      if (a.region < 0 && !self->c.native.regions.empty())
        a.region = self->resolveActorRegion(a);

      // 1. Acquire nearest visible hostile within enemyRadius * 2 or ranged FireRange * 2.
      const m::AutonomousCreature *nearest = nullptr;
      int bestDist = INT32_MAX;
      for (const auto &b : self->c.world.creatures) {
        if (!b.ai.active || !b.ai.health || b.ai.slot == a.ai.slot ||
            b.ai.owner < 0 || b.ai.owner >= 8 ||
            self->c.world.relation[unsigned(a.ai.owner)][unsigned(b.ai.owner)] ||
            !b.ai.visible[unsigned(a.ai.owner)]) {
          continue;
        }
        const int dist = m::creatureDistance(a.ai.position, b.ai.position,
                                             self->c.world.dimensions);
        if (dist < bestDist) {
          nearest = &b;
          bestDist = dist;
        }
      }
      if (nearest) {
        const int radius = a.ai.enemyRadius.at(nearest->ai.type) + exec.fearBias;
        const int aggroDist =
            std::max(radius > 0 ? radius * 2 : 0,
                     (a.ai.ranged && a.rangedDistance > 0) ? a.rangedDistance * 2 : 0);
        if (aggroDist > 0 && bestDist <= aggroDist && a.ai.behavior == 1u) {
          (void)self->commands->target(a, std::int32_t(nearest->ai.slot));
          return;
        }
      }

      // 2. Idle wandering patrol within roamRange of roamHome (behavior 2).
      if (a.ai.behavior != 1u || exec.roamRange <= 0)
        return;
      if (exec.roamCooldown > 0)
        exec.roamCooldown = std::max(0, exec.roamCooldown - 90);
      if (exec.roamCooldown > 0)
        return;

      cs::NativeCreatureGeometry geom(self->c, self->p->native);
      const auto dims = self->c.world.dimensions;
      const m::Cell home = (exec.roamHome.x > 0 || exec.roamHome.y > 0)
                               ? exec.roamHome
                               : a.ai.position;
      const int maxSpan = std::clamp(exec.roamRange, 1, 8);
      for (int attempt = 0; attempt < 12; ++attempt) {
        const unsigned r = m::nextRandom(self->c.native.random);
        const int dx = int(r % unsigned(maxSpan * 2 + 1)) - maxSpan;
        const int dy = int((r >> 8) % unsigned(maxSpan * 2 + 1)) - maxSpan;
        if (dx == 0 && dy == 0)
          continue;
        const m::Cell cand{
            std::clamp(home.x + dx, 1, std::max(1, dims.x - 2)),
            std::clamp(home.y + dy, 1, std::max(1, dims.y - 2)),
            home.z};
        if (cand == a.ai.position)
          continue;
        if (geom.legal(a, cand) && (a.ai.flying != 0 || geom.ground(a, cand))) {
          self->commands->move(a, cand);
          exec.roamCooldown = exec.roamInterval;
          return;
        }
      }
    };
    return f;
  }
};
} // namespace
void resetVeterancy(cs::Continuation &c, unsigned slot) {
  const auto at = xpOffset(c, slot);
  put(c.backend, at, c.generations.at(slot));
  put(c.backend, at + 4, 0);
}
void resetCombatSlot(cs::Continuation &c, unsigned slot, unsigned maxHealth) {
  const auto base = 8 + slot * healthWords * 4;
  for (unsigned w = 0; w < healthWords; ++w)
    put(c.backend, base + w * 4, 0u);
  put(c.backend, base, maxHealth);
  put(c.backend, base + 4, 14u);
  put(c.backend, base + 16, 255u);
  if (c.backend.size() >= 8 && std::equal(c.backend.begin(), c.backend.begin() + 8, "MNMECB02"))
    resetVeterancy(c, slot);
}
void initializeVeterancy(cs::Continuation &c) {
  checkBackend(c, false);
  std::copy_n("MNMECB02", 8, c.backend.begin());
  c.backend.resize(xpOffset(c, unsigned(c.world.creatures.size())));
  for (unsigned i = 0; i < c.world.creatures.size(); ++i)
    resetVeterancy(c, i);
}
std::optional<Veterancy> veterancy(const cs::Continuation &c, game::Handle id) {
  if (id.slot >= c.generations.size() || c.generations[id.slot] != id.generation ||
      !isCombatCreature(c.world.creatures.at(id.slot).ai.type) || c.backend.size() == xpOffset(c, 0))
    return {};
  checkBackend(c, true);
  const auto xp = get(c.backend, xpOffset(c, id.slot) + 4);
  // Short-battle distinctions only. Never set the original Lord/King bonus mode.
  constexpr unsigned thresholds[] = {20, 50, 100};
  unsigned rank = 0;
  while (rank < std::size(thresholds) && xp >= thresholds[rank])
    ++rank;
  return Veterancy{xp, rank, rank == std::size(thresholds) ? 0u : thresholds[rank]};
}
unsigned pe32CreatureRank(const cs::Continuation &c, const Profile &p, game::Handle id) {
  if (id.slot >= c.generations.size() || c.generations[id.slot] != id.generation ||
      c.backend.size() == xpOffset(c, 0))
    return 0u;
  const auto &actor = c.world.creatures.at(id.slot);
  if (!actor.ai.active || !actor.ai.health || !game::pe32IsRankEligibleSpecies(actor.ai.type) ||
      actor.ai.type >= p.pe32SpeciesRankThresholds.size())
    return 0u;
  const auto &th = p.pe32SpeciesRankThresholds[actor.ai.type];
  if (th.lordXp <= 0)
    return 0u;
  checkBackend(c, true);
  const auto xp = static_cast<std::int32_t>(
      std::min<unsigned>(get(c.backend, xpOffset(c, id.slot) + 4), 0x7fffffffu));
  unsigned rank = game::pe32PromoteCreatureRank(
      0u, xp, th.lordXp, th.kingXp, /*speciesKingAlreadyExists=*/false, actor.ai.type, true);
  if (rank == 1u && th.kingXp > 0 && xp > th.kingXp) {
    // Unique King per species guard (0x006def78): earliest living creature of this species
    // exceeding kingXp holds King rank; subsequent ones remain Lord.
    bool earlierKing = false;
    for (unsigned i = 0; i < id.slot; ++i) {
      const auto &other = c.world.creatures[i];
      if (!other.ai.active || !other.ai.health || other.ai.type != actor.ai.type)
        continue;
      const auto otherXp = static_cast<std::int32_t>(
          std::min<unsigned>(get(c.backend, xpOffset(c, i) + 4), 0x7fffffffu));
      if (otherXp > th.kingXp) {
        earlierKing = true;
        break;
      }
    }
    rank = game::pe32PromoteCreatureRank(1u, xp, th.lordXp, th.kingXp, earlierKing,
                                         actor.ai.type, true);
  }
  return rank;
}
bool grantPe32TrapPromotion(cs::Continuation &c, const Profile &p, game::Handle id,
                            game::Pe32TrapPromotion mode) {
  if (mode == game::Pe32TrapPromotion::Common || id.slot >= c.generations.size() ||
      c.generations[id.slot] != id.generation) {
    return false;
  }
  const auto &actor = c.world.creatures.at(id.slot);
  if (!actor.ai.active || !actor.ai.health || !isCombatCreature(actor.ai.type) ||
      !game::pe32IsRankEligibleSpecies(actor.ai.type) ||
      actor.ai.type >= p.pe32SpeciesRankThresholds.size()) {
    return false;
  }
  const auto &th = p.pe32SpeciesRankThresholds[actor.ai.type];
  if (th.lordXp <= 0)
    return false;
  if (c.backend.size() == xpOffset(c, 0))
    initializeVeterancy(c);
  checkBackend(c, true);
  const std::int32_t currentRank = static_cast<std::int32_t>(pe32CreatureRank(c, p, id));
  const auto grants = game::pe32TrapPromotionXpGrants(
      static_cast<std::int32_t>(actor.ai.type), currentRank, mode, th.lordXp, th.kingXp);
  if (grants.empty())
    return false;
  const auto at = xpOffset(c, id.slot) + 4;
  unsigned xp = get(c.backend, at);
  for (std::int32_t delta : grants) {
    if (delta <= 0)
      continue;
    const unsigned add = static_cast<unsigned>(delta);
    xp = (add > 0xffffffffu - xp) ? 0xffffffffu : (xp + add);
  }
  put(c.backend, at, xp);
  const unsigned newRank = pe32CreatureRank(c, p, id);
  if (newRank > static_cast<unsigned>(currentRank))
    applyPe32CreatureRankPromotion(c, p, id.slot, static_cast<unsigned>(currentRank), newRank);
  return true;
}
Statistics statistics(const cs::Continuation &c) {
  Statistics s;
  unsigned *out[] = {&s.hits,       &s.damage, &s.stuns,
                     &s.knockbacks, &s.deaths, &s.cues};
  for (unsigned i = 0; i < 6; ++i)
    *out[i] = get(c.backend, statsOffset(c) + 4 * i);
  return s;
}
cs::NativeConsequenceFactory consequences(const Profile &p) {
  auto owned = std::make_shared<const Profile>(p);
  return [owned](auto &c) {
    auto fx = std::make_shared<Combat>(c, owned);
    return fx->services(fx);
  };
}
std::shared_ptr<const cs::Runtime> runtime(const Profile &p,cs::NativeOwnerTaskVerifier verifier, WizardVerifier wizardVerifier) {
  auto lower=consequences(p);
  const auto owned=std::make_shared<const Profile>(p);
  cs::NativeConsequenceFactory checked=[lower,verifier,owned,wizardVerifier](auto &c){
    auto fx=lower(c);
    fx.verifyOwnerTask=verifier;
    auto baseWorldWork=fx.worldWork;
    auto basePostWorldWork=fx.postCreatureWorldWork;
    if(c.native.wizards){
      const auto effects=fx;
      // PE32 World::Update (0x0046afc0): wizard controllers & mana regen run before
      // creature pool/pathfinding (Phases 9..10); spells, missiles & world objects
      // run after creatures (Phases 15..19); FOW visibility runs after spells (Phase 23).
      fx.worldWork=[&c,owned,effects,baseWorldWork](auto &commands){
        if(baseWorldWork)baseWorldWork(commands);
        advanceWizardPreCreature(c,*owned,commands,effects);
      };
      fx.postCreatureWorldWork=[&c,owned,effects,basePostWorldWork,wizardVerifier](auto &commands){
        advanceWizardPostCreatureSpells(c,*owned,commands,effects);
        if(basePostWorldWork)basePostWorldWork(commands);
        if(wizardVerifier)wizardVerifier(c);
      };
      fx.refreshVisibilityAfterPostWork=true;
    }
    return fx;
  };
  auto providers = cs::nativeProviders(p.native, std::move(checked));
  return std::make_shared<const cs::Runtime>(
      p.initial, p.bytes, [providers, owned, lower](cs::Continuation &c) {
        auto hooks = providers(c);
        if (c.native.wizards && c.world.human[0])
          hooks.cast = [&c, owned, lower](auto &commands, const auto &intent) {
            auto fx = lower(c);
            if (fx.bindCommands)
              fx.bindCommands(commands);
            castPlayerSpell(c, *owned, commands, fx, intent);
          };
        return hooks;
      }, [enabled = isVeterancyBattle(p.bytes), owned](const auto &c) {
        checkBackend(c, enabled);
        if (!owned->dynamicSpecies.empty() && c.native.worldSummonGenerations) {
          for (unsigned i = 0; i < c.world.creatures.size(); ++i) {
            if (!(*c.native.worldSummonGenerations)[i])
              continue;
            const auto &a = c.world.creatures[i];
            const auto it = owned->dynamicSpecies.find(a.ai.type);
            need(it != owned->dynamicSpecies.end(),
                 "dynamic summon species not in battle roster");
            const auto &sp = it->second;
            const unsigned lordMaxHp = unsigned(std::max<std::int32_t>(
                1, game::pe32ApplyCreatureRankBooster(int(sp.maximumHealth), 1u,
                                                      owned->pe32ManaSystemRules)));
            const unsigned kingMaxHp = unsigned(std::max<std::int32_t>(
                1, game::pe32ApplyCreatureRankBooster(int(sp.maximumHealth), 2u,
                                                      owned->pe32ManaSystemRules)));
            const bool validMaxHp = a.ai.maximumHealth == sp.maximumHealth ||
                                    (enabled && (a.ai.maximumHealth == lordMaxHp ||
                                                 a.ai.maximumHealth == kingMaxHp));
            need(validMaxHp &&
                     a.width == unsigned(sp.nativeType.width) &&
                     a.height == unsigned(sp.nativeType.height) &&
                     a.movementKind == unsigned(sp.nativeType.movementKind) &&
                     a.ai.hth == sp.hth,
                 "dynamic summon slot profile mismatch");
          }
        }
      });
}
game::CreatureRuleSession create(const Profile &p, unsigned seed,cs::NativeOwnerTaskVerifier verifier, WizardVerifier wizardVerifier) {
  return {runtime(p,std::move(verifier),std::move(wizardVerifier)), p.bytes, seed, unsigned(p.initial.world.creatures.size())};
}
cs::LiveSession createLive(const Profile &p, unsigned seed,cs::NativeOwnerTaskVerifier verifier, WizardVerifier wizardVerifier) {
  return {runtime(p,std::move(verifier),std::move(wizardVerifier)), seed};
}
unsigned addWorldObject(cs::Continuation &c, cs::NativeWorldObject object) {
  const auto d = c.world.dimensions;
  need(c.native.worldObjects.size() < 128, "world objects capacity reached");
  need(object.position.x >= 0 && object.position.x < d.x &&
           object.position.y >= 0 && object.position.y < d.y &&
           object.position.z >= 0 && object.position.z < d.z,
       "world object position out of bounds");
  need(object.health <= object.maximumHealth && object.maximumHealth <= 100000 &&
           object.magnitude <= 100000 && object.spellGrant < 104 &&
           object.owner >= -1 && object.owner < 8,
       "world object parameters out of bounds");
  object.id = unsigned(c.native.worldObjects.size());
  object.active = true;
  if ((object.category == cs::NativeWorldObjectKind::destructible ||
       object.category == cs::NativeWorldObjectKind::chest) &&
      c.actions.objects.heads.size() == std::size_t(d.x) * d.y * d.z &&
      c.actions.objects.objects.size() < 128) {
    const unsigned actionKind = object.objectType ? object.objectType : 62u;
    const auto idx = cellIndex(d, object.position);
    const std::uint16_t slot = std::uint16_t(c.actions.objects.objects.size());
    c.actions.objects.objects.push_back({actionKind, c.actions.objects.heads[idx]});
    c.actions.objects.heads[idx] = slot;
  }
  c.native.worldObjects.push_back(object);
  return object.id;
}
bool damageWorldObject(cs::Continuation &c, unsigned objectId, unsigned amount) {
  if (objectId >= c.native.worldObjects.size())
    return false;
  auto &obj = c.native.worldObjects[objectId];
  if (!obj.active || obj.category != cs::NativeWorldObjectKind::destructible)
    return false;
  if (amount >= obj.health) {
    obj.health = 0;
    obj.active = false;
    unlinkActionObject(c, obj.position, obj.objectType ? obj.objectType : 62u);
    if (obj.magnitude > 0 && c.native.worldObjects.size() < 128) {
      cs::NativeWorldObject drop;
      drop.category = obj.spellGrant > 0 ? cs::NativeWorldObjectKind::talisman
                                         : cs::NativeWorldObjectKind::food;
      drop.objectType = obj.spellGrant > 0 ? 20u : 0u;
      drop.position = obj.position;
      drop.magnitude = obj.magnitude;
      drop.spellGrant = obj.spellGrant;
      addWorldObject(c, drop);
    }
    return true;
  }
  obj.health -= amount;
  return false;
}
void addObservationPoint(cs::Continuation &c,
                         const cs::NativeObservationPoint &point) {
  const auto d = c.world.dimensions;
  need(c.native.observationPoints.size() < 64, "observation points capacity reached");
  need(point.position.x >= 0 && point.position.x < d.x &&
           point.position.y >= 0 && point.position.y < d.y &&
           point.position.z >= 0 && point.position.z < d.z &&
           point.owner >= 0 && point.owner < 8 &&
           point.range >= 0 && point.range <= 128 &&
           point.remaining <= 1000000,
       "observation point out of bounds");
  c.native.observationPoints.push_back(point);
}
bool cellObservedByOwner(const cs::Continuation &c, const Profile &p, int owner,
                         cs::model::Cell cell) {
  return cs::nativeCellObservedByOwner(c, p.native, owner, cell);
}
bool canPe32ActorFireRanged(const cs::Continuation &c, const Profile &p,
                            unsigned slot) {
  if (slot >= c.world.creatures.size() || slot >= c.execution.size())
    return false;
  const auto &a = c.world.creatures[slot];
  if (!a.ai.active || !a.ai.health)
    return false;
  const auto &e = c.execution[slot];
  game::simulation::Pe32CreatureSpeciesTraits traits{};
  traits.speciesId = int(a.ai.type);
  traits.fireRange = int(a.rangedDistance);
  game::simulation::Pe32CreatureStatusState st{};
  st.alive = true;
  st.airborne = a.ai.flying != 0;
  st.nextRangedTick = e.rangedDeadline;
  st.rangedBlockFlag = a.ai.readiness != 0;
  st.actionLocked = a.ai.motion != 0;
  (void)p;
  return game::simulation::CanFirePe32Ranged(st, traits, c.native.tick);
}
game::simulation::Pe32BehaviorTransitionResult applyPe32BehaviorTransition(
    cs::Continuation &c, unsigned slot,
    game::simulation::Pe32BehaviorState requested) {
  game::simulation::Pe32BehaviorTransitionResult empty{};
  if (slot >= c.world.creatures.size())
    return empty;
  auto &a = c.world.creatures[slot];
  game::simulation::Pe32CreatureStatusState st{};
  st.alive = a.ai.active && a.ai.health > 0u;
  st.actionLocked = a.ai.motion != 0;
  st.currentState = static_cast<game::simulation::Pe32BehaviorState>(a.ai.behavior);
  st.pendingState = static_cast<game::simulation::Pe32BehaviorState>(a.ai.pending);
  const auto res = game::simulation::SetPe32BehaviorState(st, requested);
  a.ai.behavior = static_cast<unsigned>(st.currentState);
  a.ai.pending = static_cast<unsigned>(st.pendingState);
  return res;
}
bool hasActiveArtifactEffect(const cs::Continuation &c, unsigned actorSlot,
                             unsigned objectId) {
  auto state = findAux(&c);
  if (!state || actorSlot >= state->actorArtifacts.size())
    return false;
  for (const auto &eff : state->actorArtifacts[actorSlot]) {
    if (eff.objectId == objectId && eff.remainingTicks > 0u)
      return true;
  }
  return false;
}
void clearActorArtifactEffects(const cs::Continuation &c, unsigned actorSlot) {
  auto state = findAux(&c);
  if (!state)
    return;
  if (actorSlot < state->actorArtifacts.size())
    state->actorArtifacts[actorSlot].clear();
}
std::optional<cs::model::Cell> findNearestRegisteredCorpse(const cs::Continuation &c,
                                                           cs::model::Cell aim,
                                                           unsigned maxRadius) {
  std::optional<cs::model::Cell> best;
  unsigned bestDist = maxRadius + 1u;
  auto consider = [&](m::Cell pos) {
    const unsigned dxy = unsigned(std::max(std::abs(pos.x - aim.x),
                                           std::abs(pos.y - aim.y)));
    const unsigned dz = unsigned(std::abs(pos.z - aim.z));
    if (dxy <= maxRadius && dz <= 4u && dxy < bestDist) {
      bestDist = dxy;
      best = pos;
    }
  };
  if (auto state = findAux(&c)) {
    for (const auto &corpse : state->corpses)
      consider(corpse.position);
  }
  for (const auto &a : c.world.creatures) {
    if (a.ai.active && a.ai.health == 0u &&
        (a.ai.corpseA != 0u || a.ai.corpseB != 0u) &&
        isCombatCreature(a.ai.type)) {
      consider(a.ai.position);
    }
  }
  return best;
}
bool consumeRegisteredCorpse(cs::Continuation &c, cs::model::Cell pos,
                             cs::model::OwnedCreatureCommands *commands) {
  bool consumed = false;
  std::optional<std::pair<unsigned, unsigned>> removedSlotGen;
  if (auto state = findAux(&c)) {
    for (auto it = state->corpses.begin(); it != state->corpses.end(); ++it) {
      if (it->position == pos) {
        removedSlotGen = {it->slot, it->generation};
        state->corpses.erase(it);
        consumed = true;
        break;
      }
    }
  }
  for (auto &a : c.world.creatures) {
    const bool matchesSlot =
        removedSlotGen && a.ai.slot == removedSlotGen->first &&
        a.ai.slot < c.generations.size() &&
        c.generations[a.ai.slot] == removedSlotGen->second;
    const bool matchesLiveCorpse =
        a.ai.active && a.ai.health == 0u &&
        (a.ai.corpseA != 0u || a.ai.corpseB != 0u) &&
        isCombatCreature(a.ai.type) && a.ai.position == pos;
    if (matchesSlot || matchesLiveCorpse) {
      a.ai.active = false;
      a.ai.motion = false;
      a.ai.corpseA = 0u;
      a.ai.corpseB = 4u;
      for (auto &peer : c.world.creatures) {
        if (peer.ai.active && peer.ai.target == int(a.ai.slot)) {
          if (commands)
            commands->reset(peer);
          else
            peer.ai.target = -1;
        }
      }
      consumed = true;
      break;
    }
  }
  return consumed;
}
std::vector<CollectedScrollEvent> collectedScrollEvents(const cs::Continuation &c) {
  auto state = findAux(&c);
  if (!state)
    return {};
  return state->scrollEvents;
}
std::optional<unsigned> lastCollectedScrollId(const cs::Continuation &c) {
  auto state = findAux(&c);
  if (!state || state->scrollEvents.empty())
    return std::nullopt;
  return state->scrollEvents.back().scrollId;
}
std::vector<cs::model::Cell> registeredCorpseCells(const cs::Continuation &c) {
  std::vector<cs::model::Cell> out;
  std::vector<std::pair<unsigned, unsigned>> seenSlots;
  if (auto state = findAux(&c)) {
    out.reserve(state->corpses.size());
    for (const auto &corpse : state->corpses) {
      out.push_back(corpse.position);
      seenSlots.push_back({corpse.slot, corpse.generation});
    }
  }
  for (const auto &a : c.world.creatures) {
    if (!a.ai.active || a.ai.health != 0u ||
        (a.ai.corpseA == 0u && a.ai.corpseB == 0u) ||
        !isCombatCreature(a.ai.type))
      continue;
    const unsigned gen =
        a.ai.slot < c.generations.size() ? c.generations[a.ai.slot] : 0u;
    const bool alreadySeen = std::any_of(
        seenSlots.begin(), seenSlots.end(),
        [&](const auto &sg) { return sg.first == a.ai.slot && sg.second == gen; });
    if (!alreadySeen)
      out.push_back(a.ai.position);
  }
  return out;
}
bool activateInventoryArtifact(cs::Continuation &c, const Profile &p,
                               cs::model::OwnedCreatureCommands &commands,
                               unsigned actorSlot, unsigned invIndex) {
  auto owned = std::make_shared<const Profile>(p);
  Combat combat(c, std::move(owned));
  combat.setCommands(&commands);
  return combat.activateInventorySlot(actorSlot, invIndex);
}
bool activateInventoryArtifact(cs::LiveSession &session, const Profile &p,
                               unsigned actorSlot, unsigned invIndex) {
  bool activated = false;
  session.mutateWithCommands(
      [&](cs::Continuation &c, cs::model::OwnedCreatureCommands &commands) {
        activated = activateInventoryArtifact(c, p, commands, actorSlot, invIndex);
      });
  return activated;
}
void recordSimulationCue(const cs::Continuation &c, SimulationAudioCue cue) {
  auto state = getOrCreateAux(&c);
  if (!state)
    return;
  std::lock_guard<std::mutex> lock(auxRegistryMutex());
  if (cue.seq == 0u)
    cue.seq = state->nextCueSeq++;
  else if (cue.seq >= state->nextCueSeq)
    state->nextCueSeq = cue.seq + 1u;
  if (state->simulationCues.size() >= 256u) {
    state->simulationCues.erase(state->simulationCues.begin(),
                                state->simulationCues.begin() + 64);
  }
  state->simulationCues.push_back(cue);
}
std::vector<SimulationAudioCue> simulationCues(const cs::Continuation &c) {
  auto state = findAux(&c);
  if (!state)
    return {};
  std::lock_guard<std::mutex> lock(auxRegistryMutex());
  return state->simulationCues;
}
std::vector<SimulationAudioCue> drainSimulationCues(const cs::Continuation &c) {
  auto state = findAux(&c);
  if (!state)
    return {};
  std::lock_guard<std::mutex> lock(auxRegistryMutex());
  if (state->simulationCues.empty())
    return {};
  std::vector<SimulationAudioCue> out;
  out.swap(state->simulationCues);
  return out;
}
std::uint32_t actorColorMask(const cs::Continuation &c, unsigned slot) {
  auto state = findAux(&c);
  if (!state)
    return 0u;
  std::lock_guard<std::mutex> lock(auxRegistryMutex());
  if (slot >= state->actorColorMasks.size())
    return 0u;
  return state->actorColorMasks[slot];
}
} // namespace mnm::encounter
