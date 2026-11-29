/* MNMWLD01 inputs at the synchronous original search entry. Read-only. */
#ifndef MNM_COMBAT_SEARCH_WORLD_H
#define MNM_COMBAT_SEARCH_WORLD_H
#include "../../protocols/include/mnm/route_world_window.h"
#define MNM_SEARCH_WORLD_LIMIT (32u*1024u*1024u)
typedef unsigned (*MnmSearchWindowCapture)(unsigned address,unsigned char* output,const unsigned* start,unsigned layers);
typedef unsigned (*MnmSearchTerrainReference)(unsigned address,unsigned count,unsigned layers);
typedef struct {
    unsigned (*clock)(void);
    unsigned cells_start,cells_end,catalog_end;
} MnmSearchWorldTiming;
static unsigned mnm_search_world_actor(MnmCombatRead read,void* context,unsigned object,
                                       unsigned char* out){
    if(!read(context,object,out,0xd07))return 0;
    const unsigned type=mnm_combat_get(out+0xa8),profile=mnm_combat_get(out+0xac);
    if(type>1024||!profile||!read(context,profile,out+0xd07,0x198)||
       !read(context,0x6a5f80+type*0x5c9,out+0xd07+0x198,0x5c9))return 0;
    return profile;
}
static unsigned mnm_search_world_capture(MnmCombatRead read,void* context,unsigned object,
                                const unsigned* args,unsigned budget,unsigned char* out,unsigned cap,
                                MnmSearchWindowCapture capture_window,const unsigned* start,
                                MnmSearchTerrainReference terrain_reference,MnmSearchWorldTiming* timing){
    unsigned g[8],after[8],plane,boundary,terrain,scalar,slope;
    if(!out||cap<8192||!mnm_combat_globals(read,context,g)||args[0]!=object||
       !mnm_combat_word(read,context,0x6c54a0,&plane)||plane!=g[4]*g[5]||
       !mnm_combat_word(read,context,0x6c5c80,&boundary)||boundary>g[6]||
       !mnm_combat_word(read,context,0x65660c,&terrain)||!terrain||
       !mnm_combat_word(read,context,0x6c007d,&scalar)||
       !mnm_combat_word(read,context,0x5e15f0,&slope))return 0;
    if(capture_window&&(g[4]!=100||g[5]!=100||!mnm_route_window_supported_depth(g[6])||
       !start||start[0]>=100||start[1]>=100||start[2]>=g[6]))return 0;
    const unsigned area=capture_window?MNM_ROUTE_WINDOW_SIDE*MNM_ROUTE_WINDOW_SIDE:plane;
    const unsigned rows=g[5]*4,layers=g[6]*4,cells=area*g[6]*12;
    unsigned at=92;if(cells>24u*1024u*1024u||at+rows+layers+cells+8192>cap)return 0;
    if(!read(context,0x6cb942,out+at,rows))return 0;
    for(unsigned i=0;i<g[5];++i)if(mnm_combat_get(out+at+i*4)!=i*g[4])return 0;at+=rows;
    if(!read(context,0x6cb8c2,out+at,layers))return 0;
    for(unsigned i=0;i<g[6];++i)if(mnm_combat_get(out+at+i*4)!=i*plane)return 0;at+=layers;
    unsigned count=1;
    if(capture_window){
        if(timing)timing->cells_start=timing->clock();
        count=capture_window(g[2],out+at,start,g[6]);
        if(!count)return 0;
        if(timing)timing->cells_end=timing->clock();
    }else{
        if(!read(context,g[2],out+at,cells))return 0;
        for(unsigned i=0;i<cells;i+=12){
            const unsigned id=out[at+i]|((unsigned)out[at+i+1]<<8);
            if(id>=count)count=id+1;
        }
    }
    at+=cells;
    if(count>4096)return 0;
    const unsigned sequence=terrain_reference?terrain_reference(terrain,count,g[6]):0;
    const unsigned terrain_bytes=sequence?MNM_ROUTE_TERRAIN_REFERENCE_BYTES:count*0x164;
    if(at+terrain_bytes+0xd07+0x198+0x5c9>cap)return 0;
    if(sequence){
        for(unsigned i=0;i<4;++i){
            out[at+i]=(unsigned char)(sequence>>(i*8));
            out[at+4+i]=(unsigned char)(count>>(i*8));
        }
    }else if(!read(context,terrain,out+at,terrain_bytes))return 0;
    if(timing)timing->catalog_end=timing->clock();
    at+=terrain_bytes;
    const unsigned profile=mnm_search_world_actor(read,context,object,out+at);
    if(!profile)return 0;
    if(capture_window&&(mnm_combat_get(out+at+8)!=start[0]||
       mnm_combat_get(out+at+12)!=start[1]))return 0;
    at+=0xd07+0x198+0x5c9;
    if(!mnm_combat_globals(read,context,after))return 0;
    for(unsigned i=0;i<8;++i)if(g[i]!=after[i])return 0;
    const unsigned addresses[]={0x6c54a0,0x6c5c80,0x65660c,0x6c007d,0x5e15f0,object+0xac};
    const unsigned values[]={plane,boundary,terrain,scalar,slope,profile};
    for(unsigned i=0;i<6;++i){unsigned value;if(!mnm_combat_word(read,context,addresses[i],&value)||value!=values[i])return 0;}
    const unsigned header[]={0x574d4e4d,sequence?MNM_ROUTE_TERRAIN_REFERENCE_TAG:capture_window?0x3230444c:0x3130444c,object,g[4],g[5],g[6],plane,boundary,budget,args[1],args[2],args[3],args[4],scalar,slope,g[2],rows,layers,cells,terrain_bytes,0xd07,0x198,0x5c9};
    for(unsigned i=0;i<23;++i)for(unsigned j=0;j<4;++j)out[i*4+j]=(unsigned char)(header[i]>>(j*8));
    return at;
}
static unsigned mnm_search_world(MnmCombatRead read,void* context,unsigned object,
                                const unsigned* args,unsigned budget,unsigned char* out,unsigned cap){
    return mnm_search_world_capture(read,context,object,args,budget,out,cap,0,0,0,0);
}
#endif
