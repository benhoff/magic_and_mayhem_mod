#include "encounter_hud_adapter_internal.hpp"
#include "../../reconstruction/rendering/terrain_camera.hpp"
#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>

namespace mnm::scene {

std::vector<NativeOrderLine> collectNativeOrderLines(
    const EncounterScene &scene,
    const std::vector<SceneIdentity> &selection) {
  std::vector<NativeOrderLine> lines;
  if (selection.empty())
    return lines;

  const auto &committed = scene.committed();
  const auto dims = committed.world.dimensions;
  if (dims.x <= 0 || dims.x > 128 || dims.y <= 0 || dims.y > 128 || dims.z <= 0 || dims.z > 32)
    return lines;

  const auto status = scene.battle();
  const auto &actors = committed.world.creatures;
  const int localOwner = committed.world.localOwner;
  if (localOwner < 0 || localOwner >= 8)
    return lines;

  const auto &fowVis = scene.minimapVisibility();
  const bool hasFowVis =
      scene.inWorldFogOfWar() &&
      fowVis.size() == std::size_t(dims.x) * std::size_t(dims.y);
  const auto cellVisible = [&](int cx, int cy) -> bool {
    if (!hasFowVis)
      return true;
    if (cx < 0 || cx >= dims.x || cy < 0 || cy >= dims.y)
      return false;
    return fowVis[std::size_t(cy) * std::size_t(dims.x) + std::size_t(cx)] >= 2u;
  };

  const reconstruction::TerrainViewProjection proj(unsigned(dims.x), unsigned(dims.y),
                                                   scene.scene().camera());
  const auto &profile = scene.encounterProfile();
  const auto projectFine = [&](int fx, int fy, int fz) -> QPointF {
    const auto p = proj.project(fx, fy, fz);
    // TerrainViewProjection::project(fine.x + 16, fine.y + 16, fine.z) lands 16px
    // below visit(cell).anchorY across all 4 camera views. Subtract 16px vertically
    // to match Chaos.exe 0x004f80f0 and session_compose_entities.cpp so Move arrows
    // land at the visual center of the destination tile (including Place of Power
    // stands) and actor endpoints align with rendered 3D creature centers.
    return QPointF(double(p[0]), double(p[1] - 16));
  };
  const auto projectCell = [&](command_session::model::Cell cell) -> QPointF {
    int surfaceLift = 0;
    if (profile && cell.x >= 0 && cell.x < dims.x && cell.y >= 0 && cell.y < dims.y &&
        cell.z >= 0 && cell.z < dims.z) {
      const std::size_t idx =
          (std::size_t(cell.z) * std::size_t(dims.y) + std::size_t(cell.y)) *
              std::size_t(dims.x) +
          std::size_t(cell.x);
      if (idx < committed.native.cells.size()) {
        const unsigned kind = committed.native.cells[idx].kind;
        if (kind != 0u && kind < profile->native.terrain.size()) {
          const int h = profile->native.terrain[kind].classification_94;
          if (h > 0 && h < 16)
            surfaceLift = h;
        }
      }
    }
    return projectFine(cell.x * 32 + 16, cell.y * 32 + 16, cell.z * 16 + surfaceLift);
  };
  const auto validScreenPoint = [](const QPointF &pt) -> bool {
    return std::isfinite(pt.x()) && std::isfinite(pt.y()) &&
           pt.x() >= -65536.0 && pt.x() <= 65536.0 &&
           pt.y() >= -65536.0 && pt.y() <= 65536.0;
  };
  const auto resolveTargetPoint = [&](int targetSlot, unsigned sourceSlot) -> std::optional<QPointF> {
    if (targetSlot < 0 || std::size_t(targetSlot) >= actors.size() ||
        unsigned(targetSlot) == sourceSlot ||
        std::size_t(targetSlot) >= committed.generations.size())
      return std::nullopt;
    const SceneIdentity targetId{game::Family::creature, unsigned(targetSlot),
                                 committed.generations[unsigned(targetSlot)]};
    if (!scene.selectable(targetId))
      return std::nullopt;
    const auto &targetActor = actors[unsigned(targetSlot)];
    if (!targetActor.ai.active || targetActor.ai.health == 0)
      return std::nullopt;
    const bool allied = detail::ownerIsAlliedToLocal(targetActor.ai.owner, status);
    if (!allied) {
      if (targetActor.specialVision > 0 && !targetActor.ai.visible[unsigned(localOwner)])
        return std::nullopt;
      if (committed.native.ownerVisibility) {
        bool visible = targetActor.ai.visible[unsigned(localOwner)];
        if (!visible && targetActor.specialVision == 0)
          visible = cellVisible(targetActor.ai.position.x, targetActor.ai.position.y);
        if (!visible)
          return std::nullopt;
      }
      if (!cellVisible(targetActor.ai.position.x, targetActor.ai.position.y))
        return std::nullopt;
    }
    const auto targetFine = scene.interpolatedActorFineCenter(targetId);
    if (!targetFine)
      return std::nullopt;
    const QPointF pt = projectFine(targetFine->x, targetFine->y, targetFine->z);
    if (!validScreenPoint(pt))
      return std::nullopt;
    return pt;
  };

  std::vector<bool> seen(actors.size(), false);
  for (const auto &sid : selection) {
    if (sid.family != game::Family::creature || sid.slot >= actors.size() || seen[sid.slot])
      continue;
    seen[sid.slot] = true;
    if (!scene.selectable(sid))
      continue;
    const auto &actor = actors[sid.slot];
    const auto &ai = actor.ai;
    if (!ai.active || ai.health == 0 || ai.owner != localOwner || ai.type >= 28u)
      continue;

    const auto fromFine = scene.interpolatedActorFineCenter(sid);
    if (!fromFine)
      continue;
    const QPointF from = projectFine(fromFine->x, fromFine->y, fromFine->z);
    if (!validScreenPoint(from))
      continue;

    const unsigned effBehavior = (ai.pending != 0u) ? ai.pending : ai.behavior;
    const int followSlot =
        sid.slot < committed.execution.size() ? committed.execution[sid.slot].follow : -1;

    NativeOrderLineKind kind = NativeOrderLineKind::move;
    QPointF to;
    std::optional<game::Point> destinationCell;
    if (effBehavior == 3u) {
      kind = NativeOrderLineKind::attack;
      const auto targetPt = resolveTargetPoint(ai.target, sid.slot);
      if (!targetPt)
        continue;
      to = *targetPt;
    } else if ((effBehavior == 1u || effBehavior == 2u) && followSlot >= 0) {
      kind = NativeOrderLineKind::follow;
      const auto targetPt = resolveTargetPoint(followSlot, sid.slot);
      if (!targetPt)
        continue;
      to = *targetPt;
    } else if (effBehavior == 2u) {
      kind = NativeOrderLineKind::move;
      const auto &dest = actor.destination;
      if (dest.x < 0 || dest.x >= dims.x || dest.y < 0 || dest.y >= dims.y ||
          dest.z < 0 || dest.z >= dims.z)
        continue;
      to = projectCell(dest);
      if (!validScreenPoint(to))
        continue;
      destinationCell = game::Point{dest.x, dest.y, dest.z};
    } else {
      continue;
    }

    lines.push_back({sid.slot + 1u, kind, from, to, destinationCell});
  }
  return lines;
}

std::vector<NativeGroupedOrderLine> groupNativeOrderLines(
    const std::vector<NativeOrderLine> &lines,
    int mapWidth,
    int mapHeight) {
  std::vector<NativeGroupedOrderLine> result;
  if (lines.empty())
    return result;

  // 1. Cluster Move orders by connected components of adjacent destination cells
  //    (Chebyshev XY <= 2, |dz| <= 2) so Line/Column formation moves of 1x1 and
  //    2x2 units collapse into one clean arrow while genuinely split destinations
  //    remain distinct.
  std::vector<std::size_t> moveIndices;
  moveIndices.reserve(lines.size());
  for (std::size_t i = 0; i < lines.size(); ++i) {
    if (lines[i].kind == NativeOrderLineKind::move)
      moveIndices.push_back(i);
  }
  const auto moveAdjacent = [mapWidth, mapHeight](const NativeOrderLine &a,
                                                  const NativeOrderLine &b) -> bool {
    if (a.destinationCell && b.destinationCell) {
      int dx = std::abs(a.destinationCell->x - b.destinationCell->x);
      int dy = std::abs(a.destinationCell->y - b.destinationCell->y);
      if (mapWidth > 0)
        dx = std::min(dx, mapWidth - dx);
      if (mapHeight > 0)
        dy = std::min(dy, mapHeight - dy);
      const int dz = std::abs(a.destinationCell->z - b.destinationCell->z);
      return std::max(dx, dy) <= 2 && dz <= 2;
    }
    return int(std::lround(a.to.x())) == int(std::lround(b.to.x())) &&
           int(std::lround(a.to.y())) == int(std::lround(b.to.y()));
  };
  std::vector<bool> visited(moveIndices.size(), false);
  std::vector<std::size_t> stack;
  for (std::size_t i = 0; i < moveIndices.size(); ++i) {
    if (visited[i])
      continue;
    visited[i] = true;
    stack.clear();
    stack.push_back(i);
    QPointF fromSum(0.0, 0.0);
    QPointF toSum(0.0, 0.0);
    unsigned count = 0;
    while (!stack.empty()) {
      const std::size_t cur = stack.back();
      stack.pop_back();
      const auto &curLine = lines[moveIndices[cur]];
      fromSum += curLine.from;
      toSum += curLine.to;
      ++count;
      for (std::size_t j = 0; j < moveIndices.size(); ++j) {
        if (!visited[j] && moveAdjacent(curLine, lines[moveIndices[j]])) {
          visited[j] = true;
          stack.push_back(j);
        }
      }
    }
    result.push_back({NativeOrderLineKind::move,
                      fromSum / double(count),
                      toSum / double(count),
                      count});
  }

  // 2. Group Attack and Follow orders by exact projected destination and kind.
  struct ExactGroup {
    QPointF fromSum;
    QPointF toSum;
    unsigned count = 0;
  };
  std::map<std::tuple<std::uint8_t, int, int>, ExactGroup> exactGrouped;
  for (const auto &line : lines) {
    if (line.kind == NativeOrderLineKind::move)
      continue;
    auto &group = exactGrouped[{static_cast<std::uint8_t>(line.kind),
                                int(std::lround(line.to.x())),
                                int(std::lround(line.to.y()))}];
    group.fromSum += line.from;
    group.toSum += line.to;
    ++group.count;
  }
  for (const auto &[key, group] : exactGrouped) {
    const auto kind = static_cast<NativeOrderLineKind>(std::get<0>(key));
    result.push_back({kind,
                      group.fromSum / double(group.count),
                      group.toSum / double(group.count),
                      group.count});
  }

  // Deterministic draw order independent of selection iteration order.
  std::sort(result.begin(), result.end(),
            [](const NativeGroupedOrderLine &a, const NativeGroupedOrderLine &b) {
              return std::make_tuple(static_cast<std::uint8_t>(a.kind),
                                     int(std::lround(a.to.x())),
                                     int(std::lround(a.to.y())),
                                     int(std::lround(a.from.x())),
                                     int(std::lround(a.from.y()))) <
                     std::make_tuple(static_cast<std::uint8_t>(b.kind),
                                     int(std::lround(b.to.x())),
                                     int(std::lround(b.to.y())),
                                     int(std::lround(b.from.x())),
                                     int(std::lround(b.from.y())));
            });
  return result;
}

QString nativeCreatureStatusLabel(const NativeCreatureStatus &status) {
  if (status.kind == NativeCreatureStatusKind::returning)
    return QStringLiteral("Returning to position");
  if (status.kind == NativeCreatureStatusKind::escape)
    return QStringLiteral("Escaping danger");
  if (status.kind != NativeCreatureStatusKind::retreat)
    return {};
  QString label = QStringLiteral("Retreating");
  if (status.targetType > 0u) {
    const unsigned t = status.targetType - 1u;
    QString targetName;
    if (t == 0u || t == 24u || t == 25u || t == 26u)
      targetName = QStringLiteral("Wizard");
    else if (t < 27u)
      targetName = QString::fromLatin1(encounter::creatureName(t));
    if (!targetName.isEmpty())
      label += QStringLiteral(" from ") + targetName;
  }
  return label;
}

std::vector<NativeCreatureStatus> collectNativeCreatureStatuses(
    const EncounterScene &scene,
    const std::vector<SceneIdentity> &selection) {
  std::vector<NativeCreatureStatus> out;
  const auto &committed = scene.committed();
  const auto dims = committed.world.dimensions;
  if (dims.x <= 0 || dims.x > 128 || dims.y <= 0 || dims.y > 128 || dims.z <= 0 || dims.z > 32)
    return out;

  const auto status = scene.battle();
  const auto &actors = committed.world.creatures;
  const int localOwner = committed.world.localOwner;
  if (localOwner < 0 || localOwner >= 8)
    return out;

  const auto &fowVis = scene.minimapVisibility();
  const bool hasFowVis =
      scene.inWorldFogOfWar() &&
      fowVis.size() == std::size_t(dims.x) * std::size_t(dims.y);
  const auto cellVisible = [&](int cx, int cy) -> bool {
    if (!hasFowVis)
      return true;
    if (cx < 0 || cx >= dims.x || cy < 0 || cy >= dims.y)
      return false;
    return fowVis[std::size_t(cy) * std::size_t(dims.x) + std::size_t(cx)] >= 2u;
  };

  std::vector<bool> selectedSlots(actors.size(), false);
  for (const auto &sid : selection) {
    if (sid.family == game::Family::creature && sid.slot < actors.size())
      selectedSlots[sid.slot] = true;
  }

  const reconstruction::TerrainViewProjection proj(unsigned(dims.x), unsigned(dims.y),
                                                   scene.scene().camera());
  const auto validScreenPoint = [](const QPointF &pt) -> bool {
    return std::isfinite(pt.x()) && std::isfinite(pt.y()) &&
           pt.x() >= -65536.0 && pt.x() <= 65536.0 &&
           pt.y() >= -65536.0 && pt.y() <= 65536.0;
  };

  for (unsigned slot = 0; slot < actors.size(); ++slot) {
    if (slot >= committed.generations.size() || committed.generations[slot] == 0u)
      continue;
    const SceneIdentity sid{game::Family::creature, slot, committed.generations[slot]};
    if (!scene.selectable(sid))
      continue;
    const auto &actor = actors[slot];
    const auto &ai = actor.ai;
    if (!ai.active || ai.health == 0 || ai.owner != localOwner || ai.type >= 27u)
      continue;

    const unsigned effBehavior = (ai.pending != 0u) ? ai.pending : ai.behavior;
    if (effBehavior != 11u)
      continue;

    NativeCreatureStatusKind kind;
    if (actor.substate == 2u)
      kind = NativeCreatureStatusKind::retreat;
    else if (actor.substate == 6u)
      kind = NativeCreatureStatusKind::escape;
    else if (actor.substate == 7u)
      kind = NativeCreatureStatusKind::returning;
    else
      continue;

    const auto fineCenter = scene.interpolatedActorFineCenter(sid);
    if (!fineCenter)
      continue;
    const auto p = proj.project(fineCenter->x, fineCenter->y, fineCenter->z);
    const QPointF anchor{double(p[0]), double(p[1] - 16)};
    if (!validScreenPoint(anchor))
      continue;

    std::uint32_t targetType = 0u;
    if (kind == NativeCreatureStatusKind::retreat) {
      const int targetSlot = ai.target;
      if (targetSlot >= 0 && std::size_t(targetSlot) < actors.size() &&
          unsigned(targetSlot) != slot &&
          std::size_t(targetSlot) < committed.generations.size() &&
          committed.generations[unsigned(targetSlot)] != 0u) {
        const SceneIdentity targetId{game::Family::creature, unsigned(targetSlot),
                                     committed.generations[unsigned(targetSlot)]};
        const auto &targetActor = actors[unsigned(targetSlot)];
        if (scene.selectable(targetId) && targetActor.ai.active && targetActor.ai.health > 0 &&
            targetActor.ai.type < 27u) {
          bool visible = detail::ownerIsAlliedToLocal(targetActor.ai.owner, status);
          if (!visible) {
            visible = true;
            if (targetActor.specialVision > 0 && !targetActor.ai.visible[unsigned(localOwner)])
              visible = false;
            if (visible && committed.native.ownerVisibility) {
              bool vis = targetActor.ai.visible[unsigned(localOwner)];
              if (!vis && targetActor.specialVision == 0)
                vis = cellVisible(targetActor.ai.position.x, targetActor.ai.position.y);
              if (!vis)
                visible = false;
            }
            if (visible && !cellVisible(targetActor.ai.position.x, targetActor.ai.position.y))
              visible = false;
          }
          if (visible)
            targetType = targetActor.ai.type + 1u;
        }
      }
    }

    out.push_back({slot + 1u, kind, ai.type, targetType, anchor, selectedSlots[slot]});
  }
  return out;
}

} // namespace mnm::scene
