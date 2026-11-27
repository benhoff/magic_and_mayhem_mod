/* The kind 6 winner-save virtual method in the pinned No-CD vtable. */
#define HOSTILE_WINNER_SLOT 0x5c5978
#define HOSTILE_WINNER_ORIGINAL 0x4261b0
static const u8 hostile_winner_slot_bytes[] = {0xb0, 0x61, 0x42, 0};

enum {
    WINNER_ROOT = 0x153, WINNER_RISK = 0x157, WINNER_DURATION = 0x15b,
    WINNER_SAVED_ROOT = 0x16f, WINNER_SAVED_RISK = 0x173, WINNER_SAVED_DURATION = 0x177,
    WINNER_SAVED_FEATURES = 0x17b, WINNER_TASK_BYTES = 0x1b4,
    WINNER_VECTOR_BYTES = HOSTILE_FEATURE_COUNT * 4,
};

typedef void* (*WinnerAllocate)(u32);
typedef void (*WinnerRelease)(void*);

static int hostile_winner_enabled;
static u32 hostile_winner_allocated, hostile_winner_reused;
static u32 hostile_winner_forwarded, hostile_winner_allocation_failures;
static char hostile_winner_result_path[2048];

static int hostile_winner_overlap(u32 begin, u32 end, u32 other_begin, u32 other_end) {
    return begin < other_end && other_begin < end;
}

static int hostile_winner_admitted(const u8* task) {
    if (!crowd_writable((u32)task, WINNER_TASK_BYTES) || get(task) != HOSTILE_PREPARATION_SLOT)
        return 0;
    const u8* source = (const u8*)get(task + HOSTILE_SOURCE);
    if (!readable(source, 0x8d) || !hostile_preparation_admitted(task, source))
        return 0;

    const u8* from = task + HOSTILE_FEATURES;
    const u8* to = task + WINNER_SAVED_FEATURES;
    if (!hostile_candidate_vector_valid(from) || !hostile_candidate_vector_valid(to))
        return 0;
    const u32 input = get(from + 4), input_end = get(from + 8), input_capacity = get(from + 12);
    const u32 saved = get(to + 4), saved_capacity = get(to + 12);
    const u32 task_begin = (u32)task, task_end = task_begin + WINNER_TASK_BYTES;
    if (input_end - input != WINNER_VECTOR_BYTES || !readable((void*)input, WINNER_VECTOR_BYTES) ||
        hostile_winner_overlap(input, input_capacity, task_begin, task_end))
        return 0;

    return !saved ||
           (saved_capacity > saved && crowd_writable(saved, saved_capacity - saved) &&
            !hostile_winner_overlap(saved, saved_capacity, input, input_capacity) &&
            !hostile_winner_overlap(saved, saved_capacity, task_begin, task_end));
}

static void THIS hostile_winner_entry(u8* task) {
    const u32 error = GetLastError();
    const int admitted = hostile_winner_admitted(task);
    SetLastError(error);
    if (!admitted) {
        ++hostile_winner_forwarded;
        ((TaskSave)HOSTILE_WINNER_ORIGINAL)(task);
        return;
    }

    put(task + WINNER_SAVED_ROOT, get(task + WINNER_ROOT));
    put(task + WINNER_SAVED_RISK, get(task + WINNER_RISK));
    put(task + WINNER_SAVED_DURATION, get(task + WINNER_DURATION));

    const void* input = (const void*)get(task + HOSTILE_FEATURES + 4);
    u8* saved = task + WINNER_SAVED_FEATURES;
    u32 begin = get(saved + 4);
    const int grow = get(saved + 12) - begin < WINNER_VECTOR_BYTES;
    if (grow) {
        ((WinnerRelease)0x597870)((void*)begin);
        begin = (u32)((WinnerAllocate)0x597850)(WINNER_VECTOR_BYTES);
        put(saved + 4, begin);
        if (!begin) {
            /* The old allocation has already been released. Leave an empty
             * vector if the game heap reports failure. */
            put(saved + 8, 0);
            put(saved + 12, 0);
            ++hostile_winner_allocation_failures;
            return;
        }
    }
    copy((void*)begin, input, WINNER_VECTOR_BYTES);
    const u32 end = begin + WINNER_VECTOR_BYTES;
    put(saved + 8, end);
    if (grow) {
        put(saved + 12, end);
        ++hostile_winner_allocated;
    } else {
        ++hostile_winner_reused;
    }
}

static void hostile_winner_configure(void) {
    char active[2];
    hostile_winner_enabled = 0;
    hostile_winner_result_path[0] = 0;
    if (selection_only ||
        GetEnvironmentVariableA("MNM_HOSTILE_WINNER_SAVE_ACTIVE", active, 2) != 1 ||
        active[0] != '1' ||
        !same(HOSTILE_WINNER_SLOT, hostile_winner_slot_bytes, sizeof(hostile_winner_slot_bytes)))
        return;
    const u32 length = GetEnvironmentVariableA("MNM_HOSTILE_WINNER_SAVE_RESULT",
            hostile_winner_result_path, sizeof(hostile_winner_result_path));
    if (length >= sizeof(hostile_winner_result_path))
        hostile_winner_result_path[0] = 0;
    hostile_winner_enabled = 1;
}

static void hostile_winner_close(void) {
    if (!hostile_winner_enabled || !hostile_winner_result_path[0])
        return;
    HANDLE file = CreateFileA(hostile_winner_result_path, 0x40000000, 0, 0, 1, 0x80, 0);
    if (file == (HANDLE)-1)
        return;
    const u32 result[] = {0x414d4e4d, 0x31305754, /* MNMATW01 */
        hostile_winner_allocated, hostile_winner_reused, hostile_winner_forwarded,
        hostile_winner_allocation_failures};
    u32 written;
    WriteFile(file, result, sizeof(result), &written, 0);
    CloseHandle(file);
}
