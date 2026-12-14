/* Minimal supplied OS dependencies for executing the identical 32-bit thiscall
 * reference under FEX when a compatible Wine loader is unavailable. */
typedef unsigned int u32;
typedef unsigned char u8;
#define API
#define WIN __attribute__((stdcall))
static u32 reference_error;
__attribute__((noreturn)) void WIN ExitProcess(u32 code){
    __asm__ volatile("int $0x80"::"a"(1),"b"(code):"memory");
    __builtin_unreachable();
}
u32 WIN GetLastError(void){return reference_error;}
void WIN SetLastError(u32 value){reference_error=value;}
u32 WIN GetTickCount(void){return 100;}
int WIN VirtualProtect(void* address,u32 size,u32 protection,u32* old){
    (void)address;(void)size;(void)protection;*old=0x40;return 1;
}
static void reference_image(void){
    const u32 args[6]={0x400000,0x310000,7,0x32,~0u,0};u32 result;
    __asm__ volatile("int $0x80":"=a"(result):"a"(90),"b"(args):"memory");
    if(result!=0x400000)ExitProcess(90);
}
void start(void);
void _start(void){reference_image();start();ExitProcess(91);}
