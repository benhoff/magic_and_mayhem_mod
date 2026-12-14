#ifdef MNM_SOURCE_WINE
#pragma code_seg(".text$z")
#include "original-pe32-image.h"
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
typedef u32 (THIS *TaskSourceBegin)(void*);
typedef u8* (THIS *TaskSourceRead)(void*, u32);
#include "../runtime/rts-controls/source_queue.h"

#include "../runtime/rts-controls/friendly_source_commit.h"

static void patch(u32 address, const void* target) {
    *(u8*)address = 0xe9;
    put((u8*)address + 1, (u32)target - address - 5);
}

static void put_body(u32 site, const u8* bytes, u32 size) {
    copy((void*)site, bytes, size);
#ifdef MNM_SOURCE_WINE
    assert(FlushInstructionCache(GetCurrentProcess(), (void*)site, size));
#endif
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
    CASES = 1024, NODES = 8, ACTORS = 5, VECTOR_WORDS = 16, BLOCK_WORDS = 1024,
    ACTOR_BYTES = 0xe4b, CHILD_FIRST = 0x29, CHILD_LAST = 0x2d, CURSOR_NESTED = 0x69,
    NODE_ACTIVITY = 0x89, ACTOR_OWNER = 0x174, PLANNER_RESTART = 0x11dd3,
    PLANNER_STAGE = 0x11dd4, PLANNER_SCORE = 0x11ddd,
};
enum {
    EVENT_ALLOC = 1, EVENT_FREE, EVENT_ACTIVE_ERASE, EVENT_PENDING_ERASE,
    EVENT_TRAINING, EVENT_DESTROY, EVENT_INSTALL, EVENT_REFRESH,
};
static struct Fixture {
    u8 brain[0x12000], nodes[NODES][FRIENDLY_NODE_BYTES], actors[ACTORS][ACTOR_BYTES], tasks[2][0x37];
    u32 definitions[ACTORS], children[NODES][VECTOR_WORDS], roots[VECTOR_WORDS], pending[VECTOR_WORDS];
    u32 maps[3][2], blocks[3][2][BLOCK_WORDS];
    u32 arena[12288], used, events, installed, released, trained, mode, error;
    struct Event { u32 type, value, mode; } trace[128];
    unsigned short fpu_status, fpu_control;
} fixture, reference;
static u8 split_hook[sizeof(friendly_split_bytes)], merge_hook[sizeof(friendly_merge_bytes)];

static void event(u32 type, u32 value) {
    assert(fixture.events < sizeof(fixture.trace) / sizeof(*fixture.trace));
    struct Event* point = fixture.trace + fixture.events++;
    point->type = type;
    point->value = value;
    point->mode = get((const void*)SOURCE_MODE);
}
static void* allocate(u32 size) {
    const u32 count = (size + 3) / 4;
    assert(count && fixture.used + count <= sizeof(fixture.arena) / 4);
    u32* result = fixture.arena + fixture.used;
    fixture.used += count;
    event(EVENT_ALLOC, size);
    return result;
}
static void release(void* address) {
    assert(!address || ((u32)address >= (u32)&fixture && (u32)address < (u32)(&fixture + 1)));
    event(EVENT_FREE, (u32)address);
}
static void THIS erase_task(u8* map, const void* key) {
    const u32 offset = (u32)(map - fixture.brain);
    assert(offset == FRIENDLY_ACTIVE_TASKS || offset == FRIENDLY_PENDING_TASKS);
    event(offset == FRIENDLY_ACTIVE_TASKS ? EVENT_ACTIVE_ERASE : EVENT_PENDING_ERASE, get(key));
}
static void THIS train_free(void* manager, u32 training) {
    assert(manager == (void*)0x6c3898);
    ++fixture.trained;
    event(EVENT_TRAINING, training);
}
static void THIS destroy(u8* task) {
    assert(task == fixture.tasks[0] || task == fixture.tasks[1]);
    assert(!get((u8*)get(task + FRIENDLY_TASK_SOURCE) + SOURCE_RECIPIENT));
    ++fixture.released;
    event(EVENT_DESTROY, (u32)task);
}
static void THIS install(u8* brain, u8* source) {
    assert(brain == fixture.brain);
    assert(source && !get(source + SOURCE_PARENT) && !get(source + SOURCE_RECIPIENT));
    fixture.installed = (u32)source;
    event(EVENT_INSTALL, (u32)source);
}
static void THIS refresh(u8* brain) {
    assert(brain == fixture.brain);
    assert(!brain[0x19]);
    event(EVENT_REFRESH, fixture.installed);
}

static void vector(u8* object, u32* data, u32 count, u32 capacity) {
    put(object + 4, (u32)data);
    put(object + 8, (u32)(data + count));
    put(object + 12, (u32)(data + capacity));
}

static void children(u32 parent, u32 count, u32 spare) {
    u8* node = fixture.nodes[parent];
    u32* members = fixture.children[parent];
    vector(node + FRIENDLY_CHILDREN, members, count, spare ? VECTOR_WORDS : count);
    for (u32 i = 0; i < count; ++i)
        put((u8*)members[i] + SOURCE_PARENT, (u32)node);
    node[FRIENDLY_FREE + 4] = 0;
    put(node + FRIENDLY_POSITIONS + 4 * 4, (u32)(members + count));
}

static void deque_iterator(u8* target, u32* block, u32 index, u32* map) {
    put(target, (u32)block);
    put(target + 4, (u32)(block + BLOCK_WORDS));
    put(target + 8, (u32)(block + index));
    put(target + 12, (u32)map);
}

static void seed_queue(u32 which, u32 n, const u8* partner) {
    if ((n / 16 + which) % 8 == 0)
        return;
    u8* queue = fixture.brain + SOURCE_GENERAL + 0x30 * which;
    u32* map = fixture.maps[which];
    u32* first = fixture.blocks[which][0];
    u32* second = fixture.blocks[which][1];
    const int cross = ((n >> which) & 8) != 0;
    const u32 start = cross ? BLOCK_WORDS - 3 : 12;
    const u32 finish = n % 8 + 2;
    const u32 count = cross ? 3 + finish : finish;
    map[0] = (u32)first;
    if (cross)
        map[1] = (u32)second;
    deque_iterator(queue + 4, first, start, map);
    deque_iterator(queue + 20, cross ? second : first, cross ? finish : start + finish, map + cross);
    put(queue + 0x24, (u32)map);
    put(queue + 0x28, 2);
    put(queue + SOURCE_DEQUE_COUNT, count);
    for (u32 index = 0; index < count; ++index) {
        const u32 at = start + index;
        u32* slot = at < BLOCK_WORDS ? first + at : second + at - BLOCK_WORDS;
        *slot = (u32)((n + index * 3 + which) % 4 ? fixture.nodes[7] : partner);
    }
}

static void bind(u32 slot, u32 n, u8* source) {
    u8* task = fixture.tasks[slot];
    put(source + SOURCE_RECIPIENT, (u32)task);
    put(task + FRIENDLY_TASK_SOURCE, (u32)source);
    put(task + FRIENDLY_TASK_KEY, slot + 0x40);
    put(task + FRIENDLY_TASK_TRAINING, n % 3 == 0 ? ~0u : slot + 91);
    put(task + 0x1b, 0x3f400000); /* previous value .75 */
    task[0x15] = slot || n % 19 != 0;
    task[0x1a] = !task[0x15]; /* a healthy held task can refuse the commit */
}

static u8* initialize(u32 n) {
    memset(&fixture, 0, sizeof(fixture));
    memset(fixture.arena, 0xa5, sizeof(fixture.arena));
    u8* brain = fixture.brain;
    const u32 family = (n >> 1) & 1;
    const u32 split = n & 1;
    put(brain, family);
    brain[0x19] = n % 13 != 0;
    put(brain + PLANNER_STAGE, 5);
    put(brain + FRIENDLY_PROPOSAL, split ? FRIENDLY_SPLIT : FRIENDLY_MERGE);
    put(brain + PLANNER_SCORE, 0x3f000000);
    put(brain + 0x11fdc, 0x3d000000);
    for (u32 index = 0; index < NODES; ++index) {
        u8* node = fixture.nodes[index];
        put(node, family);
        node[4] = !family;
        memset(node + FRIENDLY_FREE, 1, 8);
        put(node + FRIENDLY_CURSOR, (n + index) % 8);
        put(node + 9, ~0u);
        if (index >= ACTORS)
            continue;
        u8* actor = fixture.actors[index];
        put(node + FRIENDLY_ACTOR, (u32)actor);
        put(node + NODE_ACTIVITY, index == 1 && n % 17 == 0 ? 2 : 3);
        put(actor + ACTOR_OWNER, index == 1 && !split && n % 19 == 0 ? 3 : 2);
        fixture.definitions[index] = (n + index) % 7 == 0 ? 25 : 3;
        put(actor + SOURCE_ACTOR_DEFINITION, (u32)&fixture.definitions[index]);
        put(actor + SOURCE_ACTOR_BUSY, n % 5 == 0);
    }
    u32 left_id = 0, right_id = 1;
    if (split) {
        left_id = 5;
        fixture.children[5][0] = (u32)fixture.nodes[0];
        fixture.children[5][1] = (u32)fixture.nodes[1];
        fixture.children[5][2] = (u32)fixture.nodes[2];
        fixture.children[5][3] = (u32)fixture.nodes[3];
        if (n & 4) {
            fixture.children[5][1] = (u32)fixture.nodes[6];
            fixture.children[6][0] = (u32)fixture.nodes[1];
            fixture.children[6][1] = (u32)fixture.nodes[4];
            children(6, 2, n & 32);
        }
        children(5, n & 8 ? 4 : 3, n & 64);
        const u32 mask = (n / 16) & 1;
        put(brain + FRIENDLY_PARTITION, mask);
        u8* row = brain + FRIENDLY_PARTITIONS + mask * FRIENDLY_PARTITION_BYTES;
        if (n % 31)
            row[0] = 1;
        row[2] = n % 31 && n % 7 == 0;
    } else {
        if (n & 4) {
            left_id = 5;
            fixture.children[5][0] = (u32)fixture.nodes[0];
            fixture.children[5][1] = (u32)fixture.nodes[2];
            children(5, n & 16 ? 2 : 1, n & 64);
        }
        if (n & 8) {
            right_id = 6;
            fixture.children[6][0] = (u32)fixture.nodes[1];
            fixture.children[6][1] = (u32)fixture.nodes[3];
            children(6, n & 32 ? 2 : 1, n & 128);
        }
        put(brain + FRIENDLY_PARTNER, (u32)fixture.nodes[right_id]);
    }

    for (u32 index = 0; index < NODES; ++index)
        fixture.roots[index] = (u32)fixture.nodes[index];
    for (u32 index = 0; index < 12; ++index)
        fixture.pending[index] = (u32)fixture.nodes[(n + index) % 3 ? 7 : right_id];
    vector(brain + SOURCE_LIST, fixture.roots, NODES, n & 32 ? VECTOR_WORDS : NODES);
    vector(brain + SOURCE_ROOTS_PENDING, fixture.pending, n % 12, VECTOR_WORDS);
    for (u32 index = 0; index < 3; ++index)
        seed_queue(index, n, fixture.nodes[right_id]);
    if (n & 16)
        bind(0, n, fixture.nodes[left_id]);
    if (!split && n & 32)
        bind(1, n, fixture.nodes[right_id]);
    put((void*)SOURCE_MODE, n % 4);
#ifdef MNM_SOURCE_WINE
    put((void*)0x6f34e0, 0x6cbb78);
    put((void*)0x6cbb7c, n % 9 ? 2 : 1);
    put((void*)0x689920, 5);
    put((void*)0x68991c, 0);
    put((void*)0x6c4634, 0);
    *(u8*)0x6c4859 = 0;
#else
    world_ready = n % 9 != 0;
#endif
    SetLastError(42);
    return fixture.nodes[left_id];
}

static void invoke(u32 n) {
    u8* source = initialize(n);
    const unsigned short control = n & 16 ? 0x027f : 0x037f;
    __asm__ volatile("fninit\n fldcw %0" :: "m"(control));
    u32 budget[] = {0, 0, 1};
    ((void (THIS *)(u8*, u8*, u32*))0x423590)(fixture.brain, source, budget);
    __asm__ volatile("fnstsw %0\n fnstcw %1" : "=am"(fixture.fpu_status), "=m"(fixture.fpu_control));
    fixture.fpu_status &= 0x38ff;
    fixture.mode = get((const void*)SOURCE_MODE);
    fixture.error = GetLastError();
    assert(budget[2] == 1 && fixture.fpu_control == control && fixture.error == 42);
    assert(fixture.brain[PLANNER_RESTART]);
}

static void compare(u32 n) {
    const u8* expected = (const u8*)&reference;
    const u8* actual = (const u8*)&fixture;
    for (u32 i = 0; i < sizeof(fixture); ++i) {
        if (expected[i] == actual[i])
            continue;
#ifdef MNM_SOURCE_WINE
        const u32 mismatch[] = {n, i, expected[i], actual[i]};
        HANDLE file = CreateFileA("difference.bin", 0x40000000, 1, 0, 2, 0, 0);
        u32 written;
        WriteFile(file, mismatch, sizeof(mismatch), &written, 0);
        CloseHandle(file);
#else
        printf("case %u ", n);
        printf("offset %u ", i);
        printf("expected %u ", expected[i]);
        printf("actual %u\n", actual[i]);
#endif
        assert(0);
    }
}

#ifdef MNM_SOURCE_WINE
void start(void) {
    original_map();
#else
int main(void) {
    assert(mmap((void*)ORIGINAL_BASE, ORIGINAL_LENGTH, PROT_READ|PROT_WRITE|PROT_EXEC,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void*)ORIGINAL_BASE);
    for (u32 i = 0; i < sizeof(original_sections) / sizeof(*original_sections); ++i)
        copy((void*)original_sections[i].address, original_bytes + original_sections[i].offset,
             original_sections[i].size);
    fs_setup();
#endif
    assert(same(FRIENDLY_SPLIT_SITE, friendly_split_bytes, sizeof(split_hook)));
    assert(same(FRIENDLY_MERGE_SITE, friendly_merge_bytes, sizeof(merge_hook)));
#ifdef MNM_SOURCE_WINE
    HANDLE dll = LoadLibraryA("MnmRtsControls.dll");
    assert(dll && (u32)dll > 0x6f0000);
#else
    patch(FRIENDLY_SPLIT_SITE, &friendly_split_entry);
    patch(FRIENDLY_MERGE_SITE, &friendly_merge_entry);
#endif
    copy(split_hook, (const void*)FRIENDLY_SPLIT_SITE, sizeof(split_hook));
    copy(merge_hook, (const void*)FRIENDLY_MERGE_SITE, sizeof(merge_hook));
    assert(split_hook[0] == 0xe9 && merge_hook[0] == 0xe9);
#ifdef MNM_SOURCE_WINE
    assert(((FRIENDLY_SPLIT_SITE + 5 + get(split_hook + 1)) & ~0xfffffu) == ((u32)dll & ~0xfffffu));
    assert(((FRIENDLY_MERGE_SITE + 5 + get(merge_hook + 1)) & ~0xfffffu) == ((u32)dll & ~0xfffffu));
#endif
    patch(0x597850, &allocate);
    patch(0x597870, &release);
    patch(0x42b7c0, &erase_task);
    patch(0x477020, &train_free);
    patch(0x418050, &destroy);
    patch(0x4289e0, &install);
    patch(0x428f80, &refresh);

    u32 completed = 0, released = 0, trained = 0;
    for (u32 n = 0; n < CASES; ++n) {
        put_body(FRIENDLY_SPLIT_SITE, friendly_split_bytes, sizeof(split_hook));
        put_body(FRIENDLY_MERGE_SITE, friendly_merge_bytes, sizeof(merge_hook));
        invoke(n);
        copy(&reference, &fixture, sizeof(fixture));
        put_body(FRIENDLY_SPLIT_SITE, split_hook, sizeof(split_hook));
        put_body(FRIENDLY_MERGE_SITE, merge_hook, sizeof(merge_hook));
        invoke(n);
        compare(n);
        completed += !!fixture.installed;
        released += fixture.released;
        trained += fixture.trained;
    }
#ifdef MNM_SOURCE_WINE
    assert(FreeLibrary(dll));
    HANDLE report = CreateFileA("compared.bin", 0x40000000, 1, 0, 2, 0, 0);
    const u32 counts[] = {CASES, completed, released, trained};
    u32 written;
    assert(report != (HANDLE)-1);
    assert(WriteFile(report, counts, sizeof(counts), &written, 0) && written == sizeof(counts));
    assert(CloseHandle(report));
    ExitProcess(0);
#else
    printf("{\"cases\":%u,", CASES);
    printf("\"completed\":%u,", completed);
    printf("\"released\":%u,", released);
    printf("\"training_releases\":%u,", trained);
    printf("\"splits\":%u,", friendly_commit_counts[FRIENDLY_SPLITS]);
    printf("\"merges\":%u,", friendly_commit_counts[FRIENDLY_MERGES]);
    printf("\"forwarded\":%u,", friendly_commit_counts[FRIENDLY_FORWARDED]);
    printf("\"native_retired\":%u,", friendly_commit_counts[FRIENDLY_RETIRED]);
    printf("\"moved\":%u,", friendly_commit_counts[FRIENDLY_MOVED]);
    printf("\"groups\":%u,", friendly_commit_counts[FRIENDLY_GROUPS]);
    printf("\"out_of_memory\":%u}\n", friendly_commit_counts[FRIENDLY_OOM]);
    return 0;
#endif
}
