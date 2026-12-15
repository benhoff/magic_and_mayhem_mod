/* Native minimap pixel passes; original clipping/projection/order/lifecycle. */
#include "../shadow/win32_min.h"
#include "producer_status.h"
#include "minimap_route.h"
API u32 WIN GetCurrentThreadId(void);
API void* WIN GetProcAddress(void*,const char*);
#define MNM_HISTORY_FAMILY 4
#include "history.h"
#include "minimap_memory.h"
extern void mnm_map_terrain_enter(void),mnm_map_cell_enter(void),mnm_map_creature_enter(void),
 mnm_map_camera0_enter(void),mnm_map_camera1_enter(void),mnm_map_camera2_enter(void),mnm_map_camera3_enter(void);
typedef i32 (WIN *Plane)(const void*,u32*,u32);
typedef i32 (WIN *StoreWords)(void*,const struct MnmCpuWordStore*,u32);
static Plane owned_plane;
static StoreWords store_words;
static volatile u32 owner;
static int installed;
static u32 word(u32 at){const u8* b=(const u8*)at;return b[0]|(u32)b[1]<<8|(u32)b[2]<<16|(u32)b[3]<<24;}
static int span(u32 at,u32 bytes,int write){
 if(!at || !bytes || at>0xffffffffu-bytes)return 0;
 if(cpu_history_guard_span((void*)at,bytes))return 1;const u32 end=at+bytes;
 while(at<end){
  struct MinimapRegion region;
  if(!minimap_query_region(at,write,&region))return 0;
  at=region.end;
 }
 return 1;
}
static int plane(u32 pixels,struct MnmPixelPlane* p,int write){
 u32 d[6];if(!owned_plane || owned_plane((void*)pixels,d,sizeof(d)) || d[0]!=1 || d[5]!=word(0x6e1f88) || d[3]>2048)return 0;
 /* Original minimap writes address physical row storage, including padding. */
 *p=(struct MnmPixelPlane){(u16*)pixels,d[3],d[2],d[3],word(0x6e1f88)};
 return mnm_pixel_plane(p) && span(pixels,p->stride*p->height*2,write);
}
/* Opt-in saved-battle comparison. Store one bounded row per terrain pass
 * on the admitted draw thread. */
#ifndef MNM_MINIMAP_WRITER_SELFTEST
enum { MAP_STORE_PROFILE_LIMIT=8192 };
static int compare_stores;
static u32 profile_count,profile_overflow;
static u32 profile_rows[MAP_STORE_PROFILE_LIMIT][4];
static u32 store_arm(u32 tick){
 return ((0x96u>>(tick&7)) ^ (((tick>>3)*0x9e3779b9u)>>31))&1;
}
static void store_observation(u32 tick,u32 arm,u32 outcome,u32 cells){
 if(profile_count==MAP_STORE_PROFILE_LIMIT){profile_overflow=1;return;}
 u32* row=profile_rows[profile_count++];row[0]=tick;row[1]=arm;row[2]=outcome;row[3]=cells;
}
static void finish_store_profile(void){
 if(!compare_stores)return;
 HANDLE file=CreateFileA("minimap-store-profile.bin",0x40000000,0,0,2,0x80,0);
 if(file==(HANDLE)-1)return;
 const u32 header[4]={0x4d4d4e4d,0x31305453,profile_count,profile_overflow};
 u32 done;
 if(WriteFile(file,header,sizeof(header),&done,0)&&done==sizeof(header))
  WriteFile(file,profile_rows,profile_count*sizeof(profile_rows[0]),&done,0);
 CloseHandle(file);
}
#endif
#ifndef MNM_MINIMAP_WRITER_SELFTEST
#include "minimap_host.h"
#endif
static void release(const struct MnmMinimapTerrain* t){
 const u32 error=GetLastError();
 if(t->cells
#ifndef MNM_MINIMAP_WRITER_SELFTEST
    && (!map_channel || t->cells!=(const u8*)map_channel+MNM_MAP_CELLS)
#endif
   )HeapFree(GetProcessHeap(),0,(void*)t->cells);
 SetLastError(error);
}
/* Return -1 for a provider or allocation refusal that permits scalar replay. */
static int try_terrain_batch(const struct MnmPixelPlane* p,const struct MnmPixelPlane* history,
 const struct MnmMinimapTerrain* t,u32 count){
 const u32 error=GetLastError();
 HANDLE heap=GetProcessHeap();
 struct MnmCpuWordStore* plan=HeapAlloc(heap,0,count*sizeof(*plan));
 int result=-1;
 if(plan){
  if(!mnm_minimap_terrain_plan(p,history,t,plan,count))result=0;
  else if(!store_words(p->pixels,plan,count)){
   result=1;
#ifndef MNM_MINIMAP_WRITER_SELFTEST
   if(map_compare_base==p->pixels)for(u32 i=0;i<count;++i)map_compare_write(plan[i].offset,plan[i].value);
#endif
  }
  HeapFree(heap,0,plan);
 }
 SetLastError(error);
 return result;
}
#ifndef MNM_MINIMAP_WRITER_SELFTEST
/* The slot can still be read by a timed-out worker. Resolve a separate
 * fallback copy before invoking the existing local writers. */
static int write_local_visibility(const struct MnmPixelPlane* p,const struct MnmPixelPlane* history,
 const struct MnmMinimapTerrain* input,u32 count){
 const u32 error=GetLastError();
 const u8* light=map_light.serial?map_light.original:0;
 const u32 planes=(map_light.layers+1)/2;
 if(map_light.serial && (!light || !planes || !span((u32)light,count*planes,0))){
  SetLastError(error);
  return 0;
 }
 u8* cells=HeapAlloc(GetProcessHeap(),0,count*3);
 if(!cells){SetLastError(error);return 0;}
 const u8* packed=input->cells+2*count;
 for(u32 i=0;i<count;++i){
  const u8* source=input->cells+(light?2:3)*i;
  u8 sample;
  if(light){
   const u32 plane=(packed[i/2]>>((i&1)*4))&15u;
   if(plane>=planes){HeapFree(GetProcessHeap(),0,cells);SetLastError(error);return 0;}
   sample=light[plane*count+i];
  }else sample=source[2];
  cells[3*i]=source[0];
  cells[3*i+1]=source[1];
  cells[3*i+2]=map_fog_enabled && (i32)(signed char)sample==map_fog_concealed;
 }
 const struct MnmMinimapTerrain local={input->width,input->height,input->center_x,input->center_y,
  input->orientation,input->root_x,input->root_y,cells};
 const int batch=try_terrain_batch(p,history,&local,count);
 const int result=batch<0?mnm_minimap_terrain_with_store(p,history,&local,mnm_map_store):batch;
 HeapFree(GetProcessHeap(),0,cells);
 SetLastError(error);
 return result;
}
#endif
static int terrain_writer(const struct MnmPixelPlane* p,const struct MnmPixelPlane* history,
 const struct MnmMinimapTerrain* t){
 const u32 count=t->width*t->height;
#ifndef MNM_MINIMAP_WRITER_SELFTEST
 const int pilot=map_channel && !map_disabled;
 const int local=pilot && map_timing && !store_arm(word(0x6c4830));
 if(pilot && !local && minimap_host_write(p,history,t))return 1;
 if(map_composition && t->cells==(const u8*)map_channel+MNM_MAP_CELLS)
  return write_local_visibility(p,history,t,count);
 if(compare_stores){
  const u32 tick=word(0x6c4830),arm=store_arm(tick);
  const int batch=arm?try_terrain_batch(p,history,t,count):-1;
  const int result=batch<0?mnm_minimap_terrain_with_store(p,history,t,mnm_map_store):batch;
  store_observation(tick,arm,result && (!arm || batch==1)?arm:2,count);
  return result;
 }
#endif
 const int batch=try_terrain_batch(p,history,t,count);
#ifndef MNM_MINIMAP_WRITER_SELFTEST
 if(local)minimap_host_profile(t,0,batch==1?3:0,0,0,0,0);
#endif
 return batch<0?mnm_minimap_terrain_with_store(p,history,t,mnm_map_store):batch;
}
static int resolve(u32* r,unsigned kind,struct MnmPixelPlane* p,struct MnmPixelPlane* history,struct MnmMinimapTerrain* t,
 struct MnmMinimapView* v,struct MnmMinimapCamera* c,u32* a){
 const u32 error=GetLastError();int ok=0;u32* stack=r+9;
 if(kind==MNM_MAP_TERRAIN && span((u32)stack,0x20,0))cpu_history_require((void*)stack[0x1c/4]);
 if(kind>=MNM_MAP_SITES || !span((u32)stack,0x40,0) || word(0x6e1f88)>1)goto done;
 const u32 object=kind==MNM_MAP_TERRAIN?r[1]:kind==MNM_MAP_CELL || kind==MNM_MAP_CREATURE?r[6]:r[1];
 if(!span(object,0x6210,0) || !plane(word(object+0xdf),p,1) || word(object+0xeb)!=p->stride)goto done;
 if(object<(u32)p->pixels+p->stride*p->height*2&&(u32)p->pixels<object+0x6210)goto done;
 const u32 thread=GetCurrentThreadId();if(!owner)__sync_bool_compare_and_swap(&owner,0,thread);if(owner!=thread)goto done;
 if(kind==MNM_MAP_TERRAIN){
  const u32 w=word(object+0x6199),h=word(object+0x619d),cells=word(object+0x29),first=word(object+0xe7);
  if(!w || w>256 || (w&1) || !h || h>256 || !span(cells,w*h*16,0) || first<(u32)p->pixels || ((first-(u32)p->pixels)&1) ||
   !plane(stack[0x1c/4],history,0) || history->stride!=stack[0x18/4])goto done;
  const u32 offset=(first-(u32)p->pixels)/2;if(offset>=p->stride*p->height)goto done;
  if(cells<(u32)p->pixels+p->stride*p->height*2&&(u32)p->pixels<cells+w*h*16)goto done;
  *t=(struct MnmMinimapTerrain){w,h,word(object+0x61a1),word(object+0x61a5),word(object+0xc5),(i32)(offset%p->stride),(i32)(offset/p->stride),0};
  u8* copy=0;
  int raw_visibility=0;
#ifndef MNM_MINIMAP_WRITER_SELFTEST
  const int pilot=map_channel && !map_disabled;
  u32 hidden_cells=0;
  if(pilot){
   raw_visibility=map_composition;
   map_copy_start=map_clock();
   if(!map_timing || store_arm(word(0x6c4830)))copy=(u8*)map_channel+MNM_MAP_CELLS;
  }
#endif
  if(!copy)copy=HeapAlloc(GetProcessHeap(),0,w*h*3);
  if(!copy)goto done;
  t->cells=copy;
  const int fog=word(0x5e1404)!=0;const i32 hidden=(i32)word(0x5e18f0);
  const u32 pixels=(u32)p->pixels, pixel_bytes=p->stride*p->height*2;
#ifndef MNM_MINIMAP_WRITER_SELFTEST
  map_light=(MnmPublishedLightSource){0};
  if(raw_visibility && fog && minimap_acquire_light(w,h)){
   const u32 origin=(u32)map_light.original, count=w*h;
   const u32 field_bytes=count*((map_light.layers+1)/2);
   if(origin<pixels+pixel_bytes && pixels<origin+field_bytes)map_light.serial=0;
   for(u32 i=0;map_light.serial && i<count;++i){
    const u32 entry=cells+i*16, offset=word(entry+8)-origin;
    if(offset>=field_bytes || offset%count!=i){map_light.serial=0;break;}
    copy[2*i]=*(const u8*)(entry+12);
    copy[2*i+1]=*(const u8*)(entry+13);
    const u8 plane=(u8)(offset/count);
    u8* packed=copy+2*count+i/2;
    if(i&1)*packed|=plane<<4;
    else *packed=plane;
   }
  }
  if(!map_light.serial)
#endif
  {
   struct MinimapRegion fog_region={0};
   for(u32 i=0;i<w*h;++i){
    copy[i*3]=*(const u8*)(cells+i*16+12);
    copy[i*3+1]=*(const u8*)(cells+i*16+13);
    copy[i*3+2]=0;
    if(fog){
     const u32 state=word(cells+i*16+8);
     if(state-pixels<pixel_bytes || !minimap_fog_readable(state,&fog_region))goto done;
     const u8 sample=*(const u8*)state;
     copy[i*3+2]=raw_visibility?sample:(i32)(signed char)sample==hidden;
#ifndef MNM_MINIMAP_WRITER_SELFTEST
     if(!raw_visibility)hidden_cells+=copy[i*3+2];
#endif
    }
   }
  }
#ifndef MNM_MINIMAP_WRITER_SELFTEST
  map_fog_enabled=fog;
  map_fog_concealed=hidden;
  map_request_object=0;
  map_admission=0;
  if(pilot && map_composition && (!map_composition_timing || store_arm(word(0x6c4830)))){
   map_admission=map_snapshot_overlays(map_channel+MNM_MAP_COMPOSITION_OFFSET/4,p,t,object,fog,map_light.serial?&map_light:0);
   if(map_admission>0)map_request_object=object;
  }
  if(pilot){map_hidden=hidden_cells;map_copy_end=map_clock();}
#endif
#ifndef MNM_MINIMAP_WRITER_SELFTEST
 }else if(kind>=MNM_MAP_CAMERA0 && object==map_composed_object){
  a[7]=1;
  ok=1;
  goto done;
#endif
 }else if(kind==MNM_MAP_CELL){
  const u32 index=r[5];if(index>=9 || (i32)r[7]<-512 || (i32)r[7]>1024 || (i32)r[0]<-2048 || (i32)r[0]>2048)goto done;
  a[0]=r[4];a[1]=(u32)(((i32)r[7]>>1)+(i32)r[0]);a[2]=*(const u16*)(object+0xcb+index*2);a[3]=r[1] && word(object+0x6141);
 }else if(kind==MNM_MAP_CREATURE){
  const i32 u=(i32)r[7],z=(i32)r[5],ox=(i32)word(object+0xf7),oy=(i32)word(object+0xfb);
  if(u<-256 || u>256 || z<-256 || z>256 || ox<-2048 || ox>2048 || oy<-2048 || oy>2048)goto done;
  a[0]=(u32)(ox+u-z);a[1]=(u32)(oy+(u+z)/2);
  const i32 row=(u+z)/2;const u32 rows=word(object+0xf3);const long long address=(long long)rows+(long long)row*4;
  const long long expected=(long long)(u32)p->pixels+((long long)(oy+row)*p->stride+ox)*2;
  if(address<=0 || address>0xffffffffll || expected<0 || expected>0xffffffffll || !span((u32)address,4,0) || word((u32)address)!=(u32)expected)goto done;
 }else{
  const u32 rect=word(0x6c482c);if(!span(rect,16,0))goto done;
  *v=(struct MnmMinimapView){(i32)word(0x6c5494),(i32)word(0x6c5498),(i32)word(object+0x61a1),(i32)word(object+0x61a5),
   (i32)word(object+0x103),(i32)word(object+0x107),(i32)word(object+0xf7),(i32)word(object+0xfb),kind-MNM_MAP_CAMERA0};
  const long long width=(long long)(i32)word(rect+8)-(i32)word(rect),height=(long long)(i32)word(rect+12)-(i32)word(rect+4);
  if(width<0 || width>8192 || height<0 || height>8192)goto done;
  c->viewport_width=(i32)width;c->viewport_height=(i32)height;c->border=!word(object+0x6207);c->border_colour=(u16)r[7];
  for(u32 i=0;i<8;++i)c->directions[i]=(i32)word(object+0x6121+i*4);
 }
#ifndef MNM_MINIMAP_WRITER_SELFTEST
 a[7]=kind!=MNM_MAP_TERRAIN && object==map_composed_object;
#endif
 ok=1;
done:SetLastError(error);return ok;
}
static const struct Site{u32 at,length,tail;u8 bytes[8],tail_bytes[8];void(*entry)(void);} sites[MNM_MAP_SITES]={
 {0x553a6f,5,0x5547f3,{0x8b,0x46,0x29,0x85,0xc0},{0x8b,0x44,0x24,0x2c,0x8b,0x54,0x24,0x28},mnm_map_terrain_enter},
 {0x553799,8,0x553847,{0x66,0x8b,0x94,0x51,0xcb,0,0,0},{0xc2,0x10,0,0x90,0x90,0x90,0x90,0x90},mnm_map_cell_enter},
 {0x553986,6,0x553a13,{0x8b,0xb9,0xeb,0,0,0},{0x8b,0x54,0x24,0x10,0x8b,0x44,0x24,0x14},mnm_map_creature_enter},
 {0x55280b,6,0x552a9f,{0x39,0x8e,7,0x62,0,0},{0x8b,0x86,0x41,0x61,0,0,0x85,0xc0},mnm_map_camera0_enter},
 {0x552bdc,6,0x552e72,{0x39,0x8e,7,0x62,0,0},{0x8b,0x86,0x41,0x61,0,0,0x85,0xc0},mnm_map_camera1_enter},
 {0x552fac,6,0x553242,{0x39,0x8e,7,0x62,0,0},{0x8b,0x86,0x41,0x61,0,0,0x85,0xc0},mnm_map_camera2_enter},
 {0x55337c,6,0x553612,{0x39,0x8e,7,0x62,0,0},{0x8b,0x86,0x41,0x61,0,0,0x85,0xc0},mnm_map_camera3_enter}
};
static int same(const u8* a,const u8* b,u32 n){for(u32 i=0;i<n;++i)if(a[i]!=b[i])return 0;return 1;}
static void jump(u8* at,void* target,u32 n){at[0]=0xe9;*(u32*)(at+1)=(u32)target-(u32)at-5;for(u32 i=5;i<n;++i)at[i]=0x90;}
#include "minimap_scalar_stores.h"
#ifndef MNM_MINIMAP_WRITER_SELFTEST
static u32 minimap_bypass_count;
static int minimap_bypass_published;
static u32 minimap_bypass_cells, minimap_bypass_w, minimap_bypass_h;
static u32 minimap_bypass_epoch, minimap_bypass_light_gen, minimap_bypass_terrain_rev;
static u32 minimap_call_site_installed;

static int minimap_native_hud_active(void) {
 typedef u32 (WIN *ActiveFn)(void);
 static ActiveFn fn;
 if (!fn) {
  HANDLE mod = GetModuleHandleA("MnmRtsControls.dll");
  if (mod) fn = (ActiveFn)GetProcAddress(mod, "RtsControlsNativeHudActiveV1");
 }
 return fn && fn() != 0u;
}

static u32 minimap_terrain_revision(void) {
 typedef u32 (WIN *RevFn)(void);
 static RevFn fn;
 if (!fn) {
  HANDLE mod = GetModuleHandleA("MnmTerrainHandoff.dll");
  if (mod) fn = (RevFn)GetProcAddress(mod, "TerrainHandoffMapRevisionV1");
 }
 return fn ? fn() : 0u;
}

/* Exact state-only mirror of 0x555990..0x555ac2: updates orientation (+0xa4)
 * and wrapped minimap camera center (+0x6180, +0x6184) without touching any
 * DirectDraw surface, actor dot grid, or host minimap raster worker. */
static void minimap_update_camera_state(u8* self) {
 const u32 orient = word(0x689961u);
 *(u32*)(self + 0xa4u) = orient;
 const i32 half = ((i32)word(0x6e202cu)) / 2;
 const i32 cam_x = (i32)word(0x689969u);
 const i32 cam_y = (i32)word(0x68996du);
 i32 cx = *(i32*)(self + 0x6180u);
 i32 cy = *(i32*)(self + 0x6184u);
 if (orient == 0u) { cx = cam_x + half; cy = cam_y + half; }
 else if (orient == 1u) { cx = cam_x - half; cy = cam_y - half; }
 else if (orient == 2u) { cx = cam_x - half; cy = cam_y + half; }
 else if (orient == 3u) { cx = cam_x + half; cy = cam_y - half; }
 const i32 w = (i32)word((u32)self + 0x6178u);
 const i32 h = (i32)word((u32)self + 0x617cu);
 if (w > 0) {
  if (cx > w - 1) cx %= w;
  if (cx < 0) cx = (cx % w + w) % w;
 }
 if (h > 0) {
  if (cy > h - 1) cy %= h;
  if (cy < 0) cy = (cy % h + h) % h;
 }
 *(i32*)(self + 0x6180u) = cx;
 *(i32*)(self + 0x6184u) = cy;
 *(u32*)(self + 0xa4u) = word(0x689961u);
}

static void __attribute__((thiscall)) minimap_call_bypass(void* self) {
 const u32 incoming = GetLastError();
 const u32 self_addr = (u32)self;
 const u32 object = self_addr >= 0x21u ? self_addr - 0x21u : 0u;
 u32 w = 0u, h = 0u, cells = 0u, epoch = 0u, light_gen = 0u, terrain_rev = 0u;
 int can_inspect = 0;
 if (object && span(object, 0x6210u, 0) && span(0x689961u, 16u, 0) && span(0x6e202cu, 4u, 0)) {
  w = word(object + 0x6199u);
  h = word(object + 0x619du);
  cells = word(object + 0x29u);
  epoch = __atomic_load_n(&mnm_map_background_epoch, __ATOMIC_RELAXED);
  terrain_rev = minimap_terrain_revision();
  if (map_shared_light && w && h) {
   MnmPublishedLightSource probe = {0};
   if (map_acquire_light && map_acquire_light(w, h, &probe)) light_gen = probe.generation;
  }
  can_inspect = (w >= 2u && w <= 256u && h >= 1u && h <= 256u && cells != 0u);
 }
 if (can_inspect && minimap_native_hud_active() && map_channel && !map_disabled &&
     minimap_bypass_published &&
     minimap_bypass_cells == cells && minimap_bypass_w == w && minimap_bypass_h == h &&
     minimap_bypass_epoch == epoch && minimap_bypass_light_gen == light_gen &&
     minimap_bypass_terrain_rev == terrain_rev &&
     word(self_addr + 0x4u) != 0u) {
  minimap_update_camera_state((u8*)self);
  ++minimap_bypass_count;
  SetLastError(incoming);
  return;
 }
 SetLastError(incoming);
 ((void (__attribute__((thiscall)) *)(void*))0x555990u)(self);
 const u32 after_err = GetLastError();
 if (can_inspect && map_channel && !map_disabled && map_sequence > 0u &&
     map_channel[MNM_MAP_RESULT] == MNM_MAP_REPLY_OK &&
     __atomic_load_n(map_channel + MNM_MAP_RESPONSE, __ATOMIC_ACQUIRE) == map_sequence) {
  minimap_bypass_published = 1;
  minimap_bypass_cells = cells;
  minimap_bypass_w = w;
  minimap_bypass_h = h;
  minimap_bypass_epoch = epoch;
  minimap_bypass_light_gen = map_shared_light ? map_light.generation : 0u;
  minimap_bypass_terrain_rev = terrain_rev;
 }
 SetLastError(after_err);
}

__declspec(dllexport) u32 WIN MinimapBypassCountV1(void) {
 return minimap_bypass_count;
}
#endif
static int install(void){
 if(installed)return 1;char flag[4];const u32 n=GetEnvironmentVariableA("MNM_MINIMAP_TAKEOVER",flag,sizeof(flag));if(!n)return 1;
 if(n!=1 || flag[0]!='1' || (u32)GetModuleHandleA(0)!=0x400000)return 0;
 if(!cpu_history_install()||!scalar_install())return 0;
 if(!producer_start(3,7))return 0;
 for(u32 i=0;i<MNM_MAP_SITES;++i)if(!span(sites[i].at,sites[i].length,0) || !same((u8*)sites[i].at,sites[i].bytes,sites[i].length) ||
  !span(sites[i].tail,8,0) || !same((u8*)sites[i].tail,sites[i].tail_bytes,8))return 0;
 owned_plane=(Plane)GetProcAddress(GetModuleHandleA("MnmDraw.dll"),"NativeDrawPlaneV1");if(!owned_plane)return 0;
 char batch_flag[8];
 const u32 batch=GetEnvironmentVariableA("MNM_MINIMAP_BATCH_STORES",batch_flag,sizeof(batch_flag));
 int batch_enabled=!batch || (batch==1 && batch_flag[0]=='1');
#ifndef MNM_MINIMAP_WRITER_SELFTEST
 compare_stores=batch==7 && same((const u8*)batch_flag,(const u8*)"compare",7);
 batch_enabled|=compare_stores;
#endif
 if(batch_enabled)
  store_words=(StoreWords)GetProcAddress(GetModuleHandleA("MnmDraw.dll"),"NativeDrawCpuStoreWordsV1");
#ifndef MNM_MINIMAP_WRITER_SELFTEST
 if(compare_stores && !store_words)return 0;
 if(!minimap_host_open())return 0;
 static const u8 map_reload_bytes[]={0x81,0xec,0x84,0,0,0};
 if(map_channel && (!span(0x554e00,sizeof(map_reload_bytes),0) ||
    !same((const u8*)0x554e00,map_reload_bytes,sizeof(map_reload_bytes))))return 0;
 if(map_composition && (!span(0x555c3c,sizeof(map_composition_enter_bytes),0) ||
    !same((const u8*)0x555c3c,map_composition_enter_bytes,sizeof(map_composition_enter_bytes)) ||
    !span(0x555dde,sizeof(map_composition_end_bytes),0) ||
    !same((const u8*)0x555dde,map_composition_end_bytes,sizeof(map_composition_end_bytes)) ||
    !span(0x555c69,sizeof(map_composition_creatures_bytes),0) ||
    !same((const u8*)0x555c69,map_composition_creatures_bytes,sizeof(map_composition_creatures_bytes)) ||
    !span(0x555cb2,sizeof(map_composition_pings_bytes),0) ||
    !same((const u8*)0x555cb2,map_composition_pings_bytes,sizeof(map_composition_pings_bytes)) ||
    !span(0x555cf6,sizeof(map_composition_phase_bytes),0) ||
    !same((const u8*)0x555cf6,map_composition_phase_bytes,sizeof(map_composition_phase_bytes))))return 0;
 if(map_composition)for(u32 i=0;i<4;++i){
  const u32 at=(u32)mnm_map_camera_done[i];
  if(!span(at,sizeof(map_camera_done_bytes),0) ||
     !same((const u8*)at,map_camera_done_bytes,sizeof(map_camera_done_bytes)))return 0;
 }
 if(map_compose_compare && (!span(0x555d14,sizeof(map_composition_compare_bytes),0) ||
    !same((const u8*)0x555d14,map_composition_compare_bytes,sizeof(map_composition_compare_bytes))))return 0;
#endif
 if(store_words)mnm_map_terrain_writer=terrain_writer;
 u8* tramp=VirtualAlloc(0,4096,0x3000,0x40);if(!tramp)return 0;
 for(u32 i=0;i<MNM_MAP_SITES;++i){u8* t=tramp+i*32;for(u32 j=0;j<sites[i].length;++j)t[j]=sites[i].bytes[j];jump(t+sites[i].length,(void*)(sites[i].at+sites[i].length),5);mnm_map_original[i]=(uintptr_t)t;mnm_map_resume[i]=sites[i].tail;}
 u32 old;if(!VirtualProtect(tramp,4096,0x20,&old) || !FlushInstructionCache(GetCurrentProcess(),tramp,4096))return 0;
 u32 pages[MNM_MAP_SITES+6],protection[MNM_MAP_SITES+6],count=0,site_count=MNM_MAP_SITES;
#ifndef MNM_MINIMAP_WRITER_SELFTEST
 if(map_channel)++site_count;
 if(map_composition)site_count+=4;
 if(map_compose_compare)++site_count;
#endif
 const u32 extra_sites[]={0x554e00,0x555c3c,0x555dde,0x555c69,0x555cb2,0x555d14};
 for(u32 i=0;i<site_count;++i){const u32 page=(i<MNM_MAP_SITES?sites[i].at:extra_sites[i-MNM_MAP_SITES])&~4095u;u32 j=0;while(j<count && pages[j]!=page)++j;if(j<count)continue;
  if(!VirtualProtect((void*)page,4096,0x40,protection+count)){while(count){--count;u32 ignored;if(!VirtualProtect((void*)pages[count],4096,protection[count],&ignored))ExitProcess(123);}return 0;}pages[count++]=page;}
 mnm_map_resolve=resolve;mnm_map_notice=producer_notice;mnm_map_release=release;mnm_map_store=cpu_history_store16;
 for(u32 i=0;i<MNM_MAP_SITES;++i)jump((u8*)sites[i].at,(void*)sites[i].entry,sites[i].length);
#ifndef MNM_MINIMAP_WRITER_SELFTEST
 if(map_compose_compare){
  mnm_map_store=map_compare_store;
  jump((u8*)0x555d14,mnm_map_composition_compare_end,sizeof(map_composition_compare_bytes));
 }
 if(map_channel)jump((u8*)0x554e00,mnm_map_background_enter,sizeof(map_reload_bytes));
 if(map_composition){
  jump((u8*)0x555c3c,mnm_map_composition_enter,sizeof(map_composition_enter_bytes));
  jump((u8*)0x555dde,mnm_map_composition_end,sizeof(map_composition_end_bytes));
  jump((u8*)0x555c69,mnm_map_composition_creatures,sizeof(map_composition_creatures_bytes));
  jump((u8*)0x555cb2,mnm_map_composition_pings,sizeof(map_composition_pings_bytes));
 }
 if (map_channel && !map_compare && !map_compose_compare && !map_timing && !map_composition_timing) {
  static const u8 minimap_call_bytes[5] = {0xe8u, 0xc7u, 0x6bu, 0x0eu, 0x00u};
  if (span(0x46edc4u, 5u, 0) && same((const u8*)0x46edc4u, minimap_call_bytes, 5u)) {
   u32 call_old = 0u, call_unused = 0u;
   if (VirtualProtect((void*)0x46edc4u, 5u, 0x40u, &call_old)) {
    *(u32*)(0x46edc5u) = (u32)&minimap_call_bypass - 0x46edc9u;
    FlushInstructionCache(GetCurrentProcess(), (void*)0x46edc4u, 5u);
    VirtualProtect((void*)0x46edc4u, 5u, call_old, &call_unused);
    minimap_call_site_installed = 1u;
   }
  }
 }
#endif
 while(count){--count;u32 ignored;if(!VirtualProtect((void*)pages[count],4096,protection[count],&ignored) || !FlushInstructionCache(GetCurrentProcess(),(void*)pages[count],4096))ExitProcess(123);}
 installed=1;return 1;
}
__declspec(dllexport) void MinimapWritersAnchor(void){}
#ifdef MNM_MINIMAP_WRITER_SELFTEST
__declspec(dllexport) int WIN MinimapWritersInstallForTest(void){return install();}
#endif
int WIN DllMain(HANDLE module,u32 reason,void* reserved){(void)module;(void)reserved;
#ifndef MNM_MINIMAP_WRITER_SELFTEST
 if(reason==0){finish_store_profile();minimap_host_close();}
#endif
 if(reason!=1)return 1;
#ifdef MNM_MINIMAP_WRITER_SELFTEST
 return 1;
#else
 const u32 error=GetLastError();const int result=install();SetLastError(error);return result;
#endif
}
