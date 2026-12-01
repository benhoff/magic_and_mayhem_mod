#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The transport keeps this deadline private to one owned worker. Zero makes
 * the first wait use the idle interval. */
int64_t mnm_ai_energy_poll_until(void);
void mnm_ai_energy_wait(int64_t until);

#ifdef __cplusplus
}
#endif
