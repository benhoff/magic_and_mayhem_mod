#include "native_dialogue_card.hpp"
#include "../../assets/asset_file.hpp"
#include "../../assets/ui_config_catalog.hpp"
#include "menu_assets.hpp"
#include "menu_fonts.hpp"
#include "native_viewport_projection.hpp"
#include <QBitmap>
#include <QColor>
#include <QFontMetrics>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QRegion>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <stdexcept>

namespace {
// Speechbox JPEGs use pure blue (0,0,255) chroma key for curved scroll edges.
QImage stripBlueChromaKey(const QImage& src) {
    if (src.isNull()) return {};
    QImage img = src.convertToFormat(QImage::Format_ARGB32);
    for (int y = 0; y < img.height(); ++y) {
        auto* row = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < img.width(); ++x) {
            const int r = qRed(row[x]);
            const int g = qGreen(row[x]);
            const int b = qBlue(row[x]);
            if (b >= 140 && b > r + 45 && b > g + 45) {
                row[x] = qRgba(0, 0, 0, 0);
            } else if (b >= 110 && b > r + 30 && b > g + 30) {
                // Soft anti-aliased edge transition on JPEG blue fringe.
                const int diff = b - std::max(r, g);
                const int alpha = std::clamp(255 - (diff - 30) * 16, 0, 255);
                row[x] = qRgba(r, g, std::min(b, std::max(r, g) + 12), alpha);
            }
        }
    }
    return img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

QString compactButtonStyle() {
    return QStringLiteral(
        "QPushButton { background: qlineargradient(x1:0,y1:0,x2:0,y2:1, stop:0 #60452c, stop:1 #302219);"
        " color: #f7e3b1; border: 1.5px solid #bd9954; border-radius: 3px; padding: 2px 8px; font-weight: 600; }"
        "QPushButton:hover { background: qlineargradient(x1:0,y1:0,x2:0,y2:1, stop:0 #765334, stop:1 #3b281b); }"
        "QPushButton:pressed { background: #2c1e15; }");
}
} // namespace

NativeDialogueCardWidget::NativeDialogueCardWidget(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("nativeDialogueCard"));
    setAttribute(Qt::WA_TranslucentBackground, true);
    setFocusPolicy(Qt::NoFocus);
    setMouseTracking(true);

    continueButton_ = new QPushButton(QStringLiteral("Continue"), this);
    continueButton_->setObjectName(QStringLiteral("nativeDialogueContinue"));
    continueButton_->setFocusPolicy(Qt::NoFocus);
    continueButton_->setCursor(Qt::PointingHandCursor);
    continueButton_->setToolTip(QStringLiteral("Advance dialogue (Enter / Click)"));
    continueButton_->setStyleSheet(compactButtonStyle());
    connect(continueButton_, &QPushButton::clicked, this, [this] {
        if (active_) Q_EMIT advanceRequested(current_.eventId);
    });

    skipButton_ = new QPushButton(QStringLiteral("Skip"), this);
    skipButton_->setObjectName(QStringLiteral("nativeDialogueSkip"));
    skipButton_->setFocusPolicy(Qt::NoFocus);
    skipButton_->setCursor(Qt::PointingHandCursor);
    skipButton_->setToolTip(QStringLiteral("Skip this conversation (F12)"));
    skipButton_->setStyleSheet(compactButtonStyle());
    connect(skipButton_, &QPushButton::clicked, this, [this] {
        if (active_) Q_EMIT skipRequested();
    });

    hide();
}

bool NativeDialogueCardWidget::loadAssets(const QString& installationRoot, QString* error) {
    if (error) error->clear();
    styles_.clear();
    backgroundCache_.clear();
    parchmentSpanCache_.clear();
    portraitCache_.clear();
    assetsRoot_ = installationRoot;
    assetsLoaded_ = false;
    try {
        auto storeResult = mnm::assets::AssetStore::create(
            std::filesystem::path(installationRoot.toStdString()));
        if (auto* err = std::get_if<mnm::assets::Error>(&storeResult)) {
            if (error) *error = QString::fromStdString(err->detail);
            return false;
        }
        const auto& store = std::get<mnm::assets::AssetStore>(storeResult);

        auto catalogResult = mnm::assets::loadSpeechBoxCatalog(store);
        if (auto* err = std::get_if<mnm::assets::UiConfigError>(&catalogResult)) {
            if (error) *error = QString::fromStdString(err->detail);
            return false;
        }
        const auto& catalog = std::get<mnm::assets::SpeechBoxCatalog>(catalogResult);
        styles_.reserve(catalog.boxes.size());
        for (const auto& box : catalog.boxes) {
            BoxStyle s;
            s.id = int(box.id);
            s.heading = QRect(box.heading.left, box.heading.top,
                              std::max(0, box.heading.right - box.heading.left),
                              std::max(0, box.heading.bottom - box.heading.top));
            s.body = QRect(box.body.left, box.body.top,
                           std::max(0, box.body.right - box.body.left),
                           std::max(0, box.body.bottom - box.body.top));
            s.picturePos = QPoint(box.picturePos.x, box.picturePos.y);
            s.boxPos = QPoint(box.boxPos.x, box.boxPos.y);
            s.size800 = QSize(box.size800.width, box.size800.height);
            s.size640 = QSize(box.size640.width, box.size640.height);
            if (box.hotSpot) {
                s.hotSpot = QPoint(box.hotSpot->x, box.hotSpot->y);
            }
            s.strLen = box.strLen;
            if (box.titleStrLen) {
                s.titleStrLen = int(*box.titleStrLen);
            }
            styles_.push_back(s);
        }

        if (auto iface = mnm::assets::loadCfgStringTable(store, "CFG/interface screens text.cfg");
            std::holds_alternative<mnm::assets::CfgStringTable>(iface)) {
            const auto& strings = std::get<mnm::assets::CfgStringTable>(iface);
            if (const auto* cont = strings.find(68u); cont && !cont->empty() && continueButton_) {
                continueButton_->setText(QString::fromStdString(*cont));
            }
        }

        mnm::ui::installMenuFonts(this, mnm::ui::loadMenuFonts(installationRoot));
        assetsLoaded_ = !styles_.empty();
        return assetsLoaded_;
    } catch (const std::exception& e) {
        if (error) *error = QString::fromUtf8(e.what());
        styles_.clear();
        assetsLoaded_ = false;
        return false;
    }
}

QPoint NativeDialogueCardWidget::speechBoxPos(int styleId) const {
    for (const auto& s : styles_) {
        if (s.id == styleId) return s.boxPos;
    }
    return {};
}

QRect NativeDialogueCardWidget::speechBoxDefaultPanel(int styleId) const {
    for (const auto& s : styles_) {
        if (s.id == styleId && s.size800.width() > 0 && s.size800.height() > 0) {
            const int w = s.size800.width();
            const int h = s.size800.height();
            const int x = (s.boxPos.x() > 0) ? s.boxPos.x() : std::max(16, (800 - w) / 2);
            const int y = (s.boxPos.y() > 0) ? s.boxPos.y() : 32;
            return QRect(x, y, w, h);
        }
    }
    return QRect(184, 34, 432, 168);
}

int NativeDialogueCardWidget::speechBoxStrLen(int styleId) const {
    for (const auto& s : styles_) {
        if (s.id == styleId) return s.strLen;
    }
    return 0;
}

NativeDialogueCardWidget::DynamicPlacement NativeDialogueCardWidget::selectDynamicSpeechBox(
    const QRect& viewportRect,
    const QPoint& speakerPos,
    int headingLen,
    int bodyLen) const {
    DynamicPlacement out;
    out.styleId = 3;
    out.panel = speechBoxDefaultPanel(3);
    out.anchoredToSpeaker = false;
    if (styles_.empty() || !viewportRect.isValid() || viewportRect.isEmpty())
        return out;

    // Exact Chaos.exe 0x005736e0:
    // Preferred box center is horizontal midpoint and upper quarter of the viewport,
    // leaving the lower area clear for the speaker and bottom HUD bar.
    const int vpLeft = viewportRect.left();
    const int vpTop = viewportRect.top();
    const int vpRight = viewportRect.left() + viewportRect.width();
    const int vpBottom = viewportRect.top() + viewportRect.height();
    const int prefX = vpLeft + viewportRect.width() / 2;
    const int prefY = vpTop + viewportRect.height() / 4;

    auto search = [&](bool allowBoundaryTouch) -> std::optional<DynamicPlacement> {
        int bestStrLen = std::numeric_limits<int>::max();
        int bestDist = std::numeric_limits<int>::max();
        const BoxStyle* bestStyle = nullptr;
        QRect bestRect;

        for (const auto& s : styles_) {
            if (!s.hotSpot.has_value())
                continue;
            if (s.size800.width() <= 0 || s.size800.height() <= 0)
                continue;
            if (s.titleStrLen.has_value() && *s.titleStrLen < headingLen)
                continue;
            if (s.strLen < bodyLen || s.strLen > bestStrLen)
                continue;

            const int left = speakerPos.x() - s.hotSpot->x();
            const int top = speakerPos.y() - s.hotSpot->y();
            const int right = left + s.size800.width();
            const int bottom = top + s.size800.height();

            const bool fits = allowBoundaryTouch
                                  ? (left >= vpLeft && top >= vpTop && right <= vpRight && bottom <= vpBottom)
                                  : (left > vpLeft && top > vpTop && right < vpRight && bottom < vpBottom);
            if (!fits)
                continue;

            const int cx = left + (right - left) / 2;
            const int cy = top + (bottom - top) / 2;
            const int dist = std::abs(cx - prefX) + std::abs(cy - prefY);
            if (s.strLen < bestStrLen || dist < bestDist) {
                bestStrLen = s.strLen;
                bestDist = dist;
                bestStyle = &s;
                bestRect = QRect(left, top, s.size800.width(), s.size800.height());
            }
        }
        if (!bestStyle)
            return std::nullopt;
        DynamicPlacement found;
        found.styleId = bestStyle->id;
        found.panel = bestRect;
        found.anchoredToSpeaker = true;
        return found;
    };

    if (auto strict = search(false))
        return *strict;
    if (auto loose = search(true))
        return *loose;
    return out;
}

const NativeDialogueCardWidget::BoxStyle* NativeDialogueCardWidget::matchStyle(const HudDialogueCardSnapshot& card) const {
    if (card.style >= 1u && card.style <= 33u) {
        for (const auto& s : styles_) {
            if (s.id == int(card.style)) return &s;
        }
    }
    const bool is640 = card.canvas.width() == 640;
    for (const auto& s : styles_) {
        const QSize target = is640 ? s.size640 : s.size800;
        if (target == card.panel.size()) return &s;
    }
    return nullptr;
}

QImage NativeDialogueCardWidget::backgroundForStyle(int id) {
    if (id < 1 || id > 33 || !assetsLoaded_) return {};
    if (auto it = backgroundCache_.constFind(id); it != backgroundCache_.cend()) return *it;
    QImage out;
    try {
        QSize expected;
        for (const auto& s : styles_) {
            if (s.id == id) { expected = s.size800; break; }
        }
        const QString rel = QStringLiteral("SpeechBox/800x600/Speech800x600-%1.JPG").arg(id);
        out = stripBlueChromaKey(mnm::ui::loadMenuImage(assetsRoot_, rel, expected));
    } catch (...) {
        out = QImage{};
    }
    backgroundCache_.insert(id, out);
    if (!out.isNull() && out.width() > 0 && out.height() > 0) {
        const int threshold = std::max(1, (out.width() * 40) / 100);
        int topRow = 0;
        int bottomRow = out.height() - 1;
        bool foundTop = false;
        for (int y = 0; y < out.height(); ++y) {
            const auto* row = reinterpret_cast<const QRgb*>(out.constScanLine(y));
            int opaque = 0;
            for (int x = 0; x < out.width(); ++x) {
                if (qAlpha(row[x]) > 128) ++opaque;
            }
            if (opaque >= threshold) {
                if (!foundTop) {
                    topRow = y;
                    foundTop = true;
                }
                bottomRow = y;
            }
        }
        parchmentSpanCache_.insert(id, {topRow, bottomRow});
    }
    return out;
}

std::pair<int, int> NativeDialogueCardWidget::parchmentBodyVerticalSpan(int id) {
    if (auto it = parchmentSpanCache_.constFind(id); it != parchmentSpanCache_.cend())
        return *it;
    const QImage bg = backgroundForStyle(id);
    if (auto it = parchmentSpanCache_.constFind(id); it != parchmentSpanCache_.cend())
        return *it;
    if (bg.isNull())
        return {0, std::max(0, height() - 1)};
    return {0, bg.height() - 1};
}

QImage NativeDialogueCardWidget::portraitForName(const QString& name) {
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty() || !assetsLoaded_) return {};
    const QString key = trimmed.toLower();
    if (auto it = portraitCache_.constFind(key); it != portraitCache_.cend()) return *it;
    QImage out;
    try {
        const QString rel = QStringLiteral("Portraits/800x600/%1 800x600.JPG").arg(trimmed);
        out = stripBlueChromaKey(mnm::ui::loadMenuImage(assetsRoot_, rel, QSize(80, 100)));
    } catch (...) {
        out = QImage{};
    }
    portraitCache_.insert(key, out);
    return out;
}

void NativeDialogueCardWidget::clearCard() {
    if (!active_ && !isVisible()) return;
    active_ = false;
    current_ = {};
    matchedStyleId_ = 0;
    clearMask();
    hide();
}

void NativeDialogueCardWidget::applyCard(const HudDialogueCardSnapshot& card,
                                         const QRectF& viewportImageRect,
                                         const QSize& frameSize) {
    if (!card.active || viewportImageRect.isEmpty() || frameSize.isEmpty()) {
        clearCard();
        return;
    }
    const QRectF projected = projectDialoguePanelRect(card.panel, card.canvas, frameSize);
    if (projected.isEmpty()) {
        clearCard();
        return;
    }

    const double sx = viewportImageRect.width() / double(frameSize.width());
    const double sy = viewportImageRect.height() / double(frameSize.height());
    double rawW = projected.width() * sx;
    double rawH = projected.height() * sy;
    if (rawW > 0.0 && rawH > 0.0) {
        // Scale uniformly if below readable floor so speechbox aspect ratio and
        // baked-in speech tails stay aligned to the speaker.
        const double minScale = std::max(220.0 / rawW, 120.0 / rawH);
        if (minScale > 1.0) {
            rawW *= minScale;
            rawH *= minScale;
        }
    }
    int gx = qRound(viewportImageRect.x() + projected.x() * sx);
    int gy = qRound(viewportImageRect.y() + projected.y() * sy);
    int gw = std::max(220, qRound(rawW));
    int gh = std::max(120, qRound(rawH));

    if (parentWidget()) {
        const QRect bounds = parentWidget()->rect().adjusted(6, 6, -6, -6);
        if (gw > bounds.width() || gh > bounds.height()) {
            const double fit = std::min(double(bounds.width()) / double(std::max(1, gw)),
                                        double(bounds.height()) / double(std::max(1, gh)));
            gw = std::max(160, qRound(gw * fit));
            gh = std::max(96, qRound(gh * fit));
        }
        gx = std::clamp(gx, bounds.left(), std::max(bounds.left(), bounds.right() - gw + 1));
        gy = std::clamp(gy, bounds.top(), std::max(bounds.top(), bounds.bottom() - gh + 1));
    }

    const bool changed = !active_ ||
                         current_.eventId != card.eventId ||
                         current_.heading != card.heading ||
                         current_.body != card.body ||
                         current_.portrait != card.portrait ||
                         current_.style != card.style ||
                         current_.panel != card.panel ||
                         lastImageRect_ != viewportImageRect ||
                         lastFrameSize_ != frameSize;

    current_ = card;
    active_ = true;
    lastImageRect_ = viewportImageRect;
    lastFrameSize_ = frameSize;
    const auto* style = matchStyle(card);
    matchedStyleId_ = style ? style->id : 0;

    const QRect nextGeom(gx, gy, gw, gh);
    if (geometry() != nextGeom) setGeometry(nextGeom);
    arrangeButtons();
    updateHitMask();
    if (!isVisible()) {
        show();
        raise();
    } else {
        raise();
    }
    if (changed) update();
}

void NativeDialogueCardWidget::arrangeButtons() {
    if (!continueButton_ || !skipButton_) return;
    const auto* style = matchStyle(current_);
    const int btnH = std::clamp(qRound(height() * 0.13), 20, 28);
    const int skipW = std::clamp(qRound(width() * 0.17), 56, 86);
    const int contW = std::clamp(qRound(width() * 0.22), 74, 108);
    const double fontScale = std::clamp(double(btnH) / 24.0, 0.72, 1.05);
    continueButton_->setFont(mnm::ui::menuFont(this, mnm::ui::MenuFontRole::Body, 0.80 * fontScale));
    skipButton_->setFont(mnm::ui::menuFont(this, mnm::ui::MenuFontRole::Body, 0.80 * fontScale));

    if (style && style->size800.width() > 0 && style->size800.height() > 0) {
        const double sx = double(width()) / double(style->size800.width());
        const double sy = double(height()) / double(style->size800.height());
        const QRect bodyRect(qRound(style->body.x() * sx), qRound(style->body.y() * sy),
                             qRound(style->body.width() * sx), qRound(style->body.height() * sy));
        const auto [spanTopSrc, spanBotSrc] = parchmentBodyVerticalSpan(style->id);
        const int parchmentTop = std::clamp(qRound(spanTopSrc * sy), 0, std::max(0, height() - 1));
        const int parchmentBottom = std::clamp(qRound(spanBotSrc * sy), parchmentTop + btnH + 4, height() - 4);
        const int maxBtnBottom = std::min(height() - 6, parchmentBottom - 4);

        const int px = qRound(style->picturePos.x() * sx);
        const int py = qRound((style->picturePos.y() + 104) * sy);
        const int pw = std::max(54, qRound(80.0 * sx));

        // Put Skip directly under the portrait (matching original parchment column)
        // when there is vertical room inside the opaque parchment main body; place
        // Continue just below bodyRect when parchment space permits so neither button
        // ever hangs into the transparent area around a speech tail or clips text.
        if (py + btnH <= maxBtnBottom && px + pw <= bodyRect.left() + 8) {
            skipButton_->setGeometry(px, py, pw, btnH);
            const int cx = std::max(bodyRect.left(), bodyRect.right() - contW);
            const int belowBodyY = bodyRect.bottom() + 2;
            const int cy = (belowBodyY + btnH <= maxBtnBottom)
                               ? belowBodyY
                               : std::clamp(maxBtnBottom - btnH, parchmentTop + 4, maxBtnBottom - btnH);
            continueButton_->setGeometry(cx, cy, contW, btnH);
        } else {
            const int y = std::clamp(std::min(bodyRect.bottom() - btnH + 2, maxBtnBottom - btnH),
                                     parchmentTop + 4, std::max(parchmentTop + 4, maxBtnBottom - btnH));
            const int cx = std::max(8, bodyRect.right() - contW);
            const int sxPos = std::max(8, cx - skipW - 6);
            continueButton_->setGeometry(cx, y, contW, btnH);
            skipButton_->setGeometry(sxPos, y, skipW, btnH);
        }
    } else {
        const int margin = 12;
        const int y = height() - btnH - margin;
        continueButton_->setGeometry(width() - margin - contW, y, contW, btnH);
        skipButton_->setGeometry(width() - margin - contW - 8 - skipW, y, skipW, btnH);
    }
}

void NativeDialogueCardWidget::updateHitMask() {
    if (!active_ || width() <= 0 || height() <= 0) {
        clearMask();
        return;
    }
    const auto* style = matchStyle(current_);
    const QImage bg = style ? backgroundForStyle(style->id) : QImage{};
    if (bg.isNull()) {
        clearMask();
        return;
    }
    QImage scaled =
        (bg.size() == size()) ? bg : bg.scaled(size(), Qt::IgnoreAspectRatio, Qt::FastTransformation);
    if (scaled.format() != QImage::Format_ARGB32 &&
        scaled.format() != QImage::Format_ARGB32_Premultiplied) {
        scaled = scaled.convertToFormat(QImage::Format_ARGB32);
    } else {
        scaled.detach();
    }
    for (int y = 0; y < scaled.height(); ++y) {
        auto* row = reinterpret_cast<QRgb*>(scaled.scanLine(y));
        for (int x = 0; x < scaled.width(); ++x) {
            if (qAlpha(row[x]) <= 32) {
                row[x] = 0u;
            }
        }
    }
    const QImage alphaMask = scaled.createAlphaMask();
    QRegion region(QBitmap::fromImage(alphaMask));
    if (continueButton_ && continueButton_->isVisibleTo(this))
        region |= QRegion(continueButton_->geometry());
    if (skipButton_ && skipButton_->isVisibleTo(this))
        region |= QRegion(skipButton_->geometry());
    if (region.isEmpty()) {
        clearMask();
    } else {
        setMask(region);
    }
}

void NativeDialogueCardWidget::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    arrangeButtons();
    updateHitMask();
}

void NativeDialogueCardWidget::mousePressEvent(QMouseEvent* event) {
    if ((event->button() == Qt::LeftButton || event->button() == Qt::RightButton) && active_) {
        event->accept();
        Q_EMIT advanceRequested(current_.eventId);
        return;
    }
    QWidget::mousePressEvent(event);
}

void NativeDialogueCardWidget::paintEvent(QPaintEvent*) {
    if (!active_) return;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);

    const auto* style = matchStyle(current_);
    const QImage bg = style ? backgroundForStyle(style->id) : QImage{};
    const bool hasParchment = !bg.isNull();

    if (hasParchment) {
        p.drawImage(rect(), bg);
    } else {
        QLinearGradient fill(0, 0, 0, height());
        fill.setColorAt(0.0, QColor(0xec, 0xdc, 0xb6, 244));
        fill.setColorAt(1.0, QColor(0xd5, 0xbc, 0x89, 244));
        p.setBrush(fill);
        p.setPen(QPen(QColor("#8e6936"), 2.0));
        p.drawRoundedRect(rect().adjusted(2, 2, -2, -2), 8, 8);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor("#bd9954"), 1.0));
        p.drawRoundedRect(rect().adjusted(6, 6, -6, -6), 5, 5);
    }

    // When using the fallback painted card (without authentic parchment PNG that already
    // carries its own painted tail), draw a downward speech pointer for styles 4 & 6.
    if (!hasParchment && (current_.style == 4u || current_.style == 6u)) {
        const int cx = width() / 2;
        const int baseY = height() - 10;
        QPolygonF tail;
        tail << QPointF(cx - 11.0, baseY) << QPointF(cx + 11.0, baseY) << QPointF(cx, height() - 1.0);
        p.setBrush(QColor(0xcf, 0xb2, 0x7d, 235));
        p.setPen(QPen(QColor("#6b4a20"), 1.5));
        p.drawPolygon(tail);
    }

    QRect portraitRect;
    QRect headingRect;
    QRect bodyRect;
    double scale = 1.0;

    if (style && style->size800.width() > 0 && style->size800.height() > 0) {
        const double sx = double(width()) / double(style->size800.width());
        const double sy = double(height()) / double(style->size800.height());
        scale = std::min(sx, sy);
        portraitRect = QRect(qRound(style->picturePos.x() * sx), qRound(style->picturePos.y() * sy),
                             qRound(80.0 * sx), qRound(100.0 * sy));
        headingRect = QRect(qRound(style->heading.x() * sx), qRound(style->heading.y() * sy),
                            qRound(style->heading.width() * sx), qRound(style->heading.height() * sy));
        bodyRect = QRect(qRound(style->body.x() * sx), qRound(style->body.y() * sy),
                         qRound(style->body.width() * sx), qRound(style->body.height() * sy));
        // Only trim bodyRect if Continue actually overlaps it vertically.
        if (continueButton_ && continueButton_->geometry().top() < bodyRect.bottom()) {
            const int overlap = bodyRect.bottom() - continueButton_->geometry().top() + 2;
            if (bodyRect.height() > overlap + 24) bodyRect.adjust(0, 0, 0, -overlap);
        }
    } else {
        scale = std::clamp(double(width()) / 440.0, 0.75, 1.35);
        portraitRect = QRect(14, 14, qRound(80 * scale), qRound(100 * scale));
        const int textLeft = portraitRect.right() + 14;
        headingRect = QRect(textLeft, 14, width() - textLeft - 14, qRound(30 * scale));
        bodyRect = QRect(textLeft, headingRect.bottom() + 4, width() - textLeft - 14,
                         height() - headingRect.bottom() - 44);
    }

    const QImage portrait = portraitForName(current_.portrait);
    if (!portrait.isNull() && portraitRect.isValid()) {
        p.drawImage(portraitRect, portrait);
    }

    // Match Chaos.exe speech scroll typography: centered dark-ink heading and centered
    // word-wrapped body text, auto-shrunk only when needed to avoid clipping on small viewports.
    const QColor inkHeading("#1a0d04");
    const QColor inkBody("#120a04");

    if (!current_.heading.isEmpty() && headingRect.isValid()) {
        QFont hFont = mnm::ui::menuFont(this, mnm::ui::MenuFontRole::Heading, 0.96 * scale);
        while (hFont.pixelSize() > 11 &&
               QFontMetrics(hFont).horizontalAdvance(current_.heading) > headingRect.width()) {
            hFont.setPixelSize(hFont.pixelSize() - 1);
        }
        p.setFont(hFont);
        p.setPen(inkHeading);
        p.drawText(headingRect, Qt::AlignHCenter | Qt::AlignVCenter | Qt::TextSingleLine, current_.heading);
    }

    if (!current_.body.isEmpty() && bodyRect.isValid()) {
        const int bFlags = Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap;
        QFont bFont = mnm::ui::menuFont(this, mnm::ui::MenuFontRole::Body, 0.92 * scale);
        while (bFont.pixelSize() > 9) {
            const QRect b = QFontMetrics(bFont).boundingRect(
                QRect(0, 0, bodyRect.width(), 10000), bFlags, current_.body);
            if (b.height() <= bodyRect.height())
                break;
            bFont.setPixelSize(bFont.pixelSize() - 1);
        }
        p.setFont(bFont);
        p.setPen(inkBody);
        p.drawText(bodyRect, bFlags, current_.body);
    }
}
