#include "idle_creatures_overlay.hpp"
#include "gl_viewport.hpp"
#include "creature_hover.hpp"
#include <QApplication>
#include <QKeyEvent>
#include <QLabel>
#include <QPushButton>
IdleCreaturesOverlay::IdleCreaturesOverlay(GlViewport& viewport):QObject(&viewport),viewport_(viewport){
    button_=new QPushButton(&viewport);button_->setObjectName("findIdleCreature");
    button_->setFocusPolicy(Qt::NoFocus);button_->setCursor(Qt::PointingHandCursor);
    button_->setAccessibleName("Find next idle creature");
    button_->setToolTip("Select and center on the next idle creature (F2).\nCreatures following, guarding or producing mana are excluded.");
    button_->setStyleSheet("QPushButton { color: #fff5d6; background: #30251a; border: 1px solid #ad915c; border-radius: 3px; padding: 5px 9px; } QPushButton:hover { background: #59442b; } QPushButton:disabled { color: #b8aa91; }");
    feedback_=new QLabel(&viewport);feedback_->setObjectName("idleCreatureFeedback");
    feedback_->setTextFormat(Qt::PlainText);feedback_->setAttribute(Qt::WA_TransparentForMouseEvents);
    feedback_->setStyleSheet("QLabel { color: #fff5d6; background: rgba(18,14,10,220); padding: 3px 6px; border-radius: 3px; }");
    button_->hide();feedback_->hide();
    connect(button_,&QPushButton::pressed,this,[this]{
        refresh();pressedSession_=current_?current_->session:0;pressedOwner_=current_?current_->owner:80;
    });
    connect(button_,&QPushButton::clicked,this,[this]{
        refresh();if(current_&&current_->session==pressedSession_&&current_->owner==pressedOwner_)find();
    });
    timer_.setInterval(50);connect(&timer_,&QTimer::timeout,this,&IdleCreaturesOverlay::refresh);timer_.start();
    qApp->installEventFilter(this);
}
IdleCreaturesOverlay::~IdleCreaturesOverlay(){qApp->removeEventFilter(this);delete button_;delete feedback_;}
void IdleCreaturesOverlay::refresh(){
    current_=state?state():std::nullopt;
    if(!current_||!current_->ready||!viewport_.isVisible()||!viewport_.ready()||
       viewport_.frameSize().isEmpty()||!viewport_.error().isEmpty()||!viewport_.window()->isActiveWindow()){
        current_.reset();button_->hide();feedback_->hide();session_=0;return;
    }
    if(session_!=current_->session||owner_!=current_->owner){
        session_=current_->session;owner_=current_->owner;ack_=current_->ack;feedback_->clear();
    }
    button_->setText(QString("Idle: %1  (F2)").arg(current_->count));
    button_->setEnabled(current_->count&&!current_->pending);
    if(current_->pending)feedback_->setText("Finding idle creature…");
    else if(current_->ack!=ack_){
        ack_=current_->ack;
        const auto title=creatureTypeTitle(current_->type);
        feedback_->setText(current_->outcome==MNM_IDLE_FOUND?QString("%1 selected").arg(title.isEmpty()?"Creature":title):
            current_->outcome==MNM_IDLE_EMPTY?"No idle creatures":
            current_->outcome==MNM_IDLE_REFUSED?"Could not select creature — try again":"Finder unavailable — try again");
    }
    const QRect image=viewport_.imageRect().toRect();button_->adjustSize();
    button_->move(qMax(image.left(),image.right()-button_->width()-11),image.top()+12);
    button_->show();button_->raise();feedback_->adjustSize();
    feedback_->move(qMax(image.left(),image.right()-feedback_->width()-11),button_->geometry().bottom()+5);
    feedback_->setVisible(!feedback_->text().isEmpty());feedback_->raise();
}
void IdleCreaturesOverlay::find(){
    refresh();if(!current_||current_->pending)return;
    viewport_.setFocus(Qt::OtherFocusReason);
    if(!current_->count){feedback_->setText("No idle creatures");refresh();return;}
    if(!findNext||!findNext())feedback_->setText("Finder unavailable — try again");
    refresh();
}
bool IdleCreaturesOverlay::eventFilter(QObject* object,QEvent* event){
    if(object!=&viewport_)return false;
    if(event->type()==QEvent::Hide||event->type()==QEvent::FocusOut){keyHeld_=false;refresh();}
    if(event->type()!=QEvent::ShortcutOverride&&event->type()!=QEvent::KeyPress&&event->type()!=QEvent::KeyRelease)return false;
    const auto* key=static_cast<QKeyEvent*>(event);
    if(key->key()!=Qt::Key_F2)return false;
    if(event->type()==QEvent::KeyRelease&&keyHeld_){
        if(!key->isAutoRepeat())keyHeld_=false;
        event->accept();return true;
    }
    if(key->modifiers()!=Qt::NoModifier)return false;
    refresh();
    if(!current_&&!keyHeld_)return false;
    if(event->type()==QEvent::KeyPress&&!key->isAutoRepeat()){keyHeld_=true;find();}
    if(event->type()==QEvent::KeyRelease&&!key->isAutoRepeat())keyHeld_=false;
    event->accept();return true;
}
