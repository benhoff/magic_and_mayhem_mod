#include "native_wizard_state.hpp"
#include "native_owner_sources.hpp"
#include "runtime.hpp"
#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>
namespace mnm::command_session {
void validateNativeWizards(const Continuation &c) {
  auto need = [](bool b, const char *why) {
    if (!b)
      throw std::invalid_argument(why);
  };
  const auto &summons = c.native.mixedSummonSources;
  const auto &generations = c.native.worldSummonGenerations;
  const auto &mixedBase = c.native.mixedGroupBase;
  const auto &sources = c.native.ownerSources;
  need(!c.native.mixedSourceSplits || (sources && c.native.wizards),
       "split decisions require the mixed source graph");
  need(!mixedBase || generations, "mixed group needs World summon membership");
  need(!generations || (summons && c.generations.size() <= generations->size()),
       "World summon pool requires the mixed source registry");
  need(!summons || (c.native.wizards && c.native.wizards->mixed),
       "summon sources require the mixed planner");
  if (!c.native.wizards)
    return;
  const auto &s = *c.native.wizards;
  const auto n = c.world.creatures.size();
  if (sources)
    need(s.mixed && generations && summons && summons->empty() && !mixedBase &&
             sources->automatic && sources->driver && c.native.ownerPlanner,
         "mixed source graph requires a single ordinary and wizard scheduler");
  if (generations)
    for (unsigned slot = 0; slot < generations->size(); ++slot) {
      if (!(*generations)[slot])
        continue;
      need(slot < n && slot < c.generations.size() &&
               (*generations)[slot] == c.generations[slot] &&
               isOrdinaryCombatType(c.world.creatures[slot].ai.type),
           "World summon slot generation");
    }
  const auto slotCapacity = std::max<std::size_t>(8, n);
  need(c.native.present && s.tick == c.native.tick &&
           s.tick <= INT32_MAX && s.controllers.size() >= 1 && s.controllers.size() <= 8 && n <= 32 &&
           s.usedSummonSlots.size() == slotCapacity &&
           (!generations || generations->size() == slotCapacity),
       "native wizard host identity");
  if (c.native.ownerPlanner) {
    const auto &planner = *c.native.ownerPlanner;
    need(planner.actor < n &&
             isOrdinaryCombatType(c.world.creatures[planner.actor].ai.type) &&
             c.world.creatures[planner.actor].ai.kind == 1,
         "combined owner planner requires an ordinary source");
    if (mixedBase) {
      need((*mixedBase)[0] < (*mixedBase)[1] && (*mixedBase)[1] < n &&
               planner.owner < 8 && !c.world.human[planner.owner] &&
               planner.grouped && planner.grouped->perMember &&
               planner.grouped->replanning && planner.grouped->scheduler,
           "mixed group source configuration");
      for (auto slot : *mixedBase)
        need(!(*generations)[slot] && isOrdinaryCombatType(c.world.creatures[slot].ai.type) &&
                 c.world.creatures[slot].ai.owner == int(planner.owner),
             "mixed group preplaced actor identity");
      const auto members = nativeMixedGroupMembers(c);
      need(planner.members == members &&
               planner.actor == (members.empty() ? mixedBase->front() : members.front()) &&
               (!members.empty() || !planner.activeSerial),
           "mixed group current membership");
    } else
      need(planner.members.empty(), "legacy mixed source requires a singleton");
  }
  if (s.mixed) {
    need(c.native.ownerPlanner && c.native.ownerPlanner->grouped &&
             c.native.ownerPlanner->grouped->scheduler,
         "mixed planner needs a scheduled ordinary source");
    model::validateOwnerBrainDriver(s.mixed->driver);
    const auto &driver = s.mixed->driver;
    const auto &pending = s.mixed->pendingRoots;
    if (sources)
      need(!driver.clock && !driver.phase && driver.execution.empty() && pending.empty(),
           "mixed source graph has a second scheduler");
    else
      need(driver.clock == int(s.tick) && (driver.phase == 0 || driver.phase == MNM_OWNER_QUEUE_ROOT) &&
             (!driver.current || (!pending.empty() && pending.back() == *driver.current)) &&
             pending.size() <= n &&
             std::set<unsigned>(pending.begin(), pending.end()).size() == pending.size(),
         "mixed planner source continuation");
    for (auto serial : driver.execution)
      need(serial && serial < c.native.ownerPlanner->nextSerial,
           "mixed planner execution serial");
  }
  need(s.spells.size() == 104 && s.admission.spells.size() == 104 &&
           s.admission.resource.size() == n &&
           s.admission.direction.size() == n &&
           s.admission.profiles.size() == 8 && s.effectCapacity >= 1 &&
           s.effectCapacity <= 32 && s.effects.size() == s.effectCapacity &&
           s.planningAllocation >= 1 && s.planningAllocation <= 64 &&
           s.regenerationPeriod >= 1 && s.regenerationPeriod <= 10000 &&
           s.regenerationRate <= 1024 && s.nextSerial &&
           s.retirements < s.nextSerial && s.random.left < 250 &&
           s.random.right < 250 &&
           (s.random.right + 250 - s.random.left) % 250 == 103,
       "native wizard storage/configuration");
  for (unsigned i = 0; i < 104; ++i) {
    const auto &v = s.spells[i];
    need(v.range >= 0 && v.range <= 128 && v.speed >= 0 && v.speed <= 64 &&
             v.duration >= 0 && v.duration <= 1000000 &&
             s.admission.spells[i].cost <= 0x7fffff &&
             v.magnitude >= 0 && v.magnitude <= 1000000,
         "native wizard spell definition");
  }
  for (const auto &p : s.admission.profiles) {
    need(p.notices.size() <= 20, "native wizard notice bound");
    for (auto k : p.known)
      need(k <= 1, "native wizard learned flag");
  }
  for (auto direction : s.admission.direction)
    need(direction < 8, "native wizard facing");
  auto cell = [&](model::Cell p) {
    return p.x >= 0 && p.y >= 0 && p.z >= 0 &&
           p.x < c.world.dimensions.x && p.y < c.world.dimensions.y &&
           p.z < c.world.dimensions.z;
  };
  std::set<unsigned> actors, serials;
  const unsigned nextSerial = sources ? sources->nextSerial :
      s.mixed ? c.native.ownerPlanner->nextSerial : s.nextSerial;
  for (const auto &v : s.controllers) {
    need(v.actor < n && actors.insert(v.actor).second &&
             c.world.creatures[v.actor].ai.type == 0 &&
             c.world.creatures[v.actor].ai.kind == 0 &&
             !c.world.creatures[v.actor].form && v.maximumMana >= 1 &&
             v.maximumMana <= 0x7fffff &&
             s.admission.resource[v.actor] <= v.maximumMana * 256u &&
             v.cursor <= n && v.nextThink <= INT32_MAX,
         "native wizard actor/mana identity");
    model::validateOwnerTaskSelection(v.selection,
                                      s.mixed ? unsigned(MixedEvaluatorCount) : 4u);
    need(!v.executionComplete || (s.mixed && v.active), "wizard completion identity");
    if (s.mixed)
      need(v.selection.selected != int(MixedHostile), "mixed wizard evaluator selection");
    auto plan = [&](const auto &p, bool active) {
      if (!p)
        return;
      need(isWizardSpell(p->spell) &&
               v.learned[p->spell] && p->target < n && cell(p->stand) && cell(p->aim) &&
               std::isfinite(p->score) && p->score >= -1 && p->score <= 1 &&
               p->summonWait >= 0 && p->summonWait < INT32_MAX &&
               ((s.mixed && isSummonSpell(p->spell)) || !p->summonWait),
           "native wizard plan admission");
      if (active)
        need(p->serial &&
                 p->serial < nextSerial &&
                 (!s.mixed || p->serial != c.native.ownerPlanner->activeSerial) &&
                 serials.insert(p->serial).second && p->started <= s.tick &&
                 p->expires <= INT32_MAX && p->expires >= p->started && p->expires - p->started <= 1000000,
             "native wizard active task identity");
      else
        need(!p->serial && !p->started && !p->expires && !p->issued,
             "native wizard unsaved task identity");
    };
    plan(v.candidate, false);
    plan(v.best, false);
    plan(v.active, true);
  }
  need(s.retirements + serials.size() == s.nextSerial - 1,
       "native wizard task conservation");
  if (s.mixed) {
    const auto &primary = *c.native.ownerPlanner;
    actors.insert(primary.actor);
    if (primary.activeSerial)
      serials.insert(primary.activeSerial);
    if (summons) {
      need(mixedBase || !s.usedSummonSlots[primary.actor], "ordinary root cannot be a summon");
      auto grouped = [&](unsigned slot) {
        return std::find(primary.members.begin(), primary.members.end(), slot) !=
               primary.members.end();
      };
      std::optional<unsigned> previous;
      for (const auto &source : *summons) {
        need(source.actor < n && s.usedSummonSlots[source.actor] &&
                 actors.insert(source.actor).second &&
                 !grouped(source.actor) &&
                 (!previous || *previous < source.actor),
             "mixed summon source identity");
        if (generations) {
          const auto &actor = c.world.creatures[source.actor].ai;
          need((*generations)[source.actor] && actor.active && actor.health,
               "World summon source must be alive");
        }
        previous = source.actor;
        if (source.activeSerial)
          need(serials.insert(source.activeSerial).second,
               "mixed summon task serial collision");
      }
      for (unsigned slot = 0; slot < n; ++slot) {
        const auto &a = c.world.creatures[slot].ai;
        if (generations && (*generations)[slot] && a.active && a.health)
          need(s.usedSummonSlots[slot], "live World summon needs a birth");
        if (!sources && s.usedSummonSlots[slot] && a.active && a.health &&
            a.owner >= 0 && a.owner < 8 && !c.world.human[a.owner])
          need(grouped(slot) || actors.count(slot), "mixed summon without planner source");
      }
    }
    for (auto source : s.mixed->pendingRoots)
      need(actors.count(source) &&
               (!mixedBase || source != primary.actor || !primary.members.empty()),
           "mixed planner pending source identity");
  }
  if (sources)
    for (const auto &row : sources->planners)
      if (row.planner && row.planner->activeSerial)
        need(serials.insert(row.planner->activeSerial).second,
             "mixed source graph task serial collision");
  if (sources && sources->defence && sources->defence->active)
    need(serials.insert(sources->defence->active->serial).second,
         "mixed defence task serial collision");
  for (const auto &e : s.effects)
    if (e.active) {
      need(e.generation && (e.spell == 41 || e.spell == 42 || e.spell == 73),
           "native wizard effect kind");
      const unsigned expectedAsset = e.spell == 41 ? s.cureAsset : e.spell == 42 ? s.bloodLustAsset : s.projectileAsset;
      const unsigned expectedSequence = e.spell == 41 ? s.cureSequence : e.spell == 42 ? s.bloodLustSequence : s.projectileSequence;
      need(expectedAsset != 0 &&
               e.animationAsset == expectedAsset &&
               e.animationSequence == expectedSequence &&
               !e.animation.reverse && e.animation.forward.pc <= 1000000 &&
               e.animation.forward.delay <= 1000000,
           "native wizard effect animation");
      if (e.spell == 41 || e.spell == 42)
        need(e.cure.source < n && e.cure.target < n && e.cure.spell == e.spell &&
                 (e.cure.type == 11 || e.cure.type == 77) &&
                 (!e.cure.cachedActor || *e.cure.cachedActor < n),
             e.spell == 41 ? "native wizard Cure effect" : "native wizard Blood Lust effect");
      else {
        const auto &p = e.placement;
        need(p.active && p.initialized && p.type == 3 && p.parameters[8] == 73 &&
                 p.parameters[9] <= 64 && p.parameters[6] == e.projectile.attacker &&
                 p.units[0] < unsigned(c.world.dimensions.x)*32u &&
                 p.units[1] < unsigned(c.world.dimensions.y)*32u &&
                 p.units[2] < unsigned(c.world.dimensions.z)*16u &&
                 p.position == std::array<unsigned,3>{p.units[0]>>5,p.units[1]>>5,p.units[2]>>4} &&
                 p.cell == (p.position[2]*unsigned(c.world.dimensions.y)+p.position[1])*unsigned(c.world.dimensions.x)+p.position[0] &&
                 e.movement.movement.motion.changes <= 8192 &&
                 e.projectile.remaining <= unsigned(s.spells[73].duration),
             "native wizard projectile position/lifetime");
        need(e.projectile.type == 3 && e.projectile.spell == 73 &&
                 e.projectile.source < n && e.projectile.attacker < n &&
                 (e.projectile.target == UINT32_MAX ||
                  e.projectile.target < n) &&
                 (!e.projectile.cachedActor || *e.projectile.cachedActor < n) &&
                 (e.movement.candidate == reconstruction::NoCreature ||
                  e.movement.candidate < n),
             "native wizard projectile effect");
      }
    }
}
void validateNativeWizardConfiguration(const Continuation &c, const Continuation &initial) {
  auto need = [](bool b) {
    if (!b) throw std::invalid_argument("native wizard immutable configuration differs");
  };
  need(bool(c.native.wizards) == bool(initial.native.wizards));
  if (!c.native.wizards) return;
  if (const auto &slots = c.native.worldSummonGenerations) {
    for (unsigned i = 0; i < slots->size(); ++i) {
      const bool reserved = i < initial.world.creatures.size() &&
          isOrdinaryCombatType(initial.world.creatures[i].ai.type) &&
          !initial.world.creatures[i].ai.active && !initial.world.creatures[i].ai.health;
      need(bool((*slots)[i]) == reserved);
    }
  }
  if (const auto &base = c.native.mixedGroupBase)
    for (auto slot : *base) {
      need(slot < initial.world.creatures.size());
      const auto &actor = initial.world.creatures[slot].ai;
      need(isOrdinaryCombatType(actor.type) && actor.active && actor.health &&
           actor.owner == int(c.native.ownerPlanner->owner));
    }
  const auto &a=*c.native.wizards, &b=*initial.native.wizards;
  need(a.planningAllocation==b.planningAllocation && a.regenerationRate==b.regenerationRate &&
       a.regenerationPeriod==b.regenerationPeriod && a.effectCapacity==b.effectCapacity &&
       a.cureAsset==b.cureAsset && a.cureSequence==b.cureSequence &&
       a.projectileAsset==b.projectileAsset && a.projectileSequence==b.projectileSequence &&
       a.bloodLustAsset==b.bloodLustAsset && a.bloodLustSequence==b.bloodLustSequence &&
       a.controllers.size()==b.controllers.size() && a.spells.size()==b.spells.size() &&
       a.admission.spells.size()==b.admission.spells.size() && a.admission.specialValue==b.admission.specialValue);
  need(c.world.creatures.size()==initial.world.creatures.size());
  const bool dynamicPool = b.dynamicSummonPool;
  for(unsigned i=0;i<c.world.creatures.size();++i){
    const auto &x=c.world.creatures[i], &y=initial.world.creatures[i];
    if (dynamicPool && c.native.worldSummonGenerations &&
        (*c.native.worldSummonGenerations)[i]) {
      need(x.ai.kind == 1 && isOrdinaryCombatType(x.ai.type) &&
           x.ai.owner >= 0 && x.ai.owner < 8 &&
           x.ai.maximumHealth > 0 && x.ai.maximumHealth <= 100000 &&
           (x.width == 1 || x.width == 2) && x.height >= 1 && x.height <= 5 &&
           x.aimXY == (x.width == 1 ? 16 : 32) && x.aimZ == int(x.height) * 8 &&
           x.movementKind >= 1 && x.movementKind <= 3);
    } else {
      need(x.ai.type==y.ai.type && x.ai.kind==y.ai.kind && x.ai.owner==y.ai.owner &&
           x.ai.maximumHealth==y.ai.maximumHealth && x.width==y.width && x.height==y.height &&
           x.aimXY==y.aimXY && x.aimZ==y.aimZ && x.movementKind==y.movementKind && x.ai.hth==y.ai.hth);
    }
  }
  for(unsigned i=0;i<a.controllers.size();++i){
    const auto &x=a.controllers[i], &y=b.controllers[i];
    need(x.actor==y.actor && x.maximumMana==y.maximumMana && x.producing==y.producing && x.learned==y.learned);
  }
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
