/* Packed owner brain and source tree in the pinned No-CD image. */
#define SOURCE_ADMISSION_SITE 0x416fe0
#define SOURCE_MAINTENANCE_SITE 0x417580
static const u8 source_admission_bytes[] = {0x83, 0xec, 0x64, 0x53, 0x55};
static const u8 source_maintenance_bytes[] = {0x81, 0xec, 0x7c, 2, 0, 0};
static const u32 source_admission_resume __asm__("mnm_source_admission_resume")
    __attribute__((used)) = SOURCE_ADMISSION_SITE + sizeof(source_admission_bytes);
static const u32 source_maintenance_resume __asm__("mnm_source_maintenance_resume")
    __attribute__((used)) = SOURCE_MAINTENANCE_SITE + sizeof(source_maintenance_bytes);

enum {
    SOURCE_MODE = 0x5d854c, SOURCE_RECIPIENT = 5, SOURCE_PARENT = 0x39,
    SOURCE_ACTOR_DEFINITION = 0xac, SOURCE_ACTOR_BUSY = 0x7c, SOURCE_ACTOR_FAMILY = 0x678,
    SOURCE_LIST = 0x1a, SOURCE_GENERAL = 0x2a, SOURCE_WIZARD = 0x5a, SOURCE_OTHER = 0x8a,
    SOURCE_CURRENT = 0x11daf, SOURCE_ROOTS_PENDING = 0x11db3,
    SOURCE_RECHECK = 0x11de5, SOURCE_OTHER_RECHECK = 0x11e05, SOURCE_OTHER_CURRENT = 0x11fc8,
    SOURCE_VECTOR_BEGIN = 4, SOURCE_VECTOR_END = 8,
    SOURCE_DEQUE_FIRST = 4, SOURCE_DEQUE_FIRST_SLOT = 0xc, SOURCE_DEQUE_COUNT = 0x2c,
};

typedef void (THIS *SourceOperation)(u8*);
typedef int (THIS *SourceWizard)(const void*);
typedef void (THIS *SourceDequeStep)(u32*);
typedef void (__attribute__((fastcall)) *SourceDequeRemove)(u8*, const u8*);
typedef void (__attribute__((fastcall)) *SourceVectorRemove)(u8*, const u8*);
typedef void (THIS *SourceSetRoot)(u8*, u32, const u8*);
typedef void* (THIS *SourceDestroy)(u8*, u32);

enum { SOURCE_ADMIT_CALLS, SOURCE_ADMIT_FORWARDED, SOURCE_PUT_GENERAL, SOURCE_PUT_WIZARD,
       SOURCE_PUT_OTHER, SOURCE_ADMIT_COUNTS };
enum { SOURCE_MAINT_CALLS, SOURCE_MAINT_FORWARDED, SOURCE_MAINT_KEPT, SOURCE_MAINT_REMOVED,
       SOURCE_MAINT_COUNTS };

static int source_admission_enabled, source_maintenance_enabled;
static char source_admission_result[2048], source_maintenance_result[2048];
static u32 source_admission_counts[SOURCE_ADMIT_COUNTS];
static u32 source_maintenance_counts[SOURCE_MAINT_COUNTS];

static int source_queue_push_once(u8* queue, const u8* source) {
    const u32 count = get(queue + SOURCE_DEQUE_COUNT);
    u32 iterator[4];
    copy(iterator, queue + SOURCE_DEQUE_FIRST, sizeof(iterator));
    for (u32 i = 0; i < count; ++i) {
        if (get((const void*)iterator[2]) == (u32)source)
            return 0;
        if (i + 1 < count)
            ((SourceDequeStep)0x430140)(iterator);
    }
    if (!count || get(queue + SOURCE_DEQUE_FIRST_SLOT) == get(queue + SOURCE_DEQUE_FIRST))
        ((SourceOperation)0x42afd0)(queue);
    const u32 slot = get(queue + SOURCE_DEQUE_FIRST_SLOT) - 4;
    put(queue + SOURCE_DEQUE_FIRST_SLOT, slot);
    if (slot)
        put((void*)slot, (u32)source);
    put(queue + SOURCE_DEQUE_COUNT, count + 1);
    return 1;
}

static void source_admit(u8* brain, u8* source) {
    if (!get(source + SOURCE_RECIPIENT))
        source_admission_counts[SOURCE_PUT_GENERAL] += source_queue_push_once(brain + SOURCE_GENERAL, source);
    const u32 cursor = ((TaskSourceBegin)0x407920)(source);
    const TaskSourceRead next = (TaskSourceRead)0x4079f0;
    for (const u8* actor = (const u8*)next(source, cursor); actor;
         actor = (const u8*)next(source, cursor)) {
        if (((SourceWizard)0x411e50)((const void*)get(actor + SOURCE_ACTOR_DEFINITION)) &&
            !get(actor + SOURCE_ACTOR_BUSY)) {
            while (next(source, cursor)) {}
            source_admission_counts[SOURCE_PUT_WIZARD] += source_queue_push_once(brain + SOURCE_WIZARD, source);
            return;
        }
    }
    source_admission_counts[SOURCE_PUT_OTHER] += source_queue_push_once(brain + SOURCE_OTHER, source);
}

static void THIS __attribute__((naked)) source_admission_original(u8* brain, u8* source) {
    __asm__ volatile("subl $0x64, %esp\n pushl %ebx\n pushl %ebp\n jmp *mnm_source_admission_resume");
}

static void THIS source_admission_entry(u8* brain, u8* source) {
    const u32 error = GetLastError();
    const int admitted = world() && get(brain) <= 1;
    SetLastError(error);
    if (!admitted) {
        ++source_admission_counts[SOURCE_ADMIT_FORWARDED];
        source_admission_original(brain, source);
        return;
    }
    ++source_admission_counts[SOURCE_ADMIT_CALLS];
    source_admit(brain, source);
}

static int source_maintenance_keep(const u8* brain, u8* source) {
    for (const u8* ancestor = source; ancestor; ancestor = (const u8*)get(ancestor + SOURCE_PARENT))
        if (get(ancestor + SOURCE_RECIPIENT))
            return 1;

    const u32 mode = get((const void*)SOURCE_MODE);
    put((void*)SOURCE_MODE, 1);
    const u32 cursor = ((TaskSourceBegin)0x407920)(source);
    const TaskSourceRead next = (TaskSourceRead)0x4079f0;
    const int populated = next(source, cursor) != 0;
    /* This drain starts with a second read even when the first was empty. */
    while (next(source, cursor)) {}
    put((void*)SOURCE_MODE, mode);
    if (populated)
        return 1;

    const u32 current = get(brain + SOURCE_CURRENT), other = get(brain + SOURCE_OTHER_CURRENT);
    for (const u8* ancestor = source; ancestor; ancestor = (const u8*)get(ancestor + SOURCE_PARENT))
        if ((u32)ancestor == current || (u32)ancestor == other)
            return 1;
    return 0;
}

static void source_maintenance_unlink(u8* brain, u8* source) {
    const SourceDequeRemove erase_deque = (SourceDequeRemove)0x42f480;
    erase_deque(brain + SOURCE_GENERAL, source);
    erase_deque(brain + SOURCE_WIZARD, source);
    erase_deque(brain + SOURCE_OTHER, source);
    const SourceVectorRemove erase_vector = (SourceVectorRemove)0x42fa50;
    erase_vector(brain + SOURCE_ROOTS_PENDING, source);
    erase_vector(brain + SOURCE_RECHECK, source);
    erase_vector(brain + SOURCE_OTHER_RECHECK, source);

    const u32 cursor = ((TaskSourceBegin)0x407920)(source);
    const TaskSourceRead next = (TaskSourceRead)0x4079f0;
    for (u8* actor = (u8*)next(source, cursor); actor; actor = (u8*)next(source, cursor)) {
        const u32 family = get(brain);
        if (get(actor + SOURCE_ACTOR_FAMILY + 4 * family) == (u32)source)
            ((SourceSetRoot)0x514810)(actor, family, 0);
    }
    ((SourceDestroy)0x417e60)(source, 1);
}

static void source_maintain(u8* brain) {
    const u32 mode = get((const void*)SOURCE_MODE);
    put((void*)SOURCE_MODE, 0);
    u8* list = brain + SOURCE_LIST;
    for (u32 slot = get(list + SOURCE_VECTOR_BEGIN); slot != get(list + SOURCE_VECTOR_END);) {
        u8* source = (u8*)get((const void*)slot);
        if (source_maintenance_keep(brain, source)) {
            ++source_maintenance_counts[SOURCE_MAINT_KEPT];
            slot += 4;
            continue;
        }
        const u32 tail = get(list + SOURCE_VECTOR_END) - 4;
        put((void*)slot, get((const void*)tail));
        put((void*)tail, (u32)source);
        put(list + SOURCE_VECTOR_END, tail);
        source_maintenance_unlink(brain, source);
        ++source_maintenance_counts[SOURCE_MAINT_REMOVED];
    }
    put((void*)SOURCE_MODE, mode);
}

static void THIS __attribute__((naked)) source_maintenance_original(u8* brain) {
    __asm__ volatile("subl $0x27c, %esp\n jmp *mnm_source_maintenance_resume");
}

static void THIS source_maintenance_entry(u8* brain) {
    const u32 error = GetLastError();
    const int admitted = world() && get(brain) <= 1;
    SetLastError(error);
    if (!admitted) {
        ++source_maintenance_counts[SOURCE_MAINT_FORWARDED];
        source_maintenance_original(brain);
        return;
    }
    ++source_maintenance_counts[SOURCE_MAINT_CALLS];
    source_maintain(brain);
}

static int source_queue_configure_site(const char* activate, const char* result, char* path,
                                       u32 capacity, u32 address, const u8* bytes, u32 size) {
    char value[2];
    if (selection_only || GetEnvironmentVariableA(activate, value, sizeof(value)) != 1 ||
        value[0] != '1' || !same(address, bytes, size))
        return 0;
    if (GetEnvironmentVariableA(result, path, capacity) >= capacity)
        path[0] = 0;
    return 1;
}

static void source_queue_configure(void) {
    source_admission_enabled = source_queue_configure_site(
        "MNM_SOURCE_QUEUE_ADMISSION_ACTIVE", "MNM_SOURCE_QUEUE_ADMISSION_RESULT", source_admission_result,
        sizeof(source_admission_result), SOURCE_ADMISSION_SITE, source_admission_bytes, sizeof(source_admission_bytes));
    source_maintenance_enabled = source_queue_configure_site(
        "MNM_SOURCE_MAINTENANCE_ACTIVE", "MNM_SOURCE_MAINTENANCE_RESULT", source_maintenance_result,
        sizeof(source_maintenance_result), SOURCE_MAINTENANCE_SITE, source_maintenance_bytes,
        sizeof(source_maintenance_bytes));
}

static void source_queue_write(const char* path, const char* magic, const u32* counts, u32 count) {
    if (!path[0])
        return;
    HANDLE file = CreateFileA(path, 0x40000000, 0, 0, 1, 0x80, 0);
    if (file == (HANDLE)-1)
        return;
    u32 written;
    WriteFile(file, magic, 8, &written, 0);
    WriteFile(file, counts, 4 * count, &written, 0);
    CloseHandle(file);
}

static void source_queue_close(void) {
    if (source_admission_enabled)
        source_queue_write(source_admission_result, "MNMSQA01", source_admission_counts, SOURCE_ADMIT_COUNTS);
    if (source_maintenance_enabled)
        source_queue_write(source_maintenance_result, "MNMSQM01", source_maintenance_counts, SOURCE_MAINT_COUNTS);
}
