#include "realm_viewer_visuals.hpp"
#include "asset_file.hpp"
#include "pcx.hpp"
#include "fp.hpp"
#include "animation.hpp"
#include <algorithm>
#include <cmath>
#include <queue>
#include <stdexcept>
namespace mnm::ui {
bool RealmRegionVisual::contains(const QPoint& p) const {
    return maskRect.contains(p)&&mask.constScanLine(p.y()-maskRect.y())[p.x()-maskRect.x()]!=0;
}
const RealmFlagFrame& realmAnimationFrame(const RealmFlagAnimation& clip,quint64 tick){
    if(clip.frames.isEmpty()||clip.duration<1)throw std::runtime_error("Empty Realm Viewer flag clip");
    auto at=clip.loop?tick%quint64(clip.duration):qMin(tick,quint64(clip.duration-1));
    for(const auto& f:clip.frames){if(at<quint64(f.ticks))return f;at-=f.ticks;}
    return clip.frames.last();
}
const MenuSpriteFrame& realmFlagFrame(const RealmFlagAnimation& clip,quint64 tick){
    return realmAnimationFrame(clip,tick).sprite;
}
QVector<QPoint> findRealmTravelPath(const QVector<RealmRegionVisual>& regions,int fromArtwork,int toArtwork){
    const int n=regions.size();
    if(fromArtwork<1||fromArtwork>n||toArtwork<1||toArtwork>n||fromArtwork==toArtwork)return {};
    auto directPath=[&](int a,int b)->QVector<QPoint>{
        const auto& regA=regions[a-1];
        for(int i=0;i<regA.paths.size()&&i<regA.pathTargetArtworks.size();++i){
            if(regA.pathTargetArtworks[i]==b&&!regA.paths[i].isEmpty())return regA.paths[i];
        }
        const auto& regB=regions[b-1];
        for(int i=0;i<regB.paths.size()&&i<regB.pathTargetArtworks.size();++i){
            if(regB.pathTargetArtworks[i]==a&&!regB.paths[i].isEmpty()){
                QVector<QPoint> rev=regB.paths[i];
                std::reverse(rev.begin(),rev.end());
                return rev;
            }
        }
        return {};
    };
    if(auto direct=directPath(fromArtwork,toArtwork);!direct.isEmpty())return direct;
    // Multi-hop shortest path over the bidirectional FP trail network.
    QVector<QVector<int>> adj(n+1);
    for(int a=1;a<=n;++a){
        for(int target:regions[a-1].pathTargetArtworks){
            if(target>=1&&target<=n&&target!=a){
                if(!adj[a].contains(target))adj[a].push_back(target);
                if(!adj[target].contains(a))adj[target].push_back(a);
            }
        }
    }
    QVector<int> prev(n+1,-1);
    std::queue<int> q;
    prev[fromArtwork]=fromArtwork;
    q.push(fromArtwork);
    while(!q.empty()){
        const int cur=q.front();q.pop();
        if(cur==toArtwork)break;
        for(int nb:adj[cur]){
            if(prev[nb]==-1){prev[nb]=cur;q.push(nb);}
        }
    }
    if(prev[toArtwork]==-1)return {};
    QVector<int> chain;
    for(int cur=toArtwork;cur!=fromArtwork;cur=prev[cur])chain.push_back(cur);
    chain.push_back(fromArtwork);
    std::reverse(chain.begin(),chain.end());
    QVector<QPoint> combined;
    for(int i=0;i+1<chain.size();++i){
        const auto leg=directPath(chain[i],chain[i+1]);
        if(leg.isEmpty())return {};
        const int startIdx=combined.isEmpty()?0:1;
        for(int k=startIdx;k<leg.size();++k)combined.push_back(leg[k]);
    }
    return combined;
}
RealmViewerVisuals loadRealmViewerVisuals(const QString& root,const MenuSpriteSheet& flags){
    auto created=assets::AssetStore::create(std::filesystem::path(root.toStdString()));
    if(auto* error=std::get_if<assets::Error>(&created))throw std::runtime_error(error->detail);
    const auto& store=std::get<assets::AssetStore>(created);
    auto open=[&](const QString& path){auto opened=store.open(path.toStdString());if(auto* error=std::get_if<assets::Error>(&opened))throw std::runtime_error(path.toStdString()+": "+error->detail);return std::move(std::get<std::unique_ptr<assets::AssetFile>>(opened));};
    auto tryOpen=[&](const QString& path)->std::unique_ptr<assets::AssetFile>{auto opened=store.open(path.toStdString());if(auto* file=std::get_if<std::unique_ptr<assets::AssetFile>>(&opened))return std::move(*file);return nullptr;};
    auto decodePcxFile=[&](assets::AssetFile& file,const QString& path){assets::PcxLimits limits;limits.inputBytes=2*1024*1024;limits.width=800;limits.height=600;limits.pixels=480000;auto result=assets::loadPcx(file,limits);if(auto* error=std::get_if<assets::PcxError>(&result))throw std::runtime_error(path.toStdString()+": "+error->detail);auto image=std::move(std::get<assets::PcxImage>(result));if(image.width!=800||image.height!=600||image.originX||image.originY)throw std::runtime_error("Invalid Realm Viewer PCX canvas");return image;};
    auto loadRegionVisual=[&](assets::AssetFile& silFile,const QString& silPath,assets::AssetFile& brdFile,const QString& brdPath,assets::AssetFile& fpFile){
        const auto shape=decodePcxFile(silFile,silPath);
        const auto border=decodePcxFile(brdFile,brdPath);
        QImage mask(800,600,QImage::Format_Grayscale8),overlay(800,600,QImage::Format_ARGB32);if(mask.isNull()||overlay.isNull())throw std::runtime_error("Realm Viewer PCX allocation failed");
        QRect maskRect,borderRect;
        for(int y=0;y<600;++y){auto* m=mask.scanLine(y);auto* b=reinterpret_cast<QRgb*>(overlay.scanLine(y));for(int x=0;x<800;++x){const auto i=std::size_t(y)*800+x;const auto bit=shape.indices[i];if(bit>1)throw std::runtime_error("Realm Viewer silhouette is not binary");m[x]=bit;if(bit)maskRect|=QRect(x,y,1,1);const auto& rgb=border.palette[border.indices[i]];if(rgb==std::array<std::uint8_t,3>{0,0,255})b[x]=0;else{b[x]=qRgb(rgb[0],rgb[1],rgb[2]);borderRect|=QRect(x,y,1,1);}}}
        if(maskRect.isEmpty()||borderRect.isEmpty())throw std::runtime_error("Empty Realm Viewer region shape/border");
        RealmRegionVisual region;region.maskRect=maskRect;region.borderRect=borderRect;region.mask=mask.copy(maskRect);region.border=overlay.copy(borderRect);
        if(region.mask.isNull()||region.border.isNull())throw std::runtime_error("Realm Viewer crop allocation failed");
        assets::FpLimits limits;limits.inputBytes=64*1024;limits.points=4096;limits.decodedBytes=32*1024;
        auto decoded=assets::loadFp(fpFile,limits);if(auto* error=std::get_if<assets::FpError>(&decoded))throw std::runtime_error(error->detail);
        const auto& fp=std::get<assets::FpAsset>(decoded);
        const bool validAnchor=fp.headerPoint.x>0||fp.headerPoint.y>0;
        region.flagAnchor=validAnchor
            ? QPoint(std::clamp(int(fp.headerPoint.x),0,799),std::clamp(int(fp.headerPoint.y),0,599))
            : QPoint(std::clamp(int(fp.flagPositions[0].x),0,799),std::clamp(int(fp.flagPositions[0].y),0,599));
        for(std::size_t s=0;s<4;++s){
            region.wizardSlots[s]=QPoint(std::clamp(int(fp.flagPositions[s].x),0,799),
                                         std::clamp(int(fp.flagPositions[s].y),0,599));
        }
        for(unsigned path=0;path<fp.pathCount;++path){QVector<QPoint> points;for(unsigned i=0;i<fp.pointCounts[path];++i){const auto& p=fp.points[fp.pointOffsets[path]+i];if(p.x<0||p.x>=800||p.y<0||p.y>=600)throw std::runtime_error("Realm Viewer path point outside canvas");points.push_back({p.x,p.y});}region.paths.push_back(std::move(points));}
        return region;
    };
    RealmViewerVisuals result;const std::array<QString,3> names{"Celtic","Greek","Medieval"};const std::array<int,3> counts{8,12,16};
    for(int r=0;r<3;++r){
        const QString prefix="Interface/RealmViewer/";
        for(int n=1;n<=counts[r];++n){
            const auto suffix=QString("_%1").arg(n,2,10,QLatin1Char('0'));
            const auto silPath=prefix+"Generic/"+names[r]+"_Silhouette"+suffix+".pcx";
            const auto brdPath=prefix+"800x600/"+names[r]+"_Border"+suffix+".pcx";
            const auto fpPath=prefix+"Generic/"+names[r]+"_FlagPath"+suffix+".FP";
            auto silFile=open(silPath);auto brdFile=open(brdPath);auto fpFile=open(fpPath);
            result.regions[r].push_back(loadRegionVisual(*silFile,silPath,*brdFile,brdPath,*fpFile));
        }
        // Optional extended ship/arrival ordinals (e.g. Celtic 09, Greek 13..14, Medieval 17).
        for(int n=counts[r]+1;n<=19;++n){
            const auto suffix=QString("_%1").arg(n,2,10,QLatin1Char('0'));
            const auto silPath=prefix+"Generic/"+names[r]+"_Silhouette"+suffix+".pcx";
            const auto brdPath=prefix+"800x600/"+names[r]+"_Border"+suffix+".pcx";
            const auto fpPath=prefix+"Generic/"+names[r]+"_FlagPath"+suffix+".FP";
            auto silFile=tryOpen(silPath);auto brdFile=tryOpen(brdPath);auto fpFile=tryOpen(fpPath);
            if(!silFile||!brdFile||!fpFile)break;
            result.regions[r].push_back(loadRegionVisual(*silFile,silPath,*brdFile,brdPath,*fpFile));
        }
        // Resolve each FP path's destination region ordinal (matches Chaos.exe 0x00550970).
        auto& realmRegions=result.regions[r];
        for(int idx=0;idx<realmRegions.size();++idx){
            auto& reg=realmRegions[idx];
            reg.pathTargetArtworks.clear();
            reg.pathTargetArtworks.reserve(reg.paths.size());
            for(const auto& pts:reg.paths){
                int target=0;
                if(!pts.isEmpty()){
                    const QPoint endPt=pts.last();
                    for(int other=0;other<realmRegions.size();++other){
                        if(other!=idx&&realmRegions[other].contains(endPt)){target=other+1;break;}
                    }
                    if(target==0){
                        int bestDistSq=25*25;
                        for(int other=0;other<realmRegions.size();++other){
                            if(other==idx)continue;
                            const QPoint d=realmRegions[other].flagAnchor-endPt;
                            const int distSq=d.x()*d.x()+d.y()*d.y();
                            if(distSq<=bestDistSq){bestDistSq=distSq;target=other+1;}
                        }
                    }
                }
                reg.pathTargetArtworks.push_back(target);
            }
        }
    }
    auto file=open("Interface/RealmViewer/Generic/flags.ani");assets::AnimationLimits limits;limits.inputBytes=64*1024;limits.records=1024;limits.sequences=128;
    auto decoded=assets::loadAnimation(*file,limits);if(auto* error=std::get_if<assets::AnimationError>(&decoded))throw std::runtime_error(error->detail);
    const auto& ani=std::get<assets::Animation>(decoded);const auto zero=std::find(ani.spriteName.begin(),ani.spriteName.end(),0);
    const auto spriteName=QString::fromLatin1(reinterpret_cast<const char*>(ani.spriteName.data()),int(zero-ani.spriteName.begin()));
    if(spriteName.compare("flags.spr",Qt::CaseInsensitive)!=0)throw std::runtime_error("Unexpected Realm Viewer ANI sprite association");
    result.animations.resize(int(ani.starts.size()-1));
    for(unsigned sequence=0;sequence+1<ani.starts.size();++sequence){
        // Compile player/enemy flags (0..37), standing wizards (40..47), and walking/slot
        // wizards (50..57); skip unused sequences (>= 58, including malformed sequence 96).
        if(sequence>57)continue;
        RealmFlagAnimation clip;int delay=0;const auto first=ani.starts[sequence],end=ani.starts[sequence+1];
        for(unsigned at=first;at<end;++at){const auto& record=ani.records[at];
            if(record.opcode==1){if(record.argument<0||record.argument>32)throw std::runtime_error("Realm Viewer animation delay outside limits");delay=record.argument;}
            else if(record.opcode==0){if(record.argument<0||record.argument>=flags.size())throw std::runtime_error("Realm Viewer ANI sprite index outside catalog");auto frame=flags[record.argument];const auto dx=std::int32_t(record.metadata[0]),dy=std::int32_t(record.metadata[1]);if(dx< -128||dx>128||dy< -128||dy>128)throw std::runtime_error("Realm Viewer ANI displacement outside limits");frame.origin-=QPoint(dx,dy);clip.frames.push_back({frame,QPoint(dx,dy),delay+1,record.argument});clip.duration+=delay+1;}
            else if(record.opcode==4){const auto target=std::int64_t(at)+record.argument;if(target!=first||at+2!=end||ani.records[at+1].opcode!=6)throw std::runtime_error("Unsupported Realm Viewer animation loop");clip.loop=true;}
            else if(record.opcode==6&&at+1!=end)throw std::runtime_error("Premature Realm Viewer animation stop");
            else if(record.opcode!=6)throw std::runtime_error("Unsupported Realm Viewer animation opcode");
        }
        if(clip.frames.isEmpty())throw std::runtime_error("Empty Realm Viewer flag sequence");
        result.animations[int(sequence)]=std::move(clip);
    }
    if(result.animations.isEmpty())throw std::runtime_error("Missing Realm Viewer flag sequences");
    return result;
}
}
