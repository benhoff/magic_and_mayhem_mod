#include "../reconstruction/creature-ai/execution.hpp"
#include <iostream>
#include <stdexcept>
#include <string>
namespace c=mnm::reconstruction::combat;
// Observed outcome drives the recovered continuation suffix. Geometry/proposal
// and reset internals remain supplied services; this is not their equivalence test.
int main(int argc,char** argv){
    try{
        if(argc!=8)throw std::invalid_argument("result phase cooldown goalX goalY goalZ marker required");
        int v[7];for(int i=0;i<7;++i){std::size_t used=0;v[i]=std::stoi(argv[i+1],&used);if(used!=std::string(argv[i+1]).size())throw std::invalid_argument("integer input");}
        if(v[0]<0||v[0]>2||v[1]<1||v[1]>2||v[2]<0||v[2]>1||v[6])throw std::invalid_argument("outside observed continuation admission");
        c::AutonomousWorld w;w.dimensions={100,100,25};w.creatures.resize(2);
        auto& a=w.creatures[0];a.ai.slot=0;a.ai.type=17;a.ai.owner=1;a.ai.health=290;a.ai.behavior=3;a.ai.action=15;a.ai.target=1;
        a.ai.position={68,29,1};a.width=2;a.height=2;a.routePhase=unsigned(v[1]);a.cooldown=v[2];a.ai.marker=unsigned(v[6]);a.chosenDestination={v[3],v[4],v[5]};
        auto& target=w.creatures[1];target.ai.slot=1;target.ai.owner=4;target.ai.health=100;target.ai.position={79,23,6};target.ai.visible[1]=0;
        c::CreatureExecution execution;unsigned requests=0,resets=0,motions=0,resumes=0;unsigned mode=99;
        c::RouteExecutionServices s;
        s.resumeDisplacement=[&](auto&){++resumes;return false;};s.queueFallback=[](auto&){return false;};
        s.reach=[](const auto&,const auto&,auto){return false;};s.adjust=[](const auto&,const auto&,auto&){return false;};
        s.legal=[](const auto&,auto){return false;};s.localReach=s.legal;
        s.request=[&](auto&,auto goal,unsigned m,unsigned region){if(!(goal==a.chosenDestination)||region!=1)throw std::runtime_error("captured request was changed");++requests;mode=m;return unsigned(v[0]);};
        s.reset=[&](auto&){++resets;};s.beginMotion=[&](auto&){++motions;};s.action=[](auto&,unsigned){};
        const bool pending=c::continueCreatureRoute(a,execution,w,s);
        if(requests!=1||resets!=unsigned(v[0]==0)||motions!=unsigned(v[0]==1)||pending!=(v[0]==2)||mode!=unsigned(v[1]==1)||resumes!=unsigned(v[1]==2)||a.ai.target!=1)throw std::runtime_error("recovered continuation result dispatch diverged");
        std::cout<<"{\"success\":true,\"request_result\":"<<v[0]<<",\"requests\":"<<requests<<",\"reset_calls\":"<<resets<<",\"begin_motion_calls\":"<<motions<<",\"pending\":"<<(pending?"true":"false")<<",\"target_preserved_in_dispatch\":true,\"reset_body_supplied\":true}\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
