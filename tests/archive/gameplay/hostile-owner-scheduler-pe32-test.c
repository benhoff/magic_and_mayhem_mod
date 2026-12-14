#include "rts-controls-freestanding32.h"
#include "hostile-original-image.h"

typedef unsigned u32;
typedef unsigned char u8;
typedef void* HANDLE;
#define THIS __attribute__((thiscall))
static int selection_only;
static u32 last_error;
static u32 GetLastError(void) { return last_error; }
static void SetLastError(u32 error) { last_error = error; }
static int world_ready;
static int world(void) { return world_ready; }
static int readable(const void* p, u32 size) { return p && size; }
static int same(u32 p, const u8* bytes, u32 size) {
    return !memcmp((const void*)p, bytes, size);
}

static u32 get(const void* value) {
    const u8* p = value;
    return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

static void put(void* value, u32 n) {
    u8* p = value;
    p[0] = n;
    p[1] = n >> 8;
    p[2] = n >> 16;
    p[3] = n >> 24;
}

static void copy(void* destination, const void* source, u32 n) {
    memcpy(destination, source, n);
}

extern u32 GetEnvironmentVariableA(const char*, char*, u32);
extern HANDLE CreateFileA(const char*, u32, u32, void*, u32, u32, HANDLE);
extern int WriteFile(HANDLE, const void*, u32, u32*, void*);
extern int CloseHandle(HANDLE);
#include "../runtime/rts-controls/owner_task_hook.h"
#include "../runtime/rts-controls/hostile_task_install.h"
#include "../protocols/include/mnm/owner_count_slice_v1.h"
#define MNM_OWNER_COUNT_SLICE_GUEST
#define OWNER_COUNT_PRIMARY fixture_primary
static u32 fixture_primary;
static int fixture_reply;
static MnmOwnerCountSliceV1 fixture_slice;
static MnmOwnerCountSliceV1* owner_slice_wire;
static MnmOwnerCountProgramV1 fixture_program, owner_cache_program;
static int owner_cache_active;
static int owner_cache_open(void) { return 0; }
extern void fixture_owner_count_program(MnmOwnerCountProgramV1*, u32, u32);
static int owner_slice_open(void) { return 0; }
static void owner_slice_close(void) {}
static const MnmOwnerCountProgramV1* owner_slice_offer(u32 tick, u32 clock, u32 total, u32 held) {
    assert(tick == 100 && clock && held < 5);
    if ((int)total <= 0)
        return 0;
    assert(!fixture_slice.request);
    fixture_slice.request = 1;
    if (!fixture_reply)
        return 0;
    fixture_owner_count_program(&fixture_program, total, held);
    return &fixture_program;
}
#include "../runtime/rts-controls/owner_scheduler.h"

static void attach_exception_segment(void) {
    static u32 thread[1024];
    struct { u32 index, base, limit, flags; } descriptor = {
        ~0u, (u32)thread, 0xfffff, 0x51,
    };
    int result;
    __asm__ volatile("int $0x80" : "=a"(result) : "0"(243), "b"(&descriptor) : "memory");
    assert(!result);
    const unsigned short selector = (unsigned short)((descriptor.index << 3) | 3);
    __asm__ volatile("movw %0, %%fs" :: "rm"(selector));
}

enum { EXAMPLES = 192, FRAMES = 24, SOURCES = 5, TASKS = 4, HEAP_BLOCKS = 168, HEAP_BYTES = 4096,
       NODE = 24, SOURCE_BYTES = 0x8d, ACTOR_BYTES = 0xe4b };
enum { EVENT_MARK = 1, EVENT_SIGHT, EVENT_BRAIN1_A, EVENT_BRAIN1_B, EVENT_REFRESH, EVENT_SWAP,
       EVENT_MAINTAIN, EVENT_RETIRE, EVENT_PLAN, EVENT_IMMEDIATE, EVENT_EXECUTE,
       EVENT_EXPIRE, EVENT_REQUEUE, EVENT_DESTROY, EVENT_FREE_TASK };
typedef void (THIS *OriginalScheduler)(u8*, int);

static struct Fixture {
    u8 brain[0x12000], sources[SOURCES][SOURCE_BYTES], actors[SOURCES][ACTOR_BYTES], tasks[TASKS][0x37];
    u8 heads[2][NODE], nil[NODE], arena[HEAP_BLOCKS][HEAP_BYTES];
    u32 root_list[SOURCES], table[7], sizes[HEAP_BLOCKS], live[HEAP_BLOCKS];
    u32 calls, event_digest, heap_digest, allocation, retired, step[FRAMES], family;
} fixture, expected;

static u32 mix(u32 hash, const void* data, u32 bytes) {
    const u8* value = data;
    for (u32 i = 0; i < bytes; ++i)
        hash = (hash ^ value[i]) * 16777619;
    return hash;
}

static void event(u32 kind, u32 first, u32 second) {
    const u32 row[] = {kind, first, second, get(fixture.brain + SCHEDULER_CLOCK),
        get(fixture.brain + SCHEDULER_PHASE), get(fixture.brain + SCHEDULER_CURRENT),
        fixture.brain[SCHEDULER_FRESH], get((void*)0x5d854c), last_error};
    fixture.event_digest = mix(fixture.event_digest, row, sizeof(row));
    last_error = 200 + ++fixture.calls;
}

static void heap_event(u32 operation, u32 id, u32 bytes) {
    const u32 row[] = {operation, id, bytes};
    fixture.heap_digest = mix(fixture.heap_digest, row, sizeof(row));
}

static void* allocate(u32 bytes) {
    assert(bytes && bytes <= HEAP_BYTES);
    assert(fixture.allocation < HEAP_BLOCKS);
    const u32 id = fixture.allocation++;
    fixture.sizes[id] = bytes;
    fixture.live[id] = 1;
    memset(fixture.arena[id], 0, bytes);
    heap_event(1, id, bytes);
    return fixture.arena[id];
}

static void release(void* object) {
    const u32 address = (u32)object;
    if (!address) {
        heap_event(0, ~0u, 0);
    } else if (address >= (u32)fixture.tasks &&
               address < (u32)fixture.tasks + sizeof(fixture.tasks)) {
        const u32 id = (address - (u32)fixture.tasks) / sizeof(*fixture.tasks);
        assert(!(fixture.retired & (1u << id)));
        fixture.retired |= 1u << id;
        event(EVENT_FREE_TASK, id, 0);
    } else {
        const u32 offset = address - (u32)fixture.arena;
        const u32 id = offset / HEAP_BYTES;
        assert(id < fixture.allocation && offset % HEAP_BYTES == 0 && fixture.live[id]);
        fixture.live[id] = 0;
        heap_event(0, id, fixture.sizes[id]);
    }
}

static void THIS observe(u8* brain, u32 mode) {
    assert(brain == fixture.brain && (mode == 1 || mode == 2));
    event(mode == 1 ? EVENT_MARK : EVENT_SIGHT, 0, 0);
}

static void THIS brain1_a(u8* brain) {
    assert(brain == fixture.brain && fixture.family == 1);
    event(EVENT_BRAIN1_A, 0, 0);
}

static void THIS brain1_b(u8* brain) {
    assert(brain == fixture.brain && fixture.family == 1);
    event(EVENT_BRAIN1_B, 0, 0);
}

static void THIS maintain(u8* brain) {
    assert(brain == fixture.brain);
    event(EVENT_MAINTAIN, 0, 0);
}

static void THIS refresh(u8* brain) {
    assert(brain == fixture.brain);
    event(EVENT_REFRESH, 0, 0);
}

static void THIS swap(u8* brain) {
    assert(brain == fixture.brain);
    event(EVENT_SWAP, 0, 0);
}

static void retiring(u8* brain) __asm__("fixture_scheduler_retire_log") __attribute__((used));
static void retiring(u8* brain) {
    assert(brain == fixture.brain);
    event(EVENT_RETIRE, 0, 0);
}

static const u32 original_retire_body __asm__("fixture_scheduler_retire_body") __attribute__((used)) = 0x428b46;
static void __attribute__((naked)) retire_trace(void) {
    __asm__ volatile("pushfl\n pushal\n pushl %ecx\n call fixture_scheduler_retire_log\n addl $4, %esp\n"
                     "popal\n popfl\n subl $0x38, %esp\n pushl %ebp\n movl %ecx, %ebp\n"
                     "jmp *fixture_scheduler_retire_body");
}

static u32 source_id(const u8* source) {
    const u32 offset = (u32)source - (u32)fixture.sources;
    assert(offset % SOURCE_BYTES == 0 && offset / SOURCE_BYTES < SOURCES);
    return offset / SOURCE_BYTES;
}

static void THIS requeue(u8* brain, u8* source) {
    assert(brain == fixture.brain && !get(source + 5));
    event(EVENT_REQUEUE, source_id(source), 0);
}

static void THIS destroy(u8* task) {
    const u8* source = (const u8*)get(task + INSTALL_SOURCE);
    assert(!get(source + 5));
    event(EVENT_DESTROY, get(task + INSTALL_SERIAL), 0);
}

static void THIS expire(u8* task) {
    const u8* source = (const u8*)get(task + INSTALL_SOURCE);
    assert(get(source + 5) == (u32)task);
    event(EVENT_EXPIRE, get(task + INSTALL_SERIAL), 0);
}

static void plan_event(u8* brain, u8* source, u32* budget, u32 kind) {
    assert(brain == fixture.brain && get(brain + SCHEDULER_CURRENT) == (u32)source);
    const u32 id = source_id(source);
    event(kind, id, budget[2]);
    budget[2] -= 1 + id % 3;
}

static void THIS plan(u8* brain, u8* source, u32* budget) {
    plan_event(brain, source, budget, EVENT_PLAN);
}

static void THIS immediate(u8* brain, u8* source, u32* budget) {
    assert(!get(source + 5));
    plan_event(brain, source, budget, EVENT_IMMEDIATE);
}

static u32 THIS execute(u8* task, u8* rows, u32 tick, u32* budget) {
    assert(rows == fixture.brain + SCHEDULER_ROWS);
    assert(tick == get(fixture.brain + SCHEDULER_CLOCK) && (int)budget[2] > 0);
    const u32 serial = get(task + INSTALL_SERIAL);
    event(EVENT_EXECUTE, serial, budget[2]);
    budget[2] -= get(task + 4) == 6 ? 8 : 2;
    return 0x100u | ((serial ^ tick) & 1);
}

static void patch(u32 address, const void* callback) {
    *(u8*)address = 0xe9;
    put((u8*)address + 1, (u32)callback - address - 5);
}

static void map_setup(u8* map, u8* head) {
    put(head, (u32)head);
    put(head + 4, (u32)fixture.nil);
    put(head + 8, (u32)head);
    put(head + 0x14, 1);
    put(map + 4, (u32)head);
}

static void deque_iterator(u8* iterator, u32* block, u32 at, u32** node) {
    put(iterator, (u32)block);
    put(iterator + 4, (u32)(block + 1024));
    put(iterator + 8, (u32)(block + at));
    put(iterator + 12, (u32)node);
}

static void deque(u8* queue, u32 count, u32 offset, int across_block) {
    if (!count)
        return;
    u32** map = allocate(8);
    u32* first = map[0] = allocate(HEAP_BYTES);
    const u32 position = across_block ? 1024 - count : 32;
    for (u32 i = 0; i < count; ++i)
        first[position + i] = (u32)fixture.sources[(i + offset) % SOURCES];
    deque_iterator(queue + 4, first, position, map);
    if (across_block) {
        map[1] = allocate(HEAP_BYTES);
        deque_iterator(queue + 0x14, map[1], 0, map + 1);
    } else {
        deque_iterator(queue + 0x14, first, position + count, map);
    }
    put(queue + 0x24, (u32)map);
    put(queue + 0x28, 2);
    put(queue + 0x2c, count);
}

static void initialize(u32 n) {
    memset(&fixture, 0, sizeof(fixture));
    fixture.event_digest = fixture.heap_digest = 2166136261u;
    const u32 tick = n & 0x80 ? 0xfffffff0u : 30 + n;
    fixture.family = n & 1;
    put(fixture.brain, fixture.family);
    put(fixture.brain + SCHEDULER_CLOCK, tick);
    put((void*)0x6e1f64, n % 16 == 14);
    put((void*)0x6a4910, 0);
    put((void*)0x6e1f0c, n & 0x20 ? 1 : 0);
    put((void*)0x5d854c, 5);
    world_ready = n % 16 != 15;
    last_error = 99;

    put(fixture.nil, (u32)fixture.nil);
    put(fixture.nil + 4, (u32)fixture.nil);
    put(fixture.nil + 8, (u32)fixture.nil);
    put(fixture.nil + 0x14, 1);
    put((void*)0x5faf50, (u32)fixture.nil);
    map_setup(fixture.brain + SCHEDULER_ACTIVE, fixture.heads[0]);
    map_setup(fixture.brain + SCHEDULER_EXECUTION, fixture.heads[1]);
    fixture.table[5] = (u32)&execute;
    fixture.table[6] = (u32)&expire;

    for (u32 i = 0; i < SOURCES; ++i) {
        u8* p = fixture.sources[i];
        p[4] = i != 3;
        put(p + 0x35, (u32)fixture.actors[i]);
        put(p + 0x3d, (n + i) % 8);
        memset(p + 0x41, 1, 8);
        put(p + 0x89, i == 1 ? 1 : i == 2 ? 2 : i == 3 ? 0 : 3);
        fixture.root_list[i] = (u32)p;
    }
    const u32 roots = n % 5 ? SOURCES : 0;
    put(fixture.brain + SCHEDULER_SOURCES + 4, (u32)fixture.root_list);
    put(fixture.brain + SCHEDULER_SOURCES + 8, (u32)(fixture.root_list + roots));
    put(fixture.brain + SCHEDULER_SOURCES + 12, (u32)(fixture.root_list + SOURCES));
    if (n % 3) {
        const u32 capacity = n % 3 == 1 ? 2 : SOURCES + 2;
        u32* memo = allocate(capacity * 4);
        put(fixture.brain + SCHEDULER_ROOTS + 4, (u32)memo);
        put(fixture.brain + SCHEDULER_ROOTS + 12, (u32)(memo + capacity));
        if (n % 7 == 2) {
            put(fixture.brain + SCHEDULER_PHASE, 4);
            put(fixture.brain + SCHEDULER_CURRENT, fixture.root_list[0]);
            memo[0] = fixture.root_list[0];
            put(fixture.brain + SCHEDULER_ROOTS + 8, (u32)(memo + 1));
        } else {
            put(fixture.brain + SCHEDULER_ROOTS + 8, (u32)memo);
        }
    }
    for (u32 q = 0; q < 3; ++q)
        deque(fixture.brain + SCHEDULER_SPECIAL + q*SCHEDULER_QUEUE_BYTES,
              (n / (q + 1)) % 4, q + n % 3, (n >> q) & 1);

    const u32 keys[] = {17, 0xfffffffd, 2, 9};
    for (u32 i = 0; i < (n % 13 ? TASKS : 0); ++i) {
        u8* task = fixture.tasks[i];
        put(task, (u32)fixture.table);
        put(task + 4, (n + i) & 1 ? 6 : 0);
        put(task + INSTALL_SOURCE, (u32)fixture.sources[i]);
        put(fixture.sources[i] + 5, (u32)task);
        put(task + INSTALL_START, tick);
        put(task + INSTALL_EXPIRY, tick + ((i == 1 && n % 7 == 2) ? 1 : 3 + 3*i));
        task[INSTALL_RESULT] = i == 2 && (n % 9 == 2);
        task[INSTALL_COMPLETE] = i == 0;
        task_write_score(task + INSTALL_VALUE, 1.f);
        put(task + INSTALL_SERIAL, keys[i]);
        put(task + 0x23, ~0u);
        put(task + INSTALL_OWNER, ~0u);
        const u32 pair[] = {keys[i], (u32)task};
        u32 output[2];
        ((InstallMapInsert)0x42b210)(fixture.brain + SCHEDULER_ACTIVE, output, pair);
        if (n % 7 == 2)
            ((InstallMapInsert)0x42b210)(fixture.brain + SCHEDULER_EXECUTION, output, pair);
    }
}

static void run(u32 n) {
    initialize(n);
    put((void*)0x6c4830, 100);
    for (u32 frame = 0; frame < FRAMES; ++frame) {
        put((void*)0x6e1f4c, (n + frame) & 1);
        put((void*)0x6e1f50, (n + frame) & 2);
        put((void*)0x6e1f54, frame % 11 == 9);
        put((void*)0x6e1f58, frame % 13 == 10);
        fixture.brain[SCHEDULER_FORCED] = n % 17 == 3 && frame == 5;
        if (frame % 7 == 6)
            fixture.brain[SCHEDULER_RESET] = 1;
        const u32 previous = get(fixture.brain + SCHEDULER_CLOCK);
        const int budget = n % 16 == 14 ? (int)((n + frame) % 6) * 251
                                       : (int)((n + 3*frame) % 24) - 2;
        ((OriginalScheduler)0x415c40)(fixture.brain, budget);
        assert(get(fixture.brain + SCHEDULER_CLOCK) == previous + 1);
        const u32 shared[] = {fixture.event_digest, fixture.heap_digest, last_error, get((void*)0x5d854c)};
        u32 hash = mix(2166136261u, shared, sizeof(shared));
        hash = mix(hash, fixture.brain, sizeof(fixture.brain));
        hash = mix(hash, fixture.sources, sizeof(fixture.sources));
        hash = mix(hash, fixture.tasks, sizeof(fixture.tasks));
        for (u32 i = 0; i < fixture.allocation; ++i)
            if (fixture.live[i])
                hash = mix(hash, fixture.arena[i], fixture.sizes[i]);
        fixture.step[frame] = hash;
    }
}

static void check_match(u32 n) {
    if (!memcmp(&expected, &fixture, sizeof(fixture)))
        return;
    printf("episode %u\n", n);
    for (u32 i = 0; i < FRAMES; ++i)
        if (expected.step[i] != fixture.step[i]) {
            printf("first differing frame %u\n", i);
            break;
        }
    for (u32 i = 0; i < sizeof(fixture); ++i)
        if (((const u8*)&expected)[i] != ((const u8*)&fixture)[i]) {
            printf("first differing byte %u\n", i);
            break;
        }
    assert(0);
}

int main(void) {
    assert(mmap((void*)ORIGINAL_BASE, ORIGINAL_LENGTH, 7,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void*)ORIGINAL_BASE);
    for (u32 i = 0; i < sizeof(original_sections) / sizeof(*original_sections); ++i)
        memcpy((void*)original_sections[i].address, original_bytes + original_sections[i].offset,
               original_sections[i].size);
    attach_exception_segment();
    const u8 retire_bytes[] = {0x83, 0xec, 0x38, 0x55, 0x8b, 0xe9};
    assert(same(0x428b40, retire_bytes, sizeof(retire_bytes)));
    assert(same(OWNER_SCHEDULER_SITE, owner_scheduler_bytes, sizeof(owner_scheduler_bytes)));
    patch(0x428b40, &retire_trace);
    patch(0x4181d0, &observe);
    patch(0x41a060, &brain1_a);
    patch(0x41d270, &brain1_b);
    patch(0x417580, &maintain);
    patch(0x428e40, &refresh);
    patch(0x428f80, &swap);
    patch(0x421f70, &immediate);
    patch(0x423590, &plan);
    patch(0x416fe0, &requeue);
    patch(0x418050, &destroy);
    patch(0x597850, &allocate);
    patch(0x597870, &release);

    fixture_primary = (u32)fixture.brain;
    u32 cached = 0, committed = 0, retained = 0, refusals = 0, plan_calls = 0, visits = 0;
    fixture_owner_count_program(&owner_cache_program, 0, 0);
    for (u32 n = 0; n < EXAMPLES; ++n) {
        copy((void*)OWNER_SCHEDULER_SITE, owner_scheduler_bytes, sizeof(owner_scheduler_bytes));
        run(n);
        memcpy(&expected, &fixture, sizeof(fixture));
        patch(OWNER_SCHEDULER_SITE, &owner_scheduler_entry);
        *(u8*)(OWNER_SCHEDULER_SITE + 5) = 0x90;
        owner_scheduler_local = 1;
        owner_slice_wire = 0;
        run(n);
        check_match(n);

        owner_scheduler_local = 0;
        fixture_reply = n % 7 != 6;
        memset(&fixture_slice, 0, sizeof(fixture_slice));
        owner_slice_wire = &fixture_slice;
        run(n);
        check_match(n);
        if (fixture_slice.committed) {
            ++committed;
            retained += fixture_slice.final_phase != 0;
            plan_calls += fixture_slice.plans;
            visits += fixture_slice.executed + fixture_slice.skipped;
            assert(fixture_reply && !(n & 1));
            assert(fixture_slice.rng_before == fixture_slice.rng_after);
        } else {
            refusals += fixture_slice.request != 0;
            assert(!fixture_reply || !fixture_slice.request);
        }

        owner_slice_wire = 0;
        owner_cache_active = 1;
        const u32 previous = scheduler_slices;
        run(n);
        check_match(n);
        const u32 added = scheduler_slices - previous;
        assert(!(n & 1) || !added);
        cached += added;
        owner_cache_active = 0;
    }
    assert(cached > EXAMPLES);
    assert(committed && retained && refusals && plan_calls && visits);
    assert(scheduler_slices && scheduler_forwarded && scheduler_plans && scheduler_resumes);
    assert(scheduler_executed && scheduler_skipped && scheduler_refills && scheduler_retirements);
    printf("{\"episodes\":%u,", EXAMPLES);
    printf("\"calls\":%u,", EXAMPLES*FRAMES);
    printf("\"cached_slices\":%u,", cached);
    printf("\"native_committed\":%u,", committed);
    printf("\"native_retained\":%u,", retained);
    printf("\"native_refused\":%u,", refusals);
    printf("\"native_plan_calls\":%u,", plan_calls);
    printf("\"native_task_visits\":%u,", visits);
    printf("\"slices\":%u,", scheduler_slices);
    printf("\"forwarded\":%u,", scheduler_forwarded);
    printf("\"plans\":%u,", scheduler_plans);
    printf("\"resumes\":%u,", scheduler_resumes);
    printf("\"executed\":%u,", scheduler_executed);
    printf("\"skipped\":%u,", scheduler_skipped);
    printf("\"refills\":%u,", scheduler_refills);
    printf("\"retirements\":%u}\n", scheduler_retirements);
    return 0;
}
