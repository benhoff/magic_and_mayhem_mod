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
/* Ordinary World cleanup, the caller's follow-up, the whole-screen copy
 * and the outer message drain. Copy observations can fall before the queue. */
static const struct {u32 site,size,opcode;u8 bytes[7];} nav_detail_sites[]={
    {0x4fd5c1,5,0xe9,{0xa0,0x0c,0x14,0x5e,0}},
    {0x46bbda,5,0xe8,{0xe8,0x51,0x30,0,0}},
    {0x46bbdf,7,0xe9,{0x83,0x3d,0xc8,0x04,0x5e,0,0x16}},
    {0x46b9fc,5,0xe8,{0xe8,0x3f,0x05,0x12,0}},
    {0x46ba01,5,0xe9,{0xa1,0xfc,0x16,0x5e,0}},
    {0x5573fa,5,0xe9,{0xa1,0x38,0x50,0x6c,0}},
    {0x46ece0,5,0xe9,{0xa1,0x20,0x45,0x64,0}},
    {0x46ed99,5,0xe9,{0xa1,0x7c,0xdf,0x6d,0}},
    {0x46edac,5,0xe9,{0xb9,0xc8,0x26,0x6a,0}},
    {0x46edb6,5,0xe9,{0xa1,0xa5,0x9b,0x68,0}},
    {0x46eddc,5,0xe9,{0xb9,0xe8,0x7f,0x65,0}},
    {0x46ede6,5,0xe9,{0xa0,0x5b,0x48,0x6c,0}},
    {0x46ee08,5,0xe8,{0xe8,0x53,0xe8,0x11,0}},
    {0x46edc9,5,0xe9,{0xa1,0x8d,0x52,0x6c,0}}
};
enum { NAV_DETAIL_COUNT=sizeof(nav_detail_sites)/sizeof(nav_detail_sites[0]) };
static int nav_stage_guards(void){
    for(u32 i=0;i<4;++i)if(!same(nav_stage_sites[i].site,nav_stage_sites[i].bytes,5))return 0;
    for(u32 i=0;i<3;++i)if(!same(nav_stage_returns[i].site,nav_stage_returns[i].bytes,nav_stage_returns[i].size))return 0;
    if(nav_perf_detail)for(u32 i=0;i<NAV_DETAIL_COUNT;++i)
        if(!same(nav_detail_sites[i].site,nav_detail_sites[i].bytes,nav_detail_sites[i].size))return 0;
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
NAV_STAGE(cleanup_done,12,0x4fd5c6,"movb 0x5e140c,%al\n")
NAV_STAGE(scene_done,13,0x46ec30,"")
NAV_STAGE(scene_followup_done,14,0x46bbe6,"cmpl $0x16,0x5e04c8\n")
NAV_STAGE(screen_copy,15,0x58bf40,"")
NAV_STAGE(screen_copy_done,16,0x46ba06,"movl 0x5e16fc,%eax\n")
NAV_STAGE(messages_drained,17,0x5573ff,"movl 0x6c5038,%eax\n")
NAV_STAGE(post_dc,18,0x46ece5,"movl 0x644520,%eax\n")
NAV_STAGE(post_ui_group,19,0x46ed9e,"movl 0x6ddf7c,%eax\n")
NAV_STAGE(before_unconditional_ui,20,0x46edb1,"movl $0x6a26c8,%ecx\n")
NAV_STAGE(after_unconditional_ui,21,0x46edbb,"movl 0x689ba5,%eax\n")
NAV_STAGE(before_tooltip,22,0x46ede1,"movl $0x657fe8,%ecx\n")
NAV_STAGE(after_tooltip,23,0x46edeb,"movb 0x6c485b,%al\n")
NAV_STAGE(deferred_copy_drain,24,0x58d660,"")
NAV_STAGE(between_widgets,25,0x46edce,"movl 0x6c528d,%eax\n")
static void(*const nav_detail_entries[NAV_DETAIL_COUNT])(void)={
    nav_entry_cleanup_done,nav_entry_scene_done,nav_entry_scene_followup_done,
    nav_entry_screen_copy,nav_entry_screen_copy_done,nav_entry_messages_drained,
    nav_entry_post_dc,nav_entry_post_ui_group,nav_entry_before_unconditional_ui,
    nav_entry_after_unconditional_ui,nav_entry_before_tooltip,nav_entry_after_tooltip,
    nav_entry_deferred_copy_drain,nav_entry_between_widgets
};
#undef NAV_STAGE
