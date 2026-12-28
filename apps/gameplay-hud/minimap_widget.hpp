#pragma once

#include "hud_snapshot.hpp"
#include <QElapsedTimer>
#include <QImage>
#include <QPixmap>
#include <QPointF>
#include <QRect>
#include <QWidget>
#include <array>
#include <cstdint>
#include <optional>
#include <vector>

class QTimer;

namespace mnm::hud {

// Interactive native minimap widget: renders terrain RGB565 + fog/visibility +
// unit/wizard/Place-of-Power markers + camera viewport box.
// Left-click/drag moves the camera; right-click issues semantic orders.
class MinimapWidget final : public QWidget {
  Q_OBJECT

public:
  explicit MinimapWidget(QWidget *parent = nullptr);

  void applySnapshot(const HudMinimapSnapshot &minimap,
                     const std::vector<HudUnitSnapshot> &units,
                     const std::vector<HudPlaceOfPower> &placesOfPower);

  // Coordinate conversions between map cells and widget pixels, honoring orientation 0..3.
  QRect mapRect() const;
  std::optional<CellCoord> widgetToCell(const QPointF &pos) const;
  std::optional<CellCoord> widgetToCellClamped(const QPointF &pos) const;
  std::optional<QPointF> cellToWidget(const CellCoord &cell) const;

  void addPing(const CellCoord &cell, MinimapPingKind kind, std::uint32_t durationMs = 2400);
  void clearPings();
  std::size_t activePingCount() const { return pings_.size(); }

  const HudMinimapSnapshot &minimapState() const { return minimap_; }
  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;

Q_SIGNALS:
  void cameraMoveRequested(mnm::hud::CellCoord cell);
  void minimapOrderRequested(mnm::hud::CellCoord cell, bool queued);
  void minimapPingRequested(mnm::hud::CellCoord cell);

protected:
  void paintEvent(QPaintEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void mouseReleaseEvent(QMouseEvent *event) override;

private:
  void rebuildTerrainImage();
  void pruneExpiredPings();
  QPointF orientNormalized(double nx, double ny) const;
  QPointF unorientNormalized(double ux, double uy) const;

  HudMinimapSnapshot minimap_;
  std::vector<HudUnitSnapshot> units_;
  std::vector<HudPlaceOfPower> placesOfPower_;
  std::vector<HudMinimapPing> pings_;
  QElapsedTimer pingClock_;
  QTimer *pingTimer_ = nullptr;
  QImage terrainImage_;
  QPixmap scaledTerrainPixmap_;
  std::uint64_t terrainRevision_ = 0;
  std::uint64_t scaledTerrainRevision_ = 0;
  QSize scaledTerrainSize_;
  bool draggingCamera_ = false;
  std::optional<CellCoord> lastDragCell_;
};

} // namespace mnm::hud
