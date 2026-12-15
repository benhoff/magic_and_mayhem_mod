#pragma once
#include "live_command_session.hpp"
#include "resident_world_session.hpp"
#include "render_deadline_probe.hpp"
#include "native_frame_trace.hpp"
#include "performance_recorder.hpp"
#include "native_worker_status_gate.hpp"
#include "surface_loss_probe.hpp"
#include "order_lines_frame.hpp"
#include <QThread>
#include "acceptance_capture.hpp"
#include <QOffscreenSurface>
#include <mutex>
#include <atomic>
#include <condition_variable>
// GUI facade. Only immutable completed frames and copied reports cross threads.
class NativeRenderWorker final:private QThread {
public:
    PerformanceRecorder* performance() const{return performance_.get();}
    NativeRenderWorker(GlViewport&,const QString& worldPath,const QString& game,const QString& reportPath,const QString& orderLinesPath={});
    ~NativeRenderWorker() override;
    bool create(const QString&,quint32,quint32,int);
    bool poll(bool normalQuitAccepted,bool drawAllowed,bool paused=false);
    bool requestStop();
    bool requestGraphicsRecovery();
    bool finishProducer(bool normalQuitAccepted=false);
    void abort();
    LiveCommandSession::State state() const{return status_.state;}
    bool ended() const{return state()==LiveCommandSession::State::Ended;}
    std::uint64_t pendingCpuRead() const{return pendingCpuRead_.load(std::memory_order_acquire);}
    bool pendingWorldImport() const{return pendingWorldImport_.load(std::memory_order_acquire);}
    unsigned recoveries() const{return status_.recoveries;}
    QString error() const{return status_.error;}
    const mnm::render::CommandResult* result() const{return status_.hasResult?&status_.result:nullptr;}
    QJsonObject report() const{return status_.report;}
    std::shared_ptr<HostPickCoordinator> hostPick() const{return world_?world_->hostPick():nullptr;}
    void setNativeViewport(std::optional<QSize> size);
    void setOverlayCaptureNeeded(bool needed){overlayCaptureNeeded_.store(needed,std::memory_order_release);}
    std::function<void()> framePresented;
    // GUI callback, delivered atomically with the picked-up image/identity.
    std::function<void(OrderLinesSnapshot)> orderLinesPresented;
    // Immutable after create/first poll; invoked only by the render worker.
    std::function<void(const mnm::render::SurfaceCommand&,const mnm::render::CommandResult&)> cpuReadQueued;
    std::function<void(LiveCommandSession::State)> stateChanged;
private:
    friend struct NativeRenderWorkerTestAccess;
    std::atomic<std::uint64_t> pendingCpuRead_{0};
    std::atomic<bool> pendingWorldImport_{false};
    std::atomic<bool> overlayCaptureNeeded_{false};
    void run() override;
    void join(bool producerExited,bool normalQuitAccepted=false);
    void testSurfaceLoss();
    std::unique_ptr<SurfaceLossProbe> surfaceLossProbe_;
    bool surfaceLossParked_=false,surfaceLossDestroyed_=false,surfaceLossGuiThread_=false,surfaceLossTargetRestored_=false;
    qint64 surfaceLossDestroyBegin_=0,surfaceLossDestroyEnd_=0;
    struct Status {
        LiveCommandSession::State state=LiveCommandSession::State::WaitingFrame;
        unsigned recoveries=0;
        QString error;
        bool hasResult=false;
        mnm::render::CommandResult result;
        QJsonObject report;
    } status_,published_;
    GlViewport& viewport_;
    // Platform surfaces are created/destroyed on the GUI; worker contexts use them.
    QOffscreenSurface surface_;
    QOffscreenSurface worldSurface_;
    QOpenGLContext* share_=nullptr;
    QString reportPath_,orderLinesPath_;
    std::unique_ptr<OrderLinesFrameCapture> orderCapture_;
    OrderLinesSnapshot renderedOrders_,readyOrders_;
    std::unique_ptr<ResidentWorldSession> world_;
    std::unique_ptr<LiveCommandSession> commands_;
    mnm::render::GpuFrame rendered_,readyFrame_;
    mnm::render::GpuFrame renderedOverlay_,readyOverlayFrame_;
    QSize renderedOverlaySize_,readyOverlaySize_;
    mnm::render::GpuFrame nativeWorldFrame_;
    std::uint64_t nativeWorldGeneration_=0;
    bool nativeFullViewportActive_=false;
    std::optional<QSize> desiredNativeViewport_,appliedNativeViewport_;
    std::uint64_t renderedGeneration_=0,renderedNonce_=0;
    std::mutex mutex_;
    std::condition_variable wake_;
    bool frameChanged_=false,started_=false,stop_=false,producerExited_=false,requestStop_=false;
    const bool durableGraphics_=qEnvironmentVariableIntValue("MNM_NATIVE_DEVICE_RECOVERY")==1;
    bool graphicsRecoveryPending_=false;
    QOpenGLContext* recoveryShare_=nullptr;
    unsigned graphicsRecoveries_=0;
    bool normalQuit_=false,drawAllowed_=false,paused_=false;
    bool baselineUiClock_=false;
    const int worldCommandCatchupMode_=qEnvironmentVariableIntValue("MNM_WORLD_COMMAND_CATCHUP");
    const bool worldCommandCatchup_=worldCommandCatchupMode_==1 || worldCommandCatchupMode_==2;
    std::uint64_t worldCommandCatchupTurns_=0,worldCommandCatchupPolls_=0,worldImportImmediateTurns_=0;
    bool statusEveryTurn_=qEnvironmentVariableIntValue("MNM_WORKER_STATUS_CADENCE")!=1 || qEnvironmentVariableIntValue("MNM_WORKER_STATUS_EVERY_TURN")==1;
    std::uint64_t statusBuilds_=0,statusSkipped_=0;
    std::uint64_t uiPublicationRedraws_=0,sealedUiRedraws_=0,inheritedUiRedraws_=0;
    RenderDeadlineProbe deadlineProbe_;
    NativeFrameTrace frameTrace_{qEnvironmentVariableIntValue("MNM_NATIVE_FRAME_TRACE")==1,qEnvironmentVariableIntValue("MNM_NATIVE_HITCH_CAPTURE")==1};
    std::unique_ptr<PerformanceRecorder> performance_;
    std::int64_t performancePreviousPaint_=0;
    std::uint64_t readySerial_=0,readyNonce_=0,readyGeneration_=0,guiSerial_=0,guiGeneration_=0,paintedSerial_=0,paintedGeneration_=0;
    RenderStageTiming worldTiming_,commandTiming_,extraTiming_,exportTiming_,turnTiming_;
    RenderStageTiming activeWorldTiming_,activeCommandTiming_;
    QJsonArray slowTurns_;
    AcceptanceCapture acceptance_{"exports"};
    std::uint64_t exports_=0,skipped_=0,highWater_=0,turns_=0,exportAllocations_=0;
};
