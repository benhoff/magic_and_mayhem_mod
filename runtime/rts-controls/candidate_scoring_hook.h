/* Shared candidate scoring entry points in the pinned No-CD image. */
#include "candidate_scoring.h"

#define CANDIDATE_SCORE_SITE 0x414ff0
#define CANDIDATE_WEIGHT_SITE 0x40edb0
static const u8 candidate_score_bytes[] = {0x8b, 0x41, 0x04, 0x8b, 0x4c, 0x24, 0x04};
static const u8 candidate_weight_bytes[] = {0x8b, 0x44, 0x24, 0x0c, 0xb9, 0x80, 0x3a, 0x64, 0x00};

static int candidate_scoring_enabled;
static char candidate_scoring_result[2048];
enum { CANDIDATE_SCORE_CALLS, CANDIDATE_WEIGHT_CALLS, CANDIDATE_SCORING_COUNTS };
static u32 candidate_scoring_counts[CANDIDATE_SCORING_COUNTS];

static long double THIS candidate_score_entry(const u8* task, const float* probability) {
    ++candidate_scoring_counts[CANDIDATE_SCORE_CALLS];
    return candidate_score(get(task + 4), probability);
}

static void THIS candidate_weight_entry(void* task, u32 kind, float* score, u32 owner) {
    (void)task;
    ++candidate_scoring_counts[CANDIDATE_WEIGHT_CALLS];
    candidate_weight(kind, score, owner);
}

static const struct { u32 address, size; const u8* bytes; const void* entry; } candidate_scoring_sites[] = {
    {CANDIDATE_SCORE_SITE, sizeof(candidate_score_bytes), candidate_score_bytes, candidate_score_entry},
    {CANDIDATE_WEIGHT_SITE, sizeof(candidate_weight_bytes), candidate_weight_bytes, candidate_weight_entry},
};
enum { CANDIDATE_SCORING_SITES = sizeof(candidate_scoring_sites) / sizeof(*candidate_scoring_sites) };

static void candidate_scoring_configure(void) {
    candidate_scoring_enabled = source_queue_configure_site(
        "MNM_CANDIDATE_SCORING_ACTIVE", "MNM_CANDIDATE_SCORING_RESULT", candidate_scoring_result,
        sizeof(candidate_scoring_result), CANDIDATE_SCORE_SITE, candidate_score_bytes,
        sizeof(candidate_score_bytes)) &&
        same(CANDIDATE_WEIGHT_SITE, candidate_weight_bytes, sizeof(candidate_weight_bytes));
}

static void candidate_scoring_close(void) {
    if (candidate_scoring_enabled)
        source_queue_write(candidate_scoring_result, "MNMCSS01", candidate_scoring_counts,
                           CANDIDATE_SCORING_COUNTS);
}
