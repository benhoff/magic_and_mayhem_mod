#include "encounter_hud_adapter_internal.hpp"
#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPolygon>
#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>

namespace mnm::scene {

void paintEncounterOverlays(QPainter &painter, const EncounterScene &scene,
                            const std::vector<SceneIdentity> &selection,
                            encounter::BattleMode mode,
                            const QRectF &targetRect,
                            bool showCreatureTitles,
                            NativeStatusOverlayState *statusState) {
  const auto status = scene.battle();
  if (!status)
    return;
  const auto &committed = scene.committed();
  const auto &actors = committed.world.creatures;
  const auto &vp = scene.viewport();
  const double sceneW = double(vp.right - vp.left);
  const double sceneH = double(vp.bottom - vp.top);

  painter.save();
  if (!targetRect.isEmpty() && sceneW > 0.0 && sceneH > 0.0) {
    painter.setClipRect(targetRect);
    painter.translate(targetRect.topLeft());
    painter.scale(targetRect.width() / sceneW, targetRect.height() / sceneH);
  }

  const auto &fowVis = scene.minimapVisibility();
  const auto dimsVis = committed.world.dimensions;
  const bool hasFowVis =
      scene.inWorldFogOfWar() && dimsVis.x > 0 && dimsVis.y > 0 &&
      fowVis.size() == std::size_t(dimsVis.x) * std::size_t(dimsVis.y);
  auto cellVisible = [&](int cx, int cy) -> bool {
    if (!hasFowVis)
      return true;
    if (cx < 0 || cx >= dimsVis.x || cy < 0 || cy >= dimsVis.y)
      return false;
    return fowVis[std::size_t(cy) * std::size_t(dimsVis.x) + std::size_t(cx)] >= 2u;
  };

  detail::paintWorldProjectedOverlays(painter, scene, selection, status, sceneW, sceneH);

  for (const auto &entry : scene.frame().queue) {
    const auto &id = entry.actor;
    if (!id || id->family != game::Family::creature || !entry.draw.visible ||
        !scene.selectable(*id))
      continue;
    const auto &actor = actors.at(id->slot);
    const auto &a = actor.ai;
    if (!detail::ownerIsAlliedToLocal(a.owner, status) &&
        !cellVisible(a.position.x, a.position.y))
      continue;
    const auto &resource = scene.scene().resources().resident(entry.draw.resource);
    const auto &frame = std::get<assets::Sprite>(resource.image).frames.at(entry.draw.frame);
    const auto left = entry.draw.anchorX - frame.originX;
    const auto top = entry.draw.anchorY - frame.originY;
    const QRect bar(left + int(frame.width) / 2 - 19, top - 10, 38, 5);

    // Visual status auras for Invisibility, Gorgon Stare, Levitate, and Windup.
    const auto &maint = committed.maintenance.at(id->slot);
    const auto &exec = committed.execution.at(id->slot);
    if (actor.specialVision > 0) {
      painter.save();
      painter.setRenderHint(QPainter::Antialiasing);
      painter.setPen(QPen(QColor("#b5e8ff"), 2.0, Qt::DashLine));
      painter.setBrush(QColor(160, 230, 255, 36));
      painter.drawEllipse(QRect(left - 2, top, int(frame.width) + 4, int(frame.height)));
      painter.restore();
    }
    if (maint.status8cd != 0) {
      painter.save();
      painter.setRenderHint(QPainter::Antialiasing);
      painter.setPen(QPen(QColor("#b8b2a8"), 2.5));
      painter.setBrush(QColor(150, 145, 138, 65));
      painter.drawEllipse(QRect(left - 3, top - 2, int(frame.width) + 6, int(frame.height) + 4));
      painter.restore();
    }
    if (maint.status744 > 0) {
      painter.save();
      painter.setRenderHint(QPainter::Antialiasing);
      painter.setPen(QPen(QColor("#ff7b3b"), 2.0));
      painter.setBrush(QColor(255, 120, 40, 48));
      painter.drawEllipse(QRect(left - 2, top - 1, int(frame.width) + 4, int(frame.height) + 2));
      painter.restore();
    }
    if (maint.status819 > 0) {
      painter.save();
      painter.setRenderHint(QPainter::Antialiasing);
      painter.setPen(QPen(QColor("#c894ff"), 2.0));
      painter.drawEllipse(QPointF(bar.center().x(), top + int(frame.height) + 2), 18.0, 6.0);
      painter.drawEllipse(QPointF(bar.center().x(), top + int(frame.height) - 3), 13.0, 4.0);
      painter.restore();
    }
    if (id->slot == status->wizard.slot && status->pendingCast) {
      const unsigned total = std::max(1u, status->pendingCast->totalTicks);
      const unsigned done = total > status->pendingCast->remainingTicks
                                ? total - status->pendingCast->remainingTicks
                                : 0u;
      const int spanAngle = int(360.0 * 16.0 * double(done) / double(total));
      painter.save();
      painter.setRenderHint(QPainter::Antialiasing);
      const QRect arcRect(bar.center().x() - 22, top - 20, 44, 44);
      painter.setPen(QPen(QColor("#101724"), 4.0));
      painter.drawEllipse(arcRect);
      painter.setPen(QPen(QColor("#ffe086"), 2.5));
      painter.drawArc(arcRect, 90 * 16, -spanAngle);
      painter.restore();
    }

    const QColor barColor =
        detail::ownerFactionColor(a.owner, detail::ownerIsAlliedToLocal(a.owner, status));
    if (a.type == 0 && status->wizards.size() > 2u) {
      painter.save();
      painter.setRenderHint(QPainter::Antialiasing);
      painter.setPen(QPen(QColor("#101724"), 4.0));
      painter.setBrush(Qt::NoBrush);
      painter.drawEllipse(QPointF(bar.center().x(), top + int(frame.height) - 2), 18.0, 8.0);
      painter.setPen(QPen(barColor, 2.0));
      painter.drawEllipse(QPointF(bar.center().x(), top + int(frame.height) - 2), 18.0, 8.0);
      painter.restore();
    }
    painter.fillRect(bar.adjusted(-1, -1, 1, 1), Qt::black);
    painter.fillRect(bar.left(), bar.top(),
                     a.maximumHealth > 0 ? int(38 * a.health / a.maximumHealth) : 0,
                     bar.height(), barColor);
    if (!scene.hasAuthenticLordKingSprite() &&
        (encounter::isVeterancyBattle(mode) || !status->realmLabel.empty())) {
      const auto progress = encounter::veterancy(committed, {id->slot, id->generation});
      if (progress) {
        painter.save();
        painter.setPen(QPen(Qt::black, 1));
        painter.setBrush(QColor("#ffda82"));
        for (unsigned i = 0; i < progress->rank; ++i) {
          const int x = bar.left() - 8 - int(i) * 8, y = bar.center().y();
          painter.drawPolygon(QPolygon{{x, y - 4}, {x + 4, y}, {x, y + 4}, {x - 4, y}});
        }
        painter.restore();
      }
    }
    int pipX = bar.right() + 8;
    auto drawStatusPip = [&](const QColor &color) {
      painter.save();
      painter.setPen(QPen(Qt::black, 1));
      painter.setBrush(color);
      const int y = bar.center().y();
      painter.drawPolygon(QPolygon{{pipX, y - 4}, {pipX + 4, y}, {pipX, y + 4}, {pipX - 4, y}});
      painter.restore();
      pipX += 8;
    };
    if (a.bloodLust)
      drawStatusPip(QColor("#ff3b30"));
    if (exec.mitigation90 > 0)
      drawStatusPip(QColor("#8eb8d9"));
    if (maint.status780 > 0)
      drawStatusPip(QColor("#ffd166"));
    if (exec.valueScale8ed > 0)
      drawStatusPip(QColor("#ffe086"));
    if (maint.status8c5 > 0)
      drawStatusPip(QColor("#5ee0a0"));
    if (maint.status8d5 > 0)
      drawStatusPip(QColor("#7ae556"));
    if (a.flying > 0)
      drawStatusPip(QColor("#90d4ff"));
    const bool isSelected =
        std::find(selection.begin(), selection.end(), *id) != selection.end();
    const bool allied = detail::ownerIsAlliedToLocal(a.owner, status);
    const auto &markerArt = scene.artAtlas();
    // Authentic Sprites/markers.spr owner faction icon (frames 26..33) on non-local units.
    if (a.owner > 0 && a.owner < 8) {
      if (const QImage ownerBadge = markerArt.markerFrame(26u + unsigned(a.owner));
          !ownerBadge.isNull()) {
        painter.drawImage(bar.left() - ownerBadge.width() - 3,
                          bar.center().y() - ownerBadge.height() / 2, ownerBadge);
      }
    }
    if (isSelected) {
      // Authentic Sprites/markers.spr 4-corner selection brackets:
      // 0..3 = player 1x1, 8..11 = player 2x2, 34..37 = allied, 12..15 = enemy/neutral.
      const unsigned baseCorner =
          (a.owner == 0) ? (actor.width >= 2u ? 8u : 0u) : (allied ? 34u : 12u);
      const QImage tl = markerArt.markerFrame(baseCorner + 0u);
      const QImage tr = markerArt.markerFrame(baseCorner + 1u);
      const QImage bl = markerArt.markerFrame(baseCorner + 2u);
      const QImage br = markerArt.markerFrame(baseCorner + 3u);
      if (!tl.isNull() && !tr.isNull() && !bl.isNull() && !br.isNull()) {
        const int bx0 = left - 3;
        const int by0 = top - 3;
        const int bx1 = left + int(frame.width) + 3 - tr.width();
        const int by1 = top + int(frame.height) + 3 - bl.height();
        painter.drawImage(bx0, by0, tl);
        painter.drawImage(bx1, by0, tr);
        painter.drawImage(bx0, by1, bl);
        painter.drawImage(bx1, by1, br);
      } else {
        painter.setPen(QPen(QColor("#ffe086"), 2));
        painter.drawRect(bar.adjusted(-2, -2, 2, 2));
      }
    }
    if (showCreatureTitles) {
      QString title;
      if (a.type == 0) {
        for (const auto &ws : status->wizards) {
          if (ws.slot == id->slot && !ws.name.empty()) {
            title = QString::fromStdString(ws.name);
            break;
          }
        }
        if (title.isEmpty())
          title = QStringLiteral("Wizard");
      } else {
        title = QString::fromStdString(encounter::creatureName(a.type));
      }
      if (!title.isEmpty()) {
        painter.save();
        QFont labelFont = painter.font();
        labelFont.setPixelSize(10);
        labelFont.setBold(isSelected || a.type == 0);
        painter.setFont(labelFont);
        const QRect textRect(bar.center().x() - 60, bar.top() - 14, 120, 13);
        painter.setPen(QColor("#101724"));
        painter.drawText(textRect.translated(1, 1), Qt::AlignCenter, title);
        const QColor textColor = isSelected ? QColor("#ffe89e")
                                            : (allied ? QColor("#f0e8d4") : QColor("#ffb8a8"));
        painter.setPen(textColor);
        painter.drawText(textRect, Qt::AlignCenter, title);
        painter.restore();
      }
    }
  }

  // 6. Autonomous creature status badges (Retreat / Escape / Return) for all
  //    on-screen living owned units in behavior 11 substates 2/6/7.
  const auto creatureStatuses = collectNativeCreatureStatuses(scene, selection);
  if (statusState) {
    static constexpr qint64 kPulseDurationMs = 650;
    std::map<std::tuple<std::uint32_t, std::uint32_t, std::uint8_t>, qint64> nextStarts;
    bool pulsing = false;
    for (const auto &st : creatureStatuses) {
      const auto key = std::make_tuple(st.slot, st.type, static_cast<std::uint8_t>(st.kind));
      const auto it = statusState->startedMs.find(key);
      const qint64 started = (it == statusState->startedMs.end()) ? statusState->nowMs : it->second;
      nextStarts[key] = started;
      if (statusState->nowMs - started < kPulseDurationMs)
        pulsing = true;
    }
    statusState->startedMs = std::move(nextStarts);
    statusState->anyPulsing = pulsing;
  }

  if (!creatureStatuses.empty() && sceneW >= 18.0 && sceneH >= 18.0) {
    const QRectF worldRect(double(vp.left), double(vp.top), sceneW, sceneH);
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setClipRect(worldRect, Qt::IntersectClip);

    for (const auto &st : creatureStatuses) {
      if (!worldRect.contains(st.anchor))
        continue;
      QPointF center(st.anchor.x(), st.anchor.y() - 24.0);
      center.setX(std::clamp(center.x(), worldRect.left() + 9.0, worldRect.right() - 9.0));
      center.setY(std::clamp(center.y(), worldRect.top() + 9.0, worldRect.bottom() - 9.0));

      const bool returning = st.kind == NativeCreatureStatusKind::returning;
      const QColor colour = returning ? QColor(185, 205, 230) : QColor(255, 191, 70);

      double scale = 1.0;
      if (statusState) {
        const auto key = std::make_tuple(st.slot, st.type, static_cast<std::uint8_t>(st.kind));
        const auto it = statusState->startedMs.find(key);
        const qint64 age =
            (it == statusState->startedMs.end()) ? 650 : std::max<qint64>(0, statusState->nowMs - it->second);
        if (age < 650)
          scale = 1.0 + 0.15 * std::sin(3.141592653589793 * double(age) / 650.0);
      }

      painter.save();
      painter.translate(center);
      painter.scale(scale, scale);
      painter.setPen(QPen(QColor(8, 8, 8, 240), 3.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      painter.setBrush(QColor(24, 20, 16, 230));
      painter.drawEllipse(QPointF(0.0, 0.0), 8.0, 8.0);
      painter.setBrush(Qt::NoBrush);
      painter.setPen(QPen(colour, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      QPainterPath icon;
      if (returning) {
        icon.moveTo(4.0, 4.0);
        icon.cubicTo(-5.0, 7.0, -7.0, -3.0, 0.0, -3.0);
        icon.lineTo(4.0, -3.0);
        icon.moveTo(1.0, -6.0);
        icon.lineTo(4.0, -3.0);
        icon.lineTo(1.0, 0.0);
      } else {
        // Two separated shield halves encode retreat/escape even without color.
        icon.moveTo(-1.0, -5.0);
        icon.lineTo(-5.0, -3.0);
        icon.lineTo(-4.0, 2.0);
        icon.lineTo(-1.0, 5.0);
        icon.moveTo(1.0, 5.0);
        icon.lineTo(4.0, 2.0);
        icon.lineTo(5.0, -3.0);
        icon.lineTo(1.0, -5.0);
        icon.moveTo(1.0, -5.0);
        icon.lineTo(-1.0, -1.0);
        icon.lineTo(2.0, 1.0);
        icon.lineTo(0.0, 5.0);
      }
      painter.drawPath(icon);
      painter.restore();

      const QRectF hit(center - QPointF(11.0, 11.0), QSizeF(22.0, 22.0));
      const bool hovered =
          statusState && statusState->cursorScenePos && hit.contains(*statusState->cursorScenePos);
      if (st.selected || hovered) {
        const QString label = nativeCreatureStatusLabel(st);
        if (!label.isEmpty()) {
          QFont font = painter.font();
          font.setPixelSize(12);
          font.setBold(false);
          painter.setFont(font);
          const QFontMetricsF metrics(font);
          const QSizeF size(metrics.horizontalAdvance(label) + 10.0, metrics.height() + 6.0);
          double x = center.x() + 12.0;
          if (x + size.width() > worldRect.right())
            x = center.x() - 12.0 - size.width();
          x = std::max(worldRect.left(), x);
          const double y = std::max(worldRect.top(),
                                    std::min(center.y() - size.height() * 0.5,
                                             worldRect.bottom() - size.height()));
          const QRectF box(QPointF(x, y), size);
          painter.setPen(QPen(colour, 1.0));
          painter.setBrush(QColor(18, 14, 10, 235));
          painter.drawRoundedRect(box, 3.0, 3.0);
          painter.setPen(QColor(255, 245, 220));
          painter.drawText(box.adjusted(5.0, 3.0, -5.0, -3.0),
                           Qt::AlignVCenter | Qt::AlignLeft, label);
        }
      }
    }
    painter.restore();
  }
  painter.restore();
}

} // namespace mnm::scene
