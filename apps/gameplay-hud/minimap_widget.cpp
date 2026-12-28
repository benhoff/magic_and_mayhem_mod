#include "minimap_widget.hpp"
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>
#include <algorithm>
#include <cmath>

namespace mnm::hud {
namespace {

constexpr int kFramePad = 6;

QRgb rgb565ToRgb(std::uint16_t word) {
  const int r = ((word >> 11) & 0x1f) * 255 / 31;
  const int g = ((word >> 5) & 0x3f) * 255 / 63;
  const int b = (word & 0x1f) * 255 / 31;
  return qRgb(r, g, b);
}

QRgb applyVisibility(QRgb pixel, std::uint8_t vis) {
  if (vis == 0)
    return qRgb(10, 13, 18); // Unexplored fog
  if (vis == 1)
    return qRgb(qRed(pixel) * 45 / 100, qGreen(pixel) * 45 / 100, qBlue(pixel) * 52 / 100);
  return pixel;
}

} // namespace

MinimapWidget::MinimapWidget(QWidget *parent) : QWidget(parent) {
  setObjectName(QStringLiteral("hudMinimap"));
  setAccessibleName(QStringLiteral("Battlefield minimap"));
  setAttribute(Qt::WA_OpaquePaintEvent, true);
  setFocusPolicy(Qt::NoFocus);
  setMouseTracking(true);
  setMinimumSize(116, 116);
  setToolTip(QStringLiteral(
      "Left-click or drag to pan camera • Right-click to order selected units (Shift queues) • Alt-click to ping allies"));
  pingClock_.start();
  pingTimer_ = new QTimer(this);
  pingTimer_->setInterval(40);
  connect(pingTimer_, &QTimer::timeout, this, [this] {
    pruneExpiredPings();
    if (pings_.empty())
      pingTimer_->stop();
    update();
  });
}

QSize MinimapWidget::sizeHint() const { return QSize(160, 160); }

QSize MinimapWidget::minimumSizeHint() const { return QSize(104, 104); }

void MinimapWidget::applySnapshot(const HudMinimapSnapshot &minimap,
                                  const std::vector<HudUnitSnapshot> &units,
                                  const std::vector<HudPlaceOfPower> &placesOfPower) {
  const bool terrainChanged =
      minimap_.mapWidth != minimap.mapWidth || minimap_.mapHeight != minimap.mapHeight ||
      minimap_.orientation != minimap.orientation ||
      minimap_.terrainRgb565 != minimap.terrainRgb565 ||
      minimap_.visibility != minimap.visibility;
  auto cameraVisualChanged = [&]() -> bool {
    if (minimap_.cameraViewportQuad.has_value() != minimap.cameraViewportQuad.has_value())
      return true;
    const QRect area = mapRect();
    const double scaleX =
        (minimap.mapWidth > 0 && area.width() > 0) ? double(area.width()) / double(minimap.mapWidth) : 1.0;
    const double scaleY =
        (minimap.mapHeight > 0 && area.height() > 0) ? double(area.height()) / double(minimap.mapHeight) : 1.0;
    if (minimap.cameraViewportQuad && minimap_.cameraViewportQuad) {
      for (std::size_t i = 0; i < 4; ++i) {
        const auto &a = (*minimap_.cameraViewportQuad)[i];
        const auto &b = (*minimap.cameraViewportQuad)[i];
        if (std::lround(a.x() * scaleX) != std::lround(b.x() * scaleX) ||
            std::lround(a.y() * scaleY) != std::lround(b.y() * scaleY)) {
          return true;
        }
      }
      return false;
    }
    if (!minimap.cameraViewportCells.isEmpty() || !minimap_.cameraViewportCells.isEmpty()) {
      const QRectF &a = minimap_.cameraViewportCells;
      const QRectF &b = minimap.cameraViewportCells;
      return std::lround(a.left() * scaleX) != std::lround(b.left() * scaleX) ||
             std::lround(a.top() * scaleY) != std::lround(b.top() * scaleY) ||
             std::lround(a.right() * scaleX) != std::lround(b.right() * scaleX) ||
             std::lround(a.bottom() * scaleY) != std::lround(b.bottom() * scaleY);
    }
    return minimap_.cameraCenter.x != minimap.cameraCenter.x ||
           minimap_.cameraCenter.y != minimap.cameraCenter.y ||
           minimap_.cameraCenter.z != minimap.cameraCenter.z;
  };
  bool visualChanged =
      terrainChanged ||
      cameraVisualChanged() ||
      units_.size() != units.size() ||
      placesOfPower_.size() != placesOfPower.size();
  if (!visualChanged) {
    for (std::size_t i = 0; i < units.size(); ++i) {
      const auto &a = units_[i];
      const auto &b = units[i];
      if (a.alive != b.alive || a.faction != b.faction || a.isWizard != b.isWizard ||
          a.selected != b.selected || a.cell.x != b.cell.x || a.cell.y != b.cell.y) {
        visualChanged = true;
        break;
      }
    }
  }
  if (!visualChanged) {
    for (std::size_t i = 0; i < placesOfPower.size(); ++i) {
      const auto &a = placesOfPower_[i];
      const auto &b = placesOfPower[i];
      if (a.cell.x != b.cell.x || a.cell.y != b.cell.y || a.owner != b.owner ||
          a.contested != b.contested) {
        visualChanged = true;
        break;
      }
    }
  }
  minimap_ = minimap;
  units_ = units;
  placesOfPower_ = placesOfPower;
  if (terrainChanged)
    rebuildTerrainImage();
  if (visualChanged)
    update();
}

QPointF MinimapWidget::orientNormalized(double nx, double ny) const {
  switch (minimap_.orientation & 3u) {
  case 1:
    return {1.0 - ny, nx};
  case 2:
    return {1.0 - nx, 1.0 - ny};
  case 3:
    return {ny, 1.0 - nx};
  default:
    return {nx, ny};
  }
}

QPointF MinimapWidget::unorientNormalized(double ux, double uy) const {
  switch (minimap_.orientation & 3u) {
  case 1:
    return {uy, 1.0 - ux};
  case 2:
    return {1.0 - ux, 1.0 - uy};
  case 3:
    return {1.0 - uy, ux};
  default:
    return {ux, uy};
  }
}

QRect MinimapWidget::mapRect() const {
  const QRect inner = rect().adjusted(kFramePad, kFramePad, -kFramePad, -kFramePad);
  if (inner.width() <= 0 || inner.height() <= 0)
    return {};
  const int w = minimap_.mapWidth > 0 ? minimap_.mapWidth : 1;
  const int h = minimap_.mapHeight > 0 ? minimap_.mapHeight : 1;
  const bool swapped = (minimap_.orientation & 1u) != 0u;
  const double aspect = double(swapped ? h : w) / double(swapped ? w : h);
  int drawW = inner.width();
  int drawH = int(std::round(drawW / aspect));
  if (drawH > inner.height()) {
    drawH = inner.height();
    drawW = int(std::round(drawH * aspect));
  }
  drawW = std::max(1, drawW);
  drawH = std::max(1, drawH);
  return QRect(inner.x() + (inner.width() - drawW) / 2,
               inner.y() + (inner.height() - drawH) / 2, drawW, drawH);
}

std::optional<CellCoord> MinimapWidget::widgetToCell(const QPointF &pos) const {
  if (minimap_.mapWidth <= 0 || minimap_.mapHeight <= 0)
    return std::nullopt;
  const QRect area = mapRect();
  if (area.width() <= 0 || area.height() <= 0 || !area.contains(pos.toPoint()))
    return std::nullopt;
  return widgetToCellClamped(pos);
}

std::optional<CellCoord> MinimapWidget::widgetToCellClamped(const QPointF &pos) const {
  if (minimap_.mapWidth <= 0 || minimap_.mapHeight <= 0)
    return std::nullopt;
  const QRect area = mapRect();
  if (area.width() <= 0 || area.height() <= 0)
    return std::nullopt;
  const double ux = std::clamp((pos.x() - area.left()) / double(area.width()), 0.0, 0.999999);
  const double uy = std::clamp((pos.y() - area.top()) / double(area.height()), 0.0, 0.999999);
  const QPointF mapNorm = unorientNormalized(ux, uy);
  const int cx = std::clamp(int(std::floor(mapNorm.x() * minimap_.mapWidth)), 0,
                            minimap_.mapWidth - 1);
  const int cy = std::clamp(int(std::floor(mapNorm.y() * minimap_.mapHeight)), 0,
                            minimap_.mapHeight - 1);
  return CellCoord{cx, cy, minimap_.cameraCenter.z};
}

void MinimapWidget::addPing(const CellCoord &cell, MinimapPingKind kind, std::uint32_t durationMs) {
  if (durationMs == 0u)
    return;
  if (!pingClock_.isValid())
    pingClock_.start();
  pruneExpiredPings();
  const std::uint64_t nowMs = static_cast<std::uint64_t>(std::max<qint64>(0, pingClock_.elapsed()));
  // Coalesce nearly-identical pings at the same location/kind within 250ms.
  for (auto &existing : pings_) {
    if (existing.kind == kind && std::abs(existing.cell.x - cell.x) <= 2 &&
        std::abs(existing.cell.y - cell.y) <= 2 && nowMs - existing.createdMs < 250u) {
      existing.createdMs = nowMs;
      existing.durationMs = std::max(existing.durationMs, durationMs);
      update();
      return;
    }
  }
  constexpr std::size_t kMaxPings = 12u;
  if (pings_.size() >= kMaxPings)
    pings_.erase(pings_.begin());
  pings_.push_back(HudMinimapPing{cell, kind, nowMs, durationMs});
  if (pingTimer_ && !pingTimer_->isActive())
    pingTimer_->start();
  update();
}

void MinimapWidget::clearPings() {
  if (pings_.empty())
    return;
  pings_.clear();
  if (pingTimer_ && pingTimer_->isActive())
    pingTimer_->stop();
  update();
}

void MinimapWidget::pruneExpiredPings() {
  if (pings_.empty() || !pingClock_.isValid())
    return;
  const std::uint64_t nowMs = static_cast<std::uint64_t>(std::max<qint64>(0, pingClock_.elapsed()));
  pings_.erase(std::remove_if(pings_.begin(), pings_.end(),
                              [nowMs](const HudMinimapPing &ping) {
                                return nowMs >= ping.createdMs + std::uint64_t(ping.durationMs);
                              }),
               pings_.end());
}

std::optional<QPointF> MinimapWidget::cellToWidget(const CellCoord &cell) const {
  if (minimap_.mapWidth <= 0 || minimap_.mapHeight <= 0)
    return std::nullopt;
  const QRect area = mapRect();
  if (area.width() <= 0 || area.height() <= 0)
    return std::nullopt;
  const double nx = (double(cell.x) + 0.5) / double(minimap_.mapWidth);
  const double ny = (double(cell.y) + 0.5) / double(minimap_.mapHeight);
  const QPointF oriented = orientNormalized(std::clamp(nx, 0.0, 1.0), std::clamp(ny, 0.0, 1.0));
  return QPointF(area.left() + oriented.x() * area.width(),
                 area.top() + oriented.y() * area.height());
}

void MinimapWidget::rebuildTerrainImage() {
  if (minimap_.mapWidth <= 0 || minimap_.mapHeight <= 0) {
    terrainImage_ = QImage();
    return;
  }
  const int w = minimap_.mapWidth;
  const int h = minimap_.mapHeight;
  const bool swapped = (minimap_.orientation & 1u) != 0u;
  const int imgW = swapped ? h : w;
  const int imgH = swapped ? w : h;
  QImage img(imgW, imgH, QImage::Format_RGB32);
  img.fill(qRgb(24, 38, 28));
  const std::size_t expected = std::size_t(w) * std::size_t(h);
  const bool hasTerrain = minimap_.terrainRgb565.size() == expected;
  const bool hasVis = minimap_.visibility.size() == expected;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const std::size_t idx = std::size_t(y) * std::size_t(w) + std::size_t(x);
      QRgb colour = hasTerrain ? rgb565ToRgb(minimap_.terrainRgb565[idx])
                               : (((x + y) & 1) ? qRgb(36, 58, 38) : qRgb(31, 52, 34));
      if (hasVis)
        colour = applyVisibility(colour, minimap_.visibility[idx]);
      int dx = x;
      int dy = y;
      switch (minimap_.orientation & 3u) {
      case 1:
        dx = h - 1 - y;
        dy = x;
        break;
      case 2:
        dx = w - 1 - x;
        dy = h - 1 - y;
        break;
      case 3:
        dx = y;
        dy = w - 1 - x;
        break;
      default:
        break;
      }
      img.setPixel(dx, dy, colour);
    }
  }
  terrainImage_ = std::move(img);
  ++terrainRevision_;
  scaledTerrainSize_ = {};
}

void MinimapWidget::paintEvent(QPaintEvent *) {
  QPainter painter(this);

  // Dark obsidian frame with antique gold bevel.
  painter.fillRect(rect(), QColor(14, 19, 28));
  painter.setPen(QPen(QColor(115, 92, 52), 2));
  painter.drawRect(rect().adjusted(1, 1, -1, -1));

  const QRect area = mapRect();
  if (area.isEmpty())
    return;

  if (!terrainImage_.isNull()) {
    if (scaledTerrainRevision_ != terrainRevision_ || scaledTerrainSize_ != area.size() ||
        scaledTerrainPixmap_.isNull()) {
      scaledTerrainPixmap_ = QPixmap::fromImage(
          terrainImage_.scaled(area.size(), Qt::IgnoreAspectRatio, Qt::FastTransformation));
      scaledTerrainRevision_ = terrainRevision_;
      scaledTerrainSize_ = area.size();
    }
    painter.drawPixmap(area.topLeft(), scaledTerrainPixmap_);
  } else {
    painter.fillRect(area, QColor(22, 34, 28));
  }

  painter.setPen(QPen(QColor(58, 48, 30), 1));
  painter.drawRect(area);
  painter.setRenderHint(QPainter::Antialiasing, true);

  const bool hasVis =
      minimap_.mapWidth > 0 && minimap_.mapHeight > 0 &&
      minimap_.visibility.size() == std::size_t(minimap_.mapWidth) * std::size_t(minimap_.mapHeight);
  const auto isCellVisible = [&](const CellCoord &c) -> bool {
    if (!hasVis)
      return true;
    if (c.x < 0 || c.x >= minimap_.mapWidth || c.y < 0 || c.y >= minimap_.mapHeight)
      return false;
    return minimap_.visibility[std::size_t(c.y) * std::size_t(minimap_.mapWidth) +
                               std::size_t(c.x)] >= 2;
  };

  const auto isCellExplored = [&](const CellCoord &c) -> bool {
    if (!hasVis)
      return true;
    if (c.x < 0 || c.x >= minimap_.mapWidth || c.y < 0 || c.y >= minimap_.mapHeight)
      return false;
    return minimap_.visibility[std::size_t(c.y) * std::size_t(minimap_.mapWidth) +
                               std::size_t(c.x)] >= 1;
  };

  // Place-of-Power diamond markers (only shown once explored; occupancy color
  // is only shown while the cell is currently visible).
  for (const auto &site : placesOfPower_) {
    if (!isCellExplored(site.cell))
      continue;
    const auto pt = cellToWidget(site.cell);
    if (!pt)
      continue;
    const bool visible = isCellVisible(site.cell);
    const QColor fill = (!visible || site.contested)      ? QColor("#ffda82")
                        : site.owner == Faction::friendly ? QColor("#78dafa")
                        : site.owner == Faction::enemy    ? QColor("#ff8e75")
                                                          : QColor("#ffda82");
    const QPolygonF diamond{{pt->x(), pt->y() - 5.5},
                            {pt->x() + 5.5, pt->y()},
                            {pt->x(), pt->y() + 5.5},
                            {pt->x() - 5.5, pt->y()}};
    painter.setPen(QPen(QColor("#101724"), 1.6));
    painter.setBrush(fill);
    painter.drawPolygon(diamond);
  }

  // Unit and wizard markers.
  for (const auto &unit : units_) {
    if (!unit.alive)
      continue;
    if (unit.faction == Faction::enemy && !isCellVisible(unit.cell))
      continue;
    const auto pt = cellToWidget(unit.cell);
    if (!pt)
      continue;
    const QColor color = unit.faction == Faction::friendly ? QColor("#4fcaff")
                         : unit.faction == Faction::enemy  ? QColor("#ff5a4f")
                                                           : QColor("#e6d28a");
    if (unit.isWizard) {
      painter.setPen(QPen(QColor("#101724"), 1.5));
      painter.setBrush(color);
      painter.drawEllipse(*pt, 4.5, 4.5);
      painter.setPen(QPen(QColor("#fff3c4"), 1.2));
      painter.setBrush(Qt::NoBrush);
      painter.drawEllipse(*pt, 6.2, 6.2);
    } else {
      painter.setPen(QPen(QColor("#101724"), 1.0));
      painter.setBrush(color);
      painter.drawEllipse(*pt, 3.0, 3.0);
    }
    if (unit.selected) {
      painter.setPen(QPen(QColor("#ffe086"), 1.5));
      painter.setBrush(Qt::NoBrush);
      painter.drawRect(QRectF(pt->x() - 5.0, pt->y() - 5.0, 10.0, 10.0));
    }
  }

  // Camera viewport box: prefer the exact 4-corner isometric screen footprint
  // when supplied, falling back to axis-aligned cameraViewportCells.
  // Draw toroidal wrap copies clipped to area when the viewport straddles seams.
  if (minimap_.mapWidth > 0 && minimap_.mapHeight > 0 && minimap_.cameraViewportQuad) {
    double minNx = 1e9, maxNx = -1e9, minNy = 1e9, maxNy = -1e9;
    std::array<QPointF, 4> normCorners{};
    for (std::size_t i = 0; i < 4; ++i) {
      const double nx = (*minimap_.cameraViewportQuad)[i].x() / double(minimap_.mapWidth);
      const double ny = (*minimap_.cameraViewportQuad)[i].y() / double(minimap_.mapHeight);
      normCorners[i] = QPointF(nx, ny);
      minNx = std::min(minNx, nx);
      maxNx = std::max(maxNx, nx);
      minNy = std::min(minNy, ny);
      maxNy = std::max(maxNy, ny);
    }
    painter.save();
    painter.setClipRect(area);
    painter.setPen(QPen(QColor(255, 240, 185, 220), 1.4));
    painter.setBrush(QColor(255, 240, 185, 24));
    for (int ox = -1; ox <= 1; ++ox) {
      if (maxNx + ox <= 0.0 || minNx + ox >= 1.0)
        continue;
      for (int oy = -1; oy <= 1; ++oy) {
        if (maxNy + oy <= 0.0 || minNy + oy >= 1.0)
          continue;
        QPolygonF box;
        for (const auto &c : normCorners) {
          const QPointF o = orientNormalized(c.x() + ox, c.y() + oy);
          box << QPointF(area.left() + o.x() * area.width(), area.top() + o.y() * area.height());
        }
        painter.drawPolygon(box);
      }
    }
    painter.restore();
  } else if (minimap_.mapWidth > 0 && minimap_.mapHeight > 0 &&
             !minimap_.cameraViewportCells.isEmpty()) {
    const QRectF &vp = minimap_.cameraViewportCells;
    const std::array<QPointF, 4> corners = {
        QPointF(vp.left() / minimap_.mapWidth, vp.top() / minimap_.mapHeight),
        QPointF(vp.right() / minimap_.mapWidth, vp.top() / minimap_.mapHeight),
        QPointF(vp.right() / minimap_.mapWidth, vp.bottom() / minimap_.mapHeight),
        QPointF(vp.left() / minimap_.mapWidth, vp.bottom() / minimap_.mapHeight),
    };
    QPolygonF box;
    for (const auto &c : corners) {
      const QPointF o = orientNormalized(std::clamp(c.x(), 0.0, 1.0), std::clamp(c.y(), 0.0, 1.0));
      box << QPointF(area.left() + o.x() * area.width(), area.top() + o.y() * area.height());
    }
    painter.setPen(QPen(QColor(255, 240, 185, 220), 1.4));
    painter.setBrush(QColor(255, 240, 185, 24));
    painter.drawPolygon(box);
  } else if (const auto center = cellToWidget(minimap_.cameraCenter)) {
    painter.setPen(QPen(QColor(255, 240, 185, 200), 1.2));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(QRectF(center->x() - 14.0, center->y() - 10.0, 28.0, 20.0));
  }

  // Animated minimap alert & order pings (clipped to minimap area).
  if (!pings_.empty() && pingClock_.isValid()) {
    const std::uint64_t nowMs =
        static_cast<std::uint64_t>(std::max<qint64>(0, pingClock_.elapsed()));
    painter.save();
    painter.setClipRect(area);
    for (const auto &ping : pings_) {
      if (nowMs < ping.createdMs || nowMs >= ping.createdMs + std::uint64_t(ping.durationMs))
        continue;
      const auto pt = cellToWidget(ping.cell);
      if (!pt)
        continue;
      const double progress =
          double(nowMs - ping.createdMs) / double(std::max<std::uint32_t>(1u, ping.durationMs));
      const QColor baseColor =
          ping.kind == MinimapPingKind::attackAlert         ? QColor(255, 76, 68)
          : ping.kind == MinimapPingKind::placeOfPowerAlert ? QColor(255, 214, 88)
          : ping.kind == MinimapPingKind::allyAlert         ? QColor(74, 245, 208)
          : ping.kind == MinimapPingKind::order             ? QColor(92, 224, 255)
                                                            : QColor(240, 226, 182);
      const int waves = (ping.kind == MinimapPingKind::attackAlert ||
                         ping.kind == MinimapPingKind::placeOfPowerAlert ||
                         ping.kind == MinimapPingKind::allyAlert)
                            ? 2
                            : 1;
      for (int w = 0; w < waves; ++w) {
        const double phase = std::fmod(progress * double(waves) + double(w) * 0.5, 1.0);
        const double fade = (1.0 - progress) * (1.0 - phase * 0.75);
        const int alpha = std::clamp(int(std::lround(fade * 235.0)), 0, 255);
        if (alpha <= 0)
          continue;
        const double maxRadius =
            (ping.kind == MinimapPingKind::order) ? 14.0 : 20.0;
        const double radius = 3.0 + phase * maxRadius;
        QColor ringColor = baseColor;
        ringColor.setAlpha(alpha);
        painter.setPen(QPen(ringColor,
                            (ping.kind == MinimapPingKind::attackAlert ||
                             ping.kind == MinimapPingKind::allyAlert)
                                ? 2.0
                                : 1.6));
        painter.setBrush(Qt::NoBrush);
        if (ping.kind == MinimapPingKind::placeOfPowerAlert) {
          const QPolygonF diamond{{pt->x(), pt->y() - radius},
                                  {pt->x() + radius, pt->y()},
                                  {pt->x(), pt->y() + radius},
                                  {pt->x() - radius, pt->y()}};
          painter.drawPolygon(diamond);
        } else {
          painter.drawEllipse(*pt, radius, radius);
        }
      }
      if (ping.kind == MinimapPingKind::allyAlert) {
        QColor crossColor = baseColor;
        crossColor.setAlpha(std::clamp(int(std::lround((1.0 - progress) * 235.0)), 0, 255));
        painter.setPen(QPen(crossColor, 1.6));
        painter.drawLine(QPointF(pt->x() - 6.0, pt->y()), QPointF(pt->x() + 6.0, pt->y()));
        painter.drawLine(QPointF(pt->x(), pt->y() - 6.0), QPointF(pt->x(), pt->y() + 6.0));
      }
      // Center beacon dot while active.
      QColor dotColor = baseColor;
      dotColor.setAlpha(std::clamp(int(std::lround((1.0 - progress) * 240.0)), 0, 255));
      painter.setPen(Qt::NoPen);
      painter.setBrush(dotColor);
      painter.drawEllipse(*pt, 2.5, 2.5);
    }
    painter.restore();
  }

  // Compass orientation tag in top-right corner of minimap.
  static constexpr const char *kCompass[] = {"N", "E", "S", "W"};
  painter.setPen(QColor(225, 200, 140, 210));
  QFont f = painter.font();
  f.setPointSize(8);
  f.setBold(true);
  painter.setFont(f);
  painter.drawText(area.adjusted(0, 2, -4, 0), Qt::AlignTop | Qt::AlignRight,
                   QLatin1String(kCompass[minimap_.orientation & 3u]));
}

void MinimapWidget::mousePressEvent(QMouseEvent *event) {
  const auto cell = widgetToCell(event->position());
  if (!cell) {
    QWidget::mousePressEvent(event);
    return;
  }
  if ((event->button() == Qt::LeftButton || event->button() == Qt::RightButton) &&
      event->modifiers().testFlag(Qt::AltModifier)) {
    Q_EMIT minimapPingRequested(*cell);
    event->accept();
    return;
  }
  if (event->button() == Qt::LeftButton) {
    draggingCamera_ = true;
    lastDragCell_ = *cell;
    Q_EMIT cameraMoveRequested(*cell);
    event->accept();
    return;
  }
  if (event->button() == Qt::RightButton) {
    const bool queued = event->modifiers().testFlag(Qt::ShiftModifier);
    Q_EMIT minimapOrderRequested(*cell, queued);
    event->accept();
    return;
  }
  QWidget::mousePressEvent(event);
}

void MinimapWidget::mouseMoveEvent(QMouseEvent *event) {
  if (draggingCamera_ && (event->buttons() & Qt::LeftButton)) {
    if (const auto cell = widgetToCellClamped(event->position())) {
      if (!lastDragCell_ || *lastDragCell_ != *cell) {
        lastDragCell_ = *cell;
        Q_EMIT cameraMoveRequested(*cell);
      }
    }
    event->accept();
    return;
  }
  const bool overMap = mapRect().contains(event->position().toPoint());
  if (overMap && cursor().shape() != Qt::PointingHandCursor)
    setCursor(Qt::PointingHandCursor);
  else if (!overMap && cursor().shape() != Qt::ArrowCursor)
    unsetCursor();
  QWidget::mouseMoveEvent(event);
}

void MinimapWidget::mouseReleaseEvent(QMouseEvent *event) {
  if (event->button() == Qt::LeftButton && draggingCamera_) {
    draggingCamera_ = false;
    lastDragCell_.reset();
    event->accept();
    return;
  }
  QWidget::mouseReleaseEvent(event);
}

} // namespace mnm::hud
