#include "live_hud_assets.hpp"
#include "../../assets/asset_file.hpp"
#include "../../assets/bmp.hpp"
#include "../../assets/sprite_loader.hpp"
#include <QByteArray>
#include <QPixmap>
#include <algorithm>
#include <filesystem>
#include <stdexcept>

namespace {

void populateStringHash(const mnm::assets::CfgStringTable& table,
                        QHash<std::uint32_t, QString>& out,
                        bool filterPlaceholders) {
    out.clear();
    for (const auto& [id, raw] : table.strings) {
        const QString value = QString::fromStdString(raw).trimmed();
        if (value.isEmpty()) continue;
        if (filterPlaceholders &&
            (value.compare(QStringLiteral("Unused"), Qt::CaseInsensitive) == 0 ||
             value.compare(QStringLiteral("NA"), Qt::CaseInsensitive) == 0)) {
            continue;
        }
        out.insert(id, value);
    }
}

void buildAnimatedCursorsFromBmp(const mnm::assets::AssetStore& store,
                                 const mnm::assets::CursorConfigCatalog& catalog,
                                 QHash<std::uint32_t, std::vector<QCursor>>& framesOut,
                                 QHash<std::uint32_t, int>& delaysOut) {
    framesOut.clear();
    delaysOut.clear();
    if (catalog.bitmapWidth <= 0 || catalog.bitmapHeight <= 0 || catalog.cursors.empty())
        return;

    auto opened = store.open("Bitmaps/cursors.bmp");
    if (!std::holds_alternative<std::unique_ptr<mnm::assets::AssetFile>>(opened))
        return;

    mnm::assets::BmpLimits limits;
    limits.inputBytes = 4 * 1024 * 1024;
    limits.width = std::uint32_t(catalog.bitmapWidth);
    limits.height = std::uint32_t(catalog.bitmapHeight);
    limits.pixels = std::uint64_t(catalog.bitmapWidth) * std::uint64_t(catalog.bitmapHeight);
    limits.decodedBytes = limits.pixels * 3u;

    auto decoded = mnm::assets::loadBmp(
        *std::get<std::unique_ptr<mnm::assets::AssetFile>>(opened), limits);
    if (!std::holds_alternative<mnm::assets::BmpImage>(decoded))
        return;

    const auto& bmp = std::get<mnm::assets::BmpImage>(decoded);
    if (int(bmp.width) != catalog.bitmapWidth || int(bmp.height) != catalog.bitmapHeight)
        return;

    // CFG/cursors.cfg sheet is a 10x7 grid of 40x40 tiles (400x280) with pure-blue (0,0,255) key.
    constexpr int kTile = 40;
    const int cols = int(bmp.width) / kTile;
    const int rows = int(bmp.height) / kTile;
    if (cols <= 0 || rows <= 0)
        return;
    const int totalCells = cols * rows;

    QHash<int, QImage> tileCache;
    auto sliceTile = [&](int frameIndex) -> QImage {
        if (frameIndex < 0 || frameIndex >= totalCells)
            return {};
        if (auto it = tileCache.constFind(frameIndex); it != tileCache.cend())
            return *it;
        const int col = frameIndex % cols;
        const int row = frameIndex / cols;
        const int ox = col * kTile;
        const int oy = row * kTile;
        QImage tile(kTile, kTile, QImage::Format_ARGB32);
        tile.fill(Qt::transparent);
        for (int y = 0; y < kTile; ++y) {
            auto* dst = reinterpret_cast<QRgb*>(tile.scanLine(y));
            const std::size_t rowOff = std::size_t(oy + y) * bmp.width * 3u;
            for (int x = 0; x < kTile; ++x) {
                const std::size_t off = rowOff + std::size_t(ox + x) * 3u;
                const std::uint8_t r = bmp.rgb[off + 0];
                const std::uint8_t g = bmp.rgb[off + 1];
                const std::uint8_t b = bmp.rgb[off + 2];
                if (r == 0u && g == 0u && b == 255u) {
                    dst[x] = qRgba(0, 0, 0, 0);
                } else {
                    dst[x] = qRgba(r, g, b, 255);
                }
            }
        }
        tileCache.insert(frameIndex, tile);
        return tile;
    };

    for (const auto& def : catalog.cursors) {
        if (def.frames.empty())
            continue;
        const int hotX = std::clamp(int(def.hotspot.x), 0, kTile - 1);
        const int hotY = std::clamp(int(def.hotspot.y), 0, kTile - 1);
        std::vector<QCursor> seq;
        seq.reserve(def.frames.size());
        for (const std::int32_t frameIdx : def.frames) {
            const QImage tile = sliceTile(frameIdx);
            if (!tile.isNull())
                seq.emplace_back(QPixmap::fromImage(tile), hotX, hotY);
        }
        if (!seq.empty()) {
            framesOut.insert(def.id, std::move(seq));
            delaysOut.insert(def.id, std::max(0, int(def.delay)));
        }
    }
}

bool loadIconAtlas(const mnm::assets::AssetStore& store, const std::string& relativePath,
                   QVector<QImage>& out, QString* error) {
    auto opened = store.open(relativePath);
    if (auto* err = std::get_if<mnm::assets::Error>(&opened)) {
        if (error) *error = QString::fromStdString(err->detail);
        return false;
    }
    mnm::assets::SpriteLimits limits;
    limits.inputBytes = 8 * 1024 * 1024;
    limits.frames = 512;
    limits.width = 128;
    limits.height = 128;
    limits.pixels = 2 * 1024 * 1024;
    limits.decodedBytes = 8 * 1024 * 1024;
    limits.scannedBytes = 8 * 1024 * 1024;

    auto result = mnm::assets::loadSprite(
        *std::get<std::unique_ptr<mnm::assets::AssetFile>>(opened), limits);
    if (auto* err = std::get_if<mnm::assets::SpriteError>(&result)) {
        if (error) *error = QString::fromStdString(err->detail);
        return false;
    }
    const auto& sprite = std::get<mnm::assets::Sprite>(result);
    out.clear();
    out.reserve(qsizetype(sprite.frames.size()));
    for (const auto& frame : sprite.frames) {
        if (frame.empty()) {
            out.push_back(QImage());
            continue;
        }
        QImage img(int(frame.width), int(frame.height), QImage::Format_ARGB32);
        if (img.isNull()) {
            out.push_back(QImage());
            continue;
        }
        for (unsigned y = 0; y < frame.height; ++y) {
            auto* row = reinterpret_cast<QRgb*>(img.scanLine(int(y)));
            for (unsigned x = 0; x < frame.width; ++x) {
                const std::size_t n = std::size_t(y) * frame.width + x;
                if (!frame.opaqueMask[n]) {
                    row[x] = 0;
                    continue;
                }
                if (sprite.storage == mnm::assets::SpriteStorage::rgb565) {
                    const auto word = std::get<std::vector<std::uint16_t>>(frame.pixels)[n];
                    const unsigned r = word >> 11;
                    const unsigned g = (word >> 5) & 63u;
                    const unsigned b = word & 31u;
                    row[x] = qRgb((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2));
                } else {
                    const auto idx = std::get<std::vector<std::uint8_t>>(frame.pixels)[n];
                    const auto rgb = sprite.palettes[*frame.paletteIndex][idx];
                    row[x] = qRgb(rgb.red, rgb.green, rgb.blue);
                }
            }
        }
        out.push_back(std::move(img));
    }
    return !out.isEmpty();
}

} // namespace

void LiveHudAssets::clear() {
    loaded_ = false;
    uiConfigBundle_.reset();
    cursorCatalog_.reset();
    tooltips_.clear();
    summaries_.clear();
    messages_.clear();
    defeatMessages_ = {};
    interfaceStrings_.clear();
    commonDialogStrings_.clear();
    wizardFaceStrings_.clear();
    magicItemNames_.clear();
    cursorFrames_.clear();
    cursorDelays_.clear();
    icons_.clear();
    creaturePortraits_.clear();
    wizardPortraits_.clear();
    scrollText_.reset();
    scrollBackdrop_ = {};
}

bool LiveHudAssets::load(const QString& gameRoot, QString* error) {
    clear();
    if (gameRoot.isEmpty()) {
        if (error) *error = QStringLiteral("Empty game asset root");
        return false;
    }
    auto created = mnm::assets::AssetStore::create(std::filesystem::path(gameRoot.toStdString()));
    if (auto* err = std::get_if<mnm::assets::Error>(&created)) {
        if (error) *error = QString::fromStdString(err->detail);
        return false;
    }
    const auto& store = std::get<mnm::assets::AssetStore>(created);

    QString tipErr, sumErr, iconErr, spotErr;
    bool gotTips = false;
    bool gotSums = false;

    if (auto bundleRes = mnm::assets::loadUiConfigBundle(store);
        std::holds_alternative<mnm::assets::UiConfigBundle>(bundleRes)) {
        uiConfigBundle_ = std::move(std::get<mnm::assets::UiConfigBundle>(bundleRes));
        cursorCatalog_ = uiConfigBundle_->cursors;
        populateStringHash(uiConfigBundle_->battleTooltips, tooltips_, true);
        populateStringHash(uiConfigBundle_->spellSummaries, summaries_, true);
        populateStringHash(uiConfigBundle_->messages, messages_, true);
        defeatMessages_ = uiConfigBundle_->battleDefeatMessages;
        populateStringHash(uiConfigBundle_->interfaceScreensText, interfaceStrings_, false);
        populateStringHash(uiConfigBundle_->commonDialogText, commonDialogStrings_, false);
        populateStringHash(uiConfigBundle_->wizardFace, wizardFaceStrings_, true);
        populateStringHash(uiConfigBundle_->magicItems, magicItemNames_, true);
        gotTips = !tooltips_.isEmpty();
        gotSums = !summaries_.isEmpty();
    } else {
        // Partial / synthetic asset root fallback: load whichever individual CFGs exist.
        if (auto res = mnm::assets::loadCfgStringTable(store, "CFG/battletooltip.cfg");
            std::holds_alternative<mnm::assets::CfgStringTable>(res)) {
            populateStringHash(std::get<mnm::assets::CfgStringTable>(res), tooltips_, true);
            gotTips = true;
        } else {
            tipErr = QString::fromStdString(std::get<mnm::assets::UiConfigError>(res).detail);
        }
        if (auto res = mnm::assets::loadCfgStringTable(store, "CFG/Spell Summaries.cfg");
            std::holds_alternative<mnm::assets::CfgStringTable>(res)) {
            populateStringHash(std::get<mnm::assets::CfgStringTable>(res), summaries_, true);
            gotSums = true;
        } else {
            sumErr = QString::fromStdString(std::get<mnm::assets::UiConfigError>(res).detail);
        }
        if (auto res = mnm::assets::loadCfgStringTable(store, "CFG/messages.cfg");
            std::holds_alternative<mnm::assets::CfgStringTable>(res)) {
            populateStringHash(std::get<mnm::assets::CfgStringTable>(res), messages_, true);
        }
        if (auto res = mnm::assets::loadCfgStringTable(store, "CFG/battle defeat messages.cfg");
            std::holds_alternative<mnm::assets::CfgStringTable>(res)) {
            defeatMessages_ = std::get<mnm::assets::CfgStringTable>(res);
        }
        if (auto res = mnm::assets::loadCfgStringTable(store, "CFG/interface screens text.cfg");
            std::holds_alternative<mnm::assets::CfgStringTable>(res)) {
            populateStringHash(std::get<mnm::assets::CfgStringTable>(res), interfaceStrings_, false);
        }
        if (auto res = mnm::assets::loadCfgStringTable(store, "CFG/common dialog text.cfg");
            std::holds_alternative<mnm::assets::CfgStringTable>(res)) {
            populateStringHash(std::get<mnm::assets::CfgStringTable>(res), commonDialogStrings_, false);
        }
        if (auto res = mnm::assets::loadCfgStringTable(store, "CFG/wizardface.cfg");
            std::holds_alternative<mnm::assets::CfgStringTable>(res)) {
            populateStringHash(std::get<mnm::assets::CfgStringTable>(res), wizardFaceStrings_, true);
        }
        if (auto res = mnm::assets::loadCfgStringTable(store, "CFG/mitt.cfg");
            std::holds_alternative<mnm::assets::CfgStringTable>(res)) {
            populateStringHash(std::get<mnm::assets::CfgStringTable>(res), magicItemNames_, true);
        }
        if (auto res = mnm::assets::loadCursorConfigCatalog(store);
            std::holds_alternative<mnm::assets::CursorConfigCatalog>(res)) {
            cursorCatalog_ = std::get<mnm::assets::CursorConfigCatalog>(res);
        }
    }

    if (cursorCatalog_) {
        buildAnimatedCursorsFromBmp(store, *cursorCatalog_, cursorFrames_, cursorDelays_);
    }

    const bool gotIcons = loadIconAtlas(store, "Sprites/SplIcons.spr", icons_, &iconErr);
    QVector<QImage> spotFrames;
    if (loadIconAtlas(store, "Sprites/spotIcons.spr", spotFrames, &spotErr)) {
        const int portraitFrames = std::min<int>(24, int(spotFrames.size()));
        creaturePortraits_.reserve(portraitFrames);
        for (int i = 0; i < portraitFrames; ++i) {
            creaturePortraits_.push_back(spotFrames[i]);
        }
    }
    auto chromaKeyWizardFace = [](QImage src) -> QImage {
        if (src.isNull()) return src;
        QImage img = src.convertToFormat(QImage::Format_ARGB32);
        const int w = img.width();
        const int h = img.height();
        auto isBlueKey = [](QRgb px) {
            const int r = qRed(px), g = qGreen(px), b = qBlue(px);
            return b >= 140 && b > r + 65 && b > g + 65;
        };
        std::vector<std::uint8_t> visited(std::size_t(w) * std::size_t(h), 0u);
        std::vector<QPoint> stack;
        stack.reserve(std::size_t(w + h) * 2u);
        auto tryPush = [&](int x, int y) {
            if (x < 0 || y < 0 || x >= w || y >= h) return;
            const std::size_t idx = std::size_t(y) * std::size_t(w) + std::size_t(x);
            if (visited[idx]) return;
            if (isBlueKey(img.pixel(x, y))) {
                visited[idx] = 1u;
                stack.emplace_back(x, y);
            }
        };
        for (int x = 0; x < w; ++x) { tryPush(x, 0); tryPush(x, h - 1); }
        for (int y = 0; y < h; ++y) { tryPush(0, y); tryPush(w - 1, y); }
        while (!stack.empty()) {
            const QPoint pt = stack.back();
            stack.pop_back();
            img.setPixel(pt, qRgba(0, 0, 0, 0));
            tryPush(pt.x() - 1, pt.y());
            tryPush(pt.x() + 1, pt.y());
            tryPush(pt.x(), pt.y() - 1);
            tryPush(pt.x(), pt.y() + 1);
        }
        int minX = w, minY = h, maxX = -1, maxY = -1;
        for (int y = 0; y < h; ++y) {
            const QRgb* row = reinterpret_cast<const QRgb*>(img.constScanLine(y));
            for (int x = 0; x < w; ++x) {
                if (qAlpha(row[x]) > 16) {
                    minX = std::min(minX, x);
                    minY = std::min(minY, y);
                    maxX = std::max(maxX, x);
                    maxY = std::max(maxY, y);
                }
            }
        }
        if (maxX >= minX && maxY >= minY) {
            const int pad = 4;
            const QRect crop(std::max(0, minX - pad), std::max(0, minY - pad),
                             std::min(w, maxX + pad + 1) - std::max(0, minX - pad),
                             std::min(h, maxY + pad + 1) - std::max(0, minY - pad));
            img = img.copy(crop);
        }
        return img;
    };
    for (int i = 0; i < 3; ++i) {
        const std::string rel = "Interface/CharacterScreen/800x600/WizardFace" + std::to_string(i) + ".JPG";
        auto opened = store.open(rel);
        if (auto* file = std::get_if<std::unique_ptr<mnm::assets::AssetFile>>(&opened)) {
            auto bytes = mnm::assets::readWhole(**file, 2 * 1024 * 1024);
            if (const auto* data = std::get_if<std::vector<std::uint8_t>>(&bytes)) {
                QImage img = chromaKeyWizardFace(QImage::fromData(data->data(), int(data->size())));
                if (!img.isNull()) wizardPortraits_.push_back(std::move(img));
            }
        }
    }

    // Load Text/scrolls.txt and Bitmaps/Scroll.BMP for ScrollViewer::OpenScroll (0x004db080).
    if (auto opened = store.open("Text/scrolls.txt");
        std::holds_alternative<std::unique_ptr<mnm::assets::AssetFile>>(opened)) {
        auto decoded = mnm::assets::loadScrollText(
            *std::get<std::unique_ptr<mnm::assets::AssetFile>>(opened));
        if (auto* parsed = std::get_if<mnm::assets::ScrollText>(&decoded)) {
            scrollText_ = std::move(*parsed);
        }
    }
    if (auto opened = store.open("Bitmaps/Scroll.BMP");
        std::holds_alternative<std::unique_ptr<mnm::assets::AssetFile>>(opened)) {
        mnm::assets::BmpLimits limits;
        limits.inputBytes = 4 * 1024 * 1024;
        limits.width = 1024;
        limits.height = 1024;
        limits.pixels = 1024u * 1024u;
        limits.decodedBytes = limits.pixels * 3u;
        auto decoded = mnm::assets::loadBmp(
            *std::get<std::unique_ptr<mnm::assets::AssetFile>>(opened), limits);
        if (const auto* bmp = std::get_if<mnm::assets::BmpImage>(&decoded)) {
            QImage img(int(bmp->width), int(bmp->height), QImage::Format_ARGB32);
            img.fill(Qt::transparent);
            for (std::uint32_t y = 0; y < bmp->height; ++y) {
                auto* dst = reinterpret_cast<QRgb*>(img.scanLine(int(y)));
                const std::size_t rowOff = std::size_t(y) * bmp->width * 3u;
                for (std::uint32_t x = 0; x < bmp->width; ++x) {
                    const std::size_t off = rowOff + std::size_t(x) * 3u;
                    const std::uint8_t r = bmp->rgb[off + 0];
                    const std::uint8_t g = bmp->rgb[off + 1];
                    const std::uint8_t b = bmp->rgb[off + 2];
                    // Retail Bitmaps/Scroll.BMP uses pure yellow (255,255,0) chroma key
                    // around the curled parchment edges; also honor pure blue (0,0,255)
                    // for synthetic fixtures.
                    if ((r >= 250u && g >= 250u && b <= 5u) ||
                        (r == 0u && g == 0u && b == 255u)) {
                        dst[x] = qRgba(0, 0, 0, 0);
                    } else {
                        dst[x] = qRgba(r, g, b, 255);
                    }
                }
            }
            scrollBackdrop_ = std::move(img);
        }
    }

    loaded_ = uiConfigBundle_.has_value() || gotTips || gotSums || gotIcons ||
              !creaturePortraits_.isEmpty() || !wizardPortraits_.isEmpty() ||
              scrollText_.has_value();
    if (!loaded_ && error) {
        *error = !iconErr.isEmpty() ? iconErr : (!tipErr.isEmpty() ? tipErr : sumErr);
    }
    return loaded_;
}

QString LiveHudAssets::tooltipName(std::uint32_t tooltipId) const {
    return tooltips_.value(tooltipId);
}

QString LiveHudAssets::spellSummary(std::uint32_t spellId) const {
    return summaries_.value(spellId);
}

QString LiveHudAssets::messageText(std::uint32_t messageId) const {
    return messages_.value(messageId);
}

QString LiveHudAssets::battleDefeatMessage(std::uint32_t defeatId, const QString& wizardName) const {
    const std::string formatted = mnm::assets::formatBattleDefeatMessage(
        defeatMessages_, defeatId, wizardName.toStdString());
    return QString::fromStdString(formatted);
}

QString LiveHudAssets::interfaceText(std::uint32_t stringId) const {
    return interfaceStrings_.value(stringId);
}

QString LiveHudAssets::commonDialogText(std::uint32_t stringId) const {
    return commonDialogStrings_.value(stringId);
}

QString LiveHudAssets::wizardFaceLabel(std::uint32_t stringId) const {
    return wizardFaceStrings_.value(stringId);
}

QString LiveHudAssets::magicItemName(std::uint32_t itemId) const {
    return magicItemNames_.value(itemId);
}

std::vector<QCursor> LiveHudAssets::cursorFrames(std::uint32_t cursorId) const {
    return cursorFrames_.value(cursorId);
}

int LiveHudAssets::cursorDelayTicks(std::uint32_t cursorId) const {
    return cursorDelays_.value(cursorId, 0);
}

QImage LiveHudAssets::icon(std::uint32_t iconFrame) const {
    if (iconFrame < std::uint32_t(icons_.size())) {
        return icons_[qsizetype(iconFrame)];
    }
    return {};
}

QImage LiveHudAssets::wizardPortrait(std::uint32_t owner) const {
    if (!wizardPortraits_.isEmpty()) {
        return wizardPortraits_[qsizetype(owner % std::uint32_t(wizardPortraits_.size()))];
    }
    if (!creaturePortraits_.isEmpty()) {
        return creaturePortraits_[0];
    }
    return {};
}

QImage LiveHudAssets::creaturePortrait(std::uint32_t creatureType, std::uint32_t owner) const {
    if (creatureType == 0u || creatureType >= 24u) {
        return wizardPortrait(owner);
    }
    if (creatureType < std::uint32_t(creaturePortraits_.size()) && !creaturePortraits_[qsizetype(creatureType)].isNull()) {
        return creaturePortraits_[qsizetype(creatureType)];
    }
    return {};
}

mnm::assets::Pe32ResolvedScroll LiveHudAssets::resolveScroll(std::uint32_t scrollId) const {
    if (!scrollText_) {
        return mnm::assets::Pe32ResolvedScroll{
            scrollId, false, mnm::assets::kPe32DefaultScrollHeading,
            mnm::assets::kPe32DefaultScrollBody};
    }
    return mnm::assets::resolvePe32ScrollText(*scrollText_, scrollId);
}

mnm::hud::SpellAlignment LiveHudAssets::spellAlignment(std::uint32_t spellId) {
    using mnm::hud::SpellAlignment;
    switch (spellId) {
    // Law creatures & spells
    case 1: case 2: case 3: case 4: case 5: case 6: case 7: case 20:
    case 41: case 43: case 60: case 69: case 70: case 74: case 78:
    case 80: case 81: case 83: case 84: case 85: case 86:
        return SpellAlignment::law;
    // Chaos creatures & spells
    case 8: case 9: case 10: case 11: case 12: case 13: case 14: case 23:
    case 33: case 34: case 38: case 42: case 46: case 50: case 52: case 54:
    case 58: case 62: case 65: case 68: case 71: case 72: case 76:
    case 79: case 87: case 88: case 89: case 91:
        return SpellAlignment::chaos;
    default:
        return SpellAlignment::neutral;
    }
}
