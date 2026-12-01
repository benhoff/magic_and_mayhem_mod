/* Included by the fixed-build terrain bridge after the owned-plane helpers. */
#include "../../protocols/include/mnm/minimap_visibility_v4.h"
#include "../terrain-handoff/published_light_source.h"
#include "minimap_composition.h"

API HANDLE WIN CreateFileMappingA(HANDLE,void*,u32,u32,u32,const char*);
API void* WIN MapViewOfFile(HANDLE,u32,u32,u32,u32);
API int WIN UnmapViewOfFile(const void*);
API u32 WIN GetFileSize(HANDLE,u32*);
API int WIN QueryPerformanceCounter(void*);
API int WIN QueryPerformanceFrequency(void*);
API u32 WIN GetTickCount(void);
API void WIN Sleep(u32);

#include "minimap_reply_wake.h"

extern void mnm_map_composition_compare_end(void);
uintptr_t mnm_map_composition_compare_resume=0x555d1a;
static const u8 map_composition_compare_bytes[]={0x39,0xae,0xe6,0x61,0,0};

extern void mnm_map_background_enter(void);
u32 mnm_map_background_epoch;
uintptr_t mnm_map_background_resume=0x554e06;
static u32* map_channel;
static int map_compare, map_compose_compare, map_timing, map_disabled, map_composition, map_composition_timing;
static u32 map_sequence, map_background_id, map_seen_epoch, map_seen_base, map_seen_stride, map_seen_height;
static u32 map_hidden;
static int map_shared_light;
static MnmPublishedLightAcquire map_acquire_light;
static MnmPublishedLightUsed map_light_used;
static MnmPublishedLightSource map_light;
static int map_fog_enabled;
static i32 map_fog_concealed;
static unsigned long long map_frequency, map_copy_start, map_copy_end;
typedef i32 (WIN *MapStoreWireWords)(void*,const u32*,u32);
static MapStoreWireWords map_store_wire;
static struct MnmCpuWordStore* map_stores;
static struct MnmCpuWordStore* map_reference;

enum { MAP_HOST_ROWS=8192, MAP_HOST_FIELDS=16 };
static u32 map_rows[MAP_HOST_ROWS][MAP_HOST_FIELDS];
static u32 map_row_count,map_dropped;
typedef i32 (WIN *MapSnapshot)(void*,const u32*,u16*,u32);
static MapSnapshot map_snapshot;
static u16* map_snapshot_words;
static u32 map_snapshot_bytes;
static u16* map_compare_base;
static u32 map_compare_count, map_compare_written;
static u32* map_compare_row;
static struct MnmCpuWordStore map_compare_writes[MNM_MAP_MAX_CELLS];

static void map_compare_write(u32 offset,u16 value){
 if(map_compare_written<MNM_MAP_MAX_CELLS)
  map_compare_writes[map_compare_written]=(struct MnmCpuWordStore){offset,value};
 if(map_compare_written<=MNM_MAP_MAX_CELLS)++map_compare_written;
}

static void map_compare_store(u16* target,u16 value){
 if(map_compare_base)map_compare_write((u32)target-(u32)map_compare_base,value);
 cpu_history_store16(target,value);
}

static u32 map_compare_difference(u32 status,u32 index,u32 offset,u32 expected,u32 actual){
 static int saved;
 if(!saved && status!=5 && map_compare_written<=MNM_MAP_MAX_CELLS){
  saved=1;
  /* Preserve at most the first failing update. The slot cannot be reused
   * until the outer caller passes this boundary. */
  HANDLE file=CreateFileA("minimap-host-difference.bin",0x40000000,0,0,1,0x80,0);
  if(file!=(HANDLE)-1){
   const u32 header[]={0x4d4d4e4d,0x3130444du,MNM_MAP_VISIBILITY_BYTES,map_compare_written,
      status,index,offset,expected,actual};
   u32 done;
   if(WriteFile(file,header,sizeof(header),&done,0) && done==sizeof(header) &&
      WriteFile(file,map_channel,MNM_MAP_VISIBILITY_BYTES,&done,0) && done==MNM_MAP_VISIBILITY_BYTES)
    WriteFile(file,map_compare_writes,map_compare_written*sizeof(*map_compare_writes),&done,0);
   CloseHandle(file);
  }
 }
 if(map_compare_row){
  map_compare_row[8]=map_compare_count;map_compare_row[9]=map_compare_written;
  map_compare_row[10]=index;map_compare_row[11]=offset;
  map_compare_row[12]=expected;map_compare_row[13]=actual;
 }
 return status;
}

/* Verify the locked UI surface just after the selected writes. The original
 * caller may draw other UI before unlocking the same surface. */
static u32 map_compare_surface(void){
 u32 d[6];
 if(owned_plane(map_compare_base,d,sizeof(d)) || d[0]!=1 || !d[1] || !d[2] ||
    d[1]>d[3] || d[3]>2048 || d[2]>2048)return 5;
 const u32 bytes=d[1]*d[2]*2;
 if(bytes>map_snapshot_bytes){
  HANDLE heap=GetProcessHeap();
  if(map_snapshot_words)HeapFree(heap,0,map_snapshot_words);
  map_snapshot_words=HeapAlloc(heap,0,bytes);
  map_snapshot_bytes=map_snapshot_words?bytes:0;
 }
 const u32 layout[]={(u32)map_compare_base,d[1],d[2],d[3]*2};
 if(!map_snapshot_words || map_snapshot((void*)word(0x6a49e4),layout,map_snapshot_words,bytes))return 5;
 const u32* reply=map_channel+MNM_MAP_REPLY/4;
 for(u32 i=0;i<map_compare_count;++i){
  const u32 offset=reply[2*i], index=offset/2;
  const u32 y=index/d[3], x=index%d[3];
  if((offset&1) || x>=d[1] || y>=d[2])return map_compare_difference(5,i,offset,0,0);
  const u32 value=map_snapshot_words[y*d[1]+x];
  if(value!=reply[2*i+1])return map_compare_difference(2,i,offset,reply[2*i+1],value);
 }
 if(map_compare_written!=map_compare_count)return map_compare_difference(7,0,0,0,0);
 for(u32 i=0;i<map_compare_count;++i)
  if(reply[2*i]!=map_compare_writes[i].offset)return map_compare_difference(8,i,reply[2*i],reply[2*i],map_compare_writes[i].offset);
 return 6;
}

void mnm_map_composition_compared(void){
 if(map_compare_base){
  const u32 error=GetLastError(), result=map_compare_surface();
  if(map_compare_row)map_compare_row[6]=result;
  map_compare_base=0;map_compare_row=0;
  SetLastError(error);
 }
}

static unsigned long long map_clock(void){
 unsigned long long ticks=0;
 QueryPerformanceCounter(&ticks);
 return ticks;
}
static void map_pair(u32* row,unsigned long long value){
 row[0]=(u32)value;row[1]=(u32)(value>>32);
}
static int minimap_host_open(void){
 char path[1024],flag[8];
 const u32 n=GetEnvironmentVariableA("MNM_MINIMAP_HOST_CHANNEL",path,sizeof(path));
 if(!n)return 1;
 if(n>=sizeof(path) || !store_words || compare_stores)return 0;
 const u32 compare=GetEnvironmentVariableA("MNM_MINIMAP_HOST_CHECK",flag,sizeof(flag));
 if(compare && (compare!=1 || (flag[0]!='1' && flag[0]!='2')))return 0;
 map_compare=compare && flag[0]=='1';
 map_compose_compare=compare && flag[0]=='2';
 const u32 timing=GetEnvironmentVariableA("MNM_MINIMAP_HOST_TIMING",flag,sizeof(flag));
 if(timing && (timing!=1 || (flag[0]!='1' && flag[0]!='2') || compare))return 0;
 map_timing=timing && flag[0]=='1';
 map_composition_timing=timing && flag[0]=='2';
 HANDLE file=CreateFileA(path,0xc0000000,3,0,3,0x80,0);
 if(file==(HANDLE)-1)return 0;
 const u32 bytes=GetFileSize(file,0);
 map_shared_light=bytes==MNM_MAP_LIGHT_BYTES;
 map_composition=map_shared_light || bytes==MNM_MAP_VISIBILITY_BYTES;
 HANDLE mapping=(bytes==MNM_MAP_WIRE_BYTES || map_composition)?CreateFileMappingA(file,0,4,0,bytes,0):0;
 CloseHandle(file);
 if(!mapping)return 0;
 map_channel=MapViewOfFile(mapping,2,0,0,bytes);
 CloseHandle(mapping);
 if(!map_channel || map_channel[0]!=0x4d4d4e4du ||
    map_channel[1]!=(map_shared_light?0x35305041u:map_composition?0x34305041u:0x31305041u) ||
    map_channel[MNM_MAP_VERSION]!=(map_shared_light?MNM_MAP_LIGHT_VERSION:
        map_composition?MNM_MAP_VISIBILITY_VERSION:MNM_MAP_WIRE_VERSION) ||
    map_channel[MNM_MAP_SIZE]!=bytes || (map_composition && (map_compare || map_timing)) ||
    (!map_composition && (map_compose_compare || map_composition_timing)) ||
    __atomic_load_n(map_channel+MNM_MAP_READY,__ATOMIC_ACQUIRE)!=1 ||
    map_channel[MNM_MAP_REQUEST] || map_channel[MNM_MAP_RESPONSE] ||
    !QueryPerformanceFrequency(&map_frequency) || !map_frequency)return 0;
 const u32 capacity=MNM_MAP_MAX_CELLS*sizeof(*map_stores);
 map_store_wire=(MapStoreWireWords)GetProcAddress(GetModuleHandleA("MnmDraw.dll"),"NativeDrawCpuStoreWireWordsV1");
 if(!map_store_wire)map_stores=HeapAlloc(GetProcessHeap(),0,capacity);
 if(map_compare)map_reference=HeapAlloc(GetProcessHeap(),0,capacity);
 if(map_compose_compare)
  map_snapshot=(MapSnapshot)GetProcAddress(GetModuleHandleA("MnmDraw.dll"),"NativeDrawCpuLeaseSnapshotV1");
 if((!map_store_wire && !map_stores) || (map_compare && !map_reference) ||
    (map_compose_compare && !map_snapshot))return 0;
 minimap_wake_open(path,n,sizeof(path));
 return 1;
}
static int minimap_acquire_light(u32 width,u32 height){
 if(!map_shared_light)return 0;
 if(!map_acquire_light){
  HANDLE observer=GetModuleHandleA("MnmTerrainHandoff.dll");
  if(!observer)return 0;
  map_acquire_light=(MnmPublishedLightAcquire)GetProcAddress(observer,"MnmPublishedLightAcquireV1");
  map_light_used=(MnmPublishedLightUsed)GetProcAddress(observer,"MnmPublishedLightUsedV1");
 }
 return map_acquire_light && map_acquire_light(width,height,&map_light);
}
static void minimap_host_close(void){
 if(!map_channel)return;
 minimap_wake_close();
 HANDLE file=CreateFileA("minimap-host-profile.bin",0x40000000,0,0,2,0x80,0);
 if(file!=(HANDLE)-1){
  u32 header[8]={0x4d4d4e4d,0x31304d48,MAP_HOST_FIELDS,map_row_count,map_dropped,
                 map_compare?1:map_timing?2:map_composition_timing?3:map_compose_compare?4:0,0,0},done;
  map_pair(header+6,map_frequency);
  if(WriteFile(file,header,sizeof(header),&done,0) && done==sizeof(header))
   WriteFile(file,map_rows,map_row_count*sizeof(map_rows[0]),&done,0);
  CloseHandle(file);
 }
 UnmapViewOfFile(map_channel);map_channel=0;
 if(map_stores)HeapFree(GetProcessHeap(),0,map_stores);
 if(map_reference)HeapFree(GetProcessHeap(),0,map_reference);
 if(map_snapshot_words)HeapFree(GetProcessHeap(),0,map_snapshot_words);
}
static void minimap_host_profile(const struct MnmMinimapTerrain* t,u32 upload,u32 result,u32 raster_ns,
 unsigned long long prepare,unsigned long long handoff,unsigned long long commit){
 if(map_row_count==MAP_HOST_ROWS){++map_dropped;return;}
 u32* row=map_rows[map_row_count++];
 row[0]=word(0x6c4830);row[1]=t->orientation;row[2]=map_background_id;row[3]=map_hidden;
 row[4]=t->width*t->height;row[5]=upload;row[6]=result;row[7]=raster_ns;
 map_pair(row+8,map_copy_end-map_copy_start);
 map_pair(row+10,prepare);map_pair(row+12,handoff);map_pair(row+14,commit);
}
static int minimap_host_write(const struct MnmPixelPlane* p,const struct MnmPixelPlane* history,
 const struct MnmMinimapTerrain* t){
 if(!map_copy_end || map_disabled || map_sequence==0xffffffffu)return 0;
 const u32 error=GetLastError(),count=t->width*t->height;
 u32* channel=map_channel;
 const u32 creatures=map_request_object?
  (channel+MNM_MAP_COMPOSITION_OFFSET/4)[MNM_MAP_MARKER_COUNTS]>>16:0;
 const u32 epoch=__atomic_load_n(&mnm_map_background_epoch,__ATOMIC_RELAXED);
 const u32 base=(u32)history->pixels;
 const int new_history=!map_background_id || epoch!=map_seen_epoch || base!=map_seen_base ||
  history->stride!=map_seen_stride || history->height!=map_seen_height;
 const u32 history_words=history->stride*history->height;
 u32 upload=0,result=0,raster_ns=0,replies=0;
 unsigned long long published=0,received=0,checked=0;
 const unsigned long long preparing=map_clock();
 if(new_history){
  ++map_background_id;
  map_seen_epoch=epoch;map_seen_base=base;
  map_seen_stride=history->stride;map_seen_height=history->height;
 }
 /* A background is a prepared source plane, built by the original minimap
  * resource loader on 0x554e00. The output of this splice never seeds it. */
 static u32 uploaded;
 if((map_composition?map_fog_enabled:map_hidden!=0) && uploaded!=map_background_id){
  if(history_words>MNM_MAP_MAX_HISTORY_WORDS || history->height>256 ||
     !span(base,history_words*2,0))goto done;
  u16* out=(u16*)((u8*)channel+MNM_MAP_HISTORY);
  for(u32 i=0;i<history_words;++i)out[i]=history->pixels[i];
  upload=history_words;
 }
 channel[MNM_MAP_GRID_WIDTH]=t->width;channel[MNM_MAP_GRID_HEIGHT]=t->height;
 channel[MNM_MAP_CENTER_X]=t->center_x;channel[MNM_MAP_CENTER_Y]=t->center_y;
 channel[MNM_MAP_ORIENTATION]=t->orientation;
 channel[MNM_MAP_ROOT_X]=(u32)t->root_x;channel[MNM_MAP_ROOT_Y]=(u32)t->root_y;
 channel[MNM_MAP_DEST_STRIDE]=p->stride;channel[MNM_MAP_DEST_HEIGHT]=p->height;
 channel[MNM_MAP_FORMAT]=p->format;
 channel[MNM_MAP_BACKGROUND_ID]=map_background_id;
 channel[MNM_MAP_BACKGROUND_STRIDE]=history->stride;
 channel[MNM_MAP_BACKGROUND_HEIGHT]=history->height;
 channel[MNM_MAP_BACKGROUND_WORDS]=upload;
 if(map_composition){
  channel[MNM_MAP_COMPOSITION]=map_request_object!=0;
  channel[MNM_MAP_FOG_ENABLED]=map_fog_enabled;
  channel[MNM_MAP_CONCEALED_SAMPLE]=(u32)map_fog_concealed;
 }
 if(map_shared_light){
  channel[MNM_MAP_LIGHT_SERIAL]=map_light.serial;
  channel[MNM_MAP_LIGHT_GENERATION]=map_light.generation;
  channel[MNM_MAP_LIGHT_TICK]=map_light.tick;
  channel[MNM_MAP_LIGHT_LAYERS]=map_light.layers;
 }
 const u32 deadline=GetTickCount();
 published=map_clock();
 const u32 sequence=++map_sequence;
 __atomic_store_n(channel+MNM_MAP_REQUEST,sequence,__ATOMIC_RELEASE);
 if(!minimap_wait_for_reply(channel+MNM_MAP_RESPONSE,sequence,deadline)){map_disabled=1;goto done;}
 received=map_clock();
 replies=map_request_object?map_request_writes:count;
 if(channel[MNM_MAP_RESULT]!=MNM_MAP_REPLY_OK)goto done;
 if(map_composition){
  const u32 visible=channel[MNM_MAP_VISIBLE_CREATURES], hidden=channel[MNM_MAP_HIDDEN_CELLS];
  if(visible>creatures || hidden>count || (!map_fog_enabled && hidden))goto done;
  replies+=13*visible;
  map_hidden=hidden;
 }
 if(replies>MNM_MAP_MAX_CELLS || channel[MNM_MAP_REPLY_COUNT]!=replies)goto done;
 raster_ns=channel[MNM_MAP_RASTER_NS];
 const u32* reply=channel+MNM_MAP_REPLY/4;
 if(!map_store_wire)for(u32 i=0;i<replies;++i){
  const u32 value=reply[2*i+1];
  if(value>65535)goto done;
  map_stores[i]=(struct MnmCpuWordStore){reply[2*i],(u16)value};
 }
 if(map_compare){
  if(!mnm_minimap_terrain_plan(p,history,t,map_reference,count))goto done;
  for(u32 i=0;i<count;++i)
   if(reply[2*i]!=map_reference[i].offset || reply[2*i+1]!=map_reference[i].value){
    result=2;goto done;
   }
 }
 if(map_compose_compare){
  if(upload)uploaded=map_background_id;
  if(map_request_object && !map_compare_base){
   map_compare_base=p->pixels;
   map_compare_written=0;map_compare_count=replies;
   map_compare_row=map_row_count<MAP_HOST_ROWS?map_rows[map_row_count]:0;
   /* In this diagnostic, record a signature for the whole prepared mask.
    * Counts alone cannot tell when visibility moves between cells. */
   raster_ns=channel[MNM_MAP_VISIBILITY_HASH];
   result=5;
  }else if(map_admission<0)result=(u32)(16-map_admission);
  goto done;
 }
 checked=map_clock();
 if(map_store_wire?map_store_wire(p->pixels,reply,replies):store_words(p->pixels,map_stores,replies))goto done;
 if(upload)uploaded=map_background_id;
 if(map_light.serial && map_light_used){
  const u32 reference_bytes=MNM_MAP_LIGHT_BYTES-MNM_MAP_VISIBILITY_BYTES;
  map_light_used(MNM_PL_MINIMAP,map_light.serial,count/2>reference_bytes?count/2-reference_bytes:0);
 }
 map_composed_object=map_request_object;
 /* A composed arm that falls back to terrain keeps the proof of the whole
  * request's admission refusal in its profile, separately from failure. */
 result=map_composed_object?4:map_admission<0?(u32)(16-map_admission):1;
done:
 minimap_host_profile(t,upload,result,raster_ns,published?published-preparing:0,
  received?received-published:0,map_compose_compare && result==5?replies:
  checked?map_clock()-checked:0);
 SetLastError(error);
 return !map_compose_compare && (result==1 || result==4 || result>=17);
}
