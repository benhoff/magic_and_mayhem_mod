#ifndef MNM_SUMMON_LINEAGE_V1_H
#define MNM_SUMMON_LINEAGE_V1_H

/* Little-endian u32 fields. Task IDs are session-local generations.
 * The issue row's last word is the applied native submission request, or zero. */
enum {
    MNM_SUMMON_LINEAGE_CANDIDATE = 1,
    MNM_SUMMON_LINEAGE_WINNER = 2,
    MNM_SUMMON_LINEAGE_INSTALL = 3,
    MNM_SUMMON_LINEAGE_ISSUE = 4,
    MNM_SUMMON_LINEAGE_WORDS = 12,
    MNM_SUMMON_LINEAGE_LIMIT = 8192,
};

#endif
