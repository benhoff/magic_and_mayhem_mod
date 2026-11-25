/* Actual optional dispatch helper, synthetic APIs; no original game. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint32_t u32;
#define WIN
static void* continuous_map;
static u32 continuous_resident,continuous_public_bind,continuous_generation_low=31,continuous_generation_high=2,continuous_nonce_low=77,continuous_nonce_high=8;
static u32 error_code=91,calls,module_calls,proc_calls,module_available=1,peer_available=1;
static u32 GetLastError(void){return error_code;}
static void SetLastError(u32 n){error_code=n;}
static u32 GetCurrentThreadId(void){return 7;}
static u32 peer(u32 owner,u32 low,u32 high,u32 nonce_low,u32 nonce_high){
 assert(owner==7&&low==31&&high==2&&nonce_low==77&&nonce_high==8);++calls;error_code=12;return 1;
}
static void* GetModuleHandleA(const char* name){assert(!strcmp(name,"MnmMenu.dll"));++module_calls;error_code=1;return module_available?(void*)1:0;}
/* memcpy avoids nonportable function/object pointer conversions in host C. */
typedef u32 (*Fn)(u32,u32,u32,u32,u32);
static Fn GetProcAddress(void* module,const char* name){assert(module==(void*)1&&!strcmp(name,"MenuOrderLinesFrameV2"));++proc_calls;return peer_available?peer:0;}
#include "../runtime/scene/order_lines_frame.h"
int main(void){
 continuous_order_lines_frame();assert(!calls&&!module_calls&&error_code==91);
 continuous_map=(void*)1;continuous_order_lines_frame();assert(!calls&&!module_calls);
 continuous_resident=1;continuous_order_lines_frame();assert(!calls&&!module_calls);
 continuous_public_bind=1;module_available=0;continuous_order_lines_frame();assert(!calls&&module_calls==1&&error_code==91);
 module_available=1;peer_available=0;continuous_order_lines_frame();assert(!calls&&proc_calls==1&&error_code==91);
 peer_available=1;continuous_order_lines_frame();assert(calls==1&&proc_calls==2&&error_code==91);
 continuous_order_lines_frame();assert(calls==2&&proc_calls==2&&error_code==91);
 puts("{\"success\":true,\"optional_peer_cases\":7,\"original_game_executed\":false}");return 0;
}
