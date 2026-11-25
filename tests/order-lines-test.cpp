#include "order_lines_overlay.hpp"
#include "gl_viewport.hpp"
#include <QApplication>
#include <QEventLoop>
#include <QKeyEvent>
#include <QPainter>
#include <QTemporaryDir>
#include <QTimer>
#include <cstdio>
#include <stdexcept>
namespace {
unsigned checks=0;
void check(bool v,const char* message){if(!v)throw std::runtime_error(message);++checks;}
void wait(int ms){QEventLoop loop;QTimer::singleShot(ms,&loop,&QEventLoop::quit);loop.exec();}
bool coloured(QColor c,unsigned kind){return c.alpha()>80&&(kind==1?c.blue()>c.red()+60:kind==2?c.red()>c.green()+60:c.green()>c.red()+50);}
}
int main(int argc,char** argv){
 QApplication app(argc,argv);
 try{
  QTemporaryDir dir;OrderLinesChannel channel;check(channel.create(dir.filePath("orders")),"create channel");
  QFile writer(dir.filePath("orders"));check(writer.open(QIODevice::ReadWrite),"open peer");
  auto* p=reinterpret_cast<unsigned*>(writer.map(0,MNM_ORDER_LINES_BYTES));check(p,"map peer");
  auto publish=[&](unsigned w=640,unsigned h=480){
   p[4]+=1;for(unsigned i=5;i<MNM_ORDER_LINES_WORDS;++i)p[i]=0;
   p[5]=1;p[6]=7;p[7]=1;p[8]=w;p[9]=h;p[12]=w;p[13]=h-80;p[16]=w;p[17]=h-80;p[25]=w;p[26]=h-80;
   p[32]=1;p[33]=1;p[34]=100;p[35]=100;p[36]=300;p[37]=100;p[4]+=1;
  };
  check(!channel.read(),"unpublished unavailable");publish();check(channel.read()->lines.size()==1,"valid publication");
  p[4]|=1;check(!channel.read(),"torn refuses");p[4]+=1;
  p[29]=1;check(!channel.read(),"reserved refuses");p[29]=0;
  p[32]=257;check(!channel.read(),"slot refuses");p[32]=1;
  p[33]=4;check(!channel.read(),"kind refuses");p[33]=1;
  p[7]=2;for(unsigned i=0;i<6;++i)p[38+i]=p[32+i];check(!channel.read(),"duplicate refuses");publish();
  p[38]=1;check(!channel.read(),"unused rows refuse");publish();
  check(channel.read().has_value(),"fresh interval begins");wait(280);check(!channel.read(),"stale expires");publish();
  GlViewport viewport;viewport.resize(960,800);viewport.show();viewport.activateWindow();viewport.setFocus();wait(100);
  QImage frame(640,480,QImage::Format_RGB32);frame.fill(Qt::black);viewport.setFrame(frame);wait(120);
  OrderLinesOverlay overlay(viewport);overlay.state=[&]{return channel.read();};publish();overlay.refresh();
  check(overlay.isVisible(),"selected active order visible");check(overlay.testAttribute(Qt::WA_TransparentForMouseEvents)&&overlay.focusPolicy()==Qt::NoFocus,"overlay passes input");
  auto pixels=[&]{QImage image(overlay.size(),QImage::Format_ARGB32_Premultiplied);image.fill(Qt::transparent);overlay.render(&image);return image;};
  auto point=[&](int x,int y){auto r=viewport.imageRect();return QPoint(qRound(r.left()+x*r.width()/640),qRound(r.top()+y*r.height()/480));};
  for(unsigned kind=1;kind<=3;++kind){publish();p[33]=kind;overlay.refresh();auto image=pixels();auto middle=point(200,100);bool found=false;
   for(int x=-4;x<=4;++x)for(int y=-3;y<=3;++y)found|=coloured(image.pixelColor(middle+QPoint(x,y)),kind);
   check(found,"scaled line has order colour");
   const auto end=point(300,100);unsigned marked=0;for(int x=-9;x<=9;++x)for(int y=-9;y<=9;++y)marked+=coloured(image.pixelColor(end+QPoint(x,y)),kind);check(marked>12,"endpoint marker painted");
  }
  publish();p[35]=450;p[37]=450;overlay.refresh();auto image=pixels();check(image.pixelColor(point(200,450)).alpha()==0,"HUD clipped");
  publish();overlay.refresh();QKeyEvent key(QEvent::KeyPress,Qt::Key_Left,Qt::NoModifier);QApplication::sendEvent(&viewport,&key);overlay.refresh();check(!overlay.isVisible(),"camera input invalidates old sequence");publish();overlay.refresh();check(overlay.isVisible(),"new publication restores line");
  publish(800,600);overlay.refresh();check(!overlay.isVisible(),"canvas mismatch hides");
  frame=QImage(800,600,QImage::Format_RGB32);frame.fill(Qt::black);viewport.setFrame(frame);wait(80);publish(800,600);overlay.refresh();check(overlay.isVisible(),"800 canvas accepted");
  viewport.resize(800,600);wait(50);publish(800,600);overlay.refresh();check(overlay.geometry()==viewport.rect(),"resize follows viewport");
  publish(800,600);p[7]=0;for(unsigned i=32;i<MNM_ORDER_LINES_WORDS;++i)p[i]=0;overlay.refresh();check(!overlay.isVisible(),"deselection hides");
  publish(800,600);overlay.refresh();wait(280);overlay.refresh();check(!overlay.isVisible(),"stale UI hides");
  writer.unmap(reinterpret_cast<uchar*>(p));channel.close();check(!channel.read(),"closed unavailable");
  std::printf("{\"success\":true,\"checks\":%u}\n",checks);return 0;
 }catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}
}
