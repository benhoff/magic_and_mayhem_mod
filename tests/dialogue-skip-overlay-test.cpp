#include "dialogue_skip_overlay.hpp"
#include "dialogue_card_channel.hpp"
#include "gl_viewport.hpp"
#include "menu_assets.hpp"
#include <QApplication>
#include <QEventLoop>
#include <QTimer>
#include <QPainter>
#include <QPushButton>
#include <QMouseEvent>
#include <QTemporaryDir>
#include <QScreen>
#include <cstdio>
#include <stdexcept>
static unsigned checks;
static void check(bool value,const char* message){++checks;if(!value)throw std::runtime_error(message);}
static void wait(int ms=100){QEventLoop loop;QTimer::singleShot(ms,&loop,&QEventLoop::quit);loop.exec();}
class ClickWitness:public QObject {
public:int clicks=0;
protected:bool eventFilter(QObject*,QEvent* e) override{if(e->type()==QEvent::MouseButtonPress||e->type()==QEvent::MouseButtonRelease)++clicks;return false;}
};
int main(int argc,char** argv){
    QApplication app(argc,argv);
    try{
        check(argc==3,"asset root and screenshot directory required");
        QTemporaryDir temp;DialogueCardChannel channel;check(channel.create(temp.filePath("card")),"channel create");
        QFile writer(temp.filePath("card"));check(writer.open(QIODevice::ReadWrite),"writer open");
        auto* words=reinterpret_cast<unsigned*>(writer.map(0,64));check(words,"writer map");
        const unsigned row[11]={1,1,1,215,220,410,160,800,600,0,0};
        for(int i=0;i<11;++i)words[5+i]=row[i];words[4]=2;
        check(channel.read().has_value(),"valid channel row");
        words[4]=3;check(!channel.read(),"odd sequence rejected");words[4]=4;
        for(const int field:{5,7,8,9,10,11,12,13,14,15}){const unsigned old=words[field];words[field]=0xffffffff;check(!channel.read(),"malformed row rejected");words[field]=old;}
        words[6]=0;check(!channel.read(),"zero conversation rejected");words[6]=1;
        GlViewport viewport;viewport.resize(1000,750);viewport.show();
        DialogueSkipOverlay overlay(viewport);QString error;check(overlay.loadAssets(argv[1],&error),qPrintable(error));
        std::optional<DialogueCard> state=channel.read();bool ticking=true,acceptSkip=true;unsigned skip=0;
        overlay.card=[&]{if(state&&ticking)state->sequence+=2;return state;};overlay.skip=[&]{if(!acceptSkip)return false;++skip;return true;};
        auto* button=viewport.findChild<QPushButton*>("skipCampaignDialogue");check(button,"button exists");
        ClickWitness witness;viewport.installEventFilter(&witness);
        for(const QSize canvas:{QSize(800,600),QSize(640,480)}){
            state=DialogueCard{2,canvas.width()==800?1u:2u,1,canvas.width()==800?QRect(215,220,410,160):QRect(172,176,328,128),canvas};
            QImage frame(canvas,QImage::Format_RGB32);frame.fill(QColor("#243124"));
            QPainter p(&frame);p.drawImage(state->panel.topLeft(),mnm::ui::loadMenuImage(argv[1],QString("SpeechBox/%1x%2/Speech%1x%2-1.JPG").arg(canvas.width()).arg(canvas.height()),state->panel.size()));
            const double scale=double(canvas.width())/800;
            p.drawImage(state->panel.topLeft()+QPoint(qRound(10*scale),qRound(10*scale)),mnm::ui::loadMenuImage(argv[1],QString("Portraits/%1x%2/Hermes %1x%2.jpg").arg(canvas.width()).arg(canvas.height()),QSize(qRound(80*scale),qRound(100*scale))));
            p.scale(scale,scale);
            p.setPen(QColor("#482c19"));QFont heading("serif");heading.setPixelSize(24);p.setFont(heading);p.drawText(315,253,"Hermes");
            QFont body("serif");body.setPixelSize(19);p.setFont(body);p.drawText(QRect(315,272,285,90),Qt::TextWordWrap,"Welcome, young wizard. Your journey begins here.");p.end();
            viewport.setFrame(frame);wait();overlay.refresh();check(button->isVisible(),"first card visible");
            const auto image=viewport.imageRect();const double sx=image.width()/canvas.width(),sy=image.height()/canvas.height();
            const auto logical=QRectF((button->x()-image.x())/sx,(button->y()-image.y())/sy,button->width()/sx,button->height()/sy);
            check(state->panel.contains(logical.toAlignedRect()),"button inside artwork");
            check(logical.right()<state->panel.x()+100*scale,"button clear of text");
            check(logical.top()>=state->panel.y()+110*scale,"button beneath portrait");
            viewport.screen()->grabWindow(viewport.winId()).save(QString("%1/dialogue-%2.png").arg(argv[2]).arg(canvas.width()));
            state->page=2;overlay.refresh();check(button->isVisible(),"second card visible");
            state->page=3;overlay.refresh();check(!button->isVisible(),"third card hidden");state->page=1;
            ticking=false;wait(300);overlay.refresh();check(!button->isVisible(),"stalled writer hidden");ticking=true;overlay.refresh();check(button->isVisible(),"fresh writer returns");
            const auto valid=*state;state->panel.setWidth(411);overlay.refresh();check(!button->isVisible(),"unknown artwork hidden");state=valid;
            overlay.refresh();const QPointF local=button->rect().center(),global=button->mapToGlobal(local.toPoint());
            QMouseEvent press(QEvent::MouseButtonPress,local,global,Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
            QMouseEvent release(QEvent::MouseButtonRelease,local,global,Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
            acceptSkip=false;QApplication::sendEvent(button,&press);QApplication::sendEvent(button,&release);
            check(button->isVisible(),"refused input leaves control available");check(skip==(canvas.width()==800?0u:1u),"refused input does not skip");acceptSkip=true;
            QApplication::sendEvent(button,&press);QApplication::sendEvent(button,&release);
            check(skip==(canvas.width()==800?1u:2u),"one semantic skip per click");check(witness.clicks==0,"click never forwarded to viewport");
            overlay.refresh();check(!button->isVisible(),"clicked conversation suppressed");
            ++state->conversation;overlay.refresh();check(button->isVisible(),"new conversation available");
            state.reset();overlay.refresh();check(!button->isVisible(),"inactive dialogue hidden");
        }
        const auto cfg=mnm::ui::loadMenuLayout(argv[1],"CFG","speechbox.cfg");
        for(const QSize canvas:{QSize(800,600),QSize(640,480)})for(int id=1;id<=6;++id){
            const auto section=cfg.value(QString("SPEECHBOX_%1").arg(id));
            const auto size=section.value(canvas.width()==800?"Size800":"Size640").split(',');
            state=DialogueCard{2,unsigned(100+id),1,QRect(QPoint(10,10),QSize(size[0].toInt(),size[1].toInt())),canvas};
            QImage frame(canvas,QImage::Format_RGB32);frame.fill(Qt::darkGreen);viewport.setFrame(frame);
            viewport.resize(900+id*15,700);wait(40);overlay.refresh();if(!button->isVisible())std::fprintf(stderr,"Hidden layout %d at %dx%d, viewport ready %d, frame %dx%d\n",id,canvas.width(),canvas.height(),viewport.ready(),viewport.frameSize().width(),viewport.frameSize().height());check(button->isVisible(),"supported artwork visible after resize");
            viewport.showFullScreen();wait(40);overlay.refresh();check(button->isVisible(),"supported artwork visible fullscreen");
            viewport.showNormal();wait(40);
        }
        // A new conversation between press and release must not receive the old click.
        overlay.refresh();
        const QPointF at=button->rect().center(),global=button->mapToGlobal(at.toPoint());
        QMouseEvent press(QEvent::MouseButtonPress,at,global,Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease,at,global,Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
        QApplication::sendEvent(button,&press);++state->conversation;QApplication::sendEvent(button,&release);
        check(skip==2,"press/release conversation change refused");
        writer.unmap(reinterpret_cast<uchar*>(words));
        std::printf("{\"success\":true,\"checks\":%u,\"original_game_executed\":false}\n",checks);return 0;
    }catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}
}
