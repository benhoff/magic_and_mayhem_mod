#include "order_lines_overlay.hpp"
#include "gl_viewport.hpp"
#include <QEvent>
#include <QPainter>
#include <QPainterPath>
#include <cmath>
OrderLinesOverlay::OrderLinesOverlay(GlViewport& viewport):QWidget(&viewport),viewport_(viewport){
 setObjectName("creatureOrderLines");setAttribute(Qt::WA_TransparentForMouseEvents);setAttribute(Qt::WA_NoSystemBackground);
 setFocusPolicy(Qt::NoFocus);hide();viewport_.installEventFilter(this);
 timer_.setInterval(33);connect(&timer_,&QTimer::timeout,this,&OrderLinesOverlay::refresh);timer_.start();
}
void OrderLinesOverlay::refresh(){
 auto next=state?state():std::nullopt;
 if(!next||next->sequence==suppressedSequence_||next->lines.empty()||!viewport_.isVisible()||
    !viewport_.ready()||!viewport_.error().isEmpty()||!viewport_.window()->isActiveWindow()||viewport_.frameSize()!=next->canvas){
  current_.reset();hide();return;
 }
 current_=std::move(next);setGeometry(viewport_.rect());show();update();
}
void OrderLinesOverlay::paintEvent(QPaintEvent*){
 if(!current_)return;
 const auto image=viewport_.imageRect();if(image.isEmpty())return;
 const double sx=image.width()/current_->canvas.width(),sy=image.height()/current_->canvas.height();
 const auto point=[&](QPoint p){return QPointF(image.left()+p.x()*sx,image.top()+p.y()*sy);};
 QPainter painter(this);painter.setRenderHint(QPainter::Antialiasing);
 const auto world=current_->viewport;painter.setClipRect(QRectF(point(world.topLeft()),QSizeF(world.width()*sx,world.height()*sy)).intersected(image));
 for(const auto& line:current_->lines){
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
}
bool OrderLinesOverlay::eventFilter(QObject* object,QEvent* event){
 if(object==&viewport_){
  if(event->type()==QEvent::Hide||event->type()==QEvent::FocusOut||event->type()==QEvent::KeyPress||event->type()==QEvent::Wheel||event->type()==QEvent::MouseButtonPress){
   const auto observed=state?state():std::nullopt;suppressedSequence_=observed?observed->sequence:0;current_.reset();hide();
  }else if(event->type()==QEvent::Resize){setGeometry(viewport_.rect());update();}
 }
 return QWidget::eventFilter(object,event);
}
