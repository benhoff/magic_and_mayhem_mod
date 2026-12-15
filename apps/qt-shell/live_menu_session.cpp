#include "live_menu_session.hpp"
#include "host_timing_trace.hpp"
#include "combat_trace_launch.hpp"
#include "../../protocols/include/mnm/menu_v23.h"
#include "../../protocols/include/mnm/menu_v9.h"
#include <QDir>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
LiveMenuSession::LiveMenuSession(QString repository,QObject* parent,EnginePreferencesPersistence::Commit preferencesCommit):QObject(parent),repo_(std::move(repository)),preferencesStore_(std::move(preferencesCommit)){
    if(qEnvironmentVariableIsSet("MNM_NATIVE_OUTPUT_OWNER"))winePrefix=qEnvironmentVariable("MNM_OWNED_WINE_PREFIX");
    progressedMenusEnabled=qEnvironmentVariable("MNM_EXPERIMENTAL_CAMPAIGN_MENUS")=="1";
    campaignBookEnabled=progressedMenusEnabled;
    campaignSpellboxEnabled=progressedMenusEnabled;
    realmMenusEnabled=progressedMenusEnabled||qEnvironmentVariable("MNM_EXPERIMENTAL_CAMPAIGN_REALM")=="1";
    characterMenusEnabled=realmMenusEnabled||qEnvironmentVariable("MNM_EXPERIMENTAL_CAMPAIGN_CHARACTER")=="1";
    preferencesStorePath=QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)).filePath("engine-preferences.json");
    process_.setProcessChannelMode(QProcess::MergedChannels);
    connect(&process_,&QProcess::readyReadStandardOutput,this,[this]{
        const auto bytes=process_.readAllStandardOutput();if(preparing_)preparation_+=bytes;
        if(output)output(QString::fromLocal8Bit(bytes));
    });
    connect(&process_,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error){
        if(process_.hardStopping())return;
        if(error==QProcess::FailedToStart){preparing_=false;fallback(process_.errorString());if(finished)finished();}
    });
    connect(&process_,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this](int code,QProcess::ExitStatus status){
        if(process_.hardStopping())return;
        if(!preparing_)launcherExitCode=status==QProcess::NormalExit?code:-1;
        if(preparing_){
            preparation_+=process_.readAllStandardOutput();preparing_=false;
            for(const auto& line:preparation_.split('\n'))if(line.startsWith("Evidence directory: "))root_=QString::fromLocal8Bit(line.mid(20)).trimmed();
            if(code||status!=QProcess::NormalExit||root_.isEmpty()){
                fallback("Menu staging failed; see the launch log.");if(finished)finished();return;
            }
            if(preferencesMenusEnabled){
                QFile manifest(QDir(root_).filePath("manifest.json"));
                if(manifest.open(QIODevice::ReadOnly)){
                    const auto snapshot=QJsonDocument::fromJson(manifest.readAll()).object().value("preference_store").toObject();
                    preferencesStore_.begin(preferencesStorePath,snapshot.value("revision").toString().toLatin1());
                }
            }
            if(prepareMenuAssets&&!prepareMenuAssets(QDir(root_).filePath("game"))){fallback("Cannot prepare native menu assets.");if(finished)finished();return;}
            if(nativeCommandsEnabled&&(!prepareNativePresentation||!prepareNativePresentation(root_))){fallback("Cannot create native presentation channels.");if(finished)finished();return;}
            if(nativeVoicesEnabled&&(!prepareNativeAudio||!prepareNativeAudio(QDir(root_).filePath("native-voices.bin")))){fallback("Cannot create native voice channel; see the launch log.");if(finished)finished();return;}
            if(nativeMusicEnabled&&(!prepareNativeMusic||!prepareNativeMusic(QDir(root_).filePath("native-music.bin")))){fallback("Cannot create native music channel; see the launch log.");if(finished)finished();return;}
            if(nativeMediaEnabled&&(!prepareNativeMedia||!prepareNativeMedia(QDir(root_).filePath("native-media.bin")))){fallback("Cannot create native media channel; see the launch log.");if(finished)finished();return;}
            channel_=QDir(root_).filePath("channel.bin");bridge_=std::make_unique<MenuBridge>();
            // Optional read-only gameplay diagnostic; absence is shown as unavailable.
            gameplayFps_.create(channel_+".gameplay");
            creatureHover_.create(channel_+".hover");
            idleCreatures_.create(channel_+".idle");
            hudActions_.create(channel_+MNM_HUD_ACTIONS_SUFFIX);
            liveMinimap_.open(root_);
            orderLines_.create(channel_+".orders");
            dialogueCard_.create(channel_+".dialogue");
            cursorShape_.create(channel_+".cursor");
            if(!bridge_->create(channel_,true,true,miniMenusEnabled(),resultMenusEnabled,preferencesMenusEnabled,regionMenusEnabled&&preferencesMenusEnabled,regionEnterEnabled&&regionMenusEnabled&&preferencesMenusEnabled,campaignMiniEnabled&&regionEnterEnabled&&regionMenusEnabled&&preferencesMenusEnabled,campaignQuitEnabled&&campaignMiniEnabled&&regionEnterEnabled&&regionMenusEnabled&&preferencesMenusEnabled,campaignDefeatEnabled&&campaignQuitEnabled&&campaignMiniEnabled&&regionEnterEnabled&&regionMenusEnabled&&preferencesMenusEnabled,campaignPreferencesEnabled&&campaignDefeatEnabled&&campaignQuitEnabled&&campaignMiniEnabled&&regionEnterEnabled&&regionMenusEnabled&&preferencesMenusEnabled,storageMenusEnabled&&campaignPreferencesEnabled&&campaignDefeatEnabled&&campaignQuitEnabled&&campaignMiniEnabled&&regionEnterEnabled&&regionMenusEnabled&&preferencesMenusEnabled,grimoireMenusEnabled&&storageMenusEnabled&&campaignPreferencesEnabled&&campaignDefeatEnabled&&campaignQuitEnabled&&campaignMiniEnabled&&regionEnterEnabled&&regionMenusEnabled&&preferencesMenusEnabled,multiplayerMenusEnabled&&grimoireMenusEnabled&&storageMenusEnabled&&campaignPreferencesEnabled&&campaignDefeatEnabled&&campaignQuitEnabled&&campaignMiniEnabled&&regionEnterEnabled&&regionMenusEnabled&&preferencesMenusEnabled,sessionMenusEnabled&&multiplayerMenusEnabled&&grimoireMenusEnabled&&storageMenusEnabled&&campaignPreferencesEnabled&&campaignDefeatEnabled&&campaignQuitEnabled&&campaignMiniEnabled&&regionEnterEnabled&&regionMenusEnabled&&preferencesMenusEnabled,hostLobbyEnabled&&sessionMenusEnabled&&multiplayerMenusEnabled&&grimoireMenusEnabled&&storageMenusEnabled&&campaignPreferencesEnabled&&campaignDefeatEnabled&&campaignQuitEnabled&&campaignMiniEnabled&&regionEnterEnabled&&regionMenusEnabled&&preferencesMenusEnabled,characterMenusEnabled,realmMenusEnabled,progressedMenusEnabled,campaignSpellboxEnabled,campaignBookEnabled,campaignRestartEnabled&&storageMenusEnabled&&campaignPreferencesEnabled&&campaignDefeatEnabled&&campaignQuitEnabled&&campaignMiniEnabled&&regionEnterEnabled&&regionMenusEnabled&&preferencesMenusEnabled)){fallback("Cannot create menu channel.");if(finished)finished();return;}
            active_=!bypass_;clock_.restart();lastState_=0;
            menuTimeline_.open(QDir(root_).filePath("menu-host-timeline.bin"));menuWitness(MNM_MTL_CREATED);
            if(active_)timer_.start();else retireBridge();
            QStringList arguments{root_,"--menu-channel",channel_,"--prefix",winePrefix.isEmpty()?QDir(repo_).filePath(hostLobbyEnabled?"working/tests/menu-host-dx6-wine":"working/tests/menu-live-wine"):winePrefix};
            if(nativeCommandsEnabled)arguments.append("--native-render");
            if(smokeSeconds)arguments.append({"--seconds",QString::number(smokeSeconds)});
            process_.start(QDir(repo_).filePath("tools/run-menu-observer.py"),arguments);
            if(launched)launched();
        }else{
            timer_.stop();active_=false;if(bridge_)retireBridge();bridge_.reset();gameplayFps_.close();creatureHover_.close();idleCreatures_.close();hudActions_.close();liveMinimap_.close();orderLines_.close();dialogueCard_.close();cursorShape_.close();
            if(output)output(QString("Menu launcher exited with status %1. Evidence: %2\n").arg(code).arg(root_));
            if(finished)finished();
        }
    });
    timer_.setInterval(50);connect(&timer_,&QTimer::timeout,this,[this]{poll();});
    saveRecovery_.setProcessChannelMode(QProcess::MergedChannels);
    auto recoveryFinished=[this](bool ok,const QString& error){
        saveRecoveryTimeout_.stop();
        auto completed=std::move(saveRecoveryCompleted_);
        if(completed)completed(ok,error);
    };
    connect(&saveRecovery_,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this,recoveryFinished](int code,QProcess::ExitStatus status){
        const auto diagnostic=QString::fromLocal8Bit(saveRecovery_.readAllStandardOutput()).trimmed();
        const bool ok=code==0&&status==QProcess::NormalExit;
        recoveryFinished(ok,ok?QString{}:"Save synchronization failed; session files retained at "+root_+": "+diagnostic);
    });
    connect(&saveRecovery_,&QProcess::errorOccurred,this,[this,recoveryFinished](QProcess::ProcessError error){
        if(error==QProcess::FailedToStart)recoveryFinished(false,"Cannot synchronize stopped-session saves: "+saveRecovery_.errorString());
    });
    saveRecoveryTimeout_.setSingleShot(true);saveRecoveryTimeout_.setInterval(30000);
    connect(&saveRecoveryTimeout_,&QTimer::timeout,this,[this]{saveRecovery_.kill();});
}
LiveMenuSession::~LiveMenuSession(){
    // Stop delivery before bridge_, state_ and timer_ are torn down. The
    // process owner reaps its children without publishing normal completion.
    timer_.stop();timer_.disconnect(this);process_.disconnect(this);
    saveRecovery_.disconnect(this);saveRecoveryTimeout_.stop();saveRecoveryCompleted_={};
    if(saveRecovery_.state()!=QProcess::NotRunning){saveRecovery_.kill();saveRecovery_.waitForFinished(1000);}
    if(bridge_)retireBridge();
}
bool LiveMenuSession::start(){
    if(running())return false;
    const auto launchEnvironment=QProcessEnvironment::systemEnvironment();
    QStringList diagnosticArguments;
    const auto diagnosticError=combatTraceLaunchArguments(launchEnvironment,nativeCommandsEnabled,diagnosticArguments);
    if(!diagnosticError.isEmpty()){if(output)output(diagnosticError);return false;}
    gameplayFps_.close();
    creatureHover_.close();idleCreatures_.close();hudActions_.close();orderLines_.close();dialogueCard_.close();cursorShape_.close();
    preferencesStore_.wait();publishPreferences();
    storageOpeningGeneration_=preferencesOpeningGeneration_=0;
    launcherExitCode=-1;
    preferencesStore_.begin(preferencesStorePath,{});
    cpuRead_=0;cpuReadStarted_=cpuReadGrace_=0;
    resultsAction_=0;preferencesToSave_=false;preparation_.clear();root_.clear();sequence_=0;state_={};pending_=transition_=bypass_=exitRequested_=quitting_=inBattle_=normalQuitAccepted_=false;
    mediaActive_=false;mediaStartedAt_=0;deferredMenuRequest_={};
    auto env=launchEnvironment;env.remove("MNM_MENU_CHANNEL");env.remove("MNM_RUNNER");env.remove("MNM_MENU_OBSERVE");env.remove("MNM_AUDIO_CHANNEL");env.remove("MNM_RENDER_MEDIA");
    if(!env.contains("MNM_MENU_DIRECTPLAY_DX6"))env.insert("MNM_MENU_DIRECTPLAY_DX6",hostLobbyEnabled?"1":"0");
    env.remove("MNM_MUSIC_CHANNEL");process_.setProcessEnvironment(env);process_.setWorkingDirectory(repo_);preparing_=true;
    QStringList arguments{"--actions"};if(env.value("MNM_GRIMOIRE_TEST_OBSERVE")=="1")arguments.append("--grimoire-observe");if(nativeCommandsEnabled)arguments.append("--native-render");if(preferencesMenusEnabled)arguments.append({"--preferences-store",preferencesStorePath});if(MNM_MENU_MINI_EXPERIMENTAL)arguments.append("--experimental-mini");
    if(nativeCommandsEnabled&&env.value("MNM_NATIVE_DRAW",QStringLiteral("1"))!=QStringLiteral("0"))arguments.append("--native-draw");
    if(nativeCommandsEnabled&&env.value("MNM_PUBLIC_RESIDENT_WORLD")=="1")arguments.append("--resident-world");
    arguments.append(diagnosticArguments);
    if(nativeVoicesEnabled)arguments.append("--native-voices");
    if(nativeMediaEnabled)arguments.append("--native-media");
    if(skipMoviesEnabled)arguments.append("--skip-movies");
    if(nativeMusicEnabled)arguments.append({"--native-music","--music-assets",musicAssetsRoot.isEmpty()?QDir(repo_).filePath("working/assets/native-cd-audio-20261012"):musicAssetsRoot});
    if(!env.value("MNM_MENU_GAME_SOURCE").isEmpty())arguments.append({"--source-game",env.value("MNM_MENU_GAME_SOURCE")});
    process_.start(QDir(repo_).filePath("tools/prepare-menu-observer.py"),arguments);return true;
}
void LiveMenuSession::setMediaActive(bool active){
    if(mediaActive_==active)return;
    const auto now=clock_.isValid()?clock_.elapsed():0;
    if(active)mediaStartedAt_=now;
    else{const auto paused=now-mediaStartedAt_;lastState_+=paused;requestedAt_+=paused;if(resultsAction_)resultsRequestedAt_+=paused;if(deferredMenuRequest_)deferredMenuRequestAt_+=paused;}
    mediaActive_=active;
}
bool LiveMenuSession::normalQuitAccepted(){
    // The resident timer can observe producer cancellation before the slower
    // menu timer consumes the already-published final Main Quit callback ACK.
    if(quitting_ && pending_)poll();
    return normalQuitAccepted_;
}
bool LiveMenuSession::running() const{return preparing_||process_.hardStopping()||process_.state()!=QProcess::NotRunning||bool(saveRecoveryCompleted_);}
void LiveMenuSession::forceStop(std::function<void(bool,const QString&)> completed){
    if(saveRecoveryCompleted_)return;
    const bool staged=preparing_;
    timer_.stop();active_=false;preferencesToSave_=false;pending_=transition_=false;deferredMenuRequest_={};
    gameplayFps_.close();
    creatureHover_.close();idleCreatures_.close();hudActions_.close();orderLines_.close();dialogueCard_.close();cursorShape_.close();
    if(bridge_)retireBridge();
    process_.forceStop(staged?QString{}:winePrefix.isEmpty()?QDir(repo_).filePath(hostLobbyEnabled?"working/tests/menu-host-dx6-wine":"working/tests/menu-live-wine"):winePrefix,
        [this,staged,completed=std::move(completed)](bool ok,const QString& error){
            preparing_=false;bridge_.reset();
            if(ok&&!staged&&!root_.isEmpty())recoverStoppedSaves(std::move(completed));
            else completed(ok,error);
        });
}
void LiveMenuSession::recoverStoppedSaves(std::function<void(bool,const QString&)> completed){
    saveRecoveryCompleted_=std::move(completed);
    saveRecoveryTimeout_.start();
    saveRecovery_.start("python3",{"-B",QDir(repo_).filePath("tools/menu_save_store.py"),"--stopped-session",root_});
}
bool LiveMenuSession::request(quint32 action,quint32 argument,const std::array<int,17>* rules){
    auto observe=[&](bool accepted,const QString& reason){if(!accepted)menuWitness(MNM_MTL_REQUEST_REFUSED,nullptr,action);if(requestObserved)requestObserved(action,accepted,reason,state_);return accepted;};
    if(mediaActive_||!active_||inBattle_||pending_||transition_||deferredMenuRequest_||resultsAction_||clock_.elapsed()-lastState_>MNM_MENU_V1_LEASE_MS)
        return observe(false,QString("Session unavailable: media=%1 active=%2 battle=%3 pending=%4 transition=%5 results=%6").arg(mediaActive_).arg(active_).arg(inBattle_).arg(pending_).arg(transition_).arg(resultsAction_));
    const bool firstMain=state_.screen==3&&action==MNM_MENU_OPEN_QUICK&&!menuTimeline_.resolved();
    if(firstMain&&!menuTimeline_.tracked())menuWitness(MNM_MTL_REQUEST_BEFORE,nullptr,action,bridge_->requestedSequence()+1);
    if(!bridge_->request(action,state_,argument,rules)){
        if(bridge_->readUnstable()){
            const auto ownedRules=rules?std::make_shared<const std::array<int,17>>(*rules):nullptr;
            return deferMenuRequest([this,action,argument,ownedRules]{return request(action,argument,ownedRules.get());});
        }
        return observe(false,"Current wire ownership or request admission changed");
    }
    quitting_=action==MNM_MENU_QUIT;pending_=true;requestedAt_=clock_.elapsed();action_=action;
    campaignEnterGeneration_=campaignEnterKind_=campaignEnterThread_=campaignEnterHandoff_=campaignEnterRegion_=0;
    if(progressedMenusEnabled&&action==MNM_MENU_REGION_ENTER){
        campaignEnterGeneration_=state_.generation;campaignEnterThread_=state_.thread;campaignEnterHandoff_=state_.region.enterHandoff;
        campaignEnterRegion_=state_.region.region;
        campaignEnterKind_=state_.region.realm=="Celtic"?1:state_.region.realm=="Greek"?2:state_.region.realm=="Medieval"?3:0;
    }
    switch(action){
    case MNM_MENU_REALM_ACTIVATE:target_=(state_.realm.rows[int(argument)-1].owned?4:18);break;
    case MNM_MENU_REALM_CHARACTER:target_=20;break;
    case MNM_MENU_REALM_GRIMOIRE:case MNM_MENU_REALM_SPELLBOX:target_=0;break;
    case MNM_MENU_REGION_CANCEL:target_=progressedMenusEnabled&&state_.region.different?4:3;break;
    case MNM_MENU_REGION_CHARACTER:target_=20;break;
    case MNM_MENU_REGION_SPELLBOX:target_=0;break;
    case MNM_MENU_CHARACTER_ADJUST:target_=20;break;
    case MNM_MENU_LOBBY_CANCEL:case MNM_MENU_SESSION_CANCEL:case MNM_MENU_MULTIPLAYER_CANCEL:case MNM_MENU_OPEN_QUICK:case MNM_MENU_SETUP_CANCEL:target_=22;break;
    case MNM_MENU_OPEN_CREATE:target_=15;break;
    case MNM_MENU_OPEN_JOIN:target_=16;break;
    case MNM_MENU_OPEN_SINGLE:case MNM_MENU_MAP_OK:case MNM_MENU_MAP_CANCEL:case MNM_MENU_SETUP_PLAYER:case MNM_MENU_SETUP_APPLY:target_=14;break;
    case MNM_MENU_GRIMOIRE_CLOSE:case MNM_MENU_NEW_GAME:case MNM_MENU_REGION_DIFFICULTY:target_=18;break;
    case MNM_MENU_REGION_GRIMOIRE:case MNM_MENU_GRIMOIRE_SELECT:target_=MNM_MENU_GRIMOIRE_SCREEN;break;
    case MNM_MENU_OPEN_LOAD:target_=MNM_MENU_LOAD_SCREEN;break;
    case MNM_MENU_OPEN_PREFERENCES:target_=10;break;
    case MNM_MENU_SETUP_MAP:target_=25;break;
    default:target_=3;break;
    }
    if(firstMain){menuWitness(MNM_MTL_REQUEST_PUBLISHED);if(menuTimeline_.suppressRead())menuWitness(MNM_MTL_READ_SUPPRESSED);}
    observe(true,{});
    if(stateChanged){auto waiting=state_;waiting.ready=0;stateChanged(waiting);}return true;
}
bool LiveMenuSession::requestPreferences(quint32 action,const std::array<int,7>& values,quint32 slider){
    if(mediaActive_||!preferencesMenusEnabled||!active_||inBattle_||pending_||transition_||deferredMenuRequest_||resultsAction_||state_.screen!=10||clock_.elapsed()-lastState_>MNM_MENU_V1_LEASE_MS||!bridge_->requestPreferences(action,state_,values,slider))return false;
    if(action==MNM_MENU_PREFERENCES_OK){preferencesToSave_=true;acceptedPreferences_=values;}
    pending_=true;requestedAt_=clock_.elapsed();action_=action;target_=action==MNM_MENU_PREFERENCES_PREVIEW?10:3;
    if(action!=MNM_MENU_PREFERENCES_PREVIEW&&stateChanged){auto waiting=state_;waiting.ready=0;stateChanged(waiting);}return true;
}
bool LiveMenuSession::requestDefeatContinue(){
    if(!campaignDefeatEnabled||state_.screen!=MNM_MENU_DEFEAT_SCREEN)return false;
    return request(MNM_MENU_DEFEAT_OK);
}
bool LiveMenuSession::beginOriginalRealmControls(){
    if(!progressedMenusEnabled||!realmMenusEnabled||!active_||mediaActive_||inBattle_||pending_||transition_||deferredMenuRequest_||resultsAction_||
       !bridge_||!originalViewportRequested||state_.screen!=4||!state_.ready||clock_.elapsed()-lastState_>MNM_MENU_V1_LEASE_MS)return false;
    MenuBridge::State current;
    if(!bridge_->read(current)||current.screen!=4||!current.ready||current.handoff||current.status!=MNM_MENU_OK||current.realm.actions!=7||
       current.generation!=state_.generation||current.thread!=state_.thread||current.ack!=state_.ack||current.ack!=bridge_->requestedSequence())return false;
    // The original owns its mode4 Mini, confirmation and save. Keep the lease
    // and normal fresh-parent restoration while disabling native requests.
    state_=current;sequence_=current.sequence;lastState_=clock_.elapsed();inBattle_=true;
    if(stateChanged){auto waiting=current;waiting.ready=0;stateChanged(waiting);}
    originalViewportRequested();return true;
}
bool LiveMenuSession::sameResults(const MenuBridge::State& state) const {
    const auto bit=resultsAction_==MNM_MENU_RESULT_CONTINUE?1u:2u;
    return state.screen==MNM_MENU_RESULT_SCREEN&&state.thread==resultsThread_&&
        state.results.context==1&&state.results.depth==resultsDepth_&&(state.results.actions&bit);
}
bool LiveMenuSession::requestResults(quint32 action){
    if(mediaActive_||!active_||(action!=MNM_MENU_RESULT_CONTINUE&&action!=MNM_MENU_RESULT_QUIT))return false;
    if(resultsAction_)return resultsAction_==action; // Coalesce repeated input.
    const auto bit=action==MNM_MENU_RESULT_CONTINUE?1u:2u;
    if(!active_||inBattle_||pending_||transition_||deferredMenuRequest_||!bridge_||state_.screen!=MNM_MENU_RESULT_SCREEN||
       state_.results.context!=1||!state_.thread||!(state_.results.actions&bit)||
       clock_.elapsed()-lastState_>MNM_MENU_V1_LEASE_MS)return false;
    resultsAction_=action;resultsThread_=state_.thread;resultsDepth_=state_.results.depth;
    resultsRequestedAt_=clock_.elapsed();submitResults();
    if(!active_)return false;
    if(resultsAction_&&stateChanged){auto waiting=state_;waiting.ready=0;stateChanged(waiting);}
    return true;
}
void LiveMenuSession::submitResults(){
    if(mediaActive_||!resultsAction_||pending_)return;
    MenuBridge::State current;
    if(!bridge_->read(current))return;
    if(!sameResults(current)||current.ack!=bridge_->requestedSequence()||current.status==MNM_MENU_RETIRED){
        fallback("Results ownership changed before the action could run; using original controls.");return;
    }
    if(!current.ready||!bridge_->request(resultsAction_,current))return;
    // A fresh generation can update rows/readiness without changing the Results
    // visit. Preserve the published request's exact acknowledgement identity.
    state_=current;sequence_=current.sequence;lastState_=clock_.elapsed();
    pending_=true;requestedAt_=clock_.elapsed();action_=resultsAction_;
}
bool LiveMenuSession::requestMini(quint32 action){
    QString refusal;
    if(mediaActive_||!miniMenusEnabled()||!active_||inBattle_||pending_||transition_||deferredMenuRequest_||state_.screen!=MNM_MENU_MINI_SCREEN)refusal="host ownership";
    else if(clock_.elapsed()-lastState_>MNM_MENU_V1_LEASE_MS)refusal="host lease expired";
    else if(!bridge_->request(action,state_))refusal="wire readiness or generation changed";
    if(!refusal.isEmpty()){if(miniRequestObserved)miniRequestObserved(action,false,refusal,state_);return false;}
    pending_=true;requestedAt_=clock_.elapsed();action_=action;
    miniDrainUntil_=0;
    storageOpeningGeneration_=(action==MNM_MENU_MINI_LOAD||action==MNM_MENU_MINI_SAVE)?state_.generation:0;
    preferencesOpeningGeneration_=action==MNM_MENU_MINI_PREFERENCES?state_.generation:0;
    if(miniRequestObserved)miniRequestObserved(action,true,{},state_);
    if(stateChanged){auto waiting=state_;waiting.ready=0;stateChanged(waiting);}return true;
}
bool LiveMenuSession::requestMultiplayer(quint32 action,quint32 transport,const QString& gameName,const QString& userName){
    if(!multiplayerMenusEnabled||!active_||inBattle_||pending_||transition_||deferredMenuRequest_||clock_.elapsed()-lastState_>MNM_MENU_V1_LEASE_MS||!bridge_->requestMultiplayer(action,state_,transport,gameName,userName))return false;
    pending_=true;requestedAt_=clock_.elapsed();action_=action;target_=22;
    if(stateChanged){auto waiting=state_;waiting.ready=0;stateChanged(waiting);}return true;
}
bool LiveMenuSession::requestStorage(quint32 action,quint32 row,const QString& name){
    auto observe=[&](bool accepted,const QString& reason){if(storageRequestObserved)storageRequestObserved(action,accepted,reason,state_);return accepted;};
    if(mediaActive_||!storageMenusEnabled||!active_||inBattle_||pending_||transition_||deferredMenuRequest_||clock_.elapsed()-lastState_>MNM_MENU_V1_LEASE_MS)
        return observe(false,"Storage host ownership or lease unavailable");
    if(!bridge_->requestStorage(action,state_,row,name)){
        if(bridge_->readUnstable())return deferMenuRequest([this,action,row,name]{return requestStorage(action,row,name);});
        return observe(false,"Storage wire ownership or request admission changed");
    }
    pending_=true;requestedAt_=clock_.elapsed();action_=action;target_=state_.screen;
    observe(true,{});
    if(stateChanged){auto waiting=state_;waiting.ready=0;stateChanged(waiting);}return true;
}
bool LiveMenuSession::deferMenuRequest(std::function<bool()> retry){
    deferredMenuRequest_=std::move(retry);deferredMenuRequestAt_=clock_.elapsed();
    if(output)output("Menu publication in progress; retaining the action until a stable snapshot.\n");
    if(stateChanged){auto waiting=state_;waiting.ready=0;stateChanged(waiting);}
    return true;
}
bool LiveMenuSession::requestExit(){
    if(mediaActive_||deferredMenuRequest_||!active_||inBattle_||!sequence_||(!pending_&&!transition_&&state_.screen!=3&&state_.screen!=22&&state_.screen!=14&&state_.screen!=25&&state_.screen!=MNM_MENU_RESULT_SCREEN&&state_.screen!=10&&state_.screen!=18&&state_.screen!=MNM_MENU_DEFEAT_SCREEN&&state_.screen!=MNM_MENU_LOAD_SCREEN&&state_.screen!=13&&state_.screen!=MNM_MENU_GRIMOIRE_SCREEN&&state_.screen!=15&&state_.screen!=16&&state_.screen!=21&&state_.screen!=24))return false;
    exitRequested_=true;
    if(!pending_&&!transition_&&state_.ready){
        const bool accepted=state_.screen==24?request(MNM_MENU_LOBBY_CANCEL):state_.screen==21?request(MNM_MENU_SESSION_CANCEL):(state_.screen==15||state_.screen==16)?requestMultiplayer(MNM_MENU_MULTIPLAYER_CANCEL):state_.screen==MNM_MENU_GRIMOIRE_SCREEN?request(MNM_MENU_GRIMOIRE_CLOSE):state_.screen==MNM_MENU_DEFEAT_SCREEN?requestDefeatContinue():state_.screen==18?request(MNM_MENU_REGION_CANCEL):state_.screen==10?requestPreferences(MNM_MENU_PREFERENCES_CANCEL,state_.preferences.values):state_.screen==MNM_MENU_RESULT_SCREEN?requestResults(MNM_MENU_RESULT_QUIT):request(state_.screen==25?MNM_MENU_MAP_CANCEL:state_.screen==14?MNM_MENU_SETUP_CANCEL:state_.screen==22?MNM_MENU_BACK:MNM_MENU_QUIT);
        if(!accepted){exitRequested_=false;return false;}
    }
    return true;
}
bool LiveMenuSession::finishSpells(const std::array<int,63>& assignments){
    if(mediaActive_||!active_||inBattle_||pending_||transition_||deferredMenuRequest_||resultsAction_||clock_.elapsed()-lastState_>MNM_MENU_V1_LEASE_MS||!bridge_->finishSpells(state_,assignments))return false;
    pending_=true;requestedAt_=clock_.elapsed();action_=MNM_MENU_SPELL_FINISH;
    if(stateChanged){auto waiting=state_;waiting.ready=0;stateChanged(waiting);}return true;
}
void LiveMenuSession::fallback(const QString& reason){
    deferredMenuRequest_={};
    if(transitionFailureObserved){
        const auto now=clock_.isValid()?clock_.elapsed():0;
        TransitionDiagnostic d;d.request=bridge_?bridge_->requestedSequence():0;d.action=action_;d.target=target_;
        d.flags=(pending_?1u:0u)|(transition_?2u:0u)|(active_?4u:0u)|(mediaActive_?8u:0u)|(inBattle_?16u:0u);
        d.generation=state_.generation;d.screen=state_.screen;d.ready=state_.ready;d.ack=state_.ack;d.status=state_.status;d.sequence=state_.sequence;d.handoff=state_.handoff;
        d.requestAgeMs=qMax<qint64>(0,now-requestedAt_);d.stateAgeMs=qMax<qint64>(0,now-lastState_);transitionFailureObserved(d);
    }
    menuWitness(MNM_MTL_FALLBACK);
    storageOpeningGeneration_=preferencesOpeningGeneration_=0;resultsAction_=0;preferencesToSave_=false;active_=false;bypass_=!nativeOnlyEnabled;timer_.stop();pending_=transition_=inBattle_=false;if(bridge_)retireBridge();
    if(failed)failed(reason);
}
void LiveMenuSession::saveAcceptedPreferences(){
    if(!preferencesToSave_)return;
    HostTimingTrace trace("preferences-persistence");
    preferencesToSave_=false;QString error;
    publishPreferences();
    if(!preferencesStore_.accept(QDir(root_).filePath("game/CFG/prefs.cfg"),acceptedPreferences_,&error)&&output)
        output("Preferences remain available in this session; persistence failed: "+error+"\n");
}
void LiveMenuSession::publishPreferences(){
    for(const auto& result:preferencesStore_.takeResults())if(output)
        output(result.saved?"Preferences saved for future launches.\n":"Preferences remain available in this session; persistence failed: "+result.error+"\n");
}
bool LiveMenuSession::cpuReadWaiting(qint64 now) const{
    return cpuRead_?(now>=cpuReadStarted_ && now-cpuReadStarted_<=10000):now<cpuReadGrace_;
}
void LiveMenuSession::renderingProgress(std::uint64_t ticket,bool worldImportPending){
    if(!active_||!bridge_)return;
    const auto now=clock_.elapsed();
    // The engine can wait behind two queued Worlds before it can service
    // Mini. Give an already submitted Mini action one lease after the last
    // observed import work. This never refreshes a snapshot or resends.
    if(worldImportPending && pending_ && state_.screen==MNM_MENU_MINI_SCREEN)
        miniDrainUntil_=now+MNM_MENU_V1_LEASE_MS;
    if(ticket!=cpuRead_){
        cpuReadGrace_=cpuRead_&&cpuReadWaiting(now)?now+MNM_MENU_V1_LEASE_MS:0;
        cpuRead_=ticket;cpuReadStarted_=now;if(ticket)cpuReadGrace_=0;
    }
    bridge_->heartbeat();
    idleCreatures_.heartbeat(active_&&inBattle_&&!mediaActive_&&!quitting_);
    hudActions_.heartbeat(active_&&inBattle_&&!mediaActive_&&!quitting_);
}
bool LiveMenuSession::restoreMiniStorage(const MenuBridge::State& next){
    // The ACK may already contain the destination's ready generation. Compare
    // against the requesting Mini visit, not against that ACK snapshot.
    if(!storageOpeningGeneration_||!storageMenusEnabled||!next.ready||
       next.screen!=(action_==MNM_MENU_MINI_LOAD?MNM_MENU_LOAD_SCREEN:MNM_MENU_SAVE_SCREEN)||
       next.storage.parent!=MNM_MENU_MINI_SCREEN||next.storage.depth!=6||
       next.thread!=state_.thread||next.ack!=state_.ack||next.status!=MNM_MENU_OK||
       next.generation==storageOpeningGeneration_)return false;
    storageOpeningGeneration_=0;inBattle_=false;state_=next;
    if(stateChanged)stateChanged(next);
    return true;
}
bool LiveMenuSession::restoreCampaignPreferences(const MenuBridge::State& next){
    // Readiness can arrive in the opening ACK itself. Its generation must be
    // newer than the requesting Mini visit, rather than newer than the ACK.
    // Original-controlled entry retains its prior fresh-state admission.
    if(!campaignPreferencesEnabled||!next.ready||
       next.screen!=10||next.preferences.parentScreen!=17||next.preferences.depth!=6||
       next.thread!=state_.thread||next.ack!=state_.ack||next.status!=MNM_MENU_OK||
       next.generation==(preferencesOpeningGeneration_?preferencesOpeningGeneration_:state_.generation))return false;
    preferencesOpeningGeneration_=0;inBattle_=false;state_=next;
    if(stateChanged)stateChanged(next);
    return true;
}
void LiveMenuSession::poll(){
    publishPreferences();
    if(!active_||!bridge_)return;
    if(!mediaActive_&&resultsAction_&&clock_.elapsed()-resultsRequestedAt_>10000){
        fallback("Results action did not become ready within ten seconds; using original controls.");return;
    }
    bridge_->heartbeat();
    idleCreatures_.heartbeat(active_&&inBattle_&&!mediaActive_&&!quitting_);
    hudActions_.heartbeat(active_&&inBattle_&&!mediaActive_&&!quitting_);
    // A movie owns presentation and input. Keep the lease alive while leaving
    // the latest engine state unread for delivery after playback completes.
    if(mediaActive_)return;
    if(deferredMenuRequest_){
        const auto started=deferredMenuRequestAt_;
        if(clock_.elapsed()-started>500){fallback("Menu publication did not stabilize within 500 milliseconds.");return;}
        auto retry=std::move(deferredMenuRequest_);
        if(!retry()){fallback("Menu ownership changed while an action waited for publication.");return;}
        if(deferredMenuRequest_){deferredMenuRequestAt_=started;return;}
    }
    MenuBridge::State next;
    if(!menuTimeline_.suppressRead()&&bridge_->read(next)&&next.sequence!=sequence_){
        menuWitness(MNM_MTL_ENGINE_READ,&next);
        if(menuTimeline_.tracked()&&!menuTimeline_.resolved()&&next.screen==22&&next.ready&&next.ack==bridge_->requestedSequence()){menuWitness(MNM_MTL_DESTINATION_READY,&next);menuTimeline_.resolve();}
        sequence_=next.sequence;lastState_=clock_.elapsed();
        if(next.status==MNM_MENU_RETIRED){fallback("Menu adapter retired; using original menus.");return;}
        if(pending_&&next.ack!=state_.ack){
            if(action_==MNM_MENU_DEFEAT_OK &&
               (next.ack!=bridge_->requestedSequence()||next.thread!=state_.thread)){
                fallback("Campaign Continue acknowledgement identity differs; using original controls.");return;
            }
            if(((progressedMenusEnabled&&(state_.screen==18||action_==MNM_MENU_DEFEAT_OK||action_==MNM_MENU_SPELL_FINISH||(campaignBookEnabled&&(action_==MNM_MENU_GRIMOIRE_SELECT||action_==MNM_MENU_GRIMOIRE_CLOSE))))||(action_>=MNM_MENU_REALM_ACTIVATE&&action_<=MNM_MENU_REGION_SPELLBOX)||action_==MNM_MENU_CHARACTER_ADJUST||action_==MNM_MENU_CHARACTER_OK||action_==MNM_MENU_CHARACTER_CANCEL)&&
               (next.ack!=bridge_->requestedSequence()||next.thread!=state_.thread)){
                fallback("Menu acknowledgement identity differs; using original menus.");return;
            }
            if((storageOpeningGeneration_||preferencesOpeningGeneration_)&&(next.ack!=bridge_->requestedSequence()||next.thread!=state_.thread)){
                fallback("Mini destination acknowledgement identity differs; using original controls.");return;
            }
            if(resultsAction_){
                if(next.ack!=bridge_->requestedSequence()||next.thread!=resultsThread_){
                    fallback("Results acknowledgement identity differs; using original controls.");return;
                }
                if(next.status==MNM_MENU_STALE||next.status==MNM_MENU_UNAVAILABLE){
                    // channel.h rejects these before result_dispatch's original
                    // callback. Keep the intent, never reuse the consumed ID.
                    // A changed owner/context/stack cannot inherit this intent.
                    if(!sameResults(next)){fallback("Results changed while rejecting the action; using original controls.");return;}
                    pending_=false;state_=next;
                    if(output)output("Results changed before dispatch; waiting for fresh readiness.\n");
                    if(stateChanged){auto waiting=next;waiting.ready=0;stateChanged(waiting);}
                    return;
                }
                resultsAction_=0;
            }
            if(progressedMenusEnabled&&action_==MNM_MENU_REGION_ENTER&&
               (next.ack!=bridge_->requestedSequence()||next.thread!=campaignEnterThread_)){
                fallback("Campaign Enter acknowledgement identity differs; using original controls.");return;
            }
            pending_=false;
            if(next.status!=MNM_MENU_OK){fallback(QString("Menu action rejected (%1); using original menus.").arg(next.status));return;}
            if(campaignBookEnabled&&action_==MNM_MENU_GRIMOIRE_CLOSE){inBattle_=true;transition_=false;state_=next;if(originalViewportRequested)originalViewportRequested();return;}
            if(action_==MNM_MENU_CHARACTER_OK||action_==MNM_MENU_CHARACTER_CANCEL){
                inBattle_=true;transition_=false;state_=next;if(originalViewportRequested)originalViewportRequested();return;
            }
            if(action_==MNM_MENU_REGION_ENTER){
                // The original can finish travel before its ACK is read. The
                // completed, fresh same-Realm parent is stronger than a transient
                // handoff flag, and does not authorize a second dispatch.
                if(progressedMenusEnabled&&campaignEnterGeneration_&&campaignEnterHandoff_==MNM_MENU_HANDOFF_CAMPAIGN_RETURN&&
                   next.ready&&next.screen==4&&!next.handoff&&next.generation!=campaignEnterGeneration_&&next.realm.kind==campaignEnterKind_&&next.realm.destination==campaignEnterRegion_){
                    campaignEnterGeneration_=0;inBattle_=false;transition_=false;state_=next;if(stateChanged)stateChanged(next);return;
                }
                if(progressedMenusEnabled&&next.handoff==MNM_MENU_HANDOFF_CAMPAIGN_RETURN){inBattle_=true;transition_=false;state_=next;if(originalViewportRequested)originalViewportRequested();return;}
                if(next.handoff!=3){fallback("Original campaign Enter returned an unknown destination; using original controls.");return;}
                inBattle_=true;transition_=false;state_=next;if(battleStarted)battleStarted(3);return;
            }
            if(action_==MNM_MENU_SETUP_START){
                if(!next.handoff){fallback("Engine Start returned an unknown destination; using original viewport.");return;}
                if(next.handoff==1){transition_=true;target_=7;state_=next;return;}
                inBattle_=true;transition_=false;state_=next;
                if(battleStarted)battleStarted(next.handoff);
                return;
            }
            if(action_==MNM_MENU_SPELL_FINISH){
                const bool campaign=campaignSpellboxEnabled&&!state_.spells.mode;
                if(next.handoff!=(campaign?MNM_MENU_HANDOFF_CAMPAIGN_RETURN:2u)){fallback("Original spell selection returned an unknown destination.");return;}
                inBattle_=true;transition_=false;state_=next;if(campaign){if(originalViewportRequested)originalViewportRequested();}else if(battleStarted)battleStarted(2);return;
            }
            if(progressedMenusEnabled&&state_.screen==18&&(action_==MNM_MENU_REGION_CHARACTER||action_==MNM_MENU_REGION_SPELLBOX||action_==MNM_MENU_REGION_GRIMOIRE)){
                inBattle_=true;transition_=false;state_=next;if(originalViewportRequested)originalViewportRequested();return;
            }
            if(realmMenusEnabled&&state_.screen==4&&(action_==MNM_MENU_REALM_CHARACTER||action_==MNM_MENU_REALM_GRIMOIRE||action_==MNM_MENU_REALM_SPELLBOX)){
                inBattle_=true;transition_=false;state_=next;if(originalViewportRequested)originalViewportRequested();return;
            }
            if(state_.screen==10&&state_.preferences.parentScreen==17&&(action_==MNM_MENU_PREFERENCES_OK||action_==MNM_MENU_PREFERENCES_CANCEL)){
                if(action_==MNM_MENU_PREFERENCES_OK)saveAcceptedPreferences();
                inBattle_=true;transition_=false;state_=next;if(originalViewportRequested)originalViewportRequested();return;
            }
            if(action_==MNM_MENU_SESSION_JOIN||action_==MNM_MENU_MULTIPLAYER_SUBMIT||action_==MNM_MENU_STORAGE_ACCEPT||action_==MNM_MENU_STORAGE_CANCEL||action_==MNM_MENU_MINI_RESTART||action_==MNM_MENU_MINI_LOAD||action_==MNM_MENU_MINI_SAVE||action_==MNM_MENU_DEFEAT_OK||action_==MNM_MENU_RESULT_CONTINUE||action_==MNM_MENU_RESULT_QUIT||action_==MNM_MENU_MINI_CANCEL||action_==MNM_MENU_MINI_PREFERENCES||action_==MNM_MENU_MINI_QUIT){
                // Campaign Continue can likewise return all the way to Main
                // before this poll sees its ACK. Preserve that fresh ready root
                // instead of requiring a second, nonexistent generation.
                if(action_==MNM_MENU_DEFEAT_OK && next.ready && next.screen==3 &&
                   !next.handoff && next.generation!=state_.generation){
                    inBattle_=false;transition_=false;state_=next;
                    if(stateChanged)stateChanged(next);
                    return;
                }
                // Quit can finish the return before its ACK is read. Results
                // ownership/thread/ACK and OK status were checked above. Do not
                // require another generation after this already-ready root.
                if(action_==MNM_MENU_RESULT_QUIT && next.ready && (next.screen==3||next.screen==22) && !next.handoff){
                    inBattle_=false;transition_=false;state_=next;
                    if(stateChanged)stateChanged(next);
                    return;
                }
                // Original viewport owns gameplay and Preferences; when nativeConfirmModalsEnabled
                // is active, Quit confirmation stays in native Qt (NativeConfirmModal) without
                // dropping to the 800x600 viewport.
                inBattle_=true;transition_=false;state_=next;
                if(action_==MNM_MENU_MINI_QUIT&&nativeConfirmModalsEnabled)return;
                if(restoreMiniStorage(next)||restoreCampaignPreferences(next))return;
                if(originalViewportRequested)originalViewportRequested();
                return;
            }
            if(quitting_){
                if(next.ack!=bridge_->requestedSequence() || next.thread!=state_.thread){
                    fallback("Original Main Quit acknowledgement identity differs.");return;
                }
                normalQuitAccepted_=true;
                // Quit was accepted by the original callback. No further menu ticks
                // are required while the original engine shuts down.
                timer_.stop();active_=false;retireBridge();
                if(output)output("Original game Quit accepted; waiting for the launcher to finish.\n");
                return;
            }
            transition_=action_!=MNM_MENU_PREFERENCES_PREVIEW&&action_!=MNM_MENU_REGION_DIFFICULTY&&action_!=MNM_MENU_CHARACTER_ADJUST;
        }
        if(!inBattle_&&!pending_&&state_.screen==7&&next.screen==0&&next.handoff==(campaignSpellboxEnabled&&!state_.spells.mode?4u:2u)){inBattle_=true;transition_=false;const bool campaign=campaignSpellboxEnabled&&!state_.spells.mode;state_=next;if(campaign){if(originalViewportRequested)originalViewportRequested();}else if(battleStarted)battleStarted(2);return;}
        if(hostLobbyEnabled&&!inBattle_&&!pending_&&!transition_&&state_.screen==24&&next.screen==0&&next.thread==state_.thread&&next.ack==state_.ack){
            inBattle_=true;transition_=false;state_=next;if(originalViewportRequested)originalViewportRequested();return;
        }
        if(storageMenusEnabled&&!inBattle_&&(next.screen==MNM_MENU_LOAD_SCREEN||next.screen==13)&&next.storage.modal&&next.thread==state_.thread&&next.ack==state_.ack){
            inBattle_=true;transition_=false;state_=next;
            if(!nativeConfirmModalsEnabled&&originalViewportRequested)originalViewportRequested();
            return;
        }
        if(inBattle_){
            if(restoreMiniStorage(next)||restoreCampaignPreferences(next))return;
            if(progressedMenusEnabled&&next.ready&&(next.screen==18||next.screen==MNM_MENU_GRIMOIRE_SCREEN||(campaignSpellboxEnabled&&next.screen==7))&&next.thread==state_.thread&&next.generation!=state_.generation&&next.ack==state_.ack&&next.status==MNM_MENU_OK){
                inBattle_=false;state_=next;if(stateChanged)stateChanged(next);return;
            }
            if(realmMenusEnabled&&next.ready&&next.screen==4&&next.thread==state_.thread&&next.generation!=state_.generation&&next.ack==state_.ack&&next.status==MNM_MENU_OK){
                inBattle_=false;state_=next;if(stateChanged)stateChanged(next);return;
            }
            if(characterMenusEnabled&&next.ready&&next.screen==20&&next.thread==state_.thread&&next.generation!=state_.generation&&next.ack==state_.ack&&next.status==MNM_MENU_OK){
                inBattle_=false;state_=next;if(stateChanged)stateChanged(next);return;
            }
            // Only a fresh, engine-confirmed return to a supported root menu
            // restores command ownership. Setup ticks during Start are ignored.
            if(next.ready&&((campaignDefeatEnabled&&next.screen==MNM_MENU_DEFEAT_SCREEN)||next.screen==MNM_MENU_RESULT_SCREEN)&&next.thread==state_.thread&&next.generation!=state_.generation&&next.ack==state_.ack&&next.status==MNM_MENU_OK){
                inBattle_=false;state_=next;if(stateChanged)stateChanged(next);return;
            }
            if(hostLobbyEnabled&&next.ready&&next.screen==24&&next.thread==state_.thread&&next.generation!=state_.generation&&next.ack==state_.ack&&next.status==MNM_MENU_OK){
                inBattle_=false;state_=next;if(stateChanged)stateChanged(next);return;
            }
            if(sessionMenusEnabled&&next.ready&&next.screen==21&&next.thread==state_.thread&&next.generation!=state_.generation&&next.ack==state_.ack&&next.status==MNM_MENU_OK){
                inBattle_=false;state_=next;if(stateChanged)stateChanged(next);return;
            }
            if(multiplayerMenusEnabled&&next.ready&&(next.screen==15||next.screen==16)&&next.thread==state_.thread&&next.generation!=state_.generation&&next.ack==state_.ack&&next.status==MNM_MENU_OK){
                inBattle_=false;state_=next;if(stateChanged)stateChanged(next);return;
            }
            if(!storageOpeningGeneration_&&storageMenusEnabled&&next.ready&&(next.screen==MNM_MENU_LOAD_SCREEN||next.screen==13)&&next.thread==state_.thread&&next.generation!=state_.generation&&next.ack==state_.ack&&next.status==MNM_MENU_OK){
                inBattle_=false;state_=next;if(stateChanged)stateChanged(next);return;
            }
            if(miniMenusEnabled()&&next.ready&&next.screen==MNM_MENU_MINI_SCREEN&&(next.mini.battle||(campaignMiniEnabled&&next.mini.context==5&&next.mini.mode==2))&&!next.mini.confirmation&&
               next.thread==state_.thread&&next.generation!=state_.generation&&next.ack==state_.ack&&next.status==MNM_MENU_OK){
                inBattle_=false;state_=next;if(stateChanged)stateChanged(next);return;
            }
            if(!next.ready||(next.screen!=3&&next.screen!=22)||next.handoff||next.thread!=state_.thread||next.generation==state_.generation||next.ack!=state_.ack||next.status!=MNM_MENU_OK)return;
            inBattle_=false;
            if(output)output("Original battle returned; restoring native menus.\n");
        }
        if(preferencesToSave_&&!pending_&&next.ready&&next.screen==3){
            saveAcceptedPreferences();
        }
        if(resultsAction_&&!pending_&&!sameResults(next)){
            fallback("Results ownership changed before the action could run; using original controls.");return;
        }
        state_=next;
        if(transition_&&next.screen==target_&&next.ready)transition_=false;
        if(stateChanged){if((pending_&&action_!=MNM_MENU_PREFERENCES_PREVIEW)||transition_||resultsAction_)next.ready=0;stateChanged(next);}
        if(exitRequested_&&!pending_&&!transition_&&state_.ready){
            if(state_.screen==24)request(MNM_MENU_LOBBY_CANCEL);
            else if(state_.screen==21)request(MNM_MENU_SESSION_CANCEL);
            else if(state_.screen==15||state_.screen==16)requestMultiplayer(MNM_MENU_MULTIPLAYER_CANCEL);
            else if(state_.screen==MNM_MENU_GRIMOIRE_SCREEN)request(MNM_MENU_GRIMOIRE_CLOSE);
            else if(state_.screen==MNM_MENU_LOAD_SCREEN||state_.screen==13)requestStorage(MNM_MENU_STORAGE_CANCEL);
            else if(state_.screen==MNM_MENU_DEFEAT_SCREEN)requestDefeatContinue();
            else if(state_.screen==18)request(MNM_MENU_REGION_CANCEL);
            else if(state_.screen==10)requestPreferences(MNM_MENU_PREFERENCES_CANCEL,state_.preferences.values);
            else if(state_.screen==MNM_MENU_RESULT_SCREEN)requestResults(MNM_MENU_RESULT_QUIT);
            else request(state_.screen==25?MNM_MENU_MAP_CANCEL:state_.screen==14?MNM_MENU_SETUP_CANCEL:state_.screen==22?MNM_MENU_BACK:MNM_MENU_QUIT);
        }
    }
    if(resultsAction_)submitResults();
    const auto now=clock_.elapsed();
    const bool draining=pending_ && state_.screen==MNM_MENU_MINI_SCREEN && now<miniDrainUntil_;
    const bool stale=now-lastState_>(sequence_?MNM_MENU_V1_LEASE_MS:120000);
    const bool overdue=(pending_||transition_) && now-requestedAt_>10000;
    if(!mediaActive_ && !inBattle_ && !cpuReadWaiting(now) && ((stale && !draining) || overdue))
        fallback("Menu adapter timed out; using original menus. Requests will not be retried.");
}

void LiveMenuSession::menuWitness(quint32 event,const MenuBridge::State* observed,quint32 action,quint32 request){
    if(!menuTimeline_.enabled())return;
    const bool terminal=event==MNM_MTL_RETIRE_BEFORE||event==MNM_MTL_RETIRE_AFTER;
    if(event!=MNM_MTL_CREATED&&event!=MNM_MTL_REQUEST_BEFORE&&!terminal&&(!menuTimeline_.tracked()||menuTimeline_.resolved()))return;
    const auto& snapshot=observed?*observed:state_;
    const auto now=clock_.isValid()?clock_.elapsed():0;
    std::array<quint32,16> row{};
    row[4]=request==UINT32_MAX?(bridge_?bridge_->requestedSequence():0):request;
    row[5]=action==UINT32_MAX?action_:action;row[6]=snapshot.ack;
    row[7]=snapshot.generation;row[8]=snapshot.screen;row[9]=snapshot.status;row[10]=snapshot.sequence;
    row[11]=(pending_?1u:0u)|(transition_?2u:0u)|(active_?4u:0u)|(mediaActive_?8u:0u)|(inBattle_?16u:0u);
    row[12]=quint32(qMax<qint64>(0,now-requestedAt_));row[13]=quint32(qMax<qint64>(0,now-lastState_));row[14]=target_;
    menuTimeline_.record(event,row);
}
void LiveMenuSession::retireBridge(){
    if(!bridge_)return;
    menuWitness(MNM_MTL_RETIRE_BEFORE);bridge_->retire();menuWitness(MNM_MTL_RETIRE_AFTER);
}
