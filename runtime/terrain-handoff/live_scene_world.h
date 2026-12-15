/* PE32-only capture and lifetime accounting. There is one terrain/World owner. */
#include "live_scene_terrain_deltas.h"

API void* WIN GetProcAddress(HANDLE,const char*);
typedef u8* (*LiveSceneTarget)(u32,u32,u32*,u32);
static LiveSceneTarget live_scene_target;
static u32 live_scene_thread, live_scene_lifetime, live_scene_map;
static u32 live_scene_allocations[MNM_LSW_MAX_ENTITIES], live_scene_pool_bases[2];
static int live_scene_enabled, live_scene_failed, live_scene_terrain_only, live_scene_creatures, live_scene_terrain_deltas;
static int live_scene_cell_creatures;
static u8* live_scene_creature_packet;
static u32 live_scene_creature_queue;
static const struct LiveScenePool {
    u32 manager, used, stride, limit, first;
} live_scene_pools[]={
    {0x6def58,0x6df180,0xe4b,MNM_LSW_ACTORS,0},
    {0x689498,0x6898dc,0x22e,MNM_LSW_EFFECTS,MNM_LSW_ACTORS},
};

static u32 live_scene_next_allocation(void) {
    if (live_scene_lifetime==0xffffffffu) {live_scene_failed=1;return 0;}
    return ++live_scene_lifetime;
}

__attribute__((used)) static void live_scene_allocate(u32 family,u32 entity) {
    const u32 error=GetLastError(), thread=GetCurrentThreadId();
    if (!live_scene_thread) live_scene_thread=thread;
    if (thread!=live_scene_thread) live_scene_failed=1;
    if (!live_scene_failed && !word((void*)(entity+4))) {
        const struct LiveScenePool* pool=live_scene_pools+family;
        const u32 base=word((void*)pool->manager), slot=word((void*)entity);
        if (slot>=pool->limit || slot>=word((void*)(pool->manager+4)) ||
            entity<base || entity-base!=slot*pool->stride) live_scene_failed=1;
        else live_scene_allocations[pool->first+slot]=live_scene_next_allocation();
    }
    SetLastError(error);
}

__attribute__((naked)) static void live_scene_actor_store(void) {
    __asm__ volatile("pushfl\n pushal\n pushl %esi\n pushl $0\n"
                     "call _live_scene_allocate\n addl $8,%esp\n popal\n popfl\n"
                     "movl %ebp,4(%esi)\n movl 0x6df180,%ecx\n pushl $0x5063a7\n ret");
}
__attribute__((naked)) static void live_scene_effect_store(void) {
    __asm__ volatile("pushfl\n pushal\n pushl %ebp\n pushl $1\n"
                     "call _live_scene_allocate\n addl $8,%esp\n popal\n popfl\n"
                     "movl %ecx,4(%ebp)\n movl 0x6898dc,%edx\n pushl $0x494343\n ret");
}

static int live_scene_install(int actors_only) {
    struct Patch {u32 va, hook; u8 expected[9]; u32 protection;};
    struct Patch sites[]={
        {0x50639e,(u32)live_scene_actor_store,{0x89,0x6e,4,0x8b,0x0d,0x80,0xf1,0x6d,0},0},
        {0x49433a,(u32)live_scene_effect_store,{0x89,0x4d,4,0x8b,0x15,0xdc,0x98,0x68,0},0},
    };
    const u32 count=actors_only?1:2;
    for (u32 i=0;i<count;++i)
        if (!readable(sites[i].va,9) || !same((void*)sites[i].va,sites[i].expected,9)) return 0;
    u32 ready=0;
    while (ready<count && VirtualProtect((void*)sites[ready].va,9,0x40,&sites[ready].protection)) ++ready;
    if (ready==count) for (u32 i=0;i<count;++i) {
        u8* code=(u8*)sites[i].va;
        code[0]=0xe9;
        put(code+1,sites[i].hook-sites[i].va-5);
        for (u32 j=5;j<9;++j) code[j]=0x90;
        FlushInstructionCache(GetCurrentProcess(),code,9);
    }
    u32 ignored;
    const int installed=ready==count;
    while (ready) {
        --ready;
        VirtualProtect((void*)sites[ready].va,9,sites[ready].protection,&ignored);
    }
    return installed;
}

static u32 live_scene_art(u32 bag,u32 frames) {
    static struct ArtRevision {u32 map,bag,table,art,frames,hash;} cache[128];
    static u32 next;
    const u32 table=word((void*)(bag+8)), art=word((void*)(bag+12));
    if (!frames || frames>8192 || !art || !readable(table,frames*4)) return 0;
    for (u32 i=0;i<128;++i) {
        const struct ArtRevision* r=cache+i;
        if (r->map==generation && r->bag==bag && r->table==table && r->art==art && r->frames==frames)
            return r->hash;
    }
    u32 hash=2166136261u,total=0;
    for (u32 i=0;i<frames;++i) {
        const u32 offset=word((void*)(table+i*4));
        if (offset>~0u-art || !readable(art+offset,40)) return 0;
        const u8* frame=(const u8*)(art+offset);
        const u32 size=word(frame);
        if (size<40 || size>128*1024 || size>32*1024*1024-total || !readable((u32)frame,size)) return 0;
        total+=size;
        hash=(hash^size)*16777619u;
        hash=(hash^mnm_lsw_frame_hash(frame,size))*16777619u;
    }
    cache[next++%128]=(struct ArtRevision){generation,bag,table,art,frames,hash};
    return hash;
}

static int live_scene_bag_frame(u32 spr,u32 raw,int ox,int oy,u8* row) {
    if (!readable(spr,16)) return 0;
    const u32 h=word((void*)spr), table=word((void*)(spr+8)), data=word((void*)(spr+12));
    if (!readable(h,16) || word((void*)(h+8))!=4) return 0;
    const u32 last=word((void*)(h+12)), index=raw>last?0:raw;
    if (index>=last || last>8192 || index*4>~0u-table || !readable(table+index*4,4)) return 0;
    const u32 offset=word((void*)(table+index*4));
    if (!data || offset>~0u-data || !readable(data+offset,40)) return 0;
    const u8* frame=(const u8*)(data+offset);
    const u32 bytes=word(frame);
    if (bytes<40 || bytes>128*1024 || !readable((u32)frame,bytes)) return 0;
    const u32 revision=live_scene_art(spr,last);
    if (!revision) return 0;
    put(row+MNM_LSW_ENTITY_ART,revision);
    put(row+MNM_LSW_ENTITY_FRAMES,last);
    put(row+MNM_LSW_ENTITY_FRAME,index);
    put(row+MNM_LSW_ENTITY_FRAME_BYTES,bytes);
    put(row+MNM_LSW_ENTITY_FRAME_HASH,mnm_lsw_frame_hash(frame,bytes));
    put(row+MNM_LSW_ENTITY_OFFSET,(u32)ox);
    put(row+MNM_LSW_ENTITY_OFFSET+4,(u32)oy);
    return 1;
}

static int live_scene_frame(u32 display,u32 resource,u8* row) {
    if (!readable(display,16) || word((void*)display) || !readable(resource,0x114)) return 0;
    return live_scene_bag_frame(word((void*)(resource+0x110)),word((void*)(display+4)),
        (int)word((void*)(display+8)),(int)word((void*)(display+12)),row);
}

static void live_scene_entity(u32 family,u32 slot,u32 entity,u32 allocation,u8* row) {
    zero(row,MNM_LSW_ENTITY_BYTES);
    put(row+MNM_LSW_ENTITY_FAMILY,family);
    put(row+MNM_LSW_ENTITY_SLOT,slot);
    put(row+MNM_LSW_ENTITY_ALLOCATION,allocation);
    copy(row+MNM_LSW_ENTITY_CELL,(void*)(entity+8),12);
    copy(row+MNM_LSW_ENTITY_FINE,(void*)(entity+20),12);
    u32 visual=MNM_LSW_DISPLAY_UNSUPPORTED;
    if (!family) {
        const u32 type=word((void*)(entity+0xac));
        const int shock=live_scene_cell_creatures==6 && word((void*)(entity+0x855))!=0;
        const u32 display=word((void*)(entity+(shock?0x829:0xb4)));
        const u32 res=word((void*)(entity+(shock?0x841:0xcc)));
        put(row+MNM_LSW_ENTITY_TYPE,word((void*)(entity+0xa8)));
        put(row+MNM_LSW_ENTITY_OWNER,word((void*)(entity+0x174)));
        put(row+MNM_LSW_ENTITY_HEALTH,word((void*)(entity+0xe4)));
        if (readable(type,12)) {
            put(row+MNM_LSW_ENTITY_WIDTH,word((void*)(type+8)));
            if ((live_scene_cell_creatures==6 || !word((void*)(entity+0x798)) || word((void*)(entity+0xa0))==1) &&
                live_scene_frame(display,res,row)) visual=MNM_LSW_DISPLAY_FRAME;
        }
    } else {
        const u32 type=word((void*)(entity+0x28)), display=word((void*)(entity+0x164));
        put(row+MNM_LSW_ENTITY_TYPE,type);
        put(row+MNM_LSW_ENTITY_WIDTH,1);
        if (type==0x17 && live_scene_cell_creatures==6) {
            /* Detached falling terrain block: active terrain bag 0x68995d + tile def +0x58. */
            const u32 bag=word((void*)0x68995d), cat=word((void*)0x65660c);
            const u32 def=word((void*)(entity+0x58)), view=word((void*)0x5fed78);
            if (bag && cat && view<4 && def<4096 && readable(cat+def*0x164+0x84+view*4,4) &&
                live_scene_bag_frame(bag,word((void*)(cat+def*0x164+0x84+view*4)),0,0,row))
                visual=MNM_LSW_DISPLAY_FRAME;
        } else if (type==0x21 && live_scene_cell_creatures==6) {
            /* Placed totem/guardian ownership marker: markers.spr 0x6593e0, offset (+2,-30). */
            const u32 owner_idx=word((void*)(entity+0x212));
            if (owner_idx<8) {
                const u32 sel=word((void*)(0x643a80+owner_idx*0x154+0x150));
                if (live_scene_bag_frame(0x6593e0,sel+26u,2,-30,row))
                    visual=MNM_LSW_DISPLAY_FRAME;
            }
        } else if (type!=0x17 && type!=0x21) {
            if (!display) visual=MNM_LSW_DISPLAY_ABSENT;
            else if (live_scene_frame(display,word((void*)(entity+0x17c)),row)) visual=MNM_LSW_DISPLAY_FRAME;
        }
    }
    put(row+MNM_LSW_ENTITY_VISUAL,visual);
}

static void live_scene_reset_identity(void) {
    if (live_scene_map!=generation) {
        /* A restored map can contain active slots populated by deserialization.
         * Start a fresh identity domain for the first snapshot of that map. */
        zero((u8*)live_scene_allocations,sizeof live_scene_allocations);
        zero((u8*)live_scene_pool_bases,sizeof live_scene_pool_bases);
        live_scene_map=generation;
    }
}

static int live_scene_entities(u8* packet,u32* count) {
    live_scene_reset_identity();
    for (u32 family=0;family<2;++family) {
        const struct LiveScenePool* pool=live_scene_pools+family;
        const u32 base=word((void*)pool->manager), n=word((void*)pool->used);
        if (n>pool->limit || n>word((void*)(pool->manager+4)) || (n && !readable(base,n*pool->stride))) return 0;
        if (live_scene_pool_bases[family]!=base) {
            zero((u8*)(live_scene_allocations+pool->first),pool->limit*sizeof(u32));
            live_scene_pool_bases[family]=base;
        }
        for (u32 slot=0;slot<n;++slot) {
            const u32 entity=base+slot*pool->stride;
            if (!word((void*)(entity+4))) continue;
            if (word((void*)entity)!=slot) return 0;
            u32* id=live_scene_allocations+pool->first+slot;
            if (!*id) *id=live_scene_next_allocation();
            if (!*id) return 0;
            live_scene_entity(family,slot,entity,*id,packet+MNM_LSW_HEADER+*count*MNM_LSW_ENTITY_BYTES);
            ++*count;
        }
    }
    return 1;
}

#include "live_scene_particles.h"

/* The original attachment helper reads the first pair from the active ANI
 * controller and applies the footprint correction. Publish the raw pair. */
static void live_scene_icon_actor(u8* out,u32 actor,u32 owner,u32 action) {
    const u32 display=word((void*)(actor+0xb4));
    u32 flags=0;
    if (word((void*)(actor+0x68)) || word((void*)(actor+0x70))) flags|=MNM_LSW_OI_SELECTED;
    if (action==3) flags|=MNM_LSW_OI_ACTION_THREE;
    zero(out,MNM_LSW_OI_ROW_BYTES);
    if (owner>=8 || !readable(display,0x24)) flags|=MNM_LSW_OI_UNAVAILABLE;
    else {
        put(out+4*MNM_LSW_OI_SELECTOR,word((void*)(0x643a80+owner*0x154+0x150)));
        copy(out+4*MNM_LSW_OI_ATTACH_X,(const u8*)(display+0x1c),8);
    }
    put(out+4*MNM_LSW_OI_FLAGS,flags);
}

static int live_scene_icon_catalog(u8* out) {
    const u32 bag=0x6593e0, header=word((void*)bag);
    /* V24 handles rectangle box-selection (0x6903e8 == 3) via Tag 6. */
    if ((live_scene_cell_creatures<6 && word((void*)0x6903e8)==3) || !readable(header,20) ||
        word((void*)(header+8))!=4 || word((void*)(header+16))) return 0;
    const u32 frames=word((void*)(header+12));
    const u32 revision=live_scene_art(bag,frames);
    if (!revision) return 0;
    put(out+4*MNM_LSW_OI_ART,revision);
    put(out+4*MNM_LSW_OI_FRAMES,frames);
    put(out+4*MNM_LSW_OI_SHADE_FLOOR,word((void*)0x5e18f4));
    put(out+4*MNM_LSW_OI_FORCE,word((void*)0x6e1f0c)!=0);
    return 1;
}

/* Translate selector and list state at the same pre-traversal boundary as
 * the base snapshot. Draw admission, anchors and depth are host decisions. */
static int live_scene_cell_state(u8* packet,u32 count,u8** end) {
    const u32 manager=live_scene_pools[0].manager, pool=word((void*)manager);
    const u32 player=word((void*)0x644520), art_view=word((void*)0x6e9850);
    if (player>=8 && player!=~0u) return 0;
    u8* header=*end, *out=header+MNM_LSW_CELL_CREATURE_HEADER;
    const int icons=live_scene_cell_creatures>=2;
    if (icons) {
        if (!live_scene_icon_catalog(out)) return 0;
        out+=MNM_LSW_OI_HEADER_BYTES;
    }
    u8 active_slots[MNM_LSW_ACTORS];
    zero(active_slots,sizeof active_slots);
    u32 actors=0, secondary=0;
    for (u32 i=0;i<count;++i) {
        const u8* row=packet+MNM_LSW_HEADER+i*MNM_LSW_ENTITY_BYTES;
        if (word(row+MNM_LSW_ENTITY_FAMILY)) continue;
        const u32 slot=word(row+MNM_LSW_ENTITY_SLOT), actor=pool+slot*0xe4b;
        active_slots[slot]=1;
        zero(out,MNM_LSW_CC_ROW_BYTES);
        put(out+4*MNM_LSW_CC_SLOT,slot);
        const u32 airborne=word((void*)(actor+0x108));
        const u32 action=word((void*)(actor+0x5fc));
        const u32 behavior=word((void*)(actor+0x5ec));
        const u32 facing=word((void*)(actor+0x608));
        const u32 mode=word((void*)(actor+0xbf3)), table=word((void*)(actor+0xcf7));
        u32 flags=0;
        if (player<8 && word((void*)(actor+0x24+player*4))) flags|=MNM_LSW_CC_VISIBLE;
        if (behavior==1) flags|=MNM_LSW_CC_MARK_OCCUPIED;
        if (airborne || behavior==16) flags|=MNM_LSW_CC_SHADOW_BELOW;
        if (action==10 || action==20) {
            const u32 slot=word((void*)(actor+(action==10?0x64c:0x6a8)));
            u32 layer=~0u;
            if (slot<word((void*)(manager+4))) {
                if (slot>=MNM_LSW_ACTORS || !readable(pool+slot*0xe4b+16,4)) return 0;
                layer=word((void*)(pool+slot*0xe4b+16));
            }
            put(out+4*MNM_LSW_CC_COMBAT_LAYER,layer);
            flags|=MNM_LSW_CC_COMBAT;
        }
        if (facing>=8 ||
            (live_scene_cell_creatures<6 &&
             (word((void*)(actor+0x855)) || (word((void*)(actor+0x798)) && word((void*)(actor+0xa0))!=1))))
            flags|=MNM_LSW_CC_UNSUPPORTED_POSE;
        if (word((void*)(actor+0x618)) && !word((void*)(actor+0x610))) {
            const u32 index=word((void*)(actor+0x977)), length=word((void*)(actor+0x97b));
            if (index<length && index<16) {
                copy(out+4*MNM_LSW_CC_ROUTE_X,(const u8*)(actor+0x97f+index*28),12);
                flags|=MNM_LSW_CC_MOVING;
            } else flags|=MNM_LSW_CC_UNSUPPORTED_POSE;
        }
        const int valid_table=mode<30 && readable(table,0x2d0);
        if (valid_table) {
            put(out+4*MNM_LSW_CC_KIND,word((void*)(table+4*mode)));
            put(out+4*MNM_LSW_CC_SHADOW_KIND,word((void*)(table+0x168+4*mode)));
            put(out+4*MNM_LSW_CC_SHADE_BIAS,word((void*)(table+600+4*mode)));
        } else flags|=MNM_LSW_CC_UNSUPPORTED_POSE;
        if (live_scene_cell_creatures==6) {
            const u32 palette=half((void*)(actor+0xcfb));
            if (palette==1) flags|=MNM_LSW_CC_BLUE_PALETTE;
            else if (palette>6) flags|=MNM_LSW_CC_UNSUPPORTED_POSE;
        }
        put(out+4*MNM_LSW_CC_FLAGS,flags);
        copy(out+4*MNM_LSW_CC_RESIDUAL_X,(const u8*)(actor+0xb7b),8);
        put(out+4*MNM_LSW_CC_FACING,facing&7);
        put(out+4*MNM_LSW_CC_AIRBORNE,airborne);
        put(out+4*MNM_LSW_CC_SHADE_DAMAGE,word((void*)(actor+0xddf)));
        out+=MNM_LSW_CC_ROW_BYTES;
        if (icons) {
            live_scene_icon_actor(out,actor,word(row+MNM_LSW_ENTITY_OWNER),action);
            out+=MNM_LSW_OI_ROW_BYTES;
        }
        if (live_scene_cell_creatures==6) {
            /* Same selector as the primary body, two independent 30-word
             * banks. Keep absent slots in place for the +7/+8 priorities. */
            for (u32 k=0;k<2;++k)
                put(out+4*k,valid_table?word((void*)(table+120*(k+1)+4*mode)):~0u);
            out+=MNM_LSW_CC_SECONDARY_BYTES;
        }
        ++actors;
    }
    const u32 list=word((void*)(manager+0x94));
    if (!readable(list,12)) return 0;
    for (u32 node=word((void*)list);node!=list;node=word((void*)node)) {
        if (secondary>=actors || !readable(node,12)) return 0;
        const u32 slot=word((void*)(node+8));
        if (slot>=MNM_LSW_ACTORS || active_slots[slot]!=1) return 0;
        active_slots[slot]=2;
        put(out,slot);
        out+=4;
        ++secondary;
    }
    put(header+4*MNM_LSW_CC_COUNT,actors);
    put(header+4*MNM_LSW_CC_SECONDARY_COUNT,secondary);
    put(header+4*MNM_LSW_CC_PLAYER,player);
    put(header+4*MNM_LSW_CC_FOG,word((void*)0x5e1404)!=0);
    put(header+4*MNM_LSW_CC_ART_VIEW,art_view<4?art_view:0);
    put(header+4*MNM_LSW_CC_OWN_SHADE_FLOOR,word((void*)0x5e18e8));
    *end=out;
    return 1;
}


/* NoCD 4f8960 walks the artifact chain from cell +6. Follow the active
 * link at +28 like 5437f0, leaving its stale-link repair to the game. */
static int live_scene_artifacts(const Grid* g,u8** end) {
    const u32 pool=word((void*)0x6b1248), capacity=word((void*)0x6b124c);
    u8 seen[MNM_LSW_ARTIFACTS];
    zero(seen,sizeof(seen));
    u8* header=*end;
    u8* out=header+MNM_LSW_ARTIFACT_HEADER;
    u32 count=0;
    const int gate=word((void*)0x5e1404) && word((void*)0x644520)!=~0u;
    put(header+4,gate?word((void*)0x5e18f8):(u32)-129);
    for (u32 cell=0;cell<g->bytes/MNM_TH_CELL;++cell) {
        u32 slot=half((void*)(g->cells+cell*MNM_TH_CELL+6));
        while (slot!=0xffff) {
            if (!pool || slot>=capacity || slot>=MNM_LSW_ARTIFACTS ||
                pool>~0u-(slot+1)*0x7e || seen[slot]) return 0;
            const u8* object=(const u8*)(pool+slot*0x7e);
            if (!readable((u32)object,0x7e)) return 0;
            if (!word(object+4)) break;
            if (word(object)!=slot || word(object+8)!=cell%g->width ||
                word(object+12)!=cell%g->plane/g->width || word(object+16)!=cell/g->plane) return 0;
            seen[slot]=1;
            const u32 display=word(object+0x32);
            if (display) {
                u8 pose[MNM_LSW_ENTITY_BYTES];
                if (!live_scene_frame(display,word(object+0x4a),pose)) return 0;
                put(out+4*MNM_LSW_AF_SLOT,slot);
                put(out+4*MNM_LSW_AF_CELL,cell);
                put(out+4*MNM_LSW_AF_KIND,word(object+0x5e));
                put(out+4*MNM_LSW_AF_LIFT,word(object+28)&15);
                copy(out+4*MNM_LSW_AF_FRAME,pose+MNM_LSW_ENTITY_FRAME,20);
                copy(out+4*MNM_LSW_AF_ART,pose+MNM_LSW_ENTITY_ART,8);
                out+=MNM_LSW_ARTIFACT_ROW;
                ++count;
            }
            slot=half(object+0x28);
        }
    }
    put(header,count);
    *end=out;
    return 1;
}

/* This is the cell's linked effect list before traversal, independent of
 * whether the original traversal admits a particular effect for drawing. */
static int live_scene_effect_order(const u8* packet,u32 entities,const Grid* g,u8** end) {
    const struct LiveScenePool* pool=live_scene_pools+1;
    const u32 base=word((void*)pool->manager), capacity=word((void*)(pool->manager+4));
    for (u32 i=0;i<entities;++i) {
        const u8* row=packet+MNM_LSW_HEADER+i*MNM_LSW_ENTITY_BYTES;
        if (!word(row+MNM_LSW_ENTITY_FAMILY)) continue;
        const u32 slot=word(row+MNM_LSW_ENTITY_SLOT);
        const u32 x=word(row+MNM_LSW_ENTITY_CELL), y=word(row+MNM_LSW_ENTITY_CELL+4);
        const u32 z=word(row+MNM_LSW_ENTITY_CELL+8);
        u32 rank=~0u;
        if (x<g->width && y<g->height && z<g->layers) {
            const u32 cell=z*g->plane+y*g->width+x;
            u32 current=half((void*)(g->cells+cell*MNM_TH_CELL+2)), ordinal=0;
            while (current!=0xffff && current!=slot) {
                if (current>=capacity || ordinal>=MNM_LSW_EFFECTS ||
                    !readable(base+current*pool->stride+0x1a0,2)) return 0;
                current=half((void*)(base+current*pool->stride+0x1a0));
                ++ordinal;
            }
            if (current==slot) rank=ordinal;
        }
        put(*end,rank);
        *end+=4;
    }
    return 1;
}

/* Read-only mirror of NoCD 0x49aa30 + 0x506220 (effect always-visible check). */
static int live_scene_effect_always_visible(u32 entity,u32 type) {
    if (type==0x0e || type==0x2b || type==0x46 || type==0x4e || type==0x55 || type==0x57 ||
        !word((void*)0x5e1404)) return 1;
    const u32 slot=word((void*)(entity+0x44));
    const u32 base=word((void*)0x6def58), capacity=word((void*)0x6def5c);
    if (slot==~0u || !base || slot>=capacity || slot>=MNM_LSW_ACTORS ||
        base>~0u-(slot+1)*0xe4b) return 0;
    const u32 actor=base+slot*0xe4b;
    if (!readable(actor+0x174,4)) return -1;
    return word((void*)(actor+0x174))==word((void*)0x644520)?1:0;
}

/* Read-only mirror of NoCD 0x49a600 (height-clip chain break, without its
 * +0x198 cache write). */
static int live_scene_effect_height_clipped(u32 entity,u32 type,u32 manager,const Grid* g,
        u32 x,u32 y,u32 z) {
    if (x>=g->width || y>=g->height || z>=g->layers) return 0;
    const u32 cut=word((void*)0x689995);
    if (type==20) {
        const struct LiveScenePool* epool=live_scene_pools+1;
        const u32 ebase=word((void*)epool->manager), ecap=word((void*)(epool->manager+4));
        const u32 pslot=word((void*)(entity+0x60));
        if (pslot==~0u) return 0;
        if (!ebase || pslot>=ecap || pslot>=MNM_LSW_EFFECTS ||
            ebase>~0u-(pslot+1)*epool->stride) return -1;
        const u32 parent=ebase+pslot*epool->stride;
        if (!readable(parent,0x11c)) return -1;
        const int raw=(int)word((void*)(parent+0x118));
        const int n=raw>4?4:raw;
        u32 best=1;
        for (int k=0;k<n;++k) {
            const u32 cslot=word((void*)(parent+0x60+(u32)k*4));
            if (cslot>=ecap || cslot>=MNM_LSW_EFFECTS ||
                ebase>~0u-(cslot+1)*epool->stride) return -1;
            const u32 child=ebase+cslot*epool->stride;
            if (!readable(child,20)) return -1;
            const u32 cx=word((void*)(child+8)), cy=word((void*)(child+12)), cz=word((void*)(child+16));
            if (cx>=g->width || cy>=g->height || cz>=g->layers) return -1;
            const u32 lvl=word((void*)(g->cells+(cz*g->plane+cy*g->width+cx)*MNM_TH_CELL+8))&3u;
            if (lvl>best) best=lvl;
        }
        return best>cut?1:0;
    }
    if (type==51 || type==52 || type==66 || type==67 || type==68 ||
        type==72 || type==73 || type==74 || type==76 || type==77 || type==80) {
        const u32 abase=word((void*)0x6def58), acap=word((void*)0x6def5c);
        const u32 aslot=word((void*)(entity+(type==51 || type==52?0x44:0x48)));
        if (aslot==~0u) return 0;
        if (!abase || aslot>=acap || aslot>=MNM_LSW_ACTORS ||
            abase>~0u-(aslot+1)*0xe4b) return -1;
        const u32 actor=abase+aslot*0xe4b;
        if (!readable(actor,20)) return -1;
        const u32 ax=word((void*)(actor+8)), ay=word((void*)(actor+12)), az=word((void*)(actor+16));
        if (ax>=g->width || ay>=g->height || az>=g->layers) return -1;
        const u32 lvl=word((void*)(g->cells+(az*g->plane+ay*g->width+ax)*MNM_TH_CELL+8))&3u;
        return lvl>cut?1:0;
    }
    const u32 lvl=word((void*)(g->cells+(z*g->plane+y*g->width+x)*MNM_TH_CELL+8))&3u;
    return lvl>cut && word((void*)(manager+0x14+type*12))!=0?1:0;
}

/* Pre-traversal effect draw metadata (V24): global 0x6de6e1 blend flag plus
 * per-effect SpritePrinter, LightSourceAffected, visibility and height-clip. */
static int live_scene_effect_draw(const u8* packet,u32 entities,const Grid* g,u8** end) {
    const struct LiveScenePool* pool=live_scene_pools+1;
    const u32 base=word((void*)pool->manager), capacity=word((void*)(pool->manager+4));
    u8* out=*end;
    put(out,word((void*)0x6de6e1)?MNM_LSW_EFFECT_BLEND_ENABLED:0);
    out+=MNM_LSW_EFFECT_DRAW_HEADER;
    for (u32 i=0;i<entities;++i) {
        const u8* row=packet+MNM_LSW_HEADER+i*MNM_LSW_ENTITY_BYTES;
        if (word(row+MNM_LSW_ENTITY_FAMILY)!=1) continue;
        const u32 slot=word(row+MNM_LSW_ENTITY_SLOT);
        if (!base || slot>=capacity || slot>=MNM_LSW_EFFECTS ||
            base>~0u-(slot+1)*pool->stride) return 0;
        const u32 entity=base+slot*pool->stride;
        const u32 type=word((void*)(entity+0x28)), manager=word((void*)(entity+0x24));
        if (type>=256 || !manager || manager>~0u-(0x18+type*12) ||
            !readable(manager+0x10+type*12,8)) return 0;
        const int always=live_scene_effect_always_visible(entity,type);
        const int drawn=word(row+MNM_LSW_ENTITY_VISUAL)!=MNM_LSW_DISPLAY_ABSENT;
        const int clipped=drawn?live_scene_effect_height_clipped(entity,type,manager,g,
            word(row+MNM_LSW_ENTITY_CELL),word(row+MNM_LSW_ENTITY_CELL+4),
            word(row+MNM_LSW_ENTITY_CELL+8)):0;
        if (always<0 || clipped<0) return 0;
        u32 flags=0;
        if (word((void*)(manager+0x10+type*12))) flags|=MNM_LSW_EF_LIT;
        if (word((void*)(entity+0x22a))) flags|=MNM_LSW_EF_VISIBLE;
        if (always) flags|=MNM_LSW_EF_ALWAYS_VISIBLE;
        if (clipped) flags|=MNM_LSW_EF_HEIGHT_CLIPPED;
        put(out+4*MNM_LSW_EF_KIND,word((void*)(entity+0x21e)));
        put(out+4*MNM_LSW_EF_FLAGS,flags);
        out+=MNM_LSW_EFFECT_DRAW_ROW;
    }
    *end=out;
    return 1;
}

/* Read-only SM09 creature visual descriptors (TLV Tag 2): target marker counts
 * (mirroring 0x51e260/0x4fd29f without writing +0x6e4), afterimage flags,
 * selection corners (0x505aa0/0x5e4dec), attachment point 2 (0x5072c0), task
 * icon (+0x8e9), and vertical health bar geometry (+0x6b4). */
static int live_scene_creature_visual(const u8* packet,u32 entities,u32 view,u8** end) {
    const u32 manager=live_scene_pools[0].manager;
    const u32 pool=word((void*)manager), capacity=word((void*)(manager+4));
    const u32 used=word((void*)live_scene_pools[0].used);
    const u32 player=word((void*)0x644520), all_owners=word((void*)0x6e1f0c);
    if (view>=4 || used>capacity || used>MNM_LSW_ACTORS || (used && (!pool || !readable(pool,used*0xe4b))))
        return 0;
    u8 targeted[MNM_LSW_ACTORS];
    zero(targeted,sizeof targeted);
    for (u32 slot=0;slot<used;++slot) {
        const u32 actor=pool+slot*0xe4b;
        if (!word((void*)(actor+4))) continue;
        if (!all_owners && word((void*)(actor+0x174))!=player) continue;
        const u32 behavior=word((void*)(actor+0x5ec));
        int enabled=0;
        if (behavior==11) {
            const u32 sub=word((void*)(actor+0x684));
            enabled=(sub==1 || sub==5);
        }
        if (behavior==3 || behavior==9 || behavior==10) enabled=1;
        if (!enabled && *(const u8*)(actor+0x723)) {
            const u32 type=word((void*)(actor+0xa8));
            if (type==18 && word((void*)(actor+0x108))) {
                enabled=0;
            } else {
                const u32 def=word((void*)(actor+0xac));
                if (readable(def,0x38)) enabled=word((void*)(def+0x34))!=0;
            }
        }
        if (!enabled || !word((void*)(actor+0x68))) continue;
        const u32 target=word((void*)(actor+0x64c));
        if (target==~0u || target>=capacity || target>=MNM_LSW_ACTORS) continue;
        const u32 tptr=pool+target*0xe4b;
        if (readable(tptr,0xe8) && word((void*)(tptr+0xe4))) targeted[target]=1;
    }
    u8* out=*end;
    put(out,word((void*)0x6899c9)?MNM_LSW_CV_SUPPRESS_AFTERIMAGES:0);
    out+=MNM_LSW_CREATURE_VISUAL_HEADER;
    for (u32 i=0;i<entities;++i) {
        const u8* row=packet+MNM_LSW_HEADER+i*MNM_LSW_ENTITY_BYTES;
        if (word(row+MNM_LSW_ENTITY_FAMILY)) continue;
        const u32 slot=word(row+MNM_LSW_ENTITY_SLOT), actor=pool+slot*0xe4b;
        zero(out,MNM_LSW_CREATURE_VISUAL_ROW);
        u32 flags=0;
        if (word((void*)(actor+0x778))) flags|=MNM_LSW_CV_HASTE;
        if (word((void*)(actor+0x8c))) flags|=MNM_LSW_CV_FLAG8C;
        if (targeted[slot]) flags|=MNM_LSW_CV_TARGETED;
        const u32 owner=word((void*)(actor+0x174));
        if (player<8 && owner<8 && owner!=player && *(const u8*)(0x643a80+owner*0x154+player+24))
            flags|=MNM_LSW_CV_ALLIED;
        const u32 bar_w=word((void*)(actor+0x6b4));
        const u32 bar_h=word((void*)(actor+0x6b8));
        const u32 bar_fill=word((void*)(actor+0x6cc));
        if (bar_w>=2 && bar_w<=64 && bar_h>=2 && bar_h<=64 && bar_fill<=bar_h-2) {
            flags|=MNM_LSW_CV_HAS_BAR;
            put(out+4*MNM_LSW_CV_BAR_W,bar_w);
            put(out+4*MNM_LSW_CV_BAR_H,bar_h);
            put(out+4*MNM_LSW_CV_BAR_FILL,bar_fill);
        }
        const u32 display=word((void*)(actor+0xb4));
        const u32 facing=word((void*)(actor+0x608));
        const u32 type=word((void*)(actor+0xa8));
        const u32 table_idx=(facing&1u)==0u?1u:((((facing>>1)^view)&1u)?2u:0u);
        const u32 table_off=table_idx==0u?0x78u:(table_idx==1u?0xb8u:0x98u);
        const u32 type_base=0x6a5f80u+type*0x5c9u;
        if (facing<8 && type<256 && readable(display,0x2c) && readable(type_base+table_off,32)) {
            flags|=MNM_LSW_CV_HAS_ATTACH2;
            copy(out+4*MNM_LSW_CV_ATTACH2_X,(const u8*)(display+0x24),8);
            copy(out+4*MNM_LSW_CV_C0_X,(const u8*)(type_base+table_off),32);
        }
        put(out+4*MNM_LSW_CV_FLAGS,flags);
        put(out+4*MNM_LSW_CV_TASK,word((void*)(actor+0x8e9)));
        out+=MNM_LSW_CREATURE_VISUAL_ROW;
    }
    *end=out;
    return 1;
}

/* Tag 3: extended creature state (palette 0..6, water-sink +0xcff, Levitate
 * jitter, +0x821 shade reset, box-select eligibility, +0x855 history frame). */
static int live_scene_creature_ext(const u8* packet,u32 entities,u8** end) {
    const u32 manager=live_scene_pools[0].manager;
    const u32 pool=word((void*)manager), capacity=word((void*)(manager+4));
    const u32 player=word((void*)0x644520);
    int raise_dead=0;
    if (player<8) {
        const u32 p=0x643a80u+player*0x154u;
        if (word((void*)p)!=0) {
            const u32 wslot=word((void*)(p+0xc));
            if (pool && wslot<capacity && wslot<MNM_LSW_ACTORS && readable(pool+wslot*0xe4b,0x5ec)) {
                const u32 wiz=pool+wslot*0xe4b;
                const u32 sel=word((void*)(wiz+0x5e8));
                if (sel<30 && word((void*)(wiz+0x570+sel*4))==0x34) raise_dead=1;
            }
        }
    }
    u8* out=*end;
    put(out,0u);
    out+=MNM_LSW_CREATURE_EXT_HEADER;
    for (u32 i=0;i<entities;++i) {
        const u8* row=packet+MNM_LSW_HEADER+i*MNM_LSW_ENTITY_BYTES;
        if (word(row+MNM_LSW_ENTITY_FAMILY)) continue;
        const u32 slot=word(row+MNM_LSW_ENTITY_SLOT), actor=pool+slot*0xe4b;
        const u32 pal=half((void*)(actor+0xcfb));
        if (pal>6) return 0;
        const u32 raw_sink=word((void*)(actor+0xcff));
        const int sink=raw_sink?(int)(short)(raw_sink&0xffffu):-30000;
        u32 flags=0;
        if (word((void*)(actor+0x798)) && word((void*)(actor+0xa0))!=1 &&
            word((void*)(actor+0x7cd))!=3u)
            flags|=MNM_LSW_CE_LEVITATE_JITTER;
        if (word((void*)(actor+0x821))) flags|=MNM_LSW_CE_RESET_SECONDARY_SHADE;
        if (word((void*)(actor+0xe4)) || raise_dead) flags|=MNM_LSW_CE_ALIVE_OR_RAISE_DEAD;
        u32 hist_frame=~0u;
        if (word((void*)(actor+0x855))) {
            const u32 prim_disp=word((void*)(actor+0xb4));
            if (readable(prim_disp,8)) hist_frame=word((void*)(prim_disp+4));
        }
        put(out+4*MNM_LSW_CE_PALETTE,pal);
        put(out+4*MNM_LSW_CE_WATER_SINK,(u32)sink);
        put(out+4*MNM_LSW_CE_FLAGS,flags);
        put(out+4*MNM_LSW_CE_HISTORY_FRAME,hist_frame);
        out+=MNM_LSW_CREATURE_EXT_ROW;
    }
    *end=out;
    return 1;
}

/* Tag 5: kind-9 World trails (0x6cd792 list, 0x6d7792 count, 0x6ddd30 Lines.spr). */
static int live_scene_trails(u8** end,const u8* limit) {
    const u32 count=word((void*)0x6d7792);
    if (count>MNM_LSW_TRAILS_MAX) return 0;
    u32 art=0, frames=0;
    if (!live_scene_particle_bag(0x6ddd30,&art,&frames)) return 0;
    const u32 need=MNM_LSW_TRAILS_HEADER+count*MNM_LSW_TRAILS_ROW;
    u8* out=*end;
    if (limit<out || (u32)(limit-out)<need) return 0;
    put(out+4*MNM_LSW_TR_ART,art);
    put(out+4*MNM_LSW_TR_FRAMES,frames);
    put(out+4*MNM_LSW_TR_COUNT,count);
    out+=MNM_LSW_TRAILS_HEADER;
    for (u32 i=0;i<count;++i) {
        const u32 entry=0x6cd792u+i*0x28u;
        copy(out+4*MNM_LSW_TR_X0,(const u8*)entry,24);
        const u32 raw_frame=word((void*)(entry+0x1c));
        const u32 clamped=(frames && raw_frame<=frames && raw_frame<frames)?raw_frame:0u;
        put(out+4*MNM_LSW_TR_FRAME,clamped);
        put(out+4*MNM_LSW_TR_SHADE,word((void*)(entry+0x20)));
        put(out+4*MNM_LSW_TR_PALETTE,word((void*)(entry+0x24)));
        out+=MNM_LSW_TRAILS_ROW;
    }
    *end=out;
    return 1;
}

/* Tag 6: World scene controls (visibility gate, padded clip, high-res, box-select). */
static int live_scene_controls(u8** end,const u8* limit) {
    u8* out=*end;
    if (limit<out || (u32)(limit-out)<MNM_LSW_SCENE_CONTROLS_BYTES) return 0;
    zero(out,MNM_LSW_SCENE_CONTROLS_BYTES);
    u32 flags=0;
    const int vis_enabled=*(const u8*)0x5e140c!=0;
    const int vis_dirty=word((void*)(MAP+0x66ca))!=0;
    const int vis_done=word((void*)(MAP+0x66ce))!=0;
    if (vis_enabled && (vis_dirty || !vis_done)) flags|=MNM_LSW_SC_RUN_VISIBILITY;
    if (word((void*)0x6903e8)==3) flags|=MNM_LSW_SC_BOX_SELECT;
    if (word((void*)0x6de6d5)!=0) flags|=MNM_LSW_SC_HIGH_RES;
    put(out+4*MNM_LSW_SC_FLAGS,flags);
    put(out+4*MNM_LSW_SC_CLIP_PAD_X,word((void*)0x6e1f70));
    put(out+4*MNM_LSW_SC_CLIP_PAD_Y,word((void*)0x6e1f74));
    copy(out+4*MNM_LSW_SC_BOX_LEFT,(const u8*)0x690438,16);
    out+=MNM_LSW_SCENE_CONTROLS_BYTES;
    *end=out;
    return 1;
}

/* Tag 7: active creature status overlays (0x4fa9c2..0x4fb590). */
static int live_scene_append_overlay(u8** out_ptr,const u8* limit,u32* count,u32 slot,
        u32 disp,u32 asset,int prio,u32 kind,int use_offsets,int ax,int ay,u32 flags,int add_half_h) {
    if (!disp || !asset || !readable(disp,16) || word((void*)disp) || !readable(asset,0x114))
        return 1;
    const u32 spr=word((void*)(asset+0x110));
    if (!spr || !readable(spr,16)) return 1;
    const u32 h=word((void*)spr), table=word((void*)(spr+8)), data=word((void*)(spr+12));
    if (!readable(h,16) || word((void*)(h+8))!=4) return 0;
    const u32 last=word((void*)(h+12)), raw=word((void*)(disp+4)), index=raw>last?0:raw;
    if (index>=last || last>8192 || index*4>~0u-table || !readable(table+index*4,4)) return 0;
    const u32 offset=word((void*)(table+index*4));
    if (!data || offset>~0u-data || !readable(data+offset,40)) return 0;
    const u8* frame=(const u8*)(data+offset);
    const u32 bytes=word(frame), fh=word(frame+8);
    if (bytes<40 || bytes>128*1024 || !readable((u32)frame,bytes)) return 0;
    const u32 revision=live_scene_art(spr,last);
    if (!revision) return 0;
    if (*count>=MNM_LSW_CREATURE_OVERLAYS_MAX || limit<*out_ptr ||
        (u32)(limit-*out_ptr)<MNM_LSW_CREATURE_OVERLAY_ROW) return 0;
    const int ox=ax+(use_offsets?(int)word((void*)(disp+8)):0);
    const int oy=ay+(use_offsets?(int)word((void*)(disp+12)):0)+(add_half_h?(int)(fh>>1):0);
    u8* row=*out_ptr;
    put(row+4*MNM_LSW_CO_SLOT,slot);
    put(row+4*MNM_LSW_CO_ART,revision);
    put(row+4*MNM_LSW_CO_FRAMES,last);
    put(row+4*MNM_LSW_CO_FRAME,index);
    put(row+4*MNM_LSW_CO_FRAME_BYTES,bytes);
    put(row+4*MNM_LSW_CO_FRAME_HASH,mnm_lsw_frame_hash(frame,bytes));
    put(row+4*MNM_LSW_CO_OFFSET_X,(u32)ox);
    put(row+4*MNM_LSW_CO_OFFSET_Y,(u32)oy);
    put(row+4*MNM_LSW_CO_PRIORITY,(u32)prio);
    put(row+4*MNM_LSW_CO_KIND,kind);
    put(row+4*MNM_LSW_CO_FLAGS,flags);
    put(row+4*MNM_LSW_CO_RESERVED,0u);
    *out_ptr=row+MNM_LSW_CREATURE_OVERLAY_ROW;
    ++*count;
    return 1;
}

static int live_scene_creature_overlays(const u8* packet,u32 entities,u8** end,const u8* limit) {
    const u32 manager=live_scene_pools[0].manager;
    const u32 pool=word((void*)manager);
    u8* header=*end;
    if (limit<header || (u32)(limit-header)<MNM_LSW_CREATURE_OVERLAY_HEADER) return 0;
    u8* out=header+MNM_LSW_CREATURE_OVERLAY_HEADER;
    u32 count=0;
    for (u32 i=0;i<entities;++i) {
        const u8* row=packet+MNM_LSW_HEADER+i*MNM_LSW_ENTITY_BYTES;
        if (word(row+MNM_LSW_ENTITY_FAMILY)) continue;
        const u32 slot=word(row+MNM_LSW_ENTITY_SLOT), actor=pool+slot*0xe4b;
        const u32 display=word((void*)(actor+0xb4));
        if (!readable(display,0x2c)) continue;
        const int ax1=(int)word((void*)(display+0x1c)), ay1=(int)word((void*)(display+0x20));
        const int ax2=(int)word((void*)(display+0x24)), ay2=(int)word((void*)(display+0x28));
        const int alive=word((void*)(actor+0xe4))!=0;
        const u32 mount=word((void*)(actor+0x7cd));
        const u32 width=word(row+MNM_LSW_ENTITY_WIDTH);
        const u32 type=word((void*)(actor+0xa8));
        if (alive && word((void*)(actor+0x124)) &&
            !live_scene_append_overlay(&out,limit,&count,slot,word((void*)(actor+0x130)),word((void*)(actor+0x148)),7,31,0,ax1,ay1,0,0))
            return 0;
        if (alive && mount==1u &&
            !live_scene_append_overlay(&out,limit,&count,slot,word((void*)(actor+0x7d9)),word((void*)(actor+0x7f1)),8,31,1,ax1,ay1,MNM_LSW_CO_NO_WRAP,0))
            return 0;
        if (alive && word((void*)(actor+0x889)) &&
            !live_scene_append_overlay(&out,limit,&count,slot,word((void*)(actor+0x85d)),word((void*)(actor+0x875)),9,31,1,ax1,ay1,0,0))
            return 0;
        if (alive && word((void*)(actor+0x8d1)) &&
            !live_scene_append_overlay(&out,limit,&count,slot,word((void*)0x6df150),word((void*)0x6df168),10,31,1,ax1,ay1,0,0))
            return 0;
        if (word((void*)(actor+0x8bd)) &&
            !live_scene_append_overlay(&out,limit,&count,slot,word((void*)(actor+0x891)),word((void*)(actor+0x8a9)),11,31,1,ax1,ay1,0,0))
            return 0;
        if (alive && word((void*)(actor+0x780)) &&
            !live_scene_append_overlay(&out,limit,&count,slot,word((void*)0x6df060),word((void*)0x6df078),12,31,0,ax1,ay1,0,0))
            return 0;
        if (alive && word((void*)(actor+0x8d5)) &&
            !live_scene_append_overlay(&out,limit,&count,slot,word((void*)0x6df090),word((void*)0x6df0a8),13,2,1,ax1,ay1,0,0))
            return 0;
        if (alive && word((void*)(actor+0x963)) &&
            !live_scene_append_overlay(&out,limit,&count,slot,word((void*)0x6df0f0),word((void*)0x6df108),14,2,1,ax1,ay1,0,0))
            return 0;
        if (alive && *(const u8*)(actor+0x962) &&
            !live_scene_append_overlay(&out,limit,&count,slot,word((void*)0x6df0c0),word((void*)0x6df0d8),15,31,1,ax1,ay1,0,0))
            return 0;
        if (alive && word((void*)(actor+0x78c)) &&
            !live_scene_append_overlay(&out,limit,&count,slot,word((void*)0x6df120),word((void*)0x6df138),16,31,1,ax1,ay1,0,0))
            return 0;
        if (alive && mount==3u &&
            !live_scene_append_overlay(&out,limit,&count,slot,word((void*)(actor+0x7d9)),word((void*)(actor+0x7f1)),5,31,1,
                width==2u?ax2:ax1,width==2u?ay2:ay1,0,width==2u?0:1))
            return 0;
        if (alive && word((void*)(actor+0x744))) {
            const u32 special=(type==15u || type==1u)?0x6df000u:0x6df030u;
            if (!live_scene_append_overlay(&out,limit,&count,slot,word((void*)special),word((void*)(special+24u)),8,2,0,ax2,ay2,MNM_LSW_CO_AFTER_OWNER,0))
                return 0;
        }
        if (alive && *(const u8*)(actor+0x7cc) && type<256u && readable(0x5e586cu+type*8u,8)) {
            const int tx=ax2+(int)word((void*)(0x5e586cu+type*8u));
            const int ty=ay2+(int)word((void*)(0x5e5870u+type*8u));
            if (!live_scene_append_overlay(&out,limit,&count,slot,word((void*)(actor+0x7a0)),word((void*)(actor+0x7b8)),5,31,1,tx,ty,MNM_LSW_CO_AFTER_OWNER|MNM_LSW_CO_EMIT_SHADOW,1))
                return 0;
        }
    }
    put(header,count);
    *end=out;
    return 1;
}

static void live_scene_before_sort(u32 queue) {
    if (live_scene_cell_creatures<4 || GetCurrentThreadId()!=owner) return;
    const u32 error=GetLastError();
    static void (*capture)(u32);
    if (!capture) {
        HANDLE module=GetModuleHandleA("MnmScene.dll");
        if (module) capture=(void(*)(u32))GetProcAddress(module,"SceneLiveWorldPresortV1");
    }
    if (capture) capture(queue);
    SetLastError(error);
}

static u32 live_scene_committed_terrain(void) {
    if (pending_cells && !edit_depth) flush_edits();
    u32 terrain=mnm_thr_committed(ring);
    if (terrain && terrain==sequence) return terrain;
    if (!ring || !sequence || failed) return terrain;
    const u32 start=GetTickCount();
    while ((!terrain || terrain!=sequence) &&
           ring_load(MNM_THR_PRODUCER)==MNM_THR_ACTIVE &&
           ring_load(MNM_THR_CONSUMER)==MNM_THR_ACTIVE &&
           GetTickCount()-start<100u) {
        Sleep(1);
        if (pending_cells && !edit_depth) flush_edits();
        terrain=mnm_thr_committed(ring);
    }
    return terrain;
}

static u32 live_scene_inputs(u8* packet,u32 receiver,u32 viewport) {
    const u32 thread=GetCurrentThreadId();
    if (!admit() || !active || edit_depth || !published_light ||
        (live_scene_thread && live_scene_thread!=thread)) return MNM_LSW_INACTIVE;
    Grid g;
    const u32 view=word((void*)(receiver+0x31));
    if (!grid(&g) || g.cells!=owned_cells || !readable(receiver,0x91) ||
        word((void*)(receiver+0x21))!=MAP ||
        ((live_scene_terrain_deltas || live_scene_creatures)?view!=0:view>3) ||
        !readable(viewport,16)) return MNM_LSW_CAMERA_UNAVAILABLE;
    const u32 terrain=live_scene_committed_terrain();
    if (!terrain || terrain!=sequence) return MNM_LSW_TERRAIN_UNAVAILABLE;
    const u8* record=ring+MNM_THR_HEADER+((terrain-1)%MNM_THR_SLOTS)*MNM_THR_STRIDE;
    const u32 definitions=word(record+MNM_TH_DEFINITIONS), before=word(record+MNM_TH_BEFORE_BYTES);
    const u8* cached=mnm_thr_catalog(ring,terrain,g.width,g.height,g.layers,definitions);
    if (!cached || word(record+MNM_TH_GENERATION)!=generation ||
        before!=(mnm_th_has_before(word(record+MNM_TH_KIND))?g.bytes:0) ||
        word(record+MNM_TH_SIZE)!=grid_packet_size(&g,definitions,before!=0)) return MNM_LSW_TERRAIN_UNAVAILABLE;
    const u32 label=word(record+MNM_TH_LABEL_LENGTH);
    if (label>MNM_TH_LABEL || !same(record+MNM_TH_HEADER,(void*)MAP_LABEL,label) ||
        (label<MNM_TH_LABEL && *(const u8*)(MAP_LABEL+label))) return MNM_LSW_TERRAIN_UNAVAILABLE;
    if (!live_scene_terrain_only && !readable(g.catalog,definitions*CATALOG_STRIDE))
        return MNM_LSW_TERRAIN_UNAVAILABLE;
    for (u32 i=0;!live_scene_terrain_only && i<definitions;++i) {
        const u8* live=(const u8*)(g.catalog+i*CATALOG_STRIDE);
        const u8* row=cached+i*MNM_TH_CATALOG;
        if (!same(live,row,32) || !same(live+0x84,row+32,16) ||
            !same(live+0xd0,row+48,32) || !same(live+0x94,row+80,4) ||
            live[0xa8]!=row[84] || live[0xb0]!=row[85]) return MNM_LSW_TERRAIN_UNAVAILABLE;
    }
    const u32 bag=word((void*)(receiver+0x2d));
    if (!readable(bag,16)) return MNM_LSW_ART_UNAVAILABLE;
    const u32 header=word((void*)bag);
    if (!readable(header,16) || word((void*)(header+8))!=4) return MNM_LSW_ART_UNAVAILABLE;
    const u32 frames=word((void*)(header+12));
    if (!frames || frames>4096) return MNM_LSW_ART_UNAVAILABLE;
    const u32 art=live_scene_terrain_only?0:live_scene_art(bag,frames);
    if (!live_scene_terrain_only && !art) return MNM_LSW_ART_UNAVAILABLE;
    const u32 tick=word((void*)TICK), light=word((void*)WORLD_PUBLISHED_LIGHT);
    if (!readable(light,g.plane*((g.layers+1)/2))) return MNM_LSW_LIGHT_UNAVAILABLE;
    const u32 light_serial=publish_light(&g,tick,(const u8*)light);
    if (!light_serial) return MNM_LSW_LIGHT_UNAVAILABLE;
    u32 entities=0, edits=0;
    if (!live_scene_terrain_only && !live_scene_entities(packet,&entities))
        return MNM_LSW_ENTITIES_UNAVAILABLE;
    u8* edit=packet+MNM_LSW_HEADER+entities*MNM_LSW_ENTITY_BYTES;
    cached+=definitions*MNM_TH_CATALOG+before;
    const u8* cell=(const u8*)g.cells;
    if (live_scene_terrain_deltas) {
        /* Scan the full <=128x128 map extent so tiles visible in a wider
         * native viewport outside PE32's 640x480 camera window still receive
         * terrain edits in ascending cell order. */
        const LiveSceneTerrainFootprint footprint=live_scene_full_map_footprint(
            g.width,g.height,g.layers,
            word((void*)(receiver+0x61)),word((void*)(receiver+0x6d)));
        if (!live_scene_collect_terrain_deltas(&footprint,cell,cached,definitions,
                                              edit,MNM_LSW_MAX_EDITS,&edits))
            return MNM_LSW_EDIT_UNAVAILABLE;
        edit+=edits*MNM_LSW_EDIT_BYTES;
    }
    for (u32 i=0;!live_scene_terrain_only && i<g.bytes/MNM_TH_CELL;++i,cell+=MNM_TH_CELL,cached+=MNM_TH_CELL) {
        const u32 definition=half(cell), flags=word(cell+8), occupant=half(cell+4);
        if (definition>=definitions) return MNM_LSW_EDIT_UNAVAILABLE;
        if (definition==half(cached) && flags==word(cached+8) &&
            (!live_scene_cell_creatures || occupant==half(cached+4))) continue;
        if (edits==MNM_LSW_MAX_EDITS) return MNM_LSW_EDIT_UNAVAILABLE;
        put(edit,i);put(edit+4,definition);put(edit+8,flags);
        if (live_scene_cell_creatures) put(edit+12,occupant);
        edit+=live_scene_cell_creatures?MNM_LSW_CELL_EDIT_BYTES:MNM_LSW_EDIT_BYTES;
        ++edits;
    }
    if (live_scene_cell_creatures && !live_scene_cell_state(packet,entities,&edit))
        return MNM_LSW_ENTITIES_UNAVAILABLE;
    if (live_scene_cell_creatures>=3 && !live_scene_particle_state(&edit,live_scene_cell_creatures>=6,live_scene_cell_creatures==6))
        return MNM_LSW_ENTITIES_UNAVAILABLE;
    if (live_scene_cell_creatures>=4 && !live_scene_effect_order(packet,entities,&g,&edit))
        return MNM_LSW_ENTITIES_UNAVAILABLE;
    if (live_scene_cell_creatures>=5) {
        const int primary=word((void*)0x5e1404)!=0;
        const u32 layer=word((void*)0x6c5c80);
        if (primary && (layer>=MNM_TH_MAX_Z || (live_scene_cell_creatures<6 && word((void*)0x6e1f70))))
            return MNM_LSW_CAMERA_UNAVAILABLE;
        put(edit,primary?layer:~0u);
        edit+=4;
    }
    if (live_scene_cell_creatures==6) {
        /* Same World-entry parameters as world_source_settings. The tint
         * can change while the terrain sprite revision stays constant. */
        copy(edit,(const u8*)0x5e15d8,MNM_LSW_TINT_BYTES);
        edit+=MNM_LSW_TINT_BYTES;
        if (!live_scene_artifacts(&g,&edit)) return MNM_LSW_ENTITIES_UNAVAILABLE;
        u8* ext_start=edit;
        const u8* ext_limit=ext_start+MNM_LSW_EXT_COUNT_BYTES+MNM_LSW_EXT_MAX_BYTES;
        put(edit,7u);
        edit+=MNM_LSW_EXT_COUNT_BYTES;
        u8* sec_hdr=edit;
        edit+=MNM_LSW_EXT_HEADER_BYTES;
        u8* sec_payload=edit;
        if (!live_scene_effect_draw(packet,entities,&g,&edit)) return MNM_LSW_ENTITIES_UNAVAILABLE;
        put(sec_hdr+4*MNM_LSW_EXT_TAG,MNM_LSW_EXT_EFFECT_DRAW);
        put(sec_hdr+4*MNM_LSW_EXT_SIZE,(u32)(edit-sec_payload));
        put(sec_hdr+4*MNM_LSW_EXT_FLAGS,MNM_LSW_EXT_REQUIRED);
        sec_hdr=edit;
        edit+=MNM_LSW_EXT_HEADER_BYTES;
        sec_payload=edit;
        if (!live_scene_creature_visual(packet,entities,view,&edit)) return MNM_LSW_ENTITIES_UNAVAILABLE;
        put(sec_hdr+4*MNM_LSW_EXT_TAG,MNM_LSW_EXT_CREATURE_VISUAL);
        put(sec_hdr+4*MNM_LSW_EXT_SIZE,(u32)(edit-sec_payload));
        put(sec_hdr+4*MNM_LSW_EXT_FLAGS,MNM_LSW_EXT_REQUIRED);
        sec_hdr=edit;
        edit+=MNM_LSW_EXT_HEADER_BYTES;
        sec_payload=edit;
        if (!live_scene_creature_ext(packet,entities,&edit)) return MNM_LSW_ENTITIES_UNAVAILABLE;
        put(sec_hdr+4*MNM_LSW_EXT_TAG,MNM_LSW_EXT_CREATURE_EXT);
        put(sec_hdr+4*MNM_LSW_EXT_SIZE,(u32)(edit-sec_payload));
        put(sec_hdr+4*MNM_LSW_EXT_FLAGS,MNM_LSW_EXT_REQUIRED);
        sec_hdr=edit;
        edit+=MNM_LSW_EXT_HEADER_BYTES;
        sec_payload=edit;
        if (!live_scene_particle_ext(&edit,ext_limit)) return MNM_LSW_ENTITIES_UNAVAILABLE;
        put(sec_hdr+4*MNM_LSW_EXT_TAG,MNM_LSW_EXT_PARTICLE_EXT);
        put(sec_hdr+4*MNM_LSW_EXT_SIZE,(u32)(edit-sec_payload));
        put(sec_hdr+4*MNM_LSW_EXT_FLAGS,MNM_LSW_EXT_REQUIRED);
        sec_hdr=edit;
        edit+=MNM_LSW_EXT_HEADER_BYTES;
        sec_payload=edit;
        if (!live_scene_trails(&edit,ext_limit)) return MNM_LSW_ENTITIES_UNAVAILABLE;
        put(sec_hdr+4*MNM_LSW_EXT_TAG,MNM_LSW_EXT_TRAILS);
        put(sec_hdr+4*MNM_LSW_EXT_SIZE,(u32)(edit-sec_payload));
        put(sec_hdr+4*MNM_LSW_EXT_FLAGS,MNM_LSW_EXT_REQUIRED);
        sec_hdr=edit;
        edit+=MNM_LSW_EXT_HEADER_BYTES;
        sec_payload=edit;
        if (!live_scene_controls(&edit,ext_limit)) return MNM_LSW_ENTITIES_UNAVAILABLE;
        put(sec_hdr+4*MNM_LSW_EXT_TAG,MNM_LSW_EXT_SCENE_CONTROLS);
        put(sec_hdr+4*MNM_LSW_EXT_SIZE,(u32)(edit-sec_payload));
        put(sec_hdr+4*MNM_LSW_EXT_FLAGS,MNM_LSW_EXT_REQUIRED);
        sec_hdr=edit;
        edit+=MNM_LSW_EXT_HEADER_BYTES;
        sec_payload=edit;
        if (!live_scene_creature_overlays(packet,entities,&edit,ext_limit)) return MNM_LSW_ENTITIES_UNAVAILABLE;
        put(sec_hdr+4*MNM_LSW_EXT_TAG,MNM_LSW_EXT_CREATURE_OVERLAYS);
        put(sec_hdr+4*MNM_LSW_EXT_SIZE,(u32)(edit-sec_payload));
        put(sec_hdr+4*MNM_LSW_EXT_FLAGS,MNM_LSW_EXT_REQUIRED);
        if ((u32)(edit-ext_start)>MNM_LSW_EXT_COUNT_BYTES+MNM_LSW_EXT_MAX_BYTES)
            return MNM_LSW_ENTITIES_UNAVAILABLE;
        put(edit,~0u);
        put(edit+4,~0u);
        edit+=8;
    }
    static const u8 camera_offsets[]={0x31,0x59,0x5d,0x61,0x6d,0x65,0x39,0x3d,
                                     0x11,0x15,0x41,0x45,0x49,0x4d,0x51,0x55};
    for (u32 i=0;i<sizeof(camera_offsets);++i)
        put(packet+MNM_LSW_CAMERA+4*i,word((void*)(receiver+camera_offsets[i])));
    put(packet+MNM_LSW_CAMERA+64,word((void*)(MAP+0x7f0)));
    copy(packet+MNM_LSW_VIEWPORT,(void*)viewport,16);
    put(packet+MNM_LSW_MAP,generation);
    put(packet+MNM_LSW_TERRAIN,terrain);
    put(packet+MNM_LSW_TICK,tick);
    put(packet+MNM_LSW_LIGHT,light_serial);
    put(packet+MNM_LSW_ENTITIES,entities);
    put(packet+MNM_LSW_EDITS,edits);
    put(packet+MNM_LSW_TERRAIN_FRAMES,frames);
    put(packet+MNM_LSW_LIGHTING,word((void*)(receiver+0x71)));
    put(packet+MNM_LSW_LIGHTING+4,word((void*)0x5e41ac));
    put(packet+MNM_LSW_LIGHTING+8,(live_scene_producer_bypass_enabled || word((void*)0x5e41b0)!=0)?1u:0u);
    put(packet+MNM_LSW_TERRAIN_ART,art);
    put(packet+MNM_LSW_BYTES_AT,(u32)(edit-packet));
    return 0;
}

static u32 live_scene_publish(u32 receiver,u32 viewport,u32 view) {
    if (live_scene_creatures && GetCurrentThreadId()==owner) {
        live_scene_creature_packet=0;
        live_scene_creature_queue=0;
    }
    if (!live_scene_enabled || live_scene_failed) return 0;
    if (!live_scene_target) {
        HANDLE module=GetModuleHandleA("MnmScene.dll");
        if (module) live_scene_target=(LiveSceneTarget)GetProcAddress(module,"SceneLiveWorldTargetV1");
        if (!live_scene_target) return 0;
    }
    u32 target[4];
    u8* packet=live_scene_target(GetCurrentThreadId(),receiver+WORLD_QUEUE,target,sizeof target);
    if (!packet) return 0;
    u32* serial=(u32*)(packet+MNM_LSW_SERIAL);
    const u32 prior=__atomic_load_n(serial,__ATOMIC_RELAXED);
    if (prior>=0xfffffffeu || prior&1) return 0;
    __atomic_store_n(serial,prior+1,__ATOMIC_SEQ_CST);
    put(packet+MNM_LSW_BYTES_AT,0);
    const u32 version=live_scene_terrain_deltas
        ? (live_scene_creatures?MNM_LSW_CREATURE_DELTA_VERSION:MNM_LSW_TERRAIN_DELTA_VERSION)
        : (live_scene_creatures?MNM_LSW_CREATURE_VERSION:
            live_scene_terrain_only?MNM_LSW_TERRAIN_VERSION:
            live_scene_cell_creatures==6?MNM_LSW_EXTENSIBLE_VERSION:
            live_scene_cell_creatures==5?MNM_LSW_SHADOW_CLIP_VERSION:
            live_scene_cell_creatures==4?MNM_LSW_MIXED_VERSION:
            live_scene_cell_creatures==3?MNM_LSW_PARTICLE_VERSION:
            live_scene_cell_creatures==2?MNM_LSW_OWNER_ICON_VERSION:
            live_scene_cell_creatures?MNM_LSW_CELL_CREATURE_VERSION:MNM_LSW_VERSION);
    put(packet+8,version);
    copy(packet+MNM_LSW_WORLD,(const u8*)target,8);
    copy(packet+MNM_LSW_SURFACE,(const u8*)(target+2),8);
    const int bad_view=(live_scene_terrain_deltas || live_scene_creatures)?view!=0:view>3;
    put(packet+MNM_LSW_STATUS,bad_view?MNM_LSW_CAMERA_UNAVAILABLE:live_scene_inputs(packet,receiver,viewport));
    const u32 bytes=word(packet+MNM_LSW_BYTES_AT);
    if (live_scene_creatures && bytes>=MNM_LSW_HEADER) {
        live_scene_reset_identity();
        live_scene_creature_packet=packet;
        live_scene_creature_queue=receiver+WORLD_QUEUE;
    }
    __atomic_store_n(serial,prior+2,__ATOMIC_RELEASE);
    return bytes;
}

static u32 live_scene_creature_identity(u32 queue,u32 slot) {
    if (!live_scene_creature_packet || live_scene_creature_queue!=queue ||
        GetCurrentThreadId()!=owner || live_scene_failed) return 0;
    const u32 base=word((void*)live_scene_pools[0].manager);
    if (live_scene_pool_bases[0]!=base) {
        zero((u8*)live_scene_allocations,MNM_LSW_ACTORS*sizeof(u32));
        live_scene_pool_bases[0]=base;
    }
    if (!live_scene_allocations[slot]) live_scene_allocations[slot]=live_scene_next_allocation();
    return live_scene_allocations[slot];
}

static void live_scene_append_creature(u32 queue,u32* row,u32 sequence,u32 world_lo,u32 world_hi) {
    u8* packet=live_scene_creature_packet;
    if (!packet || queue!=live_scene_creature_queue || live_scene_failed ||
        word(packet+MNM_LSW_STATUS) || word(packet+MNM_LSW_MAP)!=generation ||
        word(packet+MNM_LSW_WORLD)!=world_lo || word(packet+MNM_LSW_WORLD+4)!=world_hi) return;
    const u32 n=word(packet+MNM_LSW_ENTITIES);
    const u32 prefix=MNM_LSW_HEADER+word(packet+MNM_LSW_EDITS)*MNM_LSW_EDIT_BYTES;
    if (n>=MNM_LSW_ACTORS || !sequence ||
        (n && sequence<=word(packet+prefix+(n-1)*MNM_LSW_CREATURE_BYTES))) return;
    u32* serial=(u32*)(packet+MNM_LSW_SERIAL);
    const u32 prior=__atomic_load_n(serial,__ATOMIC_RELAXED);
    if (prior>=0xfffffffeu || (prior&1)) return;
    __atomic_store_n(serial,prior+1,__ATOMIC_SEQ_CST);
    row[MNM_LSC_SEQUENCE]=sequence;
    copy(packet+prefix+n*MNM_LSW_CREATURE_BYTES,(const u8*)row,MNM_LSW_CREATURE_BYTES);
    put(packet+MNM_LSW_ENTITIES,n+1);
    put(packet+MNM_LSW_BYTES_AT,prefix+(n+1)*MNM_LSW_CREATURE_BYTES);
    __atomic_store_n(serial,prior+2,__ATOMIC_RELEASE);
}
