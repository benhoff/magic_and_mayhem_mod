#include "../shadow/win32_min.h"
#include "../../protocols/include/mnm/terrain_handoff_ring.h"

API u32 WIN GetCurrentThreadId(void);
API int WIN VirtualFree(void*,u32,u32);
API u32 WIN GetFileSize(HANDLE,u32*);
API HANDLE WIN CreateFileMappingA(HANDLE,void*,u32,u32,u32,const char*);
API void* WIN MapViewOfFile(HANDLE,u32,u32,u32,u32);
API int WIN UnmapViewOfFile(void*);
API u32 WIN GetTickCount(void);
API void WIN Sleep(u32);

#define MAP 0x6c5490u
#define MAP_LABEL 0x6db7d2u
#define CATALOG 0x65660cu
#define ROWS 0x6cb942u
#define LAYERS 0x6cb8c2u
#define TICK 0x6c4830u
#define CATALOG_STRIDE 356u

typedef u32 (__attribute__((thiscall)) *Call0)(void*);
typedef u32 (__attribute__((thiscall)) *Call1)(void*, u32);

typedef struct Grid {
    u32 width, height, layers, plane, bytes;
    u32 cells, catalog;
} Grid;

static HANDLE journal;
static u8* ring;
static Call1 restore_original;
static u32 owner, sequence, generation, owned_cells, edit_depth, used, failed;
static int active;
static Grid pending_grid;
static u8* pending_cells;
static u32 pending_kind;
static void flush_edits(void);

static u32 word(const void* address) {
    const u8* p = address;
    return (u32)p[0] | (u32)p[1]<<8 | (u32)p[2]<<16 | (u32)p[3]<<24;
}
static u32 half(const u8* p) {
    return (u32)p[0] | (u32)p[1]<<8;
}
static void put(u8* p, u32 value) {
    for (u32 i=0; i<4; ++i) p[i]=(u8)(value>>(8*i));
}
static void copy(u8* to, const u8* from, u32 size) {
    for (u32 i=0; i<size; ++i) to[i]=from[i];
}
static void zero(u8* to,u32 size) {
    volatile u8* bytes=to;
    for (u32 i=0; i<size; ++i) bytes[i]=0;
}
static u32 ring_load(u32 offset) {
    return __atomic_load_n((u32*)(ring+offset),__ATOMIC_ACQUIRE);
}
static void ring_store(u32 offset,u32 value) {
    __atomic_store_n((u32*)(ring+offset),value,__ATOMIC_RELEASE);
}
static void unavailable(u32 reason) {
    if (failed) return;
    failed=1;
    if (ring) ring_store(MNM_THR_PRODUCER,reason);
}
static int same(const u8* a, const u8* b, u32 size) {
    for (u32 i=0; i<size; ++i) if (a[i]!=b[i]) return 0;
    return 1;
}
static int readable(u32 address, u32 size) {
    if (!address || size>0xffffffffu-address) return 0;
    const u32 end=address+size;
    while (address<end) {
        u32 region[7];
        if (VirtualQuery((void*)address,region,sizeof(region))!=sizeof(region) ||
            region[4]!=0x1000 || !region[5] || (region[5]&0x101) ||
            region[0]>address || region[3]>0xffffffffu-region[0] ||
            region[0]+region[3]<=address) return 0;
        address=region[0]+region[3];
    }
    return 1;
}
static int grid(Grid* out) {
    const u32 w=word((void*)(MAP+4)), h=word((void*)(MAP+8)), z=word((void*)(MAP+12));
    if (!w || w>MNM_TH_MAX_XY || !h || h>MNM_TH_MAX_XY || !z || z>MNM_TH_MAX_Z)
        return 0;
    const u32 plane=w*h, count=plane*z;
    if (word((void*)(MAP+16))!=plane || word((void*)(MAP+20))!=count)
        return 0;
    const u32 bytes=count*MNM_TH_CELL, cells=word((void*)(MAP+0x4c));
    const u32 catalog=word((void*)CATALOG);
    if (!catalog || !readable(cells,bytes)) return 0;
    for (u32 i=0; i<h; ++i) if (word((void*)(ROWS+i*4))!=i*w) return 0;
    for (u32 i=0; i<z; ++i) if (word((void*)(LAYERS+i*4))!=i*plane) return 0;
    *out=(Grid){w,h,z,plane,bytes,cells,catalog};
    return 1;
}
static int same_grid(const Grid* a, const Grid* b) {
    return a->width==b->width && a->height==b->height && a->layers==b->layers &&
           a->cells==b->cells && a->catalog==b->catalog;
}
static int admit(void) {
    if (failed || sequence==0xffffffffu || (!ring && sequence>=MNM_TH_MAX_FRAMES)) return 0;
    if (ring && ring_load(MNM_THR_CONSUMER)==MNM_THR_UNAVAILABLE) {
        unavailable(MNM_THR_UNAVAILABLE);
        return 0;
    }
    const u32 thread=GetCurrentThreadId();
    if (!owner) owner=thread;
    return owner==thread;
}
static u32 definitions(const u8* cells,u32 bytes) {
    u32 count=1;
    for (u32 i=0; i<bytes; i+=MNM_TH_CELL) {
        const u32 id=half(cells+i);
        if (id>=count) count=id+1;
    }
    return count;
}
static int terrain_changed(const u8* before,const u8* after,u32 bytes) {
    for (u32 i=0; i<bytes; i+=MNM_TH_CELL) {
        if (half(before+i)!=half(after+i) || half(before+i+8)!=half(after+i+8) ||
            ((half(before+i+10)^half(after+i+10))&0xfffcu)) return 1;
    }
    return 0;
}
static u8* next_slot(u32 size) {
    u32 consumed=ring_load(MNM_THR_READ);
    if (size>MNM_THR_STRIDE || consumed>sequence ||
        ring_load(MNM_THR_CONSUMER)==MNM_THR_UNAVAILABLE) {
        unavailable(MNM_THR_UNAVAILABLE);
        return 0;
    }
    if (sequence-consumed>=MNM_THR_SLOTS) {
        const u32 start=GetTickCount();
        while (sequence-consumed>=MNM_THR_SLOTS &&
               ring_load(MNM_THR_CONSUMER)==MNM_THR_ACTIVE &&
               GetTickCount()-start<250u) {
            Sleep(1);
            consumed=ring_load(MNM_THR_READ);
        }
        if (consumed>sequence || ring_load(MNM_THR_CONSUMER)==MNM_THR_UNAVAILABLE) {
            unavailable(MNM_THR_UNAVAILABLE);
            return 0;
        }
        if (sequence-consumed>=MNM_THR_SLOTS) {
            unavailable(MNM_THR_OVERRUN);
            return 0;
        }
    }
    return ring+MNM_THR_HEADER+(sequence%MNM_THR_SLOTS)*MNM_THR_STRIDE;
}
static int write_packet(u8* packet,u32 kind,u32 size) {
    if (!ring && size>MNM_TH_MAX_BYTES-used) {unavailable(MNM_THR_UNAVAILABLE); return 0;}
    copy(packet,(const u8*)MNM_TH_MAGIC,8);
    put(packet+8,MNM_TH_VERSION);
    put(packet+MNM_TH_SIZE,size);
    put(packet+MNM_TH_SEQUENCE,sequence+1);
    put(packet+MNM_TH_GENERATION,generation);
    put(packet+MNM_TH_KIND,kind);
    put(packet+MNM_TH_TICK,word((void*)TICK));
    put(packet+size-8,sequence+1);
    put(packet+size-4,size);
    if (ring) {
        u8* slot=next_slot(size);
        if (!slot) return 0;
        if (slot!=packet) copy(slot,packet,size);
        ring_store(MNM_THR_WRITTEN,++sequence);
        return 1;
    }
    u32 written=0;
    int ok=WriteFile(journal,packet,size,&written,0) && written==size;
    if (!ok) unavailable(MNM_THR_UNAVAILABLE);
    else {++sequence; used+=size;}
    return ok;
}
static void clear_pending_edits(void) {
    if (!pending_cells) return;
    HeapFree(GetProcessHeap(),0,pending_cells);
    pending_cells=0;
    ring_store(MNM_THR_EDIT_PENDING,0);
}
static void release(void) {
    if (active && admit()) {
        flush_edits();
        u8 packet[MNM_TH_HEADER+MNM_TH_TRAILER];
        zero(packet,sizeof(packet));
        write_packet(packet,MNM_TH_RELEASED,sizeof(packet));
        clear_pending_edits();
        active=0;
    }
}
static u32 __attribute__((fastcall)) release_hook(void* receiver,void* ignored) {
    (void)ignored;
    const u32 incoming=GetLastError();
    if (receiver==(void*)MAP) release();
    SetLastError(incoming);
    return ((Call0)0x4ecbe0)(receiver);
}
static u32 grid_definition_count(const Grid* g,const u8* before) {
    const u8* after=(void*)g->cells;
    u32 count=definitions(after,g->bytes);
    if (before) {
        const u32 earlier=definitions(before,g->bytes);
        if (earlier>count) count=earlier;
    }
    /* Include the full loaded TTD v4 catalog when present so runtime terrain
     * edits to higher-indexed definitions remain publishable. */
    if (readable(0x656608u,4)) {
        const u32 hdr=word((void*)0x656608u);
        if (hdr && readable(hdr,16) && word((void*)(hdr+8))==4) {
            const u32 total=word((void*)(hdr+12));
            if (total>count && total<=MNM_TH_MAX_DEFINITIONS &&
                readable(g->catalog,total*CATALOG_STRIDE))
                count=total;
        }
    }
    if (count>MNM_TH_MAX_DEFINITIONS || !readable(g->catalog,count*CATALOG_STRIDE)) {
        return 0;
    }
    return count;
}
static u32 grid_packet_size(const Grid* g,u32 count,int before) {
    return MNM_TH_HEADER+MNM_TH_LABEL+(g->height+g->layers)*4+
           count*MNM_TH_CATALOG+g->bytes*(before?2:1)+MNM_TH_TRAILER;
}
static void grid_payload(u8* packet,const Grid* g,u32 count,const u8* before) {
    const u32 before_bytes=before?g->bytes:0;
    zero(packet,MNM_TH_HEADER+MNM_TH_LABEL);
    const u8* label=(void*)MAP_LABEL;
    u32 length=0;
    while (length<MNM_TH_LABEL && label[length]) ++length;
    put(packet+MNM_TH_WIDTH,g->width);
    put(packet+MNM_TH_HEIGHT,g->height);
    put(packet+MNM_TH_LAYERS,g->layers);
    put(packet+MNM_TH_DEFINITIONS,count);
    put(packet+MNM_TH_LABEL_LENGTH,length);
    put(packet+MNM_TH_BEFORE_BYTES,before_bytes);
    u8* cursor=packet+MNM_TH_HEADER;
    copy(cursor,label,length); cursor+=MNM_TH_LABEL;
    copy(cursor,(void*)ROWS,g->height*4); cursor+=g->height*4;
    copy(cursor,(void*)LAYERS,g->layers*4); cursor+=g->layers*4;
    for (u32 i=0; i<count; ++i,cursor+=MNM_TH_CATALOG) {
        const u8* row=(void*)(g->catalog+i*CATALOG_STRIDE);
        copy(cursor,row,32);
        copy(cursor+32,row+0x84,16);
        copy(cursor+48,row+0xd0,32);
        copy(cursor+80,row+0x94,4);
        cursor[84]=row[0xa8];
        cursor[85]=row[0xb0];
        cursor[86]=cursor[87]=0;
    }
    if (before) {copy(cursor,before,before_bytes); cursor+=before_bytes;}
    copy(cursor,(const u8*)g->cells,g->bytes);
}
static int publish(u32 kind,const Grid* g,const u8* before) {
    const u32 count=grid_definition_count(g,before);
    if (!count) {unavailable(MNM_THR_UNAVAILABLE); return 0;}
    const u32 size=grid_packet_size(g,count,before!=0);
    u8* packet=ring?next_slot(size):HeapAlloc(GetProcessHeap(),8,size);
    if (!packet) {unavailable(MNM_THR_UNAVAILABLE); return 0;}
    grid_payload(packet,g,count,before);
    int ok=write_packet(packet,kind,size);
    if (!ring) HeapFree(GetProcessHeap(),0,packet);
    return ok;
}
static u8* capture(const Grid* g) {
    u8* result=HeapAlloc(GetProcessHeap(),0,g->bytes);
    if (result) copy(result,(void*)g->cells,g->bytes);
    else unavailable(MNM_THR_UNAVAILABLE);
    return result;
}
static void flush_edits(void) {
    if (!pending_cells || edit_depth) return;
    Grid after;
    if (!admit() || !grid(&after) || !same_grid(&pending_grid,&after)) {
        unavailable(MNM_THR_UNAVAILABLE);
    } else if (terrain_changed(pending_cells,(void*)after.cells,after.bytes)) {
        const u32 consumed=ring_load(MNM_THR_READ);
        if (sequence>=consumed && sequence-consumed==MNM_THR_SLOTS) return;
        publish(pending_kind,&after,pending_cells);
    }
    clear_pending_edits();
}
static u32 __attribute__((fastcall)) flush_hook(void* receiver,void* ignored) {
    (void)ignored;
    const u32 result=((Call0)0x564b40)(receiver);
    if (pending_cells) {
        const u32 error=GetLastError();
        flush_edits();
        SetLastError(error);
    }
    return result;
}
static void publish_load(u32 kind) {
    Grid g;
    if (!admit()) return;
    if (grid(&g)) {
        if (kind==MNM_TH_RESTORED || !generation) ++generation;
        active=publish(kind,&g,0);
        owned_cells=g.cells;
    } else if (ring) unavailable(MNM_THR_UNAVAILABLE);
}
static u32 __attribute__((fastcall)) derive_hook(void* receiver,void* ignored) {
    (void)ignored;
    u32 incoming=GetLastError();
    Grid before,after;
    u8* cells=0;
    if (receiver==(void*)MAP && admit()) {
        release();
        ++generation;
        if (grid(&before)) cells=capture(&before);
    }
    SetLastError(incoming);
    u32 result=((Call0)0x4ecf20)(receiver);
    u32 error=GetLastError();
    if (cells) {
        if (grid(&after) && same_grid(&before,&after)) publish(MNM_TH_DERIVE,&after,cells);
        HeapFree(GetProcessHeap(),0,cells);
    }
    SetLastError(error);
    return result;
}
static u32 __attribute__((fastcall)) initialized_hook(void* receiver,void* ignored,u32 parameter) {
    (void)ignored;
    u32 result=((Call1)0x4f06b0)(receiver,parameter);
    u32 error=GetLastError();
    if (receiver==(void*)MAP) publish_load(MNM_TH_INITIALIZED);
    SetLastError(error);
    return result;
}
static u32 __attribute__((fastcall)) restore_hook(void* receiver,void* ignored,u32 stream) {
    (void)ignored;
    u32 incoming=GetLastError();
    int admitted=receiver==(void*)0x6cbb78 && admit();
    if (admitted) release();
    SetLastError(incoming);
    u32 result=restore_original(receiver,stream);
    u32 error=GetLastError();
    if (admitted && result!=0xffffffffu) publish_load(MNM_TH_RESTORED);
    SetLastError(error);
    return result;
}
static u32 edit(u32 kind,void* receiver,u32 parameter) {
    const u32 incoming=GetLastError();
    Grid before,after;
    const int outer=active && admit() && !edit_depth;
    u8* cells=0;
    if (outer) {
        ++edit_depth;
        if ((!ring || !pending_cells) && grid(&before) && before.cells==owned_cells) {
            cells=capture(&before);
            if (ring && cells) {
                ring_store(MNM_THR_EDIT_PENDING,1);
                pending_grid=before;
                pending_cells=cells;
                pending_kind=kind;
                cells=0;
            }
        }
    }
    SetLastError(incoming);
    const u32 result=kind==MNM_TH_DAMAGE?((Call1)0x4eb040)(receiver,parameter):
        kind==MNM_TH_CLEAR?((Call1)0x4eb490)(receiver,parameter):((Call0)0x4eb8a0)(receiver);
    const u32 error=GetLastError();
    if (outer) {
        if (cells) {
            if (grid(&after) && same_grid(&before,&after) &&
                terrain_changed(cells,(void*)after.cells,after.bytes)) publish(kind,&after,cells);
            HeapFree(GetProcessHeap(),0,cells);
        }
        --edit_depth;
    }
    SetLastError(error);
    return result;
}
static u32 __attribute__((fastcall)) damage_hook(void* p,void* ignored,u32 a) {
    (void)ignored; return edit(MNM_TH_DAMAGE,p,a);
}
static u32 __attribute__((fastcall)) clear_hook(void* p,void* ignored,u32 a) {
    (void)ignored; return edit(MNM_TH_CLEAR,p,a);
}
static u32 __attribute__((fastcall)) reset_hook(void* p,void* ignored) {
    (void)ignored; return edit(MNM_TH_RESET,p,0);
}

typedef struct Site { u32 address, original, hook, protection; } Site;
#include "published_light.h"
#include "world_snapshot.h"

static Site sites[]={
    {0x46ae3e,0x4ecbe0,(u32)release_hook,0},
    {0x4bfc57,0x4ecbe0,(u32)release_hook,0},
    {0x4bfd1a,0x4ecbe0,(u32)release_hook,0},
    {0x4ed91c,0x4ecbe0,(u32)release_hook,0},
    {0x4ee9dc,0x4ecf20,(u32)derive_hook,0},
    {0x4eea38,0x4f06b0,(u32)initialized_hook,0},
    {0x48ed4f,0x4eb040,(u32)damage_hook,0},
    {0x4921db,0x4eb040,(u32)damage_hook,0},
    {0x497c08,0x4eb040,(u32)damage_hook,0},
    {0x498018,0x4eb040,(u32)damage_hook,0},
    {0x49812d,0x4eb040,(u32)damage_hook,0},
    {0x4988a5,0x4eb040,(u32)damage_hook,0},
    {0x4a05a1,0x4eb040,(u32)damage_hook,0},
    {0x4eb0b5,0x4eb490,(u32)clear_hook,0},
    {0x46f4c4,0x4eb8a0,(u32)reset_hook,0},
    {0x4efbc9,0x4eb8a0,(u32)reset_hook,0},
    {0x4efbf0,0x4eb8a0,(u32)reset_hook,0},
    /* The effects pass returns before this World call. Coalesce its terrain
       changes before the later frame submission. Explicit journals keep the
       individual edit hooks, so this final site is production-ring only. */
    {0x46b915,0x564b40,(u32)flush_hook,0},
};
static int install(void) {
    u8* reader=(void*)0x471af0;
    const u8 prologue[]={0x81,0xec,0x34,0x01,0x00,0x00};
    if (!readable((u32)reader,sizeof(prologue)) || !same(reader,prologue,sizeof(prologue))) return 0;
    const u32 count=sizeof(sites)/sizeof(sites[0])-(ring?0:1);
    for (u32 i=0; i<count; ++i) {
        const Site* s=sites+i;
        const u8* current=(void*)s->address;
        u8 expected[5]={0xe8,0,0,0,0};
        put(expected+1,s->original-s->address-5);
        if (!same(current,expected,5)) return 0;
    }
    u32 prepared=0;
    while (prepared<count && VirtualProtect((void*)sites[prepared].address,5,0x40,
                                             &sites[prepared].protection)) ++prepared;
    // Keep the caller's guarded CALL available to the campaign Restart adapter.
    // Both regular Load and an exact Restart may execute the original reader.
    u32 reader_protection, unused;
    int reader_writable=prepared==count && VirtualProtect(reader,sizeof(prologue),0x40,&reader_protection);
    u8* continuation=reader_writable?VirtualAlloc(0,sizeof(prologue)+5,0x3000,4):0;
    if (continuation) {
        copy(continuation,prologue,sizeof(prologue));
        continuation[sizeof(prologue)]=0xe9;
        put(continuation+sizeof(prologue)+1,(u32)reader-(u32)continuation-5);
        if (!VirtualProtect(continuation,sizeof(prologue)+5,0x20,&unused) ||
            !FlushInstructionCache(GetCurrentProcess(),continuation,sizeof(prologue)+5)) {
            VirtualFree(continuation,0,0x8000);
            continuation=0;
        }
    }
    if (continuation) {
        restore_original=(Call1)continuation;
        reader[0]=0xe9;
        put(reader+1,(u32)restore_hook-(u32)reader-5);
        reader[5]=0x90;
        FlushInstructionCache(GetCurrentProcess(),reader,sizeof(prologue));
        for (u32 i=0; i<count; ++i) {
            Site* s=sites+i;
            put((void*)(s->address+1),s->hook-s->address-5);
            FlushInstructionCache(GetCurrentProcess(),(void*)s->address,5);
        }
    }
    if (reader_writable) VirtualProtect(reader,sizeof(prologue),reader_protection,&unused);
    for (u32 i=prepared; i>0; --i) {
        const Site* s=sites+i-1;
        VirtualProtect((void*)s->address,5,s->protection,&unused);
    }
    return continuation!=0;
}
__declspec(dllexport) void TerrainHandoffAnchor(void) {}
static int open_ring(const char* path) {
    HANDLE file=CreateFileA(path,0xc0000000,3,0,3,0x80,0);
    if (file==(HANDLE)-1) return 0;
    HANDLE mapping=GetFileSize(file,0)==MNM_THR_BYTES?CreateFileMappingA(file,0,4,0,0,0):0;
    CloseHandle(file);
    if (!mapping) return 0;
    ring=MapViewOfFile(mapping,2,0,0,MNM_THR_BYTES);
    CloseHandle(mapping);
    if (!ring) return 0;
    if (!same(ring,(const u8*)MNM_THR_MAGIC,8) || word(ring+8)!=MNM_THR_BYTES ||
        word(ring+12)!=MNM_THR_STRIDE || ring_load(MNM_THR_WRITTEN) ||
        ring_load(MNM_THR_READ) || ring_load(MNM_THR_PRODUCER) || ring_load(MNM_THR_EDIT_PENDING)) {
        UnmapViewOfFile(ring);
        ring=0;
        return 0;
    }
    return 1;
}
int WIN DllMain(void* instance,u32 reason,void* reserved) {
    (void)instance; (void)reserved;
    if (reason==0) {host_pick_close(); queue_profile_close(); world_close_plan(); world_close_queue();}
    if (reason==0 && lighting_session_shadow) UnmapViewOfFile(lighting_session_shadow);
    if (reason==0 && published_light) UnmapViewOfFile(published_light);
    if (reason==0 && redcap_cache) UnmapViewOfFile(redcap_cache);
    if (reason==0 && redcap_trace) CloseHandle(redcap_trace);
    if (reason==0 && world_trace) CloseHandle(world_trace);
    if (reason==0 && world_assembly_trace) CloseHandle(world_assembly_trace);
    if (reason==0 && world_layout_trace) CloseHandle(world_layout_trace);
    if (reason==0 && assembly_record) HeapFree(GetProcessHeap(),0,assembly_record);
    if (reason==0 && world_layout_packet) HeapFree(GetProcessHeap(),0,world_layout_packet);
    if (reason==0 && journal) CloseHandle(journal);
    if (reason==0 && pending_cells) HeapFree(GetProcessHeap(),0,pending_cells);
    if (reason==0 && ring) UnmapViewOfFile(ring);
    if (reason!=1) return 1;
    char path[1024];
    const u32 redcap_cache_size=GetEnvironmentVariableA("MNM_REDCAP_BODY_CACHE",path,sizeof(path));
    if (redcap_cache_size && redcap_cache_size<sizeof(path) &&
        GetModuleHandleA(0)==(void*)0x400000) redcap_open_cache(path);
    const u32 ring_size=GetEnvironmentVariableA("MNM_LIVE_TERRAIN_RING",path,sizeof(path));
    if (ring_size) {
        if (ring_size>=sizeof(path) || !open_ring(path)) return 1;
        if (GetModuleHandleA(0)!=(void*)0x400000 || !install()) {
            unavailable(MNM_THR_UNAVAILABLE);
            return 1;
        }
        ring_store(MNM_THR_PRODUCER,MNM_THR_ACTIVE);
        char live_flag[2],terrain_mode[10];
        const u32 terrain_mode_size=GetEnvironmentVariableA(MNM_LSW_TERRAIN_BATCH,terrain_mode,sizeof terrain_mode);
        live_scene_terrain_deltas=terrain_mode_size==1 && terrain_mode[0]=='1';
        live_scene_terrain_only=live_scene_terrain_deltas ||
            (terrain_mode_size==9 && same((const u8*)terrain_mode,(const u8*)"committed",9));
        const int forest_present=GetEnvironmentVariableA(MNM_LSW_FOREST_PRESENT,live_flag,sizeof live_flag)==1 &&
            live_flag[0]=='1';
        const u32 cell_mode_size=GetEnvironmentVariableA(MNM_LSW_CELL_CREATURES,live_flag,sizeof live_flag);
        if (!live_scene_terrain_only && cell_mode_size==1 && (live_flag[0]>='1' && live_flag[0]<='5')) {
            const int mode=live_flag[0]-'0';
            if (GetEnvironmentVariableA(MNM_LSW_SHADOW,live_flag,sizeof live_flag)==1 && live_flag[0]=='1')
                live_scene_cell_creatures=mode;
        }
        if (forest_present && !live_scene_terrain_only) {
            live_scene_cell_creatures=6;
            char draw_flag[2], prod_flag[2], cmp_flag[8];
            const u32 cmp_len=GetEnvironmentVariableA(MNM_LSW_COMPARE_FRAMES,cmp_flag,sizeof cmp_flag);
            if ((!cmp_len || (cmp_len==1 && cmp_flag[0]=='0')) &&
                GetEnvironmentVariableA(MNM_LSW_PE32_DRAW_BYPASS,draw_flag,sizeof draw_flag)==1 &&
                draw_flag[0]=='1' &&
                GetEnvironmentVariableA(MNM_LSW_PE32_PRODUCER_BYPASS,prod_flag,sizeof prod_flag)==1 &&
                prod_flag[0]=='1') {
                live_scene_producer_bypass_enabled=1;
            }
        }
        if (live_scene_terrain_only) {
            char creature_mode[7];
            const u32 size=GetEnvironmentVariableA(MNM_LSW_CREATURE_BATCH,creature_mode,sizeof creature_mode);
            live_scene_creatures=(size==1 && creature_mode[0]=='1') ||
                (size==6 && same((const u8*)creature_mode,(const u8*)"shadow",6));
        }
        live_scene_enabled=GetEnvironmentVariableA(MNM_LSW_ENABLE,live_flag,sizeof live_flag)
            && (live_scene_terrain_only || live_scene_install(0));
        if (live_scene_enabled && live_scene_creatures && !live_scene_install(1))
            live_scene_creatures=0;
        if (live_scene_enabled) {
            const u32 light_size=GetEnvironmentVariableA("MNM_PUBLISHED_LIGHT_CHANNEL",path,sizeof path);
            if (light_size && light_size<sizeof path && open_published_light(path))
                open_light_publication_shadow();
        }
        const u32 source_size=GetEnvironmentVariableA(MNM_TS_WIRE,path,sizeof(path));
        if (source_size && source_size<sizeof(path)) world_open_sources(path);
        if (world_asset_mode) {
            if (world_asset_plan) {
                const u32 size=GetEnvironmentVariableA("MNM_NATIVE_TERRAIN_PLAN_CHANNEL",path,sizeof(path));
                if (size && size<sizeof(path)) world_open_plan(path);
            }
            const u32 queue_size=GetEnvironmentVariableA(MNM_WQ_WIRE,path,sizeof(path));
            if (queue_size && queue_size<sizeof(path) && world_open_queue(path) &&
                (!world_shadow_enabled() || world_shadow_can_assemble() || !queue_read(MNM_WQ_READY)))
                world_close_queue();
            const u32 profile_size=GetEnvironmentVariableA(MNM_WQA_PROFILE_WIRE,path,sizeof(path));
            if (profile_size && profile_size<sizeof(path)) queue_profile_open(path);
            if (!world_install(0)) {
                queue_profile_close();
                world_close_queue();
                if (!world_install(0)) world_close_plan();
            }
            const u32 light_size=GetEnvironmentVariableA("MNM_PUBLISHED_LIGHT_CHANNEL",path,sizeof(path));
            if (!published_light && light_size && light_size<sizeof(path) && open_published_light(path))
                open_light_publication_shadow();
            return 1;
        }
        const u32 plan_size=GetEnvironmentVariableA("MNM_NATIVE_TERRAIN_PLAN_CHANNEL",path,sizeof(path));
        if (!plan_size || plan_size>=sizeof(path) || !world_open_plan(path)) {
            if (live_scene_enabled && !world_install(0)) live_scene_enabled=0;
            return 1;
        }
        char mode[2];
        if (GetEnvironmentVariableA("MNM_TERRAIN_PLAN_REFERENCE",mode,sizeof(mode))!=1 ||
            (mode[0]!='1' && mode[0]!='2')) {
            world_close_plan();
            return 1;
        }
        world_plan_map_mode=mode[0]-'0';
        const int automatic=GetEnvironmentVariableA("MNM_TERRAIN_PLAN_AUTOMATIC",mode,sizeof(mode))==1 && mode[0]=='1';
        if (automatic && world_draws_assembled) {
            const u32 queue_size=GetEnvironmentVariableA(MNM_WQ_WIRE,path,sizeof(path));
            if (queue_size && queue_size<sizeof(path) && world_open_queue(path) &&
                (!world_shadow_can_assemble() || !queue_read(MNM_WQ_READY)))
                world_close_queue();
        }
        if (automatic && queue_channel && word(queue_channel+MNM_WQ_MODE)==MNM_WQA_AUTO_ASSEMBLE) {
            char early[2]={0};
            const u32 length=GetEnvironmentVariableA(MNM_WAE_WIRE,
                                                      world_early_path,sizeof world_early_path);
            if (GetEnvironmentVariableA(MNM_WAE_SETTING,early,sizeof early)==1 && early[0]=='4') {
                world_early_mode=MNM_WAE_CONTINUOUS;
            } else if (length && length<sizeof world_early_path && early[0]>='1' && early[0]<='3') {
                world_early_mode=early[0]-'0';
            }
            if (world_early_mode && length && length<sizeof world_early_path) {
                char visibility[2];
                world_early_visibility_fixture=
                    GetEnvironmentVariableA("MNM_TERRAIN_APPEND_VISIBILITY_FIXTURE",
                                            visibility,sizeof visibility)==1 && visibility[0]=='1';
                char selected[10];
                const u32 digits=GetEnvironmentVariableA("MNM_TERRAIN_APPEND_TICK",selected,sizeof selected);
                if (digits>=sizeof selected) return 0;
                for (u32 i=0;i<digits;++i) {
                    if (selected[i]<'0' || selected[i]>'9') return 0;
                    world_early_tick=10*world_early_tick+(u32)(selected[i]-'0');
                }
            }
        }
        if (automatic && world_draws_assembled) {
            const u32 profile_size=GetEnvironmentVariableA(MNM_WQA_PROFILE_WIRE,path,sizeof(path));
            if (profile_size && profile_size<sizeof(path)) queue_profile_open(path);
        }
        int installed=(!automatic || world_draws) && world_install(0);
        if (!installed && (queue_channel || queue_profile)) {
            queue_profile_close();
            world_close_queue();
            world_early_mode=0;
            installed=world_install(0);
        }
        if (installed) {
            world_automatic=automatic;
            char wait[10];
            world_plan_wait_at_insertion=automatic &&
                GetEnvironmentVariableA("MNM_NATIVE_TERRAIN_PLAN_WAIT",wait,sizeof wait)==9 &&
                same((const u8*)wait,(const u8*)"insertion",9);
            const u32 light_size=GetEnvironmentVariableA("MNM_PUBLISHED_LIGHT_CHANNEL",path,sizeof(path));
            if (!published_light && light_size && light_size<sizeof(path) && open_published_light(path))
                open_light_publication_shadow();
        } else world_close_plan();
        return 1;
    }
    const u32 size=GetEnvironmentVariableA("MNM_LIVE_TERRAIN_JOURNAL",path,sizeof(path));
    if (!size) return 1;
    if (size>=sizeof(path) || GetModuleHandleA(0)!=(void*)0x400000) return 0;
    journal=CreateFileA(path,0x40000000,1,0,1,0x80,0);
    if (journal==(HANDLE)-1) {journal=0; return 0;}
    if (!install()) {CloseHandle(journal); journal=0; return 0;}
    const u32 plan_size=GetEnvironmentVariableA("MNM_NATIVE_TERRAIN_PLAN_CHANNEL",path,sizeof(path));
    if (plan_size && (plan_size>=sizeof(path) || !world_open_plan(path))) return 0;
    const u32 source_size=GetEnvironmentVariableA(MNM_TS_WIRE,path,sizeof(path));
    if (world_plan && source_size && source_size<sizeof(path)) world_open_sources(path);
    const u32 redcap_size=GetEnvironmentVariableA("MNM_REDCAP_BODY_SHADOW_JOURNAL",path,sizeof(path));
    if (redcap_size) {
        body_shadow_families=body_family_mask("MNM_REDCAP_BODY_SHADOW_FAMILIES");
        if (redcap_size>=sizeof(path) || !body_shadow_families) return 0;
        redcap_trace=CreateFileA(path,0x40000000,1,0,1,0x80,0);
        if (redcap_trace==(HANDLE)-1) {redcap_trace=0; return 0;}
        if (!redcap_install()) {CloseHandle(redcap_trace); redcap_trace=0; return 0;}
    }
    const u32 queue_size=GetEnvironmentVariableA(MNM_WQ_WIRE,path,sizeof(path));
    if (queue_size && queue_size<sizeof(path)) world_open_queue(path);
    const u32 world_size=GetEnvironmentVariableA("MNM_LIVE_TERRAIN_WORLD_JOURNAL",path,sizeof(path));
    if (redcap_trace && !world_size) return 0;
    if ((world_size || world_plan) && (world_size>=sizeof(path) || !world_install(world_size?path:0))) return 0;
    return 1;
}
