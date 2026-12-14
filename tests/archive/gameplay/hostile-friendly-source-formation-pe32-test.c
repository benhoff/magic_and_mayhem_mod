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

#include "../runtime/rts-controls/friendly_source_formation.h"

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

enum { CASES = 1024, NODES = 4, ACTORS = 4, ACTOR_BYTES = 0xe4b };
static struct Fixture {
    u8 brain[0x12000], nodes[NODES][TASK_SOURCE_BYTES], actors[ACTORS][ACTOR_BYTES];
    u8 recipient[0x38];
    u32 list[NODES + 2], children[3], definitions[ACTORS], draw[252];
    u32 arena[16384], used, events[64], event_count, node_attempts;
    u32 mode, error;
    unsigned short stack, control;
} fixture, reference;
static u32 fail_node;
static u8 formation_hook[sizeof(friendly_formation_bytes)];
static u8 admission_hook[sizeof(source_admission_bytes)];

static void event(u32 value) {
    assert(fixture.event_count < sizeof(fixture.events) / sizeof(*fixture.events));
    fixture.events[fixture.event_count++] = value;
}

static void* allocate(u32 size) {
    event(size);
    if (size == TASK_SOURCE_BYTES && ++fixture.node_attempts == fail_node)
        return 0;
    const u32 words = (size + 3) / 4;
    assert(words && words + fixture.used <= sizeof(fixture.arena) / sizeof(*fixture.arena));
    u32* result = fixture.arena + fixture.used;
    fixture.used += words;
    if (size == TASK_SOURCE_BYTES)
        memset(result, 0xcd, size);
    return result;
}

static void release(void* p) {
    assert(!p || ((u32)p >= (u32)&fixture && (u32)p < (u32)(&fixture + 1)));
    event((u32)p);
}

static void put_body(u32 site, const u8* bytes, u32 size) {
    copy((void*)site, bytes, size);
#ifdef MNM_SOURCE_WINE
    assert(FlushInstructionCache(GetCurrentProcess(), (void*)site, size));
#endif
}

static void vector(u8* data, u32* items, u32 size, u32 capacity) {
    put(data + 4, (u32)items);
    put(data + 8, (u32)(items + size));
    put(data + 12, (u32)(items + capacity));
}

static void initialize(u32 n) {
    const u32 variant = n % 8, family = n / 8 % 2, owner = n / 16 % 8;
    const int group = variant == 3 || (variant == 5 && n & 64);
    const int wrap = n & 32;
    const u32 listed = variant == 0 ? 0 : group ? 4 : 3;
    memset(&fixture, 0, sizeof(fixture));
    put(fixture.brain, family);
    for (u32 i = 0; i < 8; ++i) {
        u8* record = (u8*)0x643a80 + i * 340;
        put(record + 4, variant == 7 && n % 7 == 0 && i == owner);
        put(record + 12, variant == 6 && i == owner ? ~0u : 0);
    }
    put((void*)0x6c5494, 16 + n / 64 % 5);
    put((void*)0x6c5498, 22 + n / 8 % 7);
    put((void*)0x6e1f0c, n % 17 == 0 ? 2 : 1);
    put((void*)0x656634, n % 3 ? owner : (owner + 1) % 8);
    put((void*)0x5d865c, n % 11 <= 2 ? 5 : 0);
    put((void*)SOURCE_MODE, n % 21 == 14 ? 4 : n / 4 % 4);
#ifdef MNM_SOURCE_WINE
    put((void*)0x6f34e0, 0x6cbb78);
    put((void*)0x6cbb7c, n % 29 != 7 ? 2 : 1);
    put((void*)0x689920, 5);
    put((void*)0x68991c, 0);
    put((void*)0x6c4634, 0);
    *(u8*)0x6c4859 = 0;
#else
    world_ready = n % 29 != 7;
#endif
    for (u32 i = 0; i < ACTORS; ++i) {
        u8* actor = fixture.actors[i];
        fixture.definitions[i] = (n + i) % 31;
        put(actor, i);
        put(actor + 4, 1);
        put(actor + 8, i == 3 ? (wrap ? ~0u : 3) : (i + 2));
        put(actor + 12, i == 3 && wrap ? 24 : 1);
        put(actor + 16, n % 6 == 2 ? 2 : (i & 1));
        put(actor + 0xac, (u32)&fixture.definitions[i]);
        put(actor + 0xa8, variant == 7 && n % 3 == 0 ? 22 : 3);
        put(actor + 0x7c, n % 5 == 0);
        put(actor + 0x8e5, n % 3 != 0);
        put(actor + 0x704, variant == 7 && n % 5 == 0);
        put(actor + 0x174, variant == 5 && i == 1 ? (owner + 1) % 8 : owner);
        if (i + 1 == ACTORS)
            break;
        u8* node = fixture.nodes[i];
        put(node, family);
        node[4] = !family;
        put(node + TASK_SOURCE_ACTOR, (u32)actor);
        put(node + TASK_SOURCE_MODE, variant == 5 && i == 0 ? 2 : 4);
        put(node + 0x3d, (i + n) % 8);
        memset(node + TASK_SOURCE_FREE, n % 13 ? 1 : 0, 8);
        put(actor + SOURCE_ACTOR_FAMILY + 4 * family, (u32)node);
        if (i != 1 || variant != 2)
            continue;
        put(node + SOURCE_RECIPIENT, (u32)fixture.recipient);
        put(fixture.recipient + 8, (u32)node);
    }
    if (variant == 2) {
        /* Pick the bound leaf on an unambiguous same-cell candidate. */
        put(fixture.actors[1] + 8, get(fixture.actors[3] + 8));
        put(fixture.actors[1] + 12, get(fixture.actors[3] + 12));
        put(fixture.actors[1] + 16, get(fixture.actors[3] + 16));
    }
    if (group) {
        u8* root = fixture.nodes[3];
        put(root, family);
        root[4] = !family;
        memset(root + TASK_SOURCE_FREE, 1, 8);
        root[TASK_SOURCE_FREE + 7] = 0;
        put(root + 0x49 + 7 * 4, (u32)(fixture.children + 1));
        for (u32 i = 0; i < 2; ++i) {
            fixture.children[i] = (u32)fixture.nodes[i];
            put(fixture.nodes[i] + SOURCE_PARENT, (u32)root);
        }
        vector(root + 0x25, fixture.children, 2, n & 16 ? 2 : 3);
    }
    for (u32 i = 0; i < listed; ++i)
        fixture.list[i] = (u32)fixture.nodes[(i + n / 4) % listed];
    if (variant == 4) {
        put(fixture.brain + SOURCE_CURRENT, (u32)fixture.nodes[1]);
        put(fixture.brain + SOURCE_OTHER_CURRENT, (u32)fixture.nodes[0]);
    }
    if (listed || n & 8)
        vector(fixture.brain + SOURCE_LIST, fixture.list, listed, listed + !!(n & 16));

    fixture.draw[1] = 103;
    u32 seed = n + 123;
    for (u32 i = 2; i < 252; ++i) {
        seed = seed * 1664525u + 1013904223u;
        fixture.draw[i] = seed;
    }
    memcpy((void*)0x6a29d8, fixture.draw, sizeof(fixture.draw));
}

static void __attribute__((noinline)) invoke(void) {
    const unsigned short control = 0x027f;
    SetLastError(42);
    __asm__ volatile("fninit\n fldcw %0" :: "m"(control));
    ((void (THIS *)(u8*, u8*))FRIENDLY_FORMATION_SITE)(fixture.brain, fixture.actors[3]);
    __asm__ volatile("fnstsw %0\n fnstcw %1" : "=am"(fixture.stack), "=m"(fixture.control));
    fixture.stack &= 0x3800;
    fixture.mode = get((const void*)SOURCE_MODE);
    fixture.error = GetLastError();
    assert(fixture.error == 42 && fixture.control == control && !fixture.stack);
    memcpy(fixture.draw, (void*)0x6a29d8, sizeof(fixture.draw));
}

static void compare(u32 n) {
    const u8* a = (const u8*)&reference;
    const u8* b = (const u8*)&fixture;
    for (u32 i = 0; i < sizeof(fixture); ++i) {
        if (a[i] == b[i])
            continue;
#ifdef MNM_SOURCE_WINE
        const u32 mismatch[] = {n, i, a[i], b[i]};
        HANDLE file = CreateFileA("difference.bin", 0x40000000, 1, 0, 2, 0, 0);
        u32 written;
        WriteFile(file, mismatch, sizeof(mismatch), &written, 0);
        CloseHandle(file);
#else
        printf("case %u ", n);
        printf("offset %u ", i);
        printf("expected %u ", a[i]);
        printf("actual %u\n", b[i]);
#endif
        assert(0);
    }
}

static void allocation_refusal(u32 failure) {
    initialize(17);
    const u32 mode = get((const void*)SOURCE_MODE);
    const u32 old_end = get(fixture.brain + SOURCE_LIST + SOURCE_VECTOR_END);
    fail_node = failure;
    invoke();
    fail_node = 0;
    assert(fixture.mode == mode && fixture.node_attempts == failure);
    const u8* root = (const u8*)get(fixture.actors[3] + SOURCE_ACTOR_FAMILY);
    const u32 begin = get(fixture.brain + SOURCE_LIST + SOURCE_VECTOR_BEGIN);
    const u32 end = get(fixture.brain + SOURCE_LIST + SOURCE_VECTOR_END);
    if (failure == 1) {
        assert(!root && end == old_end);
    } else {
        assert(root && get(root + TASK_SOURCE_ACTOR) == (u32)fixture.actors[3]);
        assert(get(root + TASK_SOURCE_MODE) == 1 && !get(root + TASK_SOURCE_PARENT));
        assert(end - begin == 4 * 4 && get((const void*)(end - 4)) == (u32)root);
        assert(get(fixture.brain + SOURCE_GENERAL + SOURCE_DEQUE_COUNT) == 1);
    }
    for (u32 i = 0; i < 3; ++i)
        assert(!get(fixture.nodes[i] + SOURCE_PARENT));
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
    assert(same(FRIENDLY_FORMATION_SITE, friendly_formation_bytes, sizeof(formation_hook)));
    assert(same(SOURCE_ADMISSION_SITE, source_admission_bytes, sizeof(admission_hook)));
#ifdef MNM_SOURCE_WINE
    HANDLE dll = LoadLibraryA("MnmRtsControls.dll");
    assert(dll && (u32)dll > 0x6f0000);
#else
    patch(FRIENDLY_FORMATION_SITE, &friendly_formation_entry);
    patch(SOURCE_ADMISSION_SITE, &source_admission_entry);
#endif
    copy(formation_hook, (const void*)FRIENDLY_FORMATION_SITE, sizeof(formation_hook));
    copy(admission_hook, (const void*)SOURCE_ADMISSION_SITE, sizeof(admission_hook));
    assert(formation_hook[0] == 0xe9 && admission_hook[0] == 0xe9);
#ifdef MNM_SOURCE_WINE
    assert(((FRIENDLY_FORMATION_SITE + 5 + get(formation_hook + 1)) & ~0xfffffu) == ((u32)dll & ~0xfffffu));
    assert(((SOURCE_ADMISSION_SITE + 5 + get(admission_hook + 1)) & ~0xfffffu) == ((u32)dll & ~0xfffffu));
#endif
    patch(0x597850, &allocate);
    patch(0x597870, &release);
#ifdef MNM_SOURCE_WINE
    assert(FlushInstructionCache(GetCurrentProcess(), (void*)0x597850, 0x25));
#endif

    u32 formed = 0, composed = 0;
    for (u32 n = 0; n < CASES; ++n) {
        put_body(FRIENDLY_FORMATION_SITE, friendly_formation_bytes, sizeof(formation_hook));
        put_body(SOURCE_ADMISSION_SITE, source_admission_bytes, sizeof(admission_hook));
        initialize(n);
        invoke();
        copy(&reference, &fixture, sizeof(fixture));
        put_body(FRIENDLY_FORMATION_SITE, formation_hook, sizeof(formation_hook));
        if (n & 1) {
            put_body(SOURCE_ADMISSION_SITE, admission_hook, sizeof(admission_hook));
            ++composed;
        }
        initialize(n);
        invoke();
        compare(n);
        formed += fixture.node_attempts != 0;
    }
    put_body(SOURCE_ADMISSION_SITE, admission_hook, sizeof(admission_hook));
    allocation_refusal(1);
    allocation_refusal(2);
#ifdef MNM_SOURCE_WINE
    assert(FreeLibrary(dll));
    HANDLE report = CreateFileA("compared.bin", 0x40000000, 1, 0, 2, 0, 0);
    const u32 counts[] = {CASES, formed, composed, 2};
    u32 written;
    assert(report != (HANDLE)-1);
    assert(WriteFile(report, counts, sizeof(counts), &written, 0) && written == sizeof(counts));
    assert(CloseHandle(report));
    ExitProcess(0);
#else
    for (u32 i = 0; i < FORMATION_COUNTS; ++i)
        assert(friendly_formation_counts[i]);
    printf("{\"cases\":%u,", CASES);
    printf("\"formed\":%u,", formed);
    printf("\"composed_cases\":%u,", composed);
    printf("\"allocation_refusals\":%u,", 2);
    printf("\"formation_native\":%u,", friendly_formation_counts[FORMATION_CALLS]);
    printf("\"formation_forwarded\":%u,", friendly_formation_counts[FORMATION_FORWARDED]);
    printf("\"blocked\":%u,", friendly_formation_counts[FORMATION_BLOCKED]);
    printf("\"draws\":%u,", friendly_formation_counts[FORMATION_DRAWS]);
    printf("\"leaves\":%u,", friendly_formation_counts[FORMATION_LEAVES]);
    printf("\"new_groups\":%u,", friendly_formation_counts[FORMATION_GROUPS]);
    printf("\"joined_groups\":%u,", friendly_formation_counts[FORMATION_JOINED]);
    printf("\"recipient_transfers\":%u,", friendly_formation_counts[FORMATION_TRANSFERS]);
    printf("\"registered\":%u,", friendly_formation_counts[FORMATION_REGISTERED]);
    printf("\"out_of_memory\":%u,", friendly_formation_counts[FORMATION_OOM]);
    printf("\"admission_native\":%u,", source_admission_counts[SOURCE_ADMIT_CALLS]);
    printf("\"admission_forwarded\":%u,", source_admission_counts[SOURCE_ADMIT_FORWARDED]);
    printf("\"general_pushes\":%u,", source_admission_counts[SOURCE_PUT_GENERAL]);
    printf("\"wizard_pushes\":%u,", source_admission_counts[SOURCE_PUT_WIZARD]);
    printf("\"other_pushes\":%u}\n", source_admission_counts[SOURCE_PUT_OTHER]);
    return 0;
#endif
}
