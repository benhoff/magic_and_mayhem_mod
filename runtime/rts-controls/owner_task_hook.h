/* Guarded CALL redirection. The original selector remains callable for every
 * request outside this adapter's domain, before any mutation or callbacks. */
#include "owner_task_selection.h"

#define OWNER_TASK_CALL 0x423aba
static const u8 owner_task_call_bytes[] = {0xe8, 0x21, 0x4a, 0, 0};
typedef u32 (THIS *OriginalTaskSelector)(void*, void*, void*, u32, void*, u32, u32);

static int owner_task_enabled;
static u32 owner_task_applied, owner_task_forwarded, owner_task_candidates;
static u32 owner_task_saves, owner_task_sweeps;
static char owner_task_result_path[2048];

static void owner_task_configure(void) {
    owner_task_enabled = 0;
    owner_task_result_path[0] = 0;
    char active[2];
    if (selection_only || GetEnvironmentVariableA("MNM_ENEMY_TASK_SELECTION_ACTIVE", active, 2) != 1 ||
        active[0] != '1' ||
        !same(OWNER_TASK_CALL, owner_task_call_bytes, sizeof(owner_task_call_bytes)))
        return;
    const u32 length = GetEnvironmentVariableA("MNM_ENEMY_TASK_SELECTION_RESULT",
                                             owner_task_result_path, sizeof(owner_task_result_path));
    if (length >= sizeof(owner_task_result_path))
        owner_task_result_path[0] = 0;
    owner_task_enabled = 1;
}

static const u8* owner_task_hostile_actor(const u8* source) {
    const u32 pool = get((void*)0x6def58);
    const u32 count = get((void*)0x6df180);
    const u32 actor_address = get(source + 0x35);
    if (!pool || count > 256 || actor_address < pool ||
        (actor_address - pool) % 0xe4b || (actor_address - pool) / 0xe4b >= count)
        return 0;
    const u8* actor = (const u8*)actor_address;
    const u32 owner = get(actor + 0x174);
    const u32 player = get((void*)0x644520);
    if (!get(actor + 4) || (int)get(actor + 0xe4) <= 0 ||
        owner >= 8 || player >= 8 || owner == player ||
        *(const u8*)(0x643a80 + player * 340 + 0x18 + owner))
        return 0;

    return actor;
}

static int owner_task_float_mode(void) {
    unsigned short floating_control;
    __asm__ volatile("fnstcw %0" : "=m"(floating_control));
    return (floating_control & 0xff3f) == 0x023f;
}

static int owner_task_admitted(const u8* brain, const u8* source) {
    if (!world() || get((void*)0x6e1f64) || get(source + 0x39) ||
        (int)get(source + 0x89) < (int)get((void*)0x5d854c) ||
        !owner_task_hostile_actor(source) || !owner_task_float_mode())
        return 0;

    const u32 begin = get(brain + TASK_EVALUATORS_BEGIN);
    const u32 end = get(brain + TASK_EVALUATORS_END);
    const u32 cursor = get(brain + TASK_CURSOR);
    return end >= begin && end - begin <= 256 * 4 && !((end - begin) % 4) &&
           (brain[TASK_RESET] || (cursor >= begin && cursor <= end && !((cursor - begin) % 4)));
}

static u32 THIS owner_task_entry(void* brain, void* source, void* budget,
                               u32 bias, void* previous, u32 save, u32 reject_one) {
    const u32 error = GetLastError();
    if (bias || previous || (save & 255) != 1 || (reject_one & 255) ||
        !owner_task_admitted(brain, source)) {
        ++owner_task_forwarded;
        SetLastError(error);
        return ((OriginalTaskSelector)0x4284e0)(brain, source, budget, bias,
                                               previous, save, reject_one);
    }

    ++owner_task_applied;
    SetLastError(error);
    const int saved = task_select(brain, source, budget, &owner_task_candidates);
    owner_task_saves += saved;
    owner_task_sweeps += ((const u8*)brain)[TASK_RESET] != 0;
    return saved;
}

static void owner_task_close(void) {
    if (!owner_task_enabled || !owner_task_result_path[0])
        return;
    HANDLE file = CreateFileA(owner_task_result_path, 0x40000000, 0, 0, 1, 0x80, 0);
    if (file == (HANDLE)-1)
        return;
    const u32 result[] = {
        0x414d4e4d, 0x31305354, /* MNMATS01 */
        owner_task_applied, owner_task_forwarded, owner_task_candidates,
        owner_task_saves, owner_task_sweeps,
    };
    u32 written = 0;
    WriteFile(file, result, sizeof(result), &written, 0);
    CloseHandle(file);
}
