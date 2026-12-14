#include "../runtime/combat-observe/route_application.h"

#include <assert.h>
#include <stdio.h>

int main(void) {
    enum { attacker=11, peer=9, enemy=2 };
    const unsigned stock[3]={77,28,6}, spread[3]={80,28,6}, unrelated[3]={78,28,6};
    const unsigned goal[3]={77,24,6};
    unsigned call[5]={79,23,6,1,1};
    MnmLiveIdentity identity={0};
    unsigned resets[256]={0};
    mnm_live_sync(&identity,1,0x700000,10,resets);
    mnm_live_commit(&identity,attacker,1,enemy,0);
    mnm_live_commit(&identity,peer,1,enemy,0);
    MnmCombatRouteObservation world={123,1,{100,100,25},
        {81,35,6,2592,1120,97},{79,23,6,2528,736,97}};
    MnmCombatRouteApplication route={0};
    const unsigned ticket=mnm_combat_route_observe(&route,&identity,attacker,&world);
    assert(ticket && mnm_combat_route_offer(&route,ticket,call,goal));

    mnm_live_submit(&identity,attacker,2,0,stock);
    const unsigned pending=identity.actors[attacker].pending;
    const unsigned submitted=identity.submitted;
    assert(pending && !mnm_live_attack(&identity,attacker));
    assert(!mnm_live_rewrite_move(&identity,peer,stock,spread));
    assert(!mnm_live_rewrite_move(&identity,attacker,unrelated,spread));
    assert(mnm_live_rewrite_move(&identity,attacker,stock,spread));
    assert(identity.actors[attacker].pending==pending && identity.submitted==submitted);
    assert(identity.actors[attacker].order==1 && identity.actors[attacker].kind==1);
    assert(mnm_live_attack(&identity,peer));
    assert(!mnm_combat_route_apply(&route,&identity,attacker,&world,call));
    assert(call[0]==79 && call[1]==23 && call[2]==6 && call[3]==1 && call[4]==1);

    mnm_live_commit(&identity,attacker,2,0,spread);
    assert(!identity.actors[attacker].pending && identity.actors[attacker].kind==2);
    assert(!mnm_live_attack(&identity,attacker) && mnm_live_attack(&identity,peer));
    assert(!mnm_live_rewrite_move(&identity,attacker,stock,spread));

    mnm_live_submit(&identity,attacker,2,0,stock);
    mnm_live_submit(&identity,attacker,1,enemy,0);
    assert(!mnm_live_rewrite_move(&identity,attacker,stock,spread));
    mnm_live_commit(&identity,attacker,1,enemy,0);
    assert(mnm_live_attack(&identity,attacker));
    const unsigned fresh=mnm_combat_route_observe(&route,&identity,attacker,&world);
    assert(fresh>ticket && mnm_combat_route_offer(&route,fresh,call,goal));
    assert(mnm_combat_route_apply(&route,&identity,attacker,&world,call));
    assert(call[0]==77 && call[1]==24 && call[2]==6 && call[3]==1 && call[4]==1);

    mnm_live_submit(&identity,attacker,2,0,stock);
    mnm_live_birth(&identity,attacker);
    assert(!mnm_live_rewrite_move(&identity,attacker,stock,spread));
    puts("Combat-to-Move handoff controls passed");
    return 0;
}
