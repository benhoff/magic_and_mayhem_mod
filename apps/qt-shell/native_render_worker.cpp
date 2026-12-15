#include "native_render_worker.hpp"
#include "native_frame_cadence.hpp"
#include "../../renderer/failure_diagnostics.hpp"
#include "gl_viewport.hpp"
#include <QOpenGLContext>
#include <QSaveFile>
#include <QFileInfo>
#include <QDir>
#include <QJsonDocument>
#include <QTimer>
#include <algorithm>
#include <chrono>
#include <vector>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QSysInfo>
NativeRenderWorker::NativeRenderWorker(GlViewport& v,const QString& path,const QString& game,const QString& reportPath,const QString& orderLinesPath):viewport_(v),reportPath_(reportPath),orderLinesPath_(orderLinesPath){
    if(qEnvironmentVariableIsSet("MNM_PERFORMANCE_RECORDING")){
        QFile binary(QCoreApplication::applicationFilePath());QString binaryHash;
        if(binary.open(QIODevice::ReadOnly)){QCryptographicHash hash(QCryptographicHash::Sha256);hash.addData(&binary);binaryHash=QString::fromLatin1(hash.result().toHex());}
        QJsonObject settings;for(const auto* key:{"MNM_ASYNC_WORLD_GPU","MNM_WORLD_IMAGE_REUSE","MNM_WORLD_FIRST_SEAL_BASELINE","MNM_WORLD_COMMAND_CATCHUP","MNM_TERRAIN_LIGHTING","MNM_WORLD_UI_CLOCK_BASELINE","MNM_NATIVE_FRAME_TRACE","MNM_NATIVE_HITCH_CAPTURE","MNM_RESIDENT_STAGE_PROFILE","QT_QPA_PLATFORM","LIBGL_ALWAYS_SOFTWARE","GALLIUM_DRIVER","MNM_RENDER_DRIVER_MODE"})settings[QString::fromLatin1(key)]=qEnvironmentVariable(key);
        settings["initial_viewport_size"]=QString("%1x%2").arg(viewport_.width()).arg(viewport_.height());settings["initial_pixel_ratio"]=viewport_.devicePixelRatioF();
        const QJsonObject metadata{{"recording_enabled",qEnvironmentVariable("MNM_PERFORMANCE_RECORDING")=="1"},{"launch_revision",qEnvironmentVariable("MNM_PERFORMANCE_LAUNCH_REVISION")},{"launch_dirty",qEnvironmentVariable("MNM_PERFORMANCE_LAUNCH_DIRTY")},{"host_binary_sha256",binaryHash},
            {"machine",QSysInfo::machineUniqueId().toHex().constData()},{"architecture",QSysInfo::currentCpuArchitecture()},{"kernel",QSysInfo::kernelVersion()},{"renderer",QString("Pending first renderer status")},
            {"settings",settings},{"capture_policy","performance-incidents-v1"},{"session_directory",QFileInfo(reportPath).absolutePath()},{"scenario",qEnvironmentVariable("MNM_PERFORMANCE_SCENARIO")}};
        performance_=std::make_unique<PerformanceRecorder>(qEnvironmentVariable("MNM_PERFORMANCE_DATABASE"),metadata);
    }
    baselineUiClock_=qEnvironmentVariableIntValue("MNM_WORLD_UI_CLOCK_BASELINE")==1;
    if(durableGraphics_)viewport_.recoverGraphics=[this]{return requestGraphicsRecovery();};
    NativeRenderTarget target{[this]{return started_ && (share_!=nullptr || mnm::render::GlBlitter::isolatedRecoveryEnabled());},[this]{return share_;},
        [this](auto frame){
            // Capture identity with the completed image. The command owner can
            // import another World while this image waits for a GUI lease.
            renderedGeneration_=frame.valid()&&commands_?commands_->presentationGeneration():0;
            renderedNonce_=renderedGeneration_&&world_?world_->nonce():0;
            const bool useNativeWorld=nativeFullViewportActive_ && nativeWorldFrame_.valid() &&
                renderedGeneration_!=0 && renderedGeneration_==nativeWorldGeneration_;
            if(useNativeWorld){
                renderedOverlaySize_=frame.size();
                if(overlayCaptureNeeded_.load(std::memory_order_acquire)){
                    renderedOverlay_=std::move(frame);
                }else{
                    renderedOverlay_={};
                }
                frame=nativeWorldFrame_;
            }else{
                renderedOverlay_={};
                renderedOverlaySize_={};
            }
            if(renderedGeneration_&&renderedNonce_&&!orderCapture_&&!orderLinesPath_.isEmpty())orderCapture_=std::make_unique<OrderLinesFrameCapture>(orderLinesPath_);
            const QSize orderCanvas=(useNativeWorld && renderedOverlaySize_.isValid())?renderedOverlaySize_:frame.size();
            renderedOrders_=orderCapture_?orderCapture_->capture(renderedGeneration_,renderedNonce_,orderCanvas):OrderLinesSnapshot{};
            rendered_=std::move(frame);frameChanged_=rendered_.valid();
        },[]{return QString();},&surface_,&worldSurface_};
    world_=std::make_unique<ResidentWorldSession>(target,path,game,true);
    world_->worldImportPending=[this](bool pending){pendingWorldImport_.store(pending,std::memory_order_release);};
    world_->recordWorldProcessing(performance_&&performance_->enabled());
    commands_=std::make_unique<LiveCommandSession>(target);
    commands_->cpuReadPending=[this](auto ticket){pendingCpuRead_.store(ticket,std::memory_order_release);};
    commands_->cpuReadQueued=[this](const auto& command,const auto& result){if(cpuReadQueued)cpuReadQueued(command,result);};
    commands_->residentWorld=[this](auto g,auto n){
        auto frame=world_->import(g,n);
        if(nativeFullViewportActive_ && frame.valid()){
            nativeWorldFrame_=frame;
            nativeWorldGeneration_=g;
        }else{
            nativeWorldFrame_={};
            nativeWorldGeneration_=0;
        }
        return frame;
    };
    commands_->residentReady=[this](auto g,auto n){return world_->ready(g,n);};
    commands_->prepareResidentFrames=true;
    commands_->reuseSealedUi=!baselineUiClock_ && qEnvironmentVariableIntValue("MNM_WORLD_FIRST_SEAL_BASELINE")!=1;
    if(frameTrace_.enabled())QObject::connect(&viewport_,&GlViewport::frameSwapped,this,[this]{
        std::lock_guard<std::mutex> lock(mutex_);
        frameTrace_.recordGui({paintedSerial_,paintedGeneration_,NativeFrameTrace::now(),1,drawAllowed_,paused_});
    });
    if(frameTrace_.enabled()||(performance_&&performance_->enabled()))viewport_.framePaintTiming=[this](bool complete){
        std::lock_guard<std::mutex> lock(mutex_);
        if(complete){paintedSerial_=guiSerial_;paintedGeneration_=guiGeneration_;}
        frameTrace_.recordGui({guiSerial_,guiGeneration_,NativeFrameTrace::now(),complete?3:2,drawAllowed_,paused_});
        if(complete&&performance_&&performance_->enabled()){const auto time=PerformanceRecorder::now();const bool active=drawAllowed_&&!paused_&&guiGeneration_>=64;
            if(active&&performancePreviousPaint_){PerformanceSample s;s.kind=PerformanceSample::Paint;s.begin=performancePreviousPaint_;s.end=time;s.generation=guiGeneration_;s.active=true;performance_->record(std::move(s));}
            performancePreviousPaint_=active?time:0;}
    };
    if(frameTrace_.enabled()){
        viewport_.activityTiming=[this](GlViewport::Activity activity,bool complete){
            std::lock_guard<std::mutex> lock(mutex_);
            frameTrace_.recordGui({guiSerial_,guiGeneration_,NativeFrameTrace::now(),complete?5:4,drawAllowed_,paused_,int(activity)});
        };
        QObject::connect(&viewport_,&GlViewport::aboutToCompose,this,[this]{
            std::lock_guard<std::mutex> lock(mutex_);
            frameTrace_.recordGui({paintedSerial_,paintedGeneration_,NativeFrameTrace::now(),8,drawAllowed_,paused_});
        });
        auto* heartbeat=new QTimer(this);heartbeat->setTimerType(Qt::PreciseTimer);heartbeat->setInterval(16);
        QObject::connect(heartbeat,&QTimer::timeout,this,[this,last=NativeFrameTrace::now()]() mutable {
            const auto now=NativeFrameTrace::now();const auto late=std::max<std::int64_t>(0,now-last-16000);last=now;
            std::lock_guard<std::mutex> lock(mutex_);
            frameTrace_.recordGui({guiSerial_,guiGeneration_,now,6,drawAllowed_,paused_,0,late});
        });heartbeat->start();
    }
}
NativeRenderWorker::~NativeRenderWorker(){if(durableGraphics_)viewport_.recoverGraphics={};if(frameTrace_.enabled()||(performance_&&performance_->enabled())){viewport_.framePaintTiming={};viewport_.activityTiming={};}join(false);}
bool NativeRenderWorker::create(const QString& path,quint32 session,quint32 version,int timeout){
    if(version!=2 && version!=3){status_.error="Render worker requires streaming owned World commands";return false;}
    if(!commands_->create(path,session,version,timeout)){status_.error=commands_->error();return false;}
    if(qEnvironmentVariableIntValue("MNM_SURFACE_LOSS_TEST")==1){
        if(qEnvironmentVariableIntValue("MNM_ACCEPTANCE_NORMAL")!=1 || durableGraphics_ || mnm::render::GlBlitter::isolatedRecoveryEnabled()){
            status_.error="Surface-loss diagnostic requires ordinary acceptance rendering";return false;
        }
        surfaceLossProbe_=std::make_unique<SurfaceLossProbe>(path,session,version);
    }
    return true;
}
void NativeRenderWorker::setNativeViewport(std::optional<QSize> size){
    if(size && (size->width()<320 || size->height()<240 || size->width()>4096 || size->height()>4096))
        size.reset();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if(desiredNativeViewport_==size)return;
        desiredNativeViewport_=size;
    }
    wake_.notify_one();
}
bool NativeRenderWorker::poll(bool normalQuit,bool drawAllowed,bool paused){
    mnm::render::GpuFrame frame,overlay;QSize overlaySize;OrderLinesSnapshot orders;
    std::uint64_t serial=0,generation=0,nonce=0;bool recovering=false;
    {GlViewport::ActivityScope pickup(&viewport_,GlViewport::Activity::RenderStatusPickup);
     {
        std::lock_guard<std::mutex> lock(mutex_);
        normalQuit_=normalQuit;drawAllowed_=drawAllowed;paused_=paused;if(!drawAllowed||paused)performancePreviousPaint_=0;
        status_=published_;frame=std::move(readyFrame_);overlay=std::move(readyOverlayFrame_);overlaySize=readyOverlaySize_;orders=std::move(readyOrders_);
        serial=readySerial_;generation=readyGeneration_;nonce=readyNonce_;
        recovering=graphicsRecoveryPending_;
     }
    }
    wake_.notify_one();
    if(!started_ && viewport_.ready()){
        share_=viewport_.context();
        if(!mnm::render::GlBlitter::isolatedRecoveryEnabled()){
        surface_.setFormat(share_->format());surface_.create();
        if(!surface_.isValid()){status_.error="Render worker offscreen surface creation failed";return false;}
        if(qEnvironmentVariableIntValue("MNM_ASYNC_WORLD_GPU")==1){
            worldSurface_.setFormat(share_->format());worldSurface_.create();
            if(!worldSurface_.isValid()){status_.error="World producer offscreen surface creation failed";return false;}
        }
        }
        started_=true;start();
    }
    if(!status_.error.isEmpty())return false;
    if(frame.valid() && !paused && !recovering){
        viewport_.setOverlayLogicalSize(overlaySize);
        viewport_.setOverlayFrame(std::move(overlay));
        viewport_.setGpuFrame(std::move(frame),serial,generation,nonce);
        if(orderLinesPresented)orderLinesPresented(std::move(orders));
        if(frameTrace_.enabled()||(performance_&&performance_->enabled())){
            std::lock_guard<std::mutex> lock(mutex_);guiSerial_=serial;guiGeneration_=generation;
            frameTrace_.recordGui({serial,generation,NativeFrameTrace::now(),0,drawAllowed_,paused_});
        }
        if(framePresented)framePresented();
    }
    if(stateChanged)stateChanged(status_.state);
    return true;
}
bool NativeRenderWorker::requestStop(){std::lock_guard<std::mutex> lock(mutex_);requestStop_=true;wake_.notify_one();return true;}
bool NativeRenderWorker::requestGraphicsRecovery(){
    if(!durableGraphics_ || !started_)return false;
    std::lock_guard<std::mutex> lock(mutex_);
    if(stop_ || graphicsRecoveries_>=3 || !viewport_.ready() || !viewport_.context())return false;
    viewport_.setOverlayLogicalSize({});viewport_.setOverlayFrame({});viewport_.setGpuFrame({});readyFrame_={};readyOverlayFrame_={};readyOverlaySize_={};readyOrders_.reset();recoveryShare_=viewport_.context();graphicsRecoveryPending_=true;wake_.notify_one();return true;
}
void NativeRenderWorker::abort(){join(false);}
bool NativeRenderWorker::finishProducer(bool normalQuitAccepted){join(true,normalQuitAccepted);return status_.error.isEmpty()&&ended();}
void NativeRenderWorker::join(bool producerExited,bool normalQuitAccepted){
    // Return the GUI lease before joining. The worker retains every exported
    // texture until its last consumer lease is gone, and destroys it itself.
    viewport_.setOverlayLogicalSize({});
    viewport_.setOverlayFrame({});
    viewport_.setGpuFrame({});
    // On failure the worker parks before cleanup. Recreate a destroyed GUI
    // platform target solely for GL deletion; the old session remains failed.
    // No old drawing, checkpoint loading or command replay is permitted here.
    bool failed=false;{std::lock_guard<std::mutex> lock(mutex_);failed=!published_.error.isEmpty();}
    if(started_ && failed && !surface_.isValid()){
        surface_.create();
        std::lock_guard<std::mutex> lock(mutex_);surfaceLossTargetRestored_=surface_.isValid();
    }
    {std::lock_guard<std::mutex> lock(mutex_);if(normalQuitAccepted)normalQuit_=true;stop_=true;producerExited_=producerExited;readyFrame_={};readyOverlayFrame_={};readyOrders_.reset();}
    wake_.notify_one();
    if(started_){wait();std::lock_guard<std::mutex> lock(mutex_);status_=published_;}
    else{commands_.reset();world_.reset();}
}
void NativeRenderWorker::testSurfaceLoss(){
    if(!surfaceLossProbe_ || !surfaceLossProbe_->requested())return;
    const auto* result=commands_->result();
    if(!result || !result->liveSurfaces || !exports_ || pendingCpuRead() || world_->displayState().pending)
        throw std::runtime_error("Surface-loss diagnostic requires a completed unborrowed World turn");
    auto& observation=surfaceLossProbe_->observation;
    observation["provider_owner"]="dedicated-thread";
    observation["worker_thread"]=QThread::currentThread()!=QCoreApplication::instance()->thread();
    observation["worlds_before"]=QString::number(world_->nativeFrames());
    observation["live_surfaces_before"]=qint64(result->liveSurfaces);
    observation["pending_cpu_read"]=QString::number(pendingCpuRead());
    observation["surface_valid_before"]=surface_.isValid();
    observation["turn"]=QString::number(turns_);
    {
        std::unique_lock<std::mutex> lock(mutex_);surfaceLossParked_=true;
        QMetaObject::invokeMethod(this,[this]{
            std::lock_guard<std::mutex> lock(mutex_);
            if(!surfaceLossParked_ || stop_)return;
            surfaceLossGuiThread_=QThread::currentThread()==surface_.thread();
            surfaceLossDestroyBegin_=SurfaceLossProbe::now();
            if(surfaceLossGuiThread_)surface_.destroy();
            surfaceLossDestroyEnd_=SurfaceLossProbe::now();
            surfaceLossDestroyed_=!surface_.isValid();surfaceLossParked_=false;wake_.notify_one();
        },Qt::QueuedConnection);
        const bool ready=wake_.wait_for(lock,std::chrono::seconds(2),[this]{return stop_ || !surfaceLossParked_;});
        if(!ready || stop_ || !surfaceLossGuiThread_ || !surfaceLossDestroyed_){
            surfaceLossParked_=false;throw std::runtime_error("Surface-loss target destruction refused or cancelled");
        }
        observation["gui_destroyed_target"]=surfaceLossGuiThread_;
        observation["destroy_begin_host_us"]=QString::number(surfaceLossDestroyBegin_);
        observation["destroy_end_host_us"]=QString::number(surfaceLossDestroyEnd_);
        observation["surface_valid_after"]=!surfaceLossDestroyed_;
    }
    // Existing native checkpoint context acquisition probes the actual provider.
    // A lost target must fail before a readback/checkpoint can be committed.
    try{commands_->checkpointGraphics();}
    catch(const mnm::render::GraphicsFailure& error){surfaceLossProbe_->loss(QString::fromUtf8(error.what()),true);throw;}
    catch(const std::exception& error){surfaceLossProbe_->loss(QString::fromUtf8(error.what()),false);throw;}
    surfaceLossProbe_->loss("Native provider accepted a destroyed target",false);
    throw std::runtime_error("Native provider accepted a destroyed target");
}
void NativeRenderWorker::run(){
    mnm::render::DiagnosticCall::reset();
    std::vector<mnm::render::GpuFrame> leases,overlayLeases;
    bool mediaPaused=false;
    NativeWorkerStatusGate statusGate(statusEveryTurn_);
    WorldImportWait importWait;
    auto reportedState=LiveCommandSession::State::WaitingFrame;
    unsigned reportedRecoveries=0;bool reportedPaused=false,reportedQuit=false,reportedHasResult=false;
    auto updateStatus=[&]{
        ++statusBuilds_;
        Status next;next.state=commands_->state();next.recoveries=commands_->recoveries();next.error=commands_->error();
        if(const auto* result=commands_->result()){next.hasResult=true;next.result=*result;}
        next.report=world_->report();
        const auto failure=mnm::render::renderFailureDetails(next.report["error"].toString());
        if(!failure.isEmpty())next.report["render_failure"]=failure;
        next.report["media_presentation_paused"]=mediaPaused;
        next.report["native_render_owner"]="dedicated-thread";
        next.report["graphics_recovery"]=QJsonObject{{"enabled",durableGraphics_},{"completed",int(graphicsRecoveries_)},{"policy","Native RAM checkpoints at completed render turns; quiescent context rebuild preserves session and frame identities. Isolated renderer operations retry after worker failure/deadline; native state and game session are retained. Raster presentation uses no GUI GL driver."}};
        next.report["status_publication"]=QJsonObject{{"policy",statusEveryTurn_?"every-turn":"bounded-16ms"},{"snapshots",QString::number(statusBuilds_)},{"skipped_turns",QString::number(statusSkipped_)},{"period_ms",16},{"scope","Heavy status construction only; lifecycle/pause/quit/error/stop publish immediately. Render/source/command work and output leases remain independent. Busy turns may delay nonterminal reports beyond16ms."}};
        next.report["presentation_source_allocations"]=QString::number(next.hasResult?next.result.stats.gpuPresentationAllocations:0);
        next.report["presentation_exports"]=QString::number(exports_);
        next.report["presentation_export_allocations"]=QString::number(exportAllocations_);
        next.report["presentation_exports_skipped"]=QString::number(skipped_);
        next.report["presentation_lease_high_water"]=int(highWater_);
        next.report["render_owner_turns"]=QString::number(turns_);
        static const char* reasons[]={"ui_publication","incomplete_ui","pending_world_import","hidden","source_completed","render_attempt","no_recipe","first_seal","static_ui","generation_mismatch"};
        QJsonObject reasonsJson;
        for(unsigned i=0;i<RenderDeadlineProbe::ReasonCount;++i)reasonsJson[reasons[i]]=QJsonObject{{"turns",QString::number(deadlineProbe_.turns[i])},{"opportunities",QString::number(deadlineProbe_.opportunities[i])}};
        const auto timing=[](const RenderStageTiming& t){QJsonArray bins;for(auto n:t.bins)bins.append(double(n));return QJsonObject{{"samples",double(t.samples)},{"mean_ms",t.samples?t.totalMs/t.samples:0},{"max_ms",t.maxMs},{"bins",bins}};};
        QJsonObject compilation;
        if(next.hasResult){
            if(performance_&&performance_->enabled()&&!next.result.driver.renderer.empty())performance_->renderer(QString::fromStdString(next.result.driver.vendor+" / "+next.result.driver.renderer+" / "+next.result.driver.version));
            const auto cpu=[](const mnm::render::CommandCpuTiming& t){return QJsonObject{{"samples",double(t.samples)},{"total_ms",t.totalMs},{"mean_ms",t.samples?t.totalMs/t.samples:0},{"max_ms",t.maxMs}};};
            static const char* phases[]={"record","reset","seal","import"};
            for(unsigned i=0;i<4;++i)compilation[phases[i]]=cpu(next.result.preparationTiming[i]);
            compilation["inherited_ui_imports"]=QString::number(next.result.inheritedUiImports);
            compilation["inherited_source_presentations"]=QString::number(next.result.inheritedSourcePresentations);
            compilation["inherited_ui_redraws"]=QString::number(inheritedUiRedraws_);
            compilation["reuse_sealed_ui_enabled"]=commands_->reuseSealedUi;
            compilation["first_world_seal_wall"]=cpu(next.result.firstWorldSeal);
            compilation["superseded_before_first_world_seal"]=QString::number(next.result.supersededBeforeSeal);
        }
        next.report["display_deadline_probe"]=QJsonObject{{"policy",baselineUiClock_?"ui-present-barrier":"independent-sealed-ui"},{"ui_publication_redraws",QString::number(uiPublicationRedraws_)},{"partial_ui_sealed_redraws",QString::number(sealedUiRedraws_)},{"reasons",reasonsJson},{"max_late_ms",deadlineProbe_.maxLateMs},
            {"world_command_catchup",QJsonObject{{"enabled",worldCommandCatchup_},
                {"mode",worldCommandCatchup_?worldCommandCatchupMode_:0},
                {"turns",QString::number(worldCommandCatchupTurns_)},{"extra_polls",QString::number(worldCommandCatchupPolls_)},
                {"immediate_import_turns",QString::number(worldImportImmediateTurns_)}}},
            {"active_world_poll",timing(activeWorldTiming_)},{"active_command_poll",timing(activeCommandTiming_)},{"compilation",compilation},{"world_poll",timing(worldTiming_)},{"command_poll",timing(commandTiming_)},{"extra_world_ui",timing(extraTiming_)},{"export",timing(exportTiming_)},{"turn",timing(turnTiming_)},{"slow_turns",slowTurns_},
            {"scope","Observation after source/command work. Per-reason opportunities deduplicate global16.667ms monotonic buckets, may overlap and are not additive. CPU elapsed times include driver waits, not GPU execution. Active polls contain accepted work; first_world_seal_wall runs from WORLD compilation start to first sealed World-mapped PRESENT, including intervening polling/source/UI waits. Static UI counts do not imply missing visible World frames. Histograms upper bounds1/2/4/8/16.667/33.334/100ms then overflow. Slow turns bounded256."}};
        {std::lock_guard<std::mutex> lock(mutex_);published_=std::move(next);}
    };
    auto save=[&]{
        world_->saveReport(reportPath_);
        QJsonObject report;{std::lock_guard<std::mutex> lock(mutex_);report=published_.report;report["frame_trace"]=frameTrace_.report();}
        const auto acknowledgement=world_->ackTimingReport();
        if(!acknowledgement.isEmpty())report["world_ack_comparison"]=acknowledgement;
        QSaveFile file(reportPath_);const auto bytes=QJsonDocument(report).toJson();
        if(!file.open(QIODevice::WriteOnly)||file.write(bytes)!=bytes.size()||!file.commit())throw std::runtime_error("Render owner report publication");
        // The resident session's teardown report has a narrower schema. Keep
        // terminal worker timing separately so that its later save cannot
        // erase the first failure and the completed render-turn diagnostics.
        if(!report.value("error").toString().isEmpty()){
            QSaveFile terminal(QFileInfo(reportPath_).dir().filePath("resident-world-terminal.json"));
            if(!terminal.open(QIODevice::WriteOnly)||terminal.write(bytes)!=bytes.size()||!terminal.commit())throw std::runtime_error("Terminal render owner report publication");
        }
    };
    try{
        for(;;){
            NativeFrameTrace::Turn trace;trace.begin=frameTrace_.stamp();trace.turn=turns_;
            bool stop,exited,quit,draw,pause,request,recover;
            QOpenGLContext* recoveryShare=nullptr;
            std::optional<QSize> desiredNativeViewport;
            {std::lock_guard<std::mutex> lock(mutex_);stop=stop_;exited=producerExited_;quit=normalQuit_;draw=drawAllowed_;pause=paused_;request=requestStop_;requestStop_=false;recover=graphicsRecoveryPending_;recoveryShare=recoveryShare_;desiredNativeViewport=desiredNativeViewport_;}
            if(stop){
                if(exited){world_->poll(quit);commands_->finishProducer();}
                else{world_->abort("Render owner cancelled");commands_->abort();}
                updateStatus();save();break;
            }
            if(desiredNativeViewport!=appliedNativeViewport_){
                appliedNativeViewport_=desiredNativeViewport;
                const bool active=appliedNativeViewport_.has_value() && world_->nativeViewportActive();
                nativeFullViewportActive_=active;
                if(active){
                    world_->setNativeViewport(std::array<int,2>{appliedNativeViewport_->width(),appliedNativeViewport_->height()});
                }else{
                    world_->setNativeViewport(std::nullopt);
                    nativeWorldFrame_={};nativeWorldGeneration_=0;
                }
            }
            if(recover){
                share_=recoveryShare;world_->recoverGraphics();commands_->recoverGraphics();frameChanged_=rendered_.valid();
                {std::lock_guard<std::mutex> lock(mutex_);++graphicsRecoveries_;graphicsRecoveryPending_=false;}
                updateStatus();
            }
            QElapsedTimer turnClock,stageClock;turnClock.start();stageClock.start();
            if(request)commands_->requestStop();
            const auto beforeState=world_->displayState();const auto beforeWorld=beforeState.generation;
            trace.sourceBefore=beforeWorld;trace.framesBefore=world_->nativeFrames();trace.draw=draw;trace.paused=pause;
            trace.deadline=beforeState.deadline.time_since_epoch().count()?std::chrono::duration_cast<std::chrono::microseconds>(beforeState.deadline.time_since_epoch()).count():0;
            mediaPaused=pause;commands_->setMediaActive(pause);
            mnm::render::DiagnosticCall diagnostic("render_turn",{turns_,beforeWorld});
            if(!quit && !stop && world_->channelCancelled()){
                // Allow the GUI thread's menu timer (which may be momentarily
                // busy with a screenshot/UI paint) to observe an already-published
                // Main Quit ACK before treating producer teardown as an abnormal cancel.
                std::unique_lock<std::mutex> lock(mutex_);
                wake_.wait_for(lock,std::chrono::milliseconds(1000),[&]{return normalQuit_||stop_;});
                quit=normalQuit_;
                if(stop_)continue;
            }
            world_->poll(quit);
            const double worldMs=stageClock.nsecsElapsed()/1000000.;worldTiming_.add(worldMs);if(world_->displayState().generation!=beforeWorld)activeWorldTiming_.add(worldMs);stageClock.restart();
            trace.worldEnd=frameTrace_.stamp();trace.commandEnd=trace.extraEnd=trace.worldEnd;
            trace.sourceAfter=world_->displayState().generation;
            if(frameTrace_.enabled()&&trace.sourceAfter!=trace.sourceBefore)trace.source=world_->lastSourceTiming();
            double commandMs=0,extraMs=0,exportMs=0;unsigned presents=0;std::uint64_t generation=0;
            int reason=-1;
            if(!commands_->ended()){
                const auto before=commands_->result()?commands_->result()->presents:0;
                const auto commandsBefore=commands_->result()?commands_->result()->commands:0;
                const auto importsBefore=commands_->result()?commands_->result()->residentWorldImports:0;
                if(!commands_->poll())throw std::runtime_error(commands_->error().toStdString());
                if(worldCommandCatchup_ && !pause && !request && world_->displayState().pending){
                    // Keep the normal FIFO and per-poll byte/work caps. Reuse
                    // this turn only while commands are advancing toward import.
                    // The elapsed limit is checked between non-preemptible polls.
                    constexpr auto extraPollLimit=2u;
                    constexpr auto catchupBudgetNs=2'000'000;
                    auto previousCommands=commandsBefore;
                    unsigned extraPolls=0;
                    while(extraPolls<extraPollLimit && stageClock.nsecsElapsed()<catchupBudgetNs &&
                          commands_->state()==LiveCommandSession::State::Active &&
                          commands_->hasPendingCommands() && !commands_->waitingForWorld() &&
                          commands_->result()->commands!=previousCommands && world_->displayState().pending){
                        previousCommands=commands_->result()->commands;
                        if(!commands_->poll())throw std::runtime_error(commands_->error().toStdString());
                        ++extraPolls;
                    }
                    if(extraPolls){
                        ++worldCommandCatchupTurns_;
                        worldCommandCatchupPolls_+=extraPolls;
                    }
                }
                const auto after=commands_->result()?commands_->result()->presents:0;
                presents=after-before;commandMs=stageClock.nsecsElapsed()/1000000.;commandTiming_.add(commandMs);stageClock.restart();
                if(commands_->result()&&commands_->result()->commands!=commandsBefore)activeCommandTiming_.add(commandMs);
                trace.commands=commands_->result()?commands_->result()->commands-commandsBefore:0;
                trace.imports=commands_->result()?commands_->result()->residentWorldImports-importsBefore:0;
                trace.presents=presents;trace.commandEnd=frameTrace_.stamp();
                const auto uiState=commands_->displayState();
                const auto strictGeneration=commands_->preparedGeneration();
                if(frameTrace_.capturesHitches()){
                    trace.uiGeneration=uiState.generation;trace.preparedGeneration=strictGeneration;trace.sealedSource=uiState.sealedSourceGeneration;
                    trace.uiSealed=uiState.sealed;trace.worldOutput=uiState.worldOutput;
                }
                generation=baselineUiClock_?strictGeneration:commands_->sealedGeneration();
                const auto state=world_->displayState();const auto now=std::chrono::steady_clock::now();
                const bool imported=commands_->result()&&commands_->result()->residentWorldImports!=importsBefore;
                const bool sourceCompleted=state.generation!=beforeWorld || imported;
                const bool displayedCompleted=world_->displaysPendingWorld()?imported:sourceCompleted;
                if(state.active && now>=state.deadline){
                    reason=(!draw || pause)?RenderDeadlineProbe::Hidden:state.replayPending?RenderDeadlineProbe::PendingWorldImport:
                        displayedCompleted?RenderDeadlineProbe::SourceCompleted:
                        nativeUiBlockReason(uiState,state.replayGeneration)!=RenderDeadlineProbe::RenderAttempt?nativeUiBlockReason(uiState,state.replayGeneration):
                        !generation?RenderDeadlineProbe::IncompleteUi:(baselineUiClock_&&presents)?RenderDeadlineProbe::UiPublication:RenderDeadlineProbe::RenderAttempt;
                    deadlineProbe_.observe(state.deadline,now,RenderDeadlineProbe::Reason(reason));
                }
                if(!pause && !nativeFullViewportActive_ && (baselineUiClock_?(before==after && draw):nativeDisplayEligible(draw,state.replayPending,displayedCompleted,generation,state.replayGeneration))){
                    if(generation){auto frame=world_->drawIndependent(generation);const auto expectedSize=commands_->sealedWorldSize();if(frame.valid()&&(!expectedSize.isValid()||frame.size()==expectedSize)){
                        QElapsedTimer clock;clock.start();
                        if(!(baselineUiClock_?commands_->presentPrepared(frame,generation):commands_->presentSealed(frame,generation)))throw std::runtime_error(commands_->error().toStdString());
                        if(!baselineUiClock_&&presents)++uiPublicationRedraws_;
                        if(!baselineUiClock_&&!strictGeneration)++sealedUiRedraws_;
                        if(uiState.sealedSourceGeneration && uiState.sealedSourceGeneration<uiState.generation)++inheritedUiRedraws_;
                        world_->noteIndependentPresentation(clock.nsecsElapsed()/1000000.0);
                    }}
                }
                extraMs=stageClock.nsecsElapsed()/1000000.;if(extraMs>0.1)extraTiming_.add(extraMs);stageClock.restart();
                trace.extraEnd=frameTrace_.stamp();
                if(!pause && frameChanged_ && rendered_.valid()){
                    // Bounded immutable output leases. Display coalescing never
                    // discards/reorders engine source updates or command imports.
                    // Retire idle leases from an earlier display resolution so
                    // switching between 800x600 and 640x480 never starves export.
                    leases.erase(std::remove_if(leases.begin(),leases.end(),[&](const auto& f){
                        return f.unique() && !f.compatibleSnapshot(rendered_);
                    }),leases.end());
                    auto available=std::find_if(leases.begin(),leases.end(),[&](const auto& f){return f.unique() && f.compatibleSnapshot(rendered_);});
                    if(available!=leases.end() || leases.size()<2){
                        mnm::render::GpuFrame frozen;
                        if(available!=leases.end()){frozen=rendered_.snapshot(std::move(*available));*available=frozen;}
                        else{frozen=rendered_.snapshot();leases.push_back(frozen);++exportAllocations_;}
                        highWater_=std::max(highWater_,std::uint64_t(leases.size()));++exports_;
                        trace.exportSerial=exports_;
                        const auto* result=commands_->result();
                        acceptance_.append("export",QJsonObject{{"lease",QString::number(exports_)},{"world",QString::number(renderedGeneration_)},
                            {"commands",int(result?result->commands:0)},{"mode",int(result?result->displayMode:0)},
                            {"surface",int(result?result->displaySurface:0)},{"sealed_world",QString::number(result?result->displaySealedGeneration:0)},
                            {"width",frozen.size().width()},{"height",frozen.size().height()}});
                        mnm::render::GpuFrame frozenOverlay;
                        if(renderedOverlay_.valid()){
                            overlayLeases.erase(std::remove_if(overlayLeases.begin(),overlayLeases.end(),[&](const auto& f){
                                return f.unique() && !f.compatibleSnapshot(renderedOverlay_);
                            }),overlayLeases.end());
                            auto ovAvail=std::find_if(overlayLeases.begin(),overlayLeases.end(),[&](const auto& f){return f.unique() && f.compatibleSnapshot(renderedOverlay_);});
                            if(ovAvail!=overlayLeases.end()){frozenOverlay=renderedOverlay_.snapshot(std::move(*ovAvail));*ovAvail=frozenOverlay;}
                            else if(overlayLeases.size()<2){frozenOverlay=renderedOverlay_.snapshot();overlayLeases.push_back(frozenOverlay);}
                        }
                        std::lock_guard<std::mutex> lock(mutex_);trace.published=frameTrace_.stamp();readyFrame_=std::move(frozen);readyOverlayFrame_=std::move(frozenOverlay);readyOverlaySize_=renderedOverlaySize_;readySerial_=exports_;readyGeneration_=renderedGeneration_;readyNonce_=renderedNonce_;readyOrders_=renderedOrders_;
                        frameChanged_=false;
                    }else{
                        // Keep the latest completed image pending. A GUI lease
                        // can retire before another PRESENT/source arrives.
                        ++skipped_;trace.exportBlocked=true;
                    }
                }
            }
            if(durableGraphics_){world_->checkpointGraphics();commands_->checkpointGraphics();}
            exportMs=stageClock.nsecsElapsed()/1000000.;if(exportMs>0.1)exportTiming_.add(exportMs);
            if(frameTrace_.capturesHitches())trace.delivery=world_->traceDeliveryState();
            trace.exportEnd=frameTrace_.stamp();trace.framesAfter=world_->nativeFrames();trace.pending=world_->displayState().pending;trace.reason=reason;
            const auto totalMs=turnClock.nsecsElapsed()/1000000.;turnTiming_.add(totalMs);
            if(totalMs>33.334 && slowTurns_.size()<256)slowTurns_.append(QJsonObject{{"turn",QString::number(turns_)},{"source_generation",QString::number(world_->displayState().generation)},{"prepared_generation",QString::number(generation)},{"command_presents",int(presents)},{"reason",reason},{"world_ms",worldMs},{"command_ms",commandMs},{"extra_ms",extraMs},{"export_ms",exportMs},{"total_ms",totalMs}});
            ++turns_;
            testSurfaceLoss();
            const bool immediate=request || commands_->state()!=reportedState || commands_->recoveries()!=reportedRecoveries || pause!=reportedPaused || quit!=reportedQuit || bool(commands_->result())!=reportedHasResult;
            if(statusGate.due(NativeFrameTrace::now(),immediate)){
                updateStatus();reportedState=commands_->state();reportedRecoveries=commands_->recoveries();reportedPaused=pause;reportedQuit=quit;reportedHasResult=bool(commands_->result());
            }else ++statusSkipped_;
            trace.statusEnd=frameTrace_.stamp();
            if(performance_&&performance_->enabled()){PerformanceSample s;s.delivery=world_->traceDeliveryState();s.reason=reason;s.exportBlocked=trace.exportBlocked;s.end=PerformanceRecorder::now();s.begin=s.end-qint64(turnClock.nsecsElapsed()/1000);s.generation=trace.sourceAfter;s.active=draw&&!pause&&trace.sourceAfter>=64;s.progressed=trace.sourceAfter!=trace.sourceBefore;
                s.stages={worldMs,commandMs,extraMs,exportMs,std::max(0.,turnClock.nsecsElapsed()/1000000.-totalMs),0.};s.world=world_->worldProcessingTiming();performance_->record(std::move(s));}
            const bool commandsAdvancing=worldCommandCatchupMode_==2 && draw && !pause && !quit && !request &&
                trace.pending && trace.commands && commands_->state()==LiveCommandSession::State::Active &&
                commands_->hasPendingCommands() && !commands_->waitingForWorld();
            std::unique_lock<std::mutex> lock(mutex_);
            if(importWait.retry(commandsAdvancing && drawAllowed_ && !paused_ && !normalQuit_ &&
                                !stop_ && !requestStop_ && !graphicsRecoveryPending_)){
                ++worldImportImmediateTurns_;
            }else{
                wake_.wait_for(lock,std::chrono::milliseconds(1),[this]{return stop_||requestStop_;});
            }
            trace.waitEnd=frameTrace_.stamp();frameTrace_.record(trace);
        }
    }catch(const std::exception& e){
        const auto failure=QString::fromUtf8(mnm::render::renderFailure(e.what()).what());
        world_->abort(failure);updateStatus();
        {std::lock_guard<std::mutex> lock(mutex_);published_.error=failure;}
        try{save();}catch(const std::exception& saveError){std::fprintf(stderr,"Cannot persist native render failure: %s\nOriginal failure: %s\n",saveError.what(),failure.toUtf8().constData());}
        // Keep resource ownership alive until the GUI returns its last frame.
        {std::unique_lock<std::mutex> lock(mutex_);wake_.wait(lock,[this]{return stop_;});}
        // The GUI has returned its frame and, when possible, supplied a valid
        // platform target for deletion. Cleanup cannot certify normal success.
        try{commands_->abort();updateStatus();}
        catch(const std::exception& cleanup){std::lock_guard<std::mutex> lock(mutex_);published_.error=failure+"; cleanup: "+QString::fromUtf8(cleanup.what());}
        {std::lock_guard<std::mutex> lock(mutex_);if(published_.error.isEmpty())published_.error=failure;}
    }
    {std::lock_guard<std::mutex> lock(mutex_);readyFrame_={};readyOverlayFrame_={};readyOrders_.reset();}
    const auto* result=commands_->result();
    const auto commandSurfaces=result?result->liveSurfaces:0,rendererSurfaces=result?result->stats.surfaces:0;
    rendered_={};renderedOverlay_={};nativeWorldFrame_={};renderedOrders_.reset();orderCapture_.reset();leases.clear();overlayLeases.clear();commands_.reset();world_.reset();
    if(surfaceLossProbe_)surfaceLossProbe_->retired(surfaceLossTargetRestored_,commandSurfaces,rendererSurfaces,bool(commands_),bool(world_),rendered_.valid()||readyFrame_.valid()||!leases.empty());
    acceptance_.append("retired",QJsonObject{{"export_leases",0},{"command_owner",false},{"world_owner",false}});acceptance_.finish();
}
