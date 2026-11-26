#ifndef MNM_PACER_DEADLINE_V1_H
#define MNM_PACER_DEADLINE_V1_H
/* Optional owned measurement control and cumulative counters. Little endian.
 * The deadline remains the game's own previous tick plus its EDI period. */
#define MNM_PACER_DEADLINE_MAGIC "MNMPDW01"
#define MNM_PACER_DEADLINE_BYTES 32u
#define MNM_PACER_DEADLINE_VERSION 1u
#define MNM_PACER_DEADLINE_MODE 4u
#define MNM_PACER_DEADLINE_SLEEPS 5u
#define MNM_PACER_DEADLINE_REQUESTED_MS 6u
#define MNM_PACER_DEADLINE_COMMITS 7u
#endif
