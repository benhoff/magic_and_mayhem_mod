/* Read-only witness for LOCATION commands on the pinned No-CD build. */
#include "../shadow/win32_min.h"

enum { record_bytes = 0x47c, actor_bytes = 0xe4b, max_rows = 512 };
enum { goal = 1, candidate, installed, completed };
static HANDLE output;
static u32 count;

typedef struct {
    u32 phase, tick, event, actor, owner, species;
    u32 enabled, trigger, state, repeats, start_delay, post_delay, secondary_delay;
    u32 remaining_start, remaining_post, remaining_secondary, counter;
    u32 score, requires_idle, mark_actor, deferred, notify;
    u32 x, y, z, actor_x, actor_y, actor_z, speed, path_cost, duration;
    u32 width, height;
    char actor_name[32], location[32];
} Observation;

static u32 word(const void *p) {
    const u8 *b = p;
    return (u32)b[0] | ((u32)b[1] << 8) | ((u32)b[2] << 16) | ((u32)b[3] << 24);
}

static void put(void *p, u32 value) {
    u8 *b = p;
    for (unsigned i = 0; i != 4; ++i)
        b[i] = (u8)(value >> (8 * i));
}

static const u8 *event_at(u32 index) {
    u32 table = word((void *)0x6f3a70);
    if (!table || index >= word((void *)0x6f3a74) || index >= 4096)
        return 0;
    return (const u8 *)(table + index * record_bytes);
}

static u32 event_index(const u8 *record) {
    u32 offset = (u32)record - word((void *)0x6f3a70);
    return offset % record_bytes ? ~0u : offset / record_bytes;
}

static void sample(u32 phase, const u8 *record, const u8 *actor,
                   u32 x, u32 y, u32 z, u32 cost, u32 duration) {
    if (!output || count == max_rows || !record || word(record + 0x2f8) != 2)
        return;

    Observation row;
    row.phase = phase;
    row.tick = word((void *)0x6c4830);
    row.event = event_index(record);
    if (event_at(row.event) != record)
        return;
    row.actor = row.owner = row.species = ~0u;
    row.actor_x = row.actor_y = row.actor_z = row.speed = 0;
    if (actor) {
        u32 pool = word((void *)0x6def58);
        u32 offset = (u32)actor - pool;
        if (!pool || offset % actor_bytes || offset / actor_bytes >= word((void *)0x6def5c))
            return;
        row.actor = offset / actor_bytes;
        row.owner = word(actor + 0x174);
        row.species = word(actor + 0xa8);
        row.actor_x = word(actor + 8);
        row.actor_y = word(actor + 12);
        row.actor_z = word(actor + 16);
        row.speed = row.species < 28 ? word((void *)(0x6a6509 + row.species * 0x5c9)) : 0;
    }
    row.enabled = word(record);
    row.trigger = word(record + 4);
    row.state = word(record + 8);
    row.repeats = word(record + 0x0c);
    row.remaining_start = word(record + 0x10);
    row.start_delay = word(record + 0x14);
    row.remaining_post = word(record + 0x18);
    row.post_delay = word(record + 0x1c);
    row.counter = word(record + 0x24);
    row.remaining_secondary = word(record + 0x30);
    row.secondary_delay = word(record + 0x34);
    row.score = word(record + 0x2f4);
    row.requires_idle = word(record + 0x2ec);
    row.mark_actor = word(record + 0x344);
    row.deferred = word(record + 0x354) != ~0u;
    row.notify = word(record + 0x27c);
    row.x = x;
    row.y = y;
    row.z = z;
    row.path_cost = cost;
    row.duration = duration;
    row.width = word((void *)0x6c5494);
    row.height = word((void *)0x6c5498);
    for (unsigned i = 0; i < sizeof(row.actor_name); ++i) {
        row.actor_name[i] = (char)record[0x2cc + i];
        row.location[i] = (char)record[0x31c + i];
    }

    u32 written = 0;
    if (!WriteFile(output, &row, sizeof(row), &written, 0) || written != sizeof(row)) {
        CloseHandle(output);
        output = 0;
    } else {
        ++count;
    }
}

static void observe_goal(const u8 *task, const u8 *frame)
    __asm__("observe_goal") __attribute__((used));
static void observe_goal(const u8 *task, const u8 *frame) {
    u32 error = GetLastError();
    sample(goal, event_at(word(task + 0x197)), (const u8 *)word(task + 0x14a),
           word(frame + 0x14), word(frame + 0x10), word(frame + 0x1c), 0, 0);
    SetLastError(error);
}

static void observe_candidate(const u8 *task) __asm__("observe_candidate") __attribute__((used));
static void observe_candidate(const u8 *task) {
    u32 error = GetLastError();
    const u8 *path = (const u8 *)word(task + 0x135);
    sample(candidate, (const u8 *)word(task + 0x16a), (const u8 *)word(task + 0x162),
           word(task + 0x152), word(task + 0x156), word(task + 0x15a),
           path ? word(path + 0x18) : 0, word(task + 0x15e));
    SetLastError(error);
}

static void observe_installed(const u8 *task) __asm__("observe_installed") __attribute__((used));
static void observe_installed(const u8 *task) {
    u32 error = GetLastError();
    sample(installed, (const u8 *)word(task + 0x186), (const u8 *)word(task + 0x17e),
           word(task + 0x16e), word(task + 0x172), word(task + 0x176), 0, word(task + 0x17a));
    SetLastError(error);
}

static const u32 goal_resume __asm__("goal_resume") __attribute__((used)) = 0x440d11;
static const u32 candidate_resume __asm__("candidate_resume") __attribute__((used)) = 0x44152a;
static const u32 installed_resume __asm__("installed_resume") __attribute__((used)) = 0x4416d5;
static const u32 completion_resume __asm__("completion_resume") __attribute__((used)) = 0x564d66;

static void __attribute__((naked)) goal_hook(void) {
    __asm__ volatile(
        "pushfl\n pushal\n leal 36(%esp), %eax\n pushl %eax\n pushl %ebp\n"
        "call observe_goal\n addl $8, %esp\n popal\n popfl\n"
        "movl 0x14a(%ebp), %eax\n jmp *goal_resume");
}

static void __attribute__((naked)) candidate_hook(void) {
    __asm__ volatile(
        "pushfl\n pushal\n pushl %ebp\n call observe_candidate\n addl $4, %esp\n"
        "popal\n popfl\n movb $1, %al\n popl %edi\n popl %esi\n popl %ebp\n"
        "jmp *candidate_resume");
}

static void __attribute__((naked)) installed_hook(void) {
    __asm__ volatile(
        "pushfl\n pushal\n pushl %esi\n call observe_installed\n addl $4, %esp\n"
        "popal\n popfl\n movl 0x186(%esi), %edx\n jmp *installed_resume");
}

typedef u32 (__attribute__((thiscall)) *Complete)(void *, const u8 *);
static u32 __attribute__((thiscall, naked)) complete_original(void *book __attribute__((unused)),
                           const u8 *record __attribute__((unused))) {
    __asm__ volatile("movl 4(%esp), %eax\n pushl %ebx\n pushl %esi\n jmp *completion_resume");
}

static u32 __attribute__((thiscall)) complete_hook(void *book, const u8 *record) {
    u32 result = ((Complete)complete_original)(book, record);
    u32 error = GetLastError();
    sample(completed, record, 0, 0, 0, 0, 0, 0);
    SetLastError(error);
    return result;
}

typedef struct {
    u32 address, size;
    u8 bytes[8];
    void (*entry)(void);
} Hook;

static const Hook hooks[] = {
    {0x440d0b, 6, {0x8b, 0x85, 0x4a, 0x01, 0x00, 0x00}, goal_hook},
    {0x441525, 5, {0xb0, 0x01, 0x5f, 0x5e, 0x5d}, candidate_hook},
    {0x4416cf, 6, {0x8b, 0x96, 0x86, 0x01, 0x00, 0x00}, installed_hook},
    {0x564d60, 6, {0x8b, 0x44, 0x24, 0x04, 0x53, 0x56}, (void (*)(void))complete_hook},
};

int WIN DllMain(void *dll, u32 reason, void *reserved) {
    (void)dll;
    (void)reserved;
    if (reason == 0 && output)
        CloseHandle(output);
    if (reason != 1)
        return 1;
    char path[1024];
    u32 length = GetEnvironmentVariableA("MNM_KIND5_TRACE", path, sizeof(path));
    if (!length)
        return 1;
    if (length >= sizeof(path) || (u32)GetModuleHandleA(0) != 0x400000)
        return 0;
    for (unsigned i = 0; i < sizeof(hooks) / sizeof(hooks[0]); ++i) {
        const Hook *site = &hooks[i];
        const u8 *p = (const u8 *)site->address;
        for (unsigned j = 0; j < site->size; ++j)
            if (p[j] != site->bytes[j])
                return 0;
    }

    output = CreateFileA(path, 0x40000000, 1, 0, 1, 0x80, 0);
    if (output == (HANDLE)-1)
        return 0;
    const u32 header[] = {0x4b4d4e4d, 0x31304335, 1, sizeof(Observation)};
    u32 written = 0;
    if (!WriteFile(output, header, sizeof(header), &written, 0) || written != sizeof(header))
        return 0;

    for (unsigned i = 0; i < sizeof(hooks) / sizeof(hooks[0]); ++i) {
        const Hook *site = &hooks[i];
        u8 *p = (u8 *)site->address;
        u32 protection, ignored;
        if (!VirtualProtect(p, site->size, 0x40, &protection))
            return 0;
        p[0] = 0xe9;
        put(p + 1, (u32)site->entry - site->address - 5);
        for (unsigned j = 5; j < site->size; ++j)
            p[j] = 0x90;
        if (!FlushInstructionCache(GetCurrentProcess(), p, site->size) ||
            !VirtualProtect(p, site->size, protection, &ignored))
            return 0;
    }
    return 1;
}

int Kind5ObserveAnchor;
