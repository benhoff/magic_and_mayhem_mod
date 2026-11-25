#include "idle_yield.h"
static int equal(MnmCrowdCell a,MnmCrowdCell b){return a.x==b.x&&a.y==b.y&&a.z==b.z;}
static int valid(MnmCrowdActor a,MnmCrowdCell d){
    return a.slot<256&&a.generation&&a.width>=1&&a.width<=2&&a.height>=1&&a.height<=5&&
        a.position.x>=0&&a.position.x<d.x&&a.position.y>=0&&a.position.y<d.y&&
        a.position.z>=0&&a.position.z+(int)a.height<=d.z;
}
static int overlap(MnmCrowdCell p,MnmCrowdActor a,MnmCrowdActor b,MnmCrowdCell d){
    return mnm_crowd_overlap(p,a.width,a.height,b.position,b.width,b.height,d);
}
void mnm_idle_yield_plan(MnmIdleYieldState* s,const MnmIdleYieldRequest* r,
                          MnmCrowdAdmit admit,void* context,MnmIdleYieldPlan* p){
    *p=(MnmIdleYieldPlan){0};
    MnmCrowdCell d=r->dimensions;
    if(!r->session||!r->order||d.x<4||d.x>256||d.y<4||d.y>256||d.z<2||d.z>32||
       !valid(r->mover,d)||!valid(r->blocker,d)||r->mover.slot==r->blocker.slot||
       r->forbidden_count>MNM_CROWD_MAX_ACTORS||!admit){s->watching=0;return;}
    if(s->session!=r->session||s->order!=r->order||r->tick<s->tick){
        volatile unsigned char* bytes=(volatile unsigned char*)s;
        for(uint32_t i=0;i<sizeof(*s);++i)bytes[i]=0;
        s->session=r->session;s->order=r->order;
    }
    uint32_t previous=s->tick;s->tick=r->tick;
    if(!r->eligible||s->attempts==MNM_YIELD_MAX_ATTEMPTS||r->tick<s->cooldown||
       (s->used[r->blocker.slot/32]&(1u<<(r->blocker.slot%32)))){s->watching=0;return;}
    for(uint32_t i=0;i<r->forbidden_count;++i)if(!valid(r->forbidden[i],d)){s->watching=0;return;}
    MnmCrowdActor next=r->mover;next.position=r->next;
    MnmCrowdActor goal=r->mover;goal.position=r->mover.original_goal;
    if(!valid(next,d)||!valid(goal,d)||!overlap(r->next,r->mover,r->blocker,d)||
       r->next.z!=r->mover.position.z){s->watching=0;return;}
    int dx=r->next.x-r->mover.position.x,dy=r->next.y-r->mover.position.y;
    if(dx>d.x/2)dx-=d.x;if(dx< -d.x/2)dx+=d.x;
    if(dy>d.y/2)dy-=d.y;if(dy< -d.y/2)dy+=d.y;
    if(dx< -1||dx>1||dy< -1||dy>1||(!dx&&!dy)){s->watching=0;return;}
    if(!s->watching||s->mover!=r->mover.slot||s->mover_generation!=r->mover.generation||
       s->blocker!=r->blocker.slot||s->blocker_generation!=r->blocker.generation||
       s->intent!=r->intent||!equal(s->mover_fine,r->mover_fine)||
       !equal(s->blocker_fine,r->blocker_fine)||!equal(s->next,r->next)||
       !equal(s->goal,r->mover.original_goal)||!equal(s->dimensions,d)){
        s->watching=1;s->since=r->tick;s->mover=r->mover.slot;s->mover_generation=r->mover.generation;
        s->blocker=r->blocker.slot;s->blocker_generation=r->blocker.generation;s->intent=r->intent;
        s->mover_fine=r->mover_fine;s->blocker_fine=r->blocker_fine;
        s->next=r->next;s->goal=r->mover.original_goal;s->dimensions=d;return;
    }
    if(r->tick==previous||r->tick-s->since<10)return;
    MnmCrowdCell tried[MNM_YIELD_MAX_PROBES];uint32_t count=0;
    /* Two-cell square, preferring steps perpendicular to the observed route.
     * Width-two actors can clear an adjacent footprint in the second ring. */
    for(int radius=1;radius<=2;++radius)for(int perpendicular=1;perpendicular>=0;--perpendicular)
    for(int y=-radius;y<=radius;++y)for(int x=-radius;x<=radius;++x){
        if((x!=radius&&x!=-radius&&y!=radius&&y!=-radius)||
           ((dx*x+dy*y==0)?1:0)!=perpendicular)continue;
        MnmCrowdCell q={(r->blocker.position.x+x+d.x)%d.x,
                        (r->blocker.position.y+y+d.y)%d.y,r->blocker.position.z};
        uint32_t i=0;while(i<count&&!equal(tried[i],q))++i;
        if(i<count||equal(q,r->blocker.position))continue;
        tried[count++]=q;
        if(overlap(q,r->blocker,r->mover,d)||overlap(q,r->blocker,next,d)||overlap(q,r->blocker,goal,d))continue;
        for(i=0;i<r->forbidden_count;++i)if(overlap(q,r->blocker,r->forbidden[i],d))break;
        if(i<r->forbidden_count)continue;
        ++p->probes;int ok=admit(context,0,q);if(ok<0)goto exhausted;if(!ok)continue;
        p->ready=1;p->goal=q;s->attempts++;s->cooldown=r->tick>UINT32_MAX-40?UINT32_MAX:r->tick+40;
        s->used[r->blocker.slot/32]|=1u<<(r->blocker.slot%32);s->watching=0;return;
    }
exhausted:
    /* Bounded failures are attempts too; no retry loop every world update. */
    s->attempts++;s->cooldown=r->tick>UINT32_MAX-40?UINT32_MAX:r->tick+40;s->watching=0;
}
