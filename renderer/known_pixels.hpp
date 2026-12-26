#pragma once
#include "blit.hpp"
#include "failure_diagnostics.hpp"
#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace mnm::render {
// Native validity policy: undefined bytes are never exposed as captured output.
// The common fully-known state allocates no per-pixel map. Invalidated storage
// uses one byte per pixel, bounded by the existing surface/pixel budgets.
class KnownPixels {
    int width_=0,height_=0;
    std::size_t unknown_=0;
    std::vector<std::uint8_t> known_;
    // Atlas uploads define small rectangles in otherwise undefined pages. Keep
    // a 1-entry inline MRU plus a bounded 2-way direct-mapped proof cache of
    // verified rectangles so repeated draws validate in O(1) without rescanning
    // both planes. Any invalidation or restore discards both caches.
    mutable Rect lastKnown_{};
    mutable std::vector<Rect> proven_;
    std::uint64_t definitions_=0,invalidations_=0,restores_=0;
    Rect lastDefined_{};
    static bool rectEqual(Rect a,Rect c) noexcept {
        return a.left==c.left&&a.top==c.top&&a.right==c.right&&a.bottom==c.bottom;
    }
    static std::size_t rectBucket(Rect r) noexcept {
        std::uint64_t h=(std::uint64_t(std::uint32_t(r.left))<<32)|std::uint32_t(r.top);
        h^=((std::uint64_t(std::uint32_t(r.right))<<32)|std::uint32_t(r.bottom))*0x9e3779b97f4a7c15ull;
        h^=h>>30;h*=0xbf58476d1ce4e5b9ull;h^=h>>27;
        return std::size_t(h&2047u)*2u;
    }
    void recordProven(Rect r) const {
        lastKnown_=r;
        if(proven_.empty())proven_.assign(4096,Rect{});
        const auto b=rectBucket(r);
        if(!rectEqual(proven_[b],r)){
            proven_[b+1]=proven_[b];
            proven_[b]=r;
        }
    }
    void validate(Rect r) const {
        if(r.left<0 || r.top<0 || r.left>=r.right || r.top>=r.bottom || r.right>width_ || r.bottom>height_)
            throw std::runtime_error("Validity rectangle is out of bounds");
    }
public:
    KnownPixels()=default;
    KnownPixels(int width,int height):width_(width),height_(height){
        if(width<1 || height<1 || width>4096 || height>4096)throw std::runtime_error("Invalid validity dimensions");
    }
    const std::vector<std::uint8_t>& serialized() const{return known_;}
    QJsonObject diagnosticState() const {
        return {{"width",width_},{"height",height_},{"unknown_pixels",double(unknown_)},
            {"definitions",QString::number(definitions_)},{"invalidations",QString::number(invalidations_)},
            {"restores",QString::number(restores_)},{"last_defined",QJsonArray{lastDefined_.left,lastDefined_.top,lastDefined_.right,lastDefined_.bottom}}};
    }
    QJsonObject diagnosticRead(Rect r) const {
        auto out=diagnosticState();out["read_rect"]=QJsonArray{r.left,r.top,r.right,r.bottom};
        out["validity_sha256"]=QString::fromLatin1(QCryptographicHash::hash(QByteArray::fromRawData(
            reinterpret_cast<const char*>(known_.data()),qsizetype(known_.size())),QCryptographicHash::Sha256).toHex());
        for(int y=r.top;y<r.bottom;++y)for(int x=r.left;x<r.right;++x)
            if(unknown_ && !known_[std::size_t(y)*width_+x]){out["first_unknown"]=QJsonArray{x,y};return out;}
        return out;
    }
    void restore(const std::vector<std::uint8_t>& mask){
        if(!mask.empty() && (mask.size()!=std::size_t(width_)*height_ || std::any_of(mask.begin(),mask.end(),[](auto b){return b>1;})))throw std::runtime_error("Invalid native validity checkpoint");
        known_=mask;unknown_=std::count(known_.begin(),known_.end(),0);proven_.clear();lastKnown_={};++restores_;
    }
    void invalidate(){known_.assign(std::size_t(width_)*height_,0);unknown_=known_.size();proven_.clear();lastKnown_={};++invalidations_;}
    bool known(Rect r) const {
        validate(r);if(!unknown_)return true;
        if(rectEqual(lastKnown_,r))return true;
        if(!proven_.empty()){
            const auto b=rectBucket(r);
            if(rectEqual(proven_[b],r)||rectEqual(proven_[b+1],r)){lastKnown_=r;return true;}
        }
        const std::size_t rowLen=std::size_t(r.right-r.left);
        const auto* base=known_.data();
        for(int y=r.top;y<r.bottom;++y)
            if(std::memchr(base+std::size_t(y)*width_+r.left,0,rowLen)!=nullptr)return false;
        recordProven(r);
        return true;
    }
    void require(Rect r) const {if(!known(r))throw std::runtime_error("Surface pixels are undefined; reload or overwrite required");}
    void define(Rect r){
        validate(r);++definitions_;lastDefined_=r;if(!unknown_)return;
        const std::size_t rowLen=std::size_t(r.right-r.left);
        std::size_t newlyDefined=0;
        for(int y=r.top;y<r.bottom;++y){
            std::uint8_t* row=known_.data()+std::size_t(y)*width_+r.left;
            std::size_t knownCount=0;
            for(std::size_t x=0;x<rowLen;++x)knownCount+=row[x];
            newlyDefined+=rowLen-knownCount;
            std::memset(row,1,rowLen);
        }
        unknown_-=newlyDefined;
        if(!unknown_){known_.clear();proven_.clear();lastKnown_={};}
        else recordProven(r);
    }
};
}
