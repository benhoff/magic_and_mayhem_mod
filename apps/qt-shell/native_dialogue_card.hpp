#pragma once
#include "native_overlay_types.hpp"
#include <QHash>
#include <QImage>
#include <QRect>
#include <QSize>
#include <QWidget>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

class QPushButton;

// Pure Qt presentation widget for live in-world speech/dialogue cards.
// Consumes read-only HudDialogueCardSnapshot values and emits semantic
// advance/skip intents; owns no PE32 addresses, wire offsets, or FBO overlays.
class NativeDialogueCardWidget final : public QWidget {
    Q_OBJECT
public:
    struct DynamicPlacement {
        int styleId = 3;
        QRect panel;
        bool anchoredToSpeaker = false;
    };

    explicit NativeDialogueCardWidget(QWidget* parent = nullptr);
    bool loadAssets(const QString& installationRoot, QString* error = nullptr);
    void applyCard(const HudDialogueCardSnapshot& card,
                   const QRectF& viewportImageRect,
                   const QSize& frameSize);
    void clearCard();
    std::uint32_t activeEventId() const { return active_ ? current_.eventId : 0u; }
    int matchedStyleId() const { return matchedStyleId_; }
    int styleCount() const { return int(styles_.size()); }
    QPoint speechBoxPos(int styleId) const;
    QRect speechBoxDefaultPanel(int styleId) const;
    int speechBoxStrLen(int styleId) const;
    // Exact Chaos.exe 0x005736e0 dynamic directional speech-scroll selector
    // across CFG/speechbox.cfg HotSpot-bearing styles (SPEECHBOX_10..33),
    // anchoring the speech tail tip to speakerPos without covering the speaker.
    DynamicPlacement selectDynamicSpeechBox(const QRect& viewportRect,
                                            const QPoint& speakerPos,
                                            int headingLen,
                                            int bodyLen) const;

Q_SIGNALS:
    void advanceRequested(std::uint32_t eventId);
    void skipRequested();

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void resizeEvent(QResizeEvent*) override;

private:
    struct BoxStyle {
        int id = 0;
        QRect heading;
        QRect body;
        QPoint picturePos;
        QPoint boxPos;
        QSize size800;
        QSize size640;
        std::optional<QPoint> hotSpot;
        int strLen = 0;
        std::optional<int> titleStrLen;
    };

    const BoxStyle* matchStyle(const HudDialogueCardSnapshot& card) const;
    QImage backgroundForStyle(int id);
    std::pair<int, int> parchmentBodyVerticalSpan(int id);
    QImage portraitForName(const QString& name);
    void arrangeButtons();
    void updateHitMask();

    QString assetsRoot_;
    bool assetsLoaded_ = false;
    std::vector<BoxStyle> styles_;
    QHash<int, QImage> backgroundCache_;
    QHash<int, std::pair<int, int>> parchmentSpanCache_;
    QHash<QString, QImage> portraitCache_;
    HudDialogueCardSnapshot current_;
    bool active_ = false;
    int matchedStyleId_ = 0;
    QRectF lastImageRect_;
    QSize lastFrameSize_;
    QPushButton* continueButton_ = nullptr;
    QPushButton* skipButton_ = nullptr;
};
