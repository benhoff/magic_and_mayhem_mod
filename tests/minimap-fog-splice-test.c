/* Actual PE32 terrain entry and production splice under a freestanding i386 host. */
#include "rts-controls-freestanding32.h"
#include "../runtime/canvas-writers/minimap_route.h"
#include "../runtime/shadow/win32_min.h"

extern int WIN MinimapWritersInstallForTest(void);
extern void mnm_pixel_probe(void),mnm_pixel_test_unlock(void);
_Alignas(16) unsigned char pixel_host_fx[512],pixel_seed_fx[512],pixel_after_fx[512];
u32 pixel_saved_sp,pixel_seed_flags,pixel_after_flags,pixel_argc,pixel_function,pixel_object,pixel_args[6];
u32 pixel_seed_stack,pixel_gpr[8],pixel_unlock_gpr[3],pixel_unlock_args[2],pixel_unlocks;

enum { STRIDE=143, WIDTH=136, HEIGHT=70, CELLS=32*24 };
static u16 destination[HEIGHT*STRIDE], original_pixels[HEIGHT*STRIDE], history[HEIGHT*STRIDE];
static u8 object[0x6220], original_object[sizeof(object)], scratch[CELLS*3];
static u32 cells[CELLS][4];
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
    if(!strcmp(name,"MNM_MINIMAP_SCALAR_STORES"))return 0;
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
    assert(!heap&&!flags&&bytes<=sizeof(scratch)&&!scratch_used);scratch_used=1;return scratch;
}
int WIN HeapFree(HANDLE heap,u32 flags,void* value){
    assert(!heap&&!flags&&value==scratch&&scratch_used);scratch_used=0;last_error=987;return 1;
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
void* WIN GetProcAddress(void* module,const char* name){
    assert(module==(void*)0x400000);
    if(!strcmp(name,"NativeDrawPlaneV1"))return (void*)plane;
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

int main(void){
    map_original();
    u8* site=(u8*)0x553a6f;
    u8 native_entry[5],original_entry[5];
    memcpy(original_entry,site,5);
    assert(MinimapWritersInstallForTest());
    memcpy(native_entry,site,5);
    *(u8*)0x58b660=0xe9;global(0x58b661,(u32)lock-0x58b665);
    __asm__ volatile("fninit; fxsave %0":"=m"(pixel_seed_fx));
    u32 table[33]={0};table[32]=(u32)mnm_pixel_test_unlock;u32 iface=(u32)table;
    unsigned matches=0;
    for(u32 test=0;test<64;++test){
        const u32 fog=test/8%4, alternate=test/32;
        format=test/4%2;
        global(0x5e1404,!!fog);global(0x5e18f0,UINT32_MAX);global(0x6e1f88,(u32)format);
        for(u32 i=0;i<CELLS;++i){
            const u32 offset=alternate?i+(i&1)*4096:i;
            visibility[offset]=(fog==2||(fog==1&&(i+test)%3==0))?-1:1;
            cells[i][2]=(u32)&visibility[offset];cells[i][3]=(u16)(3137*i+211*test);
        }
        memset(object,0,sizeof(object));
        field(0x29,(u32)cells);field(0xc5,test%4);field(0xdf,(u32)destination);field(0xff,0x13572468);
        field(0xe7,(u32)(destination+26*STRIDE+58));field(0xeb,STRIDE);
        field(0x6199,32);field(0x619d,24);field(0x61a1,test%32);field(0x61a5,test%24);
        field(0x61ad,(u32)&iface);field(0x61c1,STRIDE*2);field(0x61cd,(u32)history);
        u8 seed_object[sizeof(object)];memcpy(seed_object,object,sizeof(object));
        pixel_function=0x553a40;pixel_object=(u32)object;pixel_seed_flags=0x202|(test%2?0xcd5:0);
        seed_pixels(test);memcpy(site,original_entry,5);incoming();
        memcpy(original_pixels,destination,sizeof(destination));memcpy(original_object,object,sizeof(object));
        struct Caller expected,actual;capture(&expected);
        const u32 count=mnm_map_native[0], forwards=refusals;
        /* The final iteration offers unreadable fog metadata. The backing is
         * still readable for the retained original fallback in this fixture. */
        reserved_visibility=(test==63);
        fog_queries=0;seed_pixels(test);memcpy(object,seed_object,sizeof(object));
        memcpy(site,native_entry,5);incoming();capture(&actual);
        assert(!memcmp(&expected,&actual,sizeof(expected)));
        assert(!memcmp(original_pixels,destination,sizeof(destination)));
        assert(!memcmp(original_object,object,sizeof(object))&&!scratch_used);
        if(reserved_visibility){assert(refusals==forwards+1&&mnm_map_native[0]==count&&fog_queries==2);}
        else{
            assert(refusals==forwards&&mnm_map_native[0]==count+1);
            assert(fog_queries==(fog?(alternate?CELLS:1):0));
            ++matches;
        }
    }
    printf("%u original/native terrain cases matched pixels and caller state. One refusal forwarded.\n",matches);
    return 0;
}
