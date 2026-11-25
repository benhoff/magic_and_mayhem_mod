#include "dialogue_skip_live_test.hpp"
#include "live_menu_session.hpp"
#include "gl_viewport.hpp"
#include <QApplication>
#include <QMainWindow>
#include <QAbstractButton>
#include <QTimer>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QScreen>
#include <QtEndian>
#include <memory>
#include <cstdio>

// Opt-in bounded live control. Only public Qt actions and ordinary F12 input;
// no writes to simulation, speech state, scripts, or user saves.
void installDialogueSkipLiveTest(QApplication& app,QMainWindow& window,LiveMenuSession& session,
                                const QString& path,std::function<CampaignPresentationProbe()> probe){
    struct Run {int stage=0;bool done=false,clicked=false;QElapsedTimer world,quiet,visible;QJsonArray observations;quint64 clickFrames=0,visibleFrames=0;};
    auto run=std::make_shared<Run>();
    auto finish=[run,path,probe,&session,&app](bool success,const QString& error){
        if(run->done)return;run->done=true;
        const auto p=probe();
        QFile file(path);if(file.open(QIODevice::WriteOnly))file.write(QJsonDocument(QJsonObject{
            {"success",success},{"error",error},{"clicked",run->clicked},{"observations",run->observations},
            {"experiment",session.evidenceDirectory()},{"frames",qint64(p.frames)},{"paints",qint64(p.paints)},
            {"renderer_error",p.error},{"scope","Opening campaign conversation, visible native artwork button and ordinary skip input; bounded diagnostic shutdown, no whole-game or original-equivalence claim."}}).toJson());
        // Diagnostic shutdown is explicit and owns only this test session.
        session.forceStop([&app,success](bool,const QString&){app.exit(success?0:1);});
    };
    auto click=[&window,finish](const QString& name){
        auto* b=window.findChild<QAbstractButton*>(name);
        if(!b||!b->isVisible()||!b->isEnabled()){finish(false,"Public control unavailable: "+name);return;}
        b->click();
    };
    auto output=session.output;session.output=[output](const QString& text){if(output)output(text);std::fprintf(stderr,"%s",qPrintable(text));};
    auto failed=session.failed;session.failed=[failed,finish](const QString& error){if(failed)failed(error);finish(false,error);};
    auto state=session.stateChanged;
    session.stateChanged=[run,state,click,&window](const MenuBridge::State& s){
        if(state)state(s);if(run->done||!s.ready)return;
        if(run->stage==0&&s.screen==3){run->stage=1;QTimer::singleShot(0,&window,[click]{click("mainMenuAction0");});}
        else if(run->stage==1&&s.screen==18){run->stage=2;QTimer::singleShot(0,&window,[click]{click("regionEntryEnter");});}
    };
    auto battle=session.battleStarted;
    session.battleStarted=[run,battle](quint32 destination){if(battle)battle(destination);run->stage=3;};
    auto* timer=new QTimer(&window);timer->setInterval(50);
    QObject::connect(timer,&QTimer::timeout,&window,[run,probe,finish,path,&session,&window]{
        if(run->done||run->stage!=3)return;
        const auto p=probe();if(!p.active||p.frames<3)return;
        if(!run->world.isValid())run->world.start();
        auto* button=window.findChild<QAbstractButton*>("skipCampaignDialogue");
        const auto card=session.dialogueCard();
        QJsonObject row{{"card",bool(card)},{"visible",button&&button->isVisible()}};
        if(card){row["page"]=int(card->page);row["conversation"]=int(card->conversation);
            row["panel"]=QJsonArray{card->panel.x(),card->panel.y(),card->panel.width(),card->panel.height()};
            row["canvas"]=QJsonArray{card->canvas.width(),card->canvas.height()};}
        if(run->observations.isEmpty()||run->observations.last().toObject()!=row)run->observations.append(row);
        if(!run->clicked&&card&&button&&button->isVisible()){
            if(!run->visible.isValid()){run->visible.start();run->visibleFrames=p.frames;}
        }else if(!run->clicked)run->visible.invalidate();
        // Read-only speech publication precedes the asynchronous World image.
        // Let the public viewport present the card before taking its picture.
        if(!run->clicked&&run->visible.isValid()&&run->visible.elapsed()>750&&p.frames>run->visibleFrames+3){
            if(!window.grab().save(QFileInfo(path).dir().filePath("opening-skip.png"))){finish(false,"Live screenshot failed");return;}
            run->clickFrames=p.frames;run->clicked=true;button->click();
        }
        if(run->clicked&&!card){
            if(!run->quiet.isValid())run->quiet.start();
            if(run->quiet.elapsed()>2000&&p.frames>run->clickFrames+3){
                QFile trace(session.evidenceDirectory()+"/channel.bin.dialogue-trace");
                if(trace.open(QIODevice::ReadOnly)){
                    const auto bytes=trace.readAll();
                    if(bytes.size()>=60&&bytes.size()%60==0&&qFromLittleEndian<quint32>(bytes.constData()+bytes.size()-60+4)==0){
                        if(!window.grab().save(QFileInfo(path).dir().filePath("after-skip.png"))){finish(false,"Post-skip screenshot failed");return;}
                        finish(true,{});return;
                    }
                }
            }
        }else run->quiet.invalidate();
        if(run->world.elapsed()>40000)finish(false,"Opening dialogue Skip never became visible or did not complete");
    });timer->start();
    QTimer::singleShot(180000,&window,[finish]{finish(false,"Dialogue live test deadline");});
    QTimer::singleShot(0,&window,[click]{click("launchGame");});
}
