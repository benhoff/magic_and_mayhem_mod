#pragma once
#include <stdint.h>

/* Little endian words only. Slots are indices, scores are binary32 bits.
 * A slice begins once, then reports offers and exhausted evaluators.
 * The World owns all callbacks and supplies each required draw once. */
#define MNM_SELECTOR_MAGIC 0x31534f4du
#define MNM_SELECTOR_BYTES 148u
#define MNM_SELECTOR_LIMIT 1000000u
enum { SELECTOR_BEGIN = 1, SELECTOR_EXHAUSTED, SELECTOR_OFFER };
enum { SELECTOR_VISIT = 1, SELECTOR_YIELD, SELECTOR_FINISH, SELECTOR_RANK };
typedef struct {
    uint32_t event, count, slot, reset, root, budget;
    uint32_t score, bias, best, ties, weight, weighted, save, reject_one, draw;
} MnmSelectorInput;
typedef struct {
    uint32_t action, slot, prepare, debit;
    uint32_t score, best, ties, weight, consume, save;
} MnmSelectorResult;
typedef struct {
    uint32_t magic, version, bytes, ready, request, reply, mode;
    MnmSelectorInput input;
    MnmSelectorResult result;
    uint32_t matched, applied, refused, failed, mismatched;
} MnmOwnerSelectorV1;
#ifdef __cplusplus
static_assert(sizeof(MnmOwnerSelectorV1) == MNM_SELECTOR_BYTES);
#else
_Static_assert(sizeof(MnmOwnerSelectorV1) == MNM_SELECTOR_BYTES, "selector channel");
#endif
