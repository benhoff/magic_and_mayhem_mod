/* Included after world_raster_batch.c. Pointer-free fixed storage shared with
 * the native owner. The original destination stays NOACCESS while waiting. */
#include "../../protocols/include/mnm/world_continuous_v7.h"
#include "../../protocols/include/mnm/world_descriptor_capability_v1.h"
#include "../../protocols/include/mnm/world_body_assets_v2.h"
API HANDLE WIN CreateFileMappingA(HANDLE, void *, u32, u32, u32, const char *);
API void *WIN MapViewOfFile(HANDLE, u32, u32, u32, u32);
API i32 WIN UnmapViewOfFile(void *);
static HANDLE continuous_file, continuous_mapping;
static u8* world_body_assets;

static void world_body_assets_open(char* path,u32 length,u32 capacity,u32 nonce_low,u32 nonce_high) {
  if (sizeof(MNM_WB_SUFFIX)>capacity-length) return;
  copy(path+length,MNM_WB_SUFFIX,sizeof(MNM_WB_SUFFIX));
  HANDLE file=CreateFileA(path,0xc0000000,3,0,3,0x80,0);
  path[length]=0;
  if (file==(HANDLE)-1) return;
  u32 high=0;
  HANDLE mapping=GetFileSize(file,&high)==MNM_WB_BYTES && !high
      ? CreateFileMappingA(file,0,4,0,0,0) : 0;
  CloseHandle(file);
  if (!mapping) return;
  u8* view=MapViewOfFile(mapping,2|4,0,0,MNM_WB_BYTES);
  CloseHandle(mapping);
  if (!view) return;
  if (__atomic_load_n((u32*)(view+MNM_WB_READY),__ATOMIC_ACQUIRE)!=1 ||
      !continuous_equal(view,(const u8*)MNM_WB_MAGIC,8) ||
      get(view+8)!=MNM_WB_BYTES || get(view+12)!=nonce_low || get(view+16)!=nonce_high ||
      !get(view+20) || get(view+20)>MNM_WB_MAX_FRAMES || get(view+MNM_WB_PALETTE_COUNT)) {
    UnmapViewOfFile(view);
    return;
  }
  world_body_assets=view;
}
static u32 continuous_prefixes, continuous_source_low=1, continuous_source_high;
static u32 continuous_snapshot, continuous_nonce_low, continuous_nonce_high;
static int descriptor_crc_negotiated, descriptor_crc_compare;
API void* WIN GetProcAddress(HANDLE,const char*);
API u32 WIN GetCurrentThreadId(void);
typedef int (WIN *ResidentWorldBind)(u32,u32,u32,u32,u32,u32,u32,u32);
typedef int (WIN *ResidentWorldLocklessReady)(void*,u32,u32,u32,u32);
typedef int (WIN *ResidentWorldLocklessBind)(void*,u32,u32,u32,u32,u32,u32,u32,u32);
static ResidentWorldBind continuous_public_bind;
static ResidentWorldLocklessReady continuous_lockless_ready;
static ResidentWorldLocklessBind continuous_lockless_bind;
static u32 continuous_written;
static u32 continuous_generation_low = 1, continuous_generation_high,
           continuous_slot_index;
static void fdc_source_context(u32* h){h[24]=continuous_generation_low;h[25]=continuous_generation_high;h[26]=continuous_source_low;h[27]=continuous_source_high;}
#include "world_frame_observation.h"
#include "order_lines_frame.h"
#include "scene_actor_observation.h"
__declspec(dllexport) u32 WIN SceneWorldFrameObservationV1(u32 owner,u32* out,u32 bytes){
 if(owner!=GetCurrentThreadId())return 0;
 return frame_observation_read(owner,out,bytes);
}
/* Called by the terrain owner just before the original consumer enters
 * the resident producer. The current turn still names that upcoming World. */
__declspec(dllexport) u32 WIN SceneNextWorldFrameV1(u32 owner,u32* out,u32 bytes) {
  if (!continuous_resident || !out || bytes!=16 || owner!=GetCurrentThreadId() ||
      (frame_observation_owner && owner!=frame_observation_owner) || frame_observation_phase==1) return 0;
  out[0]=continuous_generation_low;
  out[1]=continuous_generation_high;
  out[2]=continuous_nonce_low;
  out[3]=continuous_nonce_high;
  return 1;
}
static u32 continuous_load(u8 *p, u32 n) {
  return __atomic_load_n((u32 *)(p + n * 4), __ATOMIC_ACQUIRE);
}
static void continuous_store(u8 *p, u32 n, u32 v) {
  __atomic_store_n((u32 *)(p + n * 4), v, __ATOMIC_RELEASE);
}
static u8 *continuous_slot(void) {
  return continuous_map + MNM_CONT_HEADER +
         continuous_slot_index * MNM_CONT_SLOT_BYTES;
}
/* Preserve a bounded terminal diagnostic even when the slot is no longer
 * WRITING and therefore cannot accept a producer failure record. */
static void continuous_failure(u32 reason,u32 detail) {
  if(!continuous_map)return;
  u32 diagnostic[12]={0};copy(diagnostic,"MNMCTERM",8);
  diagnostic[2]=reason;diagnostic[3]=detail;
  diagnostic[4]=continuous_generation_low;diagnostic[5]=continuous_generation_high;
  diagnostic[6]=continuous_load(continuous_slot(),0);diagnostic[7]=sequence;
  diagnostic[8]=bytes;diagnostic[9]=GetTickCount();diagnostic[10]=GetCurrentThreadId();
  char name[260];path(name,"world-terminal-",reason,".bin");
  HANDLE f=CreateFileA(name,0x40000000,0,0,1,0x80,0);
  if(f!=(HANDLE)-1){write(f,diagnostic,sizeof(diagnostic));CloseHandle(f);}
}
static int continuous_wait_since(u8 *p, u32 n, u32 value, u32 start) {
  while (continuous_load(p, n) != value) {
    if (continuous_load(continuous_map, 10) ||
        (u32)(GetTickCount() - start) >= MNM_WORLD_BYPASS_TIMEOUT){
      continuous_failure(3,start);return 0;
    }
    Sleep(0);
  }
  return !continuous_load(continuous_map, 10);
}
static int continuous_wait(u8 *p, u32 n, u32 value) {
  return continuous_wait_since(p, n, value, GetTickCount());
}
#include "world_reply_wake.h"
void canvas_reply_wake_close(void) {
  reply_wake_close();
  if (world_body_assets) UnmapViewOfFile(world_body_assets);
}
static void continuous_cancel(void) {
  if (continuous_map)
    continuous_store(continuous_map, 10, 1);
}
/* Background offscreen bitmap draws may overlap the immutable World lease.
 * Capture only independently addressed admitted secondary-surface records;
 * preserve their owned bytes as the next slot's prefix. World access still
 * faults under the mandatory page guard. Storage is bounded independently. */
#include "world_deferred.h"
#define CONTINUOUS_DEFERRED_BYTES MNM_WORLD_DEFERRED_BYTES
static u8* continuous_deferred;
static u32 continuous_deferred_bytes,continuous_deferred_count;
static int continuous_defer(u32* r,const void* payload,u32 n) {
  if(continuous_load(continuous_slot(),0)==MNM_CONT_WRITING &&
     (!continuous_public_bind || !raster_world_open || GetCurrentThreadId()==batch_owner))return 0;
  if(!mnm_world_defer_admitted(r,n,batch_surface?batch_surface->id:0,continuous_deferred_count,continuous_deferred_bytes)){continuous_failure(4,r[2]);
    char name[260];path(name,"world-refused-record-",r[2],".bin");HANDLE f=CreateFileA(name,0x40000000,0,0,1,0x80,0);
    if(f!=(HANDLE)-1){write(f,r,96);CloseHandle(f);}
    u32 bounds[8]={0x444d4e4d,0x31464552,1,batch_surface?batch_surface->id:0,continuous_deferred_count,continuous_deferred_bytes,n,r[2]};
    path(name,"world-deferred-bounds-",r[2],".bin");f=CreateFileA(name,0x40000000,0,0,1,0x80,0);
    if(f!=(HANDLE)-1){write(f,bounds,sizeof(bounds));CloseHandle(f);}return -1;}
  if(!continuous_deferred)continuous_deferred=HeapAlloc(producer_heap(),0,CONTINUOUS_DEFERRED_BYTES);
  if(!continuous_deferred){continuous_failure(5,r[2]);return -1;}
  return mnm_world_defer_append(continuous_deferred,&continuous_deferred_bytes,&continuous_deferred_count,r,payload,n,batch_surface?batch_surface->id:0)?1:-1;
}
static int continuous_next(void) {
  u8 *slot = continuous_slot();
  if (!continuous_wait(slot, 0, MNM_CONT_FREE))
    return 0;
  while(__sync_lock_test_and_set(&continuous_emit_lock,1))Sleep(0);
  if (!__sync_bool_compare_and_swap((u32 *)slot, MNM_CONT_FREE,
                                    MNM_CONT_WRITING)){
    __sync_lock_release(&continuous_emit_lock);return 0;
  }
  raster_world_open=0;
  zero(slot + 4, 124);
  put(slot + 8, continuous_generation_low);
  put(slot + 12, continuous_generation_high);
  zero(source_packets, sizeof(source_packets));
  zero(continuous_source_heads, sizeof(continuous_source_heads));
  // Fix the lookup policy before the first definition enters this slot.
  continuous_palette_index = !continuous_palette_index_compare ||
                             !mnm_world_previous_packet_lookup(continuous_generation_low);
  batch_descriptor_crc = descriptor_crc_compare
      ? mnm_world_previous_packet_lookup(continuous_generation_low) : descriptor_crc_negotiated;
  source_packet_count = source_packet_bytes = 0;
  sequence = oracle = oracle_bytes = queue = bypass_completed =
      batch_transfers = raster_preparations = 0;
  bytes = 64;
  continuous_written = 64;
  journal_used = 0;
  u32 h[16] = {0};
  copy(h, MNM_PRODUCER_V3_MAGIC, 8);
  h[2] = 3;
  h[3] = 64;
  h[4] = MNM_PRODUCER_BUILD;
  h[5] = MNM_PRODUCER_V3_MAX_RECORDS;
  h[6] = 32;
  copy(slot + MNM_CONT_SLOT_HEADER, h, 64);
  for(u32 at=0;at<continuous_deferred_bytes;){u32* r=(u32*)(continuous_deferred+at);u32 n=r[18];emit_raw(r,(u8*)r+96,n);at+=96+n;}
  continuous_deferred_bytes=continuous_deferred_count=0;
  __sync_lock_release(&continuous_emit_lock);
  return !stopped;
}
#include "world_continuous_clock.c"
static u32 continuous_time(void) { return pacer_precise_tick ? continuous_clock_read() : GetTickCount(); }
#include "world_packet_equal.h"

static int descriptor_crc_offered(const char *channel, u32 length) {
  char path[260];
  if (length > sizeof(path) - sizeof(MNM_WORLD_DESCRIPTOR_CAP_SUFFIX))
    return 0;
  copy(path, channel, length);
  copy(path + length, MNM_WORLD_DESCRIPTOR_CAP_SUFFIX,
       sizeof(MNM_WORLD_DESCRIPTOR_CAP_SUFFIX));
  HANDLE file = CreateFileA(path, 0x80000000, 3, 0, 3, 0x80, 0);
  if (file == (HANDLE)-1)
    return 0;
  u8 bytes[MNM_WORLD_DESCRIPTOR_CAP_BYTES];
  u32 high = 0;
  const int valid = GetFileSize(file, &high) == sizeof(bytes) && !high &&
      bypass_read(file, bytes, sizeof(bytes)) &&
      mnm_world_descriptor_cap_valid(bytes, sizeof(bytes),
                                     continuous_nonce_low, continuous_nonce_high);
  CloseHandle(file);
  return valid;
}

#include "live_scene_world.h"

static int continuous_init(void) {
  char name[260];
  u32 n = GetEnvironmentVariableA("MNM_WORLD_CONTINUOUS", name, sizeof(name));
  if (!n)
    return 1;
  if (n >= sizeof(name) || !batch_enabled || limit != 32 || raster_first != 1 ||
      raster_last != 32)
    return 0;
  continuous_file = CreateFileA(name, 0xc0000000, 3, 0, 3, 0x80, 0);
  if (continuous_file == (HANDLE)-1) {
    continuous_file = 0;
    return 0;
  }
  u32 high = 0;
  if (GetFileSize(continuous_file, &high) != MNM_CONT_BYTES || high)
    return 0;
  continuous_mapping = CreateFileMappingA(continuous_file, 0, 4, 0, 0, 0);
  if (!continuous_mapping)
    return 0;
  continuous_map =
      MapViewOfFile(continuous_mapping, 2 | 4, 0, 0, MNM_CONT_BYTES);
  if (!continuous_map)
    return 0;
  u8 *h = continuous_map;
  const u32 owned_prefixes=bypass_equal(h,MNM_CONT_OWNED_PREFIX_MAGIC,8);
  continuous_prefixes = owned_prefixes || bypass_equal(h, MNM_CONT_PREFIX_MAGIC, 8);
  continuous_snapshot = owned_prefixes || bypass_equal(h, MNM_CONT_SNAPSHOT_MAGIC, 8);
  continuous_resident = continuous_prefixes || continuous_snapshot || bypass_equal(h, MNM_CONT_RESIDENT_MAGIC, 8);
  if (!bypass_equal(h, continuous_prefixes && continuous_snapshot ? MNM_CONT_OWNED_PREFIX_MAGIC : continuous_prefixes ? MNM_CONT_PREFIX_MAGIC : continuous_snapshot ? MNM_CONT_SNAPSHOT_MAGIC : continuous_resident ? MNM_CONT_RESIDENT_MAGIC : MNM_CONT_MAGIC, 8) ||
      get(h + 8) != (continuous_prefixes && continuous_snapshot ? MNM_CONT_OWNED_PREFIX_VERSION : continuous_prefixes ? MNM_CONT_PREFIX_VERSION : continuous_snapshot ? MNM_CONT_SNAPSHOT_VERSION : continuous_resident ? MNM_CONT_RESIDENT_VERSION : MNM_CONT_VERSION) ||
      get(h + 12) != MNM_CONT_HEADER || get(h + 16) != MNM_CONT_BYTES ||
      get(h + 20) != (continuous_prefixes && continuous_snapshot ? MNM_CONT_OWNED_PREFIX_MODE : continuous_prefixes ? MNM_CONT_PREFIX_MODE : continuous_snapshot ? MNM_CONT_SNAPSHOT_MODE : continuous_resident ? MNM_CONT_RESIDENT_MODE : 0) || (!get(h + 24) && !get(h + 28)) ||
      continuous_load(h, 8) != 1 || continuous_load(h, 9) ||
      continuous_load(h, 10) || continuous_load(h, 11))
    return 0;
  for (u32 i = 14; i < 32; ++i)
    if (get(h + i * 4))
      return 0;
  continuous_nonce_low=get(h+24);continuous_nonce_high=get(h+28);
  if (!__sync_bool_compare_and_swap((u32 *)(h + 36), 0, 1))
    return 0;
  char public_mode[2];u32 public_n=GetEnvironmentVariableA("MNM_PUBLIC_RESIDENT_WORLD",public_mode,2);
  if(public_n){
    if(public_n!=1 || public_mode[0]!='1' || !continuous_resident)return 0;
    HANDLE module=GetModuleHandleA("MnmRender.dll");
    if(!module || !(continuous_public_bind=(ResidentWorldBind)GetProcAddress(module,"RenderResidentWorldV1")))return 0;
    continuous_lockless_ready=(ResidentWorldLocklessReady)GetProcAddress(module,"RenderResidentWorldLocklessReadyV1");
    continuous_lockless_bind=(ResidentWorldLocklessBind)GetProcAddress(module,"RenderResidentWorldLocklessV1");
  }
  if(continuous_prefixes && !continuous_public_bind)return 0;
  continuous_packet_sse2=mnm_world_packet_sse2();
  continuous_palette_sse2=continuous_packet_sse2;
  continuous_sprite_sse2=continuous_packet_sse2;
  continuous_terrain_fused=1;
  continuous_terrain_validation_reuse=1;
  char equal_mode[2], probe_mode[2];
  continuous_palette_index_compare =
      GetEnvironmentVariableA("MNM_WORLD_EQUAL_CONTROL",equal_mode,2)==1&&equal_mode[0]=='2'&&
      GetEnvironmentVariableA("MNM_WORLD_QUEUE_PROBE",probe_mode,2)==1&&probe_mode[0]=='4';
  char ack_compare[2];
  const u32 ack_mode = GetEnvironmentVariableA("MNM_WORLD_ACK_COMPARE",
                                              ack_compare, sizeof(ack_compare));
  descriptor_crc_compare = continuous_snapshot && ack_mode == 1 && ack_compare[0] == '3';
  descriptor_crc_negotiated = continuous_snapshot && !ack_mode &&
      mnm_cont_crc32c_accelerated() && descriptor_crc_offered(name,n);
  if (continuous_resident && continuous_public_bind)
    world_body_assets_open(name,n,sizeof name,continuous_nonce_low,continuous_nonce_high);
  reply_wake_open(name);
  char live_scene_flag[2];
  if (continuous_snapshot && continuous_public_bind &&
      GetEnvironmentVariableA(MNM_LSW_ENABLE,live_scene_flag,sizeof live_scene_flag))
    live_scene_open(name,n,sizeof name);
  return continuous_clock_install() && continuous_next();
}
static int continuous_write(const void *p, u32 n) {
  u8 *s = continuous_slot();
  if (continuous_load(s, 0) != MNM_CONT_WRITING ||
      continuous_written > MNM_CONT_SOURCE_BYTES ||
      n > MNM_CONT_SOURCE_BYTES - continuous_written)
    return 0;
  copy(s + MNM_CONT_SLOT_HEADER + continuous_written, p, n);
  continuous_written += n;
  return 1;
}
/* The raster callback already established ownership of this World. Keep the
 * emission lock and prefix barrier. If any slot or budget check fails, the
 * general emitter handles the reference with its existing refusal path. */
static int continuous_append_raster_reference(u32 *r, u32 source, u32 n, u32 thread) {
  const u32 header_bytes = 96;
  u8 *slot = continuous_slot();
  if (stopped || !raster_world_open || !batch_guard_open || thread != batch_owner ||
      continuous_load(slot, 0) != MNM_CONT_WRITING || bytes != continuous_written ||
      sequence >= producer_record_budget() || bytes > producer_byte_budget() - header_bytes ||
      bytes > MNM_CONT_SOURCE_BYTES - header_bytes)
    return 0;

  u8 *wire = slot + MNM_CONT_SLOT_HEADER + bytes;
  const u32 next_sequence = sequence + 1;
  copy(wire, r, header_bytes);
  put(wire, header_bytes);
  put(wire + 4, next_sequence);
  put(wire + 16, source);
  put(wire + 72, 0);
  sequence = r[1] = next_sequence;
  bytes += header_bytes;
  continuous_written = bytes;
  r[0] = header_bytes + n;
  r[18] = n;
  return 1;
}
static u8* continuous_payload(u32 n) {
  u8 *slot = continuous_slot();
  if (continuous_load(slot, 0) != MNM_CONT_WRITING || !n ||
      continuous_written > MNM_CONT_SOURCE_BYTES ||
      continuous_written < 64 + 96 || n > continuous_written - 64 - 96)
    return 0;
  return slot + MNM_CONT_SLOT_HEADER + continuous_written - n;
}
static int continuous_finish(struct Surface *s, const u32 *request) {
  u8 *slot = continuous_slot();
  if (continuous_load(slot, 0) != MNM_CONT_WRITING || !batch_identity(s) ||
      !batch_guard_open)
    return 0;
  const u32 request_n = 64 + request[11];
  if (bytes > MNM_CONT_SOURCE_BYTES - 192 || request_n > MNM_CONT_REQUEST_BYTES)
    return 0;
  u8 *source = slot + MNM_CONT_SLOT_HEADER,
     *wire = source + MNM_CONT_SOURCE_BYTES;
  copy(wire, request, 64);
  copy(wire + 64, batch_rows, request[11]);
  put(slot + 16, bytes);
  put(slot + 20, request_n);
  put(slot + 24, mnm_cont_crc32c(source, bytes));
  put(slot + 28, mnm_cont_crc32c(wire, request_n));
  put(slot+84,continuous_region_queries);
  put(slot + 52, continuous_time());
  if(queue_probe_turn){
    queue_probe_turn->source_bytes=bytes;queue_probe_turn->request_bytes=request_n;
    queue_probe_mark(PROBE_PUBLISH);
  }
  continuous_store(slot, 0, MNM_CONT_REQUEST);
  const int completed=continuous_reply_wait(slot);
  queue_probe_mark(PROBE_ACK);
  if (!completed ||
      get(slot + 8) != continuous_generation_low ||
      get(slot + 12) != continuous_generation_high ||
      get(slot + 40) != (continuous_resident ? MNM_CONT_ACK_BYTES : MNM_CONT_REPLY_BYTES))
    return 0;
  u8 *reply = wire + MNM_CONT_REQUEST_BYTES;
  if (continuous_resident) {
    if (!bypass_equal(continuous_map, continuous_prefixes && continuous_snapshot ? MNM_CONT_OWNED_PREFIX_MAGIC : continuous_prefixes ? MNM_CONT_PREFIX_MAGIC : continuous_snapshot ? MNM_CONT_SNAPSHOT_MAGIC : MNM_CONT_RESIDENT_MAGIC, 8) ||
        get(continuous_map + 8) != (continuous_prefixes && continuous_snapshot ? MNM_CONT_OWNED_PREFIX_VERSION : continuous_prefixes ? MNM_CONT_PREFIX_VERSION : continuous_snapshot ? MNM_CONT_SNAPSHOT_VERSION : MNM_CONT_RESIDENT_VERSION) ||
        get(continuous_map + 20) != (continuous_prefixes && continuous_snapshot ? MNM_CONT_OWNED_PREFIX_MODE : continuous_prefixes ? MNM_CONT_PREFIX_MODE : continuous_snapshot ? MNM_CONT_SNAPSHOT_MODE : MNM_CONT_RESIDENT_MODE) ||
        get(continuous_map + 24) != continuous_nonce_low ||
        get(continuous_map + 28) != continuous_nonce_high ||
        mnm_cont_crc32c(reply, MNM_CONT_ACK_BYTES) != get(slot + 44) ||
        !(continuous_snapshot ? mnm_snapshot_ack_valid : mnm_ack_valid)(reply, get(slot + 40), (const u8*)request,
                       continuous_generation_low, continuous_generation_high,
                       continuous_nonce_low, continuous_nonce_high) ||
        !batch_identity(s) || !batch_restore())return 0;
    if(continuous_public_bind && !continuous_public_bind(s->pixels,s->width,s->height,s->stride,
       continuous_generation_low,continuous_generation_high,continuous_nonce_low,continuous_nonce_high))return 0;
    /* Completion count remains the local batch ordinal. No pixel copy occurs. */
    ++batch_transfers;
    put(slot + 56, continuous_time());
    continuous_store(slot, 0, MNM_CONT_WRITING);
    return 1;
  }
  u32 h[16];
  copy(h, reply, 64);
  if (mnm_cont_crc32c(reply, MNM_CONT_REPLY_BYTES) != get(slot + 44) ||
      !bypass_equal(h, MNM_WORLD_BATCH_REPLY, 8) || h[2] != MNM_CONT_BATCH_VERSION || h[3] != 64 ||
      h[11] != batch_pixel_bytes || h[13] != 1)
    return 0;
  for (u32 i = 4; i <= 10; ++i)
    if (h[i] != request[i])
      return 0;
  for (u32 i = 14; i <= 15; ++i)
    if (h[i] != request[i])
      return 0;
  if (mnm_cont_crc32c(reply + 64, batch_pixel_bytes) != h[12] ||
      !batch_identity(s) || !batch_restore() ||
      !bypass_writable(s->pixels, batch_pixel_bytes))
    return 0;
  copy((void *)s->pixels, reply + 64, batch_pixel_bytes);
  ++batch_transfers;
  put(slot + 56, continuous_time());
  /* Return records may now be appended, but the source slot stays exclusively
   * original-owned until it publishes the actual return. */
  continuous_store(slot, 0, MNM_CONT_WRITING);
  return 1;
}
static int continuous_finish_lockless(struct Surface *s, const u32 *request, void *ddraw_object) {
  u8 *slot = continuous_slot();
  if (continuous_load(slot, 0) != MNM_CONT_WRITING || !continuous_resident ||
      !continuous_lockless_bind || !s || !ddraw_object || batch_guard_open)
    return 0;
  const u32 request_n = 64 + request[11];
  if (bytes > MNM_CONT_SOURCE_BYTES - 192 || request_n > MNM_CONT_REQUEST_BYTES)
    return 0;
  u8 *source = slot + MNM_CONT_SLOT_HEADER,
     *wire = source + MNM_CONT_SOURCE_BYTES;
  copy(wire, request, 64);
  if (request[11]) copy(wire + 64, batch_rows, request[11]);
  put(slot + 16, bytes);
  put(slot + 20, request_n);
  put(slot + 24, mnm_cont_crc32c(source, bytes));
  put(slot + 28, mnm_cont_crc32c(wire, request_n));
  put(slot + 84, continuous_region_queries);
  put(slot + 52, continuous_time());
  continuous_store(slot, 0, MNM_CONT_REQUEST);
  const int completed = continuous_reply_wait(slot);
  if (!completed ||
      get(slot + 8) != continuous_generation_low ||
      get(slot + 12) != continuous_generation_high ||
      get(slot + 40) != MNM_CONT_ACK_BYTES)
    return 0;
  u8 *reply = wire + MNM_CONT_REQUEST_BYTES;
  if (!bypass_equal(continuous_map, continuous_prefixes && continuous_snapshot ? MNM_CONT_OWNED_PREFIX_MAGIC : continuous_prefixes ? MNM_CONT_PREFIX_MAGIC : continuous_snapshot ? MNM_CONT_SNAPSHOT_MAGIC : MNM_CONT_RESIDENT_MAGIC, 8) ||
      get(continuous_map + 8) != (continuous_prefixes && continuous_snapshot ? MNM_CONT_OWNED_PREFIX_VERSION : continuous_prefixes ? MNM_CONT_PREFIX_VERSION : continuous_snapshot ? MNM_CONT_SNAPSHOT_VERSION : MNM_CONT_RESIDENT_VERSION) ||
      get(continuous_map + 20) != (continuous_prefixes && continuous_snapshot ? MNM_CONT_OWNED_PREFIX_MODE : continuous_prefixes ? MNM_CONT_PREFIX_MODE : continuous_snapshot ? MNM_CONT_SNAPSHOT_MODE : MNM_CONT_RESIDENT_MODE) ||
      get(continuous_map + 24) != continuous_nonce_low ||
      get(continuous_map + 28) != continuous_nonce_high ||
      mnm_cont_crc32c(reply, MNM_CONT_ACK_BYTES) != get(slot + 44) ||
      !(continuous_snapshot ? mnm_snapshot_ack_valid : mnm_ack_valid)(reply, get(slot + 40), (const u8*)request,
                     continuous_generation_low, continuous_generation_high,
                     continuous_nonce_low, continuous_nonce_high))
    return 0;
  if (!continuous_lockless_bind(ddraw_object, s->pixels, s->width, s->height, s->stride,
      continuous_generation_low, continuous_generation_high, continuous_nonce_low, continuous_nonce_high))
    return 0;
  ++batch_transfers;
  put(slot + 56, continuous_time());
  continuous_store(slot, 0, MNM_CONT_WRITING);
  return 1;
}
static int continuous_return(void) {
  u8 *slot = continuous_slot();
  if (continuous_load(slot, 0) != MNM_CONT_WRITING ||
      bytes != get(slot + 16) + 192 || failures)
    return 0;
  put(slot + 32, bytes);
  put(slot + 60, continuous_time());
  frame_observation_returned(continuous_generation_low,continuous_generation_high,
                            continuous_nonce_low,continuous_nonce_high,batch_owner);
  continuous_store(slot, 0, MNM_CONT_RETURNED);
  const u32 low = get(continuous_map + 48), high = get(continuous_map + 52);
  if ((low || high) && low == continuous_generation_low &&
      high == continuous_generation_high) {
    if (!continuous_wait(slot, 0, MNM_CONT_FREE))
      return 0;
    continuous_store(continuous_map, 11, 1);
    stopped = 1;
    return 1;
  }
  if (++continuous_generation_low == 0 && ++continuous_generation_high == 0)
    return 0;
  continuous_slot_index ^= 1;
  return continuous_next();
}

static u32 continuous_screen_start,continuous_screen_ms,continuous_screen_calls;
static void continuous_mark_screen(int begin) {
  if(!continuous_map)return;
  if(begin)continuous_screen_start=continuous_time();
  else {continuous_screen_ms+=continuous_time()-continuous_screen_start;++continuous_screen_calls;}
}
static void continuous_mark_entry(void) {
  if (continuous_map){
    batch_owner=GetCurrentThreadId();
    frame_observation_begin(batch_owner);
    u8* slot=continuous_slot();
    put(slot+48,continuous_time());
    if(continuous_pacer_mask==3){put(slot+64,continuous_pacer_start);put(slot+68,continuous_pacer_end);put(slot+72,3);}
    put(slot+76,continuous_screen_ms);put(slot+80,continuous_screen_calls);
    continuous_pacer_start=continuous_pacer_end=continuous_pacer_mask=0;
    continuous_screen_ms=continuous_screen_calls=0;
    continuous_region_queries=0;
  }
}

static int continuous_equal(const u8 *a, const u8 *b, u32 n) {
  if (n >= 64 && __atomic_load_n(&continuous_packet_sse2,__ATOMIC_ACQUIRE))
    return mnm_world_packet_equal_sse2(a,b,n);
  return mnm_world_packet_equal_scalar(a,b,n);
}

/* Called under the emission lock before source cache lookup/definition+use.
 * Never split a World or reset a borrowed source definition in mid-operation.
 * The original callback may wait, but native draining never calls into it. */
static int continuous_drain_prefix(void) {
  if(!continuous_prefixes || raster_world_open ||
     (sequence<MNM_CONT_PREFIX_RECORDS && bytes<MNM_CONT_PREFIX_BYTES))return 1;
  u8* slot=continuous_slot();
  if(continuous_load(slot,0)!=MNM_CONT_WRITING || !sequence || failures ||
     continuous_written!=bytes || (continuous_source_low==0xffffffffu && continuous_source_high==0xffffffffu))return 0;
  const u32 n=bytes,digest=mnm_cont_crc32c(slot+MNM_CONT_SLOT_HEADER,n);
  // Source-only header excludes leftover World timing, requests and replies.
  zero(slot+16,112);put(slot+16,n);put(slot+24,digest);
  put(slot+88,continuous_source_low);put(slot+92,continuous_source_high);
  continuous_store(slot,0,MNM_CONT_SOURCE_REQUEST);
  if(!continuous_wait(slot,0,MNM_CONT_SOURCE_ACK) ||
     !bypass_equal(continuous_map,continuous_snapshot?MNM_CONT_OWNED_PREFIX_MAGIC:MNM_CONT_PREFIX_MAGIC,8) ||
     get(continuous_map+8)!=(continuous_snapshot?MNM_CONT_OWNED_PREFIX_VERSION:MNM_CONT_PREFIX_VERSION) || get(continuous_map+20)!=(continuous_snapshot?MNM_CONT_OWNED_PREFIX_MODE:MNM_CONT_PREFIX_MODE) ||
     get(continuous_map+24)!=continuous_nonce_low || get(continuous_map+28)!=continuous_nonce_high ||
     get(slot+8)!=continuous_generation_low || get(slot+12)!=continuous_generation_high ||
     get(slot+16)!=n || get(slot+24)!=digest ||
     get(slot+88)!=continuous_source_low || get(slot+92)!=continuous_source_high)return 0;
  for(u32 i=0;i<32;++i)
    if(i!=0 && i!=2 && i!=3 && i!=4 && i!=6 && i!=22 && i!=23 && get(slot+i*4))return 0;
  if(++continuous_source_low==0)++continuous_source_high;
  // Cache pointers point into the slot. Retire them only after native applied
  // every owned operation, then reuse storage without changing World identity.
  zero(source_packets,sizeof(source_packets));zero(continuous_source_heads,sizeof(continuous_source_heads));
  source_packet_count=source_packet_bytes=sequence=oracle=oracle_bytes=0;bytes=continuous_written=64;
  zero(slot+16,112);continuous_store(slot,0,MNM_CONT_WRITING);
  return 1;
}
