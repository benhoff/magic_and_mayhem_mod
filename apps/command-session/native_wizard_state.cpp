#include "native_wizard_state.hpp"
#include "native_owner_sources.hpp"
#include "runtime.hpp"
#include <algorithm>
#include <cmath>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
namespace mnm::command_session {
void recomputeWizardSpellbook(
    NativeWizardController &controller,
    const std::vector<NativeIngredientRecipe> &recipes) {
  if (!controller.spellbook.enabled)
    return;
  controller.learned = controller.spellbook.innateSpells;
  if (recipes.size() != 21)
    return;
  std::array<unsigned, 21> used{};
  for (unsigned a = 0; a < 3; ++a) {
    const unsigned cap = std::min(controller.spellbook.talismanCounts[a], 21u);
    for (unsigned slot = 0; slot < cap; ++slot) {
      const int item = controller.spellbook.assignments[a * 21u + slot];
      if (item < 0 || item >= 21)
        continue;
      if (used[unsigned(item)] >= controller.spellbook.ingredients[unsigned(item)])
        continue;
      ++used[unsigned(item)];
      const unsigned spell = recipes[unsigned(item)].spell[a];
      if (spell > 0 && spell < 104 && isCatalogSpell(spell))
        controller.learned[spell] = true;
    }
  }
}

bool assignWizardTalisman(NativeWizardController &controller,
                          const std::vector<NativeIngredientRecipe> &recipes,
                          unsigned alignment, unsigned slotIndex,
                          int ingredientId) {
  if (!controller.spellbook.enabled || alignment >= 3 ||
      slotIndex >= controller.spellbook.talismanCounts[alignment] ||
      slotIndex >= 21 || ingredientId < -1 || ingredientId >= 21)
    return false;
  const unsigned idx = alignment * 21u + slotIndex;
  if (ingredientId >= 0) {
    unsigned used = 0;
    for (unsigned i = 0; i < 63; ++i) {
      if (i != idx && controller.spellbook.assignments[i] == ingredientId)
        ++used;
    }
    if (used >= controller.spellbook.ingredients[unsigned(ingredientId)])
      return false;
  }
  controller.spellbook.assignments[idx] = ingredientId;
  recomputeWizardSpellbook(controller, recipes);
  return true;
}

namespace {

void needWizard(bool b, const char *why) {
  if (!b)
    throw std::invalid_argument(why);
}

bool cellInWorldBounds(const Continuation &c, model::Cell p) {
  return p.x >= 0 && p.y >= 0 && p.z >= 0 &&
         p.x < c.world.dimensions.x && p.y < c.world.dimensions.y &&
         p.z < c.world.dimensions.z;
}

void validateWizardHostAndMixedGraph(const Continuation &c, const NativeWizardState &s) {
  const auto &summons = c.native.mixedSummonSources;
  const auto &generations = c.native.worldSummonGenerations;
  const auto &mixedBase = c.native.mixedGroupBase;
  const auto &sources = c.native.ownerSources;
  const auto n = c.world.creatures.size();
  if (sources)
    needWizard(s.mixed && generations && summons && summons->empty() && !mixedBase &&
                   sources->automatic && sources->driver && c.native.ownerPlanner,
               "mixed source graph requires a single ordinary and wizard scheduler");
  if (generations)
    for (unsigned slot = 0; slot < generations->size(); ++slot) {
      if (!(*generations)[slot])
        continue;
      needWizard(slot < n && slot < c.generations.size() &&
                     (*generations)[slot] == c.generations[slot] &&
                     isOrdinaryCombatType(c.world.creatures[slot].ai.type),
                 "World summon slot generation");
    }
  const auto slotCapacity = std::max<std::size_t>(8, n);
  needWizard(c.native.present && s.tick == c.native.tick &&
                 s.tick <= INT32_MAX && s.controllers.size() >= 1 && s.controllers.size() <= 8 && n <= 125 &&
                 s.usedSummonSlots.size() == slotCapacity &&
                 (!generations || generations->size() == slotCapacity),
             "native wizard host identity");
  if (c.native.ownerPlanner) {
    const auto &planner = *c.native.ownerPlanner;
    needWizard(planner.actor < n &&
                   isOrdinaryCombatType(c.world.creatures[planner.actor].ai.type) &&
                   c.world.creatures[planner.actor].ai.kind == 1,
               "combined owner planner requires an ordinary source");
    if (mixedBase) {
      needWizard((*mixedBase)[0] < (*mixedBase)[1] && (*mixedBase)[1] < n &&
                     planner.owner < 8 && !c.world.human[planner.owner] &&
                     planner.grouped && planner.grouped->perMember &&
                     planner.grouped->replanning && planner.grouped->scheduler,
                 "mixed group source configuration");
      for (auto slot : *mixedBase)
        needWizard(!(*generations)[slot] && isOrdinaryCombatType(c.world.creatures[slot].ai.type) &&
                       c.world.creatures[slot].ai.owner == int(planner.owner),
                   "mixed group preplaced actor identity");
      const auto members = nativeMixedGroupMembers(c);
      needWizard(planner.members == members &&
                     planner.actor == (members.empty() ? mixedBase->front() : members.front()) &&
                     (!members.empty() || !planner.activeSerial),
                 "mixed group current membership");
    } else
      needWizard(planner.members.empty(), "legacy mixed source requires a singleton");
  }
  if (s.mixed) {
    needWizard(c.native.ownerPlanner && c.native.ownerPlanner->grouped &&
                   c.native.ownerPlanner->grouped->scheduler,
               "mixed planner needs a scheduled ordinary source");
    model::validateOwnerBrainDriver(s.mixed->driver);
    const auto &driver = s.mixed->driver;
    const auto &pending = s.mixed->pendingRoots;
    if (sources)
      needWizard(!driver.clock && !driver.phase && driver.execution.empty() && pending.empty(),
                 "mixed source graph has a second scheduler");
    else {
      bool pendingUnique = pending.size() <= n;
      if (pendingUnique) {
        std::array<std::uint8_t, 128> seenPending{};
        for (auto root : pending) {
          if (root >= 128u || seenPending[root]) {
            pendingUnique = false;
            break;
          }
          seenPending[root] = 1u;
        }
      }
      needWizard(driver.clock == int(s.tick) && (driver.phase == 0 || driver.phase == MNM_OWNER_QUEUE_ROOT) &&
                     (!driver.current || (!pending.empty() && pending.back() == *driver.current)) &&
                     pendingUnique,
                 "mixed planner source continuation");
    }
    for (auto serial : driver.execution)
      needWizard(serial && serial < c.native.ownerPlanner->nextSerial,
                 "mixed planner execution serial");
  }
}

void validateWizardStorageAndSpells(const Continuation &c, const NativeWizardState &s) {
  const auto n = c.world.creatures.size();
  needWizard(s.spells.size() == 104 && s.admission.spells.size() == 104 &&
                 s.admission.resource.size() == n &&
                 s.admission.direction.size() == n &&
                 s.admission.profiles.size() == 8 && s.effectCapacity >= 1 &&
                 s.effectCapacity <= 128 && s.effects.size() == s.effectCapacity &&
                 s.planningAllocation >= 1 && s.planningAllocation <= 64 &&
                 s.regenerationPeriod >= 1 && s.regenerationPeriod <= 10000 &&
                 s.regenerationRate <= 1024 && s.nextSerial &&
                 s.retirements < s.nextSerial && s.random.left < 250 &&
                 s.random.right < 250 &&
                 (s.random.right + 250 - s.random.left) % 250 == 103,
             "native wizard storage/configuration");
  for (unsigned i = 0; i < 104; ++i) {
    const auto &v = s.spells[i];
    needWizard(v.range >= 0 && v.range <= 128 && v.speed >= 0 && v.speed <= 64 &&
                   v.duration >= 0 && v.duration <= 1000000 &&
                   s.admission.spells[i].cost <= 0x7fffff &&
                   v.magnitude >= 0 && v.magnitude <= 1000000,
               "native wizard spell definition");
  }
  for (const auto &p : s.admission.profiles) {
    needWizard(p.notices.size() <= 20, "native wizard notice bound");
    for (auto k : p.known)
      needWizard(k <= 1, "native wizard learned flag");
  }
  for (auto direction : s.admission.direction)
    needWizard(direction < 8, "native wizard facing");
}

bool insertUniqueSerial(std::vector<unsigned> &serials, unsigned value) {
  for (unsigned existing : serials)
    if (existing == value)
      return false;
  serials.push_back(value);
  return true;
}

void validateWizardController(const Continuation &c, const NativeWizardState &s,
                              const NativeWizardController &v, unsigned nextSerial,
                              std::array<std::uint8_t, 128> &actors,
                              std::vector<unsigned> &serials) {
  const auto n = c.world.creatures.size();
  needWizard(v.actor < n && !actors[v.actor] &&
                 c.world.creatures[v.actor].ai.type == 0 &&
                 c.world.creatures[v.actor].ai.kind == 0 &&
                 !c.world.creatures[v.actor].form &&
                 v.maximumMana <= 0x7fffff &&
                 s.admission.resource[v.actor] <= v.maximumMana * 256u &&
                 v.cursor <= n && v.nextThink <= INT32_MAX,
             "native wizard actor/mana identity");
  actors[v.actor] = 1u;
  model::validateOwnerTaskSelection(v.selection,
                                    s.mixed ? unsigned(MixedEvaluatorCount) : 4u);
  needWizard(!v.executionComplete || (s.mixed && v.active), "wizard completion identity");
  if (s.mixed)
    needWizard(v.selection.selected != int(MixedHostile), "mixed wizard evaluator selection");
  auto validatePlan = [&](const auto &p, bool active) {
    if (!p)
      return;
    // Kind-59 Mana Reserve conservation hold (0x0044a0a0..0x0044a3d0, 40 ticks)
    // is encoded as an active issued no-op plan with spell == 0.
    const bool isManaReserveHold =
        active && p->spell == 0u && p->issued && !p->summonWait &&
        p->target == v.actor && p->stand == p->aim;
    needWizard((isManaReserveHold ||
                (isWizardSpell(p->spell) && v.learned[p->spell])) &&
                   p->target < n &&
                   cellInWorldBounds(c, p->stand) && cellInWorldBounds(c, p->aim) &&
                   std::isfinite(p->score) && p->score >= -1 && p->score <= 1 &&
                   p->summonWait >= 0 && p->summonWait < INT32_MAX &&
                   ((s.mixed && isSummonSpell(p->spell)) || !p->summonWait),
               "native wizard plan admission");
    if (active)
      needWizard(p->serial &&
                     p->serial < nextSerial &&
                     (!s.mixed || p->serial != c.native.ownerPlanner->activeSerial) &&
                     insertUniqueSerial(serials, p->serial) && p->started <= s.tick &&
                     p->expires <= INT32_MAX && p->expires >= p->started &&
                     p->expires - p->started <= 1000000,
                 "native wizard active task identity");
    else
      needWizard(!p->serial && !p->started && !p->expires && !p->issued,
                 "native wizard unsaved task identity");
  };
  for (auto &p : {&v.candidate, &v.best, &v.active})
    validatePlan(*p, p == &v.active);
  if (v.spellbook.enabled) {
    needWizard(s.ingredientRecipes.size() == 21,
               "wizard spellbook requires 21 ingredient recipes");
    needWizard(v.spellbook.alignmentBalance >= -1000 &&
                   v.spellbook.alignmentBalance <= 1000 &&
                   v.spellbook.controlLimit >= 1 && v.spellbook.controlLimit <= 40 &&
                   v.spellbook.magicResistance <= 1000 &&
                   v.spellbook.intelligence <= 1000,
               "wizard spellbook stats out of bounds");
    std::array<unsigned, 21> used{};
    for (unsigned a = 0; a < 3; ++a) {
      needWizard(v.spellbook.talismanCounts[a] <= 21,
                 "wizard talisman alignment count bound");
      for (unsigned slot = 0; slot < 21; ++slot) {
        const int item = v.spellbook.assignments[a * 21u + slot];
        needWizard(item >= -1 && item < 21, "wizard talisman ingredient id");
        if (slot >= v.spellbook.talismanCounts[a])
          needWizard(item == -1, "ingredient assigned to unowned talisman slot");
        else if (item >= 0)
          ++used[unsigned(item)];
      }
    }
    for (unsigned i = 0; i < 21; ++i)
      needWizard(v.spellbook.ingredients[i] <= 99 &&
                     used[i] <= v.spellbook.ingredients[i],
                 "wizard ingredient quantity exceeded");
  }
  if (v.pendingCast) {
    const auto &pc = *v.pendingCast;
    needWizard(isCatalogSpell(pc.spell) && v.learned[pc.spell] &&
                   (pc.target == UINT32_MAX || pc.target < n) && cellInWorldBounds(c, pc.aim) &&
                   pc.startedTick <= s.tick && pc.remainingTicks <= pc.totalTicks &&
                   pc.totalTicks <= 1000 &&
                   pc.reservedManaFixed <= v.maximumMana * 256u,
               "native wizard pending cast state");
  }
}

void validateWizardExtendedMetadataAndStrategic(const Continuation &c,
                                                const NativeWizardState &s) {
  const auto n = c.world.creatures.size();
  needWizard(s.spellMeta.empty() || s.spellMeta.size() == 104,
             "native wizard extended spell metadata size");
  for (const auto &meta : s.spellMeta)
    needWizard(meta.damage >= 0 && meta.damage <= 100000 &&
                   meta.strength >= 0 && meta.strength <= 100000 &&
                   meta.radius <= 32 && meta.alignment <= 2 &&
                   meta.balanceAmount <= 10000 && meta.castWindup <= 1000,
               "native wizard spell metadata bounds");
  needWizard(s.ingredientRecipes.empty() || s.ingredientRecipes.size() == 21,
             "native wizard ingredient recipes size");
  for (const auto &r : s.ingredientRecipes)
    for (unsigned sp : r.spell)
      needWizard(sp < 104, "native wizard ingredient recipe spell id");
  needWizard(s.economy.manaGenerationPercent <= 200 &&
                 s.economy.manaRecoveryDelay >= 1 &&
                 s.economy.manaRecoveryDelay <= 10000 &&
                 s.economy.manaRecovery <= 1024 &&
                 s.economy.healthReductionPercent <= 100,
             "native wizard mana economy bounds");
  if (s.strategic.enabled) {
    needWizard(s.strategic.powerPoints.size() <= 128 &&
                   s.strategic.items.size() <= 128 &&
                   s.strategic.orders.size() <= 128,
               "native strategic state bounds");
    for (const auto &pt : s.strategic.powerPoints)
      needWizard(cellInWorldBounds(c, pt), "native strategic power point out of bounds");
    for (const auto &it : s.strategic.items)
      needWizard(cellInWorldBounds(c, it.position) && unsigned(it.kind) <= 3 &&
                     it.itemId < 104 && it.magnitude <= 10000,
                 "native strategic map item bounds");
    for (const auto &ord : s.strategic.orders) {
      needWizard(ord.owner < 8 && ord.kind <= 14 && cellInWorldBounds(c, ord.destination) &&
                     ord.started <= s.tick && ord.expires >= ord.started &&
                     ord.expires - ord.started <= 1000000 &&
                     !ord.members.empty() && ord.members.size() <= n,
                 "native strategic order bounds");
      for (unsigned m : ord.members)
        needWizard(m < n, "native strategic order member out of bounds");
    }
  }
}

void validateMixedSummonAndSerialConservation(const Continuation &c,
                                              const NativeWizardState &s,
                                              std::array<std::uint8_t, 128> &actors,
                                              std::vector<unsigned> &serials) {
  const auto &summons = c.native.mixedSummonSources;
  const auto &generations = c.native.worldSummonGenerations;
  const auto &mixedBase = c.native.mixedGroupBase;
  const auto &sources = c.native.ownerSources;
  const auto n = c.world.creatures.size();
  needWizard(s.retirements + serials.size() == s.nextSerial - 1,
             "native wizard task conservation");
  if (s.mixed) {
    const auto &primary = *c.native.ownerPlanner;
    actors[primary.actor] = 1u;
    if (primary.activeSerial)
      (void)insertUniqueSerial(serials, primary.activeSerial);
    if (summons) {
      needWizard(mixedBase || !s.usedSummonSlots[primary.actor], "ordinary root cannot be a summon");
      auto grouped = [&](unsigned slot) {
        return std::find(primary.members.begin(), primary.members.end(), slot) !=
               primary.members.end();
      };
      std::optional<unsigned> previous;
      for (const auto &source : *summons) {
        needWizard(source.actor < n && s.usedSummonSlots[source.actor] &&
                       !actors[source.actor] &&
                       !grouped(source.actor) &&
                       (!previous || *previous < source.actor),
                   "mixed summon source identity");
        actors[source.actor] = 1u;
        if (generations) {
          const auto &actor = c.world.creatures[source.actor].ai;
          needWizard((*generations)[source.actor] && actor.active && actor.health,
                     "World summon source must be alive");
        }
        previous = source.actor;
        if (source.activeSerial)
          needWizard(insertUniqueSerial(serials, source.activeSerial),
                     "mixed summon task serial collision");
      }
      for (unsigned slot = 0; slot < n; ++slot) {
        const auto &a = c.world.creatures[slot].ai;
        if (generations && (*generations)[slot] && a.active && a.health)
          needWizard(s.usedSummonSlots[slot], "live World summon needs a birth");
        const bool ownerHasLivingWizard = std::any_of(
            s.controllers.begin(), s.controllers.end(), [&](const auto &ctrl) {
              if (ctrl.actor >= c.world.creatures.size())
                return false;
              const auto &w = c.world.creatures[ctrl.actor].ai;
              return w.active && w.health && w.owner == a.owner;
            });
        if (!sources && s.usedSummonSlots[slot] && a.active && a.health &&
            !a.flag704 && (s.spellMeta.empty() || ownerHasLivingWizard) &&
            a.owner >= 0 && a.owner < 8 && !c.world.human[a.owner])
          needWizard(grouped(slot) || actors[slot] != 0u, "mixed summon without planner source");
      }
    }
    for (auto source : s.mixed->pendingRoots)
      needWizard(source < 128u && actors[source] != 0u &&
                     (!mixedBase || source != primary.actor || !primary.members.empty()),
                 "mixed planner pending source identity");
  }
  if (sources)
    for (const auto &row : sources->planners)
      if (row.planner && row.planner->activeSerial)
        needWizard(insertUniqueSerial(serials, row.planner->activeSerial),
                   "mixed source graph task serial collision");
  if (sources && sources->defence && sources->defence->active)
    needWizard(insertUniqueSerial(serials, sources->defence->active->serial),
               "mixed defence task serial collision");
}

void validateProjectilePlacementBounds(const Continuation &c,
                                       const NativeWizardEffect &e,
                                       const char *why) {
  const auto &p = e.placement;
  needWizard(p.active && p.initialized &&
                 p.units[0] < unsigned(c.world.dimensions.x) * 32u &&
                 p.units[1] < unsigned(c.world.dimensions.y) * 32u &&
                 p.units[2] < unsigned(c.world.dimensions.z) * 16u &&
                 p.position == std::array<unsigned, 3>{p.units[0] >> 5,
                                                       p.units[1] >> 5,
                                                       p.units[2] >> 4} &&
                 p.cell == (p.position[2] * unsigned(c.world.dimensions.y) +
                            p.position[1]) *
                                   unsigned(c.world.dimensions.x) +
                               p.position[0] &&
                 e.movement.movement.motion.changes <= 8192,
             why);
}

void validateActiveWizardEffect(const Continuation &c, const NativeWizardState &s,
                                const NativeWizardEffect &e) {
  const auto n = c.world.creatures.size();
  if (e.extended) {
    const auto &ex = *e.extended;
    auto failExt = [&](const char *detail) {
      std::ostringstream oss;
      oss << "native wizard extended effect state (" << detail
          << "; spell=" << e.spell << " gen=" << e.generation
          << " kind=" << unsigned(ex.kind) << " owner=" << ex.owner
          << " src=" << ex.source << " tgt=" << ex.target
          << " n=" << n
          << " origin=" << ex.origin.x << "," << ex.origin.y << "," << ex.origin.z
          << " aim=" << ex.aim.x << "," << ex.aim.y << "," << ex.aim.z
          << " dims=" << c.world.dimensions.x << "," << c.world.dimensions.y << ","
          << c.world.dimensions.z
          << " rad=" << ex.radius << " dmg=" << ex.damage << " str=" << ex.strength
          << " rem=" << ex.remainingTicks << " pulse=" << ex.pulseInterval
          << " hops=" << ex.hopsRemaining
          << " visited=" << ex.visitedActors.size()
          << " trail=" << ex.trailCells.size() << ")";
      throw std::invalid_argument(oss.str());
    };
    // hopsRemaining holds chain/delivery counters (0..64), Guardian's 0..124
    // incremental scan cursor (kPe32GuardianScanPoolCap = 125), or Tangle
    // Vine's packed 4+4-bit left/right branch step counts (0..255).
    if (!e.generation)
      failExt("generation==0");
    if (!isCatalogSpell(e.spell))
      failExt("not catalog spell");
    if (ex.kind == NativeExtendedEffectKind::none ||
        unsigned(ex.kind) > unsigned(NativeExtendedEffectKind::castDelivery))
      failExt("invalid kind");
    if (ex.source != UINT32_MAX && ex.source >= n)
      failExt("source out of bounds");
    if (ex.target != UINT32_MAX && ex.target >= n)
      failExt("target out of bounds");
    if (ex.owner >= 8)
      failExt("owner>=8");
    if (!cellInWorldBounds(c, ex.origin))
      failExt("origin out of bounds");
    if (!cellInWorldBounds(c, ex.aim))
      failExt("aim out of bounds");
    if (ex.radius > 32)
      failExt("radius>32");
    if (ex.damage < 0 || ex.damage > 100000)
      failExt("damage out of range");
    if (ex.strength < 0 || ex.strength > 100000)
      failExt("strength out of range");
    if (ex.remainingTicks > 1000000)
      failExt("remainingTicks>1000000");
    if (ex.pulseInterval < 1 || ex.pulseInterval > 10000)
      failExt("pulseInterval out of range");
    // hopsRemaining holds chain/delivery counters (0..64), Guardian's 0..124
    // incremental scan cursor (kPe32GuardianScanPoolCap = 125), Tangle Vine's
    // packed 4+4-bit branch counts (0..255), or BlastWave partialSlotsBelow
    // recycled EffectManager slot count (0..1024).
    if (ex.hopsRemaining > 1024)
      failExt("hopsRemaining>1024");
    if (ex.visitedActors.size() > 128)
      failExt("visitedActors.size()>128");
    const std::size_t maxTrailCells = (e.spell == 58u) ? 1024u : 128u;
    if (ex.trailCells.size() > maxTrailCells)
      failExt(e.spell == 58u ? "trailCells.size()>1024" : "trailCells.size()>128");
    if (ex.fireTileMeta.size() > 1024u)
      failExt("fireTileMeta.size()>1024");
    if (ex.fireTileBirthTicks.size() > 1024u)
      failExt("fireTileBirthTicks.size()>1024");
    for (unsigned actorId : ex.visitedActors)
      needWizard(actorId < n, "native wizard extended effect visited actor");
    for (const auto &tc : ex.trailCells)
      needWizard(cellInWorldBounds(c, tc), "native wizard extended effect trail cell");
    if (ex.kind == NativeExtendedEffectKind::areaProjectile ||
        ex.kind == NativeExtendedEffectKind::summonThrow ||
        ex.kind == NativeExtendedEffectKind::castDelivery) {
      validateProjectilePlacementBounds(c, e, "native wizard projectile placement");
    }
    return;
  }
  needWizard(e.generation && (e.spell == 41 || e.spell == 42 || e.spell == 73),
             "native wizard effect kind");
  const unsigned expectedAsset = e.spell == 41 ? s.cureAsset : e.spell == 42 ? s.bloodLustAsset : s.projectileAsset;
  const unsigned expectedSequence = e.spell == 41 ? s.cureSequence : e.spell == 42 ? s.bloodLustSequence : s.projectileSequence;
  needWizard(expectedAsset != 0 &&
                 e.animationAsset == expectedAsset &&
                 e.animationSequence == expectedSequence &&
                 !e.animation.reverse && e.animation.forward.pc <= 1000000 &&
                 e.animation.forward.delay <= 1000000,
             "native wizard effect animation");
  if (e.spell == 41 || e.spell == 42) {
    needWizard(e.cure.source < n && e.cure.target < n && e.cure.spell == e.spell &&
                   (e.cure.type == 11 || e.cure.type == 77) &&
                   (!e.cure.cachedActor || *e.cure.cachedActor < n),
               e.spell == 41 ? "native wizard Cure effect" : "native wizard Blood Lust effect");
    return;
  }
  const auto &p = e.placement;
  needWizard(p.type == 3 && p.parameters[8] == 73 &&
                 p.parameters[9] <= 64 &&
                 (p.parameters[6] == e.projectile.attacker ||
                  p.parameters[6] == e.projectile.source ||
                  p.parameters[6] == UINT32_MAX) &&
                 static_cast<std::int32_t>(e.projectile.remaining) <=
                     s.spells[73].duration,
             "native wizard projectile position/lifetime");
  validateProjectilePlacementBounds(c, e, "native wizard projectile position/lifetime");
  needWizard(e.projectile.type == 3 && e.projectile.spell == 73 &&
                 (e.projectile.source == UINT32_MAX || e.projectile.source < n) &&
                 e.projectile.attacker < n &&
                 (e.projectile.target == UINT32_MAX ||
                  e.projectile.target < n) &&
                 (!e.projectile.cachedActor || *e.projectile.cachedActor < n) &&
                 (e.movement.candidate == reconstruction::NoCreature ||
                  e.movement.candidate < n),
             "native wizard projectile effect");
}

} // namespace

void validateNativeWizards(const Continuation &c) {
  const auto &summons = c.native.mixedSummonSources;
  const auto &generations = c.native.worldSummonGenerations;
  const auto &mixedBase = c.native.mixedGroupBase;
  const auto &sources = c.native.ownerSources;
  needWizard(!c.native.mixedSourceSplits || (sources && c.native.wizards),
             "split decisions require the mixed source graph");
  needWizard(!mixedBase || generations, "mixed group needs World summon membership");
  needWizard(!generations || (summons && c.generations.size() <= generations->size()),
             "World summon pool requires the mixed source registry");
  needWizard(!summons || (c.native.wizards && c.native.wizards->mixed),
             "summon sources require the mixed planner");
  if (!c.native.wizards)
    return;
  const auto &s = *c.native.wizards;
  validateWizardHostAndMixedGraph(c, s);
  validateWizardStorageAndSpells(c, s);
  std::array<std::uint8_t, 128> actors{};
  std::vector<unsigned> serials;
  serials.reserve(32);
  const unsigned nextSerial = sources ? sources->nextSerial :
      s.mixed ? c.native.ownerPlanner->nextSerial : s.nextSerial;
  for (const auto &v : s.controllers)
    validateWizardController(c, s, v, nextSerial, actors, serials);
  validateWizardExtendedMetadataAndStrategic(c, s);
  validateMixedSummonAndSerialConservation(c, s, actors, serials);
  for (const auto &e : s.effects)
    if (e.active)
      validateActiveWizardEffect(c, s, e);
}
void validateNativeWizardConfiguration(const Continuation &c, const Continuation &initial) {
  auto need = [](bool b, const char *detail = nullptr) {
    if (!b) {
      throw std::invalid_argument(
          detail ? (std::string("native wizard immutable configuration differs: ") + detail)
                 : std::string("native wizard immutable configuration differs"));
    }
  };
  need(bool(c.native.wizards) == bool(initial.native.wizards), "wizards presence");
  if (!c.native.wizards) return;
  const auto &a=*c.native.wizards, &b=*initial.native.wizards;
  const bool dynamicPool = b.dynamicSummonPool;
  if (const auto &slots = c.native.worldSummonGenerations) {
    for (unsigned i = 0; i < slots->size(); ++i) {
      const bool reserved = i < initial.world.creatures.size() &&
          isOrdinaryCombatType(initial.world.creatures[i].ai.type) &&
          !initial.world.creatures[i].ai.active && !initial.world.creatures[i].ai.health;
      if (dynamicPool && reserved) {
        // Dynamic campaign/realm pool slots may stay summon-reserved (non-zero) OR be
        // repurposed (0, unused) for scripted NPC wizards, non-ordinary species, or
        // dead-on-deploy EVT actors.
        need((*slots)[i] != 0u ||
                 (i < a.usedSummonSlots.size() && !a.usedSummonSlots[i]),
             "worldSummonGenerations reservation");
      } else {
        need(bool((*slots)[i]) == reserved, "worldSummonGenerations reservation");
      }
    }
  }
  if (const auto &base = c.native.mixedGroupBase)
    for (auto slot : *base) {
      need(slot < initial.world.creatures.size(), "mixedGroupBase slot bounds");
      const auto &actor = initial.world.creatures[slot].ai;
      need(isOrdinaryCombatType(actor.type) && actor.active && actor.health &&
           actor.owner == int(c.native.ownerPlanner->owner), "mixedGroupBase actor");
    }
  need(a.planningAllocation==b.planningAllocation && a.regenerationRate==b.regenerationRate &&
       a.regenerationPeriod==b.regenerationPeriod && a.effectCapacity==b.effectCapacity &&
       a.cureAsset==b.cureAsset && a.cureSequence==b.cureSequence &&
       a.projectileAsset==b.projectileAsset && a.projectileSequence==b.projectileSequence &&
       a.bloodLustAsset==b.bloodLustAsset && a.bloodLustSequence==b.bloodLustSequence &&
       a.controllers.size()==b.controllers.size() && a.spells.size()==b.spells.size() &&
       a.admission.spells.size()==b.admission.spells.size() && a.admission.specialValue==b.admission.specialValue,
       "wizard state header");
  need(c.world.creatures.size()==initial.world.creatures.size(), "creatures size");
  for(unsigned i=0;i<c.world.creatures.size();++i){
    const auto &x=c.world.creatures[i], &y=initial.world.creatures[i];
    const bool hasSummonGen = c.native.worldSummonGenerations &&
        i < c.native.worldSummonGenerations->size();
    const bool reservedPoolSlot = dynamicPool &&
        isOrdinaryCombatType(y.ai.type) && !y.ai.active && !y.ai.health;
    if (reservedPoolSlot && (!hasSummonGen || (*c.native.worldSummonGenerations)[i])) {
      need(x.ai.kind == 1 && isOrdinaryCombatType(x.ai.type) &&
           x.ai.owner >= 0 && x.ai.owner < 8 &&
           x.ai.maximumHealth > 0 && x.ai.maximumHealth <= 100000 &&
           (x.width == 1 || x.width == 2) && x.height >= 1 && x.height <= 5 &&
           x.aimXY == (x.width == 1 ? 16 : 32) && x.aimZ == int(x.height) * 8 &&
           x.movementKind <= 3, "dynamic summon slot bounds");
    } else if (reservedPoolSlot) {
      need((x.ai.kind == 0 || x.ai.kind == 1) &&
           x.ai.owner >= 0 && x.ai.owner < 8 &&
           x.ai.maximumHealth > 0 && x.ai.maximumHealth <= 100000 &&
           (x.width == 1 || x.width == 2) && x.height >= 1 && x.height <= 5 &&
           x.aimXY == (x.width == 1 ? 16 : 32) && x.aimZ == int(x.height) * 8 &&
           x.movementKind <= 3, "dynamic non-summon pool slot bounds");
    } else {
      // Subversion (spell 54) may legally transfer creature ownership between owners,
      // original .sav battle resume may bind a non-player wizard controller slot (i > 0)
      // to a saved rival army owner, and PE32 Lord/King promotion or scripted InitialHealth /
      // campaign wizard upgrades may raise maximumHealth above initial defaults.
      const bool ownerMutable =
          !b.spellMeta.empty() && (x.ai.kind == 1 || (x.ai.kind == 0 && i > 0u));
      const bool maxHpPromotable = !b.spellMeta.empty() && y.ai.maximumHealth > 0u &&
                                   x.ai.maximumHealth >= y.ai.maximumHealth &&
                                   x.ai.maximumHealth <= 100000u;
      need(x.ai.type==y.ai.type && x.ai.kind==y.ai.kind &&
           (ownerMutable ? (x.ai.owner >= 0 && x.ai.owner < 8) : (x.ai.owner == y.ai.owner)) &&
           (x.ai.maximumHealth==y.ai.maximumHealth || maxHpPromotable) &&
           x.width==y.width && x.height==y.height &&
           x.aimXY==y.aimXY && x.aimZ==y.aimZ && x.movementKind==y.movementKind && x.ai.hth==y.ai.hth,
           "creature immutable stats");
    }
  }
  for(unsigned i=0;i<a.controllers.size();++i){
    const auto &x=a.controllers[i], &y=b.controllers[i];
    // When spellbooks are enabled or world-object talisman learning is active,
    // learned spells dynamically reflect talisman/ingredient changes.
    // Scripted campaign manaBoost commands (campaign_mission_actions.cpp) may raise
    // a controller's maximumMana above its initial profile value to cover a scripted spell cost.
    const bool maxManaBoostable = !b.spellMeta.empty() && x.maximumMana >= y.maximumMana &&
                                  x.maximumMana <= 0x7fffffu;
    need(x.actor==y.actor && (x.maximumMana==y.maximumMana || maxManaBoostable) &&
         x.producing==y.producing,
         "controller actor/maximumMana/producing");
    if (y.spellbook.enabled) {
      need(x.spellbook.enabled, "controller spellbook enabled");
    } else if (dynamicPool && !c.native.worldObjects.empty()) {
      for (unsigned sp = 0; sp < 104; ++sp)
        need(!y.learned[sp] || x.learned[sp], "controller learned subset");
    } else {
      need(x.learned==y.learned, "controller learned");
    }
  }
  need(a.spellMeta.size()==b.spellMeta.size() &&
       a.ingredientRecipes.size()==b.ingredientRecipes.size());
  for(unsigned i=0;i<a.spellMeta.size();++i){
    const auto &x=a.spellMeta[i], &y=b.spellMeta[i];
    need(x.damage==y.damage && x.strength==y.strength && x.radius==y.radius &&
         x.allowedTargets==y.allowedTargets && x.alignment==y.alignment &&
         x.balanceAmount==y.balanceAmount && x.checkMR==y.checkMR &&
         x.checkIT==y.checkIT && x.checkBR==y.checkBR && x.castWindup==y.castWindup);
  }
  for(unsigned i=0;i<a.ingredientRecipes.size();++i)
    need(a.ingredientRecipes[i].spell==b.ingredientRecipes[i].spell &&
         a.ingredientRecipes[i].weight==b.ingredientRecipes[i].weight);
  need(a.economy.originalRules==b.economy.originalRules &&
       a.economy.manaGenerationPercent==b.economy.manaGenerationPercent &&
       a.economy.manaRecoveryDelay==b.economy.manaRecoveryDelay &&
       a.economy.manaRecovery==b.economy.manaRecovery &&
       a.economy.healthReductionPercent==b.economy.healthReductionPercent &&
       a.economy.alignDrift==b.economy.alignDrift);
  for(unsigned i=0;i<a.spells.size();++i){
    const auto &x=a.spells[i], &y=b.spells[i];
    need(x.magnitude==y.magnitude && x.duration==y.duration && x.range==y.range && x.speed==y.speed);
    const auto &u=a.admission.spells[i], &v=b.admission.spells[i];
    need(u.cost==v.cost && u.pathMode==v.pathMode && u.resourceMode==v.resourceMode &&
         u.resourceDelta==v.resourceDelta && u.travelKind==v.travelKind);
  }
  for(unsigned i=0;i<28;++i)for(unsigned j=0;j<8;++j)
    need(a.admission.muzzle[i][j]==b.admission.muzzle[i][j]);
}
} // namespace mnm::command_session
