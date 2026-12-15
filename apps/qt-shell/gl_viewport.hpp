#pragma once
#include <QImage>
#include "acceptance_capture.hpp"
#include <QPointer>
#include <functional>
#include "blit.hpp"
#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLWidget>
#include <QOpenGLBuffer>
#include <QOpenGLVertexArrayObject>
class GlViewportCanvas;
class QPainter;
class GlViewport final:public QWidget,protected QOpenGLFunctions {
    Q_OBJECT
public:
    enum class Scaling { Sharp, Smooth, Integer };
    explicit GlViewport(QWidget* parent=nullptr);
    ~GlViewport() override;
    QOpenGLContext* context() const;
    void makeCurrent();
    void doneCurrent();
    QImage grabFramebuffer();
    void update();
    void repaint();
    bool rasterPresentation() const{return raster_;}
Q_SIGNALS:
    void frameSwapped();
    void aboutToCompose();
public:
    void setFrame(QImage image,std::uint64_t generation=0,std::uint64_t nonce=0);
    void setGpuFrame(mnm::render::GpuFrame frame,std::uint64_t serial=0,std::uint64_t generation=0,std::uint64_t nonce=0);
    // Optional PE32 UI overlay source + sub-rectangle (e.g. dialogue parchment)
    // composited onto the native viewport without CPU readback.
    void setOverlayFrame(mnm::render::GpuFrame frame);
    void setOverlayLogicalSize(QSize size){overlayLogicalSize_=size;}
    void setOverlayRegion(QRect sourceRect,QRectF destRectInFrame);
    std::uint64_t frameGeneration() const{return acceptanceGeneration_;}
    std::uint64_t frameNonce() const{return frameNonce_;}
    std::function<void(QPainter&)> frameOverlay;
    std::uint64_t swappedWorldGeneration() const{return acceptanceWorldSwapped_;}
    std::uint64_t swappedPaint() const{return acceptanceLastSwappedPaint_;}
    std::uint64_t imageUploads() const{return imageUploads_;}
    QSize frameSize() const{return gpuFrame_.valid()?gpuFrame_.size():frame_.size();}
    QSize overlayFrameSize() const{return overlayFrame_.valid()?overlayFrame_.size():overlayLogicalSize_;}
    QRectF imageRect() const;
    void setScaling(Scaling scaling){scaling_=scaling;update();}
    Scaling scaling() const{return scaling_;}
    bool imagePoint(QPointF position,QPoint& point,bool clamp=false) const;
    bool ready() const{return ready_;}
    QString error() const{return error_;}
    // Optional native diagnostic observer: false begins painting, true completes.
    std::function<void(bool)> framePaintTiming;
    std::function<QJsonObject()> acceptanceState;
    const void* acceptanceOwner=nullptr;
    std::function<bool()> recoverGraphics;
    // The application owns desired visibility; Qt hides widgets on surface loss.
    std::function<bool()> shouldRestorePlatformSurface;
    enum class Activity { PresentationPoll, RouteCapture, ReferenceRead, ScreenCapture, NativeReadback, ImageEncoding, DiagnosticCapture, CampaignPoll, ProgressPublication, CaptureRequest, WindowDiscovery, InputHeartbeat, RenderStatusPickup };
    std::function<void(Activity,bool)> activityTiming;
    class ActivityScope {
    public:
        ActivityScope(GlViewport* viewport,Activity activity):viewport_(viewport),activity_(activity){if(viewport_&&viewport_->activityTiming)viewport_->activityTiming(activity_,false);}
        ~ActivityScope(){if(viewport_&&viewport_->activityTiming)viewport_->activityTiming(activity_,true);}
        ActivityScope(const ActivityScope&)=delete;
        ActivityScope& operator=(const ActivityScope&)=delete;
    private:
        GlViewport* viewport_;Activity activity_;
    };
protected:
    void initializeGL();
    void paintGL();
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    bool event(QEvent*) override;
    bool eventFilter(QObject*,QEvent*) override;
    void showEvent(QShowEvent*) override;
private:
    friend class GlViewportCanvas;
    AcceptanceCapture acceptance_{"viewport"};
    const bool referenceHashes_=qEnvironmentVariableIntValue("MNM_RESIDENT_CAPTURE_REFERENCES")==1 ||
        qEnvironmentVariableIntValue("MNM_NATIVE_TERRAIN_APPEND")>0;
    const unsigned referenceWorldLimit_=qEnvironmentVariable("MNM_RESIDENT_CAPTURE_MAX_WORLDS").toUInt();
    std::uint64_t lastReferenceHashGeneration_=0;
    const bool acceptanceImages_=qEnvironmentVariableIntValue("MNM_ACCEPTANCE_IMAGES")==1;
    std::uint64_t acceptanceImage_=0;
    std::uint64_t acceptanceWorldPainted_=0,acceptanceWorldSwapped_=0,acceptanceLastSwappedPaint_=0;
    std::uint64_t frameNonce_=0;
    std::uint64_t acceptanceLease_=0,acceptanceGeneration_=0,acceptancePaint_=0;
    void observePaint(const QImage&,bool frameDrawn=true);
    bool raster_=false,platformRecoveryQueued_=false,platformRecoveryCancelled_=false;
    QPointer<QWidget> platformHost_;
    QPointer<QWindow> platformWindow_;
    GlViewportCanvas* canvas_=nullptr;
    void paintRaster(QPainter&);
    QRect physicalImageRect() const;
    Scaling scaling_=Scaling::Sharp;
    void release();
    mnm::render::GpuFrame gpuFrame_;std::uint64_t imageUploads_=0;
    mnm::render::GpuFrame overlayFrame_;
    QSize overlayLogicalSize_;
    QRect overlaySourceRect_;
    QRectF overlayDestRect_;
    QImage frame_;QSize textureSize_;bool dirty_=false,ready_=false;QString error_;
    QOpenGLShaderProgram shader_,gpuShader_;QOpenGLBuffer vertices_{QOpenGLBuffer::VertexBuffer};
    QOpenGLVertexArrayObject vao_;GLuint texture_=0;
};
