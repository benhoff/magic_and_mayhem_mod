#pragma once
#include <QColor>
#include <QEvent>
#include <QPainter>
#include <QPen>
#include <QRectF>
#include <QWidget>
#include <optional>

// Presentation-only native marquee overlay mounted as a transparent child of
// GlViewport. Renders the native viewport box-select rectangle without
// touching PE32 or X11.
class BoxSelectOverlay final : public QWidget {
public:
    explicit BoxSelectOverlay(QWidget& parent) : QWidget(&parent), host_(parent) {
        setObjectName(QStringLiteral("nativeBoxSelectOverlay"));
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setAttribute(Qt::WA_NoSystemBackground, true);
        setAttribute(Qt::WA_TranslucentBackground, true);
        setGeometry(host_.rect());
        host_.installEventFilter(this);
        hide();
    }

    ~BoxSelectOverlay() override { host_.removeEventFilter(this); }

    void setSelectionRect(std::optional<QRectF> rect) {
        if (rect && rect->width() >= 1.0 && rect->height() >= 1.0) {
            rect_ = rect->normalized();
            setGeometry(host_.rect());
            show();
            raise();
            update();
        } else if (rect_.has_value()) {
            rect_.reset();
            hide();
        }
    }

    bool active() const { return rect_.has_value(); }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == &host_ && (event->type() == QEvent::Resize || event->type() == QEvent::Show)) {
            setGeometry(host_.rect());
        }
        return QWidget::eventFilter(watched, event);
    }

    void paintEvent(QPaintEvent*) override {
        if (!rect_) return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, false);
        const QRectF r = rect_->adjusted(0.5, 0.5, -0.5, -0.5);
        p.fillRect(r, QColor(255, 224, 134, 42));
        QPen border(QColor(255, 224, 134, 235), 1.5);
        p.setPen(border);
        p.drawRect(r);
    }

private:
    QWidget& host_;
    std::optional<QRectF> rect_;
};
