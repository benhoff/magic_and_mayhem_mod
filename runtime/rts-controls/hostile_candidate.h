/* Successful-candidate branch of the No-CD kind 6 evaluator (0x431ce0).
 * The original probe loop reaches this branch with all path totals committed. */
enum {
    HOSTILE_KIND = 4,
    HOSTILE_SOURCE = 8,
    HOSTILE_OWNER = 0x27,
    HOSTILE_LIFETIME = 0x15b,
    HOSTILE_FEATURES = 0x15f,
    HOSTILE_EMITTED = 0x18b,
    HOSTILE_TARGET = 0x18c,
    HOSTILE_TRAVEL = 0x19c,
    HOSTILE_DANGER = 0x1a0,
    HOSTILE_RISK = 0x1a4,
    HOSTILE_PREFIX_COUNT = 67,
    HOSTILE_FEATURE_COUNT = 72,
};

typedef void (*HostilePrefix)(void*, void*, int, void*, int, ...);
typedef int (THIS *HostileSourceCount)(void*);
typedef void (THIS *HostileAppend)(void*, void*, u32, const int*);
typedef void (THIS *HostileInference)(void*, u32, void*, int, float*);
#include "candidate_scoring.h"

static int hostile_candidate_vector_valid(const u8* features) {
    const u32 begin = get(features + 4);
    const u32 end = get(features + 8);
    const u32 capacity = get(features + 12);
    if (!begin)
        return !end && !capacity;
    return !(begin & 3) && !(end & 3) && !(capacity & 3) &&
           begin <= end && end <= capacity && capacity - begin <= 4096;
}

static int hostile_candidate_lifetime(const void* travel) {
    int lifetime;
    /* The original exponential draw leaves its result in ST(0). Keep both
     * additions in x87 through the original truncation, with no float spill. */
    __asm__ volatile(
        "pushl $0x42c80000\n movl $0x40b3f0, %%eax\n call *%%eax\n"
        "fiaddl (%1)\n fadds 0x5c5a78\n"
        "movl $0x59bee0, %%eax\n call *%%eax"
        : "=&a"(lifetime) : "r"(travel) : "ecx", "edx", "cc", "memory");
    return lifetime;
}

static int hostile_candidate_radius(const void* squared) {
    int radius;
    __asm__ volatile(
        "fildl (%1)\n fsqrt\n movl $0x59bee0, %%eax\n call *%%eax"
        : "=&a"(radius) : "r"(squared) : "edx", "cc", "memory");
    return radius;
}

#include "hostile_feature_generation.h"

static void hostile_candidate_prefix(u8* source, u8* target, int lifetime, u8* features) {
    if (!hostile_features_try(source, target, lifetime, features))
        ((HostilePrefix)HOSTILE_PREFIX_ENTRY)(source, target, lifetime, features,
                                            HOSTILE_PREFIX_COUNT, HOSTILE_FEATURE_IDS);
}

static void hostile_candidate_build(u8* task, float* score) {
    u8* features = task + HOSTILE_FEATURES;
    u8* target = (u8*)get(task + HOSTILE_TARGET);
    u8* source = (u8*)get(task + HOSTILE_SOURCE);
    const int lifetime = hostile_candidate_lifetime(task + HOSTILE_TRAVEL);
    put(task + HOSTILE_LIFETIME, lifetime);
    hostile_candidate_prefix(source, target, lifetime, features);
    /* Source counting also advances its traversal slots in the original. */
    const int members = ((HostileSourceCount)0x4078f0)(source);
    /* The admitted destination region has a nonzero assignment parameter. */
    const int suffix[] = {
        hostile_candidate_radius(target + 0x1d),
        (int)get(task + HOSTILE_TRAVEL),
        (int)get(task + HOSTILE_DANGER) / members,
        (int)get(task + HOSTILE_RISK) / members,
        0,
    };
    const u32 end = get(features + 8);
    if (get(features + 12) - end >= sizeof(suffix)) {
        for (u32 i = 0; i < sizeof(suffix) / sizeof(*suffix); ++i)
            put((void*)(end + i * 4), suffix[i]);
        put(features + 8, end + sizeof(suffix));
    } else {
        /* Append one at a time to retain the original allocation size and
         * ownership on the first word that exceeds available storage. */
        for (u32 i = 0; i < sizeof(suffix) / sizeof(*suffix); ++i)
            ((HostileAppend)0x43de50)(features, (void*)get(features + 8), 1, &suffix[i]);
    }

    float probabilities[3];
    ((HostileInference)0x4766b0)((void*)0x6c3898, 6, features, 3, probabilities);
    *score = (float)candidate_score(6, probabilities);
    candidate_weight(6, score, get(task + HOSTILE_OWNER));
}
