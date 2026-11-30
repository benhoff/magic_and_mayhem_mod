#pragma once
#include "terrain_light_delta_v2.h"

/* Optional V2 diagnostic after the six traffic counters in the unused result
 * lane. The worker writes the sample and its identity before REPLY. The game
 * thread acknowledges application and records observations at acquisition.
 * No consumer reads its rendering bytes from this lane. */
#define MNM_LPS_OFFSET (128u + 2u * MNM_LIGHT_V1_MAX_BYTES + 64u)
#define MNM_LPS_MAGIC 0x3253504cu /* LPS2 */
#define MNM_LPS_HEADER 64u
#define MNM_LPS_RECORDS 4096u
#define MNM_LPS_WORDS 13u
#define MNM_LPS_JOURNAL (MNM_LPS_HEADER + MNM_LD_MAX_FIELD_BYTES)
#define MNM_LPS_DIALOGUE_FIELD (MNM_LPS_JOURNAL + MNM_LPS_RECORDS * MNM_LPS_WORDS * 4u)
#define MNM_LPS_DIALOGUE_LOG (MNM_LPS_DIALOGUE_FIELD + MNM_LD_MAX_FIELD_BYTES)
#define MNM_LPS_DIALOGUE_RECORDS 256u
#define MNM_LPS_DIALOGUE_REQUEST 9u
#define MNM_LPS_DIALOGUE_REPLY 10u

/* Game submits one original stamp while the worker is idle. The worker writes
 * the separate candidate and replies before the game resumes the original copy. */
enum MnmLightDialogueWord {
    MNM_LPD_SEQUENCE, MNM_LPD_GENERATION, MNM_LPD_TICK, MNM_LPD_CALLER,
    MNM_LPD_COLUMN, MNM_LPD_ROW, MNM_LPD_LAYER, MNM_LPD_RESULT, MNM_LPD_WORDS
};
enum MnmLightDialogueResult {
    MNM_LPD_UNAVAILABLE, MNM_LPD_APPLIED, MNM_LPD_REFUSED
};

static inline unsigned int mnm_lps_dialogue_serial(unsigned int count) {
    return MNM_LPS_DIALOGUE_LOG + count * MNM_LPD_WORDS * 4u;
}

enum MnmLightPublicationShadowWord {
    MNM_LPS_SEQUENCE = 1, MNM_LPS_GENERATION, MNM_LPS_TICK, MNM_LPS_WIDTH,
    MNM_LPS_HEIGHT, MNM_LPS_LAYERS, MNM_LPS_EXTENT, MNM_LPS_ACCEPTED,
    MNM_LPS_COUNT, MNM_LPS_DROPPED, MNM_LPS_DIALOGUE_SEQUENCE,
    MNM_LPS_DIALOGUE_COUNT, MNM_LPS_DIALOGUE_DROPPED
};

enum MnmLightPublicationShadowResult {
    MNM_LPS_UNAVAILABLE, MNM_LPS_OTHER_TICK, MNM_LPS_OTHER_GEOMETRY,
    MNM_LPS_MATCH, MNM_LPS_DIFFERENT, MNM_LPS_DIALOGUE_RECOVERED,
    MNM_LPS_DIALOGUE_MATCH, MNM_LPS_DIALOGUE_DIFFERENT
};

static inline unsigned int mnm_lps_check(const unsigned int* session, const unsigned int* shadow,
        unsigned int tick, unsigned int width, unsigned int height, unsigned int layers,
        const unsigned char* field, unsigned int bytes) {
    if (__atomic_load_n(session + MNM_LS_PHASE, __ATOMIC_ACQUIRE) != MNM_LS_IDLE ||
            session[MNM_LS_DISABLED]) return MNM_LPS_UNAVAILABLE;
    const unsigned int sequence = shadow[MNM_LPS_SEQUENCE];
    if (!sequence || !shadow[MNM_LPS_GENERATION] ||
            sequence != shadow[MNM_LPS_ACCEPTED] || sequence != session[MNM_LS_SEQUENCE])
        return MNM_LPS_UNAVAILABLE;
    if (shadow[MNM_LPS_TICK] != tick) return MNM_LPS_OTHER_TICK;
    if (shadow[MNM_LPS_WIDTH] != width || shadow[MNM_LPS_HEIGHT] != height ||
            shadow[MNM_LPS_LAYERS] != layers || shadow[MNM_LPS_EXTENT] != bytes ||
            !bytes || bytes > MNM_LD_MAX_FIELD_BYTES)
        return MNM_LPS_OTHER_GEOMETRY;
    const unsigned char* native = (const unsigned char*)shadow + MNM_LPS_HEADER;
    const int raw_match = mnm_ld_equal(field, native, bytes);
    if (shadow[MNM_LPS_DIALOGUE_SEQUENCE] != sequence)
        return raw_match ? MNM_LPS_MATCH : MNM_LPS_DIFFERENT;
    const unsigned char* dialogue = (const unsigned char*)shadow + MNM_LPS_DIALOGUE_FIELD;
    if (!mnm_ld_equal(field, dialogue, bytes)) return MNM_LPS_DIALOGUE_DIFFERENT;
    return raw_match ? MNM_LPS_DIALOGUE_MATCH : MNM_LPS_DIALOGUE_RECOVERED;
}
