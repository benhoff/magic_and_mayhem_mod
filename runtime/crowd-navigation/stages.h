/* Optional No-CD boundaries already mapped by NR.engine-cadence-observation.
 * These are nested-work CPU spans, not recovered function self time. */
static const struct {u32 site,target,kind;u8 bytes[5];} nav_stage_sites[]={
    {0x46b74f,0x464ec0,6,{0xe8,0x6c,0x97,0xff,0xff}},
    {0x4fd4ab,0x5002a0,7,{0xe8,0xf0,0x2d,0,0}},
    {0x4fd554,0x5002a0,7,{0xe8,0x47,0x2d,0,0}},
    {0x557403,0x4e3e40,8,{0xe8,0x38,0xca,0xf8,0xff}}
};
/* Observe after each original return without replacing its return address.
 * These MOVs have no relative operands or flag effects. The pacer continuation
 * also admits its original skip branch; unmatched events earn no timing credit. */
static const struct {u32 site,resume,size;u8 bytes[6];} nav_stage_returns[]={
    {0x4fd4b0,0x4fd4b5,5,{0xb9,0xe0,0x49,0x6a,0}},
    {0x4fd559,0x4fd55e,5,{0xa1,0x2c,0x48,0x6c,0}},
    {0x557408,0x55740e,6,{0x8b,0x0d,0xe0,0x34,0x6f,0}}
};
static int nav_stage_guards(void){
    for(u32 i=0;i<4;++i)if(!same(nav_stage_sites[i].site,nav_stage_sites[i].bytes,5))return 0;
    for(u32 i=0;i<3;++i)if(!same(nav_stage_returns[i].site,nav_stage_returns[i].bytes,nav_stage_returns[i].size))return 0;
    return 1;
}
static void nav_stage_observe(u32 kind){
    u32 error=GetLastError(),start[2];
    if(world()&&nav_perf_start(start))nav_perf_record(kind,start);
    SetLastError(error);
}
#define NAV_STAGE(name,kind,target,replay) \
static void nav_stage_##name(void) __asm__("mnm_nav_stage_" #name) __attribute__((used)); \
static void nav_stage_##name(void){nav_stage_observe(kind);} \
static const u32 nav_target_##name __asm__("mnm_nav_target_" #name) __attribute__((used))=target; \
static void __attribute__((naked)) nav_entry_##name(void){ \
    __asm__ volatile( \
        "pushfl\n cmpl $0,mnm_nav_stage_active\n je 1f\n popfl\n" \
        "pushfl\n pushal\n movl %esp,%ebx\n subl $271,%esp\n andl $-16,%esp\n fnsave (%esp)\n" \
        "movups %xmm0,112(%esp)\n movups %xmm1,128(%esp)\n movups %xmm2,144(%esp)\n movups %xmm3,160(%esp)\n" \
        "movups %xmm4,176(%esp)\n movups %xmm5,192(%esp)\n movups %xmm6,208(%esp)\n movups %xmm7,224(%esp)\n stmxcsr 240(%esp)\n cld\n" \
        "call mnm_nav_stage_" #name "\n frstor (%esp)\n ldmxcsr 240(%esp)\n" \
        "movups 112(%esp),%xmm0\n movups 128(%esp),%xmm1\n movups 144(%esp),%xmm2\n movups 160(%esp),%xmm3\n" \
        "movups 176(%esp),%xmm4\n movups 192(%esp),%xmm5\n movups 208(%esp),%xmm6\n movups 224(%esp),%xmm7\n" \
        "movl %ebx,%esp\n popal\n popfl\n" replay "jmp *mnm_nav_target_" #name "\n" \
        "1: popfl\n" replay "jmp *mnm_nav_target_" #name "\n"); \
}
NAV_STAGE(animation,6,0x464ec0,"")
NAV_STAGE(queue,7,0x5002a0,"")
NAV_STAGE(pacer,8,0x4e3e40,"")
NAV_STAGE(queue_return,10,0x4fd4b5,"movl $0x6a49e0,%ecx\n")
NAV_STAGE(queue_alternate_return,10,0x4fd55e,"movl 0x6c482c,%eax\n")
NAV_STAGE(pacer_return,11,0x55740e,"movl 0x6f34e0,%ecx\n")
#undef NAV_STAGE
