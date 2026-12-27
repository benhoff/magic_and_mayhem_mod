#pragma once
#include "native_providers.hpp"
#include "../../reconstruction/pathfinding/route_line.hpp"
#include "../../reconstruction/pathfinding/route_world.hpp"
#include <optional>
namespace mnm::command_session {
class NativeCreatureGeometry {
  Continuation &state_;
  const NativeCreatureProfile &profile_;
  const NativeProviderState::NativeOccupancyCache *cachedCachePtr_ = nullptr;
  std::uint64_t cachedCacheId_ = 0u;
  const void *cachedCellsData_ = nullptr;
  const void *cachedRowsData_ = nullptr;
  const void *cachedLayersData_ = nullptr;
  std::size_t cachedCellsSize_ = 0u;
  std::uint64_t cachedCellEpoch_ = 0u;
  const void *cachedTerrainData_ = nullptr;
  std::size_t cachedTerrainSize_ = 0u;
  std::optional<reconstruction::CellValidityMapView> cachedView_;
  std::optional<reconstruction::MovementHelpers> cachedMovement_;
  std::optional<reconstruction::CreatureAcceptanceHelpers> cachedAcceptance_;
  reconstruction::CellValidityMapView view();
  NativeProviderState::NativeOccupancyCache &ensureCache();
  void ensureHelpers();
  void invalidateHelpers() noexcept;
  void syncCell(NativeProviderState::NativeOccupancyCache &cache, std::size_t idx);
public:
  NativeCreatureGeometry(Continuation &,const NativeCreatureProfile &);
  NativeCreatureGeometry(const NativeCreatureGeometry &other)
      : state_(other.state_), profile_(other.profile_) {}
  NativeCreatureGeometry(NativeCreatureGeometry &&other) noexcept
      : state_(other.state_), profile_(other.profile_) {}
  NativeCreatureGeometry &operator=(const NativeCreatureGeometry &) = delete;
  NativeCreatureGeometry &operator=(NativeCreatureGeometry &&) = delete;
  reconstruction::CreatureAcceptanceState actor(unsigned) const;
  reconstruction::MovementHelpers movement();
  reconstruction::CreatureAcceptanceHelpers acceptance();
  std::vector<model::Cell> initialStands(unsigned slot);
  bool cell(const model::AutonomousCreature &,model::Cell);
  bool legal(const model::AutonomousCreature &,model::Cell);
  bool terrainPassable(const model::AutonomousCreature &,model::Cell);
  bool ground(const model::AutonomousCreature &,model::Cell);
  bool line(const model::AutonomousCreature &,model::Cell,model::Cell);
  bool bresenhamPath(const model::AutonomousCreature &,model::Cell,model::Cell);
  bool reach(const model::AutonomousCreature &,const model::AutonomousCreature &,model::Cell);
  bool move(const model::AutonomousCreature &,model::Cell,model::Cell,unsigned &);
  bool terrainMove(const model::AutonomousCreature &,model::Cell,model::Cell,unsigned &);
  int height(model::Cell,unsigned width=1);
  void reserve(const model::AutonomousCreature &,model::Cell,bool);
  void syncEditedCell(std::size_t idx);
  void snap(model::AutonomousCreature &,model::Cell);
  void relocateDead(model::AutonomousCreature &,model::Cell);
  reconstruction::ObjectPrefix routeObject(const model::AutonomousCreature &) const;
  reconstruction::NeighborHelpers neighbors(const model::AutonomousCreature &);
  std::shared_ptr<reconstruction::RouteWorldSnapshot> snapshot(const model::AutonomousCreature &,model::Cell);
};
} // namespace mnm::command_session
