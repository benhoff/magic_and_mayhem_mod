#include "order_lines_overlay.hpp"
#include "gl_viewport.hpp"
#include "native_viewport_projection.hpp"
#include <QPainter>
#include <QPainterPath>
#include "creature_hover.hpp"
#include <QCursor>
#include <QEvent>
#include <QFontMetricsF>
#include <cmath>
#include <map>
#include <tuple>
OrderLinesOverlay::OrderLinesOverlay(GlViewport& viewport):QObject(&viewport),viewport_(viewport){
 viewport_.frameOverlay=[this](QPainter& painter){paint(painter);};
 clock_.start();viewport_.installEventFilter(this);pulseTimer_.setInterval(33);
 connect(&pulseTimer_,&QTimer::timeout,this,[this]{
  const auto now=clock_.elapsed();bool pulsing=false;
  for(const auto& entry:statusStarted_)pulsing|=now-entry.second<650;
  viewport_.update();if(!pulsing)pulseTimer_.stop();
 });
}
OrderLinesOverlay::~OrderLinesOverlay(){viewport_.removeEventFilter(this);viewport_.frameOverlay={};}
bool OrderLinesOverlay::eventFilter(QObject* object,QEvent* event){
 if(frame_&&!frame_->statuses.empty()&&object==&viewport_&&(event->type()==QEvent::MouseMove||event->type()==QEvent::Leave))viewport_.update();
 return false; // Decorations never consume or synthesize game input.
}
void OrderLinesOverlay::setFrame(OrderLinesSnapshot frame){
 if(frame==frame_)return;
 const auto oldNonce=frame_?frame_->nonce:0;
 frame_=std::move(frame);groups_.clear();
 if(!frame_){statusStarted_.clear();pulseTimer_.stop();return;}
 if(oldNonce!=frame_->nonce)statusStarted_.clear();
 std::map<StatusKey,qint64> starts;bool entered=false;
 for(const auto& status:frame_->statuses){
  const StatusKey key{status.slot,status.type,status.kind};const auto found=statusStarted_.find(key);
  starts[key]=found==statusStarted_.end()?clock_.elapsed():found->second;
  entered|=found==statusStarted_.end();
 }
 statusStarted_=std::move(starts);
 if(entered)pulseTimer_.start();else if(statusStarted_.empty())pulseTimer_.stop();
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
 const QSize frameSize=viewport_.frameSize();
 if(!current||current->generation!=viewport_.frameGeneration()||current->nonce!=viewport_.frameNonce()||(current->lines.empty()&&current->statuses.empty())||!viewport_.window()->isActiveWindow()||frameSize.isEmpty())return;
 const auto image=viewport_.imageRect();if(image.isEmpty())return;
 const double sx=image.width()/frameSize.width(),sy=image.height()/frameSize.height();
 const auto point=[&](QPointF p){
  const auto np=projectOrderPointToNativeViewport(p,current->viewport,current->canvas,frameSize);
  return QPointF(image.left()+np.x()*sx,image.top()+np.y()*sy);
 };
 painter.save();painter.setRenderHint(QPainter::Antialiasing);
 const auto world=nativeOrderClipRect(current->viewport,current->canvas,frameSize);
 painter.setClipRect(QRectF(image.left()+world.x()*sx,image.top()+world.y()*sy,world.width()*sx,world.height()*sy).intersected(image));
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
 paintStatuses(painter,*current,image,sx,sy);
 painter.restore();
}

void OrderLinesOverlay::paintStatuses(QPainter& painter,const OrderLines& frame,const QRectF& image,double sx,double sy){
 const QSize frameSize=viewport_.frameSize();
 const QRect clipWorld=nativeOrderClipRect(frame.viewport,frame.canvas,frameSize);
 const QRectF world(image.left()+clipWorld.x()*sx,image.top()+clipWorld.y()*sy,clipWorld.width()*sx,clipWorld.height()*sy);
 if(world.width()<18||world.height()<18)return;
 const auto cursor=viewport_.mapFromGlobal(QCursor::pos());
 for(const auto& status:frame.statuses){
  const QPointF projected=projectOrderPointToNativeViewport(QPointF(status.point),frame.viewport,frame.canvas,frameSize);
  if(!QRectF(clipWorld).contains(projected))continue;
  QPointF center(image.left()+projected.x()*sx,image.top()+(projected.y()-32)*sy);
  center.setX(qBound(world.left()+9,center.x(),world.right()-9));
  center.setY(qBound(world.top()+9,center.y(),world.bottom()-9));
  const bool returning=status.kind==MNM_CREATURE_RETURN;
  const QColor colour=returning?QColor(185,205,230):QColor(255,191,70);
  const auto start=statusStarted_.find({status.slot,status.type,status.kind});
  const auto age=start==statusStarted_.end()?650:clock_.elapsed()-start->second;
  const double scale=age<650?1.0+0.15*std::sin(3.141592653589793*age/650.0):1.0;
  painter.save();painter.translate(center);painter.scale(scale,scale);
  painter.setPen(QPen(QColor(8,8,8,240),3,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
  painter.setBrush(QColor(24,20,16,230));painter.drawEllipse(QPointF(),8,8);
  painter.setBrush(Qt::NoBrush);painter.setPen(QPen(colour,1.8,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
  QPainterPath icon;
  if(returning){
   icon.moveTo(4,4);icon.cubicTo(-5,7,-7,-3,0,-3);icon.lineTo(4,-3);
   icon.moveTo(1,-6);icon.lineTo(4,-3);icon.lineTo(1,0);
  }else{
   // Two separated shield halves encode retreat even without color.
   icon.moveTo(-1,-5);icon.lineTo(-5,-3);icon.lineTo(-4,2);icon.lineTo(-1,5);
   icon.moveTo(1,5);icon.lineTo(4,2);icon.lineTo(5,-3);icon.lineTo(1,-5);
   icon.moveTo(1,-5);icon.lineTo(-1,-1);icon.lineTo(2,1);icon.lineTo(0,5);
  }
  painter.drawPath(icon);painter.restore();
  const QRectF hit(center-QPointF(11,11),QSizeF(22,22));
  if(status.selected||(viewport_.underMouse()&&hit.contains(cursor))){
   const QString label=statusLabel(status);
   QFont font=painter.font();font.setPixelSize(12);painter.setFont(font);const QFontMetricsF metrics(font);
   const QSizeF size(metrics.horizontalAdvance(label)+10,metrics.height()+6);
   double x=center.x()+12;if(x+size.width()>world.right())x=center.x()-12-size.width();
   x=qMax(world.left(),x);const double y=qMax(world.top(),qMin(center.y()-size.height()/2,world.bottom()-size.height()));
   const QRectF box(QPointF(x,y),size);painter.setPen(QPen(colour,1));painter.setBrush(QColor(18,14,10,235));painter.drawRoundedRect(box,3,3);
   painter.setPen(QColor(255,245,220));painter.drawText(box.adjusted(5,3,-5,-3),Qt::AlignVCenter|Qt::AlignLeft,label);
  }
 }
}

QString OrderLinesOverlay::statusLabel(const CreatureStatus& status){
 if(status.kind==MNM_CREATURE_RETURN)return QStringLiteral("Returning to position");
 if(status.kind==MNM_CREATURE_ESCAPE)return QStringLiteral("Escaping danger");
 if(status.kind!=MNM_CREATURE_RETREAT)return {};
 QString label=QStringLiteral("Retreating");
 if(status.targetType){const auto target=creatureTypeTitle(status.targetType-1);if(!target.isEmpty())label+=" from "+target;}
 return label;
}
