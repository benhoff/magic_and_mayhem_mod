#pragma once
#include "order_lines_channel.hpp"
#include <QObject>
#include <QPointF>
#include <QElapsedTimer>
#include <QTimer>
#include <map>
#include <tuple>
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
 static QString statusLabel(const CreatureStatus&);
 void paintStatuses(QPainter&,const OrderLines&,const QRectF&,double,double);
 bool eventFilter(QObject*,QEvent*) override;
 using StatusKey=std::tuple<std::uint32_t,std::uint32_t,std::uint32_t>;
 QElapsedTimer clock_;QTimer pulseTimer_;std::map<StatusKey,qint64> statusStarted_;
 friend struct OrderLinesOverlayTestAccess;
 struct GroupLine {std::uint32_t kind;QPointF from,to;};
 std::vector<GroupLine> groups_;
 GlViewport& viewport_;OrderLinesSnapshot frame_;
};
