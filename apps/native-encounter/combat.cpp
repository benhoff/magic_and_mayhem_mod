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
  f.callbacks.interactionHit = [self](auto &a) {
    if (a.ai.action == 8 || a.ai.action == 9) {
      self->fireCreatureProjectile(a);
      return;
    }
    // Interactive/destructible melee strike against adjacent world object.
    const auto dObj = self->c.world.dimensions;
    for (const auto &obj : self->c.native.worldObjects) {
      if (obj.active && obj.category == cs::NativeWorldObjectKind::destructible &&
          std::max(std::abs(r::wrapped_difference(a.ai.position.x, obj.position.x, dObj.x)),
                   std::abs(r::wrapped_difference(a.ai.position.y, obj.position.y, dObj.y))) <= 1 &&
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
  f.ranged.closeResponse = [self](auto &a, auto, auto) {
    return self->tryRangedKiteStep(a);
  };
  f.ranged.prepareResponse = [self](auto &a) {
    if (self->commands && !(a.chosenDestination == a.ai.position)) {
      const bool wasAttacking = (a.ai.behavior == 3u && a.ai.target >= 0);
      const int savedTarget = a.ai.target;
      const m::Cell kiteDest = a.chosenDestination;
      self->commands->move(a, kiteDest);
      if (wasAttacking && a.ai.slot < self->c.execution.size()) {
        // Preserve the active attack order after stepping back so kiting archers
        // (Brownie/Elf) resume engaging their target rather than dropping to idle/flee.
        auto &exec = self->c.execution[a.ai.slot];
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
    return false;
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
      const auto dPest = self->c.world.dimensions;
      for (const auto &other : self->c.world.creatures) {
        if (neighbors.size() >= maxNeighbors)
          break;
        if (!other.ai.active || !other.ai.health || other.ai.slot == a.ai.slot)
          continue;
        const int dxy = std::max(
            std::abs(r::wrapped_difference(a.ai.position.x, other.ai.position.x, dPest.x)),
            std::abs(r::wrapped_difference(a.ai.position.y, other.ai.position.y, dPest.y)));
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
    const unsigned slot = a.ai.slot;
    auto &exec = self->c.execution.at(slot);
    auto &mt = self->c.maintenance.at(slot);
    // Exact Chaos.exe 0x00518214..0x005183cf (Creature::Resurrect Phase 2):
    // When animation8bd reaches event 2 on a dead corpse, revive in-place.
    if (a.ai.active && a.ai.health == 0u &&
        (a.ai.corpseA != 0u || a.ai.corpseB != 0u)) {
      cs::NativeCreatureGeometry g(self->c, self->p->native);
      if (!g.cell(a, a.ai.position)) {
        mt.animation8bd = 0u;
        return;
      }
      // Exact Chaos.exe 0x00518174..0x005182ae: SPELL_52.Data1 (75%) minus decay quarter per corpseB stage.
      constexpr int basePct = 75;
      int pct = basePct;
      if (a.ai.corpseB == 1u)
        pct -= basePct / 4;
      else if (a.ai.corpseB == 2u)
        pct -= 2 * (basePct / 4);
      else if (a.ai.corpseB == 3u)
        pct -= 3 * (basePct / 4);
      pct = std::max(1, pct);

      g.reserve(a, a.ai.position, true);
      self->unregisterCorpse(a);
      a.ai.owner = int(owner);
      a.ai.corpseA = 0u;
      a.ai.corpseB = 0u;
      a.ai.history = 0u;
      a.ai.recent = 0u;
      a.ai.target = -1;
      a.ai.marker = 0u;
      a.ai.motion = 0u;
      a.ai.engaged = 0u;
      a.ai.incoming = 0u;
      a.ai.pending = 0u;
      a.ai.physical = 1u; // +0xf8 raised flag (0x0051836e): no second corpse
      a.block71c = 0u;
      a.block723 = 0u;
      a.block784 = 0u;
      a.mode = 0u;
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
      if (a.ai.type < self->p->native.types.size())
        exec.power84 = self->p->native.types[a.ai.type].magicResist;
      exec.dirtyValue = 1u;

      mt = {};
      mt.random98 = 1u;     // 0x00518363: raised creatures draw 1 main PRNG/tick (0x00509ec9)
      mt.animation8bd = 1u; // cleared on next tick via MaintenanceAnimation::owner ev=1

      const unsigned maxHp = std::max(1u, a.ai.maximumHealth);
      const unsigned revivedHp = std::max(1u, (maxHp * unsigned(pct)) / 100u);
      resetCombatSlot(self->c, slot, maxHp);
      a.ai.health = revivedHp;
      auto hs = self->healthState(a);
      hs.health = revivedHp;
      hs.bar = std::min(14u, (revivedHp * 15u) / maxHp);
      hs.cacheB = mt.animation8bd;
      self->store(a, hs);

      if (self->c.native.ownerVisibility && owner < 8u) {
        const auto &sharing = self->c.native.ownerVisibility->sharing;
        for (unsigned observer = 0u; observer < 8u; ++observer) {
          a.ai.visible[observer] =
              (observer == owner ||
               (self->c.world.relation[owner][observer] && sharing[owner][observer]))
                  ? 30u
                  : 0u;
        }
      } else if (owner < 8u && a.ai.visible[owner] == 0u) {
        a.ai.visible[owner] = 1u;
      }

      self->commands->transition(a, 1u);
      // 0x0051839d..0x005183b6: non-Skeleton/Zombie/Wraith plays reverse death stand-up (action 22).
      if (a.ai.type != 11u && a.ai.type != 13u && a.ai.type != 14u)
        self->commands->action(a, 22u);
      cs::updateNativeWorldPlannerSources(self->c);
      self->count(5);
      return;
    }
    exec.dirtyValue = 1u;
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
        a.block7c || a.block723 || a.block71c || a.blockDE3 ||
        a.ai.behavior == 5u || a.ai.behavior == 6u ||
        a.ai.behavior == 8u || a.ai.behavior == 15u || a.ai.behavior == 16u) {
      return;
    }
    if (a.ai.owner < 0 || a.ai.owner >= 8)
      return;
    auto &exec = self->c.execution.at(a.ai.slot);
    if (a.region < 0 && !self->c.native.regions.empty())
      a.region = self->resolveActorRegion(a);

    // 1. Acquire nearest visible hostile within (enemyRadius + fearBias) * 2.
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
      // Exact Chaos.exe strategicCreatureWork (0x005210e0 / strategy.cpp:84-88):
      // autonomous target acquisition uses (FearHate_Matrix[species][targetType] + fearBias) * 2
      // and transitions standing ranged (b=10), recoil (b=11), or melee (b=9) actors into
      // pursuit (b=3) just like Chaos.exe without requiring behavior == 1.
      const int radius = a.ai.enemyRadius.at(nearest->ai.type) + exec.fearBias;
      if (radius > 0 && bestDist <= radius * 2) {
        if (!((a.ai.behavior == 3u || a.ai.behavior == 9u) &&
              a.ai.target == std::int32_t(nearest->ai.slot)))
          (void)self->commands->target(a, std::int32_t(nearest->ai.slot));
        return;
      }
    }

    // 2. Idle wandering patrol via exact Chaos.exe 0x005210e0 -> 0x00523870 (chooseRoamRegion).
    if (a.ai.motion || a.region == -1 || a.ai.behavior != 1u || exec.roamRange <= 0)
      return;
    if (exec.roamCooldown > 0)
      exec.roamCooldown = std::max(0, exec.roamCooldown - 90);
    if (exec.roamCooldown > 0)
      return;
    if (self->c.native.regions.size() <= 1u)
      return;

    cs::NativeCreatureGeometry geom(self->c, self->p->native);
    const auto dims = self->c.world.dimensions;
    m::StrategyEnvironment env;
    env.regions.reserve(self->c.native.regions.size());
    for (const auto &nr : self->c.native.regions)
      env.regions.push_back(nr.position);
    env.regionCapacity = std::int32_t(env.regions.size());
    env.waterline = self->p->native.environment.waterline;

    m::StrategyServices sv;
    sv.random = [self] { return m::nextRandom(self->c.native.random); };
    sv.insideInnerRadius = [dims](m::Cell p, m::Cell q, int radius) {
      if (radius < 0)
        return false;
      int dx = std::abs(p.x - q.x);
      int dy = std::abs(p.y - q.y);
      if (dims.x > 0 && dx > dims.x / 2)
        dx = dims.x - dx;
      if (dims.y > 0 && dy > dims.y / 2)
        dy = dims.y - dy;
      const int dz = p.z - q.z;
      const int d2 = ((dx * 32) * (dx * 32) + (dy * 32) * (dy * 32) +
                      (dz * 16) * (dz * 16)) >> 10;
      return d2 <= radius * radius;
    };
    sv.legal = [&geom](const m::AutonomousCreature &actor, m::Cell p) {
      return geom.legal(actor, p);
    };
    sv.water = [self, dims](const m::AutonomousCreature &, m::Cell p) {
      if (p.x < 0 || p.x >= dims.x || p.y < 0 || p.y >= dims.y ||
          p.z < 0 || p.z >= dims.z)
        return false;
      const auto kind =
          self->c.native.cells
              .at((std::size_t(p.z) * std::size_t(dims.y) + std::size_t(p.y)) *
                      std::size_t(dims.x) +
                  std::size_t(p.x))
              .kind;
      return kind != 0u && (self->p->native.terrain.at(kind).flags_b0 & 2u) != 0u;
    };

    const auto choice = m::chooseRoamRegion(a, exec, self->c.world, env, sv);
    if (!choice.admitted)
      return;

    std::array<int, 50> path{};
    path.fill(-1);
    int budget = 250;
    auto searchCopy = self->c.native.regionalSearch;
    const auto query = cs::nativeRegionalQuery(geom, a, {a.ai.slot, a.ai.owner, 0, 0});
    const auto lower = cs::nativeRegionalServices(self->c, self->p->native, geom, a);
    if (m::searchNavigationRegions(self->c.native.regions, a.region, choice.region,
                                   query, dims, path, budget, true, searchCopy,
                                   lower) == 1) {
      self->commands->move(a, env.regions.at(unsigned(choice.region)));
      exec.roamCooldown = exec.roamInterval;
    }
  };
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
