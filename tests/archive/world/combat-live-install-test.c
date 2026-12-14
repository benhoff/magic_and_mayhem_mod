/* Actual production installer/bookkeeping with synthetic PE32 peers. */
#include "rts-controls-freestanding32.h"
#define WIN __attribute__((stdcall))
typedef unsigned char u8;typedef unsigned u32;typedef void* HANDLE;
#define MNM_SEARCH_WORLD_LIMIT (32u*1024u*1024u)
static unsigned enabled=1,fail_protect,fail_flush,fail_open,fail_write,missing_world,fail_read,protects,flushes,opens,writes,closes,error_code=91;
static unsigned peer_ready=1,thread=7,peer_thread=7,peer_session=1,peer_tick=10,peer_reset[256];
static const unsigned pages[5]={0x506000,0x50a000,0x50c000,0x50f000,0x537000};static unsigned protection[5];
static unsigned actors[256][64],world_calls,mutate_world;
static unsigned move_enabled,move_events[32],move_count;
static int readable(const void* p,unsigned n){unsigned a=(unsigned)p;return !fail_read&&a>=0x400000&&n<=0x400000&&a<=0x800000-n;}
static int equal(const void* a,const void* b,unsigned n){return !memcmp(a,b,n);}
static void copy(void* a,const void* b,unsigned n){memcpy(a,b,n);}
static void put(void* p,unsigned n){memcpy(p,&n,4);}
static unsigned get(const void* p){unsigned n;memcpy(&n,p,4);return n;}
static unsigned GetLastError(void){return error_code;}static void SetLastError(unsigned n){error_code=n;}
static unsigned GetCurrentThreadId(void){return thread;}
static unsigned GetEnvironmentVariableA(const char* key,char* out,unsigned n){
    if(!enabled||(!move_enabled&&!strcmp(key,"MNM_ORDINARY_MOVE_TRACE")))return 0;const char* value="fixture";
    if(!strcmp(key,"MNM_COMBAT_LIVE_SLOT"))value="5";
    if(!strcmp(key,"MNM_COMBAT_LIVE_WORLD")&&missing_world)return 0;
    unsigned size=0;while(value[size])++size;if(size>=n)return size+1;memcpy(out,value,size+1);return size;
}
static HANDLE CreateFileA(const char* p,unsigned a,unsigned b,void* c,unsigned d,unsigned e,HANDLE f){(void)p;(void)a;(void)b;(void)c;(void)d;(void)e;(void)f;++opens;return opens==fail_open?(HANDLE)-1:(HANDLE)opens;}
static int CloseHandle(HANDLE h){assert(h==(HANDLE)1||h==(HANDLE)2||h==(HANDLE)3);++closes;return 1;}
static HANDLE GetCurrentProcess(void){return (HANDLE)3;}
static int VirtualProtect(void* at,unsigned size,unsigned mode,unsigned* old){assert(size==4096);++protects;if(protects==fail_protect)return 0;for(unsigned i=0;i<5;++i)if((unsigned)at==pages[i]){*old=protection[i];protection[i]=mode;return 1;}assert(0);return 0;}
static int FlushInstructionCache(HANDLE h,const void* at,unsigned n){assert(h==(HANDLE)3&&n==4096);(void)at;++flushes;return flushes!=fail_flush;}
static void* VirtualAlloc(void* at,unsigned n,unsigned kind,unsigned mode){(void)at;(void)kind;(void)mode;static unsigned char bytes[MNM_SEARCH_WORLD_LIMIT];assert(n==sizeof(bytes));return bytes;}
static int WriteFile(HANDLE h,const void* p,unsigned n,unsigned* wrote,void* unused){(void)h;(void)p;(void)unused;*wrote=n;return 1;}
static int combat_discovery_write(HANDLE* h,const unsigned* words,unsigned count){if(!*h)return 0;if(*h==(HANDLE)3&&count==16&&words[0]<8){
    assert(move_count<32);move_events[move_count++]=words[0];
}++writes;if(writes==fail_write){CloseHandle(*h);*h=0;return 0;}return 1;}
static int combat_trace_read(void* c,unsigned a,void* o,unsigned n){(void)c;if(!readable((void*)a,n))return 0;memcpy(o,(void*)a,n);return 1;}
static int mnm_combat_actor(int(*read)(void*,unsigned,void*,unsigned),void* c,unsigned pool,unsigned slot,unsigned* out){(void)read;(void)c;(void)pool;memcpy(out,actors[slot],64*4);return 1;}
static unsigned mnm_search_world(int(*read)(void*,unsigned,void*,unsigned),void* c,unsigned actor,const unsigned* args,unsigned budget,void* out,unsigned size){
    (void)read;(void)c;assert(actor==0x700000+5*0xe4b&&args[0]==actor&&size>128);
    if(budget==53)assert(move_enabled&&!args[4]&&!args[5]);
    else assert(args[1]==actors[2][8]&&args[2]==actors[2][9]&&args[3]==actors[2][10]&&args[4]==1&&budget==4096);
    ++world_calls;if(mutate_world)++peer_reset[budget==53?5:2];memset(out,0,128);return 128;
}
static unsigned WIN query(unsigned* out,unsigned bytes){
    if(!peer_ready)return 0;memset(out,0,bytes);out[0]=0x494d4e4d;out[1]=0x31304452;out[2]=1;out[3]=bytes;
    out[4]=1;out[5]=peer_session;out[6]=peer_thread;out[7]=0x700000;out[8]=peer_tick;out[9]=256;out[10]=6;memcpy(out+16,peer_reset,sizeof(peer_reset));return bytes;
}
static void* GetModuleHandleA(const char* n){(void)n;return (void*)1;}
static void* GetProcAddress(void* h,const char* n){(void)h;(void)n;return (void*)&query;}
#include "../runtime/combat-observe/live_adapter.h"
void combat_live_birth(void){}void combat_live_target(void){}void combat_live_duplicate(void){}void combat_live_move_active(void){}void combat_live_move_still(void){}void combat_live_coordinate(void){}void combat_live_submit(void){}void combat_live_death(void){}
static unsigned checks, click_records;
static void record_click(unsigned kind,unsigned slot,unsigned target) {
    assert(kind==1&&slot==5&&target==2);
    ++click_records;
}
#define CHECK(x) do{++checks;assert(x);}while(0)
static void reset(void){
    enabled=peer_ready=1;thread=peer_thread=7;peer_tick=10;peer_session=1;
    fail_protect=fail_flush=fail_open=fail_write=missing_world=fail_read=protects=flushes=opens=writes=closes=0;
    combat_live_file=combat_live_world_file=0;combat_live_peer=0;
    combat_live_installed=combat_live_slot=combat_live_world=combat_live_count=combat_live_total=combat_live_error=combat_live_overflow=combat_live_foreign=combat_live_thread=0;
    combat_live_used=combat_live_inputs=combat_live_payload=combat_live_previous_order=0;
    world_calls=mutate_world=move_enabled=move_count=0;
    move_shadow_file=0;
    move_shadow_sequence=move_shadow_epoch=move_shadow_cells=move_shadow_terrain=0;
    move_shadow_identity_epoch=move_shadow_submitted=move_shadow_stop=0;
    move_shadow_order=move_shadow_generation=move_shadow_current=0;
    move_shadow_captures=move_shadow_bytes=0;
    memset(&combat_live_identity,0,sizeof(combat_live_identity));memset(peer_reset,0,sizeof(peer_reset));memset(combat_live_bindings,0,sizeof(combat_live_bindings));
    for(unsigned i=0;i<5;++i)protection[i]=0x20;
    for(unsigned i=0;i<8;++i)memcpy((void*)combat_live_sites[i].address,combat_live_sites[i].bytes,combat_live_sites[i].length);
    for(unsigned i=0;i<256;++i){unsigned p=0x700000+i*0xe4b;put((void*)p,i);put((void*)(p+0xa8),17);put((void*)(p+0xac),0x780000);put((void*)(p+0x174),i==2?1:0);
        memset(actors[i],0,sizeof(actors[i]));actors[i][0]=i;actors[i][1]=17;actors[i][2]=i==2?1:0;actors[i][3]=1;actors[i][4]=100;actors[i][5]=0x780000;actors[i][6]=2;actors[i][7]=2;actors[i][14]=1;}
    put((void*)0x644520,0);put((void*)0x6c54dc,0x760000);put((void*)0x65660c,0x761000);
}
static void unchanged(void){for(unsigned i=0;i<8;++i)CHECK(!memcmp((void*)combat_live_sites[i].address,combat_live_sites[i].bytes,combat_live_sites[i].length));}
static void event(unsigned kind,unsigned slot,unsigned target){unsigned regs[8]={0};regs[1]=0x700000+slot*0xe4b;regs[0]=0x700000+target*0xe4b;regs[6]=kind==8?regs[1]:0;combat_live_observe(kind,regs);CHECK(error_code==91);}
static void submit(unsigned op,unsigned size,unsigned slot,unsigned target){
    unsigned char* c=(void*)0x790000;memset(c,0,21);put(c+4,op);put(c+8,size);c[12]=slot;c[13]=target;
    put((void*)0x791000,(unsigned)c);unsigned regs[8]={0};regs[6]=0x6a2898;regs[3]=0x791000-8;
    combat_live_observe(3,regs);CHECK(error_code==91);
}
static void accept_move(unsigned x){
    const unsigned object=0x700000+5*0xe4b;
    submit(5,21,5,x);put((void*)(object+0x96b),x);event(5,5,0);
}
static int start(void){return combat_live_open()&&combat_live_file&&combat_live_install();}
int main(void){
    CHECK(mmap((void*)0x400000,0x400000,7,MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE,-1,0)==(void*)0x400000);
    reset();CHECK(combat_live_open()&&protects==0&&!combat_live_installed);unchanged();
    combat_live_sample(1);CHECK(combat_live_installed&&protects==10);combat_live_close(2);
    reset();CHECK(combat_live_open());*(u8*)combat_live_sites[6].address=0xe9;combat_live_sample(1);CHECK(!combat_live_installed&&!combat_live_file&&combat_live_error&&protects==0);
    reset();CHECK(start());CHECK(protects==10&&flushes==5&&opens==2&&writes==2);
    for(unsigned i=0;i<8;++i){const MnmLiveSite* p=combat_live_sites+i;CHECK(*(u8*)p->address==(i==1?0xe8:0xe9));CHECK(p->address+5+get((void*)(p->address+1))==p->target);for(unsigned j=5;j<p->length;++j)CHECK(*(u8*)(p->address+j)==0x90);}
    for(unsigned i=0;i<5;++i)CHECK(protection[i]==0x20);combat_live_close(2);CHECK(closes==2);
    reset();enabled=0;CHECK(combat_live_open()&&protects==0&&opens==0);unchanged();
    for(unsigned i=0;i<8;++i){reset();*(u8*)combat_live_sites[i].address=0x90;CHECK(!start()&&protects==0&&opens==0);}
    for(unsigned i=1;i<=10;++i){reset();fail_protect=i;CHECK(!start()&&!combat_live_file&&!combat_live_world_file);if(i<=5)unchanged();}
    for(unsigned i=1;i<=5;++i){reset();fail_flush=i;CHECK(!start());unchanged();for(unsigned j=0;j<5;++j)CHECK(protection[j]==0x20);}
    for(unsigned i=1;i<=2;++i){reset();fail_open=i;CHECK(!start());unchanged();reset();fail_write=i;CHECK(!start());unchanged();}
    reset();missing_world=1;CHECK(!start());unchanged();reset();fail_read=1;CHECK(!start()&&opens==0);
    /* The first sample can fall between original submit and commit. */
    reset();CHECK(start());submit(7,14,5,2);
    unsigned submission=combat_live_identity.actors[5].pending;
    CHECK(submission&&!mnm_live_attack(&combat_live_identity,5));
    combat_live_sample(1);
    CHECK(combat_live_identity.actors[5].pending==submission&&!mnm_live_attack(&combat_live_identity,5));
    event(4,5,2);
    CHECK(combat_live_identity.actors[5].accepted_submission==submission&&mnm_live_attack(&combat_live_identity,5));
    combat_live_close(2);
    /* The synthetic Move fences one actor without entering the click stream. */
    reset();CHECK(start());event(4,5,2);event(4,9,2);
    combat_live_attack_record=record_click;
    unsigned char* queued=(void*)0x790000;
    memset(queued,0,21);put(queued+4,5);put(queued+8,21);queued[12]=5;queued[13]=3;
    MenuCombatYieldMoveV1(queued);
    submission=combat_live_identity.actors[5].pending;
    CHECK(error_code==91&&submission&&!click_records&&!mnm_live_attack(&combat_live_identity,5));
    CHECK(mnm_live_attack(&combat_live_identity,9));
    put((void*)(0x700000+5*0xe4b+0x96b),3);
    event(5,5,0);
    CHECK(combat_live_identity.actors[5].accepted_submission==submission&&!combat_live_identity.actors[5].pending);
    submit(7,14,5,2);event(4,5,2);
    CHECK(click_records==1&&mnm_live_attack(&combat_live_identity,5)&&mnm_live_attack(&combat_live_identity,9));
    put((void*)(0x700000+5*0xe4b+0x96b),0);
    combat_live_attack_record=0;combat_live_close(2);
    /* Real callback path and frame gates; no fabricated acceptance from a submit. */
    reset();CHECK(start());event(4,5,2);CHECK(mnm_live_attack(&combat_live_identity,5));
    combat_live_sample(1);CHECK(!combat_live_error&&combat_live_world==1&&world_calls==1&&combat_live_inputs==1);
    submit(5,21,5,0);CHECK(!mnm_live_attack(&combat_live_identity,5));
    event(4,5,2);CHECK(!mnm_live_attack(&combat_live_identity,5));
    event(5,5,0);CHECK(!combat_live_identity.actors[5].pending&&!mnm_live_attack(&combat_live_identity,5));
    submit(7,14,5,2);event(4,5,2);CHECK(mnm_live_attack(&combat_live_identity,5));
    actors[2][2]=2;combat_live_sample(2);CHECK(!mnm_live_attack(&combat_live_identity,5));actors[2][2]=1;
    event(4,5,2);actors[2][4]=0;combat_live_sample(3);CHECK(!mnm_live_attack(&combat_live_identity,5));actors[2][4]=100;
    event(4,5,2);event(2,2,0);CHECK(!mnm_live_attack(&combat_live_identity,5));
    event(4,5,2);event(8,2,0);CHECK(!mnm_live_attack(&combat_live_identity,5));
    event(4,5,2);peer_session++;combat_live_previous_order=combat_live_identity.actors[5].order;combat_live_sample(4);CHECK(!mnm_live_attack(&combat_live_identity,5)&&combat_live_identity.epoch==2);
    event(4,5,2);actors[5][5]++;combat_live_sample(5);CHECK(!mnm_live_attack(&combat_live_identity,5));
    event(4,5,2);peer_ready=0;combat_live_sample(6);CHECK(combat_live_identity.failed&&!mnm_live_attack(&combat_live_identity,5));combat_live_close(3);
    reset();CHECK(start());event(4,5,2);thread=8;event(4,5,2);CHECK(combat_live_foreign);combat_live_close(3);
    reset();CHECK(start());event(4,5,2);mutate_world=1;combat_live_sample(1);CHECK(combat_live_error&&!combat_live_inputs&&!combat_live_file);
    reset();CHECK(start());event(4,5,2);submit(99,12,0,0);CHECK(!mnm_live_attack(&combat_live_identity,5));event(4,5,2);CHECK(!mnm_live_attack(&combat_live_identity,5));combat_live_close(2);
    reset();move_enabled=1;CHECK(start());
    submit(5,21,5,1);combat_live_sample(1);CHECK(!move_count&&!world_calls);
    event(5,5,0);combat_live_sample(2);CHECK(!move_count&&!world_calls); /* mismatched commit */
    accept_move(2);combat_live_sample(3);CHECK(move_count==1&&move_events[0]==2&&world_calls==1);
    accept_move(0);combat_live_sample(4);CHECK(move_count==2&&move_events[1]==3&&world_calls==1);
    accept_move(3);combat_live_sample(5);
    accept_move(4);combat_live_sample(6);CHECK(move_count==5&&move_events[3]==4&&move_events[4]==2);
    put((void*)0x65660c,0x762000);combat_live_sample(7);CHECK(move_count==6&&move_events[5]==1&&!move_shadow_current);
    accept_move(5);combat_live_sample(8);CHECK(move_count==7&&move_shadow_epoch==2);
    event(2,5,0);combat_live_sample(9);CHECK(move_count==8&&move_events[7]==5);
    mutate_world=1;accept_move(6);combat_live_sample(10);CHECK(move_count==9&&move_events[8]==6);
    combat_live_close(2);CHECK(move_count==10&&move_events[9]==7);
    reset();move_enabled=1;CHECK(start());unsigned char* autonomous=(void*)0x790000;
    memset(autonomous,0,21);put(autonomous+4,5);put(autonomous+8,21);autonomous[12]=5;autonomous[13]=7;
    MenuCombatYieldMoveV1(autonomous);put((void*)(0x700000+5*0xe4b+0x96b),7);event(5,5,0);
    combat_live_sample(1);CHECK(!move_count&&!world_calls);combat_live_close(2);
    printf("live installer/adapter checks: %u\n",checks);return 0;
}
