#include "sprite_visibility.hpp"
#include "terrain_traversal.hpp"
#include <algorithm>
#include <cstring>
#include <limits>
#include <stdexcept>
namespace mnm::reconstruction {
namespace {
std::uint32_t word(const std::vector<std::uint8_t>& b,std::size_t at){
    if(at>b.size() || b.size()-at<4)throw std::invalid_argument("Truncated SPR visibility plane");
    return std::uint32_t(b[at]) | std::uint32_t(b[at+1])<<8 | std::uint32_t(b[at+2])<<16 | std::uint32_t(b[at+3])<<24;
}
std::uint32_t reverse(std::uint32_t a){return (a>>24)|((a>>8)&0xff00u)|((a<<8)&0xff0000u)|(a<<24);}
std::int32_t bits(std::uint32_t a){std::int32_t b;std::memcpy(&b,&a,4);return b;}
}
std::optional<SpriteVisibilityShape> decodeSpriteVisibility(const std::vector<std::uint8_t>& cover,const std::vector<std::uint8_t>& test,std::int32_t x,std::int32_t y){
    if(test.empty())return {};
    if(cover.size()<4)throw std::invalid_argument("Missing SPR visibility header");
    const auto n=cover[1];if(cover.size()<4+std::size_t(n)*4 || test.size()<std::size_t(n)*4)throw std::invalid_argument("Short SPR visibility rows");
    SpriteVisibilityShape shape;shape.originX=bits(std::uint32_t(x)+cover[2]);shape.originY=bits(std::uint32_t(y)+cover[3]);
    for(unsigned i=0;i<n;++i){shape.coverRows.push_back(word(cover,4+i*4));shape.testRows.push_back(word(test,i*4));}
    return shape;
}
namespace {
constexpr int anchorPadding = 32;
constexpr int projectionPadding = 24;
constexpr int maxMaskRows = 255;
inline const SpriteVisibilityShape* entryShape(const SpriteVisibilityEntry& entry){
    return entry.shapePtr ? entry.shapePtr : (entry.shape ? &*entry.shape : nullptr);
}
inline std::uint32_t loadWordFast(const std::uint8_t* ptr){
    std::uint32_t v; std::memcpy(&v, ptr, 4); return v;
}
inline void storeWordFast(std::uint8_t* ptr, std::uint32_t v){
    std::memcpy(ptr, &v, 4);
}
}
SpriteVisibilityGrid::SpriteVisibilityGrid(bool expanded)
    : SpriteVisibilityGrid(Layout{0, 0, expanded ? 800 : 640,
                                  expanded ? 632 : 512, stride, rows}) {}

SpriteVisibilityGrid::SpriteVisibilityGrid(TerrainViewport viewport)
    : SpriteVisibilityGrid(viewportLayout(viewport)) {}

SpriteVisibilityGrid::SpriteVisibilityGrid(Layout layout)
    : layout_(layout), data_(layout.stride * layout.rows, 0) {}

SpriteVisibilityGrid::Layout SpriteVisibilityGrid::viewportLayout(TerrainViewport viewport) {
    const auto width = std::int64_t(viewport.right) - viewport.left;
    const auto height = std::int64_t(viewport.bottom) - viewport.top;
    if (width < 1 || height < 1 || width > 4096 || height > 4096)
        throw std::invalid_argument("Sprite visibility viewport extent");
    const auto maxX = width + anchorPadding - 1;
    const auto maxY = height + anchorPadding - 1;
    const auto lastColumn = (2 * maxY + maxX) / 8 + projectionPadding;
    const auto lastRow = (2 * maxY + anchorPadding + width + 7) / 8 + projectionPadding;
    // Each anchor reads or writes four bytes across up to 255 mask rows.
    return {viewport.left, viewport.top, int(width), int(height) + anchorPadding,
            std::size_t(lastColumn / 8 + 4), std::size_t(lastRow + maxMaskRows)};
}

void SpriteVisibilityGrid::clear(){std::memset(data_.data(),0,data_.size());}
bool SpriteVisibilityGrid::matchesLayout(bool expanded) const {
    return layout_.left==0 && layout_.top==0 &&
           layout_.width==(expanded?800:640) && layout_.height==(expanded?632:512) &&
           layout_.stride==stride && layout_.rows==rows;
}
bool SpriteVisibilityGrid::matchesLayout(TerrainViewport viewport) const {
    const auto expected=viewportLayout(viewport);
    return layout_.left==expected.left && layout_.top==expected.top &&
           layout_.width==expected.width && layout_.height==expected.height &&
           layout_.stride==expected.stride && layout_.rows==expected.rows;
}
void SpriteVisibilityGrid::seed(std::vector<std::uint8_t> bytes){if(bytes.size()!=data_.size())throw std::invalid_argument("Visibility seed size");data_=std::move(bytes);}

// Owned admission only: the original assumes well-formed pointers/rows.
std::optional<SpriteVisibilityGrid::Footprint>
SpriteVisibilityGrid::footprint(const SpriteVisibilityEntry& entry) const {
    if(entry.kind==8 || entry.kind==9 || entry.kind==1)return {};
    const auto* shape=entryShape(entry);
    if(!shape)return {};
    const auto n=shape->testRows.size();
    if(n>maxMaskRows || n!=shape->coverRows.size())throw std::invalid_argument("Visibility row extent");
    const auto x = std::int64_t(bits(std::uint32_t(entry.x) - std::uint32_t(shape->originX))) - layout_.left;
    const auto y = std::int64_t(bits(std::uint32_t(entry.y) - std::uint32_t(shape->originY))) - layout_.top;
    if (x < -anchorPadding || x >= layout_.width + anchorPadding ||
        y < -anchorPadding || y >= layout_.height)
        return {};
    const auto column = (2 * y + x) / 8 + projectionPadding;
    const auto row = (2 * y - x + layout_.width + 7) / 8 + projectionPadding;
    const auto byte=column/8;const auto shift=unsigned(column%8)&31u;
    if(row<0 || byte<0 || std::size_t(byte)+4>layout_.stride || std::size_t(row)+n>layout_.rows)
        throw std::out_of_range("Visibility footprint outside recovered grid");
    return Footprint{n,std::size_t(row),std::size_t(byte),shift};
}
bool SpriteVisibilityGrid::testAndCover(const SpriteVisibilityEntry& entry){
    const auto region=footprint(entry);if(!region)return false;
    const auto& shape=*entryShape(entry);const auto [n,row,byte,shift]=*region;
    bool hidden=true;
    std::uint8_t* const base=data_.data();
    const std::size_t st=layout_.stride;
    for(std::size_t i=0;i<n;++i){const auto at=(row+i)*st+byte;const auto mask=reverse(shape.testRows[i]>>shift);
        if((loadWordFast(base+at)&mask)!=mask){hidden=false;break;}}
    if(entry.kind==0 || entry.kind==33)for(std::size_t i=0;i<n;++i){
        const auto at=(row+i)*st+byte;
        storeWordFast(base+at, loadWordFast(base+at)|reverse(shape.coverRows[i]>>shift));
    }
    return hidden;
}
void applySpriteVisibility(std::vector<SpriteVisibilityEntry>& entries,SpriteVisibilityGrid& grid,std::vector<VisibilityOwner>& owners){
    if(entries.size()>65536)throw std::length_error("Visibility queue limit");
    for(const auto& entry:entries)if(entry.owner && *entry.owner>=owners.size())throw std::out_of_range("Visibility owner index");
    // Validate every visited footprint before the first write to the grid,
    // draw kinds or owner flags. Entry zero remains deliberately unvisited.
    auto& regions=grid.regionsScratch_;
    regions.resize(entries.size());
    if(!regions.empty())regions[0].reset();
    for(std::size_t i=1;i<entries.size();++i)regions[i]=grid.footprint(entries[i]);
    std::uint8_t* const base=grid.data_.data();
    const std::size_t st=grid.layout_.stride;
    for(std::size_t i=entries.size();i>1;){
        auto& entry=entries[--i];
        bool hidden=false;
        if(const auto& region=regions[i]){
            const auto& shape=*entryShape(entry);
            const auto [n,row,byte,shift]=*region;
            hidden=true;
            const std::uint32_t* const tRows=shape.testRows.data();
            for(std::size_t r=0;r<n;++r){
                const auto at=(row+r)*st+byte;
                const auto mask=reverse(tRows[r]>>shift);
                if((loadWordFast(base+at)&mask)!=mask){hidden=false;break;}
            }
            if(entry.kind==0 || entry.kind==33){
                const std::uint32_t* const cRows=shape.coverRows.data();
                for(std::size_t r=0;r<n;++r){
                    const auto at=(row+r)*st+byte;
                    storeWordFast(base+at, loadWordFast(base+at)|reverse(cRows[r]>>shift));
                }
            }
        }
        if(hidden)entry.kind=-2;
        if(!entry.owner)continue;
        auto& owner=owners[*entry.owner];const auto id=entry.spriteIdentity;
        if(id==owner.body){if(hidden)owner.flags10|=0x40;else owner.flags10&=0xffbf;}
        else if(id==owner.first){if(hidden)owner.flags8|=4;else owner.flags8&=0xfffb;}
        else if(id==owner.second){if(hidden)owner.flags8|=0x8000;else owner.flags8&=0x7fff;}
    }
}
SpriteVisibilityGrid::CompactFootprint
SpriteVisibilityGrid::compactFootprint(const CompactSpriteVisibilityEntry& entry) const {
    if(entry.kind==8 || entry.kind==9 || entry.kind==1)return {};
    const auto* shape=entry.shapePtr;
    if(!shape)return {};
    const auto n=shape->testRows.size();
    if(n>maxMaskRows || n!=shape->coverRows.size())throw std::invalid_argument("Visibility row extent");
    const auto x = std::int64_t(bits(std::uint32_t(entry.x) - std::uint32_t(shape->originX))) - layout_.left;
    const auto y = std::int64_t(bits(std::uint32_t(entry.y) - std::uint32_t(shape->originY))) - layout_.top;
    if (x < -anchorPadding || x >= layout_.width + anchorPadding ||
        y < -anchorPadding || y >= layout_.height)
        return {};
    const auto column = (2 * y + x) / 8 + projectionPadding;
    const auto row = (2 * y - x + layout_.width + 7) / 8 + projectionPadding;
    const auto byte=column/8;const auto shift=unsigned(column%8)&31u;
    if(row<0 || byte<0 || std::size_t(byte)+4>layout_.stride || std::size_t(row)+n>layout_.rows ||
       row>65535 || byte>65535)
        throw std::out_of_range("Visibility footprint outside recovered grid");
    return CompactFootprint{std::uint16_t(row),std::uint16_t(byte),std::uint8_t(n),std::uint8_t(shift),1u};
}
void applySpriteVisibilityCompact(std::vector<CompactSpriteVisibilityEntry>& entries,SpriteVisibilityGrid& grid,std::vector<VisibilityOwner>& owners){
    const std::size_t count=entries.size();
    if(count>65536)throw std::length_error("Visibility queue limit");
    auto& regions=grid.compactRegionsScratch_;
    regions.resize(count);
    const std::size_t ownerCount=owners.size();
    const CompactSpriteVisibilityEntry* const entPtr=entries.data();
    auto* const regPtr=regions.data();
    if(count>0){
        if(entPtr[0].ownerIndex>=0 && std::size_t(entPtr[0].ownerIndex)>=ownerCount)
            throw std::out_of_range("Visibility owner index");
        regPtr[0]={};
    }
    for(std::size_t i=1;i<count;++i){
        const auto& entry=entPtr[i];
        if(entry.ownerIndex>=0 && std::size_t(entry.ownerIndex)>=ownerCount)
            throw std::out_of_range("Visibility owner index");
        regPtr[i]=grid.compactFootprint(entry);
    }
    std::uint8_t* const base=grid.data_.data();
    const std::size_t st=grid.layout_.stride;
    VisibilityOwner* const ownPtr=owners.data();
    for(std::size_t i=count;i>1;){
        --i;
        auto& entry=entries[i];
        bool hidden=false;
        const auto region=regPtr[i];
        if(region.valid){
            const auto& shape=*entry.shapePtr;
            const std::size_t n=region.count;
            const std::size_t row=region.row;
            const std::size_t byte=region.byte;
            const unsigned shift=region.shift;
            hidden=true;
            const std::uint32_t* const tRows=shape.testRows.data();
            for(std::size_t r=0;r<n;++r){
                const auto at=(row+r)*st+byte;
                const auto mask=reverse(tRows[r]>>shift);
                if((loadWordFast(base+at)&mask)!=mask){hidden=false;break;}
            }
            if(entry.kind==0 || entry.kind==33){
                const std::uint32_t* const cRows=shape.coverRows.data();
                for(std::size_t r=0;r<n;++r){
                    const auto at=(row+r)*st+byte;
                    storeWordFast(base+at, loadWordFast(base+at)|reverse(cRows[r]>>shift));
                }
            }
        }
        if(hidden)entry.kind=-2;
        if(entry.ownerIndex<0)continue;
        auto& owner=ownPtr[std::size_t(entry.ownerIndex)];const auto id=entry.spriteIdentity;
        if(id==owner.body){if(hidden)owner.flags10|=0x40;else owner.flags10&=0xffbf;}
        else if(id==owner.first){if(hidden)owner.flags8|=4;else owner.flags8&=0xfffb;}
        else if(id==owner.second){if(hidden)owner.flags8|=0x8000;else owner.flags8&=0x7fff;}
    }
}
}
