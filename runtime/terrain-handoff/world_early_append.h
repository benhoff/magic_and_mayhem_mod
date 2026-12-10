/* One qualified Forest World at the two ordinary body argument blocks in
 * 4f8960. The kind-31 branches and the two linked appends go around them. */
#define WORLD_EARLY_BODY 0x4f8b96u
#define WORLD_EARLY_PICK 0x4f8c89u
static int world_early_qualified(const WorldSnapshot* frame);

static void world_early_fail(void) {
    plan_add(MNM_WP_REFUSED);
    ExitProcess(95);
    __builtin_unreachable();
}

typedef struct EarlyAppendRegisters {
    u32 edi, esi, ebp, saved_esp, ebx, edx, ecx, eax, flags, continuation;
    u8 locals[];
} EarlyAppendRegisters;

static int __attribute__((used,noinline)) world_early_append(EarlyAppendRegisters* saved) {
    WorldSnapshot* frame=&world_snapshot;
    if (world_early_done || world_early_mode==MNM_WAE_VISIT || !frame->traversing || frame->receiver!=saved->esi) return 0;
    const u32 error=GetLastError();
    if (GetCurrentThreadId()!=owner) {
        SetLastError(error);
        return 0;
    }
    if (!frame->early_mode) {
        if (!world_early_qualified(frame)) goto legacy;
        if (frame->pending_plan.turn) world_receive_plan(frame);
        if (!frame->plan_count) goto legacy;
    }
    const int picking=saved->continuation==WORLD_EARLY_PICK+5;
    if (world_early_mode==MNM_WAE_ORIGINAL) {
        frame->early_mode=MNM_WAE_ORIGINAL;
        frame->early_picks+=picking;
        goto legacy;
    }
    const u32 receiver=saved->esi, cell=saved->edx;
    const u32 bag=word((const void*)(receiver+0x2d));
    const u32 header=word((const void*)bag);
    const u32 art=saved->edi>word((const void*)(header+12))?0:saved->edi;
    const u32 sprite=frame->sprite_base+word((const void*)(frame->sprite_table+art*4));
    void* queue=(void*)(receiver+WORLD_QUEUE);
    const u8* locals=saved->locals;
    u32 slot;
    if (art>=frame->frame_count ||
        !world_native_append(frame,queue,sprite,word(locals+0x18),word(locals+0x14),
            word(locals+0x20),word(locals+0x50),saved->ebx,word((const void*)(receiver+0x9d)),
            word(locals+0x38),half((const u8*)(receiver+0xa9)),0x8ad0,cell,0x8ad0,&slot)) {
        if (frame->early_mode) world_early_fail();
        goto legacy;
    }
    frame->early_mode=MNM_WAE_HOST;
    ++frame->early_count;
    frame->early_picks+=picking;
    saved->eax=slot;
    saved->edi=(u32)queue;
    saved->ebp=header;
    saved->continuation=picking?0x4f8d2c:0x4f8d49;
    SetLastError(error);
    return 1;
legacy:
    SetLastError(error);
    return 0;
}

static void __attribute__((naked)) world_early_entry(void) {
    __asm__ volatile(
        "pushfl\n\t"
        "pushal\n\t"
        "pushl %esp\n\t"
        "calll _world_early_append\n\t"
        "addl $4, %esp\n\t"
        "testl %eax, %eax\n\t"
        "jz 1f\n\t"
        "popal\n\t"
        "popfl\n\t"
        "retl\n"
        "1:\n\t"
        "popal\n\t"
        "popfl\n\t"
        "movl 0x2d(%esi), %eax\n\t"
        "movl %edi, %ecx\n\t"
        "retl");
}

#include "world_visit_append.h"

static int world_early_install(void) {
    /* The optional fixture holds the two documented particle time seeds
     * equal between independent launches. All original particle state
     * updates, projection, appends and draws still execute. */
    static const struct {
        u32 address, bytes;
        u8 expected[6];
    } sites[]={
        {WORLD_EARLY_BODY,5,{0x8b,0x46,0x2d,0x8b,0xcf}},
        {WORLD_EARLY_PICK,5,{0x8b,0x46,0x2d,0x8b,0xcf}},
        {WORLD_VISIT_TERRAIN,5,{0x8b,0x4e,0x31,0xd3,0xe3}},
        {0x4e4478,6,{0xff,0x15,0xe8,0x52,0x5c,0x00}},
        {0x557802,6,{0xff,0x15,0xe8,0x52,0x5c,0x00}},
    };
    char seed[2];
    const int fixed=GetEnvironmentVariableA("MNM_TERRAIN_APPEND_FIXED_PARTICLES",seed,sizeof seed)==1 &&
                    seed[0]=='1';
    const u32 count=fixed?5:3;
    const u32 skipped=world_early_mode>=MNM_WAE_VISIT?3u:4u;
    u32 protection[5], prepared=0;
    for (u32 i=0;i<count;++i)
        if (!(skipped&(1u<<i)) && (!readable(sites[i].address,sites[i].bytes) ||
            !same((const u8*)sites[i].address,sites[i].expected,sites[i].bytes))) return 0;
    for (;prepared<count;++prepared)
        if (!(skipped&(1u<<prepared)) && !VirtualProtect((void*)sites[prepared].address,sites[prepared].bytes,0x40,&protection[prepared]))
            break;
    if (prepared==count) {
        for (u32 i=0;i<count;++i) {
            if (skipped&(1u<<i)) continue;
            u8* target=(u8*)sites[i].address;
            if (i<3) {
                *target=0xe8;
                const u32 hook=i==2?(u32)world_visit_entry:(u32)world_early_entry;
                put(target+1,hook-sites[i].address-sites[i].bytes);
            } else {
                *target=0xb8;
                put(target+1,0x499602d2u);
                target[5]=0x90;
            }
            FlushInstructionCache(GetCurrentProcess(),target,sites[i].bytes);
        }
    }
    const int installed=prepared==count;
    while (prepared) {
        --prepared;
        if (skipped&(1u<<prepared)) continue;
        u32 previous;
        VirtualProtect((void*)sites[prepared].address,sites[prepared].bytes,protection[prepared],&previous);
    }
    return installed;
}
