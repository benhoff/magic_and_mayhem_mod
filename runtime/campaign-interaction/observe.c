/* Read-only witness for LOCATION commands on the pinned No-CD build. */
#include "../shadow/win32_min.h"

enum { record_bytes = 0x47c, actor_bytes = 0xe4b, max_rows = 512 };
enum { goal = 1, candidate, installed, completed, executing };
static HANDLE output;
static u32 count;
static char graph_path[1024], terrain_path[1024], watch_actor[32];
static int graph_recorded, terrain_recorded;
static u32 bound_event, bound_actor;
static int binding_present;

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

static int watched(const u8 *record) {
    if (!record || word(record + 0x2f8) != 2)
        return 0;
    if (!watch_actor[0])
        return 1;
    for (unsigned i = 0; i < sizeof(watch_actor); ++i) {
        if ((u8)watch_actor[i] != record[0x2cc + i])
            return 0;
        if (!watch_actor[i])
            return 1;
    }
    return 0;
}

static u32 slot(const u8 *actor) {
    u32 pool = word((void *)0x6def58);
    u32 offset = (u32)actor - pool;
    if (!pool || !actor || offset % actor_bytes || offset / actor_bytes >= word((void *)0x6def5c))
        return ~0u;
    return offset / actor_bytes;
}

static void sample(u32 phase, const u8 *record, const u8 *actor,
                   u32 x, u32 y, u32 z, u32 cost, u32 duration) {
    if (!output || count == max_rows || !watched(record))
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
        row.actor = slot(actor);
        if (row.actor == ~0u)
            return;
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

static int write_bytes(HANDLE file, const void *data, u32 size) {
    u32 written;
    return WriteFile(file, data, size, &written, 0) && written == size;
}

#include "startup_graph.h"

/* Capture the assembled grid at installation. Actor/profile pointers are
   used only here. The file carries coordinates, indices and scalar values. */
static void capture_terrain(const u8 *task, const u8 *actor) {
    if (!terrain_path[0] || terrain_recorded || bound_actor == ~0u)
        return;
    const u32 width = word((void *)0x6c5494), height = word((void *)0x6c5498);
    const u32 layers = word((void *)0x5e1780), plane = word((void *)0x6c54a0);
    const u8 *cells = (const u8 *)word((void *)0x6c54dc);
    const u8 *profile = (const u8 *)word(actor + 0xac);
    const u32 species = word(actor + 0xa8);
    if (!cells || !profile || !width || width > 128 || !height || height > 128 ||
        !layers || layers > 32 || plane != width * height || species >= 28)
        return;
    for (u32 i = 0; i < height; ++i)
        if (word((void *)(0x6cb942 + i * 4)) != i * width)
            return;
    for (u32 i = 0; i < layers; ++i)
        if (word((void *)(0x6cb8c2 + i * 4)) != i * plane)
            return;

    HANDLE file = CreateFileA(terrain_path, 0x40000000, 1, 0, 1, 0x80, 0);
    if (file == (HANDLE)-1)
        return;
    const u8 *generator = (const u8 *)(0x6a5f80 + species * 0x5c9);
    const u32 header[] = {0x4b4d4e4d, 0x31305435, width, height, layers,
        bound_event, bound_actor, word((void *)0x6c4830),
        word(actor + 8), word(actor + 12), word(actor + 16),
        word(task + 0x16e), word(task + 0x172), word(task + 0x176),
        species, word(profile + 8), word(profile + 12), word(profile + 16),
        word(profile + 0x3c), word(profile + 0x44), word(actor + 0x104),
        word(actor + 0x108), actor[0x722], word(actor + 0x778), word(actor + 0x77c),
        word(generator + 8), word(generator + 0x589), word((void *)0x6c5c80),
        word((void *)0x6c007d), word((void *)0x5e15f0)};
    if (write_bytes(file, header, sizeof(header)) &&
        write_bytes(file, profile + 0xd8, 48 * sizeof(u32)))
        write_bytes(file, cells, plane * layers * 12);
    CloseHandle(file);
    terrain_recorded = 1;
}

static void observe_installed(const u8 *task) __asm__("observe_installed") __attribute__((used));
static void observe_installed(const u8 *task) {
    u32 error = GetLastError();
    const u8 *record = (const u8 *)word(task + 0x186);
    const u8 *actor = (const u8 *)word(task + 0x17e);
    if (graph_path[0] && watched(record)) {
        bound_event = event_index(record);
        bound_actor = slot(actor);
        binding_present = bound_actor != ~0u;
        capture_terrain(task, actor);
    }
    sample(installed, (const u8 *)word(task + 0x186), (const u8 *)word(task + 0x17e),
           word(task + 0x16e), word(task + 0x172), word(task + 0x176), 0, word(task + 0x17a));
    SetLastError(error);
}

/* Values only: node coordinates, ordered edge costs, indices and clearance. */
static void capture_graph(const u8 *task, u32 start, u32 end)
    __asm__("capture_graph") __attribute__((used));
static void capture_graph(const u8 *task, u32 start, u32 end) {
    if (graph_recorded || !watched(event_at(word(task + 0x197))))
        return;
    const u32 nodes = word((void *)0x6eaf0c);
    const u32 base = word((void *)0x6eaf08);
    if (!base || !nodes || nodes > 4096 || start < base || end < base ||
        (start-base)%660 || (end-base)%660 || (start-base)/660 >= nodes || (end-base)/660 >= nodes)
        return;
    const u8 *actor = (const u8 *)word(task + 0x14a);
    const u32 actor_slot = slot(actor);
    if (actor_slot == ~0u)
        return;
    const u8 *profile = (const u8 *)word(actor + 0xac);
    if (!profile || word(profile + 8) > 2 || word(profile + 0x44) > 3)
        return;
    u32 error = GetLastError();
    if (startup_path[0])
        capture_startup(2);
    HANDLE graph = CreateFileA(graph_path, 0x40000000, 1, 0, 1, 0x80, 0);
    if (graph != (HANDLE)-1) {
        const u32 header[] = {0x4b4d4e4d, 0x31304735, nodes, (start-base)/660, (end-base)/660,
            word(task + 0x197), actor_slot, word(profile + 12), word(profile + 8),
            word(actor + 0x104), word(profile + 0x44)};
        int ok = write_bytes(graph, header, sizeof(header));
        for (u32 i = 0; i < nodes && ok; ++i)
            ok = write_bytes(graph, (const void *)(base + i*660 + 4), 12 + 18*28);
        CloseHandle(graph);
        graph_recorded = 1;
    }
    SetLastError(error);
}

static void observe_execution(const u8 *task)
    __asm__("observe_execution") __attribute__((used));
static void observe_execution(const u8 *task) {
    const u8 *actor = (const u8 *)word(task + 0x17e);
    u32 error = GetLastError();
    if (slot(actor) != ~0u)
        sample(executing, (const u8 *)word(task + 0x186), actor,
            word(actor + 0x96b), word(actor + 0x96f), word(actor + 0x973),
            word(actor + 0x5fc), word(actor + 0x5ec));
    SetLastError(error);
}

static const u32 graph_resume __asm__("graph_resume") __attribute__((used)) = 0x440f89;
static const u32 execution_resume __asm__("execution_resume") __attribute__((used)) = 0x441776;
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

static void __attribute__((naked)) graph_hook(void) {
    __asm__ volatile(
        "pushfl\n pushal\n pushl %ecx\n pushl %eax\n pushl %ebp\n"
        "call capture_graph\n addl $12, %esp\n popal\n popfl\n"
        "movl %eax, 0x30(%esp)\n movb 0xec(%ebp), %al\n jmp *graph_resume");
}

static void __attribute__((naked)) execution_hook(void) {
    __asm__ volatile(
        "pushfl\n pushal\n pushl %ecx\n call observe_execution\n addl $4, %esp\n"
        "popal\n popfl\n subl $0x144, %esp\n jmp *execution_resume");
}

typedef u32 (__attribute__((thiscall)) *Complete)(void *, const u8 *);
static u32 __attribute__((thiscall, naked)) complete_original(void *book __attribute__((unused)),
                           const u8 *record __attribute__((unused))) {
    __asm__ volatile("movl 4(%esp), %eax\n pushl %ebx\n pushl %esi\n jmp *completion_resume");
}

static u32 __attribute__((thiscall)) complete_hook(void *book, const u8 *record) {
    u32 result = ((Complete)complete_original)(book, record);
    u32 error = GetLastError();
    const u8 *actor = 0;
    if (binding_present && event_at(bound_event) == record &&
        bound_actor < word((void *)0x6def5c)) {
        const u32 pool = word((void *)0x6def58);
        if (pool)
            actor = (const u8 *)(pool + actor_bytes * bound_actor);
    }
    sample(completed, record, actor, 0, 0, 0, 0, 0);
    SetLastError(error);
    return result;
}

typedef struct {
    u32 address, size;
    u8 bytes[10];
    void (*entry)(void);
} Hook;

static const Hook hooks[] = {
    {0x440d0b, 6, {0x8b, 0x85, 0x4a, 0x01, 0x00, 0x00}, goal_hook},
    {0x441525, 5, {0xb0, 0x01, 0x5f, 0x5e, 0x5d}, candidate_hook},
    {0x4416cf, 6, {0x8b, 0x96, 0x86, 0x01, 0x00, 0x00}, installed_hook},
    {0x564d60, 6, {0x8b, 0x44, 0x24, 0x04, 0x53, 0x56}, (void (*)(void))complete_hook},
    {0x440f7f, 10, {0x89, 0x44, 0x24, 0x30, 0x8a, 0x85, 0xec, 0x00, 0x00, 0x00}, graph_hook},
    {0x441770, 6, {0x81, 0xec, 0x44, 0x01, 0x00, 0x00}, execution_hook},
    {0x470bbc, 6, {0x39, 0x1d, 0x3c, 0x1f, 0x6e, 0x00}, graph_pre_hook},
    {0x470c0d, 5, {0xb9, 0x48, 0x12, 0x6b, 0x00}, graph_post_hook},
};

int WIN DllMain(void *dll, u32 reason, void *reserved) {
    (void)dll;
    (void)reserved;
    if (reason == 0) {
        if (output)
            CloseHandle(output);
        if (startup_output)
            CloseHandle(startup_output);
    }
    if (reason != 1)
        return 1;
    char path[1024];
    u32 length = GetEnvironmentVariableA("MNM_KIND5_TRACE", path, sizeof(path));
    if (!length)
        return 1;
    if (length >= sizeof(path) || (u32)GetModuleHandleA(0) != 0x400000)
        return 0;
    u32 graph_length = GetEnvironmentVariableA("MNM_KIND5_GRAPH", graph_path, sizeof(graph_path));
    u32 terrain_length = GetEnvironmentVariableA("MNM_KIND5_TERRAIN", terrain_path, sizeof(terrain_path));
    u32 watch_length = GetEnvironmentVariableA("MNM_KIND5_WATCH", watch_actor, sizeof(watch_actor));
    if (graph_length >= sizeof(graph_path) || watch_length >= sizeof(watch_actor) ||
        terrain_length >= sizeof(terrain_path) || (terrain_length && !graph_length) || (graph_length && !watch_length))
        return 0;
    u32 startup_length = GetEnvironmentVariableA("MNM_KIND5_STARTUP", startup_path, sizeof(startup_path));
    if (startup_length >= sizeof(startup_path) || (startup_length && !terrain_length))
        return 0;
    unsigned hook_count = startup_length ? 8 : graph_length ? 6 : 4;
    for (unsigned i = 0; i < hook_count; ++i) {
        const Hook *site = &hooks[i];
        const u8 *p = (const u8 *)site->address;
        for (unsigned j = 0; j < site->size; ++j)
            if (p[j] != site->bytes[j])
                return 0;
    }

    output = CreateFileA(path, 0x40000000, 1, 0, 1, 0x80, 0);
    if (output == (HANDLE)-1)
        return 0;
    const u32 header[] = {0x4b4d4e4d, 0x31304335, graph_length ? 2 : 1, sizeof(Observation)};
    u32 written = 0;
    if (!WriteFile(output, header, sizeof(header), &written, 0) || written != sizeof(header))
        return 0;

    for (unsigned i = 0; i < hook_count; ++i) {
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
