#pragma once

#include "scene_state_visit.h"

// Isolated No-CD 4f8960 visit at the reserved end of one westbound step.
// As in scene_state_visit.h the backend must own the full reviewed preimage,
// including the pools, descriptor, viewport and all service inputs.
static inline MnmVisitResult mnm_visit_motion_state(MnmCellServices b, unsigned scene) {
    typedef unsigned U;
    void *ctx = b.context;
    if (!b.ownsReviewedInput || !b.r || !b.r16 || !b.w || !b.w16 || !b.local ||
        !b.rotate || !b.ownsReviewedInput(ctx,scene)) return MNM_VISIT_REFUSED;

    const U dst = b.r(ctx,scene+0x79), a = b.r(ctx,0x6def58), player = b.r(ctx,0x644520);
    if (!dst || dst > ~0u-23 || dst != b.r(ctx,0x6c54dc) || b.r(ctx,0x6c5494) != 4 ||
        !a || b.r(ctx,0x6def58+0x228) != 1 || player >= 8 || b.r(ctx,scene+0x31) ||
        b.r(ctx,scene+0x6d) || b.r(ctx,scene+0x75) || b.r(ctx,scene+0x7d) ||
        b.r(ctx,scene+0x81) || b.r(ctx,scene+0x85) || b.r(ctx,scene+0x89) ||
        b.r(ctx,scene+0x8d) || b.r(ctx,b.r(ctx,0x65660c)+0x84) || b.r(ctx,0x6a49cc))
        return MNM_VISIT_REFUSED;
    for (U i = 0; i < 2; ++i) {
        const U p = dst+12*i;
        if (b.r16(ctx,p) || b.r16(ctx,p+2) != 0xffff || b.r16(ctx,p+6) != 0xffff ||
            b.r16(ctx,p+4) != (p == dst ? 0u : 0xffffu) ||
            b.r16(ctx,p+10) != (p == dst ? 0x41u : 0x40u)) return MNM_VISIT_REFUSED;
    }

    const U behavior = b.r(ctx,a+0x5ec), target = a+0x97f+28;
    if (b.r(ctx,a) || b.r(ctx,a+4) != 1 || b.r(ctx,a+8) != 1 ||
        b.r(ctx,a+12) || b.r(ctx,a+16) || b.r(ctx,a+20) != 32 ||
        b.r(ctx,a+24) || b.r(ctx,a+28) || b.r(ctx,a+0x618) != 1 ||
        b.r(ctx,a+0x608) != 6 || b.r(ctx,a+0x610) || b.r(ctx,a+0x5fc) != 2 ||
        (behavior != 1 && behavior != 2) || b.r(ctx,a+0x977) != 1 ||
        b.r(ctx,a+0x97b) != 2 || b.r(ctx,target) || b.r(ctx,target+4) ||
        b.r(ctx,target+8) || b.r(ctx,target+12) != 6) return MNM_VISIT_REFUSED;

    const U style = b.r(ctx,a+0xcf7), descriptor = b.r(ctx,a+0xb4);
    if (!descriptor || !style || !b.r(ctx,a+0x24+player*4) || b.r(ctx,a+0x174) != player ||
        b.r(ctx,a+0xe4) != 50 || b.r(ctx,a+0x108) || b.r(ctx,a+0x778) ||
        b.r(ctx,a+0x798) || b.r(ctx,a+0x855) || b.r(ctx,a+0xb7b) || b.r(ctx,a+0xb7f) ||
        b.r(ctx,a+0xbf3) || b.r(ctx,style+120) != ~0u || b.r(ctx,style+240) != ~0u ||
        b.r(ctx,style+360) != ~0u) return MNM_VISIT_REFUSED;

    // The lookup uses the destination's slot. Only selector 1 repairs bit
    // zero at the still-current XYZ, without restoring its occupant index.
    if (behavior == 1) b.w16(ctx,dst+12+10,0x41);
    if (!b.local(ctx,a)) return MNM_VISIT_DISCARD;
    // View zero, one tile east of the visited destination. A full queue
    // suppresses publication but still advances history and the attempt count.
    if (!b.rotate(ctx,a,b.r(ctx,descriptor+8)+32,b.r(ctx,descriptor+12)+16))
        return MNM_VISIT_DISCARD;
    b.w(ctx,0x6e8db0,b.r(ctx,0x6e8db0)+1);
    return MNM_VISIT_ADVANCED;
}
