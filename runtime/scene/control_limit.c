#include "control_limit.h"
#include "../../protocols/include/mnm/control_limit_v1.h"

API HANDLE WIN CreateFileMappingA(HANDLE,void*,u32,u32,u32,const char*);
API void* WIN MapViewOfFile(HANDLE,u32,u32,u32,u32);
API int WIN UnmapViewOfFile(void*);
API u32 WIN GetFileSize(HANDLE,u32*);
API void* WIN GetProcAddress(HANDLE,const char*);
API u32 WIN GetCurrentThreadId(void);
API u32 WIN GetTickCount(void);
API void WIN Sleep(u32);

extern void control_limit_layout_entry(void),control_limit_unlock_return(void);
extern void control_limit_copy_entry(void),control_limit_copy_result(void);
static u32 (WIN *lock_serial)(const void*,const void*);
static u32 (WIN *publish)(const void*,const void*,const void*,u32,const u16*);
static u32* channel;
static u32 owner,wrapper,source,canvas,serial,count,ready,copy_destination;
static u8 requests[MNM_CONTROL_LIMIT_REQUEST_BYTES] __attribute__((aligned(4)));

static void bytes_copy(void* dst,const void* src,u32 size){
 u8* d=dst;const u8* s=src;for(u32 i=0;i<size;++i)d[i]=s[i];
}
static u32 memory(u32 address){u32 value;bytes_copy(&value,(const void*)address,4);return value;}
static void increment(u32 field){++channel[field];}

void control_limit_layout(const u32* saved){
 const u32 error=GetLastError();
 const u32 thread=GetCurrentThreadId();
 if(owner && owner!=thread)goto done;
 owner=thread;serial=0;ready=0;count=0;copy_destination=0;
 increment(MNM_CL_REDRAWS);
 wrapper=saved[4];canvas=saved[0];source=memory(wrapper+8);
 serial=lock_serial((void*)source,(void*)canvas);
 if(!serial)channel[MNM_CL_REFUSALS]|=1;
done:SetLastError(error);
}

int control_limit_recording(u32 pixels){
 return channel && serial && !ready && pixels==canvas && GetCurrentThreadId()==owner;
}

void control_limit_glyph(const u32* saved,u32 original_caller,u32 pixels,const void* frame,u32 bytes){
 if(!control_limit_recording(pixels))return;
 u32 refused=0;
 if(count>=MNM_CONTROL_LIMIT_GLYPHS || bytes>MNM_CONTROL_LIMIT_FRAME_BYTES)refused|=2;
 if(original_caller!=0x4a6133)refused|=4;
 if(memory(0x6a2dc8)!=48 || memory(0x6e1f88) || memory(0x6e0008) ||
    memory(0x6cbb6c) || memory(0x6a49b8)!=48 || memory(0x656618)!=22)refused|=8;
 if(refused){serial=0;channel[MNM_CL_REFUSALS]|=refused;return;}
 /* The recovered glyph route has already populated the effective table,
  * including for a cold request. Its warm sentinel is independent. */
 u8* at=requests+count*MNM_CONTROL_LIMIT_RECORD_BYTES;
 u32* fields=(u32*)at;
 for(u32 i=0;i<24;++i)fields[i]=0;
 fields[8]=saved[5];fields[9]=saved[10];fields[12]=48;fields[13]=22;
 fields[15]=saved[11];fields[16]=saved[12];fields[17]=saved[13];fields[19]=bytes;
 bytes_copy(at+96,frame,bytes);
 const u32 zero=0;
 bytes_copy(at+96+28,&zero,4);
 u8* coverage=at+96+bytes;
 bytes_copy(coverage,&zero,4);
 for(u32 i=0;i<3;++i){
  const u32 mask=*(const u16*)(0x6e1f7c+2*i);
  bytes_copy(coverage+4+4*i,&mask,4);
 }
 bytes_copy(coverage+16,(void*)0x6f5dac,256);
 ++count;
}

void control_limit_unlocked(const u32* saved){
 const u32 error=GetLastError();
 if(GetCurrentThreadId()==owner && wrapper==saved[4] && canvas==saved[0]){
  if(saved[7]==0){increment(MNM_CL_UNLOCKS);ready=serial && count;}
  else {serial=0;ready=0;channel[MNM_CL_REFUSALS]|=16;}
 }
 SetLastError(error);
}

void control_limit_copy(const u32* saved){
 const u32 error=GetLastError();
 if(GetCurrentThreadId()!=owner || saved[6]!=wrapper || !ready)goto done;
 ready=0;
 increment(MNM_CL_IMMEDIATE);
 const u32* args=saved+9;
 if(args[1]!=0x6a49e0 || args[2]!=714 || args[3]!=442 || memory(wrapper+8)!=source)goto fallback;
 copy_destination=memory(args[1]+8);
 u32* state=channel+MNM_CL_STATE;
 u32 phase=__atomic_load_n(state,__ATOMIC_ACQUIRE);
 if(phase!=MNM_CL_IDLE && phase!=MNM_CL_REPLY)goto fallback;
 channel[MNM_CL_COUNT]=count;
 bytes_copy((u8*)channel+MNM_CONTROL_LIMIT_HEADER_BYTES,requests,count*MNM_CONTROL_LIMIT_RECORD_BYTES);
 __atomic_store_n(state,MNM_CL_REQUEST,__ATOMIC_RELEASE);
 const u32 started=GetTickCount();
 while(__atomic_load_n(state,__ATOMIC_ACQUIRE)!=MNM_CL_REPLY){
  if(GetTickCount()-started>=20){increment(MNM_CL_TIMEOUTS);goto fallback;}
  Sleep(1);
 }
 if(!channel[MNM_CL_RESULT] || !publish((void*)source,(void*)copy_destination,(void*)canvas,
                                       serial,(const u16*)((u8*)channel+MNM_CONTROL_LIMIT_REPLY_AT)))
  goto fallback;
 increment(MNM_CL_COMMITS);goto done;
fallback:increment(MNM_CL_FALLBACKS);
done:SetLastError(error);
}

void control_limit_copied(const u32* saved){
 const u32 error=GetLastError();
 /* MnmDraw can pass pinned copies of both wrapper records to 0x58c140.
  * Their COM aliases still identify the exact admitted pair. */
 if(copy_destination && GetCurrentThreadId()==owner && saved[2]==714 &&
    memory(saved[0]+8)==source && memory(saved[4]+8)==copy_destination){
  copy_destination=0;
  channel[MNM_CL_COPY_RESULT]=saved[7];
  increment(saved[7]?MNM_CL_COPY_ERRORS:MNM_CL_COPIES);
 }
 SetLastError(error);
}

static int patch(u32 address,void (*target)(void),u8 op,u32 length){
 u32 protection,unused;
 if(!VirtualProtect((void*)address,length,0x40,&protection))return 0;
 u8 buf[10]={op,0,0,0,0,0x90,0x90,0x90,0x90,0x90};
 const u32 displacement=(u32)target-address-5;
 bytes_copy(buf+1,&displacement,4);
 bytes_copy((void*)address,buf,length);
 int flushed=FlushInstructionCache(GetCurrentProcess(),(void*)address,length);
 return VirtualProtect((void*)address,length,protection,&unused) && flushed;
}

int control_limit_install(void){
 char path[260],profile[2];
 const u32 size=GetEnvironmentVariableA("MNM_CONTROL_LIMIT_CHANNEL",path,sizeof path);
 if(!size)return 1;
 const int automatic=GetEnvironmentVariableA("MNM_CONTROL_LIMIT_AUTOMATIC",profile,2)==1 && profile[0]=='1';
 if(size>=sizeof path || (u32)GetModuleHandleA(0)!=0x400000 ||
    GetEnvironmentVariableA("MNM_PUBLIC_RESIDENT_WORLD",profile,2)!=1 || profile[0]!='1')return automatic;
 static const struct {u32 address,length;u8 code[10];} sites[]={
  {0x4de792,5,{0xe8,0x49,0x75,0xfc,0xff}},
  {0x4de79e,6,{0xff,0x92,0x80,0,0,0}},
  {0x4de7a4,6,{0x5f,0x5e,0x5b,0x83,0xc4,0x30}},
  {0x4de89f,5,{0xe8,0x9c,0xd8,0x0a,0x00}},
  {0x58c279,10,{0x8b,0xf0,0x85,0xf6,0x0f,0x84,0xd1,0,0,0}}
 };
 for(u32 i=0;i<sizeof sites/sizeof *sites;++i)
  for(u32 b=0;b<sites[i].length;++b)if(*(const u8*)(sites[i].address+b)!=sites[i].code[b])return automatic;
 HANDLE draw=GetModuleHandleA("MnmDraw.dll");
 if(!draw)return automatic;
 lock_serial=(void*)GetProcAddress(draw,"NativeDrawControlLimitLockV1");
 publish=(void*)GetProcAddress(draw,"NativeDrawControlLimitPublishV1");
 if(!lock_serial || !publish)return automatic;
 HANDLE file=CreateFileA(path,0xc0000000u,3,0,3,0x80,0);
 if(file==(HANDLE)-1)return automatic;
 HANDLE map=GetFileSize(file,0)==MNM_CONTROL_LIMIT_BYTES?CreateFileMappingA(file,0,4,0,0,0):0;
 CloseHandle(file);
 if(!map)return automatic;
 channel=MapViewOfFile(map,6,0,0,MNM_CONTROL_LIMIT_BYTES);
 CloseHandle(map);
 if(!channel)return automatic;
 if(channel[MNM_CL_MAGIC]!=MNM_CONTROL_LIMIT_MAGIC || channel[MNM_CL_VERSION]!=1 ||
    channel[MNM_CL_SIZE]!=MNM_CONTROL_LIMIT_BYTES ||
    __atomic_load_n(channel+MNM_CL_STATE,__ATOMIC_ACQUIRE)!=MNM_CL_IDLE){
  UnmapViewOfFile(channel);channel=0;return automatic;
 }
 return patch(sites[0].address,control_limit_layout_entry,0xe8,5) &&
        patch(sites[2].address,control_limit_unlock_return,0xe9,6) &&
        patch(sites[3].address,control_limit_copy_entry,0xe8,5) &&
        patch(sites[4].address,control_limit_copy_result,0xe9,10);
}
