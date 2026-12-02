#ifndef MNM_SUMMON_LINEAGE_V2_H
#define MNM_SUMMON_LINEAGE_V2_H

#include "summon_lineage_v1.h"

/* V2 preserves the V1 fields and adds the execution readiness request to issue
 * rows. Zero denotes the original readiness path. Other stages append zero. */
enum { MNM_SUMMON_LINEAGE_V2_WORDS = MNM_SUMMON_LINEAGE_WORDS + 1 };

#endif
