#include "menu_assets.hpp"
#include "asset_file.hpp"
#include "bmp.hpp"
#include "jpeg.hpp"
#include <array>
#include <stdexcept>

namespace mnm::ui {
Sections parse(const QByteArray& bytes) {
    Sections result;
    QString section;
    for (QString line : QString::fromLatin1(bytes).split('\n')) {
        line = line.section(';', 0, 0).trimmed();
        if (line.isEmpty()) continue;
        if (line.startsWith('[') && line.endsWith(']')) {
            section = line.mid(1, line.size() - 2).trimmed();
            continue;
        }
        const auto equal = line.indexOf('=');
        if (section.isEmpty() || equal < 1) throw std::runtime_error("Invalid menu configuration entry");
        const auto key = line.left(equal).trimmed();
        if (result[section].contains(key)) throw std::runtime_error("Duplicate menu configuration key");
        result[section][key] = line.mid(equal + 1).trimmed();
    }
    return result;
}
QRect rectangle(const QString& text) {
    const auto parts = text.split(',');
    if (parts.size() != 4) throw std::runtime_error("Invalid menu rectangle");
    std::array<int, 4> values{};
    for (int i = 0; i < 4; ++i) {
        bool ok = false;
        values[i] = parts[i].trimmed().toInt(&ok);
        if (!ok) throw std::runtime_error("Invalid menu rectangle coordinate");
    }
    const auto [left, top, right, bottom] = values;
    if (left < 0 || top < 0 || right > 800 || bottom > 600 || right <= left || bottom <= top)
        throw std::runtime_error("Menu rectangle outside 800x600 canvas");
    return {left, top, right - left, bottom - top};
}
QByteArray read(const mnm::assets::AssetStore& store, const QString& path, int limit) {
    auto opened = store.open(path.toStdString());
    if (auto* error = std::get_if<mnm::assets::Error>(&opened))
        throw std::runtime_error(path.toStdString() + ": " + error->detail);
    auto bytes = mnm::assets::readWhole(*std::get<std::unique_ptr<mnm::assets::AssetFile>>(opened), limit);
    if (auto* error = std::get_if<mnm::assets::Error>(&bytes))
        throw std::runtime_error(path.toStdString() + ": " + error->detail);
    const auto& data = std::get<std::vector<std::uint8_t>>(bytes);
    return {reinterpret_cast<const char*>(data.data()), qsizetype(data.size())};
}

namespace {
QImage imageFromFile(const mnm::assets::AssetStore& store, const QString& path, const QSize& size) {
    if (size.width()<=0 || size.height()<=0 || size.width()>1600 || size.height()>1200)
        throw std::runtime_error("Invalid menu image size limit");
    auto opened=store.open(path.toStdString());
    if (auto* error=std::get_if<mnm::assets::Error>(&opened)) throw std::runtime_error(path.toStdString()+": "+error->detail);
    auto& file=*std::get<std::unique_ptr<mnm::assets::AssetFile>>(opened);
    auto convert=[&](const auto& decoded) {
        if (int(decoded.width)!=size.width() || int(decoded.height)!=size.height())
            throw std::runtime_error("Invalid menu image dimensions: "+path.toStdString());
        // Copy before the owned decoder result goes out of scope. RGB rows need not be aligned.
        QImage image(decoded.rgb.data(),int(decoded.width),int(decoded.height),int(decoded.width)*3,QImage::Format_RGB888);
        auto owned=image.copy();
        if (owned.isNull()) throw std::runtime_error("Menu image allocation failed");
        return owned;
    };
    const auto extension=path.section('.',-1).toUpper();
    if (extension=="BMP") {
        mnm::assets::BmpLimits limits;limits.inputBytes=8*1024*1024;limits.width=size.width();limits.height=size.height();
        limits.pixels=std::uint64_t(size.width())*size.height();limits.decodedBytes=limits.pixels*3;
        const auto result=mnm::assets::loadBmp(file,limits);
        if (auto* error=std::get_if<mnm::assets::BmpError>(&result)) throw std::runtime_error(path.toStdString()+": "+error->detail);
        return convert(std::get<mnm::assets::BmpImage>(result));
    }
    if (extension=="JPG" || extension=="JPEG") {
        mnm::assets::JpegLimits limits;limits.inputBytes=8*1024*1024;limits.width=size.width();limits.height=size.height();
        limits.pixels=std::uint64_t(size.width())*size.height();limits.decodedBytes=limits.pixels*3;limits.codecImageBytes=limits.pixels*4;
        const auto result=mnm::assets::loadJpeg(file,limits);
        if (auto* error=std::get_if<mnm::assets::JpegError>(&result)) throw std::runtime_error(path.toStdString()+": "+error->detail);
        return convert(std::get<mnm::assets::JpegImage>(result));
    }
    throw std::runtime_error("Unsupported menu image format");
}
}
QImage loadMenuImage(const QString& root, const QString& path, const QSize& size) {
    auto created=mnm::assets::AssetStore::create(std::filesystem::path(root.toStdString()));
    if (auto* error=std::get_if<mnm::assets::Error>(&created)) throw std::runtime_error(error->detail);
    return imageFromFile(std::get<mnm::assets::AssetStore>(created),path,size);
}

Sections loadMenuLayout(const QString& root, const QString& directory, const QString& config) {
    auto created=mnm::assets::AssetStore::create(std::filesystem::path(root.toStdString()));
    if (auto* failure=std::get_if<mnm::assets::Error>(&created)) throw std::runtime_error(failure->detail);
    const auto& store=std::get<mnm::assets::AssetStore>(created);
    return parse(read(store,directory+"/"+config,65536));
}

MenuAssets loadMenuAssets(const QString& root, const QString& directory, const QString& config, const char* imageFormat, const QSize& imageSize, const QString& backgroundName, const QString& imageFileName) {
    auto created = mnm::assets::AssetStore::create(std::filesystem::path(root.toStdString()));
    if (auto* failure = std::get_if<mnm::assets::Error>(&created)) throw std::runtime_error(failure->detail);
    const auto& store = std::get<mnm::assets::AssetStore>(created);
    MenuAssets result;
    result.layout = parse(read(store, directory + "/" + config, 65536));
    result.strings = parse(read(store, "CFG/interface screens text.cfg", 1024 * 1024));
    QString fileName=imageFileName;
    if (fileName.isEmpty()) {
        auto name=backgroundName.isEmpty()?result.layout.value("GLOBALS").value("BackgroundFile"):backgroundName;
        if (name.startsWith('"') && name.endsWith('"')) name=name.mid(1,name.size()-2);
        if (name.isEmpty() || name.contains('/') || name.contains('\\') || name.contains(':'))
            throw std::runtime_error("Invalid menu background name");
        fileName=name+" 800-600."+QString::fromLatin1(imageFormat);
    }
    if (fileName=="." || fileName==".." || fileName.contains('/') || fileName.contains('\\') || fileName.contains(':'))
        throw std::runtime_error("Invalid menu background filename");
    if (fileName.section('.',-1).compare(QString::fromLatin1(imageFormat),Qt::CaseInsensitive)!=0)
        throw std::runtime_error("Menu image filename disagrees with format");
    result.background=imageFromFile(store,directory+"/800x600/"+fileName,imageSize);
    result.fonts=loadMenuFonts(root);
    return result;
}
QString textLabel(const Sections& strings, const QString& textId) {
    bool ok = false;
    const int id = textId.toInt(&ok);
    if (!ok || id < 0 || id > 999) throw std::runtime_error("Invalid menu text ID");
    const auto label = strings.value("STRINGS").value(QString("STR_%1").arg(id, 2, 10, QLatin1Char('0')));
    if (label.isEmpty() || label.size() > 256) throw std::runtime_error("Missing or oversized menu label");
    return label;
}
QRect menuContentRect(const QSize& size) {
    QSize canvas(800, 600);
    canvas.scale(size, Qt::KeepAspectRatio);
    return {(size.width() - canvas.width()) / 2, (size.height() - canvas.height()) / 2, canvas.width(), canvas.height()};
}
QString menuButtonStyle() {
    // Retail Chaos.exe beveled parchment button border (light top/left highlight,
    // dark bottom/right bevel) with readable sepia disabled ink on parchment.
    return "QPushButton { color: #1e0e04; background: transparent;"
           " border-top: 1px solid rgba(246, 234, 200, 175);"
           " border-left: 1px solid rgba(246, 234, 200, 175);"
           " border-bottom: 1px solid rgba(64, 42, 18, 175);"
           " border-right: 1px solid rgba(64, 42, 18, 175); }"
           "QPushButton:hover, QPushButton:focus { color: #fff5d6; background: rgba(48, 39, 25, 225);"
           " border: 1px solid #c8a45c; }"
           "QPushButton:pressed { color: #fff5d6; background: #51402a;"
           " border-top: 1px solid #2b1d10; border-left: 1px solid #2b1d10;"
           " border-bottom: 1px solid #d4b472; border-right: 1px solid #d4b472; }"
           "QPushButton:disabled { color: #4a3722;"
           " border-top: 1px solid rgba(236, 224, 192, 120);"
           " border-left: 1px solid rgba(236, 224, 192, 120);"
           " border-bottom: 1px solid rgba(64, 42, 18, 120);"
           " border-right: 1px solid rgba(64, 42, 18, 120); }";
}
QString menuSliderStyle() {
    // Retail Chaos.exe dark metallic beveled slider groove and orb handle.
    return "QSlider::groove:horizontal { height: 7px;"
           " background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #141210, stop:0.5 #3d3934, stop:1 #1b1815);"
           " border-top: 1px solid #0e0c0a; border-left: 1px solid #0e0c0a;"
           " border-bottom: 1px solid #b89f6d; border-right: 1px solid #b89f6d; border-radius: 2px; }"
           "QSlider::sub-page:horizontal { height: 7px;"
           " background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #2b2620, stop:0.5 #6b5d47, stop:1 #2e2820);"
           " border: 1px solid #1a1510; border-radius: 2px; }"
           "QSlider::handle:horizontal { width: 11px; height: 11px; margin: -3px 0;"
           " background: qradialgradient(cx:0.4, cy:0.35, radius:0.65, stop:0 #f0e6d0, stop:0.45 #8a7f6e, stop:1 #1e1a15);"
           " border: 1px solid #181410; border-radius: 5px; }"
           "QSlider::handle:horizontal:hover { border: 1px solid #ffe086; }"
           "QSlider::handle:horizontal:disabled { background: #5a5247; border: 1px solid #3a342c; }";
}
QString menuScrollBarStyle() {
    return "QScrollBar:vertical { background: rgba(62, 35, 19, 45); width: 12px; margin: 0; border-left: 1px solid #8a6b40; }"
           "QScrollBar::handle:vertical { background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #9d7d4b, stop:0.5 #76582f, stop:1 #523b1e);"
           " min-height: 18px; border: 1px solid #3e2313; border-radius: 2px; }"
           "QScrollBar::handle:vertical:hover { background: #a8854f; }"
           "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; background: none; }"
           "QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }"
           "QScrollBar:horizontal { background: rgba(62, 35, 19, 45); height: 12px; margin: 0; border-top: 1px solid #8a6b40; }"
           "QScrollBar::handle:horizontal { background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #9d7d4b, stop:0.5 #76582f, stop:1 #523b1e);"
           " min-width: 18px; border: 1px solid #3e2313; border-radius: 2px; }"
           "QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0px; background: none; }"
           "QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal { background: transparent; }";
}
}
