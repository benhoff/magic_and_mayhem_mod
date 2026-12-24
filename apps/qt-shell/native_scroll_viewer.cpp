#include "native_scroll_viewer.hpp"
#include "menu_fonts.hpp"
#include <QColor>
#include <QFont>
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
    closeButton_->adjustSize();
    const int bw = std::max(88, closeButton_->width());
    const int bh = std::max(28, closeButton_->height());
    closeButton_->setGeometry(panel.center().x() - bw / 2,
                              panel.bottom() - bh - 22,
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
    const QRect headingRect(panel.left() + int(62.0 * sx),
                            panel.top() + int(34.0 * sy),
                            panel.width() - int(124.0 * sx),
                            int(46.0 * sy));
    const QRect bodyRect(panel.left() + int(56.0 * sx),
                         panel.top() + int(88.0 * sy),
                         panel.width() - int(112.0 * sx),
                         panel.height() - int(152.0 * sy));

    QFont titleFont = mnm::ui::menuFont(this, mnm::ui::MenuFontRole::Heading, std::max(0.7, sy));
    titleFont.setBold(true);
    p.setFont(titleFont);
    p.setPen(QColor(54, 29, 12));
    if (!heading_.trimmed().isEmpty()) {
        p.drawText(headingRect, Qt::AlignHCenter | Qt::AlignVCenter | Qt::TextWordWrap, heading_);
    }

    QFont bodyFont = mnm::ui::menuFont(this, mnm::ui::MenuFontRole::Body, std::max(0.7, sy));
    p.setFont(bodyFont);
    p.setPen(QColor(42, 24, 12));
    p.drawText(bodyRect, Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, body_);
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
