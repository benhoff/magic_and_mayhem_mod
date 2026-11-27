/* Original quadratic row arithmetic and the admitted SSE2 path under i386. */
#include "rts-controls-freestanding32.h"

typedef unsigned u32;
typedef unsigned short u16;
static u32 get(const void* value){
    u32 bits;
    memcpy(&bits,value,sizeof(bits));
    return bits;
}
static void put(void* target,u32 bits){memcpy(target,&bits,sizeof(bits));}
#include "../runtime/crowd-navigation/ai_energy.h"

static u32 random_word=0x4766b0;
static u32 next_word(void){
    random_word^=random_word<<13;
    random_word^=random_word>>17;
    random_word^=random_word<<5;
    return random_word;
}

static u32 original_row(u32 value,const float* weights,const float* inputs,
                        const float* factor,u32 count){
    float score;
    put(&score,value);
    for(u32 i=0;i<count;++i){
        __asm__ volatile("flds %1; fmuls %2; fmuls %3; fadds %0; fstps %0"
                         :"+m"(score):"m"(weights[i]),"m"(inputs[i]),"m"(*factor):"st");
    }
    return get(&score);
}

int main(void){
    const u16 control=0x027f;
    const u32 normal_mxcsr=0x1f80;
    __asm__ volatile("fldcw %0; ldmxcsr %1"::"m"(control),"m"(normal_mxcsr));
    u32 cases=0,checks=0;
    for(u32 i=0;i<2048;++i){
        float weights[128],inputs[128],factor;
        const u32 count=1+next_word()%128;
        put(&factor,(next_word()&0x807fffffu)|0x3d800000u);
        for(u32 j=0;j<count;++j){
            put(weights+j,(next_word()&0x807fffffu)|((100+next_word()%28)<<23));
            put(inputs+j,(next_word()&0x807fffffu)|((109+next_word()%26)<<23));
        }
        const u32 initial=i%2?(next_word()&0x807fffffu)|0x3e800000u:0;
        u32 result=0;
        if(nav_energy_compute(initial,weights,inputs,count,get(&factor),&result)){
            assert(result==original_row(initial,weights,inputs,&factor,count));
            ++checks;
        }
        ++cases;
    }
    assert(checks==cases);
    float special=0,normal=1;
    u32 result=0x12345678;
    for(u32 i=0;i<3;++i){
        const u32 exceptional[]={1,0x7f800000,0x7fc00000};
        put(&special,exceptional[i]);
        assert(!nav_energy_compute(0,&special,&normal,1,get(&normal),&result));
        assert(result==0x12345678);
    }
    float score=0,weights[]={0.1f,-0.2f,0.3f},inputs[]={1.1f,-2.2f,3.3f};
    u32 saved[8]={0,(u32)&inputs[0],0,0,(u32)&score,(u32)&inputs[2],
                  (u32)&weights[0],(u32)&inputs[0]};
    u16 original_status,fast_status;
    __asm__ volatile("fnclex");
    nav_energy_mode=1;
    assert(!nav_energy_row(saved)&&nav_energy_shadow_pending&&get(&score)==0);
    const u32 original=original_row(0,weights,inputs,inputs,3);
    __asm__ volatile("fnstsw %0":"=m"(original_status));
    nav_energy_compare(original);
    assert(!nav_energy_disputed&&nav_energy_proven==1);
    assert(saved[6]==(u32)&weights[0]&&saved[7]==(u32)&inputs[0]);

    __asm__ volatile("fnclex");
    nav_energy_mode=3;
    assert(nav_energy_row(saved)&&get(&score)==original&&nav_energy_applied==1);
    __asm__ volatile("fnstsw %0":"=m"(fast_status));
    assert((original_status&0x3f)==(fast_status&0x3f));
    assert(saved[6]==(u32)&weights[3]&&saved[7]==(u32)&inputs[3]);

    const u16 extended=0x037f;
    __asm__ volatile("fldcw %0"::"m"(extended));
    const u32 untouched=get(&score);
    assert(!nav_energy_row(saved)&&get(&score)==untouched);
    printf("exact rows %u\n",checks);
    return 0;
}
