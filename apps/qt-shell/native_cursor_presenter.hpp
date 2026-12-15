#pragma once
#include "cursor_shape_channel.hpp"
#include <QCursor>
#include <QHash>
#include <QSet>
#include <QString>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

class QWidget;

// Native Qt cursor presenter driven by PE32's resolved cursor ID (0..22) and
// native viewport edge-scroll direction. Renders cursors at native Qt DPI
// without 640x480 clamping or stretching, and owns no PE32 addresses or X11 state.
class NativeCursorPresenter final {
public:
    NativeCursorPresenter();

    // Load Windows .cur files from <directory> (e.g. <install>/Cursors).
    // Missing files retain clean Qt standard fallback cursors.
    int loadFromDirectory(const QString& directory);

    // Bounded Windows .cur byte decoder (1/4/8/24/32-bpp DIB + AND mask + hotspot).
    static std::optional<QCursor> decodeCurBytes(const std::vector<std::uint8_t>& bytes);

    // Map native edge-scroll direction (dx, dy in {-1, 0, +1}) to PE32 cursor ID (6..13).
    static std::uint32_t edgeScrollCursorId(int dx, int dy);

    QCursor cursorForId(std::uint32_t cursorId) const;
    bool hasLoadedAsset(std::uint32_t cursorId) const;

    // Resolve and apply the active cursor onto viewport. Returns the resolved
    // cursor ID if a native game cursor was applied, or std::nullopt if unset.
    std::optional<std::uint32_t> apply(QWidget& viewport,
                                       const std::optional<CursorShapeState>& state,
                                       std::pair<int,int> edgeScroll,
                                       bool active);
    void reset(QWidget& viewport);

    std::optional<std::uint32_t> appliedCursorId() const { return appliedId_; }

private:
    QHash<std::uint32_t, QCursor> cursors_;
    QSet<std::uint32_t> loadedAssets_;
    std::optional<std::uint32_t> appliedId_;
};
