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
static int world(void) { return 1; }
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
#include "../runtime/rts-controls/hostile_task_replacement.h"
#include "../runtime/rts-controls/hostile_task_install.h"
#include "../runtime/rts-controls/hostile_task_retirement.h"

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

enum {
    EXAMPLES = 1024, TASKS = 4, NODE_BYTES = 24, NODES = 2 * TASKS,
    PENDING_MAP = 0x11dc3, SOURCE_BYTES = 0x8d,
    EVENT_EXPIRE = 1, EVENT_TRAIN, EVENT_ERASE, EVENT_REQUEUE, EVENT_DESTROY, EVENT_FREE,
};
typedef void (THIS *RetireTasks)(u8*);

static struct Fixture {
    u8 brain[0x12000], tasks[TASKS][0x1b4], sources[TASKS][SOURCE_BYTES];
    u8 children[TASKS][SOURCE_BYTES], actors[2][0xe4b];
    u8 heads[2][NODE_BYTES], nil[NODE_BYTES], nodes[NODES][NODE_BYTES];
    u32 child_slots[TASKS], expiry_table[7], allocation, freed_nodes, freed_tasks;
    struct Event { u32 kind, object, argument; } events[6 * TASKS + NODES];
    u32 event_count, epoch, activity, error, floating, expected_retain, expected_expiry;
} fixture, expected;

static const u8* lookup(const u8* map, u32 key) {
    const u8* head = (const u8*)get(map + 4);
    for (const u8* node = (const u8*)get(head + 4); node != fixture.nil;) {
        const u32 serial = get(node + 12);
        if (key == serial)
            return (const u8*)get(node + 16);
        node = (const u8*)get(node + ((int)key < (int)serial ? 0 : 8));
    }
    return 0;
}

static void log_event(u32 kind, u32 object, u32 argument) {
    assert(fixture.event_count < sizeof(fixture.events) / sizeof(*fixture.events));
    assert(last_error == 100 + fixture.event_count);
    struct Event* event = fixture.events + fixture.event_count++;
    *event = (struct Event){kind, object, argument};
    last_error = 100 + fixture.event_count;
}

static void* allocate(u32 bytes) {
    assert(bytes == NODE_BYTES && fixture.allocation < NODES);
    return fixture.nodes[fixture.allocation++];
}

static void release(void* object) {
    const u32 address = (u32)object;
    if (address >= (u32)fixture.nodes && address < (u32)fixture.nodes + sizeof(fixture.nodes)) {
        const u32 slot = (address - (u32)fixture.nodes) / NODE_BYTES;
        assert(!(fixture.freed_nodes & (1u << slot)));
        fixture.freed_nodes |= 1u << slot;
        log_event(EVENT_ERASE, slot, 0);
    } else {
        assert(address >= (u32)fixture.tasks && address < (u32)fixture.tasks + sizeof(fixture.tasks));
        const u32 slot = (address - (u32)fixture.tasks) / sizeof(*fixture.tasks);
        assert(!(fixture.freed_tasks & (1u << slot)));
        fixture.freed_tasks |= 1u << slot;
        log_event(EVENT_FREE, slot, 0);
    }
}

static void THIS expire(u8* task) {
    const u8* source = (const u8*)get(task + INSTALL_SOURCE);
    const u32 serial = get(task + INSTALL_SERIAL);
    assert(get(source + 5) == (u32)task && lookup(fixture.brain + INSTALL_ACTIVE_MAP, serial) == task);
    log_event(EVENT_EXPIRE, serial, 0);
}

static void THIS feedback(void* model, u32 training, u32 category) {
    assert(model == (void*)0x6c3898 && category <= 2);
    log_event(EVENT_TRAIN, training, category);
}

static void THIS requeue(u8* brain, u8* source) {
    const u32 index = (u32)(source - fixture.sources[0]) / SOURCE_BYTES;
    assert(brain == fixture.brain && index < TASKS && !get(source + 5));
    assert(get((void*)0x5d854c) == 2);
    log_event(EVENT_REQUEUE, index, 0);
}

static void THIS destroy(u8* task) {
    const u8* source = (const u8*)get(task + INSTALL_SOURCE);
    const u32 serial = get(task + INSTALL_SERIAL);
    assert(!get(source + 5) && !lookup(fixture.brain + INSTALL_ACTIVE_MAP, serial));
    assert(!lookup(fixture.brain + PENDING_MAP, serial));
    log_event(EVENT_DESTROY, serial, 0);
}

static void patch(u32 address, const void* callback) {
    *(u8*)address = 0xe9;
    put((u8*)address + 1, (u32)callback - address - 5);
}

static void setup_map(u8* map, u8* head) {
    put(head, (u32)head);
    put(head + 4, (u32)fixture.nil);
    put(head + 8, (u32)head);
    put(map + 4, (u32)head);
}

static void initialize(u32 n) {
    memset(&fixture, 0, sizeof(fixture));
    /* Signed engine clocks are tested on both sides of the high bit. */
    const u32 start = n & 64 ? 0xffffffd0 : n & 128 ? 0x7fffffce : 40 + n;
    const u32 tick = start + 75;
    const u32 force = (n % 41) == 5;
    const u32 inhibit = (n / 41) & 1;
    const u32 owner = n % 9 == 8 ? ~0u : n % 8;
    put(fixture.brain + TASK_TICK, tick);
    fixture.brain[0x18] = force;
    put((void*)0x6e1f0c, inhibit);
    put((void*)0x6e1f64, n % 16 == 14);
    put((void*)0x5d854c, 2);
    task_write_score((void*)0x5d8658, .5f);
    put(fixture.nil + 0x14, 1);
    put((void*)0x5faf50, (u32)fixture.nil);
    setup_map(fixture.brain + INSTALL_ACTIVE_MAP, fixture.heads[0]);
    setup_map(fixture.brain + PENDING_MAP, fixture.heads[1]);

    put((void*)0x6def58, (u32)fixture.actors);
    put((void*)0x6def5c, 2);
    if (owner < 8) {
        u8* row = (u8*)(0x643a80 + 340 * owner);
        put(row, n & 32 ? 1 : 0);
        put(row + 0xc, 1);
    }
    put(fixture.actors[1] + 0x922, 1);
    put(fixture.actors[1] + 0x926, 0);
    put(fixture.expiry_table + 6, (u32)&expire);
    const u32 order[] = {3, 1, 4, 2};
    const u8 modes[][4] = {
        {0, 1, 2, 3}, {4, 5, 6, 7}, {1, 7, 3, 0}, {2, 4, 5, 0},
    };
    const u32 set = n % 4;
    for (u32 i = 0; i < TASKS; ++i) {
        const u32 mode = modes[set][i];
        u8* task = fixture.tasks[i];
        u8* source = fixture.sources[i];
        const u32 serial = n & 256 ? order[i] - 3u : n * 4 + order[i];
        source[4] = mode != 4 && mode != 6;
        put(source + 5, (u32)task);
        put(source + 0x89, n & 16 ? 2 : 3);
        put(source + 0x3d, n / 8 % 8);
        memset(source + 0x41, 1, 8);
        if ((n + i) & 8) {
            u8* child = fixture.children[i];
            put(child + 0x35, (u32)fixture.actors);
            put(child + 0x39, (u32)source);
            put(child + 0x89, 3);
            memset(child + 0x41, 1, 8);
            fixture.child_slots[i] = (u32)child;
            put(source + 0x29, (u32)&fixture.child_slots[i]);
            put(source + 0x2d, (u32)(&fixture.child_slots[i] + 1));
            put(source + 0x31, get(source + 0x2d));
        } else {
            put(source + 0x35, (u32)fixture.actors);
        }
        put(task, (u32)fixture.expiry_table);
        put(task + 4, mode & 1 ? 6 : 0);
        put(task + INSTALL_SOURCE, (u32)source);
        put(task + INSTALL_START, start);
        put(task + INSTALL_EXPIRY, mode == 1 || mode == 5 || mode == 6 ? tick : tick + 25);
        task[INSTALL_RESULT] = mode == 1 || mode == 2 || mode == 5;
        task[INSTALL_COMPLETE] = mode == 7;
        task_write_score(task + INSTALL_VALUE, mode == 3 || mode == 4 || mode == 5 ? .5f : 1.f);
        task_write_score(task + INSTALL_BASELINE, owner != ~0u && (n & 32) ? 1.f : 0.f);
        put(task + INSTALL_SERIAL, serial);
        put(task + 0x23, n & 512 ? serial & 7 : ~0u);
        put(task + INSTALL_OWNER, owner);
        put(task + INSTALL_ATTEMPTS, 99);
        const int retiring_by_progress = mode == 3 || mode == 5;
        const int forcing = force && !inhibit;
        if (!retiring_by_progress && !forcing && (mode == 1 || mode == 6))
            ++fixture.expected_expiry;
        if (!retiring_by_progress && !forcing && (mode == 0 || mode == 4 || mode == 7))
            fixture.expected_retain |= 1u << i;

        const u32 pair[] = {serial, (u32)task};
        u32 inserted[2];
        ((InstallMapInsert)0x42b210)(fixture.brain + INSTALL_ACTIVE_MAP, inserted, pair);
        if ((n + i) % 3 != 0)
            ((InstallMapInsert)0x42b210)(fixture.brain + PENDING_MAP, inserted, pair);
    }
}

static void run(u32 n) {
    initialize(n);
    const unsigned short control = n % 16 == 15 ? 0x037f : 0x027f;
    __asm__ volatile("fninit\n fldcw %0" :: "m"(control));
    last_error = 100;
    ((RetireTasks)0x428b40)(fixture.brain);
    unsigned short status, after;
    __asm__ volatile("fnstsw %0\n fnstcw %1" : "=am"(status), "=m"(after));
    assert(after == control);
    fixture.floating = status & 0x38ff;
    fixture.activity = get((void*)0x5d854c);
    fixture.error = last_error;
    assert(fixture.activity == 2 && fixture.error == 100 + fixture.event_count);
    u32 expiries = 0;
    for (u32 i = 0; i < fixture.event_count; ++i)
        expiries += fixture.events[i].kind == EVENT_EXPIRE;
    assert(expiries == fixture.expected_expiry);
    assert(fixture.freed_tasks == ((1u << TASKS) - 1) - fixture.expected_retain);
    for (u32 i = 0; i < TASKS; ++i) {
        const u8* task = fixture.tasks[i];
        const u32 key = get(task + INSTALL_SERIAL);
        const int kept = (fixture.expected_retain & (1u << i)) != 0;
        const u8* pending = kept && (n + i) % 3 != 0 ? task : 0;
        assert(lookup(fixture.brain + INSTALL_ACTIVE_MAP, key) == (kept ? task : 0));
        assert(lookup(fixture.brain + PENDING_MAP, key) == pending);
    }
}

int main(void) {
    assert(mmap((void*)ORIGINAL_BASE, ORIGINAL_LENGTH, 7,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void*)ORIGINAL_BASE);
    for (u32 i = 0; i < sizeof(original_sections) / sizeof(*original_sections); ++i)
        memcpy((void*)original_sections[i].address, original_bytes + original_sections[i].offset,
               original_sections[i].size);
    attach_exception_segment();
    assert(same(HOSTILE_RETIREMENT_SITE, hostile_retirement_bytes, sizeof(hostile_retirement_bytes)));
    patch(0x597850, &allocate);
    patch(0x597870, &release);
    patch(0x477040, &feedback);
    patch(0x416fe0, &requeue);
    patch(0x418050, &destroy);

    for (u32 n = 0; n < EXAMPLES; ++n) {
        copy((void*)HOSTILE_RETIREMENT_SITE, hostile_retirement_bytes, sizeof(hostile_retirement_bytes));
        run(n);
        memcpy(&expected, &fixture, sizeof(fixture));
        patch(HOSTILE_RETIREMENT_SITE, &hostile_retirement_entry);
        for (u32 i = 5; i < sizeof(hostile_retirement_bytes); ++i)
            *(u8*)(HOSTILE_RETIREMENT_SITE + i) = 0x90;
        run(n);
        if (memcmp(&expected, &fixture, sizeof(fixture))) {
            printf("case %u\n", n);
            const u8* original = (const u8*)&expected;
            const u8* native = (const u8*)&fixture;
            for (u32 i = 0; i < sizeof(fixture); ++i) {
                if (original[i] != native[i]) {
                    printf("first differing byte %u\n", i);
                    break;
                }
            }
            assert(0);
        }
    }
    u32 decisions = 0;
    for (u32 i = 0; i < RETIRE_DECISIONS; ++i) {
        assert(retirement_counts[i]);
        decisions += retirement_counts[i];
    }
    assert(decisions == EXAMPLES * TASKS);
    printf("{\"sweeps\":%u,", EXAMPLES);
    printf("\"decisions\":%u,", decisions);
    printf("\"forwarded\":%u,", retirement_counts[RETIRE_FORWARD]);
    printf("\"retained\":%u,", retirement_counts[RETIRE_KEEP]);
    printf("\"progress\":%u,", retirement_counts[RETIRE_PROGRESS]);
    printf("\"expired\":%u,", retirement_counts[RETIRE_EXPIRY]);
    printf("\"completed\":%u,", retirement_counts[RETIRE_COMPLETE]);
    printf("\"forced\":%u}\n", retirement_counts[RETIRE_FORCED]);
    return 0;
}
