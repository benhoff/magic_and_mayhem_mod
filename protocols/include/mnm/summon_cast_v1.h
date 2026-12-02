#ifndef MNM_SUMMON_CAST_V1_H
#define MNM_SUMMON_CAST_V1_H

#include <stdint.h>

#define MNM_SUMMON_CAST_MAGIC UINT32_C(0x3143534d)
#define MNM_SUMMON_CAST_VERSION UINT32_C(1)
#define MNM_SUMMON_CAST_BYTES UINT32_C(108)
#define MNM_SUMMON_CAST_LIMIT UINT32_C(256)
#define MNM_SUMMON_CAST_CHANNEL "MNM_SUMMON_CAST_CHANNEL"

enum { MNM_SUMMON_CAST_INSTALL = 1, MNM_SUMMON_CAST_SUBMIT = 2 };

typedef struct {
    uint32_t world, owner, caster, species, wait;
} MnmSummonCastWinnerV1;

typedef struct {
    uint32_t caster, species, count, x, y, z;
} MnmSummonCastIntentV1;

/* Little-endian words. One outstanding request, with release publication of
 * request and reply. The install request number is the single-use ticket.
 * The game alone applies the reply and owns the cast latch and other state. */
typedef struct {
    uint32_t magic, version, bytes, ready;
    uint32_t request, reply, operation, ticket;
    MnmSummonCastWinnerV1 winner;
    uint32_t x, y, z;
    uint32_t accepted;
    MnmSummonCastIntentV1 intent;
    uint32_t installed, submitted, timed_out, refused;
} MnmSummonCastV1;

#ifdef __cplusplus
static_assert(sizeof(MnmSummonCastV1) == MNM_SUMMON_CAST_BYTES);
#else
_Static_assert(sizeof(MnmSummonCastV1) == MNM_SUMMON_CAST_BYTES, "summon cast wire size");
#endif

#endif
