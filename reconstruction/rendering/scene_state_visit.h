#pragma once

// Isolated No-CD 4f8960 subset. The backend must admit the complete owned
// preimage, including transitive service inputs. Shape checks below do not
// authorize live memory. No renderer, row storage or sprite resolver is needed.
typedef enum { MNM_VISIT_REFUSED, MNM_VISIT_ADVANCED, MNM_VISIT_DISCARD } MnmVisitResult;
typedef struct {
    void *context;
    int (*ownsReviewedInput)(void*,unsigned);
    unsigned (*r)(void*,unsigned);
    unsigned (*r16)(void*,unsigned);
    void (*w)(void*,unsigned,unsigned);
    void (*w16)(void*,unsigned,unsigned);
    void (*unlink)(void*,unsigned,unsigned);
    unsigned (*cut)(void*,unsigned,unsigned);
    unsigned (*local)(void*,unsigned);
    unsigned (*commander)(void*,unsigned,unsigned);
    void (*sight)(void*,unsigned,unsigned,unsigned,unsigned);
    int (*rotate)(void*,unsigned,unsigned,unsigned);
    void (*particleWord)(void*,unsigned);
} MnmCellServices;

static inline MnmVisitResult mnm_visit_cell_state(MnmCellServices b, unsigned scene) {
    typedef unsigned U;
    const U actors = 0x6def58, effects = 0x689498, ownerTable = 0x643a80;
    const U none = 0xffff, stride = 0x22e, rng = 0x6574c8;
    void* ctx = b.context;
    if (!b.ownsReviewedInput || !b.r || !b.r16 || !b.w || !b.w16 ||
        !b.unlink || !b.cut || !b.local || !b.commander || !b.sight ||
        !b.rotate || !b.particleWord || !b.ownsReviewedInput(ctx,scene)) return MNM_VISIT_REFUSED;

    // One empty terrain cell at the origin, no artifacts, secondary occupants,
    // picking, attachment layers or callbacks from the row consumer.
    const U cell = b.r(ctx,scene+0x79), player = b.r(ctx,0x644520);
    if (cell != b.r(ctx,0x6c54dc) || player >= 8 || b.r(ctx,scene+0x31) ||
        b.r(ctx,scene+0x7d) || b.r(ctx,scene+0x81) || b.r(ctx,scene+0x85) ||
        b.r(ctx,scene+0x75) || b.r(ctx,scene+0x6d) || b.r16(ctx,cell) ||
        b.r(ctx,b.r(ctx,0x65660c)+0x84) || b.r16(ctx,cell+6) != none ||
        (b.r16(ctx,cell+10)&0x2000) || b.r(ctx,0x6a49cc))
        return MNM_VISIT_REFUSED;

    const U head = b.r16(ctx,cell+2), id = b.r16(ctx,cell+4);
    if (head != none && id != none) return MNM_VISIT_REFUSED;
    if (id == none) {
        // Validate the whole chain before a service can edit it. The bound
        // also rejects cycles without allocating a visited set.
        const U pool = b.r(ctx,effects), size = b.r(ctx,effects+4);
        if (!pool || size > 3) return MNM_VISIT_REFUSED;
        U n = 0;
        for (U slot = head; slot != none; ) {
            if (slot >= size || ++n > size) return MNM_VISIT_REFUSED;
            const U p = pool+stride*slot, type = b.r(ctx,p+0x28);
            if (b.r(ctx,p) != slot || b.r(ctx,p+0x24) != effects || b.r(ctx,p+0x22a))
                return MNM_VISIT_REFUSED;
            if (type != 0) {
                if (type != 51 && type != 66) return MNM_VISIT_REFUSED;
                if (b.r(ctx,p+(type == 51 ? 0x44 : 0x48)) >= b.r(ctx,actors+4))
                    return MNM_VISIT_REFUSED;
            }
            slot = b.r16(ctx,p+0x1a0);
        }
        for (U slot = head; slot != none; ) {
            if (!n || slot >= size) return MNM_VISIT_DISCARD;
            --n;
            const U p = pool+stride*slot;
            if (!b.r(ctx,p+4) || b.r(ctx,p+8) || b.r(ctx,p+12) || b.r(ctx,p+16))
                b.unlink(ctx,p,cell);
            else if (b.cut(ctx,p,cell)) break;
            slot = b.r16(ctx,p+0x1a0); // Reload after unlink, even on an inactive head.
        }
        return MNM_VISIT_ADVANCED;
    }

    if (id != 0 || id >= b.r(ctx,actors+4) || !b.r(ctx,actors)) return MNM_VISIT_REFUSED;
    const U a = b.r(ctx,actors)+id*0xe4b, x = b.r(ctx,a+8);
    if (x > 1 || x >= b.r(ctx,0x6c5494) || b.r(ctx,a+12) || b.r(ctx,a+16) || b.r(ctx,a+0x5ec) != 1)
        return MNM_VISIT_REFUSED;
    const U occupied = cell+12*x, flags = b.r16(ctx,occupied+10);
    const int body = occupied == cell || (b.r16(ctx,cell+10)&1);
    const U sight = a+0x24+player*4;
    if (body && (x || !b.r(ctx,sight) || b.r(ctx,a+0x174) != player ||
                 b.r(ctx,a+0xe4) || b.r(ctx,a+0x108) || b.r(ctx,a+0x778) || b.r(ctx,a+0x855) ||
                 b.r(ctx,a+0xb7b) || b.r(ctx,a+0xb7f) || b.r(ctx,a+20) || b.r(ctx,a+24) ||
                 b.r(ctx,a+28) || b.r(ctx,scene+0x89) || b.r(ctx,scene+0x8d) ||
                 !b.r(ctx,a+0xb4) || b.r(ctx,rng) >= 250 || b.r(ctx,rng+4) >= 250))
        return MNM_VISIT_REFUSED;

    if (body) {
        const U style = b.r(ctx,a+0xcf7);
        if (!style || b.r(ctx,a+0xbf3) || b.r(ctx,style+120) != ~0u ||
            b.r(ctx,style+240) != ~0u || b.r(ctx,style+360) != ~0u)
            return MNM_VISIT_REFUSED;
    }

    // Refusal above is side-effect free. Once started, a failed call requires
    // discarding the private candidate. Never retry on partially advanced state.
    if (!(flags&1)) b.w16(ctx,occupied+10,flags|1);
    if (b.local(ctx,a) && !b.r(ctx,sight)) {
        const U source = b.commander(ctx,ownerTable,player);
        b.sight(ctx,a,1,player,source);
    }
    if (b.r(ctx,scene+0x79) != cell || b.r16(ctx,cell+4) != id ||
        (b.r16(ctx,cell+10)&1) != body) return MNM_VISIT_DISCARD;
    if (!body) return MNM_VISIT_ADVANCED;

    // In the admitted stationary, view-zero case the descriptor is already
    // projected. History precedes jitter, including on a full queue.
    const U descriptor = b.r(ctx,a+0xb4);
    if (!b.rotate(ctx,a,b.r(ctx,descriptor+8),b.r(ctx,descriptor+12))) return MNM_VISIT_DISCARD;
    if (b.r(ctx,a+0x798) && b.r(ctx,a+0xa0) != 1 && b.r(ctx,a+0x7cd) != 3)
        b.particleWord(ctx,rng);
    // 4ffd30 counts the attempt even if no row fits.
    b.w(ctx,0x6e8db0,b.r(ctx,0x6e8db0)+1);
    return MNM_VISIT_ADVANCED;
}
