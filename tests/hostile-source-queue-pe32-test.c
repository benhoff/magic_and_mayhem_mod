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

enum {
    CASES = 512, NODES = 8, ACTORS = 5, NODE_BYTES = 0x8d, ACTOR_BYTES = 0xe4b,
    NODE_CHILDREN = 0x29, NODE_ACTOR = 0x35, NODE_CURSOR = 0x3d, NODE_FREE = 0x41,
    NODE_ACTIVITY = 0x89, WORDS_PER_BLOCK = 1024,
};
static struct Fixture {
    u8 brain[0x12000], sources[NODES][NODE_BYTES], actors[ACTORS][ACTOR_BYTES];
    u32 definitions[ACTORS], children[NODES][3], list[NODES];
    u32 roots[3][18], maps[3][4], blocks[3][2][WORDS_PER_BLOCK];
    u32 used, allocated, released, releases[48], arena[16384];
} fixture, admission_expected, maintenance_expected;

typedef void (THIS *SourceAdmission)(u8*, u8*);
static unsigned char hook_admit[sizeof(source_admission_bytes)];
static unsigned char hook_maintain[sizeof(source_maintenance_bytes)];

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

static void* allocate(u32 size) {
    const u32 words = (size + 3) / 4;
    assert(words && fixture.used + words <= sizeof(fixture.arena) / 4);
    u32* base = fixture.arena + fixture.used;
    fixture.used += words;
    ++fixture.allocated;
    return base;
}

static void release(void* address) {
    assert(!address || ((u32)address >= (u32)&fixture && (u32)address < (u32)(&fixture + 1)));
    assert(fixture.released < sizeof(fixture.releases) / 4);
    fixture.releases[fixture.released++] = (u32)address;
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

static void vector(u8* owner, u32* begin, u32 count, u32 capacity) {
    put(owner + 4, (u32)begin);
    put(owner + 8, (u32)(begin + count));
    put(owner + 12, (u32)(begin + capacity));
}

static void iterator(u8* base, u32* block, u32 offset, u32* map) {
    put(base, (u32)block);
    put(base + 4, (u32)(block + WORDS_PER_BLOCK));
    put(base + 8, (u32)(block + offset));
    put(base + 12, (u32)map);
}

static void deque(u32 which, u32 n, u8* lookup, int maintenance) {
    u8* queue = fixture.brain + SOURCE_GENERAL + 0x30 * which;
    const u32 mode = (n / 8 + which) % 8;
    if (!mode)
        return;
    u32* map = fixture.maps[which];
    u32* first = fixture.blocks[which][0];
    u32* second = fixture.blocks[which][1];
    const u32 leading = mode == 1 || mode == 4 ? 1 : 0;
    const int crosses = mode >= 4;
    const int at_front = mode == 3 || ((mode == 2 || mode == 5) && n & 0x40);
    const u32 start = at_front ? 0 : (crosses ? WORDS_PER_BLOCK - (n % 4 + 1) : 12);
    const u32 right = crosses ? n % 11 + 2 : n % 11 + 1;
    const u32 count = crosses ? WORDS_PER_BLOCK - start + right : right;
    map[leading] = (u32)first;
    const u32 finish_block = leading + crosses;
    map[finish_block] = (u32)(crosses ? second : first);
    iterator(queue + 4, first, start, map + leading);
    iterator(queue + 20, crosses ? second : first, crosses ? right : start + right, map + finish_block);
    put(queue + 0x24, (u32)map);
    put(queue + 0x28, 4);
    put(queue + 0x2c, count);
    for (u32 i = 0; i < count; ++i) {
        u32* slot = start + i < WORDS_PER_BLOCK ? first + start + i : second + start + i - WORDS_PER_BLOCK;
        const int match = maintenance ? (n + 3 * i + which) % 5 == 0 : n % 3 == 0 && i == count / 2;
        *slot = (u32)(match ? lookup : fixture.sources[(n + 3 * i) % NODES]);
    }
}

static void group(u32 parent, u32 offset, u32 count, u32 first) {
    u8* node = fixture.sources[parent];
    u32* children = fixture.children[parent];
    if (!count)
        return;
    for (u32 i = 0; i < count; ++i) {
        children[i] = (u32)fixture.sources[first + i];
        put(fixture.sources[first + i] + SOURCE_PARENT, (u32)node);
    }
    put(node + NODE_CHILDREN, (u32)children);
    put(node + NODE_CHILDREN + 4, (u32)(children + count));
    put(node + NODE_CHILDREN + 8, (u32)(children + offset));
}

static u8* initialize(u32 n, int maintenance) {
    memset(&fixture, 0, sizeof(fixture));
    const u32 family = n / 2 % 2;
    put(fixture.brain, family);
    for (u32 i = 0; i < NODES; ++i) {
        u8* node = fixture.sources[i];
        put(node + NODE_CURSOR, (n + i) % 8);
        memset(node + NODE_FREE, n % 5 ? 1 : 0, 8);
        put(node + NODE_ACTIVITY, (n / 3 + i) % 5 ? n / (1 + i) % 4 : ~0u);
        if (i >= 3) {
            u8* actor = fixture.actors[i - 3];
            static const u32 classes[] = {0, 1, 24, 25, 26, 27, 8, 20};
            fixture.definitions[i - 3] = classes[(n / 5 + i) % 8];
            put(node + NODE_ACTOR, (u32)actor);
            put(actor + SOURCE_ACTOR_DEFINITION, (u32)&fixture.definitions[i - 3]);
            put(actor + SOURCE_ACTOR_BUSY, (n + i) % 5 == 0);
            put(actor + 0x174, i % 8);
            put(actor + SOURCE_ACTOR_FAMILY + 4 * family, (u32)node);
            put((void*)(0x643a80 + (i % 8) * 340 + 4), n % 7 == 0);
        }
        fixture.list[(i + n) % NODES] = (u32)node;
    }
    group(0, 3, n % 9 ? 2 : 0, 1);
    group(1, 3, n % 4 == 0 ? 1 : 2, 3);
    group(2, 3, n % 6 == 0 ? 1 : 2, 5);
    if (n % 15 == 0)
        put(fixture.sources[0] + SOURCE_RECIPIENT, (u32)fixture.actors);
    if (n % 13 == 0)
        put(fixture.sources[4] + SOURCE_RECIPIENT, (u32)fixture.actors);
    if (n % 7 == 0)
        put(fixture.brain + SOURCE_CURRENT, (u32)fixture.sources[(n / 7) % NODES]);
    if (n % 11 == 0)
        put(fixture.brain + SOURCE_OTHER_CURRENT, (u32)fixture.sources[(n / 11) % NODES]);

    u8* source = fixture.sources[n % NODES];
    u8* brain = fixture.brain;
    for (u32 i = 0; i < 3; ++i) {
        deque(i, n, source, maintenance);
        for (u32 j = 0; j < 18; ++j)
            fixture.roots[i][j] = (u32)fixture.sources[(i + n + j) % NODES];
    }
    vector(brain + SOURCE_LIST, fixture.list, n % 19 == 0 ? 0 : NODES, NODES);
    vector(brain + SOURCE_ROOTS_PENDING, fixture.roots[0], n % 18, 18);
    vector(brain + SOURCE_RECHECK, fixture.roots[1], n % 17, 18);
    vector(brain + SOURCE_OTHER_RECHECK, fixture.roots[2], n % 16, 18);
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
    return source;
}

static void check(const struct Fixture* expected, u32 n, u32 stage) {
    assert(get((const void*)SOURCE_MODE) == n % 4 && GetLastError() == 42);
    const u8* before = (const u8*)expected;
    const u8* after = (const u8*)&fixture;
    for (u32 i = 0; i < sizeof(fixture); ++i) {
        if (before[i] == after[i])
            continue;
#ifdef MNM_SOURCE_WINE
        const u32 failure[] = {stage, n, i, before[i], after[i]};
        HANDLE file = CreateFileA("difference.bin", 0x40000000, 1, 0, 2, 0, 0);
        u32 written;
        WriteFile(file, failure, sizeof(failure), &written, 0);
        CloseHandle(file);
#else
        printf("stage %u ", stage);
        printf("case %u ", n);
        printf("offset %u ", i);
        printf("expected %u ", before[i]);
        printf("actual %u\n", after[i]);
#endif
        assert(0);
    }
}

static void run_admission(void) {
    for (u32 n = 0; n < CASES; ++n) {
        put_body(SOURCE_ADMISSION_SITE, source_admission_bytes, sizeof(hook_admit));
        u8* source = initialize(n, 0);
        ((SourceAdmission)SOURCE_ADMISSION_SITE)(fixture.brain, source);
        assert(get((const void*)SOURCE_MODE) == n % 4 && GetLastError() == 42);
        copy(&admission_expected, &fixture, sizeof(fixture));
        put_body(SOURCE_ADMISSION_SITE, hook_admit, sizeof(hook_admit));
        source = initialize(n, 0);
        ((SourceAdmission)SOURCE_ADMISSION_SITE)(fixture.brain, source);
        check(&admission_expected, n, 0);
    }
}

static void run_maintenance(void) {
    for (u32 n = 0; n < CASES; ++n) {
        /* Pre-admit one source through each implementation before both paths prune it. */
        put_body(SOURCE_ADMISSION_SITE, source_admission_bytes, sizeof(hook_admit));
        put_body(SOURCE_MAINTENANCE_SITE, source_maintenance_bytes, sizeof(hook_maintain));
        u8* source = initialize(n, 1);
        ((SourceAdmission)SOURCE_ADMISSION_SITE)(fixture.brain, source);
        ((SourceOperation)SOURCE_MAINTENANCE_SITE)(fixture.brain);
        assert(get((const void*)SOURCE_MODE) == n % 4 && GetLastError() == 42);
        copy(&maintenance_expected, &fixture, sizeof(fixture));
        put_body(SOURCE_ADMISSION_SITE, hook_admit, sizeof(hook_admit));
        put_body(SOURCE_MAINTENANCE_SITE, hook_maintain, sizeof(hook_maintain));
        source = initialize(n, 1);
        ((SourceAdmission)SOURCE_ADMISSION_SITE)(fixture.brain, source);
        ((SourceOperation)SOURCE_MAINTENANCE_SITE)(fixture.brain);
        check(&maintenance_expected, n, 1);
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
    assert(same(SOURCE_ADMISSION_SITE, source_admission_bytes, sizeof(hook_admit)));
    assert(same(SOURCE_MAINTENANCE_SITE, source_maintenance_bytes, sizeof(hook_maintain)));
#ifdef MNM_SOURCE_WINE
    HANDLE dll = LoadLibraryA("MnmRtsControls.dll");
    assert(dll && (u32)dll > 0x6f0000);
#else
    patch(SOURCE_ADMISSION_SITE, &source_admission_entry);
    patch(SOURCE_MAINTENANCE_SITE, &source_maintenance_entry);
    *(u8*)(SOURCE_MAINTENANCE_SITE + 5) = 0x90;
#endif
    copy(hook_admit, (const void*)SOURCE_ADMISSION_SITE, sizeof(hook_admit));
    copy(hook_maintain, (const void*)SOURCE_MAINTENANCE_SITE, sizeof(hook_maintain));
    assert(hook_admit[0] == 0xe9 && hook_maintain[0] == 0xe9 && hook_maintain[5] == 0x90);
#ifdef MNM_SOURCE_WINE
    assert(((SOURCE_ADMISSION_SITE + 5 + get(hook_admit + 1)) & ~0xfffffu) == ((u32)dll & ~0xfffffu));
    assert(((SOURCE_MAINTENANCE_SITE + 5 + get(hook_maintain + 1)) & ~0xfffffu) == ((u32)dll & ~0xfffffu));
#endif
    patch(0x597850, &allocate);
    patch(0x597870, &release);
    run_admission();
    run_maintenance();
#ifdef MNM_SOURCE_WINE
    assert(FreeLibrary(dll));
    HANDLE report = CreateFileA("compared.bin", 0x40000000, 1, 0, 2, 0, 0);
    const u32 counts[] = {CASES, CASES * 2, CASES};
    u32 written;
    assert(report != (HANDLE)-1);
    assert(WriteFile(report, counts, sizeof(counts), &written, 0) && written == sizeof(counts));
    assert(CloseHandle(report));
    ExitProcess(0);
#else
    printf("{\"cases\":%u,", CASES);
    printf("\"admission_calls\":%u,", CASES * 2);
    printf("\"maintenance_calls\":%u,", CASES);
    printf("\"admission_native\":%u,", source_admission_counts[SOURCE_ADMIT_CALLS]);
    printf("\"admission_forwarded\":%u,", source_admission_counts[SOURCE_ADMIT_FORWARDED]);
    printf("\"general_pushes\":%u,", source_admission_counts[SOURCE_PUT_GENERAL]);
    printf("\"wizard_pushes\":%u,", source_admission_counts[SOURCE_PUT_WIZARD]);
    printf("\"other_pushes\":%u,", source_admission_counts[SOURCE_PUT_OTHER]);
    printf("\"maintenance_native\":%u,", source_maintenance_counts[SOURCE_MAINT_CALLS]);
    printf("\"maintenance_forwarded\":%u,", source_maintenance_counts[SOURCE_MAINT_FORWARDED]);
    printf("\"maintained\":%u,", source_maintenance_counts[SOURCE_MAINT_KEPT]);
    printf("\"removed\":%u}\n", source_maintenance_counts[SOURCE_MAINT_REMOVED]);
    return 0;
#endif
}
