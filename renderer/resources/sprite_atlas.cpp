#include "sprite_atlas.hpp"
#include <algorithm>
#include <limits>
#include <stdexcept>

namespace mnm::render {
SpriteAtlas::Key SpriteAtlas::key(const ResourceUploadRequest& r){
    return {int(r.id.kind),r.id.name,r.revision,r.frame,r.shadow?r.shadow->first:-1,r.shadow?r.shadow->last:-1,r.indexed,r.indexed?std::nullopt:r.colours};
}
SpriteAtlas::SpriteAtlas(GlBlitter& renderer,std::uint64_t pixels,std::size_t frames)
    :renderer_(renderer),pixelLimit_(pixels),frameLimit_(frames){
    if(pixels<2||pixels>33554432||!frames||frames>16384)throw std::invalid_argument("Invalid sprite atlas budgets");
}
SpriteAtlas::~SpriteAtlas(){clear();}
bool SpriteAtlas::ready(const ResourceUploadRequest& r) const{
    const auto it=entries_.find(key(r));return it!=entries_.end()&&!it->second.pending;
}
SpriteAtlas::IndexedBank* SpriteAtlas::findIndexedBank(const assets::ResourceId& id) const{
    if(lastBank_.id&&(lastBank_.id==&id||*lastBank_.id==id))return lastBank_.bank;
    const auto h=hashResourceId(id);
    auto& slot=bankCache_[h&63u];
    if(slot.id&&slot.hash==h&&*slot.id==id){
        lastBank_={slot.id,slot.bank};
        return slot.bank;
    }
    const auto bit=indexedBanks_.find(id);
    if(bit==indexedBanks_.end())return nullptr;
    auto* bank=const_cast<IndexedBank*>(&bit->second);
    slot={h,&bit->first,bank};
    lastBank_={&bit->first,bank};
    return bank;
}
SpriteAtlas::ShadowBank* SpriteAtlas::findShadowBank(const assets::ResourceId& id) const{
    if(lastShadowBank_.id&&(lastShadowBank_.id==&id||*lastShadowBank_.id==id))return lastShadowBank_.bank;
    const auto h=hashResourceId(id);
    auto& slot=shadowBankCache_[h&63u];
    if(slot.id&&slot.hash==h&&*slot.id==id){
        lastShadowBank_={slot.id,slot.bank};
        return slot.bank;
    }
    const auto bit=shadowBanks_.find(id);
    if(bit==shadowBanks_.end())return nullptr;
    auto* bank=const_cast<ShadowBank*>(&bit->second);
    slot={h,&bit->first,bank};
    lastShadowBank_={&bit->first,bank};
    return bank;
}
bool SpriteAtlas::isShadowReady(const assets::ResourceId& id,std::uint64_t revision,std::size_t frame,ShadowRows rows) const{
    if(rows.first<0||rows.first>4095||rows.last<0||rows.last>4095)return false;
    const ShadowBank* bank=findShadowBank(id);
    if(!bank||bank->revision!=revision)return false;
    const auto it=bank->entries.find(shadowSubKey(frame,rows.first,rows.last));
    return it!=bank->entries.end()&&it->second&&!it->second->pending;
}
bool SpriteAtlas::drawShadowIfReady(const assets::ResourceId& id,std::uint64_t revision,std::size_t frame,ShadowRows rows,
                                    SurfaceId destination,int anchorX,int anchorY,std::optional<Rect> viewport,
                                    const SpriteComposite& composite){
    if(rows.first<0||rows.first>4095||rows.last<0||rows.last>4095)return false;
    ShadowBank* bank=findShadowBank(id);
    if(!bank||bank->revision!=revision)return false;
    const auto it=bank->entries.find(shadowSubKey(frame,rows.first,rows.last));
    if(it==bank->entries.end()||!it->second||it->second->pending)return false;
    drawEntry(*it->second,destination,anchorX,anchorY,viewport,nullptr,composite,0);
    return true;
}
bool SpriteAtlas::isIndexedReady(const assets::ResourceId& id,std::uint64_t revision,std::size_t frame) const{
    const IndexedBank* bank=findIndexedBank(id);
    if(!bank||bank->revision!=revision||frame>=bank->frames.size())return false;
    const Entry* ep=bank->frames[frame];
    return ep&&!ep->pending;
}
void SpriteAtlas::detachIndexed(const Key& k){
    if(std::get<4>(k)!=-1){
        const int first=std::get<4>(k),last=std::get<5>(k);
        if(first>=0&&first<=4095&&last>=0&&last<=4095){
            const assets::ResourceId id{assets::ResourceKind(std::get<0>(k)),std::get<1>(k)};
            const auto bit=shadowBanks_.find(id);
            if(bit!=shadowBanks_.end()&&bit->second.revision==std::get<2>(k))
                bit->second.entries.erase(shadowSubKey(std::get<3>(k),first,last));
        }
        return;
    }
    if(!std::get<6>(k))return;
    const assets::ResourceId id{assets::ResourceKind(std::get<0>(k)),std::get<1>(k)};
    const auto bit=indexedBanks_.find(id);
    if(bit!=indexedBanks_.end()&&bit->second.revision==std::get<2>(k)){
        const auto frame=std::get<3>(k);
        if(frame<bit->second.frames.size())bit->second.frames[frame]=nullptr;
    }
}
void SpriteAtlas::erasePage(Page* page){
    for(auto it=entries_.begin();it!=entries_.end();)if(it->second.page==page){detachIndexed(it->first);it=entries_.erase(it);--stats_.frames;++stats_.evictions;}else ++it;
    for(auto it=pages_.begin();it!=pages_.end();++it)if(&*it==page){
        renderer_.destroy(it->mask);renderer_.destroy(it->pixels);
        stats_.pixels-=std::uint64_t(it->size)*it->size*2;stats_.surfaces-=2;pages_.erase(it);return;
    }
}
void SpriteAtlas::evict(){
    if(pages_.empty()){
        if(entries_.empty())throw std::runtime_error("No atlas space to evict");
        detachIndexed(entries_.begin()->first);entries_.erase(entries_.begin());--stats_.frames;++stats_.evictions;return;
    }
    erasePage(&*std::min_element(pages_.begin(),pages_.end(),[](const auto& a,const auto& b){return a.used<b.used;}));
}
void SpriteAtlas::evictEntry(){
    if(entries_.empty())throw std::runtime_error("No atlas metadata to evict");
    auto victim=std::min_element(entries_.begin(),entries_.end(),[](const auto& a,const auto& b){return a.second.used<b.second.used;});
    auto* page=victim->second.page;
    if(page)--page->entries;
    detachIndexed(victim->first);entries_.erase(victim);--stats_.frames;++stats_.evictions;
    if(page&&!page->entries)erasePage(page);
}
void SpriteAtlas::supply(const ResourceUploadRequest& r,PreparedSpriteFrame prepared){
    const auto& p=prepared.pixels;const auto& m=prepared.mask;
    if(p.width<0||p.height<0||p.width>2048||p.height>2048||(p.width==0)!=(p.height==0)||p.width!=m.width||p.height!=m.height||
       p.pixels.size()!=std::size_t(p.width)*p.height||m.pixels.size()!=p.pixels.size()||bool(prepared.palette)!=r.indexed)
        throw std::invalid_argument("Invalid prepared atlas planes");
    int minimumSide=1;while(minimumSide<std::max(p.width,p.height))minimumSide*=2;
    if(p.width&&std::uint64_t(minimumSide)*minimumSide*2>pixelLimit_)throw std::runtime_error("Atlas frame exceeds page budget");
    const auto k=key(r);if(entries_.count(k))throw std::runtime_error("Duplicate atlas completion");
    // Stale revisions are retired before reusing their positions (O(1) skip when revision unchanged).
    const auto revIt=activeRevisions_.find(r.id);
    if(revIt!=activeRevisions_.end()&&revIt->second!=r.revision){
        const Key lo{int(r.id.kind),r.id.name,0u,0u,std::numeric_limits<int>::min(),std::numeric_limits<int>::min(),false,std::nullopt};
        for(auto it=entries_.lower_bound(lo);it!=entries_.end()&&std::get<0>(it->first)==int(r.id.kind)&&std::get<1>(it->first)==r.id.name;){
            if(std::get<2>(it->first)!=r.revision){
                if(it->second.page)--it->second.page->entries;
                detachIndexed(it->first);it=entries_.erase(it);--stats_.frames;++stats_.evictions;
            }else ++it;
        }
        for(auto it=pages_.begin();it!=pages_.end();){auto* page=&*it++;if(!page->entries)erasePage(page);}
        revIt->second=r.revision;
    }else if(revIt==activeRevisions_.end()){
        activeRevisions_.emplace(r.id,r.revision);
    }
    while(stats_.frames>=frameLimit_)evictEntry();
    Entry entry;entry.used=++clock_;entry.originX=prepared.originX;entry.originY=prepared.originY;entry.palette=prepared.palette;
    if(p.width){
        Page* selected=nullptr;int x=0,y=0;
        for(auto& page:pages_){
            int px=page.x,py=page.y;if(px+p.width>page.size){px=0;py+=page.rowHeight;}
            if(px+p.width<=page.size&&py+p.height<=page.size){selected=&page;x=px;y=py;break;}
        }
        if(!selected){
            const auto global=renderer_.stats();
            int size=2048;while(size<std::max(p.width,p.height))size*=2;
            // Small test/host budgets can choose smaller pages, without relaxing bounds.
            while((std::uint64_t(size)*size*2>pixelLimit_||global.pixels-stats_.pixels+std::uint64_t(size)*size*2>maxRendererSurfacePixels)&&size/2>=std::max(p.width,p.height))size/=2;
            const auto pixels=std::uint64_t(size)*size*2;
            if(pixels>pixelLimit_||global.surfaces-stats_.surfaces+2>64||global.pixels-stats_.pixels+pixels>maxRendererSurfacePixels)
                throw std::runtime_error("Atlas page exceeds available storage");
            while(stats_.pixels+pixels>pixelLimit_||renderer_.stats().surfaces+2>64||renderer_.stats().pixels+pixels>maxRendererSurfacePixels)evict();
            const auto colour=renderer_.allocate(size,size,spriteFormat);SurfaceId mask=0;
            try{mask=renderer_.allocate(size,size,{8,{}});pages_.push_back({colour,mask,size,0,0,0,++clock_,0});}
            catch(...){if(mask)renderer_.destroy(mask);renderer_.destroy(colour);throw;}
            selected=&pages_.back();stats_.pixels+=pixels;stats_.surfaces+=2;
        }
        entry.page=selected;entry.region={x,y,x+p.width,y+p.height};entry.pending=std::move(prepared);
        if(y!=selected->y)selected->rowHeight=0;
        selected->x=x+p.width;selected->y=y;selected->rowHeight=std::max(selected->rowHeight,entry.region.bottom-y);++selected->entries;
    }
    const auto [insertedIt,ok]=entries_.emplace(k,std::move(entry));(void)ok;++stats_.frames;++stats_.uploads;
    if(r.indexed&&!r.shadow){
        auto [bit,created]=indexedBanks_.emplace(r.id,IndexedBank{r.revision,{},std::nullopt,0});(void)created;
        if(bit->second.revision!=r.revision){bit->second.revision=r.revision;bit->second.frames.clear();bit->second.defaultPalette.reset();bit->second.defaultPaletteStamp=0;}
        if(insertedIt->second.palette){
            if(!bit->second.defaultPalette||*bit->second.defaultPalette!=*insertedIt->second.palette){
                bit->second.defaultPalette=*insertedIt->second.palette;
                bit->second.defaultPaletteStamp=++nextDefaultPaletteStamp_;
            }
            insertedIt->second.defaultPaletteStamp=bit->second.defaultPaletteStamp;
        }
        if(r.frame>=bit->second.frames.size())bit->second.frames.resize(r.frame+1,nullptr);
        bit->second.frames[r.frame]=&insertedIt->second;
    }else if(r.shadow&&r.shadow->first>=0&&r.shadow->first<=4095&&r.shadow->last>=0&&r.shadow->last<=4095){
        auto [bit,created]=shadowBanks_.emplace(r.id,ShadowBank{r.revision,{}});(void)created;
        if(bit->second.revision!=r.revision){bit->second.revision=r.revision;bit->second.entries.clear();}
        bit->second.entries[shadowSubKey(r.frame,r.shadow->first,r.shadow->last)]=&insertedIt->second;
    }else if(insertedIt->second.palette){
        insertedIt->second.defaultPaletteStamp=++nextDefaultPaletteStamp_;
    }
}
bool SpriteAtlas::advance(const ResourceUploadRequest& r,std::size_t& bytes){
    const auto it=entries_.find(key(r));if(it==entries_.end())return false;
    auto& e=it->second;if(!e.pending)return true;
    const auto& plane=e.plane?e.pending->mask:e.pending->pixels;
    const auto rowBytes=std::size_t(plane.width)*sizeof(std::uint32_t);
    const auto rows=int(std::min(bytes/rowBytes,std::size_t(plane.height-e.row)));if(!rows)return false;
    const std::uint32_t* ptr=plane.pixels.data()+std::size_t(e.row)*plane.width;
    const std::size_t count=std::size_t(rows)*plane.width;
    if(e.plane){
        std::uint32_t bad=0;
        for(std::size_t i=0;i<count;++i){
            const std::uint32_t v=ptr[i];
            bad|=(v&~3u)|(v==2u?1u:0u);
        }
        if(bad)throw std::runtime_error("Atlas pixel exceeds plane format");
    }else{
        const std::uint32_t maximum=r.indexed?255u:65535u;
        std::uint32_t acc=0;
        for(std::size_t i=0;i<count;++i)acc|=ptr[i];
        if(acc>maximum)throw std::runtime_error("Atlas pixel exceeds plane format");
    }
    renderer_.updateRegionRows(e.plane?e.page->mask:e.page->pixels,e.region.left,e.region.top,plane,e.row,rows);
    bytes-=std::size_t(rows)*rowBytes;e.row+=rows;
    if(e.row==plane.height){e.row=0;++e.plane;}
    if(e.plane==2)e.pending.reset();
    return !e.pending;
}
void SpriteAtlas::drawEntry(Entry& e,SurfaceId destination,int anchorX,int anchorY,std::optional<Rect> viewport,const SpriteColourTable* colours,const SpriteComposite& composite,std::uint64_t paletteStamp){
    ++stats_.hits;e.used=++clock_;if(!e.page)return;e.page->used=e.used;
    const auto x=std::int64_t(anchorX)-e.originX,y=std::int64_t(anchorY)-e.originY;
    const auto w=e.region.right-e.region.left,h=e.region.bottom-e.region.top;
    std::int64_t left=x,top=y,right=x+w,bottom=y+h;
    if(viewport){if(viewport->left<0||viewport->top<0||viewport->right<=viewport->left||viewport->bottom<=viewport->top)throw std::invalid_argument("Invalid atlas viewport");
        left=std::max<std::int64_t>(left,viewport->left);top=std::max<std::int64_t>(top,viewport->top);right=std::min<std::int64_t>(right,viewport->right);bottom=std::min<std::int64_t>(bottom,viewport->bottom);}
    if(left>=right||top>=bottom)return;
    if(left<0||top<0||right>INT32_MAX||bottom>INT32_MAX)throw std::runtime_error("Atlas placement outside coordinates");
    const Rect source{int(e.region.left+left-x),int(e.region.top+top-y),int(e.region.left+right-x),int(e.region.top+bottom-y)};
    const auto* palette=e.palette?(colours?colours:&*e.palette):nullptr;
    const std::uint64_t effectiveStamp=e.palette?(colours?paletteStamp:e.defaultPaletteStamp):0;
    renderer_.composite(e.page->pixels,destination,source,int(left),int(top),e.page->mask,composite,palette,effectiveStamp);
}
bool SpriteAtlas::drawIndexedIfReady(const assets::ResourceId& id,std::uint64_t revision,std::size_t frame,SurfaceId destination,int anchorX,int anchorY,std::optional<Rect> viewport,const SpriteColourTable* colours,const SpriteComposite& composite,std::uint64_t paletteStamp){
    IndexedBank* bank=findIndexedBank(id);
    if(!bank||bank->revision!=revision||frame>=bank->frames.size())return false;
    Entry* ep=bank->frames[frame];
    if(!ep||ep->pending)return false;
    drawEntry(*ep,destination,anchorX,anchorY,viewport,colours,composite,paletteStamp);
    return true;
}
void SpriteAtlas::draw(const ResourceUploadRequest& r,SurfaceId destination,int anchorX,int anchorY,std::optional<Rect> viewport,const SpriteComposite& composite){
    const auto it=entries_.find(key(r));if(it==entries_.end()||it->second.pending)throw std::runtime_error("Atlas frame not ready");
    drawEntry(it->second,destination,anchorX,anchorY,viewport,r.colours?&*r.colours:nullptr,composite);
}
void SpriteAtlas::drawRegion(const ResourceUploadRequest& request,SurfaceId destination,Rect source,int x,int y,const SpriteComposite& composite){
    const auto it=entries_.find(key(request));if(it==entries_.end()||it->second.pending)throw std::runtime_error("Atlas frame not ready");
    auto& entry=it->second;const auto width=entry.region.right-entry.region.left,height=entry.region.bottom-entry.region.top;
    if(!entry.page||source.left<0||source.top<0||source.right<=source.left||source.bottom<=source.top||source.right>width||source.bottom>height)
        throw std::invalid_argument("Atlas region outside source");
    ++stats_.hits;entry.used=++clock_;entry.page->used=entry.used;
    source={source.left+entry.region.left,source.top+entry.region.top,source.right+entry.region.left,source.bottom+entry.region.top};
    const auto* palette=entry.palette?(request.colours?&*request.colours:&*entry.palette):nullptr;
    renderer_.composite(entry.page->pixels,destination,source,x,y,entry.page->mask,composite,palette);
}
void SpriteAtlas::release(const assets::ResourceId& id){
    invalidateBankCache();
    indexedBanks_.erase(id);
    shadowBanks_.erase(id);
    activeRevisions_.erase(id);
    const Key lo{int(id.kind),id.name,0u,0u,std::numeric_limits<int>::min(),std::numeric_limits<int>::min(),false,std::nullopt};
    for(auto it=entries_.lower_bound(lo);it!=entries_.end()&&std::get<0>(it->first)==int(id.kind)&&std::get<1>(it->first)==id.name;){
        if(it->second.page)--it->second.page->entries;
        it=entries_.erase(it);--stats_.frames;++stats_.evictions;
    }
    for(auto it=pages_.begin();it!=pages_.end();){auto* page=&*it++;if(!page->entries)erasePage(page);}
}
void SpriteAtlas::clear(){invalidateBankCache();indexedBanks_.clear();shadowBanks_.clear();activeRevisions_.clear();while(!pages_.empty())erasePage(&pages_.front());stats_.evictions+=entries_.size();entries_.clear();stats_.frames=0;}
}
