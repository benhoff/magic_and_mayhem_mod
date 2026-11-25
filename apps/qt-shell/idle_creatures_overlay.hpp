#pragma once
#include "idle_creatures_channel.hpp"
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <functional>
class GlViewport;
class QPushButton;
class QLabel;
class IdleCreaturesOverlay final:public QObject {
public:
    explicit IdleCreaturesOverlay(GlViewport& viewport);
    ~IdleCreaturesOverlay() override;
    std::function<std::optional<IdleCreatures>()> state;
    std::function<bool()> findNext;
    void refresh();
protected:
    bool eventFilter(QObject*,QEvent*) override;
private:
    void find();
    GlViewport& viewport_;
    QPointer<QPushButton> button_;
    QPointer<QLabel> feedback_;
    QTimer timer_;
    std::optional<IdleCreatures> current_;
    std::uint32_t ack_=0,session_=0,owner_=80;
    std::uint32_t pressedSession_=0,pressedOwner_=80;
    bool keyHeld_=false;
};
