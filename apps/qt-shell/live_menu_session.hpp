#pragma once
#include "menu_bridge.hpp"
#include "menu_transition_witness.hpp"
#include "engine_preferences_persistence.hpp"
#include "../../protocols/include/mnm/menu_v4.h"
#include <QProcess>
#include "game_process.hpp"
#include "gameplay_fps_channel.hpp"
#include "creature_hover_channel.hpp"
#include "idle_creatures_channel.hpp"
#include "hud_actions_channel.hpp"
#include "live_minimap_reader.hpp"
#include "order_lines_channel.hpp"
#include "dialogue_card_channel.hpp"
#include "cursor_shape_channel.hpp"
#include <QTimer>
#include <QElapsedTimer>
#include <functional>
#include <memory>
// Process staging, launch and wire protocol remain outside presentation widgets.
class LiveMenuSession final : public QObject {
public:
    explicit LiveMenuSession(QString repository,QObject* parent=nullptr,EnginePreferencesPersistence::Commit preferencesCommit={});
    ~LiveMenuSession() override;
    bool nativeCommandsEnabled=false;
    bool nativeOnlyEnabled=false;
    int launcherExitCode=-1;
    bool nativeVoicesEnabled=false;
    bool nativeMediaEnabled=false;
    bool nativeMusicEnabled=false;
    bool skipMoviesEnabled=false;
    QString musicAssetsRoot;
    std::function<bool(const QString&)> prepareNativeAudio;
    std::function<bool(const QString&)> prepareNativeMedia;
    std::function<bool(const QString&)> prepareNativeMusic;
    std::function<bool(const QString&)> prepareNativePresentation;
    std::function<bool(const QString&)> prepareMenuAssets;
    bool campaignBookEnabled=false; // Experimental V22 static knowledge pages.
    bool campaignSpellboxEnabled=false; // Experimental V21 campaign inventory/caller.
    bool progressedMenusEnabled=false; // Experimental loaded-Realm Region paths.
    bool realmMenusEnabled=false; // Experimental until genuine progressed-caller proof.
    bool characterMenusEnabled=false; // Experimental until genuine progressed-caller proof.
    bool hostLobbyEnabled=true;
    bool sessionMenusEnabled=true;
    bool multiplayerMenusEnabled=true;
    bool grimoireMenusEnabled=true;
    bool storageMenusEnabled=true;
    bool campaignPreferencesEnabled=true;
    bool campaignDefeatEnabled=true;
    bool resultMenusEnabled=true; // Compatibility harnesses may explicitly retain V3.
    bool preferencesMenusEnabled=true;
    bool regionMenusEnabled=true;
    bool regionEnterEnabled=true;
    bool campaignMiniEnabled=true;
    bool campaignQuitEnabled=true;
    bool campaignRestartEnabled=true;
    bool nativeConfirmModalsEnabled=false;
    QString preferencesStorePath; // User-scoped by default; tests isolate it.
    QString winePrefix; // Empty selects the normal menu prefix; tests isolate each run.
    int smokeSeconds=0; // Bounded live validation only; normal sessions have no limit.
    bool start();
    void forceStop(std::function<void(bool,const QString&)> completed);
    void setMediaActive(bool active);
    bool running() const;
    qint64 launcherProcessId() const {return process_.processId();}
    bool normalQuitAccepted();
    void renderingProgress(std::uint64_t cpuRead=0,bool worldImportPending=false); // GUI-thread bounded native-reader progress; never resubmits.
    QString evidenceDirectory() const {return root_;}
    std::optional<GameplayFpsProgress> gameplayProgress() const {return gameplayFps_.progress();}
    std::optional<CreatureHover> creatureHover() const {
        return active_&&inBattle_&&!mediaActive_&&!quitting_?creatureHover_.read():std::nullopt;
    }
    std::optional<DialogueCard> dialogueCard() const {
        return active_&&inBattle_&&!mediaActive_&&!quitting_?dialogueCard_.read():std::nullopt;
    }
    std::optional<CursorShapeState> cursorShape() const {
        return active_&&inBattle_&&!mediaActive_&&!quitting_?cursorShape_.read():std::nullopt;
    }
    std::optional<IdleCreatures> idleCreatures() const {
        return active_&&inBattle_&&!mediaActive_&&!quitting_?idleCreatures_.read():std::nullopt;
    }
    std::optional<HudActionsState> hudActionsState() const {
        return active_&&inBattle_&&!mediaActive_&&!quitting_?hudActions_.read():std::nullopt;
    }
    std::optional<HudActionsState> hudActionsModalState() const {
        return active_&&!mediaActive_&&!quitting_?hudActions_.read():std::nullopt;
    }
    std::optional<mnm::hud::HudMinimapSnapshot> liveMinimap(QSize nativeViewportSize={},std::optional<unsigned> orientationOverride=std::nullopt) {
        return active_&&inBattle_&&!mediaActive_&&!quitting_?liveMinimap_.read(nativeViewportSize,orientationOverride):std::nullopt;
    }
    HudActionsChannel& hudActions() { return hudActions_; }
    bool hudActionsAvailable() const { return active_&&inBattle_&&!mediaActive_&&!quitting_; }
    bool hudActionsChannelOpen() const { return active_&&!mediaActive_&&!quitting_; }
    bool orderLinesEnabled() const {return active_&&inBattle_&&!mediaActive_&&!quitting_;}
    bool findNextIdleCreature(){
        return active_&&inBattle_&&!mediaActive_&&!quitting_&&idleCreatures_.findNext();
    }
    bool request(quint32 action,quint32 argument=0,const std::array<int,17>* rules=nullptr);
    bool finishSpells(const std::array<int,63>& assignments);
    bool miniMenusEnabled() const {return campaignMiniEnabled||MNM_MENU_MINI_EXPERIMENTAL!=0;}
    bool requestPreferences(quint32 action,const std::array<int,7>& values,quint32 slider=0);
    bool requestDefeatContinue();
    bool beginOriginalRealmControls(); // Ordinary original Options/confirmation; no wire dispatch.
    bool requestResults(quint32 action);
    bool requestMini(quint32 action);
    bool requestMultiplayer(quint32 action,quint32 transport=0,const QString& gameName={},const QString& userName={});
    bool requestStorage(quint32 action,quint32 row=0,const QString& name={});
    bool requestExit(); // Back from Quick Battle, then original Main Quit.
    void fallback(const QString& reason);
    std::function<void(const MenuBridge::State&)> stateChanged;
    // Bounded test/diagnostic witness; an accepted intent is not an engine ACK.
    std::function<void(quint32,bool,const QString&,const MenuBridge::State&)> miniRequestObserved;
    std::function<void(quint32,bool,const QString&,const MenuBridge::State&)> requestObserved;
    std::function<void(quint32,bool,const QString&,const MenuBridge::State&)> storageRequestObserved;
    struct TransitionDiagnostic {
        quint32 request=0,action=0,target=0,flags=0,generation=0,screen=0,ready=0,ack=0,status=0,sequence=0,handoff=0;
        qint64 requestAgeMs=0,stateAgeMs=0;
    };
    // Terminal host observation for bounded scenarios, before fallback clears state.
    std::function<void(const TransitionDiagnostic&)> transitionFailureObserved;
    std::function<void(const QString&)> output;
    std::function<void(const QString&)> failed;
    std::function<void()> finished;
    std::function<void()> launched;
    std::function<void(quint32)> battleStarted;
    std::function<void()> originalViewportRequested;
private:
    friend struct LiveMenuSessionTestAccess; // Synthetic wire/lifecycle validation without a game process.
    void saveAcceptedPreferences();
    void publishPreferences();
    void recoverStoppedSaves(std::function<void(bool,const QString&)> completed);
    void poll();
    void retireBridge();
    void menuWitness(quint32 event,const MenuBridge::State* observed=nullptr,quint32 action=UINT32_MAX,quint32 request=UINT32_MAX);
    MenuTransitionWitness menuTimeline_;
    void submitResults();
    bool sameResults(const MenuBridge::State& state) const;
    bool restoreMiniStorage(const MenuBridge::State& state);
    bool restoreCampaignPreferences(const MenuBridge::State& state);
    bool deferMenuRequest(std::function<bool()> retry);
    QString repo_,root_,channel_;
    GameplayFpsChannel gameplayFps_;
    CreatureHoverChannel creatureHover_;
    IdleCreaturesChannel idleCreatures_;
    HudActionsChannel hudActions_;
    OrderLinesChannel orderLines_;
    DialogueCardChannel dialogueCard_;
    CursorShapeChannel cursorShape_;
    LiveMinimapReader liveMinimap_;
    EnginePreferencesPersistence preferencesStore_;
    bool preferencesToSave_=false;
    std::array<int,7> acceptedPreferences_{};
    GameProcess process_;
    QProcess saveRecovery_;
    QTimer saveRecoveryTimeout_;
    std::function<void(bool,const QString&)> saveRecoveryCompleted_;
    QTimer timer_;
    QElapsedTimer clock_;
    QByteArray preparation_;
    std::unique_ptr<MenuBridge> bridge_;
    MenuBridge::State state_;
    bool preparing_=false,active_=false,pending_=false,transition_=false,bypass_=false,exitRequested_=false,quitting_=false,inBattle_=false;
    bool normalQuitAccepted_=false;
    qint64 lastState_=0,requestedAt_=0;
    qint64 miniDrainUntil_=0;
    std::uint64_t cpuRead_=0;
    qint64 cpuReadStarted_=0,cpuReadGrace_=0;
    bool cpuReadWaiting(qint64 now) const;
    bool mediaActive_=false;
    // One owned intent may wait for a stable seqlock snapshot. Its original
    // generation and all bridge admission checks remain mandatory.
    std::function<bool()> deferredMenuRequest_;
    qint64 deferredMenuRequestAt_=0;
    qint64 mediaStartedAt_=0;
    quint32 sequence_=0,target_=0,action_=0;
    quint32 campaignEnterGeneration_=0,campaignEnterKind_=0,campaignEnterThread_=0,campaignEnterHandoff_=0,campaignEnterRegion_=0;
    quint32 storageOpeningGeneration_=0,preferencesOpeningGeneration_=0;
    // One user intent; wire IDs remain strictly increasing and once-only.
    quint32 resultsAction_=0,resultsThread_=0,resultsDepth_=0;
    qint64 resultsRequestedAt_=0;
};
