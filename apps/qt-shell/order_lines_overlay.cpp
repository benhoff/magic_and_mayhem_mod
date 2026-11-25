#include "order_lines_overlay.hpp"
#include "gl_viewport.hpp"
#include <QPainter>
#include <QPainterPath>
#include <cmath>
#include <map>
#include <tuple>
OrderLinesOverlay::OrderLinesOverlay(GlViewport& viewport):QObject(&viewport),viewport_(viewport){
 viewport_.frameOverlay=[this](QPainter& painter){paint(painter);};
}
OrderLinesOverlay::~OrderLinesOverlay(){viewport_.frameOverlay={};}
void OrderLinesOverlay::setFrame(OrderLinesSnapshot frame){
 if(frame==frame_)return;
 frame_=std::move(frame);groups_.clear();if(!frame_)return;
 // Exact projected endpoints are the available destination identity in V2.
 // Keep different order kinds separate and never merge merely nearby targets.
 struct Group {QPointF sum;unsigned count=0;};
 std::map<std::tuple<std::uint32_t,int,int>,Group> grouped;
 for(const auto& line:frame_->lines){
  auto& group=grouped[{line.kind,line.to.x(),line.to.y()}];
  group.sum+=QPointF(line.from);++group.count;
 }
 groups_.reserve(grouped.size());
 for(const auto& [key,group]:grouped){
  const auto [kind,x,y]=key;
  groups_.push_back({kind,group.sum/group.count,QPointF(x,y)});
 }
}
void OrderLinesOverlay::paint(QPainter& painter){
 const auto current=frame_;
 if(enabled&&!enabled())return;
 if(!current||current->generation!=viewport_.frameGeneration()||current->nonce!=viewport_.frameNonce()||current->lines.empty()||!viewport_.window()->isActiveWindow()||viewport_.frameSize()!=current->canvas)return;
 const auto image=viewport_.imageRect();if(image.isEmpty())return;
 const double sx=image.width()/current->canvas.width(),sy=image.height()/current->canvas.height();
 const auto point=[&](QPointF p){return QPointF(image.left()+p.x()*sx,image.top()+p.y()*sy);};
 painter.save();painter.setRenderHint(QPainter::Antialiasing);
 const auto world=current->viewport;painter.setClipRect(QRectF(point(world.topLeft()),QSizeF(world.width()*sx,world.height()*sy)).intersected(image));
 for(const auto& line:groups_){
  const QPointF a=point(line.from),b=point(line.to);QPainterPath path;path.moveTo(a);path.lineTo(b);
  const QColor colour=line.kind==MNM_ORDER_LINE_MOVE?QColor(90,215,255,230):line.kind==MNM_ORDER_LINE_ATTACK?QColor(255,110,100,230):QColor(145,235,140,230);
  const auto style=line.kind==MNM_ORDER_LINE_FOLLOW?Qt::DashLine:Qt::SolidLine;
  painter.setPen(QPen(QColor(0,0,0,160),4,style,Qt::RoundCap));painter.drawPath(path);
  painter.setPen(QPen(colour,1.8,style,Qt::RoundCap));painter.drawPath(path);
  painter.setPen(QPen(colour,1.8));painter.setBrush(Qt::NoBrush);
  if(line.kind==MNM_ORDER_LINE_MOVE)painter.drawEllipse(b,5,5);
  else if(line.kind==MNM_ORDER_LINE_ATTACK){painter.drawLine(b+QPointF(-5,-5),b+QPointF(5,5));painter.drawLine(b+QPointF(-5,5),b+QPointF(5,-5));}
  else{QPolygonF diamond;diamond<<b+QPointF(0,-6)<<b+QPointF(6,0)<<b+QPointF(0,6)<<b+QPointF(-6,0);painter.drawPolygon(diamond);}
  const double length=std::hypot(b.x()-a.x(),b.y()-a.y());
  if(length>18){const QPointF d=(b-a)/length,n(-d.y(),d.x()),tip=b-d*8;painter.drawLine(tip,tip-d*7+n*4);painter.drawLine(tip,tip-d*7-n*4);}
 }
 painter.restore();
}
