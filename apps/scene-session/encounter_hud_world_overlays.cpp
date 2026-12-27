#include "encounter_hud_adapter_internal.hpp"
#include "../../reconstruction/rendering/terrain_camera.hpp"
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPolygon>
#include <QPolygonF>
#include <algorithm>
#include <cmath>

namespace mnm::scene::detail {

void paintWorldProjectedOverlays(QPainter &painter,
                                 const EncounterScene &scene,
                                 const std::vector<SceneIdentity> &selection,
                                 const std::optional<BattleStatus> &status,
                                 double sceneW,
                                 double sceneH) {
  const auto &committed = scene.committed();
  const auto &actors = committed.world.creatures;
  const auto &vp = scene.viewport();
  const auto dims = committed.world.dimensions;
  const bool canProject = dims.x > 0 && dims.x <= 128 && dims.y > 0 && dims.y <= 128 &&
                          dims.z > 0 && dims.z <= 32;
  if (!canProject)
    return;

  const auto &fowVis = scene.minimapVisibility();
  const bool hasFowVis =
      scene.inWorldFogOfWar() &&
      fowVis.size() == std::size_t(dims.x) * std::size_t(dims.y);
  auto cellExplored = [&](int cx, int cy) -> bool {
    if (!hasFowVis)
      return true;
    if (cx < 0 || cx >= dims.x || cy < 0 || cy >= dims.y)
      return false;
    return fowVis[std::size_t(cy) * std::size_t(dims.x) + std::size_t(cx)] > 0u;
  };
  auto cellVisible = [&](int cx, int cy) -> bool {
    if (!hasFowVis)
      return true;
    if (cx < 0 || cx >= dims.x || cy < 0 || cy >= dims.y)
      return false;
    return fowVis[std::size_t(cy) * std::size_t(dims.x) + std::size_t(cx)] >= 2u;
  };

  // Project S5 + S6 battlefield visuals (extended wizard effects, creature
  // projectiles, map items, world objects) using the exact scene camera.
  const reconstruction::TerrainViewProjection proj(unsigned(dims.x), unsigned(dims.y),
                                                   scene.scene().camera());
  const auto projectFine = [&](int fx, int fy, int fz) -> QPointF {
    const auto p = proj.project(fx, fy, fz);
    return QPointF(double(p[0]), double(p[1]));
  };
  const auto projectCell = [&](command_session::model::Cell cell) -> QPointF {
    return projectFine(cell.x * 32 + 16, cell.y * 32 + 16, cell.z * 16);
  };
  const auto onScreen = [&](QPointF pt) {
    return pt.x() >= -96.0 && pt.x() <= sceneW + 96.0 &&
           pt.y() >= -96.0 && pt.y() <= sceneH + 96.0;
  };

  painter.save();
  painter.setRenderHint(QPainter::Antialiasing);
  const auto &art = scene.artAtlas();
  auto drawCenteredSprite = [&](const QImage &sprite, QPointF pt, int maxDim) -> bool {
    if (sprite.isNull())
      return false;
    int w = sprite.width();
    int h = sprite.height();
    if (w > maxDim || h > maxDim) {
      const double scale = double(maxDim) / double(std::max(w, h));
      w = std::max(8, int(std::round(double(w) * scale)));
      h = std::max(8, int(std::round(double(h) * scale)));
    }
    painter.drawImage(QRectF(pt.x() - double(w) * 0.5, pt.y() - double(h) * 0.5, w, h), sprite);
    return true;
  };

  // 0. Local-owner observation-point fog beacons (trueSight in gold, standard in teal).
  //    Skip duplicate ground ring when GPU in-world spell VFX already renders it.
  const bool gpuVfx = scene.inWorldSpellVfx();
  const int localOwner = scene.localOwner();
  for (const auto &op : committed.native.observationPoints) {
    if (op.owner != localOwner || (!op.permanent && op.remaining == 0))
      continue;
    const QPointF center = projectCell(op.position);
    if (!onScreen(center))
      continue;
    const QColor tint = op.trueSight ? QColor("#ffe086") : QColor("#68e0d8");
    if (!gpuVfx) {
      const double rx = std::clamp(double(op.range) * 14.0, 20.0, 140.0);
      painter.setBrush(QColor(tint.red(), tint.green(), tint.blue(), 22));
      painter.setPen(QPen(tint, 1.5, Qt::DotLine));
      painter.drawEllipse(center, rx, rx * 0.5);
    }
    painter.setBrush(tint);
    painter.setPen(Qt::NoPen);
    painter.drawEllipse(center, 3.5, 3.5);
  }

  // 0b. Active scripted dialogue speaker marker.
  // When authentic Creatures/Hermes.spr + Hermes.ani is active in-world, skip the
  // synthetic QPainter silhouette and yellow ring (Hermes renders with real sprites,
  // projected ground shadow, and PE32 Illuminate lighting).
  if (const auto &df = scene.dialogueFocus();
      df.active && !(df.isHermes && scene.hasAuthenticHermesSprite())) {
    const QPointF sp = projectCell({df.speakerCell.x, df.speakerCell.y, df.speakerCell.z});
    if (onScreen(sp)) {
      painter.save();
      painter.setRenderHint(QPainter::Antialiasing);
      // Soft golden spotlight ring on ground under speaker
      painter.setPen(QPen(QColor(255, 226, 132, 180), 1.8));
      painter.setBrush(QColor(255, 214, 110, 42));
      painter.drawEllipse(sp, 18.0, 9.0);
      if (df.isHermes) {
        // Fallback silhouette when Creatures/Hermes.spr is unavailable in minimal fixtures.
        QPainterPath raven;
        const double x = sp.x();
        const double y = sp.y() - 10.0;
        raven.moveTo(x, y - 4.0);
        raven.quadTo(x - 10.0, y - 15.0, x - 16.0, y - 11.0); // left wing
        raven.quadTo(x - 9.0, y - 3.0, x - 4.0, y + 4.0);
        raven.lineTo(x - 6.0, y + 11.0);                      // tail
        raven.lineTo(x + 6.0, y + 11.0);
        raven.lineTo(x + 4.0, y + 4.0);
        raven.quadTo(x + 9.0, y - 3.0, x + 16.0, y - 11.0);   // right wing
        raven.quadTo(x + 10.0, y - 15.0, x, y - 4.0);
        painter.setPen(QPen(QColor("#1e2330"), 1.2));
        painter.setBrush(QColor("#10131c"));
        painter.drawPath(raven);
        // Beak highlight
        painter.setBrush(QColor("#d9b468"));
        painter.setPen(Qt::NoPen);
        painter.drawEllipse(QPointF(x, y - 6.0), 2.2, 2.2);
      }
      painter.restore();
    }
  }

  // 1. Stage S6 map items (mana shards, ingredients, talismans, food) using
  //    real installed Sprites/manayellow.spr & Sprites/magico64.spr with fallback.
  if (committed.native.wizards && !committed.native.wizards->strategic.items.empty()) {
    for (const auto &item : committed.native.wizards->strategic.items) {
      if (!item.active || !cellExplored(item.position.x, item.position.y))
        continue;
      const QPointF pt = projectCell(item.position);
      if (!onScreen(pt))
        continue;
      const QPointF iconPt(pt.x(), pt.y() - 8.0);
      const QImage sprite =
          art.mapItemSprite(unsigned(item.kind), item.itemId, committed.native.tick);
      if (drawCenteredSprite(sprite, iconPt, 26))
        continue;
      QColor fill("#4fcaff");
      QColor border("#d8f6ff");
      switch (item.kind) {
      case command_session::NativeMapItemKind::manaShard:
        fill = QColor("#45d4ff");
        border = QColor("#dffaff");
        break;
      case command_session::NativeMapItemKind::ingredient:
        fill = QColor("#4ce08a");
        border = QColor("#e0ffec");
        break;
      case command_session::NativeMapItemKind::talisman:
        fill = item.itemId == 0u   ? QColor("#7cc6ff")
               : item.itemId == 2u ? QColor("#f26d7d")
                                   : QColor("#f5d162");
        border = QColor("#fff7d6");
        break;
      case command_session::NativeMapItemKind::food:
        fill = QColor("#f5a642");
        border = QColor("#fff0d4");
        break;
      }
      const int x = int(std::round(pt.x())), y = int(std::round(pt.y())) - 6;
      const QPolygon diamond{{x, y - 9}, {x + 8, y}, {x, y + 9}, {x - 8, y}};
      painter.setPen(QPen(QColor("#101724"), 3));
      painter.setBrush(fill);
      painter.drawPolygon(diamond);
      painter.setPen(QPen(border, 1.5));
      painter.drawPolygon(diamond);
    }
  }

  // 2. Stage S5 interactive/destructible world objects.
  // Authentic effectani.cfg sprites are rendered depth-sorted in OpenGL by native_source.cpp
  // whenever effects6/effects1 are registered; fall back to EncounterArtAtlas QImages otherwise.
  for (const auto &obj : committed.native.worldObjects) {
    // Object 61 is a Place of Power site marker rendered by the 3x3 rune-stone terrain
    // and Effect 0x11 charging mist, not a collectible floating world-object sprite.
    if (!obj.active || obj.objectType == 61u || !cellExplored(obj.position.x, obj.position.y))
      continue;
    const QPointF pt = projectCell(obj.position);
    if (!onScreen(pt))
      continue;
    const int x = int(std::round(pt.x())), y = int(std::round(pt.y())) - 6;
    const bool genericDestructible =
        obj.category == command_session::NativeWorldObjectKind::destructible &&
        obj.objectType == 0u;
    const bool depthSortedNative =
        !genericDestructible && scene.hasDepthSortedObjectSprite(obj.objectType);
    if (!depthSortedNative) {
      const QImage sprite =
          genericDestructible
              ? QImage{}
              : art.worldObjectSprite(obj.objectType, committed.native.tick);
      if (!drawCenteredSprite(sprite, QPointF(pt.x(), pt.y() - 8.0), 28)) {
        QColor fill("#f0b84c");
        switch (obj.category) {
        case command_session::NativeWorldObjectKind::food: fill = QColor("#f5a642"); break;
        case command_session::NativeWorldObjectKind::manaArtifact: fill = QColor("#45d4ff"); break;
        case command_session::NativeWorldObjectKind::talisman: fill = QColor("#ffe086"); break;
        case command_session::NativeWorldObjectKind::chest: fill = QColor("#d99a36"); break;
        case command_session::NativeWorldObjectKind::destructible: fill = QColor("#a67c52"); break;
        }
        painter.setPen(QPen(QColor("#101724"), 2));
        painter.setBrush(fill);
        painter.drawRoundedRect(QRect(x - 7, y - 7, 14, 14), 3, 3);
      }
    }
    if (obj.category == command_session::NativeWorldObjectKind::destructible &&
        obj.maximumHealth > 0 && obj.health < obj.maximumHealth) {
      const QRect obar(x - 12, y - 14, 24, 4);
      painter.fillRect(obar.adjusted(-1, -1, 1, 1), Qt::black);
      painter.fillRect(obar.left(), obar.top(),
                       int(24 * obj.health / obj.maximumHealth), 4, QColor("#e8a848"));
    }
  }

  // 2b. Interactive campaign doors & gates (DoorGateSystem / MNMDR01).
  if (const auto *ms = scene.missionSession(); ms && !ms->doors().doors().empty()) {
    for (const auto &door : ms->doors().doors()) {
      if (door.state == game::DoorState::destroyed)
        continue;
      const command_session::model::Cell center{
          (door.minCorner.x + door.maxCorner.x) / 2,
          (door.minCorner.y + door.maxCorner.y) / 2,
          door.minCorner.z};
      if (!cellExplored(center.x, center.y))
        continue;
      const QPointF pt = projectCell(center);
      if (!onScreen(pt))
        continue;
      const int x = int(std::round(pt.x()));
      const int y = int(std::round(pt.y())) - 10;
      const bool isOpen = (door.state == game::DoorState::open ||
                           door.state == game::DoorState::opening);
      const bool isLocked = (!isOpen && door.lockMode != game::DoorLockMode::unlocked);
      const QColor stroke = isOpen     ? QColor("#6cf2a8")
                            : isLocked ? QColor("#f26d7d")
                                       : QColor("#f0c259");
      const QColor fill = isOpen     ? QColor(72, 210, 130, 65)
                          : isLocked ? QColor(200, 58, 72, 145)
                                     : QColor(176, 128, 54, 155);
      painter.setPen(QPen(QColor("#101724"), 3));
      painter.setBrush(fill);
      painter.drawRoundedRect(QRect(x - 9, y - 11, 18, 22), 5, 5);
      painter.setPen(QPen(stroke, 1.8));
      painter.drawRoundedRect(QRect(x - 9, y - 11, 18, 22), 5, 5);
      if (isLocked) {
        painter.setBrush(QColor("#ffe6a0"));
        painter.setPen(Qt::NoPen);
        painter.drawEllipse(QPointF(x, y), 3.0, 3.0);
      }
    }
  }

  // 3. Stage S6 extended wizard effects (projectiles, lightning/Chain Lightning
  //    trails, persistent AoE hazards, bombardment, totems, Bury/Disenchant).
  if (committed.native.wizards) {
    for (const auto &e : committed.native.wizards->effects) {
      if (!e.active || !e.extended)
        continue;
      const auto &ex = *e.extended;
      const bool alliedEffect = ownerIsAlliedToLocal(int(ex.owner), status);
      auto allowEffectCell = [&](int cx, int cy) {
        return alliedEffect ? cellExplored(cx, cy) : cellVisible(cx, cy);
      };
      const unsigned pulse = committed.native.tick & 7u;
      switch (ex.kind) {
      case command_session::NativeExtendedEffectKind::persistentZone: {
        if (!allowEffectCell(ex.aim.x, ex.aim.y))
          break;
        const QPointF center = projectCell(ex.aim);
        if (!onScreen(center))
          break;
        QColor stroke("#ff7a33");
        QColor fill(255, 110, 40, 58);
        switch (e.spell) {
        case 33: stroke = QColor("#7be64c"); fill = QColor(110, 220, 70, 58); break; // Gooey Blob
        case 35: stroke = QColor("#4cc96a"); fill = QColor(65, 185, 95, 58); break; // Tangle Vine
        case 58: stroke = QColor("#ff6e2e"); fill = QColor(255, 95, 35, 64); break; // Fire
        case 65: stroke = QColor("#9be043"); fill = QColor(135, 200, 50, 58); break; // Pestilence
        case 68: stroke = QColor("#8f94d6"); fill = QColor(125, 130, 210, 55); break; // Sloth
        case 75: stroke = QColor("#bfe6ff"); fill = QColor(175, 225, 255, 58); break; // Tornado
        case 76: stroke = QColor("#d46bff"); fill = QColor(195, 90, 255, 55); break; // Terror
        case 77: stroke = QColor("#7fe0f5"); fill = QColor(110, 210, 235, 55); break; // Magic Mist
        case 81: stroke = QColor("#ffe27a"); fill = QColor(255, 220, 110, 62); break; // Judgement
        default: break;
        }
        if (!gpuVfx) {
          const double rx = std::clamp(double(ex.radius) * 18.0 + double(pulse), 24.0, 160.0);
          const double ry = rx * 0.5;
          painter.setBrush(fill);
          painter.setPen(QPen(stroke, 2.0, Qt::DashLine));
          painter.drawEllipse(center, rx, ry);
        }
        if (!scene.hasDepthSortedSpellEffectSprite(e.spell)) {
          const QImage hzSprite = art.effectSprite(unsigned(ex.kind), e.spell, committed.native.tick);
          if (!drawCenteredSprite(hzSprite, QPointF(center.x(), center.y() - 10.0), 38) && !gpuVfx) {
            painter.setBrush(stroke);
            painter.drawEllipse(center, 4.0, 4.0);
          }
        }
        break;
      }
      case command_session::NativeExtendedEffectKind::totem: {
        if (!allowEffectCell(ex.aim.x, ex.aim.y))
          break;
        const QPointF base = projectCell(ex.aim);
        if (!onScreen(base))
          break;
        const QColor tint = e.spell == 69   ? QColor("#6cf2a8")
                            : e.spell == 70 ? QColor("#7cc6ff")
                            : e.spell == 91 ? QColor("#f26d7d")
                                            : QColor("#e396ff");
        if (!gpuVfx) {
          const double rx = std::clamp(double(ex.radius) * 16.0, 22.0, 140.0);
          painter.setBrush(QColor(tint.red(), tint.green(), tint.blue(), 42));
          painter.setPen(QPen(tint, 1.8, Qt::DotLine));
          painter.drawEllipse(base, rx, rx * 0.5);
        }
        if (!scene.hasDepthSortedSpellEffectSprite(e.spell)) {
          const QImage totSprite = art.effectSprite(unsigned(ex.kind), e.spell, committed.native.tick);
          if (!drawCenteredSprite(totSprite, QPointF(base.x(), base.y() - 18.0), 42)) {
            const int x = int(std::round(base.x())), y = int(std::round(base.y()));
            painter.setPen(QPen(QColor("#101724"), 2));
            painter.setBrush(tint);
            painter.drawRoundedRect(QRect(x - 5, y - 28, 10, 28), 3, 3);
            painter.setBrush(QColor("#fff8d6"));
            painter.drawEllipse(QPointF(x, y - 30), 6.0, 6.0);
          }
        }
        break;
      }
      case command_session::NativeExtendedEffectKind::lightning: {
        if (gpuVfx)
          break;
        if (!allowEffectCell(ex.aim.x, ex.aim.y) && !allowEffectCell(ex.origin.x, ex.origin.y))
          break;
        std::vector<QPointF> pts;
        pts.push_back(projectCell(ex.origin));
        for (const auto &tc : ex.trailCells)
          pts.push_back(projectCell(tc));
        if (pts.size() == 1)
          pts.push_back(projectCell(ex.aim));
        for (std::size_t k = 1; k < pts.size(); ++k) {
          const QPointF a = pts[k - 1], b = pts[k];
          const QPointF mid((a.x() + b.x()) * 0.5 + ((k + pulse) & 1u ? 7.0 : -7.0),
                            (a.y() + b.y()) * 0.5 - 6.0);
          painter.setPen(QPen(QColor(90, 200, 255, 190), 5.0, Qt::SolidLine, Qt::RoundCap));
          painter.drawLine(a, mid);
          painter.drawLine(mid, b);
          painter.setPen(QPen(QColor("#ffffff"), 2.0, Qt::SolidLine, Qt::RoundCap));
          painter.drawLine(a, mid);
          painter.drawLine(mid, b);
        }
        break;
      }
      case command_session::NativeExtendedEffectKind::areaProjectile: {
        const int cellX = e.placement.active ? (int(e.placement.units[0]) >> 5) : ex.aim.x;
        const int cellY = e.placement.active ? (int(e.placement.units[1]) >> 5) : ex.aim.y;
        if (!allowEffectCell(cellX, cellY))
          break;
        const QPointF pt = e.placement.active
                               ? projectFine(int(e.placement.units[0]),
                                             int(e.placement.units[1]),
                                             int(e.placement.units[2]))
                               : projectCell(ex.aim);
        if (!onScreen(pt))
          break;
        if (!scene.hasDepthSortedSpellEffectSprite(e.spell)) {
          const QImage projSprite = art.effectSprite(unsigned(ex.kind), e.spell, committed.native.tick);
          if (!drawCenteredSprite(projSprite, pt, 32) && !gpuVfx) {
            const QColor core = e.spell == 73 ? QColor("#89dcff") : QColor("#ff9b3d");
            const QColor halo = e.spell == 73 ? QColor(80, 190, 255, 110)
                                              : QColor(255, 95, 30, 120);
            painter.setPen(Qt::NoPen);
            painter.setBrush(halo);
            painter.drawEllipse(pt, 12.0, 12.0);
            painter.setPen(QPen(QColor("#fff7d6"), 1.5));
            painter.setBrush(core);
            painter.drawEllipse(pt, 6.0, 6.0);
          }
        }
        break;
      }
      case command_session::NativeExtendedEffectKind::bombardment: {
        // Storm Lightning (88) has no ground ellipse or fixed center bolt in Chaos.exe.
        if (gpuVfx || e.spell == 88u || !allowEffectCell(ex.aim.x, ex.aim.y))
          break;
        const QPointF center = projectCell(ex.aim);
        if (!onScreen(center))
          break;
        const QColor tint("#ff6b2e");
        const double rx = std::clamp(double(ex.radius) * 18.0, 28.0, 150.0);
        painter.setBrush(QColor(tint.red(), tint.green(), tint.blue(), 46));
        painter.setPen(QPen(tint, 2.0));
        painter.drawEllipse(center, rx, rx * 0.5);
        // Falling meteor streak.
        const QPointF sky(center.x() - 24.0 + double(pulse) * 3.0, center.y() - 72.0);
        painter.setPen(QPen(QColor("#fff3c4"), 3.0, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(sky, center);
        break;
      }
      case command_session::NativeExtendedEffectKind::terrainEdit: {
        if (gpuVfx || !allowEffectCell(ex.aim.x, ex.aim.y))
          break;
        const QPointF center = projectCell(ex.aim);
        if (!onScreen(center))
          break;
        const bool bury = e.spell == 38;
        const QColor tint = bury ? QColor("#d9a05b") : QColor("#ffe086");
        const double rx = std::clamp(double(ex.radius) * 16.0, 24.0, 120.0);
        painter.setBrush(QColor(tint.red(), tint.green(), tint.blue(), 52));
        painter.setPen(QPen(tint, 2.2));
        painter.drawEllipse(center, rx, rx * 0.5);
        break;
      }
      case command_session::NativeExtendedEffectKind::targetedBuff:
      case command_session::NativeExtendedEffectKind::targetedDebuff: {
        if (gpuVfx || !allowEffectCell(ex.aim.x, ex.aim.y))
          break;
        const QPointF center = projectCell(ex.aim);
        if (!onScreen(center))
          break;
        const QColor tint =
            ex.kind == command_session::NativeExtendedEffectKind::targetedBuff
                ? QColor("#7cc6ff")
                : QColor("#e070ff");
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(tint, 2.2));
        painter.drawEllipse(center, 18.0 + double(pulse), 10.0 + double(pulse) * 0.5);
        break;
      }
      case command_session::NativeExtendedEffectKind::summonThrow:
      case command_session::NativeExtendedEffectKind::castDelivery: {
        if (!e.placement.active)
          break;
        // ET 0x2a (Totem of Life) & ET 0x2e (Guardian) render via 3D fractal lightning arcs.
        if (ex.kind == command_session::NativeExtendedEffectKind::castDelivery &&
            (e.placement.type == 0x2au || e.placement.type == 0x2eu))
          break;
        const int cx = int(e.placement.position[0]);
        const int cy = int(e.placement.position[1]);
        if (!allowEffectCell(cx, cy))
          break;
        const QPointF pt = projectFine(int(e.placement.units[0]),
                                       int(e.placement.units[1]),
                                       int(e.placement.units[2]));
        if (!onScreen(pt))
          break;
        if (!scene.hasDepthSortedSpellEffectSprite(e.spell)) {
          const bool isChaos = (e.spell >= 8u && e.spell <= 14u) || e.spell == 23u;
          const bool isLaw = (e.spell >= 1u && e.spell <= 7u) || e.spell == 20u;
          const QColor core = isLaw ? QColor("#8ce4ff")
                                    : (isChaos ? QColor("#ff7b4a") : QColor("#88ff9c"));
          const QColor halo = isLaw ? QColor(80, 195, 255, 115)
                                    : (isChaos ? QColor(255, 85, 35, 115)
                                               : QColor(80, 235, 120, 115));
          painter.setPen(Qt::NoPen);
          painter.setBrush(halo);
          painter.drawEllipse(pt, 11.0, 11.0);
          painter.setPen(QPen(QColor("#fff8df"), 1.4));
          painter.setBrush(core);
          painter.drawEllipse(pt, 5.5, 5.5);
        }
        break;
      }
      case command_session::NativeExtendedEffectKind::none:
      default:
        break;
      }
    }
  }

  // 4. Stage S5 creature ranged projectiles (SPELL_93..100).
  if (!gpuVfx) {
    for (const auto &pr : committed.native.projectiles) {
      if (!pr.active || !pr.placement.active)
        continue;
      const bool alliedProj =
          pr.attacker < actors.size() &&
          ownerIsAlliedToLocal(actors[pr.attacker].ai.owner, status);
      const int pCellX = int(pr.placement.units[0]) >> 5;
      const int pCellY = int(pr.placement.units[1]) >> 5;
      if (!(alliedProj ? cellExplored(pCellX, pCellY) : cellVisible(pCellX, pCellY)))
        continue;
      const QPointF pt = projectFine(int(pr.placement.units[0]),
                                     int(pr.placement.units[1]),
                                     int(pr.placement.units[2]));
      if (!onScreen(pt))
        continue;
      QColor tint("#ffd875");
      switch (pr.spell) {
      case 93: tint = QColor("#f5d76e"); break; // Arrow
      case 94: tint = QColor("#c8c2b8"); break; // Stone
      case 95: tint = QColor("#e0e6ef"); break; // Spear
      case 96: tint = QColor("#8be356"); break; // Quill
      case 97: tint = QColor("#d48cff"); break; // Hypnotic Gaze
      case 98: tint = QColor("#78dcff"); break; // Magic Arrow
      case 99: tint = QColor("#ff7b33"); break; // Fire Attack
      case 100: tint = QColor("#a8f0ff"); break; // Bolt Lightning
      default: break;
      }
      painter.setPen(QPen(QColor("#101724"), 2.0));
      painter.setBrush(tint);
      painter.drawEllipse(pt, 5.0, 5.0);
    }
  }

  // 4b. Open scripted campaign mission portals render natively via Chaos.exe
  //     Terrain tile 0x16e stone pedestal + Effect 0x4e + 4-quadrant Effect 0x3f
  //     in EncounterScene (no synthetic QPainter ellipses or floating text).

  // 5. Selected living owned unit order lines (Move/Attack/Follow), anchored
  //    at actor 3D center of mass with adjacent-formation Move clustering and
  //    shared-target Attack/Follow grouping.
  if (const auto orderLines = collectNativeOrderLines(scene, selection); !orderLines.empty()) {
    const auto grouped = groupNativeOrderLines(orderLines, dims.x, dims.y);

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    if (sceneW > 0.0 && sceneH > 0.0) {
      painter.setClipRect(QRectF(double(vp.left), double(vp.top), sceneW, sceneH),
                          Qt::IntersectClip);
    }
    for (const auto &group : grouped) {
      const auto kind = group.kind;
      const QPointF a = group.from;
      const QPointF b = group.to;
      QPainterPath path;
      path.moveTo(a);
      path.lineTo(b);
      const int alpha = group.queued ? 185 : 230;
      const QColor colour = kind == NativeOrderLineKind::move
                                ? QColor(90, 215, 255, alpha)
                            : kind == NativeOrderLineKind::attack
                                ? QColor(255, 110, 100, alpha)
                                : QColor(145, 235, 140, alpha);
      const Qt::PenStyle style =
          group.queued ? Qt::DotLine
                       : (kind == NativeOrderLineKind::follow ? Qt::DashLine : Qt::SolidLine);
      painter.setPen(QPen(QColor(0, 0, 0, group.queued ? 125 : 160), group.queued ? 3.2 : 4.0,
                          style, Qt::RoundCap));
      painter.setBrush(Qt::NoBrush);
      painter.drawPath(path);
      painter.setPen(QPen(colour, group.queued ? 1.5 : 1.8, style, Qt::RoundCap));
      painter.drawPath(path);
      painter.setPen(QPen(colour, group.queued ? 1.5 : 1.8));
      painter.setBrush(Qt::NoBrush);
      if (kind == NativeOrderLineKind::move) {
        if (group.queued) {
          QPolygonF waypoint;
          waypoint << (b + QPointF(0.0, -4.5)) << (b + QPointF(4.5, 0.0))
                   << (b + QPointF(0.0, 4.5)) << (b + QPointF(-4.5, 0.0));
          painter.setBrush(QColor(90, 215, 255, 75));
          painter.drawPolygon(waypoint);
          painter.setBrush(Qt::NoBrush);
        } else {
          painter.drawEllipse(b, 5.0, 5.0);
        }
      } else if (kind == NativeOrderLineKind::attack) {
        const double r = group.queued ? 4.0 : 5.0;
        painter.drawLine(b + QPointF(-r, -r), b + QPointF(r, r));
        painter.drawLine(b + QPointF(-r, r), b + QPointF(r, -r));
      } else {
        const double r = group.queued ? 4.5 : 6.0;
        QPolygonF diamond;
        diamond << (b + QPointF(0.0, -r)) << (b + QPointF(r, 0.0))
                << (b + QPointF(0.0, r)) << (b + QPointF(-r, 0.0));
        painter.drawPolygon(diamond);
      }
      const double length = std::hypot(b.x() - a.x(), b.y() - a.y());
      if (length > 18.0) {
        const QPointF d = (b - a) / length;
        const QPointF n(-d.y(), d.x());
        const double offset = group.queued ? 6.0 : 8.0;
        const double barbLen = group.queued ? 5.5 : 7.0;
        const double barbHalf = group.queued ? 3.2 : 4.0;
        const QPointF tip = b - d * offset;
        painter.drawLine(tip, tip - d * barbLen + n * barbHalf);
        painter.drawLine(tip, tip - d * barbLen - n * barbHalf);
      }
    }
    painter.restore();
  }

  painter.restore();
}

} // namespace mnm::scene::detail
