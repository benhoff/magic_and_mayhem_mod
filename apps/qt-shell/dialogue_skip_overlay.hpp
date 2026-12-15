#pragma once
#include "dialogue_card.hpp"
#include <QObject>
#include <QElapsedTimer>
#include <QTimer>
#include <QPointer>
#include <functional>
#include <vector>
class GlViewport;
class QPushButton;
// The adapter supplies observed cards and a semantic skip action. This widget
// only places a control on known artwork, within the unused portrait column.
class DialogueSkipOverlay final:public QObject {
public:
    explicit DialogueSkipOverlay(GlViewport& viewport);
    ~DialogueSkipOverlay() override;
    bool loadAssets(const QString& root,QString* error=nullptr);
    std::function<std::optional<DialogueCard>()> card;
    std::function<bool()> skip;
    std::function<bool()> nativeDialogueOwned;
    void refresh();
protected:
    bool eventFilter(QObject*,QEvent*) override;
private:
    struct Layout {QSize panel,canvas;QRect button;};
    GlViewport& viewport_;
    QPointer<QPushButton> button_;
    std::vector<Layout> layouts_;
    QTimer timer_;
    QElapsedTimer publication_;
    std::optional<DialogueCard> previous_;
    std::uint32_t dismissed_=0,pressedConversation_=0,pressedPage_=0;
};
