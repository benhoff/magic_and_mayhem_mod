#pragma once
#include "terrain_submission.hpp"
#include <algorithm>
#include <array>
#include <functional>
#include <limits>
#include <stdexcept>
#include <string>
namespace mnm::reconstruction {
namespace detail {
inline std::int32_t narrowTerrainCoord(std::int64_t n){
    if(n<std::numeric_limits<std::int32_t>::min() || n>std::numeric_limits<std::int32_t>::max())
        throw std::out_of_range("Terrain traversal arithmetic overflow");
    return std::int32_t(n);
}
}
// Decoded annotations of the pinned camera receiver; never a wire layout.
struct TerrainCamera {
    std::uint32_t view=0,span=20,diagonal=10,cutLevel=1,mode=0;
    std::int32_t column=0,row=0;
    std::int32_t f11=256,f15=0,f41=20,f45=0,f49=0,f4d=0,f51=0,f55=0;
    std::int32_t wrapColumnPriority=0,wrapRowPriority=0;
    std::uint32_t specialLayer=0xffffffffu;
};
struct TerrainViewport {std::int32_t left=0,top=0,right=512,bottom=256;};
// Fine-coordinate projection in the terrain traversal's wrapped view window.
// Owns the camera transform so a frame can project many committed poses.
class TerrainViewProjection {
public:
    TerrainViewProjection(std::uint32_t width, std::uint32_t height,
                          const TerrainCamera&);
    std::array<std::int32_t,2> origin() const { return origin_; }
    std::array<std::int32_t,2> startCell() const { return start_; }
    std::array<std::int32_t,2> project(std::int32_t x, std::int32_t y,
                                      std::int32_t z) const;

private:
    std::array<std::int32_t,2> origin_, start_;
    std::int32_t periodX_, periodY_;
    std::uint32_t view_;
};
struct TerrainVisit {
    std::uint32_t column=0,row=0,layer=0;
    std::int32_t anchorX=0,anchorY=0,priority=0;
    std::uint32_t cell=0; // Selected physical grid index may differ at recovered boundary carries.
};
// Clamp an expanded camera traversal window safely to the map extent so wide
// viewports on smaller maps never throw or wrap-duplicate cells.
inline TerrainCamera clampTerrainCameraWindow(std::uint32_t width,
                                              std::uint32_t height,
                                              TerrainCamera c) {
    const std::uint32_t maxExtent = std::min(width, height);
    if (c.span > maxExtent) {
        c.span = maxExtent;
        if (c.diagonal > maxExtent / 2)
            c.diagonal = maxExtent / 2;
    } else if (c.diagonal > maxExtent) {
        c.diagonal = maxExtent;
    }
    return c;
}
// Reusable-buffer, inline-callable traversal avoiding std::function overhead and
// per-frame vector allocations while preserving exact order and error checks.
template<class Flags>
void traverseTerrainInto(std::uint32_t width,std::uint32_t height,
    std::uint32_t layers,const TerrainCamera& inputCamera,TerrainViewport v,
    const Flags& flags,std::vector<TerrainVisit>& result){
    result.clear();
    if(inputCamera.view>3 || !width || !height || !layers || width>128 || height>128 || layers>32 ||
       !inputCamera.span ||
       inputCamera.column<0 || inputCamera.column>=int(width) || inputCamera.row<0 || inputCamera.row>=int(height) ||
       !inputCamera.cutLevel || inputCamera.cutLevel>layers || inputCamera.mode>1 || v.left>=v.right || v.top>=v.bottom)
        throw std::invalid_argument("Unsupported terrain camera/grid domain");
    const TerrainCamera c = clampTerrainCameraWindow(width, height, inputCamera);
    const TerrainViewProjection projection(width,height,c);
    const auto [originX,originY] = projection.origin();
    const auto [startX,startY] = projection.startCell();
    const auto marginX=detail::narrowTerrainCoord(std::int64_t(v.left)-64);
    const auto marginY=detail::narrowTerrainCoord(std::int64_t(v.top)-48);
    for(unsigned z=0;z<(c.view==0?layers:c.cutLevel);++z){
        if(c.mode==0 && z>c.cutLevel)continue; // Original inclusive cut in this orientation.
        if(c.view!=0){
            // The rotated routines retain a physical pointer independently of
            // depth coordinates. Keep that distinction at their boundary carries.
            std::int64_t cell=(std::int64_t(z)*height+startY)*width+startX;
            std::int64_t mx=startX,my=startY,priority=0;
            const auto plane=std::int64_t(width)*height;
            const bool vertical=c.view!=2;const int direction=c.view==1?1:-1;
            const auto step=[&](std::int64_t n,bool reverse,bool clipped){
                const int sign=reverse?-direction:direction;
                auto& coord=vertical?my:mx;
                const std::int64_t extent=vertical?height:width;
                if(vertical && reverse && n>=height)throw std::out_of_range("Rotated row lookup exceeds recovered table");
                const auto stride=vertical?((clipped && n>=height)?height:width):1;
                coord+=sign*n;cell+=sign*n*stride;
                if((sign>0 && coord>=extent) || (sign<0 && coord<0)){
                    coord-=sign*extent;cell-=sign*(vertical?plane:width);
                    priority+=(reverse?-1:1)*std::int64_t(vertical?c.wrapRowPriority:c.wrapColumnPriority);
                }
            };
            for(unsigned r=0;r<c.span;++r){
                auto x=detail::narrowTerrainCoord(std::int64_t(originX)-32*r);
                auto y=detail::narrowTerrainCoord(std::int64_t(originY)+16*r-16*z);
                std::int64_t col=0;
                const auto skip=[&](std::int64_t n){step(n,false,true);col+=n;x=detail::narrowTerrainCoord(std::int64_t(x)+32*n);y=detail::narrowTerrainCoord(std::int64_t(y)+16*n);};
                if(x<=marginX)skip((std::int64_t(marginX)-x)/32+1);
                if(y<=marginY)skip((std::int64_t(marginY)-y)/16+1);
                if(col>=c.span){step(col-c.span,true,false);col=c.span;}
                else if(x<v.right && y<v.bottom){
                    // Unlike view zero, once a row starts it runs to span even
                    // beyond the right/bottom viewport edges.
                    for(;col<c.span;++col,x=detail::narrowTerrainCoord(std::int64_t(x)+32),y=detail::narrowTerrainCoord(std::int64_t(y)+16)){
                        if(cell<0 || cell>=plane*layers || mx<0 || mx>width || my<0 || my>=height)
                            throw std::out_of_range("Rotated traversal exceeds owned grid/coordinate domain: view="+std::to_string(c.view)+" layer="+std::to_string(z)+" row="+std::to_string(r)+" col="+std::to_string(col)+" cell="+std::to_string(cell)+" mx="+std::to_string(mx)+" my="+std::to_string(my));
                        const auto f=flags(unsigned(cell%width),unsigned((cell/width)%height),unsigned(cell/plane));
                        if(!(f[1]&0x4000) && (z==c.specialLayer || !(f[0]&0x80)))
                            result.push_back({unsigned(mx),unsigned(my),z,x,y,detail::narrowTerrainCoord(priority),unsigned(cell)});
                        step(1,false,false);
                    }
                }
                if(col<c.span)step(c.span-col,false,false);
                // Secondary row advance + primary reset. View two uses a
                // strict >width comparison, preserving column==width carry.
                if(c.view==1){
                    if(--mx<0){mx+=width;cell+=width;priority+=c.wrapColumnPriority;}
                    my-=c.span;cell-=1+std::int64_t(width)*c.span;
                    if(my<0){my+=height;cell+=plane;priority-=c.wrapRowPriority;}
                }else if(c.view==2){
                    if(--my<0){my+=height;cell+=plane;priority+=c.wrapRowPriority;}
                    mx+=c.span;cell+=std::int64_t(c.span)-width;
                    if(mx>width){mx-=width;cell-=width;priority-=c.wrapColumnPriority;}
                }else{
                    if(++mx>=width){mx-=width;cell-=width;priority+=c.wrapColumnPriority;}
                    my+=c.span;cell+=1+std::int64_t(width)*c.span;
                    if(my>=height){my-=height;cell-=plane;priority-=c.wrapRowPriority;}
                }
            }
            continue;
        }
        const std::uint32_t layerBase=z*height;
        for(unsigned r=0;r<c.span;++r){
            auto x=detail::narrowTerrainCoord(std::int64_t(originX)-32*r);
            auto y=detail::narrowTerrainCoord(std::int64_t(originY)+16*r-16*z);
            std::int64_t skip=0;
            if(x<=marginX){const auto n=(std::int64_t(marginX)-x)/32;skip+=n;x=detail::narrowTerrainCoord(x+32*n);y=detail::narrowTerrainCoord(y+16*n);}
            if(y<=marginY){const auto n=(std::int64_t(marginY)-y)/16;skip+=n;x=detail::narrowTerrainCoord(x+32*n);y=detail::narrowTerrainCoord(y+16*n);}
            if(skip>=c.span || x>=v.right || y>=v.bottom)continue;
            const auto end=std::min<std::int64_t>({c.span,skip+(std::int64_t(v.right)-x+32)/32,skip+(std::int64_t(v.bottom)-y+16)/16});
            const std::int64_t unwrappedY=startY+r;
            const auto my=unsigned(unwrappedY<height?unwrappedY:unwrappedY%height);
            const auto rowPriority=std::int64_t(unwrappedY/height)*c.wrapRowPriority;
            const std::uint32_t rowBase=(layerBase+my)*width;
            for(auto col=skip;col<end;++col,x=detail::narrowTerrainCoord(std::int64_t(x)+32),y=detail::narrowTerrainCoord(std::int64_t(y)+16)){
                const std::int64_t unwrappedX=startX+col;
                const auto mx=unsigned(unwrappedX<width?unwrappedX:unwrappedX%width);
                const auto f=flags(mx,my,z);
                if((f[1]&0x4000) || (z!=c.specialLayer && (f[0]&0x80)))continue;
                const auto priority=detail::narrowTerrainCoord((unwrappedX/width)*c.wrapColumnPriority+rowPriority);
                result.push_back({mx,my,z,x,y,priority,rowBase+mx});
            }
        }
    }
}
// Selected four-orientation traversal. Callback addresses the physical cell;
// visit coordinates retain the original depth/light annotations and order.
std::vector<TerrainVisit> traverseTerrain(std::uint32_t width,std::uint32_t height,
    std::uint32_t layers,const TerrainCamera&,TerrainViewport,
    const std::function<std::array<std::uint16_t,2>(std::uint32_t,std::uint32_t,std::uint32_t)>& flags);
// Snapshot overload for native consumers. Flags are physical-cell, layer/row/column
// ordered owned values; no callback, original pointer or deferred reference escapes.
std::vector<TerrainVisit> traverseOwnedTerrain(std::uint32_t width,std::uint32_t height,
    std::uint32_t layers,const TerrainCamera&,TerrainViewport,
    const std::vector<std::array<std::uint16_t,2>>& flags);
}
