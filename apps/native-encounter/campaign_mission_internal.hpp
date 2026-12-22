#pragma once
#include "campaign_mission.hpp"
#include "../command-session/native_owner_planner.hpp"
#include "../command-session/native_owner_sources.hpp"
#include <algorithm>
#include <stdexcept>
#include <string>
#include <string_view>

namespace mnm::encounter::mission_detail {

inline void need(bool cond, const char *why) {
  if (!cond)
    throw std::invalid_argument(why);
}

inline std::string asciiLower(std::string_view sv) {
  std::string out(sv);
  for (char &c : out) {
    if (c >= 'A' && c <= 'Z')
      c = char(c - 'A' + 'a');
  }
  return out;
}

inline std::string trim(std::string_view sv) {
  std::size_t a = 0;
  while (a < sv.size() && (sv[a] == ' ' || sv[a] == '\t' || sv[a] == '\r' || sv[a] == '\n'))
    ++a;
  std::size_t b = sv.size();
  while (b > a && (sv[b - 1] == ' ' || sv[b - 1] == '\t' || sv[b - 1] == '\r' || sv[b - 1] == '\n'))
    --b;
  return std::string(sv.substr(a, b - a));
}

inline bool eqIgnoreCase(std::string_view a, std::string_view b) {
  return asciiLower(trim(a)) == asciiLower(trim(b));
}

inline bool isLiving(const cs::model::AutonomousCreature &a) {
  return a.ai.active && a.ai.health > 0;
}

inline void syncMixedSummonSource(cs::Continuation &c, unsigned slot) {
  if (!c.native.mixedSummonSources || !c.native.wizards ||
      slot >= c.world.creatures.size())
    return;
  auto &sources = *c.native.mixedSummonSources;
  auto &ws = *c.native.wizards;
  for (auto it = sources.begin(); it != sources.end();) {
    if (it->actor == slot) {
      if (it->activeSerial)
        ++ws.retirements;
      it = sources.erase(it);
    } else {
      ++it;
    }
  }
  if (ws.mixed) {
    auto &pending = ws.mixed->pendingRoots;
    pending.erase(std::remove(pending.begin(), pending.end(), slot), pending.end());
    if (ws.mixed->driver.current && *ws.mixed->driver.current == slot) {
      ws.mixed->driver.current.reset();
      ws.mixed->driver.phase = 0;
    }
  }
  if (c.native.ownerSources) {
    cs::updateNativeWorldPlannerSources(c);
    return;
  }
  const auto &creature = c.world.creatures[slot];
  const auto &a = creature.ai;
  const bool used = slot < ws.usedSummonSlots.size() && ws.usedSummonSlots[slot] != 0;
  const bool plannerEligible =
      (a.type == 0 && a.kind == 0) ||
      (cs::isOrdinaryCombatType(a.type) && a.kind == 1 && !a.flag704);
  const bool hasLivingWizard = std::any_of(
      ws.controllers.begin(), ws.controllers.end(), [&](const auto &ctrl) {
        if (ctrl.actor >= c.world.creatures.size())
          return false;
        const auto &w = c.world.creatures[ctrl.actor].ai;
        return w.active && w.health > 0 && w.owner == a.owner;
      });
  if (!used || !a.active || a.health == 0 || a.owner < 0 || a.owner >= 8 ||
      c.world.human[static_cast<std::size_t>(a.owner)] || !plannerEligible ||
      !hasLivingWizard)
    return;
  if (ws.mixed && c.native.ownerPlanner) {
    const auto &primary = *c.native.ownerPlanner;
    if (primary.actor == slot ||
        std::find(primary.members.begin(), primary.members.end(), slot) !=
            primary.members.end())
      return;
  }
  const auto at = std::lower_bound(
      sources.begin(), sources.end(), slot,
      [](const auto &s, unsigned id) { return s.actor < id; });
  sources.insert(at, cs::makeNativeOwnerSingleton(static_cast<unsigned>(a.owner),
                                                  slot, c.seed + slot));
}

} // namespace mnm::encounter::mission_detail
