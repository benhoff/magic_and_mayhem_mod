#include <assert.h>
#include <stdint.h>
#include <string.h>

typedef uint32_t u32;
typedef uint8_t u8;
typedef void* HANDLE;
#define API
#define WIN

static u32 now, response, mode_after_wait, wait_result, reply_at;
static u32 waits, polls, rearms, closes, wait_ms;
static int rearm_ok, first_wake_is_spurious, enabled;
static union {u32 words[4]; u8 bytes[16];} sidecar;
static const HANDLE event = (HANDLE)1;

u32 GetTickCount(void){return now;}
void Sleep(u32 milliseconds){
 assert(milliseconds==1);
 ++polls;
 ++now;
 if(now==reply_at)response=7;
}
u32 GetEnvironmentVariableA(const char* name,char* value,u32 size){
 assert(!strcmp(name,"MNM_MINIMAP_HOST_REPLY_WAKE") && size==2);
 if(enabled)value[0]='1';
 return enabled;
}
HANDLE CreateFileA(const char* path,u32 access,u32 share,void* security,u32 creation,u32 flags,HANDLE template){
 (void)access;(void)share;(void)security;(void)creation;(void)flags;(void)template;
 assert(!strcmp(path,"Z:\\session\\map.bin.reply-wake-v1\\notify"));
 return (HANDLE)2;
}
u32 GetFileSize(HANDLE file,u32* high){assert(file==(HANDLE)2);*high=0;return 16;}
HANDLE CreateFileMappingA(HANDLE file,void* security,u32 protection,u32 high,u32 size,const char* name){
 (void)security;(void)protection;(void)high;(void)size;(void)name;
 assert(file==(HANDLE)2);
 return (HANDLE)3;
}
void* MapViewOfFile(HANDLE mapping,u32 access,u32 high,u32 low,u32 size){
 (void)access;(void)high;(void)low;
 assert(mapping==(HANDLE)3 && size==16);
 return sidecar.bytes;
}
int CloseHandle(HANDLE handle){assert(handle==(HANDLE)2 || handle==(HANDLE)3);return 1;}
int UnmapViewOfFile(const void* view){assert(view==sidecar.bytes);return 1;}

#include "../runtime/canvas-writers/minimap_reply_wake.h"

HANDLE FindFirstChangeNotificationA(const char* path,int recursive,u32 filter){
 assert(!strcmp(path,"Z:\\session\\map.bin.reply-wake-v1") && !recursive && filter==0x10);
 return event;
}
int FindNextChangeNotification(HANDLE handle){assert(handle==event);++rearms;return rearm_ok;}
int FindCloseChangeNotification(HANDLE handle){assert(handle==event);++closes;return 1;}
u32 WaitForSingleObject(HANDLE handle,u32 timeout){
 assert(handle==event && timeout>0 && timeout<=2);
 ++waits;
 wait_ms=timeout;
 now+=timeout;
 sidecar.words[2]=mode_after_wait;
 if(!first_wake_is_spurious || waits>1)if(now==reply_at)response=7;
 return wait_result;
}

static void reset(int wake){
 minimap_wake_close();
 char path[80]="Z:\\session\\map.bin";
 memcpy(sidecar.bytes,MNM_REPLY_WAKE_MAGIC,8);
 sidecar.words[2]=MNM_REPLY_WAKE_BLOCK;
 now=100;
 response=waits=polls=rearms=closes=wait_ms=wait_result=0;
 reply_at=102;
 rearm_ok=1;
 first_wake_is_spurious=0;
 mode_after_wait=MNM_REPLY_WAKE_BLOCK;
 enabled=wake;
 minimap_wake_open(path,(u32)strlen(path),sizeof(path));
 assert(!!minimap_wake_event==wake);
}

int main(void){
 reset(0);
 assert(minimap_wait_for_reply(&response,7,100) && polls==2 && !waits);
 reset(1);
 response=7;
 assert(minimap_wait_for_reply(&response,7,100) && !waits && !polls);
 reset(1);
 assert(minimap_wait_for_reply(&response,7,100) && waits==1 && rearms==1 && !polls);
 reset(1);
 first_wake_is_spurious=1;
 reply_at=104;
 assert(minimap_wait_for_reply(&response,7,100) && waits==2 && rearms==2 && !polls);
 reset(1);
 reply_at=105;
 wait_result=258;
 assert(minimap_wait_for_reply(&response,7,100) && waits==1 && !rearms && polls==3);
 reset(1);
 reply_at=105;
 rearm_ok=0;
 assert(minimap_wait_for_reply(&response,7,100) && waits==1 && closes==1 && polls==3);
 reset(1);
 reply_at=103;
 wait_result=0xffffffff;
 assert(minimap_wait_for_reply(&response,7,100) && waits==1 && closes==1 && !rearms && polls==1);
 reset(1);
 reply_at=104;
 mode_after_wait=MNM_REPLY_WAKE_POLL;
 assert(minimap_wait_for_reply(&response,7,100) && waits==1 && polls==2);
 reset(1);
 reply_at=0;
 wait_result=258;
 assert(!minimap_wait_for_reply(&response,7,26) && wait_ms==1 && !polls && now==101);
 reset(1);
 now=0xffffffff;
 reply_at=1;
 assert(minimap_wait_for_reply(&response,7,now) && waits==1 && !polls);
 minimap_wake_close();
 return 0;
}
