#include "terrain_camera.hpp"
#include <iostream>
#include <stdexcept>
#include <limits>
#include <tuple>
using namespace mnm::reconstruction;
void check(bool b){if(!b)throw std::runtime_error("Camera test mismatch");}
static auto fields(const TerrainCamera& c){return std::tie(c.view,c.span,c.diagonal,c.cutLevel,c.mode,c.column,c.row,c.f11,c.f15,c.f41,c.f45,c.f49,c.f4d,c.f51,c.f55,c.wrapColumnPriority,c.wrapRowPriority,c.specialLayer);}
int main()try{
 TerrainCamera c;c.column=7;c.f45=19;c.mode=1;bindTerrainCamera(c,40,28,9);
 check(c.span==28 && c.diagonal==14 && c.cutLevel==9 && c.column==7 && c.f45==19 && c.mode==1);
 setTerrainCameraViewport(c,{-1,-3,512,256});check(c.f51==513 && c.f55==259);
 setTerrainCameraPosition(c,40,28,9,40*32+31,28*32+15,999);check(c.column==0 && c.row==0 && c.f45==31 && c.f49==15 && c.f41==8 && c.f4d==7);
 for(unsigned view=0;view<4;++view){c.view=view;setTerrainCameraPosition(c,40,28,9,0,0,0);scrollTerrainCamera(c,40,28,-32,0);
  const int expectedX[]={39,39,1,1},expectedY[]={1,27,27,1};check(c.column==expectedX[view] && c.row==expectedY[view] && c.f45==0 && c.f49==0);
 }
 bool rejected=false;try{bindTerrainCamera(c,0,40,9);}catch(const std::invalid_argument&){rejected=true;}check(rejected);
 c.view=0;auto before=c;rejected=false;try{scrollTerrainCamera(c,40,28,std::numeric_limits<int>::max(),std::numeric_limits<int>::max());}catch(const std::overflow_error&){rejected=true;}check(rejected && c.column==before.column && c.f45==before.f45);
 c.column=45;c.row=-5;c.f45=17;c.f49=23;clampTerrainCamera(c,40,28);
 check(c.column==45 && c.f45==0 && c.row==-5 && c.f49==23);
 c.column=44;c.row=-6;c.f45=17;c.f49=23;clampTerrainCamera(c,40,28);
 check(c.column==44 && c.f45==17 && c.row==-5 && c.f49==0);
 c.column=std::numeric_limits<int>::max();c.row=0;c.f45=19;c.f49=7;
 moveTerrainCameraCells(c,40,28,1,-1);check(c.column==-5 && c.f45==0 && c.row==-1 && c.f49==7);
 before=c;rejected=false;try{moveTerrainCameraCells(c,0,28,1,1);}catch(const std::invalid_argument&){rejected=true;}
 check(rejected && c.column==before.column && c.row==before.row && c.f45==before.f45);
 // The direct helper ignores view and normalizes even a zero displacement.
 c.view=99;c.column=-1;c.row=-2;c.f45=32;c.f49=-1;
 scrollTerrainCameraAxes(c,40,28,0,0);
 check(c.view==99 && c.column==0 && c.row==25 && c.f45==0 && c.f49==31);
 c.column=1;c.row=1;c.f45=3;c.f49=7;before=c;rejected=false;
 try{scrollTerrainCameraAxes(c,40,28,1,std::numeric_limits<int>::max());}catch(const std::overflow_error&){rejected=true;}
 check(rejected && fields(c)==fields(before));
 rejected=false;try{scrollTerrainCameraAxes(c,0,28,0,0);}catch(const std::invalid_argument&){rejected=true;}
 check(rejected && fields(c)==fields(before));
 for(const auto viewport: {TerrainViewport{0,0,0,1},TerrainViewport{0,2,1,1},
                         TerrainViewport{std::numeric_limits<int>::min(),0,std::numeric_limits<int>::max(),1}}){
  rejected=false;try{setTerrainCameraViewport(c,viewport);}catch(const std::exception&){rejected=true;}
  check(rejected && fields(c)==fields(before));
 }
 c=TerrainCamera{};setTerrainCameraCellPosition(c,40,28,9,-1,29,-1);
 check(c.column==std::uint32_t(0x7ffffff)%40 && c.row==1 && c.f41==8 && c.f4d==0);
 followTerrainCamera(c,40,28,9,TerrainCameraFocus{-1,-897,-1});
 check(c.column==39 && c.row==27 && c.f45==31 && c.f49==31 && c.f41==8 && c.f4d==15);
 before=c;followTerrainCamera(c,0,0,0,{});check(c.column==before.column && c.f45==before.f45);
 rejected=false;try{followTerrainCamera(c,0,28,9,TerrainCameraFocus{});}catch(const std::invalid_argument&){rejected=true;}
 check(rejected && c.column==before.column && c.row==before.row && c.f45==before.f45);
 // Native expanded traversal window & margins for wide/4K viewports and small maps.
 {
  const auto tv=terrainTraversalViewport({0,0,1920,1080});
  check(tv.left==32 && tv.top==16 && tv.right==1952 && tv.bottom==1160);
  TerrainCamera hd;hd.span=20;hd.diagonal=10;
  expandTerrainCameraWindow(hd,128,128,12,{0,0,1920,1080});
  check(hd.span>20 && hd.span<=128 && hd.diagonal>10 && hd.diagonal<=64);
  TerrainCamera uhd;uhd.span=20;uhd.diagonal=10;
  expandTerrainCameraWindow(uhd,128,128,12,{0,0,3840,2160});
  check(uhd.span==128 && uhd.diagonal==64);
  TerrainCamera smallMap;smallMap.span=20;smallMap.diagonal=10;
  expandTerrainCameraWindow(smallMap,32,32,8,{0,0,1920,1080});
  check(smallMap.span==32 && smallMap.diagonal==16);
  // Visible world footprint scales dynamically with viewport size across all 4 orientations.
  for(unsigned view=0;view<4;++view){
   TerrainCamera cam;cam.view=view;cam.column=64;cam.row=64;cam.f45=0;cam.f49=0;
   const auto fp640=terrainViewportFootprint(128,128,cam,{0,0,640,480});
   const auto fp1920=terrainViewportFootprint(128,128,cam,{0,0,1920,1080});
   const auto fp4k=terrainViewportFootprint(128,128,cam,{0,0,3840,2160});
   const double w640=fp640.maxX-fp640.minX, h640=fp640.maxY-fp640.minY;
   const double w1920=fp1920.maxX-fp1920.minX, h1920=fp1920.maxY-fp1920.minY;
   const double w4k=fp4k.maxX-fp4k.minX, h4k=fp4k.maxY-fp4k.minY;
   check(w640>10.0 && h640>10.0);
   check(w1920>w640*2.4 && h1920>h640*2.4);
   check(w4k>w1920*1.8 && h4k>h1920*1.8);
   // Clamping on a compact map never produces out-of-bounds corners.
   TerrainCamera smallCam;smallCam.view=view;smallCam.column=16;smallCam.row=16;
   const auto fpSmall=terrainViewportFootprint(32,32,smallCam,{0,0,3840,2160});
   for(const auto& corner:fpSmall.corners){
    check(corner[0]>=0.0 && corner[0]<=32.0 && corner[1]>=0.0 && corner[1]<=32.0);
   }
  }
 }
 std::cout<<"Camera setter boundaries passed\n";
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
