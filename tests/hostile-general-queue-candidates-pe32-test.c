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
#include "../runtime/rts-controls/wizard_probed_candidates.h"
#include "../runtime/rts-controls/wizard_candidate_features.h"
#include "../runtime/rts-controls/general_queue_candidates.h"

enum { REGIONS = 4, REGION_BYTES = 660, EXAMPLES = 128, FRAME_BYTES = 0x1a0 };
static struct Fixture {
    u8 task[0x210], actors[2][0xe4b], path[96], frame[FRAME_BYTES];
    u8 source[0x8d], contexts[3][0x8d], observations[0x8d], regions[REGIONS][REGION_BYTES];
    u8 definitions[2][0x47c];
    u32 nodes[REGIONS+1][4], leaf[4], links[2], budget[3], score;
    u32 seeds[252], features[80], arena[1024], used, released;
    u32 events, model_words, context_radius, checks;
} fixture, baseline;
static u32 variant;
static u32 block_stack __asm__("mnm_general_test_stack") __attribute__((used));
static u32 frame_pointer __asm__("mnm_general_test_frame") __attribute__((used));
static u32 exit_value __asm__("mnm_general_test_exit") __attribute__((used));

/* Run a stock or detoured interior block on its original frame layout.
 * Patched endpoints return to the fixture through the saved caller stack. */
static u32 __attribute__((fastcall,naked)) run_block(u32 site, u8* frame, u8* task, u32 eax, u32 ebx) {
    __asm__ volatile(
        "pushl %ebp\n pushl %ebx\n pushl %esi\n pushl %edi\n"
        "movl %esp, mnm_general_test_stack\n movl 20(%esp), %ebp\n"
        "movl 24(%esp), %eax\n movl 28(%esp), %ebx\n pushl %ecx\n"
        "movl %edx, mnm_general_test_frame\n movl %edx, %esi\n"
        "subl $0x1a0, %esp\n movl %esp, %edi\n movl $104, %ecx\n rep movsl\n"
        "xorl %edi, %edi\n movl %ebx, %esi\n jmp *0x1a0(%esp)");
}

static void __attribute__((naked,used)) end_block(void) {
    __asm__ volatile(
        "movl %esp, %esi\n movl mnm_general_test_frame, %edi\n movl $104, %ecx\n rep movsl\n"
        "movl mnm_general_test_stack, %esp\n movl mnm_general_test_exit, %eax\n"
        "popl %edi\n popl %esi\n popl %ebx\n popl %ebp\n retl $12");
}
static void __attribute__((naked)) end_goal(void) {
    __asm__ volatile("movl %esi, mnm_general_test_exit\n jmp " 
#ifdef MNM_SOURCE_WINE
                     "_end_block"
#else
                     "end_block"
#endif
    );
}

static void event(u32 key, u32 value) {
    fixture.events = (fixture.events ^ key) * 16777619u;
    fixture.events = (fixture.events ^ value) * 16777619u;
}

static int THIS interaction_check(const void* table, const u8* definition, int channel, const u8* actor) {
    assert(table == (void*)0x6f3a70 && channel == 4 && actor == fixture.actors[0]);
    ++fixture.checks;
    event(1, (u32)definition);
    return definition && (variant % 7 != 1);
}
static int THIS interaction_match(const void* table, const u8* definition, int channel,
                                 const u8* actor, u32 a, u32 b, u32 c, u32 d) {
    assert(table == (void*)0x6f3a70 && channel == 4 && actor == fixture.actors[0]);
    assert(a == ~0u && !b && c == ~0u && d == ~0u);
    event(2, (u32)definition);
    return variant % 7 != 2;
}
static int THIS actor_busy(const u8* actor) {
    assert(actor == fixture.actors[0]);
    event(3, get(actor+0x80d));
    return variant % 7 == 3;
}
static int THIS locate(void* map, u32 cell) {
    assert(map == (void*)0x6c5490 && cell < REGIONS);
    event(4, cell);
    return cell;
}
static int THIS blocked(const u8* task, u32 owner, u32 cell) {
    assert(task == fixture.task && owner == get(task + HOSTILE_OWNER));
    event(5, cell);
    return cell == variant % 5;
}
static int THIS risk(const u8* actor, const u8* region, int style) {
    assert(actor == fixture.actors[0] && (style == 0 || style == 1));
    assert(region >= fixture.regions[0] && region <= fixture.regions[REGIONS-1]);
    event(6, (u32)(region-fixture.regions[0]));
    return region[644];
}
static int THIS travel(const u8* actor, u32 length) {
    assert(actor == fixture.actors[0]);
    event(7, length);
    return length + 4;
}
static float THIS influence(const u8* actor, u32 region) {
    assert(actor == fixture.actors[0] && region < REGIONS);
    event(8, region);
    return .125f;
}
static const u8* THIS owner_actor(void* table, u32 owner) {
    assert(table == (void*)0x643a80 && owner == get(fixture.task + HOSTILE_OWNER));
    event(9, owner);
    return fixture.actors[0];
}
static int THIS member_count(const u8* source) {
    assert(source == fixture.source);
    const u32 count = 1 + variant % 4;
    event(10, count);
    return count;
}
static void* allocate(u32 bytes) {
    const u32 words = (bytes + 3) / 4;
    assert(words && fixture.used + words <= sizeof(fixture.arena) / 4);
    void* result = fixture.arena + fixture.used;
    fixture.used += words;
    event(11, bytes);
    return result;
}
static void release(void* p) {
    if (p) {
        assert((u32)p >= (u32)fixture.arena && (u32)p < (u32)(fixture.arena + fixture.used));
        ++fixture.released;
        event(12, (u32)p);
    }
}
static void prefix(u8* source, const u8* context, int lifetime, u8* vector, int count, ...) {
    const u32 kind = get(fixture.task + HOSTILE_KIND);
    assert(source == fixture.source && context >= fixture.contexts[0] && context <= fixture.contexts[2]);
    assert(count == 67 && lifetime == (int)get(fixture.task + (kind == 12 ? KIND12_LIFETIME : KIND14_LIFETIME)));
    fixture.context_radius = get(context+0x1d);
    event(13, fixture.context_radius);
    event(14, lifetime);
    put(vector + 8, get(vector + 4));
    va_list args;
    va_start(args, count);
    for (int i = 0; i < count; ++i) {
        const int value = va_arg(args, int);
        ((HostileAppend)0x43de50)(vector, (void*)get(vector + 8), 1, &value);
    }
    va_end(args);
}
static u8 THIS region_feature(const u8* region, u32 kind, u32 first, u32 second,
                              u32 a, u32 b, u32 c, u32 d) {
    assert(region >= fixture.regions[0] && region <= fixture.regions[REGIONS-1]);
    assert(kind == 5 && !a && !b && !c && !d);
    (void)first;
    (void)second;
    event(15, get(region+4));
    return get(region+4) & 1;
}
static void THIS infer(void* model, u32 kind, const u8* vector, int count, float* output) {
    assert(model == (void*)0x6c3898 && kind == get(fixture.task + HOSTILE_KIND) && count == 3);
    const u32 size = get(vector+8) - get(vector+4);
    assert(size == (67 + (kind == 12 ? 4 : 6)) * 4);
    memcpy(fixture.features, (const void*)get(vector+4), size);
    fixture.model_words = size/4;
    output[0] = .875f;
    output[1] = .5f;
    output[2] = .25f;
}
static float THIS score(u8* task, const float* values) {
    assert(task == fixture.task);
    event(16, get(values));
    return values[0] - values[2];
}
static void THIS weight(u8* task, u32 kind, float* value, u32 owner) {
    assert(task == fixture.task && kind == get(task + HOSTILE_KIND) && owner == get(task + HOSTILE_OWNER));
    event(17, get(value));
    *value *= .5f;
}

static void patch_bytes(u32 site, const u8* bytes, u32 size) {
    copy((void*)site, bytes, size);
#ifdef MNM_SOURCE_WINE
    assert(FlushInstructionCache(GetCurrentProcess(), (void*)site, size));
#endif
}
static void patch_code(u32 site, const void* callback) {
    u8 replacement[5] = {0xe9, 0, 0, 0, 0};
    put(replacement+1, (u32)callback-site-5);
    patch_bytes(site, replacement, sizeof(replacement));
}

static void initialize(u32 n, u32 kind) {
    memset(&fixture, 0, sizeof(fixture));
    variant = n;
    put(fixture.task + HOSTILE_KIND, kind);
    put(fixture.task + HOSTILE_OWNER, n % 8);
    put(fixture.task + HOSTILE_SOURCE, (u32)fixture.source);
    put((void*)0x6e1f64, n % 19 == 18);
    put((void*)0x6eaf08, (u32)fixture.regions);
    put((void*)0x6eaf0c, REGIONS);
    put((void*)0x6c5c84, REGIONS);
    put((void*)0x6c5494, 32);
    put((void*)0x6c5498, 32);
    put((void*)0x6f3a70, (u32)fixture.definitions);
    put((void*)0x6f3a74, 2);
    put((void*)0x6a6509, 105 + n);
    put(fixture.actors[0]+0x678, n+12);
    put(fixture.actors[0]+0x80d, n % 7 == 4);
    put(fixture.actors[0]+8, 34);
    put(fixture.actors[1]+8, 34);
    put(fixture.actors[1]+KIND13_ACTOR_REGION, n % REGIONS);
    put(fixture.path, (u32)fixture.regions[0]);
    put(fixture.path + 0x18, n+108);
    put(fixture.path + 0x1c, n+20);
    put(fixture.path + 0x20, (u32)fixture.regions[2]);
    put(fixture.task+0x135, (u32)fixture.path);
    put(fixture.task+0x139, (u32)(fixture.path+64));
    put(fixture.task+0x141, (u32)(fixture.path+64));
    for (u32 i = 0; i < REGIONS; ++i) {
        put(fixture.regions[i]+4, i*5+1);
        fixture.regions[i][644] = (n % 3 == 0 ? 3-i : i+1) % 3;
        fixture.nodes[i][0] = (u32)fixture.leaf;
        fixture.nodes[i][1] = (u32)fixture.nodes[i+1];
        fixture.nodes[i][2] = (u32)fixture.leaf;
        fixture.nodes[i][3] = (u32)fixture.regions[i];
    }
    for (u32 i = 1; i <= REGIONS; ++i)
        fixture.nodes[i][0] = (u32)fixture.nodes[i-1];
    put((void*)0x5faf20, (u32)fixture.leaf);
    fixture.budget[2] = (n/3) % 3;
    fixture.budget[0] = 33;
    fixture.budget[1] = 7;
    put(fixture.frame+0x10, 52);
    put(fixture.frame+0x14, 61);
    put(fixture.frame+0x1c, 42);
    put(fixture.frame+0x2c, (u32)-1);
    put(fixture.frame+0x18c, (u32)&fixture.score);
    put(fixture.frame+0x190, (u32)fixture.budget);
    put(fixture.frame+0x17c, (u32)&fixture.score);
    put(fixture.frame+0x180, (u32)fixture.budget);
    put(fixture.frame+0x124, (u32)&fixture.score);
    put(fixture.frame+0x128, (u32)fixture.budget);
    put(fixture.frame+0x24, (u32)((int)(n%3) - 1));
    for (u32 i = 0; i < 2; ++i) {
        put(fixture.definitions[i]+0x2f8, n % 7 != 5 ? n % 5 + 1 : 0);
        put(fixture.definitions[i]+0x2ec, n & 1);
        const u32 values[] = {0x3f000000, 0xbf800000, 0xc1000000, 0x7fc00000};
        put(fixture.definitions[i]+0x2f4, values[n % 4]);
    }
    if (kind == 5) {
        put(fixture.task+KIND5_ACTOR, (u32)fixture.actors[0]);
        put(fixture.task+KIND5_REMAINING, 12);
        put(fixture.task+KIND5_INTERACTION_INDEX, n % 4 - 1);
        put(fixture.frame+KIND5_FRAME_INTERACTION, (u32)fixture.definitions[n % 2]);
    } else {
        u8* vector = fixture.task + (kind == 12 ? KIND12_VECTOR : KIND14_VECTOR);
        if (n & 1) {
            put(vector+4, (u32)allocate(sizeof(fixture.features)));
            put(vector+8, get(vector+4));
            put(vector+12, get(vector+4)+sizeof(fixture.features));
        }
        for (u32 i = 0; i < 3; ++i) {
            put(fixture.contexts[i]+0x1d, 9*(i+1));
            put(fixture.contexts[i]+0xd, n & 2 ? 18+i : 35-i);
            fixture.links[i%2] = (u32)fixture.contexts[i];
        }
        put(fixture.observations+TASK_SOURCE_BEGIN, (u32)fixture.links);
        put(fixture.observations+TASK_SOURCE_END, (u32)(fixture.links + 2));
        if (kind == 12) {
            put(fixture.task+KIND12_ACTOR, (u32)fixture.actors[0]);
            put(fixture.task+KIND12_REMAINING, 4);
            fixture.task[0x152] = (n % 4 == 2);
            put(fixture.task+KIND12_REGION_TREE, (u32)fixture.nodes[REGIONS]);
            put(fixture.task+KIND12_REGION, (u32)fixture.regions[3]);
            put(fixture.task+0x14e, (u32)fixture.contexts[0]);
            put(fixture.task+KIND12_TRAVEL, n+9);
            put(fixture.task+KIND12_DANGER, 92-n);
            put(fixture.task+KIND12_START_RISK, n+73);
        } else {
            put(fixture.task+KIND14_ACTOR, (u32)fixture.actors[0]);
            put(fixture.task+KIND14_TARGET, (u32)fixture.actors[1]);
            put(fixture.task+KIND14_OBSERVATIONS, (u32)fixture.observations);
            put(fixture.task+KIND14_CONTEXT, (u32)fixture.contexts[0]);
            put(fixture.task+KIND14_TRAVEL, n+9);
            put(fixture.task+KIND14_DANGER, 93-n);
            put(fixture.task+KIND14_START_RISK, n+76);
            put(fixture.task+KIND14_REMAINING, 3);
        }
    }
#ifdef MNM_SOURCE_WINE
    put((void*)0x6f34e0, 0x6cbb78);
    put((void*)0x6cbb7c, n % 17 == 16 ? 1 : 2);
    put((void*)0x689920, 5);
    put((void*)0x68991c, 0);
    put((void*)0x6c4634, 0);
    *(u8*)0x6c4859 = 0;
#else
    world_ready = n % 17 != 16;
#endif
    fixture.seeds[1] = 103;
    u32 seed = n+19;
    for (u32 i = 2; i < 252; ++i) {
        seed = seed*1664525u + 1013904223u;
        fixture.seeds[i] = seed;
    }
    memcpy((void*)0x6a29d8, fixture.seeds, sizeof(fixture.seeds));
}

static u32 run(u32 n, u32 index, unsigned short* status) {

    const u32 site = general_candidate_sites[index].address;
    const u32 kind = site > 0x440000 ? 5 : site < 0x43c800 ? 12 : 14;
    initialize(n, kind);
    const unsigned short control = n % 11 == 10 ? 0x037f : 0x027f;
    unsigned short restored;
    SetLastError(42);
    __asm__ volatile("fninit\n fldcw %0" :: "m"(control));
    exit_value = 0;
    u8 frame[FRAME_BYTES];
    copy(frame, fixture.frame, FRAME_BYTES);
    const u32 remaining = site == KIND5_RESULT_SITE ? 0x20 :
        site == KIND12_RESULT_SITE ? 0x10 : site == KIND14_RESULT_SITE ? 0x24 : 0;
    const u32 eax = (u32)(n % 6 == 5 ? 97 : (int)(n % 3) - 1);
    if (remaining) put(frame+remaining, eax);
    const u32 route = run_block(site, frame, fixture.task, eax, n & 1);
    __asm__ volatile("fnstsw %0\n fnstcw %1" : "=am"(*status), "=m"(restored));
    *status &= 0x38ff;
    assert(restored == control && GetLastError() == 42);
    if (index == 0) put(fixture.frame+KIND5_FRAME_INTERACTION, get(frame+KIND5_FRAME_INTERACTION));
    if (index == 2) put(fixture.frame+0x2c, get(frame+0x2c));
    memcpy(fixture.seeds, (const void*)0x6a29d8, sizeof(fixture.seeds));
    return route;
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
#endif
    u8 jumps[GENERAL_CANDIDATE_SITES][8];
    for (u32 i = 0; i < GENERAL_CANDIDATE_SITES; ++i)
        assert(same(general_candidate_sites[i].address, general_candidate_sites[i].bytes,
                    general_candidate_sites[i].size));
#ifdef MNM_SOURCE_WINE
    HANDLE dll = LoadLibraryA("MnmRtsControls.dll");
    assert(dll && (u32)dll > 0x6f0000);
#else
    for (u32 i = 0; i < GENERAL_CANDIDATE_SITES; ++i)
        patch_code(general_candidate_sites[i].address, general_candidate_sites[i].entry);
#endif
    for (u32 i = 0; i < GENERAL_CANDIDATE_SITES; ++i) {
        const u32 site = general_candidate_sites[i].address;
        copy(jumps[i], (const void*)site, general_candidate_sites[i].size);
        assert(jumps[i][0] == 0xe9);
#ifdef MNM_SOURCE_WINE
        assert(((site+5+get(jumps[i]+1)) & ~0xfffffu) == ((u32)dll & ~0xfffffu));
#endif
    }
    patch_code(0x440af1, end_goal);
    patch_code(0x4413ef, end_block);
    patch_code(0x441525, end_block);
    patch_code(0x441534, end_block);
    patch_code(0x43a744, end_block);
    patch_code(0x43b21a, end_block);
    patch_code(0x43aec5, end_block);
    patch_code(0x43b251, end_block);
    patch_code(0x43cf32, end_block);
    patch_code(0x43d133, end_block);
    patch_code(0x43d3f3, end_block);

    patch_code(0x565180, interaction_check);
    patch_code(0x5654e0, interaction_match);
    patch_code(0x51e470, actor_busy);
    patch_code(0x4f38b0, locate);
    patch_code(0x414eb0, blocked);
    patch_code(0x523070, risk);
    patch_code(0x5227a0, travel);
    patch_code(0x52a0f0, influence);
    patch_code(0x466870, owner_actor);
    patch_code(0x4078f0, member_count);
    patch_code(0x597850, allocate);
    patch_code(0x597870, release);
    patch_code(0x40b420, prefix);
    patch_code(0x415550, region_feature);
    patch_code(0x4766b0, infer);
    patch_code(0x414ff0, score);
    patch_code(0x40edb0, weight);

    u32 accepted = 0, completed = 0, observed = 0, defaults = 0, grows = 0;
    for (u32 i = 0; i < GENERAL_CANDIDATE_SITES; ++i)
        patch_bytes(general_candidate_sites[i].address, general_candidate_sites[i].bytes,
                    general_candidate_sites[i].size);
    for (u32 i = 0; i < GENERAL_CANDIDATE_SITES; ++i) {
        const u32 site = general_candidate_sites[i].address;
        const u32 size = general_candidate_sites[i].size;
        for (u32 n = 0; n < EXAMPLES; ++n) {
            unsigned short stock_status, native_status;
            patch_bytes(site, general_candidate_sites[i].bytes, size);
            const u32 stock = run(n, i, &stock_status);
            baseline = fixture;
            patch_bytes(site, jumps[i], size);
            if (site == KIND5_RESULT_SITE)
                patch_bytes(KIND5_PUBLISH_SITE, jumps[1], sizeof(kind5_publish_bytes));
            const u32 native = run(n, i, &native_status);
            if (site == KIND5_RESULT_SITE)
                patch_bytes(KIND5_PUBLISH_SITE, kind5_publish_bytes, sizeof(kind5_publish_bytes));
#ifndef MNM_SOURCE_WINE
            if (stock != native || stock_status != native_status ||
                memcmp(&fixture, &baseline, sizeof(fixture))) {
                printf("site %u", i);
                printf(" sample %u", n);
                printf(" stock x87 %u", stock_status);
                printf(" native x87 %u\n", native_status);
                for (u32 offset = 0; offset < sizeof(fixture); ++offset)
                    if (((const u8*)&fixture)[offset] != ((const u8*)&baseline)[offset]) {
                        printf("first different byte %u\n", offset);
                        break;
                    }
            }
#endif
            assert(stock == native && stock_status == native_status);
            assert(!memcmp(&fixture, &baseline, sizeof(fixture)));
            accepted += i == 0 && native;
            completed += fixture.model_words != 0;
            observed += i == 5 && fixture.context_radius != 9;
            defaults += i == 5 && fixture.context_radius == 9;
            grows += fixture.model_words && fixture.released;
        }
        patch_bytes(site, general_candidate_sites[i].bytes, size);
    }
    assert(accepted && completed == 2*EXAMPLES && observed && defaults && grows);
    const u32 counts[] = {EXAMPLES*GENERAL_CANDIDATE_SITES, accepted, completed, observed, defaults, grows};
#ifdef MNM_SOURCE_WINE
    assert(FreeLibrary(dll));
    HANDLE file = CreateFileA("compared.bin", 0x40000000, 1, 0, 2, 0, 0);
    u32 written;
    assert(file != (HANDLE)-1 && WriteFile(file, counts, sizeof(counts), &written, 0) &&
           written == sizeof(counts) && CloseHandle(file));
    ExitProcess(0);
#else
    const char* names[] = {"cases", "accepted", "completed", "observations", "defaults", "grown",
        "kind5_checked", "kind5_published", "kind12_ranked", "kind12_built",
        "kind14_probes", "kind14_yielded", "kind14_missed", "kind14_built", "forwarded",
        "kind5_refunded", "kind12_probes", "kind12_yielded", "kind12_missed"};
    printf("{", 0);
    for (u32 i = 0; i < sizeof(names)/sizeof(*names); ++i) {
        if (i) printf(",", 0);
        printf("\"", 0);
        printf(names[i], 0);
        printf("\":%u", i < sizeof(counts)/4 ? counts[i] : general_candidates_counts[i-sizeof(counts)/4]);
    }
    printf("}\n", 0);
    return 0;
#endif
}
