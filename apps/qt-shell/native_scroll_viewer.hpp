#pragma once
#include <QImage>
#include <QString>
#include <QWidget>
#include <cstdint>
#include <memory>

class QPushButton;
class QTimer;

// Pure Qt presentation widget for the modal in-world Scroll Reader matching
// Chaos.exe 0x004db080 (ScrollViewer::OpenScroll):
// - Lazily allocates & reuses a 520x364 backdrop surface (G01: 0x004db169)
// - Runs a null-safe unroll animation state (G02: 0x004db1a0, duration 0x15c = 348 ms)
// - Displays parsed ~HS/~HE heading and ~BS/~BE body text (G03..G07)
// - Emits semantic dismissed(scrollId) without owning simulation state.
class NativeScrollViewerWidget final : public QWidget {
    Q_OBJECT
public:
    static constexpr int kBackdropWidth = 520;   // 0x208 (0x004db14c)
    static constexpr int kBackdropHeight = 364;  // 0x16c (0x004db15c)
    static constexpr int kOpenSoundId = 813;     // 0x32d (0x004db266)
    static constexpr int kUnrollDurationMs = 348; // 0x15c (0x004db1f6)

    struct UnrollAnimation {
        int totalFrames = 6;
        int currentFrame = 0;
        int msPerFrame = 58; // 348 / 6 (exact 0x004db1f6 idiv)
        int mode = 2;        // exact [eax+0x20] = 2 (0x004db1e2)
        bool finished = false;
    };

    explicit NativeScrollViewerWidget(QWidget* parent = nullptr);

    // Exact Chaos.exe 0x004db20d..0x004db270 horizontal pan formula for sound 0x32d:
    // ((0x1a0a / (screenWidth + scrollWidth)) * (scrollX + scrollWidth / 2)) - 0xd05
    static int computePe32OpenSoundPan(int screenWidth, int scrollX, int scrollWidth = kBackdropWidth);

    void openScroll(std::uint32_t scrollId,
                    const QString& heading,
                    const QString& body,
                    const QImage& backdropImage = {},
                    bool enableAnimation = true);
    void clearScroll();

    bool modalActive() const { return active_; }
    std::uint32_t activeScrollId() const { return active_ ? scrollId_ : 0u; }
    QString headingText() const { return heading_; }
    QString bodyText() const { return body_; }
    bool hasBackdropSurface() const { return !backdropSurface_.isNull(); }
    QSize backdropSurfaceSize() const { return backdropSurface_.size(); }
    std::uint32_t backdropAllocationCount() const { return backdropAllocations_; }
    const UnrollAnimation* animationState() const { return animation_.get(); }

Q_SIGNALS:
    void dismissed(std::uint32_t scrollId);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void ensureBackdropSurface(const QImage& backdropImage);
    QRect scrollPanelRect() const;
    void layoutCloseButton();
    void stepAnimation();

    bool active_ = false;
    std::uint32_t scrollId_ = 0u;
    QString heading_;
    QString body_;
    QImage backdropSurface_;
    bool backdropFromAsset_ = false;
    std::uint32_t backdropAllocations_ = 0u;
    std::unique_ptr<UnrollAnimation> animation_;
    QTimer* animTimer_ = nullptr;
    QPushButton* closeButton_ = nullptr;
};
