#include "native_regional_graph.hpp"
#include "../../game/simulation/pe32_blast_wave.hpp"
#include "native_owner_sources.hpp"
#include "native_owner_visibility.hpp"
#include "../../game/simulation/pe32_pathfinding_scheduler.hpp"
#include "../../reconstruction/creature-ai/regional_startup_graph.hpp"
#include "native_wizard_state.hpp"
#include <algorithm>
#include <cstring>
#include <stdexcept>
namespace mnm::command_session {
namespace r = reconstruction;
namespace {
r::Coordinates xyz(model::Cell p) { return {p.x, p.y, p.z}; }
model::Cell cell(r::Coordinates p) { return {p.x, p.y, p.z}; }
} // namespace
model::RegionalGraphServices
nativeRegionalGraphServices(Continuation &c, const NativeCreatureProfile &p,
                            NativeCreatureGeometry &geometry) {
  model::RegionalGraphServices s;
  s.dimensions = c.world.dimensions;
  s.boundary = p.boundary;
  auto h = geometry.movement();
  s.kind = [&c](auto q) {
    auto d = c.world.dimensions;
    return unsigned(c.native.cells.at((q.z * d.y + q.y) * d.x + q.x).kind);
  };
  // A width-one wrapper equals the direct4f3440 scan used by placement.
  s.valid = [h](auto q, auto parameters) {
    parameters.type_08 = 1;
    return h.check(r::MovementCheck::check_46b0, xyz(q), parameters);
  };
  s.legal = [h](auto q, const auto &parameters) {
    return h.check(r::MovementCheck::check_46b0, xyz(q), parameters) &&
           !h.check(r::MovementCheck::check_41a0, xyz(q), parameters) &&
           (h.record(xyz(q), parameters) ||
            (parameters.type_44 == 2 && q.z < h.boundary()) ||
            parameters.object_104);
  };
  s.move = [h](auto from, auto to, const auto &parameters) {
    int category = 5;
    return r::test_movement(xyz(from), xyz(to), parameters, category, -1, h);
  };
  s.line = [h](auto from, auto to, const auto &parameters) {
    return r::test_creature_line(
        xyz(from), xyz(to), parameters,
        {h.dimensions,
         [h](auto a, auto b, const auto &v, int &category, int record) {
           return r::test_movement(a, b, v, category, record, h);
         }});
  };
  auto runProbeRoute = [h](model::Cell from, model::Cell to,
                           const r::CreatureMovementParameters &parameters,
                           int &budget, bool reset,
                           model::NavigationProbeState *saved) {
    const auto d = h.dimensions;
    r::NeighborHelpers n;
    n.dimensions = d;
    n.node_at = [d](auto q) {
      return unsigned((q.z * d.y + q.y) * d.x + q.x + 1);
    };
    n.coordinates = [d](unsigned node) {
      --node;
      return r::Coordinates{int(node % unsigned(d.x)),
                            int(node / unsigned(d.x) % unsigned(d.y)),
                            int(node / unsigned(d.x * d.y))};
    };
    n.record = [&h, &parameters](const auto &, auto q) {
      return r::NeighborRecord{0, false, h.record(q, parameters)};
    };
    n.accept = [&h, &parameters](const r::NeighborDescriptor &,
                                 r::Coordinates a, r::Coordinates b,
                                 const r::NeighborRecord &rec, bool,
                                 std::int32_t &category) {
      const auto override_rec =
          rec.engine_token <= 0x7fffffffU
              ? static_cast<std::int32_t>(rec.engine_token)
              : -1 - static_cast<std::int32_t>(~rec.engine_token);
      return r::test_movement(a, b, parameters, category, override_rec, h);
    };
    r::NeighborDescriptor descriptor;
    descriptor.mode = 1;
    descriptor.start = xyz(from);
    descriptor.target = xyz(to);
    std::memcpy(descriptor.unknown_18.data(), &parameters, 22);
    r::SearchWorld world{d, n.node_at, n.coordinates, {},
                         [&n, &descriptor](auto current, const auto &prior,
                                           const auto &, unsigned,
                                           std::vector<r::Candidate> &out) {
                           r::generate_neighbors_into(current, prior,
                                                      descriptor, n, out);
                         }};
    r::ObjectPrefix object{};
    const auto start = xyz(from);
    std::memcpy(reinterpret_cast<unsigned char *>(&object) + 8, &start, 12);
    r::RouteContextPrefix context{};
    context.unknown_route_flag = reset ? 1 : 0;
    r::ScopedSearchState scoped;
    auto &state = scoped.state;
    if (!reset && saved) {
      state.best_node = saved->best;
      state.best_heuristic = saved->heuristic;
      state.initialized = saved->initialized;
      state.open.reserve(saved->open.size());
      for (const auto &v : saved->open)
        state.open.emplace(v.priority, v.node);
      state.records.reserve(saved->records.size());
      for (const auto &v : saved->records)
        state.records.emplace(v.node, v.record);
    }
    auto result =
        r::route_search(context, object, 0, xyz(to), budget, state, world);
    if (saved) {
      saved->open.clear();
      saved->records.clear();
      saved->best = state.best_node;
      saved->heuristic = state.best_heuristic;
      saved->initialized = state.initialized;
      saved->open.reserve(state.open.size());
      for (const auto &v : state.open)
        saved->open.push_back({v.first, v.second});
      saved->records.reserve(state.records.size());
      for (const auto &v : state.records)
        saved->records.push_back({v.first, v.second});
    }
    std::vector<model::Cell> path;
    path.reserve(result.path.size());
    for (auto node : result.path)
      path.push_back(cell(n.coordinates(node)));
    return path;
  };
  s.resumeRoute = [runProbeRoute](auto from, auto to, const auto &parameters,
                                  int &budget, bool reset,
                                  model::NavigationProbeState &saved) {
    return runProbeRoute(from, to, parameters, budget, reset, &saved);
  };
  s.route = [runProbeRoute](auto from, auto to, const auto &parameters,
                            int &budget) {
    return runProbeRoute(from, to, parameters, budget, true, nullptr);
  };
  return s;
}
void prepareNativeRegionalGraph(
    Continuation &c, const NativeCreatureProfile &p,
    const std::array<model::RegionalCreatureShape, 28> &types,
    unsigned capacity) {
  for (const auto &shape : types)
    if (shape.height < 1 || shape.height > 5 || shape.width < 1 ||
        shape.width > 2 || shape.movementKind < 0 || shape.movementKind > 3)
      throw std::invalid_argument("native graph shape domain");
  if (!c.native.regions.empty() || c.native.regionalSearch.initialized)
    throw std::invalid_argument("regional construction needs an empty graph");
  for (const auto &route : c.actions.segments)
    if (route.regionPending)
      throw std::invalid_argument(
          "regional construction has retained actor routes");
  NativeCreatureGeometry geometry(c, p);
  auto services = nativeRegionalGraphServices(c, p, geometry);
  auto graph = model::buildNavigationNodes(capacity, services);
  model::sortNavigationNodes(graph, capacity, c.world.dimensions);
  model::buildNavigationConnections(graph, types, true, services);
  c.native.regions = std::move(graph);
  c.native.regionalMaintenance.emplace();
  c.native.regionalMaintenance->shapes = types;
  c.native.regionalSearch = {};
  c.native.route.useRegions = true;
}
std::vector<int> finalizeNativeRegionalGraph(
    Continuation &c, const NativeCreatureProfile &p,
    const std::vector<model::Cell> &powerPoints, unsigned capacity) {
  if (c.native.regions.empty() || !c.native.regionalMaintenance)
    return {};
  const auto d = c.world.dimensions;
  if (d.x < 2 || d.x > 128 || d.y < 2 || d.y > 128 || d.z < 2 || d.z > 32 ||
      d.z > d.x)
    return {};
  const unsigned effCapacity =
      std::max<unsigned>(capacity, unsigned(c.native.regions.size()));
  std::vector<model::Cell> adjustedPoints;
  adjustedPoints.reserve(powerPoints.size());
  for (const auto &pt : powerPoints) {
    if (pt.x < 0 || pt.x >= d.x || pt.y < 0 || pt.y >= d.y || pt.z < 0 ||
        pt.z >= d.z)
      continue;
    const auto idx =
        (std::size_t(pt.z) * std::size_t(d.y) + std::size_t(pt.y)) *
            std::size_t(d.x) +
        std::size_t(pt.x);
    unsigned cls94 = 0u;
    if (idx < c.native.cells.size()) {
      const auto kind = c.native.cells[idx].kind;
      if (kind < p.terrain.size())
        cls94 = p.terrain[kind].classification_94;
    }
    adjustedPoints.push_back(
        model::adjustStartupPowerPointCell(pt, cls94, d.z));
  }
  const std::vector<model::RegionalStartupSection> sections{{0, 0, d.x, d.y, 0u}};
  NativeCreatureGeometry geometry(c, p);
  const auto services = nativeRegionalGraphServices(c, p, geometry);
  std::vector<int> boundRegions;
  model::finalizeRegionalGraph(
      c.native.regions, effCapacity, sections, adjustedPoints,
      c.native.regionalMaintenance->shapes, c.native.regionalMaintenance->state,
      services, &boundRegions, /*skipOnFullCapacity=*/true);
  if (c.native.wizards)
    c.native.wizards->strategic.powerPointRegions = boundRegions;
  return boundRegions;
}
std::uint32_t maintainNativeRegionalGraphSteps(Continuation &c,
                                               const NativeCreatureProfile &p,
                                               bool simPaused,
                                               bool regionalEnabled,
                                               bool pausedCatchup,
                                               bool blocked) {
  if (!c.native.regionalMaintenance || blocked)
    return 0u;
  auto &m = *c.native.regionalMaintenance;
  const std::uint32_t maxSteps = game::simulation::pe32WorldCorridorStepCount(
      simPaused, regionalEnabled, pausedCatchup);
  if (maxSteps == 0u || !model::navigationMaintenancePending(m.state))
    return 0u;
  NativeCreatureGeometry geometry(c, p);
  auto services = nativeRegionalGraphServices(c, p, geometry);
  std::uint32_t executed = 0u;
  for (std::uint32_t i = 0u; i < maxSteps; ++i) {
    if (!model::navigationMaintenancePending(m.state))
      break;
    model::maintainNavigationGraph(c.native.regions, m.shapes, m.state, false,
                                   services);
    ++executed;
  }
  return executed;
}
void maintainNativeRegionalGraph(Continuation &c,
                                 const NativeCreatureProfile &p, bool blocked) {
  (void)maintainNativeRegionalGraphSteps(c, p, /*simPaused=*/false,
                                         /*regionalEnabled=*/true,
                                         /*pausedCatchup=*/false, blocked);
}
void editNativeTerrain(Continuation &c, const NativeCreatureProfile &p,
                       const std::vector<NativeTerrainEdit> &edits) {
  if (!c.native.present || !c.native.regionalMaintenance ||
      !c.native.route.useRegions)
    throw std::invalid_argument(
        "terrain edit requires configured native regional graph");
  if (edits.size() > 4096)
    throw std::invalid_argument("native terrain edit bound");
  const auto d = c.world.dimensions;
  const auto index = [&](model::Cell q) {
    if (q.x < 0 || q.x >= d.x || q.y < 0 || q.y >= d.y || q.z < 0 || q.z >= d.z)
      throw std::invalid_argument("terrain edit coordinate");
    return unsigned((q.z * d.y + q.y) * d.x + q.x);
  };
  for (const auto &edit : edits) {
    (void)index(edit.position);
    if (edit.kind >= p.terrain.size() || (edit.flagsMask & 3) ||
        (edit.flagsValue & ~edit.flagsMask))
      throw std::invalid_argument("terrain edit descriptor");
  }
  std::vector<std::pair<unsigned, decltype(c.native.cells)::value_type>> savedCells;
  savedCells.reserve(edits.size());
  const auto savedMaintenance = c.native.regionalMaintenance;
  const auto savedEpoch = c.native.cellEpoch;
  try {
    NativeCreatureGeometry geometry(c, p);
    const auto signature = [&](model::Cell q) {
      auto services = nativeRegionalGraphServices(c, p, geometry);
      return model::navigationChangeSignature(q, services);
    };
    for (const auto &edit : edits) {
      const auto at = index(edit.position);
      const auto before = signature(edit.position);
      auto &cell = c.native.cells.at(at);
      savedCells.emplace_back(at, cell);
      cell.kind = edit.kind;
      cell.flags =
          std::uint16_t((cell.flags & ~edit.flagsMask) | edit.flagsValue);
      if (cell.kind != 0) {
        cell.links &= std::uint16_t(~0x80u);
      } else if (cell.occupant == 0xffff && !(cell.flags & 0x2000u) &&
                 (c.actions.objects.heads.empty() ||
                  c.actions.objects.heads.at(at) == 0xffff)) {
        cell.links |= 0x80u;
      }
      ++c.native.cellEpoch;
      geometry.syncEditedCell(at);
      const auto after = signature(edit.position);
      model::enqueueNavigationRepair(c.native.regions, edit.position,
                                     model::navigationChangeMode(before, after),
                                     d, c.native.regionalMaintenance->state);
    }
    updateNativeWorldPlannerSources(c);
    validate(c);
  } catch (...) {
    for (auto it = savedCells.rbegin(); it != savedCells.rend(); ++it)
      c.native.cells.at(it->first) = it->second;
    c.native.regionalMaintenance = savedMaintenance;
    c.native.cellEpoch = savedEpoch;
    c.native.geometryCache.reset();
    throw;
  }
}

void resetNativeTerrainCells(Continuation &c, const NativeCreatureProfile &p,
                             const std::vector<model::Cell> &positions) {
  if (!c.native.present || !c.native.regionalMaintenance ||
      !c.native.route.useRegions)
    throw std::invalid_argument(
        "terrain reset requires configured native regional graph");
  if (positions.size() > 4096)
    throw std::invalid_argument("native terrain reset bound");
  const auto d = c.world.dimensions;
  const auto index = [&](model::Cell q) {
    if (q.x < 0 || q.x >= d.x || q.y < 0 || q.y >= d.y || q.z < 0 || q.z >= d.z)
      throw std::invalid_argument("terrain reset coordinate");
    return unsigned((q.z * d.y + q.y) * d.x + q.x);
  };
  for (const auto &pos : positions)
    (void)index(pos);
  std::vector<game::Pe32BlastTerrainRecord> terrainRecs;
  terrainRecs.reserve(p.terrain.size());
  for (const auto &raw : p.terrain)
    terrainRecs.push_back(game::pe32DecodeBlastTerrainRecord(&raw));

  std::vector<std::pair<unsigned, decltype(c.native.cells)::value_type>> savedCells;
  savedCells.reserve(positions.size());
  const auto savedMaintenance = c.native.regionalMaintenance;
  const auto savedEpoch = c.native.cellEpoch;
  try {
    NativeCreatureGeometry geometry(c, p);
    const auto signature = [&](model::Cell q) {
      auto services = nativeRegionalGraphServices(c, p, geometry);
      return model::navigationChangeSignature(q, services);
    };
    for (const auto &pos : positions) {
      const auto at = index(pos);
      const auto before = signature(pos);
      auto &cell = c.native.cells.at(at);
      savedCells.emplace_back(at, cell);
      game::Pe32BlastMorphCellState st{cell.kind, cell.occupant, cell.links,
                                       cell.flags};
      const bool noActionObjects = c.actions.objects.heads.empty() ||
                                   c.actions.objects.heads.at(at) == 0xffffu;
      const bool noWorldObjects = std::none_of(
          c.native.worldObjects.begin(), c.native.worldObjects.end(),
          [&](const NativeWorldObject &o) {
            return o.active && o.position == pos;
          });
      const bool noActiveEffects = !c.native.wizards || std::none_of(
          c.native.wizards->effects.begin(), c.native.wizards->effects.end(),
          [&](const NativeWizardEffect &ef) {
            return ef.active && ef.extended &&
                   (ef.extended->aim == pos ||
                    std::find(ef.extended->trailCells.begin(),
                              ef.extended->trailCells.end(),
                              pos) != ef.extended->trailCells.end());
          });
      // Exact Chaos.exe 0x004eba13 -> 0x00534520: clear links bit 0x0080 when Magic Mist covers cell.
      const bool noMist = !nativeCellHasMagicMist(c, pos);
      const bool cellEmpty = noActionObjects && noWorldObjects && noActiveEffects && noMist;
      (void)game::pe32ResetTerrainCellState(st, terrainRecs, cellEmpty);
      cell.kind = st.kind;
      cell.links = st.links;
      cell.flags = st.flags;
      ++c.native.cellEpoch;
      geometry.syncEditedCell(at);
      const auto after = signature(pos);
      model::enqueueNavigationRepair(c.native.regions, pos,
                                     model::navigationChangeMode(before, after),
                                     d, c.native.regionalMaintenance->state);
    }
    updateNativeWorldPlannerSources(c);
    validate(c);
  } catch (...) {
    for (auto it = savedCells.rbegin(); it != savedCells.rend(); ++it)
      c.native.cells.at(it->first) = it->second;
    c.native.regionalMaintenance = savedMaintenance;
    c.native.cellEpoch = savedEpoch;
    c.native.geometryCache.reset();
    throw;
  }
}
} // namespace mnm::command_session
