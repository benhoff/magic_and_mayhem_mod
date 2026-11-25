#include "campaign_smoke_test.hpp"
#include "live_menu_session.hpp"
#include "gl_viewport.hpp"
#include "../../protocols/include/mnm/menu_v23.h"
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMainWindow>
#include <QMessageBox>
#include <QAbstractButton>
#include <QPushButton>
#include <QTimer>
#include <QtEndian>
#include <cstdio>

void installCampaignRestartTest(QApplication& app,QMainWindow& window,LiveMenuSession& session,
                               const QString& path,std::function<CampaignPresentationProbe()> probe){
    struct Run {int stage=0,restarts=0,miniAttempts=0,waitingMini=0,miniEpoch=0;bool done=false,loaded=false,helper=false;quint64 frames=0,source=0;QJsonArray states;QElapsedTimer miniInput;};
    auto r=std::make_shared<Run>();
    auto finish=[r,path,&app,&session](bool ok,const QString& error){
        if(r->done){
            return;
        }
        r->done=true;
        QFile file(path);if(file.open(QIODevice::WriteOnly))file.write(QJsonDocument(QJsonObject{
            {"success",ok},{"error",error},{"restarts",r->restarts},{"states",r->states},
            {"experiment",session.evidenceDirectory()},{"loaded_save",r->loaded},
            {"loaded_from_main",qEnvironmentVariableIntValue("MNM_RESTART_TEST_FROM_MAIN")==1},{"bounded_termination",true}}).toJson());
        session.forceStop([&app,ok](bool stopped,const QString&){app.exit(ok&&stopped?0:1);});
    };
    auto click=[&window,finish](const QString& name){
        auto* button=window.findChild<QAbstractButton*>(name);
        if(!button||!button->isVisible()||!button->isEnabled()){finish(false,"Unavailable control: "+name);return;}
        button->click();
    };
    auto previous=session.stateChanged;
    session.stateChanged=[r,previous,click,finish,probe,&window,&session](const MenuBridge::State& s){
        if(previous){
            previous(s);
        }
        if(r->done||!s.ready){
            return;
        }
        if(s.screen==17&&r->waitingMini){r->stage=r->waitingMini;r->waitingMini=0;++r->miniEpoch;}
        r->states.append(QJsonObject{{"screen",int(s.screen)},{"ack",int(s.ack)},{"actions",int(s.mini.actions)},
                                    {"generation",int(s.generation)},{"stage",r->stage}});
        QString action;
        if(r->stage==0&&s.screen==3){
            const bool load=qEnvironmentVariableIntValue("MNM_RESTART_TEST_FROM_MAIN")==1;
            r->stage=load?14:1;action=load?"mainMenuAction1":"mainMenuAction0";
        }
        else if(r->stage==1&&s.screen==18){r->stage=2;action="regionEntryDifficulty2";}
        else if(r->stage==2&&s.screen==18){r->stage=3;action="regionEntryEnter";}
        else if(r->stage==10&&s.screen==MNM_MENU_SAVE_SCREEN){
            r->stage=11;QTimer::singleShot(0,&window,[&session,finish]{if(!session.requestStorage(MNM_MENU_STORAGE_ACCEPT,0,"restart-load-fixture"))finish(false,"Named Save refused");});
        }
        else if(r->stage==13&&s.screen==17){r->stage=14;action="miniMenuButton1";}
        else if(r->stage==14&&s.screen==MNM_MENU_LOAD_SCREEN){
            const auto row=s.storage.names.indexOf("restart-load-fixture");
            if(row<0){finish(false,"Named save absent from original Load menu");return;}
            r->stage=15;QTimer::singleShot(0,&window,[r,probe,&session,finish,row]{
                const auto p=probe();r->frames=p.frames;r->source=p.sourceGeneration;
                if(!session.requestStorage(MNM_MENU_STORAGE_ACCEPT,row+1))finish(false,"Named Load refused");
            });
        }
        else if(r->stage==5&&s.screen==17){
            if(!(s.mini.actions&32)){finish(false,"Level-start checkpoint unavailable");return;}
            if(!r->loaded&&qEnvironmentVariableIntValue("MNM_RESTART_TEST_LOAD")==1){r->stage=10;action="miniMenuButton2";}
            else {
            r->stage=6;
            QTimer::singleShot(0,&window,[r,click,finish,probe,&window]{
                click("miniMenuRestart");
                auto* dialog=window.findChild<QMessageBox*>("restartLevelConfirmation");
                if(!dialog||dialog->defaultButton()!=dialog->button(QMessageBox::No)){finish(false,"Restart confirmation missing safe default");return;}
                dialog->done(QMessageBox::No);dialog->setObjectName("cancelledRestartConfirmation");
                // No must leave the same Mini visit active, with Restart usable.
                click("miniMenuRestart");
                dialog=window.findChild<QMessageBox*>("restartLevelConfirmation");
                if(!dialog||!dialog->isVisible()){finish(false,"Restart confirmation did not reopen");return;}
                const auto p=probe();r->frames=p.frames;r->source=p.sourceGeneration;r->stage=7;
                window.grab().save(QFileInfo(qEnvironmentVariable("MNM_RESTART_TEST_REPORT")).dir().filePath(QString("restart-confirm-%1.png").arg(r->restarts)));
                dialog->done(QMessageBox::Yes);
            });
            }
        }
        if(!action.isEmpty())QTimer::singleShot(0,&window,[click,action]{click(action);});
    };
    auto battle=session.battleStarted;session.battleStarted=[r,battle](quint32 destination){if(battle)battle(destination);r->stage=4;};
    auto viewport=session.originalViewportRequested;session.originalViewportRequested=[r,viewport]{
        if(viewport){viewport();}
        if(r->stage==7)r->stage=8;
        else if(r->stage==11)r->stage=12;
        else if(r->stage==15){r->loaded=true;r->stage=16;}
    };
    auto failure=session.failed;session.failed=[failure,finish](const QString& error){if(failure)failure(error);finish(false,error);};
    auto output=session.output;session.output=[output](const QString& text){if(output)output(text);std::fprintf(stderr,"%s",qPrintable(text));};
    auto finished=session.finished;session.finished=[finished,finish,r]{if(finished)finished();if(!r->done)finish(false,"Game exited before restart validation completed");};
    auto* poll=new QTimer(&window);poll->setInterval(200);
    QObject::connect(poll,&QTimer::timeout,&window,[r,probe,finish,&session,&window]{
        const QFileInfo fault(QFileInfo(qEnvironmentVariable("MNM_RESTART_TEST_REPORT")).dir().filePath("restart-fault.bin"));
        if(!r->done&&fault.size()>0){finish(false,"Original mission fault captured in restart-fault.bin");return;}
        if(!r->done&&(r->stage==5||r->stage==13)&&!r->helper&&r->miniInput.isValid()&&r->miniInput.elapsed()>2000){
            QFile channel(QDir(session.evidenceDirectory()).filePath("channel.bin"));
            if(channel.open(QIODevice::ReadOnly)&&channel.seek(136)){
                const auto screen=channel.read(4);
                if(screen.size()==4&&qFromLittleEndian<quint32>(screen.constData())!=17){
                    if(r->miniAttempts>=12){finish(false,"Mini input retry bound exceeded");return;}
                    r->stage=r->stage==13?12:16;
                }
            }
        }
        if(r->done||(r->stage!=4&&r->stage!=8&&r->stage!=12&&r->stage!=16))return;
        const auto p=probe();if(p.fallback||!p.error.isEmpty()){finish(false,"Restart rendering failed: "+p.error);return;}
        if(!campaignResumeConfirmed(p,r->frames,r->source,true))return;
        if(r->stage==8){
            QFile events(QDir(session.evidenceDirectory()).filePath("events.bin"));
            if(!events.open(QIODevice::ReadOnly))return;
            const auto bytes=events.readAll();int loads=0;
            for(int at=16;at+64<=bytes.size();at+=64)
                if(qFromLittleEndian<quint32>(bytes.constData()+at+4)==35)++loads;
            if(loads!=r->restarts+1+(r->loaded?1:0))return;
            ++r->restarts;if(r->restarts==2){finish(true,{});return;}
        }
        const int next=r->stage==12?13:5;r->stage=9;r->waitingMini=next;
        const auto epoch=++r->miniEpoch;
        QTimer::singleShot(2000,&window,[r,&window,&session,finish,next,epoch]{
            if(r->done||epoch!=r->miniEpoch)return;
            auto* viewport=window.findChild<GlViewport*>("nativeGameViewport");
            if(!viewport||!viewport->isVisible()){r->stage=next;return;}
            window.activateWindow();window.raise();viewport->setFocus();
            const auto rect=viewport->imageRect();const auto origin=viewport->mapToGlobal(rect.topLeft().toPoint());
            auto* input=new QProcess(&window);
            r->helper=true;
            QObject::connect(input,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),&window,[r,input,finish](int code,QProcess::ExitStatus status){
                r->helper=false;r->miniInput.restart();
                if(code||status!=QProcess::NormalExit){
                    finish(false,"Escape failed: "+QString::fromLocal8Bit(input->readAllStandardError()));
                }
                input->deleteLater();
            });
            r->stage=next;
            const auto report=QFileInfo(qEnvironmentVariable("MNM_RESTART_TEST_REPORT")).dir().filePath(QString("mini-input-%1.json").arg(r->miniAttempts++));
            window.grab().save(report+".png");
            input->start("python3",{QDir::current().filePath("tools/menu-storage-input.py"),"--mode","mini",
                "--rect",QString::number(origin.x()),QString::number(origin.y()),QString::number(qRound(rect.width())),QString::number(qRound(rect.height())),
                "--skip-click","--input-channel",QDir(session.evidenceDirectory()).filePath("render-input.bin"),"--output",report});
        });
    });poll->start();
    session.preferencesStorePath=QFileInfo(path).dir().filePath("preferences.json");
    session.winePrefix=QFileInfo(path).dir().filePath("wineprefix");
    QTimer::singleShot(150000,&window,[finish]{finish(false,"Restart test deadline exceeded");});
    QTimer::singleShot(0,&window,[click]{click("launchGame");});
}
