#pragma once
#include "owner_selector_v6.h"
#include "owner_kind6_v1.h"

/* V6 prefix. Only the OFFER whose sequence matches proposal_request
 * carries a fresh kind-6 snapshot. A refusal leaves both states untouched. */
enum { SELECTOR_SWEEP_KIND6 = 6 };
#define MNM_SELECTOR_V7_BYTES 1171328u
typedef struct {
    MnmOwnerSelectorV6 selector;
    uint32_t proposal_request, completed, declined, draws;
    MnmKind6Request snapshot;
    MnmKind6Reply candidate;
} MnmOwnerSelectorV7;
#ifdef __cplusplus
static_assert(sizeof(MnmOwnerSelectorV7) == MNM_SELECTOR_V7_BYTES);
#else
_Static_assert(sizeof(MnmOwnerSelectorV7) == MNM_SELECTOR_V7_BYTES, "kind-6 sweep channel");
#endif
