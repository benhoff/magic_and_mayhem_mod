#include "terrain_camera.hpp"
#include <algorithm>
#include <cstring>
#include <limits>
#include <stdexcept>
namespace mnm::reconstruction {
namespace {
void dimensions(std::uint32_t w,std::uint32_t h,std::uint32_t l=1){
 if(!w || !h || !l || w>128 || h>128 || l>32)throw std::invalid_argument("Camera dimensions");
}
std::int32_t checked(std::int64_t n){
 if(n<std::numeric_limits<std::int32_t>::min() || n>std::numeric_limits<std::int32_t>::max())throw std::overflow_error("Camera arithmetic");
 return static_cast<std::int32_t>(n);
}
void axis(std::int32_t& cell,std::int32_t& fraction,std::uint32_t extent,std::int32_t delta){
 const auto total=checked(std::int64_t(cell)*32+fraction+delta);
 // 4f7b50 uses floor division and normalizes exact negative multiples to zero remainder.
 const auto whole=total<0 ? (std::int64_t(total)-31)/32 : total/32;
 auto rem=total<0 ? 32-((-std::int64_t(total))%32) : total%32;
 if(rem==32)rem=0;
 cell=static_cast<std::int32_t>((whole%extent+extent)%extent);fraction=static_cast<std::int32_t>(rem);
}
}
void bindTerrainCamera(TerrainCamera& c,std::uint32_t w,std::uint32_t h,std::uint32_t l){
 dimensions(w,h,l);c.view=0;c.cutLevel=l;c.span=std::min(w,h);c.diagonal=c.span/2;
 // 4f7930 rebind preserves position, viewport and fractional offsets.
}
void setTerrainCameraViewport(TerrainCamera& c,TerrainViewport r){
 const auto w=checked(std::int64_t(r.right)-r.left),h=checked(std::int64_t(r.bottom)-r.top);
 if(w<=0 || h<=0)throw std::invalid_argument("Camera viewport");
 c.f11=r.left;c.f15=r.top;c.f51=w;c.f55=h;
}
TerrainViewport terrainTraversalViewport(TerrainViewport r){
 const auto w=checked(std::int64_t(r.right)-r.left),h=checked(std::int64_t(r.bottom)-r.top);
 if(w<=0 || h<=0)throw std::invalid_argument("Camera viewport");
 return {checked(std::int64_t(r.left)+32),checked(std::int64_t(r.top)+16),
         checked(std::int64_t(r.right)+32),checked(std::int64_t(r.bottom)+80)};
}
void expandTerrainCameraWindow(TerrainCamera& c,std::uint32_t w,std::uint32_t h,
 std::uint32_t l,TerrainViewport r){
 dimensions(w,h,l);
 const auto vpW=checked(std::int64_t(r.right)-r.left),vpH=checked(std::int64_t(r.bottom)-r.top);
 if(vpW<=0 || vpH<=0)throw std::invalid_argument("Camera viewport");
 const std::int64_t halfW=(std::int64_t(vpW)+1)/2+96;
 const std::int64_t halfH=(std::int64_t(vpH)+1)/2+80+std::int64_t(l)*16;
 const std::uint32_t neededDiagonal=std::uint32_t((halfW+63)/64+(halfH+31)/32+2);
 const std::uint32_t neededSpan=neededDiagonal*2u+1u;
 if(neededSpan>c.span)c.span=neededSpan;
 if(neededDiagonal>c.diagonal)c.diagonal=neededDiagonal;
 c=clampTerrainCameraWindow(w,h,c);
}
TerrainViewportFootprint terrainViewportFootprint(std::uint32_t w,std::uint32_t h,
 const TerrainCamera& c,TerrainViewport r){
 dimensions(w,h);
 if(c.view>3)throw std::invalid_argument("Camera orientation");
 const auto vpW=checked(std::int64_t(r.right)-r.left),vpH=checked(std::int64_t(r.bottom)-r.top);
 if(vpW<=0 || vpH<=0)throw std::invalid_argument("Camera viewport");
 const double cx=double(c.column)+double(c.f45)/32.0;
 const double cy=double(c.row)+double(c.f49)/32.0;
 const double halfW=double(vpW)*0.5;
 const double halfH=double(vpH)*0.5;
 const std::array<std::array<double,2>,4> screenOffsets{{
  {-halfW,-halfH},{halfW,-halfH},{halfW,halfH},{-halfW,halfH}
 }};
 TerrainViewportFootprint out{};
 out.minX=std::numeric_limits<double>::infinity();
 out.minY=std::numeric_limits<double>::infinity();
 out.maxX=-std::numeric_limits<double>::infinity();
 out.maxY=-std::numeric_limits<double>::infinity();
 for(std::size_t i=0;i<4;++i){
  const double sx=screenOffsets[i][0];
  const double sy=screenOffsets[i][1];
  const double du=(sy+0.5*sx)/32.0;
  const double dv=(sy-0.5*sx)/32.0;
  double dx=0.0,dy=0.0;
  switch(c.view){
  case 0:dx=du;dy=dv;break;
  case 1:dx=-dv;dy=du;break;
  case 2:dx=-du;dy=-dv;break;
  case 3:dx=dv;dy=-du;break;
  }
  const double cellX=std::clamp(cx+dx,0.0,double(w));
  const double cellY=std::clamp(cy+dy,0.0,double(h));
  out.corners[i]={cellX,cellY};
  out.minX=std::min(out.minX,cellX);
  out.minY=std::min(out.minY,cellY);
  out.maxX=std::max(out.maxX,cellX);
  out.maxY=std::max(out.maxY,cellY);
 }
 return out;
}
void setTerrainCameraPosition(TerrainCamera& c,std::uint32_t w,std::uint32_t h,std::uint32_t l,
 std::uint32_t x,std::uint32_t y,std::uint32_t z){
 dimensions(w,h,l);c.column=(x>>5)%w;c.row=(y>>5)%h;c.f41=std::min(z>>4,l-1);
 c.f45=x&31;c.f49=y&31;c.f4d=z&15;
}
void setTerrainCameraCellPosition(TerrainCamera& c,std::uint32_t w,std::uint32_t h,std::uint32_t l,
 std::int32_t x,std::int32_t y,std::int32_t z){
 setTerrainCameraPosition(c,w,h,l,std::uint32_t(x)<<5,std::uint32_t(y)<<5,std::uint32_t(z)<<4);
}
void followTerrainCamera(TerrainCamera& c,std::uint32_t w,std::uint32_t h,std::uint32_t l,
 std::optional<TerrainCameraFocus> focus){
 if(!focus)return;
 dimensions(w,h,l);
 const auto wrap=[](std::int32_t coordinate,std::uint32_t extent){
  const auto period=std::int32_t(extent*32);auto result=coordinate%period;
  if(result<0)result+=period;
  return std::uint32_t(result);
 };
 setTerrainCameraPosition(c,w,h,l,wrap(focus->x,w),wrap(focus->y,h),std::uint32_t(focus->z));
}
void scrollTerrainCameraAxes(TerrainCamera& c,std::uint32_t w,std::uint32_t h,std::int32_t x,std::int32_t y){
 dimensions(w,h);
 auto next=c;axis(next.column,next.f45,w,x);axis(next.row,next.f49,h,y);c=next;
}
void scrollTerrainCamera(TerrainCamera& c,std::uint32_t w,std::uint32_t h,std::int32_t x,std::int32_t y){
 dimensions(w,h);if(c.view>3)throw std::invalid_argument("Camera orientation");
 if(!x && !y)return;
 std::int64_t a=0,b=0;
 switch(c.view){case 0:a=std::int64_t(x)+y;b=std::int64_t(y)-x;break;
 case 1:a=std::int64_t(x)-y;b=std::int64_t(x)+y;break;
 case 2:a=-std::int64_t(x)-y;b=std::int64_t(x)-y;break;
 case 3:a=std::int64_t(y)-x;b=-std::int64_t(x)-y;break;}
 scrollTerrainCameraAxes(c,w,h,checked(a),checked(b));
}
void clampTerrainCamera(TerrainCamera& c,std::uint32_t w,std::uint32_t h){
 dimensions(w,h);
 const auto clamp=[](std::int32_t& cell,std::int32_t& fraction,std::uint32_t extent){
  if(cell>=std::int32_t(extent+5)){cell=std::int32_t(extent+5);fraction=0;}
  if(cell < -5){cell=-5;fraction=0;}
 };
 clamp(c.column,c.f45,w);clamp(c.row,c.f49,h);
}
void moveTerrainCameraCells(TerrainCamera& c,std::uint32_t w,std::uint32_t h,
 std::int32_t x,std::int32_t y){
 dimensions(w,h);auto next=c;
 const auto add=[](std::int32_t a,std::int32_t b){
  const auto bits=std::uint32_t(a)+std::uint32_t(b);std::int32_t value;
  std::memcpy(&value,&bits,sizeof(value));return value;
 };
 next.column=add(next.column,x);next.row=add(next.row,y);
 clampTerrainCamera(next,w,h);c=next;
}
}
