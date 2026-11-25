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
 void setFrame(OrderLinesSnapshot frame){frame_=std::move(frame);}
 std::function<bool()> enabled;
private:
 void paint(QPainter&);
 GlViewport& viewport_;OrderLinesSnapshot frame_;
};
