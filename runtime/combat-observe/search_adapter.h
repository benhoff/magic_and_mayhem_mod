#include "search.h"
#include "search_world.h"
static MnmSearchState combat_search_state;
static void (*move_search_probe)(unsigned,const unsigned*);
static unsigned move_search_thread;
static HANDLE combat_search_file,combat_search_world_file;
static unsigned char* combat_search_world_buffer;
static unsigned combat_search_world_used,combat_search_world_count,combat_search_world_total,combat_search_io;
unsigned combat_search_enter_continue=0x54b806,combat_search_leave_continue=0x54be45,combat_search_coarse_target=0x513370;
unsigned combat_search_coarse_success=0x513294,combat_search_coarse_failure=0x513162;
unsigned combat_search_legal_success=0x512da7,combat_search_legal_failure=0x512df0,combat_search_adjust_continue=0x512ed5;
unsigned combat_search_regions_continue=0x512f25,combat_search_region_failure=0x5130c6,combat_search_region_route_continue=0x512f69,combat_search_stop_continue=0x54bb9b;
#include "search_sites.h"
static void combat_search_close(unsigned reason){
    combat_search_state.phase=0;
    unsigned f[16]={3,combat_search_state.total,combat_search_state.world,reason,combat_search_state.errors,combat_search_state.overflow,combat_search_state.foreign,combat_search_io,combat_search_state.serial,0,0,0,0,0,0,0};
    if(combat_search_file){combat_discovery_write(&combat_search_file,f,16);if(combat_search_file)CloseHandle(combat_search_file);combat_search_file=0;}
    f[1]=combat_search_world_count;f[2]=combat_search_world_total;
    if(combat_search_world_file){combat_discovery_write(&combat_search_world_file,f,16);if(combat_search_world_file)CloseHandle(combat_search_world_file);combat_search_world_file=0;}
}
static void combat_search_outer(unsigned kind,const unsigned* regs){
    if(combat_search_file&&combat_search_state.phase)mnm_search_outer(&combat_search_state,combat_trace_read,0,GetCurrentThreadId(),kind,regs);
}
void combat_search_observe(unsigned kind,const unsigned* regs){
    if(move_search_probe&&move_search_thread==GetCurrentThreadId()){
        const unsigned error=GetLastError();
        move_search_probe(kind,regs);
        SetLastError(error);
    }
    if(!combat_search_file||!combat_search_state.phase)return;unsigned error=GetLastError();
    unsigned* r=mnm_search_probe(&combat_search_state,combat_trace_read,0,GetCurrentThreadId(),kind,regs);
    if(r&&kind==3){
        unsigned capacity=MNM_SEARCH_WORLD_LIMIT-combat_search_world_used;
        if(combat_search_world_count>=16||capacity<8192){++combat_search_state.overflow;}
        else{
            unsigned* h=(unsigned*)(combat_search_world_buffer+combat_search_world_used);unsigned char* body=(unsigned char*)(h+16);
            const unsigned n=mnm_search_world(combat_trace_read,0,combat_search_state.object,r+16,r[298],body,capacity-64);
            if(!n||combat_search_world_total+n+64>64u*1024u*1024u){++combat_search_state.errors;}
            else{
                unsigned hash=2166136261u;for(unsigned i=0;i<n;++i)hash=(hash^body[i])*16777619u;
                for(unsigned i=0;i<16;++i)h[i]=0;
                h[0]=1;h[1]=n+64;h[2]=r[2];h[3]=r[22];h[4]=r[5];h[5]=r[3];h[6]=r[8];h[7]=((unsigned char*)(r+64))[0x20c];h[8]=r[23];h[9]=r[10];h[10]=r[12];h[11]=r[13];h[12]=r[298];h[13]=hash;h[14]=n;h[15]=1;
                r[299]=++combat_search_world_count;combat_search_world_used+=n+64;combat_search_world_total+=n+64;
            }
        }
    }
    mnm_search_seal(r);SetLastError(error);
}
static int combat_search_sites_match(int ordinary){
    for(unsigned i=0;i<9;++i){
        if(ordinary&&i!=0&&i!=1&&i!=8)continue;
        const MnmSearchSite* site=combat_search_sites+i;
        if(!readable((void*)site->address,site->length)||
           !equal((void*)site->address,site->bytes,site->length))return 0;
    }
    return 1;
}
static int combat_search_install(int ordinary){
    if(!combat_search_sites_match(ordinary))return 0;
    /* Acquire each distinct original page once, before modifying any bytes. */
    const unsigned pages[]={0x512000,0x513000,0x54b000};unsigned old[3],restore;
    const unsigned first=ordinary?2:0;
    unsigned acquired=first;
    int ok=1;
    for(;acquired<3;++acquired)if(!VirtualProtect((void*)pages[acquired],4096,0x40,old+acquired)){ok=0;break;}
    if(ok){
        for(unsigned i=0;i<9;++i){if(ordinary&&i!=0&&i!=1&&i!=8)continue;const MnmSearchSite* s=combat_search_sites+i;*(u8*)s->address=i==2?0xe8:0xe9;put((void*)(s->address+1),s->target-s->address-5);for(unsigned j=5;j<s->length;++j)*(u8*)(s->address+j)=0x90;}
        for(unsigned i=first;i<3;++i)if(!FlushInstructionCache(GetCurrentProcess(),(void*)pages[i],4096))ok=0;
        if(!ok){for(unsigned i=0;i<9;++i)if(!ordinary||i==0||i==1||i==8)copy((void*)combat_search_sites[i].address,combat_search_sites[i].bytes,combat_search_sites[i].length);for(unsigned i=first;i<3;++i)FlushInstructionCache(GetCurrentProcess(),(void*)pages[i],4096);}
    }
    while(acquired>first){--acquired;if(!VirtualProtect((void*)pages[acquired],4096,old[acquired],&restore))ok=0;}
    return ok;
}
static int combat_search_open(void){
    char path[2048];unsigned n=GetEnvironmentVariableA("MNM_COMBAT_SEARCH",path,sizeof(path));if(!n)return 1;if(n>=sizeof(path))return 0;
    char selected[16];unsigned len=GetEnvironmentVariableA("MNM_COMBAT_SEARCH_SLOT",selected,sizeof(selected)),slot=0;
    if(!len||len>=sizeof(selected))return 0;for(unsigned i=0;i<len;++i){if(selected[i]<'0'||selected[i]>'9')return 0;slot=slot*10+selected[i]-'0';if(slot>=256)return 0;}combat_search_state.slot=slot;
    if(!combat_search_sites_match(0))return 0;
    combat_search_file=CreateFileA(path,0x40000000,1,0,1,0x80,0);if(combat_search_file==(HANDLE)-1){combat_search_file=0;return 0;}
    n=GetEnvironmentVariableA("MNM_COMBAT_SEARCH_WORLD",path,sizeof(path));if(!n||n>=sizeof(path))goto fail;
    combat_search_world_file=CreateFileA(path,0x40000000,1,0,1,0x80,0);if(combat_search_world_file==(HANDLE)-1){combat_search_world_file=0;goto fail;}
    combat_search_world_buffer=VirtualAlloc(0,MNM_SEARCH_WORLD_LIMIT,0x3000,4);if(!combat_search_world_buffer)goto fail;
    const unsigned a[16]={0x434d4e4d,0x31305253,1,320,8192,2048,0x40209ca7,slot,16,64u*1024u*1024u,0,0,0,0,0,0};
    const unsigned b[16]={0x434d4e4d,0x31305753,1,16,16,32u*1024u*1024u,0x40209ca7,slot,64u*1024u*1024u,0,0,0,0,0,0,0};
    if(!combat_discovery_write(&combat_search_file,a,16)||!combat_discovery_write(&combat_search_world_file,b,16))goto fail;
    if(!combat_search_install(0))goto fail;
    combat_decision_lower_observe=combat_search_outer;
    return 1;
fail:combat_search_io=1;combat_search_close(3);return 0;
}
static void combat_search_begin(void* object){
    move_search_thread=0;
    if(!move_search_probe&&(!combat_search_file||combat_capture_state.frames>=512))return;
    unsigned error=GetLastError();
    if(object==(void*)0x6cbb78&&readable(object,8)&&get(object)==0x5c5dd8&&get((u8*)object+4)==2&&get((void*)0x6f34e0)==(u32)object&&!get((void*)0x68991c)&&!get((void*)0x6c4634)&&!*(u8*)0x6c4859){
        const unsigned thread=GetCurrentThreadId();
        if(move_search_probe)move_search_thread=thread;
        if(combat_search_file&&combat_capture_state.frames<512)
            mnm_search_begin(&combat_search_state,combat_trace_read,0,thread,combat_capture_state.epoch,combat_capture_state.frames);
    }
    SetLastError(error);
}
static void combat_search_end(unsigned post){
    if(!combat_search_file||!combat_search_state.phase)return;unsigned error=GetLastError();
    mnm_search_end(&combat_search_state,combat_trace_read,0,post);
    if(combat_search_state.count&&!combat_discovery_write(&combat_search_file,combat_search_state.records[0],combat_search_state.count*320))combat_search_io=1;
    if(combat_search_world_used){unsigned wrote=0;if(!WriteFile(combat_search_world_file,combat_search_world_buffer,combat_search_world_used,&wrote,0)||wrote!=combat_search_world_used)combat_search_io=1;}
    combat_search_state.count=0;combat_search_world_used=0;
    if(combat_search_state.errors||combat_search_state.overflow||combat_search_state.foreign||combat_search_io)combat_search_close(3);
    SetLastError(error);
}
