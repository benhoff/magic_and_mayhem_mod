extern void boundary_trace_world(unsigned,unsigned,unsigned,unsigned,unsigned);
/* Bounded closed producer inputs. Original destination bytes are oracle files. */
#include "../shadow/win32_min.h"
#include "glyph_live.h"
#include "world_palette_pack.h"
#include "world_terrain_sprite_copy.h"
extern void font_trace_glyph(u32,u32,u32,u32,u32,u32);
#include "../../protocols/include/mnm/canvas_producers_v2.h"
#include "../../protocols/include/mnm/canvas_producers_v3.h"
#include "../../protocols/include/mnm/canvas_producers_v5.h"
#include "../../protocols/include/mnm/world_continuous_v3.h"
#include "../../protocols/include/mnm/world_effect_raster_v1.h"
#define HOOKS 61
#define MAX_SURFACES 128
#define MAX_FRAMES 128
#define E(n) extern void producer_enter_##n(void)
E(0);E(1);E(2);E(3);E(4);E(5);E(6);E(7);E(8);E(9);E(10);E(11);E(12);E(13);E(14);E(15);E(16);E(17);E(18);E(19);E(20);E(21);E(22);E(23);E(24);E(25);E(26);E(27);E(28);E(29);E(30);E(31);E(32);E(33);E(34);E(35);E(36);E(37);E(38);E(39);E(40);E(41);E(42);E(43);E(44);E(45);E(46);E(47);E(48);E(49);E(50);E(51);
extern void producer_enter_52(void);
E(53);E(54);E(55);E(56);E(57);E(58);E(59);E(60);
extern void producer_leave(void);
extern void post_queue_lockless_entry(void);
u32 post_queue_lockless_resume = 0x4fd531u;
u32 post_queue_lockless_skip   = 0x4fd5adu;
static volatile u32 post_queue_lockless_busy;
static u32 scene_post_queue_bypass_count;
static int post_queue_lockless_installed;
u32 producer_trampolines[HOOKS];
/* pop is the original RET immediate, independent of compiler calling labels. */
static struct Hook {u32 address,length,pop;u8 bytes[10];void(*entry)(void);i32 raster;} hooks[HOOKS]={
 {0x58ad90,5,12,{0xa1,0x54,0x81,0x6f,0},producer_enter_0,-1},
 {0x58b3e0,5,0,{0x53,0x56,0x8b,0xf1,0x57},producer_enter_1,-1},
 {0x58b660,5,0,{0x83,0xec,8,0x33,0xc0},producer_enter_2,-1},
 {0x57dc20,10,4,{0x8b,0x44,0x24,4,0x89,0x0d,0x74,0x81,0x65,0},producer_enter_3,-1},
 {0x57dc60,10,8,{0x8b,0x44,0x24,4,0x89,0x0d,0x6c,0xbb,0x6c,0},producer_enter_4,-1},
 {0x58bc10,6,4,{0x83,0xec,0x6c,0x56,0x8b,0xf1},producer_enter_5,-1},
 {0x58bac0,6,8,{0x83,0xec,0x6c,0x56,0x8b,0xf1},producer_enter_6,-1},
 {0x58bf40,5,12,{0x83,0xec,0x30,0x53,0x55},producer_enter_7,-1},
 {0x58c140,5,12,{0x83,0xec,0x30,0x53,0x55},producer_enter_8,-1},
 {0x58d320,9,4,{0x56,0x57,0x8b,0xf1,0xe8,0x37,0xe3,0xff,0xff},producer_enter_9,-1},
 {0x581ec0,7,16,{0x83,0xec,0x28,0x8b,0x44,0x24,0x30},producer_enter_10,-1},
 {0x57e1b0,5,12,{0x83,0xec,0x14,0x53,0x55},producer_enter_11,1},
 {0x595677,6,0,{0x55,0x8b,0xec,0x56,0x57,0x53},producer_enter_12,0},
 {0x5947b2,6,0,{0x55,0x8b,0xec,0x56,0x57,0x53},producer_enter_13,1},
 {0x59521a,6,0,{0x55,0x8b,0xec,0x56,0x57,0x53},producer_enter_14,1},
 {0x595b47,6,0,{0x55,0x8b,0xec,0x56,0x57,0x53},producer_enter_15,2},
 {0x59603e,6,0,{0x55,0x8b,0xec,0x56,0x57,0x53},producer_enter_16,2},
 {0x57de00,6,0,{0x55,0x8b,0xec,0x83,0xec,0x18},producer_enter_17,3},
 {0x57ec90,6,12,{0x83,0xec,0x1c,0x53,0x55,0x56},producer_enter_18,4},
 {0x57f0f0,6,12,{0x83,0xec,0x24,0x53,0x55,0x56},producer_enter_19,5},
 {0x57f5f0,6,12,{0x83,0xec,0x24,0x53,0x55,0x56},producer_enter_20,6},
 {0x5806f0,7,8,{0x83,0xec,0x20,0x8b,0x44,0x24,0x28},producer_enter_21,7},
 {0x597086,6,0,{0x55,0x8b,0xec,0x56,0x57,0x53},producer_enter_22,8},
 {0x596490,6,0,{0x55,0x8b,0xec,0x56,0x57,0x53},producer_enter_23,9},
 {0x5968a4,6,0,{0x55,0x8b,0xec,0x56,0x57,0x53},producer_enter_24,9},
 {0x57e540,8,4,{0x83,0xec,0x18,0xa1,0x88,0x1f,0x6e,0},producer_enter_25,10},
 {0x545c10,8,8,{0x83,0xec,0x1c,0xa1,0x88,0x1f,0x6e,0},producer_enter_26,-1},
 {0x58ddf0,8,16,{0x83,0xec,0x40,0xa1,0x88,0x1f,0x6e,0},producer_enter_27,-1},
 {0x58d8c0,8,4,{0x83,0xec,0x38,0xa1,0x88,0x1f,0x6e,0},producer_enter_28,-1},
 {0x58e2c0,8,4,{0x83,0xec,0x24,0xa1,0x88,0x1f,0x6e,0},producer_enter_29,-1},
 {0x54b2d0,5,4,{0x83,0xec,0x18,0x53,0x57},producer_enter_30,-1},
 {0x58d240,7,4,{0x51,0x56,0x8b,0xf1,0x8b,0x46,0x08},producer_enter_31,-1},
 {0x58c360,6,16,{0x83,0xec,0x18,0x33,0xd2,0x53},producer_enter_32,-1},
 {0x58c4a0,6,16,{0x83,0xec,0x20,0x33,0xd2,0x53},producer_enter_33,-1},
 {0x589c90,8,0,{0x83,0xec,0x1c,0xa1,0x88,0x1f,0x6e,0},producer_enter_34,11},
 {0x58d280,7,12,{0x6a,0xff,0x68,0x88,0x2e,0x5c,0},producer_enter_35,-1},
 {0x596cb8,6,0,{0x55,0x8b,0xec,0x56,0x57,0x53},producer_enter_36,8},
 {0x58c6a0,8,16,{0x83,0xec,0x20,0xa1,0xd8,0x68,0x6f,0},producer_enter_37,-1},
 {0x58c8a0,7,16,{0x83,0xec,0x20,0x8b,0x44,0x24,0x2c},producer_enter_38,-1},
 {0x58ca90,8,16,{0x83,0xec,0x18,0x53,0x8b,0x5c,0x24,0x28},producer_enter_39,-1},
 {0x58d1a0,7,4,{0x6a,0xff,0x68,0x68,0x2e,0x5c,0},producer_enter_40,-1},
 {0x58cbc0,8,12,{0x83,0xec,0x10,0xa1,0xd8,0x68,0x6f,0},producer_enter_41,-1},
 {0x58cd50,8,16,{0x83,0xec,0x20,0x53,0x8b,0x5c,0x24,0x2c},producer_enter_42,-1},
 {0x58cf20,8,16,{0x83,0xec,0x20,0x53,0x8b,0x5c,0x24,0x2c},producer_enter_43,-1},
 {0x58ed80,9,0,{0x51,0x55,0x56,0x8b,0x35,0x88,0x1f,0x6e,0},producer_enter_44,-1},
 {0x553a40,6,0,{0x83,0xec,0x20,0x56,0x8b,0xf1},producer_enter_45,-1},
 {0x5527a0,7,0,{0x83,0xec,0x28,0x53,0x55,0x56,0x57},producer_enter_46,-1},
 {0x5536c0,7,16,{0x53,0x8b,0x1d,0x94,0x54,0x6c,0},producer_enter_47,-1},
 {0x553850,5,0,{0x83,0xec,8,0x53,0x55},producer_enter_48,-1},
 {0x552b50,6,0,{0x83,0xec,0x28,0x53,0x55,0x56},producer_enter_49,-1},
 {0x552f20,6,0,{0x83,0xec,0x28,0x53,0x55,0x56},producer_enter_50,-1},
 {0x5532f0,6,0,{0x83,0xec,0x28,0x53,0x55,0x56},producer_enter_51,-1},
 {0x547d80,8,8,{0x83,0xec,0x24,0xa1,0x88,0x1f,0x6e,0},producer_enter_52,-1},
 {0x58f890,6,0,{0x83,0xec,8,0x53,0x8b,0xd9},producer_enter_53,-1},
 {0x58f9c0,5,8,{0xa1,0x2c,0x48,0x6c,0},producer_enter_54,-1},
 {0x58f750,5,8,{0x53,0x8b,0x5c,0x24,0x0c},producer_enter_55,-1},
 {0x58d370,8,12,{0x51,0x56,0x8b,0xf1,0x8d,0x54,0x24,0x04},producer_enter_56,-1},
 {0x580a90,7,12,{0x83,0xec,0x30,0x53,0x55,0x8b,0xe9},producer_enter_57,13},
 {0x57fe10,7,12,{0x83,0xec,0x20,0x53,0x55,0x56,0x57},producer_enter_58,14},
 {0x581200,6,20,{0x83,0xec,0x18,0x53,0x55,0x56},producer_enter_59,15},
 {0x580260,8,12,{0x83,0xec,0x28,0xa1,0x50,0x14,0x5f,0x00},producer_enter_60,16}
};
static struct Surface {u32 object,id,pixels,width,height,stride,dirty,sampled;} surfaces[MAX_SURFACES];
static struct Frame {u32 sp,tag,caller,ecx,edx,args[6],primitive,scratch,owner,bar[6],storage_call,storage_canvas,copy_order_id,lifetime_id,lifetime_parent,hud_copy_route,compact_effect_rows;u8* record;} frames[MAX_FRAMES];
static HANDLE file;
static u8* continuous_map;
static u32 continuous_resident;

static int continuous_init(void);
static int continuous_equal(const u8*,const u8*,u32);
static int continuous_write(const void*,u32);
static int continuous_append_raster_reference(u32*,u32,u32,u32);
static u8* continuous_payload(u32);
static void continuous_cancel(void);
static void continuous_failure(u32,u32);
static int continuous_defer(u32*,const void*,u32);
static int continuous_return(void);
static void continuous_mark_entry(void);
static void continuous_mark_screen(int);
static void sao_capture(u32);
static void continuous_order_lines_frame(void);
static void sao_close(void);
/* Batch observation owns a separate heap; canvas guard pages include the
 * original allocation metadata and must never be relaxed for observer buffers. */
static HANDLE producer_record_heap;
static HANDLE producer_heap(void){return producer_record_heap?producer_record_heap:GetProcessHeap();}
static char directory[220];
static u32 enabled,stopped,sequence,bytes,next_id,oracle,oracle_bytes,queue,limit,depth,failures;
static u32 minimap_owned,minimap_pace,whole_update_capture;
static u32 session_producers;
static void session_producers_poll(void);
static int extended_stream(void){return session_producers||whole_update_capture||limit>16;}
static u32 producer_byte_budget(void){return (session_producers||whole_update_capture)?MNM_PRODUCER_V4_MAX_BYTES:limit>16?MNM_PRODUCER_MAX_BYTES:minimap_owned?MNM_PRODUCER_V2_MAX_BYTES:MNM_PRODUCER_MAX_BYTES;}
static u32 oracle_byte_limit=1024u*1024u*1024u;
/* Diagnostic storage policy, not an original engine limit. Stay within u32. */
static int oracle_configure(const char* number,u32 n){
 if(!n||n>4)return 0;u32 mib=0;
 for(u32 i=0;i<n;++i){if(number[i]<'0'||number[i]>'9')return 0;mib=mib*10+number[i]-'0';}
 if(!mib||mib>3072)return 0;oracle_byte_limit=mib*1024u*1024u;return 1;
}
static u32 get(const void* p){const u8* b=p;return b[0]|(u32)b[1]<<8|(u32)b[2]<<16|(u32)b[3]<<24;}
static void put(void* p,u32 v){u8* b=p;b[0]=v;b[1]=v>>8;b[2]=v>>16;b[3]=v>>24;}
#include "world_source_copy.h"
static void copy(void* d,const void* s,u32 n){mnm_world_source_copy(d,s,n,continuous_map!=0);}
static void zero(void* p,u32 n){u8* b=p;while(n--)*b++=0;}
static u32 continuous_region_queries;
API u32 WIN GetCurrentThreadId(void);
#include "producer_trace_guard.h"
static u32 producer_record_budget(void){return (session_producers||whole_update_capture)?MNM_PRODUCER_V4_MAX_RECORDS:limit>16?(producer_trace_mode?MNM_PRODUCER_V3_TRACE_MAX_RECORDS:MNM_PRODUCER_V3_MAX_RECORDS):minimap_owned?MNM_PRODUCER_V2_MAX_RECORDS:MNM_PRODUCER_MAX_RECORDS;}

static u32 producer_uncached_region_query(u32 p,u32* m){if(continuous_map)++continuous_region_queries;return VirtualQuery((void*)p,m,28);}
#define MNM_WORLD_REGION_QUERY(p,m) producer_uncached_region_query(p,m)
#include "world_source_epoch.h"
static struct MnmWorldSourceRegions continuous_source_regions;
static u32 continuous_source_region_owner;
static void producer_source_region_begin(u32 owner);
static void producer_source_region_end(void);
static u32 producer_region_query(u32 p,u32* m){
 return mnm_world_source_epoch_query(&continuous_source_regions,&continuous_source_region_owner,GetCurrentThreadId(),p,m);
}
#define MNM_REGION_QUERY(p,m) producer_region_query(p,m)
#include "readable_extent.h"
static int readable(u32 p,u32 n){return mnm_readable_extent(p,n,0);}
static int write(HANDLE f,const void* p,u32 n){u32 at=0;while(at<n){u32 done=0;if(!WriteFile(f,(const u8*)p+at,n-at,&done,0)||!done||done>n-at)return 0;at+=done;}return 1;}
static void path(char* out,const char* name,u32 number,const char* suffix){u32 i=0;while(directory[i]){out[i]=directory[i];++i;}out[i++]='\\';while(*name)out[i++]=*name++;for(u32 d=1000;d;d/=10)out[i++]=(char)('0'+number/d%10);while(*suffix)out[i++]=*suffix++;out[i]=0;}
/* V3 guarded writes are bounded and flushed at protocol barriers. Keep the
 * storage on the private producer heap, outside protected original heap pages. */
static u8* journal_buffer;static u32 journal_used,journal_failed;
static int journal_flush(void){if(continuous_map)return !journal_failed;if(!journal_used)return !journal_failed;if(!file||!write(file,journal_buffer,journal_used)){journal_failed=1;stopped=1;return 0;}journal_used=0;return 1;}
static int journal_write(const void* data,u32 n){
 if(continuous_map)return continuous_write(data,n);
 if(!extended_stream())return write(file,data,n);
 if(journal_failed)return 0;
 if(!journal_buffer){journal_buffer=HeapAlloc(producer_heap(),0,65536);if(!journal_buffer){journal_failed=1;return 0;}}
 const u8* p=data;while(n){u32 count=65536-journal_used;if(count>n)count=n;copy(journal_buffer+journal_used,p,count);journal_used+=count;p+=count;n-=count;if(journal_used==65536&&!journal_flush())return 0;}return 1;
}
int canvas_producers_continuous(void){return continuous_map!=0;}
static void publication_close(void);
static void drawing_update_points_close(void);
static void storage_transitions_close(void);
static void producer_initial_history_close(void);
static void copy_order_close(void);
static void primitive_lifetimes_close(void);
static void caller_state_close(void);
static void terrain_profile_close(void);
void canvas_producers_close(void){PRODUCER_TRACE_SCOPE;terrain_profile_close();sao_close();producer_initial_history_close();primitive_lifetimes_close();copy_order_close();caller_state_close();storage_transitions_close();drawing_update_points_close();continuous_failure(1,(u32)__builtin_return_address(0));publication_close();continuous_cancel();glyph_live_close();if(file){journal_flush();CloseHandle(file);file=0;}stopped=1;}
static void emit_raw(u32* r,const void* payload,u32 n){if((!file&&!continuous_map)||stopped)return;if(continuous_map){int deferred=continuous_defer(r,payload,n);if(deferred){if(deferred<0)canvas_producers_close();return;}}if(continuous_map && r[2]==MNM_PRODUCER_CHECKPOINT)r[14]=++oracle;if(sequence>=producer_record_budget()||bytes>producer_byte_budget()-96||n>producer_byte_budget()-bytes-96){canvas_producers_close();return;}r[0]=96+n;r[1]=++sequence;r[18]=n;if(!journal_write(r,96)||(n&&!journal_write(payload,n))){continuous_failure(2,r[2]);canvas_producers_close();return;}bytes+=96+n;}
/* Source payloads belong to the private producer heap or the current
 * WRITING slot. The original frame address is only a local index. */
static struct SourcePacket {
 u32 sequence,kind,tag,size,hash,original_frame,next,palette_key;
 u8* data;
} source_packets[MNM_PRODUCER_V4_SOURCES];
#include "../../protocols/include/mnm/world_continuous_checksum.h"
#include "world_packet_palette_index.h"
#include "palette_observation.h"
#include "font_observation.h"
void canvas_palette_close(void){pal_close();fdc_close();}
static u32 source_packet_count,source_packet_bytes;
static u32 continuous_source_heads[1024];
static int continuous_palette_index,continuous_palette_index_compare;
static const struct SourcePacket* emit_unlocked(u32* r,const void* payload,u32 n,u32 world_thread){
 if(!extended_stream()||(r[2]!=8&&r[2]!=9)||!n){emit_raw(r,payload,n);return 0;}
 const u8* data=payload;u32 hash=2166136261u;u32 original_frame=continuous_map?get((u8*)r+96+n):0;
 if(!continuous_map)for(u32 i=0;i<n;++i)hash=(hash^data[i])*16777619u;
 struct SourcePacket* source=0;
 const u32 palette_key=continuous_map&&continuous_palette_index&&r[2]==9&&r[17]==1&&
     r[20]==512&&n>=512&&r[19]==n-512?mnm_world_palette_key(data+r[19]):0;
 const u32 bucket=mnm_world_source_bucket(original_frame,palette_key);
 u32 cursor=continuous_map?continuous_source_heads[bucket]:source_packet_count?1:0;
 while(cursor){
  struct SourcePacket* s=source_packets+cursor-1;
  cursor=continuous_map?s->next:cursor<source_packet_count?cursor+1:0;
  if(s->kind!=r[2]||s->tag!=r[17]||s->size!=n)continue;
  if(continuous_map?(s->original_frame!=original_frame||s->palette_key!=palette_key):s->hash!=hash)continue;
  if(continuous_map){if(continuous_equal(s->data+r[19],data+r[19],r[20])&&continuous_equal(s->data,data,r[19])){source=s;break;}}
  else{u32 j=0;while(j<n&&s->data[j]==data[j])++j;if(j==n){source=s;break;}}}
 if(continuous_map){if(source)hash=source->hash;else hash=mnm_cont_crc32c(data,n);put((u8*)r+96+n,hash);}
 if(source && world_thread && r[2]==MNM_PRODUCER_RASTER &&
    continuous_append_raster_reference(r,source->sequence,n,world_thread))return source;
 if(!source&&source_packet_count<((session_producers||whole_update_capture)?MNM_PRODUCER_V4_SOURCES:MNM_PRODUCER_V3_SOURCES)&&n<=MNM_PRODUCER_V3_SOURCE_BYTES-source_packet_bytes){
  u8* owned=continuous_map?0:HeapAlloc(producer_heap(),0,n);
  if(continuous_map||owned){
   u32 definition[24]={0};definition[2]=MNM_PRODUCER_PAYLOAD_SOURCE;definition[14]=r[2];definition[17]=r[17];definition[19]=r[19];definition[20]=r[20];
   if(continuous_map){
    emit_raw(definition,data,n);
    if(stopped)return 0;
    // Append-only payload bytes are owned by this WRITING slot until the
    // checked original return/release. No allocation or pointer crosses wire.
    owned=continuous_payload(n);
    if(!owned){canvas_producers_close();return 0;}
   }else{copy(owned,data,n);emit_raw(definition,owned,n);}
   source=source_packets+source_packet_count++;
   *source=(struct SourcePacket){definition[1],r[2],r[17],n,hash,original_frame,0,palette_key,owned};
   source_packet_bytes+=n;
   if(continuous_map){
    source->next=continuous_source_heads[bucket];
    continuous_source_heads[bucket]=source_packet_count;
   }
  }
 }
 if(!source){emit_raw(r,payload,n);return 0;} /* Cache exhaustion keeps raw input. */
 u32 wire[24];copy(wire,r,96);wire[4]=source->sequence;emit_raw(wire,0,0);
 /* Keep the producer's full canonical packet for exact batch descriptor hashes. */
 r[0]=96+n;r[1]=wire[1];r[18]=n;
 return source;
}
static u32 continuous_emit_lock;
static int continuous_drain_prefix(void);
static const struct SourcePacket* emit_record(u32* r,const void* payload,u32 n,u32 world_thread){
 u32 font_frame=fdc_file&&continuous_map&&r[2]==8&&n?get((u8*)r+96+n):0;
 if(!continuous_map)return emit_unlocked(r,payload,n,0);
 while(__sync_lock_test_and_set(&continuous_emit_lock,1)){}
 if(!continuous_drain_prefix()){canvas_producers_close();__sync_lock_release(&continuous_emit_lock);return 0;}
 const struct SourcePacket* source=emit_unlocked(r,payload,n,world_thread);
 fdc_glyph(r,payload,n,font_frame);
 __sync_lock_release(&continuous_emit_lock);
 return source;
}
static void emit(u32* r,const void* payload,u32 n){emit_record(r,payload,n,0);}
static void fail(u32 why,u32 detail){continuous_failure(100+why,detail);++failures;u32 r[24]={0};r[2]=MNM_PRODUCER_FAILURE;r[14]=why;r[15]=detail;emit(r,0,0);}
static struct Surface* object(u32 p){for(u32 i=0;i<MAX_SURFACES;++i)if(surfaces[i].object==p&&p)return surfaces+i;return 0;}
static struct Surface* bound(void){u32 p=get((void*)0x658174);for(u32 i=0;i<MAX_SURFACES;++i)if(surfaces[i].object&&surfaces[i].pixels==p&&p)return surfaces+i;return 0;}
#include "drawing_storage_transitions.h"
static void extent(u32* r,struct Surface* s){if(s){r[3]=s->id;r[5]=s->width;r[6]=s->height;r[7]=s->stride;}}
static void clip(u32* r){r[10]=get((void*)0x6e0008);r[11]=get((void*)0x6cbb6c);r[12]=get((void*)0x6a49b8);r[13]=get((void*)0x656618);}
/* Bounded refusal-only source metadata. It never clears the failure or reads
 * destination pixels. Missing/exhausted records grant no admission credit. */
static int colour_diagnostic_readable(struct Surface* s,u32 p,u32 n){
 if(!s)return 0;
 if((unsigned long long)p<(unsigned long long)s->pixels+(unsigned long long)s->stride*s->height*2 &&
           (unsigned long long)s->pixels<(unsigned long long)p+n)return 0;
 return readable(p,n);
}
static u32 colour_refusal_count;
static void colour_refuse(const struct Frame* f,u32 reason){
 if(colour_refusal_count<32){
  u32 r[48];zero(r,sizeof(r));copy(r,"MNMCRF01",8);r[2]=1;r[3]=192;r[4]=reason;
  r[5]=sequence;r[6]=failures+1;r[7]=f->caller;r[8]=f->ecx;
  r[9]=get((void*)0x658174);r[10]=get((void*)0x6e1f88);
  struct Surface* s=bound();r[11]=s?s->id:0;
  r[12]=get((void*)0x6e0008);r[13]=get((void*)0x6cbb6c);
  r[14]=get((void*)0x6a49b8);r[15]=get((void*)0x656618);
  r[16]=f->args[0];r[17]=f->args[1];r[18]=producer_trace_mode;
  if(colour_diagnostic_readable(s,f->ecx,22)){
   r[19]|=1;copy(r+20,(void*)f->ecx,22);u32 plane=get((void*)(f->ecx+18));
   if(plane&&reason!=9&&colour_diagnostic_readable(s,plane,36)){r[19]|=2;copy(r+26,(void*)plane,36);}
  }
  r[35]=queue;r[36]=GetCurrentThreadId();char name[260];
  path(name,"producer-colour-refusal-",colour_refusal_count++,".bin");
  HANDLE out=CreateFileA(name,0x40000000,0,0,1,0x80,0);
  if(out!=(HANDLE)-1){write(out,r,192);CloseHandle(out);}
 }
 fail(18,52);
}
static void checkpoint(struct Surface* s,u32 reason){
 if(!s||!s->pixels||!s->dirty||s->dirty==s->sampled)return;
 if(!s->width||s->width>2048||!s->height||s->height>2048||s->stride<s->width||s->stride>4096){fail(10,s->id);return;}
 u32 n=s->width*s->height*2;
 if(session_producers){s->sampled=s->dirty;u32 r[24]={0};r[2]=MNM_PRODUCER_CHECKPOINT;extent(r,s);r[14]=++oracle;r[15]=reason;r[16]=queue;emit(r,0,0);return;}
 if(continuous_map){s->sampled=s->dirty;u32 r[24]={0};r[2]=MNM_PRODUCER_CHECKPOINT;extent(r,s);r[14]=oracle;r[15]=reason;r[16]=queue;emit(r,0,0);return;}
 /* Metadata-only checkpoints above never consume compatibility pixels. */
 if(oracle>=9999||oracle_bytes>oracle_byte_limit||n>oracle_byte_limit-oracle_bytes){fail(11,s->id);return;}
 if(!readable(s->pixels,s->stride*s->height*2)){fail(10,s->id);return;}
 char name[260];path(name,"producer-oracle-",++oracle,".565");HANDLE f=CreateFileA(name,0x40000000,0,0,1,0x80,0);
 if(f==(HANDLE)-1){fail(12,s->id);return;}
 int okay=1;if(s->stride==s->width)okay=write(f,(void*)s->pixels,n);else for(u32 y=0;y<s->height;++y)if(!write(f,(void*)(s->pixels+y*s->stride*2),s->width*2)){okay=0;break;}if(!CloseHandle(f))okay=0;
 if(!okay){fail(13,s->id);return;}oracle_bytes+=n;s->sampled=s->dirty;
 u32 r[24]={0};r[2]=MNM_PRODUCER_CHECKPOINT;extent(r,s);r[14]=oracle;r[15]=reason;r[16]=queue;emit(r,0,0);if(!journal_flush()){canvas_producers_close();ExitProcess(95);}
}
static struct Surface* map_destination(u32 p){u32 base=get((void*)(p+0xdf));for(u32 i=0;i<MAX_SURFACES;++i)if(surfaces[i].object&&surfaces[i].pixels==base)return surfaces+i;return 0;}
static int point(u8* out,u32* count,struct Surface* dst,i32 x,i32 y,u32 colour){if(*count>=16384)return 0;long long offset=(long long)y*dst->stride+x;if(offset<0||offset>=(long long)dst->stride*dst->height||(u32)offset%dst->stride>=dst->width)return 0;u8* p=out+96+(*count)++*12;put(p,(u32)offset%dst->stride);put(p+4,(u32)offset/dst->stride);put(p+8,colour&0xffff);return 1;}
#include "vertical_bar_trace.h"
static i32 wrap(i32 x,u32 size){i32 n=x%(i32)size;return n<0?n+(i32)size:n;}
static u8* map_points(const struct Frame* f){
 u32 p=f->ecx,tag=f->tag;if(!readable(p,0x6208)){fail(32,tag);return 0;}struct Surface* dst=map_destination(p);u32 w=get((void*)0x6c5494),h=get((void*)0x6c5498);if(!dst||!w||w>256||!h||h>256||get((void*)(p+0xc5))||get((void*)0x6e1f88)){fail(33,tag);return 0;}
 u8* out=HeapAlloc(producer_heap(),0,96+16384*12);if(!out){fail(7,tag);return 0;}zero(out,96);u32* r=(u32*)out;r[2]=MNM_PRODUCER_POINTS;extent(r,dst);r[22]=f->caller;u32 count=0;int okay=1;i32 ox=(i32)get((void*)(p+0xf7)),oy=(i32)get((void*)(p+0xfb)),cx=(i32)get((void*)(p+0x61a1)),cy=(i32)get((void*)(p+0x61a5));
 if(tag==46){u32 rect=get((void*)0x6c482c);if(!readable(rect,16))okay=0;else{ i32 a=(i32)get((void*)(p+0x103))/2,b=(i32)get((void*)(p+0x107))/2,sw=((i32)get((void*)(rect+8))-(i32)get((void*)rect))/128+1,sh=((i32)get((void*)(rect+12))-(i32)get((void*)(rect+4)))/64;for(u32 corner=0;corner<4;++corner){i32 vx=(i32)get((void*)(p+0x6121+corner*8)),vy=(i32)get((void*)(p+0x6125+corner*8));i32 x=(a+b)/2-vx*sw*2,y=(a+b)/2-1-vy*sh+(vy<0);for(u32 n=0;n<4;++n){okay&=point(out,&count,dst,ox+x-b+(i32)n*vx,oy+y,0x400);okay&=point(out,&count,dst,ox+x-b,oy+y+(i32)n*vy,0x400);}}}}
 else if(tag==47){u32 index=f->args[2];if(index>1024||!readable(p+0xcb+index*2,2))okay=0;else{i32 u=wrap((i32)f->args[0]+(i32)(w/2)-cx,w),v=wrap((i32)f->args[1]+(i32)(h/2)-cy,h);u32 colour=*(u16*)(p+0xcb+index*2);i32 x=ox+u-v,y=oy+(u+v)/2;if(f->args[3]&&get((void*)(p+0x6141))){const i32 dx[8]={-1,2,1,0,0,1,2,-1},dy[8]={-1,-1,0,0,1,1,2,2};for(u32 k=0;k<8;++k)okay&=point(out,&count,dst,x+dx[k],y+dy[k],colour);}else{const i32 dx[4]={0,1,0,1},dy[4]={0,0,1,1};for(u32 k=0;k<4;++k)okay&=point(out,&count,dst,x+dx[k],y+dy[k],colour);}}}
 else{u32 begin=get((void*)(p+0x614d)),end=get((void*)(p+0x6151));if(end<begin||(end-begin)%12||(end-begin)/12>1024||(!readable(begin,end-begin)&&begin!=end))okay=0;else for(u32 n=begin;n<end;n+=12){i32 rawx=(i32)get((void*)n),rawy=(i32)get((void*)(n+4));u32 z=get((void*)(n+8));if(rawy<0||rawy>=128||z/2>=32){okay=0;break;}u32 state=get((void*)0x6c5c5c)+get((void*)(0x6cb942+(u32)rawy*4))+get((void*)(0x6cb8c2+(z/2)*4))+(u32)rawx;if(!readable(state,1)){okay=0;break;}if((i32)(signed char)*(u8*)state==(i32)get((void*)0x5e18f0)&&get((void*)0x5e1404))continue;i32 u=wrap(rawx+(i32)(w/2)-cx,w),v=wrap(rawy+(i32)(h/2)-cy,h),x=ox+u-v,y=oy+(u+v)/2;const i32 dx[13]={-1,0,1,2,-2,-2,0,2,2,-2,-1,0,1},dy[13]={-2,-2,-2,-1,-1,0,0,0,1,1,2,2,2};for(u32 k=0;k<13;++k)okay&=point(out,&count,dst,x+dx[k],y+dy[k],0xfc00);}}
 if(!okay){HeapFree(producer_heap(),0,out);fail(34,tag);return 0;}r[14]=count;r[18]=count*12;r[0]=96+r[18];return out;
}
#include "minimap_row_diagnostic.h"
#include "minimap_marker_row.h"
static int minimap_read_marker_row(void* context,unsigned address,unsigned* value){
 (void)context;if(!readable(address,4))return 0;*value=get((void*)address);return 1;
}
static u8* owned_map_overlay(const struct Frame* f){
 u32 p=f->ecx,tag=f->tag;if(!readable(p,0x620b)){fail(32,tag);return 0;}
 struct Surface* dst=map_destination(p);u32 w=get((void*)0x6c5494),h=get((void*)0x6c5498);
 if(!dst||!w||w>256||!h||h>256||get((void*)(p+0xc5))>3||get((void*)0x6e1f88)>1){fail(33,tag);return 0;}
 u32 meta[37]={0};meta[0]=tag==47?0:tag==48?1:2;meta[1]=w;meta[2]=h;
 meta[3]=get((void*)(p+0x61a1));meta[4]=get((void*)(p+0x61a5));meta[5]=get((void*)(p+0x103));meta[6]=get((void*)(p+0x107));
 if(meta[3]>=w||meta[4]>=h||meta[5]>256||meta[6]>256){fail(34,tag);return 0;}
 meta[7]=get((void*)(p+0xf7));meta[8]=get((void*)(p+0xfb));meta[9]=get((void*)(p+0xc5));meta[10]=get((void*)0x6e1f88);meta[11]=get((void*)0x5e1404)!=0;meta[12]=get((void*)(p+0x6141))!=0;
 u32 begin=0,end=0;
 if(meta[0]==0){for(u32 i=0;i<4;++i)meta[13+i]=f->args[i];if(meta[15]>=9){fail(34,tag);return 0;}for(u32 i=0;i<9;++i)meta[28+i]=*(u16*)(p+0xcb+i*2);}
 else if(meta[0]==1){begin=get((void*)(p+0x614d));end=get((void*)(p+0x6151));if(end<begin||(end-begin)%12||(end-begin)/12>1024||(begin!=end&&!readable(begin,end-begin))){fail(34,tag);return 0;}meta[17]=(end-begin)/12;
 }else{
  const u32 rect=get((void*)0x6c482c);
  if(!readable(rect,16)){fail(37,tag);return 0;}
  meta[MNM_MINIMAP_CAMERA_BORDER_WORD]=!get((void*)(p+0x6207));
  meta[18]=get((void*)(rect+8))-get((void*)rect);
  meta[19]=get((void*)(rect+12))-get((void*)(rect+4));
  for(u32 i=0;i<8;++i)meta[20+i]=get((void*)(p+0x6121+i*4));
 }
 u32 n=148+meta[17]*12;u8* out=HeapAlloc(producer_heap(),0,96+n);if(!out){fail(7,tag);return 0;}zero(out,96);u32* r=(u32*)out;r[0]=96+n;r[2]=MNM_PRODUCER_OWNED_MINIMAP;r[17]=meta[0]==2?(tag==46?0:tag==49?1:tag==50?2:3):0;r[18]=n;r[22]=f->caller;extent(r,dst);copy(out+96,meta,148);
 for(u32 i=0;i<meta[17];++i){u32 x=get((void*)(begin+i*12)),y=get((void*)(begin+i*12+4)),z=get((void*)(begin+i*12+8));if(x>=w||y>=h||y>=128||z/2>=32){HeapFree(producer_heap(),0,out);fail(34,tag);return 0;}u32 state=get((void*)0x6c5c5c)+get((void*)(0x6cb942+y*4))+get((void*)(0x6cb8c2+(z/2)*4))+x;if(!readable(state,1)){HeapFree(producer_heap(),0,out);fail(34,tag);return 0;}u32 hidden=(i32)(signed char)*(u8*)state==(i32)get((void*)0x5e18f0);
  if(!meta[11]||!hidden){i32 u=wrap((i32)x+(i32)(w/2)-(i32)meta[3],w),v=wrap((i32)y+(i32)(h/2)-(i32)meta[4],h),old=u;
   if(meta[9]==1){u=v;v=(i32)meta[5]-old;}else if(meta[9]==2){u=(i32)meta[5]-u;v=(i32)meta[6]-v;}else if(meta[9]==3){u=(i32)meta[6]-v;v=old;}
   i32 row=(u+v)/2;u32 rows=get((void*)(p+0xf3));
   long long entry,expected;
   if(!mnm_minimap_marker_row(rows,row,dst->pixels,dst->stride,get((void*)(p+0xeb)),(i32)meta[7],(i32)meta[8],minimap_read_marker_row,0,&entry,&expected)){
    minimap_row_refusal(f,dst,meta,i,row,0,entry,expected);HeapFree(producer_heap(),0,out);fail(36,tag);return 0;
   }
  }
  put(out+244+i*12,x);put(out+248+i*12,y);put(out+252+i*12,hidden);}
 return out;
}
static u8* continuous_raster_scratch;
static u32 continuous_raster_capacity,continuous_raster_lock;
static void raster_release(u8* p){
 if(p==continuous_raster_scratch){__sync_lock_release(&continuous_raster_lock);return;}
 HeapFree(producer_heap(),0,p);
}
struct TerrainProbeSample;
enum { TERRAIN_REQUEST, TERRAIN_REQUEST_END, TERRAIN_EMIT, TERRAIN_DONE,
       TERRAIN_SPRITE, TERRAIN_SPRITE_END, TERRAIN_LOOKUP, TERRAIN_PACK, TERRAIN_PACK_END,
       TERRAIN_VALIDATION, TERRAIN_VALIDATION_END, TERRAIN_WORKSPACE, TERRAIN_WORKSPACE_END,
       TERRAIN_MARKS };
static inline void terrain_probe_mark(struct TerrainProbeSample* sample,u32 mark);
static int continuous_palette_sse2, continuous_sprite_sse2;
static int continuous_terrain_fused,continuous_terrain_validation_reuse;
static u8* request(const struct Frame* f,struct TerrainProbeSample* terrain){
 u32 r[24]={0};r[22]=f->caller;u32 tag=f->tag;
 if(tag>=46 && tag<=51)return minimap_owned?owned_map_overlay(f):map_points(f);
 if(tag==3){r[2]=MNM_PRODUCER_BIND;struct Surface* s=0;for(u32 i=0;i<MAX_SURFACES;++i)if(surfaces[i].object&&surfaces[i].pixels==f->ecx){s=surfaces+i;break;}if(!s){fail(1,f->caller);return 0;}extent(r,s);r[7]=f->edx;r[14]=f->args[0];}
 else if(tag==4){r[2]=MNM_PRODUCER_CLIP;r[10]=f->edx;r[11]=f->ecx;r[12]=f->args[0];r[13]=f->args[1];}
 else if(tag==5||tag==6){r[2]=MNM_PRODUCER_FILL;struct Surface* s=object(f->ecx);if(!s){fail(2,f->caller);return 0;}extent(r,s);r[14]=f->args[tag==5?0:1]&0xffff;if(tag==5){r[12]=s->width;r[13]=s->height;}else{if(!readable(f->args[0],16)){fail(3,tag);return 0;}for(u32 i=0;i<4;++i)r[10+i]=get((void*)(f->args[0]+i*4));}}
 else if(tag==7||tag==8){r[2]=MNM_PRODUCER_COPY;struct Surface* src=object(f->ecx),*dst=object(f->args[0]);if(!src||!dst){fail(4,f->caller);return 0;}extent(r,dst);r[4]=src->id;r[8]=f->args[1];r[9]=f->args[2];r[12]=src->width;r[13]=src->height;r[14]=tag==8?get((void*)(f->ecx+44))&0xffff:0xffffffff;checkpoint(src,1);}
 else if(tag==41){
  struct Surface* src=object(f->ecx),*dst=object(f->args[0]);if(!src||!dst||!readable(f->args[1],16)||!readable(f->args[2],16)){fail(26,tag);return 0;}r[2]=MNM_PRODUCER_COPY;extent(r,dst);r[4]=src->id;for(u32 i=0;i<4;++i)r[10+i]=get((void*)(f->args[1]+i*4));r[8]=get((void*)f->args[2]);r[9]=get((void*)(f->args[2]+4));
  u32 dw=get((void*)(f->args[2]+8))-r[8],dh=get((void*)(f->args[2]+12))-r[9];
  if(dw!=r[12]-r[10]||dh!=r[13]-r[11]){
   if(!continuous_map||!continuous_resident||get((void*)0x6e1f88)||!GetModuleHandleA("MnmDraw.dll")){fail(27,tag);return 0;}
   r[15]=dw;r[16]=dh;r[23]=MNM_PRODUCER_NATIVE_COPY_STRETCH;
  }
  r[14]=get((void*)(f->ecx+44))&0xffff;checkpoint(src,1);
 }
 else if(tag==45){
  if(!readable(f->ecx,0x61cd)){fail(29,tag);return 0;}u32 cells=get((void*)(f->ecx+0x29));if(!cells)return 0;
  u32 base=get((void*)(f->ecx+0xdf)),first=get((void*)(f->ecx+0xe7));struct Surface* dst=0;for(u32 i=0;i<MAX_SURFACES;++i)if(surfaces[i].object&&surfaces[i].pixels==base){dst=surfaces+i;break;}u32 w=get((void*)(f->ecx+0x6199)),h=get((void*)(f->ecx+0x619d)),fog=get((void*)0x5e1404);struct Surface* src=object(f->ecx+0x61a9);
  u32 bad=(!dst?1:0)|(!w||w>256||w%2?2:0)|(!h||h>256?4:0)|(!readable(cells,w*h*16)?8:0)|(get((void*)(f->ecx+0xc5))>(minimap_owned?3u:0u)?16:0)|(!src&&fog?32:0)|(dst&&get((void*)(f->ecx+0xeb))!=dst->stride?64:0)|(first<base||(first-base)%2?128:0)|(dst&&!dst->stride?256:0);if(bad){fail(30,bad);return 0;}
  r[16]=get((void*)(f->ecx+0xc5));r[2]=MNM_PRODUCER_MINIMAP;r[4]=src?src->id:0;r[14]=w;r[15]=h;r[17]=fog!=0;r[10]=get((void*)(f->ecx+0x61a1));r[11]=get((void*)(f->ecx+0x61a5));extent(r,dst);u32 offset=(first-base)/2;r[8]=offset%dst->stride;r[9]=offset/dst->stride;r[18]=w*h*3;r[0]=96+r[18];u8* out=HeapAlloc(producer_heap(),0,r[0]);if(!out){fail(7,tag);return 0;}copy(out,r,96);u32 state_base=0,state_end=0;for(u32 i=0;i<w*h;++i){out[96+i*3]=*(u8*)(cells+i*16+12);out[97+i*3]=*(u8*)(cells+i*16+13);u32 state=get((void*)(cells+i*16+8));if(fog&&!(continuous_map?mnm_readable_refresh_window(state,1,&state_base,&state_end):readable(state,1))){HeapFree(producer_heap(),0,out);fail(31,tag);return 0;}out[98+i*3]=fog&&(i32)(signed char)*(u8*)state==(i32)get((void*)0x5e18f0);}return out;
 }
 else if(tag==44){struct Surface* dst=object(f->ecx);if(!dst){fail(28,tag);return 0;}r[2]=MNM_PRODUCER_FADE;extent(r,dst);r[14]=get((void*)0x6e1f88);}
 else if(tag==9||tag==35||tag==40){r[2]=tag==9?MNM_PRODUCER_JPEG:MNM_PRODUCER_BMP;struct Surface* s=object(f->ecx);if(!s){fail(5,f->caller);return 0;}extent(r,s);r[14]=get((void*)0x6e1f88);if(tag==35){r[8]=f->args[1];r[9]=f->args[2];}u32 n=0;while(n<1024&&readable(f->args[0]+n,1)&&*(u8*)(f->args[0]+n))++n;if(n==1024||!readable(f->args[0]+n,1)){fail(6,tag);return 0;}u8* out=HeapAlloc(producer_heap(),0,96+n+1);if(!out){fail(7,tag);return 0;}r[0]=96+n+1;r[18]=n+1;copy(out,r,96);copy(out+96,(void*)f->args[0],n+1);return out;}
 else if(tag==32||tag==33||(tag>=37&&tag<=39)||tag==42||tag==43){
  struct Surface* src=object(f->ecx),*dst=object(f->args[0]);if(!src||!dst||!readable(f->args[1],16)){fail(22,tag);return 0;}r[2]=MNM_PRODUCER_COPY;extent(r,dst);r[4]=src->id;r[8]=f->args[2];r[9]=f->args[3];for(u32 i=0;i<4;++i)r[10+i]=get((void*)(f->args[1]+i*4));r[14]=tag==38||tag==39||tag==42?get((void*)(f->ecx+44))&0xffff:0xffffffff;checkpoint(src,1);
 }
 else if(tag==31||tag==56){
  struct Surface* dst=object(f->ecx);u32 obj=f->args[0];if(!dst||!readable(obj,8)){fail(23,tag);return 0;}u32 info=get((void*)obj),pixels=get((void*)(obj+4));if(!readable(info,40)){fail(23,tag);return 0;}u32 w=get((void*)(info+4)),h=get((void*)(info+8)),bits=*(u16*)(info+14);if(get((void*)info)!=40||*(u16*)(info+12)!=1||get((void*)(info+16))||!w||w>2048||!h||h>2048||(bits!=1&&bits!=4&&bits!=8&&bits!=24)){fail(24,tag);return 0;}u32 palette=bits==24?0:(1u<<bits)*4,n=((w*bits+31)/32)*4*h;if(n>2097152||!readable(info,40+palette)||!readable(pixels,n)){fail(25,tag);return 0;}r[2]=MNM_PRODUCER_DIB;extent(r,dst);if(tag==56){r[8]=f->args[1];r[9]=f->args[2];}r[14]=bits==24?1:0;r[19]=40+palette;r[20]=n;r[18]=r[19]+n;r[0]=96+r[18];u8* out=HeapAlloc(producer_heap(),0,r[0]);if(!out){fail(7,tag);return 0;}copy(out,r,96);copy(out+96,(void*)info,r[19]);copy(out+96+r[19],(void*)pixels,n);return out;
 }
 else if(tag==30){
  struct Surface* s=object(f->args[0]);if(!s||!readable(f->ecx,20)){fail(20,tag);return 0;}u32 source=get((void*)f->ecx),n=get((void*)(f->ecx+4)),palette=get((void*)(f->ecx+8));if(n<128||n>1048576||!readable(source,n)||!readable(palette,768)){fail(21,tag);return 0;}r[2]=MNM_PRODUCER_PCX;extent(r,s);r[14]=get((void*)(f->ecx+12));r[15]=get((void*)(f->ecx+16));r[17]=get((void*)0x6e1f88);r[19]=n;r[20]=768;r[18]=n+768;r[0]=96+r[18];u8* out=HeapAlloc(producer_heap(),0,r[0]);if(!out){fail(7,tag);return 0;}copy(out,r,96);copy(out+96,(void*)source,n);copy(out+96+n,(void*)palette,768);return out;
 }
 else if(tag>=27&&tag<=29){
  struct Surface* s=object(f->ecx);if(!s||!readable(f->args[0],16)){fail(19,tag);return 0;}r[2]=tag==27?MNM_PRODUCER_BEVEL:tag==28?MNM_PRODUCER_HALO:MNM_PRODUCER_WASH;extent(r,s);for(u32 i=0;i<4;++i)r[10+i]=get((void*)(f->args[0]+i*4));if(tag==27){u32 ox=get((void*)(f->ecx+32)),oy=get((void*)(f->ecx+36));r[10]-=ox;r[12]-=ox;r[11]-=oy;r[13]-=oy;r[14]=f->args[1];r[15]=f->args[2];r[16]=f->args[3];}r[17]=get((void*)0x6e1f88);
 }
 else if(tag==52){
  struct Surface* s=bound();u32 shape=f->ecx;
  if(!s){colour_refuse(f,1);return 0;}
  if(!readable(shape,22)){colour_refuse(f,2);return 0;}
  if(get((void*)0x6e1f88)){colour_refuse(f,3);return 0;}
  u32 mode=get((void*)shape);i32 w=(i32)get((void*)(shape+4)),h=(i32)get((void*)(shape+8));
  if(mode>3 || w<=0 || h<=0)return 0;
  u32 plane=get((void*)(shape+18));
  if(producer_trace_mode && !mode && !plane && (w>64||h>64)){
   /* Large uniform copy remains a fill. Small owned source planes and blend
    * modes use the existing bounded colour operation below. */
   if(w>2048||h>2048){colour_refuse(f,4);return 0;}
   u32 red=get((void*)(shape+12))&0xffff,green=get((void*)(shape+14))&0xffff,blue=get((void*)(shape+16))&0xffff;
   if(red>31||green>63||blue>31){colour_refuse(f,5);return 0;}
   r[2]=MNM_PRODUCER_FILL;extent(r,s);clip(r);r[14]=red<<11|green<<5|blue;
   i32 x=(i32)f->args[0],y=(i32)f->args[1];long long right=(long long)x+w,bottom=(long long)y+h;
   if(x>(i32)r[10])r[10]=(u32)x;if(y>(i32)r[11])r[11]=(u32)y;
   if(right<(i32)r[12])r[12]=(u32)right;if(bottom<(i32)r[13])r[13]=(u32)bottom;
   if((i32)r[10]>=(i32)r[12]||(i32)r[11]>=(i32)r[13])return 0;
   u8* out=HeapAlloc(producer_heap(),0,96);if(!out){fail(7,tag);return 0;}copy(out,r,96);return out;
  }
  if(w>64 || h>64){colour_refuse(f,6);return 0;}
  u32 pixels=(u32)w*(u32)h;
  if(plane && !readable(plane,pixels*6)){colour_refuse(f,7);return 0;}
  /* A pre-call source snapshot does not reproduce in-place alias ordering. */
  if(producer_trace_mode && plane &&
     (unsigned long long)plane<(unsigned long long)s->pixels+s->stride*s->height*2 &&
     (unsigned long long)s->pixels<(unsigned long long)plane+pixels*6){colour_refuse(f,9);return 0;}
  r[2]=MNM_PRODUCER_COLOUR_RECT;extent(r,s);clip(r);r[8]=f->args[0];r[9]=f->args[1];
  r[15]=mode;r[19]=w;r[20]=h;r[18]=pixels*2;r[0]=96+r[18];
  u8* out=HeapAlloc(producer_heap(),0,r[0]);if(!out){fail(7,tag);return 0;}copy(out,r,96);
  for(u32 i=0;i<pixels;++i){const u8* rgb=(const u8*)(plane?plane+i*6:shape+12);
   u32 red=rgb[0]|(u32)rgb[1]<<8,green=rgb[2]|(u32)rgb[3]<<8,blue=rgb[4]|(u32)rgb[5]<<8;
   if(red>31 || green>63 || blue>31){HeapFree(producer_heap(),0,out);colour_refuse(f,8);return 0;}
   u32 value=red<<11|green<<5|blue;out[96+i*2]=value;out[97+i*2]=value>>8;
  }return out;
 }
 else if(tag==26){
  struct Surface* s=bound();if(!s||!readable(f->ecx,20)){fail(18,tag);return 0;}r[2]=MNM_PRODUCER_RGB_ADD;extent(r,s);clip(r);r[8]=f->args[0];r[9]=f->args[1];r[14]=get((void*)0x6e1f88);u8* out=HeapAlloc(producer_heap(),0,116);if(!out){fail(7,tag);return 0;}r[0]=116;r[18]=20;copy(out,r,96);copy(out+96,(void*)f->ecx,20);return out;
 }
 else if(tag==10||hooks[tag].raster>=0){
  r[2]=tag==10?MNM_PRODUCER_FONT:MNM_PRODUCER_RASTER;struct Surface* s=bound();if(!s){fail(8,f->caller);return 0;}extent(r,s);clip(r);
  i32 producer=hooks[tag].raster;u32 frame,x,y,shade=0,ordinal=0;
  if(tag==10||tag==11||(producer>=4&&producer<=7)||producer==10||producer>=13){frame=f->ecx;x=f->edx;y=f->args[0];shade=f->args[1];ordinal=f->args[2];}
  else{frame=f->args[0];x=f->args[1];y=f->args[2];if(producer>0&&producer<4){shade=f->args[3];ordinal=f->args[4];}}
  u32 frame_base=0,frame_through=0;
  if(!(continuous_map?mnm_readable_window(frame,40,&frame_base,&frame_through):readable(frame,40))){fail(9,tag);return 0;}u32 size=get((void*)frame),indexed=get((void*)(frame+28))!=0xffffffff;
  if(size<40||size>1048576||!(continuous_map?mnm_readable_in_window(frame,size,frame_base,frame_through):readable(frame,size))){fail(14,tag);return 0;}
  if(producer==15)ordinal=0; /* Tint has RGB arguments in place of ordinal. */
  u32 row_height=get((void*)(frame+8));
  u32 amplitude=producer==7?(shade?shade:get((void*)0x5e15f8)):0;
  const int effect=producer>=13||(producer==7&&amplitude>8);
  int clipped_rows=0;
  if(effect){
   u32 fw=get((void*)(frame+4));long long left=(i32)x-(long long)(i32)get((void*)(frame+12)),top=(i32)y-(long long)(i32)get((void*)(frame+16));
   if(!extended_stream()||get((void*)0x6e1f88)||!fw||fw>2048||!row_height||row_height>2048||
      left<(-2147483647ll-1)||top<(-2147483647ll-1)||left+fw>2147483647ll||top+row_height>2147483647ll||
      (producer>=13&&(!indexed||(i32)shade< -127||(i32)shade>127))||
      ((producer==7||producer>=15)&&s->stride!=s->width)||
      (producer==7&&amplitude>16)||
      (producer==16&&(!get((void*)0x5e15f8)||get((void*)0x5e15f8)>16))||
      (producer==13&&(*(u16*)0x6e1f7c!=0xf800||*(u16*)0x6e1f7e!=0x07e0||*(u16*)0x6e1f80!=0x001f))){fail(17,tag);return 0;}
   clipped_rows=f->compact_effect_rows &&
    (producer==16 || producer==7) && row_height>2 &&
    (left<(i32)r[10] || left+fw>(i32)r[12]);
  }
  r[8]=x;r[9]=y;r[14]=producer>=13?(u32)producer-5:producer==7&&amplitude>8?12:producer==4?1:producer==5?4:producer==6?2:producer==7||producer==9?3:producer==10?5:0;r[15]=(u32)producer;r[16]=shade;r[17]=indexed;r[19]=size;
  r[20]=producer==15?524:producer==16?512+row_height*4:producer==7&&amplitude>8?row_height*4:tag==10?272:producer==7||producer==9?64:indexed?512:0;
  if(clipped_rows){
   r[14]=producer==16?MNM_WORLD_EFFECT_CLIPPED_SOURCE_ROWS:MNM_WORLD_EFFECT_CLIPPED_DESTINATION_ROWS;
   r[20]=producer==16?520:8;
  }
  if(effect&&!mnm_world_effect_raster(r[14],r[15],indexed,row_height,r[20])){fail(17,tag);return 0;}
  u32 total=96+size+r[20];u32 allocation=total+(continuous_map?4:0);u8* out;
  if(f->scratch){
   if(allocation>1048576+96+8704+4){fail(7,tag);return 0;}
   if(continuous_raster_capacity<allocation){
    if(continuous_raster_scratch)HeapFree(producer_heap(),0,continuous_raster_scratch);
    continuous_raster_scratch=HeapAlloc(producer_heap(),0,allocation);continuous_raster_capacity=continuous_raster_scratch?allocation:0;
   }
   out=continuous_raster_scratch;
  }else out=HeapAlloc(producer_heap(),0,allocation);
  if(!out){fail(7,tag);return 0;}r[0]=total;r[18]=size+r[20];copy(out,r,96);
  terrain_probe_mark(terrain,TERRAIN_SPRITE);
  if(f->scratch&&tag==16&&size>=64&&__atomic_load_n(&continuous_sprite_sse2,__ATOMIC_ACQUIRE))
   mnm_world_terrain_sprite_copy_sse2(out+96,(const u8*)frame,size);
  else copy(out+96,(void*)frame,size);
  terrain_probe_mark(terrain,TERRAIN_SPRITE_END);
  put(out+96+28,0);if(continuous_map)put(out+total,frame);
  u8* colours=out+96+size;
  if(tag==10){put(out+15*4,shade);put(out+16*4,ordinal);put(out+17*4,f->args[3]);}
  else if(r[20]==512||producer==15||producer==16){
   if(producer==0||producer==10)zero(colours,512);
   else{
    terrain_probe_mark(terrain,TERRAIN_LOOKUP);
    u32 node=get((void*)(frame+28)),node_base=frame_base,node_end=frame_through;
    if(ordinal>18)goto palette_fail;
    for(u32 i=0;i<=ordinal;++i){
     if(continuous_map){
      if(!node||node<node_base||node>node_end||12>node_end-node){
       if(!mnm_readable_window(node,12,&node_base,&node_end))goto palette_fail;
      }
     }else if(!readable(node,12))goto palette_fail;
     if(i<ordinal)node=get((void*)node);
    }
    u32 shift=get((void*)(node+4)),neutral=get((void*)(node+8));
    if(shift>7||neutral>127)goto palette_fail;
    i32 q=(i32)shade>>shift;if(q<0&&shift)++q;
    i32 table=(i32)neutral+q;u32 step=producer==2?4:2;
    if(table<0||table>254)goto palette_fail;
    u32 offset=12+(u32)table*256*step;
    if(offset>~0u-node)goto palette_fail;
    u32 palette=node+offset;
    if(!(continuous_map?mnm_readable_in_window(palette,256*step,node_base,node_end):readable(palette,256*step)))goto palette_fail;
    terrain_probe_mark(terrain,TERRAIN_PACK);
    if(continuous_map&&step==2)copy(colours,(void*)palette,512);
    else if(continuous_map&&tag==16&&step==4){
     if(__atomic_load_n(&continuous_palette_sse2,__ATOMIC_ACQUIRE))
      mnm_world_palette_pack_sse2(colours,(const u8*)palette);
     else mnm_world_palette_pack_scalar(colours,(const u8*)palette);
    }
    else for(u32 i=0;i<256;++i){colours[i*2]=*(u8*)(palette+i*step);colours[i*2+1]=*(u8*)(palette+1+i*step);}
    terrain_probe_mark(terrain,TERRAIN_PACK_END);
    pal_bind(frame,get((void*)(frame+28)),node,ordinal,(u32)table,(const u32*)out,out+96);
   }
  }
  if(producer==15){put(colours+512,f->args[2]);put(colours+516,f->args[3]);put(colours+520,f->args[4]);}
  return out;
 palette_fail:raster_release(out);fail(15,tag);return 0;
 }
 else return 0;
 u8* out=HeapAlloc(producer_heap(),0,96);if(!out){fail(7,tag);return 0;}r[0]=96;copy(out,r,96);return out;
}
#include "world_word_state.h"
#include "world_generic_state.h"
enum { TERRAIN_VALIDATION_SLOTS=256 };
static MnmWorldTerrainValidationSet terrain_validations[TERRAIN_VALIDATION_SLOTS];
#include "world_effect_prepare.h"
#include "world_rectangle_state.h"
static int effect_row_state(u8* record,u32 tag){
 u32* r=(u32*)record;
 const int compact=r[14]==MNM_WORLD_EFFECT_CLIPPED_SOURCE_ROWS || r[14]==MNM_WORLD_EFFECT_CLIPPED_DESTINATION_ROWS;
 if(!compact && r[14]!=11 && r[14]!=12)return 1;
 const int source=r[14]==11 || r[14]==MNM_WORLD_EFFECT_CLIPPED_SOURCE_ROWS;
 const u32 height=get(record+104),width=get(record+100),phase=get((void*)0x6c4830);
 const u32 amplitude=source?get((void*)0x5e15f8):r[16]?r[16]:get((void*)0x5e15f8);
 if(!amplitude||amplitude>16||height>2048)return 0;
 const i32 left=(i32)r[8]-(i32)get(record+108),top=(i32)r[9]-(i32)get(record+112);
 const int clipped=left<(i32)r[10]||(long long)left+width>(i32)r[12];
 u8* offsets=record+96+r[19]+(source?512:0);
 if(compact){
  if(!clipped)return 0;
  put(offsets,phase+(u32)top);put(offsets+4,amplitude);
  return 1;
 }
 for(u32 row=0;row<height;++row){
  const u32 sum=phase+(u32)top+row;u32 offset;
  if(clipped){i32 d=(source?(i32)amplitude:8)-(i32)(source?sum%(amplitude*2):sum&15);offset=d<0?(u32)-d:(u32)d;}
  else offset=get((void*)(source?0x5f1450+(sum%(amplitude*2))*4:0x5f14d0+(amplitude*16+sum%(amplitude*2))*4));
  if(offset>32)return 0;put(offsets+row*4,offset);
 }
 (void)tag;return 1;
}
static int raster_state(u8* record,u32 tag){
 if(!effect_row_state(record,tag)){fail(17,tag);return 0;}
u32* r=(u32*)record;if(r[2]!=MNM_PRODUCER_RASTER||r[14]!=3)return 1;u8* data=record+96+r[19];u32 phase=get((void*)0x6c4830);i32 left=(i32)r[8]-(i32)get(record+96+12),top=(i32)r[9]-(i32)get(record+96+16);u32 w=get(record+96+4);i32 producer=(i32)r[15];u32 period=16;
     if(producer==9){i32 skip=top<(i32)r[11]?(i32)r[11]-top:0;for(u32 j=0;j<16;++j)put(data+j*4,get((void*)(0x656640+((j+phase+1-(u32)skip)&15)*4)));}
     else if(left<(i32)r[10]||(long long)left+w>(i32)r[12]){for(u32 j=0;j<16;++j){i32 d=8-(i32)((j+phase)&15);put(data+j*4,d<0?-d:d);}}
     else{u32 amplitude=r[16]?r[16]:get((void*)0x5e15f8);if(!amplitude||amplitude>8||get((void*)0x5f14d0)==0x7d00){fail(17,tag);amplitude=1;}period=amplitude*2;for(u32 j=0;j<16;++j)put(data+j*4,get((void*)(0x5f14d0+(amplitude*16+(j+phase)%period)*4)));}r[16]=period;
 return 1;
}
#include "hud_copy_sites.h"
#include "drawing_copy_order.h"
#include "drawing_primitive_lifetimes.h"
static void frame_enter(u32* registers,u32 tag){
 u32* args=registers+9;struct Frame f={0};f.tag=tag;f.caller=args[0];f.ecx=registers[6];f.edx=registers[5];f.sp=(u32)args+4+(tag==100?0:hooks[tag].pop);for(u32 i=0;i<6;++i)f.args[i]=args[i+1];
 f.hud_copy_route=hud_copy_execution(&f);
 f.owner=(producer_trace_mode || f.hud_copy_route)?GetCurrentThreadId():0;
 u32* nesting=producer_trace_depth(producer_trace_mode?f.owner:0);
 primitive_lifetime_enter(&f);
 if(tag==7&&f.caller==0x46ba01)continuous_mark_screen(1);
 if(producer_trace_mode&&(tag==53||tag==55))bar_source_enter(&f);
 if(tag<=2)storage_transition_record(&f,1,0);
 if(tag!=100){f.primitive=tag==10||hooks[tag].raster>=0;if(!f.primitive||!*nesting)f.record=tag==54?bar_draw_request(&f):request(&f,0);if(f.primitive)++*nesting;}
 primitive_lifetime_record(&f,2,0,0,0);
 copy_order_record(&f,1);
 for(u32 i=0;i<MAX_FRAMES;++i)if(__sync_bool_compare_and_swap(&frames[i].sp,0,0xffffffffu)){u32 sp=f.sp;f.sp=0xffffffffu;frames[i]=f;__atomic_store_n(&frames[i].sp,sp,__ATOMIC_RELEASE);args[0]=(u32)producer_leave;if(f.hud_copy_route)__atomic_add_fetch(&hud_copy_active,1,__ATOMIC_RELEASE);return;}
 if(f.record)HeapFree(producer_heap(),0,f.record);fail(16,tag);canvas_producers_close();
}
/* The public recorder replaces the live return slot with producer_leave.
 * Only its matching active fade frame can identify the original caller. */
int canvas_producers_display_transition(const u32* slot){
 if(*slot==0x5597af)return 1;
 if(*slot!=(u32)producer_leave)return 0;
 const u32 sp=(u32)(slot+1),thread=GetCurrentThreadId();
 for(u32 i=0;i<MAX_FRAMES;++i){
  const struct Frame* f=&frames[i];
  if(__atomic_load_n(&f->sp,__ATOMIC_ACQUIRE)==sp && f->tag==44 &&
     f->ecx==0x6a49e0 && (!f->owner || f->owner==thread))return f->caller==0x5597af;
 }
 return 0;
}
static int continuous_packet_sse2;
#include "world_queue_probe.h"
static void terrain_probe_caller(void* sample,unsigned mark){
 terrain_probe_mark(sample,TERRAIN_VALIDATION+mark);
}
#include "world_producer_bypass.c"
#include "drawing_caller_state.h"
static void producer_source_region_begin(u32 owner){
 mnm_world_source_epoch_begin(&continuous_source_regions,&continuous_source_region_owner,continuous_map && continuous_resident && continuous_public_bind,owner);
}
static void producer_source_region_end(void){
 mnm_world_source_epoch_end(&continuous_source_regions,&continuous_source_region_owner);
}

#include "drawing_publication.h"
#include "drawing_source_point.h"
#define MNM_STORAGE_QUERY_RECORD(point,route,surface,storage,pitch) storage_transition_query(point,route,surface,storage,pitch)
#include "drawing_storage_point.h"
#include "drawing_update_points.h"
#include "whole_update_capture.h"
#include "owned_initial_history.h"
#include "world_terrain_reference.h"
#include "world_body_reference.h"
static int producer_enter_inner(u32* registers,u32 tag,u8* fx,struct TerrainProbeSample* terrain){
 u32 error=GetLastError();
 if(tag==10)font_trace_glyph(registers[6],registers[5],registers[10],registers[9],queue,sequence);
 if(tag==10 && glyph_live_active()){
  if(enabled && !stopped && !batch_guard_open){
   /* The normal observer return hook still publishes this glyph request and
    * completion after native RET16, preserving the resident stream ordering. */
   frame_enter(registers,tag);int handled=glyph_live_enter(registers,fx);SetLastError(error);return handled;
  }
  if(!batch_guard_open){int handled=glyph_live_enter(registers,fx);SetLastError(error);if(handled)return 1;}
 }
 if(tag>=53&&tag<=56&&!producer_trace_mode){SetLastError(error);return 0;}
 if(tag==52 && !producer_trace_mode && !(continuous_public_bind && batch_guard_open)){SetLastError(error);return 0;}
 PRODUCER_TRACE_SCOPE;
 if(enabled&&!stopped){
  const int resident_world_guard=batch_guard_open && continuous_public_bind;
  const u32 world_thread=resident_world_guard?GetCurrentThreadId():0;
  const int foreign_world_thread=resident_world_guard && world_thread!=batch_owner;
  if(foreign_world_thread){
   int copy_tag=tag==7||tag==8||tag==37||tag==38||tag==39||tag==41||tag==42||tag==43;
   struct Surface* destination=copy_tag?object((registers+9)[1]):
     (tag==1||tag==2||tag==5||tag==6||tag==9||tag==27||tag==28||tag==29||tag==32||tag==33||tag==35||tag==40||tag==44)?object(registers[6]):0;
   struct Surface* source=copy_tag?object(registers[6]):0;
   if((tag==0 && registers[6]==batch_surface->object) ||
      (tag!=0 && (!destination || destination==batch_surface)) ||
      source==batch_surface || (copy_tag&&!source)){fail(45,tag);ExitProcess(95);}
  }else if(batch_guard_open&&hooks[tag].raster<0&&tag!=4 && !(continuous_public_bind && (tag==26 || tag==52))){fail(45,tag);ExitProcess(95);}
  if(continuous_public_bind && batch_guard_open && (tag==26 || tag==52)){
   if(GetCurrentThreadId()!=batch_owner || !raster_caller((registers+9)[0],tag,registers+9)){fail(43,tag);ExitProcess(95);}
   struct Frame f={0};f.tag=tag;f.caller=(registers+9)[0];f.ecx=registers[6];f.edx=registers[5];
   for(u32 i=0;i<6;++i)f.args[i]=(registers+9)[i+1];
   u8* data=request(&f,0);if(!data && tag==52 && readable(f.ecx,22) && (get((void*)f.ecx)>3 || (i32)get((void*)(f.ecx+4))<=0 || (i32)get((void*)(f.ecx+8))<=0)){registers[7]=0;SetLastError(error);return 1;}if(!data || ((u32*)data)[2]!=(tag==26?MNM_PRODUCER_RGB_ADD:MNM_PRODUCER_COLOUR_RECT) || ((u32*)data)[3]!=batch_surface->id){fail(40,tag);ExitProcess(95);}
   MnmWorldAddState add_state;
   if(tag==26){
    const u32* r=(const u32*)data;
    MnmWorldAddInput input={(i32)get(data+96),(i32)get(data+100),(i32)f.args[0],(i32)f.args[1],
      (i32)r[10],(i32)r[11],(i32)r[12],(i32)r[13],batch_surface->stride};
    if(mnm_world_add_prepare(&input,(u32)(registers+9),&add_state)){HeapFree(producer_heap(),0,data);fail(17,tag);ExitProcess(95);}
   }
   ((u32*)data)[21]=0;emit((u32*)data,data+96,((u32*)data)[18]);HeapFree(producer_heap(),0,data);
   ++batch_surface->dirty;if(tag==26)mnm_world_add_commit(&add_state,registers);else registers[7]=0;SetLastError(error);return 1;
  }
  if(!*producer_trace_depth(producer_trace_mode?GetCurrentThreadId():0)&&((bypass_limit&&queue==bypass_queue&&bypass_completed<bypass_limit&&(tag==13||tag==14))||(raster_active()&&hooks[tag].raster>=0))){
   if(!raster_active()&&!generic_bypass_caller((registers+9)[0],tag)){fail(43,tag);ExitProcess(95);}
   if(raster_active()&&(!raster_batch_caller((registers+9)[0],tag,registers+9)||bypass_completed>=MNM_WORLD_RASTER_MAX)){u32 refusal[24]={0};refusal[2]=MNM_PRODUCER_FAILURE;refusal[14]=43;refusal[15]=tag;refusal[22]=(registers+9)[0];++failures;emit(refusal,0,0);ExitProcess(95);}
   if(raster_active()&&tag==21&&get((void*)0x5f14d0)==0x7d00){
    /* Preserve original non-drawing lazy table preparation, on a zero-size frame. */
    if(!mnm_world_effect_fx_ready(fx)){fail(17,tag);ExitProcess(95);}
    mnm_world_effect_prepare(producer_trampolines[21],0,fx);++raster_preparations;
   }
   if(raster_active()&&tag==60&&get((void*)0x5f1450)==0x7d00){
    const u32 amplitude=get((void*)0x5e15f8);if(!amplitude||amplitude>16){fail(17,tag);ExitProcess(95);}
    if(!mnm_world_effect_fx_ready(fx)){fail(17,tag);ExitProcess(95);}
    mnm_world_effect_prepare(producer_trampolines[60],1,fx);++raster_preparations;
   }
   if(continuous_map)while(__sync_lock_test_and_set(&continuous_raster_lock,1))Sleep(0);
   struct Frame f={0};f.scratch=continuous_map!=0;
   f.compact_effect_rows=continuous_map && continuous_resident && batch_guard_open && continuous_public_bind;
   u32* args=registers+9;f.tag=tag;f.caller=args[0];f.ecx=registers[6];f.edx=registers[5];for(u32 i=0;i<6;++i)f.args[i]=args[i+1];
   const u32 terrain_thread=world_thread?world_thread:
      terrain_native_row&&(tag==16||terrain_black_call(&f)||terrain_clipped_call(&f))&&batch_guard_open?GetCurrentThreadId():0;
   struct TerrainStyle* terrain_style=terrain_reference_style(&f,registers,terrain_thread);
   if(terrain_style && terrain_reference_emit(terrain_style,&f,registers,fx,terrain_thread,0,0,0)){
    __sync_lock_release(&continuous_raster_lock);SetLastError(error);return 1;
   }
   if (world_body_reference_emit(&f,registers,world_thread,fx)) {
    __sync_lock_release(&continuous_raster_lock);SetLastError(error);return 1;
   }
   terrain_probe_mark(terrain,TERRAIN_REQUEST);
   u8* data=request(&f,terrain);if(!data){fail(40,tag);ExitProcess(95);}
   terrain_probe_mark(terrain,TERRAIN_REQUEST_END);
   u32* r=(u32*)data;struct Surface* s=bound();
   if(r[2]!=MNM_PRODUCER_RASTER||(!raster_active()&&(r[14]||r[15]!=1||!r[17]))||!s||r[3]!=s->id){raster_release(data);fail(41,tag);ExitProcess(95);}
   if(!raster_active()){
    /* Selected generic callers consume AX. Admit only a nonempty fully inside
     * rectangle, whose unchanged original body returns zero. Wider clipping
     * and fallback return domains require their own original comparison. */
    long long left=(i32)r[8]-(i32)get(data+108),top=(i32)r[9]-(i32)get(data+112);
    u32 width=get(data+100),height=get(data+104);
    if(!width||!height||left<(i32)r[10]||top<(i32)r[11]||left+width>=(i32)r[12]||top+height>(i32)r[13]){raster_release(data);frame_enter(registers,tag);SetLastError(error);return 0;}
   }
   r[21]=registers[7];
   if(raster_active()){if(!raster_state(data,tag)){raster_release(data);ExitProcess(95);}r[21]=0;if(tag==12||tag==23||tag==24){long long left=(i32)r[8]-(i32)get(data+96+12);u32 w=get(data+100),h=get(data+104);r[21]=w&&h&&(left<(i32)r[10]||left+w>=(i32)r[12]);}}
   MnmWorldWordState word_state;const int word_state_ready=raster_active()&&(tag==22||tag==36);
   if(word_state_ready){
    if(r[17]){raster_release(data);fail(17,tag);ExitProcess(95);}
    /* The wire canonicalizes the palette pointer. The direct-WORD state
     * model consumes a private view with the original unindexed marker. */
    put(data+96+28,0xffffffffu);
    MnmWordBackendInput input={data+96,r[19],f.args[0],s->pixels,r[12],r[13],s->stride,
      hooks[tag].address-0x400000,(i32)r[10],(i32)r[11],(i32)f.args[1],(i32)f.args[2]};
    int refusal=mnm_world_word_prepare(&input,(const u32*)0x5f1e50,fx,&word_state);
    put(data+96+28,0);
    if(refusal){raster_release(data);fail(17,tag);ExitProcess(95);}
   }
   MnmWorldGenericState generic_state;
   const int generic_state_ready=raster_active()&&((tag>=12&&tag<=16)||tag==23||tag==24);
   if(generic_state_ready){
    const u32 family=tag==12?4:tag==23||tag==24?6:tag-13;
    MnmWorldGenericInput input={data+96,r[19],f.args[0],s->pixels,r[12],r[13],s->stride,family,r[17],
      (i32)r[10],(i32)r[11],(i32)f.args[1],(i32)f.args[2]};
    const MnmWorldGenericProbe probe={terrain_probe_caller,terrain};
    const int fused=f.scratch&&tag==16&&__atomic_load_n(&continuous_terrain_fused,__ATOMIC_ACQUIRE);
    const u32 address=input.frame_address;
    const u32 slot=((address>>4)^(address>>12))&(TERRAIN_VALIDATION_SLOTS-1);
    MnmWorldTerrainValidation* entry=0;
    if(fused&&__atomic_load_n(&continuous_terrain_validation_reuse,__ATOMIC_ACQUIRE))
     entry=mnm_world_terrain_validation_entry(terrain_validations+slot,address);
    const MnmWorldTerrainReuse reuse={entry,continuous_equal,copy};
    if(mnm_world_generic_prepare_cached(&input,(const u32*)0x5f1e50,fx,&generic_state,fused,
       terrain?&probe:0,entry?&reuse:0)){
     raster_release(data);fail(17,tag);ExitProcess(95);
    }
    r[21]=generic_state.eax;
   }
   r[1]=sequence+1;
   if(!batch_enabled&&!bypass_notify(r,hooks[tag].address)){raster_release(data);fail(42,tag);ExitProcess(95);}
   const u32 probe_source=queue_probe_capture?get(data+96+r[18]):0;
   terrain_probe_mark(terrain,TERRAIN_EMIT);
   const struct SourcePacket* source_definition=emit_record(r,data+96,r[18],foreign_world_thread?0:world_thread);
   if(terrain_style && tag==16)
    *terrain_style=(struct TerrainStyle){.source=source_definition,.frame=f.args[0],
                                        .shade=f.args[3],.palette=f.args[4]};
   if(stopped||!(batch_enabled?batch_accept(r,s,hooks[tag].address):bypass_reply(r,s,hooks[tag].address))){raster_release(data);fail(42,tag);ExitProcess(95);}
   ++s->dirty;
   if(word_state_ready)mnm_world_word_commit(&word_state,(u32*)0x5f1e50,registers,fx);
   else if(generic_state_ready)mnm_world_generic_commit(&generic_state,(u32*)0x5f1e50,registers,fx);
   else registers[7]=raster_active()?r[21]:0;
   if(queue_probe_capture){
    const int stack_frame=tag!=11&&(hooks[tag].raster<4||hooks[tag].raster==8||hooks[tag].raster==9||hooks[tag].raster==11);
    queue_probe_call(tag,f.caller,probe_source,r[8],r[9],r[16],
       stack_frame?f.args[4]:f.args[2],registers[7]&0xffff,r[1],r+10);
   }
   terrain_probe_mark(terrain,TERRAIN_DONE);
   raster_release(data);SetLastError(error);return 1;
  }
  frame_enter(registers,tag);
 }
 SetLastError(error);return 0;
}
static int producer_enter_with_state(u32* registers,u32 tag,u8* fx,struct TerrainProbeSample* terrain){
 if(!caller_state_file)return producer_enter_inner(registers,tag,fx,terrain);
 const u32 incoming=GetLastError(),token=caller_state_begin(registers,tag,fx,incoming);
 SetLastError(incoming);const int handled=producer_enter_inner(registers,tag,fx,terrain);const u32 outgoing=GetLastError();
 if(token&&handled){
  if(tag==10)caller_states[token-1].native_return=1;
  else caller_state_finish(token,MNM_CALLER_STATE_NATIVE,registers,fx,outgoing);
 }
 SetLastError(outgoing);return handled;
}
int producer_enter_observe(u32* registers,u32 tag,u8* fx){
 const u32 sample_mask=queue_probe_mode==4?
     __atomic_load_n(&queue_probe_sample_mask,__ATOMIC_ACQUIRE):0;
 if(sample_mask){
  const u32 incoming=GetLastError();
  const int admitted=queue_probe_sample_enter(sample_mask);
  unsigned long long start=0,end=0;
  const int timed=admitted==2&&queue_probe_sample_clock(&start);
  struct TerrainProbeSample terrain;
  struct TerrainProbeSample* split=timed&&tag==16?&terrain:0;
  if(split)split->observed=0;
  SetLastError(incoming);
  const int handled=producer_enter_with_state(registers,tag,fx,split);
  if(admitted){
   const u32 outgoing=GetLastError();
   if(timed&&queue_probe_sample_clock(&end))queue_probe_sample_leave(end,start,handled);
   if(split)terrain_probe_finish(split);
   queue_probe_sample_depth=0;
   SetLastError(outgoing);
  }
  return handled;
 }
 if(queue_probe_mode!=3)return producer_enter_with_state(registers,tag,fx,0);
 const u32 incoming=GetLastError();
 struct QueueProbeClock start;
 const int timed=queue_probe_adapter_begin(&start);
 SetLastError(incoming);
 const int handled=producer_enter_with_state(registers,tag,fx,0);
 if(timed){const u32 outgoing=GetLastError();queue_probe_adapter_end(&start);SetLastError(outgoing);}
 return handled;
}
void canvas_producers_queue(u32* registers){u32 error=GetLastError();PRODUCER_TRACE_SCOPE;if(enabled&&!stopped){if(session_producers&&queue>=limit){fail(98,queue);canvas_producers_close();ExitProcess(95);}if(queue_probe_mode)queue_probe_entry(registers,continuous_generation_low,continuous_generation_high);continuous_mark_entry();live_scene_enter(registers[6]);terrain_references_begin(registers[6]);world_body_references_begin(registers[6]);raster_world_open=1;++queue;drawing_update_point(1,registers[6],registers[9]);struct Surface* s=bound();boundary_trace_world(s?s->pixels:0,s?s->width:0,s?s->height:0,s?s->stride:0,queue);checkpoint(s,2);u32 r[24]={0};r[2]=MNM_PRODUCER_QUEUE_ENTRY;extent(r,s);r[14]=queue;emit(r,0,0);if(!journal_flush()){canvas_producers_close();ExitProcess(95);}sao_capture(registers[6]);continuous_order_lines_frame();frame_enter(registers,100);}SetLastError(error);}
int canvas_producers_queue_continuous(u32* registers){
 u32 error=GetLastError();PRODUCER_TRACE_SCOPE;int bypassed=0;
 if(enabled&&!stopped){
  if(session_producers&&queue>=limit){fail(98,queue);canvas_producers_close();ExitProcess(95);}
  if(queue_probe_mode)queue_probe_entry(registers,continuous_generation_low,continuous_generation_high);
  continuous_mark_entry();
  live_scene_enter(registers[6]);
  terrain_references_begin(registers[6]);
  world_body_references_begin(registers[6]);
  raster_world_open=1;++queue;
  drawing_update_point(1,registers[6],registers[9]);
  struct Surface* s=bound();
  boundary_trace_world(s?s->pixels:0,s?s->width:0,s?s->height:0,s?s->stride:0,queue);
  checkpoint(s,2);
  u32 r[24]={0};r[2]=MNM_PRODUCER_QUEUE_ENTRY;extent(r,s);r[14]=queue;emit(r,0,0);
  if(!journal_flush()){canvas_producers_close();ExitProcess(95);}
  sao_capture(registers[6]);
  continuous_order_lines_frame();
  if(batch_enabled&&raster_active()&&continuous_resident&&continuous_snapshot&&
     !producer_trace_mode&&!queue_probe_mode&&!caller_state_file&&!pal_file&&
     live_scene_pe32_bypass_ready(registers[6],s)){
   if(!batch_start(s)){fail(46,batch_reject);ExitProcess(95);}
   const int full_bypass=live_scene_pe32_producer_bypassed(registers[6]);
   if(!full_bypass) live_scene_pe32_kind8_rng(registers[6]);
   if(!batch_finish_scene_bypass(s,full_bypass)){fail(47,queue);ExitProcess(95);}
   ++s->dirty;
   checkpoint(s,4);
   u32 ret[24]={0};ret[2]=MNM_PRODUCER_QUEUE_RETURN;extent(ret,s);ret[14]=queue;
   ret[15]=bypass_completed;ret[16]=raster_preparations;ret[17]=batch_transfers;
   ret[19]=0;ret[20]=full_bypass?MNM_WORLD_RETURN_FULL_SCENE_BYPASS:MNM_WORLD_RETURN_SCENE_BYPASS;
   emit(ret,0,0);
   if(!journal_flush()){canvas_producers_close();ExitProcess(95);}
   drawing_update_point(2,registers[6],registers[9]);
   if(!continuous_return()){continuous_cancel();ExitProcess(95);}
   bypassed=1;
  } else {
   frame_enter(registers,100);
  }
 }
 SetLastError(error);
 return bypassed;
}
static int scene_native_hud_active(void) {
 typedef u32 (WIN *ActiveFn)(void);
 static ActiveFn fn;
 if (!fn) {
  HANDLE mod = GetModuleHandleA("MnmRtsControls.dll");
  if (mod) fn = (ActiveFn)GetProcAddress(mod, "RtsControlsNativeHudActiveV1");
 }
 return fn && fn() != 0u;
}
int post_queue_lockless_observe(u32 queue_arg, u32 scene) {
 const u32 error = GetLastError();
 if (!__sync_bool_compare_and_swap(&post_queue_lockless_busy, 0, 1)) {
  SetLastError(error);
  return 0;
 }
 int bypassed = 0;
 if (enabled && !stopped && batch_enabled && !raster_world_open &&
     raster_first && (queue + 1u) >= raster_first && (queue + 1u) <= raster_last &&
     continuous_resident && continuous_snapshot && continuous_public_bind &&
     continuous_lockless_ready && continuous_lockless_bind &&
     !producer_trace_mode && !queue_probe_mode && !caller_state_file && !pal_file &&
     scene_native_hud_active() &&
     readable(scene + 0x1e5u, 4u) && get((void*)(scene + 0x1e5u)) == 0u &&
     readable(0x6a49e4u, 4u)) {
  void* ddraw_obj = (void*)get((void*)0x6a49e4u);
  struct Surface* s = object(0x6a49e0u);
  if (ddraw_obj && s && s->pixels &&
      mnm_world_batch_extent(s->width, s->height, s->stride) &&
      live_scene_pe32_draw_bypass && live_scene_channel && live_scene_queue == queue_arg &&
      live_scene_pe32_producer_bypass_peek(queue_arg) &&
      readable(queue_arg + 8u, 4u) && get((void*)(queue_arg + 8u)) == 0u &&
      readable(0x6e1f24u, 4u) && !get((void*)0x6e1f24u) &&
      readable(0x6e1f88u, 4u) && !get((void*)0x6e1f88u) &&
      continuous_lockless_ready(ddraw_obj, s->pixels, s->width, s->height, s->stride)) {
   const u8* packet = live_scene_channel;
   const u32 pserial = __atomic_load_n((const u32*)(packet + MNM_LSW_SERIAL), __ATOMIC_ACQUIRE);
   if (pserial && !(pserial & 1u) &&
       get(packet + 8) == MNM_LSW_EXTENSIBLE_VERSION &&
       get(packet + MNM_LSW_STATUS) == 0u &&
       get(packet + MNM_LSW_BYTES_AT) >= MNM_LSW_HEADER &&
       get(packet + MNM_LSW_WORLD) == continuous_generation_low &&
       get(packet + MNM_LSW_WORLD + 4) == continuous_generation_high) {
    live_scene_enter_target(queue_arg, s);
    if (live_scene_pe32_bypass_ready(queue_arg, s)) {
     if (session_producers && queue >= limit) {
      fail(98, queue);
      canvas_producers_close();
      ExitProcess(95);
     }
     continuous_mark_entry();
     terrain_references_begin(queue_arg);
     world_body_references_begin(queue_arg);
     raster_world_open = 1;
     ++queue;
     drawing_update_point(1, queue_arg, 0x4fd559u);
     boundary_trace_world(s->pixels, s->width, s->height, s->stride, queue);
     checkpoint(s, 2);
     u32 r[24] = {0};
     r[2] = MNM_PRODUCER_QUEUE_ENTRY;
     extent(r, s);
     r[14] = queue;
     emit(r, 0, 0);
     if (!journal_flush()) { canvas_producers_close(); ExitProcess(95); }
     sao_capture(queue_arg);
     continuous_order_lines_frame();
     const int full_bypass = live_scene_pe32_producer_bypassed(queue_arg);
     if (!full_bypass || !batch_finish_scene_bypass_lockless(s, ddraw_obj, full_bypass)) {
      fail(47, queue);
      ExitProcess(95);
     }
     ++s->dirty;
     checkpoint(s, 4);
     u32 ret[24] = {0};
     ret[2] = MNM_PRODUCER_QUEUE_RETURN;
     extent(ret, s);
     ret[14] = queue;
     ret[15] = bypass_completed;
     ret[16] = raster_preparations;
     ret[17] = batch_transfers;
     ret[19] = 0;
     ret[20] = MNM_WORLD_RETURN_FULL_SCENE_BYPASS;
     emit(ret, 0, 0);
     if (!journal_flush()) { canvas_producers_close(); ExitProcess(95); }
     drawing_update_point(2, queue_arg, 0x4fd559u);
     if (!continuous_return()) { continuous_cancel(); ExitProcess(95); }
     ++scene_post_queue_bypass_count;
     bypassed = 1;
    }
   }
  }
 }
 __sync_lock_release(&post_queue_lockless_busy);
 SetLastError(error);
 return bypassed;
}
static void post_queue_lockless_install(void) {
 if (post_queue_lockless_installed || !continuous_lockless_ready || !continuous_lockless_bind ||
     !live_scene_pe32_draw_bypass || producer_trace_mode || queue_probe_mode ||
     caller_state_file || pal_file)
  return;
 static const u8 expected_lock[5] = {0xb9u, 0xe0u, 0x49u, 0x6au, 0x00u};
 static const u8 expected_tail[5] = {0x33u, 0xdbu, 0x8bu, 0x96u, 0x29u};
 if (!readable(0x4fd52cu, 5u) || !readable(0x4fd5adu, 5u)) return;
 for (u32 i = 0; i < 5u; ++i)
  if (*(const u8*)(0x4fd52cu + i) != expected_lock[i] ||
      *(const u8*)(0x4fd5adu + i) != expected_tail[i])
   return;
 u32 old = 0u, unused = 0u;
 if (!VirtualProtect((void*)0x4fd52cu, 5u, 0x40u, &old)) return;
 *(u8*)0x4fd52cu = 0xe9u;
 put((void*)0x4fd52du, (u32)&post_queue_lockless_entry - 0x4fd531u);
 FlushInstructionCache(GetCurrentProcess(), (void*)0x4fd52cu, 5u);
 VirtualProtect((void*)0x4fd52cu, 5u, old, &unused);
 post_queue_lockless_installed = 1;
}
__declspec(dllexport) u32 WIN ScenePostQueueBypassCountV1(void) {
 return scene_post_queue_bypass_count;
}
/* Activate only after all entry observers have finished their snapshots and
 * freed temporary process-heap buffers, immediately before original traversal. */
void canvas_producers_protect(void){u32 error=GetLastError();if(enabled&&!stopped&&batch_enabled&&raster_active()&&!batch_start(bound())){fail(46,batch_reject);ExitProcess(95);}queue_probe_walk();terrain_profile_begin();SetLastError(error);}
void producer_leave_observe(u32* registers){
 u32 error=GetLastError(),sp=(u32)registers+40;
 PRODUCER_TRACE_SCOPE;
 for(u32 i=0;i<MAX_FRAMES;++i)if(__atomic_load_n(&frames[i].sp,__ATOMIC_ACQUIRE)==sp){struct Frame f=frames[i];__atomic_store_n(&frames[i].sp,0,__ATOMIC_RELEASE);
  /* Exact FXSAVE slot of the shared producer_leave assembly, taken before
   * any observer call. Avoid a second capture of callback floating state. */
  u32 state_token=caller_state_file?caller_state_capture_return(sp,f.tag,registers,(const u8*)(((u32)registers-527u)&~15u),error):0;
  registers[9]=f.caller;
  if(f.hud_copy_route)__atomic_sub_fetch(&hud_copy_active,1,__ATOMIC_RELEASE);
  if(f.tag==7&&f.caller==0x46ba01)continuous_mark_screen(0);
  if(producer_trace_mode&&f.owner!=GetCurrentThreadId())ExitProcess(98);
  u32* nesting=producer_trace_depth(producer_trace_mode?f.owner:0);if(f.primitive&&*nesting)--*nesting;
  primitive_lifetime_record(&f,3,registers[7],0,0);
  if(!stopped){
   if(producer_trace_mode&&(f.tag==53||f.tag==55))bar_source_return(&f);
   if(f.tag==0){struct Surface* s=object(f.ecx);if(s){u32 r[24]={0};r[2]=MNM_PRODUCER_RELEASE;extent(r,s);emit(r,0,0);zero(s,sizeof(*s));}for(u32 j=0;j<MAX_SURFACES;++j)if(!surfaces[j].object){s=surfaces+j;s->object=f.ecx;s->id=++next_id;s->width=get((void*)(f.ecx+16));s->height=get((void*)(f.ecx+20));s->stride=get((void*)(f.ecx+24))/2;u32 r[24]={0};r[2]=MNM_PRODUCER_CREATE;extent(r,s);r[14]=f.args[0];r[21]=registers[7];r[22]=f.caller;emit(r,0,0);producer_initial_history(s);break;}}
   else if(f.tag==1){struct Surface* s=object(f.ecx);if(s){u32 r[24]={0};r[2]=MNM_PRODUCER_RELEASE;extent(r,s);emit(r,0,0);zero(s,sizeof(*s));}}
   else if(f.tag==2){struct Surface* s=object(f.ecx);if(s){s->pixels=registers[7];s->stride=get((void*)(f.ecx+24))/2;checkpoint(s,3);}}
   else if(f.tag==100){terrain_profile_end();if(queue_probe_mode)queue_probe_at_return(f.ecx);struct Surface* s=bound();if(batch_enabled&&raster_active()&&!batch_finish(s)){fail(47,queue);ExitProcess(95);}checkpoint(s,4);u32 r[24]={0};r[2]=MNM_PRODUCER_QUEUE_RETURN;extent(r,s);r[14]=queue;if(raster_active()){r[15]=bypass_completed;r[16]=raster_preparations;if(batch_enabled){r[17]=batch_transfers;r[19]=batch_count;r[20]=continuous_map&&continuous_resident?2:1;}}emit(r,0,0);if(!journal_flush()){canvas_producers_close();ExitProcess(95);}drawing_update_point(2,f.ecx,f.caller);if(!continuous_map)raster_world_open=0;if(continuous_map){if(!continuous_return()){continuous_cancel();ExitProcess(95);}queue_probe_done();}else if(queue>=limit&&!publication_enabled&&!whole_update_capture&&!session_producers){canvas_producers_close();if(journal_failed)ExitProcess(95);char name[260];u32 n=0;while(directory[n]){name[n]=directory[n];++n;}const char* suffix="\\canvas-producers.done";while(*suffix)name[n++]=*suffix++;name[n]=0;HANDLE done=CreateFileA(name,0x40000000,0,0,1,0x80,0);if(done!=(HANDLE)-1){u32 mark[8]={0};copy(mark,"MNMPDONE",8);mark[2]=1;mark[3]=queue;mark[4]=sequence;mark[5]=failures;mark[6]=oracle;mark[7]=bytes;write(done,mark,32);CloseHandle(done);}}}
   if(f.tag<=2)storage_transition_record(&f,2,registers[7]);
   if(f.record){u32* r=(u32*)f.record;r[21]=registers[7];
    if(continuous_public_bind&&r[2]==MNM_PRODUCER_COPY&&
       r[21]==MNM_PRODUCER_NATIVE_COPY_RECT_HRESULT&&GetModuleHandleA("MnmDraw.dll"))
        r[23]=MNM_PRODUCER_NATIVE_COPY_RECT_REFUSED;
    if(minimap_owned&&f.tag==45)r[19]=get((void*)(f.ecx+0xff));
    if(minimap_owned&&f.tag==47){struct Surface* d=map_destination(f.ecx);if(!d||registers[7]<d->pixels||(registers[7]-d->pixels)%2){fail(35,f.tag);}else r[21]=(registers[7]-d->pixels)/2;}
    if(minimap_owned&&f.tag==48){r[19]=get((void*)(f.ecx+0x6199));r[20]=get((void*)(f.ecx+0x619d));}
    if(r[2]==MNM_PRODUCER_FONT){u8* data=f.record+96+r[19];put(data,get((void*)0x6e1f88));for(u32 j=0;j<3;++j)put(data+4+j*4,*(u16*)(0x6e1f7c+j*2));copy(data+16,(void*)0x6f5dac,256);}
    else if(r[2]==MNM_PRODUCER_RASTER&&!raster_state(f.record,f.tag)){canvas_producers_close();ExitProcess(95);}
    emit(r,f.record+96,r[18]);copy_order_record(&f,2);for(u32 j=0;j<MAX_SURFACES;++j)if(surfaces[j].id==r[3]){struct Surface* s=surfaces+j;if(!(r[2]==MNM_PRODUCER_COPY&&r[23]==MNM_PRODUCER_NATIVE_COPY_RECT_REFUSED)&&((r[2]>=MNM_PRODUCER_FILL&&r[2]<=MNM_PRODUCER_RASTER)||r[2]>=MNM_PRODUCER_RGB_ADD)){++s->dirty;if(r[2]==MNM_PRODUCER_FILL||r[2]==MNM_PRODUCER_JPEG||r[2]==MNM_PRODUCER_COPY||r[2]==MNM_PRODUCER_FADE||r[2]==MNM_PRODUCER_MINIMAP)checkpoint(s,5);}break;}
   }
  }
  if(state_token)caller_state_publish(state_token);
  if(publication_terminal&&!stopped){
   canvas_producers_close();if(journal_failed)ExitProcess(95);
   char name[260];u32 n=0;while(directory[n]){name[n]=directory[n];++n;}const char* suffix="\\canvas-producers.done";while(*suffix)name[n++]=*suffix++;name[n]=0;
   HANDLE done=CreateFileA(name,0x40000000,0,0,1,0x80,0);if(done==(HANDLE)-1)ExitProcess(95);
   u32 mark[8]={0};copy(mark,"MNMPDONE",8);mark[2]=1;mark[3]=queue;mark[4]=sequence;mark[5]=failures;mark[6]=oracle;mark[7]=bytes;
   if(!write(done,mark,32)||!CloseHandle(done))ExitProcess(95);
  }
  if(f.tag==45)for(u32 k=0;k<MAX_FRAMES;++k)if(frames[k].sp&&(frames[k].tag==46||(frames[k].tag>=49 && frames[k].tag<=51))&&frames[k].record){u32* q=(u32*)frames[k].record;if(minimap_owned){q[19]=get((void*)(frames[k].ecx+0xf7));q[20]=get((void*)(frames[k].ecx+0xfb));}emit(q,frames[k].record+96,q[18]);struct Surface* dst=map_destination(frames[k].ecx);if(dst)++dst->dirty;HeapFree(producer_heap(),0,frames[k].record);frames[k].record=0;break;}
  primitive_lifetime_retire(&f,registers[7]);
  if(f.record)HeapFree(producer_heap(),0,f.record);session_producers_poll();if(f.tag==100&&minimap_pace&&queue<limit)Sleep(250);SetLastError(error);return;
 }
 ExitProcess(94);
}
 #include "drawing_session_producers.h"
int canvas_producers_install(void){
 if(!producer_trace_configure()||!whole_update_configure()||!session_producers_configure())return 0;
 int glyph=glyph_live_configure();if(glyph<0)return 0;
 char producer_flag[2];const int glyph_resident=glyph && GetEnvironmentVariableA("MNM_CANVAS_PRODUCERS",producer_flag,sizeof producer_flag);
 if(glyph){
  if(producer_trace_mode)return 0;
  /* The same constants guard applies to standalone and resident routing. */
  if(!readable(0x5c7860,4)||get((void*)0x5c7860)!=0x3c820821||!readable(0x59bee0,6))return 0;
  const u8 truncation[6]={0x55,0x8b,0xec,0x83,0xc4,0xf4};for(u32 j=0;j<6;++j)if(*(u8*)(0x59bee0+j)!=truncation[j])return 0;
 }
 if(glyph && !glyph_resident){
  if((u32)GetModuleHandleA(0)!=0x400000)return 0;
  struct Hook* h=hooks+10;if(!readable(h->address,h->length))return 0;
  for(u32 j=0;j<h->length;++j)if(*(u8*)(h->address+j)!=h->bytes[j])return 0;
  /* Guard constants as well as entry signature before enabling original bypass. */
  if(!readable(0x5c7860,4)||get((void*)0x5c7860)!=0x3c820821||!readable(0x59bee0,6))return 0;
  const u8 truncation[6]={0x55,0x8b,0xec,0x83,0xc4,0xf4};for(u32 j=0;j<6;++j)if(*(u8*)(0x59bee0+j)!=truncation[j])return 0;
  u8* t=VirtualAlloc(0,h->length+5,0x3000,0x40);if(!t)return 0;copy(t,(void*)h->address,h->length);t[h->length]=0xe9;put(t+h->length+1,h->address+h->length-(u32)t-h->length-5);producer_trampolines[10]=(u32)t;
  u32 old,unused;if(!VirtualProtect((void*)h->address,h->length,0x40,&old))return 0;
  u8 patch[7]={0xe9,0,0,0,0,0x90,0x90};put(patch+1,(u32)h->entry-h->address-5);copy((void*)h->address,patch,7);
  int flushed=FlushInstructionCache(GetCurrentProcess(),(void*)h->address,7);int protected=VirtualProtect((void*)h->address,7,old,&unused);if(!flushed||!protected)return 0;
  glyph_live_installed();return 1;
 }
 char flag[2],number[8];if(!GetEnvironmentVariableA("MNM_CANVAS_PRODUCERS",flag,2))return 1;
 if(GetEnvironmentVariableA("MNM_CANVAS_STARTUP",flag,2)||GetEnvironmentVariableA("MNM_SCENE_WORLD",flag,2))return 0;
#ifndef MNM_SCENE_SELFTEST
 if((u32)GetModuleHandleA(0)!=0x400000)return 0;
#endif
 SetLastError(0);u32 owned_n=GetEnvironmentVariableA("MNM_MINIMAP_OWNED",flag,2);if((owned_n&&(owned_n!=1||flag[0]!='1'))||(!owned_n&&GetLastError()!=203))return 0;minimap_owned=owned_n!=0;if(whole_update_capture&&!minimap_owned)return 0;
 SetLastError(0);u32 pace_n=GetEnvironmentVariableA("MNM_MINIMAP_INPUT_FIXTURE",flag,2);if((pace_n&&(pace_n!=1||flag[0]!='1'||!minimap_owned))||(!pace_n&&GetLastError()!=203))return 0;minimap_pace=pace_n!=0;
 oracle_byte_limit=1024u*1024u*1024u;
 SetLastError(0);u32 budget_n=GetEnvironmentVariableA("MNM_CANVAS_ORACLE_MIB",number,sizeof(number));
 if(budget_n){if(budget_n>=sizeof(number)||!oracle_configure(number,budget_n))return 0;}
 else if(GetLastError()!=203)return 0; /* ERROR_ENVVAR_NOT_FOUND; empty refuses. */
 limit=1;u32 n=GetEnvironmentVariableA("MNM_SCENE_SAMPLES",number,8);if(n){if(n>=sizeof(number))return 0;limit=0;for(u32 i=0;i<n;++i){if(number[i]<'0'||number[i]>'9')return 0;limit=limit*10+number[i]-'0';}if(!limit||(whole_update_capture?limit>MNM_PRODUCER_V4_MAX_QUEUES:limit>16&&limit!=MNM_PRODUCER_V3_QUEUES))return 0;}
 if(session_producers){if(limit!=32||!minimap_owned)return 0;limit=120;}
 if(!bypass_init(limit)||!raster_init(limit)||(bypass_limit&&raster_first))return 0;
 if(!batch_init()||!continuous_init())return 0;
 if(producer_trace_mode){
  if(bypass_limit||raster_first||batch_enabled||continuous_map)return 0;
  SetLastError(0);u32 publication=GetEnvironmentVariableA("MNM_DRAW02_PUBLICATION",flag,2);
  if(publication||GetLastError()!=203)return 0;
 }
 if(continuous_public_bind)minimap_owned=1;
 if(limit>16){
  if(producer_trace_mode){if((!session_producers&&!whole_update_capture&&limit!=MNM_PRODUCER_V3_QUEUES)||!minimap_owned)return 0;}
  else if(!batch_enabled||(minimap_owned&&!continuous_public_bind)||raster_first!=1||raster_last!=limit)return 0;
 }
 n=GetEnvironmentVariableA("MNM_SCENE_DIR",directory,sizeof(directory));if(!n||n>=sizeof(directory)||(whole_update_capture&&!source_windows_open())||!drawing_update_points_open()||!storage_transitions_open()||!copy_order_open()||!primitive_lifetimes_open()||!caller_state_open()||!queue_probe_open())return 0;
 for(u32 i=0;i<HOOKS;++i){if((i>=53&&i<=56&&!producer_trace_mode)||(i>=57&&!extended_stream()))continue;struct Hook* h=hooks+i;if(!readable(h->address,h->length))return 0;for(u32 j=0;j<h->length;++j)if(*(u8*)(h->address+j)!=h->bytes[j])return 0;u8* t=VirtualAlloc(0,h->length+5,0x3000,0x40);if(!t)return 0;copy(t,(void*)h->address,h->length);if(i==9)put(t+5,0x58b660-(u32)t-9);t[h->length]=0xe9;put(t+h->length+1,h->address+h->length-(u32)t-h->length-5);producer_trampolines[i]=(u32)t;}
 char name[260];u32 i=0;while(directory[i]){name[i]=directory[i];++i;}const char* suffix="\\canvas-producers.bin";while(*suffix)name[i++]=*suffix++;name[i]=0;if(!continuous_map){file=CreateFileA(name,0x40000000,3,0,1,0x80,0);if(file==(HANDLE)-1){file=0;return 0;}}
 u32 header[16]={0};copy(header,session_producers?MNM_PRODUCER_V5_MAGIC:whole_update_capture?MNM_PRODUCER_V4_MAGIC:limit>16?MNM_PRODUCER_V3_MAGIC:minimap_owned?"MNMPRO02":MNM_PRODUCER_MAGIC,8);header[2]=session_producers?5:whole_update_capture?4:limit>16?3:minimap_owned?2:1;header[3]=64;header[4]=MNM_PRODUCER_BUILD;header[5]=producer_record_budget();header[6]=limit;if(session_producers||whole_update_capture){header[7]=session_producers?MNM_PRODUCER_V5_SESSION:MNM_PRODUCER_V4_WHOLE_UPDATE;header[8]=MNM_PRODUCER_V4_MAX_BYTES;}if(!continuous_map&&!write(file,header,64))return 0;bytes=64;
 for(u32 j=0;j<HOOKS;++j){if((j>=53&&j<=56&&!producer_trace_mode)||(j>=57&&!extended_stream()))continue;struct Hook* h=hooks+j;u32 old,unused;if(!VirtualProtect((void*)h->address,h->length,0x40,&old))return 0;u8 patch[10]={0xe9};put(patch+1,(u32)h->entry-h->address-5);for(u32 k=5;k<h->length;++k)patch[k]=0x90;copy((void*)h->address,patch,h->length);FlushInstructionCache(GetCurrentProcess(),(void*)h->address,h->length);VirtualProtect((void*)h->address,h->length,old,&unused);}
 if(!publication_install()||!pal_install()||!fdc_install()||!terrain_draw_bypass_install())return 0;post_queue_lockless_install();enabled=1;if(glyph)glyph_live_installed();return 1;
}
#include "copy_caller_handoff.h"
/* Private PE32 hook handoff to the owning native cursor adapter. Only the seven
 * shared entries are admitted, after validating our installed jump, padding,
 * complete saved instructions and exact continuation. This is not a wire ABI. */
__declspec(dllexport) u32 WIN SceneCursorHookV1(u32 address,const u8* expected,u32 length,u32* result){
 char mode[2];if(!enabled || GetEnvironmentVariableA("MNM_NATIVE_CURSOR_OWNERSHIP",mode,2)!=1 || mode[0]!='2' || !expected || !result)return 0;
 const u32 indices[7]={0,1,8,32,33,38,39};
 for(u32 n=0;n<7;++n){u32 i=indices[n];struct Hook* h=hooks+i;if(h->address!=address)continue;
  u8* entry=(u8*)address,*original=(u8*)producer_trampolines[i];
  if(!length || length>h->length || !readable(address,h->length) || !readable((u32)original,h->length+5) || entry[0]!=0xe9 || address+5+get(entry+1)!=(u32)h->entry)return 0;
  for(u32 k=5;k<h->length;++k)if(entry[k]!=0x90)return 0;
  for(u32 k=0;k<h->length;++k)if(original[k]!=h->bytes[k])return 0;
  for(u32 k=0;k<length;++k)if(expected[k]!=h->bytes[k])return 0;
  if(original[h->length]!=0xe9 || (u32)original+h->length+5+get(original+h->length+1)!=address+h->length)return 0;
  result[0]=(u32)h->entry;result[1]=(u32)original;return 1;
 }
 return 0;
}
