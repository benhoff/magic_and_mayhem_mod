#pragma once

#include "hud_snapshot.hpp"
#include <QImage>
#include <QPixmap>
#include <QPointF>
#include <QRect>
#include <QWidget>
#include <array>
#include <cstdint>
#include <optional>
#include <vector>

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
  std::optional<QPointF> cellToWidget(const CellCoord &cell) const;

  const HudMinimapSnapshot &minimapState() const { return minimap_; }
  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;

Q_SIGNALS:
  void cameraMoveRequested(mnm::hud::CellCoord cell);
  void minimapOrderRequested(mnm::hud::CellCoord cell, bool queued);

protected:
  void paintEvent(QPaintEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void mouseReleaseEvent(QMouseEvent *event) override;

private:
  void rebuildTerrainImage();
  QPointF orientNormalized(double nx, double ny) const;
  QPointF unorientNormalized(double ux, double uy) const;

  HudMinimapSnapshot minimap_;
  std::vector<HudUnitSnapshot> units_;
  std::vector<HudPlaceOfPower> placesOfPower_;
  QImage terrainImage_;
  QPixmap scaledTerrainPixmap_;
  std::uint64_t terrainRevision_ = 0;
  std::uint64_t scaledTerrainRevision_ = 0;
  QSize scaledTerrainSize_;
  bool draggingCamera_ = false;
  std::optional<CellCoord> lastDragCell_;
};

} // namespace mnm::hud
