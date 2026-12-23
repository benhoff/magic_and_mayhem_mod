#include "battle_result_widget.hpp"
#include "menu_preview.hpp"
#include "main_menu_widget.hpp"
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFontMetrics>
#include <QLabel>
#include <QKeyEvent>
#include <QPushButton>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <cstdio>
#include <stdexcept>
static void require(bool ok,const char* message) { if (!ok) throw std::runtime_error(message); }
static void write(const QString& path,const QByteArray& bytes) {
    QFile f(path); require(f.open(QIODevice::WriteOnly) && f.write(bytes)==bytes.size(),"fixture write");
}
int main(int argc,char** argv) {
    QApplication app(argc,argv);
    try {
        QTemporaryDir temporary; require(temporary.isValid(),"temporary directory"); const auto root=temporary.path();
        require(QDir().mkpath(root+"/CFG") && QDir().mkpath(root+"/Interface/BattleEnd/800x600"),"fixture directories");
        write(root+"/CFG/interface screens text.cfg","[STRINGS]\nSTR_07=Achievement\nSTR_08=Experience Points\nSTR_09=Total\nSTR_10=OK\nSTR_93=Rating:\n");
        QByteArray layout("[GLOBAL]\n");
        for (int i=1;i<=21;++i) {
            const int top=20+20*i;
            const QString text=i==1?"7":i==2?"8":i==17?"9":i==19?"/  0":i==21?"93":"";
            layout+=QString("[TEXT_%1]\nRect2=50,%2,750,%3\nText=%4\nTextFlags=%5\nFont=%6\n").arg(i).arg(top).arg(top+20).arg(text).arg(i%2?"LEFT":"RIGHT").arg(i==17 || i==21?"SMALL":"LARGE").toLatin1();
        }
        layout+="[TEXTBUTTON_1]\nRect2=325,545,475,590\nText=10\nFont=LARGE\n";
        for (const QString& name:{QString("Victory"),QString("Defeat")}) {
            write(root+"/Interface/BattleEnd/screen (Battle End - "+name+").cfg",layout);
            QImage image(800,600,QImage::Format_RGB32); image.fill(name=="Victory"?QColor(90,120,150):QColor(150,120,90));
            require(image.save(root+"/Interface/BattleEnd/800x600/Battle "+name+" Screen 800-600.JPG","JPG"),"fixture background");
        }
        BattleResultWidget widget; QString error;
        require(widget.loadAssets(root,BattleResultWidget::Outcome::Victory,&error) && error.isEmpty(),"victory load without BackgroundFile");
        widget.show(); widget.focusContinue(); app.processEvents();
        auto text=[&](int i){return widget.findChild<QLabel*>(QString("battleResultText%1").arg(i));};
        auto* button=widget.findChild<QPushButton*>("battleResultContinue");
        require(text(1)->text()=="Achievement" && text(2)->text()=="Experience Points" && button->text()=="OK","fixed configured labels");
        require(text(3)->isHidden() && text(18)->isHidden(),"no invented result values");
        BattleResultWidget::Results results; results.rewards[0]={"<b>Literal reward</b>","120"}; results.rewards[6]={"Seventh","7"};
        results.totalPoints="127"; results.maximumPoints="300"; widget.setResults(results);
        require(text(3)->text()==results.rewards[0].achievement && text(3)->textFormat()==Qt::PlainText && text(16)->text()=="7","all rewards and plain text");
        require(text(18)->text()=="127" && text(19)->text()=="/  300" && text(17)->isVisible() && text(21)->isHidden(),"totals presentation");
        require(text(2)->alignment().testFlag(Qt::AlignRight) && text(17)->font().pixelSize()==22,"alignment and font roles");
        int calls=0; QObject::connect(&widget,&BattleResultWidget::continueRequested,&widget,[&]{++calls;});
        button->click(); require(calls==1,"OK intent");
        for (int key:{Qt::Key_Return,Qt::Key_Escape}) {
            QKeyEvent event(QEvent::KeyPress,key,Qt::NoModifier); QApplication::sendEvent(button,&event);
        }
        require(calls==3,"keyboard intent from child");
        QKeyEvent repeat(QEvent::KeyPress,Qt::Key_Return,Qt::NoModifier,QString(),true); QApplication::sendEvent(button,&repeat);
        require(calls==3,"repeat ignored");
        require(widget.loadAssets(root,BattleResultWidget::Outcome::Defeat,&error),"defeat reload");
        require(widget.outcome()==BattleResultWidget::Outcome::Defeat && text(4)->text()=="120","data preserved across outcome reload");
        results={}; results.summary="Sample defeat"; results.rating="Sample rating"; results.title="Defeat!"; results.totalPoints="999"; widget.setResults(results);
        require(text(3)->isHidden() && text(16)->text().isEmpty() && text(20)->isVisible() && text(21)->isVisible() && text(21)->text()=="Rating: Sample rating" && text(17)->isHidden() && text(18)->isHidden(),"stale rewards cleared and rating excludes totals");
        widget.resize(1200,600); app.processEvents();
        require(widget.contentRect()==QRect(200,0,800,600) && button->geometry()==QRect(525,545,150,45),"letterbox geometry");
        auto capture=widget.grab().toImage(); auto pixel=capture.pixelColor(210,10);
        require(capture.pixelColor(10,10)==QColor(Qt::black) && qAbs(pixel.red()-150)<4 && qAbs(pixel.blue()-90)<4,"outcome background and black bars");
        widget.resize(400,600); app.processEvents(); require(button->geometry()==QRect(163,423,75,23),"scaled geometry");
        write(root+"/Interface/BattleEnd/screen (Battle End - Victory).cfg",QByteArray(layout).replace("TextFlags=RIGHT","TextFlags=INVALID"));
        require(!widget.loadAssets(root,BattleResultWidget::Outcome::Victory,&error) && !error.isEmpty() && widget.outcome()==BattleResultWidget::Outcome::Defeat && text(20)->text()=="Sample defeat","transactional rejection");
        write(root+"/Interface/BattleEnd/screen (Battle End - Victory).cfg",layout);
        widget.hide(); MenuPreview preview; require(preview.openBattleResults(root,BattleResultWidget::Outcome::Victory,&error),"preview opens");
        preview.show(); app.processEvents(); auto* stack=preview.findChild<QStackedWidget*>(); auto* result=preview.findChild<BattleResultWidget*>();
        require(stack->currentWidget()==result && result->findChild<QPushButton*>("battleResultContinue")->hasFocus(),"result focus");
        result->findChild<QPushButton*>("battleResultContinue")->click();
        require(stack->currentWidget()==preview.findChild<MainMenuWidget*>(),"continue returns to native main preview");
        write(root+"/Interface/BattleEnd/800x600/Battle Victory Screen 800-600.JPG","bad JPEG");
        require(!widget.loadAssets(root,BattleResultWidget::Outcome::Victory,&error),"corrupt background rejected");

        // Regression coverage for realistic 800x600 Victory/Defeat CFG layout:
        // long summary wraps & fits inside bounds, 7 reward rows compact cleanly above summary
        // without overlapping summary or spilling past the parchment border, long row/title text
        // shrinks to fit, and pre-prefixed Rating strings are not double-prefixed.
        QImage okBg(800,600,QImage::Format_RGB32); okBg.fill(QColor(180,155,110));
        require(okBg.save(root+"/Interface/BattleEnd/800x600/Battle Victory Screen 800-600.JPG","JPG"),"restore victory background");
        QByteArray victoryCfg("[GLOBAL]\n"
            "[TEXT_1]\nFont=LARGE\nRect2=50,125,399,160\nText=7\nTextFlags=LEFT\n"
            "[TEXT_2]\nFont=LARGE\nRect2=400,125,750,160\nText=8\nTextFlags=RIGHT\n");
        const int rowTops[7]={190,240,290,340,390,440,475};
        for (int r=0;r<7;++r) {
            victoryCfg+=QString("[TEXT_%1]\nFont=LARGE\nRect2=50,%2,660,%3\nText=\nTextFlags=LEFT\n"
                                "[TEXT_%4]\nFont=LARGE\nRect2=660,%2,750,%3\nText=\nTextFlags=RIGHT\n")
                .arg(3+r*2).arg(rowTops[r]).arg(rowTops[r]+35).arg(4+r*2).toLatin1();
        }
        victoryCfg+="[TEXT_17]\nFont=SMALL\nRect2=50,500,575,525\nText=9\nTextFlags=RIGHT\n"
            "[TEXT_18]\nFont=LARGE\nRect2=566,489,673,536\nText=0\nTextFlags=RIGHT\n"
            "[TEXT_19]\nFont=LARGE\nRect2=683,489,790,536\nText=/  0\nTextFlags=LEFT\n"
            "[TEXT_20]\nFont=LARGE\nRect2=10,440,790,480\nText=\nTextFlags=CENTRE\n"
            "[TEXT_21]\nFont=SMALL\nRect2=15,500,575,525\nText=93\nTextFlags=LEFT\n"
            "[TEXTBUTTON_1]\nFont=LARGE\nRect2=325,545,475,590\nText=10\n";
        write(root+"/Interface/BattleEnd/screen (Battle End - Victory).cfg",victoryCfg);
        BattleResultWidget fitWidget;
        require(fitWidget.loadAssets(root,BattleResultWidget::Outcome::Victory,&error),"load realistic victory cfg");
        BattleResultWidget::Results crowded;
        crowded.title="Campaign Complete - The Extraordinarily Long Citadel of the Dark Overlord";
        crowded.rewards[0]={"Region conquered","40"};
        crowded.rewards[1]={"Difficulty bonus (Wizard)","60"};
        crowded.rewards[2]={"First clear bonus","30"};
        crowded.rewards[3]={"Mission quest bonus","75"};
        crowded.rewards[4]={"Ingredient: Mandrake Root","NEW"};
        crowded.rewards[5]={"Grimoire entries discovered","+3"};
        crowded.rewards[6]={"Unlocked: The Extraordinarily Long Valley of Eternal Shadows and Mayhem","NEW"};
        crowded.totalPoints="205";
        crowded.maximumPoints="1250";
        crowded.summary="Cornelius has conquered all realms and mastered Magic & Mayhem! "
                        "(22 regions cleared - 1500 XP - 40 Grimoire entries - 30 spells learned)";
        fitWidget.setResults(crowded);
        auto checkFits=[&](BattleResultWidget& w,const QSize& sz) {
            w.resize(sz); w.show(); app.processEvents();
            const QRect canvas=w.contentRect();
            for (auto* lbl:w.findChildren<QLabel*>()) {
                if (lbl->isHidden() || lbl->text().isEmpty()) continue;
                require(canvas.contains(lbl->geometry()),"label geometry inside canvas");
                const QFontMetrics fm(lbl->font());
                if (lbl->wordWrap()) {
                    const QRect br=fm.boundingRect(QRect(0,0,lbl->width(),10000),
                                                   int(lbl->alignment())|Qt::TextWordWrap,lbl->text());
                    require(br.width()<=lbl->width() && br.height()<=lbl->height(),
                            "wrapped label text must fit inside geometry");
                } else {
                    require(fm.horizontalAdvance(lbl->text())<=lbl->width(),
                            "single-line label text must fit inside width");
                }
            }
        };
        for (const QSize& sz:{QSize(800,600),QSize(1440,1000),QSize(400,600)}) {
            checkFits(fitWidget,sz);
            auto* row7=fitWidget.findChild<QLabel*>("battleResultText15");
            auto* summaryLbl=fitWidget.findChild<QLabel*>("battleResultText20");
            auto* totalsLbl=fitWidget.findChild<QLabel*>("battleResultText18");
            auto* maxLbl=fitWidget.findChild<QLabel*>("battleResultText19");
            require(!row7->geometry().intersects(summaryLbl->geometry()),"row 7 must not overlap victory summary");
            require(row7->geometry().bottom()<summaryLbl->geometry().top(),"row 7 must sit above victory summary");
            require(totalsLbl->isVisible() && maxLbl->isVisible(),"totals visible on victory");
        }
        // Pre-prefixed rating strings must not duplicate "Rating:".
        crowded.rating="Rating: Initiate (100%)";
        fitWidget.setResults(crowded);
        require(fitWidget.findChild<QLabel*>("battleResultText21")->text()=="Rating: Initiate (100%)",
                "pre-prefixed rating must not duplicate label");
        return 0;
    } catch (const std::exception& failure) { std::fprintf(stderr,"Battle result test: %s\n",failure.what()); return 1; }
}
