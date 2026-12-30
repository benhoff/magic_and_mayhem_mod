#include "native_regional_danger.hpp"
#include "native_owner_planner.hpp"
#include "native_wizard_state.hpp"
#include <algorithm>
#include <cstring>
#include <stdexcept>
namespace mnm::command_session {
namespace {
void observe(Continuation &c, const NativeCreatureProfile &p) {
  if (!c.native.regionalDanger)
    return;
  auto &d = *c.native.regionalDanger;
  auto &in = d.inputs;
  in.tick = int(c.native.tick);
  in.dimensions = c.world.dimensions;
  in.allied = c.world.relation;
  // GAP-512B-24 (0x0053a522 / 0x00523070): populate regionalRiskPowers from
  // SPELL_91.SpellStrength (0x6c12bf) and SPELL_92.SpellStrength (0x6c1590).
  if (c.native.wizards && c.native.wizards->spellMeta.size() > 92u &&
      c.native.regionalRiskPowers[0] == 0u && c.native.regionalRiskPowers[1] == 0u) {
    c.native.regionalRiskPowers[0] =
        unsigned(std::max(0, c.native.wizards->spellMeta[91].strength));
    c.native.regionalRiskPowers[1] =
        unsigned(std::max(0, c.native.wizards->spellMeta[92].strength));
  }
  const auto creatureCount = c.world.creatures.size();
  bool canonical = (in.actors.size() == creatureCount);
  if (canonical) {
    for (std::size_t i = 0; i < creatureCount; ++i) {
      if (in.actors[i].slot != int(c.world.creatures[i].ai.slot)) {
        canonical = false;
        break;
      }
    }
  }
  std::vector<model::RegionalDangerActor> rebuilt;
  if (!canonical)
    rebuilt.reserve(creatureCount);
  for (std::size_t i = 0; i < creatureCount; ++i) {
    const auto &a = c.world.creatures[i];
    model::RegionalDangerActor *dst = nullptr;
    if (canonical) {
      dst = &in.actors[i];
    } else {
      const auto old =
          std::find_if(in.actors.begin(), in.actors.end(),
                       [&](auto &v) { return v.slot == int(a.ai.slot); });
      rebuilt.push_back(old == in.actors.end() ? model::RegionalDangerActor{}
                                               : *old);
      dst = &rebuilt.back();
    }
    auto &out = *dst;
    out.slot = int(a.ai.slot);
    out.owner = a.ai.owner;
    out.region = a.region;
    out.position = a.ai.position;
    out.type = a.ai.type;
    out.typeClass = a.ai.kind;
    out.height = a.height;
    out.width = a.width;
    out.movementKind = a.movementKind;
    out.health = a.ai.health;
    out.active = a.ai.active;
    out.threat = c.execution.at(a.ai.slot).combatValue[5];
    // GAP-512B-24 (0x00529e40 / 0x00529fd9): sync actor.resource (+0xe8) and
    // maximumResource from live wizard mana admission/controller state.
    if (c.native.wizards && a.ai.slot < c.native.wizards->admission.resource.size()) {
      out.resource = c.native.wizards->admission.resource[a.ai.slot];
      for (const auto &ctrl : c.native.wizards->controllers) {
        if (ctrl.actor == a.ai.slot) {
          out.maximumResource = ctrl.maximumMana;
          break;
        }
      }
    }
    out.inventoryResource = 0;
    for (const auto &entry : a.inventory)
      if (entry.kind == 19 && entry.available)
        out.inventoryResource += entry.magnitude * 256u;
    out.animationKind = a.animationKind;
    out.ranged = a.ai.ranged != 0;
    // Exact Chaos.exe CreatureDef+0x34 (FireRange in tiles, stored in a.rangedDistance);
    // fall back to a.ai.ranged for synthetic unit-test fixtures that omit rangedDistance.
    out.attackRange = a.rangedDistance > 0 ? int(a.rangedDistance) : int(a.ai.ranged);
    out.flying = a.ai.flying != 0;
    out.flag104 = a.flag104 != 0;
    out.status114 = c.maintenance.at(a.ai.slot).status114 != 0;
    out.block7c = a.block7c != 0;
    out.block723 = a.block723 != 0;
    out.behavior14 = a.ai.behavior == 14;
    int routeCost = p.types.at(a.ai.type).routeCostFactor;
    if (const auto ovIt = c.native.actorMotionOverrides.find(a.ai.slot);
        ovIt != c.native.actorMotionOverrides.end() && ovIt->second.routeCostFactor > 0) {
      routeCost = ovIt->second.routeCostFactor;
    }
    unsigned age = unsigned(routeCost);
    if (c.maintenance.at(a.ai.slot).status778)
      age *= 2;
    std::memcpy(&out.aging, &age, 4);
    if (c.maintenance.at(a.ai.slot).status77c)
      out.aging /= 2;
  }
  if (!canonical)
    in.actors = std::move(rebuilt);
  // GAP-512B-24 (0x0041f6a0 / 0x004202e0 / 0x00420e20): sync active spell
  // effects (0x41 Pestilence, 0x45 Totem of Life, 0x46 Guardian, 0x5b Totem
  // of Fear, 0x5c Lorelei), world hazards (75 Tornado +10, 34 Meteor Shower
  // damage/10, 88 Storm Lightning damage/10), and Places of Power.
  if (c.native.wizards && !c.native.wizards->spellMeta.empty()) {
    const auto &ws = *c.native.wizards;
    in.effects.clear();
    in.hazards.clear();
    for (const auto &ef : ws.effects) {
      if (!ef.active || !ef.extended)
        continue;
      const auto &ex = *ef.extended;
      if (ex.kind == NativeExtendedEffectKind::castDelivery ||
          ex.kind == NativeExtendedEffectKind::summonThrow)
        continue;
      const unsigned sp = ef.spell;
      if ((sp == 0x41u || sp == 0x45u || sp == 0x46u || sp == 0x5bu || sp == 0x5cu) &&
          ex.owner < 8u && in.effects.size() < 128u) {
        int rad = int(ex.radius);
        if (rad <= 0 && sp < ws.spellMeta.size())
          rad = int(ws.spellMeta[sp].radius);
        in.effects.push_back({sp, int(ex.owner), std::max(0, rad), ex.aim});
      } else if (sp == 75u && in.hazards.size() < 128u) {
        // List 1 (0x689908): Tornado, fixed +10 with radius SPELL_75.SpellStrength (0x6be5af).
        int rad = (75u < ws.spellMeta.size() && ws.spellMeta[75u].strength > 0)
                      ? ws.spellMeta[75u].strength
                      : int(std::max(1u, ex.radius));
        in.hazards.push_back({ex.aim, std::max(0, rad), 10u});
      } else if ((sp == 34u || sp == 88u) &&
                 ex.kind == NativeExtendedEffectKind::bombardment &&
                 in.hazards.size() < 128u) {
        // Lists 2/3 (0x6898fc / 0x6898f0): Meteor Shower (34) / Storm Lightning (88)
        // bombardment controllers only (exclude spawned falling meteor ET 35 / blast ET 36
        // projectiles), amount = Damage / 10 (0x6b7387 / 0x6c0b9d).
        int rad = int(ex.radius);
        if (rad <= 0 && sp < ws.spellMeta.size())
          rad = int(ws.spellMeta[sp].radius);
        const int dmg = ex.damage > 0
                            ? ex.damage
                            : (sp < ws.spellMeta.size() ? ws.spellMeta[sp].damage : 0);
        in.hazards.push_back({ex.aim, std::max(0, rad), unsigned(std::max(0, dmg)) / 10u});
      }
    }
    if (in.observationPoints.empty() && !ws.strategic.powerPoints.empty()) {
      const std::size_t n = std::min<std::size_t>(ws.strategic.powerPoints.size(), 128u);
      in.observationPoints.assign(ws.strategic.powerPoints.begin(),
                                  ws.strategic.powerPoints.begin() + std::ptrdiff_t(n));
    }
  }
  d.state.actorSupport.resize(in.actors.size());
  if (c.native.ownerKnowledge)
    return;
  for (unsigned owner = 0; owner < 8; ++owner) {
    auto &memories = in.memories[owner];
    for (const auto &a : in.actors) {
      const auto &actor = c.world.creatures.at(unsigned(a.slot));
      if (!actor.ai.visible[owner])
        continue;
      auto at = std::lower_bound(memories.begin(), memories.end(), a.slot,
                                 [](auto &v, int key) { return v.key < key; });
      if (a.owner == int(owner) || in.allied[owner][unsigned(a.owner)]) {
        if (at != memories.end() && at->key == a.slot)
          memories.erase(at);
        continue;
      }
      model::RegionalDangerMemory memory{a.slot, in.tick, a};
      if (at != memories.end() && at->key == a.slot)
        *at = memory;
      else
        memories.insert(at, memory);
    }
  }
}
} // namespace
void prepareNativeRegionalDanger(Continuation &c,
                                 const NativeCreatureProfile &p,
                                 model::RegionalDangerInputs inputs) {
  if (!c.native.present || !c.native.route.useRegions ||
      c.native.regions.empty() || c.world.creatures.size() > 125)
    throw std::invalid_argument(
        "native danger requires an admitted regional world");
  auto staged = c;
  inputs.dimensions = c.world.dimensions;
  inputs.tick = int(c.native.tick);
  staged.native.regionalDanger.emplace();
  auto &v = *staged.native.regionalDanger;
  v.inputs = std::move(inputs);
  const auto count = c.native.regions.size();
  v.state.pendingDanger.resize(count);
  v.state.pendingDeduction.resize(count);
  v.state.pendingBase.resize(count);
  v.state.actorSupport.resize(v.inputs.actors.size());
  observe(staged, p);
  validate(staged);
  c = std::move(staged);
}

void updateNativeRegionalDanger(Continuation &c,
                                const NativeCreatureProfile &p) {
  if (!c.native.regionalDanger)
    return;
  observe(c, p);
  auto &d = *c.native.regionalDanger;
  auto &in = d.inputs;
  if (c.native.ownerKnowledge)
    model::markOwnerKnowledge(*c.native.ownerKnowledge, in.tick);
  model::updateRegionalDanger(c.native.regions, d.state, in);
  model::updateRegionalDeduction(c.native.regions, d.state, in);
  if (c.native.ownerKnowledge) {
    std::vector<model::OwnerObservation> observations;
    observations.reserve(in.actors.size());
    for (const auto &actor : in.actors) {
      const auto &live = c.world.creatures.at(unsigned(actor.slot));
      const bool stageS6 = c.native.wizards && !c.native.wizards->spellMeta.empty();
      if (!stageS6 && c.native.ownerPlanner && c.native.wizards && live.ai.type == 0)
        continue;
      observations.push_back({actor, live.finePosition, live.ai.visible,
                             p.types.at(actor.type).routeCostFactor});
      if (c.native.ownerPlanner &&
          (stageS6
               ? (live.ai.type < 28u && (live.ai.kind == 0 || live.ai.kind == 1))
               : ((c.native.wizards && live.ai.type == 0 && live.ai.kind == 0) ||
                  (isOrdinaryCombatType(live.ai.type) && live.ai.kind == 1 && !live.block7c &&
                   !live.form)))) {
        observations.back().planning = nativeOwnerPlannerActor(c, p, unsigned(actor.slot));
      }
    }
    model::updateOwnerKnowledge(*c.native.ownerKnowledge, in.tick, in.dimensions,
                                in.enabled, in.allied, observations);
    for (unsigned owner = 0; owner < 8; ++owner) {
      in.memories[owner].clear();
      for (const auto &r : c.native.ownerKnowledge->records[owner])
        in.memories[owner].push_back(r.memory);
    }
  }
}
void prepareNativeOwnerKnowledge(Continuation &c) {
  if (!c.native.regionalDanger || c.native.ownerKnowledge)
    throw std::invalid_argument("owner knowledge requires fresh danger setup");
  auto staged = c;
  staged.native.ownerKnowledge.emplace();
  for (auto &records : staged.native.regionalDanger->inputs.memories)
    records.clear();
  // Replacing an already active producer would mix two observation domains.
  const auto &s = staged.native.regionalDanger->state;
  if (!s.resetDanger || !s.resetDeduction)
    throw std::invalid_argument("owner knowledge requires unadvanced danger");
  validate(staged);
  c = std::move(staged);
}
} // namespace mnm::command_session
