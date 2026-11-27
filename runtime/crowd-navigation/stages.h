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
static const struct {u32 site,size,opcode;u8 bytes[10];} nav_detail_sites[]={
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
    {0x46edc9,5,0xe9,{0xa1,0x8d,0x52,0x6c,0}},
    /* Shared continuations and the two loop edges execute once per advancing
     * update. The per-creature continuation also has a skip predecessor. */
    {0x46b46b,6,0xe9,{0x8b,0x96,0x62,0xfd,0,0}},
    {0x46b47c,6,0xe9,{0x39,0x9e,0x5a,0xfd,0,0}},
    {0x46b700,6,0xe9,{0x8b,0x86,0x62,0xfd,0,0}},
    {0x46b711,6,0xe9,{0x39,0x9e,0x5a,0xfd,0,0}},
    {0x46b71d,5,0xe9,{0xa1,0x80,0xf1,0x6d,0}},
    {0x46b74a,5,0xe9,{0xb9,0xfc,0xef,0x6d,0}},
    {0x46b4a9,6,0xe9,{0x39,0x1d,0x10,0x14,0x5e,0}},
    {0x46b5fe,6,0xe9,{0x39,0x1d,0xd0,0xee,0x6d,0}},
    {0x46b613,5,0xe9,{0xa0,0x6c,0xc8,0x5f,0}},
    {0x46b5be,5,0xe9,{0xa1,0xf4,0x15,0x5e,0}},
    {0x46b5d3,5,0xe9,{0xa1,0xf4,0x15,0x5e,0}},
    {0x46b5e8,10,0xe9,{0xf7,0x05,0x30,0x48,0x6c,0,0xff,0x01,0,0}},
    {0x415c58,5,0xe9,{0xa1,0x4c,0x1f,0x6e,0}},
    {0x415c68,5,0xe9,{0xa1,0x50,0x1f,0x6e,0}},
    {0x415c78,5,0xe9,{0xa1,0x54,0x1f,0x6e,0}},
    {0x41639d,10,0xe9,{0xc7,0x05,0x4c,0x85,0x5d,0,0x03,0,0,0}},
    {0x415f44,5,0xe8,{0xe8,0x27,0xc0,0x0,0x0}},
    {0x415f49,6,0xe9,{0x8b,0x4d,0xec,0x8b,0x55,0xe4}},
    {0x416083,5,0xe8,{0xe8,0x8,0xd5,0x0,0x0}},
    {0x416088,6,0xe9,{0x8b,0x4d,0xec,0x8b,0x55,0xe4}},
    {0x41619e,5,0xe8,{0xe8,0xed,0xd3,0x0,0x0}},
    {0x4161a3,6,0xe9,{0x8b,0x4d,0xec,0x8b,0x55,0xe4}},
    {0x4162ad,5,0xe8,{0xe8,0xde,0xd2,0x0,0x0}},
    {0x4162b2,6,0xe9,{0x8b,0x4d,0xec,0x8b,0x55,0xe4}},
    {0x415d22,5,0xe8,{0xe8,0xa9,0x24,0x0,0x0}},
    {0x415d27,6,0xe9,{0xc6,0x46,0x19,0x1,0xeb,0x9}},
    {0x416370,5,0xe8,{0xe8,0x5b,0x1e,0x0,0x0}},
    {0x416375,9,0xe9,{0xc6,0x46,0x19,0x1,0xe9,0x17,0xfb,0xff,0xff}},
    {0x423aba,5,0xe8,{0xe8,0x21,0x4a,0,0}},
    {0x423acd,6,0xe9,{0x8b,0x07,0x89,0x44,0x24,0x4c}},
    {0x424390,5,0xe8,{0xe8,0x4b,0x41,0,0}},
    {0x4243b7,8,0xe9,{0x8b,0xc7,0x8b,0x08,0x89,0x4c,0x24,0x3c}},
    {0x4246a7,5,0xe8,{0xe8,0x34,0x3e,0,0}},
    {0x4246d2,5,0xe9,{0x8d,0x7e,0x25,0x8b,0xcf}},
    {0x423c91,5,0xe8,{0xe8,0xda,0x55,0,0}},
    {0x423c96,7,0xe9,{0x8b,0x4d,0,0x8d,0x54,0x24,0x6c}}
};
enum { NAV_DETAIL_COUNT=sizeof(nav_detail_sites)/sizeof(nav_detail_sites[0]),
       NAV_EVAL_DETAIL_FIRST=NAV_DETAIL_COUNT-20,
       NAV_EARLY_DETAIL_FIRST=NAV_EVAL_DETAIL_FIRST-16 };
static u32 nav_detail_begin(void){return nav_perf_detail?0:NAV_EARLY_DETAIL_FIRST;}
static u32 nav_detail_end(void){return nav_perf_evaluator?NAV_DETAIL_COUNT:nav_perf_early?NAV_EVAL_DETAIL_FIRST:NAV_EARLY_DETAIL_FIRST;}
static int nav_stage_guards(void){
    for(u32 i=0;i<4;++i)if(!same(nav_stage_sites[i].site,nav_stage_sites[i].bytes,5))return 0;
    for(u32 i=0;i<3;++i)if(!same(nav_stage_returns[i].site,nav_stage_returns[i].bytes,nav_stage_returns[i].size))return 0;
    for(u32 i=nav_detail_begin();i<nav_detail_end();++i)
        if(!same(nav_detail_sites[i].site,nav_detail_sites[i].bytes,nav_detail_sites[i].size))return 0;
    return 1;
}
static void nav_stage_observe(u32 kind){
    if(nav_perf_evaluator){
        if(kind==36)nav_perf_primary=1;
        if(kind==37||kind==38)nav_perf_primary=0;
        if(kind>=49&&!nav_perf_primary)return;
    }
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
NAV_STAGE(early_service_return,27,0x46b471,"movl 0xfd62(%esi),%edx\n")
NAV_STAGE(early_schedule_return,28,0x46b482,"cmpl %ebx,0xfd5a(%esi)\n")
NAV_STAGE(early_commands,29,0x46b706,"movl 0xfd62(%esi),%eax\n")
NAV_STAGE(early_commands_return,30,0x46b717,"cmpl %ebx,0xfd5a(%esi)\n")
NAV_STAGE(early_maintenance,31,0x46b722,"movl 0x6df180,%eax\n")
NAV_STAGE(early_maintenance_return,32,0x46b74f,"movl $0x6deffc,%ecx\n")
NAV_STAGE(early_signal_return,33,0x46b4af,"cmpl %ebx,0x5e1410\n")
NAV_STAGE(early_optional_work_return,34,0x46b604,"cmpl %ebx,0x6deed0\n")
NAV_STAGE(early_input_return,35,0x46b618,"movb 0x5fc86c,%al\n")
/* The final continuation is also reached by the full refresh path. */
NAV_STAGE(early_ai_budget_entry,36,0x46b5c3,"movl 0x5e15f4,%eax\n")
NAV_STAGE(early_ai_primary_return,37,0x46b5d8,"movl 0x5e15f4,%eax\n")
NAV_STAGE(early_ai_pair_return,38,0x46b5f2,"testl $0x1ff,0x6c4830\n")
NAV_STAGE(ai_before_danger,39,0x415c5d,"movl 0x6e1f4c,%eax\n")
NAV_STAGE(ai_after_danger,40,0x415c6d,"movl 0x6e1f50,%eax\n")
NAV_STAGE(ai_after_perception,41,0x415c7d,"movl 0x6e1f54,%eax\n")
NAV_STAGE(ai_execution,42,0x4163a7,"movl $3,0x5d854c\n")
NAV_STAGE(planner_general,43,0x421f70,"")
NAV_STAGE(planner_eval_return_415f44,44,0x415f4f,"movl -20(%ebp),%ecx\n movl -28(%ebp),%edx\n")
NAV_STAGE(planner_grouped,45,0x423590,"")
NAV_STAGE(planner_eval_return_416083,46,0x41608e,"movl -20(%ebp),%ecx\n movl -28(%ebp),%edx\n")
NAV_STAGE(planner_eval_return_41619e,46,0x4161a9,"movl -20(%ebp),%ecx\n movl -28(%ebp),%edx\n")
NAV_STAGE(planner_eval_return_4162ad,46,0x4162b8,"movl -20(%ebp),%ecx\n movl -28(%ebp),%edx\n")
NAV_STAGE(planner_snapshot,47,0x4181d0,"")
NAV_STAGE(planner_snapshot_after_415d22,48,0x415d36,"movb $1,25(%esi)\n")
NAV_STAGE(planner_snapshot_after_416370,48,0x415e95,"movb $1,25(%esi)\n")
/* All winning and losing selector paths reach the same guarded join. */
NAV_STAGE(planner_task_selector,49,0x4284e0,"")
NAV_STAGE(planner_task_after_423aba,50,0x423ad3,"movl (%edi),%eax\n movl %eax,76(%esp)\n")
NAV_STAGE(planner_task_after_424390,50,0x4243bf,"movl %edi,%eax\n movl (%eax),%ecx\n movl %ecx,60(%esp)\n")
NAV_STAGE(planner_task_after_4246a7,50,0x4246d7,"leal 37(%esi),%edi\n movl %edi,%ecx\n")
NAV_STAGE(planner_merge_distance,51,0x429270,"")
NAV_STAGE(planner_merge_distance_after,52,0x423c9d,"movl (%ebp),%ecx\n leal 108(%esp),%edx\n")
static void(*const nav_detail_entries[NAV_DETAIL_COUNT])(void)={
    nav_entry_cleanup_done,nav_entry_scene_done,nav_entry_scene_followup_done,
    nav_entry_screen_copy,nav_entry_screen_copy_done,nav_entry_messages_drained,
    nav_entry_post_dc,nav_entry_post_ui_group,nav_entry_before_unconditional_ui,
    nav_entry_after_unconditional_ui,nav_entry_before_tooltip,nav_entry_after_tooltip,
    nav_entry_deferred_copy_drain,nav_entry_between_widgets,
    nav_entry_early_service_return,nav_entry_early_schedule_return,nav_entry_early_commands,
    nav_entry_early_commands_return,nav_entry_early_maintenance,nav_entry_early_maintenance_return,
    nav_entry_early_signal_return,nav_entry_early_optional_work_return,nav_entry_early_input_return,
    nav_entry_early_ai_budget_entry,nav_entry_early_ai_primary_return,nav_entry_early_ai_pair_return,
    nav_entry_ai_before_danger,nav_entry_ai_after_danger,nav_entry_ai_after_perception,nav_entry_ai_execution,
    nav_entry_planner_general,nav_entry_planner_eval_return_415f44,
    nav_entry_planner_grouped,nav_entry_planner_eval_return_416083,
    nav_entry_planner_grouped,nav_entry_planner_eval_return_41619e,
    nav_entry_planner_grouped,nav_entry_planner_eval_return_4162ad,
    nav_entry_planner_snapshot,nav_entry_planner_snapshot_after_415d22,
    nav_entry_planner_snapshot,nav_entry_planner_snapshot_after_416370,
    nav_entry_planner_task_selector,nav_entry_planner_task_after_423aba,
    nav_entry_planner_task_selector,nav_entry_planner_task_after_424390,
    nav_entry_planner_task_selector,nav_entry_planner_task_after_4246a7,
    nav_entry_planner_merge_distance,nav_entry_planner_merge_distance_after
};
#undef NAV_STAGE
