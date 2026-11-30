/* Included by the terrain owner, after grid/lifecycle admission helpers. */
#include "published_light_source.h"
#include "light_publication_shadow.h"

#define WORLD_PUBLISHED_LIGHT 0x6c5c5cu
static u32* published_light;

static int open_published_light(const char* path) {
    HANDLE file=CreateFileA(path,0xc0000000,3,0,3,0x80,0);
    if (file==(HANDLE)-1) return 0;
    HANDLE mapping=GetFileSize(file,0)==MNM_PL_BYTES?
        CreateFileMappingA(file,0,4,0,MNM_PL_BYTES,0):0;
    CloseHandle(file);
    if (!mapping) return 0;
    published_light=MapViewOfFile(mapping,2,0,0,MNM_PL_BYTES);
    CloseHandle(mapping);
    if (!published_light) return 0;
    if (!same((const u8*)published_light,(const u8*)MNM_PL_MAGIC,8) ||
        published_light[MNM_PL_SIZE]!=MNM_PL_BYTES || published_light[MNM_PL_SERIAL]) {
        UnmapViewOfFile(published_light);
        published_light=0;
        return 0;
    }
    return 1;
}

static int same_light(const u8* current,const u8* committed,u32 bytes) {
    while (bytes>=4) {
        u32 a,b;
        __builtin_memcpy(&a,current,4);
        __builtin_memcpy(&b,committed,4);
        if (a!=b) return 0;
        current+=4;
        committed+=4;
        bytes-=4;
    }
    return same(current,committed,bytes);
}

static u32 publish_light(const Grid* g,u32 tick,const u8* original) {
    if (!published_light) return 0;
    const u32 bytes=g->plane*((g->layers+1)/2);
    u8* samples=(u8*)published_light+MNM_PL_HEADER;
    u32 serial=published_light[MNM_PL_SERIAL];
    if (serial && published_light[MNM_PL_GENERATION]==generation &&
        published_light[MNM_PL_TICK]==tick) {
        if (published_light[MNM_PL_WIDTH]!=g->width || published_light[MNM_PL_HEIGHT]!=g->height ||
            published_light[MNM_PL_LAYERS]!=g->layers || !same_light(original,samples,bytes))
            return 0;
        return serial;
    }
    if (serial>=0xfffffffeu) return 0;
    __atomic_store_n(published_light+MNM_PL_SERIAL,serial+1,__ATOMIC_SEQ_CST);
    published_light[MNM_PL_GENERATION]=generation;
    published_light[MNM_PL_TICK]=tick;
    published_light[MNM_PL_WIDTH]=g->width;
    published_light[MNM_PL_HEIGHT]=g->height;
    published_light[MNM_PL_LAYERS]=g->layers;
    published_light[MNM_PL_CONSUMERS]=0;
    ++published_light[MNM_PL_PUBLICATIONS];
    copy(samples,original,bytes);
    __atomic_store_n(published_light+MNM_PL_SERIAL,serial+2,__ATOMIC_RELEASE);
    return serial+2;
}

__declspec(dllexport) int MnmPublishedLightAcquireV1(u32 width,u32 height,MnmPublishedLightSource* source) {
    if (!published_light || !active || edit_depth || GetCurrentThreadId()!=owner || !admit()) return 0;
    Grid g;
    if (!grid(&g) || g.cells!=owned_cells || g.width!=width || g.height!=height) return 0;
    const u32 tick=word((const void*)TICK), original=word((const void*)WORLD_PUBLISHED_LIGHT);
    if (!readable(original,g.plane*((g.layers+1)/2))) return 0;
    const u32 serial=publish_light(&g,tick,(const u8*)original);
    observe_light_publication(&g,tick,serial,(const u8*)original,MNM_PL_MINIMAP);
    if (!serial) return 0;
    *source=(MnmPublishedLightSource){serial,generation,tick,g.layers,(const u8*)original};
    return 1;
}

__declspec(dllexport) void MnmPublishedLightUsedV1(u32 consumer,u32 serial,u32 bytes_saved) {
    if (!published_light || GetCurrentThreadId()!=owner || !serial ||
        published_light[MNM_PL_SERIAL]!=serial || published_light[MNM_PL_GENERATION]!=generation ||
        published_light[MNM_PL_TICK]!=word((const void*)TICK)) return;
    const u32 seen=published_light[MNM_PL_CONSUMERS];
    if (consumer==MNM_PL_WORLD) {
        ++published_light[MNM_PL_WORLD_USES];
        published_light[MNM_PL_WORLD_BYTES_SAVED]+=bytes_saved;
    } else if (consumer==MNM_PL_MINIMAP) {
        ++published_light[MNM_PL_MINIMAP_USES];
        published_light[MNM_PL_MINIMAP_BYTES_SAVED]+=bytes_saved;
    } else return;
    if (!(seen&consumer) && seen) ++published_light[MNM_PL_SHARED_USES];
    published_light[MNM_PL_CONSUMERS]=seen|consumer;
}
