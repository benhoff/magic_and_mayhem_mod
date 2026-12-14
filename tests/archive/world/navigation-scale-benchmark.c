/* Optimized policy-kernel benchmark, not an original-engine scale claim. */
#ifdef MNM_RTS_FREESTANDING32
#include "rts-controls-freestanding32.h"
#else
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdio.h>
#include <time.h>
#endif
#include "../game/navigation/idle_yield.h"
static int text(const char* value){
#ifdef MNM_RTS_FREESTANDING32
    return printf(value,0);
#else
    return fputs(value,stdout);
#endif
}
static volatile unsigned checksum;
static unsigned mode;
static MnmCrowdRequest request;
static int provider(void* context,uint32_t actor,MnmCrowdCell q){
    (void)context;
    MnmCrowdCell original=request.actors[actor].original_goal;
    if(q.x==original.x&&q.y==original.y&&q.z==original.z)return 1;
    return mode<2?1:mode==2?(q.x%4==0&&q.y%4==0):0;
}
static void timestamp(unsigned* out){
#ifdef MNM_RTS_FREESTANDING32
    unsigned result;__asm__ volatile("int $0x80":"=a"(result):"a"(265),"b"(1),"c"(out):"memory");assert(!result);
#else
    struct timespec t;assert(!clock_gettime(CLOCK_MONOTONIC,&t));out[0]=(unsigned)t.tv_sec;out[1]=(unsigned)t.tv_nsec;
#endif
}
static unsigned elapsed(unsigned* start){
    unsigned end[2];timestamp(end);assert(end[0]-start[0]<=3);
    return (end[0]-start[0])*1000000000u+end[1]-start[1];
}
static void prepare(unsigned size){
    request=(MnmCrowdRequest){0};request.session=1;request.order=1;request.count=size;
    request.dimensions=(MnmCrowdCell){256,256,16};request.anchor=(MnmCrowdCell){128,128,2};
    for(unsigned i=0;i<size;++i)request.actors[i]=(MnmCrowdActor){i,1,1+(i%2),2,
        {16+(int)i,32,2},mode?(MnmCrowdCell){128,128,2}:(MnmCrowdCell){123+2*(int)(i%6),123+2*(int)(i/6),2}};
}
int main(void){
    unsigned populations[]={16,64,128,256},sizes[]={2,8,16,32},first=1;
    text("{\"schema\":1,\"rounds\":64,\"cases\":[");
    for(unsigned pi=0;pi<4;++pi)for(unsigned si=0;si<4;++si)for(mode=0;mode<4;++mode){
        unsigned population=populations[pi],size=sizes[si];if(size>population)continue;
        unsigned groups=population/size,results[5]={0},max_probes=0,yields=0;prepare(size);if(!first)text(",");first=0;
        printf("{\"population\":%u,",population);printf("\"group_size\":%u,",size);printf("\"kernel_groups\":%u,",groups);printf("\"scenario\":%u,\"batch_ns\":[",mode);
        for(unsigned round=0;round<64;++round){
            unsigned start[2];timestamp(start);
            for(unsigned g=0;g<groups;++g){
                MnmCrowdPlan plan;request.order=1+round*groups+g;unsigned result=mnm_crowd_plan(&request,provider,0,&plan);++results[result];if(plan.probes>max_probes)max_probes=plan.probes;checksum+=result+plan.probes;
                MnmIdleYieldRequest y={0};y.session=1;y.order=request.order;y.tick=100;y.eligible=1;y.intent=1;y.dimensions=request.dimensions;
                y.mover=(MnmCrowdActor){0,1,1,2,{100,100,2},{128,128,2}};
                y.blocker=(MnmCrowdActor){255,1,2,2,{101,100,2},{101,100,2}};
                y.next=(MnmCrowdCell){101,100,2};y.mover_fine=y.mover.position;y.blocker_fine=y.blocker.position;
                y.forbidden_count=size;for(unsigned i=0;i<size;++i)y.forbidden[i]=request.actors[i];
                MnmIdleYieldState state={0};MnmIdleYieldPlan yp;
                mnm_idle_yield_plan(&state,&y,provider,0,&yp);y.tick=110;
                mnm_idle_yield_plan(&state,&y,provider,0,&yp);checksum+=yp.probes+yp.ready;yields+=yp.ready;
            }
            unsigned ns=elapsed(start);if(round)text(",");printf("%u",ns);
        }
        printf("],\"max_probes\":%u,",max_probes);printf("\"yield_proposals\":%u,\"plan_results\":[",yields);
        for(unsigned k=0;k<5;++k){if(k)text(",");printf("%u",results[k]);}text("]}");
    }
    printf("],\"checksum\":%u}\n",checksum);return 0;
}
