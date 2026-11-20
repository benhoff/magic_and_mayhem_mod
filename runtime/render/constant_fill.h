/* Packed constant pixels derived from an admitted fill argument. REP writes
 * ordinary owned storage only; it does not touch original or guarded planes.
 * Like copy(), this PE32 helper uses no CRT or SIMD state. */
static void game_constant_fill(u8* destination,u32 length,u32 bytes,u32 value){
    if(!length)return;
    if(bytes==3){
        for(u32 i=0;i<3;++i)destination[i]=(u8)(value>>(8*i));
        u32 filled=3;
        while(filled<length){
            u32 count=length-filled;if(count>filled)count=filled;
            /* Disjoint ranges; every copied prefix ends on a pixel boundary. */
            copy(destination+filled,destination,count);filled+=count;
        }
        return;
    }
    u32 pattern=bytes==1?(value&255u)*0x01010101u:
                bytes==2?(value&65535u)*0x00010001u:value;
    u32 words=length/4;u8* tail=destination;
    __asm__ volatile("cld; rep stosl" : "+D"(tail), "+c"(words) : "a"(pattern) : "memory", "cc");
    for(u32 i=0;i<(length&3u);++i)tail[i]=(u8)(pattern>>(8*i));
}
