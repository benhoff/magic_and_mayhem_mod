#include "../../protocols/include/mnm/world_reply_wake_v1.h"

API HANDLE WIN FindFirstChangeNotificationA(const char*, int, u32);
API int WIN FindNextChangeNotification(HANDLE);
API int WIN FindCloseChangeNotification(HANDLE);
API u32 WIN WaitForSingleObject(HANDLE, u32);

static HANDLE minimap_wake_event;
static const u32* minimap_wake_mode;

static void minimap_wake_close(void){
 if(minimap_wake_event)FindCloseChangeNotification(minimap_wake_event);
 if(minimap_wake_mode)UnmapViewOfFile((const u8*)minimap_wake_mode-MNM_REPLY_WAKE_MODE);
 minimap_wake_event=0;
 minimap_wake_mode=0;
}

static void minimap_wake_open(char* path,u32 length,u32 capacity){
 char enabled[2];
 if(GetEnvironmentVariableA("MNM_MINIMAP_HOST_REPLY_WAKE",enabled,sizeof(enabled))!=1 ||
    enabled[0]!='1')return;
 static const char suffix[]=MNM_REPLY_WAKE_SUFFIX "\\" MNM_REPLY_WAKE_FILE;
 if(length+sizeof(suffix)>capacity)return;
 for(u32 i=0;i<sizeof(suffix);++i)path[length+i]=suffix[i];
 HANDLE file=CreateFileA(path,0x80000000,3,0,3,0x80,0);
 if(file==(HANDLE)-1)return;
 u32 high=0;
 HANDLE mapping=0;
 if(GetFileSize(file,&high)==MNM_REPLY_WAKE_BYTES && !high)
  mapping=CreateFileMappingA(file,0,2,0,0,0);
 CloseHandle(file);
 if(!mapping)return;
 const u8* view=MapViewOfFile(mapping,4,0,0,MNM_REPLY_WAKE_BYTES);
 CloseHandle(mapping);
 if(!view)return;
 minimap_wake_mode=(const u32*)(view+MNM_REPLY_WAKE_MODE);
 for(u32 i=0;i<8;++i)if(view[i]!=MNM_REPLY_WAKE_MAGIC[i]){
  minimap_wake_close();
  return;
 }
 if(__atomic_load_n(minimap_wake_mode,__ATOMIC_ACQUIRE)!=MNM_REPLY_WAKE_BLOCK){
  minimap_wake_close();
  return;
 }
 path[length+sizeof(MNM_REPLY_WAKE_SUFFIX)-1]=0;
 HANDLE event=FindFirstChangeNotificationA(path,0,0x10);
 if(event==(HANDLE)-1)minimap_wake_close();
 else minimap_wake_event=event;
}

static int minimap_wait_for_reply(const u32* response,u32 sequence,u32 start){
 int block=minimap_wake_event!=0;
 while(__atomic_load_n(response,__ATOMIC_ACQUIRE)!=sequence){
  const u32 elapsed=GetTickCount()-start;
  if(elapsed>=75)return 0;
  if(!block || __atomic_load_n(minimap_wake_mode,__ATOMIC_ACQUIRE)!=MNM_REPLY_WAKE_BLOCK){
   Sleep(1);
   continue;
  }
  /* Bound the cost of a lost notification. Poll for the rest of this reply
   * after one timed wait, under the same deadline. */
  const u32 remaining=75-elapsed;
  const u32 result=WaitForSingleObject(minimap_wake_event,remaining<2?remaining:2);
  if(result==258)block=0;
  else if(result || !FindNextChangeNotification(minimap_wake_event)){
   minimap_wake_close();
   block=0;
  }
  /* Rearm before checking the sequence, including after unrelated wakes. */
 }
 return 1;
}
