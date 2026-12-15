#include "sprite_visibility.hpp"
#include "terrain_traversal.hpp"
#include <stdexcept>
using namespace mnm::reconstruction;
void require(bool ok){if(!ok)throw std::runtime_error("Visibility expectation");}
static void testViewportGrid() {
    const TerrainViewport view{27, 19, 1947, 1099};
    SpriteVisibilityGrid grid(view);
    SpriteVisibilityGrid originGrid(TerrainViewport{0, 0, 1920, 1080});
    const std::vector<std::uint32_t> rows(255, 0x80000000);
    const SpriteVisibilityShape shape{3, -4, rows, rows};
    // Exercise both last-column and last-row writes at their independent extrema.
    for (int x : {-32, 0, 1919, 1951}) {
        for (int y : {-32, 0, 1079, 1111}) {
            grid.clear();
            originGrid.clear();
            SpriteVisibilityEntry draw{shape, view.left + x + shape.originX,
                                       view.top + y + shape.originY, 33, 1, {}};
            require(!grid.testAndCover(draw));
            require(grid.testAndCover(draw));
            draw.x -= view.left;
            draw.y -= view.top;
            require(!originGrid.testAndCover(draw));
            require(grid.data() == originGrid.data());
        }
    }

    grid.clear();
    const auto empty = grid.data();
    for (auto point : {std::array<int, 2>{-33, 0}, {1952, 0}, {0, -33}, {0, 1112}}) {
        const SpriteVisibilityEntry draw{shape, view.left + point[0] + shape.originX,
                                         view.top + point[1] + shape.originY, 33, 1, {}};
        require(!grid.testAndCover(draw) && grid.data() == empty);
    }
    {
        SpriteVisibilityGrid uhd(TerrainViewport{0, 0, 3840, 2160});
        SpriteVisibilityEntry draw{shape, 3839 + shape.originX, 2159 + shape.originY, 33, 1, {}};
        require(!uhd.testAndCover(draw));
        require(uhd.testAndCover(draw));
    }
    bool refused = false;
    try {
        SpriteVisibilityGrid oversized(TerrainViewport{0, 0, 4097, 1080});
    } catch (const std::invalid_argument &) {
        refused = true;
    }
    require(refused);
}

int main(){
    SpriteVisibilityShape shape{0,0,{0x80000000},{0x80000000}};
    SpriteVisibilityEntry draw{shape,0,0,0,1,{}};SpriteVisibilityGrid grid;
    require(!grid.testAndCover(draw));require(grid.testAndCover(draw));
    grid.clear();draw.kind=2;require(!grid.testAndCover(draw));require(!grid.testAndCover(draw));
    draw.kind=1;require(!grid.testAndCover(draw));draw.kind=0;
    std::vector<SpriteVisibilityEntry> queue(3,draw);std::vector<VisibilityOwner> owners;
    applySpriteVisibility(queue,grid,owners);require(queue[0].kind==0 && queue[1].kind==-2 && queue[2].kind==0);
    bool caught=false;try{decodeSpriteVisibility({32,2,0,0},{0,0,0,0},0,0);}catch(const std::invalid_argument&){caught=true;}require(caught);
    draw.shape->testRows.resize(256);caught=false;try{grid.testAndCover(draw);}catch(const std::invalid_argument&){caught=true;}require(caught);
    // A malformed earlier record is discovered after later covering records in
    // reverse order. Native admission must precede grid/kind/owner mutation.
    for(bool expanded:{false,true}){
        SpriteVisibilityGrid isolated(expanded);SpriteVisibilityEntry valid{shape,100,100,0,1,0};
        std::vector<SpriteVisibilityEntry> entries(4,valid);entries[1].shape->coverRows.clear();
        std::vector<VisibilityOwner> flags{{1,2,3,0xffff,0xffff}};const auto before=isolated.data();
        caught=false;try{applySpriteVisibility(entries,isolated,flags);}catch(const std::invalid_argument&){caught=true;}
        require(caught && isolated.data()==before && flags[0].flags8==0xffff && flags[0].flags10==0xffff);
        for(const auto& entry:entries)require(entry.kind==0);
        entries[1]=valid;entries[1].shape->testRows.resize(255);entries[1].shape->coverRows.resize(255);
        caught=false;try{applySpriteVisibility(entries,isolated,flags);}catch(const std::out_of_range&){caught=true;}
        require(caught && isolated.data()==before && flags[0].flags10==0xffff);
        for(const auto& entry:entries)require(entry.kind==0);
        entries[1]=valid;entries[0].shape->coverRows.clear(); // entry zero is deliberately skipped
        applySpriteVisibility(entries,isolated,flags);require(entries[0].kind==0 && entries[1].kind==-2);
    }
    testViewportGrid();
}
