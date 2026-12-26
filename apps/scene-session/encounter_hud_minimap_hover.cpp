#include "encounter_hud_adapter_internal.hpp"
#include "../../reconstruction/rendering/terrain_camera.hpp"
#include <algorithm>

namespace mnm::scene {
namespace {

std::uint16_t packRgb565(int r, int g, int b) {
  const unsigned r5 = unsigned(std::clamp(r, 0, 255) >> 3);
  const unsigned g6 = unsigned(std::clamp(g, 0, 255) >> 2);
  const unsigned b5 = unsigned(std::clamp(b, 0, 255) >> 3);
  return std::uint16_t((r5 << 11) | (g6 << 5) | b5);
}

} // namespace

namespace detail {

hud::HudMinimapSnapshot buildEncounterMinimap(const EncounterScene &scene) {
  hud::HudMinimapSnapshot minimap;
  const auto &state = scene.committed();
  const auto d = state.world.dimensions;
  const auto &profile = scene.profile();
  minimap.mapWidth = d.x;
  minimap.mapHeight = d.y;
  minimap.orientation = scene.scene().camera().view & 3u;

  if (d.x <= 0 || d.y <= 0 || d.z <= 0)
    return minimap;

  struct MinimapTerrainCache {
    std::uint64_t auxSessionId = 0;
    std::uint64_t cellEpoch = 0;
    const void *profilePtr = nullptr;
    int dx = 0, dy = 0, dz = 0;
    std::size_t cellsSize = 0;
    std::vector<std::uint16_t> rgb565;
    bool valid = false;
  };
  thread_local MinimapTerrainCache cache;
  const bool cacheHit = cache.valid &&
                        cache.auxSessionId == state.auxSessionId &&
                        cache.cellEpoch == state.native.cellEpoch &&
                        cache.profilePtr == static_cast<const void *>(profile.get()) &&
                        cache.dx == d.x && cache.dy == d.y && cache.dz == d.z &&
                        cache.cellsSize == state.native.cells.size();
  if (cacheHit) {
    minimap.terrainRgb565 = cache.rgb565;
  } else {
    minimap.terrainRgb565.assign(std::size_t(d.x) * std::size_t(d.y), packRgb565(28, 46, 30));
    for (int y = 0; y < d.y; ++y) {
      for (int x = 0; x < d.x; ++x) {
        int topZ = -1;
        std::uint16_t topKind = 0;
        for (int z = d.z - 1; z >= 0; --z) {
          const std::size_t idx = (std::size_t(z) * std::size_t(d.y) + std::size_t(y)) *
                                      std::size_t(d.x) +
                                  std::size_t(x);
          if (idx >= state.native.cells.size())
            continue;
          const auto kind = state.native.cells[idx].kind;
          if (kind != 0) {
            topZ = z;
            topKind = kind;
            break;
          }
        }
        int r = 24, g = 42, b = 28;
        if (topZ >= 0) {
          const int elev = std::clamp(topZ, 0, 12);
          const int cls = (profile && topKind < profile->terrain.size())
                              ? int(profile->terrain[topKind].classification_94)
                              : 16;
          if (cls == 16) {
            // Walkable ground: shaded Celtic plains green-olive by elevation.
            const int checker = ((x + y) & 1) ? 4 : -4;
            r = 46 + elev * 7 + checker;
            g = 78 + elev * 10 + checker;
            b = 42 + elev * 5 + checker;
          } else if (cls == 0) {
            // Water / depressed terrain.
            r = 26 + elev * 4;
            g = 56 + elev * 6;
            b = 88 + elev * 7;
          } else {
            // Obstacles, slopes, stones, props.
            r = 88 + elev * 6;
            g = 82 + elev * 5;
            b = 64 + elev * 4;
          }
        }
        minimap.terrainRgb565[std::size_t(y) * std::size_t(d.x) + std::size_t(x)] =
            packRgb565(r, g, b);
      }
    }
    cache.auxSessionId = state.auxSessionId;
    cache.cellEpoch = state.native.cellEpoch;
    cache.profilePtr = static_cast<const void *>(profile.get());
    cache.dx = d.x;
    cache.dy = d.y;
    cache.dz = d.z;
    cache.cellsSize = state.native.cells.size();
    cache.rgb565 = minimap.terrainRgb565;
    cache.valid = true;
  }

  const auto &cam = scene.scene().camera();
  const int camCellX = std::clamp(int(cam.column), 0, d.x - 1);
  const int camCellY = std::clamp(int(cam.row), 0, d.y - 1);
  const int camCellZ = std::clamp(int(cam.cutLevel), 0, d.z - 1);
  minimap.cameraCenter = {camCellX, camCellY, camCellZ};
  if (scene.inWorldFogOfWar())
    minimap.visibility = scene.minimapVisibility();
  else
    minimap.visibility.clear();

  // Compute exact visible viewport cell footprint from the active viewport
  // dimensions and camera orientation. Keep quad corners unwrapped so
  // MinimapWidget draws the camera box cleanly wrapping across toroidal seams.
  const auto &vp = scene.viewport();
  if (vp.right > vp.left && vp.bottom > vp.top) {
    const auto fp =
        reconstruction::terrainViewportFootprint(std::uint32_t(d.x), std::uint32_t(d.y), cam, vp);
    const double cx = double(cam.column) + double(cam.f45) / 32.0;
    const double cy = double(cam.row) + double(cam.f49) / 32.0;
    const double halfW = double(vp.right - vp.left) * 0.5;
    const double halfH = double(vp.bottom - vp.top) * 0.5;
    const std::array<std::array<double, 2>, 4> screenOffsets{{
        {-halfW, -halfH}, {halfW, -halfH}, {halfW, halfH}, {-halfW, halfH},
    }};
    std::array<QPointF, 4> unwrappedQuad{};
    for (std::size_t i = 0; i < 4; ++i) {
      const double sx = screenOffsets[i][0];
      const double sy = screenOffsets[i][1];
      const double du = (sy + 0.5 * sx) / 32.0;
      const double dv = (sy - 0.5 * sx) / 32.0;
      double dx = 0.0, dy = 0.0;
      switch (cam.view & 3u) {
      case 0: dx = du;  dy = dv;  break;
      case 1: dx = -dv; dy = du;  break;
      case 2: dx = -du; dy = -dv; break;
      case 3: dx = dv;  dy = -du; break;
      }
      unwrappedQuad[i] = QPointF(cx + dx, cy + dy);
    }
    minimap.cameraViewportQuad = unwrappedQuad;
    minimap.cameraViewportCells =
        QRectF(fp.minX, fp.minY, std::max(1.0, fp.maxX - fp.minX),
               std::max(1.0, fp.maxY - fp.minY));
  }
  return minimap;
}

} // namespace detail

EncounterHoverHint resolveEncounterHoverHint(const EncounterScene &scene, int x, int y,
                                             bool hasFriendlySelection) {
  EncounterHoverHint hint;
  const int localOwner = scene.localOwner();
  const auto &world = scene.committed().world;
  const auto describeActorHover = [&](const auto &ai) -> EncounterHoverHint {
    EncounterHoverHint h;
    const QString name = detail::speciesName(ai.type);
    const bool ownedByLocal = (ai.owner == localOwner);
    const bool allied =
        ownedByLocal ||
        (ai.owner >= 0 && ai.owner < 8 &&
         world.relation[unsigned(localOwner)][unsigned(ai.owner)] != 0);
    if (!allied && hasFriendlySelection) {
      h.cursor = hud::CursorKind::attack;
      h.label = QStringLiteral("Attack Enemy %1").arg(name);
    } else {
      h.cursor = hud::CursorKind::select;
      const QString prefix = ownedByLocal
                                 ? QStringLiteral("Your")
                                 : (allied ? QStringLiteral("Allied") : QStringLiteral("Enemy"));
      h.label = QStringLiteral("%1 %2").arg(prefix, name);
    }
    return h;
  };
  if (const auto actor = scene.pickActor(x, y)) {
    const auto &creatures = world.creatures;
    if (actor->slot < creatures.size()) {
      return describeActorHover(creatures[actor->slot].ai);
    }
  }
  const auto portal = scene.pickPortal(x, y);
  const auto obj = scene.pickWorldObject(x, y);
  const bool preferObjOverPortal =
      obj.has_value() &&
      (!portal.has_value() || scene.prefersWorldObjectOverPortal(x, y, *obj, *portal));
  if (portal && !preferObjOverPortal) {
    hint.cursor = hasFriendlySelection ? hud::CursorKind::move : hud::CursorKind::select;
    hint.label = portal->locationName.empty()
                     ? QStringLiteral("Enter Open Mission Portal")
                     : QStringLiteral("Enter Open Portal (%1)")
                           .arg(QString::fromStdString(portal->locationName));
    return hint;
  }
  if (!preferObjOverPortal) {
    if (const auto door = scene.pickDoor(x, y)) {
      const QString doorName = door->name.empty()
                                   ? QStringLiteral("Gate")
                                   : QString::fromStdString(door->name);
      if (door->state == game::DoorState::open || door->state == game::DoorState::opening) {
        hint.cursor = hasFriendlySelection ? hud::CursorKind::openChest : hud::CursorKind::select;
        hint.label = QStringLiteral("Close %1").arg(doorName);
      } else if (door->lockMode == game::DoorLockMode::scriptSealed) {
        hint.cursor = hud::CursorKind::invalidTarget;
        hint.label = QStringLiteral("%1 (Sealed)").arg(doorName);
      } else if (door->lockMode == game::DoorLockMode::keyObject && door->requiredObjectNum) {
        const bool hasKey = scene.missionSession() &&
                            scene.missionSession()->actorHasDoorKey(0u, *door->requiredObjectNum);
        if (hasKey) {
          hint.cursor = hasFriendlySelection ? hud::CursorKind::openChest : hud::CursorKind::select;
          hint.label = QStringLiteral("Unlock & Open %1").arg(doorName);
        } else {
          hint.cursor = hud::CursorKind::invalidTarget;
          hint.label = QStringLiteral("%1 (Locked — Key Required)").arg(doorName);
        }
      } else {
        hint.cursor = hasFriendlySelection ? hud::CursorKind::openChest : hud::CursorKind::select;
        hint.label = QStringLiteral("Open %1").arg(doorName);
      }
      return hint;
    }
  }
  if (obj) {
    if (obj->destructible) {
      hint.cursor = hud::CursorKind::attack;
      hint.label = obj->maximumHealth > 0
                       ? QStringLiteral("Attack %1 (%2/%3 HP)")
                             .arg(QString::fromStdString(obj->label))
                             .arg(obj->health)
                             .arg(obj->maximumHealth)
                       : QStringLiteral("Attack %1").arg(QString::fromStdString(obj->label));
    } else if (obj->category == command_session::NativeWorldObjectKind::chest) {
      hint.cursor = hud::CursorKind::openChest;
      hint.label = QStringLiteral("Open %1").arg(QString::fromStdString(obj->label));
    } else {
      hint.cursor = hud::CursorKind::pickupObject;
      hint.label = QStringLiteral("Collect %1").arg(QString::fromStdString(obj->label));
    }
    return hint;
  }
  if (const auto actor = scene.pickActorPe32(x, y)) {
    const auto &creatures = world.creatures;
    if (actor->slot < creatures.size()) {
      return describeActorHover(creatures[actor->slot].ai);
    }
  }
  if (hasFriendlySelection && scene.pickGround(x, y).has_value()) {
    hint.cursor = hud::CursorKind::move;
    hint.label = QStringLiteral("Move");
  }
  return hint;
}

} // namespace mnm::scene
