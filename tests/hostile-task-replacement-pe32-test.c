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

enum { SCORE_LOCAL = 0xabcdef01, CLOCK_LOCAL = 0xabcdef02 };
static struct Fixture {
    u8 brain[0x12000], source[0x8d], actor[0xe4b], previous[0x37];
} fixture, expected;
static struct Result {
    u32 decision, score, clock, error;
    unsigned short status, control;
} observed __asm__("test_replacement_result") __attribute__((used));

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

static void __attribute__((naked)) enter_gate(u8* brain, u8* source) {
    __asm__ volatile(
        "pushl %ebx\n pushl %ebp\n pushl %esi\n pushl %edi\n"
        "movl 20(%esp), %ebx\n movl 24(%esp), %ebp\n subl $0x24, %esp\n"
        "movl $0xabcdef01, 0x14(%esp)\n movl $0xabcdef02, 0x20(%esp)\n"
        "movl $0x425a70, %eax\n jmp *%eax");
}

static void __attribute__((naked)) accepted(void) {
    __asm__ volatile("movl $1, %eax\n jmp test_replacement_return");
}

static void __attribute__((naked)) retained(void) {
    __asm__ volatile("xorl %eax, %eax\n jmp test_replacement_return");
}

static void record_return(void)
    __asm__("test_replacement_return") __attribute__((used, naked));
static void record_return(void) {
    __asm__ volatile(
        "movl %eax, test_replacement_result\n movl 0x14(%esp), %eax\n"
        "movl %eax, test_replacement_result+4\n movl 0x20(%esp), %eax\n"
        "movl %eax, test_replacement_result+8\n fnstsw test_replacement_result+16\n"
        "fnstcw test_replacement_result+18\n"
        "addl $0x24, %esp\n popl %edi\n popl %esi\n popl %ebp\n popl %ebx\n ret");
}

static void patch(u32 address, const void* callback) {
    *(u8*)address = 0xe9;
    put((u8*)address + 1, (u32)callback - address - 5);
}

static struct Result run(u32 example, unsigned short control) {
    const u32 start = (example & 1) ? 0xfffffff0 : 150 + (example & 63);
    const u32 player = example / 16 % 7, owner = 7;
    const u32 mode = example % 16;
    /* Each row has an independently expected outcome. Owner ratios, the
     * clock origin (including wrap), and the completion byte also vary. */
    static const float scores[] = {
        .5f, .5f, .999f, 1.f, .95f, .25f, 0.f, .25f,
        .5f, .75f, .5f, .5f, 0.f, .25f, .5f, .95f,
    };
    static const float old_values[] = {
        .5f, 1.f, .25f, .25f, -.5f, .5f, .5f, 1.f,
        0.f, .25f, .5f, .5f, 0.f, .5f, .5f, -.5f,
    };
    memset(&fixture, 0, sizeof(fixture));
    task_write_score(fixture.brain + TASK_BEST, scores[mode]);
    put(fixture.brain + TASK_TICK, start + (mode == 9 ? 0 : 50));
    put(fixture.source + 5, mode ? (u32)fixture.previous : 0);
    put(fixture.source + 0x35, (u32)fixture.actor);
    if (mode == 14)
        put(fixture.source + 0x2d, 4);
    put(fixture.actor + 4, 1);
    put(fixture.actor + 0xe4, 100);
    put(fixture.actor + 0x174, owner);
    put(fixture.actor + 0x922, 1 + example / 128 % 3);
    put(fixture.actor + 0x926, 4);
    put(fixture.previous + 8, (u32)fixture.source);
    put(fixture.previous + 0xc, start);
    put(fixture.previous + 0x10, start + 10);
    fixture.previous[0x15] = mode == 1 || mode == 10 ? 1 + example / 16 % 255 : 0;
    fixture.previous[0x1a] = mode == 2 || mode == 3;
    task_write_score(fixture.previous + 0x1b, old_values[mode]);
    put(fixture.previous + 0x27, owner);
    put(fixture.previous + 0x33, 999 + example);
    put((void*)(0x643a80 + owner * 340), 1);
    put((void*)(0x643a80 + owner * 340 + 0xc), 0);
    put((void*)0x6def58, (u32)fixture.actor);
    put((void*)0x6def5c, 1);
    put((void*)0x6df180, 1);
    put((void*)0x644520, mode == 10 ? owner : player);
    put((void*)0x6e1f64, mode == 11);
    task_write_score((void*)0x5d8654, mode == 8 ? .5f : .9f);
    if (mode == 8)
        task_write_score(fixture.previous + 0x2b, 1000.f);
    if (mode == 12)
        put(fixture.brain + TASK_BEST, 0x7fc00000);
    last_error = 37;
    memcpy(&expected, &fixture, sizeof(fixture));
    __asm__ volatile("fninit\n fldcw %0" :: "m"(control));
    enter_gate(fixture.brain, fixture.source);
    observed.error = last_error;
    assert(!memcmp(&fixture, &expected, sizeof(fixture)));
    assert(observed.error == 37 && observed.control == control);
    observed.status &= 0x7dff; /* C1 is undefined after x87 stack pops. */
    return observed;
}

int main(void) {
    assert(mmap((void*)ORIGINAL_BASE, ORIGINAL_LENGTH, 7,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == (void*)ORIGINAL_BASE);
    for (u32 i = 0; i < sizeof(original_sections) / sizeof(*original_sections); ++i)
        memcpy((void*)original_sections[i].address, original_bytes + original_sections[i].offset,
               original_sections[i].size);
    attach_exception_segment();
    assert(same(HOSTILE_REPLACEMENT_SITE, hostile_replacement_bytes, sizeof(hostile_replacement_bytes)));
    patch(0x425b45, &accepted);
    patch(0x425b9f, &retained);
    static const u8 decisions[] = {1, 1, 0, 1, 1, 1, 0, 0, 0, 0, 1, 1, 0, 1, 1, 1};
    for (u32 example = 0; example < 4096; ++example) {
        const u32 mode = example % 16;
        const unsigned short control = mode == 13 ? 0x037f : 0x027f;
        const struct Result original = run(example, control);
        assert(original.decision == decisions[mode]);
        if (!mode)
            assert(original.score == SCORE_LOCAL && original.clock == CLOCK_LOCAL);

        patch(HOSTILE_REPLACEMENT_SITE, &hostile_replacement_entry);
        const struct Result native = run(example, control);
        assert(!memcmp(&native, &original, sizeof(original)));
        copy((void*)HOSTILE_REPLACEMENT_SITE, hostile_replacement_bytes, sizeof(hostile_replacement_bytes));
    }
    assert(replacement_completed == 256 && replacement_improved == 768 &&
           replacement_expired == 256 && replacement_retained == 1280 &&
           replacement_forwarded == 1280 && replacement_no_previous == 256);
    printf("{\"cases\":%u,", 4096);
    printf("\"completed\":%u,", replacement_completed);
    printf("\"improved\":%u,", replacement_improved);
    printf("\"expired\":%u,", replacement_expired);
    printf("\"retained\":%u,", replacement_retained);
    printf("\"forwarded\":%u,", replacement_forwarded);
    printf("\"no_previous\":%u}\n", replacement_no_previous);
    return 0;
}
