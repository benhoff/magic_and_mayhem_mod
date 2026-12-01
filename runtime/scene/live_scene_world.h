/* Generation and destination are borrowed from the resident producer. The
 * terrain owner writes the record; the native source queue reads before ACK. */
#include "../../protocols/include/mnm/live_scene_world_v1.h"

static u8* live_scene_channel;
static u32 live_scene_queue;

static void live_scene_open(char* name,u32 length,u32 capacity) {
    if (sizeof(MNM_LSW_SUFFIX)>capacity-length) return;
    copy(name+length,MNM_LSW_SUFFIX,sizeof(MNM_LSW_SUFFIX));
    HANDLE f=CreateFileA(name,0xc0000000,3,0,3,0x80,0);
    name[length]=0;
    if (f==(HANDLE)-1) return;
    u32 high=0;
    HANDLE map=GetFileSize(f,&high)==MNM_LSW_BYTES && !high
        ? CreateFileMappingA(f,0,4,0,0,0) : 0;
    CloseHandle(f);
    if (!map) return;
    u8* channel=MapViewOfFile(map,2|4,0,0,MNM_LSW_BYTES);
    CloseHandle(map);
    if (!channel) return;
    if (!continuous_equal(channel,(const u8*)MNM_LSW_MAGIC,8) ||
        get(channel+8)!=MNM_LSW_VERSION || get(channel+MNM_LSW_BUILD_AT)!=MNM_LSW_BUILD ||
        get(channel+MNM_LSW_SESSION)!=continuous_nonce_low ||
        get(channel+MNM_LSW_SESSION+4)!=continuous_nonce_high ||
        get(channel+MNM_LSW_SERIAL)!=0) {
        UnmapViewOfFile(channel);
        return;
    }
    live_scene_channel=channel;
}

__declspec(dllexport) u8* SceneLiveWorldTargetV1(u32 thread,u32 queue,u32* words,u32 size) {
    if (!live_scene_channel || stopped || raster_world_open || size!=16 ||
        thread!=GetCurrentThreadId() ||
        continuous_load(continuous_slot(),0)!=MNM_CONT_WRITING) return 0;
    struct Surface* target=bound();
    if (!target) return 0;
    live_scene_queue=queue;
    words[0]=continuous_generation_low;
    words[1]=continuous_generation_high;
    words[2]=target->width;
    words[3]=target->height;
    return live_scene_channel;
}

static void live_scene_enter(u32 queue) {
    if (!live_scene_queue) return;
    if (queue!=live_scene_queue) {
        u32* serial=(u32*)(live_scene_channel+MNM_LSW_SERIAL);
        const u32 prior=__atomic_load_n(serial,__ATOMIC_RELAXED);
        if (prior<0xfffffffeu) {
            __atomic_store_n(serial,prior+1,__ATOMIC_SEQ_CST);
            put(live_scene_channel+MNM_LSW_BYTES_AT,0);
            put(live_scene_channel+MNM_LSW_STATUS,MNM_LSW_QUEUE_MISMATCH);
            __atomic_store_n(serial,prior+2,__ATOMIC_RELEASE);
        }
    }
    live_scene_queue=0;
}
