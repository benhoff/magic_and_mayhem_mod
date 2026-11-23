/* Hash-bound, versioned save companions. All I/O is on the original owner thread. */
API int WIN ReadFile(HANDLE,void*,u32,u32*,void*);
API int WIN CopyFileA(const char*,const char*,int);
API int WIN DeleteFileA(const char*);
API int WIN MoveFileExA(const char*,const char*,u32);
API void* WIN LoadLibraryA(const char*);
API u32 WIN GetPrivateProfileIntA(const char*,const char*,i32,const char*);
API u32 WIN GetPrivateProfileStringA(const char*,const char*,const char*,char*,u32,const char*);
#include "campaign_history_policy.h"
enum { HISTORY_RECORD_BYTES=64,HISTORY_BYTES=96+HISTORY_REALMS*HISTORY_REGIONS*HISTORY_RECORD_BYTES };
static HistoryResult history_results[HISTORY_REALMS][HISTORY_REGIONS];
static u8 history_profile[32];
static int history_enabled,history_internal,history_io_error,history_recovery_save;
static u32 history_file_sequence;
typedef i32 (WIN *HashOpen)(void**,const u16*,const u16*,u32);
typedef i32 (WIN *HashCreate)(void*,void**,u8*,u32,u8*,u32,u32);
typedef i32 (WIN *HashData)(void*,u8*,u32,u32);
typedef i32 (WIN *HashFinish)(void*,u8*,u32,u32);
typedef i32 (WIN *HashDestroy)(void*);
static HashCreate history_hash_create;
static HashData history_hash_data;
static HashFinish history_hash_finish;
static HashDestroy history_hash_destroy;
static void* history_algorithm;
static int history_hash_init(void){
    void* dll=LoadLibraryA("bcrypt.dll");if(!dll)return 0;
    HashOpen open=(HashOpen)GetProcAddress(dll,"BCryptOpenAlgorithmProvider");
    history_hash_create=(HashCreate)GetProcAddress(dll,"BCryptCreateHash");
    history_hash_data=(HashData)GetProcAddress(dll,"BCryptHashData");
    history_hash_finish=(HashFinish)GetProcAddress(dll,"BCryptFinishHash");
    history_hash_destroy=(HashDestroy)GetProcAddress(dll,"BCryptDestroyHash");
    const u16 name[]={'S','H','A','2','5','6',0};
    return open&&history_hash_create&&history_hash_data&&history_hash_finish&&history_hash_destroy&&open(&history_algorithm,name,0,0)>=0;
}
static u32 history_length(const char* s,u32 limit){u32 n=0;while(n<limit&&s[n])++n;return n;}
static int history_same(const char* a,const char* b){u32 n=history_length(a,190);return n<190&&n==history_length(b,190)&&equal(a,b,n+1);}
static int history_append(char* out,u32 size,const char* text){
    u32 at=history_length(out,size),n=history_length(text,size);if(at>=size||n>=size-at)return 0;
    copy(out+at,text,n+1);return 1;
}
static void history_number(char* out,u32 value){
    char digits[11];u32 n=0;do{digits[n++]=(char)('0'+value%10);value/=10;}while(value);
    for(u32 i=0;i<n;++i)out[i]=digits[n-1-i];out[n]=0;
}
static void history_hex(char* out,const u8* bytes,u32 n){
    static const char digits[]="0123456789abcdef";
    for(u32 i=0;i<n;++i){out[i*2]=digits[bytes[i]>>4];out[i*2+1]=digits[bytes[i]&15];}out[n*2]=0;
}
static int history_hash_file(const char* name,u8* out,u32* size){
    if(!history_algorithm)return 0;
    HANDLE file=CreateFileA(name,0x80000000,1,0,3,0x80,0);if(file==(HANDLE)-1)return 0;
    u32 high=0,total=GetFileSize(file,&high);void* hash=0;
    int ok=!high&&total>12&&total<=256u*1024u*1024u&&history_hash_create(history_algorithm,&hash,0,0,0,0,0)>=0;
    u8 block[1024];u32 left=total;
    while(ok&&left){u32 n=left<sizeof(block)?left:sizeof(block),got=0;
        ok=ReadFile(file,block,n,&got,0)&&got==n&&history_hash_data(hash,block,n,0)>=0;left-=n;}
    if(ok)ok=history_hash_finish(hash,out,32,0)>=0;
    if(hash)history_hash_destroy(hash);CloseHandle(file);if(ok&&size)*size=total;return ok;
}
static int history_path(char* out,const char* stem,const char* suffix){
    u32 n=history_length(stem,190);if(!n||n==190)return 0;
    /* Original internal restart/cache stems are admitted separately from user stems. */
    if(stem[0]=='\\'||stem[0]=='/'||stem[0]=='.')return 0;
    for(u32 i=0;i<n;++i)if((u8)stem[i]<32||stem[i]==':'||stem[i]=='/'||stem[i]=='"'||stem[i]=='<'||stem[i]=='>'||stem[i]=='|'||stem[i]=='?'||stem[i]=='*'||(stem[i]=='.'&&i+1<n&&stem[i+1]=='.'))return 0;
    copy(out,"Save\\",6);return history_append(out,256,stem)&&history_append(out,256,suffix);
}
static void history_reset(void){
    volatile u8* p=(u8*)history_results;for(u32 i=0;i<sizeof(history_results);++i)p[i]=0;
    for(u32 i=0;i<32;++i)history_profile[i]=0;history_io_error=0;
}
static int history_profile_set(void){for(u32 i=0;i<32;++i)if(history_profile[i])return 1;return 0;}
static void history_encode(u8* out,const u8* save_hash){
    for(u32 i=0;i<HISTORY_BYTES;++i)((volatile u8*)out)[i]=0;
    copy(out,"MNMCMP01",8);put(out+8,1);put(out+12,0x40209ca7);copy(out+16,save_hash,32);copy(out+48,history_profile,32);
    put(out+80,history_recovery_save?1:0);
    for(u32 r=0;r<HISTORY_REALMS;++r)for(u32 n=0;n<HISTORY_REGIONS;++n){
        HistoryResult* x=&history_results[r][n];u8* p=out+96+(r*HISTORY_REGIONS+n)*64;
        put(p,x->known);put(p+4,x->best);put(p+8,x->difficulty);put(p+12,x->ingredients);put(p+16,x->cache_kind);put(p+20,x->cache_size);copy(p+24,x->cache_hash,32);
        put(p+56,x->available);put(p+60,x->catalog_known);
    }
}
static int history_decode(const u8* in,const u8* save_hash){
    if(!equal(in,"MNMCMP01",8)||get(in+8)!=1||get(in+12)!=0x40209ca7||!equal(in+16,save_hash,32))return 0;
    if(get(in+80)>1)return 0;for(u32 i=84;i<96;++i)if(in[i])return 0;
    u32 nonzero=0;for(u32 i=48;i<80;++i)nonzero|=in[i];if(!nonzero)return 0;
    static HistoryResult next[HISTORY_REALMS][HISTORY_REGIONS];
    for(u32 r=0;r<HISTORY_REALMS;++r)for(u32 n=0;n<HISTORY_REGIONS;++n){
        HistoryResult* x=&next[r][n];const u8* p=in+96+(r*HISTORY_REGIONS+n)*64;
        x->known=get(p);x->best=get(p+4);x->difficulty=get(p+8);x->ingredients=get(p+12);x->cache_kind=get(p+16);x->cache_size=get(p+20);copy(x->cache_hash,p+24,32);
        x->available=get(p+56);x->catalog_known=get(p+60);
        if(!history_result_valid(x))return 0;
    }
    copy(history_results,next,sizeof(next));copy(history_profile,in+48,32);return history_profile_set();
}
static int history_store(const char* stem){
    char save[256],name[256],temp[256],sequence_text[11];u8 hash[32];static u8 data[HISTORY_BYTES];
    if(!history_path(save,stem,".sav")||!history_path(name,stem,".sav.mnm")||!history_hash_file(save,hash,0))return 0;
    if(!history_profile_set())copy(history_profile,hash,32);
    history_encode(data,hash);copy(temp,name,history_length(name,256)+1);history_number(sequence_text,++history_file_sequence);
    if(!history_append(temp,256,".tmp-")||!history_append(temp,256,sequence_text))return 0;
    HANDLE file=CreateFileA(temp,0x40000000,0,0,1,0x80,0);if(file==(HANDLE)-1)return 0;
    u32 done=0;int ok=WriteFile(file,data,sizeof(data),&done,0)&&done==sizeof(data);CloseHandle(file);
    if(ok)ok=MoveFileExA(temp,name,1|8);if(!ok)DeleteFileA(temp);return ok;
}
static void history_restore(const char* stem){
    char save[256],name[256];u8 hash[32];static u8 data[HISTORY_BYTES];history_reset();
    if(!history_path(save,stem,".sav")||!history_path(name,stem,".sav.mnm")||!history_hash_file(save,hash,0))return;
    copy(history_profile,hash,32);
    HANDLE file=CreateFileA(name,0x80000000,1,0,3,0x80,0);if(file==(HANDLE)-1)return;
    u32 done=0;int ok=GetFileSize(file,0)==sizeof(data)&&ReadFile(file,data,sizeof(data),&done,0)&&done==sizeof(data);CloseHandle(file);
    if(!ok||!history_decode(data,hash))history_io_error=1;
}
static int history_cache_stem(char* out,u32 realm,u32 region){
    if(realm>=3||!region||region>19||!history_profile_set())return 0;
    char hex[65],number[11];history_hex(hex,history_profile,32);history_number(number,region);
    copy(out,"__mnm_campaign\\",16);if(!history_append(out,190,hex)||!history_append(out,190,"\\"))return 0;
    const char kind[2]={(char)('A'+realm),0};return history_append(out,190,kind)&&history_append(out,190,"-")&&history_append(out,190,number);
}
