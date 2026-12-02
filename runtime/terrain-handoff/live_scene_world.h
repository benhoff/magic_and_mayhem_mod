/* PE32-only capture and lifetime accounting. There is one terrain/World owner. */
#include "live_scene_terrain_deltas.h"

API void* WIN GetProcAddress(HANDLE,const char*);
typedef u8* (*LiveSceneTarget)(u32,u32,u32*,u32);
static LiveSceneTarget live_scene_target;
static u32 live_scene_thread, live_scene_lifetime, live_scene_map;
static u32 live_scene_allocations[MNM_LSW_MAX_ENTITIES], live_scene_pool_bases[2];
static int live_scene_enabled, live_scene_failed, live_scene_terrain_only, live_scene_creatures, live_scene_terrain_deltas;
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

static int live_scene_frame(u32 display,u32 resource,u8* row) {
    if (!readable(display,16) || word((void*)display) || !readable(resource,0x114)) return 0;
    const u32 spr=word((void*)(resource+0x110));
    if (!readable(spr,16)) return 0;
    const u32 h=word((void*)spr), table=word((void*)(spr+8)), data=word((void*)(spr+12));
    if (!readable(h,16) || word((void*)(h+8))!=4) return 0;
    const u32 last=word((void*)(h+12)), raw=word((void*)(display+4)), index=raw>last?0:raw;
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
    copy(row+MNM_LSW_ENTITY_OFFSET,(void*)(display+8),8);
    return 1;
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
        const u32 type=word((void*)(entity+0xac)), display=word((void*)(entity+0xb4));
        put(row+MNM_LSW_ENTITY_TYPE,word((void*)(entity+0xa8)));
        put(row+MNM_LSW_ENTITY_OWNER,word((void*)(entity+0x174)));
        put(row+MNM_LSW_ENTITY_HEALTH,word((void*)(entity+0xe4)));
        if (readable(type,12)) {
            put(row+MNM_LSW_ENTITY_WIDTH,word((void*)(type+8)));
            if ((!word((void*)(entity+0x798)) || word((void*)(entity+0xa0))==1) &&
                live_scene_frame(display,word((void*)(entity+0xcc)),row)) visual=MNM_LSW_DISPLAY_FRAME;
        }
    } else {
        const u32 type=word((void*)(entity+0x28)), display=word((void*)(entity+0x164));
        put(row+MNM_LSW_ENTITY_TYPE,type);
        put(row+MNM_LSW_ENTITY_WIDTH,1);
        // The two special bags bypass the ordinary display reference.
        if (type!=0x17 && type!=0x21) {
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


static u32 live_scene_inputs(u8* packet,u32 receiver,u32 viewport) {
    const u32 thread=GetCurrentThreadId();
    if (!admit() || !active || edit_depth || !published_light ||
        (live_scene_thread && live_scene_thread!=thread)) return MNM_LSW_INACTIVE;
    Grid g;
    if (!grid(&g) || g.cells!=owned_cells || !readable(receiver,0x91) ||
        word((void*)(receiver+0x21))!=MAP || word((void*)(receiver+0x31)) ||
        !readable(viewport,16)) return MNM_LSW_CAMERA_UNAVAILABLE;
    const u32 terrain=mnm_thr_committed(ring);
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
        const LiveSceneTerrainFootprint footprint={g.width,g.height,g.layers,
            word((void*)(receiver+0x39)),word((void*)(receiver+0x3d)),
            word((void*)(receiver+0x5d)),word((void*)(receiver+0x59)),
            word((void*)(receiver+0x61)),word((void*)(receiver+0x6d))};
        if (!live_scene_collect_terrain_deltas(&footprint,cell,cached,definitions,
                                              edit,MNM_LSW_MAX_EDITS,&edits))
            return MNM_LSW_EDIT_UNAVAILABLE;
        edit+=edits*MNM_LSW_EDIT_BYTES;
    }
    for (u32 i=0;!live_scene_terrain_only && i<g.bytes/MNM_TH_CELL;++i,cell+=MNM_TH_CELL,cached+=MNM_TH_CELL) {
        const u32 definition=half(cell), flags=word(cell+8);
        if (definition>=definitions) return MNM_LSW_EDIT_UNAVAILABLE;
        if (definition==half(cached) && flags==word(cached+8)) continue;
        if (edits==MNM_LSW_MAX_EDITS) return MNM_LSW_EDIT_UNAVAILABLE;
        put(edit,i);put(edit+4,definition);put(edit+8,flags);
        edit+=MNM_LSW_EDIT_BYTES;
        ++edits;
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
    put(packet+MNM_LSW_LIGHTING+8,word((void*)0x5e41b0)!=0);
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
            live_scene_terrain_only?MNM_LSW_TERRAIN_VERSION:MNM_LSW_VERSION);
    put(packet+8,version);
    copy(packet+MNM_LSW_WORLD,(const u8*)target,8);
    copy(packet+MNM_LSW_SURFACE,(const u8*)(target+2),8);
    put(packet+MNM_LSW_STATUS,view?MNM_LSW_CAMERA_UNAVAILABLE:live_scene_inputs(packet,receiver,viewport));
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
