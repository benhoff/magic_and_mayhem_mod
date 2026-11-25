#include "crowd_navigation.h"

static int equal(MnmCrowdCell a, MnmCrowdCell b) {
    return a.x == b.x && a.y == b.y && a.z == b.z;
}
static int wrap(int x, int dimension) {
    x %= dimension;
    return x < 0 ? x + dimension : x;
}
static int delta(int a, int b, int dimension) {
    int d = a - b;
    if (d > dimension / 2) d -= dimension;
    if (d < -dimension / 2) d += dimension;
    return d;
}
static int canonical(MnmCrowdCell p, MnmCrowdCell d) {
    return p.x >= 0 && p.x < d.x && p.y >= 0 && p.y < d.y &&
           p.z >= 0 && p.z < d.z;
}
static int nearby(MnmCrowdCell a, MnmCrowdCell b, MnmCrowdCell d) {
    int x = delta(a.x, b.x, d.x), y = delta(a.y, b.y, d.y);
    return x >= -MNM_CROWD_RADIUS && x <= MNM_CROWD_RADIUS &&
           y >= -MNM_CROWD_RADIUS && y <= MNM_CROWD_RADIUS;
}
int mnm_crowd_overlap(MnmCrowdCell a, uint32_t aw, uint32_t ah,
                      MnmCrowdCell b, uint32_t bw, uint32_t bh, MnmCrowdCell d) {
    if (d.x < 4 || d.y < 4 || d.z < 1 || aw < 1 || aw > 2 || bw < 1 || bw > 2 ||
        ah < 1 || ah > 5 || bh < 1 || bh > 5 || !canonical(a,d) || !canonical(b,d))
        return 1;
    if (a.z + (int)ah <= b.z || b.z + (int)bh <= a.z) return 0;
    int x = delta(a.x,b.x,d.x), y = delta(a.y,b.y,d.y);
    return x < (int)bw && x > -(int)aw && y < (int)bw && y > -(int)aw;
}
static int conflict(const MnmCrowdRequest* r, const MnmCrowdPlan* p,
                    const uint8_t* assigned, uint32_t actor, MnmCrowdCell q) {
    for (uint32_t j=0; j<r->count; ++j)
        if (assigned[j] && mnm_crowd_overlap(q,r->actors[actor].width,r->actors[actor].height,
                p->goals[j],r->actors[j].width,r->actors[j].height,r->dimensions)) return 1;
    return 0;
}
static uint32_t refuse(const MnmCrowdRequest* r, MnmCrowdPlan* p, uint32_t result) {
    for (uint32_t i=0; i<r->count; ++i) p->goals[i]=r->actors[i].original_goal;
    p->changed=0;
    return p->result=result;
}
uint32_t mnm_crowd_plan(const MnmCrowdRequest* r, MnmCrowdAdmit admit, void* user,
                       MnmCrowdPlan* p) {
    if (!p) return MNM_CROWD_INVALID;
    for (uint32_t i=0; i<sizeof(*p); ++i) ((volatile unsigned char*)p)[i]=0;
    if (!r || !admit || !r->session || !r->order || r->count<2 || r->count>MNM_CROWD_MAX_ACTORS ||
        r->dimensions.x<4 || r->dimensions.x>256 || r->dimensions.y<4 || r->dimensions.y>256 ||
        r->dimensions.z<2 || r->dimensions.z>32 || !canonical(r->anchor,r->dimensions)) return p->result;
    for (uint32_t i=0; i<r->count; ++i) {
        const MnmCrowdActor* a=r->actors+i;
        if (!a->generation || a->width<1 || a->width>2 || a->height<1 || a->height>5 ||
            !canonical(a->position,r->dimensions) || !canonical(a->original_goal,r->dimensions) ||
            !nearby(a->original_goal,r->anchor,r->dimensions) ||
            a->original_goal.z+(int)a->height>r->dimensions.z) return p->result;
        for (uint32_t j=0; j<i; ++j) if (r->actors[j].slot==a->slot) return p->result;
        p->goals[i]=a->original_goal;
    }
    /* Reserve original goals first, prioritizing larger footprints. Only
     * overlapping members move; a valid pre-existing formation stays intact. */
    uint8_t assigned[MNM_CROWD_MAX_ACTORS]={0};
    for (uint32_t width=2; width; --width)
        for (uint32_t i=0; i<r->count; ++i) if (r->actors[i].width==width) {
            if (conflict(r,p,assigned,i,p->goals[i])) continue;
            assigned[i]=1;
        }
    uint32_t pending=0;
    for (uint32_t i=0; i<r->count; ++i) pending+=!assigned[i];
    if (!pending) return p->result=MNM_CROWD_UNCHANGED;
    /* Certify every retained goal before publishing any modified batch. */
    for (uint32_t i=0; i<r->count; ++i) {
        ++p->probes;
        if (admit(user,i,r->actors[i].original_goal)<=0) return refuse(r,p,MNM_CROWD_NO_SPACE);
    }
    for (uint32_t width=2; width; --width)
        for (uint32_t i=0; i<r->count; ++i) if (!assigned[i] && r->actors[i].width==width) {
            int found=0;
            /* Ring bounds keep travel close to the user's original destination.
             * Prefer the approach side within each ring to reduce crossings. */
            for (int radius=1; radius<=MNM_CROWD_RADIUS && !found; ++radius) {
                MnmCrowdCell candidates[48];
                int scores[48];
                uint32_t count=0;
                for (int y=-radius; y<=radius; ++y) for (int x=-radius; x<=radius; ++x) {
                    if (x!=-radius && x!=radius && y!=-radius && y!=radius) continue;
                    MnmCrowdCell q={wrap(r->anchor.x+x,r->dimensions.x),
                        wrap(r->anchor.y+y,r->dimensions.y),r->actors[i].original_goal.z};
                    if (conflict(r,p,assigned,i,q)) continue;
                    int dx=delta(q.x,r->actors[i].position.x,r->dimensions.x);
                    int dy=delta(q.y,r->actors[i].position.y,r->dimensions.y);
                    int score=dx*dx+dy*dy;
                    uint32_t at=count++;
                    while (at && scores[at-1]>score) {
                        scores[at]=scores[at-1];candidates[at]=candidates[at-1];--at;
                    }
                    scores[at]=score;candidates[at]=q;
                }
                for (uint32_t n=0; n<count; ++n) {
                    if (p->probes==MNM_CROWD_MAX_PROBES) return refuse(r,p,MNM_CROWD_PROBE_LIMIT);
                    ++p->probes;
                    int answer=admit(user,i,candidates[n]);
                    if (answer<0) return refuse(r,p,MNM_CROWD_NO_SPACE);
                    if (answer) {p->goals[i]=candidates[n];assigned[i]=1;++p->changed;found=1;break;}
                }
            }
            if (!found) return refuse(r,p,MNM_CROWD_NO_SPACE);
        }
    return p->result=MNM_CROWD_SPREAD;
}
void mnm_crowd_track(MnmCrowdProgress* p, uint32_t session, uint32_t generation,
                     uint32_t order, uint32_t tick, MnmCrowdCell position, MnmCrowdCell assigned) {
    if (p) *p=(MnmCrowdProgress){session,generation,order,tick,tick,0,position,assigned};
}
uint32_t mnm_crowd_observe(MnmCrowdProgress* p, uint32_t session, uint32_t generation,
                          uint32_t tick, MnmCrowdCell fine, MnmCrowdCell cell, MnmCrowdCell goal) {
    if (!p || !p->order || p->session!=session || p->generation!=generation || tick<p->tick)
        return MNM_CROWD_IDENTITY_CHANGED;
    p->tick=tick;
    if (!equal(goal,p->assigned)) return p->delivered?MNM_CROWD_REPLACED:MNM_CROWD_PENDING;
    p->delivered=1;
    if (!equal(fine,p->position)) {
        p->position=fine;p->last_progress_tick=tick;
        return equal(cell,p->assigned)?MNM_CROWD_ARRIVED:MNM_CROWD_MOVED;
    }
    return equal(cell,p->assigned)?MNM_CROWD_ARRIVED:MNM_CROWD_QUIET;
}
