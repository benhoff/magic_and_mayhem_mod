#include "live_storage_menu_controller.hpp"
#include "../protocols/include/mnm/menu_v13.h"
#include <QApplication>
#include <QTemporaryDir>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QtEndian>
#include <QVBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QMouseEvent>
#include <cstdio>
#include <cstdlib>
#include <cstring>
static void check(bool ok,int line){if(!ok){std::fprintf(stderr,"Storage bridge failed at %d\n",line);std::exit(1);}}
#define require(v) check((v),__LINE__)
struct LiveMenuSessionTestAccess {
 static MenuBridge& initialize(LiveMenuSession& s,const QString& path){s.bridge_=std::make_unique<MenuBridge>();require(s.bridge_->create(path,false,false,false,false,false,false,false,false,false,false,false,true));s.active_=true;s.clock_.start();return *s.bridge_;}
 static void poll(LiveMenuSession& s){s.poll();}
 static bool original(const LiveMenuSession& s){return s.inBattle_;}
 static void refusedRestart(LiveMenuSession& s){s.preparing_=true;require(!s.start());s.preparing_=false;}
 static void expire(LiveMenuSession& s){s.lastState_=-MNM_MENU_V1_LEASE_MS-1;}
 static void overdue(LiveMenuSession& s){s.requestedAt_=s.clock_.elapsed()-10001;}
 static void drained(LiveMenuSession& s){s.miniDrainUntil_=s.clock_.elapsed();}
 static void expireIntent(LiveMenuSession& s){s.deferredMenuRequestAt_=-501;}
};
static void publicationRaceChecks(){
 // A physical button's callback may overlap an original seqlock publication.
 // No wire request exists until the exact same menu owner is readable again.
 for(int kind=0;kind<3;++kind)for(int variant=0;variant<7;++variant){
  QTemporaryDir root;LiveMenuSession session("/unused");const auto path=root.filePath("publication.bin");auto& bridge=LiveMenuSessionTestAccess::initialize(session,path);
  QFile peer(path);require(peer.open(QIODevice::ReadWrite));auto* bytes=peer.map(0,MNM_MENU_V13_SIZE);require(bytes);
  auto put=[&](int word,quint32 v){qToLittleEndian(v,bytes+word*4);};auto get=[&](int word){return qFromLittleEndian<quint32>(bytes+word*4);};
  const auto screen=kind==0?3u:kind==1?25u:13u;quint32 sequence=0;
  auto state=[&](quint32 generation,quint32 thread=123){
   sequence|=1u;put(32,sequence);put(33,generation);put(34,screen);put(35,1);put(36,0);put(37,MNM_MENU_OK);put(38,thread);
   if(kind==2){const quint32 fields[]={13,17,6,5,0,0,0,0};for(int i=0;i<8;++i)put(MNM_MENU_V13_STORAGE/4+i,fields[i]);}
   put(32,++sequence);
  };
  int accepted=0,refused=0,failures=0;
  auto observed=[&](quint32,bool ok,const QString&,const MenuBridge::State&){if(ok)++accepted;else ++refused;};
  session.requestObserved=observed;session.storageRequestObserved=observed;session.failed=[&](const QString&){++failures;};
  state(10);LiveMenuSessionTestAccess::poll(session);
  put(32,++sequence); // Hold the original publication open through the click.
  QString name="owned-save";
  auto click=[&]{return kind==2?session.requestStorage(MNM_MENU_STORAGE_ACCEPT,0,name):session.request(kind==0?MNM_MENU_OPEN_QUICK:MNM_MENU_MAP_OK,kind==1?1:0);};
  require(click());require(!get(7)&&!accepted);require(!click());require(refused==1);
  name="changed-after-click";
  if(variant==0||variant==4){
   LiveMenuSessionTestAccess::poll(session);require(!get(7)&&!accepted&&!failures);
   if(variant==4){session.setMediaActive(true);put(32,++sequence);LiveMenuSessionTestAccess::poll(session);require(!get(7));session.setMediaActive(false);}
   else put(32,++sequence);
  }else if(variant==1)state(11); // Changed generation never inherits the intent.
  else if(variant==2)state(10,124); // Nor does a different original thread.
  else if(variant==3)LiveMenuSessionTestAccess::expireIntent(session);
  else if(variant==5){put(32,++sequence);bridge.retire();}
  else {put(32,++sequence);put(35,0);} // Stable loss of readiness is a refusal.
  LiveMenuSessionTestAccess::poll(session);
  if(variant==0||variant==4){
   require(get(7)==1&&accepted==1&&!failures);
   if(kind==2)require(std::strcmp(reinterpret_cast<char*>(bytes+MNM_MENU_V13_HOST_NAME),"owned-save")==0);
   LiveMenuSessionTestAccess::poll(session);require(get(7)==1&&accepted==1);
  }else require(get(7)==0&&accepted==0&&failures==1);
  peer.unmap(bytes);
 }
}
static int physicalPublicationChecks(QApplication& app,const QString& output){
 QTemporaryDir root;QWidget window;window.setWindowTitle("Magic & Mayhem Workshop");window.resize(640,360);
 QVBoxLayout layout(&window);std::array<QPushButton*,3> buttons{};
 std::array<std::unique_ptr<LiveMenuSession>,3> sessions;std::array<std::unique_ptr<QFile>,3> peers;
 std::array<uchar*,3> mappings{};int phase=0;bool failed=false;QJsonArray receipts;
 struct MouseWitness:QObject{
  int presses=0,releases=0;
  bool eventFilter(QObject*,QEvent* e)override{
   if(e->spontaneous()&&e->type()==QEvent::MouseButtonPress)++presses;
   if(e->spontaneous()&&e->type()==QEvent::MouseButtonRelease)++releases;
   return false;
  }
 } mouse;
 auto write=[&]{QFile f(output);require(f.open(QIODevice::WriteOnly));f.write(QJsonDocument(QJsonObject{{"phase",phase},{"success",phase==3&&!failed},{"failed",failed},{"physical_presses",mouse.presses},{"physical_releases",mouse.releases},{"receipts",receipts}}).toJson());require(f.flush());};
 for(int i=0;i<3;++i){
  sessions[i]=std::make_unique<LiveMenuSession>("/unused");auto& session=*sessions[i];
  const auto path=root.filePath(QString("physical-%1.bin").arg(i));LiveMenuSessionTestAccess::initialize(session,path);
  peers[i]=std::make_unique<QFile>(path);require(peers[i]->open(QIODevice::ReadWrite));auto* bytes=peers[i]->map(0,MNM_MENU_V13_SIZE);require(bytes);mappings[i]=bytes;
  auto put=[bytes](int word,quint32 v){qToLittleEndian(v,bytes+word*4);};
  put(32,1);put(33,10);put(34,i==0?3:i==1?25:13);put(35,1);put(37,MNM_MENU_OK);put(38,123);
  if(i==2){const quint32 fields[]={13,17,6,5,0,0,0,0};for(int n=0;n<8;++n)put(MNM_MENU_V13_STORAGE/4+n,fields[n]);}
  put(32,2);LiveMenuSessionTestAccess::poll(session);
  auto* button=new QPushButton(i==0?"Main action":i==1?"Map action":"Save action",&window);buttons[i]=button;button->setEnabled(i==0);button->installEventFilter(&mouse);layout.addWidget(button);
  QObject::connect(button,&QPushButton::pressed,&window,[put]{put(32,3);});
  QObject::connect(button,&QPushButton::clicked,&window,[&,i,put]{
   require(phase==i);auto& current=*sessions[i];
   const bool accepted=i==2?current.requestStorage(MNM_MENU_STORAGE_ACCEPT,0,"physical-save"):current.request(i==0?MNM_MENU_OPEN_QUICK:MNM_MENU_MAP_OK,i==1?1:0);
   receipts.append(QJsonObject{{"action",i},{"accepted_intent",accepted},{"request_before_stable",int(qFromLittleEndian<quint32>(mappings[i]+28))}});write();
   QTimer::singleShot(30,&window,[&,i,put,accepted]{
    put(32,4);auto& current=*sessions[i];LiveMenuSessionTestAccess::poll(current);LiveMenuSessionTestAccess::poll(current);
    const auto request=qFromLittleEndian<quint32>(mappings[i]+28);
    if(!accepted||request!=1){failed=true;write();app.exit(1);return;}
    buttons[i]->setEnabled(false);++phase;if(phase<3)buttons[phase]->setEnabled(true);write();if(phase==3)app.quit();
   });
  });
 }
 window.show();QTimer::singleShot(0,&window,write);QTimer::singleShot(15000,&window,[&]{failed=true;write();app.exit(1);});
 const int code=app.exec();for(int i=0;i<3;++i)peers[i]->unmap(mappings[i]);return code;
}
static void miniAdmissionChecks(){
 for(int variant=0;variant<7;++variant){
  QTemporaryDir root;LiveMenuSession session("/unused");const auto path=root.filePath("mini.bin");LiveMenuSessionTestAccess::initialize(session,path);
  QFile peer(path);require(peer.open(QIODevice::ReadWrite));auto* bytes=peer.map(0,MNM_MENU_V13_SIZE);require(bytes);
  auto put=[&](int word,quint32 value){qToLittleEndian(value,bytes+word*4);};auto get=[&](int word){return qFromLittleEndian<quint32>(bytes+word*4);};
  auto state=[&](quint32 generation,quint32 screen=17){put(32,get(32)+1);put(33,generation);put(34,screen);put(35,1);put(37,MNM_MENU_OK);put(38,123);
   const quint32 mini[]={0,0,5,2,31,5,2,0};for(int i=0;i<8;++i)put(MNM_MENU_V4_MINI/4+i,mini[i]);put(32,get(32)+1);};
  if(variant==6){
   int failures=0;
   session.failed=[&](const QString&){++failures;};
   state(1);LiveMenuSessionTestAccess::poll(session);
   require(session.requestMini(MNM_MENU_MINI_QUIT));
   LiveMenuSessionTestAccess::expire(session);
   session.renderingProgress(0,true);
   LiveMenuSessionTestAccess::poll(session);
   require(!failures && get(7)==1 && !session.requestMini(MNM_MENU_MINI_QUIT));
   put(36,1);state(2);LiveMenuSessionTestAccess::poll(session);
   require(!failures && LiveMenuSessionTestAccess::original(session));
   peer.unmap(bytes);continue;
  }
  int accepted=0,rejected=0;QString reason;
  session.miniRequestObserved=[&](quint32 action,bool ok,const QString& why,const MenuBridge::State& s){require(action==MNM_MENU_MINI_SAVE&&s.screen==17);if(ok)++accepted;else ++rejected;reason=why;};
  state(1);LiveMenuSessionTestAccess::poll(session);
  if(variant==1)state(2); // Original generation changes before the GUI click.
  if(variant==2)LiveMenuSessionTestAccess::expire(session); // Expensive GUI work ages the lease.
  if(variant==3)require(session.requestMini(MNM_MENU_MINI_SAVE));
  if(variant==4)session.setMediaActive(true);
  if(variant==5)state(2,3); // Original owner leaves Mini before the click.
  require(session.requestMini(MNM_MENU_MINI_SAVE)==(variant==0));
  require(accepted==(variant==0||variant==3?1:0)&&rejected==(variant==0?0:1));
  require(get(7)==(accepted?1u:0u)); // Refusal must publish no request ID.
  if(variant==1||variant==5)require(reason=="wire readiness or generation changed");
  if(variant==2)require(reason=="host lease expired");
  if(variant==3||variant==4)require(reason=="host ownership");
  if(variant==1||variant==2){state(3);LiveMenuSessionTestAccess::poll(session);require(session.requestMini(MNM_MENU_MINI_SAVE)&&get(7)==1&&accepted==1);}
  peer.unmap(bytes);
 }
}
static void storageOpeningChecks(){
 for(const auto action:{MNM_MENU_MINI_LOAD,MNM_MENU_MINI_SAVE})for(int variant=0;variant<11;++variant){
  QTemporaryDir root;LiveMenuSession session("/unused");const auto path=root.filePath("opening.bin");LiveMenuSessionTestAccess::initialize(session,path);
  QFile peer(path);require(peer.open(QIODevice::ReadWrite));auto* bytes=peer.map(0,MNM_MENU_V13_SIZE);require(bytes);
  auto put=[&](int word,quint32 value){qToLittleEndian(value,bytes+word*4);};quint32 sequence=0;
  const quint32 destination=action==MNM_MENU_MINI_LOAD?MNM_MENU_LOAD_SCREEN:MNM_MENU_SAVE_SCREEN;
  int native=0,failures=0;
  session.stateChanged=[&](const auto& state){if(state.ready&&state.screen==destination)++native;};
  session.failed=[&](const QString&){++failures;};
  auto state=[&](quint32 generation,quint32 ack,quint32 screen,bool ready,quint32 thread=123){
   put(32,++sequence);put(33,generation);put(34,screen);put(35,ready);put(36,ack);put(37,MNM_MENU_OK);put(38,thread);
   const quint32 mini[]={0,0,5,2,31,5,2,0};for(int i=0;i<8;++i)put(MNM_MENU_V4_MINI/4+i,mini[i]);
   auto* m=bytes+MNM_MENU_V13_STORAGE;std::memset(m,0,MNM_MENU_V13_STORAGE_SIZE);
   const quint32 storage[]={screen,17,6,5,0,0,0,0};for(int i=0;i<8;++i)put(MNM_MENU_V13_STORAGE/4+i,storage[i]);
   put(32,++sequence);
  };
  state(10,0,17,true);LiveMenuSessionTestAccess::poll(session);require(session.requestMini(action));
  if(variant>=7){
   LiveMenuSessionTestAccess::expire(session);
   if(variant!=8)session.renderingProgress(0,true);
   if(variant==9)LiveMenuSessionTestAccess::overdue(session);
   if(variant==10)LiveMenuSessionTestAccess::drained(session);
   session.renderingProgress(0,false);
   LiveMenuSessionTestAccess::poll(session);
   require(qFromLittleEndian<quint32>(bytes+7*4)==1);
   if(variant!=7){require(failures==1&&native==0);peer.unmap(bytes);continue;}
   require(!failures&&!native&&!session.requestMini(action));
   // A single delayed ACK must still restore the requested destination.
  }
  if(variant==1)LiveMenuSessionTestAccess::refusedRestart(session);
  state(variant==2?10:11,variant==4?2:1,variant==3?(destination==12?13:12):destination,variant!=1,variant==5?124:123);
  if(variant==6)session.setMediaActive(true);
  LiveMenuSessionTestAccess::poll(session);
  if(variant==4||variant==5){require(failures==1&&native==0);peer.unmap(bytes);continue;}
  require(!failures&&native==((variant==0||variant==7)?1:0));
  if(variant==6){session.setMediaActive(false);LiveMenuSessionTestAccess::poll(session);require(native==1);}
  if(variant>=1&&variant<=3){
   // Readiness alone may change after ACK; no artificial new generation is needed.
   state(variant==1?11:12,1,destination,true);LiveMenuSessionTestAccess::poll(session);require(native==1);
  }
  require(!LiveMenuSessionTestAccess::original(session));
  require(session.requestStorage(MNM_MENU_STORAGE_CANCEL)); // Actual native ownership restored.
  require(!session.requestStorage(MNM_MENU_STORAGE_CANCEL));
  peer.unmap(bytes);
 }
}
int main(int argc,char** argv){
 QApplication app(argc,argv);if(argc==3&&QString(argv[1])=="--physical")return physicalPublicationChecks(app,QString::fromLocal8Bit(argv[2]));
 publicationRaceChecks();miniAdmissionChecks();storageOpeningChecks();QTemporaryDir root;LiveMenuSession session("/unused");const auto path=root.filePath("channel.bin");auto& bridge=LiveMenuSessionTestAccess::initialize(session,path);
 QFile peer(path);require(peer.open(QIODevice::ReadWrite));auto* bytes=peer.map(0,MNM_MENU_V13_SIZE);require(bytes);
 auto put=[&](int word,quint32 v){qToLittleEndian(v,bytes+4*word);};auto get=[&](int word){return qFromLittleEndian<quint32>(bytes+4*word);};quint32 sequence=0;
 auto state=[&](quint32 generation,quint32 ack,quint32 screen,bool ready,quint32 modal=0){
  put(32,++sequence);put(33,generation);put(34,screen);put(35,ready);put(36,ack);put(37,MNM_MENU_OK);put(38,123);put(39,0);
  if(screen==MNM_MENU_LOAD_SCREEN||screen==13){auto* m=bytes+MNM_MENU_V13_STORAGE;std::memset(m,0,MNM_MENU_V13_STORAGE_SIZE);const quint32 fields[]={screen,screen==MNM_MENU_LOAD_SCREEN?3u:17u,screen==MNM_MENU_LOAD_SCREEN?3u:6u,5,modal,0,2,2};for(int i=0;i<8;++i)put(MNM_MENU_V13_STORAGE/4+i,fields[i]);std::memcpy(m+32,"second",7);std::memcpy(m+160,"first",6);std::memcpy(m+288,"second",7);}
  put(32,++sequence);
 };
 LoadGameWidget load;SaveGameWidget save;LiveStorageMenuController controller(session,load,save);int native=0,viewport=0;
 session.stateChanged=[&](const auto& s){require(controller.present(s));if(s.ready)++native;};session.originalViewportRequested=[&]{++viewport;};
 int admitted=0,refused=0;
 session.requestObserved=[&](quint32 action,bool accepted,const QString& reason,const MenuBridge::State& observed){
  require(action==MNM_MENU_OPEN_LOAD&&observed.screen==3);
  if(accepted){require(reason.isEmpty());++admitted;}else{require(!reason.isEmpty());++refused;}
 };
 state(1,0,3,true);LiveMenuSessionTestAccess::poll(session);require(session.request(MNM_MENU_OPEN_LOAD));require(!session.request(MNM_MENU_OPEN_LOAD));
 require(admitted==1&&refused==1);session.requestObserved={};
 state(2,1,MNM_MENU_LOAD_SCREEN,true);MenuBridge::State probe;require(bridge.read(probe));require(probe.storage.selected==2&&probe.storage.names.size()==2);LiveMenuSessionTestAccess::poll(session);require(load.selectedSaveId()=="2");
 load.findChild<QPushButton*>("loadGameLoad")->click();require(get(8)==MNM_MENU_STORAGE_ACCEPT&&get(10)==2);
 state(3,2,MNM_MENU_LOAD_SCREEN,false);LiveMenuSessionTestAccess::poll(session);require(viewport==1&&LiveMenuSessionTestAccess::original(session));require(!session.requestStorage(MNM_MENU_STORAGE_ACCEPT,1));
 state(4,2,MNM_MENU_LOAD_SCREEN,true);LiveMenuSessionTestAccess::poll(session);require(!LiveMenuSessionTestAccess::original(session));
 MenuBridge::State observed;require(bridge.read(observed));auto stale=observed;--stale.generation;require(!bridge.requestStorage(MNM_MENU_STORAGE_ACCEPT,stale,1));
 require(!bridge.requestStorage(MNM_MENU_STORAGE_DELETE,observed,1)&&!bridge.requestStorage(MNM_MENU_STORAGE_ACCEPT,observed,3)&&!bridge.requestStorage(MNM_MENU_STORAGE_ACCEPT,observed,1,"first"));
 const int base=MNM_MENU_V13_STORAGE/4;put(base+6,101);require(!bridge.read(observed));put(base+6,2);put(base+7,3);require(!bridge.read(observed));put(base+7,2);
 put(base+2,4);require(!bridge.read(observed));put(base+2,3);put(base+4,1);require(!bridge.read(observed));put(base+4,0);
 state(5,2,13,true);LiveMenuSessionTestAccess::poll(session);auto* edit=save.findChild<QLineEdit*>("saveGameFileName");edit->setText("draft");state(5,2,13,true);LiveMenuSessionTestAccess::poll(session);require(edit->text()=="draft");
 require(bridge.read(observed));for(const auto& invalid:{QString(),QString("../escape"),QString("CON"),QString("com1.sav"),QString("trailing."),QString(" spaced"),QString("bad:stream"),QString(128,'a'),QString::fromUtf8("caf\xc3\xa9")})require(!bridge.requestStorage(MNM_MENU_STORAGE_ACCEPT,observed,0,invalid));
 require(session.requestStorage(MNM_MENU_STORAGE_ACCEPT,0,"new-save"));require(std::strcmp(reinterpret_cast<char*>(bytes+MNM_MENU_V13_HOST_NAME),"new-save")==0);
 state(6,3,13,false,1);LiveMenuSessionTestAccess::poll(session);require(viewport==2&&LiveMenuSessionTestAccess::original(session));
 state(7,3,13,true);LiveMenuSessionTestAccess::poll(session);require(!LiveMenuSessionTestAccess::original(session)&&edit->text()=="second");
 require(session.requestStorage(MNM_MENU_STORAGE_DELETE,2));state(8,4,13,true);LiveMenuSessionTestAccess::poll(session);require(get(8)==MNM_MENU_STORAGE_DELETE&&get(10)==2);
 require(session.requestStorage(MNM_MENU_STORAGE_CANCEL));state(9,5,13,false);LiveMenuSessionTestAccess::poll(session);state(10,5,3,true);LiveMenuSessionTestAccess::poll(session);require(!LiveMenuSessionTestAccess::original(session));
 bridge.retire();require(!session.request(MNM_MENU_OPEN_LOAD));require(native>=6);peer.unmap(bytes);std::puts("Storage wire/controller/session transaction guards passed");return 0;
}
