#include "control_groups.hpp"
#include <QMap>
#include <QStringList>
#include <algorithm>
#include <cstdint>

namespace mnm::hud {

bool ControlGroupManager::isAliveInSnapshot(const UnitId &id, const HudSnapshot &snapshot) {
  for (const auto &unit : snapshot.units) {
    if (unit.id == id && unit.alive)
      return true;
  }
  return false;
}

bool ControlGroupManager::isUnitIdle(const HudUnitSnapshot &unit) {
  if (!unit.alive || !unit.selectable || unit.isWizard || unit.faction != Faction::friendly)
    return false;
  if (!unit.orders.has_value())
    return true;
  const auto &ord = *unit.orders;
  return ord.activeText.trimmed().isEmpty() && ord.queuedTexts.empty() &&
         !ord.guardTarget.has_value() && !ord.patrolling && !ord.pending;
}

bool ControlGroupManager::assign(int group, const std::vector<UnitId> &units) {
  if (!validGroup(group))
    return false;
  auto &slot = groups_[std::size_t(group - 1)];
  slot.clear();
  for (const auto &id : units) {
    if (std::find(slot.begin(), slot.end(), id) == slot.end())
      slot.push_back(id);
  }
  return true;
}

bool ControlGroupManager::append(int group, const std::vector<UnitId> &units) {
  if (!validGroup(group))
    return false;
  auto &slot = groups_[std::size_t(group - 1)];
  for (const auto &id : units) {
    if (std::find(slot.begin(), slot.end(), id) == slot.end())
      slot.push_back(id);
  }
  return true;
}

bool ControlGroupManager::clear(int group) {
  if (!validGroup(group))
    return false;
  groups_[std::size_t(group - 1)].clear();
  return true;
}

void ControlGroupManager::clearAll() {
  for (auto &slot : groups_)
    slot.clear();
  lastCycledIdle_.reset();
}

void ControlGroupManager::prune(const HudSnapshot &snapshot) {
  for (auto &slot : groups_) {
    slot.erase(std::remove_if(slot.begin(), slot.end(),
                              [&](const UnitId &id) { return !isAliveInSnapshot(id, snapshot); }),
               slot.end());
  }
  if (lastCycledIdle_ && !isAliveInSnapshot(*lastCycledIdle_, snapshot))
    lastCycledIdle_.reset();
}

std::vector<UnitId> ControlGroupManager::recall(int group, const HudSnapshot *liveSnapshot) const {
  if (!validGroup(group))
    return {};
  const auto &slot = groups_[std::size_t(group - 1)];
  if (!liveSnapshot)
    return slot;
  std::vector<UnitId> out;
  out.reserve(slot.size());
  for (const auto &id : slot) {
    if (isAliveInSnapshot(id, *liveSnapshot))
      out.push_back(id);
  }
  return out;
}

std::array<unsigned, ControlGroupManager::kGroupCount>
ControlGroupManager::groupCounts(const HudSnapshot *liveSnapshot) const {
  std::array<unsigned, kGroupCount> counts{};
  for (int g = 1; g <= kGroupCount; ++g) {
    counts[std::size_t(g - 1)] = static_cast<unsigned>(recall(g, liveSnapshot).size());
  }
  return counts;
}

std::array<unsigned, ControlGroupManager::kGroupCount>
ControlGroupManager::groupHealthPercents(const HudSnapshot &liveSnapshot) const {
  std::array<unsigned, kGroupCount> pcts{};
  for (int g = 1; g <= kGroupCount; ++g) {
    const auto &slot = groups_[std::size_t(g - 1)];
    std::uint64_t totalHp = 0;
    std::uint64_t totalMax = 0;
    for (const auto &id : slot) {
      for (const auto &u : liveSnapshot.units) {
        if (u.id == id && u.alive) {
          totalHp += u.health;
          totalMax += std::max(1u, u.maxHealth);
          break;
        }
      }
    }
    if (totalMax > 0u) {
      pcts[std::size_t(g - 1)] =
          static_cast<unsigned>(std::clamp<std::uint64_t>((totalHp * 100u) / totalMax, 0u, 100u));
    }
  }
  return pcts;
}

std::array<QString, ControlGroupManager::kGroupCount>
ControlGroupManager::groupSummaries(const HudSnapshot &liveSnapshot) const {
  std::array<QString, kGroupCount> summaries{};
  for (int g = 1; g <= kGroupCount; ++g) {
    const auto &slot = groups_[std::size_t(g - 1)];
    QMap<QString, unsigned> byName;
    for (const auto &id : slot) {
      for (const auto &u : liveSnapshot.units) {
        if (u.id == id && u.alive) {
          const QString label = u.name.isEmpty() ? QStringLiteral("Unit") : u.name;
          byName[label] = byName.value(label, 0u) + 1u;
          break;
        }
      }
    }
    if (byName.isEmpty())
      continue;
    QStringList parts;
    for (auto it = byName.cbegin(); it != byName.cend(); ++it) {
      parts.push_back(it.value() > 1u ? QStringLiteral("%1× %2").arg(it.value()).arg(it.key())
                                      : it.key());
    }
    summaries[std::size_t(g - 1)] = parts.join(QStringLiteral(", "));
  }
  return summaries;
}

std::optional<int> ControlGroupManager::firstGroupFor(const UnitId &id) const {
  for (int g = 1; g <= kGroupCount; ++g) {
    const auto &slot = groups_[std::size_t(g - 1)];
    if (std::find(slot.begin(), slot.end(), id) != slot.end())
      return g;
  }
  return std::nullopt;
}

std::vector<UnitId> ControlGroupManager::idleFriendlyCreatures(const HudSnapshot &snapshot) {
  const auto producingMana = [&](const HudUnitSnapshot &unit) -> bool {
    for (const auto &pop : snapshot.placesOfPower) {
      if (pop.holder && *pop.holder == unit.id)
        return true;
      if (pop.owner == Faction::friendly && !pop.contested && unit.cell == pop.cell)
        return true;
    }
    return false;
  };
  std::vector<UnitId> idle;
  for (const auto &unit : snapshot.units) {
    if (isUnitIdle(unit) && !producingMana(unit))
      idle.push_back(unit.id);
  }
  std::sort(idle.begin(), idle.end());
  idle.erase(std::unique(idle.begin(), idle.end()), idle.end());
  return idle;
}

std::optional<UnitId>
ControlGroupManager::cycleIdleCreature(const HudSnapshot &snapshot,
                                       const std::vector<UnitId> &currentSelection) {
  const auto idle = idleFriendlyCreatures(snapshot);
  if (idle.empty()) {
    lastCycledIdle_.reset();
    return std::nullopt;
  }

  std::optional<UnitId> anchor = lastCycledIdle_;
  if (currentSelection.size() == 1 &&
      std::find(idle.begin(), idle.end(), currentSelection.front()) != idle.end()) {
    anchor = currentSelection.front();
  }

  std::size_t nextIndex = 0;
  if (anchor.has_value()) {
    const auto it = std::find(idle.begin(), idle.end(), *anchor);
    if (it != idle.end()) {
      nextIndex = (static_cast<std::size_t>(std::distance(idle.begin(), it)) + 1u) % idle.size();
    }
  }
  lastCycledIdle_ = idle[nextIndex];
  return lastCycledIdle_;
}

std::optional<CellCoord> ControlGroupManager::centroidOf(const std::vector<UnitId> &units,
                                                         const HudSnapshot &snapshot) {
  std::int64_t sx = 0, sy = 0, sz = 0;
  std::int64_t count = 0;
  for (const auto &id : units) {
    for (const auto &u : snapshot.units) {
      if (u.id == id && u.alive) {
        sx += u.cell.x;
        sy += u.cell.y;
        sz += u.cell.z;
        ++count;
        break;
      }
    }
  }
  if (count == 0)
    return std::nullopt;
  return CellCoord{int(sx / count), int(sy / count), int(sz / count)};
}

} // namespace mnm::hud
