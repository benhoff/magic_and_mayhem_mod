#include "../assets/persistence.hpp"
#include <QJsonDocument>
#include <QJsonObject>
#include <fstream>
#include <iostream>
#include <stdexcept>
using namespace mnm::assets;
template<class T> T checked(PersistenceResult<T> result){
    if(auto* error=std::get_if<PersistenceError>(&result))throw std::runtime_error(error->detail);
    return std::get<T>(std::move(result));
}
static SavedGame read(const char* path){
    std::ifstream file(path,std::ios::binary);
    if(!file)throw std::runtime_error("Cannot open save");
    Bytes bytes((std::istreambuf_iterator<char>(file)),std::istreambuf_iterator<char>());
    return checked(decodeSavedGame(checked(decodePackedContainer(bytes,{},ContainerTransform::noCdSave)).decoded));
}
int main(int argc,char** argv)try{
    if(argc!=3)throw std::runtime_error("Expected original mid-mission save and regenerated start save");
    const auto before=read(argv[1]),after=read(argv[2]);
    int changed=0;
    for(std::size_t i=0;i<before.wizards.size();++i){
        const auto& a=before.wizards[i];const auto& b=after.wizards[i];
        changed+=a.prefix!=b.prefix||a.entries!=b.entries||a.records!=b.records||
                 a.listHeader!=b.listHeader||a.list!=b.list||a.extension!=b.extension;
    }
    const bool mission=before.worldMarker==23&&after.worldMarker==23;
    const bool realm=before.realm.raw==after.realm.raw;
    const bool generation=before.paths==after.paths&&before.worldGlobals==after.worldGlobals;
    const bool map=before.worldTail.size()>=256&&after.worldTail.size()>=256&&
                   std::equal(before.worldTail.begin(),before.worldTail.begin()+256,after.worldTail.begin());
    const bool ok=mission&&realm&&generation&&map&&!changed;
    std::cout<<QJsonDocument(QJsonObject{{"success",ok},{"mission_saves",mission},
        {"realm_preserved",realm},{"changed_wizard_records",changed},{"wizard_records",80},
        {"generation_inputs_preserved",generation},{"map_path_preserved",map}}).toJson().constData();
    return ok?0:1;
}catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 2;}
