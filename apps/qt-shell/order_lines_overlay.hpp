#pragma once
#include "order_lines_channel.hpp"
#include <QObject>
#include <QPointF>
#include <functional>
class GlViewport;
class QPainter;
// Same-paint decoration of an identified World image. No widget/timer/input.
class OrderLinesOverlay final:public QObject {
public:
 explicit OrderLinesOverlay(GlViewport& viewport);
 ~OrderLinesOverlay() override;
 void setFrame(OrderLinesSnapshot frame);
 std::function<bool()> enabled;
private:
 void paint(QPainter&);
 struct GroupLine {std::uint32_t kind;QPointF from,to;};
 std::vector<GroupLine> groups_;
 GlViewport& viewport_;OrderLinesSnapshot frame_;
};
