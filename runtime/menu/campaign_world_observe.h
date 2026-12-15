/* First three original gameplay ticks after each confirmed full World exit;
 * bounded observation only, no extra ticks or simulation replacement. */
static u32 campaign_world_ticks,campaign_exit_ticks;
#include "gameplay_fps.h"
#include "creature_hover.h"
#include "order_lines.h"
#include "idle_creatures.h"
#include "hud_actions.h"
#include "map_resource_boundaries.h"
#include "dialogue_skip.h"
#include "dialogue_card.h"
#include "cursor_shape.h"
static void campaign_exit_record(void* object,u32 event){
    if(campaign_exit_ticks>=16)return;
    u8* p=object;if(p!=(u8*)0x6cbb78||!readable(p,0x1031b))return;
    record(event,object,((u32)p[0x100a0])|((u32)p[0x100a1]<<8),((u32)p[0x100a2])|((u32)p[0x100a3]<<8)|((u32)p[0x100a4]<<16));
}
static u32 THIS campaign_world_tick(void* object){
    u32 error=GetLastError();
    dialogue_skip_before_tick(object);
    int sample=campaign_world_ticks<3&&object==(void*)0x6cbb78&&readable(object,0x47)&&
        get((void*)0x689920)==5&&get(object)==0x5c5dd8&&get((u8*)object+4)==2&&get((void*)0x6f34e0)==(u32)object;
    if(menu_version>=8)menu_poll(object,0);
    int exit_sample=object==(void*)0x6cbb78&&campaign_exit_ticks<16&&readable(object,0x100a5)&&(((u8*)object)[0x100a0]||((u8*)object)[0x100a1]);
    if(sample&&!campaign_world_ticks)map_resource_snapshot(1,0);
    if(exit_sample){campaign_restart_ready=0;campaign_restart_armed=0;campaign_restart_loaded=0;campaign_restart_rebuild=0;map_resource_snapshot(2,0);}
    if(exit_sample)campaign_exit_record(object,26);
    if(sample)record(11,object,campaign_world_ticks,0);
    campaign_restart_capture(object);
    campaign_history_scan(object);
    HISTORY_LIVE_CONTROL(object);
    gameplay_fps_open();
    creature_hover_open();
    dialogue_card_open();
    cursor_shape_open();
    const int measure=gameplay_fps_words&&object==(void*)0x6cbb78;
    const u32 before=measure?get((void*)0x6c4830):0;
    combat_route_begin(object);
    combat_decisions_begin(object);
    combat_search_begin(object);
    ordinary_route_begin(object);
    SetLastError(error);u32 result=((TickFn)0x46afc0)(object);error=GetLastError();
    combat_route_end();
    combat_trace_sample(object);SetLastError(error);
    dialogue_skip_tick(object);SetLastError(error);
    creature_hover_sample(object);
    if(object==(void*)0x6cbb78){idle_creatures_sample();hud_actions_sample();}
    dialogue_card_sample(object);
    cursor_shape_sample();
    if(measure)mnm_gameplay_fps_publish(gameplay_fps_words,before,get((void*)0x6c4830),&gameplay_fps_previous,&gameplay_fps_observed);
    if(exit_sample)map_resource_snapshot(3,result);
    if(menu_version>=8)menu_poll(object,0);
    if(sample){record(12,object,campaign_world_ticks,result);++campaign_world_ticks;}
    if(object==(void*)0x6cbb78){if(admission_file){semantic_state_sample();hud_state_sample();latch_sample(0,0,0);}++admission_world_returns;frame_input_sample(1,0,object,0,0,result,error);gameplay_sample();admission_sample(1,0,0);order_sample(1,0,0,0);}
    if(exit_sample){campaign_exit_record(object,27);u8* owner=(u8*)get((void*)0x6f34e0);if(readable(owner,8))record(28,object,get(owner),get(owner+4));++campaign_exit_ticks;}
    if(exit_sample&&get((u8*)object+8)==0&&get((void*)0x6f34e0)!=(u32)object)campaign_world_ticks=0;
    SetLastError(error);return result;
}
static int install_campaign_world_observe(void){
    const u8 bytes[]={0x83,0xec,0x74,0x53,0x55,0x56,0x8b,0xf1};u32 old,restore;
    if(!readable((void*)0x5c5de8,4)||get((void*)0x5c5de8)!=0x46afc0||
       !readable((void*)0x46afc0,8)||!equal((void*)0x46afc0,bytes,8)||
       !map_resource_open()||(menu_version>=8&&!install_dialogue_skip())||!VirtualProtect((void*)0x5c5de8,4,0x40,&old))return 0;
    put((void*)0x5c5de8,(u32)&campaign_world_tick);VirtualProtect((void*)0x5c5de8,4,old,&restore);return 1;
}
