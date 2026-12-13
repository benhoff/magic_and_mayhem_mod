#pragma once
#include "owner_selector_v2.h"

/* Little endian. The V2 prefix retains the batch layout. Mode 4 sends an
 * OFFER with draw zero. NEED_DRAW permits exactly one RESOLVE request,
 * identical except for the event and 31-bit draw. Only RANK is final. */
#define MNM_SELECTOR_V3_BYTES 2220u
enum { SELECTOR_RANKING = 4 };
enum { SELECTOR_RESOLVE = 4 };
enum { SELECTOR_NEED_DRAW = 5 };

typedef struct {
    uint32_t magic, version, bytes, ready, request, reply, mode;
    MnmSelectorInput input;
    MnmSelectorResult result;
    uint32_t matched, applied, refused, failed, mismatched;
    uint32_t batched, offers, batch_request;
    MnmSelectorTransition exhausted[MNM_SELECTOR_SLOTS][2];
    /* Weighted saves publish the incumbent after the save callback.
     * The last two fields count follow-up requests and accepted ranks. */
    uint32_t weighted, draw_requests, ranked;
} MnmOwnerSelectorV3;
#ifdef __cplusplus
static_assert(sizeof(MnmOwnerSelectorV3) == MNM_SELECTOR_V3_BYTES);
#else
_Static_assert(sizeof(MnmOwnerSelectorV3) == MNM_SELECTOR_V3_BYTES, "selector ranking channel");
#endif
