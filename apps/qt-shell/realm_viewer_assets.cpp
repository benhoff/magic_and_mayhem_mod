#include "realm_viewer_assets.hpp"
#include "asset_file.hpp"
#include "fp.hpp"
#include "persistence.hpp"
#include <algorithm>
#include <stdexcept>
namespace mnm::ui {
std::array<QVector<RealmCatalogRegion>,3> loadRealmCatalog(const QString& root) {
    auto created=assets::AssetStore::create(std::filesystem::path(root.toStdString()));
    if(auto* error=std::get_if<assets::Error>(&created))throw std::runtime_error(error->detail);
    const auto& store=std::get<assets::AssetStore>(created);
    auto open=[&](const QString& path){auto result=store.open(path.toStdString());if(auto* error=std::get_if<assets::Error>(&result))throw std::runtime_error(path.toStdString()+": "+error->detail);return std::move(std::get<std::unique_ptr<assets::AssetFile>>(result));};
    const std::array<QString,3> realms{"Celtic","Greek","Medieval"};const std::array<int,3> counts{8,12,16};std::array<QVector<RealmCatalogRegion>,3> catalog;
    for(int r=0;r<3;++r)for(int n=1;n<=counts[r];++n){
        const auto prefix="Interface/RealmViewer/Generic/"+realms[r];const auto suffix=QString("_%1").arg(n,2,10,QLatin1Char('0'));
        auto file=open(prefix+"_Region"+suffix+".txt");auto bytes=assets::readWhole(*file,1024);
        if(auto* error=std::get_if<assets::Error>(&bytes))throw std::runtime_error(error->detail);
        const auto& data=std::get<std::vector<std::uint8_t>>(bytes);QString name=QString::fromLatin1(reinterpret_cast<const char*>(data.data()),qsizetype(data.size())).trimmed();
        if(name.isEmpty()||name.size()>256)throw std::runtime_error("Invalid Realm Viewer region name");
        for(const auto c:name)if(c.unicode()<32||c.unicode()==127)throw std::runtime_error("Invalid Realm Viewer region name character");
        file=open(prefix+"_FlagPath"+suffix+".FP");assets::FpLimits limits;limits.inputBytes=64*1024;limits.points=4096;limits.decodedBytes=32*1024;
        auto fp=assets::loadFp(*file,limits);if(auto* error=std::get_if<assets::FpError>(&fp))throw std::runtime_error(error->detail);
        const auto& asset=std::get<assets::FpAsset>(fp);
        // Retain first stored flag slot for preview compatibility alongside the
        // authentic FP header anchor (+0x08/+0x0c) and four standing slots.
        const auto pos=asset.flagPositions[0];
        if(pos.x<0||pos.x>752||pos.y<0||pos.y>548)throw std::runtime_error("Realm Viewer flag position outside canvas");
        const bool validAnchor=asset.headerPoint.x>0||asset.headerPoint.y>0;
        const QPoint anchor=validAnchor
            ? QPoint(std::clamp(int(asset.headerPoint.x),0,799),std::clamp(int(asset.headerPoint.y),0,599))
            : QPoint(pos.x,pos.y);
        std::array<QPoint,4> standingSlots{};
        for(std::size_t s=0;s<4;++s){
            standingSlots[s]=QPoint(std::clamp(int(asset.flagPositions[s].x),0,799),
                                    std::clamp(int(asset.flagPositions[s].y),0,599));
        }
        catalog[r].push_back({n,name,{pos.x,qMax(0,pos.y-52)},anchor,standingSlots});
    }
    return catalog;
}

std::array<RealmViewMetadata,3> loadRealmViewMetadata(const QString& root) {
    std::array<RealmViewMetadata,3> out;
    auto created=assets::AssetStore::create(std::filesystem::path(root.toStdString()));
    const auto* store=std::get_if<assets::AssetStore>(&created);
    if(!store)return out;
    const std::array<const char*,3> paths{
        "Realms/Celtic/RealmView.cfg",
        "Realms/Greek/RealmView.cfg",
        "Realms/Medieval/RealmView.cfg",
    };
    for(std::size_t r=0;r<3;++r){
        auto opened=store->open(paths[r]);
        auto* file=std::get_if<std::unique_ptr<assets::AssetFile>>(&opened);
        if(!file||!*file)continue;
        auto decoded=assets::loadRealmConfig(**file);
        const auto* cfg=std::get_if<assets::RealmConfig>(&decoded);
        if(!cfg)continue;
        RealmViewMetadata meta;
        meta.playerWizard=cfg->playerWizard;
        meta.lastRegion=cfg->lastRegion;
        for(std::size_t w=0;w<cfg->wizards.size();++w){
            const auto& wiz=cfg->wizards[w];
            meta.wizards.push_back({int(w),wiz.icon,wiz.flag,wiz.location});
        }
        for(const auto& owner:cfg->regionOwners){
            meta.regionOwners.push_back(owner.has_value()?*owner:-1);
        }
        out[r]=std::move(meta);
    }
    return out;
}

QVector<RealmTutorialDialog> loadRealmTutorialDialogs(const QString& root) {
    QVector<RealmTutorialDialog> dialogs;
    auto created=assets::AssetStore::create(std::filesystem::path(root.toStdString()));
    const auto* store=std::get_if<assets::AssetStore>(&created);
    if(!store)return dialogs;
    auto opened=store->open("Interface/RealmViewer/realmviewtutorial.cfg");
    auto* file=std::get_if<std::unique_ptr<assets::AssetFile>>(&opened);
    if(!file||!*file)return dialogs;
    auto decoded=assets::loadConfig(**file,false);
    const auto* cfg=std::get_if<assets::Config>(&decoded);
    if(!cfg)return dialogs;
    for(int i=0;i<16;++i){
        const std::string sec="DIALOG_"+std::to_string(i);
        const auto* speech=cfg->find(sec,"Speech");
        if(!speech||speech->empty())continue;
        RealmTutorialDialog dlg;
        dlg.id=i;
        if(const auto* box=cfg->find(sec,"speechBoxNum")){
            try {dlg.speechBoxNum=std::clamp(std::stoi(*box),1,33);} catch(...) {}
        }
        if(const auto* nm=cfg->find(sec,"Name"))
            dlg.name=QString::fromLatin1(nm->data(),qsizetype(nm->size())).trimmed();
        dlg.speech=QString::fromLatin1(speech->data(),qsizetype(speech->size())).trimmed();
        if(const auto* face=cfg->find(sec,"Face"))
            dlg.face=QString::fromLatin1(face->data(),qsizetype(face->size())).trimmed();
        if(!dlg.speech.isEmpty())dialogs.push_back(std::move(dlg));
    }
    return dialogs;
}
}
