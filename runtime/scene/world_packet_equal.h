#ifndef MNM_WORLD_PACKET_EQUAL_H
#define MNM_WORLD_PACKET_EQUAL_H

typedef unsigned char MnmWorldBytes16 __attribute__((vector_size(16), aligned(1), may_alias));
typedef char MnmWorldMask16 __attribute__((vector_size(16)));

static inline unsigned mnm_world_packet_word(const unsigned char* p){
    return p[0] | (unsigned)p[1]<<8 | (unsigned)p[2]<<16 | (unsigned)p[3]<<24;
}

static inline int mnm_world_packet_equal_scalar(const unsigned char* a,const unsigned char* b,unsigned size){
    while(size>=16){
        if(mnm_world_packet_word(a)!=mnm_world_packet_word(b) ||
           mnm_world_packet_word(a+4)!=mnm_world_packet_word(b+4) ||
           mnm_world_packet_word(a+8)!=mnm_world_packet_word(b+8) ||
           mnm_world_packet_word(a+12)!=mnm_world_packet_word(b+12))return 0;
        a+=16;b+=16;size-=16;
    }
    while(size--)if(*a++!=*b++)return 0;
    return 1;
}

/* Both spans are owned packet bytes with exact logical lengths. Check the
 * first vector before scanning wide groups to reject common palette misses. */
static int __attribute__((target("sse2"), noinline))
mnm_world_packet_equal_sse2(const unsigned char* a,const unsigned char* b,unsigned size){
    if(size>=16){
        const MnmWorldMask16 first=(MnmWorldMask16)(*(const MnmWorldBytes16*)a==*(const MnmWorldBytes16*)b);
        if(__builtin_ia32_pmovmskb128(first)!=65535)return 0;
        a+=16;b+=16;size-=16;
    }
    while(size>=64){
        MnmWorldBytes16 equal=(MnmWorldBytes16)(*(const MnmWorldBytes16*)a==*(const MnmWorldBytes16*)b);
        equal&=(MnmWorldBytes16)(*(const MnmWorldBytes16*)(a+16)==*(const MnmWorldBytes16*)(b+16));
        equal&=(MnmWorldBytes16)(*(const MnmWorldBytes16*)(a+32)==*(const MnmWorldBytes16*)(b+32));
        equal&=(MnmWorldBytes16)(*(const MnmWorldBytes16*)(a+48)==*(const MnmWorldBytes16*)(b+48));
        if(__builtin_ia32_pmovmskb128((MnmWorldMask16)equal)!=65535)return 0;
        a+=64;b+=64;size-=64;
    }
    while(size>=16){
        const MnmWorldMask16 equal=(MnmWorldMask16)(*(const MnmWorldBytes16*)a==*(const MnmWorldBytes16*)b);
        if(__builtin_ia32_pmovmskb128(equal)!=65535)return 0;
        a+=16;b+=16;size-=16;
    }
    while(size--)if(*a++!=*b++)return 0;
    return 1;
}

static inline int mnm_world_packet_sse2(void){
    unsigned a=1,b,c,d;
    __asm__("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    return (d & ((1u<<24)|(1u<<26))) == ((1u<<24)|(1u<<26));
}
#endif
