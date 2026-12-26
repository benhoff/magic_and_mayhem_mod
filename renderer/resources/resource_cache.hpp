#pragma once
#include "resource_manager.hpp"
#include "sprite.hpp"
#include <atomic>
#include <cstring>
#include <list>
#include <memory>

namespace mnm::render {
// Value-semantic handle to an immutable 512-byte SpriteColourTable with an
// optional globally-unique stamp for immutable palette tables.
// Eliminates per-draw 512-byte copies across SceneSession/SceneRenderer while
// preserving std::optional<SpriteColourTable>-compatible accessors and equality.
class SharedColourTable {
    std::shared_ptr<SpriteColourTable> ptr_;
    std::uint64_t stamp_ = 0;
    static std::uint64_t nextStamp() noexcept {
        static std::atomic<std::uint64_t> counter{1};
        return counter.fetch_add(1, std::memory_order_relaxed);
    }
    SpriteColourTable& mutate() {
        stamp_ = 0;
        if (!ptr_) ptr_ = std::make_shared<SpriteColourTable>();
        else if (ptr_.use_count() > 1) ptr_ = std::make_shared<SpriteColourTable>(*ptr_);
        return *ptr_;
    }
public:
    SharedColourTable() = default;
    SharedColourTable(std::nullopt_t) noexcept {}
    SharedColourTable(std::shared_ptr<SpriteColourTable> p, std::uint64_t stamp = 0) noexcept
        : ptr_(std::move(p)), stamp_(ptr_ ? stamp : 0) {}
    SharedColourTable(const SpriteColourTable& table)
        : ptr_(std::make_shared<SpriteColourTable>(table)) {}
    SharedColourTable(SpriteColourTable&& table)
        : ptr_(std::make_shared<SpriteColourTable>(std::move(table))) {}
    SharedColourTable(const std::optional<SpriteColourTable>& opt)
        : ptr_(opt ? std::make_shared<SpriteColourTable>(*opt) : nullptr) {}
    static SharedColourTable immutable(const SpriteColourTable& table) {
        return SharedColourTable(std::make_shared<SpriteColourTable>(table), nextStamp());
    }
    SharedColourTable& operator=(std::nullopt_t) noexcept { ptr_.reset(); stamp_ = 0; return *this; }
    SharedColourTable& operator=(std::shared_ptr<SpriteColourTable> p) noexcept {
        ptr_ = std::move(p); stamp_ = 0; return *this;
    }
    SharedColourTable& operator=(const SpriteColourTable& table) {
        ptr_ = std::make_shared<SpriteColourTable>(table); stamp_ = 0; return *this;
    }
    SharedColourTable& operator=(SpriteColourTable&& table) {
        ptr_ = std::make_shared<SpriteColourTable>(std::move(table)); stamp_ = 0; return *this;
    }
    SharedColourTable& operator=(const std::optional<SpriteColourTable>& opt) {
        ptr_ = opt ? std::make_shared<SpriteColourTable>(*opt) : nullptr; stamp_ = 0; return *this;
    }
    explicit operator bool() const noexcept { return bool(ptr_); }
    bool has_value() const noexcept { return bool(ptr_); }
    const SpriteColourTable& operator*() const noexcept { return *ptr_; }
    const SpriteColourTable* operator->() const noexcept { return ptr_.get(); }
    SpriteColourTable& operator*() { return mutate(); }
    SpriteColourTable* operator->() { return &mutate(); }
    const SpriteColourTable* get() const noexcept { return ptr_.get(); }
    std::uint64_t stamp() const noexcept { return stamp_; }
    std::shared_ptr<const SpriteColourTable> shared() const noexcept { return ptr_; }
    operator std::optional<SpriteColourTable>() const { return ptr_ ? std::make_optional(*ptr_) : std::nullopt; }
    void reset() noexcept { ptr_.reset(); stamp_ = 0; }
    SpriteColourTable& emplace() {
        auto fresh = std::make_shared<SpriteColourTable>();
        SpriteColourTable& ref = *fresh;
        ptr_ = std::move(fresh);
        stamp_ = 0;
        return ref;
    }
    bool operator==(const SharedColourTable& other) const noexcept {
        if (ptr_.get() == other.ptr_.get()) return true;
        if (!ptr_ || !other.ptr_) return false;
        return std::memcmp(ptr_->data(), other.ptr_->data(), sizeof(SpriteColourTable)) == 0;
    }
    bool operator!=(const SharedColourTable& other) const noexcept { return !(*this == other); }
};
struct ResourceCacheLimits {
    std::size_t frames=24;
    // Colour + coverage texels, charged separately from renderer-wide budgets.
    std::uint64_t pixels=8ULL*1024*1024;
    // Async hosts must explicitly adopt CPU dependencies before drawing.
    bool residentOnly=false;
    bool preparedOnly=false; // cache misses require an owned CPU completion
    bool indexedAtlas=false; // bounded pages; words and projected masks share storage
    std::size_t atlasFrames=4096; // metadata bound independent of surface handles
};
struct ShadowRows {
    int first=0,last=0;
    bool operator==(const ShadowRows& other) const {return first==other.first&&last==other.last;}
};
struct ResourceUploadRequest {
    assets::ResourceId id;
    std::uint64_t revision=0;
    std::size_t frame=0;
    std::optional<SpriteColourTable> colours;
    std::optional<ShadowRows> shadow;
    bool indexed=false;
    bool operator==(const ResourceUploadRequest& other) const {
        return id==other.id&&revision==other.revision&&frame==other.frame&&colours==other.colours&&shadow==other.shadow&&indexed==other.indexed;
    }
};
PreparedSpriteFrame prepareResourceUpload(const assets::VisualResource&,const ResourceUploadRequest&,const std::function<void()>& checkpoint={});
// Transparent projected padding may exceed storage; covered samples may not.
void validateShadowStorage(const assets::SpriteFrame&,std::int64_t left,std::int64_t top,
                           ShadowRows,QSize storage);
struct ResourceCacheStats {
    std::size_t frames=0, surfaces=0;
    std::uint64_t pixels=0, hits=0, uploads=0, evictions=0;
};
// GUI-thread owner of uploads only; manager and renderer must outlive this cache.
// draw() lends no cache references to callers. LRU eviction respects local and
// renderer-wide budgets. Palette keys contain values, never pointer identities.
class SpriteAtlas;
class ResourceCache final {
public:
    ResourceCache(GlBlitter&,assets::ResourceManager&,ResourceCacheLimits limits={});
    ~ResourceCache();
    ResourceCache(const ResourceCache&)=delete;
    ResourceCache& operator=(const ResourceCache&)=delete;
    void draw(const assets::ResourceId&,std::size_t frame,SurfaceId destination,
              int anchorX,int anchorY,std::optional<Rect> viewport=std::nullopt,
              const SpriteColourTable* colours=nullptr,const SpriteComposite& composite={});
    bool hasIndexedAtlas() const noexcept {return bool(atlas_);}
    bool isIndexedReady(const assets::ResourceId&,std::uint64_t revision,std::size_t frame) const;
    bool isShadowReady(const assets::ResourceId&,std::uint64_t revision,std::size_t frame,ShadowRows) const;
    bool drawIndexedFast(const assets::ResourceId&,std::uint64_t revision,std::size_t frame,
                         SurfaceId destination,int anchorX,int anchorY,std::optional<Rect> viewport,
                         const SpriteColourTable* colours,const SpriteComposite& composite,
                         std::uint64_t paletteStamp=0);
    bool drawShadowFast(const assets::ResourceId&,std::uint64_t revision,std::size_t frame,ShadowRows,
                        SurfaceId destination,int anchorX,int anchorY,std::optional<Rect> viewport,
                        const SpriteComposite& composite);
    void drawRegion(const assets::ResourceId&,std::size_t,SurfaceId,Rect,int,int,
                    const SpriteColourTable* colours=nullptr,const SpriteComposite& composite={});
    // Constant-size cache query; no pixel expansion or file loading in prepared mode.
    ResourceUploadRequest request(const assets::ResourceId&,std::size_t,const SpriteColourTable*,std::optional<ShadowRows> = {});
    bool ready(const ResourceUploadRequest&) const;
    void supply(const ResourceUploadRequest&,PreparedSpriteFrame);
    bool advance(const ResourceUploadRequest&,std::size_t& bytes);
    void release(const assets::ResourceId&); // GPU only
    void retire(const assets::ResourceId&); // GPU + manager decoded data
    void clear(); // GPU only; bindings/decoded resources remain
    ResourceCacheStats stats() const;
private:
    struct Entry {
        assets::ResourceId id;
        std::uint64_t revision=0;
        std::size_t frame=0;
        std::optional<SpriteColourTable> colours;
        std::optional<ShadowRows> shadow;
        std::uint64_t pixels=0;
        std::unique_ptr<UploadedSpriteFrame> upload;
    };
    std::unique_ptr<SpriteAtlas> atlas_;
    GlBlitter& renderer_;
    assets::ResourceManager& resources_;
    ResourceCacheLimits limits_;
    ResourceCacheStats stats_;
    std::thread::id thread_;
    std::list<Entry> entries_; // oldest first
    void checkThread() const;
    void drawUpload(const ResourceUploadRequest&,SurfaceId,int,int,std::optional<Rect>,const SpriteComposite&);
    void erase(std::list<Entry>::iterator);
    UploadedSpriteFrame& upload(const ResourceUploadRequest&);
    Entry& admit(const ResourceUploadRequest&,PreparedSpriteFrame);
};
}
