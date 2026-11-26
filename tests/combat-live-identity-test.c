#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../runtime/combat-observe/live_identity.h"
static unsigned checks;
#define CHECK(v) do {++checks;assert(v);} while(0)
int main(void){
    MnmLiveIdentity s={0};unsigned resets[256]={0},xyz[3]={4,8,1};
    CHECK(mnm_live_sync(&s,1,0x700000,10,resets)==1);
    CHECK(s.epoch==1&&s.actors[5].generation==1);
    mnm_live_commit(&s,5,1,2,0);CHECK(mnm_live_attack(&s,5));
    unsigned order=s.actors[5].order;
    mnm_live_submit(&s,5,2,0,xyz);CHECK(!mnm_live_attack(&s,5)&&s.actors[5].order==order);
    mnm_live_commit(&s,5,1,2,0);CHECK(!mnm_live_attack(&s,5)); /* old/autonomous attack cannot acknowledge a pending move */
    mnm_live_commit(&s,5,2,0,xyz);CHECK(!s.actors[5].pending&&!mnm_live_attack(&s,5));
    mnm_live_submit(&s,5,1,2,0);mnm_live_commit(&s,5,1,2,0);CHECK(mnm_live_attack(&s,5));
    order=s.actors[5].order;mnm_live_commit(&s,5,1,2,0);CHECK(s.actors[5].order>order&&mnm_live_attack(&s,5));
    mnm_live_birth(&s,2);CHECK(!mnm_live_attack(&s,5)&&s.actors[2].generation==2);
    mnm_live_commit(&s,5,1,2,0);CHECK(mnm_live_attack(&s,5));
    mnm_live_death(&s,2);CHECK(!mnm_live_attack(&s,5)&&s.actors[2].generation==2);
    mnm_live_commit(&s,5,1,2,0);mnm_live_death(&s,5);CHECK(!mnm_live_attack(&s,5));
    mnm_live_commit(&s,5,1,2,0);resets[2]++;mnm_live_sync(&s,1,0x700000,11,resets);CHECK(!mnm_live_attack(&s,5));
    mnm_live_commit(&s,5,1,2,0);resets[5]++;mnm_live_sync(&s,1,0x700000,12,resets);CHECK(!mnm_live_attack(&s,5));
    mnm_live_commit(&s,5,1,2,0);mnm_live_sync(&s,2,0x700000,13,resets);CHECK(s.epoch==2&&!mnm_live_attack(&s,5));
    mnm_live_commit(&s,5,1,2,0);mnm_live_sync(&s,2,0x710000,14,resets);CHECK(s.epoch==3&&!mnm_live_attack(&s,5));
    mnm_live_commit(&s,5,1,2,0);mnm_live_sync(&s,2,0x710000,1,resets);CHECK(s.epoch==4&&!mnm_live_attack(&s,5));
    for(unsigned i=0;i<256;++i)mnm_live_commit(&s,i,1,(i+1)%256,0);
    mnm_live_submit(&s,256,0,0,0);for(unsigned i=0;i<256;++i)CHECK(!mnm_live_attack(&s,i));
    mnm_live_commit(&s,5,1,2,0);CHECK(!mnm_live_attack(&s,5)); /* unknown pending request remains unacknowledged */
    mnm_live_submit(&s,5,1,2,0);mnm_live_commit(&s,5,1,2,0);CHECK(mnm_live_attack(&s,5));
    for(unsigned which=0;which<4;++which){MnmLiveIdentity t=s;
        if(which==0){t.serial=0xffffffffu;mnm_live_commit(&t,5,1,2,0);}
        if(which==1){t.submitted=0xffffffffu;mnm_live_submit(&t,5,1,2,0);}
        if(which==2){t.epoch=0xffffffffu;mnm_live_sync(&t,3,0x710000,2,resets);}
        if(which==3){t.actors[2].generation=0xffffffffu;mnm_live_birth(&t,2);}
        CHECK(t.failed&&!mnm_live_attack(&t,5));
    }
    MnmLiveIdentity t=s;mnm_live_commit(&t,256,1,2,0);CHECK(t.failed);
    t=s;mnm_live_birth(&t,256);CHECK(t.failed);
    t=s;mnm_live_death(&t,256);CHECK(t.failed);
    t=s;mnm_live_sync(&t,0,0x710000,2,resets);CHECK(t.failed);
    printf("identity checks: %u\n",checks);return 0;
}
