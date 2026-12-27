#include "combat_internal.hpp"
#include "../../game/simulation/pe32_spell_parity.hpp"
#include "../command-session/native_owner_visibility.hpp"
#include <algorithm>
#include <mutex>
#include <tuple>
#include <unordered_map>

namespace mnm::encounter::combat_detail {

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

constexpr unsigned kPickupTrailerHeaderBytes = 20u;
constexpr unsigned kPickupTrailerEntryBytes = 56u;

void savePickupsToBackend(cs::Continuation &c,
                          const std::vector<ActiveArtifactPickup> &pickups,
                          std::uint64_t nextPickupId) {
  const unsigned base = backendBaseSize(c);
  if (c.backend.size() < base)
    return;
  if (pickups.empty() && nextPickupId <= 1u) {
    c.backend.resize(base);
    return;
  }
  const unsigned count = static_cast<unsigned>(std::min<std::size_t>(pickups.size(), 64u));
  c.backend.resize(base + kPickupTrailerHeaderBytes + count * kPickupTrailerEntryBytes);
  c.backend[base + 0u] = 'P';
  c.backend[base + 1u] = 'K';
  c.backend[base + 2u] = 'U';
  c.backend[base + 3u] = 'P';
  put(c.backend, base + 4u, 1u);
  put(c.backend, base + 8u, static_cast<unsigned>(nextPickupId & 0xffffffffu));
  put(c.backend, base + 12u, static_cast<unsigned>((nextPickupId >> 32) & 0xffffffffu));
  put(c.backend, base + 16u, count);
  for (unsigned i = 0u; i < count; ++i) {
    const auto &pk = pickups[i];
    const unsigned at = base + kPickupTrailerHeaderBytes + i * kPickupTrailerEntryBytes;
    put(c.backend, at + 0u, static_cast<unsigned>(pk.id & 0xffffffffu));
    put(c.backend, at + 4u, static_cast<unsigned>((pk.id >> 32) & 0xffffffffu));
    put(c.backend, at + 8u, static_cast<unsigned>(pk.kind));
    put(c.backend, at + 12u, static_cast<unsigned>(pk.phase));
    put(c.backend, at + 16u, pk.objectType);
    put(c.backend, at + 20u, pk.magnitude);
    put(c.backend, at + 24u, pk.spellGrant);
    put(c.backend, at + 28u, pk.charges);
    put(c.backend, at + 32u, pk.carrierSlot);
    put(c.backend, at + 36u, pk.wizardSlot);
    put(c.backend, at + 40u, static_cast<unsigned>(pk.owner));
    put(c.backend, at + 44u, pk.phaseTick);
    put(c.backend, at + 48u, pk.totalTick);
    put(c.backend, at + 52u, pk.bitesApplied);
  }
}

bool loadPickupsFromBackend(const cs::Continuation &c,
                            std::vector<ActiveArtifactPickup> &pickups,
                            std::uint64_t &nextPickupId) {
  pickups.clear();
  const unsigned base = backendBaseSize(c);
  if (c.backend.size() < base + kPickupTrailerHeaderBytes)
    return false;
  if (c.backend[base + 0u] != 'P' || c.backend[base + 1u] != 'K' ||
      c.backend[base + 2u] != 'U' || c.backend[base + 3u] != 'P') {
    return false;
  }
  const unsigned version = get(c.backend, base + 4u);
  if (version != 1u)
    return false;
  const std::uint64_t idLo = get(c.backend, base + 8u);
  const std::uint64_t idHi = get(c.backend, base + 12u);
  const unsigned count = get(c.backend, base + 16u);
  if (count > 64u ||
      c.backend.size() != base + kPickupTrailerHeaderBytes + count * kPickupTrailerEntryBytes) {
    return false;
  }
  nextPickupId = idLo | (idHi << 32);
  pickups.reserve(count);
  for (unsigned i = 0u; i < count; ++i) {
    const unsigned at = base + kPickupTrailerHeaderBytes + i * kPickupTrailerEntryBytes;
    ActiveArtifactPickup pk;
    pk.id = static_cast<std::uint64_t>(get(c.backend, at + 0u)) |
            (static_cast<std::uint64_t>(get(c.backend, at + 4u)) << 32);
    const unsigned kindRaw = get(c.backend, at + 8u);
    const unsigned phaseRaw = get(c.backend, at + 12u);
    const bool validKind =
        kindRaw == static_cast<unsigned>(ArtifactPickupKind::eatFood) ||
        kindRaw == static_cast<unsigned>(ArtifactPickupKind::objectTeleport) ||
        kindRaw == static_cast<unsigned>(ArtifactPickupKind::wizardPickup);
    if (!validKind || phaseRaw > 4u)
      return false;
    pk.kind = static_cast<ArtifactPickupKind>(kindRaw);
    pk.phase = static_cast<ArtifactPickupPhase>(phaseRaw);
    pk.objectType = get(c.backend, at + 16u);
    pk.magnitude = get(c.backend, at + 20u);
    pk.spellGrant = get(c.backend, at + 24u);
    pk.charges = get(c.backend, at + 28u);
    pk.carrierSlot = get(c.backend, at + 32u);
    pk.wizardSlot = get(c.backend, at + 36u);
    pk.owner = static_cast<int>(get(c.backend, at + 40u));
    if (pk.owner < -1 || pk.owner >= 8)
      return false;
    pk.phaseTick = get(c.backend, at + 44u);
    pk.totalTick = get(c.backend, at + 48u);
    pk.bitesApplied = get(c.backend, at + 52u);
    pickups.push_back(pk);
  }
  return true;
}

void checkBackend(const cs::Continuation &c, bool enabled) {
  const auto count = unsigned(c.world.creatures.size());
  const unsigned base = xpOffset(c, enabled ? count : 0);
  need(c.backend.size() >= base &&
           std::equal(c.backend.begin(), c.backend.begin() + 8, enabled ? "MNMECB02" : "MNMECB01"),
       "encounter backend version");
  if (c.backend.size() > base) {
    std::vector<ActiveArtifactPickup> tmp;
    std::uint64_t nextId = 1u;
    need(loadPickupsFromBackend(c, tmp, nextId), "encounter backend pickup trailer");
  }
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

namespace {
std::unordered_map<std::uint64_t, std::shared_ptr<EncounterSessionAux>> &
auxRegistryMap() {
  static std::unordered_map<std::uint64_t, std::shared_ptr<EncounterSessionAux>> map;
  return map;
}
std::uint64_t &auxTouchCounter() {
  static std::uint64_t seq = 0u;
  return seq;
}
} // namespace

std::mutex &auxRegistryMutex() {
  static std::mutex mu;
  return mu;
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

} // namespace mnm::encounter::combat_detail

namespace mnm::encounter {
using namespace combat_detail;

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
  // Exact Chaos.exe 0x00516512..0x0051653e: stunned/special mode, levitated non-flier
  // (+0x798 / status819 without flight capability or animationKind==3), and blockDE3 block ranged fire.
  if (a.mode != 0u || a.blockDE3 != 0u)
    return false;
  const bool levitated =
      (a.form != 0u) ||
      (slot < c.maintenance.size() && c.maintenance[slot].status819 > 0u);
  if (levitated && !a.formCapability && a.animationKind != 3u)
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
    if (dxy > maxRadius || dz > 4u)
      return;
    const bool better =
        !best.has_value() || dxy < bestDist ||
        (dxy == bestDist &&
         std::tie(pos.z, pos.y, pos.x) < std::tie(best->z, best->y, best->x));
    if (better) {
      bestDist = dxy;
      best = pos;
    }
  };
  if (auto state = findAux(&c)) {
    for (const auto &corpse : state->corpses) {
      if (corpse.slot < c.world.creatures.size() &&
          corpse.slot < c.generations.size()) {
        const auto &a = c.world.creatures[corpse.slot];
        if (c.generations[corpse.slot] != corpse.generation ||
            a.ai.health > 0u || a.ai.corpseB == 4u) {
          continue; // Stale aux corpse from a recycled/decayed slot
        }
      }
      consider(corpse.position);
    }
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
std::vector<ActiveArtifactPickup> activeArtifactPickups(const cs::Continuation &c) {
  std::vector<ActiveArtifactPickup> persisted;
  std::uint64_t nextId = 1u;
  if (loadPickupsFromBackend(c, persisted, nextId))
    return persisted;
  auto state = findAux(&c);
  if (!state)
    return {};
  std::lock_guard<std::mutex> lock(auxRegistryMutex());
  return state->activePickups;
}
std::vector<CollectedScrollEvent> collectedScrollEvents(const cs::Continuation &c) {
  auto state = findAux(&c);
  if (!state)
    return {};
  return state->scrollEvents;
}
game::Pe32SpellJournalState spellJournalState(const cs::Continuation &c) {
  auto state = findAux(&c);
  if (!state)
    return {};
  std::lock_guard<std::mutex> lock(auxRegistryMutex());
  return state->spellJournal;
}
bool recordAuraSpellJournalDiscovery(const cs::Continuation &c, unsigned spellId,
                                     bool isLocalPlayerTarget,
                                     unsigned targetSlot,
                                     cs::model::Cell pos) {
  auto state = getOrCreateAux(&c);
  bool queued = false;
  {
    std::lock_guard<std::mutex> lock(auxRegistryMutex());
    queued = game::pe32RecordAuraSpellJournalDiscovery(
        state->spellJournal, spellId, isLocalPlayerTarget);
  }
  if (queued) {
    // Exact Chaos.exe 0x00490e1f: enqueue notification type 5 for newly discovered aura spell.
    recordSimulationCue(
        c, {0u, c.native.tick, SimulationCueKind::visibilityNotice, spellId,
            targetSlot, 5u, pos});
  }
  return queued;
}
std::vector<cs::model::InventoryEntry>
lastRemovedPlayerWizardInventory(const cs::Continuation &c) {
  auto state = findAux(&c);
  if (!state)
    return {};
  std::lock_guard<std::mutex> lock(auxRegistryMutex());
  return state->lastPlayerWizardInventory;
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
void recordEffectImpact(const cs::Continuation &c, EffectImpactEvent impact) {
  auto state = getOrCreateAux(&c);
  if (!state)
    return;
  std::lock_guard<std::mutex> lock(auxRegistryMutex());
  if (impact.seq == 0u)
    impact.seq = state->nextImpactSeq++;
  else if (impact.seq >= state->nextImpactSeq)
    state->nextImpactSeq = impact.seq + 1u;
  if (state->effectImpacts.size() >= 128u) {
    state->effectImpacts.erase(state->effectImpacts.begin(),
                               state->effectImpacts.begin() + 32);
  }
  state->effectImpacts.push_back(impact);
}
std::vector<EffectImpactEvent> effectImpacts(const cs::Continuation &c) {
  auto state = findAux(&c);
  if (!state)
    return {};
  std::lock_guard<std::mutex> lock(auxRegistryMutex());
  return state->effectImpacts;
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
void cancelPendingDeathCue(const cs::Continuation &c, unsigned actorSlot) {
  auto state = findAux(&c);
  if (!state)
    return;
  std::lock_guard<std::mutex> lock(auxRegistryMutex());
  auto &q = state->simulationCues;
  q.erase(std::remove_if(q.begin(), q.end(),
                         [&](const SimulationAudioCue &cue) {
                           return cue.kind == SimulationCueKind::actionAudio &&
                                  cue.auxArg == 5u && cue.actorSlot == actorSlot &&
                                  cue.tick == c.native.tick;
                         }),
          q.end());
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
void pushActorColorBit(const cs::Continuation &c, unsigned slot, unsigned key) {
  auto state = getOrCreateAux(&c);
  if (!state)
    return;
  std::lock_guard<std::mutex> lock(auxRegistryMutex());
  if (slot >= state->actorColorMasks.size())
    state->actorColorMasks.resize(slot + 1u, 0u);
  state->actorColorMasks[slot] |= (1u << (key & 31u));
}
void recordCreaturePickupAnchor(const cs::Continuation &c, unsigned slot,
                                cs::model::Cell pos, bool triggerIfObjectPresent) {
  auto state = getOrCreateAux(&c);
  if (!state)
    return;
  std::lock_guard<std::mutex> lock(auxRegistryMutex());
  if (slot >= state->tilePickupAnchors.size())
    state->tilePickupAnchors.resize(slot + 1u);
  auto &anchor = state->tilePickupAnchors[slot];
  anchor.initialized = true;
  anchor.cell = pos;
  anchor.pendingTrigger = triggerIfObjectPresent;
}
} // namespace mnm::encounter
