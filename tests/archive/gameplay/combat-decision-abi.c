extern unsigned callback_count, wait_case;
static const unsigned reset_mxcsr=0x1f80;
int observe(unsigned,const unsigned*) __asm__("_combat_decision_observe");
int observe(unsigned kind,const unsigned* registers){
    (void)registers;
    ++callback_count;
    if(kind!=(callback_count-1)%4+1)__asm__ volatile("movl $1,%%eax;movl $2,%%ebx;int $0x80":::"eax","ebx");
    /* Deliberately disturb all caller-clobbered machine state. */
    __asm__ volatile("ldmxcsr %0;pxor %%xmm0,%%xmm0;pcmpeqd %%xmm7,%%xmm7;fninit;fldz;movl $0x1,%%eax;movl $0x2,%%ecx;movl $0x3,%%edx;cld;clc": :"m"(reset_mxcsr):"eax","ecx","edx","memory");
    return wait_case != 0;
}
