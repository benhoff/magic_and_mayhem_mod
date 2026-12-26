#pragma once

#include "hud_snapshot.hpp"
#include <array>
#include <optional>
#include <vector>

namespace mnm::hud {

// Pure presentation/session helper tracking RTS control groups (1..9) and
// round-robin idle friendly creature cycling over semantic HudSnapshot units.
// Independent of QWidget, Wine, and engine pointers.
class ControlGroupManager final {
public:
  static constexpr int kGroupCount = 9;

  // Assigns unique units to group 1..9 (replaces existing members). Returns false on invalid group.
  bool assign(int group, const std::vector<UnitId> &units);
  // Appends unique units to group 1..9 (for Ctrl+Shift+1..9). Returns false on invalid group.
  bool append(int group, const std::vector<UnitId> &units);
  bool clear(int group);
  void clearAll();

  // Removes any members that are dead or absent from snapshot.units.
  void prune(const HudSnapshot &snapshot);

  // Recalls members of group 1..9; when liveSnapshot is provided, filters to alive present units.
  std::vector<UnitId> recall(int group, const HudSnapshot *liveSnapshot = nullptr) const;
  std::array<unsigned, kGroupCount> groupCounts(const HudSnapshot *liveSnapshot = nullptr) const;
  std::array<unsigned, kGroupCount> groupHealthPercents(const HudSnapshot &liveSnapshot) const;
  std::array<QString, kGroupCount> groupSummaries(const HudSnapshot &liveSnapshot) const;
  std::optional<int> firstGroupFor(const UnitId &id) const;

  // Returns alive, selectable, non-wizard friendly creatures with no active or queued orders.
  static std::vector<UnitId> idleFriendlyCreatures(const HudSnapshot &snapshot);

  // Cycles deterministically round-robin through idleFriendlyCreatures(snapshot).
  std::optional<UnitId> cycleIdleCreature(const HudSnapshot &snapshot,
                                          const std::vector<UnitId> &currentSelection);

  // Computes average map cell for camera centering on double-tap group recall.
  static std::optional<CellCoord> centroidOf(const std::vector<UnitId> &units,
                                             const HudSnapshot &snapshot);

private:
  static bool validGroup(int group) { return group >= 1 && group <= kGroupCount; }
  static bool isAliveInSnapshot(const UnitId &id, const HudSnapshot &snapshot);
  static bool isUnitIdle(const HudUnitSnapshot &unit);

  std::array<std::vector<UnitId>, kGroupCount> groups_{};
  std::optional<UnitId> lastCycledIdle_;
};

} // namespace mnm::hud
