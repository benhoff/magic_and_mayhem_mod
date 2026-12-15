#pragma once
#include <QPointF>
#include <QRect>
#include <QRectF>
#include <QSize>
#include <QString>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>

// Pure geometry helpers mapping PE32 640x480 / 800x600 overlay coordinates into
// an expanded native SceneSession viewport (and vice versa) with zero game
// state coupling.
inline QPointF projectOrderPointToNativeViewport(QPointF pe32Point,
                                                 const QRect& pe32Viewport,
                                                 QSize pe32Canvas,
                                                 QSize nativeFrame) {
    if (nativeFrame.isEmpty() || nativeFrame == pe32Canvas || pe32Viewport.isEmpty())
        return pe32Point;
    const int nativeCenterX = nativeFrame.width() / 2;
    const int nativeCenterY = nativeFrame.height() / 2;
    const int pe32CenterX = pe32Viewport.left() + pe32Viewport.width() / 2;
    const int pe32CenterY = pe32Viewport.top() + pe32Viewport.height() / 2;
    return QPointF(pe32Point.x() + double(nativeCenterX - pe32CenterX),
                   pe32Point.y() + double(nativeCenterY - pe32CenterY));
}

inline QRect nativeOrderClipRect(const QRect& pe32Viewport,
                                 QSize pe32Canvas,
                                 QSize nativeFrame) {
    if (nativeFrame.isEmpty() || nativeFrame == pe32Canvas)
        return pe32Viewport;
    return QRect(0, 0, nativeFrame.width(), nativeFrame.height());
}

inline QRectF projectDialoguePanelRect(const QRect& panel,
                                       QSize pe32Canvas,
                                       QSize nativeFrame) {
    if (panel.isEmpty() || pe32Canvas.isEmpty() || nativeFrame.isEmpty())
        return {};
    if (nativeFrame == pe32Canvas)
        return QRectF(panel);
    double scale = 1.0;
    if (panel.width() > nativeFrame.width() || panel.height() > nativeFrame.height()) {
        scale = std::min(double(nativeFrame.width()) / double(panel.width()),
                         double(nativeFrame.height()) / double(panel.height()));
    }
    const double dstW = double(panel.width()) * scale;
    const double dstH = double(panel.height()) * scale;
    // Keep the speech parchment centered relative to the viewport center, matching
    // its relative offset from PE32's canvas center, clamped within nativeFrame.
    const double relCx = (double(panel.x()) + double(panel.width()) * 0.5) - double(pe32Canvas.width()) * 0.5;
    const double relCy = (double(panel.y()) + double(panel.height()) * 0.5) - double(pe32Canvas.height()) * 0.5;
    double dstX = double(nativeFrame.width()) * 0.5 + relCx * scale - dstW * 0.5;
    double dstY = double(nativeFrame.height()) * 0.5 + relCy * scale - dstH * 0.5;
    dstX = std::clamp(dstX, 0.0, std::max(0.0, double(nativeFrame.width()) - dstW));
    dstY = std::clamp(dstY, 0.0, std::max(0.0, double(nativeFrame.height()) - dstH));
    return QRectF(std::round(dstX), std::round(dstY), std::round(dstW), std::round(dstH));
}

struct NativeMinimapFootprint {
    std::array<QPointF, 4> quad{};
    QRectF bounds;
    bool valid = false;
};

// Exact isometric viewport corner projection (TL, TR, BR, BL) into fractional
// map cells, matching mnm::reconstruction::terrainViewportFootprint.
inline NativeMinimapFootprint computeMinimapViewportFootprint(int mapWidth,
                                                              int mapHeight,
                                                              unsigned orientation,
                                                              double centerX,
                                                              double centerY,
                                                              QSize viewportSize) {
    NativeMinimapFootprint out{};
    if (mapWidth <= 0 || mapHeight <= 0 || mapWidth > 256 || mapHeight > 256 ||
        viewportSize.width() <= 0 || viewportSize.height() <= 0) {
        return out;
    }
    const double halfW = double(viewportSize.width()) * 0.5;
    const double halfH = double(viewportSize.height()) * 0.5;
    const std::array<std::array<double, 2>, 4> screenOffsets{{
        {-halfW, -halfH}, {halfW, -halfH}, {halfW, halfH}, {-halfW, halfH}
    }};
    double minX = std::numeric_limits<double>::infinity();
    double minY = std::numeric_limits<double>::infinity();
    double maxX = -std::numeric_limits<double>::infinity();
    double maxY = -std::numeric_limits<double>::infinity();
    const unsigned view = orientation & 3u;
    for (std::size_t i = 0; i < 4; ++i) {
        const double sx = screenOffsets[i][0];
        const double sy = screenOffsets[i][1];
        const double du = (sy + 0.5 * sx) / 32.0;
        const double dv = (sy - 0.5 * sx) / 32.0;
        double dx = 0.0, dy = 0.0;
        switch (view) {
        case 0: dx = du;  dy = dv;  break;
        case 1: dx = -dv; dy = du;  break;
        case 2: dx = -du; dy = -dv; break;
        default: dx = dv; dy = -du; break;
        }
        const double cellX = std::clamp(centerX + dx, 0.0, double(mapWidth));
        const double cellY = std::clamp(centerY + dy, 0.0, double(mapHeight));
        out.quad[i] = QPointF(cellX, cellY);
        minX = std::min(minX, cellX);
        minY = std::min(minY, cellY);
        maxX = std::max(maxX, cellX);
        maxY = std::max(maxY, cellY);
    }
    out.bounds = QRectF(minX, minY, std::max(0.0, maxX - minX), std::max(0.0, maxY - minY));
    out.valid = true;
    return out;
}

inline int normalizeNativeZoomPercent(int zoomPercent) {
    if (zoomPercent >= 175) return 200;
    if (zoomPercent >= 125) return 150;
    return 100;
}

inline std::optional<QSize> computeNativeWorldViewportSize(QSize widgetLogicalSize,
                                                           const QString& envOverride,
                                                           int zoomPercent = 100) {
    const QString trimmed = envOverride.trimmed();
    if (trimmed == QStringLiteral("0"))
        return std::nullopt;
    if (!trimmed.isEmpty()) {
        const int sep = trimmed.indexOf(QLatin1Char('x'), 0, Qt::CaseInsensitive);
        if (sep > 0 && sep + 1 < trimmed.size()) {
            bool okW = false, okH = false;
            const int w = trimmed.left(sep).toInt(&okW);
            const int h = trimmed.mid(sep + 1).toInt(&okH);
            if (okW && okH && w >= 320 && h >= 240 && w <= 4096 && h <= 4096)
                return QSize(w & ~1, h & ~1);
        }
    }
    if (widgetLogicalSize.width() < 320 || widgetLogicalSize.height() < 240)
        return std::nullopt;
    const int clampedZoom = std::clamp(zoomPercent, 100, 400);
    const double scale = double(clampedZoom) / 100.0;
    const int scaledW = int(std::round(double(widgetLogicalSize.width()) / scale));
    const int scaledH = int(std::round(double(widgetLogicalSize.height()) / scale));
    const int w = std::clamp(scaledW, 320, 4096) & ~1;
    const int h = std::clamp(scaledH, 240, 4096) & ~1;
    return QSize(w, h);
}

inline bool defaultNativeHudEnabled(const QString& explicitHud,
                                    const QString& producerBypass,
                                    const QString& compareFrames,
                                    const QString& acceptanceImages,
                                    const QString& captureReferences,
                                    const QString& terrainAppend) {
    const QString hud = explicitHud.trimmed();
    if (hud == QStringLiteral("0")) return false;
    if (hud == QStringLiteral("1")) return true;
    const bool fullBypass = producerBypass.trimmed() == QStringLiteral("1");
    const bool comparing = !compareFrames.trimmed().isEmpty() && compareFrames.trimmed() != QStringLiteral("0");
    const bool capturing = acceptanceImages.trimmed() == QStringLiteral("1") ||
                           captureReferences.trimmed() == QStringLiteral("1") ||
                           (!terrainAppend.trimmed().isEmpty() && terrainAppend.trimmed() != QStringLiteral("0"));
    return fullBypass && !comparing && !capturing;
}
