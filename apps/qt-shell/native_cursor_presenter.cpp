#include "native_cursor_presenter.hpp"
#include <QDir>
#include <QFile>
#include <QImage>
#include <QPixmap>
#include <QWidget>
#include <algorithm>

namespace {
std::uint16_t readLe16(const std::uint8_t* p) {
    return std::uint16_t(p[0]) | (std::uint16_t(p[1]) << 8);
}
std::uint32_t readLe32(const std::uint8_t* p) {
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) |
           (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
}
} // namespace

NativeCursorPresenter::NativeCursorPresenter() {
    // Fallback Qt cursors matching CFG/cursors.cfg IDs 0..22.
    cursors_.insert(0u, QCursor(Qt::CrossCursor));      // attack
    cursors_.insert(1u, QCursor(Qt::OpenHandCursor));   // move
    cursors_.insert(2u, QCursor(Qt::PointingHandCursor)); // hover
    cursors_.insert(3u, QCursor(Qt::ForbiddenCursor));  // no line of fire
    cursors_.insert(4u, QCursor(Qt::PointingHandCursor)); // select creature
    cursors_.insert(5u, QCursor(Qt::CrossCursor));      // cast spell
    cursors_.insert(6u, QCursor(Qt::SizeVerCursor));    // scroll up
    cursors_.insert(7u, QCursor(Qt::SizeHorCursor));    // scroll right
    cursors_.insert(8u, QCursor(Qt::SizeVerCursor));    // scroll down
    cursors_.insert(9u, QCursor(Qt::SizeHorCursor));    // scroll left
    cursors_.insert(10u, QCursor(Qt::SizeFDiagCursor)); // scroll up-left
    cursors_.insert(11u, QCursor(Qt::SizeBDiagCursor)); // scroll up-right
    cursors_.insert(12u, QCursor(Qt::SizeBDiagCursor)); // scroll down-left
    cursors_.insert(13u, QCursor(Qt::SizeFDiagCursor)); // scroll down-right
    cursors_.insert(14u, QCursor(Qt::SizeAllCursor));   // drag box
    cursors_.insert(15u, QCursor(Qt::ForbiddenCursor)); // invalid target
    cursors_.insert(16u, QCursor(Qt::ArrowCursor));     // default
    cursors_.insert(17u, QCursor(Qt::OpenHandCursor));  // pickup object
    cursors_.insert(18u, QCursor(Qt::PointingHandCursor)); // open chest
    cursors_.insert(19u, QCursor(Qt::ForbiddenCursor)); // no mana
    cursors_.insert(20u, QCursor(Qt::ForbiddenCursor)); // out of range
    cursors_.insert(21u, QCursor(Qt::PointingHandCursor)); // guard creature
    cursors_.insert(MNM_CURSOR_ID_HIDDEN, QCursor(Qt::BlankCursor));
}

std::optional<QCursor> NativeCursorPresenter::decodeCurBytes(const std::vector<std::uint8_t>& bytes) {
    if (bytes.size() < 22 || bytes.size() > 256 * 1024)
        return std::nullopt;
    const std::uint16_t reserved = readLe16(bytes.data());
    const std::uint16_t type = readLe16(bytes.data() + 2);
    const std::uint16_t count = readLe16(bytes.data() + 4);
    if (reserved != 0 || (type != 2 && type != 1) || count == 0)
        return std::nullopt;

    const std::uint8_t* entry = bytes.data() + 6;
    const int entryWidth = entry[0] == 0 ? 256 : int(entry[0]);
    const int entryHeight = entry[1] == 0 ? 256 : int(entry[1]);
    const int hotX = type == 2 ? int(readLe16(entry + 4)) : 0;
    const int hotY = type == 2 ? int(readLe16(entry + 6)) : 0;
    const std::uint32_t imgSize = readLe32(entry + 8);
    const std::uint32_t imgOffset = readLe32(entry + 12);
    if (imgSize < 40 || imgOffset > bytes.size() || imgSize > bytes.size() - imgOffset)
        return std::nullopt;

    const std::uint8_t* dib = bytes.data() + imgOffset;
    const std::uint32_t hdrSize = readLe32(dib);
    if (hdrSize < 40 || hdrSize > imgSize)
        return std::nullopt;

    const std::int32_t dibW = static_cast<std::int32_t>(readLe32(dib + 4));
    const std::int32_t dibH = static_cast<std::int32_t>(readLe32(dib + 8));
    const std::uint16_t planes = readLe16(dib + 12);
    const std::uint16_t bpp = readLe16(dib + 14);
    const std::uint32_t compression = readLe32(dib + 16);
    const std::uint32_t clrUsed = readLe32(dib + 32);

    const int width = dibW > 0 ? dibW : entryWidth;
    const int height = dibH > 0 ? (dibH / 2 > 0 ? dibH / 2 : dibH) : entryHeight;
    if (planes != 1 || compression != 0 || width <= 0 || width > 128 || height <= 0 || height > 128)
        return std::nullopt;
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 24 && bpp != 32)
        return std::nullopt;

    const std::uint32_t paletteEntries = bpp <= 8 ? (clrUsed != 0 ? clrUsed : (1u << bpp)) : 0u;
    if (paletteEntries > 256)
        return std::nullopt;

    const std::size_t xorOffset = hdrSize + std::size_t(paletteEntries) * 4u;
    const std::size_t xorStride = ((std::size_t(width) * bpp + 31u) / 32u) * 4u;
    const std::size_t andStride = ((std::size_t(width) + 31u) / 32u) * 4u;
    const std::size_t andOffset = xorOffset + xorStride * std::size_t(height);
    if (xorOffset > imgSize || xorStride * std::size_t(height) > imgSize - xorOffset)
        return std::nullopt;
    const bool hasAndMask = andOffset + andStride * std::size_t(height) <= imgSize;

    const std::uint8_t* palette = dib + hdrSize;
    const std::uint8_t* xorData = dib + xorOffset;
    const std::uint8_t* andData = hasAndMask ? (dib + andOffset) : nullptr;

    QImage image(width, height, QImage::Format_ARGB32);
    image.fill(Qt::transparent);

    for (int row = 0; row < height; ++row) {
        const int srcRow = height - 1 - row;
        const std::uint8_t* xorRow = xorData + std::size_t(srcRow) * xorStride;
        const std::uint8_t* andRow = andData ? (andData + std::size_t(srcRow) * andStride) : nullptr;
        auto* dst = reinterpret_cast<QRgb*>(image.scanLine(row));
        for (int col = 0; col < width; ++col) {
            const bool masked = andRow ? ((andRow[col / 8] >> (7 - (col % 8))) & 1u) != 0u : false;
            if (bpp == 32) {
                const std::uint8_t b = xorRow[col * 4 + 0];
                const std::uint8_t g = xorRow[col * 4 + 1];
                const std::uint8_t r = xorRow[col * 4 + 2];
                const std::uint8_t a = xorRow[col * 4 + 3];
                dst[col] = (a == 0 && masked) ? qRgba(0, 0, 0, 0) : qRgba(r, g, b, a ? a : (masked ? 0 : 255));
            } else if (bpp == 24) {
                const std::uint8_t b = xorRow[col * 3 + 0];
                const std::uint8_t g = xorRow[col * 3 + 1];
                const std::uint8_t r = xorRow[col * 3 + 2];
                dst[col] = masked ? qRgba(0, 0, 0, 0) : qRgba(r, g, b, 255);
            } else {
                std::uint32_t index = 0;
                if (bpp == 8) index = xorRow[col];
                else if (bpp == 4) index = (col & 1) ? (xorRow[col / 2] & 0x0fu) : ((xorRow[col / 2] >> 4) & 0x0fu);
                else index = (xorRow[col / 8] >> (7 - (col % 8))) & 1u;
                if (masked || index >= paletteEntries) {
                    dst[col] = qRgba(0, 0, 0, 0);
                } else {
                    const std::uint8_t b = palette[index * 4 + 0];
                    const std::uint8_t g = palette[index * 4 + 1];
                    const std::uint8_t r = palette[index * 4 + 2];
                    dst[col] = qRgba(r, g, b, 255);
                }
            }
        }
    }

    return QCursor(QPixmap::fromImage(image), std::clamp(hotX, 0, width - 1), std::clamp(hotY, 0, height - 1));
}

int NativeCursorPresenter::loadFromDirectory(const QString& directory) {
    static constexpr std::pair<std::uint32_t, const char*> kMappings[] = {
        {0u, "attack.cur"},
        {1u, "move.cur"},
        {2u, "hover.cur"},
        {3u, "nofire.cur"},
        {4u, "select.cur"},
        {5u, "spell.cur"},
        {6u, "scrollup.cur"},
        {7u, "scrollright.cur"},
        {8u, "scrolldown.cur"},
        {9u, "scrollleft.cur"},
        {10u, "scrollUpLeft.cur"},
        {11u, "scrollupright.cur"},
        {12u, "scrolldwnleft.cur"},
        {13u, "scrolldwnright.cur"},
        {14u, "drag.cur"},
        {15u, "invtarget.cur"},
        {16u, "default.cur"},
        {17u, "object.cur"},
        {18u, "chest.cur"},
        {19u, "nomana.cur"},
        {20u, "invtarget.cur"},
        {21u, "hover.cur"},
    };
    const QDir dir(directory);
    if (!dir.exists())
        return 0;
    QHash<QString, QString> lowerFileMap;
    for (const QString& entryName : dir.entryList(QDir::Files))
        lowerFileMap.insert(entryName.toLower(), entryName);
    int loaded = 0;
    for (const auto& [id, name] : kMappings) {
        QString resolvedName = QString::fromLatin1(name);
        if (!dir.exists(resolvedName)) {
            const auto it = lowerFileMap.constFind(resolvedName.toLower());
            if (it == lowerFileMap.cend())
                continue;
            resolvedName = it.value();
        }
        QFile file(dir.filePath(resolvedName));
        if (!file.open(QIODevice::ReadOnly) || file.size() <= 0 || file.size() > 256 * 1024)
            continue;
        const QByteArray raw = file.readAll();
        std::vector<std::uint8_t> bytes(raw.begin(), raw.end());
        if (const auto cursor = decodeCurBytes(bytes)) {
            cursors_.insert(id, *cursor);
            loadedAssets_.insert(id);
            ++loaded;
        }
    }
    return loaded;
}

std::uint32_t NativeCursorPresenter::edgeScrollCursorId(int dx, int dy) {
    if (dx < 0 && dy < 0) return 10u;
    if (dx > 0 && dy < 0) return 11u;
    if (dx < 0 && dy > 0) return 12u;
    if (dx > 0 && dy > 0) return 13u;
    if (dy < 0) return 6u;
    if (dx > 0) return 7u;
    if (dy > 0) return 8u;
    if (dx < 0) return 9u;
    return MNM_CURSOR_ID_DEFAULT;
}

QCursor NativeCursorPresenter::cursorForId(std::uint32_t cursorId) const {
    return cursors_.value(cursorId, QCursor(Qt::ArrowCursor));
}

bool NativeCursorPresenter::hasLoadedAsset(std::uint32_t cursorId) const {
    return loadedAssets_.contains(cursorId);
}

std::optional<std::uint32_t> NativeCursorPresenter::apply(
    QWidget& viewport,
    const std::optional<CursorShapeState>& state,
    std::pair<int,int> edgeScroll,
    bool active) {
    if (!active) {
        reset(viewport);
        return std::nullopt;
    }
    std::optional<std::uint32_t> desired;
    if (edgeScroll.first != 0 || edgeScroll.second != 0) {
        desired = edgeScrollCursorId(edgeScroll.first, edgeScroll.second);
    } else if (state) {
        desired = state->hidden ? MNM_CURSOR_ID_HIDDEN : state->cursorId;
    }
    if (!desired) {
        reset(viewport);
        return std::nullopt;
    }
    if (appliedId_ != desired) {
        appliedId_ = desired;
        viewport.setCursor(cursorForId(*desired));
    }
    return appliedId_;
}

void NativeCursorPresenter::reset(QWidget& viewport) {
    if (appliedId_.has_value()) {
        appliedId_.reset();
        viewport.unsetCursor();
    }
}
