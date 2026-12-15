#include "viewport_presentation.hpp"
#include <QApplication>
#include <QComboBox>
#include <QCursor>
#include <QKeyEvent>
#include <QLabel>
#include <QLayout>
#include <QPushButton>
#include <QScreen>
#include "host_timing_trace.hpp"
#include <QSignalBlocker>
#include <QToolBar>
#include <QTimer>

ViewportPresentation::ViewportPresentation(QWidget& window,GlViewport& viewport,PresentationOptions options)
    :QObject(&window),window_(window),viewport_(viewport),startFullscreen_(options.fullscreen){
    viewport_.setScaling(options.scaling);
    fpsLabel_=new QLabel(&viewport_);
    fpsLabel_->setObjectName("viewportFps");
    fpsLabel_->setAttribute(Qt::WA_TransparentForMouseEvents);
    fpsLabel_->setFocusPolicy(Qt::NoFocus);
    fpsLabel_->setStyleSheet("QLabel { color: white; background: rgba(0, 0, 0, 190); padding: 4px 8px; border-radius: 3px; }");
    fpsLabel_->setToolTip("FPS: displayed frames per second. Gameplay FPS: engine gameplay advances per second.");
    fpsLabel_->move(12,12);fpsLabel_->hide();
    fpsTimer_.setInterval(1000);
    connect(&fpsTimer_,&QTimer::timeout,this,&ViewportPresentation::updateFps);
    creatureLabel_=new QLabel(&viewport_);
    creatureLabel_->setObjectName("creatureHoverTitle");
    creatureLabel_->setTextFormat(Qt::PlainText);
    creatureLabel_->setAttribute(Qt::WA_TransparentForMouseEvents);
    creatureLabel_->setFocusPolicy(Qt::NoFocus);
    creatureLabel_->setStyleSheet("QLabel { color: #fff5d6; background: rgba(18, 14, 10, 220); border: 1px solid #8c7955; border-radius: 3px; padding: 3px 6px; font-size: 12px; }");
    creatureLabel_->hide();hoverTimer_.setInterval(50);
    pausedLabel_=new QLabel("PAUSED",&viewport_);
    pausedLabel_->setObjectName("viewportPausedBanner");
    pausedLabel_->setTextFormat(Qt::PlainText);
    pausedLabel_->setAttribute(Qt::WA_TransparentForMouseEvents);
    pausedLabel_->setFocusPolicy(Qt::NoFocus);
    pausedLabel_->setStyleSheet("QLabel { color: #ffe8a3; background: rgba(16, 18, 26, 215); border: 1px solid #bd9954; border-radius: 5px; padding: 6px 18px; font-size: 15px; font-weight: 700; letter-spacing: 2px; }");
    pausedLabel_->hide();
    connect(&hoverTimer_,&QTimer::timeout,this,&ViewportPresentation::updateHover);hoverTimer_.start();
    // Application filters run before InputForwarder, including its ShortcutOverride handling.
    qApp->installEventFilter(this);
    connect(&viewport_,&GlViewport::frameSwapped,this,[this]{
        if(fpsEnabled_ && hasFrame()){
            if(!fpsClock_.isValid())fpsClock_.start();
            ++fpsFrames_;
        }
        if(fullscreenActive_)scheduleChromeUpdate();
    });
}
ViewportPresentation::~ViewportPresentation(){qApp->removeEventFilter(this);delete fpsLabel_;delete creatureLabel_;delete pausedLabel_;}
void ViewportPresentation::layoutPausedBanner(){
    if(!pausedLabel_)return;
    if(!pausedBannerVisible_||!hasFrame()){pausedLabel_->hide();return;}
    pausedLabel_->adjustSize();
    const QRectF img=viewport_.imageRect();
    const int cx=img.isEmpty()?viewport_.width()/2:qRound(img.center().x());
    const int top=img.isEmpty()?18:qRound(img.top())+18;
    const int x=qBound(0,cx-pausedLabel_->width()/2,qMax(0,viewport_.width()-pausedLabel_->width()));
    const int y=qBound(0,top,qMax(0,viewport_.height()-pausedLabel_->height()));
    pausedLabel_->move(x,y);pausedLabel_->show();pausedLabel_->raise();
}
void ViewportPresentation::setPausedBannerVisible(bool visible){
    if(pausedBannerVisible_==visible && (!visible || (pausedLabel_ && pausedLabel_->isVisible())))return;
    pausedBannerVisible_=visible;
    layoutPausedBanner();
}
void ViewportPresentation::resetHover(){
    hover_.reset();hoverClock_.invalidate();hoverPublication_.invalidate();creatureLabel_->hide();
}
void ViewportPresentation::setCreatureTitlesVisible(bool enabled){
    creatureTitlesVisible_=enabled;resetHover();
}
int ViewportPresentation::loadCursorsFromDirectory(const QString& directory){
    loadedCursors_=cursorPresenter_.loadFromDirectory(directory);
    return loadedCursors_;
}
void ViewportPresentation::setRichHoverActive(bool active){
    richHoverActive_=active;
    if(active && creatureLabel_)creatureLabel_->hide();
}
void ViewportPresentation::setNativeCursorEnabled(bool enabled){
    nativeCursorEnabled_=enabled;
    if(!nativeCursorEnabled_)cursorPresenter_.reset(viewport_);
    else updateNativeCursor();
}
void ViewportPresentation::setEdgeScrollDirection(int dx,int dy){
    const std::pair<int,int> next{dx<0?-1:(dx>0?1:0),dy<0?-1:(dy>0?1:0)};
    if(edgeScrollDirection_==next)return;
    edgeScrollDirection_=next;
    updateNativeCursor();
}
void ViewportPresentation::updateNativeCursor(){
    if(!nativeCursorEnabled_){cursorPresenter_.reset(viewport_);return;}
    const bool active=hasFrame()&&viewport_.isVisible();
    const auto state=active&&cursorShape?cursorShape():std::nullopt;
    cursorPresenter_.apply(viewport_,state,edgeScrollDirection_,active);
}
void ViewportPresentation::updateHover(){
    updateNativeCursor();
    const QPoint cursor=viewport_.mapFromGlobal(QCursor::pos());QPoint imagePoint;
    const auto hit=creatureHover?creatureHover():std::nullopt;
    const bool decoupled=decoupledHover && decoupledHover();
    if(richHoverActive_||!creatureTitlesVisible_||!hasFrame()||!window_.isActiveWindow()||QApplication::mouseButtons()!=Qt::NoButton||
       !viewport_.imagePoint(cursor,imagePoint)||!hit||(!decoupled && imagePoint!=hit->point)){resetHover();return;}
    if(!hover_||!hover_->sameCreature(*hit)||(cursor-hoverOrigin_).manhattanLength()>6){
        hover_=hit;hoverOrigin_=cursor;hoverClock_.start();hoverPublication_.start();creatureLabel_->hide();
    }else if(hit->sequence!=hover_->sequence){hover_=hit;hoverPublication_.restart();}
    if(hoverPublication_.elapsed()>250){creatureLabel_->hide();hoverClock_.restart();return;}
    if(hoverClock_.elapsed()<1000)return;
    const QString title=creatureTypeTitle(hit->type);if(title.isEmpty()){resetHover();return;}
    creatureLabel_->setText(title);creatureLabel_->adjustSize();
    int x=cursor.x()+14,y=cursor.y()+20;
    if(y+creatureLabel_->height()>viewport_.height())y=cursor.y()-creatureLabel_->height()-8;
    x=qBound(0,x,qMax(0,viewport_.width()-creatureLabel_->width()));
    y=qBound(0,y,qMax(0,viewport_.height()-creatureLabel_->height()));
    creatureLabel_->move(x,y);creatureLabel_->show();creatureLabel_->raise();
}
void ViewportPresentation::addControls(QToolBar& toolbar){
    toolbar.addSeparator();
    fullscreenButton_=new QPushButton("Fullscreen",&toolbar);
    fullscreenButton_->setObjectName("fullscreenButton");fullscreenButton_->setCheckable(true);
    fullscreenButton_->setToolTip("Toggle fullscreen (F9)");
    connect(fullscreenButton_,&QPushButton::clicked,this,&ViewportPresentation::setFullscreen);
    toolbar.addWidget(fullscreenButton_);setFullscreen(window_.isFullScreen());
    toolbar.addWidget(new QLabel(" Scaling: ",&toolbar));
    auto* choices=new QComboBox(&toolbar);choices->setObjectName("viewportScaling");
    choices->addItem("Fit (sharp)",int(GlViewport::Scaling::Sharp));
    choices->addItem("Fit (smooth)",int(GlViewport::Scaling::Smooth));
    choices->addItem("Integer (sharp)",int(GlViewport::Scaling::Integer));
    choices->setCurrentIndex(int(viewport_.scaling()));
    choices->setToolTip("Scale the displayed image; game resolution stays unchanged.");
    connect(choices,&QComboBox::currentIndexChanged,this,[this,choices]{viewport_.setScaling(GlViewport::Scaling(choices->currentData().toInt()));});
    toolbar.addWidget(choices);
    fpsButton_=new QPushButton("Show FPS",&toolbar);
    fpsButton_->setObjectName("showFpsButton");fpsButton_->setCheckable(true);
    fpsButton_->setChecked(fpsEnabled_);
    fpsButton_->setToolTip("Toggle viewport FPS display (F10)");
    connect(fpsButton_,&QPushButton::toggled,this,&ViewportPresentation::setFpsVisible);
    toolbar.addWidget(fpsButton_);
}
bool ViewportPresentation::hasFrame() const{
    return viewport_.isVisible() && viewport_.ready() && !viewport_.frameSize().isEmpty() && viewport_.error().isEmpty();
}
void ViewportPresentation::resetFps(){
    fpsFrames_=0;fpsClock_.invalidate();gameplayPrevious_.reset();
    fpsLabel_->setText("FPS: —\nGameplay FPS: —");fpsLabel_->adjustSize();
}
void ViewportPresentation::setFpsVisible(bool enabled){
    fpsEnabled_=enabled;resetFps();
    if(enabled){fpsTimer_.start();updateFps();}else{fpsTimer_.stop();fpsLabel_->hide();}
    if(fpsButton_){const QSignalBlocker blocker(fpsButton_);fpsButton_->setChecked(enabled);}
}
void ViewportPresentation::updateFps(){
    if(!fpsEnabled_)return;
    if(!hasFrame()){resetFps();fpsLabel_->hide();return;}
    const auto gameplay=gameplayProgress?gameplayProgress():std::nullopt;
    QString display="—",gameplayDisplay="—";
    if(fpsClock_.isValid()){
        const auto elapsed=fpsClock_.elapsed();
        if(elapsed>0){
            display=QString::number(1000.0*fpsFrames_/elapsed,'f',1);
            if(gameplay && gameplayPrevious_ && gameplay->epoch==gameplayPrevious_->epoch)
                gameplayDisplay=QString::number(1000.0*std::uint32_t(gameplay->ticks-gameplayPrevious_->ticks)/elapsed,'f',1);
        }
    }
    gameplayPrevious_=gameplay;
    fpsLabel_->setText(QString("FPS: %1\nGameplay FPS: %2").arg(display,gameplayDisplay));fpsLabel_->adjustSize();
    fpsFrames_=0;fpsClock_.start();fpsLabel_->show();fpsLabel_->raise();
}
void ViewportPresentation::hideInFullscreen(QWidget& widget){chrome_.push_back({&widget,false});}
void ViewportPresentation::show(){window_.show();if(startFullscreen_)setFullscreen(true);}
void ViewportPresentation::updateChrome(){
    if(!fullscreenActive_)return;
    // Native commands show an empty GL widget to initialize its context before the first frame.
    const bool haveFrame=hasFrame();
    bool changed=false;
    for(auto& item:chrome_)if(item.widget){const bool hidden=haveFrame || item.hidden;
        if(item.widget->isHidden()!=hidden){item.widget->setHidden(hidden);changed=true;}}
    if(changed)repaintQueued_=true;
}
void ViewportPresentation::scheduleChromeUpdate(bool repaint){
    repaintQueued_|=repaint;
    if(chromeUpdateQueued_)return;
    chromeUpdateQueued_=true;
    // Defer layout mutations until Qt finishes showing/resizing/compositing the GL widget.
    QTimer::singleShot(0,this,[this]{chromeUpdateQueued_=false;
        const bool repaint=repaintQueued_;repaintQueued_=false;updateChrome();
        if(repaint || repaintQueued_){repaintQueued_=false;
            // The new framebuffer size must follow the settled widget layout.
            QTimer::singleShot(0,this,[this]{
                if(window_.layout())window_.layout()->activate();
                auto* parent=viewport_.parentWidget();if(parent && parent->layout())parent->layout()->activate();
                viewport_.repaint();window_.update();});
        }});
}
void ViewportPresentation::setFullscreen(bool enabled){
    HostTimingTrace trace("fullscreen-transition");
    if(enabled!=window_.isFullScreen()){
        if(enabled){
            previousGeometry_=window_.geometry();previousState_=window_.windowState();
            for(auto& item:chrome_)if(item.widget)item.hidden=item.widget->isHidden();
            fullscreenActive_=true;
            // A bare X11 server can acknowledge the fullscreen state without
            // a window manager resizing the native window. Use Qt's logical
            // screen rectangle before entering fullscreen to preserve its state.
            // Cached normal geometry still owns restoration.
            if(auto* screen=window_.screen())window_.setGeometry(screen->geometry());
            window_.showFullScreen();
        }else{
            fullscreenActive_=false;window_.showNormal();
            for(auto& item:chrome_)if(item.widget)item.widget->setVisible(!item.hidden);
            window_.setGeometry(previousGeometry_);window_.setWindowState(previousState_);
        }
        if(viewport_.isVisible())viewport_.setFocus(Qt::OtherFocusReason);
        scheduleChromeUpdate(true);
    }
    if(fullscreenButton_){const QSignalBlocker blocker(fullscreenButton_);
        fullscreenButton_->setChecked(enabled);fullscreenButton_->setText(enabled?"Exit fullscreen":"Fullscreen");}
}
bool ViewportPresentation::eventFilter(QObject* object,QEvent* event){
    if((object==&viewport_&&(event->type()==QEvent::Leave||event->type()==QEvent::Hide||event->type()==QEvent::Resize||event->type()==QEvent::MouseButtonPress||event->type()==QEvent::Wheel))||
       (object==&window_&&event->type()==QEvent::WindowDeactivate)){
        resetHover();
        if(event->type()==QEvent::Leave||event->type()==QEvent::Hide||event->type()==QEvent::WindowDeactivate){
            edgeScrollDirection_={0,0};
            cursorPresenter_.reset(viewport_);
        }
        if(object==&viewport_ && (event->type()==QEvent::Resize || event->type()==QEvent::Hide))layoutPausedBanner();
    }
    if(object==&viewport_ && (event->type()==QEvent::Show || event->type()==QEvent::Hide)){
        scheduleChromeUpdate();
        if(fpsEnabled_){resetFps();fpsLabel_->hide();}
    }
    if(object==&window_ && event->type()==QEvent::WindowStateChange)scheduleChromeUpdate(true);
    if(event->type()!=QEvent::ShortcutOverride && event->type()!=QEvent::KeyPress && event->type()!=QEvent::KeyRelease)return false;
    const auto* widget=qobject_cast<QWidget*>(object);
    if(!widget || widget->window()!=&window_)return false;
    const auto* key=static_cast<QKeyEvent*>(event);
    if((key->key()!=Qt::Key_F9 && key->key()!=Qt::Key_F10) || key->modifiers()!=Qt::NoModifier)return false;
    if(event->type()==QEvent::KeyPress && !key->isAutoRepeat()){
        if(key->key()==Qt::Key_F9)setFullscreen(!window_.isFullScreen());
        else setFpsVisible(!fpsEnabled_);
    }
    event->accept();return true;
}
