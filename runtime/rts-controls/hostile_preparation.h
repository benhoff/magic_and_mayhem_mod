/* Kind 6 prepare slot in the pinned No-CD vtable. */
#define HOSTILE_PREPARATION_SLOT 0x5c596c
#define HOSTILE_PREPARATION_ORIGINAL 0x431be0
static const u8 hostile_preparation_slot_bytes[] = {0xe0, 0x1b, 0x43, 0};

enum {
    PREPARATION_KIND = 4,
    PREPARATION_DEADLINE = 0x16,
    PREPARATION_OWNER = 0x27,
    PREPARATION_ELIGIBLE = 0x149,
    PREPARATION_GROUPS = 0x14a,
    PREPARATION_CURSOR = 0x14e,
    PREPARATION_WIZARD = 0x152,
    PREPARATION_FRESH = 0x18b,
};

typedef void (THIS *HostilePrepare)(u8*, u8*, u8*, u32);
typedef u32 (THIS *PreparationPercentage)(u8*, u32, u32);
typedef u32 (THIS *PreparationQuery)(u8*);
typedef u8* (THIS *PreparationOwnerActor)(void*, u32);
typedef u8* (THIS *PreparationBuildGroups)(u8*, void*, u32, u32);

static int hostile_preparation_run(u8* task, u8* source, u8* memories, u32 tick) {
    task[PREPARATION_ELIGIBLE] = 0;
    const u32 owner = get(task + PREPARATION_OWNER);
    if (!((PreparationPercentage)0x40eed0)(task, 6, owner) ||
        get(source) || get(source + 0x39) ||
        !(((PreparationQuery)0x40aa40)(source) & 255))
        return 0;
    if (!(((PreparationQuery)0x40aa90)(source) & 255) &&
        !(((PreparationQuery)0x40aae0)(source) & 255))
        return 0;

    u8* actor = ((PreparationOwnerActor)0x466870)((void*)0x643a80, owner);
    if (!actor || ((PreparationQuery)0x52a3a0)(actor))
        return 0;

    u8* groups = ((PreparationBuildGroups)0x413330)(task, memories + owner * 48, tick, 1);
    put(task + PREPARATION_GROUPS, (u32)groups);
    if ((int)((PreparationQuery)0x4078a0)(groups) <= 0)
        return 0;

    task[PREPARATION_ELIGIBLE] = 1;
    put(task + PREPARATION_CURSOR, ((PreparationQuery)0x407920)(groups));
    task[PREPARATION_WIZARD] = (u8)((PreparationQuery)0x40ab60)(source);
    task[PREPARATION_FRESH] = 1;
    /* Like 40eff0 for kind 6, count via the original iterator. It updates
     * traversal slots even when all actors have already been visited. */
    put(task + PREPARATION_DEADLINE, tick + 20 + 2 * ((PreparationQuery)0x4078f0)(source));
    return 1;
}

static int hostile_preparation_admitted(const u8* task, const u8* source) {
    if (!world() || get((void*)0x6e1f64) || get(task + PREPARATION_KIND) != 6 ||
        get(task + 8) != (u32)source || get(source + 0x29) != get(source + 0x2d))
        return 0;
    const u32 pool = get((void*)0x6def58);
    const u32 count = get((void*)0x6df180);
    const u32 address = get(source + 0x35);
    if (!pool || count > 256 || address < pool ||
        (address - pool) % 0xe4b || (address - pool) / 0xe4b >= count)
        return 0;
    const u8* actor = (const u8*)address;
    const u32 owner = get(actor + 0x174);
    const u32 player = get((void*)0x644520);
    return get(actor + 4) && (int)get(actor + 0xe4) > 0 &&
           owner < 8 && player < 8 && owner == get(task + PREPARATION_OWNER) &&
           owner != player && !((const u8*)(0x643a80 + player * 340 + 0x18))[owner];
}

static int hostile_preparation_enabled;
static u32 hostile_preparation_prepared, hostile_preparation_rejected, hostile_preparation_forwarded;
static char hostile_preparation_result_path[2048];

static void THIS hostile_preparation_entry(u8* task, u8* source, u8* memories, u32 tick) {
    const u32 error = GetLastError();
    const int admitted = hostile_preparation_admitted(task, source);
    SetLastError(error);
    if (!admitted) {
        ++hostile_preparation_forwarded;
        ((HostilePrepare)HOSTILE_PREPARATION_ORIGINAL)(task, source, memories, tick);
        return;
    }
    if (hostile_preparation_run(task, source, memories, tick))
        ++hostile_preparation_prepared;
    else
        ++hostile_preparation_rejected;
}

static void hostile_preparation_configure(void) {
    char active[2];
    hostile_preparation_enabled = 0;
    hostile_preparation_result_path[0] = 0;
    if (selection_only ||
        GetEnvironmentVariableA("MNM_HOSTILE_PREPARATION_ACTIVE", active, 2) != 1 ||
        active[0] != '1' ||
        !same(HOSTILE_PREPARATION_SLOT, hostile_preparation_slot_bytes,
              sizeof(hostile_preparation_slot_bytes)))
        return;
    const u32 length = GetEnvironmentVariableA("MNM_HOSTILE_PREPARATION_RESULT",
            hostile_preparation_result_path, sizeof(hostile_preparation_result_path));
    if (length >= sizeof(hostile_preparation_result_path))
        hostile_preparation_result_path[0] = 0;
    hostile_preparation_enabled = 1;
}

static void hostile_preparation_close(void) {
    if (!hostile_preparation_enabled || !hostile_preparation_result_path[0])
        return;
    HANDLE file = CreateFileA(hostile_preparation_result_path, 0x40000000, 0, 0, 1, 0x80, 0);
    if (file == (HANDLE)-1)
        return;
    const u32 result[] = {
        0x414d4e4d, 0x31305054, /* MNMATP01 */
        hostile_preparation_prepared, hostile_preparation_rejected, hostile_preparation_forwarded,
    };
    u32 written;
    WriteFile(file, result, sizeof(result), &written, 0);
    CloseHandle(file);
}
