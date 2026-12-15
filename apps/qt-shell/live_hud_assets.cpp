#include "live_hud_assets.hpp"
#include "../../assets/asset_file.hpp"
#include "../../assets/sprite_loader.hpp"
#include <QByteArray>
#include <QRegularExpression>
#include <filesystem>
#include <stdexcept>

namespace {

bool readStringsSection(const mnm::assets::AssetStore& store, const std::string& relativePath,
                        QHash<std::uint32_t, QString>& out, QString* error) {
    auto opened = store.open(relativePath);
    if (auto* err = std::get_if<mnm::assets::Error>(&opened)) {
        if (error) *error = QString::fromStdString(err->detail);
        return false;
    }
    auto bytes = mnm::assets::readWhole(*std::get<std::unique_ptr<mnm::assets::AssetFile>>(opened),
                                        256 * 1024);
    if (auto* err = std::get_if<mnm::assets::Error>(&bytes)) {
        if (error) *error = QString::fromStdString(err->detail);
        return false;
    }
    const auto& data = std::get<std::vector<std::uint8_t>>(bytes);
    const QString text = QString::fromLatin1(reinterpret_cast<const char*>(data.data()),
                                             qsizetype(data.size()));
    const QRegularExpression keyRx(QStringLiteral("^STR_([0-9]+)$"),
                                   QRegularExpression::CaseInsensitiveOption);
    bool inStrings = false;
    for (const QString& rawLine : text.split(QLatin1Char('\n'))) {
        const QString line = rawLine.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char(';'))) continue;
        if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']'))) {
            inStrings = line.mid(1, line.size() - 2).trimmed().compare(
                            QStringLiteral("STRINGS"), Qt::CaseInsensitive) == 0;
            continue;
        }
        if (!inStrings) continue;
        const int eq = line.indexOf(QLatin1Char('='));
        if (eq <= 0) continue;
        const QString key = line.left(eq).trimmed();
        const auto match = keyRx.match(key);
        if (!match.hasMatch()) continue;
        bool ok = false;
        const std::uint32_t index = match.captured(1).toUInt(&ok);
        if (!ok) continue;
        const QString value = line.mid(eq + 1).trimmed();
        if (!value.isEmpty() && value.compare(QStringLiteral("Unused"), Qt::CaseInsensitive) != 0 &&
            value.compare(QStringLiteral("NA"), Qt::CaseInsensitive) != 0) {
            out.insert(index, value);
        }
    }
    return true;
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
    tooltips_.clear();
    summaries_.clear();
    icons_.clear();
    creaturePortraits_.clear();
    wizardPortraits_.clear();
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
    const bool gotTips = readStringsSection(store, "CFG/battletooltip.cfg", tooltips_, &tipErr);
    const bool gotSums = readStringsSection(store, "CFG/Spell Summaries.cfg", summaries_, &sumErr);
    const bool gotIcons = loadIconAtlas(store, "Sprites/SplIcons.spr", icons_, &iconErr);
    QVector<QImage> spotFrames;
    if (loadIconAtlas(store, "Sprites/spotIcons.spr", spotFrames, &spotErr)) {
        const int portraitFrames = std::min<int>(24, int(spotFrames.size()));
        creaturePortraits_.reserve(portraitFrames);
        for (int i = 0; i < portraitFrames; ++i) {
            creaturePortraits_.push_back(spotFrames[i]);
        }
    }
    for (int i = 0; i < 3; ++i) {
        const std::string rel = "Interface/CharacterScreen/800x600/WizardFace" + std::to_string(i) + ".JPG";
        auto opened = store.open(rel);
        if (auto* file = std::get_if<std::unique_ptr<mnm::assets::AssetFile>>(&opened)) {
            auto bytes = mnm::assets::readWhole(**file, 2 * 1024 * 1024);
            if (const auto* data = std::get_if<std::vector<std::uint8_t>>(&bytes)) {
                QImage img = QImage::fromData(data->data(), int(data->size()));
                if (!img.isNull()) wizardPortraits_.push_back(std::move(img));
            }
        }
    }

    loaded_ = gotTips || gotSums || gotIcons || !creaturePortraits_.isEmpty() || !wizardPortraits_.isEmpty();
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
