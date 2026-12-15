#pragma once
#include <QPointF>
#include <QRect>
#include <QRectF>
#include <QSize>
#include <QString>
#include <algorithm>
#include <cmath>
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

inline std::optional<QSize> computeNativeWorldViewportSize(QSize widgetLogicalSize,
                                                           const QString& envOverride) {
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
    const int w = std::clamp(widgetLogicalSize.width(), 320, 4096) & ~1;
    const int h = std::clamp(widgetLogicalSize.height(), 240, 4096) & ~1;
    return QSize(w, h);
}
