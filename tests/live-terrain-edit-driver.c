/* Private PE32 test only. Request one original cell reset from its normal
 * engine thread after World reaches a populated map. The observed mutation
 * still runs the original 004eb8a0 implementation. This DLL is never staged
 * by the player. */
#include "../runtime/shadow/win32_min.h"

typedef u32 (__attribute__((thiscall)) *Call)(void*);
static char witness_path[1024];
static int attempted;

static u32 word(const void* p) {
    const u8* b=p;
    return (u32)b[0] | (u32)b[1]<<8 | (u32)b[2]<<16 | (u32)b[3]<<24;
}
static u32 half(const u8* p) {
    return (u32)p[0] | (u32)p[1]<<8;
}
static void witness(u32 ordinal,u32 before,u32 after) {
    HANDLE file=CreateFileA(witness_path,0x40000000,1,0,1,0x80,0);
    if (file==(HANDLE)-1) return;
    const u32 words[]={ordinal,before,after,word((void*)0x6c4830)};
    u32 written;
    WriteFile(file,words,sizeof(words),&written,0);
    CloseHandle(file);
}
static void request_reset(void) {
    const u32 w=word((void*)0x6c5494), h=word((void*)0x6c5498), z=word((void*)0x6c549c);
    const u32 base=word((void*)0x6c54dc);
    if (w<8 || w>128 || h<8 || h>128 || z<4 || z>32 || !base ||
        word((void*)0x6c54a0)!=w*h || word((void*)0x6c54a4)!=w*h*z) return;
    const u32 intercepted=0x46f4c9+word((void*)0x46f4c5);
    u32 region[7];
    if (*(const u8*)0x46f4c4!=0xe8 ||
        !GetModuleHandleA("MnmTerrainHandoff.dll") ||
        VirtualQuery((const void*)intercepted,region,sizeof(region))!=sizeof(region) ||
        (void*)region[1]!=GetModuleHandleA("MnmTerrainHandoff.dll")) return;
    for (u32 layer=2; layer+1<z; ++layer)
        for (u32 y=2; y+2<h; ++y)
            for (u32 x=2; x+2<w; ++x) {
                const u32 ordinal=(layer*h+y)*w+x;
                u8* cell=(u8*)(base+ordinal*12);
                const u32 kind=half(cell);
                if (!kind || half(cell+2)!=0xffff || half(cell+4)!=0xffff ||
                    half(cell+6)!=0xffff || (half(cell+10)&0x200b)) continue;
                attempted=1;
                ((Call)intercepted)(cell);
                witness(ordinal,kind,half(cell));
                return;
            }
}
static u32 __attribute__((fastcall)) world(void* receiver,void* unused) {
    (void)unused;
    const u32 result=((Call)0x4724c0)(receiver);
    const u32 error=GetLastError();
    if (!attempted && receiver==(void*)0x6cbb78 && word((void*)0x6c4830)>=2)
        request_reset();
    SetLastError(error);
    return result;
}
__declspec(dllexport) void TerrainEditDriverAnchor(void) {}
int WIN DllMain(void* instance,u32 reason,void* reserved) {
    (void)instance; (void)reserved;
    if (reason!=1) return 1;
    const u32 length=GetEnvironmentVariableA("MNM_TERRAIN_EDIT_FIXTURE_RESULT",witness_path,sizeof(witness_path));
    u8* site=(void*)0x46b7de;
    if (!length || length>=sizeof(witness_path) || GetModuleHandleA(0)!=(void*)0x400000 ||
        site[0]!=0xe8 || word(site+1)!=0x6cdd) return 0;
    u32 old,unused;
    if (!VirtualProtect(site,5,0x40,&old)) return 0;
    const u32 relative=(u32)&world-0x46b7e3;
    for (u32 i=0; i<4; ++i) site[i+1]=(u8)(relative>>(8*i));
    FlushInstructionCache(GetCurrentProcess(),site,5);
    return VirtualProtect(site,5,old,&unused);
}
