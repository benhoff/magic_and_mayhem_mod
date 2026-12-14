#pragma once
#include "../apps/native-encounter/encounter.hpp"
#include "../apps/command-session/native_owner_sources.hpp"
#include "../reconstruction/combat/control.hpp"
#include "../apps/command-session/native_geometry.hpp"
#include <algorithm>

// Test player for the installed Plains veterancy and roster battles. No private
// memory: a newly loaded World makes the same decision as the original session.
namespace mnm::skirmish {
using command_session::Continuation;
enum class Action { wait, summon, capture, attack, cure, sphere, summonFaun, bloodLust };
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

inline Decision decide(const Continuation &c, const encounter::Profile &profile) {
  const auto &w = *c.native.wizards;
  const auto wizard = w.controllers[0].actor;
  const auto &actors = c.world.creatures;
  const auto &caster = actors.at(wizard).ai;
  const auto site = encounter::manaSite(c);
  const bool roster = w.controllers[0].learned[19] || w.controllers[0].learned[42];
  const auto handle = [&](unsigned i) { return game::Handle{i, c.generations.at(i)}; };
  const auto affordable = [&](unsigned spell) {
    return w.admission.resource.at(wizard) / 256u >= w.admission.spells.at(spell).cost;
  };
  const auto inRange = [&](unsigned i, unsigned spell) {
    return command_session::model::creatureDistance(caster.position, actors[i].ai.position,
                                                    c.world.dimensions) <= int(w.spells.at(spell).range);
  };
  const auto pendingBloodLust = [&](unsigned slot) {
    return std::any_of(w.effects.begin(), w.effects.end(), [&](const auto &e) {
      return e.active && e.spell == 42 && e.cure.target == slot;
    });
  };
  const auto orderable = [&](const command_session::model::AutonomousCreature &u) {
    const auto &ai = u.ai;
    return ai.health && ai.pending != 8 && ai.behavior != 6 && ai.behavior != 8 &&
           ai.behavior != 15 && ai.behavior != 16 && !u.mode && !u.block784 &&
           !u.blockDE3 && !u.form && !u.block71c && !u.block723;
  };
  std::vector<game::Handle> allies;
  std::optional<unsigned> enemy, wounded, unbuffed;
  bool freeCroc = false, freeFaun = false;
  for (unsigned i = 0; i < actors.size(); ++i) {
    const auto &a = actors[i].ai;
    if (!living(c, i)) {
      if (roster && a.owner == 0 && command_session::nativeWorldSummonAvailable(c, i)) {
        if (a.type == 17)
          freeCroc = true;
        else if (a.type == 19)
          freeFaun = true;
      }
      continue;
    }
    if (a.owner != 0) {
      // Use the local owner's sight, even when the debug view shows more.
      if (a.visible[0] && (!enemy || a.type == 0 ||
          (actors[*enemy].ai.type != 0 && int(i) == site.enemy)))
        enemy = i;
    } else {
      if (encounter::isCombatCreature(a.type)) {
        allies.push_back(handle(i));
        if (roster && w.controllers[0].learned[42] && !c.maintenance.at(i).timer94 &&
            !pendingBloodLust(i) && inRange(i, 42) &&
            (!unbuffed || (actors[*unbuffed].ai.type != 19 && a.type == 19)))
          unbuffed = i;
      }
      if (a.health * 2 < a.maximumHealth && inRange(i, 41) &&
          (!wounded || i == wizard || (*wounded != wizard && a.health < actors[*wounded].ai.health)))
        wounded = i;
    }
  }

  const bool ready = !caster.motion && !caster.engaged && caster.behavior != 8;
  if (!roster) {
    if (ready && allies.size() < 3 && affordable(17))
      return {Action::summon};
  } else {
    // Summon width-1 Faun first so it spawns beside the wizard without
    // overlapping the Place of Power, then capture, then summon Crocodile.
    if (ready && freeFaun && w.controllers[0].learned[19] && affordable(19))
      return {Action::summonFaun};
  }
  // Keep a friendly creature at the diamond. Avoid restarting a move already in progress.
  if (site.player < 0 && site.enemy < 0 && !allies.empty()) {
    const auto holder = allies.back();
    const auto &a = actors[holder.slot];
    if (a.destination == site.center && (a.ai.behavior == 2 || a.ai.pending == 2)) {
      allies.pop_back();
    } else if (orderable(a)) {
      // Occupation uses the stand, while admission checks the entire footprint.
      auto state = c;
      command_session::NativeCreatureGeometry geometry(state, profile.native);
      const auto &mover = state.world.creatures.at(holder.slot);
      if (geometry.legal(mover, site.center) && geometry.ground(mover, site.center))
        return {Action::capture, {holder}};
    }
  }
  if (roster && ready && freeCroc && affordable(17))
    return {Action::summon};
  if (roster && ready && unbuffed && affordable(42))
    return {Action::bloodLust, {}, handle(*unbuffed)};
  if (enemy) {
    Decision order{Action::attack, {}, handle(*enemy)};
    for (auto h : allies) {
      const auto &u = actors[h.slot];
      const auto &a = u.ai;
      if (int(h.slot) != site.player && orderable(u) &&
          !(a.target == int(*enemy) && (a.behavior == 3 || a.pending == 3)))
        order.units.push_back(h);
    }
    if (!order.units.empty())
      return order;
  }
  if (ready && wounded && affordable(41))
    return {Action::cure, {}, handle(*wounded)};
  if (ready && enemy && affordable(73) && inRange(*enemy, 73) &&
      (!roster || encounter::clearSpellShot(c, profile, wizard, *enemy)))
    return {Action::sphere, {}, handle(*enemy)};
  return {};
}
} // namespace mnm::skirmish
