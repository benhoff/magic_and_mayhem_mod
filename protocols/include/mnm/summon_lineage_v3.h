#ifndef MNM_SUMMON_LINEAGE_V3_H
#define MNM_SUMMON_LINEAGE_V3_H

#include "summon_lineage_v2.h"

/* V3 issue rows append the linked item-use row number. The item-use row
 * records the installed task, mana before and after, readiness request and
 * slot whose quantity fell by one. */
enum { MNM_SUMMON_LINEAGE_ITEM = 5, MNM_SUMMON_LINEAGE_V3_WORDS = 14 };

#endif
