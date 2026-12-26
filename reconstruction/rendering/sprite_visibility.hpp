#pragma once
#include <cstdint>
#include <optional>
#include <vector>
namespace mnm::reconstruction {
struct TerrainViewport;
struct SpriteVisibilityShape {
    std::int32_t originX=0,originY=0;
    std::vector<std::uint32_t> testRows,coverRows;
};
// Inputs are retained opaque SPR +32/+36 planes, not pixel transparency.
std::optional<SpriteVisibilityShape> decodeSpriteVisibility(const std::vector<std::uint8_t>& headerAndCover,
    const std::vector<std::uint8_t>& tests,std::int32_t originX,std::int32_t originY);
struct VisibilityOwner {
    std::uint32_t body=0,first=0,second=0;
    std::uint16_t flags8=0,flags10=0;
};
struct SpriteVisibilityEntry {
    std::optional<SpriteVisibilityShape> shape;
    std::int32_t x=0,y=0,kind=0;
    std::uint32_t spriteIdentity=0;
    std::optional<std::size_t> owner;
    // Optional borrowed immutable shape (avoids per-frame vector copies);
    // must outlive applySpriteVisibility / testAndCover when non-null.
    const SpriteVisibilityShape* shapePtr=nullptr;
};
class SpriteVisibilityGrid {
public:
    static constexpr std::size_t stride=43,rows=339,bytes=stride*rows;
    explicit SpriteVisibilityGrid(bool expanded=false);
    explicit SpriteVisibilityGrid(TerrainViewport viewport);
    void clear();
    bool matchesLayout(bool expanded) const;
    bool matchesLayout(TerrainViewport viewport) const;
    bool testAndCover(const SpriteVisibilityEntry& entry);
    const std::vector<std::uint8_t>& data() const{return data_;}
    // Owned seed for fixtures; validates exact recovered allocation size.
    void seed(std::vector<std::uint8_t> bytes);
private:
    friend void applySpriteVisibility(std::vector<SpriteVisibilityEntry>&,SpriteVisibilityGrid&,std::vector<VisibilityOwner>&);
    struct Layout {
        std::int32_t left, top;
        int width, height;
        std::size_t stride, rows;
    };
    struct Footprint {
        std::size_t count, row, byte;
        unsigned shift;
    };
    explicit SpriteVisibilityGrid(Layout layout);
    static Layout viewportLayout(TerrainViewport viewport);
    std::optional<Footprint> footprint(const SpriteVisibilityEntry&) const;
    Layout layout_;
    std::vector<std::uint8_t> data_;
    std::vector<std::optional<Footprint>> regionsScratch_;
};
// Mutates draw kinds/owner flags. Original deliberately skips queue entry zero.
// Native admission validates visited footprints before mutating any owned state.
void applySpriteVisibility(std::vector<SpriteVisibilityEntry>& entries,SpriteVisibilityGrid& grid,
    std::vector<VisibilityOwner>& owners);
}
