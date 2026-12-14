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
#include "../runtime/rts-controls/hostile_task_install.h"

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

enum { EXAMPLES = 1024, MAP_NODE_BYTES = 24 };
static struct Fixture {
    u8 brain[0x12000], source[0x8d], task[0x1b4], actors[2][0xe4b];
    u8 head[MAP_NODE_BYTES], nil[MAP_NODE_BYTES];
    u32 evaluators[3], saved[72], shared[8];
    u32 events[24], event_count, running, kind, fail_factory, used;
    u32 serial, tick, duration, value, owner, error, floating;
    u32 arena[1024];
} fixture, expected;

static u8* selected_slot(void) {
    return (u8*)get(fixture.brain + TASK_WINNER);
}

static const u8* map_lookup(u32 serial) {
    for (u8* node = (u8*)get(fixture.head + 4); node != fixture.nil;) {
        const u32 key = get(node + 0xc);
        if (key == serial)
            return (const u8*)get(node + 0x10);
        node = (u8*)get(node + ((int)serial < (int)key ? 0 : 8));
    }
    return 0;
}

static void check_task_published(void) {
    assert(get(fixture.source + 5) == (u32)fixture.task);
    assert(get(fixture.task + INSTALL_SOURCE) == (u32)fixture.source);
    assert(get(selected_slot()) == (u32)fixture.task);
    assert(map_lookup(fixture.serial) == fixture.task);
}

static void log_event(u32 event) {
    assert(fixture.event_count < sizeof(fixture.events) / sizeof(*fixture.events));
    fixture.events[fixture.event_count++] = event;
}

static void* allocate(u32 bytes) {
    if (fixture.running) {
        log_event(bytes);
        last_error = fixture.event_count + 100;
        if (bytes == MAP_NODE_BYTES && fixture.event_count == 1) {
            assert(get(fixture.source + 5) == (u32)fixture.task);
            assert(get(fixture.task + INSTALL_SOURCE) == (u32)fixture.source);
            assert(get(fixture.brain + INSTALL_NEXT_SERIAL) == fixture.serial);
        }
        if (bytes == (fixture.kind == 6 ? 0x1b4 : 0x14b)) {
            check_task_published();
            assert(get(fixture.brain + INSTALL_NEXT_SERIAL) == fixture.serial + 1);
            assert(get(fixture.task + INSTALL_START) == fixture.tick);
            assert(get(fixture.task + INSTALL_EXPIRY) == fixture.tick + fixture.duration);
            assert(get(fixture.task + INSTALL_SERIAL) == fixture.serial);
            assert(get(fixture.task + INSTALL_OWNER) == fixture.owner);
            assert(get(fixture.task + INSTALL_VALUE) == fixture.value);
            assert(fixture.task[INSTALL_WEIGHTED] == fixture.brain[TASK_WEIGHTED]);
            assert(!fixture.task[INSTALL_RESULT] && !fixture.task[INSTALL_COMPLETE]);
            assert(!get(fixture.task + INSTALL_SUCCESSES) && !get(fixture.task + INSTALL_ATTEMPTS));
            if (fixture.fail_factory)
                return 0;
        }
    }
    const u32 words = (bytes + 3) / 4;
    assert(words && fixture.used + words <= sizeof(fixture.arena) / sizeof(*fixture.arena));
    u32* memory = fixture.arena + fixture.used;
    fixture.used += words;
    return memory;
}

static u32 THIS training(void* model, u32 kind, const u8* features) {
    assert(model == (void*)0x6c3898 && kind == 6 && features == fixture.task + 0x17b);
    assert(get(features + 4) == (u32)fixture.saved && get(features + 8) == (u32)(fixture.saved + 72));
    check_task_published();
    assert(fixture.events[0] == MAP_NODE_BYTES && fixture.event_count == 1);
    assert(get(fixture.task + INSTALL_START) == 0xabcdef01);
    assert(get(fixture.brain + INSTALL_NEXT_SERIAL) == fixture.serial && last_error == 101);
    log_event(0x476e30);
    last_error = 73;
    return fixture.serial & 1 ? 7 : 0xffffffff;
}

static void __attribute__((naked)) install_via_original_call(u8* brain, u8* source) {
    __asm__ volatile(
        "pushl %ebx\n pushl %ebp\n movl 12(%esp), %ebx\n movl 16(%esp), %ebp\n"
        "movl $0x425b97, %eax\n jmp *%eax");
}

static void __attribute__((naked)) finish_driver(void) {
    __asm__ volatile("popl %ebp\n popl %ebx\n ret");
}

static void patch_jump(u32 address, const void* callback) {
    *(u8*)address = 0xe9;
    put((u8*)address + 1, (u32)callback - address - 5);
}

static void initialize(u32 n) {
    memset(&fixture, 0, sizeof(fixture));
    const u32 mode = n % 8;
    fixture.kind = n & 8 ? 6 : 0;
    fixture.fail_factory = (n & 0x10) != 0;
    fixture.owner = 1 + n / 16 % 6;
    fixture.serial = n & 0x20 ? n : 0xffffffff - n / 128;
    fixture.tick = n & 0x40 ? 100 + n * 13 : 0xffffffe0 + n % 17;
    fixture.duration = fixture.kind == 6 ? n * 73 % 1200 : 8;
    fixture.value = 0x3f123456 + n * 197;
    if (n & 0x80)
        fixture.value |= 0x80000000;

    for (u32 address = 0x5faf2c; address <= 0x5faf48; address += 4)
        put((void*)address, 0);
    put((void*)0x5faf50, (u32)fixture.nil);
    put(fixture.nil + 0x14, 1);
    put(fixture.head, (u32)fixture.head);
    put(fixture.head + 4, (u32)fixture.nil);
    put(fixture.head + 8, (u32)fixture.head);
    put(fixture.brain + INSTALL_ACTIVE_MAP + 4, (u32)fixture.head);
    if (n & 0x100) {
        const u32 keys[] = {fixture.serial - 2, fixture.serial + 1, fixture.serial - 3};
        for (u32 i = 0; i < sizeof(keys) / sizeof(*keys); ++i) {
            const u32 pair[] = {keys[i], (u32)fixture.brain};
            u32 inserted[2];
            ((InstallMapInsert)0x42b210)(fixture.brain + INSTALL_ACTIVE_MAP, inserted, pair);
        }
    }

    put(fixture.task, fixture.kind == 6 ? INSTALL_KIND6_VTABLE : INSTALL_FALLBACK_VTABLE);
    put(fixture.task + 4, fixture.kind);
    memset(fixture.task + 8, 0xa5, 0x37 - 8);
    put(fixture.task + INSTALL_START, 0xabcdef01);
    if (fixture.kind == 6) {
        put(fixture.task + 0x177, fixture.duration);
        put(fixture.task + 0x17f, (u32)fixture.saved);
        put(fixture.task + 0x183, (u32)(fixture.saved + 72));
        put(fixture.task + 0x187, (u32)(fixture.saved + 72));
        for (u32 i = 0; i < 72; ++i)
            fixture.saved[i] = n * 71 + i * 107;
    }

    put(fixture.source + 0x35, (u32)fixture.actors[1]);
    put(fixture.source + 0x89, 3 + n / 64 % 4);
    put(fixture.source + 0x3d, n / 16 % 8);
    if (n & 0x200)
        fixture.source[0x41 + n / 16 % 8] = 1;
    if (mode == 5)
        put(fixture.source + 0x39, (u32)fixture.head);
    if (mode == 6)
        put(fixture.source + 5, (u32)fixture.brain);
    put(fixture.actors[1] + 4, 1);
    put(fixture.actors[1] + 0xe4, 100);
    put(fixture.actors[1] + 0x174, fixture.owner);
    put(fixture.actors[0] + 0x922, n - 313);
    put(fixture.actors[0] + 0x926, mode == 1 ? 0xffffffff : n % 13);
    put((void*)0x6def58, (u32)fixture.actors);
    put((void*)0x6def5c, 2);
    put((void*)0x6df180, 2);
    put((void*)(0x643a80 + fixture.owner * 340), mode != 2);
    put((void*)(0x643a80 + fixture.owner * 340 + 0xc), 0);
    put((void*)0x644520, mode == 3 ? fixture.owner : 0);
    put((void*)0x5d854c, 3);
    put((void*)0x6e1f64, mode == 4);

    put(fixture.brain + TASK_TICK, fixture.tick);
    put(fixture.brain + TASK_BEST, fixture.value);
    put(fixture.brain + INSTALL_NEXT_SERIAL, fixture.serial);
    fixture.brain[TASK_WEIGHTED] = n / 16 % 2;
    put(fixture.brain + TASK_EVALUATORS_BEGIN, (u32)fixture.evaluators);
    put(fixture.brain + TASK_EVALUATORS_END, (u32)(fixture.evaluators + 3));
    put(fixture.brain + TASK_WINNER, (u32)(fixture.evaluators + n / 8 % 3));
    put(selected_slot(), (u32)fixture.task);
}

static void run(u32 n) {
    initialize(n);
    const unsigned short control = n % 8 == 7 ? 0x037f : 0x027f;
    __asm__ volatile("fninit\n fldcw %0" :: "m"(control));
    last_error = 41;
    fixture.running = 1;
    install_via_original_call(fixture.brain, fixture.source);
    unsigned short status, after;
    __asm__ volatile("fnstsw %0\n fnstcw %1" : "=am"(status), "=m"(after));
    assert(after == control);
    fixture.floating = status & 0x38ff;
    fixture.error = last_error;
    assert(fixture.error == fixture.event_count + 100);
    assert(get(fixture.brain + INSTALL_NEXT_SERIAL) == fixture.serial + 1);
    assert(get(fixture.source + 5) == (u32)fixture.task && map_lookup(fixture.serial) == fixture.task);
    assert(get(fixture.task + INSTALL_EXPIRY) == fixture.tick + fixture.duration);
    u8* fresh = (u8*)get(selected_slot());
    assert((fresh == 0) == fixture.fail_factory);
    if (fresh) {
        assert(fresh != fixture.task && get(fresh + 4) == fixture.kind);
        assert(get(fresh) == get(fixture.task));
        /* The engine copies unused stack allocator tags into new objects. */
        static const u32 tags[] = {
            0x37, 0xa4, 0xa5, 0xb4, 0xb5, 0xc4, 0xd4, 0x101, 0x102,
            0x111, 0x112, 0x121, 0x131, 0x15f, 0x17b,
        };
        const u32 count = fixture.kind == 6 ? 15 : 13;
        for (u32 i = 0; i < count; ++i)
            fresh[tags[i]] = 0;
    }
    for (u32 i = 0; i < 8; ++i)
        fixture.shared[i] = get((void*)(0x5faf2c + 4 * i));
}

int main(void) {
    assert(mmap((void*)ORIGINAL_BASE, ORIGINAL_LENGTH, 7,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void*)ORIGINAL_BASE);
    for (u32 i = 0; i < sizeof(original_sections) / sizeof(*original_sections); ++i)
        memcpy((void*)original_sections[i].address, original_bytes + original_sections[i].offset,
               original_sections[i].size);
    attach_exception_segment();
    assert(same(HOSTILE_INSTALL_CALL, hostile_install_call_bytes, sizeof(hostile_install_call_bytes)));
    patch_jump(0x425b9f, &finish_driver);
    patch_jump(0x597850, &allocate);
    patch_jump(0x476e30, &training);

    for (u32 example = 0; example < EXAMPLES; ++example) {
        copy((void*)HOSTILE_INSTALL_CALL, hostile_install_call_bytes, sizeof(hostile_install_call_bytes));
        run(example);
        memcpy(&expected, &fixture, sizeof(fixture));
        put((void*)(HOSTILE_INSTALL_CALL + 1), (u32)&hostile_install_entry - HOSTILE_INSTALL_CALL - 5);
        run(example);
        if (memcmp(&expected, &fixture, sizeof(fixture))) {
            printf("case %u\n", example);
            const u8* original = (const u8*)&expected;
            const u8* native = (const u8*)&fixture;
            for (u32 i = 0; i < sizeof(fixture); ++i)
                if (original[i] != native[i]) {
                    printf("first differing byte %u\n", i);
                    break;
                }
            assert(0);
        }
    }
    assert(hostile_install_kind6 == 192 && hostile_install_fallback == 192 &&
           hostile_install_forwarded == 640 && hostile_install_empty == 192);
    printf("{\"cases\":%u,", EXAMPLES);
    printf("\"native_kind6\":%u,", hostile_install_kind6);
    printf("\"native_kind0\":%u,", hostile_install_fallback);
    printf("\"forwarded\":%u,", hostile_install_forwarded);
    printf("\"native_empty_factory\":%u}\n", hostile_install_empty);
    return 0;
}
