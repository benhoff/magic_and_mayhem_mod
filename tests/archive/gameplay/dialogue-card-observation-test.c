/* Private i386 address-space controls, no original game or rendering executed. */
#include "rts-controls-freestanding32.h"
#include "../runtime/shadow/win32_min.h"
static u32 get(const void* p){const u8* b=p;return b[0]|(u32)b[1]<<8|(u32)b[2]<<16|(u32)b[3]<<24;}
static void put(void* p,u32 n){u8* b=p;for(u32 i=0;i<4;++i)b[i]=n>>(i*8);}
static void copy(void* out,const void* in,u32 n){memcpy(out,in,n);}
static int equal(const void* a,const void* b,u32 n){return !memcmp(a,b,n);}
static int readable(const void* p,u32 n){u32 a=(u32)p;return a>=0x400000&&a<=0x800000&&n<=0x800000-a;}
API u32 WIN GetFileSize(HANDLE,u32*);
API HANDLE WIN CreateFileMappingA(HANDLE,void*,u32,u32,u32,const char*);
API void* WIN MapViewOfFile(HANDLE,u32,u32,u32,u32);
API int WIN UnmapViewOfFile(void*);

static int owner=1;
static struct {u32 active;} dialogue_skip;
static int dialogue_skip_owner(void* object){return owner&&object==(void*)0x6cbb78;}
#include "../runtime/menu/dialogue_card.h"
static u32 words[16]={MNM_DIALOGUE_CARD_MAGIC0,MNM_DIALOGUE_CARD_MAGIC1,1,64};
static u32 checks;
#define CHECK(v) do{assert(v);++checks;}while(0)
static int trace_enabled;
static u32 file_opens,trace_rows;
u32 WIN GetEnvironmentVariableA(const char* name,char* out,u32 size){
    /* Poison everything beyond the returned NUL: no implicit zero padding. */
    memset(out,0xa5,size);
    if(!strcmp(name,"MNM_MENU_CHANNEL")){copy(out,"channel",sizeof("channel"));return 7;}
    CHECK(!strcmp(name,"MNM_DIALOGUE_CARD_TRACE"));
    if(trace_enabled){copy(out,"1",2);return 1;}out[0]=0;return 0;
}
HANDLE WIN CreateFileA(const char* path,u32 access,u32 share,void* security,u32 mode,u32 flags,HANDLE template){
    (void)share;(void)security;(void)flags;(void)template;
    if(mode==2){CHECK(trace_enabled&&access==0x40000000&&!strcmp(path,"channel.dialogue-trace"));return (HANDLE)2;}
    CHECK(mode==3&&access==0xc0000000&&!strcmp(path,"channel.dialogue"));++file_opens;return (HANDLE)1;
}
u32 WIN GetFileSize(HANDLE file,u32* high){CHECK(file==(HANDLE)1);*high=0;return sizeof(words);}
HANDLE WIN CreateFileMappingA(HANDLE file,void* security,u32 protect,u32 high,u32 low,const char* name){
    (void)security;(void)name;CHECK(file==(HANDLE)1&&protect==4&&!high&&!low);return (HANDLE)3;
}
int WIN CloseHandle(HANDLE handle){CHECK(handle==(HANDLE)1||handle==(HANDLE)3);return 1;}
void* WIN MapViewOfFile(HANDLE handle,u32 access,u32 high,u32 low,u32 size){
    CHECK(handle==(HANDLE)3&&access==6&&!high&&!low&&size==sizeof(words));return words;
}
int WIN UnmapViewOfFile(void* p){CHECK(p==words);return 1;}
int WIN WriteFile(HANDLE handle,const void* p,u32 size,u32* written,void* overlapped){
    (void)p;CHECK(handle==(HANDLE)2&&size==60&&!overlapped);*written=size;++trace_rows;return 1;
}
static u32 checksum(void){u32 sum=0;for(u32 i=0x400000;i<0x800000;++i)sum=sum*33+*(u8*)i;return sum;}
static void sample(int ready){
    u32 before=checksum(),sequence=words[4];dialogue_card_sample((void*)0x6cbb78);
    CHECK(words[5]==(u32)ready&&words[4]==sequence+2&&checksum()==before);
    if(!ready)for(u32 i=5;i<16;++i)CHECK(!words[i]);
}
static void field(u32 address,u32 value){u32 before=get((void*)address);put((void*)address,value);sample(0);put((void*)address,before);sample(1);}
int main(void){
    CHECK(mmap((void*)0x400000,0x400000,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE,-1,0)==(void*)0x400000);
    dialogue_card_open();CHECK(dialogue_card_words==words&&file_opens==1&&!dialogue_card_trace);
    dialogue_card_open();CHECK(file_opens==1);
    dialogue_card_opened=0;dialogue_card_words=0;trace_enabled=1;
    dialogue_card_open();CHECK(dialogue_card_words==words&&file_opens==2&&dialogue_card_trace==(HANDLE)2);
    *(u8*)0x6c4859=1;*(u8*)0x6c485b=1;*(u8*)0x6de6d5=1;
    put((void*)(0x6c4838+0x6d),0x720000);put((void*)0x720008,0x6a49e0);
    put((void*)0x72001c,410);put((void*)0x720020,160);put((void*)0x72002c,215);put((void*)0x720030,220);
    sample(1);CHECK(words[7]==1&&words[8]==215&&words[9]==220&&words[10]==410&&words[11]==160&&words[12]==800&&words[13]==600);
    u32 epoch=words[6];sample(1);CHECK(words[6]==epoch&&words[7]==1);
    field(0x720008,0);field(0x72001c,0);field(0x720020,0);field(0x72002c,0xffffffff);field(0x720030,500);
    field(0x6c4838+0x6d,0x7ffff0);field(0x6c4838+0x6d,0);
    dialogue_skip.active=1;sample(0);dialogue_skip.active=0;sample(1);
    *(u8*)0x6c485b=0;sample(0);*(u8*)0x6c485b=1;sample(1);CHECK(words[7]==1);
    put((void*)(0x6c4838+0x40),1);sample(1);CHECK(words[7]==2);sample(1);CHECK(words[7]==2);
    put((void*)(0x6c4838+0x40),2);sample(0);put((void*)(0x6c4838+0x40),3);sample(0);
    *(u8*)0x6c485a=1;sample(0);*(u8*)0x6c485a=0;sample(1);CHECK(words[6]!=epoch&&words[7]==1);
    *(u8*)0x6de6d5=0;sample(1);CHECK(words[12]==640&&words[13]==480);
    *(u8*)0x6de6d5=2;sample(0);*(u8*)0x6de6d5=0;sample(1);
    owner=0;sample(0);owner=1;sample(1);CHECK(words[7]==1);
    *(u8*)0x6c4859=0;sample(0);*(u8*)0x6c4859=1;sample(1);
    CHECK(mnm_dialogue_card_header(words));words[2]=2;CHECK(!mnm_dialogue_card_header(words));
    CHECK(trace_rows>0&&trace_rows<=128);
    printf("{\"success\":true,\"checks\":%u,\"original_game_executed\":false}\n",checks);return 0;
}
