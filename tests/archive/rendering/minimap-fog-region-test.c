#include <assert.h>
#include <stdint.h>
#include <stdio.h>

typedef uint32_t u32;
static unsigned queries, guards;
static int readable = 4;

static int cpu_history_guard_span(const void* address, u32 extent){
    ++guards;
    assert(extent==1);
    return (uintptr_t)address==0x4000;
}

static u32 VirtualQuery(const void* address, u32* words, u32 extent){
    const u32 at=(u32)(uintptr_t)address;
    ++queries;
    assert(extent==7*sizeof(*words));
    words[0]=at&~0xfffu;
    words[3]=0x1000;
    words[4]=0x1000;
    words[5]=0;
    switch(words[0]){
    case 0x1000: words[5]=readable; break;
    case 0x2000: words[5]=2; break;
    case 0x3000: words[5]=0x104; break;
    case 0x5000: words[5]=4;words[4]=0x2000; break;
    case 0x6000: words[5]=4;words[0]+=0x800; break;
    case 0x7000: words[5]=4;words[3]=8; break;
    case 0x8000: words[5]=0x10; break;
    case 0xfffff000u: words[5]=4; break;
    }
    return extent;
}

#include "../runtime/canvas-writers/minimap_memory.h"

int main(void){
    struct MinimapRegion region={0};
    assert(!minimap_fog_readable(0,&region));
    assert(!minimap_fog_readable(UINT32_MAX,&region));
    assert(queries==0 && guards==0);
    for(u32 i=0;i<4096;++i)assert(minimap_fog_readable(0x1000+i,&region));
    assert(queries==1 && guards==1);
    assert(minimap_fog_readable(0x2000,&region));
    assert(minimap_fog_readable(0x2fff,&region));
    assert(queries==2 && guards==2);
    assert(!minimap_fog_readable(0x3000,&region));
    assert(minimap_fog_readable(0x4000,&region));
    assert(!minimap_fog_readable(0x4001,&region));
    assert(queries==4 && guards==5);
    assert(region.begin==0x2000 && region.end==0x3000);
    assert(!minimap_fog_readable(0x5000,&region));
    assert(!minimap_fog_readable(0x6000,&region));
    assert(!minimap_fog_readable(0x7008,&region));
    assert(!minimap_fog_readable(0x8000,&region));
    assert(!minimap_fog_readable(0xfffff000u,&region));
    assert(!minimap_query_region(0x2000,1,&region));
    /* A new source copy observes changed memory protection. */
    assert(minimap_fog_readable(0x1000,&region));
    readable=1;
    region=(struct MinimapRegion){0};
    assert(!minimap_fog_readable(0x1000,&region));
    puts("Fog memory controls passed. 4,096 adjacent cells use one VirtualQuery.");
    return 0;
}
