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
/* Once-per-update boundaries on the advancing saved-battle route.
 * A patched CALL tail-forwards its original callee and preserves the caller PC.
 * A patched JMP replays only the guarded complete instructions. */
#define NAV_SETUP_SITES(X) \
    X(setup_ani_done, 59, 0x46b79a, 0x46b79f, 0xe9, "movl $0x6def58,%ecx\n", 5, 0xb9, 0x58, 0xef, 0x6d, 0x00) \
    X(setup_schedule_done, 60, 0x46b7a4, 0x46b7a9, 0xe9, "movl $0x6def58,%ecx\n", 5, 0xb9, 0x58, 0xef, 0x6d, 0x00) \
    X(setup_creatures_done, 61, 0x46b7ae, 0x46b7b4, 0xe9, "cmpl %ebx,0x6e1f3c\n", 6, 0x39, 0x1d, 0x3c, 0x1f, 0x6e, 0x00) \
    X(setup_secondary_entry, 62, 0x46b7e3, 0x46b7e9, 0xe9, "movl 0xfd5a(%esi),%eax\n", 6, 0x8b, 0x86, 0x5a, 0xfd, 0x00, 0x00) \
    X(setup_secondary_done, 63, 0x46b836, 0x46b83c, 0xe9, "cmpl %ebx,0xfd5a(%esi)\n", 6, 0x39, 0x9e, 0x5a, 0xfd, 0x00, 0x00) \
    X(setup_map_update_done, 64, 0x46b856, 0x46b85b, 0xe9, "movl $0x6c5490,%ecx\n", 5, 0xb9, 0x90, 0x54, 0x6c, 0x00) \
    X(setup_map_followup_done, 65, 0x46b860, 0x46b865, 0xe9, "movl $0x6b1248,%ecx\n", 5, 0xb9, 0x48, 0x12, 0x6b, 0x00) \
    X(setup_cells, 66, 0x46b87f, 0x46f5d0, 0xe8, "", 5, 0xe8, 0x4c, 0x3d, 0x00, 0x00) \
    X(setup_cells_done, 67, 0x46b884, 0x46b88a, 0xe9, "cmpl %ebx,0x6deed0\n", 6, 0x39, 0x1d, 0xd0, 0xee, 0x6d, 0x00) \
    X(setup_effects, 68, 0x46b8fc, 0x46b901, 0xe9, "pushl $-1\n pushl $-1\n pushl %ebx\n", 5, 0x6a, 0xff, 0x6a, 0xff, 0x53) \
    X(setup_effects_done, 69, 0x46b91a, 0x46b920, 0xe9, "cmpl %ebx,0x6e1f00\n", 6, 0x39, 0x1d, 0x00, 0x1f, 0x6e, 0x00) \
    X(setup_copy_done, 70, 0x46ba1a, 0x46ba1f, 0xe9, "movl $0x6c4838,%ecx\n", 5, 0xb9, 0x38, 0x48, 0x6c, 0x00) \
    X(setup_interface_done, 71, 0x46bb7c, 0x46bb82, 0xe9, "cmpl %ebx,0xfd5a(%esi)\n", 6, 0x39, 0x9e, 0x5a, 0xfd, 0x00, 0x00) \
    X(setup_scene, 72, 0x46bbd3, 0x4fd280, 0xe8, "", 5, 0xe8, 0xa8, 0x16, 0x09, 0x00) \
    X(setup_scene_actors_done, 73, 0x4fd315, 0x4fd31a, 0xe9, "movl 0x25(%esi),%eax\n movl %esi,%ecx\n", 5, 0x8b, 0x46, 0x25, 0x8b, 0xce) \
    X(setup_scene_view, 74, 0x4fd352, 0x4fcf50, 0xe8, "", 5, 0xe8, 0xf9, 0xfb, 0xff, 0xff) \
    X(setup_scene_view_done, 75, 0x4fd357, 0x4fd35e, 0xe9, "movl $1,0x35(%esi)\n", 7, 0xc7, 0x46, 0x35, 0x01, 0x00, 0x00, 0x00) \
    X(setup_scene_drain, 76, 0x4fd42e, 0x4fd433, 0xe9, "movl $0x6a4fe0,%ecx\n", 5, 0xb9, 0xe0, 0x4f, 0x6a, 0x00) \
    X(setup_scene_drain_done, 77, 0x4fd438, 0x4fd43e, 0xe9, "movl 0x6e1f68,%ecx\n", 6, 0x8b, 0x0d, 0x68, 0x1f, 0x6e, 0x00)
#define NAV_SETUP_COUNT(name,kind,site,resume,opcode,replay,size,...) +1
enum { NAV_SETUP_DETAIL_COUNT = 0 NAV_SETUP_SITES(NAV_SETUP_COUNT) };
#undef NAV_SETUP_COUNT
/* Ordinary World cleanup, the caller's follow-up, the whole-screen copy
 * and the outer message drain. Copy observations can fall before the queue. */
static const struct {u32 site,size,opcode;u8 bytes[10];} nav_detail_sites[]={
#define NAV_SETUP_GUARD(name,kind,site,resume,opcode,replay,size,...) {site,size,opcode,{__VA_ARGS__}},
    NAV_SETUP_SITES(NAV_SETUP_GUARD)
#undef NAV_SETUP_GUARD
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
    {0x423c96,7,0xe9,{0x8b,0x4d,0,0x8d,0x54,0x24,0x6c}},
    {0x428554,5,0xe9,{0x51,0x52,0x57,0x8b,0xcb}},
    {0x428657,5,0xe9,{0x50,0x51,0x57,0x8b,0xcb}},
    {0x42855b,5,0xe9,{0x8b,0x47,0x39,0x85,0xc0}},
    {0x428661,5,0xe9,{0x8b,0x46,0x14,0x8b,0x0b}},
    {0x42866c,5,0xe9,{0x50,0x8d,0x45,0x08,0x50}},
    {0x4288cb,6,0xe9,{0x8d,0x45,0x08,0x8b,0x11,0x50}},
    {0x428674,8,0xe9,{0x84,0xc0,0x0f,0x84,0x63,0x02,0x00,0x00}},
    {0x4288d4,8,0xe9,{0x84,0xc0,0x0f,0x85,0xa0,0xfd,0xff,0xff}},
    {0x432889,5,0xe8,{0xe8,0x22,0x3e,0x04,0x00}},
    {0x43288e,7,0xe9,{0x8d,0x8c,0x24,0x18,0x01,0x00,0x00}},
    {0x435a47,5,0xe8,{0xe8,0x64,0x0c,0x04,0x00}},
    {0x435a4c,7,0xe9,{0x8d,0x94,0x24,0x2c,0x01,0x00,0x00}},
    {0x437609,5,0xe8,{0xe8,0xa2,0xf0,0x03,0x00}},
    {0x43760e,7,0xe9,{0x8d,0x8c,0x24,0x20,0x01,0x00,0x00}},
    {0x43c33d,5,0xe8,{0xe8,0x6e,0xa3,0x03,0x00}},
    {0x43c342,7,0xe9,{0x8d,0x94,0x24,0x2c,0x01,0x00,0x00}},
    {0x4769f9,6,0xe9,{0x8b,0x44,0x24,0x2c,0x3b,0xc2}},
    {0x476a15,6,0xe9,{0x83,0xc6,0x04,0x83,0xc7,0x10}},
#ifdef _WIN32
    {0x4768f7,6,0xe9,{0x33,0xdb,0x33,0xff,0x3b,0xf3}},
    {0x476a99,6,0xe9,{0xd9,0x05,0xb0,0x5b,0x5c,0x00}},
    {0x476b15,7,0xe9,{0x8b,0x8c,0x24,0xd4,0,0,0}},
    {0x477060,7,0xe9,{0x6a,0xff,0x68,0xa8,0xf8,0x5b,0x00}},
#endif
};
enum { NAV_DETAIL_COUNT=sizeof(nav_detail_sites)/sizeof(nav_detail_sites[0]),
#ifdef _WIN32
       NAV_ENERGY_EVALUATOR_FIRST=NAV_DETAIL_COUNT-4,
#else
       NAV_ENERGY_EVALUATOR_FIRST=NAV_DETAIL_COUNT,
#endif
       NAV_ENERGY_DETAIL_FIRST=NAV_ENERGY_EVALUATOR_FIRST-2,
       NAV_EVAL_DETAIL_FIRST=NAV_ENERGY_DETAIL_FIRST-36,
       NAV_EARLY_DETAIL_FIRST=NAV_EVAL_DETAIL_FIRST-16 };
static u32 nav_detail_begin(void){
    if(nav_energy_live)return NAV_ENERGY_DETAIL_FIRST;
    if(nav_perf_setup)return 0;
    return nav_perf_detail?NAV_SETUP_DETAIL_COUNT:NAV_EARLY_DETAIL_FIRST;
}
static u32 nav_detail_end(void){
    if(nav_perf_setup)return NAV_SETUP_DETAIL_COUNT;
    return (nav_energy_live||nav_energy_trial)?NAV_ENERGY_EVALUATOR_FIRST:nav_perf_evaluator?NAV_ENERGY_DETAIL_FIRST:nav_perf_early?NAV_EVAL_DETAIL_FIRST:NAV_EARLY_DETAIL_FIRST;
}
static int nav_detail_enabled(u32 i){
#ifdef _WIN32
    if(i>=NAV_ENERGY_EVALUATOR_FIRST)return nav_energy_host_evaluator!=0;
    if(nav_energy_host&&(i==NAV_EARLY_DETAIL_FIRST+9||i==NAV_EARLY_DETAIL_FIRST+10||
                        i==NAV_EARLY_DETAIL_FIRST+11||i==NAV_EARLY_DETAIL_FIRST+15))return 1;
#endif
    return i>=nav_detail_begin()&&i<nav_detail_end();
}
static int nav_stage_guards(void){
    for(u32 i=0;i<4;++i)if(!same(nav_stage_sites[i].site,nav_stage_sites[i].bytes,5))return 0;
    for(u32 i=0;i<3;++i)if(!same(nav_stage_returns[i].site,nav_stage_returns[i].bytes,nav_stage_returns[i].size))return 0;
    for(u32 i=nav_detail_begin();i<nav_detail_end();++i)
        if(!same(nav_detail_sites[i].site,nav_detail_sites[i].bytes,nav_detail_sites[i].size))return 0;
    return 1;
}
static void nav_stage_observe(u32 kind){
#ifdef _WIN32
    if(nav_energy_host){
        if(kind==36||kind==37){
            nav_energy_host_thread=get((void*)0x6e1f64)==0?GetCurrentThreadId():0;
            nav_energy_host_skip_slice=0;
        }else if(kind==38||kind==42)nav_energy_host_thread=0;
    }
#endif
    if(!nav_perf_file)return;
    if(nav_perf_evaluator){
        if(kind==36){
            nav_perf_primary=1;
            if(nav_energy_trial)nav_energy_begin_update(get((void*)0x6c4830));
        }
        if(kind==37||kind==38){nav_perf_primary=0;nav_perf_callback_pending=0;nav_energy_arm=0;}
        if(kind>=49&&!nav_perf_primary)return;
    }
    u32 error=GetLastError(),start[2];
    if(world()&&nav_perf_start(start))nav_perf_record(kind,start);
    SetLastError(error);
}
#define NAV_STAGE_INPUT(name,target,replay,observe) \
static void nav_stage_##name(const u32* saved,const u32* fpu) __asm__("mnm_nav_stage_" #name) __attribute__((used)); \
static void nav_stage_##name(const u32* saved,const u32* fpu){(void)saved;(void)fpu;observe;} \
static const u32 nav_target_##name __asm__("mnm_nav_target_" #name) __attribute__((used))=target; \
static void __attribute__((naked)) nav_entry_##name(void){ \
    __asm__ volatile( \
        "pushfl\n cmpl $0,mnm_nav_stage_active\n je 1f\n popfl\n" \
        "pushfl\n pushal\n movl %esp,%ebx\n subl $271,%esp\n andl $-16,%esp\n fnsave (%esp)\n" \
        "movups %xmm0,112(%esp)\n movups %xmm1,128(%esp)\n movups %xmm2,144(%esp)\n movups %xmm3,160(%esp)\n" \
        "movups %xmm4,176(%esp)\n movups %xmm5,192(%esp)\n movups %xmm6,208(%esp)\n movups %xmm7,224(%esp)\n stmxcsr 240(%esp)\n cld\n" \
        "movl %esp,%eax\n subl $8,%esp\n pushl %eax\n pushl %ebx\n call mnm_nav_stage_" #name "\n addl $16,%esp\n frstor (%esp)\n ldmxcsr 240(%esp)\n" \
        "movups 112(%esp),%xmm0\n movups 128(%esp),%xmm1\n movups 144(%esp),%xmm2\n movups 160(%esp),%xmm3\n" \
        "movups 176(%esp),%xmm4\n movups 192(%esp),%xmm5\n movups 208(%esp),%xmm6\n movups 224(%esp),%xmm7\n" \
        "movl %ebx,%esp\n popal\n popfl\n" replay "jmp *mnm_nav_target_" #name "\n" \
        "1: popfl\n" replay "jmp *mnm_nav_target_" #name "\n"); \
}
#define NAV_STAGE(name,kind,target,replay) NAV_STAGE_INPUT(name,target,replay,nav_stage_observe(kind))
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
static const u32 task_next_failure __asm__("mnm_task_next_failure") __attribute__((used))=0x4288df;
static const u32 task_next_repeat __asm__("mnm_task_next_repeat") __attribute__((used))=0x42867c;

static void perf_callback_begin(u32 kind,u32 vtable,u32 offset){
    if(!nav_perf_primary)return;
    u32 target=get((void*)(vtable+offset));
    if(kind!=55||(target!=0x434500&&target!=0x4369d0&&target!=0x43b4c0))return;
    nav_perf_callback_target=target;
    nav_perf_callback_pending=kind;
    nav_stage_observe(kind);
}

static void perf_callback_end(u32 kind){
    if(!nav_perf_primary||nav_perf_callback_pending!=kind-1)return;
    nav_stage_observe(kind);
    nav_perf_callback_pending=0;
}
NAV_STAGE_INPUT(task_prepare_first,0x428559,"pushl %ecx\n pushl %edx\n pushl %edi\n movl %ebx,%ecx\n",perf_callback_begin(53,saved[7],0))
NAV_STAGE_INPUT(task_prepare_next,0x42865c,"pushl %eax\n pushl %ecx\n pushl %edi\n movl %ebx,%ecx\n",perf_callback_begin(53,saved[5],0))
NAV_STAGE_INPUT(task_prepare_first_end,0x428560,"movl 57(%edi),%eax\n testl %eax,%eax\n",perf_callback_end(54))
NAV_STAGE_INPUT(task_prepare_next_end,0x428666,"movl 20(%esi),%eax\n movl (%ebx),%ecx\n",perf_callback_end(54))
NAV_STAGE_INPUT(task_next_first,0x428671,"pushl %eax\n leal 8(%ebp),%eax\n pushl %eax\n",perf_callback_begin(55,saved[5],8))
NAV_STAGE_INPUT(task_next_more,0x4288d1,"leal 8(%ebp),%eax\n movl (%ecx),%edx\n pushl %eax\n",perf_callback_begin(55,get((void*)saved[6]),8))
NAV_STAGE_INPUT(task_next_first_end,0x42867c,"testb %al,%al\n jnz 2f\n jmp *mnm_task_next_failure\n 2:\n",perf_callback_end(56))
NAV_STAGE_INPUT(task_next_more_end,0x4288dc,"testb %al,%al\n jz 2f\n jmp *mnm_task_next_repeat\n 2:\n",perf_callback_end(56))
static void perf_inference_begin(const u32* fpu){
    if(!nav_perf_primary)return;
    nav_perf_fp_control=fpu[0]&0xffff;
    nav_stage_observe(57);
}
NAV_STAGE_INPUT(task_inference,0x4766b0,"",perf_inference_begin(fpu))
NAV_STAGE_INPUT(task_inference_end,0x432895,"leal 280(%esp),%ecx\n",nav_stage_observe(58))
NAV_STAGE_INPUT(wizard_inference_435a,0x4766b0,"",perf_inference_begin(fpu))
NAV_STAGE(wizard_inference_return_435a,58,0x435a53,"leal 300(%esp),%edx\n")
NAV_STAGE_INPUT(wizard_inference_4376,0x4766b0,"",perf_inference_begin(fpu))
NAV_STAGE(wizard_inference_return_4376,58,0x437615,"leal 288(%esp),%ecx\n")
NAV_STAGE_INPUT(wizard_inference_43c3,0x4766b0,"",perf_inference_begin(fpu))
NAV_STAGE(wizard_inference_return_43c3,58,0x43c349,"leal 300(%esp),%edx\n")
#define NAV_SETUP_THUNK(name,kind,site,resume,opcode,replay,size,...) NAV_STAGE(name,kind,resume,replay)
NAV_SETUP_SITES(NAV_SETUP_THUNK)
#undef NAV_SETUP_THUNK
static void(*const nav_detail_entries[NAV_DETAIL_COUNT])(void)={
#define NAV_SETUP_ENTRY(name,kind,site,resume,opcode,replay,size,...) nav_entry_##name,
    NAV_SETUP_SITES(NAV_SETUP_ENTRY)
#undef NAV_SETUP_ENTRY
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
    nav_entry_planner_merge_distance,nav_entry_planner_merge_distance_after,
    nav_entry_task_prepare_first,
    nav_entry_task_prepare_next,
    nav_entry_task_prepare_first_end,
    nav_entry_task_prepare_next_end,
    nav_entry_task_next_first,
    nav_entry_task_next_more,
    nav_entry_task_next_first_end,
    nav_entry_task_next_more_end,
    nav_entry_task_inference,
    nav_entry_task_inference_end,
    nav_entry_wizard_inference_435a,
    nav_entry_wizard_inference_return_435a,
    nav_entry_wizard_inference_4376,
    nav_entry_wizard_inference_return_4376,
    nav_entry_wizard_inference_43c3,
    nav_entry_wizard_inference_return_43c3,
    nav_entry_energy_row,nav_entry_energy_row_end,
#ifdef _WIN32
    nav_entry_energy_eval,nav_entry_energy_eval_normalize,nav_entry_energy_eval_return,
    nav_entry_energy_eval_train,
#endif
};
#undef NAV_STAGE
#undef NAV_STAGE_INPUT
#undef NAV_SETUP_SITES
