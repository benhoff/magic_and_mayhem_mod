#pragma once
#include "gl_viewport.hpp"
#include "window_host.hpp"
#include <QObject>
#include <QSet>
#include <QHash>
#include <functional>
#include <utility>
#include "input_state.hpp"

// Targeted X11 message forwarding; does not change desktop focus or inject
// global input. Windows polling/DirectInput compatibility needs live evidence.
class InputForwarder final:public QObject {
public:
    InputForwarder(GlViewport& viewport,WindowHost& host);
    ~InputForwarder() override;
    void setTarget(xcb_window_t target,xcb_window_t coordinateWindow=0);
    xcb_window_t target() const{return target_;}
    bool suspended() const{return suspended_;}
    void release();
    void setState(InputState* state){release();state_=state;}
    void heartbeat();
    bool skipDialogue();
    void suspend(bool value){if(value)release();suspended_=value;heartbeat();}
    void setWasdPanning(bool value){if(value!=wasdPanning_){release();wasdPanning_=value;}}
    void setReservedPanChords(const QSet<int>& value){if(value!=reservedPanChords_){release();reservedPanChords_=value;}}
    // Native viewport edge-scrolling translates native viewport edge proximity
    // into PE32 arrow key holds rather than relying on PE32 seeing x=639/y=479.
    void setEdgeScrolling(bool value);
    bool edgeScrolling() const{return edgeScrolling_;}
    void setEdgeScrollMargin(int pixels);
    int edgeScrollMargin() const{return edgeScrollMargin_;}
    std::pair<int,int> edgeScrollDirection() const{return {edgeScrollDx_,edgeScrollDy_};}
    std::function<void(int,int)> edgeScrollChanged;
protected:
    bool eventFilter(QObject* object,QEvent* event) override;
private:
    bool send(uint8_t type,uint8_t detail,uint16_t state);
    void constrainPosition();
    uint16_t state(Qt::KeyboardModifiers modifiers) const;
    void modifiers(Qt::KeyboardModifiers modifiers,int key=0);
    void updateEdgeScroll(QPointF viewportPosition,Qt::KeyboardModifiers mods);
    void applyEdgeScroll(int dx,int dy,Qt::KeyboardModifiers mods);
    GlViewport& viewport_;WindowHost& host_;xcb_window_t target_=0,coordinateWindow_=0;
    QSet<uint8_t> keys_,buttons_;QPoint position_;int wheel_=0;
    bool suspended_=false,wasdPanning_=true,edgeScrolling_=false;
    int edgeScrollMargin_=12,edgeScrollDx_=0,edgeScrollDy_=0;
    QHash<uint8_t,unsigned> virtualKeys_;InputState* state_=nullptr;
    QHash<uint8_t,uint8_t> forwardedKeys_;
    QSet<unsigned> edgeScrollVks_;
    QSet<uint8_t> edgeScrollKeys_;
    QSet<int> reservedPanChords_;
};
