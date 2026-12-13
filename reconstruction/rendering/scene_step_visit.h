#pragma once

#include "scene_state_visit.h"

// No-CD 4f8960, one supported destination with no terrain sprite. The
// backend admits the complete private preimage, including the empty pick
// rectangles and the local, already visible actor. No live-memory admission.
static inline MnmVisitResult mnm_visit_dispatched_step(MnmCellServices b, unsigned scene) {
    typedef unsigned U;
    void *ctx = b.context;
    if (!b.ownsReviewedInput || !b.r || !b.r16 || !b.w || !b.local || !b.rotate ||
        !b.ownsReviewedInput(ctx,scene)) return MNM_VISIT_REFUSED;

    const U dst = b.r(ctx,scene+0x79), a = b.r(ctx,0x6def58);
    const U terrain = b.r(ctx,0x65660c), player = b.r(ctx,0x644520);
    if (!dst || dst != b.r(ctx,0x6c54dc) || !a || !terrain || player >= 8 ||
        b.r(ctx,scene+0x31) || b.r(ctx,scene+0x6d) || b.r(ctx,scene+0x75) ||
        b.r(ctx,scene+0x7d) || b.r(ctx,scene+0x81) || b.r(ctx,scene+0x85) ||
        b.r(ctx,scene+0x89) || b.r(ctx,scene+0x8d) || b.r(ctx,0x6a49cc) ||
        b.r16(ctx,dst) != 1 || b.r(ctx,terrain+356+0x84) ||
        b.r16(ctx,dst+2) != 0xffff || b.r16(ctx,dst+4) || b.r16(ctx,dst+6) != 0xffff ||
        b.r16(ctx,dst+10) != 0x41 || b.r16(ctx,dst+16) != 0xffff ||
        b.r16(ctx,dst+22) != 0x40) return MNM_VISIT_REFUSED;

    const U descriptor = b.r(ctx,a+0xb4), style = b.r(ctx,a+0xcf7);
    if (!descriptor || !style || b.r(ctx,a) || b.r(ctx,a+4) != 1 ||
        b.r(ctx,a+0x174) != player || !b.r(ctx,a+0x24+player*4) ||
        b.r(ctx,a+0xe4) != 50 || b.r(ctx,a+12) || b.r(ctx,a+16) ||
        b.r(ctx,a+24) || b.r(ctx,a+28) || b.r(ctx,a+0xb7f) ||
        b.r(ctx,a+0x108) || b.r(ctx,a+0x778) || b.r(ctx,a+0x798) ||
        b.r(ctx,a+0x855) || b.r(ctx,a+0xbf3) || b.r(ctx,style+120) != ~0u ||
        b.r(ctx,style+240) != ~0u || b.r(ctx,style+360) != ~0u ||
        b.r(ctx,a+0x608) != 6 || b.r(ctx,a+0x610)) return MNM_VISIT_REFUSED;

    const U x = b.r(ctx,a+8), fine = b.r(ctx,a+20), residual = b.r(ctx,a+0xb7b);
    const U behavior = b.r(ctx,a+0x5ec), pending = b.r(ctx,a+0x5f0), action = b.r(ctx,a+0x5fc);
    if (x == 1) {
        // A pending reset cannot repair occupancy. Refuse an already idle
        // actor here because that branch requires a write to the source.
        if (behavior != 2 || pending > 2 || action != 2 || b.r(ctx,a+0x618) != 1 ||
            b.r(ctx,a+0x977) != 1 || b.r(ctx,a+0x99b) || b.r(ctx,a+0x99f) ||
            b.r(ctx,a+0x9a3) || (fine != 8 && fine != 16 && fine != 24) ||
            residual != 32-fine) return MNM_VISIT_REFUSED;
    } else if (x || fine || residual || pending || b.r(ctx,a+0x618) ||
               b.r(ctx,a+0x977) != 2 || !((behavior == 1 && action == 1) ||
                                         (behavior == 2 && action == 15))) {
        return MNM_VISIT_REFUSED;
    }

    // The reservation and current tile are either distinct under behavior
    // 2 or already coincident with bit zero set. Neither needs a tile write.
    const U offset = fine+residual;
    if (!b.local(ctx,a) ||
        !b.rotate(ctx,a,b.r(ctx,descriptor+8)+offset,b.r(ctx,descriptor+12)+offset/2))
        return MNM_VISIT_DISCARD;
    b.w(ctx,0x6e8db0,b.r(ctx,0x6e8db0)+1);
    return MNM_VISIT_ADVANCED;
}
