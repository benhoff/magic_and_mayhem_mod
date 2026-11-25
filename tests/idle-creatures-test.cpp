#include "idle_creatures_overlay.hpp"
#include "gl_viewport.hpp"
#include <QApplication>
#include <QEventLoop>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTimer>
#include <cstdio>
#include <stdexcept>
namespace {
unsigned checks=0;
void check(bool v,const char* message){if(!v)throw std::runtime_error(message);++checks;}
void wait(int ms){QEventLoop loop;QTimer::singleShot(ms,&loop,&QEventLoop::quit);loop.exec();}
}
int main(int argc,char** argv){
    QApplication app(argc,argv);
    try{
        QTemporaryDir dir;IdleCreaturesChannel channel;check(channel.create(dir.filePath("idle")),"create channel");
        QFile writer(dir.filePath("idle"));check(writer.open(QIODevice::ReadWrite),"open peer");
        auto* p=reinterpret_cast<unsigned*>(writer.map(0,MNM_IDLE_CREATURES_BYTES));check(p,"map peer");
        auto publish=[&](unsigned count,unsigned outcome=0,unsigned ack=0){
            p[16]+=1;p[17]=1;p[18]=7;p[19]=0;p[20]=count;p[21]=ack;p[22]=outcome;
            p[23]=outcome==MNM_IDLE_FOUND?2:0;p[24]=14;p[16]+=1;
        };
        check(!channel.read(),"unpublished unavailable");channel.heartbeat(true);publish(2);
        check(channel.read()->count==2,"count from peer");check(channel.findNext(),"request next");
        check(p[7]==1&&p[8]==7&&p[9]==0&&channel.read()->pending,"bound one outstanding request");
        check(!channel.findNext(),"no duplicate pending");publish(2,MNM_IDLE_FOUND,1);
        check(!channel.read()->pending&&channel.read()->slot==2,"acknowledged selection");
        p[16]|=1;check(!channel.read(),"torn engine refuses");p[16]+=1;
        p[25]=1;check(!channel.read(),"reserved refuses");p[25]=0;
        p[20]=257;check(!channel.read(),"bad count refuses");p[20]=2;
        check(channel.read().has_value(),"valid snapshot begins freshness interval");
        wait(520);check(!channel.read()&&!channel.findNext(),"stale engine cannot receive request");publish(2);
        check(channel.read().has_value(),"fresh publication restores availability");
        channel.heartbeat(false);check(!p[5]&&!p[8]&&p[9]==80,"inactive revokes pending context");
        channel.heartbeat(true);publish(2,MNM_IDLE_FOUND,1);
        GlViewport viewport;viewport.resize(960,720);viewport.show();viewport.activateWindow();viewport.setFocus();wait(100);
        QImage frame(800,600,QImage::Format_RGB32);frame.fill(Qt::darkGreen);viewport.setFrame(frame);wait(100);
        IdleCreaturesOverlay overlay(viewport);overlay.state=[&]{return channel.read();};
        unsigned requests=0;overlay.findNext=[&]{++requests;return channel.findNext();};overlay.refresh();
        auto* button=viewport.findChild<QPushButton*>("findIdleCreature");auto* feedback=viewport.findChild<QLabel*>("idleCreatureFeedback");
        check(button&&feedback&&button->isVisible()&&button->text().contains("2"),"visible idle count");
        check(viewport.imageRect().contains(button->geometry()),"button within displayed image");
        button->click();check(requests==1&&channel.read()->pending&&!button->isEnabled(),"button requests once and waits");
        publish(2,MNM_IDLE_FOUND,2);overlay.refresh();check(feedback->text().contains("Zombie")&&feedback->text().contains("selected"),"confirmed creature feedback");
        QKeyEvent press(QEvent::KeyPress,Qt::Key_F2,Qt::NoModifier),repeat(QEvent::KeyPress,Qt::Key_F2,Qt::NoModifier,QString(),true),release(QEvent::KeyRelease,Qt::Key_F2,Qt::NoModifier);
        QApplication::sendEvent(&viewport,&press);QApplication::sendEvent(&viewport,&repeat);QApplication::sendEvent(&viewport,&release);
        check(requests==2,"F2 once, repeat suppressed");publish(0,MNM_IDLE_EMPTY,3);overlay.refresh();
        check(!button->isEnabled()&&feedback->text()=="No idle creatures","empty count and feedback");
        QApplication::sendEvent(&viewport,&press);QApplication::sendEvent(&viewport,&release);check(requests==2,"zero count does not submit");
        publish(1,MNM_IDLE_EMPTY,3);overlay.refresh();button->click();
        publish(1,MNM_IDLE_REFUSED,4);overlay.refresh();check(feedback->text().contains("Could not select"),"refusal not success");
        p[17]=0;p[16]+=2;overlay.refresh();check(!button->isVisible()&&!feedback->isVisible(),"inactive context hides controls");
        publish(1,MNM_IDLE_REFUSED,4);overlay.refresh();
        const auto local=QPointF(button->rect().center()),global=QPointF(button->mapToGlobal(local.toPoint()));
        QMouseEvent mousePress(QEvent::MouseButtonPress,local,global,Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
        QMouseEvent mouseRelease(QEvent::MouseButtonRelease,local,global,Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
        QApplication::sendEvent(button,&mousePress);p[18]=8;p[16]+=2;QApplication::sendEvent(button,&mouseRelease);
        overlay.refresh();check(requests==3,"mouse release across sessions cannot select");
        check(feedback->text().isEmpty(),"new session clears old outcome");
        publish(1);overlay.refresh();wait(520);overlay.refresh();check(!button->isVisible(),"stale channel hides UI");
        writer.unmap(reinterpret_cast<uchar*>(p));channel.close();check(!channel.read(),"closed session unavailable");
        std::printf("{\"success\":true,\"checks\":%u}\n",checks);return 0;
    }catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}
}
