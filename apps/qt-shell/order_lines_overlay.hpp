#pragma once
#include "order_lines_channel.hpp"
#include <QObject>
#include <functional>
class GlViewport;
class QPainter;
// Same-paint decoration of an identified World image. No widget/timer/input.
class OrderLinesOverlay final:public QObject {
public:
 explicit OrderLinesOverlay(GlViewport& viewport);
 ~OrderLinesOverlay() override;
 std::function<std::optional<OrderLines>(std::uint64_t,std::uint64_t)> state;
private:
 void paint(QPainter&);
 GlViewport& viewport_;
};
