#include "input_forwarder.hpp"
#include "rts_input_policy.hpp"
#include <QKeyEvent>
#include <QMouseEvent>
#include <QWheelEvent>
#include <X11/keysym.h>
#include <algorithm>

namespace {
uint8_t button(Qt::MouseButton value){
    return value==Qt::LeftButton?1:value==Qt::MiddleButton?2:value==Qt::RightButton?3:0;
}
unsigned virtualKey(const QKeyEvent& key){
    const auto code=key.key();if(code>=Qt::Key_A && code<=Qt::Key_Z)return unsigned(code);
    if(code>=Qt::Key_0 && code<=Qt::Key_9)return (key.modifiers()&Qt::KeypadModifier)?unsigned(0x60+code-Qt::Key_0):unsigned(code);
    if(code>=Qt::Key_F1 && code<=Qt::Key_F24)return unsigned(0x70+code-Qt::Key_F1);
    switch(code){
    case Qt::Key_Backspace:return 8;case Qt::Key_Tab:return 9;case Qt::Key_Return:case Qt::Key_Enter:return 13;
    case Qt::Key_Shift:return 16;case Qt::Key_Control:return 17;case Qt::Key_Alt:return 18;case Qt::Key_Pause:return 19;
    case Qt::Key_Escape:return 27;case Qt::Key_Space:return 32;case Qt::Key_PageUp:return 33;case Qt::Key_PageDown:return 34;
    case Qt::Key_End:return 35;case Qt::Key_Home:return 36;case Qt::Key_Left:return 37;case Qt::Key_Up:return 38;
    case Qt::Key_Right:return 39;case Qt::Key_Down:return 40;case Qt::Key_Insert:return 45;case Qt::Key_Delete:return 46;
    case Qt::Key_Semicolon:case Qt::Key_Colon:return 0xba;case Qt::Key_Equal:case Qt::Key_Plus:return 0xbb;
    case Qt::Key_Comma:case Qt::Key_Less:return 0xbc;case Qt::Key_Minus:case Qt::Key_Underscore:return 0xbd;
    case Qt::Key_Period:case Qt::Key_Greater:return 0xbe;case Qt::Key_Slash:case Qt::Key_Question:return 0xbf;
    case Qt::Key_QuoteLeft:case Qt::Key_AsciiTilde:return 0xc0;case Qt::Key_BracketLeft:case Qt::Key_BraceLeft:return 0xdb;
    case Qt::Key_Backslash:case Qt::Key_Bar:return 0xdc;case Qt::Key_BracketRight:case Qt::Key_BraceRight:return 0xdd;
    case Qt::Key_Apostrophe:case Qt::Key_QuoteDbl:return 0xde;default:return 0;
    }
}
unsigned panKey(const QKeyEvent& key){
    if(key.modifiers()&(Qt::ControlModifier|Qt::AltModifier|Qt::MetaModifier))return 0;
    switch(key.key()){
    case Qt::Key_W:return 38;case Qt::Key_A:return 37;
    case Qt::Key_S:return 40;case Qt::Key_D:return 39;
    default:return 0;
    }
}
}
InputForwarder::InputForwarder(GlViewport& viewport,WindowHost& host):QObject(&viewport),viewport_(viewport),host_(host){viewport.installEventFilter(this);}
InputForwarder::~InputForwarder(){release();viewport_.removeEventFilter(this);}
void InputForwarder::setTarget(xcb_window_t target,xcb_window_t coordinateWindow){if(target==target_ && coordinateWindow==coordinateWindow_)return;release();target_=target;coordinateWindow_=coordinateWindow;}
uint16_t InputForwarder::state(Qt::KeyboardModifiers modifiers) const{
    uint16_t result=0;
    if(modifiers & Qt::ShiftModifier)result|=XCB_MOD_MASK_SHIFT;
    if(modifiers & Qt::ControlModifier)result|=XCB_MOD_MASK_CONTROL;
    if(modifiers & Qt::AltModifier)result|=XCB_MOD_MASK_1;
    if(modifiers & Qt::MetaModifier)result|=XCB_MOD_MASK_4;
    for(auto b:buttons_)result|=uint16_t(XCB_BUTTON_MASK_1<<(b-1));
    return result;
}
void InputForwarder::modifiers(Qt::KeyboardModifiers modifiers,int key){
    if(!state_ || !target_)return;
    const Qt::KeyboardModifier flags[]={Qt::ShiftModifier,Qt::ControlModifier,Qt::AltModifier};
    const int qtKeys[]={Qt::Key_Shift,Qt::Key_Control,Qt::Key_Alt};
    for(unsigned i=0;i<3;++i){const unsigned vk=16+i;
        state_->key(vk,virtualKeys_.values().contains(vk) || (key!=qtKeys[i] && bool(modifiers&flags[i])));}
}
void InputForwarder::constrainPosition(){
    const auto pe32=viewport_.overlayFrameSize();
    const auto size=!pe32.isEmpty()?pe32:viewport_.frameSize();
    if(size.isEmpty())return;
    position_.setX(qBound(0,position_.x(),size.width()-1));
    position_.setY(qBound(0,position_.y(),size.height()-1));
}
bool InputForwarder::send(uint8_t type,uint8_t detail,uint16_t mask){
    constrainPosition();
    if(host_.sendInput(target_,type,detail,mask,position_,coordinateWindow_))return true;
    keys_.clear();buttons_.clear();virtualKeys_.clear();forwardedKeys_.clear();
    edgeScrollKeys_.clear();edgeScrollVks_.clear();
    const bool hadEdge=edgeScrollDx_!=0 || edgeScrollDy_!=0;
    edgeScrollDx_=0;edgeScrollDy_=0;
    wheel_=0;target_=0;
    if(state_)state_->clear();
    if(hadEdge && edgeScrollChanged)edgeScrollChanged(0,0);
    return false;
}
void InputForwarder::setEdgeScrolling(bool value){
    if(edgeScrolling_==value)return;
    edgeScrolling_=value;
    if(!edgeScrolling_)applyEdgeScroll(0,0,Qt::NoModifier);
}
void InputForwarder::setEdgeScrollMargin(int pixels){
    edgeScrollMargin_=std::clamp(pixels,1,128);
}
void InputForwarder::applyEdgeScroll(int dx,int dy,Qt::KeyboardModifiers mods){
    const int desiredX=dx<0?-1:(dx>0?1:0);
    const int desiredY=dy<0?-1:(dy>0?1:0);
    const bool want[4]={desiredX<0,desiredY<0,desiredX>0,desiredY>0};
    const xcb_keysym_t arrows[4]={XK_Left,XK_Up,XK_Right,XK_Down};
    bool stateChanged=false;
    for(unsigned i=0;i<4;++i){
        const unsigned vk=37u+i;
        const bool active=edgeScrollVks_.contains(vk);
        if(want[i]==active)continue;
        const uint8_t mapped=target_?host_.keycode(arrows[i]):0;
        if(want[i]){
            if(!mapped)continue;
            const bool alreadyHeld=forwardedKeys_.values().contains(mapped) || edgeScrollKeys_.contains(mapped);
            if(alreadyHeld || send(XCB_KEY_PRESS,mapped,state(mods))){
                edgeScrollVks_.insert(vk);edgeScrollKeys_.insert(mapped);
                if(state_){state_->key(vk,true);stateChanged=true;}
            }
        }else{
            edgeScrollVks_.remove(vk);
            if(mapped){
                edgeScrollKeys_.remove(mapped);
                if(target_ && !forwardedKeys_.values().contains(mapped))
                    send(XCB_KEY_RELEASE,mapped,state(mods));
            }
            if(state_){state_->key(vk,virtualKeys_.values().contains(vk));stateChanged=true;}
        }
    }
    const int nextDx=(edgeScrollVks_.contains(39u)?1:0)-(edgeScrollVks_.contains(37u)?1:0);
    const int nextDy=(edgeScrollVks_.contains(40u)?1:0)-(edgeScrollVks_.contains(38u)?1:0);
    if(nextDx!=edgeScrollDx_ || nextDy!=edgeScrollDy_){
        edgeScrollDx_=nextDx;edgeScrollDy_=nextDy;
        if(edgeScrollChanged)edgeScrollChanged(edgeScrollDx_,edgeScrollDy_);
    }
    if(stateChanged)heartbeat();
}
void InputForwarder::updateEdgeScroll(QPointF viewportPosition,Qt::KeyboardModifiers mods){
    if(!edgeScrolling_ || suspended_ || !target_ || !buttons_.isEmpty() || leftPending_ || boxDragging_){
        applyEdgeScroll(0,0,mods);
        return;
    }
    QRectF bounds=viewport_.imageRect();
    if(bounds.isEmpty())bounds=QRectF(viewport_.rect());
    if(bounds.width()<=0 || bounds.height()<=0){
        applyEdgeScroll(0,0,mods);
        return;
    }
    const double mx=std::min<double>(edgeScrollMargin_,std::max(1.0,bounds.width()/4.0));
    const double my=std::min<double>(edgeScrollMargin_,std::max(1.0,bounds.height()/4.0));
    int dx=0,dy=0;
    if(viewportPosition.x()<bounds.left()+mx)dx=-1;
    else if(viewportPosition.x()>=bounds.right()-mx)dx=1;
    if(viewportPosition.y()<bounds.top()+my)dy=-1;
    else if(viewportPosition.y()>=bounds.bottom()-my)dy=1;
    applyEdgeScroll(dx,dy,mods);
}
void InputForwarder::cancelNativeDrag(){
    const bool had=leftPending_||boxDragging_;
    leftPending_=false;boxDragging_=false;leftAllowBox_=false;
    if(had){
        if(hostPick_.updateBoxSelect)hostPick_.updateBoxSelect(std::nullopt,false,false);
        if(hostPick_.boxOverlayChanged)hostPick_.boxOverlayChanged(std::nullopt);
    }
}
void InputForwarder::release(){
    cancelNativeDrag();
    QSet<uint8_t> keys(forwardedKeys_.cbegin(),forwardedKeys_.cend());
    for(auto key:edgeScrollKeys_)keys.insert(key);
    const auto buttons=buttons_;
    for(auto key:keys)send(XCB_KEY_RELEASE,key,state({}));
    for(auto b:buttons){send(XCB_BUTTON_RELEASE,b,state({}));buttons_.remove(b);}
    keys_.clear();forwardedKeys_.clear();buttons_.clear();wheel_=0;
    edgeScrollKeys_.clear();edgeScrollVks_.clear();
    const bool hadEdge=edgeScrollDx_!=0 || edgeScrollDy_!=0;
    edgeScrollDx_=0;edgeScrollDy_=0;
    virtualKeys_.clear();
    if(state_){
        constrainPosition();
        const auto pe32=viewport_.overlayFrameSize();
        QSize stateSize=!pe32.isEmpty()?pe32:viewport_.frameSize();
        QPoint statePos=position_;
        if(stateSize.width()>2048 || stateSize.height()>2048){
            stateSize=QSize(qMin(stateSize.width(),2048),qMin(stateSize.height(),2048));
            statePos=QPoint(qBound(0,statePos.x(),stateSize.width()-1),qBound(0,statePos.y(),stateSize.height()-1));
        }
        state_->clear();state_->publish(false,statePos,stateSize);
    }
    if(hadEdge && edgeScrollChanged)edgeScrollChanged(0,0);
}
void InputForwarder::heartbeat(){
    if(state_){
        constrainPosition();
        const auto pe32=viewport_.overlayFrameSize();
        QSize stateSize=!pe32.isEmpty()?pe32:viewport_.frameSize();
        QPoint statePos=position_;
        if(stateSize.width()>2048 || stateSize.height()>2048){
            stateSize=QSize(qMin(stateSize.width(),2048),qMin(stateSize.height(),2048));
            statePos=QPoint(qBound(0,statePos.x(),stateSize.width()-1),qBound(0,statePos.y(),stateSize.height()-1));
        }
        state_->publish(!suspended_ && target_ && viewport_.hasFocus() && viewport_.isVisible(),statePos,stateSize);
    }
    if(hostPick_.heartbeat)hostPick_.heartbeat(!suspended_ && target_ && viewport_.isVisible());
}
bool InputForwarder::skipDialogue(){
    if(suspended_||!target_)return false;
    const auto code=host_.keycode(XK_F12);
    if(!code||forwardedKeys_.values().contains(code))return false;
    if(!send(XCB_KEY_PRESS,code,0))return false;
    return send(XCB_KEY_RELEASE,code,0);
}
bool InputForwarder::eventFilter(QObject* object,QEvent* event){
    if(object!=&viewport_)return false;
    if(event->type()==QEvent::FocusOut || event->type()==QEvent::Hide || event->type()==QEvent::WindowDeactivate){release();return false;}
    if(event->type()==QEvent::Leave){applyEdgeScroll(0,0,Qt::NoModifier);return false;}
    if(suspended_ || !target_)return false;
    if(event->type()==QEvent::ShortcutOverride){event->accept();return true;}
    if(event->type()==QEvent::KeyPress || event->type()==QEvent::KeyRelease){
        auto* key=static_cast<QKeyEvent*>(event);const auto code=key->nativeScanCode();
        if(code<8 || code>255)return false;
        if(key->isAutoRepeat() && event->type()==QEvent::KeyRelease)return true;
        if(event->type()==QEvent::KeyPress){
            // Keep the mapping chosen on press until physical release, even if
            // modifiers change. Resolve arrow codes on the target X server.
            const auto pan=wasdPanning_&&!reservedPanChords_.contains(panChord(key->key(),key->modifiers()))?panKey(*key):0;
            const auto vk=keys_.contains(uint8_t(code))?virtualKeys_.value(uint8_t(code)):(pan?pan:virtualKey(*key));
            const xcb_keysym_t arrows[]={XK_Left,XK_Up,XK_Right,XK_Down};
            const auto mapped=keys_.contains(uint8_t(code))?forwardedKeys_.value(uint8_t(code)):
                pan?host_.keycode(arrows[pan-37]):uint8_t(code);
            if(!mapped)return true;
            const bool alreadyHeld=forwardedKeys_.values().contains(mapped) || edgeScrollKeys_.contains(mapped);
            if((alreadyHeld && !keys_.contains(uint8_t(code))) || send(XCB_KEY_PRESS,mapped,state(key->modifiers()))){
                keys_.insert(uint8_t(code));forwardedKeys_.insert(uint8_t(code),mapped);virtualKeys_.insert(uint8_t(code),vk);
                if(state_ && vk)state_->key(vk,true);
            }
        }else if(keys_.contains(uint8_t(code))){
            const auto mapped=forwardedKeys_.take(uint8_t(code));
            const auto vk=virtualKeys_.take(uint8_t(code));keys_.remove(uint8_t(code));
            // An arrow, its WASD alias, and edge-scrolling may be held together.
            if(!forwardedKeys_.values().contains(mapped) && !edgeScrollKeys_.contains(mapped))
                send(XCB_KEY_RELEASE,mapped,state(key->modifiers()));
            if(state_ && vk)state_->key(vk,virtualKeys_.values().contains(vk) || edgeScrollVks_.contains(vk));
        }
        modifiers(key->modifiers(),key->key());heartbeat();
        event->accept();return true;
    }
    if(event->type()==QEvent::MouseMove || event->type()==QEvent::MouseButtonPress || event->type()==QEvent::MouseButtonDblClick || event->type()==QEvent::MouseButtonRelease){
        auto* mouse=static_cast<QMouseEvent*>(event);const auto b=button(mouse->button());QPoint point;
        const bool releasing=event->type()==QEvent::MouseButtonRelease;
        const bool decoupledActive=hostPick_.active && hostPick_.active() && hostPick_.updatePointer;
        if(!leftPending_ && buttons_.isEmpty() && hudHitTest_ && hudHitTest_(mouse->position())){
            applyEdgeScroll(0,0,mouse->modifiers());
            if(decoupledActive){
                QPoint hudPoint;
                viewport_.imagePoint(mouse->position(),hudPoint,true);
                hostPick_.updatePointer(hudPoint,viewport_.frameSize(),true);
            }
            return false;
        }
        if(!viewport_.imagePoint(mouse->position(),point,!buttons_.isEmpty() || leftPending_)){
            if(event->type()==QEvent::MouseMove)updateEdgeScroll(mouse->position(),mouse->modifiers());
            return false;
        }
        if(decoupledActive){
            const auto frameSize=viewport_.frameSize();
            if(event->type()==QEvent::MouseMove){
                if(leftPending_){
                    constexpr int kDragThresholdPx=6;
                    const int dist=(point-leftPendingOrigin_).manhattanLength();
                    if(!boxDragging_ && leftAllowBox_ && dist>=kDragThresholdPx)boxDragging_=true;
                    if(boxDragging_){
                        const QRect nativeBox=QRect(leftPendingOrigin_,point).normalized();
                        const bool additive=(mouse->modifiers()&(Qt::ShiftModifier|Qt::ControlModifier))!=0;
                        if(hostPick_.updateBoxSelect)hostPick_.updateBoxSelect(nativeBox,false,additive);
                        if(hostPick_.boxOverlayChanged)hostPick_.boxOverlayChanged(QRectF(leftPendingWidgetOrigin_,mouse->position()).normalized());
                    }
                    modifiers(mouse->modifiers());heartbeat();
                    event->accept();return true;
                }
                const auto dispatch=hostPick_.updatePointer(point,frameSize,false);
                position_=(dispatch.decoupled && dispatch.insideWorld)?dispatch.pe32SafePoint:point;
                send(XCB_MOTION_NOTIFY,0,state(mouse->modifiers()));
                updateEdgeScroll(mouse->position(),mouse->modifiers());
                modifiers(mouse->modifiers());heartbeat();
                event->accept();return true;
            }
            if(!b)return false;
            if(releasing && b==1 && leftPending_){
                const bool wasBox=boxDragging_;
                const QPoint origin=leftPendingOrigin_;
                const auto pressMods=leftPendingModifiers_;
                const QPoint fallbackSafe=leftPendingSafePoint_;
                leftPending_=false;boxDragging_=false;leftAllowBox_=false;
                if(wasBox){
                    const QRect finalBox=QRect(origin,point).normalized();
                    const bool additive=((mouse->modifiers()|pressMods)&(Qt::ShiftModifier|Qt::ControlModifier))!=0;
                    if(hostPick_.updateBoxSelect)hostPick_.updateBoxSelect(finalBox,true,additive);
                    if(hostPick_.boxOverlayChanged)hostPick_.boxOverlayChanged(std::nullopt);
                }else{
                    const auto clickDispatch=hostPick_.updatePointer(point,frameSize,false);
                    position_=(clickDispatch.decoupled && clickDispatch.insideWorld)?clickDispatch.pe32SafePoint:fallbackSafe;
                    const auto mods=mouse->modifiers()|pressMods;
                    modifiers(mods);
                    send(XCB_MOTION_NOTIFY,0,state(mods));
                    if(send(XCB_BUTTON_PRESS,1,state(mods))){
                        if(state_ && target_)state_->key(1,true);
                        send(XCB_BUTTON_RELEASE,1,state(mods)|uint16_t(XCB_BUTTON_MASK_1));
                        if(state_ && target_)state_->key(1,false);
                    }
                }
                if(buttons_.isEmpty())updateEdgeScroll(mouse->position(),mouse->modifiers());
                modifiers(mouse->modifiers());heartbeat();
                event->accept();return true;
            }
            const auto dispatch=hostPick_.updatePointer(point,frameSize,false);
            if(event->type()==QEvent::MouseButtonPress && b==1 && dispatch.decoupled && dispatch.insideWorld && dispatch.allowBoxSelect){
                viewport_.setFocus(Qt::MouseFocusReason);
                leftPending_=true;boxDragging_=false;leftAllowBox_=true;
                leftPendingOrigin_=point;leftPendingWidgetOrigin_=mouse->position();
                leftPendingModifiers_=mouse->modifiers();leftPendingSafePoint_=dispatch.pe32SafePoint;
                applyEdgeScroll(0,0,mouse->modifiers());
                modifiers(mouse->modifiers());heartbeat();
                event->accept();return true;
            }
            if(event->type()==QEvent::MouseButtonDblClick && b==1)cancelNativeDrag();
            position_=(dispatch.decoupled && dispatch.insideWorld)?dispatch.pe32SafePoint:point;
            if(releasing){
                if(buttons_.contains(b)){send(XCB_BUTTON_RELEASE,b,state(mouse->modifiers()));buttons_.remove(b);}
                if(buttons_.isEmpty())updateEdgeScroll(mouse->position(),mouse->modifiers());
            }else{
                viewport_.setFocus(Qt::MouseFocusReason);
                if(dispatch.decoupled && dispatch.insideWorld)send(XCB_MOTION_NOTIFY,0,state(mouse->modifiers()));
                if(send(XCB_BUTTON_PRESS,b,state(mouse->modifiers()))){
                    buttons_.insert(b);
                    applyEdgeScroll(0,0,mouse->modifiers());
                }
            }
            if(state_ && b && target_)state_->key(b==1?1:b==2?4:2,!releasing);
            modifiers(mouse->modifiers());heartbeat();
            event->accept();return true;
        }
        position_=point;
        if(event->type()==QEvent::MouseMove){
            send(XCB_MOTION_NOTIFY,0,state(mouse->modifiers()));
            updateEdgeScroll(mouse->position(),mouse->modifiers());
        }
        else if(!b)return false;
        else if(releasing){
            if(buttons_.contains(b)){send(XCB_BUTTON_RELEASE,b,state(mouse->modifiers()));buttons_.remove(b);}
            if(buttons_.isEmpty())updateEdgeScroll(mouse->position(),mouse->modifiers());
        }
        else {
            viewport_.setFocus(Qt::MouseFocusReason);
            if(send(XCB_BUTTON_PRESS,b,state(mouse->modifiers()))){
                buttons_.insert(b);
                applyEdgeScroll(0,0,mouse->modifiers());
            }
        }
        if(state_ && b && target_)state_->key(b==1?1:b==2?4:2,!releasing);
        modifiers(mouse->modifiers());heartbeat();
        event->accept();return true;
    }
    if(event->type()==QEvent::Wheel){
        auto* wheel=static_cast<QWheelEvent*>(event);QPoint point;
        if(hudHitTest_ && hudHitTest_(wheel->position()))return false;
        if(!viewport_.imagePoint(wheel->position(),point))return false;
        position_=point;wheel_=int(qBound(qint64(-1920),qint64(wheel_)+wheel->angleDelta().y(),qint64(1920)));
        // Preserve sub-notch deltas; bound one dispatch to 16 notches.
        int count=qBound(-16,wheel_/120,16);wheel_-=count*120;
        while(count && target_){const uint8_t b=count>0?4:5;send(XCB_BUTTON_PRESS,b,state(wheel->modifiers()));
            if(target_)send(XCB_BUTTON_RELEASE,b,state(wheel->modifiers())|uint16_t(XCB_BUTTON_MASK_1<<(b-1)));
            count+=count>0?-1:1;}
        modifiers(wheel->modifiers());heartbeat();
        event->accept();return true;
    }
    return false;
}
