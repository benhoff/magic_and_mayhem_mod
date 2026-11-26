#ifdef MNM_RTS_FREESTANDING32
#include "rts-controls-freestanding32.h"
#else
#include <assert.h>
#include <stdio.h>
#endif
#include "../game/navigation/idle_yield.h"
static unsigned checks,calls,mode;
#define CHECK(x) do{assert(x);++checks;}while(0)
static int admit(void* context,uint32_t actor,MnmCrowdCell q){
    (void)context;CHECK(actor==0);++calls;
    if(mode==1)return 0;if(mode==2)return -1;
    if(mode==3)return q.y==8;
    return 1;
}
static MnmIdleYieldRequest fixture(void){
    MnmIdleYieldRequest r={0};r.session=r.order=r.eligible=1;r.tick=100;r.dimensions=(MnmCrowdCell){16,16,8};
    r.mover=(MnmCrowdActor){1,1,1,2,{4,6,2},{12,6,2}};
    r.blocker=(MnmCrowdActor){2,1,1,2,{5,6,2},{5,6,2}};
    r.next=r.blocker.position;return r;
}
static MnmIdleYieldPlan run(MnmIdleYieldState* s,MnmIdleYieldRequest* r){
    MnmIdleYieldPlan p;mnm_idle_yield_plan(s,r,admit,0,&p);CHECK(p.probes<=24);return p;
}
static MnmIdleYieldPlan settle(MnmIdleYieldState* s,MnmIdleYieldRequest* r){
    CHECK(!run(s,r).ready);r->tick+=5;CHECK(!run(s,r).ready);r->tick+=5;return run(s,r);
}
static void held_approach_tests(void){
    for(unsigned fault=0;fault<7;++fault){
        MnmIdleYieldState state={0};
        MnmIdleYieldRequest r=fixture();
        r.approach_count=4;r.blocked_step=2;
        r.approach[0]=(MnmCrowdCell){5,6,3};
        r.approach[1]=(MnmCrowdCell){6,6,2};
        r.approach[2]=r.next=r.blocker.position=(MnmCrowdCell){7,6,2};
        r.approach[3]=(MnmCrowdCell){8,6,3};
        if(fault==1)r.approach_count++;
        if(fault==2)r.approach[1].x=9;
        if(fault==3)r.approach[0].z=5;
        if(fault==4)r.blocked_step=4;
        if(fault==5)r.approach[3].z=2147483647;
        if(fault==6)r.blocker.position.y=9;
        calls=0;
        MnmIdleYieldPlan plan=run(&state,&r);
        if(fault){CHECK(!plan.ready&&calls==0);continue;}
        CHECK(plan.ready&&calls==1&&plan.goal.y==5&&plan.goal.z==2);
        for(unsigned i=0;i<r.approach_count;++i)
            CHECK(!mnm_crowd_overlap(plan.goal,1,2,r.approach[i],1,2,r.dimensions));
        r.tick+=100;
        CHECK(!run(&state,&r).ready&&calls==1);
    }
    calls=0;
}

int main(void){
    held_approach_tests();
    MnmIdleYieldState s={0};MnmIdleYieldRequest r=fixture();MnmIdleYieldPlan p=settle(&s,&r);
    CHECK(p.ready&&calls==1&&p.goal.x==5&&p.goal.y==5&&s.attempts==1);
    r.tick+=100;CHECK(!run(&s,&r).ready&&calls==1); /* Same peer never moved twice per order. */
    r.order++;CHECK(settle(&s,&r).ready);
    for(unsigned reason=0;reason<8;++reason){
        s=(MnmIdleYieldState){0};r=fixture();calls=0;
        CHECK(!run(&s,&r).ready);r.tick+=5;CHECK(!run(&s,&r).ready);r.tick+=5;
        switch(reason){case 0:r.eligible=0;break;case 1:r.blocker.generation++;break;
        case 2:r.intent++;break;case 3:r.blocker_fine.x++;break;case 4:r.mover_fine.y++;break;
        case 5:r.mover.generation++;break;case 6:r.tick-=6;break;case 7:r.blocker.slot=256;break;}
        CHECK(!run(&s,&r).ready&&calls==0);
    }
    s=(MnmIdleYieldState){0};r=fixture();calls=0;mode=1;p=settle(&s,&r);
    CHECK(!p.ready&&p.probes<=24&&p.probes>0&&s.attempts==1);
    r.tick+=39;CHECK(!run(&s,&r).ready);r.tick++;CHECK(!run(&s,&r).ready);
    r.tick+=10;CHECK(!run(&s,&r).ready&&s.attempts==2);
    r.tick+=1000;calls=0;CHECK(!run(&s,&r).ready&&calls==0);
    s=(MnmIdleYieldState){0};r=fixture();calls=0;mode=2;p=settle(&s,&r);CHECK(!p.ready&&calls==1);
    s=(MnmIdleYieldState){0};r=fixture();mode=3;r.mover.width=r.blocker.width=2;
    p=settle(&s,&r);CHECK(p.ready&&p.goal.y==8); /* Second ring clears width-two footprint. */
    mode=0;
    for(unsigned size=4;size<=16;++size)for(unsigned x=0;x<size;++x)for(unsigned y=0;y<size;++y){
        s=(MnmIdleYieldState){0};r=fixture();r.dimensions.x=r.dimensions.y=(int)size;
        r.mover.position=(MnmCrowdCell){(int)x,(int)y,2};
        r.blocker.position=(MnmCrowdCell){(int)((x+1)%size),(int)y,2};r.next=r.blocker.position;
        r.mover.original_goal=(MnmCrowdCell){(int)((x+2)%size),(int)y,2};
        p=settle(&s,&r);CHECK(p.ready&&p.goal.x>=0&&p.goal.x<(int)size&&p.goal.y>=0&&p.goal.y<(int)size);
        CHECK(!mnm_crowd_overlap(p.goal,1,2,r.next,1,2,r.dimensions));
    }
    printf("{\"success\":true,\"checks\":%u}\n",checks);return 0;
}
