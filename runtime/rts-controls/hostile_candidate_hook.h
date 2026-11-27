/* Count-mode hostile singleton admission for the successful kind 6 branch. */
#include "hostile_candidate.h"

#define HOSTILE_CANDIDATE_SITE 0x432535
static const u8 hostile_candidate_bytes[] = {0x68, 0, 0, 0xc8, 0x42};
static const u32 hostile_candidate_resume __asm__("mnm_hostile_candidate_resume")
    __attribute__((used)) = 0x43253a;
static const u32 hostile_candidate_success __asm__("mnm_hostile_candidate_success")
    __attribute__((used)) = 0x4328b6;
static int hostile_candidate_enabled;
static u32 hostile_candidate_applied, hostile_candidate_forwarded;
enum {
    HOSTILE_CANDIDATE_MODE,
    HOSTILE_CANDIDATE_VECTOR,
    HOSTILE_CANDIDATE_FLOAT,
    HOSTILE_CANDIDATE_SOURCE,
    HOSTILE_CANDIDATE_POOL,
    HOSTILE_CANDIDATE_ACTOR,
    HOSTILE_CANDIDATE_TARGET,
    HOSTILE_CANDIDATE_REGION,
    HOSTILE_CANDIDATE_OWNER,
    HOSTILE_CANDIDATE_ADMITTED,
};
static u32 hostile_candidate_refused[HOSTILE_CANDIDATE_ADMITTED];
static char hostile_candidate_result_path[2048];

static void hostile_candidate_configure(void) {
    char active[2];
    hostile_candidate_enabled = 0;
    hostile_candidate_result_path[0] = 0;
    if (selection_only ||
        GetEnvironmentVariableA("MNM_HOSTILE_CANDIDATE_ACTIVE", active, 2) != 1 ||
        active[0] != '1' ||
        !same(HOSTILE_CANDIDATE_SITE, hostile_candidate_bytes, sizeof(hostile_candidate_bytes)))
        return;
    const u32 length = GetEnvironmentVariableA("MNM_HOSTILE_CANDIDATE_RESULT",
            hostile_candidate_result_path, sizeof(hostile_candidate_result_path));
    if (length >= sizeof(hostile_candidate_result_path))
        hostile_candidate_result_path[0] = 0;
    hostile_candidate_enabled = 1;
}

static void hostile_features_configure(void) {
    static const u8 entry_bytes[] = {0x81, 0xec, 0xcc, 0, 0, 0};
    char active[2];
    hostile_features_enabled = 0;
    hostile_features_result_path[0] = 0;
    if (!hostile_candidate_enabled ||
        GetEnvironmentVariableA("MNM_HOSTILE_FEATURES_ACTIVE", active, 2) != 1 ||
        active[0] != '1' || !same(HOSTILE_PREFIX_ENTRY, entry_bytes, sizeof(entry_bytes)))
        return;
    const u32 length = GetEnvironmentVariableA("MNM_HOSTILE_FEATURES_RESULT",
            hostile_features_result_path, sizeof(hostile_features_result_path));
    if (length >= sizeof(hostile_features_result_path))
        hostile_features_result_path[0] = 0;
    hostile_features_enabled = 1;
}

static void hostile_features_close(void) {
    if (!hostile_features_enabled || !hostile_features_result_path[0])
        return;
    HANDLE file = CreateFileA(hostile_features_result_path, 0x40000000, 0, 0, 1, 0x80, 0);
    if (file == (HANDLE)-1)
        return;
    const u32 result[] = {0x414d4e4d, 0x32304654, /* MNMATF02 */
        hostile_features_applied, hostile_features_refused[FEATURE_MAP],
        hostile_features_refused[FEATURE_SOURCE], hostile_features_refused[FEATURE_TARGET]};
    u32 written;
    WriteFile(file, result, sizeof(result), &written, 0);
    CloseHandle(file);
}

static int hostile_candidate_guard(const u8* task) {
    if (!world() || get((void*)0x6e1f64) || get(task + HOSTILE_KIND) != 6)
        return HOSTILE_CANDIDATE_MODE;
    if (!hostile_candidate_vector_valid(task + HOSTILE_FEATURES))
        return HOSTILE_CANDIDATE_VECTOR;
    unsigned short floating_control;
    __asm__ volatile("fnstcw %0" : "=m"(floating_control));
    if ((floating_control & 0xff3f) != 0x023f)
        return HOSTILE_CANDIDATE_FLOAT;

    const u8* source = (const u8*)get(task + HOSTILE_SOURCE);
    if (!source || get(source + 0x39) || get(source + 0x29) != get(source + 0x2d) ||
        (int)get(source + 0x89) < (int)get((void*)0x5d854c))
        return HOSTILE_CANDIDATE_SOURCE;
    const u32 pool = get((void*)0x6def58);
    const u32 count = get((void*)0x6df180);
    const u32 actor_address = get(source + 0x35);
    if (!pool || count > 256 || actor_address < pool ||
        (actor_address - pool) % 0xe4b || (actor_address - pool) / 0xe4b >= count)
        return HOSTILE_CANDIDATE_POOL;
    const u8* actor = (const u8*)actor_address;
    const u32 owner = get(actor + 0x174);
    const u32 player = get((void*)0x644520);
    if (!get(actor + 4) || (int)get(actor + 0xe4) <= 0)
        return HOSTILE_CANDIDATE_ACTOR;
    if (owner >= 8 || owner != get(task + HOSTILE_OWNER) || player >= 8 ||
        player == owner || ((const u8*)(0x643a80 + player * 340 + 0x18))[owner])
        return HOSTILE_CANDIDATE_OWNER;
    const u8* target = (const u8*)get(task + HOSTILE_TARGET);
    if (!target || (int)get(target + 0x1d) < 0)
        return HOSTILE_CANDIDATE_TARGET;
    const u32 region = get(target + 0x19);
    const u32 regions = get((void*)0x6eaf08);
    if (!regions || region >= get((void*)0x6eaf0c) ||
        !get((const u8*)regions + region * 660 + 0x20c))
        return HOSTILE_CANDIDATE_REGION;
    return HOSTILE_CANDIDATE_ADMITTED;
}

static int hostile_candidate_try(u8* task, float* score)
    __asm__("mnm_hostile_candidate_try") __attribute__((used));
static int hostile_candidate_try(u8* task, float* score) {
    const u32 error = GetLastError();
    const int admission = hostile_candidate_guard(task);
    if (admission != HOSTILE_CANDIDATE_ADMITTED) {
        ++hostile_candidate_forwarded;
        ++hostile_candidate_refused[admission];
        SetLastError(error);
        return 0;
    }
    ++hostile_candidate_applied;
    SetLastError(error);
    hostile_candidate_build(task, score);
    return 1;
}

static void __attribute__((naked)) hostile_candidate_entry(void) {
    /* EBP is the evaluator. Its first argument is at ESP+0x138 before the
     * 36-byte register save. Rejoin the original epilogue on success. */
    __asm__ volatile(
        "pushfl\n pushal\n pushl 0x15c(%esp)\n pushl %ebp\n"
        "call mnm_hostile_candidate_try\n addl $8, %esp\n testl %eax, %eax\n"
        "jz 1f\n popal\n popfl\n jmp *mnm_hostile_candidate_success\n"
        "1: popal\n popfl\n pushl $0x42c80000\n jmp *mnm_hostile_candidate_resume");
}

static void hostile_candidate_close(void) {
    if (!hostile_candidate_enabled || !hostile_candidate_result_path[0])
        return;
    HANDLE file = CreateFileA(hostile_candidate_result_path, 0x40000000, 0, 0, 1, 0x80, 0);
    if (file == (HANDLE)-1)
        return;
    u32 result[4 + HOSTILE_CANDIDATE_ADMITTED] = {
        0x414d4e4d, 0x34304354, /* MNMATC04 */
        hostile_candidate_applied, hostile_candidate_forwarded,
    };
    for (u32 i = 0; i < HOSTILE_CANDIDATE_ADMITTED; ++i)
        result[4 + i] = hostile_candidate_refused[i];
    u32 written;
    WriteFile(file, result, sizeof(result), &written, 0);
    CloseHandle(file);
}
