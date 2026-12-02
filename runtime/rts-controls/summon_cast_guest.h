/* Host-owned kind 15 submission after the original placement services. */
#include "../../protocols/include/mnm/summon_cast_v1.h"

#define SUMMON_CAST_SITE 0x442e4f
enum {
    SUMMON_SAVED_SPECIES = 0x25d, SUMMON_SAVED_WAIT = 0x261, SUMMON_ISSUED = 0x279,
    SUMMON_CAST_Z = 0x20, SUMMON_CAST_DESCRIPTOR = 0x2c,
    SUMMON_CAST_POINT = 0x10, SUMMON_CAST_CASTER = 0x1c,
    SUMMON_CAST_TARGET = 0x20, SUMMON_CAST_COUNT = 0x24,
};

static const u8 summon_cast_bytes[] = {0x8b,0x54,0x24,0x20,0x8b,0x86,0x5d,0x02,0,0};
static const u8 summon_cast_tail[] = {
    0x8d,0x4c,0x24,0x2c,0x89,0x6c,0x24,0x3c,0x89,0x5c,0x24,0x40,
    0x89,0x54,0x24,0x44,0xc7,0x44,0x24,0x4c,0xff,0xff,0xff,0xff,
    0x89,0x44,0x24,0x2c,0xe8,0x66,0x98,0x13,0,0xc6,0x86,0x79,0x02,0,0,0x01,
};
static const u32 summon_cast_resume __asm__("mnm_summon_cast_resume")
    __attribute__((used)) = SUMMON_CAST_SITE + sizeof(summon_cast_bytes);
static const u32 summon_cast_commit __asm__("mnm_summon_cast_commit")
    __attribute__((used)) = 0x442e7a;

typedef struct {
    const u8* task;
    u32 pool, tick, ticket;
} SummonCastTicket;

static SummonCastTicket summon_cast_tickets[MNM_SUMMON_CAST_LIMIT];
static MnmSummonCastV1* summon_cast_wire;
static HANDLE summon_cast_wake;
static u32 summon_cast_deadline, summon_cast_thread, summon_cast_last;
static int summon_cast_disabled;

static void summon_cast_close(void) {
    if (summon_cast_wire)
        UnmapViewOfFile(summon_cast_wire);
    if (summon_cast_wake)
        CloseHandle(summon_cast_wake);
    summon_cast_wire = 0;
    summon_cast_wake = 0;
}

static int summon_cast_open(void) {
    char path[2048];
    const u32 length = GetEnvironmentVariableA(MNM_SUMMON_CAST_CHANNEL, path, sizeof(path));
    const char suffix[] = ".wake";
    u32 frequency[2];
    if (!length || length > sizeof(path) - sizeof(suffix) ||
        !QueryPerformanceFrequency(frequency) || frequency[1] || frequency[0] < 1000)
        return 0;
    HANDLE file = CreateFileA(path, 0xc0000000u, 3, 0, 3, 0x80, 0);
    if (file == (HANDLE)-1)
        return 0;
    HANDLE mapping = CreateFileMappingA(file, 0, 4, 0, 0, 0);
    CloseHandle(file);
    MnmSummonCastV1* wire = mapping ? MapViewOfFile(mapping, 2, 0, 0, sizeof(*wire)) : 0;
    if (mapping)
        CloseHandle(mapping);
    if (!wire)
        return 0;
    if (wire->magic != MNM_SUMMON_CAST_MAGIC || wire->version != MNM_SUMMON_CAST_VERSION ||
        wire->bytes != sizeof(*wire) || __atomic_load_n(&wire->ready, __ATOMIC_ACQUIRE) != 1 ||
        wire->request || wire->reply) {
        UnmapViewOfFile(wire);
        return 0;
    }
    copy(path + length, suffix, sizeof(suffix));
    HANDLE wake = CreateFileA(path, 0x40000000u, 3, 0, 3, 0x80, 0);
    if (wake == (HANDLE)-1) {
        UnmapViewOfFile(wire);
        return 0;
    }
    summon_cast_wire = wire;
    summon_cast_wake = wake;
    summon_cast_deadline = frequency[0] / 125;
    return 1;
}

static int summon_cast_owner(void) {
    if (!summon_cast_wire || summon_cast_disabled)
        return 0;
    const u32 thread = GetCurrentThreadId();
    __sync_bool_compare_and_swap(&summon_cast_thread, 0, thread);
    return __atomic_load_n(&summon_cast_thread, __ATOMIC_RELAXED) == thread;
}

static SummonCastTicket* summon_cast_find(const u8* task) {
    for (u32 i = 0; i < MNM_SUMMON_CAST_LIMIT; ++i)
        if (summon_cast_tickets[i].task == task)
            return &summon_cast_tickets[i];
    return 0;
}

static void summon_cast_invalidate(const u8* task) {
    SummonCastTicket* live = summon_cast_owner() ? summon_cast_find(task) : 0;
    if (live)
        live->task = 0;
}

static int summon_cast_identity(const u8* task, MnmSummonCastWinnerV1* out) {
    if ((!world() && !summon_quick_world()) || get((const void*)0x6e1f64) ||
        get((const void*)0x6e1f0c) > 1 || !readable(task, SUMMON_ISSUED + 1) ||
        task[SUMMON_ISSUED] || get(task + HOSTILE_KIND) != 15)
        return 0;
    const u32 species = get(task + SUMMON_SAVED_SPECIES);
    const u8* caster = (const u8*)get(task + SUMMON_CASTER);
    if ((species - 1 >= 21 && species != 23) || !readable(caster, READINESS_OWNER + 4))
        return 0;
    const u32 pool = get((const void*)READINESS_POOL), slot = get(caster);
    const u32 owner = get(caster + READINESS_OWNER);
    if (!pool || slot >= 256 || slot >= get((const void*)(READINESS_POOL + 4)) ||
        (u32)caster != pool + slot * READINESS_ACTOR_BYTES || owner >= 8 ||
        owner != get(task + HOSTILE_OWNER) || !get(caster + READINESS_HEALTH))
        return 0;
    *out = (MnmSummonCastWinnerV1){session, owner, slot, species, get(task + SUMMON_SAVED_WAIT)};
    return 1;
}

static int summon_cast_equal(const MnmSummonCastWinnerV1* left,
                             const MnmSummonCastWinnerV1* right) {
    return left->world == right->world && left->owner == right->owner &&
        left->caster == right->caster && left->species == right->species && left->wait == right->wait;
}

static u32 summon_cast_request(u32 operation, u32 ticket, const MnmSummonCastWinnerV1* winner,
                               u32 x, u32 y, u32 z) {
    MnmSummonCastV1* wire = summon_cast_wire;
    if (wire->request >= MNM_SUMMON_CAST_LIMIT)
        return 0;
    u32 begin[2], now[2], written;
    if (!QueryPerformanceCounter(begin))
        return 0;
    const u32 next = wire->request + 1;
    wire->operation = operation;
    wire->ticket = ticket;
    wire->winner = *winner;
    wire->x = x;
    wire->y = y;
    wire->z = z;
    __atomic_store_n(&wire->request, next, __ATOMIC_RELEASE);
    if (SetFilePointer(summon_cast_wake, 0, 0, 0) != 0 ||
        !WriteFile(summon_cast_wake, &next, sizeof(next), &written, 0) || written != sizeof(next)) {
        ++wire->refused;
        summon_cast_disabled = 1;
        return 0;
    }
    for (;;) {
        if (!QueryPerformanceCounter(now) || now[0] - begin[0] >= summon_cast_deadline) {
            ++wire->timed_out;
            summon_cast_disabled = 1;
            return 0;
        }
        if (__atomic_load_n(&wire->reply, __ATOMIC_ACQUIRE) == next)
            break;
        __asm__ volatile("pause");
    }
    if (wire->accepted != 1 || wire->request != next || wire->operation != operation ||
        wire->ticket != ticket || !summon_cast_equal(winner, &wire->winner) ||
        wire->x != x || wire->y != y || wire->z != z ||
        (operation == MNM_SUMMON_CAST_SUBMIT &&
         (wire->intent.caster != winner->caster || wire->intent.species != winner->species ||
          wire->intent.count != 1 || wire->intent.x != x || wire->intent.y != y || wire->intent.z != z))) {
        ++wire->refused;
        summon_cast_disabled = 1;
        return 0;
    }
    return next;
}

static void summon_cast_install(const u8* task) {
    if (!summon_cast_owner())
        return;
    summon_cast_invalidate(task);
    MnmSummonCastWinnerV1 winner;
    if (!summon_cast_identity(task, &winner))
        return;
    const u32 ticket = summon_cast_request(MNM_SUMMON_CAST_INSTALL, 0, &winner, 0, 0, 0);
    if (ticket) {
        summon_cast_tickets[ticket - 1] = (SummonCastTicket){task, get((const void*)READINESS_POOL),
            get((const void*)0x6c4830), ticket};
        ++summon_cast_wire->installed;
    }
}

static int summon_cast_step(const u8* task, u8* frame, u32 y, u32 x)
    __asm__("mnm_summon_cast_step") __attribute__((used));
static int summon_cast_step(const u8* task, u8* frame, u32 y, u32 x) {
    const u32 error = GetLastError();
    SummonCastTicket* live = summon_cast_owner() ? summon_cast_find(task) : 0;
    MnmSummonCastWinnerV1 winner;
    u8* descriptor = frame + SUMMON_CAST_DESCRIPTOR;
    u32 request = 0;
    if (live && live->pool == get((const void*)READINESS_POOL) &&
        live->tick <= get((const void*)0x6c4830) && summon_cast_identity(task, &winner) &&
        winner.caster == get(descriptor + SUMMON_CAST_CASTER)) {
        const u32 z = get(frame + SUMMON_CAST_Z);
        request = summon_cast_request(MNM_SUMMON_CAST_SUBMIT, live->ticket, &winner, x, y, z);
    }
    if (live)
        live->task = 0;
    SetLastError(error);
    if (!request)
        return 0;

    const MnmSummonCastIntentV1* cast = &summon_cast_wire->intent;
    put(descriptor, cast->species);
    put(descriptor + SUMMON_CAST_POINT, cast->x);
    put(descriptor + SUMMON_CAST_POINT + 4, cast->y);
    put(descriptor + SUMMON_CAST_POINT + 8, cast->z);
    put(descriptor + SUMMON_CAST_CASTER, cast->caster);
    put(descriptor + SUMMON_CAST_TARGET, ~0u);
    put(descriptor + SUMMON_CAST_COUNT, cast->count);
    ((void (THIS *)(u8*))0x57c6e0)(descriptor);
    ++summon_cast_wire->submitted;
    summon_cast_last = request;
    return 1;
}

static void __attribute__((naked)) summon_cast_entry(void) {
    __asm__ volatile(
        "pushfl\n pushal\n leal 36(%esp), %eax\n"
        "pushl %ebp\n pushl %ebx\n pushl %eax\n pushl %esi\n"
        "call mnm_summon_cast_step\n addl $16, %esp\n testl %eax, %eax\n jz 1f\n"
        "popal\n popfl\n jmp *mnm_summon_cast_commit\n"
        "1: popal\n popfl\n movl 0x20(%esp), %edx\n movl 0x25d(%esi), %eax\n"
        "jmp *mnm_summon_cast_resume");
}

static int summon_cast_patch(void) {
    if (!same(SUMMON_CAST_SITE, summon_cast_bytes, sizeof(summon_cast_bytes)) ||
        !same(summon_cast_resume, summon_cast_tail, sizeof(summon_cast_tail)))
        return 0;
    u32 old, restore;
    void* site = (void*)SUMMON_CAST_SITE;
    if (!VirtualProtect(site, sizeof(summon_cast_bytes), 0x40, &old))
        return 0;
    *(u8*)site = 0xe9;
    put((u8*)site + 1, (u32)&summon_cast_entry - SUMMON_CAST_SITE - 5);
    const int patched = FlushInstructionCache(GetCurrentProcess(), site, sizeof(summon_cast_bytes));
    if (!patched) {
        copy(site, summon_cast_bytes, sizeof(summon_cast_bytes));
        FlushInstructionCache(GetCurrentProcess(), site, sizeof(summon_cast_bytes));
    }
    VirtualProtect(site, sizeof(summon_cast_bytes), old, &restore);
    return patched;
}
