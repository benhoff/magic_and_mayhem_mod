#pragma once
#include "../apps/native-encounter/encounter.hpp"
#include "../reconstruction/combat/control.hpp"
#include "../apps/command-session/native_geometry.hpp"

// Test player for the installed Plains veterancy battle. No private memory:
// a newly loaded World makes the same decision as the original session.
namespace mnm::skirmish {
using command_session::Continuation;
enum class Action { wait, summon, capture, attack, cure, sphere };
struct Decision {
  Action action = Action::wait;
  std::vector<game::Handle> units{};
  game::Handle target{};
};

inline bool living(const Continuation &c, unsigned slot) {
  const auto &a = c.world.creatures.at(slot).ai;
  return a.active && a.health > 0;
}

inline const char *result(const Continuation &c) {
  const auto &w = *c.native.wizards;
  if (!living(c, w.controllers[0].actor))
    return "defeat";
  if (!living(c, w.controllers[1].actor))
    return "victory";
  return nullptr;
}

inline Decision decide(const Continuation &c, const command_session::NativeCreatureProfile &profile) {
  const auto &w = *c.native.wizards;
  const auto wizard = w.controllers[0].actor;
  const auto &actors = c.world.creatures;
  const auto &caster = actors.at(wizard).ai;
  const auto site = encounter::manaSite(c);
  const auto handle = [&](unsigned i) { return game::Handle{i, c.generations.at(i)}; };
  const auto affordable = [&](unsigned spell) {
    return w.admission.resource.at(wizard) / 256u >= w.admission.spells.at(spell).cost;
  };
  const auto inRange = [&](unsigned i, unsigned spell) {
    return command_session::model::creatureDistance(caster.position, actors[i].ai.position,
                                                    c.world.dimensions) <= int(w.spells.at(spell).range);
  };
  std::vector<game::Handle> allies;
  std::optional<unsigned> enemy, wounded;
  for (unsigned i = 0; i < actors.size(); ++i) {
    const auto &a = actors[i].ai;
    if (!living(c, i))
      continue;
    if (a.owner != 0) {
      // Use the local owner's sight, even when the debug view shows more.
      if (a.visible[0] && (!enemy || a.type == 0 ||
          (actors[*enemy].ai.type != 0 && int(i) == site.enemy)))
        enemy = i;
    } else {
      if (a.type == 17)
        allies.push_back(handle(i));
      if (a.health * 2 < a.maximumHealth && inRange(i, 41) &&
          (!wounded || i == wizard || (*wounded != wizard && a.health < actors[*wounded].ai.health)))
        wounded = i;
    }
  }

  const bool ready = !caster.motion && !caster.engaged && caster.behavior != 8;
  if (ready && allies.size() < 3 && affordable(17))
    return {Action::summon};
  // Keep a Crocodile at the diamond. Avoid restarting a move already in progress.
  if (site.player < 0 && site.enemy < 0 && !allies.empty()) {
    const auto holder = allies.back();
    const auto &a = actors[holder.slot];
    if (a.destination == site.center && (a.ai.behavior == 2 || a.ai.pending == 2)) {
      allies.pop_back();
    } else if (a.ai.behavior != 8) {
      // Occupation uses the stand, while admission checks the entire footprint.
      auto state = c;
      command_session::NativeCreatureGeometry geometry(state, profile);
      const auto &mover = state.world.creatures.at(holder.slot);
      if (geometry.legal(mover, site.center) && geometry.ground(mover, site.center))
        return {Action::capture, {holder}};
    }
  }
  if (enemy) {
    Decision order{Action::attack, {}, handle(*enemy)};
    for (auto h : allies) {
      const auto &a = actors[h.slot].ai;
      if (int(h.slot) != site.player && a.behavior != 8 &&
          !(a.target == int(*enemy) && (a.behavior == 3 || a.pending == 3)))
        order.units.push_back(h);
    }
    if (!order.units.empty())
      return order;
  }
  if (ready && wounded && affordable(41))
    return {Action::cure, {}, handle(*wounded)};
  if (ready && enemy && affordable(73) && inRange(*enemy, 73))
    return {Action::sphere, {}, handle(*enemy)};
  return {};
}
} // namespace mnm::skirmish
