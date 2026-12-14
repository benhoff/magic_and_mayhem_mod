#include <assert.h>
#include <stdio.h>

#include "../runtime/combat-observe/ordinary_deadline.h"
#include "../protocols/include/mnm/ordinary_route_v1.h"

int main(void) {
    MnmOrdinaryDeadlines state={0};
    assert(mnm_ordinary_deadline_miss(&state,7)==1);
    assert(mnm_ordinary_deadline_miss(&state,7)==0);
    assert(state.missed_orders==1);
    assert(mnm_ordinary_deadline_miss(&state,7)==0);
    assert(mnm_ordinary_deadline_miss(&state,8)==MNM_OR_MISS_LIMIT);

    mnm_ordinary_deadline_progress(&state);
    assert(state.last_missed_order==0 && state.missed_orders==0);
    assert(mnm_ordinary_deadline_miss(&state,9)==1);
    mnm_ordinary_deadline_progress(&state);
    assert(mnm_ordinary_deadline_miss(&state,9)==1);
    assert(mnm_ordinary_deadline_miss(&state,10)==MNM_OR_MISS_LIMIT);
    puts("Repeated same-order misses, distinct-order retirement and progress reset passed");
}
