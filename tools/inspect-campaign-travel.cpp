/* Read-only comparison fingerprints for bounded campaign-only travel saves. */
#include "../assets/persistence.hpp"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <fstream>
#include <iostream>
#include <stdexcept>
using namespace mnm::assets;
template<class T> T checked(PersistenceResult<T> r){
    if(auto* e=std::get_if<PersistenceError>(&r))throw std::runtime_error(e->detail);
    return std::get<T>(std::move(r));
}
static QString hash(const Bytes& b){return QString::fromLatin1(QCryptographicHash::hash(QByteArray(reinterpret_cast<const char*>(b.data()),b.size()),QCryptographicHash::Sha256).toHex());}
static void append(Bytes& b,std::uint32_t word){for(unsigned n=0;n<4;++n)b.push_back(std::uint8_t(word>>(n*8)));}
static std::uint32_t word(const Bytes& b,std::size_t p){
    if(p+4>b.size())throw std::runtime_error("Truncated wizard prefix");
    return b[p]|(std::uint32_t(b[p+1])<<8)|(std::uint32_t(b[p+2])<<16)|(std::uint32_t(b[p+3])<<24);
}
static Bytes encoded(const SavedWizard& w){
    Bytes b=w.prefix;append(b,w.entries.size());for(const auto& entry:w.entries)for(auto value:entry)append(b,value);
    b.insert(b.end(),w.records.begin(),w.records.end());for(auto value:w.listHeader)append(b,value);
    append(b,w.list.size());for(auto value:w.list)append(b,value);b.push_back(w.extension.has_value());
    if(w.extension)b.insert(b.end(),w.extension->begin(),w.extension->end());return b;
}
int main(int argc,char** argv)try{
    if(argc!=2)throw std::runtime_error("Expected one save");
    std::ifstream input(argv[1],std::ios::binary);if(!input)throw std::runtime_error("Cannot open save");
    Bytes bytes((std::istreambuf_iterator<char>(input)),std::istreambuf_iterator<char>());
    const auto save=checked(decodeSavedGame(checked(decodePackedContainer(bytes,{},ContainerTransform::noCdSave)).decoded));
    if(save.worldMarker||save.realm.playerWizard!=0||!word(save.wizards[0].prefix,0)||word(save.wizards[0].prefix,8))throw std::runtime_error("Expected primary0 campaign-only save");
    QJsonArray wizards,counters,owners;for(const auto& w:save.wizards)wizards.append(hash(encoded(w)));
    for(auto c:save.counters)counters.append(int(c));for(auto owner:save.realm.regionOwners)owners.append(owner);
    std::uint32_t mask=0;for(unsigned i=0;i<25;++i){auto id=word(save.wizards[0].prefix,0x8c+i*4);if(id<21)mask|=1u<<id;}
    Bytes progress=save.realm.raw;std::fill(progress.begin()+0x84c,progress.begin()+0x85c,0);std::fill(progress.begin()+0xe8c,progress.begin()+0xe90,0);
    auto nameHex=[](const Bytes& b,std::size_t at){return QString::fromLatin1(QByteArray(reinterpret_cast<const char*>(b.data()+at),16).toHex());};
    std::cout<<QJsonDocument(QJsonObject{{"realm",QString::fromStdString(save.realm.name)},
        {"realm_sha256",hash(save.realm.raw)},{"realm_progress_sha256",hash(progress)},
        {"player_location",save.realm.locations[0]},{"player_destination",save.realm.requestedLocations[0]},
        {"primary_portrait",save.realm.icons[0]},{"primary_name_hex",nameHex(save.realm.raw,0x84c)},{"serialized_name_hex",nameHex(save.wizards[0].prefix,0xc)},
        {"script_sha256",hash(save.scriptState)},{"paths_sha256",hash(save.paths)},
        {"controller_sha256",hash(save.controller)},{"globals_sha256",hash(save.globals)},{"counters",counters},
        {"wizards",wizards},{"region_owners",owners},{"experience",int(word(save.wizards[0].prefix,0x58))},{"ingredients",int(mask)}}).toJson().constData();return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
