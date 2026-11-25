#include "save_game_summary.hpp"
#include "../../assets/persistence.hpp"
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <optional>

namespace {
using namespace mnm::assets;
std::optional<QByteArray> read(const PathResolver& resolver,const QString& name,qint64 limit){
    const auto resolved=resolver.resolve(name.toStdString());
    const auto* path=std::get_if<ResolvedAsset>(&resolved);if(!path)return {};
    QFile file(path->canonicalPath);
    if(!file.open(QIODevice::ReadOnly)||file.size()<1||file.size()>limit)return {};
    auto bytes=file.read(limit+1);if(bytes.size()!=file.size()||bytes.size()>limit)return {};
    return bytes;
}
Bytes bytes(const QByteArray& data){return Bytes(data.cbegin(),data.cend());}
QString field(const QString& location,const QString& state,const QString& progress,const QString& date){
    return QString("Location\n%1%2\n\nRealm progress\n%3\n\nSaved\n%4")
        .arg(location,state.isEmpty()?QString():"\n"+state,progress,date);
}
}
QString describeSavedGame(const QString& gameRoot,const QString& stem){
    const QString unavailable="Details unavailable for this save.";
    if(gameRoot.isEmpty()||stem.isEmpty()||stem.size()>256||stem=="."||stem==".."||
       stem.contains('/')||stem.contains('\\')||stem.contains(':')||stem.contains(QChar(0)))return unavailable;
    const auto created=PathResolver::create(std::filesystem::path(gameRoot.toStdString()));
    const auto* resolver=std::get_if<PathResolver>(&created);if(!resolver)return unavailable;
    const auto name="Save/"+stem+".sav";
    const auto resolved=resolver->resolve(name.toStdString());
    const auto* path=std::get_if<ResolvedAsset>(&resolved);if(!path)return unavailable;
    const auto modified=QFileInfo(path->canonicalPath).lastModified();
    const auto date=modified.isValid()?QLocale().toString(modified,QLocale::ShortFormat):QString("Unavailable");
    const auto missing=field("Unavailable",{},"Unavailable",date);
    const auto data=read(*resolver,name,16*1024*1024);if(!data)return missing;
    PersistenceLimits limits;limits.inputBytes=16*1024*1024;limits.decodedBytes=32*1024*1024;
    const auto packed=decodePackedContainer(bytes(*data),limits,ContainerTransform::noCdSave);
    const auto* container=std::get_if<PackedContainer>(&packed);if(!container)return missing;
    const auto decoded=decodeSavedGame(container->decoded,limits);
    const auto* save=std::get_if<SavedGame>(&decoded);if(!save)return missing;
    const auto& realm=save->realm;
    const auto realmName=QString::fromStdString(realm.name);
    if((realmName!="Celtic"&&realmName!="Greek"&&realmName!="Medieval")||
       realm.wizardCount<1||realm.wizardCount>80||realm.playerWizard<0||realm.playerWizard>=realm.wizardCount)return missing;
    const auto state=save->worldMarker==0x17?QString("Mission in progress"):QString("Campaign map");
    const auto region=realm.locations[std::size_t(realm.playerWizard)];
    QString location=realmName;
    if(region>=1&&region<=19){
        QString regionName=QString("Region %1").arg(region);
        const auto title=read(*resolver,QString("Interface/RealmViewer/Generic/%1_Region_%2.txt").arg(realmName).arg(region,2,10,QLatin1Char('0')),1024);
        if(title){
            const auto text=QString::fromLatin1(*title).trimmed();bool valid=!text.isEmpty()&&text.size()<=256;
            for(auto c:text)if(c.unicode()<32||c.unicode()==127)valid=false;
            if(valid)regionName=text;
        }
        location+=" — "+regionName;
    }
    QString progress="Unavailable";
    if(const auto config=read(*resolver,"Realms/"+realmName+"/RealmView.cfg",256*1024)){
        auto parsed=decodeConfig(bytes(*config));
        const auto* plain=std::get_if<Config>(&parsed);
        if(!plain||!plain->find("GENERAL","regionCount")){
            const auto packedConfig=decodePackedContainer(bytes(*config));
            if(const auto* clear=std::get_if<PackedContainer>(&packedConfig))parsed=decodeConfig(clear->decoded);
        }
        if(const auto* cfg=std::get_if<Config>(&parsed))if(const auto* countText=cfg->find("GENERAL","regionCount")){
            // RealmView regionCount includes the reserved region0 slot.
            bool ok=false;const int declared=QString::fromStdString(*countText).toInt(&ok);
            const int count=ok&&declared>=2&&declared<=20?declared-1:0;int owned=0;
            if(ok&&count>=1&&count<=19){
                // The serialized +138c slot is original region1 (+1388+1*4),
                // not region0. Ignore dormant slots beyond the configured map.
                for(int i=0;i<count;++i){const auto owner=realm.regionOwners[std::size_t(i)];
                    if(owner<0||owner>=realm.wizardCount)ok=false;
                    if(owner==realm.playerWizard)++owned;
                }
                if(ok)progress=QString("%1 of %2 territories controlled").arg(owned).arg(count);
            }
        }
    }
    return field(location,state,progress,date);
}
