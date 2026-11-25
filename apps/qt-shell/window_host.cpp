#include "window_host.hpp"
#include <QGuiApplication>
#include <QByteArray>
#include <cstdlib>
#include "host_timing_trace.hpp"

WindowHost::WindowHost() {
    if(QGuiApplication::platformName()!=QStringLiteral("xcb"))return;
    const auto legacy=qgetenv("MNM_LEGACY_DISPLAY");
    const auto encoded=qgetenv("MNM_LEGACY_XCOOKIE");
    int screen=0;
    if(!legacy.isEmpty()){
        const auto cookie=QByteArray::fromHex(encoded);
        if(!qEnvironmentVariableIsSet("MNM_NATIVE_OUTPUT_OWNER") || cookie.size()!=16 || cookie.toHex()!=encoded)return;
        char name[]="MIT-MAGIC-COOKIE-1";
        xcb_auth_info_t auth{int(sizeof(name)-1),name,int(cookie.size()),const_cast<char*>(cookie.constData())};
        connection_=xcb_connect_to_display_with_auth_info(legacy.constData(),&auth,&screen);
    }else connection_=xcb_connect(nullptr,&screen);
    if(xcb_connection_has_error(connection_))return;
    auto screens=xcb_setup_roots_iterator(xcb_get_setup(connection_));
    while(screen-- && screens.rem)xcb_screen_next(&screens);
    if(!screens.rem)return;
    root_=screens.data->root;
    constexpr char name[]="_NET_WM_NAME";
    auto* atom=xcb_intern_atom_reply(connection_,xcb_intern_atom(connection_,0,sizeof(name)-1,name),nullptr);
    if(atom){netName_=atom->atom;std::free(atom);}
}
WindowHost::~WindowHost(){if(connection_)xcb_disconnect(connection_);}
bool WindowHost::available() const{return root_ && !xcb_connection_has_error(connection_);}
uint8_t WindowHost::keycode(xcb_keysym_t symbol) const {
    if(!available())return 0;
    const auto* setup=xcb_get_setup(connection_);
    const auto first=setup->min_keycode;
    const auto count=unsigned(setup->max_keycode)-first+1;
    auto* mapping=xcb_get_keyboard_mapping_reply(connection_,xcb_get_keyboard_mapping(connection_,first,uint8_t(count)),nullptr);
    if(!mapping)return 0;
    const auto* symbols=xcb_get_keyboard_mapping_keysyms(mapping);
    uint8_t result=0;
    for(unsigned i=0;i<count && !result;++i)
        for(unsigned j=0;j<mapping->keysyms_per_keycode;++j)
            if(symbols[i*mapping->keysyms_per_keycode+j]==symbol){result=uint8_t(first+i);break;}
    std::free(mapping);
    return result;
}
QSet<xcb_window_t> WindowHost::windows() const {
    QSet<xcb_window_t> result;
    if(!available())return result;
    QVector<xcb_window_t> pending{root_};
    for(int depth=0;depth<5 && !pending.empty();++depth){
        QVector<xcb_window_t> next;
        for(auto window:pending){
            auto* tree=xcb_query_tree_reply(connection_,xcb_query_tree(connection_,window),nullptr);
            if(!tree)continue;
            const auto* children=xcb_query_tree_children(tree);
            for(int i=0;i<xcb_query_tree_children_length(tree) && result.size()<4096;++i)
                if(!result.contains(children[i])){result.insert(children[i]);next.append(children[i]);}
            std::free(tree);
        }
        pending=next;
    }
    return result;
}
QString WindowHost::title(xcb_window_t window) const {
    for(auto atom:{netName_,xcb_atom_t(XCB_ATOM_WM_NAME)}){
        if(!atom)continue;
        auto* property=xcb_get_property_reply(connection_,xcb_get_property(connection_,0,window,atom,XCB_GET_PROPERTY_TYPE_ANY,0,1024),nullptr);
        if(!property)continue;
        QString result;
        if(property->format==8)result=QString::fromUtf8(static_cast<const char*>(xcb_get_property_value(property)),xcb_get_property_value_length(property));
        std::free(property);
        if(!result.isEmpty())return result;
    }
    return {};
}
QVector<xcb_window_t> WindowHost::desktops(const QSet<xcb_window_t>& excluded) const {
    QVector<xcb_window_t> result;
    for(auto window:windows()){
        if(excluded.contains(window))continue;
        const auto name=title(window);
        if(name!=QStringLiteral("MagicMayhem") && !name.startsWith(QStringLiteral("MagicMayhem - ")))continue;
        auto* attributes=xcb_get_window_attributes_reply(connection_,xcb_get_window_attributes(connection_,window),nullptr);
        if(attributes && attributes->map_state==XCB_MAP_STATE_VIEWABLE)result.append(window);
        std::free(attributes);
    }
    return result;
}
bool WindowHost::lowerDesktop(xcb_window_t window) const {
    if(!available() || !window)return false;
    const uint32_t stack=XCB_STACK_MODE_BELOW;
    auto* error=xcb_request_check(connection_,xcb_configure_window_checked(connection_,window,XCB_CONFIG_WINDOW_STACK_MODE,&stack));
    const bool ok=!error;std::free(error);xcb_flush(connection_);return ok;
}
bool WindowHost::exists(xcb_window_t window) const {
    if(!available() || !window)return false;
    auto* tree=xcb_query_tree_reply(connection_,xcb_query_tree(connection_,window),nullptr);
    const bool present=tree;std::free(tree);return present;
}
bool WindowHost::descendantOf(xcb_window_t window,xcb_window_t ancestor) const {
    if(!available())return false;
    for(int depth=0;window && depth<16;++depth){
        if(window==ancestor)return true;
        auto* tree=xcb_query_tree_reply(connection_,xcb_query_tree(connection_,window),nullptr);
        if(!tree)return false;
        window=tree->parent;std::free(tree);
    }
    return false;
}
xcb_window_t WindowHost::inputWindow(xcb_window_t desktop,QSize size) const{
    if(!available() || !desktop || size.isEmpty())return 0;
    QVector<xcb_window_t> pending{desktop};xcb_window_t candidate=0;int visited=0;
    for(int depth=0;depth<8 && !pending.isEmpty();++depth){
        QVector<xcb_window_t> next,matches;
        for(auto window:pending){
            if(++visited>4096)return 0;
            auto* attributes=xcb_get_window_attributes_reply(connection_,xcb_get_window_attributes(connection_,window),nullptr);
            auto* geometry=xcb_get_geometry_reply(connection_,xcb_get_geometry(connection_,window),nullptr);
            constexpr uint32_t inputMask=XCB_EVENT_MASK_KEY_PRESS|XCB_EVENT_MASK_KEY_RELEASE|XCB_EVENT_MASK_BUTTON_PRESS|XCB_EVENT_MASK_BUTTON_RELEASE|XCB_EVENT_MASK_POINTER_MOTION;
            if(depth>0 && attributes && geometry && attributes->map_state==XCB_MAP_STATE_VIEWABLE && attributes->_class==XCB_WINDOW_CLASS_INPUT_OUTPUT &&
               (attributes->all_event_masks&inputMask)==inputMask &&
               geometry->width==size.width() && geometry->height==size.height())matches.append(window);
            std::free(attributes);std::free(geometry);
            auto* tree=xcb_query_tree_reply(connection_,xcb_query_tree(connection_,window),nullptr);
            if(tree){const auto* children=xcb_query_tree_children(tree);
                for(int i=0;i<xcb_query_tree_children_length(tree);++i)next.append(children[i]);
                std::free(tree);}
        }
        if(matches.size()>1)return 0;
        if(matches.size()==1)candidate=matches.front();
        pending=next;
    }
    return candidate;
}
xcb_window_t WindowHost::desktopInputWindow(xcb_window_t desktop,QSize frameSize) const{
    if(!available() || !desktop || frameSize.isEmpty() || frameSize.width()>2048 || frameSize.height()>2048)return 0;
    auto* geometry=xcb_get_geometry_reply(connection_,xcb_get_geometry(connection_,desktop),nullptr);
    const bool matches=geometry && QSize(geometry->width,geometry->height)==frameSize;
    std::free(geometry);if(!matches)return 0;
    // Bind only a unique named original game window, never an arbitrary smaller
    // input subscriber (IME, dialog or Wine desktop). Preserve the existing
    // exact-frame selector for clients without this build's game title.
    QVector<xcb_window_t> pending{desktop};xcb_window_t candidate=0;int visited=0;
    for(int depth=0;depth<8 && !pending.isEmpty();++depth){
        QVector<xcb_window_t> next;
        for(auto window:pending){
            if(++visited>4096)return 0;
            if(depth>0 && title(window)==QStringLiteral("Magic & Mayhem")){
                auto* a=xcb_get_window_attributes_reply(connection_,xcb_get_window_attributes(connection_,window),nullptr);
                auto* g=xcb_get_geometry_reply(connection_,xcb_get_geometry(connection_,window),nullptr);
                auto* p=xcb_translate_coordinates_reply(connection_,xcb_translate_coordinates(connection_,window,desktop,0,0),nullptr);
                constexpr uint32_t mask=XCB_EVENT_MASK_KEY_PRESS|XCB_EVENT_MASK_KEY_RELEASE|XCB_EVENT_MASK_BUTTON_PRESS|XCB_EVENT_MASK_BUTTON_RELEASE|XCB_EVENT_MASK_POINTER_MOTION;
                const bool valid=a && g && p && a->map_state==XCB_MAP_STATE_VIEWABLE && a->_class==XCB_WINDOW_CLASS_INPUT_OUTPUT &&
                    (a->all_event_masks&mask)==mask && g->width>0 && g->height>0 && g->width<=2048 && g->height<=2048 &&
                    p->dst_x<frameSize.width() && p->dst_y<frameSize.height() && p->dst_x+g->width>0 && p->dst_y+g->height>0;
                std::free(a);std::free(g);std::free(p);
                if(valid){if(candidate)return 0;candidate=window;}
            }
            auto* tree=xcb_query_tree_reply(connection_,xcb_query_tree(connection_,window),nullptr);
            if(!tree)return 0;
            const auto* children=xcb_query_tree_children(tree);
            for(int i=0;i<xcb_query_tree_children_length(tree);++i)next.append(children[i]);
            std::free(tree);
        }
        pending=next;
    }
    if(!pending.isEmpty())return 0;
    return candidate?candidate:inputWindow(desktop,frameSize);
}
bool WindowHost::sendInput(xcb_window_t window,uint8_t type,uint8_t detail,uint16_t state,QPoint position,xcb_window_t coordinateWindow) const{
    HostTimingTrace trace("legacy-x11-input");
    if(!available() || !window)return false;
    if(coordinateWindow){
        auto* translated=xcb_translate_coordinates_reply(connection_,xcb_translate_coordinates(connection_,coordinateWindow,window,position.x(),position.y()),nullptr);
        if(!translated)return false;
        position={translated->dst_x,translated->dst_y};std::free(translated);
    }
    auto* coordinates=xcb_translate_coordinates_reply(connection_,xcb_translate_coordinates(connection_,window,root_,position.x(),position.y()),nullptr);
    if(!coordinates)return false;
    // Key, button and motion events have the same wire layout.
    xcb_key_press_event_t event{};event.response_type=type;event.detail=detail;event.root=root_;event.event=window;
    event.event_x=position.x();event.event_y=position.y();event.root_x=coordinates->dst_x;event.root_y=coordinates->dst_y;
    event.state=state;event.same_screen=1;std::free(coordinates);
    uint32_t mask=type==XCB_KEY_PRESS?XCB_EVENT_MASK_KEY_PRESS:type==XCB_KEY_RELEASE?XCB_EVENT_MASK_KEY_RELEASE:
        type==XCB_BUTTON_PRESS?XCB_EVENT_MASK_BUTTON_PRESS:type==XCB_BUTTON_RELEASE?XCB_EVENT_MASK_BUTTON_RELEASE:XCB_EVENT_MASK_POINTER_MOTION;
    auto* error=xcb_request_check(connection_,xcb_send_event_checked(connection_,0,window,mask,reinterpret_cast<const char*>(&event)));
    const bool ok=!error;std::free(error);xcb_flush(connection_);return ok;
}
