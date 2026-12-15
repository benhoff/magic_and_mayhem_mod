#include "terrain_traversal.hpp"
#include <stdexcept>
static void require(bool value){if(!value)throw std::runtime_error("Native terrain contract");}
#include <iostream>
#include <stdexcept>
using namespace mnm::reconstruction;
int main(){
 TerrainCamera c;c.span=4;c.diagonal=1;c.column=0;c.row=4;c.f41=2;c.f15=64;c.cutLevel=3;c.wrapColumnPriority=100;c.wrapRowPriority=200;
 const auto flags=[](unsigned,unsigned,unsigned){return std::array<std::uint16_t,2>{0,0};};
 auto visits=traverseTerrain(4,5,3,c,{},flags);require(visits.size()==48);
 require(visits[0].column==3 && visits[0].row==3 && visits[0].layer==0 && visits[0].priority==0);
 require(visits[1].column==0 && visits[1].priority==100 && visits[1].anchorX==288 && visits[1].anchorY==80);
 require(visits[8].row==0 && visits[8].priority==200 && visits[8].anchorX==192);
 require(visits[16].layer==1 && visits[16].anchorY==48);
 c.cutLevel=1;require(traverseTerrain(4,5,3,c,{},flags).size()==32);
 c.mode=1;require(traverseTerrain(4,5,3,c,{},flags).size()==48);
 c.specialLayer=1;const auto gated=[](unsigned,unsigned,unsigned){return std::array<std::uint16_t,2>{0x80,0};};
 require(traverseTerrain(4,5,3,c,{},gated).size()==16);
 require(traverseTerrain(4,5,3,c,{},[](unsigned,unsigned,unsigned){return std::array<std::uint16_t,2>{0,0x4000};}).empty());
 TerrainCamera rotated;rotated.column=4;rotated.row=4;rotated.span=3;rotated.diagonal=1;rotated.f41=2;rotated.f15=64;rotated.cutLevel=1;
 const unsigned starts[4][2]={{3,3},{5,3},{5,5},{3,5}};
 const unsigned next[4][2]={{4,3},{5,4},{4,5},{3,4}};
 for(unsigned view=0;view<4;++view){rotated.view=view;const auto v=traverseTerrain(8,9,3,rotated,{},flags);require(v.size()==(view?9:18));require(v[0].column==starts[view][0] && v[0].row==starts[view][1]);require(v[1].column==next[view][0] && v[1].row==next[view][1]);}
 TerrainCamera seam;
 seam.span=3;seam.diagonal=1;seam.f41=3;seam.cutLevel=2;
 seam.f11=7;seam.f15=11;seam.f51=255;seam.f55=191;
 seam.f45=9;seam.f49=4;seam.f4d=3;
 const std::array<std::int32_t,2> expected[4]={{102,133},{100,165},{166,166},{168,134}};
 for(unsigned view=0;view<4;++view){
    seam.view=view;
    const TerrainViewProjection projection(8,9,seam);
    require(projection.project(-8,19,23)==expected[view]);
    require(projection.project(248,307,23)==expected[view]);
    for(const auto& tile:traverseTerrain(8,9,3,seam,{7,11,262,202},flags)){
        const auto point=projection.project(tile.column*32+16,tile.row*32+16,
                                            tile.layer*16);
        require(point[0]==tile.anchorX && point[1]==tile.anchorY+16);
    }
 }
 TerrainCamera carry;carry.view=2;carry.column=carry.row=0;carry.span=3;carry.diagonal=0;carry.f41=0;carry.f15=64;carry.cutLevel=2;
 const auto aliases=traverseTerrain(4,5,3,carry,{},flags);require(aliases.size()==18 && aliases[3].column==4 && aliases[3].row==4 && aliases[3].cell==20 && aliases[9].cell==20);
 unsigned rejected=0;const auto fails=[&](auto run){try{run();}catch(const std::exception&){++rejected;return;}require(false);};
 auto unsafe=carry;unsafe.cutLevel=1;fails([&]{traverseTerrain(4,5,1,unsafe,{},flags);});
 // Wide viewport span/diagonal values exceeding min(width,height) clamp safely
 // to the map extent instead of throwing, matching TerrainViewProjection.
 {
     TerrainCamera wide=c;wide.span=20;wide.diagonal=10;
     const auto clamped=clampTerrainCameraWindow(4,5,wide);
     require(clamped.span==4 && clamped.diagonal==2);
     const TerrainViewProjection wideProj(4,5,wide);
     const auto wideVisits=traverseTerrain(4,5,3,wide,{},flags);
     require(wideVisits.size()==48);
     for(const auto& tile:wideVisits){
         const auto pt=wideProj.project(tile.column*32+16,tile.row*32+16,tile.layer*16);
         require(pt[0]==tile.anchorX && pt[1]==tile.anchorY+16);
     }
 }
 auto bad=c;bad.view=4;fails([&]{traverseTerrain(4,5,3,bad,{},flags);});
 bad=c;bad.span=0;fails([&]{traverseTerrain(4,5,3,bad,{},flags);});
 bad=c;bad.cutLevel=0;fails([&]{traverseTerrain(4,5,3,bad,{},flags);});
 bad=c;bad.f11=0x7fffffff;bad.f51=100;fails([&]{traverseTerrain(4,5,3,bad,{},flags);});
 fails([&]{traverseTerrain(0,5,3,c,{},flags);});fails([&]{traverseTerrain(4,5,3,c,{0,0,0,256},flags);});fails([&]{traverseTerrain(4,5,3,c,{},{});});
 std::cout<<"Terrain traversal wraps, layer/flag gates and "<<rejected<<" rejected domains\n";
}
