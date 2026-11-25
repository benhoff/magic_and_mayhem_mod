#pragma once
#include <QRect>
#include <QSize>
#include <cstdint>
#include <optional>
// Semantic presentation data, with no engine addresses or object layouts.
struct DialogueCard {
    std::uint32_t sequence,conversation,page;
    QRect panel;
    QSize canvas;
};
