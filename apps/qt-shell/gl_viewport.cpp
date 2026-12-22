#include "watchdog_host_fault.hpp"
#include "gl_viewport.hpp"
#include "native_render_target.hpp"
#include <QOpenGLContext>
#include <cmath>
#include <limits>
#include <QPainter>
#include <QTransform>
#include <QResizeEvent>
#include <QPlatformSurfaceEvent>
#include <QWindow>
#include <QTimer>
#include <QShowEvent>
class GlViewportCanvas final:public QOpenGLWidget {
public:
    explicit GlViewportCanvas(GlViewport& owner):QOpenGLWidget(&owner),owner_(owner){setAttribute(Qt::WA_TransparentForMouseEvents);setFocusPolicy(Qt::NoFocus);}
protected:
    void initializeGL() override{owner_.initializeGL();}
    void paintGL() override{owner_.paintGL();}
private:
    GlViewport& owner_;
};
GlViewport::GlViewport(QWidget* parent):QWidget(parent){
    setMinimumSize(320,240);setFocusPolicy(Qt::StrongFocus);setMouseTracking(true);
    connect(this,&GlViewport::frameSwapped,this,[this]{acceptanceWorldSwapped_=acceptanceWorldPainted_;acceptanceLastSwappedPaint_=acceptancePaint_;acceptance_.append("swap",QJsonObject{{"paint",QString::number(acceptancePaint_)}});});
    raster_=mnm::render::GlBlitter::isolatedRecoveryEnabled();
    if(raster_){ready_=true;setAttribute(Qt::WA_OpaquePaintEvent);}
    else{canvas_=new GlViewportCanvas(*this);connect(canvas_,&QOpenGLWidget::frameSwapped,this,&GlViewport::frameSwapped);connect(canvas_,&QOpenGLWidget::aboutToCompose,this,&GlViewport::aboutToCompose);}
}
void GlViewport::update(){if(canvas_)canvas_->update();else QWidget::update();}
void GlViewport::repaint(){if(canvas_)canvas_->repaint();else QWidget::repaint();}
QOpenGLContext* GlViewport::context() const{return canvas_?canvas_->context():nullptr;}
void GlViewport::makeCurrent(){if(canvas_)canvas_->makeCurrent();}
void GlViewport::doneCurrent(){if(canvas_)canvas_->doneCurrent();}
void GlViewport::resizeEvent(QResizeEvent* event){if(canvas_)canvas_->setGeometry(rect());QWidget::resizeEvent(event);}
bool GlViewport::event(QEvent* event){
    // Native window/platform recreation retains the CPU frame and render session.
    const bool result=QWidget::event(event);
    if(raster_ && event->type()==QEvent::PlatformSurface && static_cast<QPlatformSurfaceEvent*>(event)->surfaceEventType()==QPlatformSurfaceEvent::SurfaceCreated)update();
    return result;
}
void GlViewport::showEvent(QShowEvent* event){
    QWidget::showEvent(event);
    if(!raster_)return;
    platformRecoveryCancelled_=false;
    auto* host=this->window();
    if(platformHost_!=host){if(platformHost_)platformHost_->removeEventFilter(this);platformHost_=host;host->installEventFilter(this);}
    auto* window=host->windowHandle();
    if(platformWindow_!=window){if(platformWindow_)platformWindow_->removeEventFilter(this);platformWindow_=window;if(window)window->installEventFilter(this);}
}
bool GlViewport::eventFilter(QObject* object,QEvent* event){
    if((object==platformHost_ || object==platformWindow_) && event->type()==QEvent::Close)platformRecoveryCancelled_=true;
    if(raster_ && object==platformWindow_ && event->type()==QEvent::PlatformSurface &&
       static_cast<QPlatformSurfaceEvent*>(event)->surfaceEventType()==QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed &&
       shouldRestorePlatformSurface && shouldRestorePlatformSurface() && !platformRecoveryCancelled_ && !platformRecoveryQueued_){
        platformRecoveryQueued_=true;platformRecoveryCancelled_=false;const auto window=platformWindow_;const auto host=platformHost_;
        QTimer::singleShot(0,this,[this,window,host]{
            platformRecoveryQueued_=false;
            if(!window || window!=platformWindow_ || !host || host!=platformHost_ || platformRecoveryCancelled_ || !shouldRestorePlatformSurface || !shouldRestorePlatformSurface())return;
            // Qt also destroys surfaces during reparent/hide/teardown. Only a
            // window still requested by the application is restored next turn. Qt
            // may hide its QWidget while destroying the platform surface, so
            // use the captured visibility intent and resynchronize QWidget state.
            host->hide();host->show();host->update();update();
        });
    }
    return QWidget::eventFilter(object,event);
}
void GlViewport::paintRaster(QPainter& painter){
    painter.fillRect(rect(),Qt::black);
    if(frameSize().isEmpty())return;
    painter.setRenderHint(QPainter::SmoothPixmapTransform,scaling_==Scaling::Smooth);
    const auto dst=imageRect();
    painter.drawImage(dst,gpuFrame_.valid()?gpuFrame_.raster():frame_);
    if(overlayFrame_.valid() && !overlaySourceRect_.isEmpty() && !overlayDestRect_.isEmpty()){
        const double sx=dst.width()/frameSize().width(),sy=dst.height()/frameSize().height();
        const QRectF target(dst.left()+overlayDestRect_.x()*sx,dst.top()+overlayDestRect_.y()*sy,
                            overlayDestRect_.width()*sx,overlayDestRect_.height()*sy);
        painter.drawImage(target,overlayFrame_.raster(),overlaySourceRect_);
    }
    if(frameOverlay && acceptanceGeneration_ && frameNonce_)frameOverlay(painter);
}
void GlViewport::paintEvent(QPaintEvent* event){
    if(!raster_){QWidget::paintEvent(event);return;}
    Q_EMIT aboutToCompose();
    if(gpuFrame_.valid() && framePaintTiming)framePaintTiming(false);
    {QPainter painter(this);paintRaster(painter);}
    observePaint(acceptance_.enabled()?grabFramebuffer():QImage{},!frameSize().isEmpty());
    if(gpuFrame_.valid() && framePaintTiming)framePaintTiming(true);
    Q_EMIT frameSwapped();
}
QImage GlViewport::grabFramebuffer(){
    if(canvas_)return canvas_->grabFramebuffer();
    const auto ratio=devicePixelRatioF();QImage image(qRound(width()*ratio),qRound(height()*ratio),QImage::Format_RGBA8888);image.setDevicePixelRatio(ratio);
    QPainter painter(&image);paintRaster(painter);return image;
}
GlViewport::~GlViewport(){if(context()){disconnect(context(),nullptr,this,nullptr);makeCurrent();release();doneCurrent();}}
void GlViewport::release(){if(texture_)glDeleteTextures(1,&texture_);texture_=0;textureSize_={};vertices_.destroy();vao_.destroy();shader_.removeAllShaders();gpuShader_.removeAllShaders();ready_=false;}
void GlViewport::setFrame(QImage image,std::uint64_t generation,std::uint64_t nonce){
    acceptanceLease_=0;acceptanceGeneration_=generation;frameNonce_=nonce;if(ready_)error_.clear();gpuFrame_={};frame_=image.convertToFormat(QImage::Format_RGBA8888);dirty_=true;
    if(acceptance_.enabled() && acceptanceImages_){
        ++acceptanceImage_;
        acceptance_.append("image",{{"image",QString::number(acceptanceImage_)},{"width",frame_.width()},{"height",frame_.height()},
            {"rgba_sha256",QString::fromLatin1(QCryptographicHash::hash(QByteArrayView(reinterpret_cast<const char*>(frame_.constBits()),frame_.sizeInBytes()),QCryptographicHash::Sha256).toHex())}});
    }
    if(canvas_)canvas_->update();else update();
}
void GlViewport::setGpuFrame(mnm::render::GpuFrame frame,std::uint64_t serial,std::uint64_t generation,std::uint64_t nonce){frameNonce_=nonce;acceptanceLease_=serial;acceptanceGeneration_=generation;if(frame.valid() && raster_!=frame.hasRaster())throw std::runtime_error("Frame transport does not match viewport");if(ready_)error_.clear();gpuFrame_=std::move(frame);frame_={};dirty_=false;if(canvas_)canvas_->update();else update();}
void GlViewport::setOverlayFrame(mnm::render::GpuFrame frame){
    if(frame.valid() && raster_!=frame.hasRaster())return;
    overlayFrame_=std::move(frame);
    if(!overlaySourceRect_.isEmpty() && !overlayDestRect_.isEmpty()){if(canvas_)canvas_->update();else update();}
}
void GlViewport::setOverlayRegion(QRect sourceRect,QRectF destRectInFrame){
    if(overlaySourceRect_==sourceRect && overlayDestRect_==destRectInFrame)return;
    overlaySourceRect_=sourceRect;
    overlayDestRect_=destRectInFrame;
    if(canvas_)canvas_->update();else update();
}
QRect GlViewport::physicalImageRect() const{
    if(frameSize().isEmpty())return {};
    const double ratio=devicePixelRatioF();
    const int width=qRound(this->width()*ratio),height=qRound(this->height()*ratio);
    double scale=qMin(double(width)/frameSize().width(),double(height)/frameSize().height());
    // Integer enlargement uses physical pixels. Small windows still fit the whole frame.
    if(scaling_==Scaling::Integer && scale>=1)scale=std::floor(scale);
    const int w=qRound(frameSize().width()*scale),h=qRound(frameSize().height()*scale);
    return QRect((width-w)/2,height-h-(height-h)/2,w,h);
}
QRectF GlViewport::imageRect() const{
    const auto rect=physicalImageRect();const auto ratio=devicePixelRatioF();
    return QRectF(rect.x()/ratio,rect.y()/ratio,rect.width()/ratio,rect.height()/ratio);
}
bool GlViewport::imagePoint(QPointF position,QPoint& point,bool clamp) const{
    const auto rect=imageRect();if(rect.isEmpty())return false;
    double x=(position.x()-rect.x())*frameSize().width()/rect.width();
    double y=(position.y()-rect.y())*frameSize().height()/rect.height();
    if(scaling_!=Scaling::Smooth){
        // A pointer identifies a physical display pixel. Nearest presentation
        // samples that pixel's centre, including fractional DPR and fit scales.
        // Mapping its corner instead can pick the adjacent source texel.
        const auto area=physicalImageRect();const auto ratio=devicePixelRatioF();
        // Dividing an integer native position by fractional DPR and multiplying
        // it back can land one ULP below its physical pixel boundary.
        const auto centre=[ratio](double coordinate){return std::floor(std::nextafter(coordinate*ratio,std::numeric_limits<double>::infinity()))+0.5;};
        x=(centre(position.x())-area.x())*frameSize().width()/area.width();
        y=(centre(position.y())-area.y())*frameSize().height()/area.height();
    }
    if(!clamp && (x<0 || y<0 || x>=frameSize().width() || y>=frameSize().height()))return false;
    point={qBound(0,int(std::floor(x)),frameSize().width()-1),qBound(0,int(std::floor(y)),frameSize().height()-1)};return true;
}
void GlViewport::initializeGL(){
    initializeOpenGLFunctions();
    connect(context(),&QOpenGLContext::aboutToBeDestroyed,this,[this]{makeCurrent();release();doneCurrent();},Qt::DirectConnection);
    if(!shader_.addShaderFromSourceCode(QOpenGLShader::Vertex,
        "#version 330 core\nlayout(location=0) in vec2 position;layout(location=1) in vec2 uv;out vec2 texcoord;void main(){gl_Position=vec4(position,0,1);texcoord=uv;}") ||
       !shader_.addShaderFromSourceCode(QOpenGLShader::Fragment,
        "#version 330 core\nin vec2 texcoord;out vec4 color;uniform sampler2D frame;uniform bool smoothScaling;"
        "uniform ivec2 imageOrigin;uniform ivec2 imageExtent;"
        "vec4 pixel(ivec2 p){return texelFetch(frame,clamp(p,ivec2(0),textureSize(frame,0)-1),0);}"
        // Pixel centres and an exact integer quotient define nearest sampling,
        // including ties. Interpolated UVs can fall on either side of a texel
        // boundary after floating-point interpolation on the same GL driver.
        "ivec2 nearestPixel(){uvec2 p=uvec2(ivec2(gl_FragCoord.xy)-imageOrigin);p.y=uint(imageExtent.y)-1u-p.y;"
        "return ivec2(((2u*p+1u)*uvec2(textureSize(frame,0)))/(2u*uvec2(imageExtent)));}"
        "void main(){if(!smoothScaling){color=pixel(nearestPixel());return;}"
        "vec2 p=texcoord*vec2(textureSize(frame,0))-0.5;ivec2 lo=ivec2(floor(p));vec2 f=fract(p);"
        "color=mix(mix(pixel(lo),pixel(lo+ivec2(1,0)),f.x),mix(pixel(lo+ivec2(0,1)),pixel(lo+ivec2(1,1)),f.x),f.y);}") || !shader_.link()){
        error_=shader_.log();return;
    }
    if(!gpuShader_.addShaderFromSourceCode(QOpenGLShader::Vertex,
        "#version 330 core\nlayout(location=0) in vec2 position;layout(location=1) in vec2 uv;out vec2 texcoord;void main(){gl_Position=vec4(position,0,1);texcoord=uv;}") ||
       !gpuShader_.addShaderFromSourceCode(QOpenGLShader::Fragment,
        // Integer textures cannot use GL_LINEAR; filter in the presentation shader only.
        "#version 330 core\nin vec2 texcoord;out vec4 color;uniform usampler2D frame;uniform bool smoothScaling;"
        "uniform ivec2 imageOrigin;uniform ivec2 imageExtent;uniform ivec2 sourceOrigin;uniform ivec2 sourceExtent;"
        "vec4 pixel(ivec2 p){return vec4(texelFetch(frame,clamp(p,sourceOrigin,sourceOrigin+sourceExtent-1),0))/255.0;}"
        "ivec2 nearestPixel(){uvec2 p=uvec2(ivec2(gl_FragCoord.xy)-imageOrigin);p.y=uint(imageExtent.y)-1u-p.y;"
        "return sourceOrigin+ivec2(((2u*p+1u)*uvec2(sourceExtent))/(2u*uvec2(imageExtent)));}"
        "void main(){if(!smoothScaling){color=pixel(nearestPixel());return;}"
        "vec2 p=vec2(sourceOrigin)+texcoord*vec2(sourceExtent)-0.5;ivec2 lo=ivec2(floor(p));vec2 f=fract(p);"
        "color=mix(mix(pixel(lo),pixel(lo+ivec2(1,0)),f.x),mix(pixel(lo+ivec2(0,1)),pixel(lo+ivec2(1,1)),f.x),f.y);}") || !gpuShader_.link()){
        error_=gpuShader_.log();return;
    }
    const float data[]={-1,-1,0,1, 1,-1,1,1, -1,1,0,0, 1,1,1,0};
    vao_.create();vao_.bind();vertices_.create();vertices_.bind();vertices_.allocate(data,sizeof(data));
    shader_.bind();shader_.enableAttributeArray(0);shader_.enableAttributeArray(1);
    shader_.setAttributeBuffer(0,GL_FLOAT,0,2,4*sizeof(float));shader_.setAttributeBuffer(1,GL_FLOAT,2*sizeof(float),2,4*sizeof(float));
    vertices_.release();vao_.release();shader_.release();
    glGenTextures(1,&texture_);glBindTexture(GL_TEXTURE_2D,texture_);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    ready_=true;dirty_=!gpuFrame_.valid();
}
void GlViewport::paintGL(){
    HostTimingTrace trace("viewport-paint");
    const int width=qRound(this->width()*devicePixelRatioF()),height=qRound(this->height()*devicePixelRatioF());
    glViewport(0,0,width,height);glClearColor(0,0,0,1);glClear(GL_COLOR_BUFFER_BIT);
    if(!ready_ || frameSize().isEmpty()){
        if(width>0 && height>0)observePaint({},false);
        return;
    }
    if(gpuFrame_.valid() && framePaintTiming)framePaintTiming(false);
    glActiveTexture(GL_TEXTURE0);
    try {glBindTexture(GL_TEXTURE_2D,gpuFrame_.valid()?gpuFrame_.textureForCurrentContext():texture_);}
    catch(const std::exception& e){acceptance_.fail("GPU paint failed");error_=QString::fromUtf8(e.what());if(recoverGraphics && recoverGraphics())error_.clear();return;}
    if(dirty_){glPixelStorei(GL_UNPACK_ALIGNMENT,1);
        if(textureSize_!=frame_.size()){
            glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,frameSize().width(),frameSize().height(),0,GL_RGBA,GL_UNSIGNED_BYTE,frame_.constBits());textureSize_=frame_.size();
        }else glTexSubImage2D(GL_TEXTURE_2D,0,0,0,frameSize().width(),frameSize().height(),GL_RGBA,GL_UNSIGNED_BYTE,frame_.constBits());
        ++imageUploads_;dirty_=false;}
    const auto rect=physicalImageRect();
    glViewport(rect.x(),height-rect.y()-rect.height(),rect.width(),rect.height());
    auto& shader=gpuFrame_.valid()?gpuShader_:shader_;
    shader.bind();shader.setUniformValue("frame",0);shader.setUniformValue("smoothScaling",scaling_==Scaling::Smooth);
    glUniform2i(shader.uniformLocation("imageOrigin"),rect.x(),height-rect.y()-rect.height());
    glUniform2i(shader.uniformLocation("imageExtent"),rect.width(),rect.height());
    if(gpuFrame_.valid()){
        glUniform2i(shader.uniformLocation("sourceOrigin"),0,0);
        glUniform2i(shader.uniformLocation("sourceExtent"),frameSize().width(),frameSize().height());
    }
    vao_.bind();glDrawArrays(GL_TRIANGLE_STRIP,0,4);vao_.release();shader.release();
    if(gpuFrame_.valid())try {gpuFrame_.samplingComplete();}
    catch(const std::exception& e){acceptance_.fail("GPU paint failed");error_=QString::fromUtf8(e.what());if(recoverGraphics && recoverGraphics())error_.clear();return;}
    if(gpuFrame_.valid() && overlayFrame_.valid() && !overlaySourceRect_.isEmpty() && !overlayDestRect_.isEmpty()){
        const QRect clippedSrc=overlaySourceRect_.intersected(QRect(QPoint(0,0),overlayFrame_.size()));
        if(!clippedSrc.isEmpty()){
            const double sx=double(rect.width())/double(frameSize().width());
            const double sy=double(rect.height())/double(frameSize().height());
            const int dx=rect.x()+qRound(overlayDestRect_.x()*sx);
            const int dyTop=rect.y()+qRound(overlayDestRect_.y()*sy);
            const int dw=qMax(1,qRound(overlayDestRect_.width()*sx));
            const int dh=qMax(1,qRound(overlayDestRect_.height()*sy));
            const int glY=height-dyTop-dh;
            try {
                glBindTexture(GL_TEXTURE_2D,overlayFrame_.textureForCurrentContext());
                glViewport(dx,glY,dw,dh);
                gpuShader_.bind();gpuShader_.setUniformValue("frame",0);gpuShader_.setUniformValue("smoothScaling",scaling_==Scaling::Smooth);
                glUniform2i(gpuShader_.uniformLocation("imageOrigin"),dx,glY);
                glUniform2i(gpuShader_.uniformLocation("imageExtent"),dw,dh);
                glUniform2i(gpuShader_.uniformLocation("sourceOrigin"),clippedSrc.x(),clippedSrc.y());
                glUniform2i(gpuShader_.uniformLocation("sourceExtent"),clippedSrc.width(),clippedSrc.height());
                vao_.bind();glDrawArrays(GL_TRIANGLE_STRIP,0,4);vao_.release();gpuShader_.release();
                overlayFrame_.samplingComplete();
            } catch(const std::exception&){}
        }
    }
    if(frameOverlay && acceptanceGeneration_ && frameNonce_){QPainter painter(canvas_);frameOverlay(painter);}
    const bool referenceSample=acceptanceGeneration_ && acceptanceGeneration_<=referenceWorldLimit_ &&
        acceptanceGeneration_>lastReferenceHashGeneration_;
    if(acceptance_.enabled() && (referenceHashes_ ? gpuFrame_.valid() && referenceSample :
        gpuFrame_.valid() || (acceptanceImages_ && !frame_.isNull()))){
        QImage observed(width,height,QImage::Format_RGBA8888);
        {HostTimingTrace readback("acceptance-readback");glReadPixels(0,0,width,height,GL_RGBA,GL_UNSIGNED_BYTE,observed.bits());}
        if(glGetError()!=GL_NO_ERROR)acceptance_.fail("Paint readback failed");
        else {
            observePaint(observed.transformed(QTransform().scale(1,-1)));
            if(referenceHashes_)lastReferenceHashGeneration_=acceptanceGeneration_;
        }
    }else observePaint({});
    if(gpuFrame_.valid() && error_.isEmpty() && framePaintTiming)framePaintTiming(true);
}

void GlViewport::observePaint(const QImage& image,bool frameDrawn){
    HostTimingTrace trace("acceptance-paint");
    // Presentation readiness belongs to the painted frame, independently of
    // optional pixel recording. Assignment alone never advances swapped state.
    frameDrawn=frameDrawn && !frameSize().isEmpty();
    QJsonObject identity;
    if(frameDrawn && gpuFrame_.valid() && acceptanceState)identity=acceptanceState();
    ++acceptancePaint_;
    const auto world=identity.constFind("world");
    acceptanceWorldPainted_=frameDrawn?(world==identity.constEnd()?acceptanceGeneration_:world->toString().toULongLong()):0;
    if(acceptanceWorldPainted_)WatchdogHostFault::afterWorldPaint(this);
    if(!acceptance_.enabled())return;
    const auto area=physicalImageRect();
    QJsonObject row{{"paint",QString::number(acceptancePaint_)},{"lease",QString::number(acceptanceLease_)},{"world",QString::number(acceptanceWorldPainted_)},
        {"width",qRound(width()*devicePixelRatioF())},{"height",qRound(height()*devicePixelRatioF())},{"frame_width",frameSize().width()},{"frame_height",frameSize().height()},
        {"left",area.x()},{"top",area.y()},{"image_width",area.width()},{"image_height",area.height()},
        {"transport",raster_?"raster":"opengl"},{"gpu_read_complete",!raster_ && !image.isNull()},{"scaling",int(scaling_)},
        {"native_gpu_frame",gpuFrame_.valid()},{"pixels_captured",!image.isNull()},
        {"presentation_owner","dedicated"},{"immutable_lease",true}};
    if(acceptanceImages_)row["image"]=QString::number(acceptanceImage_);
    for(auto i=identity.begin();i!=identity.end();++i)row[i.key()]=i.value();
    if(frameDrawn && gpuFrame_.valid() && row["lease"].toString()=="0")acceptance_.fail("Native paint source identity missing");
    const QByteArrayView pixels(reinterpret_cast<const char*>(image.constBits()),image.sizeInBytes());
    if(referenceHashes_){
        row["pixels_captured"]=false;
        if(!image.isNull())
            row["viewport_sha256"]=QString::fromLatin1(QCryptographicHash::hash(pixels,QCryptographicHash::Sha256).toHex());
        acceptance_.append("paint",row);
    }else acceptance_.append("paint",row,pixels.toByteArray());
}
NativeRenderTarget viewportRenderTarget(GlViewport& v){
    NativeRenderTarget target{[&v]{return v.ready();},[&v]{return v.context();},
        [&v](auto frame){v.setGpuFrame(std::move(frame));},[&v]{return v.error();},nullptr};
    target.observeAcceptance=[&v](auto observer,const void* owner){v.acceptanceOwner=owner;v.acceptanceState=std::move(observer);};
    target.releaseAcceptance=[&v](const void* owner){if(v.acceptanceOwner==owner){v.acceptanceOwner=nullptr;v.acceptanceState={};}};
    return target;
}
