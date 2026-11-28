/* Cache-miss initialization in 0x413330, before the optional merge detour. */
#define HOSTILE_INITIAL_GROUPS_SITE 0x41336d
static const u8 hostile_initial_groups_bytes[] = {0x51, 0x8b, 0xce, 0xe8, 0x7b, 0x41, 0, 0};
static const u32 hostile_initial_groups_resume __asm__("mnm_initial_groups_resume")
    __attribute__((used)) = 0x413375;
static const u32 hostile_initial_groups_merge __asm__("mnm_initial_groups_merge")
    __attribute__((used)) = HOSTILE_GROUPING_SITE;
static const u32 hostile_initial_groups_factory __asm__("mnm_initial_groups_factory")
    __attribute__((used)) = 0x4174f0;

enum {
    INITIAL_MEMORY_LIMIT = 125, INITIAL_SNAPSHOT = 0x18, INITIAL_KEY = 0xc,
    INITIAL_SEEN = 0x10, INITIAL_CURRENT = 0x14, INITIAL_HEALTH = INITIAL_SNAPSHOT + 0xe4,
    INITIAL_OWNER = INITIAL_SNAPSHOT + 0x174, INITIAL_AGE_RATE = INITIAL_SNAPSHOT + 0xb63,
    INITIAL_REGION = INITIAL_SNAPSHOT + 0xde7, INITIAL_MOVEMENT = INITIAL_SNAPSHOT + 0x104,
};

typedef u8* (THIS *InitialGroupFactory)(u8*, u32);
typedef u8* (THIS *InitialLeafFactory)(u8*, u32, const u8*);
typedef void (THIS *InitialMemoryNext)(const u8**);
typedef void (THIS *InitialAppend)(u8*, u32, u8* const*);

static int hostile_initial_groups_enabled;
static u32 initial_groups_builds, initial_groups_wrappers, initial_groups_filtered, initial_groups_forwarded;
static char hostile_initial_groups_result_path[2048];

static int initial_groups_collect(const u8* task, const u8* memories, u32 tick, u32 bank,
                                  const u8** selected, u32* filtered) {
    const u8* head = (const u8*)get(memories + 4);
    if (!readable(head, 12))
        return -1;
    const u8* alliance = (const u8*)(0x643a80 + get(task + PREPARATION_OWNER) * 340 + 0x18);
    const InitialMemoryNext next = (InitialMemoryNext)0x42d0a0;
    u32 count = 0, visited = 0;
    for (const u8* record = (const u8*)get(head); record != head; next(&record)) {
        if (++visited > INITIAL_MEMORY_LIMIT || !readable(record, INITIAL_REGION + 4))
            return -1;
        if (!get(record + INITIAL_HEALTH))
            continue;
        const u32 owner = get(record + INITIAL_OWNER);
        if (owner >= 8)
            return -1;
        if (!alliance[owner] && (bank || get(record + INITIAL_CURRENT) == tick))
            selected[count++] = record;
    }
    *filtered = visited - count;
    return (int)count;
}

static int initial_groups_wrap(int value, int extent) {
    const int remainder = value % extent;
    return remainder < 0 ? remainder + extent : remainder;
}

static void initial_groups_attach(u8* parent, u8* child) {
    const u32 begin = get(parent + GROUP_BEGIN);
    /* Match the single-element insert used by the original builder. */
    ((InitialAppend)0x42a1a0)(parent + 0x25, get(parent + GROUP_END), &child);
    const u32 delta = get(parent + GROUP_BEGIN) - begin;
    for (u32 i = 0; i < 8; ++i) {
        if (!parent[0x41 + i]) {
            u8* cursor = parent + 0x49 + 4 * i;
            put(cursor, get(cursor) + delta);
        }
    }
    put(child + GROUP_PARENT, (u32)parent);
}

static u8* initial_groups_build(u8* memories, u32 tick, u32 bank, int width, int height,
                                const u8* const* selected, int count) {
    const InitialGroupFactory group = (InitialGroupFactory)0x4174f0;
    const InitialLeafFactory leaf_factory = (InitialLeafFactory)0x417e80;
    u8* root = group(memories, bank);
    for (int i = 0; i < count; ++i) {
        const u8* record = selected[i];
        u8* leaf = leaf_factory(memories, bank, record + INITIAL_SNAPSHOT);
        put(leaf + 9, get(record + INITIAL_KEY));
        put(leaf + GROUP_X, initial_groups_wrap((int)get(record + INITIAL_SNAPSHOT + 8), width));
        put(leaf + GROUP_Y, initial_groups_wrap((int)get(record + INITIAL_SNAPSHOT + 12), height));
        put(leaf + GROUP_Z, get(record + INITIAL_SNAPSHOT + 16));
        put(leaf + GROUP_REGION, get(record + INITIAL_REGION));
        const u32 radius = ((tick - get(record + INITIAL_SEEN)) * get(record + INITIAL_AGE_RATE)) / 72;
        put(leaf + GROUP_UNCERTAINTY, radius * radius);
        put(leaf + GROUP_MOVEMENT, get(record + INITIAL_MOVEMENT));

        u8* wrapper = group(memories, bank);
        initial_groups_attach(wrapper, leaf);
        copy(wrapper + GROUP_X, leaf + GROUP_X, GROUP_MOVEMENT + 4 - GROUP_X);
        initial_groups_attach(root, wrapper);
    }
    return root;
}

static int hostile_initial_groups_try(u8* task, u8* memories, u32 tick, u32 bank, u8* root_slot)
    __asm__("mnm_initial_groups_try") __attribute__((used));
static int hostile_initial_groups_try(u8* task, u8* memories, u32 tick, u32 bank, u8* root_slot) {
    const u32 error = GetLastError();
    const u8* source = (const u8*)get(task + 8);
    const u32 width = get((void*)0x6c5494), height = get((void*)0x6c5498);
    const u8* selected[INITIAL_MEMORY_LIMIT];
    u32 filtered = 0;
    int count = -1;
    if (width && width <= 1024 && height && height <= 1024 && readable(source, 0x8d) &&
        !get(source + GROUP_PARENT) && hostile_preparation_admitted(task, source))
        count = initial_groups_collect(task, memories, tick, bank, selected, &filtered);
    SetLastError(error);
    if (count < 0) {
        ++initial_groups_forwarded;
        return 0;
    }
    u8* root = initial_groups_build(memories, tick, bank, (int)width, (int)height, selected, count);
    put(root_slot, (u32)root);
    ++initial_groups_builds;
    initial_groups_wrappers += count;
    initial_groups_filtered += filtered;
    return 1;
}

static void __attribute__((naked)) hostile_initial_groups_entry(void) {
    /* ESI is the memory map and ECX the selected bank. The original frame
     * carries the task at +0x24, root at +0x2c and tick at +0x68. */
    __asm__ volatile(
        "pushfl\n pushal\n leal 0x50(%esp), %eax\n"
        "movl 0x8c(%esp), %edx\n movl 0x48(%esp), %ebx\n"
        "pushl %eax\n pushl %ecx\n pushl %edx\n pushl %esi\n pushl %ebx\n"
        "call mnm_initial_groups_try\n addl $20, %esp\n testl %eax, %eax\n jz 1f\n"
        "popal\n popfl\n movl 0x2c(%esp), %edi\n jmp *mnm_initial_groups_merge\n"
        "1: popal\n popfl\n pushl %ecx\n movl %esi, %ecx\n"
        "call *mnm_initial_groups_factory\n jmp *mnm_initial_groups_resume");
}

static void hostile_initial_groups_configure(void) {
    char active[2];
    hostile_initial_groups_enabled = 0;
    hostile_initial_groups_result_path[0] = 0;
    if (selection_only || GetEnvironmentVariableA("MNM_HOSTILE_INITIAL_GROUPS_ACTIVE", active, 2) != 1 ||
        active[0] != '1' || !same(HOSTILE_INITIAL_GROUPS_SITE, hostile_initial_groups_bytes,
                                  sizeof(hostile_initial_groups_bytes)))
        return;
    const u32 length = GetEnvironmentVariableA("MNM_HOSTILE_INITIAL_GROUPS_RESULT",
        hostile_initial_groups_result_path, sizeof(hostile_initial_groups_result_path));
    if (length >= sizeof(hostile_initial_groups_result_path))
        hostile_initial_groups_result_path[0] = 0;
    hostile_initial_groups_enabled = 1;
}

static void hostile_initial_groups_close(void) {
    if (!hostile_initial_groups_enabled || !hostile_initial_groups_result_path[0])
        return;
    HANDLE file = CreateFileA(hostile_initial_groups_result_path, 0x40000000, 0, 0, 1, 0x80, 0);
    if (file == (HANDLE)-1)
        return;
    const u32 result[] = {0x414d4e4d, 0x31304254, /* MNMATB01 */
        initial_groups_builds, initial_groups_wrappers, initial_groups_filtered, initial_groups_forwarded};
    u32 written;
    WriteFile(file, result, sizeof(result), &written, 0);
    CloseHandle(file);
}
