#include "viewport_presentation.hpp"
#include "gameplay_fps_channel.hpp"
#include "creature_hover_channel.hpp"
#include <QCursor>
#include <QMouseEvent>
#include "blit.hpp"
#include <QApplication>
#include <QComboBox>
#include <QDockWidget>
#include <QKeyEvent>
#include <QMainWindow>
#include <QLabel>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QScreen>
#include <QTimer>
#include <QVBoxLayout>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSurfaceFormat>
#include <QToolBar>
#include <QTemporaryDir>
#include <cmath>
#include <cstdio>
#include <stdexcept>

namespace {
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
unsigned comparisons=0;
unsigned onscreenComparisons=0;
std::uint64_t inputPixels=0;
void settle(){QEventLoop loop;QTimer::singleShot(100,&loop,&QEventLoop::quit);loop.exec();}
template<class Pred>
void waitUntil(Pred&& pred,int timeoutMs=2000){
    QElapsedTimer timer;timer.start();
    while(!pred() && timer.elapsed()<timeoutMs){QCoreApplication::processEvents(QEventLoop::AllEvents,20);}
}
void screenCompare(QMainWindow& window,GlViewport& viewport,QColor expected){
    settle();const auto screenshot=window.screen()->grabWindow(window.winId()).toImage();
    require(!screenshot.isNull(),"Cannot capture composited window");
    const auto origin=viewport.mapTo(&window,QPoint());const auto rect=viewport.imageRect();
    const double ratio=screenshot.devicePixelRatio();
    for(double fraction:{0.25,0.5,0.75}){
        const QPoint pixel(qRound((origin.x()+rect.x()+rect.width()*fraction)*ratio),qRound((origin.y()+rect.y()+rect.height()*fraction)*ratio));
        require(screenshot.rect().contains(pixel),"Screen sample outside window");
        const auto color=screenshot.pixelColor(pixel);
        if(color!=expected){
            screenshot.save("working/tests/viewport-presentation/black-composited.png");
            const auto framebuffer=viewport.grabFramebuffer();framebuffer.save("working/tests/viewport-presentation/black-framebuffer.png");
            std::fprintf(stderr,"Composited pixel %d,%d: %08x expected %08x, screenshot %dx%d DPR %.2f, window %dx%d at %d,%d, viewport %dx%d FBO %dx%d, error %s\n",pixel.x(),pixel.y(),color.rgba(),expected.rgba(),screenshot.width(),screenshot.height(),ratio,window.width(),window.height(),window.x(),window.y(),viewport.width(),viewport.height(),framebuffer.width(),framebuffer.height(),qPrintable(viewport.error()));
            throw std::runtime_error("Composited window is black or stale");}
    }
    ++onscreenComparisons;
}
void startupAndStreaming(){
    require(QApplication::primaryScreen()->geometry().width()>=1000 && QApplication::primaryScreen()->geometry().height()>=800,"Onscreen fullscreen checks require a larger virtual display");
    QMainWindow window;auto* container=new QWidget(&window);auto* layout=new QVBoxLayout(container);layout->setContentsMargins(0,0,0,0);container->setMinimumSize(800,600);
    auto* placeholder=new QLabel("Waiting for native frame",container);layout->addWidget(placeholder);
    auto* viewport=new GlViewport(container);layout->addWidget(viewport);viewport->hide();window.setCentralWidget(container);
    auto* toolbar=window.addToolBar("Game");toolbar->setMovable(false);
    auto* log=new QDockWidget("Launch log",&window);log->setWidget(new QPlainTextEdit(log));window.addDockWidget(Qt::BottomDockWidgetArea,log);
    ViewportPresentation controls(window,*viewport,{GlViewport::Scaling::Smooth,true});controls.addControls(*toolbar);controls.hideInFullscreen(*toolbar);controls.hideInFullscreen(*log);
    window.resize(900,750);controls.show();settle();require(window.isFullScreen(),"Fullscreen state was lost after resizing");require(!toolbar->isHidden(),"Startup fullscreen hid launch controls");
    require(window.geometry()==window.screen()->geometry(),"Fullscreen window does not cover its actual screen");
    viewport->show();settle();require(viewport->ready(),"Empty native viewport did not initialize");
    require(!toolbar->isHidden() && !log->isHidden(),"Blank native viewport hid launch controls");
    mnm::render::GlBlitter renderer(viewport->context());const auto surface=renderer.create({4,3,std::vector<std::uint32_t>(12,0x1f437f)},{24,{0xff0000,0xff00,0xff}});
    viewport->setGpuFrame(renderer.presentGpu(surface));placeholder->hide();
    waitUntil([&]{return toolbar->isHidden() && log->isHidden();});
    screenCompare(window,*viewport,QColor(31,67,127));require(toolbar->isHidden() && log->isHidden(),"Ready frame did not hide fullscreen chrome");
    QColor previous(31,67,127);
    for(unsigned i=0;i<8;++i){
        controls.setFullscreen(i%2==0);require(window.isFullScreen()==(i%2==0),"Fullscreen toggle state mismatch");screenCompare(window,*viewport,previous);
        if(window.isFullScreen())require(window.geometry()==window.screen()->geometry(),"Fullscreen toggle does not cover its actual screen");
        const QColor color(17+i*13,41+i*9,91+i*7);
        renderer.update(surface,0,0,{4,3,std::vector<std::uint32_t>(12,(color.red()<<16)|(color.green()<<8)|color.blue())});
        viewport->setGpuFrame(renderer.presentGpu(surface));screenCompare(window,*viewport,color);
        previous=color;
    }
    controls.setFullscreen(true);viewport->setGpuFrame({});settle();
    require(!toolbar->isHidden() && !log->isHidden(),"Empty frame left fullscreen UI black");
}
void compare(GlViewport& viewport,const QImage& source){
    QApplication::processEvents();viewport.repaint();const auto output=viewport.grabFramebuffer();
    require(viewport.ready() && viewport.error().isEmpty(),"OpenGL presentation failed");
    double scale=std::min(double(output.width())/source.width(),double(output.height())/source.height());
    if(viewport.scaling()==GlViewport::Scaling::Integer && scale>=1)scale=std::floor(scale);
    const int w=qRound(source.width()*scale),h=qRound(source.height()*scale);
    const int left=(output.width()-w)/2,top=(output.height()-h+1)/2;
    const auto rect=viewport.imageRect();const auto ratio=viewport.devicePixelRatioF();
    require(qRound(rect.x()*ratio)==left && qRound(rect.y()*ratio)==top && qRound(rect.width()*ratio)==w && qRound(rect.height()*ratio)==h,"Input and framebuffer rectangles diverged");
    for(int y=0;y<output.height();++y)for(int x=0;x<output.width();++x){
        double expected[4]={0,0,0,255};
        if(x>=left && x<left+w && y>=top && y<top+h){
            const double sx=(x-left+0.5)*source.width()/w,sy=(y-top+0.5)*source.height()/h;
            if(viewport.scaling()==GlViewport::Scaling::Smooth){
                const int x0=int(std::floor(sx-0.5)),y0=int(std::floor(sy-0.5));
                const double fx=sx-0.5-x0,fy=sy-0.5-y0;
                for(auto& channel:expected)channel=0;
                for(int dy=0;dy<2;++dy)for(int dx=0;dx<2;++dx){
                    const auto color=source.pixelColor(qBound(0,x0+dx,source.width()-1),qBound(0,y0+dy,source.height()-1));
                    const int channels[]={color.red(),color.green(),color.blue(),color.alpha()};
                    const double weight=(dx?fx:1-fx)*(dy?fy:1-fy);
                    for(int c=0;c<4;++c)expected[c]+=weight*channels[c];
                }
            }else{
                const auto color=source.pixelColor(std::min(int(sx),source.width()-1),std::min(int(sy),source.height()-1));
                expected[0]=color.red();expected[1]=color.green();expected[2]=color.blue();expected[3]=color.alpha();
            }
        }
        const auto color=output.pixelColor(x,y);const int channels[]={color.red(),color.green(),color.blue(),color.alpha()};
        const int tolerance=viewport.scaling()==GlViewport::Scaling::Smooth?1:0;
        for(int c=0;c<4;++c)if(std::abs(channels[c]-qRound(expected[c]))>tolerance){
            std::fprintf(stderr,"Pixel mismatch at %d,%d channel %d: %d vs %.3f\n",x,y,c,channels[c],expected[c]);
            throw std::runtime_error("Framebuffer disagrees with independent scaling oracle");
        }
        // Dense complete X/Y axes cover every rounding boundary; the interior
        // grid also checks paired coordinates. Sample three positions within
        // each physical pixel against actual GPU output, not another mapPoint.
        if(viewport.scaling()!=GlViewport::Scaling::Smooth &&
           (x==left || y==top || x==left+w-1 || y==top+h-1 || (x%37==0 && y%37==0))){
            for(const double fraction:{0.0,0.25,0.75}){
                QPoint picked;
                const bool inside=x>=left && x<left+w && y>=top && y<top+h;
                const bool admitted=viewport.imagePoint({(x+fraction)/ratio,(y+fraction)/ratio},picked);
                if(admitted!=inside){
                    std::fprintf(stderr,"Input border at physical %d,%d fraction %.2f DPR %.2f, logical %.17g,%.17g; image %d,%d %dx%d; admitted %d expected %d\n",x,y,fraction,ratio,(x+fraction)/ratio,(y+fraction)/ratio,left,top,w,h,int(admitted),int(inside));
                    throw std::runtime_error("Physical input and image borders diverged");
                }
                if(inside && source.pixelColor(picked)!=color){
                    std::fprintf(stderr,"Input picks %d,%d (%08x), framebuffer pixel %d,%d displays %08x; source %dx%d, image %d,%d %dx%d, DPR %.2f\n",picked.x(),picked.y(),source.pixelColor(picked).rgba(),x,y,color.rgba(),source.width(),source.height(),left,top,w,h,ratio);
                    throw std::runtime_error("Input picks a different source pixel from the displayed framebuffer");
                }
                ++inputPixels;
            }
        }
    }
    QPoint point;
    for(const auto logical: {QPoint(0,0),QPoint(source.width()/2,source.height()/2),QPoint(source.width()-1,source.height()-1)}){
        const QPointF position(rect.x()+(logical.x()+0.5)*rect.width()/source.width(),rect.y()+(logical.y()+0.5)*rect.height()/source.height());
        require(viewport.imagePoint(position,point),"Visible input point refused");
        if(viewport.scaling()==GlViewport::Scaling::Smooth)require(point==logical,"Smooth logical input coordinates changed");
        else require(source.pixelColor(point)==output.pixelColor(int(std::floor(position.x()*ratio)),int(std::floor(position.y()*ratio))),"Fractional input differs from displayed pixel");
    }
    require(!viewport.imagePoint({rect.right()+0.1,rect.center().y()},point),"Right border admitted");
    require(viewport.imagePoint({rect.right()+10,rect.bottom()+10},point,true) && point==QPoint(source.width()-1,source.height()-1),"Drag clamp changed");
    ++comparisons;
}
struct KeyObserver:QObject {
    unsigned presses=0,releases=0,fullscreenKeys=0,fpsKeys=0;
    bool eventFilter(QObject*,QEvent* event) override {
        if(event->type()==QEvent::KeyPress || event->type()==QEvent::KeyRelease){
            if(static_cast<QKeyEvent*>(event)->key()==Qt::Key_F9)++fullscreenKeys;
            if(static_cast<QKeyEvent*>(event)->key()==Qt::Key_F10)++fpsKeys;
            if(event->type()==QEvent::KeyPress)++presses;else ++releases;
            return true;
        }
        return false;
    }
};
void fpsOverlay(){
    QTemporaryDir directory;require(directory.isValid(),"Gameplay diagnostic temporary directory");
    GameplayFpsChannel gameplay;const auto path=directory.filePath("channel.bin.gameplay");
    require(gameplay.create(path) && !gameplay.progress(),"Unobserved gameplay must be unavailable");
    QFile producer(path);require(producer.open(QIODevice::ReadWrite),"Cannot open gameplay producer");
    auto* words=reinterpret_cast<std::uint32_t*>(producer.map(0,MNM_GAMEPLAY_FPS_BYTES));
    require(words,"Cannot map gameplay producer");
    std::uint32_t previous=0,counter=0xfffffffeu;int observed=0;
    mnm_gameplay_fps_publish(words,counter,counter+1,&previous,&observed);++counter;
    mnm_gameplay_fps_publish(words,counter,0,&previous,&observed);counter=0;
    require(gameplay.progress() && gameplay.progress()->ticks==2,"World counter wrap lost gameplay ticks");
    mnm_gameplay_fps_publish(words,0,0,&previous,&observed);
    require(gameplay.progress()->ticks==2,"Non-advancing World counted as gameplay");
    mnm_gameplay_fps_publish(words,0,500,&previous,&observed);counter=500;
    require(gameplay.progress()->ticks==2 && gameplay.progress()->epoch==1,"Unknown counter jump inflated gameplay");
    __atomic_store_n(words+4,1,__ATOMIC_RELEASE);require(!gameplay.progress(),"Torn gameplay snapshot admitted");
    __atomic_store_n(words+4,0,__ATOMIC_RELEASE);
    words[2]=2;require(!gameplay.progress(),"Unknown gameplay version admitted");words[2]=1;
    words[6]=0xffffffffu;
    mnm_gameplay_fps_publish(words,counter,counter+1,&previous,&observed);++counter;
    require(gameplay.progress()->ticks==0,"Cumulative gameplay counter wrap changed");
    QMainWindow window;auto* viewport=new GlViewport(&window);window.setCentralWidget(viewport);
    auto* toolbar=window.addToolBar("Presentation");
    KeyObserver observer;viewport->installEventFilter(&observer);
    ViewportPresentation controls(window,*viewport);controls.addControls(*toolbar);controls.hideInFullscreen(*toolbar);
    controls.gameplayProgress=[&]{return gameplay.progress();};
    QTimer ticks;ticks.setInterval(50);QObject::connect(&ticks,&QTimer::timeout,&window,[&]{mnm_gameplay_fps_publish(words,counter,counter+1,&previous,&observed);++counter;});ticks.start();
    window.resize(900,750);controls.show();settle();
    auto* button=toolbar->findChild<QPushButton*>("showFpsButton");
    auto* label=viewport->findChild<QLabel*>("viewportFps");
    require(button && label && !button->isChecked() && label->isHidden(),"FPS must start disabled");
    require(label->testAttribute(Qt::WA_TransparentForMouseEvents) && label->focusPolicy()==Qt::NoFocus,"FPS overlay intercepts input");
    button->click();settle();require(label->isHidden(),"FPS appeared without a frame");
    QImage image(32,24,QImage::Format_RGBA8888);image.fill(QColor(31,67,127));viewport->setFrame(image);
    QTimer frames;frames.setInterval(20);QObject::connect(&frames,&QTimer::timeout,viewport,[viewport,image]{viewport->setFrame(image);});frames.start();
    auto wait=[](int ms){QEventLoop loop;QTimer::singleShot(ms,&loop,&QEventLoop::quit);loop.exec();};
    wait(2200);
    auto displayRate=[&](bool* numeric){return label->text().section('\n',0,0).mid(5).toDouble(numeric);};
    auto gameplayRate=[&](bool* numeric){return label->text().section('\n',1,1).mid(14).toDouble(numeric);};
    bool numeric=false;const auto rate=displayRate(&numeric);
    require(label->isVisible() && numeric && rate>15 && rate<100,"FPS did not follow timed viewport presentation");
    const auto gameplayRateValue=gameplayRate(&numeric);
    require(numeric && gameplayRateValue>12 && gameplayRateValue<27,"Gameplay FPS did not follow engine ticks");
    require(viewport->rect().contains(label->geometry()),"FPS overlay is outside viewport");
    const auto screenshot=window.screen()->grabWindow(window.winId()).toImage();
    require(!screenshot.isNull(),"Cannot capture FPS overlay");
    const auto origin=label->mapTo(&window,QPoint());const auto ratio=screenshot.devicePixelRatio();
    unsigned textPixels=0;
    for(int y=0;y<label->height();++y)for(int x=0;x<label->width();++x){
        const auto pixel=screenshot.pixelColor(qRound((origin.x()+x)*ratio),qRound((origin.y()+y)*ratio));
        if(pixel.red()>200 && pixel.green()>200 && pixel.blue()>200)++textPixels;
    }
    require(textPixels>10,"FPS text was not composited above the viewport");
    frames.stop();wait(2200);
    require(displayRate(&numeric)<5 && numeric,"FPS retained a stale moving-frame rate while idle");
    require(gameplayRate(&numeric)>12 && numeric,"Gameplay rate depended on viewport drawing");
    ticks.stop();frames.start();wait(2200);
    require(gameplayRate(&numeric)==0 && numeric,"Paused gameplay retained a stale rate");
    require(displayRate(&numeric)>15 && numeric,"Paused gameplay stopped the display rate");
    gameplay.close();wait(1200);require(label->text().endsWith("Gameplay FPS: —"),"Missing gameplay data displayed a fabricated rate");
    frames.stop();producer.unmap(reinterpret_cast<uchar*>(words));
    auto key=[&](QEvent::Type type,bool repeat=false,Qt::KeyboardModifiers modifiers=Qt::NoModifier){QKeyEvent event(type,Qt::Key_F10,modifiers,QString(),repeat);QApplication::sendEvent(viewport,&event);};
    key(QEvent::ShortcutOverride);key(QEvent::KeyPress);key(QEvent::KeyRelease);
    require(!button->isChecked() && label->isHidden() && observer.fpsKeys==0,"F10 did not hide FPS or leaked to game input");
    controls.setFullscreen(true);settle();require(toolbar->isHidden(),"FPS fixture fullscreen chrome failed");
    key(QEvent::KeyPress);key(QEvent::KeyRelease);settle();
    require(button->isChecked() && label->isVisible(),"F10 did not show FPS in fullscreen");
    key(QEvent::KeyPress,true);key(QEvent::KeyRelease,true);
    require(button->isChecked() && observer.fpsKeys==0,"F10 repeat toggled FPS or leaked to game input");
    QMainWindow other;QKeyEvent unrelated(QEvent::KeyPress,Qt::Key_F10,Qt::NoModifier);QApplication::sendEvent(&other,&unrelated);
    require(button->isChecked(),"F10 in another window toggled FPS");
    key(QEvent::KeyPress,false,Qt::ShiftModifier);key(QEvent::KeyRelease,false,Qt::ShiftModifier);
    require(button->isChecked() && observer.fpsKeys==2,"Modified F10 was consumed by FPS control");
    viewport->hide();settle();require(!label->isVisible(),"Hidden viewport retained FPS overlay");
    viewport->show();wait(1200);require(label->isVisible(),"FPS did not resume after viewport return");
    viewport->setFrame({});wait(1200);require(label->isHidden(),"Cleared frame retained stale FPS");
    controls.setFullscreen(false);button->click();require(!button->isChecked() && label->isHidden(),"Toolbar did not disable FPS");
}
void sharpBoundaryCases(){
    GlViewport viewport;viewport.resize(1100,795);viewport.show();settle();
    require(viewport.ready(),"Sharp regression viewport did not initialize");
    mnm::render::GlBlitter renderer(viewport.context());
    for(const auto size:{QSize(800,600),QSize(640,480),QSize(799,599)}){
        QImage image(size,QImage::Format_RGBA8888);mnm::render::Image native{size.width(),size.height(),{}};
        for(int y=0;y<size.height();++y)for(int x=0;x<size.width();++x){
            const QColor color(x%256,y%256,(x*17+y*31)%256);
            image.setPixelColor(x,y,color);native.pixels.push_back((color.red()<<16)|(color.green()<<8)|color.blue());
        }
        const auto surface=renderer.create(native,{24,{0xff0000,0xff00,0xff}});
        for(const auto output:{QSize(1100,795),QSize(1079,807),QSize(641,481)}){
            viewport.resize(output);viewport.setFrame(image);compare(viewport,image);
            viewport.setGpuFrame(renderer.presentGpu(surface));compare(viewport,image);
        }
        renderer.destroy(surface);
    }
}
void creatureHoverTitle(){
    QTemporaryDir directory;CreatureHoverChannel channel;const auto path=directory.filePath("hover");
    require(channel.create(path)&&!channel.read(),"Unpublished creature hit admitted");
    QFile producer(path);require(producer.open(QIODevice::ReadWrite),"Cannot open hover producer");
    auto* words=reinterpret_cast<std::uint32_t*>(producer.map(0,64));require(words,"Cannot map hover producer");
    auto publish=[&](unsigned type=14,unsigned slot=2){
        const auto sequence=words[4];__atomic_store_n(words+4,sequence+1,__ATOMIC_SEQ_CST);
        words[5]=1;words[6]=1;words[7]=slot;words[8]=type;words[9]=1;words[10]=400;words[11]=300;
        __atomic_store_n(words+4,sequence+2,__ATOMIC_RELEASE);
    };
    publish();require(channel.read()&&channel.read()->type==14,"Valid observed creature missing");
    words[4]|=1;require(!channel.read(),"Torn creature hit admitted");++words[4];
    words[2]=2;require(!channel.read(),"Unknown hover protocol admitted");words[2]=1;
    publish(27);require(!channel.read(),"Unknown creature type admitted");
    publish(14,257);require(!channel.read(),"Out of bounds actor slot admitted");publish();
    require(creatureTypeTitle(14)=="Zombie"&&creatureTypeTitle(10)=="Redcap"&&creatureTypeTitle(27).isEmpty(),"Creature title mapping");
    QMainWindow window;auto* viewport=new GlViewport(&window);window.setCentralWidget(viewport);
    ViewportPresentation controls(window,*viewport);controls.creatureHover=[&]{return channel.read();};
    window.resize(800,600);controls.show();window.activateWindow();window.raise();settle();
    QImage image(800,600,QImage::Format_RGBA8888);image.fill(Qt::darkGreen);viewport->setFrame(image);settle();
    const auto rect=viewport->imageRect();
    QCursor::setPos(viewport->mapToGlobal(QPoint(rect.x()+qRound(400.5*rect.width()/800),rect.y()+qRound(300.5*rect.height()/600))));
    QPoint picked;require(viewport->imagePoint(viewport->mapFromGlobal(QCursor::pos()),picked),"Hover cursor outside viewport");
    words[10]=unsigned(picked.x());words[11]=unsigned(picked.y());
    QTimer publication;publication.setInterval(50);QObject::connect(&publication,&QTimer::timeout,&window,[&]{__atomic_fetch_add(words+4,2,__ATOMIC_RELEASE);});publication.start();
    auto wait=[](int ms){QEventLoop loop;QTimer::singleShot(ms,&loop,&QEventLoop::quit);loop.exec();};
    auto* label=viewport->findChild<QLabel*>("creatureHoverTitle");require(label,"Missing hover title");
    wait(650);require(label->isHidden(),"Creature title appeared before dwell");
    wait(550);require(label->isVisible()&&label->text()=="Zombie","Dwelled creature title missing");
    require(label->height()<32&&label->testAttribute(Qt::WA_TransparentForMouseEvents)&&viewport->rect().contains(label->geometry()),"Creature title size, input transparency or bounds");
    controls.setCreatureTitlesVisible(false);require(label->isHidden(),"Disabling titles did not dismiss visible label");
    wait(1100);require(label->isHidden(),"Disabled titles appeared after dwell");
    controls.setCreatureTitlesVisible(true);wait(600);require(label->isHidden(),"Re-enabling titles reused old dwell");
    wait(600);require(label->isVisible(),"Re-enabled titles never appeared");
    words[7]=3;wait(100);require(label->isHidden(),"New same-type actor inherited hover dwell");
    wait(1100);require(label->isVisible(),"New actor never acquired hover title");
    publication.stop();wait(350);require(label->isHidden(),"Stalled producer left stale title");
    publication.start();wait(600);require(label->isHidden(),"Resumed producer inherited stale dwell");
    wait(600);require(label->isVisible(),"Resumed producer never acquired title");
    QMouseEvent press(QEvent::MouseButtonPress,QPointF(400,300),QPointF(QCursor::pos()),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
    QApplication::sendEvent(viewport,&press);require(label->isHidden(),"Click retained creature title");
    words[5]=0;wait(1100);require(label->isHidden(),"No-hit retained creature title");
    words[5]=1;words[10]+=20;wait(1100);require(label->isHidden(),"Stale cursor coordinates admitted");
    channel.close();require(!channel.read(),"Closed hover channel readable");
}
}
int main(int argc,char** argv){
    QSurfaceFormat format;format.setVersion(3,3);format.setProfile(QSurfaceFormat::CoreProfile);QSurfaceFormat::setDefaultFormat(format);
    QApplication app(argc,argv);
    try {
        sharpBoundaryCases();
        startupAndStreaming();
        fpsOverlay();
        creatureHoverTitle();
        QMainWindow window;auto* viewport=new GlViewport(&window);window.setCentralWidget(viewport);
        auto* toolbar=window.addToolBar("Presentation");toolbar->setMovable(false);
        auto* log=new QDockWidget("Log",&window);log->setWidget(new QPlainTextEdit(log));window.addDockWidget(Qt::BottomDockWidgetArea,log);
        auto* hidden=new QDockWidget("Hidden",&window);window.addDockWidget(Qt::LeftDockWidgetArea,hidden);hidden->hide();
        KeyObserver observer;viewport->installEventFilter(&observer);
        ViewportPresentation controls(window,*viewport);controls.addControls(*toolbar);
        controls.hideInFullscreen(*toolbar);controls.hideInFullscreen(*log);controls.hideInFullscreen(*hidden);
        window.resize(337,480);controls.show();settle();
        QImage image(7,5,QImage::Format_RGBA8888);mnm::render::Image native{7,5,{}};
        for(int y=0;y<5;++y)for(int x=0;x<7;++x){
            const QColor color((x*43+y*37)%256,(x*71+y*19)%256,(x*13+y*103)%256);
            image.setPixelColor(x,y,color);native.pixels.push_back((color.red()<<16)|(color.green()<<8)|color.blue());
        }
        mnm::render::GlBlitter renderer(viewport->context());
        const auto surface=renderer.create(native,{24,{0xff0000,0xff00,0xff}});auto lease=renderer.presentGpu(surface);
        const auto before=renderer.stats();auto* choices=toolbar->findChild<QComboBox*>("viewportScaling");require(choices,"Scaling selector missing");
        for(int mode=0;mode<3;++mode){
            choices->setCurrentIndex(mode);require(int(viewport->scaling())==mode,"Scaling control failed");
            viewport->setFrame(image);compare(*viewport,image);const auto uploads=viewport->imageUploads();
            viewport->setScaling(mode==1?GlViewport::Scaling::Sharp:GlViewport::Scaling::Smooth);compare(*viewport,image);
            require(viewport->imageUploads()==uploads,"Changing display scaling uploaded a new CPU frame");
            viewport->setScaling(GlViewport::Scaling(mode));
            viewport->setGpuFrame(lease);compare(*viewport,image);require(viewport->imageUploads()==uploads,"GPU scaling uploaded pixels");
            window.resize(351+mode,485+mode);compare(*viewport,image);
        }
        renderer.destroy(surface);compare(*viewport,image);
        require(renderer.stats().nativeReadbacks==before.nativeReadbacks && renderer.stats().rgbaReadbacks==before.rgbaReadbacks,"Scaling read back renderer storage");
        const auto normalSize=window.size();const auto frameSize=viewport->frameSize();
        auto* fullscreen=toolbar->findChild<QPushButton*>("fullscreenButton");
        require(fullscreen && fullscreen->text()=="Fullscreen" && !fullscreen->isChecked(),"Fullscreen button missing");
        fullscreen->click();settle();require(window.isFullScreen() && fullscreen->isChecked() && fullscreen->text()=="Exit fullscreen","Fullscreen button did not enter fullscreen");
        viewport->hide();settle();require(fullscreen->isVisible(),"Exit button unavailable while viewport hidden");
        fullscreen->click();settle();require(!window.isFullScreen() && !fullscreen->isChecked() && fullscreen->text()=="Fullscreen","Fullscreen button did not exit fullscreen");
        viewport->show();settle();require(window.size()==normalSize,"Button toggle lost normal window size");
        auto key=[&](QEvent::Type type,int code,bool repeat=false){QKeyEvent event(type,code,Qt::NoModifier,QString(),repeat);QApplication::sendEvent(viewport,&event);};
        key(QEvent::KeyPress,Qt::Key_F9);key(QEvent::KeyRelease,Qt::Key_F9);settle();
        require(window.isFullScreen() && toolbar->isHidden() && log->isHidden() && hidden->isHidden(),"Fullscreen chrome failed");
        require(fullscreen->isChecked() && fullscreen->text()=="Exit fullscreen","F9 did not synchronize button state");
        require(viewport->frameSize()==frameSize,"Fullscreen changed logical dimensions");compare(*viewport,image);
        key(QEvent::KeyPress,Qt::Key_F9,true);require(window.isFullScreen(),"F9 repeat toggled fullscreen");
        key(QEvent::KeyPress,Qt::Key_Escape);key(QEvent::KeyRelease,Qt::Key_Escape);
        require(window.isFullScreen() && observer.presses==1 && observer.releases==1,"Escape was consumed by host");
        key(QEvent::KeyPress,Qt::Key_F9);key(QEvent::KeyRelease,Qt::Key_F9);settle();
        require(!window.isFullScreen() && !toolbar->isHidden() && !log->isHidden() && hidden->isHidden(),"Fullscreen restore changed chrome");
        if(window.size()!=normalSize || observer.fullscreenKeys!=0)std::fprintf(stderr,"Restored size %dx%d, previous %dx%d, F9 deliveries %u\n",window.width(),window.height(),normalSize.width(),normalSize.height(),observer.fullscreenKeys);
        require(window.size()==normalSize && observer.fullscreenKeys==0,"Window geometry or reserved key forwarding failed");compare(*viewport,image);
        controls.setFullscreen(true);viewport->hide();settle();
        require(!toolbar->isHidden() && !log->isHidden() && hidden->isHidden(),"Launch controls unavailable without a frame");
        viewport->show();settle();require(toolbar->isHidden() && log->isHidden(),"Game chrome not hidden after frame appears");
        controls.setFullscreen(false);
        window.showMaximized();settle();controls.setFullscreen(true);controls.setFullscreen(false);settle();
        require(window.isMaximized(),"Maximized state lost");window.showNormal();
        // A frame larger than the window fits intact even in integer mode.
        QImage large(800,600,QImage::Format_RGBA8888);large.fill(QColor(31,63,127));viewport->setFrame(large);
        window.resize(350,350);viewport->setScaling(GlViewport::Scaling::Integer);compare(*viewport,large);
        require(viewport->imageRect().width()<=viewport->width() && viewport->imageRect().height()<=viewport->height(),"Integer fallback cropped frame");
        std::printf("{\"success\":true,\"full_frame_comparisons\":%u,\"onscreen_comparisons\":%u,\"input_framebuffer_samples\":%llu,\"empty_frame_controls\":true,\"cpu_gpu_scaling\":true,\"logical_input_preserved\":true,\"fullscreen_restore\":true,\"f9_consumed\":true,\"escape_forwarded\":true,\"presentation_readbacks\":0,\"gpu_scaling_uploads\":0}\n",comparisons,onscreenComparisons,static_cast<unsigned long long>(inputPixels));
    }catch(const std::exception& error){std::fprintf(stderr,"Presentation test failed: %s\n",error.what());return 1;}
}
