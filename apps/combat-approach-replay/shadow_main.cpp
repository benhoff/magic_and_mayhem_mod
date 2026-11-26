// Read-only, bounded frozen-snapshot consumer. No game process access or orders.
#include "../../compat/legacy/combat_approach.hpp"
#include <array>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <optional>
#include <sstream>
namespace legacy=mnm::legacy::combat_approach;
namespace cp=mnm::game::combat_positioning;
namespace ca=mnm::game::combat_approach;
template<class T> T load(const void* p,unsigned at){T v;std::memcpy(&v,static_cast<const std::byte*>(p)+at,sizeof(v));return v;}
const char* phase(ca::Phase p){switch(p){case ca::Phase::holding:return "holding";case ca::Phase::approaching:return "approaching";case ca::Phase::blocked:return "blocked";case ca::Phase::waitingForSpace:return "waiting_for_space";case ca::Phase::planning:return "planning";}throw std::logic_error("phase");}
int main(int argc,char** argv){try{
    if(argc!=2)throw std::invalid_argument("Usage: combat-live-shadow-replay NORMALIZED_TIMELINE");
    std::ifstream input(argv[1]);std::string line;
    if(!std::getline(input,line)||line!="MNM_COMBAT_SHADOW_1")throw std::invalid_argument("timeline header");
    ca::Controller controller;std::optional<legacy::Provider> provider;
    std::vector<char> previousBytes;std::array<std::uint64_t,14> previous{};
    std::uint64_t priorSequence=0,maxEnvironment=0;unsigned count=0;
    while(std::getline(input,line)){
        if(++count>8192||line.size()>8192)throw std::invalid_argument("timeline bounds");
        std::istringstream row(line);char kind;std::uint64_t sequence;
        if(!(row>>kind>>sequence)||sequence<=priorSequence)throw std::invalid_argument("timeline sequence");priorSequence=sequence;
        if(kind=='C'){
            row>>std::ws;if(!row.eof())throw std::invalid_argument("clear fields");
            controller.clear();provider.reset();previousBytes.clear();
            std::cout<<"{\"sequence\":"<<sequence<<",\"state\":\"cleared\",\"destination\":null}\n";continue;
        }
        if(kind!='S')throw std::invalid_argument("timeline kind");
        std::array<std::uint64_t,14> values{};for(auto& v:values)if(!(row>>v))throw std::invalid_argument("snapshot fields");
        std::string path;if(!(row>>std::quoted(path))||path.empty())throw std::invalid_argument("snapshot path");row>>std::ws;if(!row.eof())throw std::invalid_argument("trailing fields");
        const auto [epoch,environment,generation,order,targetSlot,targetGeneration,x,y,z,width,height,fine,budget,reserved]=values;
        if(!epoch||!environment||!generation||!order||!targetGeneration||targetSlot>=256||generation>UINT32_MAX||targetGeneration>UINT32_MAX||x>255||y>255||z>31||width<1||width>2||height<1||height>5||fine>527||budget>ca::maxRouteWork||reserved)throw std::invalid_argument("snapshot domain");
        std::ifstream bytesFile(path,std::ios::binary|std::ios::ate);const auto size=bytesFile.tellg();
        if(size<92||size>32*1024*1024)throw std::invalid_argument("snapshot size");
        bytesFile.seekg(0);std::vector<char> bytes(static_cast<std::size_t>(size));if(!bytesFile.read(bytes.data(),size))throw std::invalid_argument("snapshot read");
        // Revision aliases are errors even when the native controller could
        // otherwise retain a completed route. Budget may change on a resume.
        auto binding=values;binding[12]=0;
        if(provider&&environment==previous[1]){
            if(binding!=previous||bytes!=previousBytes)throw std::invalid_argument("environment reused for different inputs");
        }else{
            if(environment<=maxEnvironment)throw std::invalid_argument("environment revision regressed");
            maxEnvironment=environment;auto s=mnm::reconstruction::read_route_world(path);
            const auto* o=&s->object;const auto* t=s->scalar_type.data();
            cp::Attacker a{{load<unsigned>(o,0),unsigned(generation)},order,{load<int>(o,8),load<int>(o,12),load<int>(o,16)},{load<unsigned>(t,8),load<unsigned>(t,12)}};
            legacy::TargetSample target{{{unsigned(targetSlot),unsigned(targetGeneration)},{int(x),int(y),int(z)},{unsigned(width),unsigned(height)}},int(fine)};
            provider.emplace(*s,a,target,true);previous=binding;previousBytes=std::move(bytes);
        }
        const auto result=controller.update(provider->request(epoch,environment,unsigned(budget)),provider->services());const auto& intent=result.intents.at(0);
        std::cout<<"{\"sequence\":"<<sequence<<",\"state\":\"frozen_snapshot\",\"epoch\":"<<epoch<<",\"environment\":"<<environment<<",\"generation\":"<<generation<<",\"order\":"<<order
                 <<",\"target_generation\":"<<targetGeneration<<",\"phase\":\""<<phase(intent.phase)<<"\",\"work\":"<<result.routeWork<<",\"reused\":"<<(result.reused?"true":"false")<<",\"destination\":";
        if(intent.destination){auto p=*intent.destination;std::cout<<'['<<p.x<<','<<p.y<<','<<p.z<<']';}else std::cout<<"null";
        std::cout<<",\"path_nodes\":"<<(intent.destination?provider->path(*intent.destination).size():0)<<"}\n";
    }
    if(input.bad())throw std::invalid_argument("timeline read");return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
