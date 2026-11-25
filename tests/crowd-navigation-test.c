#ifdef MNM_RTS_FREESTANDING32
#include "rts-controls-freestanding32.h"
#else
#include <assert.h>
#include <stdio.h>
#include <string.h>
#endif
#include "../game/navigation/crowd_navigation.h"
static unsigned checks,calls,mode;
#define CHECK(v) do {assert(v);++checks;} while(0)
static int same_cell(MnmCrowdCell a,MnmCrowdCell b) {return a.x==b.x&&a.y==b.y&&a.z==b.z;}
static MnmCrowdRequest request(unsigned count,unsigned width) {
    MnmCrowdRequest r={0};r.session=1;r.order=1;r.count=count;
    r.dimensions=(MnmCrowdCell){32,32,8};r.anchor=(MnmCrowdCell){16,16,2};
    for(unsigned i=0;i<count;++i)r.actors[i]=(MnmCrowdActor){i,1,width,2,{(int)i,4,2},r.anchor};
    return r;
}
static int admissible(void* context,uint32_t actor,MnmCrowdCell q) {
    const MnmCrowdRequest* r=context;++calls;CHECK(actor<r->count);
    CHECK(q.x>=0&&q.x<r->dimensions.x&&q.y>=0&&q.y<r->dimensions.y&&q.z==r->actors[actor].original_goal.z);
    if(mode==1)return q.y==r->anchor.y; /* One-cell corridor, including a wall opening. */
    if(mode==2)return same_cell(q,r->actors[actor].original_goal); /* No spare legal space. */
    if(mode==3)return -1; /* World/identity provider invalidated during inspection. */
    if(mode==4)return q.x>=r->anchor.x; /* No destination across a separating wall. */
    if(mode==5)return same_cell(q,r->actors[actor].original_goal)||calls%100==0;
    return 1;
}
static void verify(const MnmCrowdRequest* r,const MnmCrowdPlan* p) {
    CHECK(p->probes<=MNM_CROWD_MAX_PROBES);
    for(unsigned i=0;i<r->count;++i)for(unsigned j=0;j<i;++j)
        CHECK(!mnm_crowd_overlap(p->goals[i],r->actors[i].width,r->actors[i].height,
            p->goals[j],r->actors[j].width,r->actors[j].height,r->dimensions));
}
int main(void) {
    MnmCrowdPlan p,again;MnmCrowdRequest r=request(8,1),before=r;
    CHECK(mnm_crowd_plan(&r,admissible,&r,&p)==MNM_CROWD_SPREAD);verify(&r,&p);
    CHECK(p.changed==7&&memcmp(&r,&before,sizeof(r))==0);
    CHECK(mnm_crowd_plan(&r,admissible,&r,&again)==MNM_CROWD_SPREAD);
    CHECK(memcmp(&p,&again,sizeof(p))==0); /* Stable inputs do not reshuffle goals. */
    for(unsigned i=0;i<r.count;++i)r.actors[i].original_goal=p.goals[i];
    calls=0;CHECK(mnm_crowd_plan(&r,admissible,&r,&p)==MNM_CROWD_UNCHANGED);
    CHECK(calls==0&&p.changed==0);
    for(unsigned count=2;count<=32;++count)for(unsigned width=1;width<=2;++width) {
        r=request(count,width);CHECK(mnm_crowd_plan(&r,admissible,&r,&p)==MNM_CROWD_SPREAD);verify(&r,&p);
    }
    r=request(6,1);r.actors[1].width=2;r.actors[3].width=2;
    CHECK(mnm_crowd_plan(&r,admissible,&r,&p)==MNM_CROWD_SPREAD);verify(&r,&p);
    CHECK(same_cell(p.goals[1],r.actors[1].original_goal)); /* Large footprint keeps priority. */
    mode=1;r=request(8,1);
    CHECK(mnm_crowd_plan(&r,admissible,&r,&p)==MNM_CROWD_SPREAD);verify(&r,&p);
    for(unsigned i=0;i<r.count;++i)CHECK(p.goals[i].y==r.anchor.y);
    mode=2;CHECK(mnm_crowd_plan(&r,admissible,&r,&p)==MNM_CROWD_NO_SPACE);
    CHECK(!p.changed);for(unsigned i=0;i<r.count;++i)CHECK(same_cell(p.goals[i],r.actors[i].original_goal));
    mode=3;CHECK(mnm_crowd_plan(&r,admissible,&r,&p)==MNM_CROWD_NO_SPACE&&!p.changed);
    mode=4;CHECK(mnm_crowd_plan(&r,admissible,&r,&p)==MNM_CROWD_SPREAD);verify(&r,&p);
    for(unsigned i=0;i<r.count;++i)CHECK(p.goals[i].x>=r.anchor.x);
    mode=5;calls=0;r=request(16,1);
    CHECK(mnm_crowd_plan(&r,admissible,&r,&p)==MNM_CROWD_PROBE_LIMIT);
    CHECK(p.probes==MNM_CROWD_MAX_PROBES&&p.changed==0);
    mode=0;
    /* Live slope regression: the original callback admitted Z5 and Z6 goals
     * in one ground move. Keep each layer when separating overlapping bodies. */
    r=request(4,2);r.actors[1].original_goal.z=3;r.actors[3].original_goal.z=3;
    CHECK(mnm_crowd_plan(&r,admissible,&r,&p)==MNM_CROWD_SPREAD);verify(&r,&p);
    for(unsigned i=0;i<r.count;++i)CHECK(p.goals[i].z==r.actors[i].original_goal.z);
    /* Distinct vertical footprints need no rewrites or geometry calls. */
    r=request(2,1);r.actors[1].original_goal.z=5;calls=0;
    CHECK(mnm_crowd_plan(&r,admissible,&r,&p)==MNM_CROWD_UNCHANGED&&calls==0&&!p.changed);
    CHECK(same_cell(p.goals[1],r.actors[1].original_goal));
    /* A provider cannot certify a spare cell at another actor's height. */
    r=request(4,2);r.actors[1].original_goal.z=3;mode=2;
    CHECK(mnm_crowd_plan(&r,admissible,&r,&p)==MNM_CROWD_NO_SPACE&&!p.changed);
    for(unsigned i=0;i<r.count;++i)CHECK(same_cell(p.goals[i],r.actors[i].original_goal));
    mode=0;
    for(unsigned x=0;x<4;++x)for(unsigned y=0;y<4;++y) {
        r=request(4,2);r.anchor=(MnmCrowdCell){x?31:0,y?31:0,2};
        for(unsigned i=0;i<r.count;++i)r.actors[i].original_goal=r.anchor;
        CHECK(mnm_crowd_plan(&r,admissible,&r,&p)==MNM_CROWD_SPREAD);verify(&r,&p);
    }
    /* A four-by-four torus fits only four 2x2 footprints. Refuse atomically. */
    r=request(5,2);r.dimensions=(MnmCrowdCell){4,4,8};r.anchor=(MnmCrowdCell){0,0,2};
    for(unsigned i=0;i<r.count;++i){r.actors[i].position=(MnmCrowdCell){0,0,2};r.actors[i].original_goal=r.anchor;}
    CHECK(mnm_crowd_plan(&r,admissible,&r,&p)==MNM_CROWD_NO_SPACE&&!p.changed);
    r=request(4,1);r.actors[1].slot=r.actors[0].slot;CHECK(mnm_crowd_plan(&r,admissible,&r,&p)==MNM_CROWD_INVALID);
    r=request(4,1);r.dimensions.x=0;CHECK(mnm_crowd_plan(&r,admissible,&r,&p)==MNM_CROWD_INVALID);
    r=request(4,1);r.actors[0].generation=0;CHECK(mnm_crowd_plan(&r,admissible,&r,&p)==MNM_CROWD_INVALID);
    r=request(4,1);r.actors[0].height=0;CHECK(mnm_crowd_plan(&r,admissible,&r,&p)==MNM_CROWD_INVALID);
    r=request(4,1);r.actors[0].original_goal.z=7;CHECK(mnm_crowd_plan(&r,admissible,&r,&p)==MNM_CROWD_INVALID);
    CHECK(mnm_crowd_plan(0,admissible,0,&p)==MNM_CROWD_INVALID);
    CHECK(mnm_crowd_plan(&r,admissible,0,0)==MNM_CROWD_INVALID);
    MnmCrowdProgress t;MnmCrowdCell fine={0,0,0},goal={10,10,2},elsewhere={1,1,2};
    mnm_crowd_track(&t,3,5,7,10,fine,goal);
    CHECK(mnm_crowd_observe(&t,3,5,11,fine,elsewhere,elsewhere)==MNM_CROWD_PENDING);
    CHECK(mnm_crowd_observe(&t,3,5,12,fine,elsewhere,goal)==MNM_CROWD_QUIET);
    fine.x=1;CHECK(mnm_crowd_observe(&t,3,5,20,fine,elsewhere,goal)==MNM_CROWD_MOVED);
    CHECK(t.last_progress_tick==20);
    CHECK(mnm_crowd_observe(&t,3,5,21,fine,elsewhere,elsewhere)==MNM_CROWD_REPLACED);
    CHECK(mnm_crowd_observe(&t,3,6,22,fine,elsewhere,goal)==MNM_CROWD_IDENTITY_CHANGED);
    CHECK(mnm_crowd_observe(&t,4,5,22,fine,elsewhere,goal)==MNM_CROWD_IDENTITY_CHANGED);
    CHECK(mnm_crowd_observe(&t,3,5,19,fine,elsewhere,goal)==MNM_CROWD_IDENTITY_CHANGED);
    CHECK(mnm_crowd_observe(&t,3,5,22,fine,goal,goal)==MNM_CROWD_ARRIVED);
    printf("{\"success\":true,\"checks\":%u,\"scope\":\"owned crowd policy and sampled progress\"}\n",checks);
    return 0;
}
