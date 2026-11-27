/* Experimental same-process trial for the 0x4766b0 quadratic sum. The original
 * stores one binary32 score per term. The admitted x87 and SSE2 arithmetic
 * both use RN binary64 precision for the two multiplies and addition. */
/* clang's PE32 linker marker. This DLL has no CRT dependency. */
#ifdef _WIN32
int _fltused=0;
#endif

static u32 nav_energy_live,nav_energy_trial,nav_energy_window,nav_energy_start,nav_energy_mode;
static u32 nav_energy_eligible,nav_energy_applied,nav_energy_refused,nav_energy_disputed,nav_energy_proven;
static u32 nav_energy_expected;
static u16 nav_energy_expected_exceptions;
static u32 nav_energy_shadow_pending __asm__("mnm_energy_shadow_pending") __attribute__((used));
static u32 nav_energy_arm __asm__("mnm_energy_arm") __attribute__((used));

static void nav_energy_begin_update(u32 tick){
    nav_energy_eligible=nav_energy_applied=nav_energy_refused=0;
    nav_energy_shadow_pending=0;
    nav_energy_mode=0;
    if(nav_energy_trial&&nav_energy_window&&!nav_energy_disputed){
        const u32 elapsed=tick-nav_energy_start;
        u32 mixed=tick*0x9e3779b9u;
        mixed=(mixed^(mixed>>16))*0x85ebca6bu;
        nav_energy_mode=elapsed<=96?1:nav_energy_proven>=1000?2+((mixed^(mixed>>13))&1):2;
    }
    nav_energy_arm=nav_energy_mode==1||nav_energy_mode==3;
}

static __attribute__((target("sse2"))) int nav_energy_compute(
        u32 initial,const float* weights,const float* values,u32 count,u32 row_bits,u32* result){
#pragma clang fp contract(off)
    const u32 row_abs=row_bits&0x7fffffffu;
    const u32 score_abs=initial&0x7fffffffu;
    if((row_abs&&row_abs<0x00800000u)||row_abs>=0x7f800000u||
       (score_abs&&score_abs<0x00800000u)||score_abs>=0x7f800000u)return 0;
    float row,score;
    put(&row,row_bits);
    put(&score,initial);
    const double factor=row;
    for(u32 i=0;i<count;++i){
        const u32 coefficient=get(weights+i)&0x7fffffffu;
        const u32 activation=get(values+i)&0x7fffffffu;
        if((coefficient&&coefficient<0x00800000u)||coefficient>=0x7f800000u||
           (activation&&activation<0x00800000u)||activation>=0x7f800000u)return 0;
        const double product=(double)weights[i]*(double)values[i];
        score=(float)(product*factor+(double)score);
        const u32 absolute=get(&score)&0x7fffffffu;
        /* The smallest and largest normal bins are outside the guarded range
         * so an x87 underflow or overflow can never be suppressed. */
        if(absolute<0x01000000u||absolute>=0x7f000000u)return 0;
    }
    *result=get(&score);
    return 1;
}

static u32 nav_energy_row(u32* saved) __asm__("mnm_energy_row") __attribute__((used));
static u32 nav_energy_row(u32* saved){
    u16 cw,sw;
    u32 mxcsr,raised;
    __asm__ volatile("fnstcw %0; fnstsw %1; stmxcsr %2"
                     :"=m"(cw),"=m"(sw),"=m"(mxcsr)::"memory");
    const u32 first=saved[7],last=saved[5];
    const u32 difference=last-first;
    if((cw&0xf3f)!=0x23f||(mxcsr&0xffc0)!=0x1f80||
       difference>127*4||(difference&3)){
        ++nav_energy_refused;
        return 0;
    }
    const u32 count=difference/4+1;
    u32 score_bits;
    const u32 clean_mxcsr=mxcsr&~0x3fu;
    __asm__ volatile("ldmxcsr %0"::"m"(clean_mxcsr):"memory");
    const int ok=nav_energy_compute(get((void*)saved[4]),(void*)saved[6],(void*)first,count,
                                    get((void*)saved[1]),&score_bits);
    __asm__ volatile("stmxcsr %0; ldmxcsr %1":"=m"(raised):"m"(mxcsr):"memory");
    if(!ok||(raised&0x1f)){++nav_energy_refused;return 0;}
    ++nav_energy_eligible;
    const u16 precision=raised&0x20;
    if(nav_energy_mode==1){
        nav_energy_expected_exceptions=(sw&0x3f)|precision;
        nav_energy_expected=score_bits;
        nav_energy_shadow_pending=1;
        return 0;
    }
    /* FEX on the profiled host suppresses precision status in both paths.
     * On hardware that reports it, mirror the newly raised x87 sticky bit
     * without altering a live register or generating another exception. */
    if(precision&&!(sw&0x20)){
        const u32 three=0x40400000u;
        __asm__ volatile("fld1; fdivs %0; fstp %%st(0)"::"m"(three):"st");
    }
    ++nav_energy_applied;
    put((void*)saved[4],score_bits);
    saved[7]+=count*4;
    saved[6]+=count*4;
    return 1;
}

static const u32 nav_energy_test __asm__("mnm_energy_test") __attribute__((used))=0x4769ff;
static const u32 nav_energy_result __asm__("mnm_energy_result") __attribute__((used))=0x476a1b;
/* Continue at the original row-end hook on a fast row: both arms apply the
 * original ESI/EDI increments and outer loop test. */
static const u32 nav_energy_row_end __asm__("mnm_energy_row_end") __attribute__((used))=0x476a15;

static void __attribute__((naked)) nav_entry_energy_row(void){
    __asm__ volatile(
        "movl 44(%esp),%eax\n cmpl %edx,%eax\n ja 1f\n"
        "pushfl\n cmpl $0,mnm_energy_arm\n je 2f\n"
        "pushal\n movl %esp,%ebx\n subl $143,%esp\n andl $-16,%esp\n"
        "movups %xmm0,0(%esp)\n movups %xmm1,16(%esp)\n movups %xmm2,32(%esp)\n movups %xmm3,48(%esp)\n"
        "movups %xmm4,64(%esp)\n movups %xmm5,80(%esp)\n movups %xmm6,96(%esp)\n movups %xmm7,112(%esp)\n"
        "subl $12,%esp\n pushl %ebx\n call mnm_energy_row\n addl $16,%esp\n"
        "movups 0(%esp),%xmm0\n movups 16(%esp),%xmm1\n movups 32(%esp),%xmm2\n movups 48(%esp),%xmm3\n"
        "movups 64(%esp),%xmm4\n movups 80(%esp),%xmm5\n movups 96(%esp),%xmm6\n movups 112(%esp),%xmm7\n"
        "testl %eax,%eax\n movl %ebx,%esp\n jz 3f\n popal\n popfl\n jmp *mnm_energy_row_end\n"
        "3: popal\n 2: popfl\n 1: jmp *mnm_energy_test\n");
}

static void nav_energy_compare(u32 score) __asm__("mnm_energy_compare") __attribute__((used));
static void nav_energy_compare(u32 score){
    u16 status;
    __asm__ volatile("fnstsw %0":"=m"(status));
    if(score!=nav_energy_expected||(status&0x3f)!=nav_energy_expected_exceptions){
        ++nav_energy_disputed;nav_energy_arm=0;
    }else{
        ++nav_energy_proven;
        if(nav_energy_live&&nav_energy_proven>=1000)nav_energy_mode=3;
    }
    nav_energy_shadow_pending=0;
}

static void __attribute__((naked)) nav_entry_energy_row_end(void){
    __asm__ volatile(
        "pushfl\n cmpl $0,mnm_energy_shadow_pending\n je 1f\n"
        "pushal\n pushl (%ebx)\n call mnm_energy_compare\n addl $4,%esp\n popal\n"
        "1: popfl\n addl $4,%esi\n addl $16,%edi\n jmp *mnm_energy_result\n");
}
