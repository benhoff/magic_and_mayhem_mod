#include "persistence.hpp"
#include "save_world.hpp"
#include <QJsonArray>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <iostream>
#include <stdexcept>
using namespace mnm::assets;
namespace {
QJsonObject world(const SavedWorld& w) {
    QJsonArray blocks,globals;
    for(auto v:w.globals) globals.append(qint64(v));
    for(const auto& b:w.blocks) blocks.append(QJsonObject{{"name",QString::fromStdString(b.name)},
        {"offset",qint64(b.offset)},{"size",qint64(b.size)},
        {"parent",b.parent?QJsonValue(qint64(*b.parent)):QJsonValue(QJsonValue::Null)}});
    return {{"map_path",QString::fromLatin1(w.mapPath.data(),static_cast<qsizetype>(w.mapPath.size()))},
        {"source_bytes",qint64(w.raw.size())},{"counter",qint64(w.counter)},{"globals",globals},{"blocks",blocks}};
}
QJsonObject campaign(const SavedCampaignProgress& c) {
    QJsonArray owners, ingredients, otherInv, spells, talCounts, assignments, shelf;
    for(auto v:c.regionOwners) owners.append(v);
    for(auto v:c.playerWizard.ingredients) ingredients.append(qint64(v));
    for(auto v:c.playerWizard.otherInventory) otherInv.append(qint64(v));
    for(auto v:c.playerWizard.unlockedSpells) spells.append(qint64(v));
    for(auto v:c.playerWizard.talismanCounts) talCounts.append(qint64(v));
    for(const auto& a:c.spellbox.assignments)
        assignments.append(QJsonObject{{"alignment",qint64(a.alignment)},{"slot",qint64(a.slot)},{"ingredient",qint64(a.ingredientId)}});
    for(auto v:c.spellbox.shelfIngredients) shelf.append(qint64(v));
    int grimoireNonzero=0;
    for(auto v:c.playerWizard.grimoireKnowledge) if(v) ++grimoireNonzero;
    return {
        {"realm",QString::fromStdString(c.realmName)},
        {"next_realm",QString::fromStdString(c.nextRealmPath)},
        {"difficulty",qint64(c.difficulty)},
        {"player_wizard_index",qint64(c.playerWizardIndex)},
        {"wizard_count",qint64(c.wizardCount)},
        {"region_count",qint64(c.regionCount)},
        {"last_region",c.lastRegion},
        {"region_owners",owners},
        {"has_active_battle",c.hasActiveBattle},
        {"active_battle_map",c.activeBattleMapPath?QJsonValue(QString::fromStdString(*c.activeBattleMapPath)):QJsonValue(QJsonValue::Null)},
        {"player_wizard",QJsonObject{
            {"name",QString::fromStdString(c.playerWizard.name)},
            {"animation_file",QString::fromStdString(c.playerWizard.animationFile)},
            {"experience",qint64(c.playerWizard.experience)},
            {"max_mana",c.playerWizard.maxMana},
            {"max_health",c.playerWizard.maxHealth},
            {"control_limit",c.playerWizard.controlLimit},
            {"magic_resistance",c.playerWizard.magicResistance},
            {"intelligence",c.playerWizard.intelligence},
            {"talisman_counts",talCounts},
            {"ingredients",ingredients},
            {"other_inventory",otherInv},
            {"unlocked_spells",spells},
            {"has_grimoire",c.playerWizard.hasGrimoire},
            {"grimoire_nonzero",grimoireNonzero},
        }},
        {"spellbox",QJsonObject{
            {"populated",c.spellbox.populated},
            {"assignments",assignments},
            {"shelf_ingredients",shelf},
        }},
    };
}
QString string(const std::string& s) {return QString::fromLatin1(s.data(),static_cast<qsizetype>(s.size()));}
QString hash(const Bytes& b) {return QString::fromLatin1(QCryptographicHash::hash(QByteArray(reinterpret_cast<const char*>(b.data()),static_cast<qsizetype>(b.size())),QCryptographicHash::Sha256).toHex());}
template<class T> T checked(PersistenceResult<T> r) {
    if(auto* e=std::get_if<PersistenceError>(&r)) throw std::runtime_error(e->detail+" at byte "+std::to_string(e->offset));
    return std::get<T>(std::move(r));
}
}
int main(int argc,char** argv) try {
    QCoreApplication app(argc,argv);
    if(argc!=4) throw std::runtime_error("Usage: mnm-persistence-inspect ROOT TYPE PATH\nTypes: cfg packed-cfg container save-container realm regions realm-state sav vas sav-world vas-world sav-campaign vas-campaign world");
    auto configured=AssetStore::create(argv[1]);if(auto* e=std::get_if<Error>(&configured)) throw std::runtime_error(e->detail);
    auto store=std::get<AssetStore>(std::move(configured));auto opened=store.open(argv[3]);
    if(auto* e=std::get_if<Error>(&opened)) throw std::runtime_error(e->detail);
    auto file=std::get<std::unique_ptr<AssetFile>>(std::move(opened));std::string type=argv[2];
    QJsonObject out{{"type",string(type)},{"path",QString::fromLocal8Bit(argv[3])}};
    if(type=="container"||type=="save-container") {
        auto c=checked(loadPackedContainer(*file,{},type=="save-container"?ContainerTransform::noCdSave:ContainerTransform::cfgBytes));out["mode"]=int(c.mode);out["decoded_bytes"]=qint64(c.decoded.size());out["decoded_sha256"]=hash(c.decoded);
    } else if(type=="cfg"||type=="packed-cfg") {
        auto c=checked(loadConfig(*file,type=="packed-cfg"));QJsonObject sections;
        for(const auto& s:c.sections) {QJsonObject keys;for(const auto& k:s.second) keys[string(k.first)]=string(k.second);sections[string(s.first)]=keys;}
        out["sections"]=sections;out["annotation_lines"]=qint64(c.annotations.size());
    } else if(type=="realm") {
        auto r=checked(loadRealmConfig(*file));out["name"]=string(r.name);out["next_realm"]=string(r.nextRealm);out["wizards"]=qint64(r.wizards.size());out["regions"]=int(r.regionCount);out["last_region"]=r.lastRegion;
        int owners=0;for(const auto& owner:r.regionOwners) if(owner) ++owners;out["specified_owners"]=owners;
    } else if(type=="regions") {
        auto r=checked(loadRegionNames(*file));out["lines"]=qint64(r.size());
    } else if(type=="realm-state") {
        auto r=checked(loadRealmState(*file));out["name"]=string(r.name);out["wizard_count"]=r.wizardCount;out["raw_sha256"]=hash(r.raw);
    } else if(type=="world") {
        auto w=checked(loadWorldState(*file));out["world"]=world(w);out["world_sha256"]=hash(w.raw);
    } else if(type=="sav"||type=="vas"||type=="sav-world"||type=="vas-world"||type=="sav-campaign"||type=="vas-campaign") {
        auto s=checked(loadSavedGame(*file,type=="sav"||type=="sav-world"||type=="sav-campaign"));out["version"]=int(s.version);out["accounting_value"]=qint64(s.accountingValue);out["realm"]=string(s.realm.name);out["wizard_records"]=80;out["world_marker"]=int(s.worldMarker);out["opaque_world_bytes"]=qint64(s.worldTail.size());out["world_sha256"]=hash(s.worldTail);
        if(type=="sav-world"||type=="vas-world") out["world"]=world(checked(decodeSavedWorld(s)));
        if(type=="sav-campaign"||type=="vas-campaign") out["campaign"]=campaign(checked(decodeSavedCampaign(s)));
    } else throw std::runtime_error("unknown type");
    file.reset();std::cout<<QJsonDocument(out).toJson().constData();return 0;
} catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 2;}
