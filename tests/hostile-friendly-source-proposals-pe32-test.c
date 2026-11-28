#ifdef MNM_SOURCE_WINE
#pragma code_seg(".text$z")
#include "original-pe32-image.h"
int _fltused;
API HANDLE WIN LoadLibraryA(const char*);
API int WIN FreeLibrary(HANDLE);
#define assert(v) original_require((v), 2 + (__LINE__ % 200))
__asm__(".section .text$a,\"xr\"\n.globl _original_reservation\n_original_reservation:\n.space 8388608\n");
void* memcpy(void* out, const void* in, unsigned n) { original_copy(out, in, n); return out; }
void* memset(void* out, int value, unsigned n) {
    for (unsigned i = 0; i < n; ++i)
        ((unsigned char*)out)[i] = value;
    return out;
}
int memcmp(const void* a, const void* b, unsigned n) {
    for (unsigned i = 0; i < n; ++i)
        if (((const unsigned char*)a)[i] != ((const unsigned char*)b)[i])
            return 1;
    return 0;
}
#else
#include "rts-controls-freestanding32.h"
#include "hostile-original-image.h"
typedef unsigned u32;
typedef unsigned char u8;
typedef void* HANDLE;
#define WIN __attribute__((stdcall))
static u32 last_error;
static int world_ready;
static u32 GetLastError(void) { return last_error; }
static void SetLastError(u32 error) { last_error = error; }
extern u32 GetEnvironmentVariableA(const char*, char*, u32);
extern HANDLE CreateFileA(const char*, u32, u32, void*, u32, u32, HANDLE);
extern int WriteFile(HANDLE, const void*, u32, u32*, void*);
extern int CloseHandle(HANDLE);
#endif

#define THIS __attribute__((thiscall))
static int selection_only;
static int world(void) {
#ifdef MNM_SOURCE_WINE
    return 1;
#else
    last_error = 7;
    return world_ready;
#endif
}
static int readable(const void* p, u32 size) { return p && size; }
static int same(u32 address, const u8* expected, u32 size) {
    return !memcmp((const void*)address, expected, size);
}
static u32 get(const void* value) {
    const u8* p = value;
    return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}
static void put(void* value, u32 n) {
    u8* p = value;
    for (unsigned i = 0; i < 4; ++i)
        p[i] = n >> (8 * i);
}
static void copy(void* out, const void* in, u32 n) { memcpy(out, in, n); }
#include <stdarg.h>
#include "../runtime/rts-controls/owner_task_hook.h"
#include "../runtime/rts-controls/hostile_candidate_hook.h"
#include "../runtime/rts-controls/hostile_preparation.h"
#include "../runtime/rts-controls/hostile_target_probes.h"
#include "../runtime/rts-controls/hostile_memory_grouping.h"
enum { MEMORY_MARKED = 0x14, MEMORY_OWNERS = 8 };
#include "../runtime/rts-controls/task_target_refresh.h"
#include "../runtime/rts-controls/kind13_candidate.h"

#include "../runtime/rts-controls/source_queue.h"

#include "../runtime/rts-controls/friendly_source_commit.h"
#include "../runtime/rts-controls/friendly_source_formation.h"

#include "../runtime/rts-controls/friendly_source_proposals.h"

static void patch(u32 address, const void* callback) {
    *(u8*)address = 0xe9;
    put((u8*)address + 1, (u32)callback - address - 5);
}

#ifndef MNM_SOURCE_WINE
static void fs_setup(void) {
    static u32 thread[1024];
    struct { u32 entry, base, limit, flags; } descriptor = {~0u,(u32)thread,0xfffff,0x51};
    int rc;
    __asm__ volatile("int $0x80" : "=a"(rc) : "0"(243), "b"(&descriptor) : "memory");
    assert(!rc);
    const unsigned short selector = (unsigned short)((descriptor.entry << 3) | 3);
    __asm__ volatile("movw %0, %%fs" :: "rm"(selector));
}
#endif


enum {
    CASES = 768, ACTORS = 8, NODES = 10, ACTOR_BYTES = 0xe4b, ROOT = 8, OTHER = 9,
    PLANNER_RESTART = 0x11dd3, PLANNER_STAGE = 0x11dd4,
};
static struct Fixture {
    u8 brain[0x12000], nodes[NODES][TASK_SOURCE_BYTES], actors[ACTORS][ACTOR_BYTES];
    u8 definitions[ACTORS][0x5c9], prior[0x37], evaluator[0x48], heads[4][24], nil[24];
    u32 roots[NODES + 4], order[NODES], children[2][ACTORS], draw[252];
    u32 methods[4], evaluators[1], budget[3], events[384], event_count;
    u32 arena[16384], used, mode, installed, retired, scratch_leaves;
    unsigned short control, stack;
} fixture, before, reference;
static u32 refuse_leaf;
static u8 hooks[FRIENDLY_PROPOSAL_SITES][7];
static const u32 selector_sites[] = {OWNER_TASK_CALL, OWNER_TASK_SPLIT_CALL, OWNER_TASK_MERGE_CALL};
static u8 selector_calls[3][5];

static void observe(u32 kind, u32 value) {
    assert(fixture.event_count + 2 <= sizeof(fixture.events) / 4);
    fixture.events[fixture.event_count++] = kind;
    fixture.events[fixture.event_count++] = value;
}

static void* allocate(u32 size) {
    observe(1, size);
    if (size == TASK_SOURCE_BYTES && ++fixture.scratch_leaves == refuse_leaf)
        return 0;
    const u32 words = (size + 3) / 4;
    assert(words && words + fixture.used <= sizeof(fixture.arena) / 4);
    u32* result = fixture.arena + fixture.used;
    fixture.used += words;
    if (size == TASK_SOURCE_BYTES)
        memset(result, 0xcd, size);
    return result;
}

static void release(void* value) {
    if (value) {
        assert(((u32)value >= (u32)fixture.arena && (u32)value < (u32)(fixture.arena + fixture.used)) ||
               value == fixture.prior);
        observe(2, (u32)value);
    }
}

static u32 source_mask(u8* source) {
    const u32 cursor = ((TaskSourceBegin)0x407920)(source);
    const TaskSourceRead next = (TaskSourceRead)0x4079f0;
    u32 mask = 0;
    for (const u8* actor = next(source, cursor); actor; actor = next(source, cursor)) {
        assert(get(actor) < ACTORS);
        mask |= 1u << get(actor);
    }
    return mask;
}

static void THIS prepare(void* object, u8* source, void* snapshot, u32 tick) {
    assert(object == fixture.evaluator && tick == 100);
    assert(snapshot == fixture.brain + TASK_SNAPSHOT);
    assert(get((u8*)object + 8) == (u32)source);
    const u32 mask = source_mask(source);
    assert(mask);
    put((u8*)object + 0x30, mask);
    put((u8*)object + 0x34, 0);
    observe(3, mask);
}

static u32 THIS next_score(void* object, float* value, u8* budget, u32 tick) {
    assert(object == fixture.evaluator && tick == 100);
    const u32 used = get((u8*)object + 0x34);
    const u32 left = get(budget + 8);
    const u32 mask = get((u8*)object + 0x30);
    observe(4, mask << 16 | left);
    if ((int)left <= 0 || used >= 2)
        return 0;
    put((u8*)object + 0x34, used + 1);
    put(budget + 8, left - 1);
    *value = (mask & 3) == 3 ? .75f : .5f + .125f * used;
    return 1;
}

static void THIS save(void* object) {
    assert(object == fixture.evaluator);
    observe(5, get((u8*)object + 0x30));
}

static void THIS erase(u8* map, const void* key) {
    assert((map == fixture.brain + FRIENDLY_ACTIVE_TASKS ||
            map == fixture.brain + FRIENDLY_PENDING_TASKS) && key == fixture.prior + FRIENDLY_TASK_KEY);
    observe(6, (u32)(map - fixture.brain));
}

static void THIS destroy(u8* task) {
    assert(task == fixture.prior);
    ++fixture.retired;
    observe(7, 0);
}

static void THIS install_task(u8* brain, u8* source) {
    assert(brain == fixture.brain);
    fixture.installed = (u32)source;
    observe(8, (u32)source);
}

static void THIS register_source(u8* brain, u8* source) {
    assert(brain == fixture.brain && source);
    observe(9, (u32)source);
}

static void THIS reset_task(u8* object) {
    assert(object == fixture.evaluator);
    observe(10, 0);
}

static void put_body(u32 address, const u8* bytes, u32 size) {
    copy((void*)address, bytes, size);
#ifdef MNM_SOURCE_WINE
    assert(FlushInstructionCache(GetCurrentProcess(), (void*)address, size));
#endif
}

static void vector(u8* data, u32* items, u32 size, u32 capacity) {
    put(data + 4, (u32)items);
    put(data + 8, (u32)(items + size));
    put(data + 12, (u32)(items + capacity));
}

static void tree(u8* map, u8* head) {
    head[16] = 1;
    put(head, (u32)head);
    put(head + 4, (u32)fixture.nil);
    put(head + 8, (u32)head);
    put(map + 4, (u32)head);
}

static void group(u32 slot, u32 first, u32 count, u32 capacity) {
    u8* parent = fixture.nodes[slot];
    u32* children = fixture.children[slot - ROOT];
    for (u32 i = 0; i < count; ++i) {
        children[i] = (u32)fixture.nodes[first + i];
        put(fixture.nodes[first + i] + SOURCE_PARENT, (u32)parent);
    }
    vector(parent + FRIENDLY_CHILDREN, children, count, capacity);
}

static u8* initialize(u32 n, int split) {
    memset(&fixture, 0, sizeof(fixture));
    const u32 family = n / 8 % 2;
    const u32 member_count = 2 + n / 16 % 5;
    const int grouped = split || n & 16;
    u8* source = fixture.nodes[grouped ? ROOT : 0];
    u8* brain = fixture.brain;
    put(brain, family);
    brain[0x19] = 1;
    brain[TASK_RESET] = 1;
    brain[TASK_WEIGHTED] = n % 5 == 4;
    put(brain + TASK_TICK, 100);
    put(brain + TASK_BEST, 0xc0000000);
    put(brain + FRIENDLY_PROPOSAL, ~0u);
    put(brain + PLANNER_STAGE, split ? 3 : 1);

    fixture.methods[0] = (u32)&prepare;
    fixture.methods[2] = (u32)&next_score;
    fixture.methods[3] = (u32)&save;
    fixture.evaluators[0] = (u32)fixture.evaluator;
    put(fixture.evaluator, (u32)fixture.methods);
    put(brain + TASK_EVALUATORS_BEGIN, (u32)fixture.evaluators);
    put(brain + TASK_EVALUATORS_END, (u32)(fixture.evaluators + 1));

    put((void*)SOURCE_MODE, 3);
    put((void*)0x5c5340, n % 37 != 7);
    put((void*)0x5c5344, n % 41 != 11);
    put((void*)0x6e1f64, 0);
    put((void*)0x6c5494, 32);
    put((void*)0x6c5498, 24);
    put((void*)0x644520, 0);
    put((void*)0x6def58, (u32)fixture.actors);
    put((void*)0x6def5c, ACTORS);
    put((void*)0x6df180, ACTORS);
    put((void*)(0x643a80 + 4 * 340 + 12), 0);
    *(u8*)(0x643a80 + 0x18 + 4) = 0;

    fixture.nil[16] = 1;
    for (u32 i = 0; i < 3; ++i) {
        put(fixture.nil + 4 * i, (u32)fixture.nil);
        put((void*)(0x5faf50 + 4 * i), (u32)fixture.nil);
    }
    tree(brain + FRIENDLY_ACTIVE_TASKS, fixture.heads[0]);
    tree(brain + FRIENDLY_PENDING_TASKS, fixture.heads[1]);
    tree(brain + PROPOSAL_DISTANCE_MAP, fixture.heads[2]);
    tree(brain + PROPOSAL_SPEED_MAP, fixture.heads[3]);

    for (u32 i = 0; i < NODES; ++i) {
        u8* node = fixture.nodes[i];
        put(node, family);
        node[4] = !family;
        memset(node + FRIENDLY_FREE, 1, 8);
        fixture.roots[i] = (u32)node;
        if (i >= ACTORS)
            continue;
        u8* actor = fixture.actors[i];
        put(node + FRIENDLY_ACTOR, (u32)actor);
        put(node + TASK_SOURCE_MODE, !split && i && n % 23 == 6 ? 2 : 3);
        put(actor, i);
        put(actor + 4, 1);
        put(actor + 8, i == 0 ? 0 : n & 32 ? (i & 3) * 2 : i * 2);
        put(actor + 12, i == 2 && n & 4 ? ~0u : 0);
        put(actor + 16, n & 64 ? i % 3 : 0);
        put(actor + 0xe4, 30);
        put(actor + 0xac, (u32)fixture.definitions[i]);
        put(actor + 0x174, !split && i > 5 && n % 3 == 2 ? 5 : 4);
        put(actor + SOURCE_ACTOR_FAMILY + 4 * family, (u32)node);
        put(actor + 0x778, n >> (i % 6) & 1);
        put(actor + 0x77c, n % 11 == 2 ? 1 : 0);
        put(fixture.definitions[i] + 0x589, 24 * (1 + (n + i) % (n & 16 ? 1 : 5)));
    }
    if (grouped)
        group(ROOT, 0, split ? member_count : 2, split ? member_count : 4);
    if (!split && n & 4)
        group(OTHER, 3, 2, 4);
    vector(brain + SOURCE_LIST, fixture.roots, NODES, NODES + 4);
    const u32 order_count = n % 19 == 5 ? 0 : NODES - n % 4;
    for (u32 i = 0; i < order_count; ++i)
        fixture.order[i] = (u32)fixture.nodes[(n % 5 + i) % NODES];
    vector(brain + PROPOSAL_ROOTS, fixture.order, order_count, NODES);
    memset(brain + PROPOSAL_WORK_ROOT + FRIENDLY_FREE, 1, 8);
    memset(brain + PROPOSAL_SPLIT_ROOT + FRIENDLY_FREE, 1, 8);
    if (!split && n & 8) {
        u8* peer = fixture.nodes[1 + (n % 3)];
        put(peer + SOURCE_RECIPIENT, (u32)fixture.prior);
        put(fixture.prior + FRIENDLY_TASK_SOURCE, (u32)peer);
        put(fixture.prior + FRIENDLY_TASK_TRAINING, ~0u);
        fixture.prior[0x15] = 1;
        task_write_score(fixture.prior + 0x1b, -.75f);
    }

    const int resident = n % 29 != 7;
#ifdef MNM_SOURCE_WINE
    put((void*)0x6f34e0, 0x6cbb78);
    put((void*)0x6cbb7c, resident ? 2 : 1);
    put((void*)0x689920, 5);
    put((void*)0x68991c, 0);
    put((void*)0x6c4634, 0);
    *(u8*)0x6c4859 = 0;
#else
    world_ready = resident;
#endif
    fixture.draw[1] = 103;
    u32 seed = n + 123;
    for (u32 i = 2; i < 252; ++i) {
        seed = seed * 1664525u + 1013904223u;
        fixture.draw[i] = seed;
    }
    return source;
}

/* Seed the original frame's opaque vector initializer at ESP+0x13. */
static void __attribute__((naked, noinline)) invoke_planner(u8* brain, u8* source, u32* budget) {
    __asm__ volatile(
        "pushl %ebp\n movl %esp, %ebp\n movl 8(%ebp), %ecx\n"
        "pushl 16(%ebp)\n pushl 12(%ebp)\n movb $0xa7, -0xe1(%esp)\n"
        "movl $0x423590, %eax\n call *%eax\n leave\n ret");
}

static void invoke(u8* source) {
    const unsigned short control = 0x027f;
    memcpy((void*)0x6a29d8, fixture.draw, sizeof(fixture.draw));
    put((void*)SOURCE_MODE, fixture.mode ? fixture.mode : 3);
    SetLastError(42);
    __asm__ volatile("fninit\n fldcw %0" :: "m"(control));
    invoke_planner(fixture.brain, source, fixture.budget);
    __asm__ volatile("fnstsw %0\n fnstcw %1" : "=am"(fixture.stack), "=m"(fixture.control));
    fixture.stack &= 0x3800;
    assert(GetLastError() == 42 && fixture.control == control && !fixture.stack);
    fixture.mode = get((const void*)SOURCE_MODE);
    memcpy(fixture.draw, (void*)0x6a29d8, sizeof(fixture.draw));
}

static void bodies(int native, int composed) {
    for (u32 i = 0; i < FRIENDLY_PROPOSAL_SITES; ++i) {
        const u32 site = friendly_proposal_sites[i].address;
        put_body(site, native ? hooks[i] : friendly_proposal_sites[i].bytes, friendly_proposal_sites[i].size);
    }
    const u8* original_calls[] = {owner_task_call_bytes, owner_task_split_call_bytes, owner_task_merge_call_bytes};
    for (u32 i = 0; i < 3; ++i)
        put_body(selector_sites[i], native && composed ? selector_calls[i] : original_calls[i], 5);
}

static void compare(u32 n, u32 slice) {
    const u8* a = (const u8*)&reference;
    const u8* b = (const u8*)&fixture;
    for (u32 i = 0; i < sizeof(fixture); ++i) {
        if (a[i] == b[i])
            continue;
#ifdef MNM_SOURCE_WINE
        const u32 mismatch[] = {n, slice, i, a[i], b[i]};
        HANDLE file = CreateFileA("difference.bin", 0x40000000, 1, 0, 2, 0, 0);
        u32 written;
        WriteFile(file, mismatch, sizeof(mismatch), &written, 0);
        CloseHandle(file);
#else
        printf("case %u ", n);
        printf("slice %u ", slice);
        printf("offset %u ", i);
        printf("expected %u ", a[i]);
        printf("actual %u\n", b[i]);
#endif
        assert(0);
    }
}

#ifdef MNM_SOURCE_WINE
void start(void) {
    original_map();
#else
int main(void) {
    assert(mmap((void*)ORIGINAL_BASE, ORIGINAL_LENGTH, PROT_READ | PROT_WRITE | PROT_EXEC,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void*)ORIGINAL_BASE);
    for (u32 i = 0; i < sizeof(original_sections) / sizeof(*original_sections); ++i)
        copy((void*)original_sections[i].address, original_bytes + original_sections[i].offset,
             original_sections[i].size);
    fs_setup();
#endif
    for (u32 i = 0; i < FRIENDLY_PROPOSAL_SITES; ++i)
        assert(same(friendly_proposal_sites[i].address, friendly_proposal_sites[i].bytes,
                    friendly_proposal_sites[i].size));
#ifdef MNM_SOURCE_WINE
    HANDLE dll = LoadLibraryA("MnmRtsControls.dll");
    assert(dll && (u32)dll > 0x6f0000);
#else
    for (u32 i = 0; i < FRIENDLY_PROPOSAL_SITES; ++i)
        patch(friendly_proposal_sites[i].address, friendly_proposal_sites[i].entry);
    for (u32 i = 0; i < 3; ++i)
        put((void*)(selector_sites[i] + 1), (u32)&owner_task_entry - selector_sites[i] - 5);
#endif
    for (u32 i = 0; i < FRIENDLY_PROPOSAL_SITES; ++i) {
        const u32 site = friendly_proposal_sites[i].address;
        copy(hooks[i], (const void*)site, friendly_proposal_sites[i].size);
        assert(hooks[i][0] == 0xe9);
#ifdef MNM_SOURCE_WINE
        assert(((site + 5 + get(hooks[i] + 1)) & ~0xfffffu) == ((u32)dll & ~0xfffffu));
#endif
    }
    for (u32 i = 0; i < 3; ++i) {
        const u32 site = selector_sites[i];
        copy(selector_calls[i], (const void*)site, 5);
        assert(selector_calls[i][0] == 0xe8 && site + 5 + get(selector_calls[i] + 1) != 0x4284e0);
    }
    patch(0x597850, &allocate);
    patch(0x597870, &release);
    patch(0x4289e0, &install_task);
    patch(0x416fe0, &register_source);
    patch(0x42b7c0, &erase);
    patch(0x418050, &destroy);
    patch(0x40a340, &reset_task);
#ifdef MNM_SOURCE_WINE
    assert(FlushInstructionCache(GetCurrentProcess(), (void*)0x400000, 0x1c0000));
#endif

    u32 slices = 0, composed_cases = 0, splits = 0, merges = 0;
    for (u32 n = 0; n < CASES; ++n) {
        const int composed = !!(n & 2);
        u8* source = initialize(n, n & 1);
        composed_cases += composed;
        u32 slice = 0;
        do {
            fixture.budget[0] = 60;
            fixture.budget[1] = 0xa5a5a5a5u;
            fixture.budget[2] = 1 + (n + slice) % 5;
            fixture.event_count = 0;
            copy(&before, &fixture, sizeof(fixture));
            bodies(0, 0);
            invoke(source);
            copy(&reference, &fixture, sizeof(fixture));
            copy(&fixture, &before, sizeof(fixture));
            bodies(1, composed);
            invoke(source);
            compare(n, slice);
            ++slices;
            assert(++slice < 24);
        } while (!fixture.brain[PLANNER_RESTART]);
        if (fixture.installed) {
            splits += get(fixture.brain + FRIENDLY_PROPOSAL) == FRIENDLY_SPLIT;
            merges += get(fixture.brain + FRIENDLY_PROPOSAL) == FRIENDLY_MERGE;
        }
    }
    bodies(1, 0);
    for (u32 failure = 1; failure <= 2; ++failure) {
        u8* source = initialize(1, 1);
        fixture.budget[2] = 6;
        refuse_leaf = failure;
        invoke(source);
        refuse_leaf = 0;
        assert(!fixture.installed && fixture.brain[PLANNER_RESTART]);
        assert(fixture.scratch_leaves == failure);
        assert(get(fixture.brain + PROPOSAL_NODES + SOURCE_VECTOR_BEGIN) ==
               get(fixture.brain + PROPOSAL_NODES + SOURCE_VECTOR_END));
        for (u32 i = 0; i < 2; ++i)
            assert(get(fixture.nodes[i] + SOURCE_PARENT) == (u32)source);
    }
    assert(splits && merges);
#ifdef MNM_SOURCE_WINE
    assert(FreeLibrary(dll));
    HANDLE report = CreateFileA("compared.bin", 0x40000000, 1, 0, 2, 0, 0);
    const u32 counts[] = {CASES, slices, composed_cases, splits, merges, 2};
    u32 written;
    assert(report != (HANDLE)-1);
    assert(WriteFile(report, counts, sizeof(counts), &written, 0) && written == sizeof(counts));
    assert(CloseHandle(report));
    ExitProcess(0);
#else
    for (u32 i = 0; i < PROPOSAL_COUNTS; ++i)
        assert(friendly_proposals_counts[i]);
    assert(owner_task_applied && owner_task_forwarded);
    printf("{\"cases\":%u,", CASES);
    printf("\"slices\":%u,", slices);
    printf("\"composed_cases\":%u,", composed_cases);
    printf("\"committed_splits\":%u,", splits);
    printf("\"committed_merges\":%u,", merges);
    printf("\"allocation_refusals\":%u,", 2);
    printf("\"shortlists\":%u,", friendly_proposals_counts[PROPOSAL_SHORTLISTS]);
    printf("\"matches\":%u,", friendly_proposals_counts[PROPOSAL_MATCHES]);
    printf("\"draws\":%u,", friendly_proposals_counts[PROPOSAL_DRAWS]);
    printf("\"split_proposals\":%u,", friendly_proposals_counts[PROPOSAL_SPLITS]);
    printf("\"proposal_leaves\":%u,", friendly_proposals_counts[PROPOSAL_LEAVES]);
    printf("\"combined\":%u,", friendly_proposals_counts[PROPOSAL_COMBINED]);
    printf("\"proposal_forwarded\":%u,", friendly_proposals_counts[PROPOSAL_FORWARDED]);
    printf("\"out_of_memory\":%u,", friendly_proposals_counts[PROPOSAL_OOM]);
    printf("\"selector_applied\":%u,", owner_task_applied);
    printf("\"selector_forwarded\":%u,", owner_task_forwarded);
    printf("\"selector_candidates\":%u,", owner_task_candidates);
    printf("\"selector_saved_slices\":%u,", owner_task_saves);
    printf("\"selector_completed_sweeps\":%u}\n", owner_task_sweeps);
    return 0;
#endif
}
