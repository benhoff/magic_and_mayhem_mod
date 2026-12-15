#include "terrain_lighting.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>
namespace mnm::reconstruction {
namespace {
// Finite integer subset of the original scaled CRT hypot path (0059d646).
// Preserve double stores around extended products; integer boundaries matter.
int truncatedDistance(int a,int b){
 const auto scale=double(std::max(std::abs(a),std::abs(b)));if(scale==0)return 0;
 const double x=std::abs(a)/scale,y=std::abs(b)/scale;
 const double sum=double(static_cast<long double>(x)*x+static_cast<long double>(y)*y);
 const double root=std::sqrt(sum);
 const double distance=double(static_cast<long double>(root)*scale);
 return int(distance);
}
}
TerrainLightingConfig applyTerrainLighting(TerrainLightingConfig c,std::optional<int> ambient,std::optional<int> ramp){
 if(ambient)c.ambient=-std::clamp(*ambient,-127,127);
 if(ramp)c.ramp=std::clamp(*ramp,-127,127);
 return c;
}
TerrainLightField::TerrainLightField(unsigned width,unsigned height,unsigned layers,TerrainLightingConfig c):width_(width),height_(height),mapLayers_(layers),config_(c){
 if(!width || !height || !layers || width>128 || height>128 || layers>32 || c.ambient< -127 || c.ambient>127 || c.ramp< -127 || c.ramp>127 || c.singleCell< -128 || c.singleCell>127)throw std::invalid_argument("Unsupported terrain light field configuration");
 const auto count=std::size_t(width)*height*((layers+1)/2);
 for(auto& buffer:buffers_)buffer.assign(count,-127);
 auto kernels=std::make_shared<std::array<std::vector<std::int8_t>,18>>();
 // Size-one kernel is inherited storage in the original. Owned native default
 // is zero; explicit signed-byte input can preserve an observed inherited value.
 (*kernels)[1]={std::int8_t(c.singleCell)};
 // The original truncates the first 2D distance before forming the 3D distance.
 for(unsigned n=2;n<=17;++n){auto& kernel=(*kernels)[n];kernel.resize(n*n*n);
  for(unsigned z=0;z<n;++z)for(unsigned y=0;y<n;++y)for(unsigned x=0;x<n;++x){
   const auto a=int(x)*c.ramp,b=int(y)*c.ramp,d=int(z)*c.ramp;
   const auto plane=truncatedDistance(a,b);
   const auto distance=truncatedDistance(plane,d);
   kernel[(z*n+y)*n+x]=std::int8_t(-std::clamp(distance+127-c.ramp*int(n),0,127));
  }
 }
 kernels_=std::move(kernels);
}
void TerrainLightField::validateSource(TerrainLightSource s) const{
 if(s.column>=width_ || s.row>=height_ || s.layer>=mapLayers_ || s.size<1 || s.size>17 || width_<s.size || height_<s.size)
  throw std::invalid_argument("Unsupported terrain light source bounds/size");
}
void TerrainLightField::stampBatch(const std::vector<TerrainLightSource>& sources){
 for(const auto& source:sources)validateSource(source);
 for(const auto& source:sources)stamp(source);
}
void TerrainLightField::stamp(TerrainLightSource s){
 validateSource(s);
 const auto wrap=[](int v,unsigned limit){if(v<0)v+=int(limit);else if(v>=int(limit))v-=int(limit);return unsigned(v);};
 const auto n=s.size;
 const auto& kernel=(*kernels_)[n];
 auto* b3=buffers_[3].data();
 auto* b4=buffers_[4].data();
 const int ambient=config_.ambient;
 const int zCenter=int(s.layer/2);
 const int yCenter=int(s.row);
 const int xCenter=int(s.column);
 const unsigned w=width_,h=height_,planeSize=w*h;
 unsigned xPos[17],xNeg[17];
 for(unsigned dx=0;dx<n;++dx){
  xPos[dx]=wrap(xCenter+int(dx),w);
  xNeg[dx]=wrap(xCenter-int(dx),w);
 }
 for(unsigned dz=0;dz<n;++dz){
  int zList[2];unsigned zCount=0;
  const int zp=zCenter+int(dz);
  if(zp>=0 && 2*zp<int(mapLayers_))zList[zCount++]=zp;
  if(dz){const int zn=zCenter-int(dz);if(zn>=0 && 2*zn<int(mapLayers_))zList[zCount++]=zn;}
  if(!zCount)continue;
  const std::int8_t* kPlane=kernel.data()+dz*n*n;
  for(unsigned dy=0;dy<n;++dy){
   unsigned yList[2];unsigned yCount=0;
   yList[yCount++]=wrap(yCenter+int(dy),h);
   if(dy)yList[yCount++]=wrap(yCenter-int(dy),h);
   const std::int8_t* kRow=kPlane+dy*n;
   for(unsigned zi=0;zi<zCount;++zi){
    const std::size_t zOff=std::size_t(zList[zi])*planeSize;
    for(unsigned yi=0;yi<yCount;++yi){
     const std::size_t rowOff=zOff+std::size_t(yList[yi])*w;
     auto* r3=b3+rowOff;
     auto* r4=b4+rowOff;
     const auto v0=kRow[0];
     const auto a0=std::int8_t(std::min(int(v0),ambient));
     const unsigned x0=xPos[0];
     if(v0>r3[x0])r3[x0]=v0;
     if(a0>r4[x0])r4[x0]=a0;
     for(unsigned dx=1;dx<n;++dx){
      const auto v=kRow[dx];
      const auto a=std::int8_t(std::min(int(v),ambient));
      const unsigned xp=xPos[dx],xn=xNeg[dx];
      if(v>r3[xp])r3[xp]=v;
      if(a>r4[xp])r4[xp]=a;
      if(v>r3[xn])r3[xn]=v;
      if(a>r4[xn])r4[xn]=a;
     }
    }
   }
  }
 }
}
void TerrainLightField::stampStatic(TerrainLightSource s){
 validateSource(s);
 const auto wrap=[](int v,unsigned limit){if(v<0)v+=int(limit);else if(v>=int(limit))v-=int(limit);return unsigned(v);};
 const auto n=s.size;
 const auto& kernel=(*kernels_)[n];
 auto* b1=buffers_[1].data();
 const int zCenter=int(s.layer/2);
 const int yCenter=int(s.row);
 const int xCenter=int(s.column);
 const unsigned w=width_,h=height_,planeSize=w*h;
 unsigned xPos[17],xNeg[17];
 for(unsigned dx=0;dx<n;++dx){
  xPos[dx]=wrap(xCenter+int(dx),w);
  xNeg[dx]=wrap(xCenter-int(dx),w);
 }
 const auto addCell=[](std::int8_t& cell,int delta){
  int v=int(cell)+delta;
  if(v<-127)v=-127;else if(v>0)v=0;
  cell=std::int8_t(v);
 };
 for(unsigned dz=0;dz<n;++dz){
  int zList[2];unsigned zCount=0;
  const int zp=zCenter+int(dz);
  if(zp>=0 && 2*zp<int(mapLayers_))zList[zCount++]=zp;
  if(dz){const int zn=zCenter-int(dz);if(zn>=0 && 2*zn<int(mapLayers_))zList[zCount++]=zn;}
  if(!zCount)continue;
  const std::int8_t* kPlane=kernel.data()+dz*n*n;
  for(unsigned dy=0;dy<n;++dy){
   const unsigned yp=wrap(yCenter+int(dy),h);
   const unsigned yn=wrap(yCenter-int(dy),h);
   const std::int8_t* kRow=kPlane+dy*n;
   for(unsigned zi=0;zi<zCount;++zi){
    const std::size_t zOff=std::size_t(zList[zi])*planeSize;
    auto* rp=b1+zOff+std::size_t(yp)*w;
    auto* rn=b1+zOff+std::size_t(yn)*w;
    // Original always adds the two diagonal signs, aliasing twice at dx=dy=0.
    // Cross signs require both dx and dy nonzero; negative Z excludes dz=0.
    const int d0=int(kRow[0])+127;
    addCell(rp[xPos[0]],d0);
    addCell(rn[xNeg[0]],d0);
    for(unsigned dx=1;dx<n;++dx){
     const int d=int(kRow[dx])+127;
     const unsigned xp=xPos[dx],xn=xNeg[dx];
     addCell(rp[xp],d);
     addCell(rn[xn],d);
     if(dy){
      addCell(rn[xp],d);
      addCell(rp[xn],d);
     }
    }
   }
  }
 }
}
void TerrainLightField::restoreBuffers(const std::array<std::vector<std::int8_t>,5>& buffers){
 for(const auto& b:buffers)if(b.size()!=buffers_[0].size())throw std::invalid_argument("Terrain light capture buffer extent");
 auto candidate=buffers;buffers_.swap(candidate);
}
void TerrainLightField::publish(){buffers_[0]=buffers_[3];}
std::int8_t TerrainLightField::at(unsigned x,unsigned y,unsigned z) const{
 if(x>=width_ || y>=height_ || z>=mapLayers_)throw std::out_of_range("Terrain light cell outside field");
 return buffers_[0][(std::size_t(z/2)*height_+y)*width_+x];
}
}
