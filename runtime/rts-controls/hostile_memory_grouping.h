/* Kind 6 cache-miss grouping, after the original root and wrappers exist. */
#define HOSTILE_GROUPING_SITE 0x41357e
static const u8 hostile_grouping_bytes[] = {0x8b, 0xcf, 0xc7, 0x44, 0x24, 0x68, 0xff, 0xff, 0xff, 0x7f};
static const u32 hostile_grouping_resume __asm__("mnm_hostile_grouping_resume")
    __attribute__((used)) = 0x413588;
static const u32 hostile_grouping_clone __asm__("mnm_hostile_grouping_clone")
    __attribute__((used)) = 0x413928;

enum {
    GROUP_X = 0xd, GROUP_Y = 0x11, GROUP_Z = 0x15, GROUP_REGION = 0x19,
    GROUP_UNCERTAINTY = 0x1d, GROUP_MOVEMENT = 0x21, GROUP_BEGIN = 0x29,
    GROUP_END = 0x2d, GROUP_CAPACITY = 0x31, GROUP_ACTOR = 0x35,
    GROUP_PARENT = 0x39,
};

typedef u32 (THIS *GroupStart)(u8*);
typedef u8* (THIS *GroupNext)(u8*, u32);
typedef void (THIS *GroupChange)(u8*, u8*);
typedef u32 (THIS *GroupRegional)(void*, int, int, const void*, int*);
typedef u32 (THIS *GroupLine)(void*, int, int, int, int, int, int, const void*);

static int hostile_grouping_enabled;
static u32 hostile_grouping_applied, hostile_grouping_forwarded, hostile_grouping_merges;
static char hostile_grouping_result_path[2048];

static int group_delta(int to, int from, int extent) {
    int delta = to - from;
    if (delta < 0)
        delta += extent;
    return delta > extent / 2 ? delta - extent : delta;
}

static int group_midpoint(int from, int delta, int extent) {
    const int middle = from + delta / 2;
    if (middle < 0)
        return middle + extent;
    return middle >= extent ? middle - extent : middle;
}

static int group_reachable(const u8* first, const u8* second, int* middle) {
    static const struct {
        u32 height, width, flag, kind;
        u8 options[6];
    } movement = {4, 1, 1, 3, {0}};
    const int from = (int)get(first + GROUP_REGION), to = (int)get(second + GROUP_REGION);
    *middle = -1;
    if (from != -1 && to != -1)
        return ((GroupRegional)0x542810)((void*)0x6eaf08, from, to, &movement, middle) != 0;
    return ((GroupLine)0x4f4ba0)((void*)0x6c5490,
        (int)get(first + GROUP_X), (int)get(first + GROUP_Y), (int)get(first + GROUP_Z),
        (int)get(second + GROUP_X), (int)get(second + GROUP_Y), (int)get(second + GROUP_Z),
        &movement) != 0;
}

static void hostile_grouping_merge(u8* root, int width, int height) {
    const GroupStart start = (GroupStart)0x407920;
    const GroupNext next = (GroupNext)0x407990;
    for (;;) {
        int best = 0x7fffffff, best_region = -1;
        int best_x = 0, best_y = 0, best_z = 0;
        u8* keep = 0;
        u8* move = 0;
        const u32 outer = start(root);
        for (u8* first = next(root, outer); first; first = next(root, outer)) {
            const u32 inner = start(root);
            while (next(root, inner) != first) {
                /* Advance to the outer element using the engine iterator. */
            }
            for (u8* second = next(root, inner); second; second = next(root, inner)) {
                const int x = group_delta((int)get(second + GROUP_X), (int)get(first + GROUP_X), width);
                const int y = group_delta((int)get(second + GROUP_Y), (int)get(first + GROUP_Y), height);
                const int z = (int)get(second + GROUP_Z) - (int)get(first + GROUP_Z);
                const int uncertainty = (int)(get(first + GROUP_UNCERTAINTY) +
                                              get(second + GROUP_UNCERTAINTY)) / 2;
                const int metric = x * x + y * y + z * z / 4 + uncertainty;
                int middle;
                if (metric >= best || get(first + GROUP_MOVEMENT) != get(second + GROUP_MOVEMENT) ||
                    !group_reachable(first, second, &middle))
                    continue;
                best = metric;
                best_region = middle;
                best_x = x;
                best_y = y;
                best_z = z;
                keep = first;
                move = second;
            }
        }
        if (best > 100)
            return;
        ((GroupChange)0x407780)(root, move);
        ((GroupChange)0x407710)(keep, move);
        put(keep + GROUP_X, group_midpoint((int)get(keep + GROUP_X), best_x, width));
        put(keep + GROUP_Y, group_midpoint((int)get(keep + GROUP_Y), best_y, height));
        put(keep + GROUP_Z, (int)get(keep + GROUP_Z) + best_z / 2);
        put(keep + GROUP_REGION, best_region);
        put(keep + GROUP_UNCERTAINTY, best);
        ++hostile_grouping_merges;
    }
}

static int hostile_grouping_guard(const u8* task, const u8* root, u32 width, u32 height, u32 depth) {
    const u8* source = (const u8*)get(task + 8);
    if (!source || !hostile_preparation_admitted(task, source) || !width || width > 1024 ||
        !height || height > 1024 || !depth || depth > 1024 || get(root + GROUP_ACTOR) ||
        get(root + GROUP_PARENT))
        return 0;
    const u32 begin = get(root + GROUP_BEGIN), end = get(root + GROUP_END);
    const u32 capacity = get(root + GROUP_CAPACITY);
    if (begin > end || end > capacity || (begin | end | capacity) & 3 ||
        end - begin > 4 * 125 || (!begin && capacity))
        return 0;
    for (u32 slot = begin; slot != end; slot += 4) {
        const u8* group = (const u8*)get((void*)slot);
        if (!group || get(group + GROUP_ACTOR) || get(group + GROUP_PARENT) != (u32)root ||
            get(group + GROUP_X) >= width || get(group + GROUP_Y) >= height ||
            get(group + GROUP_Z) >= depth)
            return 0;
    }
    return 1;
}

static int hostile_grouping_try(u8* task, u8* root)
    __asm__("mnm_hostile_grouping_try") __attribute__((used));
static int hostile_grouping_try(u8* task, u8* root) {
    const u32 error = GetLastError();
    const u32 width = get((void*)0x6c5494), height = get((void*)0x6c5498);
    const int admitted = hostile_grouping_guard(task, root, width, height, get((void*)0x6c549c));
    SetLastError(error);
    if (!admitted) {
        ++hostile_grouping_forwarded;
        return 0;
    }
    ++hostile_grouping_applied;
    hostile_grouping_merge(root, (int)width, (int)height);
    return 1;
}

static void __attribute__((naked)) hostile_grouping_entry(void) {
    /* EDI is the just-built root. The task is at ESP+0x24 before pushfl/pushal.
     * The original clone continuation takes EDI and reloads the task. */
    __asm__ volatile(
        "pushfl\n pushal\n pushl %edi\n pushl 0x4c(%esp)\n"
        "call mnm_hostile_grouping_try\n addl $8, %esp\n testl %eax, %eax\n"
        "jz 1f\n popal\n popfl\n jmp *mnm_hostile_grouping_clone\n"
        "1: popal\n popfl\n movl %edi, %ecx\n movl $0x7fffffff, 0x68(%esp)\n"
        "jmp *mnm_hostile_grouping_resume");
}

static void hostile_grouping_configure(void) {
    char active[2];
    hostile_grouping_enabled = 0;
    hostile_grouping_result_path[0] = 0;
    if (selection_only ||
        GetEnvironmentVariableA("MNM_HOSTILE_GROUPING_ACTIVE", active, 2) != 1 ||
        active[0] != '1' ||
        !same(HOSTILE_GROUPING_SITE, hostile_grouping_bytes, sizeof(hostile_grouping_bytes)))
        return;
    const u32 length = GetEnvironmentVariableA("MNM_HOSTILE_GROUPING_RESULT",
            hostile_grouping_result_path, sizeof(hostile_grouping_result_path));
    if (length >= sizeof(hostile_grouping_result_path))
        hostile_grouping_result_path[0] = 0;
    hostile_grouping_enabled = 1;
}

static void hostile_grouping_close(void) {
    if (!hostile_grouping_enabled || !hostile_grouping_result_path[0])
        return;
    HANDLE file = CreateFileA(hostile_grouping_result_path, 0x40000000, 0, 0, 1, 0x80, 0);
    if (file == (HANDLE)-1)
        return;
    const u32 result[] = {0x414d4e4d, 0x31304754, /* MNMATG01 */
        hostile_grouping_applied, hostile_grouping_forwarded, hostile_grouping_merges};
    u32 written;
    WriteFile(file, result, sizeof(result), &written, 0);
    CloseHandle(file);
}
