#pragma once
#include "owner_selector_v1.h"

/* V2 uses V1 step inputs and results. Only BEGIN publishes a new table.
 * The two columns represent exhausted and positive signed budgets. A slot
 * may be 256 at FINISH. All multibyte fields are little endian. */
#define MNM_SELECTOR_V2_BYTES 2208u
#define MNM_SELECTOR_SLOTS 256u
/* Only mode 3 accepts transitions without a PE32 reference. Offers always
 * require comparison. The V2 layout and counter meanings stay unchanged. */
enum { SELECTOR_SHADOW = 1, SELECTOR_APPLY, SELECTOR_TRANSITIONS };
typedef struct {
    uint16_t slot;
    uint8_t action, prepare;
} MnmSelectorTransition;
typedef struct {
    uint32_t magic, version, bytes, ready, request, reply, mode;
    MnmSelectorInput input;
    MnmSelectorResult result;
    uint32_t matched, applied, refused, failed, mismatched;
    uint32_t batched, offers, batch_request;
    MnmSelectorTransition exhausted[MNM_SELECTOR_SLOTS][2];
} MnmOwnerSelectorV2;
#ifdef __cplusplus
static_assert(sizeof(MnmOwnerSelectorV2) == MNM_SELECTOR_V2_BYTES);
#else
_Static_assert(sizeof(MnmOwnerSelectorV2) == MNM_SELECTOR_V2_BYTES, "batched selector channel");
#endif
