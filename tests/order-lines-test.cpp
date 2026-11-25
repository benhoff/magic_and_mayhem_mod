#include "order_lines_overlay.hpp"
#include "order_lines_frame.hpp"
#include "gl_viewport.hpp"
#include <QApplication>
#include <QEventLoop>
#include <QPainter>
#include <QTemporaryDir>
#include <QTimer>
#include <cstdio>
#include <algorithm>
#include <stdexcept>
#include <QCursor>
struct OrderLinesOverlayTestAccess {
 static QString label(const CreatureStatus& s){return OrderLinesOverlay::statusLabel(s);}
 static bool pulsing(const OrderLinesOverlay& o){return o.pulseTimer_.isActive();}
 static qint64 start(const OrderLinesOverlay& o){return o.statusStarted_.begin()->second;}
};
namespace {
unsigned checks=0;
void check(bool v,const char* message){if(!v)throw std::runtime_error(message);++checks;}
void wait(int ms){QEventLoop loop;QTimer::singleShot(ms,&loop,&QEventLoop::quit);loop.exec();}
bool coloured(QColor c,unsigned kind){return kind==1?c.blue()>c.red()+60:kind==2?c.red()>c.green()+60:c.green()>c.red()+50;}
}
int main(int argc,char** argv){
 QSurfaceFormat format;format.setVersion(3,3);format.setProfile(QSurfaceFormat::CoreProfile);QSurfaceFormat::setDefaultFormat(format);
 QApplication app(argc,argv);
 try{
  constexpr std::uint64_t nonce=0x123456780000004dull;
  QTemporaryDir dir;OrderLinesFrameCapture capture(dir.filePath("orders"));
  check(!capture.capture(1,nonce,{640,480})&&!QFile::exists(dir.filePath("orders")),"early reader does not create or truncate producer file");
  OrderLinesChannel channel;check(channel.create(dir.filePath("orders")),"create ring");
  QFile writer(dir.filePath("orders"));check(writer.open(QIODevice::ReadWrite),"open peer");
  auto* root=reinterpret_cast<unsigned*>(writer.map(0,MNM_ORDER_PRESENT_BYTES));check(root,"map peer");
  auto slot=[&](std::uint64_t generation){return root+MNM_ORDER_PRESENT_HEADER+(generation%MNM_ORDER_PRESENT_SLOTS)*MNM_ORDER_PRESENT_FRAME_WORDS;};
  auto publish=[&](std::uint64_t generation,int offset=0,unsigned kind=1,unsigned w=640,unsigned h=480){
   auto* p=slot(generation);p[4]+=1;for(unsigned i=5;i<MNM_ORDER_PRESENT_FRAME_WORDS;++i)p[i]=0;
   p[5]=1;p[6]=7;p[7]=1;p[8]=w;p[9]=h;p[12]=w;p[13]=h-80;p[16]=w;p[17]=h-80;p[25]=w;p[26]=h-80;
   p[29]=unsigned(generation);p[30]=unsigned(generation>>32);p[31]=unsigned(nonce);p[32]=unsigned(nonce>>32);
   p[40]=1;p[41]=kind;p[42]=100+offset;p[43]=100;p[44]=300+offset;p[45]=100;p[4]+=1;
  };
  check(!channel.read(1,nonce),"unpublished unavailable");publish(1);check(channel.read(1,nonce)->lines.size()==1,"exact identity available");
  check(!channel.read(2,nonce)&&!channel.read(1,nonce+1)&&!channel.read(0,nonce),"other generation/session/zero refused");
  auto* p=slot(1);p[4]|=1;check(!channel.read(1,nonce),"torn refuses");p[4]+=1;
  p[34]=1;check(!channel.read(1,nonce),"reserved refuses");p[34]=0;
  p[40]=257;check(!channel.read(1,nonce),"slot refuses");p[40]=1;
  p[41]=4;check(!channel.read(1,nonce),"kind refuses");p[41]=1;
  p[7]=2;for(unsigned i=0;i<6;++i)p[46+i]=p[40+i];check(!channel.read(1,nonce),"duplicate refuses");publish(1);
  p[46]=1;check(!channel.read(1,nonce),"unused rows refuse");publish(1);
  check(channel.read(1,nonce).has_value(),"exact frame available");wait(280);check(channel.read(1,nonce).has_value(),"immutable frame does not expire by wall clock");publish(1);
  GlViewport viewport;viewport.resize(960,800);viewport.show();viewport.activateWindow();viewport.setFocus();wait(100);
  OrderLinesOverlay overlay(viewport);bool enabled=true;overlay.enabled=[&]{return enabled;};
  auto frame=[&](std::uint64_t generation,int offset=0,unsigned w=640,unsigned h=480){
   QImage image(int(w),int(h),QImage::Format_RGB32);image.fill(Qt::black);
   {QPainter painter(&image);painter.fillRect(97+offset,97,7,7,Qt::white);}
   const auto orders=capture.capture(generation,nonce,{int(w),int(h)});viewport.setFrame(image,generation,nonce);overlay.setFrame(orders);
  };
  auto pixels=[&]{viewport.repaint();auto image=viewport.grabFramebuffer();check(viewport.error().isEmpty()&&!image.isNull(),"paint succeeded");return image;};
  auto point=[&](int x,int y){const auto r=viewport.imageRect();const auto ratio=viewport.devicePixelRatioF();return QPoint(qRound((r.left()+x*r.width()/viewport.frameSize().width())*ratio),qRound((r.top()+y*r.height()/viewport.frameSize().height())*ratio));};
  auto lineAt=[&](const QImage& image,int x,int y,unsigned kind){bool found=false;auto middle=point(x,y);for(int dx=-4;dx<=4;++dx)for(int dy=-3;dy<=3;++dy)found|=coloured(image.pixelColor(middle+QPoint(dx,dy)),kind);return found;};
  frame(1);wait(100);
  for(unsigned kind=1;kind<=3;++kind){publish(10+kind,0,kind);frame(10+kind);auto image=pixels();check(lineAt(image,200,100,kind),"same-paint scaled line colour");
   const auto end=point(300,100);unsigned marked=0;for(int x=-9;x<=9;++x)for(int y=-9;y<=9;++y)marked+=coloured(image.pixelColor(end+QPoint(x,y)),kind);check(marked>12,"endpoint marker painted");}
  publish(20);p=slot(20);p[43]=450;p[45]=450;frame(20);check(!lineAt(pixels(),200,450,1),"HUD clipped");
  // Reproduce camera motion: newer observations must never move an old image's
  // arrow, and a newly picked-up image must not wait for a timer or swap.
  publish(1);publish(2,180);frame(1);auto image=pixels();check(lineAt(image,150,100,1)&&!lineAt(image,430,100,1),"new observation cannot lead displayed character");
  frame(2,180);image=pixels();check(lineAt(image,430,100,1)&&!lineAt(image,150,100,1),"new frame and arrow move together immediately");
  frame(3,50);check(!lineAt(pixels(),200,100,1),"missing frame never reuses previous arrow");publish(3,50);frame(3,50);check(lineAt(pixels(),200,100,1),"late matching observation can be captured for repeated image");
  publish(1);frame(1);const auto held=capture.capture(1,nonce,{640,480});
  wait(650);check(lineAt(pixels(),200,100,1),"held frame line survives repeated paints beyond old expiry");
  publish(1+MNM_ORDER_PRESENT_SLOTS,100);check(!channel.read(1,nonce),"overwritten ring refuses old identity");
  check(lineAt(pixels(),200,100,1),"already captured frame survives ring reuse");frame(1);
  check(capture.capture(1,nonce,{640,480})==held&&lineAt(pixels(),200,100,1),"repeated completed PRESENT retains owned copy after ring reuse");
  frame(1+MNM_ORDER_PRESENT_SLOTS,100);check(lineAt(pixels(),350,100,1)&&!lineAt(pixels(),150,100,1),"next image gets its own arrow");
  overlay.setFrame(held);check(!lineAt(pixels(),200,100,1),"wrong frame snapshot cannot draw");
  check(!capture.capture(17,nonce+1,{640,480}),"session change clears captured copy");
  const std::uint64_t large=(1ull<<32)+5;publish(large);frame(large);check(lineAt(pixels(),200,100,1),"64-bit generation/session matching");
  publish(large);{QImage unidentified(640,480,QImage::Format_RGB32);unidentified.fill(Qt::black);viewport.setFrame(unidentified);}check(!lineAt(pixels(),200,100,1),"unidentified image clears decoration");
  publish(4,0,1,800,600);frame(4);check(!lineAt(pixels(),200,100,1),"canvas mismatch hides");frame(4,0,800,600);check(lineAt(pixels(),200,100,1),"800 canvas accepted");
  viewport.resize(800,600);publish(4,0,1,800,600);check(lineAt(pixels(),200,100,1),"resize follows painted image");
  publish(5,0,1,800,600);auto* f=slot(5);f[4]+=1;f[7]=0;for(unsigned i=40;i<MNM_ORDER_PRESENT_FRAME_WORDS;++i)f[i]=0;f[4]+=1;frame(5,0,800,600);check(!lineAt(pixels(),200,100,1),"next deselected frame clears old lines");
  publish(6,0,1,800,600);frame(6,0,800,600);check(lineAt(pixels(),200,100,1),"fresh frame visible");
  enabled=false;check(!lineAt(pixels(),200,100,1),"inactive session/menu hides cached lines");
  enabled=true;check(lineAt(pixels(),200,100,1),"same immutable image can resume");
  // Exercise actual painted group geometry through the unchanged wire decoder.
  // The two individual rays are deliberately far from their shared center ray.
  std::uint64_t groupGeneration=40;
  auto groupFrame=[&](const std::vector<OrderLine>& rows){
   const auto generation=++groupGeneration;publish(generation);auto* packet=slot(generation);
   packet[4]+=1;packet[7]=unsigned(rows.size());
   for(unsigned i=40;i<MNM_ORDER_PRESENT_FRAME_WORDS;++i)packet[i]=0;
   for(unsigned i=0;i<rows.size();++i){const auto& row=rows[i];auto* r=packet+40+i*6;
    r[0]=row.slot;r[1]=row.kind;r[2]=unsigned(row.from.x());r[3]=unsigned(row.from.y());r[4]=unsigned(row.to.x());r[5]=unsigned(row.to.y());}
   packet[4]+=1;frame(generation);return pixels();
  };
  for(unsigned kind=1;kind<=3;++kind){
   image=groupFrame({{1,kind,{100,100},{500,200}},{2,kind,{100,300},{500,200}}});
   check(lineAt(image,200,200,kind),"shared order draws a line from group center");
   check(!lineAt(image,200,125,kind)&&!lineAt(image,200,275,kind),"shared order removes individual creature rays");
   check(lineAt(image,100,200,kind),"shared line starts at group center");
  }
  image=groupFrame({{1,1,{100,100},{500,200}},{2,1,{100,300},{500,200}},
                    {3,1,{100,300},{500,340}},{4,1,{100,380},{500,340}}});
  check(lineAt(image,200,200,1)&&lineAt(image,200,340,1),"different destinations retain separate subgroup lines");
  check(!lineAt(image,200,125,1)&&!lineAt(image,200,275,1),"mixed destination selection still suppresses individual rays");
  image=groupFrame({{1,1,{100,100},{500,200}},{2,1,{100,300},{500,200}},
                    {3,2,{100,80},{500,200}},{4,2,{100,120},{500,200}}});
  check(lineAt(image,200,200,1)&&lineAt(image,200,125,2),"different order kinds at same destination remain separate");
  std::vector<OrderLine> many;
  for(unsigned i=0;i<256;++i)many.push_back({i+1,1,{100,i%2?320:80},{500,200}});
  image=groupFrame(many);check(lineAt(image,200,200,1)&&!lineAt(image,200,110,1),"all256 selected creatures collapse to one center line");
  std::reverse(many.begin(),many.end());const auto reversed=groupFrame(many);
  check(image==reversed,"group rendering independent of creature iteration order");
  check(capture.capture(groupGeneration,nonce,{640,480})->lines.size()==256,"presentation grouping leaves observed snapshot intact");
  image=groupFrame({{1,1,{-100,100},{500,200}},{2,1,{100,300},{500,200}}});
  check(lineAt(image,20,200,1)&&!lineAt(image,200,160,1),"offscreen members contribute to center before clipping");
  image=groupFrame({{1,1,{100,100},{500,200}}});
  check(lineAt(image,200,125,1)&&!lineAt(image,200,200,1),"single remaining creature restores its own line");
  const auto single=capture.capture(groupGeneration,nonce,{640,480});
  overlay.setFrame({});check(!lineAt(pixels(),200,125,1),"empty snapshot clears grouped geometry");
  overlay.setFrame(single);check(lineAt(pixels(),200,125,1),"restored immutable snapshot rebuilds geometry");
  image=groupFrame({});check(!lineAt(image,200,125,1)&&!lineAt(image,200,200,1),"empty selection clears grouped geometry");
  auto statusFrame=[&](std::uint64_t generation,unsigned kind=1,int offset=0,bool selected=false){
   publish(generation);auto* packet=slot(generation);packet[7]=0;
   for(unsigned i=40;i<MNM_ORDER_PRESENT_FRAME_WORDS;++i)packet[i]=0;
   packet[33]=1;auto* row=packet+MNM_ORDER_PRESENT_STATUS_OFFSET;
   row[0]=1;row[1]=kind;row[2]=200+offset;row[3]=180;row[4]=selected;row[5]=1;row[6]=kind==1?19:0;
  };
  auto amberAt=[&](const QImage& img,int x,int y){
   const auto p=point(x,y);unsigned n=0;for(int dx=-12;dx<=12;++dx)for(int dy=-12;dy<=12;++dy){const auto q=p+QPoint(dx,dy);if(!img.rect().contains(q))continue;auto c=img.pixelColor(q);n+=c.red()>180&&c.green()>110&&c.blue()<110;}return n>8;
  };
  for(unsigned kind=1;kind<=3;++kind){CreatureStatus status{1,kind,1,0,{200,180},true};
   const auto label=OrderLinesOverlayTestAccess::label(status);
   check(label==(kind==1?"Retreating":kind==2?"Escaping danger":"Returning to position")&&!label.contains("Afraid"),"labels reflect state without inventing fear cause");}
  check(OrderLinesOverlayTestAccess::label({1,1,1,19,{200,180},true})=="Retreating from Dragon","visible threat type appears in explanation");
  statusFrame(80);check(channel.read(80,nonce)->statuses.size()==1,"decode status without selected order lines");
  auto* statusPacket=slot(80);auto* statusRow=statusPacket+MNM_ORDER_PRESENT_STATUS_OFFSET;
  for(unsigned index:{0u,1u,4u,5u,6u,7u}){const auto old=statusRow[index];statusRow[index]=index==0?257:index==1?4:index==4?2:index==5?27:index==6?28:1;
   check(!channel.read(80,nonce),"malformed status row refuses");statusRow[index]=old;}
  statusPacket[33]=257;check(!channel.read(80,nonce),"status count overflow refuses");statusPacket[33]=1;
  statusRow[8]=1;check(!channel.read(80,nonce),"unused status rows refuse");statusRow[8]=0;
  statusPacket[33]=2;for(unsigned i=0;i<8;++i)statusRow[8+i]=statusRow[i];check(!channel.read(80,nonce),"duplicate status slot refuses");statusFrame(80);
  root[2]=2;check(!channel.read(80,nonce),"old wire version refuses");root[2]=3;
  frame(80);image=pixels();check(amberAt(image,200,148),"unselected retreat paints amber shield above creature");
  check(OrderLinesOverlayTestAccess::pulsing(overlay),"new state starts one bounded pulse");
  const auto started=OrderLinesOverlayTestAccess::start(overlay);
  wait(700);check(!OrderLinesOverlayTestAccess::pulsing(overlay)&&amberAt(pixels(),200,148),"pulse ends with steady badge on held frame");
  const auto steady=pixels();wait(70);check(pixels()==steady,"steady badge does not keep animating");
  statusFrame(81,1,140);check(amberAt(pixels(),200,148)&&!amberAt(pixels(),340,148),"new status observation cannot lead old camera image");
  frame(81);image=pixels();check(amberAt(image,340,148)&&!amberAt(image,200,148),"badge moves with matching camera image");
  check(OrderLinesOverlayTestAccess::start(overlay)==started&&!OrderLinesOverlayTestAccess::pulsing(overlay),"same state in next frame does not restart pulse");
  publish(81+MNM_ORDER_PRESENT_SLOTS);frame(81);check(amberAt(pixels(),340,148),"held badge survives ring overwrite");
  frame(82);check(!amberAt(pixels(),340,148),"new image missing metadata clears badge");
  statusFrame(83,1,0,true);frame(83);image=pixels();
  const auto whiteText=[&](const QImage& img){unsigned n=0;const auto left=point(225,142),right=point(355,158);for(int x=left.x();x<right.x();++x)for(int y=left.y();y<right.y();++y){const auto c=img.pixelColor(x,y);n+=c.red()>150&&c.green()>140&&c.blue()>120;}return n;};
  check(whiteText(image)>20,"selected creature shows readable state explanation");
  const auto preview=qEnvironmentVariable("MNM_STATUS_PREVIEW");if(!preview.isEmpty())check(image.save(preview),"save status preview");
  statusFrame(84);frame(84);wait(700);image=pixels();check(whiteText(image)==0,"unselected creature keeps compact badge");
  const QPoint localBadge(int(viewport.imageRect().left()+200*viewport.imageRect().width()/640),int(viewport.imageRect().top()+148*viewport.imageRect().height()/480));
  QCursor::setPos(viewport.mapToGlobal(localBadge));wait(70);check(whiteText(pixels())>20,"hovering badge reveals state explanation without consuming input");
  QCursor::setPos(viewport.mapToGlobal(QPoint(5,5)));wait(70);
  statusFrame(85,3);frame(85);wait(700);image=pixels();check(!amberAt(image,200,148),"returning has distinct neutral arrow color");
  const auto center=point(200,148);unsigned neutral=0;for(int x=-10;x<=10;++x)for(int y=-10;y<=10;++y){const auto c=image.pixelColor(center+QPoint(x,y));neutral+=c.blue()>150&&c.red()>100;}check(neutral>8,"return arrow is visible without amber retreat color");
  statusFrame(86,2);frame(86);check(amberAt(pixels(),200,148),"escape state also receives amber danger badge");
  enabled=false;check(!amberAt(pixels(),200,148),"inactive session hides status badges");enabled=true;
  statusFrame(87);auto* offscreen=slot(87)+MNM_ORDER_PRESENT_STATUS_OFFSET;offscreen[2]=unsigned(-30);frame(87);
  check(!amberAt(pixels(),9,148),"offscreen creature does not acquire edge badge");
  statusFrame(88);auto* tiny=slot(88);tiny[12]=tiny[13]=tiny[16]=tiny[17]=tiny[25]=tiny[26]=10;
  tiny[MNM_ORDER_PRESENT_STATUS_OFFSET+2]=tiny[MNM_ORDER_PRESENT_STATUS_OFFSET+3]=5;frame(88);
  check(!amberAt(pixels(),5,5),"tiny World rectangle omits badges without invalid clamp bounds");
  publish(6,0,1,800,600);frame(6,0,800,600);
  writer.unmap(reinterpret_cast<uchar*>(root));channel.close();check(!channel.read(6,nonce),"closed source unavailable");
  check(lineAt(pixels(),200,100,1),"owned data remains usable after source closes");
  enabled=false;check(!lineAt(pixels(),200,100,1),"session shutdown hides retained values");
  std::printf("{\"success\":true,\"checks\":%u,\"same_paint_frame_pairing\":true,\"held_frame_no_expiry\":true,\"ring_reuse_retained\":true}\n",checks);return 0;
 }catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}
}
