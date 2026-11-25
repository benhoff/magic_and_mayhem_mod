extern unsigned callback_count,expected_kind;
static const unsigned reset_mxcsr=0x1f80;
void observe(unsigned,const unsigned*) __asm__("_combat_search_observe");
void observe(unsigned kind,const unsigned* registers){
    (void)registers;++callback_count;
    if(kind!=expected_kind)__asm__ volatile("movl $1,%%eax;movl $2,%%ebx;int $0x80":::"eax","ebx");
    __asm__ volatile("ldmxcsr %0;pxor %%xmm0,%%xmm0;pcmpeqd %%xmm7,%%xmm7;fninit;fldz;movl $1,%%eax;movl $2,%%ecx;movl $3,%%edx;cld;clc": :"m"(reset_mxcsr):"eax","ecx","edx","memory");
}
