/* Admission-only renderer service. No rendering/driver equivalence is claimed. */
#include "../runtime/shadow/win32_min.h"
static u32 allowed,calls;
__declspec(dllexport) u32 WIN RenderPrepareStorageV1(u32 consumer){
    if(consumer!=1)ExitProcess(220);++calls;SetLastError(777);return allowed;
}
__declspec(dllexport) u32 WIN HistoryPanelControl(u32 value){allowed=value;return calls;}
int WIN DllMain(void* module,u32 reason,void* reserved){(void)module;(void)reason;(void)reserved;return 1;}
