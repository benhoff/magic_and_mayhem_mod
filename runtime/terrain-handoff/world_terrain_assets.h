/* View zero keeps its original appender, sort, visibility and picking. The
 * source lookup is used only on live kind-33 body raster calls. */
#include "../../protocols/include/mnm/world_terrain_assets_v1.h"

static int world_asset_mode;
static struct {
    Grid grid;
    u32 queue, base, count, frame_count, sprite_table, sprite_base;
    u32 start, extent, misses, catalog_end;
    int writing, settings_changed;
} world_assets;
static u32 world_asset_misses[MNM_TA_MAX_MISSES];
static u32 world_asset_miss_slots[MNM_TA_MAX_MISSES*2];

static u32 assets_load(u32 offset) {
    return __atomic_load_n((u32*)(world_sources+offset),__ATOMIC_ACQUIRE);
}

static void assets_store(u32 offset,u32 value) {
    __atomic_store_n((u32*)(world_sources+offset),value,__ATOMIC_RELEASE);
}

static void world_source_settings(void) {
    u8* settings=world_sources+MNM_TS_SETTINGS;
    put(settings,word((void*)0x6de6e5));
    put(settings+4,word((void*)0x6e1f88)!=0);
    copy(settings+8,(const u8*)0x5f18d0,24);
    copy(settings+32,(const u8*)0x5f18f8,24);
    copy(world_sources+MNM_TS_BLUE_RED_GREEN,(const u8*)0x5e15d8,16);
    copy(world_sources+MNM_TS_BLUE_BLUE,(const u8*)0x5e15e8,8);
    put(world_sources+MNM_TS_BLUE_TAG,MNM_TS_BLUE_MAGIC);
}

static void world_assets_finish(void) {
    if (!world_assets.writing) return;
    world_assets.writing=0;
    const u32 label=word(world_sources+MNM_TA_LABEL_SIZE);
    if (!world_assets.misses && !world_assets.settings_changed &&
        assets_load(MNM_TA_GENERATION)==word(world_sources+MNM_TA_REQUEST_GENERATION)) return;
    put(world_sources+MNM_TA_COUNT,world_assets.misses);
    put(world_sources+MNM_TA_REQUESTS,word(world_sources+MNM_TA_REQUESTS)+1);
    const u32 bytes=MNM_TS_SETTINGS_BYTES+24+12+label+world_assets.misses*8;
    put(world_sources+MNM_TA_REQUEST_BYTES,word(world_sources+MNM_TA_REQUEST_BYTES)+bytes);
    assets_store(MNM_TA_STATE,MNM_TA_REQUEST);
}

static void world_assets_begin(const Grid* grid,u32 receiver,u32 queue,
                               u32 frame_count,u32 table,u32 images) {
    const u32 column=word((const void*)(receiver+0x39));
    const u32 row=word((const void*)(receiver+0x3d));
    const u32 raw_span=word((const void*)(receiver+0x59));
    const u32 raw_diagonal=word((const void*)(receiver+0x5d));
    if (!grid->width || !grid->height || column>=grid->width || row>=grid->height)
        return;
    const u32 max_extent=grid->width<grid->height?grid->width:grid->height;
    u32 diagonal=raw_diagonal;
    if (raw_span>max_extent) {
        if (diagonal>max_extent/2) diagonal=max_extent/2;
    } else if (diagonal>max_extent) {
        diagonal=max_extent;
    }
    const u32 start_x=(column+grid->width-diagonal%grid->width)%grid->width;
    const u32 start_y=(row+grid->height-diagonal%grid->height)%grid->height;
    world_assets.grid=*grid;
    world_assets.queue=queue;
    world_assets.frame_count=frame_count;
    world_assets.sprite_table=table;
    world_assets.sprite_base=images;
    world_assets.start=start_x|(start_y<<8);
    world_assets.extent=grid->width|(grid->height<<8)|(grid->layers<<16);
    world_assets.catalog_end=0;
    u32 region[7];
    if (VirtualQuery((void*)grid->catalog,region,sizeof region)==sizeof region &&
        region[4]==0x1000 && region[5] && !(region[5]&0x101) &&
        region[0]<=grid->catalog && region[3]<=0xffffffffu-region[0])
        world_assets.catalog_end=region[0]+region[3];
    if (!assets_load(MNM_TA_READY) || assets_load(MNM_TA_STATE)) return;
    const u8* label=(const u8*)MAP_LABEL;
    u32 length=0;
    while (length<MNM_TA_MAX_LABEL && label[length]) ++length;
    if (!length || length==MNM_TA_MAX_LABEL) return;
    world_assets.writing=1;
    world_assets.misses=0;
    put(world_sources+MNM_TA_REQUEST_GENERATION,generation);
    put(world_sources+MNM_TA_LABEL_SIZE,length);
    copy(world_sources+MNM_TA_LABEL,label,length);
    world_assets.settings_changed=!same(world_sources+MNM_TS_SETTINGS+8,(const u8*)0x5f18d0,24) ||
        !same(world_sources+MNM_TS_SETTINGS+32,(const u8*)0x5f18f8,24) ||
        !same(world_sources+MNM_TS_BLUE_RED_GREEN,(const u8*)0x5e15d8,16) ||
        !same(world_sources+MNM_TS_BLUE_BLUE,(const u8*)0x5e15e8,8) ||
        word(world_sources+MNM_TS_SETTINGS)!=word((const void*)0x6de6e5) ||
        word(world_sources+MNM_TS_SETTINGS+4)!=(word((const void*)0x6e1f88)!=0);
    world_source_settings();
}

static void world_asset_miss(u32 frame,u32 style) {
    if (!world_assets.writing || world_assets.misses==MNM_TA_MAX_MISSES) return;
    if (!world_assets.misses) zero((u8*)world_asset_miss_slots,sizeof world_asset_miss_slots);
    const u32 slots=MNM_TA_MAX_MISSES*2;
    const u32 key=(frame<<20)|((style&MNM_TS_BLUE_STYLE)>>12)|(style&0x7ffff);
    u32 slot=mnm_ta_bucket(frame,style)&(slots-1);
    for (;world_asset_miss_slots[slot];slot=(slot+1)&(slots-1)) {
        if (world_asset_misses[world_asset_miss_slots[slot]-1]==key) return;
    }
    const u32 index=world_assets.misses++;
    world_asset_misses[index]=key;
    world_asset_miss_slots[slot]=index+1;
    put(world_sources+MNM_TA_MISSES+index*8,frame);
    put(world_sources+MNM_TA_MISSES+index*8+4,style);
}

static int world_asset_row(u32 thread,u32 queue,u32 row,u32 sprite) {
    const u32 delta=row-world_assets.base;
    return thread==owner && queue==world_assets.queue && delta%MNM_WT_QUEUE_ROW==0 &&
        delta/MNM_WT_QUEUE_ROW<world_assets.count && word((const void*)(row+24))==33 &&
        word((const void*)(row+4))==sprite;
}

static u32 world_asset_handle(u32 row,u32 style,u32 sprite,u32* cell_index) {
    const u32 ordinal=style>>16 & 0x7fffu;
    if ((ordinal!=2 && ordinal!=3) || (short)style==-127) return 0;
    const u32 cell=word((const void*)(row+20)), offset=cell-world_assets.grid.cells;
    if (offset>=world_assets.grid.bytes || offset%MNM_TH_CELL) return 0;
    const u32 definition=half((const void*)cell);
    if (definition>=MNM_TH_MAX_DEFINITIONS) return 0;
    const u32 offset_art=definition*CATALOG_STRIDE+0x84;
    if (offset_art+3u>0xffffffffu-world_assets.grid.catalog) return 0;
    const u32 art=world_assets.grid.catalog+offset_art;
    if ((art>=world_assets.catalog_end || world_assets.catalog_end-art<4) && !readable(art,4)) return 0;
    u32 frame=word((const void*)art);
    if (!frame) return 0;
    if (frame>=world_assets.frame_count) frame=0;
    if (world_assets.sprite_base+word((const void*)(world_assets.sprite_table+frame*4))!=sprite) return 0;
    if (assets_load(MNM_TA_GENERATION)==generation) {
        u32 slot=mnm_ta_bucket(frame,style);
        for (u32 i=0;i<MNM_TA_PROBES;++i,slot=(slot+1)&(MNM_TA_SLOTS-1)) {
            const u32 at=assets_load(MNM_TA_INDEX+slot*4);
            if (at<MNM_TS_DATA || (at&3) || at>MNM_TS_BYTES-MNM_TS_ENTRY) break;
            if (word(world_sources+at+8)==frame && word(world_sources+at+12)==style) {
                *cell_index=offset/MNM_TH_CELL;
                return at;
            }
        }
    }
    world_asset_miss(frame,style);
    return 0;
}
