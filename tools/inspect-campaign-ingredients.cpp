/* Read-only save inspection through the existing No-CD container/save readers.
 * Inventory prefix offsets are additionally checked against original Load in
 * the Ben legacy fixture. No writer or historical completion inference. */
#include "../assets/persistence.hpp"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <fstream>
#include <iostream>
#include <stdexcept>
using namespace mnm::assets;
template<class T> T checked(PersistenceResult<T> r){
    if(auto* e=std::get_if<PersistenceError>(&r))throw std::runtime_error(e->detail);
    return std::get<T>(std::move(r));
}
static std::uint32_t word(const Bytes& b,std::size_t p){
    if(p+4>b.size())throw std::runtime_error("Truncated wizard prefix");
    return b[p]|(std::uint32_t(b[p+1])<<8)|(std::uint32_t(b[p+2])<<16)|(std::uint32_t(b[p+3])<<24);
}
int main(int argc,char** argv)try{
    if(argc!=2)throw std::runtime_error("Expected one original-format save path");
    std::ifstream input(argv[1],std::ios::binary);
    if(!input)throw std::runtime_error("Cannot open save");
    Bytes bytes((std::istreambuf_iterator<char>(input)),std::istreambuf_iterator<char>());
    const auto save=checked(decodeSavedGame(checked(decodePackedContainer(bytes,{},ContainerTransform::noCdSave)).decoded));
    for(std::size_t i=0;i<save.wizards.size();++i){
        const auto& p=save.wizards[i].prefix;if(!word(p,0)||word(p,8))continue;
        QJsonArray ingredients,other;std::uint32_t mask=0;
        for(unsigned slot=0;slot<25;++slot){const auto id=word(p,0x8c+slot*4);
            if(id<21)mask|=1u<<id;else if(id!=0xffffffffu)other.append(int(id));}
        for(unsigned id=0;id<21;++id)if(mask&(1u<<id))ingredients.append(int(id));
        std::cout<<QJsonDocument(QJsonObject{{"schema",1},{"realm",QString::fromStdString(save.realm.name)},
            {"primary_wizard_slot",int(i)},{"experience_balance",int(word(p,0x58))},
            {"ingredient_mask",int(mask)},{"ingredient_ids",ingredients},{"other_inventory_ids",other},
            {"world_marker",int(save.worldMarker)},{"historical_map_results_known",false}}).toJson().constData();return 0;
    }
    throw std::runtime_error("No primary wizard in save");
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
