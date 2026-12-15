#include "dialogue_skip_overlay.hpp"
#include "gl_viewport.hpp"
#include "native_viewport_projection.hpp"
#include "menu_assets.hpp"
#include "menu_fonts.hpp"
#include <QApplication>
#include <QEvent>
#include <QPushButton>
#include <QPainter>
#include <QLinearGradient>
#include <algorithm>
#include <stdexcept>
namespace {
QPoint pair(const QString& text){
    const auto fields=text.split(',');bool a=false,b=false;
    const int x=fields.value(0).trimmed().toInt(&a),y=fields.value(1).trimmed().toInt(&b);
    if(fields.size()!=2||!a||!b||x<0||y<0||x>800||y>600)throw std::runtime_error("Invalid speech artwork layout");
    return {x,y};
}
class SkipButton final:public QPushButton {
public:
    explicit SkipButton(QWidget* parent):QPushButton("Skip",parent){
        setObjectName("skipCampaignDialogue");setFocusPolicy(Qt::NoFocus);
        setCursor(Qt::PointingHandCursor);setToolTip("Skip this conversation (F12)");
        setAccessibleName("Skip conversation");setMouseTracking(true);
    }
protected:
    void paintEvent(QPaintEvent*) override{
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);
        const QRectF r=QRectF(rect()).adjusted(1,1,-1,-1);
        QLinearGradient fill(r.topLeft(),r.bottomLeft());
        fill.setColorAt(0,isDown()?QColor("#3b281b"):underMouse()?QColor("#765334"):QColor("#60452c"));
        fill.setColorAt(1,QColor("#302219"));
        p.setBrush(fill);p.setPen(QPen(QColor("#bd9954"),1.5));p.drawRoundedRect(r,3,3);
        p.setPen(QColor("#80643b"));p.setBrush(Qt::NoBrush);p.drawRoundedRect(r.adjusted(3,3,-3,-3),1,1);
        p.setFont(font());p.setPen(QColor("#f7e3b1"));p.drawText(rect(),Qt::AlignCenter,text());
    }
};
}
DialogueSkipOverlay::DialogueSkipOverlay(GlViewport& viewport):QObject(&viewport),viewport_(viewport){
    button_=new SkipButton(&viewport);button_->hide();
    connect(button_,&QPushButton::pressed,this,[this]{
        refresh();pressedConversation_=button_->isVisible()&&previous_?previous_->conversation:0;
        pressedPage_=previous_?previous_->page:0;
    });
    connect(button_,&QPushButton::clicked,this,[this]{
        // Revalidate fresh publication on release, then suppress this conversation.
        refresh();if(!button_->isVisible()||!previous_||previous_->conversation!=pressedConversation_||previous_->page!=pressedPage_)return;
        const auto conversation=previous_->conversation;viewport_.setFocus(Qt::OtherFocusReason);
        if(skip&&skip()){dismissed_=conversation;button_->hide();}
    });
    viewport_.installEventFilter(this);timer_.setInterval(33);
    connect(&timer_,&QTimer::timeout,this,&DialogueSkipOverlay::refresh);timer_.start();
}
DialogueSkipOverlay::~DialogueSkipOverlay(){viewport_.setOverlayRegion({},{});delete button_;}
bool DialogueSkipOverlay::loadAssets(const QString& root,QString* error){
    layouts_.clear();button_->hide();previous_.reset();dismissed_=0;
    try{
        const auto cfg=mnm::ui::loadMenuLayout(root,"CFG","speechbox.cfg");
        // These six static parchment styles have a portrait column below the image.
        // Dynamic speech bubbles and unknown sizes retain the keyboard shortcut.
        for(int id=1;id<=6;++id){
            const auto section=cfg.value(QString("SPEECHBOX_%1").arg(id));
            const auto portrait=pair(section.value("PicturePos"));
            const QRect base(portrait.x(),portrait.y()+(id==5?104:108),80,id==5?20:24);
            const auto body=mnm::ui::rectangle(section.value("Body"));
            const auto heading=mnm::ui::rectangle(section.value("Heading"));
            if(base.intersects(body)||base.intersects(heading))throw std::runtime_error("Skip control overlaps speech text");
            for(const QSize canvas:{QSize(800,600),QSize(640,480)}){
                const auto size=pair(section.value(canvas.width()==800?"Size800":"Size640"));
                const QSize panel(size.x(),size.y());const double scale=double(canvas.width())/800;
                const QRect bounds(qRound(base.x()*scale),qRound(base.y()*scale),qRound(base.width()*scale),qRound(base.height()*scale));
                const auto image=mnm::ui::loadMenuImage(root,QString("SpeechBox/%1x%2/Speech%1x%2-%3.JPG").arg(canvas.width()).arg(canvas.height()).arg(id),panel);
                if(!image.rect().contains(bounds.adjusted(-2,-2,2,2)))continue;
                bool paper=true;
                for(int y=bounds.top()-2;y<=bounds.bottom()+2&&paper;++y)
                    for(int x=bounds.left()-2;x<=bounds.right()+2;++x){const auto c=image.pixelColor(x,y);if(c.blue()>c.red()+30){paper=false;break;}}
                if(paper)layouts_.push_back({panel,canvas,bounds});
            }
        }
        mnm::ui::installMenuFonts(button_,mnm::ui::loadMenuFonts(root));return !layouts_.empty();
    }catch(const std::exception& e){if(error)*error=QString::fromUtf8(e.what());layouts_.clear();return false;}
}
void DialogueSkipOverlay::refresh(){
    if(nativeDialogueOwned&&nativeDialogueOwned()){
        viewport_.setOverlayRegion({},{});button_->hide();return;
    }
    const auto current=card?card():std::nullopt;
    if(!current){previous_.reset();viewport_.setOverlayRegion({},{});button_->hide();return;}
    if(!previous_||previous_->sequence!=current->sequence){publication_.restart();previous_=current;}
    const QSize frameSize=viewport_.frameSize();
    if(!viewport_.isVisible()||!viewport_.ready()||!viewport_.error().isEmpty()||
       !publication_.isValid()||publication_.elapsed()>250||frameSize.isEmpty()){
        viewport_.setOverlayRegion({},{});button_->hide();return;
    }
    const QRectF projectedPanel=projectDialoguePanelRect(current->panel,current->canvas,frameSize);
    if(projectedPanel.isEmpty()){viewport_.setOverlayRegion({},{});button_->hide();return;}
    // Composite ALL active PE32 dialogue cards and dynamic speech bubbles onto
    // expanded native viewports, even when the Skip button layout is not shown.
    if(frameSize!=current->canvas){
        viewport_.setOverlayRegion(current->panel,projectedPanel);
    }else{
        viewport_.setOverlayRegion({},{});
    }
    if(current->conversation==dismissed_||current->page<1||current->page>2){button_->hide();return;}
    const auto layout=std::find_if(layouts_.begin(),layouts_.end(),[&](const Layout& l){return l.panel==current->panel.size()&&l.canvas==current->canvas;});
    if(layout==layouts_.end()){button_->hide();return;}
    const auto image=viewport_.imageRect();
    const double sx=image.width()/frameSize.width(),sy=image.height()/frameSize.height();
    const double panelSx=projectedPanel.width()/double(current->panel.width());
    const double panelSy=projectedPanel.height()/double(current->panel.height());
    const QRectF logical(projectedPanel.x()+layout->button.x()*panelSx,
                         projectedPanel.y()+layout->button.y()*panelSy,
                         layout->button.width()*panelSx,
                         layout->button.height()*panelSy);
    const QRect position(qRound(image.x()+logical.x()*sx),qRound(image.y()+logical.y()*sy),
                         qRound(logical.width()*sx),qRound(logical.height()*sy));
    if(position.width()<44||position.height()<16){button_->hide();return;}
    button_->setFont(mnm::ui::menuFont(button_,mnm::ui::MenuFontRole::Body,0.78*position.height()/24.0));
    button_->setGeometry(position);button_->show();button_->raise();
}
bool DialogueSkipOverlay::eventFilter(QObject* object,QEvent* event){
    if(object==&viewport_){
        if(event->type()==QEvent::Hide){viewport_.setOverlayRegion({},{});button_->hide();previous_.reset();}
        else if(event->type()==QEvent::Resize||event->type()==QEvent::Show)QTimer::singleShot(0,this,&DialogueSkipOverlay::refresh);
    }
    return QObject::eventFilter(object,event);
}
