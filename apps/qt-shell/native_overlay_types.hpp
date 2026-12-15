#pragma once

#include <QRect>
#include <QSize>
#include <QString>
#include <cstdint>

// Pure Qt presentation value types shared by both pure-native and live-hybrid
// dialogue cards and confirmation modals. Zero PE32 or wire protocol headers.

struct HudDialogueCardSnapshot {
    bool active = false;
    std::uint32_t eventId = 0;
    std::uint32_t style = 0;
    QRect panel;
    QSize canvas;
    QString heading;
    QString portrait;
    QString body;
};

struct HudConfirmModalSnapshot {
    bool active = false;
    std::uint32_t sequence = 0;
    std::uint32_t buttonCount = 0;
    std::uint32_t ownerScreen = 0;
    QString prompt;
    QString button0;
    QString button1;
};
