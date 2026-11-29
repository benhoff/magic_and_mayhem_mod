/* Actual PE32 terrain entry and production splice under a freestanding i386 host. */
#include "rts-controls-freestanding32.h"
#include "../runtime/canvas-writers/minimap_route.h"
#include "../runtime/shadow/win32_min.h"
#include "../reconstruction/rendering/minimap_ping.h"

u32 WIN GetCurrentThreadId(void);
extern int WIN MinimapWritersInstallForTest(void);
extern void mnm_pixel_probe(void),mnm_pixel_test_unlock(void);
_Alignas(16) unsigned char pixel_host_fx[512],pixel_seed_fx[512],pixel_after_fx[512];
u32 pixel_saved_sp,pixel_seed_flags,pixel_after_flags,pixel_argc,pixel_function,pixel_object,pixel_args[6];
u32 pixel_seed_stack,pixel_gpr[8],pixel_unlock_gpr[3],pixel_unlock_args[2],pixel_unlocks;

enum { STRIDE=143, WIDTH=136, HEIGHT=70, CELLS=32*24 };
static u16 destination[HEIGHT*STRIDE], original_pixels[HEIGHT*STRIDE], history[HEIGHT*STRIDE];
static u8 object[0x6220], original_object[sizeof(object)], scratch[CELLS*3];
static u32 cells[CELLS][4];
static struct MnmCpuWordStore plan_scratch[CELLS];
static int plan_used, decline_batch;
static u32 batch_calls, batch_commits;

struct NsState {
    u16 *pixels, *pixels_alias;
    u32 bits, locked, lock_owner, cpu_guard_world, history_stale, cpu_guard, pitch, height, width;
    void *dc, *storage_dc;
    u8 *cpu_dirty;
    u32 cpu_dirty_count, cpu_dirty_partial;
    struct NsState *next_owned;
};
static struct NsState surface, *ns_owned=&surface;
static u32 ns_guard_enabled;
struct NsLifeGuard {int held;};
static unsigned lease_entries, lease_exits;
static struct NsLifeGuard ns_life_guard_enter(void){++lease_entries;return (struct NsLifeGuard){1};}
static void ns_life_guard_leave(struct NsLifeGuard* g){assert(g->held);++lease_exits;}
#include "../runtime/native-draw/dirty_bytes.h"
static void ns_guard_dirty(struct NsState* s,u32 offset,u32 bytes){
    ns_dirty_bytes(s->cpu_dirty,s->width,s->height,s->pitch,offset,bytes,
                   &s->cpu_dirty_count,&s->cpu_dirty_partial);
}
#include "../runtime/native-draw/cpu_word_stores.h"

static void reset_surface(void){
    surface=(struct NsState){.pixels=destination,.bits=16,.locked=1,.lock_owner=1,
                             .pitch=STRIDE*2,.height=HEIGHT,.width=WIDTH};
    ns_guard_enabled=0;
}
static _Alignas(4096) signed char visibility[8192];
static u32 last_error, fog_queries, thread=1, refusals, reserved_visibility;
static int format, scratch_used;

static u32 word(const void* at){u32 value;memcpy(&value,at,4);return value;}
static void word_store(void* at,u32 value){memcpy(at,&value,4);}
static void field(u32 at,u32 value){word_store(object+at,value);}
static void global(u32 at,u32 value){word_store((void*)at,value);}

static void map_original(void){
    const char path[]="original/Arcane_Nocd/Chaos.exe";
    int fd;u32 bytes;
    __asm__ volatile("int $0x80":"=a"(fd):"a"(5),"b"(path),"c"(0),"d"(0):"memory");
    assert(fd>=0);
    __asm__ volatile("int $0x80":"=a"(bytes):"a"(19),"b"(fd),"c"(0),"d"(2):"memory");
    assert(bytes>=4096 && bytes<0x400000);
    const u8* source=mmap(0,bytes,PROT_READ,MAP_PRIVATE,fd,0);
    assert((u32)source<0xfffff000u);
    const u32 pe=word(source+0x3c);
    assert(pe<bytes-256&&word(source+pe)==0x4550);
    const u8* opt=source+pe+24;
    const u32 image=word(opt+28),extent=word(opt+56);
    assert(image==0x400000 && extent==0x302000);
    u8* mapped=mmap((void*)image,extent,7,MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE,-1,0);
    assert((u32)mapped==image);
    const u32 count=word(source+pe+6)&0xffff, opt_size=word(source+pe+20)&0xffff;
    for(u32 i=0;i<count;++i){
        const u8* section=opt+opt_size+i*40;
        const u32 rva=word(section+12),size=word(section+16),offset=word(section+20);
        assert(rva+size<=extent && offset+size<=bytes);
        memcpy(mapped+rva,source+offset,size);
    }
}

u32 WIN GetLastError(void){return last_error;}
void WIN SetLastError(u32 error){last_error=error;}
u32 WIN GetCurrentThreadId(void){last_error=998;return thread;}
HANDLE WIN GetCurrentProcess(void){return 0;}
void WIN ExitProcess(u32 code){finish(code);}
void* WIN GetModuleHandleA(const char* name){(void)name;return (void*)0x400000;}
u32 WIN GetEnvironmentVariableA(const char* name,char* out,u32 size){
    if(!strcmp(name,"MNM_MINIMAP_SCALAR_STORES")||!strcmp(name,"MNM_MINIMAP_BATCH_STORES"))return 0;
    assert(!strcmp(name,"MNM_MINIMAP_TAKEOVER")&&size>=2);out[0]='1';out[1]=0;return 1;
}
void* WIN VirtualAlloc(void* at,u32 bytes,u32 how,u32 protect){
    assert(!at&&bytes==4096&&how==0x3000&&protect==0x40);
    return mmap(0,bytes,7,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
}
int WIN VirtualProtect(void* at,u32 bytes,u32 protect,u32* previous){
    (void)at;(void)bytes;(void)protect;*previous=0x40;return 1;
}
int WIN FlushInstructionCache(HANDLE process,const void* at,u32 bytes){
    (void)process;(void)at;(void)bytes;return 1;
}
u32 WIN VirtualQuery(const void* at,void* output,u32 bytes){
    u32* info=output; const u32 address=(u32)at, offset=address-(u32)visibility;
    assert(bytes==28);last_error=999;
    info[0]=address&~0xfffu;info[3]=4096;info[4]=0x1000;info[5]=0x04;
    if(offset<sizeof(visibility)){
        ++fog_queries;
        if(reserved_visibility&&offset>=4096)info[4]=0x2000;
    }
    return bytes;
}
HANDLE WIN GetProcessHeap(void){return 0;}
void* WIN HeapAlloc(HANDLE heap,u32 flags,u32 bytes){
    assert(!heap&&!flags);
    if(bytes==sizeof(plan_scratch)){assert(!plan_used);plan_used=1;return plan_scratch;}
    assert(bytes<=sizeof(scratch)&&!scratch_used);scratch_used=1;return scratch;
}
int WIN HeapFree(HANDLE heap,u32 flags,void* value){
    assert(!heap&&!flags);
    if(value==plan_scratch){assert(plan_used);plan_used=0;}
    else{assert(value==scratch&&scratch_used);scratch_used=0;}
    last_error=987;return 1;
}

static i32 WIN plane(const void* pixels,u32* words,u32 bytes){
    assert(bytes==24);
    if(pixels!=destination&&pixels!=history)return -1;
    const u32 description[6]={1,WIDTH,HEIGHT,STRIDE,1,(u32)format};
    memcpy(words,description,bytes);return 0;
}
static i32 WIN cpu_history(const void* pixels,u32 action,u32 a,u32 b,u32 c,u32 d){
    (void)pixels;(void)action;(void)a;(void)b;(void)c;(void)d;return 0;
}
static void WIN status(u32 family,u32 site,u32 event){
    assert(family==3 && site<7);refusals+=event==2;
}
static i32 WIN batch(void* pixels,const struct MnmCpuWordStore* stores,u32 count){
    assert(pixels==destination&&stores==plan_scratch&&count==CELLS);
    ++batch_calls;
    if(decline_batch) return 1;
    const i32 result=NativeDrawCpuStoreWordsV1(pixels,stores,count);
    if(!result)++batch_commits;
    return result;
}
void* WIN GetProcAddress(void* module,const char* name){
    assert(module==(void*)0x400000);
    if(!strcmp(name,"NativeDrawPlaneV1"))return (void*)plane;
    if(!strcmp(name,"NativeDrawCpuStoreWordsV1"))return (void*)batch;
    if(!strcmp(name,"NativeDrawCpuHistoryV1"))return (void*)cpu_history;
    if(!strcmp(name,"NativeDrawProducerCountV1"))return (void*)status;
    assert(!strcmp(name,"NativeDrawCpuStoreV1"));return 0;
}
static u32 __attribute__((thiscall)) lock(void* instance){return word((u8*)instance+0x24);}
static void incoming(void){
    pixel_unlocks=0;last_error=1234;mnm_pixel_probe();assert(last_error==1234&&pixel_unlocks==1);
}
struct Caller {
    u32 gpr[8],unlock_gpr[3],unlock_args[2],flags;
    u8 fx[512];
};
static void capture(struct Caller* target){
    memcpy(target->gpr,pixel_gpr,sizeof(pixel_gpr));
    memcpy(target->unlock_gpr,pixel_unlock_gpr,sizeof(pixel_unlock_gpr));
    memcpy(target->unlock_args,pixel_unlock_args,sizeof(pixel_unlock_args));
    target->flags=pixel_after_flags&0xcd5;
    memcpy(target->fx,pixel_after_fx,sizeof(pixel_after_fx));
    memset(target->fx+6,0,18);
}
static void seed_pixels(unsigned seed){
    for(u32 i=0;i<HEIGHT*STRIDE;++i){destination[i]=(u16)(1273*i+197*seed+113);history[i]=(u16)(2137*i+197*seed+941);}
}

static void provider_checks(void){
    u8 dirty[(WIDTH*HEIGHT*2+7)/8]={0};
    const struct MnmCpuWordStore stores[]={{0,0x1234},{0,0x5678},{WIDTH*2,0xabcd},
        {STRIDE*2+2,0x2378},{sizeof(destination)-2,0xbeef}};
    reset_surface();
    memset(destination,0x45,sizeof(destination));memset(original_pixels,0x67,sizeof(original_pixels));
    surface.history_stale=surface.cpu_guard=1;surface.pixels_alias=original_pixels;surface.cpu_dirty=dirty;
    ns_guard_enabled=3;
    last_error=1234;
    assert(!NativeDrawCpuStoreWordsV1(destination,stores,5));
    assert(last_error==1234 && lease_entries==1 && lease_exits==1);
    assert(destination[0]==0x4545&&destination[WIDTH]==0x4545);
    assert(original_pixels[0]==0x5678&&original_pixels[WIDTH]==0xabcd&&
           original_pixels[STRIDE+1]==0x2378&&original_pixels[HEIGHT*STRIDE-1]==0xbeef);
    assert(surface.cpu_dirty_count==4&&surface.cpu_dirty_partial==0);
    assert(dirty[0]==3&&dirty[(WIDTH*2+2)/8]==(3u<<((WIDTH*2+2)%8)));
    u8 unpacked[4];ns_expand_dirty_mask(unpacked,dirty,sizeof(unpacked));
    assert(unpacked[0]==1&&unpacked[1]==1&&!unpacked[2]&&!unpacked[3]);
    const struct MnmCpuWordStore invalid[]={{0,0x1111},{sizeof(destination),0x2222}};
    assert(NativeDrawCpuStoreWordsV1(destination,invalid,2));
    assert(original_pixels[0]==0x5678&&surface.cpu_dirty_count==4);
    assert(NativeDrawCpuStoreWordsV1(destination,(struct MnmCpuWordStore*)destination,1));
    assert(NativeDrawCpuStoreWordsV1(destination,(struct MnmCpuWordStore*)original_pixels,1));
    assert(NativeDrawCpuStoreWordsV1(destination+1,stores,5));
    surface.cpu_guard_world=1;assert(NativeDrawCpuStoreWordsV1(destination,stores,5));
    surface.cpu_guard_world=0;surface.dc=destination;assert(NativeDrawCpuStoreWordsV1(destination,stores,5));
    surface.dc=0;surface.lock_owner=2;assert(NativeDrawCpuStoreWordsV1(destination,stores,5));
    surface.lock_owner=1;surface.locked=0;assert(NativeDrawCpuStoreWordsV1(destination,stores,5));
    assert(last_error==1234 && lease_entries==9 && lease_exits==9);
    assert(original_pixels[0]==0x5678&&surface.cpu_dirty_count==4);
    reset_surface();
}

static void wire_provider_checks(void){
    u8 dirty[(WIDTH*HEIGHT*2+7)/8]={0};
    const u32 wire[]={0,0x1234,0,0x5678,WIDTH*2,0xabcd,
        STRIDE*2+2,0x2378,sizeof(destination)-2,0xbeef};
    const u32 bad_value[]={0,0x1111,2,0x10000};
    const u32 bad_offset[]={0,0x1111,sizeof(destination),0x2222};
    reset_surface();
    memset(destination,0x45,sizeof(destination));memset(original_pixels,0x67,sizeof(original_pixels));
    surface.history_stale=surface.cpu_guard=1;surface.pixels_alias=original_pixels;surface.cpu_dirty=dirty;
    ns_guard_enabled=3;
    lease_entries=lease_exits=0;
    last_error=1234;
    assert(!NativeDrawCpuStoreWireWordsV1(destination,wire,5));
    assert(original_pixels[0]==0x5678 && original_pixels[WIDTH]==0xabcd &&
           original_pixels[STRIDE+1]==0x2378 &&
           original_pixels[HEIGHT*STRIDE-1]==0xbeef && destination[0]==0x4545);
    assert(NativeDrawCpuStoreWireWordsV1(destination,bad_value,2));
    assert(NativeDrawCpuStoreWireWordsV1(destination,bad_offset,2));
    assert(original_pixels[0]==0x5678 && original_pixels[1]==0x6767 &&
           surface.cpu_dirty_count==4 && surface.cpu_dirty_partial==0 && last_error==1234);
    assert(dirty[0]==3 && dirty[(WIDTH*2+2)/8]==(3u<<((WIDTH*2+2)%8)));
    assert(lease_entries==3 && lease_exits==3);
    reset_surface();
    assert(!NativeDrawCpuStoreWireWordsV1(destination,wire,5));
    assert(destination[0]==0x5678 && destination[WIDTH]==0xabcd &&
           destination[STRIDE+1]==0x2378 &&
           destination[HEIGHT*STRIDE-1]==0xbeef);
    reset_surface();
}

struct PingPaint {u16 colour;u32 writes;};

static int paint_ping(void* context,i32 x,i32 y){
    struct PingPaint* paint=context;
    x+=70;
    y+=2;
    assert(x>=0 && x<WIDTH && y>=0 && y<HEIGHT);
    original_pixels[y*STRIDE+x]=paint->colour;
    ++paint->writes;
    return 1;
}

static void ping_checks(void){
    typedef void (__attribute__((thiscall)) *Ping)(void*,i32,i32,i32,u32);
    Ping draw=(Ping)0x556380;
    u32 rows[HEIGHT];
    for(u32 y=0;y<HEIGHT;++y)rows[y]=(u32)(destination+y*STRIDE+70);
    memset(object,0,sizeof(object));
    global(0x6c5494,64);
    global(0x6c5498,48);
    field(0xf3,(u32)(rows+2));
    field(0x103,64);
    field(0x107,48);
    field(0x61a1,32);
    field(0x61a5,24);
    u32 cases=0,interior=0,interior_phases=0;
    for(i32 radius=24;radius<=32;radius+=8){
        field(0x1d,(u32)radius*2);
        for(u32 view=0;view<4;++view){
            field(0xc5,view);
            for(i32 phase=0;phase<16;++phase){
                const u16 colour=phase&1?0x03ff:0x07ff;
                for(i32 x=-3;x<65;x+=11)for(i32 y=-2;y<49;y+=7){
                    i32 u=(x+64)%64,v=(y+48)%48,old=u;
                    if(view==1){u=v;v=64-old;}
                    else if(view==2){u=64-u;v=48-v;}
                    else if(view==3){u=48-v;v=old;}
                    memset(destination,0x52,sizeof(destination));
                    memset(original_pixels,0x52,sizeof(original_pixels));
                    draw(object,x,y,phase,colour);
                    struct PingPaint paint={colour,0};
                    assert(mnm_minimap_ping(u-v,(u+v)/2,phase,radius,paint_ping,&paint));
                    const u32 count=mnm_minimap_ping_interior_count(u-v,(u+v)/2,phase,radius);
                    if(count){
                        assert(count==paint.writes);
                        ++interior;
                        interior_phases|=1u<<phase;
                    }
                    if(memcmp(original_pixels,destination,sizeof(destination))){
                        printf("Ping mismatch in case %u\n",cases);
                        assert(0);
                    }
                    ++cases;
                }
            }
        }
    }
    assert(interior_phases==0xffff);
    printf("%u original/native ping cases matched full surface words.\n",cases);
    printf("%u interior cases matched the ordered write count across all 16 phases.\n",interior);
}

int main(void){
    provider_checks();
    wire_provider_checks();
    map_original();
    u8* site=(u8*)0x553a6f;
    u8 native_entry[5],original_entry[5];
    memcpy(original_entry,site,5);
    assert(MinimapWritersInstallForTest());
    memcpy(native_entry,site,5);
    *(u8*)0x58b660=0xe9;global(0x58b661,(u32)lock-0x58b665);
    __asm__ volatile("fninit; fxsave %0":"=m"(pixel_seed_fx));
    u32 table[33]={0};table[32]=(u32)mnm_pixel_test_unlock;u32 iface=(u32)table;
    unsigned matches=0,covered[2]={0};
    for(u32 test=0;test<68;++test){
        const int rectangular=test>=64;
        const u32 width=rectangular?24:32,height=rectangular?32:24;
        const u32 view=rectangular?test%2:test%4;
        const u32 fog=rectangular?2:test/8%4, alternate=rectangular?0:test/32;
        format=rectangular?test/2%2:test/4%2;
        global(0x5e1404,!!fog);global(0x5e18f0,UINT32_MAX);global(0x6e1f88,(u32)format);
        for(u32 i=0;i<CELLS;++i){
            const u32 offset=alternate?i+(i&1)*4096:i;
            visibility[offset]=(fog==2||(fog==1&&(i+test)%3==0))?-1:1;
            cells[i][2]=(u32)&visibility[offset];cells[i][3]=(u16)(3137*i+211*test);
        }
        memset(object,0,sizeof(object));
        field(0x29,(u32)cells);field(0xc5,view);field(0xdf,(u32)destination);field(0xff,0x13572468);
        field(0xe7,(u32)(destination+26*STRIDE+58));field(0xeb,STRIDE);
        field(0x6199,width);field(0x619d,height);field(0x61a1,test%width);field(0x61a5,test%height);
        field(0x61ad,(u32)&iface);field(0x61c1,STRIDE*2);field(0x61cd,(u32)history);
        u8 seed_object[sizeof(object)];memcpy(seed_object,object,sizeof(object));
        pixel_function=0x553a40;pixel_object=(u32)object;pixel_seed_flags=0x202|(test%2?0xcd5:0);
        seed_pixels(test);memcpy(site,original_entry,5);incoming();
        memcpy(original_pixels,destination,sizeof(destination));memcpy(original_object,object,sizeof(object));
        struct Caller expected,actual;capture(&expected);
        const u32 count=mnm_map_native[0], forwards=refusals, old_batches=batch_calls, old_commits=batch_commits;
        decline_batch=rectangular?((test>>1)^test)&1:((test>>3) ^ (test>>5) ^ 1)&1;
        /* The final iteration offers unreadable fog metadata. The backing is
         * still readable for the retained original fallback in this fixture. */
        reserved_visibility=(test==63);
        fog_queries=0;seed_pixels(test);memcpy(object,seed_object,sizeof(object));
        memcpy(site,native_entry,5);incoming();capture(&actual);
        assert(!memcmp(&expected,&actual,sizeof(expected)));
        assert(!memcmp(original_pixels,destination,sizeof(destination)));
        assert(!memcmp(original_object,object,sizeof(object))&&!scratch_used&&!plan_used);
        if(reserved_visibility){assert(refusals==forwards+1&&mnm_map_native[0]==count&&fog_queries==2&&batch_calls==old_batches);}
        else{
            assert(refusals==forwards&&mnm_map_native[0]==count+1);
            assert(batch_calls==old_batches+1&&batch_commits==old_commits+!decline_batch);
            assert(fog_queries==(fog?(alternate?CELLS:1):0));
            covered[decline_batch]|=1u<<(format*4+view);
            ++matches;
        }
    }
    assert(batch_calls==67&&batch_commits==34&&covered[0]==255&&covered[1]==255);
    printf("%u original/native terrain cases matched pixels and caller state. One refusal forwarded.\n",matches);
    printf("%u committed batches, 33 scalar fallbacks and private-surface dirty/refusal controls.\n",batch_commits);
    ping_checks();
    return 0;
}
