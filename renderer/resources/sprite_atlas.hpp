#pragma once
#include "resource_cache.hpp"
#include <functional>
#include <map>
#include <string_view>
#include <tuple>

namespace mnm::render {
// GUI-thread cache. Pages own storage; entries own metadata and pending CPU rows.
// Metadata pressure retires the least-recently-drawn entry. Pixel pressure
// retires a whole page; all tombstone storage stays inside the page budget.
class SpriteAtlas final {
public:
    SpriteAtlas(GlBlitter&,std::uint64_t pixels,std::size_t frames);
    ~SpriteAtlas();
    bool ready(const ResourceUploadRequest&) const;
    bool isIndexedReady(const assets::ResourceId&,std::uint64_t revision,std::size_t frame) const;
    bool isShadowReady(const assets::ResourceId&,std::uint64_t revision,std::size_t frame,ShadowRows) const;
    void supply(const ResourceUploadRequest&,PreparedSpriteFrame);
    bool advance(const ResourceUploadRequest&,std::size_t&);
    void draw(const ResourceUploadRequest&,SurfaceId,int,int,std::optional<Rect>,const SpriteComposite&);
    bool drawIndexedIfReady(const assets::ResourceId&,std::uint64_t revision,std::size_t frame,
                            SurfaceId,int,int,std::optional<Rect>,const SpriteColourTable*,const SpriteComposite&,
                            std::uint64_t paletteStamp=0);
    bool drawShadowIfReady(const assets::ResourceId&,std::uint64_t revision,std::size_t frame,ShadowRows,
                           SurfaceId,int,int,std::optional<Rect>,const SpriteComposite&);
    void drawRegion(const ResourceUploadRequest&,SurfaceId,Rect,int,int,const SpriteComposite&);
    void release(const assets::ResourceId&);
    void clear();
    ResourceCacheStats stats() const {return stats_;}
private:
    using Key=std::tuple<int,std::string,std::uint64_t,std::size_t,int,int,bool,std::optional<SpriteColourTable>>;
    struct Page {SurfaceId pixels=0,mask=0;int size=0,x=0,y=0,rowHeight=0;std::uint64_t used=0;std::size_t entries=0;};
    struct Entry {Page* page=nullptr;Rect region{};int originX=0,originY=0;std::optional<SpriteColourTable> palette;std::uint64_t defaultPaletteStamp=0;std::optional<PreparedSpriteFrame> pending;int plane=0,row=0;std::uint64_t used=0;};
    struct IndexedBank {std::uint64_t revision=0;std::vector<Entry*> frames;std::optional<SpriteColourTable> defaultPalette;std::uint64_t defaultPaletteStamp=0;};
    struct ShadowBank {std::uint64_t revision=0;std::map<std::uint64_t,Entry*> entries;};
    static std::uint64_t shadowSubKey(std::size_t frame,int first,int last) noexcept {
        return (std::uint64_t(frame)<<24)|(std::uint64_t(std::uint32_t(first)&0xfffu)<<12)|(std::uint64_t(std::uint32_t(last)&0xfffu));
    }
    GlBlitter& renderer_;
    std::uint64_t pixelLimit_,clock_=0;
    std::uint64_t nextDefaultPaletteStamp_=std::uint64_t{1}<<63;
    std::size_t frameLimit_;
    ResourceCacheStats stats_;
    std::list<Page> pages_;
    std::map<Key,Entry> entries_;
    std::map<assets::ResourceId,std::uint64_t> activeRevisions_;
    std::map<assets::ResourceId,IndexedBank> indexedBanks_;
    std::map<assets::ResourceId,ShadowBank> shadowBanks_;
    static std::uint64_t hashResourceId(const assets::ResourceId& id) noexcept {
        return std::uint64_t(std::hash<std::string_view>{}(id.name)) ^
               (static_cast<std::uint64_t>(id.kind) * 0x9e3779b97f4a7c15ull);
    }
    struct BankSlot {std::uint64_t hash=0;const assets::ResourceId* id=nullptr;IndexedBank* bank=nullptr;};
    mutable std::array<BankSlot,64> bankCache_{};
    struct LastBank {const assets::ResourceId* id=nullptr;IndexedBank* bank=nullptr;};
    mutable LastBank lastBank_{};
    struct ShadowBankSlot {std::uint64_t hash=0;const assets::ResourceId* id=nullptr;ShadowBank* bank=nullptr;};
    mutable std::array<ShadowBankSlot,64> shadowBankCache_{};
    struct LastShadowBank {const assets::ResourceId* id=nullptr;ShadowBank* bank=nullptr;};
    mutable LastShadowBank lastShadowBank_{};
    IndexedBank* findIndexedBank(const assets::ResourceId&) const;
    ShadowBank* findShadowBank(const assets::ResourceId&) const;
    void invalidateBankCache() const {bankCache_={};lastBank_={};shadowBankCache_={};lastShadowBank_={};}
    static Key key(const ResourceUploadRequest&);
    void detachIndexed(const Key&);
    void drawEntry(Entry&,SurfaceId,int,int,std::optional<Rect>,const SpriteColourTable*,const SpriteComposite&,
                   std::uint64_t paletteStamp=0);
    void erasePage(Page*);
    void evict();
    void evictEntry();
};
}
