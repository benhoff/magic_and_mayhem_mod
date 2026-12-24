#include "combat_internal.hpp"
#include "../command-session/native_regional.hpp"
#include "../command-session/native_facing.hpp"
#include "../command-session/native_geometry.hpp"
#include "../command-session/native_owner_sources.hpp"
#include "../command-session/native_owner_task_inputs.hpp"
#include "../command-session/native_owner_visibility.hpp"
#include "../command-session/native_route.hpp"
#include "../../reconstruction/combat/autonomy_tables.hpp"
#include "../../reconstruction/rendering/creature_footprint.hpp"
#include "../../reconstruction/rendering/effect_creature_collision.hpp"
#include "../../reconstruction/rendering/effect_motion_initializer.hpp"
#include <algorithm>
#include <cstring>
#include <mutex>
#include <stdexcept>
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
  if (slot < c.execution.size())
    c.execution[slot].bonusMode124 = std::min(newRank, 2u);
}
constexpr unsigned kPickupTrailerHeaderBytes = 20u;
constexpr unsigned kPickupTrailerEntryBytes = 56u;

void savePickupsToBackend(cs::Continuation &c,
                          const std::vector<ActiveArtifactPickup> &pickups,
                          std::uint64_t nextPickupId) {
  const unsigned base = backendBaseSize(c);
  if (c.backend.size() < base)
    return;
  if (pickups.empty()) {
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

Combat::Combat(cs::Continuation &state, std::shared_ptr<const Profile> profile)
    : c(state), p(std::move(profile)), aux(getOrCreateAux(&state)) {
  checkBackend(c, isVeterancyBattle(p->bytes));
  if (aux) {
    std::lock_guard<std::mutex> lock(auxRegistryMutex());
    std::vector<ActiveArtifactPickup> persisted;
    std::uint64_t persistedNextId = 1u;
    if (loadPickupsFromBackend(c, persisted, persistedNextId)) {
      aux->activePickups = std::move(persisted);
      aux->nextPickupId = std::max(aux->nextPickupId, persistedNextId);
    } else {
      aux->activePickups.clear();
    }
  }
  need(c.world.creatures.size() == p->initial.world.creatures.size() &&
           c.world.creatures.size() <= (isRealmBattle(p->bytes) ? 125u : 16u),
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
      const bool isHermes = realmBattle && a.ai.type == 27u && a.ai.kind == 1;
      admitted = (isWizard || isCreature || isHermes) &&
                 int(a.width) == nt.width && int(a.height) == nt.height &&
                 int(a.movementKind) == nt.movementKind;
    } else {
      admitted = (a.ai.type == 17 && a.ai.kind == 1 && a.width == 2 && a.height == 2) ||
                 (isRosterBattle(p->bytes) && a.ai.type == 19 && a.ai.kind == 1 && a.width == 1 && a.height == 4) ||
                 (p->scenario == 10 && a.ai.type == 0 && a.ai.kind == 0 && a.width == 1 && a.height == 4);
    }
    need(admitted && !a.form &&
             (multiSpecies ? c.execution.at(a.ai.slot).bonusMode124 <= 2u
                           : (!a.mode && !a.ai.flying &&
                              !c.execution.at(a.ai.slot).bonusMode124)),
         "encounter ordinary actor domain");
  }
}

cs::NativeConsequences Combat::services(const std::shared_ptr<Combat> &self) {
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
  // Exact Chaos.exe 0x0050e855 / 0x005171b0: Excalibur (animationKind == 1) melee overlay
  // event 2 deals bonus SPELL[83].Damage via Creature::ApplyDamage (0x00514860).
  f.callbacks.defendedDamage = [self](auto &target, unsigned amount, int owner,
                                      const std::array<int, 2> &) {
    if (amount > 0u)
      self->health(target, m::Entry::defendedDamage, int(amount), owner, -1, true);
  };
  f.damage = [self](auto &a, int amount, int owner, unsigned source) {
    self->health(a,m::Entry::defendedDamage,amount,owner,int(source));
  };
  f.callbacks.stun = [self](auto &a, unsigned d, unsigned mode) {
    self->stun(a, d, mode);
  };
  f.callbacks.rangedOpponent = [self](auto &a) {
    return self->findRangedOpponent(a);
  };
  f.callbacks.cue = [self](auto &a, auto cueKind, unsigned) {
    self->count(5);
    // Exact Chaos.exe vocalization cues:
    //   interaction (0x0050f090 action 6 event 3 -> 0x00570a90 taunt, auxArg = 1)
    //   strike      (0x0050e90a / 0x005170e0 event 3 melee vocalization, auxArg = 2)
    //   pain        (0x0050f71c stun action event 3 pain vocalization, auxArg = 3)
    unsigned auxKind = 0u;
    if (cueKind == m::ActionCue::interaction)
      auxKind = 1u;
    else if (cueKind == m::ActionCue::strike)
      auxKind = 2u;
    else if (cueKind == m::ActionCue::pain)
      auxKind = 3u;
    if (auxKind != 0u) {
      recordSimulationCue(
          self->c, {0u, self->c.native.tick, SimulationCueKind::actionAudio,
                    unsigned(a.ai.type), a.ai.slot, auxKind, a.ai.position});
    }
  };
  f.callbacks.effect = [self](auto &a, unsigned soundId, auto pos) {
    self->count(5);
    // Exact Chaos.exe 0x0050e7a0 / 0x005170e0 event-4 melee SFX (419, 279, 1, 125, 252, 198)
    // and 0x0050f090 event-3/6 SFX (54 Redcap cap-dip, 192 Troll eat, 515 Griffin wings).
    if (soundId > 0u) {
      recordSimulationCue(
          self->c, {0u, self->c.native.tick, SimulationCueKind::actionAudio,
                    soundId, a.ai.slot, 0u, pos});
    }
  };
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
  f.callbacks.drainForm = [self](auto &a, unsigned mode) {
    self->restoreCreatureForm(a, mode);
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
  f.callbacks.interactionHit = [self](auto &a) { self->handleInteractionHit(a); };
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
  // [IMPL] 0x0050efc0 -> 0x004f61f0 (3D Bresenham path check) guarding 0x0050b650 (ranged kite step).
  f.ranged.closeResponse = [self](auto &a, auto from, auto to) {
    cs::NativeCreatureGeometry g(self->c, self->p->native);
    if (!g.bresenhamPath(a, from, to))
      return false;
    return self->tryRangedKiteStep(a);
  };
  f.ranged.prepareResponse = [self](auto &a) {
    return self->prepareRangedKiteResponse(a);
  };
  // Leave f.flight.fallDamage unset so NativeContext::computeFallDamage
  // (exact Chaos.exe 0x00513c20..0x00513cbc) is used uniformly across flight,
  // segment completion, and movement landings.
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
    self->renewMovementOrder(a, order);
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
  f.maintenance.expireStatus = [self](auto &a) { self->expireCreatureStatus(a); };
  // [IMPL] 0x00514c60 (Creature::ScanOwnerConversion):
  // Lord-rank (bonusMode124 == 2) same-species hostile ownership-conversion aura
  // scanning 10 slots per tick via reconstruction::combat::scanOwnerConversion.
  f.maintenance.bonusWork = [self](auto &a) {
    self->runOwnerConversionAura(a);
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
    self->handleMaintenanceOwnerEvent(a, owner);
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
  f.death.explode = [self](auto &a, int power, unsigned dropoff) {
    // Exact Chaos.exe 0x0050d601..0x0050d62e -> 0x00520100(min(150, status78c*Data1+Damage), SpellStrength):
    // Hell Hound (type == 8) death blast damages living creatures (including allies under originalRules)
    // across radius = max(2, power / dropoff) and removes the exploded creature without a corpse.
    if (self->c.native.wizards) {
      const auto &ws = *self->c.native.wizards;
      const auto origin = a.ai.position;
      const int owner = a.ai.owner;
      const unsigned slot = a.ai.slot;
      const int effPower = std::min(150, std::max(0, power));
      const unsigned effDropoff = std::max<unsigned>(1u, dropoff);
      const unsigned rad = std::max<unsigned>(2u, unsigned(effPower) / effDropoff);
      triggerSpellAreaBlast(
          self->c,
          [self](m::AutonomousCreature &victim, int d, int own, unsigned src) {
            self->health(victim, m::Entry::defendedDamage, d, own, int(src), true);
          },
          slot, owner, origin, rad, effPower,
          /*affectAllies=*/ws.economy.originalRules, /*affectWizards=*/true,
          /*applyBurn=*/true, self->p.get());
      self->remove(a);
    } else {
      self->aoeDeathBurst(a, std::max(1, power), DamageKind::magic);
    }
  };
  f.death.specialRemoval = [self](auto &a) {
    // Exact Chaos.exe 0x0050d63c -> 0x005141e0 (Phoenix type == 6 death fire wave):
    // banishes Phoenix (0x00520100(0, 0x14)), then launches mode-1 Fire blast wave at
    // (x, y, z+1) with power = (SPELL[58].Radius * 5 + 15) * 4 and dropoff = 20 (0x14).
    const auto origin = a.ai.position;
    const int owner = a.ai.owner;
    const unsigned slot = a.ai.slot;
    const auto dims = self->c.world.dimensions;
    self->remove(a);
    if (self->c.native.wizards) {
      auto &ws = *self->c.native.wizards;
      const unsigned spell58Rad =
          (ws.spellMeta.size() > 58u && ws.spellMeta[58u].radius > 0u)
              ? ws.spellMeta[58u].radius
              : 3u;
      const int wavePower = int((spell58Rad * 5u + 15u) << 2);
      constexpr unsigned waveDropoff = 20u;
      const unsigned rad = std::max<unsigned>(2u, unsigned(wavePower) / waveDropoff);
      const m::Cell center{origin.x, origin.y, std::min(dims.z - 1, origin.z + 1)};
      for (auto &other : self->c.world.creatures) {
        if (!other.ai.active || !other.ai.health || other.ai.slot == slot)
          continue;
        if (!ws.economy.originalRules &&
            self->c.world.relation.at(unsigned(owner))
                    .at(unsigned(other.ai.owner)) != 0) {
          continue;
        }
        const int dist = m::creatureDistance(center, other.ai.position, dims);
        if (dist <= int(rad)) {
          const int dmg = std::max(1, wavePower - dist * int(waveDropoff));
          self->typedDamage(other, dmg, DamageKind::fire, owner, int(slot),
                            true, /*igniteOnFire=*/true);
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
      for (auto &other : self->c.world.creatures) {
        if (!other.ai.active || !other.ai.health || other.ai.slot == slot)
          continue;
        if (self->c.world.relation.at(unsigned(owner))
                .at(unsigned(other.ai.owner)) != 0)
          continue;
        if (m::creatureDistance(origin, other.ai.position, dims) <= 6)
          self->typedDamage(other, 35, DamageKind::fire, owner, int(slot), true);
      }
    }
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
    // Exact Chaos.exe 0x0051d7b0 -> 0x00517db0 -> 0x004f4ba0 straight-line reachability check.
    return g.legal(a, to) && g.line(a, from, to);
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
  f.ownerWork = [self](auto &a) { self->runStrategicCreatureWork(a); };
  return f;
}

} // namespace mnm::encounter::combat_detail

namespace mnm::encounter {
using namespace combat_detail;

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
  std::vector<ActiveArtifactPickup> preserved;
  std::uint64_t nextId = 1u;
  const bool hadPickups = loadPickupsFromBackend(c, preserved, nextId);
  std::copy_n("MNMECB02", 8, c.backend.begin());
  c.backend.resize(xpOffset(c, unsigned(c.world.creatures.size())));
  for (unsigned i = 0; i < c.world.creatures.size(); ++i)
    resetVeterancy(c, i);
  if (hadPickups && !preserved.empty())
    savePickupsToBackend(c, preserved, nextId);
}
std::optional<Veterancy> veterancy(const cs::Continuation &c, game::Handle id) {
  if (id.slot >= c.generations.size() || c.generations[id.slot] != id.generation ||
      !isCombatCreature(c.world.creatures.at(id.slot).ai.type) || !isVeterancyBackend(c))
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
      !isVeterancyBackend(c))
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
    // Unique King per species guard (0x006def78): if a living creature of this species
    // already holds promoted King rank (bonusMode124 == 2), honor that King exclusively;
    // otherwise fall back to the earliest living creature exceeding kingXp.
    std::optional<unsigned> explicitKingSlot;
    for (unsigned i = 0; i < c.world.creatures.size(); ++i) {
      const auto &other = c.world.creatures[i];
      if (!other.ai.active || !other.ai.health || other.ai.type != actor.ai.type)
        continue;
      if (i < c.execution.size() && c.execution[i].bonusMode124 == 2u) {
        explicitKingSlot = i;
        break;
      }
    }
    bool earlierKing = false;
    if (explicitKingSlot.has_value()) {
      earlierKing = (*explicitKingSlot != id.slot);
    } else {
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
    }
    rank = game::pe32PromoteCreatureRank(1u, xp, th.lordXp, th.kingXp, earlierKing,
                                         actor.ai.type, true);
  }
  return rank;
}
std::optional<unsigned> promoteNextKingForSpecies(cs::Continuation &c, const Profile &p,
                                                  unsigned species,
                                                  unsigned excludedSlot) {
  // Exact Chaos.exe 0x0052ae60 (CreatureManager::PromoteNextKingOnKingDeath):
  // Find the living creature of `species` with the strictly highest XP and, if it
  // exceeds kingXp, promote it to King (applying the HP/MR boost & bonusMode124 = 2).
  if (!isVeterancyBackend(c) || !game::pe32IsRankEligibleSpecies(species) ||
      species >= p.pe32SpeciesRankThresholds.size()) {
    return std::nullopt;
  }
  const auto &th = p.pe32SpeciesRankThresholds[species];
  if (th.lordXp <= 0 || th.kingXp <= 0)
    return std::nullopt;
  checkBackend(c, true);
  for (unsigned i = 0; i < c.world.creatures.size(); ++i) {
    if (i == excludedSlot)
      continue;
    const auto &other = c.world.creatures[i];
    if (other.ai.active && other.ai.health && other.ai.type == species &&
        i < c.execution.size() && c.execution[i].bonusMode124 == 2u) {
      return std::nullopt;
    }
  }
  std::int32_t bestXp = 0;
  std::optional<unsigned> chosenSlot;
  for (unsigned i = 0; i < c.world.creatures.size(); ++i) {
    if (i == excludedSlot)
      continue;
    const auto &other = c.world.creatures[i];
    if (!other.ai.active || !other.ai.health || other.ai.type != species)
      continue;
    const auto otherXp = static_cast<std::int32_t>(
        std::min<unsigned>(get(c.backend, xpOffset(c, i) + 4), 0x7fffffffu));
    if (bestXp < otherXp) {
      bestXp = otherXp;
      chosenSlot = i;
    }
  }
  if (!chosenSlot || bestXp <= th.kingXp)
    return std::nullopt;
  const unsigned oldRank =
      (*chosenSlot < c.execution.size() && c.execution[*chosenSlot].bonusMode124 < 2u)
          ? c.execution[*chosenSlot].bonusMode124
          : 0u;
  applyPe32CreatureRankPromotion(c, p, *chosenSlot, oldRank, 2u);
  return chosenSlot;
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
  if (!isVeterancyBackend(c))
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
std::shared_ptr<const cs::Runtime> runtime(const Profile &p,cs::NativeOwnerTaskVerifier verifier, WizardVerifier wizardVerifier, bool deferOwnerVisibility) {
  auto lower=consequences(p);
  const auto owned=std::make_shared<const Profile>(p);
  cs::NativeConsequenceFactory checked=[lower,verifier,owned,wizardVerifier,deferOwnerVisibility](auto &c){
    auto fx=lower(c);
    fx.verifyOwnerTask=verifier;
    auto baseWorldWork=fx.worldWork;
    auto basePostWorldWork=fx.postCreatureWorldWork;
    if(c.native.wizards){
      const auto effects=fx;
      // PE32 World::Update (0x0046afc0): wizard controllers & mana regen run before
      // creature pool/pathfinding (Phases 9..10); spells, missiles & world objects
      // run after creatures (Phases 15..19); 12-phase owner visibility runs at
      // 0x0046bb89 after Phase 24 EVT Script VM (or post-work in non-campaign battles).
      fx.worldWork=[&c,owned,effects,baseWorldWork](auto &commands){
        if(baseWorldWork)baseWorldWork(commands);
        advanceWizardPreCreature(c,*owned,commands,effects);
      };
      fx.postCreatureWorldWork=[&c,owned,effects,basePostWorldWork,wizardVerifier](auto &commands){
        advanceWizardPostCreatureSpells(c,*owned,commands,effects);
        if(basePostWorldWork)basePostWorldWork(commands);
        advanceWizardPostCreatureSummons(c,*owned,commands,effects);
        if(wizardVerifier)wizardVerifier(c);
      };
      fx.refreshVisibilityAfterPostWork=true;
      fx.deferOwnerVisibility=deferOwnerVisibility;
    }
    return fx;
  };
  auto providers = cs::nativeProviders(p.native, std::move(checked));
  return std::make_shared<const cs::Runtime>(
      p.initial, p.bytes, [providers, owned, lower](cs::Continuation &c) {
        auto hooks = providers(c);
        if (c.native.wizards && c.world.human[0]) {
          hooks.cast = [&c, owned, lower](auto &commands, const auto &intent) {
            auto fx = lower(c);
            if (fx.bindCommands)
              fx.bindCommands(commands);
            castPlayerSpell(c, *owned, commands, fx, intent);
          };
        }
        hooks.useItem = [&c, owned](auto &commands, const auto &intent) {
          if (!activateInventoryArtifact(c, *owned, commands, intent.actor.slot, intent.spell))
            throw std::invalid_argument("Inventory artifact could not be activated");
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
} // namespace mnm::encounter
