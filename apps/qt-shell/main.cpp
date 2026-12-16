#include "../../renderer/failure_diagnostics.hpp"
#include "pending_cpu_fault_test.hpp"
#include "gui_surface_loss_probe.hpp"
#include "watchdog_host_fault.hpp"
#include "host_event_trace.hpp"
#include "live_realm_controller.hpp"
#include "live_character_controller.hpp"
#include "../../protocols/include/mnm/menu_v18.h"
#include "menu_audio_controller.hpp"
#include "menu_music_controller.hpp"
#include <QMediaDevices>
#include <QSettings>
#include "creature_title_preference.hpp"
#include "idle_creatures_overlay.hpp"
#include "order_lines_overlay.hpp"
#include "box_select_overlay.hpp"
#include "host_pick_coordinator.hpp"
#include "live_gameplay_hud.hpp"
#include "native_viewport_projection.hpp"
#include "audio_cli.hpp"
#include "voice_bridge.hpp"
#include "music_bridge.hpp"
#include "window_host.hpp"
#include "main_menu_widget.hpp"
#include "menu_preview.hpp"
#include "quick_battle_menu_widget.hpp"
#include "live_menu_session.hpp"
#include "native_only_session.hpp"
#include "live_battle_menu_controller.hpp"
#include "live_spell_menu_controller.hpp"
#include "live_mini_menu_controller.hpp"
#include "live_storage_menu_controller.hpp"
#include "../../protocols/include/mnm/menu_v13.h"
#include "live_result_menu_controller.hpp"
#include "live_campaign_defeat_controller.hpp"
#include "../../protocols/include/mnm/menu_v11.h"
#include "live_preferences_menu_controller.hpp"
#include "live_region_entry_controller.hpp"
#include "live_grimoire_controller.hpp"
#include "live_multiplayer_controller.hpp"
#include "live_session_selection_controller.hpp"
#include "live_host_lobby_controller.hpp"
#include "../../protocols/include/mnm/menu_v17.h"
#include "../../protocols/include/mnm/menu_v16.h"
#include "../../protocols/include/mnm/menu_v15.h"
#include "../../protocols/include/mnm/menu_v14.h"
#include "../../protocols/include/mnm/menu_v7.h"
#include "../../protocols/include/mnm/menu_v6.h"
#include "../../protocols/include/mnm/menu_v5.h"
#include "live_menu_test.hpp"
#include "../../protocols/include/mnm/menu_v2.h"
#include <QStackedWidget>
#include "media_cli.hpp"
#include "media_broker.hpp"
#include "gl_viewport.hpp"
#include "pure_native_battle_entry.hpp"
#include "pure_native_campaign_entry.hpp"
#include "viewport_presentation.hpp"
#include "dialogue_skip_overlay.hpp"
#include "native_dialogue_card.hpp"
#include "native_confirm_modal.hpp"
#include "frame_stream.hpp"
#include "input_forwarder.hpp"
#include "rts_input_policy.hpp"
#include "blit.hpp"
#include "commands.hpp"
#include "command_replay.hpp"
#include "live_command_renderer.hpp"
#include "live_command_session.hpp"
#include <QFile>
#include <QSurfaceFormat>
#include <QUuid>
#include <QRandomGenerator>
#include <memory>
#include <QApplication>
#include "game_restart_action.hpp"
#include <QCloseEvent>
#include <QComboBox>
#include <QCommandLineParser>
#include <QDir>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFileInfo>
#include <QLabel>
#include <QMainWindow>
#include <QMetaEnum>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QStatusBar>
#include <QTimer>
#include <QToolBar>
#include <QVBoxLayout>
#include <QWindow>
#include <cstdio>
#include <exception>
#include <chrono>
#include "campaign_smoke_test.hpp"
#include "resident_world_session.hpp"
#include "native_render_worker.hpp"
#include "performance_store.hpp"
#include "performance_widget.hpp"
#include <QCheckBox>
#include <QAction>
#include <QInputDialog>
#include <QKeyEvent>
#include "resident_restart_test.hpp"

class Shell final:public QMainWindow {
    const bool nativeOnly_=qEnvironmentVariable("MNM_NATIVE_ONLY")=="1";
    NativeOnlySession nativeOnlySession_;
    bool nativeOnlyStopping_=false;
    quint64 nativeCommandFrames_=0,nativePaintedFrames_=0;
    const bool nativePollTiming_=qEnvironmentVariableIntValue("MNM_RESIDENT_POLL_TIMING")==1;
    QElapsedTimer nativePollTick_;
    unsigned nativePollTimingRows_=0;
public:
    bool armPendingCpuReadFault(){return renderWorker_&&pendingCpuFault_&&pendingCpuFault_->arm();}
    QJsonObject residentFailureState() const {
        return {{"terminal",residentTerminal_},{"owners_retired",!renderWorker_&&!commands_&&!residentWorld_},
            {"timers_stopped",!frames_.isActive()&&!commandDrain_.isActive()&&!poll_.isActive()&&!inputTimer_.isActive()},
            {"frame_cleared",gl_&&gl_->frameSize().isEmpty()&&!gl_->isVisible()},
            {"input_detached",input_&&input_->target()==0},
            {"input_suspended",input_&&input_->suspended()},
            {"restart_available",restart_&&restart_->isEnabled()},
            {"retry_disabled",retry_&&!retry_->isEnabled()},
            {"fallback_disabled",fallback_&&!fallback_->isEnabled()}};
    }
    bool nativeActive() const{return renderWorker_?renderWorker_->state()==LiveCommandSession::State::Active:commands_&&commands_->state()==LiveCommandSession::State::Active;}
    CampaignPresentationProbe campaignPresentation() const{
        const auto* result=renderWorker_?renderWorker_->result():commands_?commands_->result():nullptr;
        return {nativeCommandFrames_,nativeActive(),nativeFallback_,nativePaintedFrames_,renderWorker_?renderWorker_->recoveries():commands_?commands_->recoveries():0,
            !residentWorldError_.isEmpty()?residentWorldError_:renderWorker_?renderWorker_->error():commands_?commands_->error():QString(),
            result?QString::fromStdString(result->driver.renderer):QString(),result?result->stats.presentationPixels:0,result?result->residentWorldImports:0,
            renderWorker_?QStringLiteral("dedicated-thread"):commands_?QStringLiteral("gui-resident"):QString(),result?result->commandStreamVersion:0,result?result->cpuMaterializations:0};
    }
    void showPresentation(){if(presentation_)presentation_->show();else show();}
    void setNativeOverlaysEnabled(bool dialogue,bool confirmModals){
        nativeOverlaysRequested_=dialogue;
        nativeConfirmModalsRequested_=confirmModals;
        if(liveMenus_)liveMenus_->nativeConfirmModalsEnabled=confirmModals;
        if(!dialogue&&nativeDialogueCard_)nativeDialogueCard_->clearCard();
        if(!confirmModals&&nativeConfirmModal_)nativeConfirmModal_->clearModal();
    }
    explicit Shell(QString repository,bool opengl=false,bool captureDraws=false,bool captureHistory=false,bool skipMovies=false,bool noReadback=false,bool captureLocks=false,bool nativeMedia=false,bool nativeVoices=false,bool liveMenus=false,bool nativeCommands=false,PresentationOptions presentation={},bool nativeMusic=false):repo_(std::move(repository)),opengl_(opengl),captureDraws_(captureDraws),captureHistory_(captureHistory),skipMovies_(skipMovies),noReadback_(noReadback),captureLocks_(captureLocks),nativeMedia_(nativeMedia),nativeVoices_(nativeVoices),nativeCommands_(nativeCommands) {
        if(!qEnvironmentVariableIsSet("MNM_PERFORMANCE_DATABASE"))qputenv("MNM_PERFORMANCE_DATABASE",PerformanceStore::defaultPath(repo_).toUtf8());
        if(!qEnvironmentVariableIsSet("MNM_PERFORMANCE_RECORDING"))qputenv("MNM_PERFORMANCE_RECORDING",nativeOnly_?"1":"0");
        qApp->installEventFilter(this);
        setWindowTitle("Magic & Mayhem Workshop");resize(1100,850);
        viewport_=new QWidget(this);layout_=new QVBoxLayout(viewport_);
        layout_->setContentsMargins(0,0,0,0);viewport_->setMinimumSize(800,600);
        placeholder_=new QLabel("Launch the game to open its viewport.",viewport_);
        placeholder_->setAlignment(Qt::AlignCenter);layout_->addWidget(placeholder_);setCentralWidget(viewport_);
        if(liveMenus){
            menuStack_=new QStackedWidget(this);takeCentralWidget();menuStack_->addWidget(viewport_);setCentralWidget(menuStack_);
            liveMain_=new MainMenuWidget(menuStack_);liveQuick_=new QuickBattleMenuWidget(menuStack_);
            menuStack_->addWidget(liveMain_);menuStack_->addWidget(liveQuick_);
            liveSetup_=new SinglePlayerBattleWidget(menuStack_);liveMap_=new MapSelectionWidget(menuStack_);
            menuStack_->addWidget(liveSetup_);menuStack_->addWidget(liveMap_);
            liveSpells_=new SpellboxWidget(menuStack_);liveSpells_->setObjectName("liveSpellSelection");menuStack_->addWidget(liveSpells_);
            liveMenus_=std::make_unique<LiveMenuSession>(repo_,this);
            liveHostLobby_=new MultiplayerLobbyWidget(MultiplayerLobbyWidget::Mode::Host,menuStack_);menuStack_->addWidget(liveHostLobby_);hostLobby_=std::make_unique<LiveHostLobbyController>(*liveMenus_,*liveHostLobby_);
            liveSessions_=new MultiplayerGameSelectionWidget(menuStack_);menuStack_->addWidget(liveSessions_);sessionMenus_=std::make_unique<LiveSessionSelectionController>(*liveMenus_,*liveSessions_);
            liveCreate_=new MultiplayerSetupWidget(MultiplayerSetupWidget::Mode::Create,menuStack_);liveJoin_=new MultiplayerSetupWidget(MultiplayerSetupWidget::Mode::Join,menuStack_);menuStack_->addWidget(liveCreate_);menuStack_->addWidget(liveJoin_);
            multiplayerMenus_=std::make_unique<LiveMultiplayerController>(*liveMenus_,*liveCreate_,*liveJoin_);
            liveLoad_=new LoadGameWidget(menuStack_);liveSave_=new SaveGameWidget(menuStack_);menuStack_->addWidget(liveLoad_);menuStack_->addWidget(liveSave_);
            storageMenus_=std::make_unique<LiveStorageMenuController>(*liveMenus_,*liveLoad_,*liveSave_);
            battleMenus_=std::make_unique<LiveBattleMenuController>(*liveMenus_,*liveSetup_,*liveMap_);
            spellMenus_=std::make_unique<LiveSpellMenuController>(*liveMenus_,*liveSpells_);
            liveDefeat_=new BattleResultWidget(menuStack_);menuStack_->addWidget(liveDefeat_);
            defeatMenus_=std::make_unique<LiveCampaignDefeatController>(*liveMenus_,*liveDefeat_);
            liveResults_=new QuickBattleResultWidget(menuStack_);menuStack_->addWidget(liveResults_);
            resultMenus_=std::make_unique<LiveResultMenuController>(*liveMenus_,*liveResults_);
            livePreferences_=new PreferencesWidget(menuStack_);menuStack_->addWidget(livePreferences_);
            preferencesMenus_=std::make_unique<LivePreferencesMenuController>(*liveMenus_,*livePreferences_);
            liveRegion_=new RegionEntryWidget(menuStack_);menuStack_->addWidget(liveRegion_);
            regionMenus_=std::make_unique<LiveRegionEntryController>(*liveMenus_,*liveRegion_);
            liveRealm_=new RealmViewerWidget(menuStack_);menuStack_->addWidget(liveRealm_);realmMenus_=std::make_unique<LiveRealmController>(*liveMenus_,*liveRealm_);
            liveCharacter_=new CharacterScreenWidget(menuStack_);menuStack_->addWidget(liveCharacter_);characterMenus_=std::make_unique<LiveCharacterController>(*liveMenus_,*liveCharacter_);
            liveGrimoire_=new GrimoireWidget(menuStack_);menuStack_->addWidget(liveGrimoire_);grimoireMenus_=std::make_unique<LiveGrimoireController>(*liveMenus_,*liveGrimoire_);
            if(liveMenus_->miniMenusEnabled()){
                liveMini_=new MiniMenuWidget(menuStack_);menuStack_->addWidget(liveMini_);
                miniMenus_=std::make_unique<LiveMiniMenuController>(*liveMenus_,*liveMini_);
            }
            connect(liveMain_,&MainMenuWidget::actionRequested,this,[this](MainMenuWidget::Action action){
                if(action==MainMenuWidget::Action::NewGame)liveMenus_->request(MNM_MENU_NEW_GAME);
                else if(action==MainMenuWidget::Action::LoadGame)liveMenus_->request(MNM_MENU_OPEN_LOAD);
                else if(action==MainMenuWidget::Action::QuickBattle)liveMenus_->request(MNM_MENU_OPEN_QUICK);
                else if(action==MainMenuWidget::Action::Preferences)liveMenus_->request(MNM_MENU_OPEN_PREFERENCES);
                else if(action==MainMenuWidget::Action::Quit)close();
            });
            connect(liveQuick_,&QuickBattleMenuWidget::actionRequested,this,[this](QuickBattleMenuWidget::Action action){
                if(action==QuickBattleMenuWidget::Action::Cancel)liveMenus_->request(MNM_MENU_BACK);
                else if(action==QuickBattleMenuWidget::Action::CreateMultiplayer)liveMenus_->request(MNM_MENU_OPEN_CREATE);
                else if(action==QuickBattleMenuWidget::Action::JoinMultiplayer)liveMenus_->request(MNM_MENU_OPEN_JOIN);
                else if(action==QuickBattleMenuWidget::Action::CreateSinglePlayer)liveMenus_->request(MNM_MENU_OPEN_SINGLE);
            });
            liveMenus_->nativeCommandsEnabled=nativeCommands_;
            liveMenus_->nativeVoicesEnabled=nativeVoices_;
            liveMenus_->nativeMediaEnabled=nativeMedia_;
            liveMenus_->nativeMusicEnabled=nativeMusic;
            liveMenus_->skipMoviesEnabled=skipMovies_;
            liveMenus_->prepareNativeMusic=[this](const QString& path){
                music_=std::make_unique<mnm::audio::MusicBroker>(this);
                const bool created=music_->create(path,QFileInfo(path).dir().filePath("native-music"));
                if(!created)log_->appendPlainText(music_->lastError());
                return created;
            };
            liveMenus_->prepareNativeAudio=[this](const QString& path){return createNativeVoices(path,QFileInfo(path).dir().filePath("game/Sounds"));};
            liveMenus_->prepareNativeMedia=[this](const QString& path){
                media_=std::make_unique<MediaBroker>(*gl_,QFileInfo(path).dir().filePath("game"));
                media_->frame=[this,path](QImage frame){if(residentTerminal_)return;WatchdogHostFault::afterMovieFrame(this,path);menuStack_->setCurrentWidget(viewport_);gl_->setFrame(std::move(frame));placeholder_->hide();gl_->show();gl_->setFocus();};
                media_->movieChanged=[this](bool playing){input_->suspend(residentTerminal_ || playing || (commands_&&commands_->state()!=LiveCommandSession::State::Active));
                    if(liveMenus_)liveMenus_->setMediaActive(playing);
                    if(commands_)commands_->setMediaActive(playing);
                    if(playing){if(media_->moviePresentationRequested())menuStack_->setCurrentWidget(viewport_);statusBar()->showMessage("Playing media. Press Escape to skip.");}
                    else if(liveMenus_&&liveMenus_->running())statusBar()->showMessage("Movie finished; resuming native session.");};
                return media_->create(path);
            };
            liveMenus_->prepareMenuAssets=[this](const QString& root){
                menuAssetsLoaded_=false;QString error;QElapsedTimer assetClock;assetClock.start();
                    if((liveMenus_->realmMenusEnabled&&!realmMenus_->loadAssets(root,&error))||(liveMenus_->characterMenusEnabled&&!liveCharacter_->loadAssets(root,&error))||!liveHostLobby_->loadAssets(root,&error)||!liveSessions_->loadAssets(root,&error)||!liveCreate_->loadAssets(root,&error)||!liveJoin_->loadAssets(root,&error)||!liveGrimoire_->loadAssets(root,&error)||!liveLoad_->loadAssets(root,&error)||!liveSave_->loadAssets(root,&error)||!defeatMenus_->loadAssets(root,&error)||!liveRegion_->loadAssets(root,&error)||!livePreferences_->loadAssets(root,&error)||!liveResults_->loadAssets(root,&error)||!liveMain_->loadAssets(root,&error)||!liveQuick_->loadAssets(root,&error)||!battleMenus_->loadAssets(root,&error)||!liveSpells_->loadAssets(root,&error)){log_->appendPlainText(error);return false;}
                    if(liveMini_&&!liveMini_->loadAssets(root,&error)){log_->appendPlainText(error);return false;}
                    QString hudAssetError;
                    if(liveHudAssets_.load(root,&hudAssetError)&&liveHud_)liveHud_->setAssets(&liveHudAssets_);
                    if(nativeDialogueCard_)nativeDialogueCard_->loadAssets(root);
                    if(nativeConfirmModal_)nativeConfirmModal_->loadAssets(root);
                    for(int i=0;i<6;++i)if(i!=0&&i!=1&&i!=2&&i!=3&&i!=4)liveMain_->findChild<QPushButton*>(QString("mainMenuAction%1").arg(i))->setEnabled(false);
                    liveMain_->findChild<QPushButton*>("mainMenuAction1")->setEnabled(liveMenus_->storageMenusEnabled&&liveMenus_->campaignPreferencesEnabled);
                    for(int i=0;i<2;++i)liveQuick_->findChild<QPushButton*>(QString("quickBattleAction%1").arg(i))->setEnabled(liveMenus_->multiplayerMenusEnabled&&liveMenus_->grimoireMenusEnabled);
                    if(dialogueSkip_&&!dialogueSkip_->loadAssets(root,&error)){log_->appendPlainText(error);return false;}
                    menuAssetsLoaded_=true;
                    const QJsonObject proof{{"root",root},{"milliseconds",assetClock.elapsed()},{"before_producer",true}};
                    std::fprintf(stderr,"NATIVE_MENU_ASSETS %s\n",QJsonDocument(proof).toJson(QJsonDocument::Compact).constData());
                    return true;
            };
            liveMenus_->prepareNativePresentation=[this](const QString& directory){
                QSet<int> reserved;QString error;
                if(!loadRtsPanReservations(directory,reserved,&error)){log_->appendPlainText(error);return false;}
                input_->setReservedPanChords(reserved);
                if(presentation_ && QDir(directory).exists("game/Cursors"))
                    presentation_->loadCursorsFromDirectory(directory+"/game/Cursors");
                if(nativeOnly_&&!nativeOnlySession_.begin(directory))return false;
                QStringList arguments;
                return createNativePresentation(directory+"/render-frame.bin",directory+"/render-input.bin",directory+"/render-commands.bin",true,arguments);
            };
            liveMenus_->launched=[this]{elapsed_.restart();if(nativeCommands_){frames_.start();inputTimer_.start();}poll_.start();placeholder_->setText("Starting the game…");statusBar()->showMessage("Starting the game…");};
            liveMenus_->output=[this](const QString& text){log_->appendPlainText(text.trimmed());};
            liveMenus_->nativeOnlyEnabled=nativeOnly_;
            liveMenus_->failed=[this](const QString& error){if(nativeOnly_){residentFailed(error);return;}menuStack_->setCurrentWidget(viewport_);fallback_->setEnabled(false);if(!foreign_)placeholder_->setText(error+"\nOpen Details for the launch log.");statusBar()->showMessage(error);};
            liveMenus_->battleStarted=[this](quint32 destination){if(residentTerminal_)return;menuStack_->setCurrentWidget(viewport_);fallback_->setEnabled(!nativeOnly_);if(container_)container_->setFocus(Qt::OtherFocusReason);if(foreign_)foreign_->requestActivate();if(nativeCommands_&&!nativeFallback_){input_->suspend(residentTerminal_ || !nativeActive());activateWindow();raise();gl_->setFocus();return;}statusBar()->showMessage(destination==3?"Original campaign startup active. Use original game controls.":destination==1?"Original game active. Complete spell selection; Qt menus return after battle.":"Original game active. Qt menus return when the engine reaches Main or Quick Battle.");};
            liveMenus_->originalViewportRequested=[this]{if(residentTerminal_)return;if(liveMenus_->hudActionsAvailable())liveMenus_->hudActions().resetFreshness();const bool hidHud=liveHud_&&!liveHud_->isHidden();if(liveHud_){liveHud_->setVisible(false);}if(nativeDialogueCard_)nativeDialogueCard_->clearCard();if(nativeConfirmModal_)nativeConfirmModal_->clearModal();if(hoverTooltip_)hoverTooltip_->hide();if(presentation_){presentation_->setRichHoverActive(false);presentation_->setPausedBannerVisible(false);}if(renderWorker_)renderWorker_->setOverlayCaptureNeeded(false);if(liveMenus_->hudActionsChannelOpen())liveMenus_->hudActions().setNativeHudActive(false,false,false);menuStack_->setCurrentWidget(viewport_);if(layout_){layout_->invalidate();layout_->activate();}QCoreApplication::sendPostedEvents(viewport_,QEvent::LayoutRequest);if(layout_)layout_->activate();if(hidHud)syncNativeViewport();fallback_->setEnabled(!nativeOnly_);if(container_)container_->setFocus(Qt::OtherFocusReason);if(foreign_)foreign_->requestActivate();if(nativeCommands_&&!nativeFallback_){input_->suspend(residentTerminal_ || !nativeActive());activateWindow();raise();gl_->setFocus();return;}statusBar()->showMessage("Original game controls active. Confirmations and Preferences use this viewport.");};
            liveMenus_->finished=[this]{menuStack_->setCurrentWidget(viewport_);fallback_->setEnabled(false);finished();if(closeAfterGame_)close();};
            liveMenus_->stateChanged=[this](const MenuBridge::State& state){
                if(residentTerminal_)return;
                if(!menuAssetsLoaded_){liveMenus_->fallback("Native menu assets were not prepared before launch.");return;}
                QString error;if(!realmMenus_->present(state,&error)||!characterMenus_->present(state,&error)||!hostLobby_->present(state,&error)||!sessionMenus_->present(state,&error)||!multiplayerMenus_->present(state,&error)||!grimoireMenus_->present(state,&error)||!storageMenus_->present(state,&error)||!defeatMenus_->present(state,&error)||!regionMenus_->present(state,&error)||!preferencesMenus_->present(state,&error)||!resultMenus_->present(state,&error)||!battleMenus_->present(state,&error)||!spellMenus_->present(state,&error)||(miniMenus_&&!miniMenus_->present(state,&error))){liveMenus_->fallback(error);return;}
                QWidget* screen=state.screen==4?static_cast<QWidget*>(liveRealm_):state.screen==20?static_cast<QWidget*>(liveCharacter_):state.screen==24?static_cast<QWidget*>(liveHostLobby_):state.screen==21?static_cast<QWidget*>(liveSessions_):state.screen==15?static_cast<QWidget*>(liveCreate_):state.screen==16?static_cast<QWidget*>(liveJoin_):state.screen==MNM_MENU_GRIMOIRE_SCREEN?static_cast<QWidget*>(liveGrimoire_):state.screen==MNM_MENU_LOAD_SCREEN?static_cast<QWidget*>(liveLoad_):state.screen==13?static_cast<QWidget*>(liveSave_):state.screen==MNM_MENU_DEFEAT_SCREEN?static_cast<QWidget*>(liveDefeat_):state.screen==18?static_cast<QWidget*>(liveRegion_):state.screen==10?static_cast<QWidget*>(livePreferences_):state.screen==MNM_MENU_RESULT_SCREEN?static_cast<QWidget*>(liveResults_):liveMini_&&state.screen==MNM_MENU_MINI_SCREEN?static_cast<QWidget*>(liveMini_):state.screen==7?static_cast<QWidget*>(liveSpells_):state.screen==14?static_cast<QWidget*>(liveSetup_):state.screen==25?static_cast<QWidget*>(liveMap_):state.screen==3?static_cast<QWidget*>(liveMain_):state.screen==22?static_cast<QWidget*>(liveQuick_):viewport_;
                performanceScene_=screen==viewport_?"Game viewport":state.screen==4?"Campaign map":state.screen==3?"Main menu":state.screen==10?"Preferences":state.screen==7?"Spell selection":QString::fromLatin1(screen->metaObject()->className());
                if(renderWorker_&&renderWorker_->performance())renderWorker_->performance()->context(performanceScene_);
                if(input_){
                    const bool gameViewport=!residentTerminal_ && screen==viewport_;
                    input_->suspend(!gameViewport);
                    input_->setEdgeScrolling(gameViewport && qEnvironmentVariable("MNM_EDGE_SCROLL")!="0");
                }
                fallback_->setEnabled(!nativeOnly_);const bool changed=menuStack_->currentWidget()!=screen;const bool gainedReady=state.ready&&(changed||!screen->isEnabled());if(screen!=viewport_)nativeModalPendingReturn_=false;menuStack_->setCurrentWidget(screen);
                liveSpells_->setEnabled(state.ready&&state.screen==7);liveMain_->setEnabled(state.ready&&state.screen==3);liveQuick_->setEnabled(state.ready&&state.screen==22);liveSetup_->setEnabled(state.ready&&state.screen==14);liveMap_->setEnabled(state.ready&&state.screen==25);
                liveLoad_->setEnabled(state.ready&&state.screen==MNM_MENU_LOAD_SCREEN);liveSave_->setEnabled(state.ready&&state.screen==13);
                liveRealm_->setEnabled(state.ready&&state.screen==4);
                liveCharacter_->setEnabled(state.ready&&state.screen==20);
                liveHostLobby_->setEnabled(state.ready&&state.screen==24);
                liveSessions_->setEnabled(state.ready&&state.screen==21);
                liveCreate_->setEnabled(state.ready&&state.screen==15);liveJoin_->setEnabled(state.ready&&state.screen==16);
                liveGrimoire_->setEnabled(state.ready&&state.screen==MNM_MENU_GRIMOIRE_SCREEN);
                liveRegion_->setEnabled(state.ready&&state.screen==18);
                livePreferences_->setEnabled(state.ready&&state.screen==10);
                liveDefeat_->setEnabled(state.ready&&state.screen==MNM_MENU_DEFEAT_SCREEN);
                liveResults_->setEnabled(state.ready&&state.screen==MNM_MENU_RESULT_SCREEN);
                if(liveMini_)liveMini_->setEnabled(state.ready&&state.screen==MNM_MENU_MINI_SCREEN);
                if(gainedReady){if(state.screen==4)liveRealm_->focusFirstControl();else if(state.screen==20)liveCharacter_->focusFirstControl();else if(state.screen==24)liveHostLobby_->focusFirstControl();else if(state.screen==21)liveSessions_->focusSelection();else if(state.screen==15)liveCreate_->focusFirstField();else if(state.screen==16)liveJoin_->focusFirstField();else if(state.screen==MNM_MENU_GRIMOIRE_SCREEN)liveGrimoire_->focusFirstControl();else if(state.screen==MNM_MENU_LOAD_SCREEN)liveLoad_->focusSelection();else if(state.screen==13)liveSave_->focusSelection();else if(state.screen==MNM_MENU_DEFEAT_SCREEN)liveDefeat_->focusContinue();else if(state.screen==18)liveRegion_->focusFirstControl();else if(state.screen==10)livePreferences_->focusFirstControl();else if(state.screen==MNM_MENU_RESULT_SCREEN)liveResults_->focusFirstAction();else if(liveMini_&&state.screen==MNM_MENU_MINI_SCREEN)liveMini_->focusFirstAction();else if(state.screen==7)liveSpells_->focusFirstControl();else if(state.screen==14)liveSetup_->focusFirstControl();else if(state.screen==25)liveMap_->focusSelection();else if(state.screen==22)liveQuick_->focusFirstAction();else if(state.screen==3)liveMain_->findChild<QPushButton*>("mainMenuAction2")->setFocus();}
                statusBar()->showMessage(state.ready?(state.screen==7?QString("Spell selection connected. Edits apply on Start battle. Time remaining: %1").arg(state.spells.seconds<0?QString("expired"):QString::number(state.spells.seconds)):state.screen==14?"Battle setup connected. Edits apply when opening Map, changing a player or starting.":"Native menu connected to the engine. Other actions are available through Use original menus."):"Waiting for the engine menu transition…");
            };
        }
        if(opengl_){gl_=new GlViewport(viewport_);gl_->setObjectName("nativeGameViewport");gl_->shouldRestorePlatformSurface=[this]{return nativeActive() && !residentTerminal_;};connect(gl_,&GlViewport::frameSwapped,this,[this]{if(nativeActive()&&gl_->isVisible()&&(!menuStack_||menuStack_->currentWidget()==viewport_))++nativePaintedFrames_;});layout_->addWidget(gl_,1);gl_->hide();input_=std::make_unique<InputForwarder>(*gl_,host_);
            boxSelect_=std::make_unique<BoxSelectOverlay>(*gl_);
            auto hostPick=[this]() -> std::shared_ptr<HostPickCoordinator> {
                if(renderWorker_)return renderWorker_->hostPick();
                if(residentWorld_)return residentWorld_->hostPick();
                return nullptr;
            };
            input_->setHudHitTest([this](QPointF pos){
                if(!gl_)return false;
                const QPoint p=pos.toPoint();
                if(auto* child=gl_->childAt(p)){
                    if(child->isVisible()&&!child->testAttribute(Qt::WA_TransparentForMouseEvents))return true;
                }
                return false;
            });
            InputForwarder::HostPickAdapter adapter;
            adapter.active=[this,hostPick]{
                if(residentTerminal_||(media_&&media_->movieActive())||(menuStack_&&menuStack_->currentWidget()!=viewport_))return false;
                if(liveHud_&&nativeHudRequested_&&!liveHud_->isVisible())return false;
                auto hp=hostPick();return hp&&hp->active();
            };
            adapter.updatePointer=[hostPick](QPoint pos,QSize size,bool hudCaptured){
                InputForwarder::HostPickResult out;
                if(auto hp=hostPick()){
                    const auto d=hp->updatePointer(pos,size,hudCaptured);
                    out.decoupled=d.decoupled;out.insideWorld=d.insideWorld;
                    out.allowBoxSelect=d.allowBoxSelect;out.pe32SafePoint=d.pe32SafePoint;
                }
                return out;
            };
            adapter.updateBoxSelect=[hostPick](std::optional<QRect> box,bool commit,bool additive){
                if(auto hp=hostPick())hp->updateBoxSelect(box,commit,additive);
            };
            adapter.boxOverlayChanged=[this](std::optional<QRectF> rect){
                if(boxSelect_)boxSelect_->setSelectionRect(rect);
            };
            adapter.heartbeat=[this,hostPick](bool alive){
                const bool allowed=alive&&!(liveHud_&&nativeHudRequested_&&!liveHud_->isVisible());
                if(auto hp=hostPick())hp->heartbeat(allowed);
            };
            input_->setHostPickAdapter(std::move(adapter));
        }
        auto* toolbar=addToolBar("Game");toolbar->setMovable(false);
        launch_=new QPushButton("Launch game",this);launch_->setObjectName("launchGame");toolbar->addWidget(launch_);
        restart_=new QPushButton("Hard restart",this);toolbar->addWidget(restart_);
        restartAction_=std::make_unique<GameRestartAction>(*this,*restart_,[this]{hardRestart();});
        check_=new QPushButton("Check installation",this);toolbar->addWidget(check_);
        detach_=new QPushButton("Detach game",this);toolbar->addWidget(detach_);detach_->setEnabled(false);
        retry_=new QPushButton("Attach game",this);toolbar->addWidget(retry_);retry_->setEnabled(false);
        if(opengl_){detach_->hide();retry_->hide();}
        if(liveMenus_){fallback_=new QPushButton("Use original menus",this);fallback_->setObjectName("originalMenusFallback");toolbar->addWidget(fallback_);fallback_->setEnabled(false);if(nativeOnly_)fallback_->hide();
            connect(fallback_,&QPushButton::clicked,this,[this]{liveMenus_->fallback("Original menus active for this session.");});}
        auto* dock=new QDockWidget("Launch log",this);dock->setObjectName("launchLogDock");log_=new QPlainTextEdit(dock);
        log_->setReadOnly(true);log_->setMaximumBlockCount(2000);dock->setWidget(log_);addDockWidget(Qt::BottomDockWidgetArea,dock);
        dock->hide();
        auto* details=new QPushButton("Details",this);details->setObjectName("launchDetails");details->setCheckable(true);toolbar->addWidget(details);
        auto* performance=new QPushButton("Performance",this);performance->setObjectName("openPerformance");toolbar->addWidget(performance);
        connect(performance,&QPushButton::clicked,this,[this]{auto* window=new PerformanceWindow(PerformanceStore::defaultPath(repo_),this);
            const auto recordingSession=renderWorker_&&renderWorker_->performance()?renderWorker_->performance()->sessionId():QString{};
            if(!recordingSession.isEmpty())renderWorker_->performance()->reviewing(true);
            connect(window,&QObject::destroyed,this,[this,recordingSession]{if(renderWorker_&&renderWorker_->performance()&&renderWorker_->performance()->sessionId()==recordingSession)renderWorker_->performance()->reviewing(false);});
            window->setAttribute(Qt::WA_DeleteOnClose);window->show();});
        auto* openPerformance=new QAction(this);openPerformance->setShortcut(QKeySequence("Ctrl+Shift+P"));openPerformance->setShortcutContext(Qt::ApplicationShortcut);addAction(openPerformance);connect(openPerformance,&QAction::triggered,performance,&QPushButton::click);
        auto* markPerformance=new QAction(this);markPerformance->setShortcut(QKeySequence("Ctrl+Shift+M"));markPerformance->setShortcutContext(Qt::ApplicationShortcut);addAction(markPerformance);connect(markPerformance,&QAction::triggered,this,[this]{if(renderWorker_&&renderWorker_->performance()&&renderWorker_->performance()->enabled()){renderWorker_->performance()->mark();statusBar()->showMessage("Performance incident marked",3000);}else statusBar()->showMessage("Incident recording is off for this session",3000);});
        auto* recording=new QCheckBox("Record incidents",this);recording->setObjectName("recordPerformanceIncidents");recording->setChecked(qEnvironmentVariable("MNM_PERFORMANCE_RECORDING")=="1");recording->setToolTip("Applies to the next session. Ctrl+Shift+M marks an incident; Ctrl+Shift+P opens Performance.");toolbar->addWidget(recording);
        performanceCaptureState_=new QLabel("Not recording",this);toolbar->addWidget(performanceCaptureState_);
        connect(recording,&QCheckBox::toggled,this,[](bool enabled){qputenv("MNM_PERFORMANCE_RECORDING",enabled?"1":"0");});
        auto* scenario=new QPushButton("Scenario…",this);toolbar->addWidget(scenario);connect(scenario,&QPushButton::clicked,this,[this]{bool ok=false;const auto value=QInputDialog::getText(this,"Next performance session","Repeatable scenario / save and input identity",QLineEdit::Normal,qEnvironmentVariable("MNM_PERFORMANCE_SCENARIO"),&ok);if(ok)qputenv("MNM_PERFORMANCE_SCENARIO",value.left(256).toUtf8());});
        auto* performanceHeartbeat=new QTimer(this);performanceHeartbeat->setInterval(16);performanceHeartbeat->setTimerType(Qt::PreciseTimer);
        connect(performanceHeartbeat,&QTimer::timeout,this,[this,last=PerformanceRecorder::now()]() mutable {const auto time=PerformanceRecorder::now();const auto previous=last;last=time;if(renderWorker_&&renderWorker_->performance()){
            if(time-performanceStatusAt_>1000000){performanceStatusAt_=time;const auto error=renderWorker_->performance()->error();performanceCaptureState_->setText(!error.isEmpty()?"Recording failed":renderWorker_->performance()->enabled()?"Recording":"Recording off");performanceCaptureState_->setToolTip(error);}
            PerformanceSample s;s.kind=PerformanceSample::Heartbeat;s.begin=std::min(time,previous+16000);s.end=time;s.active=isVisible()&&!(media_&&media_->movieActive());renderWorker_->performance()->record(std::move(s));}});performanceHeartbeat->start();
        connect(details,&QPushButton::toggled,dock,&QWidget::setVisible);
        connect(dock,&QDockWidget::visibilityChanged,details,&QPushButton::setChecked);
        if(gl_){
            orderLines_=std::make_unique<OrderLinesOverlay>(*gl_);
            orderLines_->enabled=[this]{return liveMenus_&&!residentTerminal_&&menuStack_->currentWidget()==viewport_&&liveMenus_->orderLinesEnabled();};
            presentation_=std::make_unique<ViewportPresentation>(*this,*gl_,presentation);
            presentation_->gameplayProgress=[this]{return liveMenus_?liveMenus_->gameplayProgress():std::nullopt;};
            presentation_->creatureHover=[this]{return liveMenus_?liveMenus_->creatureHover():std::nullopt;};
            presentation_->decoupledHover=[this]{
                auto hp=renderWorker_?renderWorker_->hostPick():(residentWorld_?residentWorld_->hostPick():nullptr);
                return hp && hp->active();
            };
            presentation_->cursorShape=[this]{return liveMenus_?liveMenus_->cursorShape():std::nullopt;};
            presentation_->loadCursorsFromDirectory(QDir(repo_).filePath("working/game-nocd/Cursors"));
            if(input_){
                input_->setEdgeScrolling(qEnvironmentVariable("MNM_EDGE_SCROLL")!="0");
                input_->edgeScrollChanged=[this](int dx,int dy){if(presentation_)presentation_->setEdgeScrollDirection(dx,dy);};
            }
            QSettings titleSettings(QSettings::IniFormat,QSettings::UserScope,"MagicAndMayhemMod","QtShell");
            const bool showTitles=mnm::host::creatureTitlesEnabled(titleSettings);
            presentation_->setCreatureTitlesVisible(showTitles);
            if(livePreferences_){
                livePreferences_->setCreatureTitlesVisible(showTitles);
                connect(livePreferences_,&PreferencesWidget::creatureTitlesApplied,this,[this](bool enabled){
                    presentation_->setCreatureTitlesVisible(enabled);
                    QSettings settings(QSettings::IniFormat,QSettings::UserScope,"MagicAndMayhemMod","QtShell");
                    if(!mnm::host::saveCreatureTitles(settings,enabled))statusBar()->showMessage("Could not save creature title setting.",5000);
                });
            }
            if(liveMenus_){
                idleCreatures_=std::make_unique<IdleCreaturesOverlay>(*gl_);
                idleCreatures_->state=[this]{return !residentTerminal_&&menuStack_->currentWidget()==viewport_?liveMenus_->idleCreatures():std::nullopt;};
                idleCreatures_->findNext=[this]{return !residentTerminal_&&menuStack_->currentWidget()==viewport_&&liveMenus_->findNextIdleCreature();};
                dialogueSkip_=std::make_unique<DialogueSkipOverlay>(*gl_);
                dialogueSkip_->card=[this]{return !residentTerminal_&&menuStack_->currentWidget()==viewport_?liveMenus_->dialogueCard():std::nullopt;};
                dialogueSkip_->skip=[this]{return !residentTerminal_&&liveMenus_->running()&&menuStack_->currentWidget()==viewport_&&!(media_&&media_->movieActive())&&input_->skipDialogue();};
                dialogueSkip_->nativeDialogueOwned=[this]{return nativeOverlaysRequested_&&nativeDialogueCard_&&nativeDialogueCard_->isVisible();};
                nativeDialogueCard_=new NativeDialogueCardWidget(gl_);
                connect(nativeDialogueCard_,&NativeDialogueCardWidget::advanceRequested,this,[this](std::uint32_t eventId){
                    if(liveMenus_&&liveMenus_->hudActionsAvailable())liveMenus_->hudActions().advanceDialogue(eventId);
                });
                connect(nativeDialogueCard_,&NativeDialogueCardWidget::skipRequested,this,[this]{
                    if(input_&&liveMenus_&&liveMenus_->running()&&menuStack_->currentWidget()==viewport_&&!(media_&&media_->movieActive()))
                        input_->skipDialogue();
                });
                nativeConfirmModal_=new NativeConfirmModal(menuStack_);
                connect(nativeConfirmModal_,&NativeConfirmModal::answerRequested,this,[this](std::uint32_t answer,std::uint32_t seq){
                    if(liveMenus_&&liveMenus_->hudActionsChannelOpen()&&liveMenus_->hudActions().answerModal(answer,seq)){
                        nativeModalPendingReturn_=true;
                        nativeModalClosedEngineSeq_=lastHudEngineSeq_;
                    }
                });
                liveHud_=new LiveGameplayHud(viewport_);
                if(liveHudAssets_.loaded())liveHud_->setAssets(&liveHudAssets_);
                layout_->addWidget(liveHud_);
                hoverTooltip_=new mnm::hud::HoverTooltipWidget(gl_);
                nativeHudRequested_=defaultNativeHudEnabled(
                    qEnvironmentVariable("MNM_NATIVE_HUD"),
                    qEnvironmentVariable("MNM_LIVE_SCENE_PE32_PRODUCER_BYPASS"),
                    qEnvironmentVariable("MNM_LIVE_SCENE_COMPARE_FRAMES"),
                    qEnvironmentVariable("MNM_ACCEPTANCE_IMAGES"),
                    qEnvironmentVariable("MNM_RESIDENT_CAPTURE_REFERENCES"),
                    qEnvironmentVariable("MNM_NATIVE_TERRAIN_APPEND"));
                nativeOverlaysRequested_=nativeHudRequested_&&qEnvironmentVariable("MNM_NATIVE_OVERLAYS")!="0";
                nativeConfirmModalsRequested_=nativeOverlaysRequested_;
                liveMenus_->nativeConfirmModalsEnabled=nativeConfirmModalsRequested_;
                nativeZoomPercent_=mnm::host::nativeZoomPercent(titleSettings);
                liveHud_->setVisible(false);
                auto* hudToggle=new QPushButton("Native HUD",this);
                hudToggle->setObjectName("toggleNativeHud");hudToggle->setCheckable(true);
                hudToggle->setChecked(nativeHudRequested_);
                toolbar->addWidget(hudToggle);
                toolbar->addWidget(new QLabel(" Zoom: ",this));
                auto* zoomBox=new QComboBox(this);
                zoomBox->setObjectName("viewportZoom");
                zoomBox->addItem("1x",100);
                zoomBox->addItem("1.5x",150);
                zoomBox->addItem("2x",200);
                const int zoomIdx=zoomBox->findData(nativeZoomPercent_);
                if(zoomIdx>=0)zoomBox->setCurrentIndex(zoomIdx);
                zoomBox->setEnabled(nativeHudRequested_);
                zoomBox->setToolTip("Native viewport render scale (1x = native pixels, 1.5x/2x = larger tiles on HiDPI/4K).");
                connect(zoomBox,&QComboBox::currentIndexChanged,this,[this,zoomBox]{
                    nativeZoomPercent_=normalizeNativeZoomPercent(zoomBox->currentData().toInt());
                    QSettings settings(QSettings::IniFormat,QSettings::UserScope,"MagicAndMayhemMod","QtShell");
                    mnm::host::saveNativeZoomPercent(settings,nativeZoomPercent_);
                    syncNativeViewport();
                });
                toolbar->addWidget(zoomBox);
                connect(hudToggle,&QPushButton::toggled,this,[this,zoomBox](bool checked){
                    nativeHudRequested_=checked;
                    zoomBox->setEnabled(checked);
                    if(!checked){
                        if(liveHud_)liveHud_->setVisible(false);
                        if(nativeDialogueCard_)nativeDialogueCard_->clearCard();
                        if(hoverTooltip_)hoverTooltip_->hide();
                        if(presentation_){presentation_->setPausedBannerVisible(false);presentation_->setRichHoverActive(false);}
                        if(renderWorker_)renderWorker_->setOverlayCaptureNeeded(false);
                        if(liveMenus_&&liveMenus_->hudActionsChannelOpen())liveMenus_->hudActions().setNativeHudActive(false,false,nativeConfirmModalsRequested_);
                    }
                    syncNativeViewport();
                });
                connect(liveHud_,&LiveGameplayHud::spellSlotRequested,this,[this](std::uint32_t slot){
                    if(liveMenus_&&liveMenus_->hudActionsAvailable())liveMenus_->hudActions().selectSpellSlot(slot);
                });
                connect(liveHud_,&LiveGameplayHud::cancelSpellRequested,this,[this]{
                    if(liveMenus_&&liveMenus_->hudActionsAvailable())liveMenus_->hudActions().cancelSpell();
                });
                connect(liveHud_,&LiveGameplayHud::focusWizardRequested,this,[this]{
                    if(liveMenus_&&liveMenus_->hudActionsAvailable())liveMenus_->hudActions().selectWizard(true);
                });
                connect(liveHud_,&LiveGameplayHud::cameraMoveToCellRequested,this,[this](mnm::hud::CellCoord cell){
                    if(liveMenus_&&liveMenus_->hudActionsAvailable()&&cell.x>=0&&cell.y>=0)
                        liveMenus_->hudActions().moveCameraToCell(std::uint32_t(cell.x),std::uint32_t(cell.y),cell.z>=0?std::uint32_t(cell.z):0u);
                });
                connect(liveHud_,&LiveGameplayHud::minimapOrderRequested,this,[this](mnm::hud::CellCoord cell){
                    if(liveMenus_&&liveMenus_->hudActionsAvailable()&&cell.x>=0&&cell.y>=0)
                        liveMenus_->hudActions().orderMoveCell(std::uint32_t(cell.x),std::uint32_t(cell.y),cell.z>=0?std::uint32_t(cell.z):0u);
                });
                connect(liveHud_,&LiveGameplayHud::cameraRotateRequested,this,[this](bool cw){
                    if(liveMenus_&&liveMenus_->hudActionsAvailable())liveMenus_->hudActions().rotateCamera(cw);
                });
                connect(liveHud_,&LiveGameplayHud::stopSelectionRequested,this,[this]{
                    if(liveMenus_&&liveMenus_->hudActionsAvailable())liveMenus_->hudActions().stopSelection();
                });
                connect(liveHud_,&LiveGameplayHud::selectAllRequested,this,[this]{
                    if(liveMenus_&&liveMenus_->hudActionsAvailable())liveMenus_->hudActions().selectAll();
                });
                connect(liveHud_,&LiveGameplayHud::selectGroupRequested,this,[this](std::uint32_t group,bool focus){
                    if(liveMenus_&&liveMenus_->hudActionsAvailable())liveMenus_->hudActions().selectGroup(group,focus);
                });
                connect(liveHud_,&LiveGameplayHud::selectIdleRequested,this,[this]{
                    if(liveMenus_&&liveMenus_->hudActionsAvailable())liveMenus_->hudActions().selectIdle();
                });
                connect(liveHud_,&LiveGameplayHud::skipDialogueRequested,this,[this]{
                    if(input_&&liveMenus_&&liveMenus_->running()&&menuStack_->currentWidget()==viewport_&&!(media_&&media_->movieActive()))
                        input_->skipDialogue();
                });
                connect(liveHud_,&LiveGameplayHud::rosterUnitClicked,this,[this](std::uint32_t slot,bool toggle){
                    if(liveMenus_&&liveMenus_->hudActionsAvailable())liveMenus_->hudActions().selectActor(slot,toggle);
                });
                connect(liveHud_,&LiveGameplayHud::togglePauseRequested,this,[this]{
                    if(liveMenus_&&liveMenus_->hudActionsAvailable())liveMenus_->hudActions().togglePause();
                });
                connect(liveHud_,&LiveGameplayHud::openMenuRequested,this,[this]{
                    if(liveMenus_&&liveMenus_->hudActionsAvailable())liveMenus_->hudActions().openMenu();
                });
            }
            presentation_->addControls(*toolbar);presentation_->hideInFullscreen(*toolbar);
            presentation_->hideInFullscreen(*dock);presentation_->hideInFullscreen(*statusBar());
        }
        process_.setProcessChannelMode(QProcess::MergedChannels);
        connect(launch_,&QPushButton::clicked,this,[this]{start(false);});
        connect(check_,&QPushButton::clicked,this,[this]{start(true);});
        connect(detach_,&QPushButton::clicked,this,[this]{detach();statusBar()->showMessage("Game detached; use Attach game to restore the viewport.");});
        connect(retry_,&QPushButton::clicked,this,[this]{elapsed_.restart();poll_.start();});
        connect(&process_,&QProcess::readyReadStandardOutput,this,[this]{
            auto cursor=log_->textCursor();cursor.movePosition(QTextCursor::End);
            cursor.insertText(QString::fromLocal8Bit(process_.readAllStandardOutput()));log_->setTextCursor(cursor);
        });
        connect(&process_,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error){
            if(restarting_)return;
            statusBar()->showMessage("Launcher error: "+process_.errorString());
            if(error==QProcess::FailedToStart)finished();
        });
        connect(&process_,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this](int code,QProcess::ExitStatus){
            if(restarting_)return;
            finished();statusBar()->showMessage(QString("Launcher exited with status %1.").arg(code));
        });
        poll_.setInterval(250);connect(&poll_,&QTimer::timeout,this,[this]{GlViewport::ActivityScope activity(gl_,GlViewport::Activity::WindowDiscovery);discover();});
        inputTimer_.setInterval(50);connect(&inputTimer_,&QTimer::timeout,this,[this]{GlViewport::ActivityScope activity(gl_,GlViewport::Activity::InputHeartbeat);if(input_)input_->heartbeat();
            if(liveHud_&&liveMenus_){
                const auto modalState=!residentTerminal_&&!(media_&&media_->movieActive())
                    ?liveMenus_->hudActionsModalState():std::nullopt;
                if(modalState)lastHudEngineSeq_=modalState->sequence;
                bool nativeModalShowing=false;
                if(nativeConfirmModalsRequested_&&nativeConfirmModal_){
                    if(modalState&&modalState->modal.active){
                        nativeConfirmModal_->applyModal(modalState->modal);
                        nativeModalShowing=true;
                    }else{
                        nativeConfirmModal_->clearModal();
                    }
                }else if(nativeConfirmModal_){
                    nativeConfirmModal_->clearModal();
                }
                // After answering "No" on a native Quit modal over MiniMenu (or Save/Load),
                // World resumes directly once a fresh post-answer World tick arrives.
                if(nativeConfirmModalsRequested_&&nativeModalPendingReturn_&&!nativeModalShowing&&
                   modalState&&modalState->ready&&modalState->sequence!=nativeModalClosedEngineSeq_&&
                   menuStack_&&(menuStack_->currentWidget()==liveMini_||menuStack_->currentWidget()==liveSave_||menuStack_->currentWidget()==liveLoad_)){
                    nativeModalPendingReturn_=false;
                    menuStack_->setCurrentWidget(viewport_);
                    if(input_)input_->suspend(residentTerminal_||!nativeActive());
                    if(gl_)gl_->setFocus();
                }
                const bool inWorld=!residentTerminal_&&(!menuStack_||menuStack_->currentWidget()==viewport_)&&!(media_&&media_->movieActive());
                const auto hudState=inWorld?liveMenus_->hudActionsState():std::nullopt;
                // Keep Native HUD stable across transient seqlock/atlas-warmup gaps while
                // inWorld; hide immediately when leaving World or when PE32 reports !ready.
                const bool showHud=nativeHudRequested_&&inWorld&&!nativeModalShowing&&(hudState?hudState->ready:!liveHud_->isHidden());
                const bool useNativeCursor=showHud&&presentation_&&presentation_->nativeCursorActive()&&qEnvironmentVariable("MNM_NATIVE_QT_CURSOR")!="0";
                const bool overlaysFlag=inWorld?(showHud&&nativeOverlaysRequested_):nativeConfirmModalsRequested_;
                if(liveMenus_->hudActionsChannelOpen())liveMenus_->hudActions().setNativeHudActive(showHud,useNativeCursor,overlaysFlag);
                if(showHud&&hudState&&hudState->ready&&nativeOverlaysRequested_&&nativeDialogueCard_&&hudState->dialogue.active&&gl_){
                    nativeDialogueCard_->applyCard(hudState->dialogue,gl_->imageRect(),gl_->frameSize());
                }else if(nativeDialogueCard_){
                    nativeDialogueCard_->clearCard();
                }
                const bool nativeDialogueCovering=nativeOverlaysRequested_&&nativeDialogueCard_&&nativeDialogueCard_->isVisible();
                const auto dialogueCard=showHud?liveMenus_->dialogueCard():std::nullopt;
                // When NativeDialogueCardWidget owns speech presentation, zero 800x600 overlay FBO capture is needed.
                const bool overlayNeeded=showHud&&((hudState&&hudState->bannerActive())||(!nativeDialogueCovering&&((hudState&&hudState->dialogueActive())||dialogueCard.has_value())));
                if(renderWorker_)renderWorker_->setOverlayCaptureNeeded(overlayNeeded);
                if((!liveHud_->isHidden())!=showHud){
                    liveHud_->setVisible(showHud);
                    syncNativeViewport();
                }
                if(showHud&&hudState&&hudState->ready){
                    liveHud_->applyState(hudState,liveMenus_->creatureHover(),liveMenus_->gameplayProgress(),
                                         liveMenus_->liveMinimap(gl_?gl_->frameSize():QSize{},hudState->cameraView),
                                         dialogueCard);
                    if(hoverTooltip_&&gl_){
                        const auto hoveredUnit=liveHud_->buildHoveredUnit(*hudState);
                        const QPoint cursorPos=gl_->mapFromGlobal(QCursor::pos());
                        const bool insideGl=gl_->isVisible()&&gl_->rect().contains(cursorPos)&&QApplication::mouseButtons()==Qt::NoButton;
                        if(hoveredUnit&&insideGl&&!overlayNeeded&&!nativeDialogueCovering){
                            hoverTooltip_->applyHover(hoveredUnit,cursorPos,gl_->rect());
                        }else{
                            hoverTooltip_->hide();
                        }
                    }
                }else if(hoverTooltip_){
                    hoverTooltip_->hide();
                }
                if(presentation_){
                    presentation_->setRichHoverActive(hoverTooltip_&&hoverTooltip_->isVisible());
                    presentation_->setPausedBannerVisible(showHud&&hudState&&hudState->paused);
                }
            }
        });
        frames_.setObjectName("native-frame-poll");commandDrain_.setObjectName("native-command-drain");poll_.setObjectName("legacy-window-discovery");inputTimer_.setObjectName("native-input-heartbeat");
        frames_.setInterval(16);commandDrain_.setSingleShot(true);commandDrain_.setInterval(0);
        const auto pollFrame=[this]{
            if(!stream_)return;
            if(renderWorker_){
                syncNativeViewport();
                GlViewport::ActivityScope guiActivity(gl_,GlViewport::Activity::PresentationPoll);
                if(liveMenus_)liveMenus_->renderingProgress(renderWorker_->pendingCpuRead(),renderWorker_->pendingWorldImport());
                if(!renderWorker_->poll(liveMenus_&&liveMenus_->normalQuitAccepted(),gl_->isVisible()&&(!menuStack_||menuStack_->currentWidget()==viewport_),media_&&media_->movieActive()) || !gl_->error().isEmpty()){
                    residentWorldError_=!gl_->error().isEmpty()?gl_->error():renderWorker_->error();
                    log_->appendPlainText("Native render owner refused: "+mnm::render::renderFailureSummary(residentWorldError_));
                    residentFailed(residentWorldError_);
                    return; // Terminal cleanup destroys renderWorker_.
                }
                if(liveMenus_)liveMenus_->renderingProgress(renderWorker_->pendingCpuRead(),renderWorker_->pendingWorldImport());
                return;
            }
            if(media_ && media_->movieActive() && !commands_)return;
            if(!gl_->error().isEmpty()){if(residentWorld_)residentFailed("OpenGL failed: "+gl_->error());else{frames_.stop();commandDrain_.stop();statusBar()->showMessage("OpenGL initialization failed: "+gl_->error());}return;}
            if(commands_){
                if(liveMenus_)liveMenus_->renderingProgress();
                QElapsedTimer workClock;workClock.start();
                const auto gap=nativePollTick_.isValid()?nativePollTick_.elapsed():0;
                nativePollTick_.start();
                const auto beforeFrames=nativeCommandFrames_,beforePaints=nativePaintedFrames_;
                if(residentWorld_){try{residentWorld_->poll(liveMenus_&&liveMenus_->normalQuitAccepted());}catch(const std::exception& e){
                    residentWorldError_=e.what();log_->appendPlainText(QString("Resident World refused: ")+mnm::render::renderFailureSummary(QString::fromUtf8(e.what())));
                    residentFailed(residentWorldError_);return;
                }}
                const double worldMs=workClock.nsecsElapsed()/1000000.0;
                if(!commands_->ended() && commands_->error().isEmpty()){
                    if(!commands_->poll()){
                        log_->appendPlainText("Native command session refused: "+mnm::render::renderFailureSummary(commands_->error()));
                        if(residentWorld_){residentFailed(commands_->error());}
                        else useOriginalPresentation();
                    }else if(commands_->ended()){
                        input_->suspend(true);statusBar()->showMessage("Native preview finished. Continue in the original game window.");
                    }else if(commands_->hasPendingCommands() && !commands_->waitingForWorld()){
                        // Continue after Qt can service input; retain each poll's
                        // byte/work bounds without another idle16ms frame wait.
                        commandDrain_.start();
                    }
                }
                if(nativeCommandFrames_==beforeFrames && residentWorld_ && residentWorld_->independent() && gl_->isVisible() && (!menuStack_ || menuStack_->currentWidget()==viewport_)){
                    try{
                        const auto generation=commands_->preparedGeneration();
                        if(generation){auto frame=residentWorld_->drawIndependent(generation);if(frame.valid()){
                            QElapsedTimer uiTiming;uiTiming.start();
                            if(!commands_->presentPrepared(frame,generation))throw std::runtime_error(commands_->error().toStdString());
                            residentWorld_->noteIndependentPresentation(uiTiming.nsecsElapsed()/1000000.0);
                        }}
                    }catch(const std::exception& e){residentFailed(QString::fromUtf8(e.what()));return;}
                }
                if(qEnvironmentVariableIntValue("MNM_NATIVE_DEVICE_RECOVERY")==1 && commands_ && commands_->error().isEmpty()){
                    try{if(residentWorld_)residentWorld_->checkpointGraphics();commands_->checkpointGraphics();}
                    catch(const std::exception& e){residentFailed(QString::fromUtf8(e.what()));return;}
                }
                if(liveMenus_)liveMenus_->renderingProgress();
                if(guiSurfaceLoss_ && residentWorld_ && commands_){
                    try{
                        const auto error=guiSurfaceLoss_->poll(*commands_,residentWorld_->nativeFrames(),residentWorld_->displayState().pending);
                        if(!error.isEmpty()){residentFailed(error);return;}
                    }catch(const std::exception& error){residentFailed(QString::fromUtf8(error.what()));return;}
                }
                const double totalMs=workClock.nsecsElapsed()/1000000.0;
                if(residentWorld_&&nativePollTiming_&&nativePollTimingRows_<256&&(totalMs>=50||gap>=100)){
                    ++nativePollTimingRows_;
                    const auto row=QJsonDocument(QJsonObject{{"start_monotonic_ms",double(workClock.msecsSinceReference())},{"gap_ms",double(gap)},{"world_ms",worldMs},{"command_ms",totalMs-worldMs},{"total_ms",totalMs},{"frames_before",qint64(beforeFrames)},{"frames_after",qint64(nativeCommandFrames_)},{"paints_before",qint64(beforePaints)},{"paints_after",qint64(nativePaintedFrames_)}}).toJson(QJsonDocument::Compact);
                    std::fprintf(stderr,"NATIVE_RESIDENT_POLL %s\n",row.constData());
                }
                return;
            }
            auto frame=stream_->nextFrame();
            if(!frame.isNull()){gl_->setFrame(std::move(frame));placeholder_->hide();gl_->show();
                statusBar()->showMessage(input_->target()?"OpenGL presentation active. Click the viewport to control the game.":"OpenGL presentation active. Waiting for the game input window…");}
            else if(stream_->status()==2 || stream_->status()==3 || stream_->status()==8 || stream_->status()==9 || stream_->status()==10 || stream_->status()==13 || elapsed_.elapsed()>10000){
                const QString diagnostic=(noReadback_ && !captureLocks_)?"Readback disabled for diagnosis. Use the Wine game window; Qt frames are disabled.":stream_->diagnostic();statusBar()->showMessage(diagnostic);
                if(placeholder_->isVisible())placeholder_->setText(diagnostic);
            }
        };
        connect(&frames_,&QTimer::timeout,this,pollFrame);
        connect(&commandDrain_,&QTimer::timeout,this,pollFrame);
        if(!host_.available() && !opengl_){
            launch_->setEnabled(false);placeholder_->setText("Game embedding requires an X11 session or XWayland.\nStart this shell with QT_QPA_PLATFORM=xcb.");
            statusBar()->showMessage("Viewport unavailable on this display backend.");
        }else statusBar()->showMessage("Ready. The game starts only when you click Launch game.");
    }
    bool attach(xcb_window_t id){
        // Legacy XIDs belong to a separate server in the ownership profile.
        // They must never be interpreted as Qt host-display window IDs.
        if(qEnvironmentVariableIsSet("MNM_NATIVE_OUTPUT_OWNER"))return false;
        if(foreign_ || !host_.exists(id))return false;
        auto* window=QWindow::fromWinId(WId(id));
        if(!window)return false;
        container_=QWidget::createWindowContainer(window,viewport_);container_->setObjectName("legacyGameContainer");
        foreign_=window;windowId_=id;container_->setFocusPolicy(Qt::StrongFocus);
        if(liveMenus_){container_->setFixedSize(800,600);viewport_->setStyleSheet("background: black; color: white;");}
        layout_->addWidget(container_);if(liveMenus_)layout_->setAlignment(container_,Qt::AlignCenter);placeholder_->hide();container_->show();
        poll_.stop();detach_->setEnabled(true);retry_->setEnabled(false);
        if(nativeFallback_)container_->setFocus(Qt::OtherFocusReason);
        statusBar()->showMessage(nativeFallback_?"Original game presentation active. Click the game to control it.":"Game attached. Click the viewport to focus game input.");return true;
    }
    void detach(){
        poll_.stop();
        if(!foreign_)return;
        if(host_.exists(windowId_)){foreign_->setParent(nullptr);foreign_->show();}
        layout_->removeWidget(container_);delete container_;container_=nullptr;foreign_=nullptr;windowId_=0;
        placeholder_->show();detach_->setEnabled(false);
        retry_->setEnabled((process_.state()!=QProcess::NotRunning||(liveMenus_&&liveMenus_->running())) && !checking_);
    }
    WindowHost& host(){return host_;}
    LiveMenuSession* liveMenuSession(){return liveMenus_.get();}
    void launchGame(){launch_->click();}
protected:
    bool eventFilter(QObject* object,QEvent* event) override{
        if(renderWorker_&&renderWorker_->performance()){
            const auto* widget=qobject_cast<QWidget*>(object);
            if(widget&&(widget->window()==this||(gl_&&widget->window()==gl_->window()))){
                QString action;
                if(event->type()==QEvent::MouseButtonPress)action="Pointer click";
                else if(event->type()==QEvent::MouseMove)action="Pointer movement";
                else if(event->type()==QEvent::Wheel)action="Wheel input";
                else if(event->type()==QEvent::KeyPress){const auto key=static_cast<QKeyEvent*>(event)->key();action=(key==Qt::Key_Left||key==Qt::Key_Right||key==Qt::Key_Up||key==Qt::Key_Down)?"Directional input":"Key input";}
                if(!action.isEmpty())renderWorker_->performance()->context(performanceScene_,action);
            }
        }
        return QMainWindow::eventFilter(object,event);
    }
    void closeEvent(QCloseEvent* event) override {
        if(restarting_){event->ignore();return;}
        if(process_.state()!=QProcess::NotRunning||(liveMenus_&&liveMenus_->running())){
            if(closeAfterGame_){event->ignore();return;}
            if(renderWorker_)renderWorker_->requestStop();
            else if(commands_)commands_->requestStop();
            if(liveMenus_&&liveMenus_->requestExit()){
                closeAfterGame_=true;statusBar()->showMessage("Exiting through the original game menu…");
            }else{
                if(liveMenus_)liveMenus_->fallback("Use the original game's Quit action, then close the shell.");
                statusBar()->showMessage("Exit the game through its original menu, then close the shell.");
            }
            event->ignore();return;
        }
        detach();event->accept();
        if(nativeOnly_&&!nativeOnlySession_.completed())QCoreApplication::exit(1);
    }
private:
    unsigned guiGraphicsRecoveries_=0;
    bool createNativeVoices(const QString& path,const QString& soundsRoot={}){
        voices_=std::make_unique<mnm::audio::VoiceBroker>();
        voices_->failed=[this](const QString& error){log_->appendPlainText("Native voice output failed: "+error);};
        if(voices_->create(path,true,soundsRoot.isEmpty()?QDir(repo_).filePath("working/game-nocd/Sounds"):soundsRoot,true,true))return true;
        const auto error=voices_->lastError();voices_.reset();
        log_->appendPlainText("Native voice output could not start: "+error);
        statusBar()->showMessage(error);return false;
    }
    void useOriginalPresentation(){
        if(nativeOnly_){residentFailed("Original presentation fallback refused by native-only mode");return;}
        nativeFallback_=true;
        frames_.stop();commandDrain_.stop();inputTimer_.stop();input_->suspend(true);input_->setTarget(0);
        gl_->setGpuFrame({});gl_->hide();placeholder_->show();
        placeholder_->setText("Native presentation stopped. Reconnecting to the original game window…");
        statusBar()->showMessage("Reconnecting to original game presentation and input.");
        detach_->show();retry_->show();elapsed_.restart();poll_.start();discover();
    }
    bool createNativePresentation(const QString& path,const QString& inputPath,const QString& commandPath,bool continuous,QStringList& arguments){
        WatchdogHostFault::setCommandPath(commandPath);
            stream_=std::make_unique<FrameStream>();
            if(!stream_->create(path)){statusBar()->showMessage(stream_->error());return false;}
            inputState_=std::make_unique<InputState>();

            const bool desktopCoordinates=qEnvironmentVariable("MNM_ORIGINAL_WINDOWED_DIAGNOSTIC")=="1";
            if(!inputState_->create(inputPath,desktopCoordinates)){statusBar()->showMessage("Cannot create game input channel.");return false;}
            input_->setState(inputState_.get());inputTimer_.start();
            arguments={"--stream",path,"--input",inputPath};elapsed_.restart();
            if(nativeCommands_){
                const auto selectedWire=qEnvironmentVariable("MNM_RENDER_COMMAND_WIRE_VERSION");
                if(!selectedWire.isEmpty() && selectedWire!="2" && selectedWire!="3"){
                    statusBar()->showMessage("Invalid diagnostic command wire version.");return false;
                }
                const quint32 wireVersion=selectedWire=="2"?2:3;
                const auto presented=[this]{++nativeCommandFrames_;input_->suspend(residentTerminal_ || (media_ && media_->movieActive()) || (menuStack_&&menuStack_->currentWidget()!=viewport_));placeholder_->hide();gl_->show();statusBar()->showMessage((residentWorld_||renderWorker_)?"Native World presentation active.":"Native command presentation active. Original rendering retained.");};
                const auto stateChanged=[this](LiveCommandSession::State state){if(state==LiveCommandSession::State::Stopping){input_->suspend(true);return;}if(state==LiveCommandSession::State::Recovering || state==LiveCommandSession::State::WaitingFrame){input_->suspend(true);gl_->hide();placeholder_->setText("Recovering native presentation. Original game window remains available.");placeholder_->show();statusBar()->showMessage("Recovering native presentation.");}};
                const auto session=(QRandomGenerator::global()->generate()&0x7fffffffu)|1u;
                guiSurfaceLoss_.reset();
                const bool resident=liveMenus_ && qEnvironmentVariable("MNM_PUBLIC_RESIDENT_WORLD")=="1";
                if(resident && !continuous){statusBar()->showMessage("Resident World requires continuous commands.");return false;}
                const auto directory=QFileInfo(commandPath).dir();
                residentWorldReport_=directory.filePath("resident-world-report.json");
                if(resident && qEnvironmentVariableIntValue("MNM_WORLD_SNAPSHOT")==1){
                    try{renderWorker_=std::make_unique<NativeRenderWorker>(*gl_,directory.filePath("world-continuous.bin"),directory.filePath("game"),residentWorldReport_,directory.filePath("channel.bin.orders"));}
                    catch(const std::exception& e){statusBar()->showMessage(e.what());return false;}
                    if(qEnvironmentVariableIntValue("MNM_RESIDENT_PENDING_CPU_TEST")==1&&qEnvironmentVariableIntValue("MNM_RESIDENT_RESTART_TEST")==1){
                        pendingCpuFault_=std::make_shared<PendingCpuFaultTest>(commandPath,session);
                        renderWorker_->cpuReadQueued=[fault=pendingCpuFault_](const auto& command,const auto& result){fault->observe(command,result);};
                    }else pendingCpuFault_.reset();
                    renderWorker_->orderLinesPresented=[this](auto frame){if(orderLines_)orderLines_->setFrame(std::move(frame));};
                    renderWorker_->framePresented=presented;
                    // Repeated copied status does not re-run widget transitions.
                    renderWorker_->stateChanged=[this,stateChanged](auto state){if(state!=lastRenderState_){lastRenderState_=state;stateChanged(state);}};
                    if(!renderWorker_->create(commandPath,session,wireVersion,120000)){statusBar()->showMessage(renderWorker_->error());return false;}
                    syncNativeViewport();
                    frames_.setInterval(1);
                }else{
                    commands_=std::make_unique<LiveCommandSession>(*gl_);
                    if(qEnvironmentVariableIntValue("MNM_SURFACE_LOSS_TEST")==1){
                        if(qEnvironmentVariableIntValue("MNM_ACCEPTANCE_NORMAL")!=1 || qEnvironmentVariableIntValue("MNM_NATIVE_DEVICE_RECOVERY")==1){
                            statusBar()->showMessage("Surface-loss diagnostic requires ordinary acceptance rendering");return false;
                        }
                        guiSurfaceLoss_=std::make_unique<GuiSurfaceLossProbe>(commandPath,session,wireVersion);
                    }
                    guiGraphicsRecoveries_=0;
                    if(qEnvironmentVariableIntValue("MNM_NATIVE_DEVICE_RECOVERY")==1)gl_->recoverGraphics=[this]{
                        if(!commands_ || !commands_->error().isEmpty() || guiGraphicsRecoveries_>=3)return false;
                        ++guiGraphicsRecoveries_;
                        try{if(residentWorld_)residentWorld_->recoverGraphics();commands_->recoverGraphics();gl_->update();return true;}
                        catch(const std::exception& e){residentWorldError_=QString::fromUtf8(e.what());return false;}
                    };
                    commands_->cpuReadPending=[this](auto ticket){if(liveMenus_)liveMenus_->renderingProgress(ticket);};
                    if(resident){
                        try{residentWorld_=std::make_unique<ResidentWorldSession>(*gl_,directory.filePath("world-continuous.bin"),directory.filePath("game"),false);}
                        catch(const std::exception& e){statusBar()->showMessage(e.what());return false;}
                        commands_->residentWorld=[this](auto generation,auto nonce){return residentWorld_->import(generation,nonce);};
                        frames_.setInterval(1);
                    }
                    commands_->stateChanged=stateChanged;commands_->framePresented=presented;
                    if(!commands_->create(commandPath,session,continuous?wireVersion:1,120000)){statusBar()->showMessage(commands_->error());return false;}
                }
                arguments.append({"--command-channel",commandPath});
                if(continuous){input_->suspend(true);arguments.append({"--render-control",commandPath+".control"});}
            }
        if(nativeCommands_)gl_->show();
        return true;
    }
    void syncNativeViewport(){
        if(!renderWorker_ || !gl_)return;
        if(!liveHud_ || !liveHud_->isVisible()){
            renderWorker_->setNativeViewport(std::nullopt);
            return;
        }
        renderWorker_->setNativeViewport(
            computeNativeWorldViewportSize(gl_->size(),qEnvironmentVariable("MNM_NATIVE_VIEWPORT"),nativeZoomPercent_));
    }
    void start(bool check){
        if(restarting_||process_.state()!=QProcess::NotRunning||(liveMenus_&&liveMenus_->running()))return;
        closeAfterGame_=false;
        residentTerminal_=false;nativeFallback_=false;nativeOnlyStopping_=false;residentWorldError_.clear();
        if(opengl_){detach_->hide();retry_->hide();}
        if(liveMenus_&&!check){
            excluded_=host_.windows();launch_->setEnabled(false);check_->setEnabled(false);fallback_->setEnabled(!nativeOnly_);
            restart_->setEnabled(true);
            placeholder_->setText("Preparing the game…");
            log_->appendPlainText("Starting menu session: staging a disposable installation, then checking launch files. This may take a few minutes.");
            liveMenus_->start();statusBar()->showMessage("Preparing the game…");return;
        }
        const QString launcher=QDir(repo_).filePath(opengl_ && !check?"tools/run-opengl-game.py":"tools/run-game.sh");
        if(!QFileInfo(launcher).isExecutable()){statusBar()->showMessage("Cannot find tools/run-game.sh. Set --repo to the repository directory.");return;}
        checking_=check;excluded_=host_.windows();launch_->setEnabled(false);check_->setEnabled(false);
        restart_->setEnabled(!check);
        auto env=QProcessEnvironment::systemEnvironment();
        // An inherited custom runner could bypass the windowed Wine launch.
        env.remove("MNM_RUNNER");env.insert("WINEDEBUG",env.value("WINEDEBUG","fixme-all"));
        // A native game view must keep publishing after the short startup sample.
        // Pass the same selection to the launcher and the command/control channels.
        const bool continuous=nativeCommands_ && env.value("MNM_RENDER_CONTINUOUS","1")==QStringLiteral("1");
        if(nativeCommands_)env.insert("MNM_RENDER_CONTINUOUS",continuous?"1":"0");
        process_.setProcessEnvironment(env);process_.setWorkingDirectory(repo_);
        QStringList arguments{check?"check":"launch","--no-gamescope","--window-size","800x600","--prefix",QDir(repo_).filePath("working/wineprefix-x86_64")};
        log_->appendPlainText(check?"Checking installation…":"Starting game…");
        if(opengl_ && !check){
            const QString directory=QDir(repo_).filePath("working/runtime/render");
            QDir().mkpath(directory);const QString path=directory+"/frame-"+QUuid::createUuid().toString(QUuid::WithoutBraces)+".bin";
            if(!createNativePresentation(path,path+".input",path+".commands",continuous,arguments)){finished();return;}
            frames_.start();
            if(nativeVoices_){
                if(!createNativeVoices(path+".audio")){finished();return;}
                arguments.append({"--voice-channel",path+".audio"});
            }
            if(nativeMedia_){
                media_=std::make_unique<MediaBroker>(*gl_,QDir(repo_).filePath("working/game-nocd"));
                media_->frame=[this](QImage image){if(residentTerminal_)return;gl_->setFrame(std::move(image));placeholder_->hide();gl_->show();gl_->setFocus();};
                media_->movieChanged=[this](bool playing){input_->suspend(residentTerminal_ || playing || ((commands_||renderWorker_) && !nativeActive()));statusBar()->showMessage(playing?"Playing movie in Qt. Press Escape to skip.":"Movie finished; resuming game frames.");};
                if(!media_->create(path+".media")){finished();statusBar()->showMessage("Cannot create native media channel.");return;}
                arguments.append({"--media-channel",path+".media"});
            }
            if(captureDraws_)arguments.append("--capture-draws");
            if(captureHistory_)arguments.append("--capture-history");
            if(skipMovies_)arguments.append("--skip-movies");
            if(noReadback_)arguments.append("--no-readback");
            if(captureLocks_)arguments.append("--capture-locks");
            if(nativeCommands_)gl_->show();else gl_->hide();placeholder_->show();
            placeholder_->setText((noReadback_ && !captureLocks_)?"Readback disabled for diagnosis. Use the Wine game window; Qt frames are disabled.":"Waiting for the first native frame…");
        }
        process_.start(launcher,arguments);
        if(!check){elapsed_.restart();poll_.start();statusBar()->showMessage("Waiting for the game window…");}
    }
    void finishPendingCpuFault(){
        if(!pendingCpuFault_||!renderWorker_)return;
        try{pendingCpuFault_->finish(renderWorker_->result(),renderWorker_->pendingCpuRead());}
        catch(const std::exception& e){residentWorldError_=QString::fromUtf8(e.what());log_->appendPlainText("Pending CPU test refused: "+residentWorldError_);}
    }
    void recordAcceptanceTerminal(){
        if(qEnvironmentVariable("MNM_RESIDENT_PROFILE_CAPTURE_DIRECTORY").isEmpty()||!liveMenus_||liveMenus_->evidenceDirectory().isEmpty())return;
        const QJsonObject record{{"schema",1},{"session",liveMenus_->evidenceDirectory()},
            {"host_us",QString::number(qint64(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()))},{"state",residentFailureState()},
            {"error",residentWorldError_},{"native_command_frames",QString::number(nativeCommandFrames_)},
            {"native_painted_frames",QString::number(nativePaintedFrames_)}};
        QFile file(QDir(liveMenus_->evidenceDirectory()).filePath("native-terminal-state.json"));
        const auto bytes=QJsonDocument(record).toJson();
        if(!file.open(QIODevice::WriteOnly|QIODevice::NewOnly)||file.write(bytes)!=bytes.size()||!file.flush())
            log_->appendPlainText("Cannot retain terminal capture observation.");
    }
    void residentFailed(const QString& message){
        if(nativeOnly_){
            nativeOnlySession_.fail(message);
            if(nativeOnlyStopping_)return;
            nativeOnlyStopping_=true;
        }
        // Retire the GUI lease before renderer-owned GL resources. No later
        // menu/media callback may re-enable input into this failed generation.
        residentWorldError_=message;residentTerminal_=true;nativeFallback_=true;
        frames_.stop();commandDrain_.stop();poll_.stop();inputTimer_.stop();
        if(media_)media_->stop();
        if(input_){input_->suspend(true);input_->setTarget(0);}
        if(gl_){gl_->setGpuFrame({});gl_->setFrame({});gl_->hide();}
        if(renderWorker_){renderWorker_->abort();finishPendingCpuFault();renderWorker_.reset();}
        if(commands_){commands_->abort();if(guiSurfaceLoss_)guiSurfaceLoss_->commandCleanup(commands_->result());commands_.reset();}
        if(residentWorld_){residentWorld_->abort(message);residentWorld_->saveReport(residentWorldReport_);residentWorld_.reset();}
        if(guiSurfaceLoss_)guiSurfaceLoss_->retired(bool(commands_),bool(residentWorld_),gl_&&!gl_->frameSize().isEmpty());
        retry_->setEnabled(false);fallback_->setEnabled(false);
        restart_->setEnabled(process_.state()!=QProcess::NotRunning||(liveMenus_&&liveMenus_->running()));
        if(menuStack_)menuStack_->setCurrentWidget(viewport_);
        placeholder_->setText("Native rendering stopped. Use Hard restart (Ctrl+Shift+R) to start a fresh game session.\n"+mnm::render::renderFailureSummary(message));
        placeholder_->show();statusBar()->showMessage("Native rendering stopped. Hard restart is available.");
        if(nativeOnly_){
            restart_->setEnabled(false);
            QTimer::singleShot(0,this,[this]{
                if(liveMenus_&&liveMenus_->running())liveMenus_->forceStop([this](bool ok,const QString& error){
                    if(!ok)nativeOnlySession_.fail(error);
                    finished();restart_->setEnabled(ok);recordAcceptanceTerminal();
                });
                else{finished();restart_->setEnabled(true);recordAcceptanceTerminal();}
            });
        }
    }
    std::unique_ptr<GuiSurfaceLossProbe> guiSurfaceLoss_;
    bool residentTerminal_=false;
    void hardRestart(){
        if(restarting_||checking_||!(process_.state()!=QProcess::NotRunning||(liveMenus_&&liveMenus_->running())||(nativeOnly_&&residentTerminal_)))return;
        if(nativeOnly_&&!nativeOnlySession_.requestRestart()){residentFailed("Cannot record the native-only restart request");return;}
        restarting_=true;closeAfterGame_=false;restart_->setEnabled(false);
        launch_->setEnabled(false);check_->setEnabled(false);
        if(fallback_)fallback_->setEnabled(false);
        poll_.stop();frames_.stop();commandDrain_.stop();inputTimer_.stop();
        if(input_)input_->suspend(true);
        if(media_)media_->stop();
        if(voices_)voices_->stop();
        if(music_)music_->stop();
        if(menuStack_)menuStack_->setCurrentWidget(viewport_);
        detach();retry_->setEnabled(false);
        statusBar()->showMessage("Force-stopping the game…");
        log_->appendPlainText("Hard restart requested. Unsaved progress is lost.");
        const auto stopped=[this](bool ok,const QString& error){
            finished();stream_.reset();if(gl_){gl_->setGpuFrame({});gl_->setFrame(QImage{});gl_->hide();}
            const bool retired=!nativeOnly_||nativeOnlySession_.retireForRestart(ok,!renderWorker_&&!commands_&&!residentWorld_);
            placeholder_->show();restarting_=false;
            if(ok&&retired){log_->appendPlainText("Game stopped. Launching a fresh session…");start(false);}
            else{placeholder_->setText(error+"\nOpen Details for the launch log.");log_->appendPlainText(error);statusBar()->showMessage(error);restart_->setEnabled(process_.state()!=QProcess::NotRunning||(liveMenus_&&liveMenus_->running()));}
        };
        if(liveMenus_&&liveMenus_->running())liveMenus_->forceStop(stopped);
        else if(liveMenus_)liveMenus_->forceStop(stopped);
        else process_.forceStop(QDir(repo_).filePath("working/wineprefix-x86_64"),stopped);
    }
    void discover(){
        HostTimingTrace trace("legacy-window-discovery");
        const auto candidates=host_.desktops(excluded_);
        if(opengl_ && !nativeFallback_){
            xcb_window_t target=0;
            const bool desktopCoordinates=inputState_&&inputState_->desktopCoordinates();
            if(candidates.size()==1){
                host_.lowerDesktop(candidates.front());
                const QSize pe32Size=!gl_->overlayFrameSize().isEmpty()?gl_->overlayFrameSize():gl_->frameSize();
                if(!pe32Size.isEmpty())target=desktopCoordinates?host_.desktopInputWindow(candidates.front(),pe32Size):host_.inputWindow(candidates.front(),pe32Size);
            }
            input_->setTarget(target,desktopCoordinates&&target?candidates.front():0);return;
        }
        if(candidates.size()==1 && attach(candidates.front()))return;
        if(candidates.size()>1){poll_.stop();retry_->setEnabled(true);statusBar()->showMessage("Multiple new game desktops found. Close extra desktops, then click Attach game.");return;}
        if(elapsed_.elapsed()>(liveMenus_?120000:30000)){poll_.stop();retry_->setEnabled(true);statusBar()->showMessage("Window not found yet. Check the launch log, then click Attach game.");}
    }
    void finished(){
        bool rendererFinished=true;
        if(media_&&liveMenus_){
            media_->stop();QFile evidence(QDir(liveMenus_->evidenceDirectory()).filePath("native-media-report.json"));
            const auto bytes=QJsonDocument(media_->history()).toJson();
            if(!evidence.open(QIODevice::WriteOnly|QIODevice::NewOnly)||evidence.write(bytes)!=bytes.size())log_->appendPlainText("Cannot save native media session evidence.");
        }
        if(voices_&&liveMenus_){
            const auto activity=voices_->activity();voices_->stop();
            const QJsonObject report{{"requests",qint64(activity.requests)},{"creates",qint64(activity.creates)},
                {"uploads",qint64(activity.uploads)},{"uploaded_bytes",qint64(activity.uploadedBytes)},
                {"plays",qint64(activity.plays)},{"releases",qint64(activity.releases)},
                {"wave_loads",qint64(activity.waveLoads)},{"wave_bytes",qint64(activity.waveBytes)},
                {"wave_hook_installed",activity.waveHookInstalled},
                {"profile_strings",qint64(activity.profileStrings)},{"profile_sections",qint64(activity.profileSections)},
                {"profile_integers",qint64(activity.profileIntegers)},{"profile_hook_installed",activity.profileHookInstalled},
                {"file_size_queries",qint64(activity.fileSizeQueries)},{"file_size_hook_installed",activity.fileSizeHookInstalled},
                {"native_factory_only",activity.nativeFactoryOnly},{"unsupported_calls",int(activity.unsupportedCalls)},
                {"failed_requests",qint64(activity.failures)},{"native_selections",int(activity.nativeSelections)},
                {"fallbacks",int(activity.fallbacks)},{"adapter_failures",int(activity.adapterFailures)},
                {"audible_output",activity.audible},{"ready_before_stop",activity.ready},
                {"output_available",activity.outputAvailable},{"output_silent",activity.outputSilent},
                {"initial_silence",activity.initialSilence},{"output_losses",qint64(activity.outputLosses)},
                {"output_recoveries",qint64(activity.outputRecoveries)},{"output_attempts",qint64(activity.outputAttempts)},
                {"generated_frames",qint64(activity.generatedFrames)},{"consumed_frames",qint64(activity.consumedFrames)},
                {"ready_after_stop",voices_->activity().ready},{"error",voices_->lastError()}};
            QFile evidence(QDir(liveMenus_->evidenceDirectory()).filePath("native-audio-report.json"));
            const auto bytes=QJsonDocument(report).toJson();
            if(!evidence.open(QIODevice::WriteOnly|QIODevice::NewOnly)||evidence.write(bytes)!=bytes.size())
                log_->appendPlainText("Cannot save native audio session evidence.");
        }
        if(music_&&liveMenus_&&!liveMenus_->evidenceDirectory().isEmpty()){
            auto report=music_->activity();music_->stop();report["ready_after_stop"]=music_->activity().value("ready");
            QFile evidence(QDir(liveMenus_->evidenceDirectory()).filePath("native-music-report.json"));const auto bytes=QJsonDocument(report).toJson();
            if(!evidence.open(QIODevice::WriteOnly|QIODevice::NewOnly)||evidence.write(bytes)!=bytes.size())log_->appendPlainText("Cannot save native music session evidence.");
        }
        music_.reset();
        if(renderWorker_){if(restarting_)renderWorker_->abort();else if(!renderWorker_->finishProducer(liveMenus_&&liveMenus_->normalQuitAccepted())){rendererFinished=false;residentTerminal_=true;residentWorldError_=renderWorker_->error();log_->appendPlainText("Native render owner stopped: "+mnm::render::renderFailureSummary(residentWorldError_));}finishPendingCpuFault();renderWorker_.reset();}
        if(restarting_&&residentWorld_)residentWorld_->abort("Game force-stopped for hard restart");
        if(residentWorld_){try{residentWorld_->saveReport(residentWorldReport_);}catch(const std::exception& e){log_->appendPlainText(e.what());residentWorld_->saveReport(residentWorldReport_);}}
        if(commands_){if(restarting_)commands_->abort();else if(!commands_->finishProducer()){rendererFinished=false;log_->appendPlainText("Native command producer stopped: "+commands_->error());}commands_.reset();}
        residentWorld_.reset();
        voices_.reset();media_.reset();if(input_)input_->suspend(residentTerminal_);
        if(boxSelect_)boxSelect_->setSelectionRect(std::nullopt);
        if(liveHud_){liveHud_->setVisible(false);liveHud_->applyState(std::nullopt);}
        if(nativeDialogueCard_)nativeDialogueCard_->clearCard();
        if(nativeConfirmModal_)nativeConfirmModal_->clearModal();
        nativeModalPendingReturn_=false;
        nativeModalClosedEngineSeq_=0u;
        lastHudEngineSeq_=0u;
        if(hoverTooltip_)hoverTooltip_->hide();
        if(presentation_)presentation_->setRichHoverActive(false);
        if(renderWorker_)renderWorker_->setOverlayCaptureNeeded(false);
        if(liveMenus_&&liveMenus_->hudActionsChannelOpen())liveMenus_->hudActions().setNativeHudActive(false,false,false);
        if(input_)input_->setTarget(0);
        if(input_)input_->setState(nullptr);
        inputTimer_.stop();inputState_.reset();
        if(opengl_ && !checking_ && stream_ && placeholder_->isVisible())
            placeholder_->setText((noReadback_ && !captureLocks_)?"Diagnostic game launcher stopped. Qt frame capture was disabled.":"Game launcher stopped before a frame was captured. Last state:\n"+stream_->diagnostic());
        detach();poll_.stop();frames_.stop();commandDrain_.stop();retry_->setEnabled(false);checking_=false;
        launch_->setEnabled(opengl_ || host_.available());check_->setEnabled(true);
        restart_->setEnabled(false);
        if(nativeOnly_&&!restarting_){
            const bool saved=nativeOnlySession_.finish(liveMenus_&&liveMenus_->normalQuitAccepted(),liveMenus_?liveMenus_->launcherExitCode:-1,rendererFinished&&!residentTerminal_,nativeFallback_);
            if(saved&&nativeOnlySession_.completed())QTimer::singleShot(0,this,[]{QCoreApplication::exit(0);});
            else{residentTerminal_=true;restart_->setEnabled(!liveMenus_||!liveMenus_->running());
                launch_->setEnabled(false);
                if(residentWorldError_.isEmpty())residentWorldError_=nativeOnlySession_.error();}
        }
        if(residentTerminal_){
            if(gl_){gl_->setGpuFrame({});gl_->setFrame({});gl_->hide();}
            placeholder_->setText((nativeOnly_?QString("Native rendering stopped. Use Hard restart (Ctrl+Shift+R) to start a fresh game session.\n"):
                QString("Native rendering stopped. Use Launch to start a fresh game session.\n"))+residentWorldError_);placeholder_->show();
        }
    }
    SinglePlayerBattleWidget* liveSetup_=nullptr;MapSelectionWidget* liveMap_=nullptr;
    MultiplayerLobbyWidget* liveHostLobby_=nullptr;std::unique_ptr<LiveHostLobbyController> hostLobby_;
    MultiplayerGameSelectionWidget* liveSessions_=nullptr;std::unique_ptr<LiveSessionSelectionController> sessionMenus_;
    MultiplayerSetupWidget* liveCreate_=nullptr;MultiplayerSetupWidget* liveJoin_=nullptr;std::unique_ptr<LiveMultiplayerController> multiplayerMenus_;
    GrimoireWidget* liveGrimoire_=nullptr;std::unique_ptr<LiveGrimoireController> grimoireMenus_;
    RealmViewerWidget* liveRealm_=nullptr;std::unique_ptr<LiveRealmController> realmMenus_;
    CharacterScreenWidget* liveCharacter_=nullptr;std::unique_ptr<LiveCharacterController> characterMenus_;
    RegionEntryWidget* liveRegion_=nullptr;std::unique_ptr<LiveRegionEntryController> regionMenus_;
    PreferencesWidget* livePreferences_=nullptr;std::unique_ptr<LivePreferencesMenuController> preferencesMenus_;
    BattleResultWidget* liveDefeat_=nullptr;std::unique_ptr<LiveCampaignDefeatController> defeatMenus_;
    QuickBattleResultWidget* liveResults_=nullptr;std::unique_ptr<LiveResultMenuController> resultMenus_;
    LoadGameWidget* liveLoad_=nullptr;SaveGameWidget* liveSave_=nullptr;std::unique_ptr<LiveStorageMenuController> storageMenus_;
    MiniMenuWidget* liveMini_=nullptr;std::unique_ptr<LiveMiniMenuController> miniMenus_;
    SpellboxWidget* liveSpells_=nullptr;std::unique_ptr<LiveSpellMenuController> spellMenus_;
    std::unique_ptr<LiveBattleMenuController> battleMenus_;
    std::unique_ptr<LiveMenuSession> liveMenus_;QStackedWidget* menuStack_=nullptr;MainMenuWidget* liveMain_=nullptr;QuickBattleMenuWidget* liveQuick_=nullptr;QPushButton* fallback_=nullptr;bool menuAssetsLoaded_=false,closeAfterGame_=false;
    QString repo_;bool restarting_=false;bool opengl_=false,captureDraws_=false,captureHistory_=false,skipMovies_=false,noReadback_=false,captureLocks_=false,nativeMedia_=false,nativeVoices_=false,nativeCommands_=false,nativeFallback_=false;std::shared_ptr<PendingCpuFaultTest> pendingCpuFault_;std::unique_ptr<NativeRenderWorker> renderWorker_;LiveCommandSession::State lastRenderState_=LiveCommandSession::State::WaitingFrame;std::unique_ptr<LiveCommandSession> commands_;std::unique_ptr<ResidentWorldSession> residentWorld_;QString residentWorldReport_,residentWorldError_;GlViewport* gl_=nullptr;std::unique_ptr<FrameStream> stream_;QTimer frames_,commandDrain_;WindowHost host_;std::unique_ptr<InputState> inputState_;std::unique_ptr<InputForwarder> input_;std::unique_ptr<MediaBroker> media_;std::unique_ptr<mnm::audio::VoiceBroker> voices_;std::unique_ptr<mnm::audio::MusicBroker> music_;QTimer inputTimer_;GameProcess process_;QTimer poll_;QElapsedTimer elapsed_;
    QSet<xcb_window_t> excluded_;bool checking_=false;
    QWidget* viewport_=nullptr;QVBoxLayout* layout_=nullptr;QLabel* placeholder_=nullptr;
    QWidget* container_=nullptr;QWindow* foreign_=nullptr;xcb_window_t windowId_=0;
    QPushButton *launch_=nullptr,*restart_=nullptr,*check_=nullptr,*detach_=nullptr,*retry_=nullptr;
    QPlainTextEdit* log_=nullptr;
    QString performanceScene_="Starting";
    QLabel* performanceCaptureState_=nullptr;qint64 performanceStatusAt_=0;
    std::unique_ptr<ViewportPresentation> presentation_;
    std::unique_ptr<OrderLinesOverlay> orderLines_;
    std::unique_ptr<BoxSelectOverlay> boxSelect_;
    LiveGameplayHud* liveHud_=nullptr;
    QPointer<NativeDialogueCardWidget> nativeDialogueCard_;
    QPointer<NativeConfirmModal> nativeConfirmModal_;
    QPointer<mnm::hud::HoverTooltipWidget> hoverTooltip_;
    LiveHudAssets liveHudAssets_;
    bool nativeHudRequested_=false;
    bool nativeOverlaysRequested_=false;
    bool nativeConfirmModalsRequested_=false;
    bool nativeModalPendingReturn_=false;
    std::uint32_t nativeModalClosedEngineSeq_=0u;
    std::uint32_t lastHudEngineSeq_=0u;
    int nativeZoomPercent_=100;
    std::unique_ptr<IdleCreaturesOverlay> idleCreatures_;
    std::unique_ptr<DialogueSkipOverlay> dialogueSkip_;
    std::unique_ptr<GameRestartAction> restartAction_;
};

int main(int argc,char** argv){
    // Help remains available from terminals without a graphical display.
    for(int i=1;i<argc;++i)if(QString::fromLocal8Bit(argv[i])=="--help" || QString::fromLocal8Bit(argv[i])=="-h"){
        std::printf("Usage: mnm-qt-shell [--repo DIRECTORY] [--renderer opengl|native]\n"
                    "  --menu-audio          Opt in to native preview click/page-turn cues\n"
                    "  --menu-music FILE     Loop an explicit local music track in the menu\n"
                    "  --menu-audio-policy POLICY  literal or dequote-missing-leaf\n"
                    "  --menu-click-sound ID / --menu-page-sound ID  Preview cue IDs (822/830)\n"
                    "  --audio-catalog DIR   Preview reconstructed manager through Qt audio output\n"
                    "  --audio-preflight     Report playable WAVs and missing assets without output\n"
                    "  --audio-path-policy POLICY  literal or dequote-missing-leaf\n"
                    "  --audio-report FILE   Save catalog/startup JSON\n"
                    "  --audio-map ID        Map classifications/preload (default 1)\n"
                    "  --audio-sound ID      Select a sound or group in the preview\n"
                    "  --native-media        Native movies/file sounds (default with live native menus)\n"
                    "  --legacy-media        Use original movies/file sounds\n"
                    "  --native-music        Native CD music (default with live native menus/voices)\n"
                    "  --no-native-music     Disable native CD music for this session\n"
                    "  --native-voices       Native DirectSound voices (default with native commands)\n"
                    "  --legacy-audio        Keep original DirectSound voices\n"
                    "  --main-menu           Preview the native main menu without launching a game\n"
                    "  --performance         Browse performance incidents without launching a game\n"
                    "  --quick-battle-menu   Preview the native Quick Battle menu\n"
                    "  --mini-menu MODE      Preview the campaign or battle Mini Menu\n"
                    "  --quick-battle-results MODE Preview results: continue or spectate\n"
                    "  --join-multiplayer    Preview Join Multiplayer with sample input\n"
                    "  --create-multiplayer  Preview Create Multiplayer with sample input\n"
                    "  --preferences         Preview Preferences with local sample settings\n"
                    "  --save-game           Preview Save Game with sample saves\n"
                    "  --load-game           Preview Load Game with sample saves\n"
                    "  --multiplayer-game-selection  Preview sample multiplayer sessions\n"
                    "  --multiplayer-lobby MODE  Preview host or join lobby with local chat\n"
                    "  --realm-viewer        Preview the campaign map and region navigation\n"
                    "  --spell-research      Preview spell research with a supplied catalog\n"
                    "  --spellbox            Preview a local Portmanteau loadout\n"
                    "  --grimoire            Preview installed Grimoire pages and contents\n"
                    "  --character-screen    Preview local character improvements\n"
                    "  --region-entry        Preview a sample region and difficulty choices\n"
                    "  --single-player-battle Preview battle setup with sample players\n"
                    "  --map-selection       Preview map selection with sample entries\n"
                    "  --battle-results MODE Preview victory or defeat with sample results\n"
                    "  --menu-assets DIR     Installed assets for the main menu preview\n"
                    "  --menu-command-line   Show the conditional CommandLine Battle preview button\n"
                    "  --media FILE          Preview AVI/WAV media without the game\n"
                    "  --media-test          Decode a preview silently and write --media-report FILE\n"
                    "  --native-battle MODE  Launch a pure-native playable battle without Wine (realm|standard|power|veterancy|roster)\n"
                    "  --native-replay FILE  Play back a saved MNMREP01 battle replay (.mnr) without Wine\n"
                    "  --battle-realm SPEC   Installed realm/section for pure-native battle (e.g. Celtic/Forest/CFsec01 or CFsec01)\n"
                    "  --battle-species CSV  Summon species roster for --battle-realm (e.g. all or 1,5,19,21)\n"
                    "  --no-battle-audio     Disable native WAV sound effects in --native-battle\n"
                    "  --battle-assets DIR   Installed game assets root for --native-battle (default: working/game-nocd)\n"
                    "  --battle-seed N       Random seed for --native-battle (default: 17)\n"
                    "  --battle-save FILE    Load a saved .mnw battle checkpoint in --native-battle\n"
                    "  --battle-commander    Start --native-battle with multi-unit commander controls enabled\n"
                    "  --native-battle-report FILE  Run automated pure-native live verification/benchmark and write JSON\n"
                    "  --native-battle-ticks N      Tick count for --native-battle-report (default: 120)\n"
                    "  --software-rendering  Use Mesa software rendering for Qt and Wine\n"
                    "  --resident-world      Resident GPU World with --live-menus --native-commands\n"
                    "  --native-commands     Native command/GPU presentation (default for game launches)\n"
                    "  --frame-readback      Present frames copied from the original renderer instead\n"
                    "  --fullscreen          Start OpenGL presentation fullscreen; F9 toggles\n"
                    "  --scaling MODE        sharp (default), smooth, or integer; display only\n"
                    "  --capture-locks       Capture bounded game-owned Lock/Unlock buffers\n"
                    "  --no-readback         Diagnostic: disable extra surface locks; use the Wine window\n"
                    "  --skip-movies         Disable movies in the disposable OpenGL installation\n"
                    "  --capture-draws       Record a small blit when launching with OpenGL\n"
                    "  --capture-history     Record a bounded indexed/RGB surface history when launching\n"
                    "  --smoke-test          Open and close the shell without launching a game\n"
                    "  --opengl-test         Check texture presentation with known pixels\n"
                    "  --commands FILE       Replay captured surface commands in a standalone viewport\n"
                    "  --command-checks      Compare CHECK records during replay (diagnostic readback)\n"
                    "  --surface-demo        Show persistent renderer surfaces and palette cycling\n"
                    "  --surface-test        Verify rendered surfaces through Qt framebuffer readback\n"
                    "  --stream-test FILE    Check a synthetic frame stream through OpenGL\n"
                    "  --embedding-test      Check an external fixture window\n");return 0;
    }
    // Select the vendor before QApplication creates any graphics/display context.
    for(int i=1;i<argc;++i)if(QString::fromLocal8Bit(argv[i])=="--software-rendering"){
        qputenv("LIBGL_ALWAYS_SOFTWARE","1");qputenv("__GLX_VENDOR_LIBRARY_NAME","mesa");
        const QString vendor="/usr/share/glvnd/egl_vendor.d/50_mesa.json";
        if(QFile::exists(vendor))qputenv("__EGL_VENDOR_LIBRARY_FILENAMES",vendor.toLocal8Bit());
    }
    QSurfaceFormat format;format.setVersion(3,3);format.setProfile(QSurfaceFormat::CoreProfile);QSurfaceFormat::setDefaultFormat(format);
    HostEventApplication app(argc,argv);QCoreApplication::setApplicationName("mnm-qt-shell");
    QCommandLineParser parser;parser.setApplicationDescription("Magic & Mayhem Qt development shell");parser.addHelpOption();
    addMediaOptions(parser);
    addAudioOptions(parser);
    parser.addOption({"menu-music","Loop a local music track in the native menu with separate saved volume.","file"});
    parser.addOption({"menu-audio","Native preview click/page-turn sounds through the manager and Qt sink."});
    parser.addOption({"menu-audio-policy","Preview source filenames: literal or dequote-missing-leaf.","policy","literal"});
    parser.addOption({"menu-click-sound","Native preview action cue catalog ID.","id","822"});
    parser.addOption({"menu-page-sound","Native preview page-turn cue catalog ID.","id","830"});
    parser.addOption({"native-voices","Route supported DirectSound voices through native PCM/Qt output (default with native commands)."});
    parser.addOption({"legacy-audio","Keep original DirectSound voices instead of native PCM/Qt output."});
    parser.addOption({"live-menu-test","Bounded Qt-driven live menu round trip; write a new JSON report.","file"});
    parser.addOption({"live-menus","Connect native menus to the engine; --native-commands uses native gameplay presentation."});
    parser.addOption({"main-menu","Preview the native main menu without launching the game."});
    parser.addOption({"quick-battle-menu","Preview the native Quick Battle menu without launching the game."});
    parser.addOption({"mini-menu","Preview the Mini Menu: campaign or battle.","mode"});
    parser.addOption({"quick-battle-results","Preview Quick Battle results: continue or spectate.","mode"});
    parser.addOption({"join-multiplayer","Preview Join Multiplayer without networking."});
    parser.addOption({"create-multiplayer","Preview Create Multiplayer without networking."});
    parser.addOption({"preferences","Preview Preferences with local sample settings."});
    parser.addOption({"save-game","Preview Save Game with sample saves."});
    parser.addOption({"load-game","Preview Load Game with sample saves."});
    parser.addOption({"multiplayer-game-selection","Preview multiplayer session selection without discovery."});
    parser.addOption({"multiplayer-lobby","Preview multiplayer lobby: host or join.","mode"});
    parser.addOption({"realm-viewer","Preview installed realm maps with sample campaign availability."});
    parser.addOption({"spell-research","Preview Spell Research with original spell text and sample availability."});
    parser.addOption({"spellbox","Preview Portmanteau with sample inventory and spells."});
    parser.addOption({"grimoire","Preview installed Grimoire chapters and entries."});
    parser.addOption({"character-screen","Preview Character Screen with supplied stats and upgrade costs."});
    parser.addOption({"region-entry","Preview Region Entry with supplied sample region data."});
    parser.addOption({"single-player-battle","Preview Single Player Battle setup without launching a game."});
    parser.addOption({"map-selection","Preview Map Selection with sample entries."});
    parser.addOption({"battle-results","Preview battle results: victory or defeat.","mode"});
    parser.addOption({"menu-assets","Installation root for main-menu assets.","directory"});
    parser.addOption({"menu-command-line","Show CommandLine Battle in the menu preview."});
    parser.addOption({"native-battle","Launch a pure-native playable battle without Wine: realm, standard, power, veterancy, or roster.","mode"});
    parser.addOption({"native-replay","Play back a saved MNMREP01 battle replay (.mnr) without Wine.","file"});
    parser.addOption({"battle-realm","Installed realm/section for pure-native battle (e.g. Celtic/Forest/CFsec01).","realm"});
    parser.addOption({"battle-species","Summon species CSV for --battle-realm (all or IDs like 1,5,19,21).","species"});
    parser.addOption({"no-battle-audio","Disable native WAV sound effects in --native-battle."});
    parser.addOption({"battle-assets","Installed game assets root for --native-battle.","directory"});
    parser.addOption({"battle-seed","Random seed for --native-battle.","seed","17"});
    parser.addOption({"battle-save","Saved .mnw checkpoint to resume in --native-battle.","file"});
    parser.addOption({"battle-commander","Enable multi-unit commander controls in --native-battle."});
    parser.addOption({"native-battle-report","Run bounded pure-native verification/benchmark and write JSON.","file"});
    parser.addOption({"native-battle-ticks","Tick count for --native-battle-report.","ticks","120"});
    parser.addOption({"native-campaign","Launch the pure-native campaign shell (Main Menu -> Realm Viewer -> Battle -> Results) without Wine."});
    parser.addOption({"campaign-saves","Directory for pure-native campaign JSON saves.","directory"});
    parser.addOption({"software-rendering","Use Mesa software rendering for this shell and its Wine child."});
    parser.addOption({"renderer","Presentation backend: opengl or native.","backend","opengl"});
    parser.addOption({"fullscreen","Start the OpenGL viewport fullscreen; F9 toggles."});
    parser.addOption({"scaling","Display scaling: sharp, smooth or integer; preserves game resolution.","mode","sharp"});
    parser.addOption({"independent-world","Render owned native snapshots independently; requires --resident-world."});
    parser.addOption({"native-only","Require the owned native-only launcher; reject original presentation/menu fallback."});
    parser.addOption({"resident-world","Use resident GPU World delivery with public native menus and command presentation; requires --live-menus --native-commands."});
    parser.addOption({"native-commands","Native command presentation (default for ordinary OpenGL game launches); implies capture-locks. MNM_RENDER_CONTINUOUS=0 selects the bounded diagnostic sample."});
    parser.addOption({"frame-readback","Present original-renderer frames captured from game-owned buffers; implies capture-locks."});
    parser.addOption({"capture-locks","Capture bounded game-owned locks; disables observer readback."});
    parser.addOption({"no-readback","Diagnostic: log game calls without extra surface locks or Qt frames."});
    parser.addOption({"skip-movies","Disable movies only in the disposable OpenGL installation."});
    parser.addOption({"capture-history","Record a bounded indexed/RGB surface history; implies draw capture."});
    parser.addOption({"capture-draws","Record bounded drawing evidence when the game is launched."});
    parser.addOption({"opengl-test","Test OpenGL texture presentation with known pixels."});
    parser.addOption({"commands","Replay a bounded surface-command file without launching the game.","file"});
    parser.addOption({"command-checks","Verify native/RGBA CHECK records during replay (diagnostic readback)."});
    parser.addOption({"surface-demo","Show native renderer surfaces and palette cycling without launching the game."});
    parser.addOption({"surface-test","Test persistent native surfaces through Qt presentation."});
    parser.addOption({"stream-test","Verify a bridge stream through the OpenGL viewport.","file"});
    parser.addOption({"repo","Repository directory.","directory",QDir::currentPath()});
    parser.addOption({"smoke-test","Open the shell briefly without launching the game."});
    parser.addOption({"embedding-test","Test an external fixture window; does not run the game."});
    parser.addOption({"performance","Browse captured performance incidents without starting the game."});
    parser.addOption({"fixture-window","Internal external-window fixture."});parser.process(app);
    if(parser.isSet("performance")){PerformanceWindow window(PerformanceStore::defaultPath(QDir(parser.value("repo")).absolutePath()));window.show();return app.exec();}
    const bool nativeOnly=parser.isSet("native-only");
    if(nativeOnly || qEnvironmentVariableIsSet("MNM_NATIVE_ONLY")){
        if(!nativeOnly || qEnvironmentVariable("MNM_NATIVE_ONLY")!="1" || !qEnvironmentVariableIsSet("MNM_NATIVE_OUTPUT_OWNER") ||
           !parser.isSet("live-menus") || !parser.isSet("native-commands") || !parser.isSet("resident-world") || parser.value("renderer")!="opengl" ||
           parser.isSet("frame-readback") || parser.isSet("capture-locks") || parser.isSet("capture-draws") || parser.isSet("capture-history") ||
           parser.isSet("no-readback") || parser.isSet("legacy-media") || parser.isSet("embedding-test") || parser.isSet("fixture-window") ||
           parser.isSet("commands") || parser.isSet("smoke-test")){
            std::fputs("Native-only rendering requires tools/run-native-owned.py --native-only and owned continuous rendering.\n",stderr);return 2;
        }
    }
    if(nativeOnly){
        const QStringList allowed{"native-only","repo","renderer","live-menus","native-commands","resident-world",
            "skip-movies","legacy-audio","native-voices","native-media","native-music","no-native-music",
            "software-rendering","independent-world","live-menu-test","music-assets"};
        for(const auto& name:parser.optionNames())if(!allowed.contains(name)){
            std::fprintf(stderr,"Native-only mode excludes --%s\n",qPrintable(name));return 2;
        }
    }
    PresentationOptions presentation;
    const auto scaling=parser.value("scaling");
    if(scaling=="smooth")presentation.scaling=GlViewport::Scaling::Smooth;
    else if(scaling=="integer")presentation.scaling=GlViewport::Scaling::Integer;
    else if(scaling!="sharp"){std::fputs("--scaling must be sharp, smooth or integer\n",stderr);return 2;}
    presentation.fullscreen=parser.isSet("fullscreen");
    const bool displayOptions=parser.isSet("fullscreen") || parser.isSet("scaling");
    if(displayOptions && (parser.isSet("audio-catalog") || parser.isSet("media") || parser.isSet("media-server-test") ||
        parser.isSet("live-menus") || parser.isSet("embedding-test") || parser.isSet("fixture-window") ||
        parser.isSet("opengl-test") || parser.isSet("stream-test") || parser.isSet("surface-test") || parser.value("renderer")!="opengl")){
        std::fputs("Fullscreen/scaling options require the OpenGL shell, --commands or --surface-demo.\n",stderr);return 2;
    }
    if(parser.isSet("audio-catalog"))return runAudio(app,parser);
    if(parser.isSet("audio-preflight") || parser.isSet("audio-path-policy") || parser.isSet("audio-map") || parser.isSet("audio-sound") || parser.isSet("audio-report"))parser.showHelp(2);
    if(parser.isSet("media") || parser.isSet("media-server-test"))return runMedia(app,parser);
    if(parser.isSet("media-test") || parser.isSet("media-probe"))parser.showHelp(2);
    if(parser.isSet("native-campaign")){
        if(parser.isSet("native-battle") || parser.isSet("native-replay") || parser.isSet("battle-realm") ||
           parser.isSet("battle-seed") || parser.isSet("battle-save") || parser.isSet("battle-species") ||
           parser.isSet("native-battle-report") || parser.isSet("native-battle-ticks"))
            parser.showHelp(2);
        const QString assets=parser.isSet("battle-assets")
            ? parser.value("battle-assets")
            : QDir(parser.value("repo")).filePath("working/game-nocd");
        const QString saves=parser.isSet("campaign-saves")
            ? parser.value("campaign-saves")
            : QDir(parser.value("repo")).filePath("working/pure-native-saves");
        return runPureNativeCampaign(
            app, assets, saves, !parser.isSet("no-battle-audio"),
            presentation.fullscreen, presentation.scaling, parser.isSet("smoke-test"));
    }
    if(parser.isSet("campaign-saves"))parser.showHelp(2);
    if(parser.isSet("native-replay")){
        if(parser.isSet("native-battle") || parser.isSet("battle-realm") || parser.isSet("battle-seed") ||
           parser.isSet("battle-save") || parser.isSet("battle-species") || parser.isSet("native-battle-report") ||
           parser.isSet("native-battle-ticks"))
            parser.showHelp(2);
        const QString assets=parser.isSet("battle-assets")
            ? parser.value("battle-assets")
            : QDir(parser.value("repo")).filePath("working/game-nocd");
        return runPureNativeReplay(
            app, parser.value("native-replay"), assets, presentation.fullscreen,
            presentation.scaling, parser.isSet("smoke-test"), !parser.isSet("no-battle-audio"));
    }
    if(parser.isSet("native-battle") || parser.isSet("battle-realm")){
        bool seedOk=false;
        const auto seed=parser.value("battle-seed").toUInt(&seedOk);
        if(!seedOk){std::fputs("--battle-seed must be an unsigned 32-bit integer\n",stderr);return 2;}
        bool ticksOk=false;
        const auto bTicks=parser.value("native-battle-ticks").toUInt(&ticksOk);
        if(!ticksOk || bTicks==0){std::fputs("--native-battle-ticks must be a positive integer\n",stderr);return 2;}
        const QString assets=parser.isSet("battle-assets")
            ? parser.value("battle-assets")
            : QDir(parser.value("repo")).filePath("working/game-nocd");
        const QString modeArg=parser.isSet("native-battle")
            ? parser.value("native-battle")
            : QStringLiteral("realm");
        return runPureNativeBattle(
            app, modeArg, assets, seed,
            parser.isSet("battle-save") ? parser.value("battle-save") : QString{},
            parser.isSet("battle-commander"), presentation.fullscreen, presentation.scaling,
            parser.isSet("native-battle-report") ? parser.value("native-battle-report") : QString{},
            bTicks, parser.isSet("smoke-test"),
            parser.isSet("battle-realm") ? parser.value("battle-realm") : QString{},
            parser.isSet("battle-species") ? parser.value("battle-species") : QString{},
            !parser.isSet("no-battle-audio"));
    }
    if(parser.isSet("battle-assets") || parser.isSet("battle-seed") || parser.isSet("battle-save") ||
       parser.isSet("battle-commander") || parser.isSet("battle-species") || parser.isSet("no-battle-audio") ||
       parser.isSet("native-battle-report") || parser.isSet("native-battle-ticks"))
        parser.showHelp(2);
    if(parser.isSet("live-menu-test")&&(!parser.isSet("live-menus")||parser.isSet("smoke-test")||QFileInfo::exists(parser.value("live-menu-test"))))parser.showHelp(2);
    const bool menuPreview=parser.isSet("main-menu") || parser.isSet("quick-battle-menu") || parser.isSet("mini-menu") || parser.isSet("battle-results") || parser.isSet("quick-battle-results") || parser.isSet("map-selection") || parser.isSet("load-game") || parser.isSet("save-game") || parser.isSet("preferences") || parser.isSet("join-multiplayer") || parser.isSet("create-multiplayer") || parser.isSet("multiplayer-game-selection") || parser.isSet("single-player-battle") || parser.isSet("multiplayer-lobby") || parser.isSet("region-entry") || parser.isSet("character-screen") || parser.isSet("grimoire") || parser.isSet("spellbox") || parser.isSet("spell-research") || parser.isSet("realm-viewer");
    if(displayOptions && menuPreview){std::fputs("Fullscreen/scaling options apply to the OpenGL viewport.\n",stderr);return 2;}
    if((parser.isSet("menu-assets") || parser.isSet("menu-command-line")) && !menuPreview)parser.showHelp(2);
    if((parser.isSet("menu-audio") || parser.isSet("menu-music")) && !menuPreview)parser.showHelp(2);
    if((parser.isSet("menu-audio-policy") || parser.isSet("menu-click-sound") || parser.isSet("menu-page-sound")) && !parser.isSet("menu-audio"))parser.showHelp(2);
    if(int(parser.isSet("main-menu"))+int(parser.isSet("quick-battle-menu"))+int(parser.isSet("mini-menu"))+int(parser.isSet("battle-results"))+int(parser.isSet("quick-battle-results"))+int(parser.isSet("map-selection"))+int(parser.isSet("load-game"))+int(parser.isSet("save-game"))+int(parser.isSet("preferences"))+int(parser.isSet("join-multiplayer"))+int(parser.isSet("create-multiplayer"))+int(parser.isSet("multiplayer-game-selection"))+int(parser.isSet("single-player-battle"))+int(parser.isSet("multiplayer-lobby"))+int(parser.isSet("region-entry"))+int(parser.isSet("character-screen"))+int(parser.isSet("grimoire"))+int(parser.isSet("spellbox"))+int(parser.isSet("spell-research"))+int(parser.isSet("realm-viewer"))>1)parser.showHelp(2);
    if(parser.isSet("multiplayer-lobby") && parser.value("multiplayer-lobby")!="host" && parser.value("multiplayer-lobby")!="join")parser.showHelp(2);
    if(parser.isSet("mini-menu") && parser.value("mini-menu")!="campaign" && parser.value("mini-menu")!="battle")parser.showHelp(2);
    if(parser.isSet("battle-results") && parser.value("battle-results")!="victory" && parser.value("battle-results")!="defeat")parser.showHelp(2);
    if(parser.isSet("quick-battle-results") && parser.value("quick-battle-results")!="continue" && parser.value("quick-battle-results")!="spectate")parser.showHelp(2);
    if(parser.isSet("live-menus")&&(menuPreview||parser.isSet("embedding-test")||parser.isSet("capture-draws")||parser.isSet("capture-history")||parser.isSet("no-readback")||parser.isSet("capture-locks")))parser.showHelp(2);
    if(menuPreview){
        MenuPreview preview;
        const auto root=parser.isSet("menu-assets")?parser.value("menu-assets"):QDir(parser.value("repo")).filePath("working/game-nocd");
        QString error;
        if(!preview.loadAssets(root,parser.isSet("quick-battle-menu"),&error)){
            std::fprintf(stderr,"Menu assets failed: %s\n",qPrintable(error));return 9;
        }
        std::unique_ptr<QSettings> audioSettings;
        std::unique_ptr<MenuAudioController> menuAudio;
        std::unique_ptr<MenuMusicController> menuMusic;
        if(parser.isSet("menu-audio") || parser.isSet("menu-music"))
            audioSettings=std::make_unique<QSettings>(QSettings::IniFormat,QSettings::UserScope,"MagicAndMayhemMod","QtShell");
        if(parser.isSet("menu-audio")){
            const auto policy=parser.value("menu-audio-policy");
            if(policy!="literal" && policy!="dequote-missing-leaf")parser.showHelp(2);
            bool clickOk=false,pageOk=false;
            const int click=parser.value("menu-click-sound").toInt(&clickOk),page=parser.value("menu-page-sound").toInt(&pageOk);
            if(!clickOk || !pageOk || click<=0 || page<=0)parser.showHelp(2);
            menuAudio=std::make_unique<MenuAudioController>(makeQtSessionOutput(),MenuAudioCues{click,page},nullptr,audioSettings.get());
            menuAudio->attach(preview);
            menuAudio->failed=[](const QString& message){std::fprintf(stderr,"Menu audio: %s\n",qPrintable(message));};
            if(!menuAudio->start(QDir(root).filePath("Sounds"),policy=="literal"?mnm::reconstruction::audio::NativeSourcePathPolicy::literal:mnm::reconstruction::audio::NativeSourcePathPolicy::dequoteMissingLeaf)){
                std::fprintf(stderr,"Menu audio startup failed: %s\n",qPrintable(menuAudio->lastError()));
                if(!menuAudio->canRecover())return 4;
            }
        }
        if(parser.isSet("menu-music")){
            menuMusic=std::make_unique<MenuMusicController>(makeQtMenuMusicOutput(),audioSettings.get());
            menuMusic->failed=[](const QString& message){std::fprintf(stderr,"Menu music: %s\n",qPrintable(message));};
            menuMusic->attach(preview);menuMusic->start(parser.value("menu-music"));
        }
        if(parser.isSet("mini-menu") && !preview.openMiniMenu(root,parser.value("mini-menu")=="campaign"?MiniMenuWidget::Mode::Campaign:MiniMenuWidget::Mode::Battle,&error)){
            std::fprintf(stderr,"Mini Menu assets failed: %s\n",qPrintable(error));return 9;
        }
        if(parser.isSet("battle-results") && !preview.openBattleResults(root,parser.value("battle-results")=="victory"?BattleResultWidget::Outcome::Victory:BattleResultWidget::Outcome::Defeat,&error)){
            std::fprintf(stderr,"Battle result assets failed: %s\n",qPrintable(error));return 9;
        }
        if(parser.isSet("quick-battle-results") && !preview.openQuickBattleResults(root,parser.value("quick-battle-results")=="spectate"?QuickBattleResultWidget::PrimaryAction::Spectate:QuickBattleResultWidget::PrimaryAction::Continue,&error)){
            std::fprintf(stderr,"Quick Battle result assets failed: %s\n",qPrintable(error));return 9;
        }
        if(parser.isSet("map-selection") && !preview.openMapSelection(root,&error)){
            std::fprintf(stderr,"Map Selection assets failed: %s\n",qPrintable(error));return 9;
        }
        if(parser.isSet("load-game") && !preview.openLoadGame(root,&error)){
            std::fprintf(stderr,"Load Game assets failed: %s\n",qPrintable(error));return 9;
        }
        if(parser.isSet("save-game") && !preview.openSaveGame(root,&error)){
            std::fprintf(stderr,"Save Game assets failed: %s\n",qPrintable(error));return 9;
        }
        if(parser.isSet("preferences") && !preview.openPreferences(root,&error)){
            std::fprintf(stderr,"Preferences assets failed: %s\n",qPrintable(error));return 9;
        }
        if((parser.isSet("join-multiplayer") || parser.isSet("create-multiplayer")) && !preview.openMultiplayer(root,parser.isSet("join-multiplayer")?MultiplayerSetupWidget::Mode::Join:MultiplayerSetupWidget::Mode::Create,&error)){
            std::fprintf(stderr,"Multiplayer assets failed: %s\n",qPrintable(error));return 9;
        }
        if(parser.isSet("multiplayer-game-selection") && !preview.openMultiplayerGameSelection(root,&error)){
            std::fprintf(stderr,"Session selection assets failed: %s\n",qPrintable(error));return 9;
        }
        if(parser.isSet("single-player-battle") && !preview.openSinglePlayerBattle(root,&error)){
            std::fprintf(stderr,"Single Player assets failed: %s\n",qPrintable(error));return 9;
        }
        if(parser.isSet("multiplayer-lobby") && !preview.openMultiplayerLobby(root,parser.value("multiplayer-lobby")=="host"?MultiplayerLobbyWidget::Mode::Host:MultiplayerLobbyWidget::Mode::Join,&error)){
            std::fprintf(stderr,"Multiplayer lobby assets failed: %s\n",qPrintable(error));return 9;
        }
        if(parser.isSet("region-entry") && !preview.openRegionEntry(root,&error)){
            std::fprintf(stderr,"Region Entry assets failed: %s\n",qPrintable(error));return 9;
        }
        if(parser.isSet("character-screen") && !preview.openCharacterScreen(root,&error)){
            std::fprintf(stderr,"Character Screen assets failed: %s\n",qPrintable(error));return 9;
        }
        if(parser.isSet("realm-viewer") && !preview.openRealmViewer(root,&error)){
            std::fprintf(stderr,"Realm Viewer assets failed: %s\n",qPrintable(error));return 9;
        }
        if(parser.isSet("spell-research") && !preview.openSpellResearch(root,&error)){
            std::fprintf(stderr,"Spell Research assets failed: %s\n",qPrintable(error));return 9;
        }
        if(parser.isSet("spellbox") && !preview.openSpellbox(root,&error)){
            std::fprintf(stderr,"Spellbox assets failed: %s\n",qPrintable(error));return 9;
        }
        if(parser.isSet("grimoire") && !preview.openGrimoire(root,&error)){
            std::fprintf(stderr,"Grimoire assets failed: %s\n",qPrintable(error));return 9;
        }
        preview.findChild<MainMenuWidget*>()->setCommandLineBattleVisible(parser.isSet("menu-command-line"));
        preview.show();
        if(parser.isSet("smoke-test"))QTimer::singleShot(100,&app,&QCoreApplication::quit);
        return app.exec();
    }
    if(parser.isSet("fixture-window")){
        QWidget fixture;fixture.setWindowTitle("MagicMayhem");fixture.resize(800,600);
        auto* layout=new QVBoxLayout(&fixture);layout->addWidget(new QLabel("External viewport fixture",&fixture));fixture.show();
        QTimer::singleShot(10000,&app,&QCoreApplication::quit);return app.exec();
    }
    if(parser.isSet("commands"))return runCommandReplay(parser.value("commands"),parser.isSet("smoke-test"),parser.isSet("command-checks"),presentation);
    if(parser.isSet("opengl-test") || parser.isSet("stream-test") || parser.isSet("surface-test") || parser.isSet("surface-demo")){
        FrameStream stream;QImage image;
        std::unique_ptr<mnm::render::GlBlitter> renderer;mnm::render::SurfaceId surface=0;
        if(parser.isSet("surface-test") || parser.isSet("surface-demo")){
            try {
                renderer=std::make_unique<mnm::render::GlBlitter>();
                const mnm::render::PixelFormat format{8,{}};
                surface=renderer->create({4,2,{3,3,3,3,3,3,3,3}},format);
                const auto sprite=renderer->create({2,1,{1,1}},format);
                renderer->update(surface,0,0,{2,1,{0,0}});renderer->update(surface,0,1,{2,1,{2,2}});
                renderer->copy(sprite,surface,{0,0,2,1},2,0);renderer->destroy(sprite);
                renderer->setPalette(surface,0,{{255,255,0},{0,255,0},{0,0,255},{255,255,255}});
                renderer->setPalette(surface,0,{{255,0,0}});image=renderer->present(surface);
            }catch(const std::exception& error){std::fprintf(stderr,"Renderer failed: %s\n",error.what());return 8;}
        }else if(parser.isSet("stream-test")){
            if(!stream.open(parser.value("stream-test")))return 4;
            image=stream.nextFrame();if(image.isNull())return 5;
        }else{
            image=QImage(4,2,QImage::Format_RGBA8888);
            for(int y=0;y<2;++y)for(int x=0;x<4;++x)
                image.setPixelColor(x,y,y?(x<2?Qt::blue:Qt::white):(x<2?Qt::red:Qt::green));
        }
        GlViewport viewport;viewport.resize(640,480);viewport.setFrame(image);
        ViewportPresentation display(viewport,viewport,presentation);display.show();
        QTimer paletteTimer;
        if(parser.isSet("surface-demo")){
            viewport.setWindowTitle("Magic & Mayhem — native surface palette demo");
            bool yellow=false;
            QObject::connect(&paletteTimer,&QTimer::timeout,&app,[&]{
                try {yellow=!yellow;renderer->setPalette(surface,0,{{255,std::uint8_t(yellow?255:0),0}});
                    viewport.setFrame(renderer->present(surface));}
                catch(const std::exception& error){std::fprintf(stderr,"Renderer failed: %s\n",error.what());app.exit(8);}
            });paletteTimer.start(500);return app.exec();
        }
        QTimer::singleShot(500,&app,[&]{
            if(!viewport.ready()){std::fprintf(stderr,"OpenGL failed: %s\n",qPrintable(viewport.error()));app.exit(6);return;}
            auto actual=viewport.grabFramebuffer();
            bool ok=true;
            const double scale=qMin(double(actual.width())/image.width(),double(actual.height())/image.height());
            const int width=qRound(image.width()*scale),height=qRound(image.height()*scale);
            const int left=(actual.width()-width)/2,top=(actual.height()-height+1)/2;
            const int columns=qMin(image.width(),32),rows=qMin(image.height(),32);
            for(int y=0;y<rows;++y)for(int x=0;x<columns;++x){
                const int sx=int((x+0.5)*image.width()/columns),sy=int((y+0.5)*image.height()/rows);
                const int dx=left+int((sx+0.5)*width/image.width()),dy=top+int((sy+0.5)*height/image.height());
                const int expectedX=qMin(image.width()-1,int((dx-left+0.5)*image.width()/width));
                const int expectedY=qMin(image.height()-1,int((dy-top+0.5)*image.height()/height));
                if(actual.pixelColor(dx,dy)!=image.pixelColor(expectedX,expectedY))ok=false;
            }
            if(top>1 && actual.pixelColor(actual.width()/2,top/2)!=QColor(Qt::black))ok=false;
            if(left>1 && actual.pixelColor(left/2,actual.height()/2)!=QColor(Qt::black))ok=false;
            app.exit(ok?0:7);
        });return app.exec();
    }
    if(parser.isSet("native-voices")&&parser.isSet("legacy-audio")){
        std::fputs("--native-voices and --legacy-audio select different audio backends.\n",stderr);return 2;
    }
    const auto renderer=parser.isSet("live-menus")&&!parser.isSet("native-commands")?QString("native"):parser.value("renderer");
    if(renderer!="opengl" && renderer!="native")parser.showHelp(2);
    if((parser.isSet("capture-draws") || parser.isSet("capture-history") || parser.isSet("skip-movies") || parser.isSet("no-readback") || parser.isSet("capture-locks") || parser.isSet("native-commands") || parser.isSet("frame-readback") || parser.isSet("native-media") || parser.isSet("native-voices")) && renderer!="opengl")parser.showHelp(2);
    if(parser.isSet("frame-readback") && parser.isSet("native-commands")){
        std::fputs("--frame-readback and --native-commands select different rendering paths.\n",stderr);return 2;
    }
    // Explicit capture/readback diagnostics retain their existing launch policy.
    const bool captureDiagnostic=parser.isSet("capture-draws") || parser.isSet("capture-history") || parser.isSet("capture-locks") || parser.isSet("no-readback");
    const bool nativeCommands=parser.isSet("native-commands") || (renderer=="opengl" && !parser.isSet("embedding-test") && !parser.isSet("frame-readback") && !captureDiagnostic);
    const bool nativeVoices=!parser.isSet("legacy-audio")&&(nativeCommands||parser.isSet("native-voices"));
    if((parser.isSet("native-media")&&parser.isSet("legacy-media")) || (parser.isSet("native-music")&&parser.isSet("no-native-music")))parser.showHelp(2);
    const bool nativeSession=parser.isSet("live-menus")&&nativeCommands;
    const bool nativeMedia=!parser.isSet("legacy-media")&&(parser.isSet("native-media")||nativeSession);
    const bool nativeMusic=!parser.isSet("no-native-music")&&(parser.isSet("native-music")||(nativeSession&&nativeVoices));
    if(parser.isSet("music-assets")&&!nativeMusic)parser.showHelp(2);
    if(parser.isSet("native-music")&&(!parser.isSet("live-menus")||!nativeCommands||!nativeVoices))parser.showHelp(2);
    if(parser.isSet("resident-world")){
        if(!parser.isSet("live-menus") || !nativeCommands || qEnvironmentVariable("MNM_RENDER_CONTINUOUS")=="0" || qEnvironmentVariable("MNM_NATIVE_DRAW")=="0")parser.showHelp(2);
        qputenv("MNM_PUBLIC_RESIDENT_WORLD","1");
    }
    if(parser.isSet("independent-world")){
        if(!parser.isSet("resident-world") || qEnvironmentVariableIsSet("MNM_SCENE_PRODUCTION_PROBE"))parser.showHelp(2);
        qputenv("MNM_WORLD_SNAPSHOT","1");
    }
    const bool captureLocks=parser.isSet("capture-locks") || nativeCommands || parser.isSet("frame-readback");
    Shell shell(QDir(parser.value("repo")).absolutePath(),renderer=="opengl" && !parser.isSet("embedding-test"),parser.isSet("capture-draws") || parser.isSet("capture-history"),parser.isSet("capture-history"),parser.isSet("skip-movies"),parser.isSet("no-readback"),captureLocks,nativeMedia,nativeVoices,parser.isSet("live-menus"),nativeCommands,presentation,nativeMusic);shell.showPresentation();
    if(parser.isSet("music-assets")&&shell.liveMenuSession())shell.liveMenuSession()->musicAssetsRoot=QDir(parser.value("music-assets")).absolutePath();
    if(parser.isSet("live-menu-test")){
        const bool forceNativeOverlays=qEnvironmentVariable("MNM_NATIVE_OVERLAYS")=="1";
        if(qEnvironmentVariable("MNM_CAMPAIGN_RESTART_TEST")=="1"){
            if(!forceNativeOverlays)shell.setNativeOverlaysEnabled(true,false);
            installCampaignRestartTest(app,shell,*shell.liveMenuSession(),parser.value("live-menu-test"),[&shell]{return shell.campaignPresentation();});
        }else if(qEnvironmentVariable("MNM_RESIDENT_RESTART_TEST")=="1"){
            if(!parser.isSet("resident-world"))parser.showHelp(2);
            if(!forceNativeOverlays)shell.setNativeOverlaysEnabled(true,false);
            installResidentRestartTest(app,shell,*shell.liveMenuSession(),parser.value("live-menu-test"),[&shell]{return shell.campaignPresentation();},[&shell]{return shell.residentFailureState();},[&shell]{return shell.armPendingCpuReadFault();});
        }
        else if(qEnvironmentVariableIsSet("MNM_LIVE_MENU_TEST_QT_JOURNEY"))installQuickBattleAppTest(app,shell,*shell.liveMenuSession(),parser.value("live-menu-test"),[&shell]{return shell.campaignPresentation();});
        else if(qEnvironmentVariableIsSet("MNM_CAMPAIGN_SMOKE_TEST")){
            if(!forceNativeOverlays)shell.setNativeOverlaysEnabled(true,false);
            installCampaignSmokeTest(app,shell,*shell.liveMenuSession(),parser.value("live-menu-test"),[&shell]{return shell.campaignPresentation();});
        }
        else{
            const bool legacyDialogueTest=qEnvironmentVariable("MNM_DIALOGUE_SKIP_LIVE_TEST")=="1";
            if(!forceNativeOverlays)shell.setNativeOverlaysEnabled(!legacyDialogueTest,false);
            installLiveMenuTest(app,shell,*shell.liveMenuSession(),parser.value("live-menu-test"));
        }
    }
    if(parser.isSet("smoke-test")){
        std::printf("Native audio policy: %s\n",nativeVoices?"native":"legacy");
        std::printf("Native media policy: %s\n",nativeMedia?"native":"legacy");
        std::printf("Native music policy: %s\n",nativeMusic?"native":"disabled");
        QTimer::singleShot(100,&app,&QCoreApplication::quit);
    }
    if(parser.isSet("embedding-test")){
        if(!shell.host().available())return 2;
        QProcess fixture;fixture.start(QCoreApplication::applicationFilePath(),{"--fixture-window"});
        QTimer timer;QElapsedTimer elapsed;elapsed.start();
        QObject::connect(&timer,&QTimer::timeout,&app,[&]{
            const auto windows=shell.host().desktops({});
            if(windows.size()==1){
                const auto window=windows.front();
                const bool attached=shell.attach(window);
                app.processEvents();
                const bool embedded=shell.host().descendantOf(window,xcb_window_t(shell.winId()));
                shell.detach();app.processEvents();
                const bool detached=shell.host().exists(window) && !shell.host().descendantOf(window,xcb_window_t(shell.winId()));
                fixture.terminate();fixture.waitForFinished(1000);
                app.exit(attached && embedded && detached?0:1);
            }else if(elapsed.elapsed()>8000){fixture.kill();fixture.waitForFinished(1000);app.exit(3);}
        });
        timer.start(100);return app.exec();
    }
    if(qEnvironmentVariable("MNM_AUTO_LAUNCH")=="1" && !parser.isSet("live-menu-test") && !parser.isSet("smoke-test"))
        QTimer::singleShot(0,&shell,[&shell]{shell.launchGame();});
    return app.exec();
}
