/* Host score handoff for admitted kind 15 candidates. */
#include "../../protocols/include/mnm/summon_score_v1.h"

static MnmSummonScoreV1* summon_score_wire;
static HANDLE summon_score_file;
static u32 summon_score_deadline;
static int summon_score_disabled;

static void summon_score_close(void) {
    if (summon_score_wire)
        UnmapViewOfFile(summon_score_wire);
    if (summon_score_file)
        CloseHandle(summon_score_file);
    summon_score_wire = 0;
    summon_score_file = 0;
}

static void summon_score_open(void) {
    char path[2048];
    const u32 length = GetEnvironmentVariableA(MNM_SUMMON_SCORE_CHANNEL, path, sizeof(path));
    u32 frequency[2];
    if (!length || length >= sizeof(path) || !QueryPerformanceFrequency(frequency) ||
        frequency[1] || frequency[0] < 1000)
        return;
    HANDLE file = CreateFileA(path, 0xc0000000u, 3, 0, 3, 0x80, 0);
    if (file == (HANDLE)-1)
        return;
    HANDLE mapping = CreateFileMappingA(file, 0, 4, 0, 0, 0);
    CloseHandle(file);
    MnmSummonScoreV1* wire = mapping ? MapViewOfFile(mapping, 2, 0, 0, sizeof(*wire)) : 0;
    if (mapping)
        CloseHandle(mapping);
    if (!wire || wire->magic != MNM_SUMMON_SCORE_MAGIC ||
        wire->version != MNM_SUMMON_SCORE_VERSION || wire->bytes != sizeof(*wire) ||
        __atomic_load_n(&wire->ready, __ATOMIC_ACQUIRE) != 1 || wire->request || wire->reply) {
        if (wire)
            UnmapViewOfFile(wire);
        return;
    }
    const char suffix[] = ".wake";
    if (length + sizeof(suffix) > sizeof(path)) {
        UnmapViewOfFile(wire);
        return;
    }
    copy(path + length, suffix, sizeof(suffix));
    HANDLE wake = CreateFileA(path, 0x40000000u, 3, 0, 3, 0x80, 0);
    if (wake == (HANDLE)-1) {
        UnmapViewOfFile(wire);
        return;
    }
    summon_score_wire = wire;
    summon_score_file = wake;
    summon_score_deadline = frequency[0] / 125; /* 8 ms, then keep the x87 result. */
    summon_score_disabled = 0;
}

static void summon_score_apply(u32 species, u32 wait, u32 input, u32 members, u32 matching,
                               u32 choices, u32 seen, float* score) {
    MnmSummonScoreV1* wire = summon_score_wire;
    if (!wire || summon_score_disabled || wire->request >= MNM_SUMMON_SCORE_LIMIT)
        return;
    u32 begin[2], now[2], written;
    if (!QueryPerformanceCounter(begin))
        return;
    const u32 next = wire->request + 1;
    wire->species = species;
    wire->wait = wait;
    wire->input_bits = input;
    wire->members = members;
    wire->matching = matching;
    wire->choices = choices;
    wire->seen_enemy = seen;
    __atomic_store_n(&wire->request, next, __ATOMIC_RELEASE);
    if (SetFilePointer(summon_score_file, 0, 0, 0) != 0 ||
        !WriteFile(summon_score_file, &next, sizeof(next), &written, 0) || written != sizeof(next)) {
        ++wire->refused;
        summon_score_disabled = 1;
        return;
    }
    wire->notify = next;
    for (;;) {
        if (!QueryPerformanceCounter(now) || now[0] - begin[0] >= summon_score_deadline) {
            ++wire->timed_out;
            summon_score_disabled = 1;
            return;
        }
        if (__atomic_load_n(&wire->reply, __ATOMIC_ACQUIRE) == next)
            break;
        __asm__ volatile("pause");
    }
    if (wire->accepted != 1 || wire->species != species || wire->wait != wait ||
        wire->input_bits != input || wire->members != members || wire->matching != matching ||
        wire->choices != choices || wire->seen_enemy != seen) {
        ++wire->refused;
        return;
    }
    if (wire->output_bits != get(score)) {
        ++wire->disagreed;
        summon_score_disabled = 1;
        return;
    }
    put(score, wire->output_bits);
    ++wire->applied;
    wire->last_applied_species = species;
}
