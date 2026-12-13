#include "campaign_smoke_test.hpp"
#include "live_menu_session.hpp"
#include "gl_viewport.hpp"
#include "preferences_widget.hpp"
#include "../../protocols/include/mnm/menu_v13.h"
#include <QApplication>
#include <QMainWindow>
#include <QPushButton>
#include <QAbstractButton>
#include <QLineEdit>
#include <QListWidget>
#include <QTimer>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QCryptographicHash>
#include <QProcess>
#include <QElapsedTimer>
#include <QRadioButton>
#include <QComboBox>
#include <QDateTime>
#include <QThread>
#include <QtEndian>
#include <memory>
#include <cstdio>
void installCampaignStorageTest(QApplication& app,QMainWindow& window,LiveMenuSession& session,const QString& path,std::function<CampaignPresentationProbe()> probe){
 if(qEnvironmentVariableIntValue("MNM_ACCEPTANCE_NORMAL")==1){
  if(auto* scaling=window.findChild<QComboBox*>("viewportScaling"))scaling->setCurrentIndex(2);
 }
 if(qEnvironmentVariableIntValue("MNM_CAMPAIGN_STORAGE_BOUNDARIES")==1){installCampaignStorageBoundaryTest(app,window,session,path);return;}
 const bool checkpointDiagnostic=!qEnvironmentVariable("MNM_CAMPAIGN_CHECKPOINT").isEmpty();
 const bool checkpoint=qEnvironmentVariable("MNM_CAMPAIGN_CHECKPOINT")=="capture";
 const auto checkpointSeed=qEnvironmentVariable("MNM_CAMPAIGN_CHECKPOINT_SEED");
 const bool transitionCheckpoint=checkpoint&&qEnvironmentVariable("MNM_CAMPAIGN_CHECKPOINT_ROUTE")=="transition-ready";
 const bool restart=qEnvironmentVariableIntValue("MNM_CAMPAIGN_STORAGE_RESTART")==1||!checkpointSeed.isEmpty();
 const bool resident=qEnvironmentVariable("MNM_PUBLIC_RESIDENT_WORLD")=="1";
 const int difficulty=qEnvironmentVariableIntValue("MNM_CAMPAIGN_DIFFICULTY");
 const int loadingDwell=qEnvironmentVariableIntValue("MNM_CAMPAIGN_LOADING_MENU_SECONDS");
 const int worldDwell=qBound(6000,qEnvironmentVariableIntValue("MNM_CAMPAIGN_STORAGE_WORLD_DWELL_MS"),120000);
 const bool recreateWorld=qEnvironmentVariableIntValue("MNM_CAMPAIGN_RECREATE_WORLD")==1;
 const int requestedTimeout=qEnvironmentVariableIntValue("MNM_CAMPAIGN_TIMEOUT_MS");
 const int deadlineMs=requestedTimeout>=25000&&requestedTimeout<=(checkpoint?895000:595000)?requestedTimeout:240000+loadingDwell*1000;
 const int miniCaptureDelay=qBound(0,qEnvironmentVariableIntValue("MNM_CAMPAIGN_MINI_CAPTURE_DELAY_MS"),1000);
 const bool captureViewport=qEnvironmentVariableIntValue("MNM_CAMPAIGN_STORAGE_VIEWPORT_CAPTURE")==1;
 struct Run {int stage=0,attempts=0,input=0,rebuilds=0,initialResolution=-1,cancelDraft=-1;quint32 journalBase=0,difficultyAck=0;bool orderProbed=false,checkpointSeedLoaded=false,checkpointReady=false,helper=false,failed=false,reloaded=false,cancelVerified=false;std::array<int,7> cancelValues{};QByteArray cancelProfile;quint32 thread=0;quint64 frames=0,source=0,inputSource=0;QString name,checkpointName,hash,error,renderer;QJsonArray states,checkpoints,renderers;QElapsedTimer dwell,loadingDwell;int loadingDwellMs=0;};auto r=std::make_shared<Run>();r->checkpointName=qEnvironmentVariable("MNM_CAMPAIGN_STORAGE_NAME","native-menu-live");r->name=checkpointSeed.isEmpty()?r->checkpointName:checkpointSeed;r->dwell.start();
 auto write=[r,path,probe,resident,recreateWorld,loadingDwell,deadlineMs](bool success){const auto p=probe();if(!p.renderer.isEmpty()&&p.renderer!=r->renderer){r->renderer=p.renderer;r->renderers.append(p.renderer);}QFile f(path);return f.open(QIODevice::WriteOnly)&&f.write(QJsonDocument(QJsonObject{{"success",success},{"deadline_ms",deadlineMs},{"stage",r->stage},{"error",r->error},{"states",r->states},{"checkpoints",r->checkpoints},{"saved_sha256",r->hash},{"saved_name",r->name},{"preferences_cancel_verified",r->cancelVerified},{"preferences_cancel_original_dialogue",r->cancelValues[4]},{"preferences_cancel_draft_dialogue",r->cancelDraft},{"save_load",true},{"recreate_world",recreateWorld},{"loading_menu_seconds",loadingDwell},{"loading_menu_elapsed_ms",r->loadingDwellMs},{"display_rebuilds",r->rebuilds},{"initial_resolution",r->initialResolution},{"reloaded_from_main",r->reloaded},{"normal_quit",success&&r->stage==12},{"steps",QJsonArray{}},{"native_command_frames",qint64(p.frames)},{"native_painted_frames",qint64(p.paints)},{"native_command_fallback",p.fallback},{"native_recoveries",int(p.recoveries)},{"native_error",p.error},{"renderer",r->renderer},{"renderer_observations",r->renderers},{"resident_world_requested",resident},{"scope","Native campaign Save/Load, fresh post-action World sources and normal Quit; independent restored World raster comparison is a separate recorded check"}}).toJson())>0&&f.flush();};
 auto fail=[r,write,&app](const QString& why){if(r->failed)return;r->failed=true;r->error=why;std::fprintf(stderr,"Campaign storage failed: %s\n",qPrintable(why));write(false);app.exit(1);};
 session.miniRequestObserved=[r,fail](quint32 action,bool accepted,const QString& why,const MenuBridge::State& s){
  r->states.append(QJsonObject{{"event","mini-request"},{"time_ms",QDateTime::currentMSecsSinceEpoch()},{"action",int(action)},{"accepted",accepted},{"reason",why},{"screen",int(s.screen)},{"generation",int(s.generation)},{"ack",int(s.ack)},{"stage",r->stage}});
  if(!accepted)fail("Native Mini action rejected: "+why);
 };
 session.requestObserved=[r,fail](quint32 action,bool accepted,const QString& why,const MenuBridge::State& s){
  r->states.append(QJsonObject{{"event","menu-request"},{"action",int(action)},{"accepted",accepted},{"reason",why},{"screen",int(s.screen)},{"generation",int(s.generation)},{"ack",int(s.ack)},{"stage",r->stage}});
  if(!accepted)fail("Public menu request refused: "+why);
 };
 session.storageRequestObserved=[r,fail](quint32 action,bool accepted,const QString& why,const MenuBridge::State& s){
  r->states.append(QJsonObject{{"event","storage-request"},{"time_ms",QDateTime::currentMSecsSinceEpoch()},{"action",int(action)},{"accepted",accepted},{"reason",why},{"screen",int(s.screen)},{"generation",int(s.generation)},{"ack",int(s.ack)},{"stage",r->stage}});
  if(!accepted)fail("Native storage action rejected: "+why);
 };
 auto click=[&window,fail](const QString& name){auto* b=window.findChild<QAbstractButton*>(name);if(!b||!b->isVisible()||!b->isEnabled()){fail("Native control unavailable: "+name);return;}b->click();};
 auto input=[r,fail,probe,resident,difficulty,captureViewport,&session,&window,path](const QString& mode){
  auto* gl=dynamic_cast<GlViewport*>(window.findChild<QWidget*>("nativeGameViewport"));QWidget* v=gl&&gl->isVisible()?static_cast<QWidget*>(gl):window.findChild<QWidget*>("legacyGameContainer");if(!v||!v->isVisible()){fail("Game viewport unavailable");return;}window.activateWindow();window.raise();v->setFocus();const QRectF rect=gl&&gl->isVisible()?gl->imageRect():QRectF((v->width()-800)/2,(v->height()-600)/2,800,600);const auto origin=v->mapToGlobal(rect.topLeft().toPoint());auto* p=new QProcess(&window);r->helper=true;
  QObject::connect(p,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),&window,[r,p,fail](int code,QProcess::ExitStatus status){r->helper=false;if(code||status!=QProcess::NormalExit)fail("Physical storage input failed: "+QString::fromLocal8Bit(p->readAllStandardError()));p->deleteLater();});
  const auto record=QString("storage-input-%1.json").arg(r->input++);if(mode=="mini"){r->inputSource=probe().sourceGeneration;r->states.append(QJsonObject{{"event","mini-input"},{"record",record},{"source_generation",QString::number(r->inputSource)},{"stage",r->stage}});}
  QStringList args{QDir::current().filePath("tools/menu-storage-input.py"),"--mode",mode,"--rect",QString::number(origin.x()),QString::number(origin.y()),QString::number(qRound(rect.width())),QString::number(qRound(rect.height())),"--output",QFileInfo(path).dir().filePath(record)};
  if(resident)args<<"--input-channel"<<QDir(session.evidenceDirectory()).filePath("render-input.bin");
  // Focus was already assigned above. A scene click is a game command and
  // can overlap the newly opened original Mini while rendering is delayed.
  if(mode=="mini")args<<"--skip-click";
  if(mode=="mini"&&difficulty==0)args<<"--initiate-tutorial";
  if(mode=="mini"&&difficulty!=0)args<<"--dismiss-dialogue";
  if(mode=="mini"&&difficulty==0&&r->stage==3)args<<"--complete-opening";
  if(captureViewport && mode=="mini"){
   if(!gl || !gl->isVisible() || rect.isEmpty()){fail("Native viewport capture unavailable");p->deleteLater();return;}
   const auto ratio=gl->devicePixelRatioF();
   const QRect pixels(qRound(rect.x()*ratio),qRound(rect.y()*ratio),
                      qRound(rect.width()*ratio),qRound(rect.height()*ratio));
   const auto frame=gl->grabFramebuffer();
   const auto capture=QFileInfo(path).dir().filePath(QFileInfo(record).completeBaseName()+"-viewport.png");
   if(frame.isNull() || !frame.rect().contains(pixels) || !frame.copy(pixels).save(capture)){
    fail("Cannot capture native storage input viewport");p->deleteLater();return;
   }
   args<<"--viewport-image"<<capture;
  }
  p->start("python3",args);
 };
 auto prepareCheckpoint=[r,fail,&session,&window,path,transitionCheckpoint]{
  auto* viewport=window.findChild<GlViewport*>("nativeGameViewport");
  if(!viewport||!viewport->isVisible()){fail("Checkpoint requires native viewport");return;}
  const auto rect=viewport->imageRect();const auto origin=viewport->mapToGlobal(rect.topLeft().toPoint());
  window.activateWindow();window.raise();viewport->setFocus();
  const auto output=QFileInfo(path).dir().filePath("checkpoint-route.json");
  auto* process=new QProcess(&window);r->helper=true;
  QObject::connect(process,&QProcess::errorOccurred,&window,[fail](QProcess::ProcessError e){if(e==QProcess::FailedToStart)fail("Checkpoint helper failed to start");});
  QObject::connect(process,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),&window,[r,process,output,fail](int code,QProcess::ExitStatus status){
   r->helper=false;QFile f(output);QJsonObject result;
   if(f.open(QIODevice::ReadOnly))result=QJsonDocument::fromJson(f.readAll()).object();
   if(code||status!=QProcess::NormalExit||!result.value("success").toBool()||!result.value("checkpoint_ready").toBool()||result.value("simulation_writes").toBool(true)){
    fail("Checkpoint route failed: "+result.value("error").toString()+QString::fromLocal8Bit(process->readAllStandardError()));
   }else{r->checkpointReady=true;r->dwell.restart();r->states.append(QJsonObject{{"event","checkpoint-ready"}});}
   process->deleteLater();
  });
  process->start("python3",{QDir::current().filePath(transitionCheckpoint?"tools/campaign-save-ready-input.py":"tools/campaign-outcome-input.py"),"--case","victory","--stop-at-rearm","--experiment",session.evidenceDirectory(),"--seconds","540","--rect",QString::number(origin.x()),QString::number(origin.y()),QString::number(qRound(rect.width())),QString::number(qRound(rect.height())),"--frame-size",QString::number(viewport->frameSize().width()),QString::number(viewport->frameSize().height()),"--output",output});
 };
 auto probeOrders=[r,fail,input,&session,&window,path]{
  auto* viewport=window.findChild<GlViewport*>("nativeGameViewport");
  if(!viewport||!viewport->isVisible()){fail("Order probe requires native viewport");return;}
  const auto rect=viewport->imageRect();const auto origin=viewport->mapToGlobal(rect.topLeft().toPoint());
  window.activateWindow();window.raise();viewport->setFocus();
  const auto output=QFileInfo(path).dir().filePath("checkpoint-orders.json");
  const bool portal=qEnvironmentVariable("MNM_CAMPAIGN_CHECKPOINT_PROBE")=="portal";
  const bool combat=portal||qEnvironmentVariable("MNM_CAMPAIGN_CHECKPOINT_PROBE")=="combat";
  auto* process=new QProcess(&window);r->helper=true;r->orderProbed=true;
  QObject::connect(process,&QProcess::errorOccurred,&window,[fail](QProcess::ProcessError e){if(e==QProcess::FailedToStart)fail("Order helper failed to start");});
  QObject::connect(process,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),&window,[r,process,output,fail,combat,portal,input](int code,QProcess::ExitStatus status){
   r->helper=false;QFile file(output);QJsonObject result;
   if(file.open(QIODevice::ReadOnly))result=QJsonDocument::fromJson(file.readAll()).object();
   if((code&&!(combat&&code==1&&!result.value("success").toBool(true)))||status!=QProcess::NormalExit||!result.value("completed").toBool()||result.value("simulation_writes").toBool(true))
    fail("Order probe did not complete safely: "+QString::fromLocal8Bit(process->readAllStandardError()));
   else{r->states.append(QJsonObject{{"event","checkpoint-order-probe"},{"result",result}});if(!combat)r->dwell.restart();
    // Retire the diagnostic at acknowledgement, before a short portal route
    // can finish during the ordinary1500ms storage polling interval.
    if(portal&&result.value("success").toBool())input("mini");
   }
   process->deleteLater();
  });
  QStringList args{QDir::current().filePath(combat?"tools/campaign-outcome-input.py":"tools/campaign-order-input.py"),"--experiment",session.evidenceDirectory(),"--rect",QString::number(origin.x()),QString::number(origin.y()),QString::number(qRound(rect.width())),QString::number(qRound(rect.height())),"--frame-size",QString::number(viewport->frameSize().width()),QString::number(viewport->frameSize().height()),"--output",output};
  if(combat)args<<"--case"<<"victory"<<"--resume-checkpoint"<<(portal?"--stop-after-portal-order":"--stop-after-support-attack")<<"--seconds"<<"240";
  process->start("python3",args);
 };
 auto output=session.output;session.output=[output](const QString& s){if(output)output(s);std::fprintf(stderr,"%s",qPrintable(s));};auto failed=session.failed;session.failed=[failed,fail](const QString& s){if(failed)failed(s);fail(s);};
 auto old=session.stateChanged;session.stateChanged=[r,old,fail,click,probe,restart,difficulty,checkpointDiagnostic,recreateWorld,loadingDwell,miniCaptureDelay,&session,&window,path](const MenuBridge::State& s){
  if(old){old(s);}if(!s.ready||r->failed){return;}if(r->thread&&r->thread!=s.thread){fail("Menu thread changed");return;}r->thread=s.thread;QString action;
  if((r->stage==4||r->stage==7||r->stage==10)&&s.screen==10){fail("Original Preferences detour while awaiting a Mini action");return;}
  if(r->stage==0&&s.screen==3&&checkpointDiagnostic){r->stage=24;action="mainMenuAction3";}
  else if(r->stage==24&&s.screen==10){
   auto* radio=window.findChild<QRadioButton*>(qEnvironmentVariable("MNM_CAMPAIGN_PROGRESSION_SIZE")=="640x480"?"preferencesRadio2":"preferencesRadio1");
   if(!radio||!radio->isEnabled()){fail("Checkpoint display mode unavailable");return;}radio->click();r->stage=25;action="preferencesOk";
  }
  else if((r->stage==0||r->stage==25)&&s.screen==3){r->stage=1;action=restart?"mainMenuAction1":"mainMenuAction0";}
  else if(restart&&r->stage==1&&s.screen==12){auto at=s.storage.names.indexOf(r->name);auto* list=window.findChild<QListWidget*>("loadGameList");if(at<0||!list){fail("Persistent save missing from fresh Main Load");return;}list->setCurrentRow(at);r->stage=8;r->frames=probe().frames;action="loadGameLoad";}
  else if(r->stage==1&&s.screen==18){r->difficultyAck=s.ack+1;r->stage=difficulty?13:2;action=difficulty?QString("regionEntryDifficulty%1").arg(difficulty):QString("regionEntryEnter");}
  else if(r->stage==13&&s.screen==18&&s.ready&&s.ack==r->difficultyAck&&s.region.difficulty==quint32(difficulty)){r->stage=2;action="regionEntryEnter";}
  else if(r->stage==3&&s.screen==17){
   if(qEnvironmentVariableIntValue("MNM_ACCEPTANCE_NORMAL")==1){r->stage=20;action="miniMenuButton3";}
   else{r->stage=4;action="miniMenuButton2";}
  }
  else if((r->stage==20||r->stage==22)&&s.screen==10){
   QFile profile(QDir(session.evidenceDirectory()).filePath("game/CFG/prefs.cfg"));
   if(!profile.open(QIODevice::ReadOnly)){fail("Preferences profile unavailable");return;}
   const auto bytes=profile.readAll();
   if(r->stage==20){
    r->cancelValues=s.preferences.values;r->cancelProfile=bytes;
    auto* radio=window.findChild<QRadioButton*>(QString("preferencesRadio%1").arg(5+(s.preferences.values[4]+1)%3));
    if(!radio||!radio->isEnabled()){fail("Preferences cancellation draft control unavailable");return;}
    auto* preferences=window.findChild<PreferencesWidget*>();
    if(!preferences||int(preferences->draftSettings().dialogueSpeed)!=s.preferences.values[4]){fail("Preferences initial draft differs from original values");return;}
    radio->click();r->cancelDraft=int(preferences->draftSettings().dialogueSpeed);
    if(r->cancelDraft!=(s.preferences.values[4]+1)%3){fail("Preferences draft did not change before Cancel");return;}
   }else{
    if(s.preferences.values!=r->cancelValues||bytes!=r->cancelProfile){fail("Preferences Cancel changed original values/profile");return;}
    r->cancelVerified=true;
   }
   ++r->stage;r->frames=probe().frames;r->source=probe().sourceGeneration;r->dwell.restart();action="preferencesCancel";
  }
  else if(r->stage==21&&s.screen==17){r->stage=22;action="miniMenuButton3";}
  else if(r->stage==23&&s.screen==17){r->stage=4;action="miniMenuButton2";}
  else if(r->stage==4&&s.screen==13){r->stage=5;auto* edit=window.findChild<QLineEdit*>("saveGameFileName");if(!edit){fail("Native Save edit unavailable");return;}edit->setText(r->name);r->frames=probe().frames;r->source=probe().sourceGeneration;r->dwell.restart();action="saveGameSave";}
  else if(r->stage==6&&s.screen==17){r->stage=7;action="miniMenuButton1";}
  else if(r->stage==7&&s.screen==12){auto at=s.storage.names.indexOf(r->name);auto* list=window.findChild<QListWidget*>("loadGameList");if(at<0||!list){fail("Original Load list lacks newly saved row");return;}list->setCurrentRow(at);r->stage=8;r->frames=probe().frames;r->source=probe().sourceGeneration;r->dwell.restart();action="loadGameLoad";}
  else if(r->stage==9&&s.screen==17){r->stage=10;action="miniMenuButton4";}
  else if(r->stage==10&&s.screen==6){r->stage=11;action="battleResultContinue";}
  else if(r->stage==11&&s.screen==3){r->stage=recreateWorld&&!r->reloaded?14:12;action=r->stage==14?"mainMenuAction3":"mainMenuAction4";}
  else if((r->stage==14||r->stage==16)&&s.screen==10){
   const int current=s.preferences.values[2];
   if(current<0||current>1||(s.preferences.available&3)!=3){fail("Original display modes unavailable or unexpected resolution");return;}
   if(r->stage==14)r->initialResolution=current;
   else if(current!=1-r->initialResolution){fail("Original display rebuild did not acknowledge the selected resolution");return;}
   const int target=r->stage==14?1-r->initialResolution:r->initialResolution;
   auto* radio=window.findChild<QRadioButton*>(QString("preferencesRadio%1").arg(1+target));
   if(!radio||!radio->isEnabled()){fail("Resolution control unavailable");return;}radio->click();++r->rebuilds;++r->stage;action="preferencesOk";
  }
  else if(r->stage==15&&s.screen==3){r->stage=16;action="mainMenuAction3";}
  else if(r->stage==17&&s.screen==3){r->stage=18;action="mainMenuAction1";}
  else if(r->stage==18&&s.screen==12){
   auto at=s.storage.names.indexOf(r->name);auto* list=window.findChild<QListWidget*>("loadGameList");if(at<0||!list){fail("Saved map missing after original display rebuild");return;}
   list->setCurrentRow(at);r->reloaded=true;r->stage=8;r->frames=probe().frames;r->source=probe().sourceGeneration;r->dwell.restart();action="loadGameLoad";
  }
  if(action.isEmpty()){return;}r->attempts=0;r->journalBase=s.sequence;r->states.append(QJsonObject{{"screen",int(s.screen)},{"ack",int(s.ack)},{"thread",int(s.thread)},{"generation",int(s.generation)},{"stage",r->stage},{"parent",int(s.storage.parent)},{"depth",int(s.storage.depth)},{"resolution",int(s.preferences.values[2])},{"rebuilds",r->rebuilds},{"reloaded",r->reloaded}});
  const int delay=loadingDwell>0&&r->reloaded&&r->stage==8&&action=="loadGameLoad"?loadingDwell*1000:0;
  if(delay)r->loadingDwell.start();
  QTimer::singleShot(delay,Qt::PreciseTimer,&window,[click,fail,action,&window,path,r,delay,miniCaptureDelay]{
   if(r->failed)return;
   if(delay){r->loadingDwellMs=int(r->loadingDwell.elapsed());if(r->loadingDwellMs<delay){fail("Load dwell timer fired early");return;}}
   // Submit against current menu ownership before optional diagnostic rendering
   // can block the GUI and age the host lease or the displayed generation.
   const auto submitted=QDateTime::currentMSecsSinceEpoch();click(action);if(r->failed)return;
   const auto begin=QDateTime::currentMSecsSinceEpoch();QElapsedTimer captureClock;captureClock.start();const int blocked=action.startsWith("miniMenuButton")?miniCaptureDelay:0;
   if(blocked)QThread::msleep(blocked); // Explicit bounded test stall after dispatch.
   window.grab().save(QFileInfo(path).dir().filePath(QString("campaign-storage-%1.png").arg(r->stage)));
   r->states.append(QJsonObject{{"event","click"},{"action",action},{"stage",r->stage},{"time_ms",submitted},{"capture_begin_ms",begin},{"capture_end_ms",QDateTime::currentMSecsSinceEpoch()},{"capture_duration_ms",captureClock.elapsed()},{"injected_capture_delay_ms",blocked}});
  });
 };
 auto battle=session.battleStarted;session.battleStarted=[r,battle,probe,fail](quint32 destination){if(battle)battle(destination);if(destination!=3||r->stage!=2){fail("Unexpected campaign handoff");return;}r->stage=3;r->frames=probe().frames;r->source=probe().sourceGeneration;r->dwell.restart();};
 auto viewport=session.originalViewportRequested;session.originalViewportRequested=[r,viewport,input,&window]{if(viewport)viewport();if(r->stage==10)QTimer::singleShot(800,&window,[input]{input("yes");});};
 auto* timer=new QTimer(&window);timer->setInterval(1500);QObject::connect(timer,&QTimer::timeout,&window,[r,probe,fail,input,resident,difficulty,checkpoint,prepareCheckpoint,probeOrders,&session,transitionCheckpoint,worldDwell]{
  if(r->failed||r->helper){return;}const auto p=probe();
  if(!p.renderer.isEmpty()&&p.renderer!=r->renderer){r->renderer=p.renderer;r->renderers.append(p.renderer);}
  QFile events(QDir(session.evidenceDirectory()).filePath("events.bin"));bool originalWorld=false,returned=false;
  if(events.open(QIODevice::ReadOnly)){const auto bytes=events.readAll();for(int at=16;at+64<=bytes.size();at+=64){auto word=[&](int i){return qFromLittleEndian<quint32>(reinterpret_cast<const uchar*>(bytes.constData()+at+4*i));};if((word(1)==12||word(1)==20)&&word(3)==2&&word(6)==1)originalWorld=true;if(word(1)==4&&word(8)==1&&((r->stage==5&&word(3)==13)||(r->stage==8&&word(3)==12)))returned=true;}}
  const bool presenting=p.active?(p.frames>r->frames+10&&(!resident||campaignResumeConfirmed(p,r->frames,r->source,true))):(!resident&&originalWorld);if(p.fallback||!p.error.isEmpty()||p.recoveries){fail("Native presentation failed: "+p.error);return;}
  if((r->stage==5||r->stage==8)&&presenting&&returned){
   QFile saved(QDir(session.evidenceDirectory()).filePath("game/Save/"+r->name+".sav"));if(!saved.open(QIODevice::ReadOnly)||saved.size()==0){fail("Original writer produced no nonempty save");return;}const auto bytes=saved.readAll();const auto hash=QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());if(r->hash.isEmpty())r->hash=hash;else if(r->hash!=hash){fail("Load changed saved bytes");return;}if(checkpoint&&!qEnvironmentVariable("MNM_CAMPAIGN_CHECKPOINT_SEED").isEmpty()&&!r->checkpointSeedLoaded&&r->stage==8){
    if(hash!=qEnvironmentVariable("MNM_CAMPAIGN_CHECKPOINT_SEED_SHA256")){fail("Original seed Load hash changed");return;}
    r->states.append(QJsonObject{{"event","checkpoint-seed-loaded"},{"name",r->name},{"sha256",hash}});
    r->checkpointSeedLoaded=true;r->checkpointReady=!transitionCheckpoint;r->name=r->checkpointName;r->hash.clear();
    r->stage=3;r->frames=p.frames;r->source=p.sourceGeneration;r->dwell.restart();
   }else if(r->stage==5){
    r->stage=6;
   }else{
    r->stage=9;
    r->dwell.restart();
   }
   r->attempts=0;
  }
  if(r->stage==9&&presenting&&!r->orderProbed&&!qEnvironmentVariable("MNM_CAMPAIGN_CHECKPOINT_PROBE").isEmpty()){
   if(qEnvironmentVariable("MNM_CAMPAIGN_CHECKPOINT_PROBE")=="portal"&&r->attempts==0){
    r->checkpoints.append(QJsonObject{{"phase","after-load"},{"frames",qint64(p.frames)},{"source_generation",QString::number(p.sourceGeneration)},{"source_base",QString::number(r->source)},{"frame_base",qint64(r->frames)},{"native_active",p.active},{"renderer",p.renderer},{"fallback",p.fallback},{"error",p.error}});
    r->attempts=1;
   }
   probeOrders();return;
  }
  if(checkpoint&&r->stage==3&&presenting&&!r->checkpointReady){prepareCheckpoint();return;}
  if((r->stage==3||r->stage==6||r->stage==9||r->stage==21||r->stage==23)&&presenting&&(!resident||p.sourceGeneration>r->inputSource)&&r->dwell.elapsed()>=(transitionCheckpoint?0:worldDwell)){if(++r->attempts>(difficulty==0&&r->stage==3?24:8)){fail("Original Mini ingress timed out");return;}if(r->attempts==1&&r->stage!=21&&r->stage!=23)r->checkpoints.append(QJsonObject{{"phase",r->stage==3?"before-save":r->stage==6?"after-save":r->reloaded?"after-recreate-load":"after-load"},{"frames",qint64(p.frames)},{"source_generation",QString::number(p.sourceGeneration)},{"source_base",QString::number(r->source)},{"frame_base",qint64(r->frames)},{"native_active",p.active},{"renderer",p.renderer},{"fallback",p.fallback},{"error",p.error}});input("mini");}
 });timer->start();
 auto finished=session.finished;session.finished=[r,finished,write,&app]{if(finished)finished();const bool success=!r->failed&&r->stage==12&&!r->hash.isEmpty();app.exit(success&&write(success)?0:1);};
 if(session.winePrefix.isEmpty())session.winePrefix=QFileInfo(path).dir().filePath("wineprefix");
 session.skipMoviesEnabled=qEnvironmentVariableIntValue("MNM_ACCEPTANCE_SKIP_INTROS")==1;
 session.smokeSeconds=0;QTimer::singleShot(deadlineMs,&window,[fail]{fail("Campaign Save/Load deadline expired");});QTimer::singleShot(0,&window,[click]{click("launchGame");});
}
