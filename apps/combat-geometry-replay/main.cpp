#include "../../compat/legacy/combat_geometry.hpp"
#include <fstream>
#include <iostream>
#include <sstream>
#include <iterator>
int main(int argc,char** argv){
    try{
        if(argc!=4)throw std::invalid_argument("Usage: combat-geometry-replay FILE SEARCH_BUDGET FRAME:TARGET,... (stationarity admitted externally)");
        const auto budgetText=std::string(argv[2]);std::size_t used=0;const auto budget=std::stoul(budgetText,&used);if(used!=budgetText.size()||budget>4096)throw std::invalid_argument("search budget");
        std::ifstream file(argv[1],std::ios::binary|std::ios::ate);if(!file||file.tellg()>64*1024*1024||file.tellg()<128)throw std::invalid_argument("geometry file extent");
        std::vector<std::byte> bytes(static_cast<std::size_t>(file.tellg()));file.seekg(0);file.read(reinterpret_cast<char*>(bytes.data()),std::streamsize(bytes.size()));if(!file)throw std::invalid_argument("geometry read");
        auto snapshots=mnm::legacy::combat_geometry::decode(bytes);std::stringstream requests(argv[3]);std::string item;bool comma=false;std::ostringstream output;output<<"{\"success\":true,\"cases\":[";
        while(std::getline(requests,item,',')){
            const auto colon=item.find(':');if(colon==std::string::npos)throw std::invalid_argument("frame:target required");
            std::size_t a=0,b=0;const auto frame=std::stoul(item.substr(0,colon),&a),target=std::stoul(item.substr(colon+1),&b);
            if(a!=colon||b!=item.size()-colon-1||target>=256)throw std::invalid_argument("frame:target integers");
            const mnm::legacy::combat_geometry::Snapshot* found=nullptr;for(const auto& s:snapshots)if(s.header[2]==frame)found=&s;
            if(!found)throw std::invalid_argument("missing requested frame");
            if(comma)output<<',';comma=true;output<<mnm::legacy::combat_geometry::evaluate(*found,unsigned(target),unsigned(budget));
        }output<<"]}";std::cout<<output.str()<<'\n';return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
