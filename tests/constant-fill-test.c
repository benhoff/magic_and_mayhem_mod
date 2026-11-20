/* Independent byte oracle over the actual PE32 packed-fill implementation. */
#include "../runtime/shadow/win32_min.h"
static void copy(void* to,const void* from,u32 length){
    __asm__ volatile("cld; rep movsb" : "+D"(to), "+S"(from), "+c"(length) : : "memory", "cc");
}
#include "../runtime/render/constant_fill.h"
static u8 storage[800*600*4+64];
static void check(u32 bytes,u32 pixels,u32 offset,u32 value){
    const u32 length=bytes*pixels;
    for(u32 i=0;i<length+64;++i)storage[i]=0xa7;
    SetLastError(0x12345678);
    game_constant_fill(storage+16+offset,length,bytes,value);
    if(GetLastError()!=0x12345678)ExitProcess(2);
    for(u32 i=0;i<length+64;++i){
        u8 expected=i<16+offset||i>=16+offset+length?0xa7:
                    (u8)(value>>(8*((i-16-offset)%bytes)));
        if(storage[i]!=expected)ExitProcess(3);
    }
}
void start(void){
    const u32 values[]={0,0xffffffffu,0x12345678,0xa55a01ff,0x01020304,0xdeadbeef};
    const u32 counts[]={0,1,2,3,4,5,7,8,9,15,16,17,31,32,33,255,256,257,1025};
    for(u32 bytes=1;bytes<=4;++bytes)
        for(u32 offset=0;offset<8;++offset)
            for(u32 c=0;c<sizeof(counts)/sizeof(*counts);++c)
                for(u32 v=0;v<sizeof(values)/sizeof(*values);++v)
                    check(bytes,counts[c],offset,values[v]);
    for(u32 bytes=1;bytes<=4;++bytes)
        for(u32 offset=0;offset<8;offset+=7)
            for(u32 v=0;v<sizeof(values)/sizeof(*values);++v)
                check(bytes,800*600,offset,values[v]);
    ExitProcess(0);
}
