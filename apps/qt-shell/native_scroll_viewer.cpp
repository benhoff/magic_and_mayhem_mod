#include "native_scroll_viewer.hpp"
#include "menu_fonts.hpp"
#include <QColor>
#include <QFont>
#include <QFontMetrics>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QTimer>
#include <algorithm>

NativeScrollViewerWidget::NativeScrollViewerWidget(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("nativeScrollViewer"));
    setAttribute(Qt::WA_TranslucentBackground, true);
    setFocusPolicy(Qt::NoFocus);

    closeButton_ = new QPushButton(QStringLiteral("Close"), this);
    closeButton_->setObjectName(QStringLiteral("nativeScrollClose"));
    closeButton_->setFocusPolicy(Qt::NoFocus);
    closeButton_->setCursor(Qt::PointingHandCursor);
    closeButton_->setToolTip(QStringLiteral("Close scroll (Enter / Space / Esc)"));
    closeButton_->setStyleSheet(QStringLiteral(
        "QPushButton { background: qlineargradient(x1:0,y1:0,x2:0,y2:1, stop:0 #60452c, stop:1 #302219);"
        " color: #f7e3b1; border: 1.5px solid #bd9954; border-radius: 3px; padding: 4px 14px; font-weight: 600; }"
        "QPushButton:hover { background: qlineargradient(x1:0,y1:0,x2:0,y2:1, stop:0 #765334, stop:1 #3b281b); }"
        "QPushButton:pressed { background: #2c1e15; }"));
    connect(closeButton_, &QPushButton::clicked, this, [this] {
        if (!active_)
            return;
        const std::uint32_t id = scrollId_;
        clearScroll();
        Q_EMIT dismissed(id);
    });

    animTimer_ = new QTimer(this);
    animTimer_->setInterval(58);
    connect(animTimer_, &QTimer::timeout, this, &NativeScrollViewerWidget::stepAnimation);

    hide();
}

int NativeScrollViewerWidget::computePe32OpenSoundPan(int screenWidth, int scrollX, int scrollWidth) {
    // Exact Chaos.exe 0x004db20d..0x004db270:
    // denom = screenWidth + scrollWidth; pan = (0x1a0a / denom) * (scrollX + scrollWidth / 2) - 0xd05
    const int denom = std::max(1, screenWidth + scrollWidth);
    const int scale = 0x1a0a / denom;
    const int centerX = scrollX + (scrollWidth / 2);
    return scale * centerX - 0xd05;
}

void NativeScrollViewerWidget::ensureBackdropSurface(const QImage& backdropImage) {
    // Exact Chaos.exe 0x004db169 (G01): reuse existing 520x364 backdrop surface
    // once allocated (unless upgrading from synthetic fallback to a real asset).
    const bool haveAsset = !backdropImage.isNull();
    if (!backdropSurface_.isNull() && (backdropFromAsset_ || !haveAsset))
        return;

    QImage surface(kBackdropWidth, kBackdropHeight, QImage::Format_ARGB32_Premultiplied);
    surface.fill(Qt::transparent);
    QPainter p(&surface);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    if (haveAsset) {
        p.drawImage(QRect(0, 0, kBackdropWidth, kBackdropHeight), backdropImage);
        backdropFromAsset_ = true;
    } else {
        QLinearGradient grad(0, 0, 0, kBackdropHeight);
        grad.setColorAt(0.0, QColor(232, 211, 162, 245));
        grad.setColorAt(0.5, QColor(219, 193, 138, 245));
        grad.setColorAt(1.0, QColor(196, 165, 108, 245));
        p.setBrush(grad);
        p.setPen(QPen(QColor(112, 78, 38), 3));
        p.drawRoundedRect(QRect(6, 6, kBackdropWidth - 12, kBackdropHeight - 12), 10, 10);
        backdropFromAsset_ = false;
    }
    p.end();

    backdropSurface_ = std::move(surface);
    ++backdropAllocations_;
}

void NativeScrollViewerWidget::openScroll(std::uint32_t scrollId,
                                          const QString& heading,
                                          const QString& body,
                                          const QImage& backdropImage,
                                          bool enableAnimation) {
    ensureBackdropSurface(backdropImage);
    scrollId_ = scrollId;
    heading_ = heading;
    body_ = body;
    active_ = true;

    // Exact Chaos.exe 0x004db1a0 (G02): null-safe scroll unroll animation object
    // with duration 348 ms (0x15c) and anim mode 2.
    if (enableAnimation) {
        auto anim = std::make_unique<UnrollAnimation>();
        anim->totalFrames = 6;
        anim->currentFrame = 0;
        anim->msPerFrame = kUnrollDurationMs / anim->totalFrames;
        anim->mode = 2;
        anim->finished = false;
        animation_ = std::move(anim);
        animTimer_->setInterval(std::max(16, animation_->msPerFrame));
        animTimer_->start();
    } else {
        animation_.reset();
        animTimer_->stop();
    }

    if (parentWidget())
        setGeometry(parentWidget()->rect());
    layoutCloseButton();
    show();
    raise();
    update();
}

void NativeScrollViewerWidget::clearScroll() {
    active_ = false;
    scrollId_ = 0u;
    heading_.clear();
    body_.clear();
    animation_.reset();
    if (animTimer_)
        animTimer_->stop();
    hide();
}

QRect NativeScrollViewerWidget::scrollPanelRect() const {
    const int availW = std::max(160, width() - 24);
    const int availH = std::max(140, height() - 24);
    const double scale = std::min(1.0, std::min(double(availW) / double(kBackdropWidth),
                                                double(availH) / double(kBackdropHeight)));
    const int w = std::max(160, int(double(kBackdropWidth) * scale));
    const int h = std::max(120, int(double(kBackdropHeight) * scale));
    return QRect((width() - w) / 2, (height() - h) / 2, w, h);
}

void NativeScrollViewerWidget::layoutCloseButton() {
    if (!closeButton_)
        return;
    const QRect panel = scrollPanelRect();
    const double sy = double(panel.height()) / double(kBackdropHeight);
    closeButton_->setFont(mnm::ui::menuFont(this, mnm::ui::MenuFontRole::Body,
                                            std::clamp(sy * 0.85, 0.55, 1.0)));
    closeButton_->adjustSize();
    const int bw = std::max(qRound(84.0 * std::clamp(sy, 0.65, 1.0)), closeButton_->width());
    const int bh = std::max(qRound(26.0 * std::clamp(sy, 0.70, 1.0)), closeButton_->height());
    const int bottomMargin = std::max(14, qRound(24.0 * sy));
    closeButton_->setGeometry(panel.center().x() - bw / 2,
                              panel.bottom() - bh - bottomMargin,
                              bw, bh);
}

void NativeScrollViewerWidget::stepAnimation() {
    if (!animation_ || animation_->finished) {
        if (animTimer_)
            animTimer_->stop();
        return;
    }
    ++animation_->currentFrame;
    if (animation_->currentFrame >= animation_->totalFrames) {
        animation_->currentFrame = animation_->totalFrames;
        animation_->finished = true;
        if (animTimer_)
            animTimer_->stop();
    }
    update();
}

void NativeScrollViewerWidget::paintEvent(QPaintEvent*) {
    if (!active_)
        return;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    // Subtle modal scrim behind the parchment scroll.
    p.fillRect(rect(), QColor(10, 8, 6, 132));

    const QRect panel = scrollPanelRect();
    double unrollFrac = 1.0;
    if (animation_ && !animation_->finished && animation_->totalFrames > 0) {
        unrollFrac = std::clamp(
            double(animation_->currentFrame + 1) / double(animation_->totalFrames), 0.2, 1.0);
    }
    const int visibleH = std::max(32, int(double(panel.height()) * unrollFrac));
    const QRect clipRect(panel.left(), panel.center().y() - visibleH / 2, panel.width(), visibleH);

    p.save();
    p.setClipRect(clipRect);
    if (!backdropSurface_.isNull()) {
        p.drawImage(panel, backdropSurface_);
    }

    // Text layout inside the 520x364 parchment margins.
    const double sx = double(panel.width()) / double(kBackdropWidth);
    const double sy = double(panel.height()) / double(kBackdropHeight);
    const double fontScale = std::clamp(std::min(sx, sy), 0.50, 1.0);
    const QRect headingRect(panel.left() + qRound(76.0 * sx),
                            panel.top() + qRound(38.0 * sy),
                            panel.width() - qRound(152.0 * sx),
                            qRound(44.0 * sy));
    const int closeTop = closeButton_ ? closeButton_->geometry().top() : (panel.bottom() - qRound(52.0 * sy));
    const int bodyTop = panel.top() + qRound(88.0 * sy);
    const int bodyBottom = std::max(bodyTop + 24, closeTop - qRound(10.0 * sy));
    const QRect bodyRect(panel.left() + qRound(76.0 * sx),
                         bodyTop,
                         panel.width() - qRound(152.0 * sx),
                         bodyBottom - bodyTop);

    auto fitFont = [](QFont f, const QRect& r, int flags, const QString& text, int minPx) {
        if (text.isEmpty() || r.width() <= 0 || r.height() <= 0)
            return f;
        while (f.pixelSize() > minPx) {
            const QRect b = QFontMetrics(f).boundingRect(QRect(0, 0, r.width(), 10000), flags, text);
            if (b.width() <= r.width() && b.height() <= r.height())
                break;
            f.setPixelSize(f.pixelSize() - 1);
        }
        return f;
    };

    if (!heading_.trimmed().isEmpty()) {
        const int hFlags = Qt::AlignHCenter | Qt::AlignVCenter | Qt::TextWordWrap;
        QFont titleFont = fitFont(mnm::ui::menuFont(this, mnm::ui::MenuFontRole::Heading, fontScale),
                                  headingRect, hFlags, heading_, 11);
        p.setFont(titleFont);
        p.setPen(QColor(34, 18, 6));
        p.drawText(headingRect, hFlags, heading_);
    }

    if (!body_.isEmpty()) {
        const int bFlags = Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap;
        QFont bodyFont = fitFont(mnm::ui::menuFont(this, mnm::ui::MenuFontRole::Body, fontScale),
                                 bodyRect, bFlags, body_, 10);
        p.setFont(bodyFont);
        p.setPen(QColor(24, 14, 6));
        p.drawText(bodyRect, bFlags, body_);
    }
    p.restore();
}

void NativeScrollViewerWidget::mousePressEvent(QMouseEvent* event) {
    if (!active_) {
        QWidget::mousePressEvent(event);
        return;
    }
    if (event->button() == Qt::LeftButton && !scrollPanelRect().contains(event->pos())) {
        const std::uint32_t id = scrollId_;
        clearScroll();
        Q_EMIT dismissed(id);
        event->accept();
        return;
    }
    event->accept();
}

void NativeScrollViewerWidget::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    layoutCloseButton();
}
