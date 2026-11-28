/* The direct-root call to 0x4289e0 follows any previous task's retirement. */
#define HOSTILE_INSTALL_CALL 0x425b9a
#define HOSTILE_INSTALL_ORIGINAL 0x4289e0
static const u8 hostile_install_call_bytes[] = {0xe8, 0x41, 0x2e, 0, 0};

enum {
    INSTALL_ACTIVE_MAP = 0xba, INSTALL_NEXT_SERIAL = 0xca,
    INSTALL_FALLBACK_VTABLE = 0x5c53c0, INSTALL_KIND6_VTABLE = 0x5c596c,
    INSTALL_SOURCE = 8, INSTALL_START = 0xc, INSTALL_EXPIRY = 0x10,
    INSTALL_RESULT = 0x14, INSTALL_COMPLETE = 0x15,
    INSTALL_WEIGHTED = 0x1a, INSTALL_VALUE = 0x1b, INSTALL_SERIAL = 0x1f,
    INSTALL_OWNER = 0x27, INSTALL_BASELINE = 0x2b,
    INSTALL_SUCCESSES = 0x2f, INSTALL_ATTEMPTS = 0x33,
};

typedef void (THIS *OriginalTaskInstall)(u8*, u8*);
typedef void (THIS *InstallMapInsert)(u8*, u32*, const u32*);
typedef u32 (THIS *InstallDuration)(u8*);
typedef u8* (THIS *InstallFactory)(u8*);
typedef const u8* (THIS *InstallOwnerActor)(void*, u32);

static int hostile_install_enabled;
static u32 hostile_install_kind6, hostile_install_fallback;
static u32 hostile_install_forwarded, hostile_install_empty;
static char hostile_install_result_path[2048];

static int hostile_install_kind(const u8* task) {
    if (!readable(task, 0x37))
        return -1;
    const u32 table = get(task);
    const u32 kind = get(task + 4);
    if (!kind && table == INSTALL_FALLBACK_VTABLE)
        return 0;
    if (kind == 6 && table == INSTALL_KIND6_VTABLE && readable(task, 0x1b4))
        return 6;
    return -1;
}

static u8* hostile_install_slot(const u8* brain, const u8* source) {
    if (!world() || get((void*)0x6e1f64) || !readable(source, 0x8d) ||
        get(source + 5) || get(source + 0x39) || get(source + 0x29) != get(source + 0x2d) ||
        (int)get(source + 0x89) < (int)get((void*)0x5d854c) ||
        !owner_task_hostile_actor(source) || !owner_task_float_mode())
        return 0;
    const u32 begin = get(brain + TASK_EVALUATORS_BEGIN);
    const u32 end = get(brain + TASK_EVALUATORS_END);
    const u32 slot = get(brain + TASK_WINNER);
    return slot >= begin && slot < end && !((slot | begin | end) & 3) &&
           readable((void*)slot, 4) ? (u8*)slot : 0;
}

static void hostile_install_baseline(u8* task, const u8* owner) {
    u8* baseline = task + INSTALL_BASELINE;
    if (owner) {
        const u32 attempts = get(owner + 0x926) + 1;
        __asm__ volatile("fildl 0x922(%1)\n fidivl %2\n fstps (%0)"
                         : : "r"(baseline), "r"(owner), "m"(attempts) : "st", "memory");
    } else {
        __asm__ volatile("fldl 0x5c5380\n fstps (%0)" : : "r"(baseline) : "st", "memory");
    }
}

static void hostile_install_run(u8* brain, u8* source, u8* slot, u8* task) {
    put(task + INSTALL_SOURCE, (u32)source);
    put(source + 5, (u32)task);
    const u32 entry[] = {get(brain + INSTALL_NEXT_SERIAL), (u32)task};
    u32 inserted[2];
    ((InstallMapInsert)0x42b210)(brain + INSTALL_ACTIVE_MAP, inserted, entry);

    const u8* table = (const u8*)get(task);
    const u32 duration = ((InstallDuration)get(table + 0x10))(task);
    const u32 cursor = ((TaskSourceBegin)0x407920)(source);
    const u8* actor = ((TaskSourceRead)0x4079f0)(source, cursor);
    const u32 owner = get(actor + 0x174);
    const u8* owner_actor = ((InstallOwnerActor)0x466870)((void*)0x643a80, owner);

    const u32 tick = get(brain + TASK_TICK);
    put(task + INSTALL_START, tick);
    put(task + INSTALL_EXPIRY, tick + duration);
    task[INSTALL_RESULT] = 0;
    task[INSTALL_COMPLETE] = 0;
    task[INSTALL_WEIGHTED] = brain[TASK_WEIGHTED];
    put(task + INSTALL_VALUE, get(brain + TASK_BEST));
    const u32 serial = get(brain + INSTALL_NEXT_SERIAL);
    put(task + INSTALL_SERIAL, serial);
    put(task + INSTALL_OWNER, owner);
    hostile_install_baseline(task, owner_actor);
    put(task + INSTALL_SUCCESSES, 0);
    put(task + INSTALL_ATTEMPTS, 0);

    put(brain + INSTALL_NEXT_SERIAL, serial + 1);
    u8* next = ((InstallFactory)get(table + 4))(task);
    put(slot, (u32)next);
    /* A null factory result is published after the original task is owned. */
    hostile_install_empty += next == 0;
}

static void THIS hostile_install_entry(u8* brain, u8* source) {
    const u32 error = GetLastError();
    u8* slot = hostile_install_slot(brain, source);
    u8* task = slot ? (u8*)get(slot) : 0;
    const int kind = hostile_install_kind(task);
    SetLastError(error);
    if (kind < 0) {
        ++hostile_install_forwarded;
        ((OriginalTaskInstall)HOSTILE_INSTALL_ORIGINAL)(brain, source);
        return;
    }
    if (kind == 6)
        ++hostile_install_kind6;
    else
        ++hostile_install_fallback;
    hostile_install_run(brain, source, slot, task);
}

static void hostile_install_configure(void) {
    char active[2];
    hostile_install_enabled = 0;
    hostile_install_result_path[0] = 0;
    if (selection_only ||
        GetEnvironmentVariableA("MNM_HOSTILE_TASK_INSTALL_ACTIVE", active, 2) != 1 ||
        active[0] != '1' || !same(HOSTILE_INSTALL_CALL, hostile_install_call_bytes, 5) ||
        get((void*)(INSTALL_FALLBACK_VTABLE + 4)) != 0x419e40 ||
        get((void*)(INSTALL_FALLBACK_VTABLE + 0x10)) != 0x4156a0 ||
        get((void*)(INSTALL_KIND6_VTABLE + 4)) != 0x426070 ||
        get((void*)(INSTALL_KIND6_VTABLE + 0x10)) != 0x4328d0)
        return;
    const u32 length = GetEnvironmentVariableA("MNM_HOSTILE_TASK_INSTALL_RESULT",
            hostile_install_result_path, sizeof(hostile_install_result_path));
    if (length >= sizeof(hostile_install_result_path))
        hostile_install_result_path[0] = 0;
    hostile_install_enabled = 1;
}

static void hostile_install_close(void) {
    if (!hostile_install_enabled || !hostile_install_result_path[0])
        return;
    HANDLE file = CreateFileA(hostile_install_result_path, 0x40000000, 0, 0, 1, 0x80, 0);
    if (file == (HANDLE)-1)
        return;
    const u32 result[] = {0x414d4e4d, 0x31304954, /* MNMATI01 */
        hostile_install_kind6, hostile_install_fallback, hostile_install_forwarded, hostile_install_empty};
    u32 written;
    WriteFile(file, result, sizeof(result), &written, 0);
    CloseHandle(file);
}
