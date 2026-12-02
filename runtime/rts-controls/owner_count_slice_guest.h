/* One native scheduling program for the pinned No-CD primary owner. */
#include "../../protocols/include/mnm/owner_count_slice_v1.h"

#define MNM_OWNER_COUNT_SLICE_GUEST
#define OWNER_COUNT_PRIMARY 0x690600

static MnmOwnerCountSliceV1* owner_slice_wire;
static HANDLE owner_slice_file;
static u32 owner_slice_deadline;
static MnmOwnerCountProgramV1 owner_slice_program;
static MnmOwnerCountProgramV1 owner_cache_program;
static int owner_cache_active;

static void owner_slice_close(void) {
    if (owner_slice_wire)
        UnmapViewOfFile(owner_slice_wire);
    if (owner_slice_file)
        CloseHandle(owner_slice_file);
    owner_slice_wire = 0;
    owner_slice_file = 0;
}

static int owner_slice_open(void) {
    char path[2048];
    const u32 length = GetEnvironmentVariableA(MNM_OWNER_COUNT_SLICE_CHANNEL, path, sizeof(path));
    u32 frequency[2];
    if (!length || length >= sizeof(path) || !QueryPerformanceFrequency(frequency) ||
        frequency[1] || frequency[0] < 1000)
        return 0;
    HANDLE file = CreateFileA(path, 0xc0000000u, 3, 0, 3, 0x80, 0);
    if (file == (HANDLE)-1)
        return 0;
    HANDLE mapping = CreateFileMappingA(file, 0, 4, 0, 0, 0);
    if (!mapping) {
        CloseHandle(file);
        return 0;
    }
    MnmOwnerCountSliceV1* wire = MapViewOfFile(mapping, 2, 0, 0, sizeof(*wire));
    CloseHandle(mapping);
    if (!wire || wire->magic != MNM_OWNER_COUNT_SLICE_MAGIC ||
        wire->version != MNM_OWNER_COUNT_SLICE_VERSION || wire->bytes != sizeof(*wire) ||
        __atomic_load_n(&wire->ready, __ATOMIC_ACQUIRE) != 1 ||
        wire->request || wire->reply || wire->accepted || wire->committed || wire->notify) {
        if (wire)
            UnmapViewOfFile(wire);
        CloseHandle(file);
        return 0;
    }
    owner_slice_wire = wire;
    owner_slice_file = file;
    owner_slice_deadline = frequency[0] / 125; /* 8 ms for the single offer. */
    return 1;
}

static int owner_slice_validate(const MnmOwnerCountProgramV1* program, u32 total, u32 held) {
    if (program->planning != total / 2 || program->execution != total - program->planning ||
        program->restore_snapshot != (held != 0) || program->plan_mask != 7 ||
        program->retain_mask != 4 || program->refill_mask != 14 || program->visit_mask != 8 ||
        program->execute_mask != 8)
        return 0;
    for (u32 from = 0; from < MNM_OWNER_QUEUE_PHASES; ++from) {
        for (u32 mask = 0; mask < MNM_OWNER_QUEUE_MASKS; ++mask) {
            u32 expected = 0;
            for (u32 phase = MNM_OWNER_QUEUE_GENERAL; phase <= MNM_OWNER_QUEUE_ROOT; ++phase) {
                if (from <= phase && (mask & (1u << (phase - 1)))) {
                    expected = phase;
                    break;
                }
            }
            if (program->next_phase[from][mask] != expected)
                return 0;
        }
    }
    return 1;
}

static int owner_cache_open(void) {
    char path[2048];
    const u32 length = GetEnvironmentVariableA(MNM_OWNER_COUNT_CACHE_CHANNEL, path, sizeof(path));
    if (!length || length >= sizeof(path))
        return 0;
    HANDLE file = CreateFileA(path, 0x80000000u, 1, 0, 3, 0x80, 0);
    if (file == (HANDLE)-1)
        return 0;
    HANDLE mapping = CreateFileMappingA(file, 0, 2, 0, 0, 0);
    CloseHandle(file);
    if (!mapping)
        return 0;
    const MnmOwnerCountCacheV1* cache = MapViewOfFile(mapping, 4, 0, 0, sizeof(*cache));
    CloseHandle(mapping);
    if (!cache)
        return 0;
    const int header = cache->magic == MNM_OWNER_COUNT_CACHE_MAGIC &&
        cache->version == MNM_OWNER_COUNT_SLICE_VERSION && cache->bytes == sizeof(*cache);
    if (header)
        copy(&owner_cache_program, &cache->program, sizeof(owner_cache_program));
    UnmapViewOfFile(cache);
    owner_cache_active = header && owner_slice_validate(&owner_cache_program, 0, 0);
    return owner_cache_active;
}

static const MnmOwnerCountProgramV1* owner_slice_offer(u32 tick, u32 clock, u32 total, u32 held) {
    MnmOwnerCountSliceV1* wire = owner_slice_wire;
    u32 begin[2], now[2], written;
    if (!wire || wire->request || !tick || !clock || !total ||
        total > MNM_OWNER_COUNT_SLICE_LIMIT || !QueryPerformanceCounter(begin))
        return 0;
    wire->world_tick = tick;
    wire->owner_clock = clock;
    wire->total = total;
    wire->held = held;
    __atomic_store_n(&wire->request, 1, __ATOMIC_RELEASE);
    const u32 notification = 1;
    const u32 offset = __builtin_offsetof(MnmOwnerCountSliceV1, notify);
    if (SetFilePointer(owner_slice_file, offset, 0, 0) != offset ||
        !WriteFile(owner_slice_file, &notification, sizeof(notification), &written, 0) ||
        written != sizeof(notification))
        return 0;
    for (;;) {
        if (!QueryPerformanceCounter(now) || now[0] - begin[0] >= owner_slice_deadline)
            return 0;
        if (__atomic_load_n(&wire->reply, __ATOMIC_ACQUIRE) == 1)
            break;
        __asm__ volatile("pause");
    }
    if (wire->accepted != 1 || wire->request != 1 || wire->world_tick != tick ||
        wire->owner_clock != clock || wire->total != total || wire->held != held)
        return 0;
    copy(&owner_slice_program, &wire->program, sizeof(owner_slice_program));
    return owner_slice_validate(&owner_slice_program, total, held) ? &owner_slice_program : 0;
}
