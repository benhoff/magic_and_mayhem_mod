/* Refresh the task-owned source tree against the observing owner's memory. */
#define TASK_TARGET_REFRESH_SITE 0x407c10
static const u8 task_target_refresh_bytes[] = {0x83, 0xec, 0x08, 0x53, 0x55};
static const u32 task_target_refresh_resume __asm__("mnm_target_refresh_resume")
    __attribute__((used)) = TASK_TARGET_REFRESH_SITE + sizeof(task_target_refresh_bytes);

enum {
    REFRESH_KEY = 9, REFRESH_ACTIVITY = 0x89, REFRESH_ROW_HEAD = 4,
    REFRESH_NODE_KEY = 0xc, REFRESH_NODE_SLOT = 0x18,
    REFRESH_ACTOR_SIZE = 0xe4b, REFRESH_ACTOR_HEALTH = 0xe4, REFRESH_ACTOR_OWNER = 0x174,
    REFRESH_OWNER_SIZE = 0x154, REFRESH_RELATION = 0x18,
};

enum {
    REFRESH_CALLS, REFRESH_FORWARDED, REFRESH_USABLE, REFRESH_CENTERED,
    REFRESH_CURRENT, REFRESH_STALE, REFRESH_MISSING, REFRESH_DEAD, REFRESH_ALLIED,
    REFRESH_COUNTS,
};

static int task_target_refresh_enabled;
static u32 target_refresh_counts[REFRESH_COUNTS];
static char task_target_refresh_result_path[2048];

static const u8* target_refresh_sighting(const u8* row, int key) {
    const u8* head = (const u8*)get(row + REFRESH_ROW_HEAD);
    const u8* nil = (const u8*)get((const void*)0x5faf4c);
    const u8* match = head;
    for (const u8* node = (const u8*)get(head + 4); node != nil;) {
        if ((int)get(node + REFRESH_NODE_KEY) >= key) {
            match = node;
            node = (const u8*)get(node);
        } else {
            node = (const u8*)get(node + 8);
        }
    }
    return match != head && (int)get(match + REFRESH_NODE_KEY) == key ? match : 0;
}

static u32 target_refresh_average(u32 from, u32 to, int count) {
    /* Subtract in 32 bits and truncate the signed quotient toward zero. */
    return from + (u32)((int)(to - from) / count);
}

static u32 target_refresh_wrap(u32 value, int extent) {
    const int remainder = (int)value % extent;
    return (u32)(remainder < 0 ? remainder + extent : remainder);
}

static u8 target_refresh_run(u8* root, const u8* row, u32 tick, u32 owner, int width, int height) {
    /* Keep the engine's activity reset and cursor slots, including occupied slots. */
    ((void (THIS *)(u8*))0x407ed0)(root);
    const GroupStart start = (GroupStart)0x407920;
    const GroupNext next = (GroupNext)0x407a80;
    const u32 cursor = start(root);
    const u8* relations = (const u8*)0x643a80 + owner * REFRESH_OWNER_SIZE + REFRESH_RELATION;
    int count = 0;
    u8 usable = 0;
    for (u8* leaf = next(root, cursor); leaf; leaf = next(root, cursor)) {
        const u8* sighting = target_refresh_sighting(row, (int)get(leaf + REFRESH_KEY));
        if (!sighting || get(sighting + MEMORY_MARKED) != tick) {
            /* The old alias can outlive its snapshot. Its address is preserved. */
            put(leaf + REFRESH_ACTIVITY, 0);
            ++target_refresh_counts[sighting ? REFRESH_STALE : REFRESH_MISSING];
            usable = 1;
            continue;
        }
        const u32 slot = get(sighting + REFRESH_NODE_SLOT);
        const u8* actor = slot < get((const void*)0x6def5c)
            ? (const u8*)(get((const void*)0x6def58) + slot * REFRESH_ACTOR_SIZE) : 0;
        put(leaf + GROUP_ACTOR, (u32)actor);
        if (!get(actor + REFRESH_ACTOR_HEALTH)) {
            put(leaf + REFRESH_ACTIVITY, 0);
            ++target_refresh_counts[REFRESH_DEAD];
            continue;
        }
        if (relations[get(actor + REFRESH_ACTOR_OWNER)]) {
            put(leaf + REFRESH_ACTIVITY, 0);
            ++target_refresh_counts[REFRESH_ALLIED];
            continue;
        }
        put(leaf + REFRESH_ACTIVITY, 3);
        ++count;
        ++target_refresh_counts[REFRESH_CURRENT];
        usable = 1;
        put(root + GROUP_X, target_refresh_wrap(target_refresh_average(get(root + GROUP_X),
            get(actor + 8), count), width));
        put(root + GROUP_Y, target_refresh_wrap(target_refresh_average(get(root + GROUP_Y),
            get(actor + 12), count), height));
        put(root + GROUP_Z, target_refresh_average(get(root + GROUP_Z), get(actor + 16), count));
    }
    target_refresh_counts[REFRESH_CENTERED] += count != 0;
    target_refresh_counts[REFRESH_USABLE] += usable;
    return usable;
}

static u8 THIS __attribute__((naked)) target_refresh_original(
    u8* root, const u8* row, u32 tick, u32 owner) {
    __asm__ volatile("subl $8, %esp\n pushl %ebx\n pushl %ebp\n jmp *mnm_target_refresh_resume");
}

static u8 THIS task_target_refresh_entry(u8* root, const u8* row, u32 tick, u32 owner) {
    const u32 error = GetLastError();
    const int width = (int)get((const void*)0x6c5494), height = (int)get((const void*)0x6c5498);
    const int admitted = world() && owner < MEMORY_OWNERS && width > 0 && height > 0;
    SetLastError(error);
    if (!admitted) {
        ++target_refresh_counts[REFRESH_FORWARDED];
        return target_refresh_original(root, row, tick, owner);
    }
    ++target_refresh_counts[REFRESH_CALLS];
    return target_refresh_run(root, row, tick, owner, width, height);
}

static void task_target_refresh_configure(void) {
    char active[2];
    task_target_refresh_enabled = 0;
    task_target_refresh_result_path[0] = 0;
    if (selection_only || GetEnvironmentVariableA("MNM_TASK_TARGET_REFRESH_ACTIVE", active, 2) != 1 ||
        active[0] != '1' || !same(TASK_TARGET_REFRESH_SITE, task_target_refresh_bytes,
                                 sizeof(task_target_refresh_bytes)))
        return;
    const u32 length = GetEnvironmentVariableA("MNM_TASK_TARGET_REFRESH_RESULT",
        task_target_refresh_result_path, sizeof(task_target_refresh_result_path));
    if (length >= sizeof(task_target_refresh_result_path))
        task_target_refresh_result_path[0] = 0;
    task_target_refresh_enabled = 1;
}

static void task_target_refresh_close(void) {
    if (!task_target_refresh_enabled || !task_target_refresh_result_path[0])
        return;
    HANDLE file = CreateFileA(task_target_refresh_result_path, 0x40000000, 0, 0, 1, 0x80, 0);
    if (file == (HANDLE)-1)
        return;
    u32 result[2 + REFRESH_COUNTS] = {0x414d4e4d, 0x31305254}; /* MNMATR01 */
    for (u32 i = 0; i < REFRESH_COUNTS; ++i)
        result[2 + i] = target_refresh_counts[i];
    u32 written;
    WriteFile(file, result, sizeof(result), &written, 0);
    CloseHandle(file);
}
