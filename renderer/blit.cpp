#include "dib.hpp"
#include "isolated_renderer.hpp"
#include "blit.hpp"
#include "surface_copy.hpp"
#include "known_pixels.hpp"
#include <QGuiApplication>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFunctions_3_3_Core>
#include <QOpenGLVersionFunctionsFactory>
#include <QOpenGLShaderProgram>
#include <QSurfaceFormat>
#include <QThread>
#include <QPointer>
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <stdexcept>

namespace mnm::render {
void validate(const Blit& c){
    if(c.bits!=8 && c.bits!=16 && c.bits!=24 && c.bits!=32)
        throw std::runtime_error("Unsupported native pixel size");
    const auto maximum=c.bits==32?UINT32_MAX:((std::uint32_t{1}<<c.bits)-1);
    const auto image=[maximum](const Image& i,int limit){
        if(i.width<1 || i.height<1 || i.width>limit || i.height>limit ||
           i.pixels.size()!=std::size_t(i.width)*std::size_t(i.height))
            throw std::runtime_error("Invalid surface dimensions or pixel count");
        if(std::any_of(i.pixels.begin(),i.pixels.end(),[maximum](auto p){return p>maximum;}))
            throw std::runtime_error("Native pixel exceeds its format");
    };
    image(c.source,256);image(c.destination,4096);
    const auto r=c.sourceRect;
    if(r.left<0 || r.top<0 || r.right<=r.left || r.bottom<=r.top ||
       r.right>c.source.width || r.bottom>c.source.height)
        throw std::runtime_error("Source rectangle is out of bounds");
    if(c.destinationX<0 || c.destinationY<0 || c.destinationX>c.destination.width-(r.right-r.left) ||
       c.destinationY>c.destination.height-(r.bottom-r.top))
        throw std::runtime_error("Destination rectangle is out of bounds");
    if(c.sourceKey && *c.sourceKey>maximum)throw std::runtime_error("Source key exceeds its format");
}
namespace {
// Preserve the caller's context; the blitter never changes viewport GL state.
struct Current {
    QOpenGLContext& context;
    QOpenGLContext* previous=nullptr;
    QSurface* surface=nullptr;
    bool switched=false;
    Current(QOpenGLContext& context,QOffscreenSurface* target,bool assumeCurrent=false):context(context){
        if(assumeCurrent)return;
        previous=QOpenGLContext::currentContext();
        surface=previous?previous->surface():nullptr;
        if(!context.isValid() || !target || !target->isValid())
            throw GraphicsFailure("OpenGL offscreen target is unavailable");
        if(previous==&context && surface==target)return;
        if(!context.makeCurrent(target))throw GraphicsFailure("Cannot make the OpenGL context current");
        switched=true;
    }
    ~Current(){if(switched){if(previous && surface)previous->makeCurrent(surface);else context.doneCurrent();}}
};
constexpr auto vertexSource=R"(#version 330 core
void main(){
    vec2 p[3]=vec2[3](vec2(-1,-1),vec2(3,-1),vec2(-1,3));
    gl_Position=vec4(p[gl_VertexID],0,1);
})";
// Resolve the row-major dependency chain from one immutable piece snapshot.
constexpr auto keyedChainSource=R"(#version 330 core
uniform usampler2D pixels;
uniform ivec2 size, destinationOrigin, delta;
uniform uint sourceKey, keyMask;
layout(location=0) out uint result;
void main(){
    ivec2 at=ivec2(gl_FragCoord.xy)-destinationOrigin;
    int steps=0;
    if(delta.y>0 || (delta.y==0 && delta.x>0)){
        steps=4096;
        if(delta.x>0)steps=min(steps,at.x/delta.x);
        if(delta.x<0)steps=min(steps,(size.x-1-at.x)/(-delta.x));
        if(delta.y>0)steps=min(steps,at.y/delta.y);
    }
    ivec2 root=at-steps*delta;
    for(int i=0;i<=steps;++i){
        uint word=texelFetch(pixels,root+i*delta,0).r;
        if((word&keyMask)!=sourceKey){result=word;return;}
    }
    discard;
})";
constexpr auto copyVertexSource=R"(#version 330 core
layout(location=0) in ivec4 rectangle;
layout(location=1) in ivec2 sourcePoint;
layout(location=2) in int paletteRow;
flat out int paletteIndex;
uniform ivec2 canvasSize;
flat out ivec2 sourceOrigin;
flat out ivec2 destinationOrigin;
void main(){
    vec2 corners[6]=vec2[6](vec2(0,0),vec2(1,0),vec2(0,1),vec2(0,1),vec2(1,0),vec2(1,1));
    vec2 position=vec2(rectangle.xy)+corners[gl_VertexID]*vec2(rectangle.zw);
    gl_Position=vec4(position/vec2(canvasSize)*2.0-1.0,0,1);
    sourceOrigin=sourcePoint;destinationOrigin=rectangle.xy;paletteIndex=paletteRow;
})";
constexpr auto tileQuadVertexSource=R"(#version 330 core
layout(location=0) in ivec4 tileRect;
uniform ivec2 canvasSize;
void main(){
    vec2 corners[6]=vec2[6](vec2(0,0),vec2(1,0),vec2(0,1),vec2(0,1),vec2(1,0),vec2(1,1));
    vec2 position=vec2(tileRect.xy)+corners[gl_VertexID]*vec2(tileRect.zw);
    gl_Position=vec4(position/vec2(canvasSize)*2.0-1.0,0,1);
})";
constexpr auto blendFragmentSource=R"(#version 330 core
uniform usampler2D sourcePixels,sourceMask,oldPixels,batchPalettes;
uniform isamplerBuffer blendCommands;
uniform usamplerBuffer tileHeads,tileReferences;
uniform ivec2 tileOrigin;
uniform int tileColumns;
uniform uint blendMask;
layout(location=0) out uint nativePixel;
void main(){
    ivec2 destination=ivec2(gl_FragCoord.xy);
    ivec2 tileCoord=destination/32-tileOrigin;
    int tile=tileCoord.y*tileColumns+tileCoord.x;
    uvec2 head=texelFetch(tileHeads,tile).rg;
    if(head.y==0u)discard;
    uint d=texelFetch(oldPixels,destination,0).r,m=blendMask;
    bool written=false;
    for(uint i=0u;i<head.y;++i){
        int command=int(texelFetch(tileReferences,int(head.x+i)).r);
        ivec4 r=texelFetch(blendCommands,command*2),source=texelFetch(blendCommands,command*2+1);
        ivec2 at=destination-r.xy;
        if(any(lessThan(at,ivec2(0)))||any(greaterThanEqual(at,r.zw)))continue;
        if(source.z==6){
            uvec3 ch=uvec3(d>>11u,(d>>5u)&63u,d&31u);
            uvec3 addC=uvec3(uint(source.x),uint(source.y),uint(source.w));
            ch=min((ch+addC)&uvec3(65535u),uvec3(31u,63u,31u));
            d=(ch.x<<11u)|(ch.y<<5u)|ch.z;
            written=true;
            continue;
        }
        at+=source.xy;
        if(texelFetch(sourceMask,at,0).r==0u)continue;
        uint s=texelFetch(sourcePixels,at,0).r;
        if(source.w>=0)s=texelFetch(batchPalettes,ivec2(int(s),source.w),0).r;
        if(source.z==0)d=s;
        else if(source.z==1)d=((s>>1u)&m)+((d>>1u)&m);
        else if(source.z==2){uint h=(d>>1u)&m;d=h+((h>>1u)&m)+((s>>2u)&(m>>1u)&m);}
        else if(source.z==4){uint h=(s>>1u)&m;d=h+((h>>1u)&m)+((d>>2u)&(m>>1u)&m);}
        else{uvec3 a=uvec3(s>>11u,(s>>5u)&63u,s&31u),b=uvec3(d>>11u,(d>>5u)&63u,d&31u);
            uvec3 c=min(a+b,uvec3(31u,63u,31u));d=(c.x<<11u)|(c.y<<5u)|c.z;}
        written=true;
    }
    if(!written)discard;
    nativePixel=d;
})";
constexpr auto fragmentSource=R"(#version 330 core
uniform usampler2D sourcePixels;
uniform bool indexedSource;
uniform uint spritePalette[256];
uniform usampler2D sourceMask;
uniform bool hasMask;
uniform ivec2 sourceOrigin;
uniform ivec2 destinationOrigin;
uniform bool hasKey;
uniform uint sourceKey;
uniform uint keyMask;
layout(location=0) out uint nativePixel;
void main(){
    ivec2 at=ivec2(gl_FragCoord.xy)-destinationOrigin+sourceOrigin;
    if(hasMask && texelFetch(sourceMask,at,0).r==0u)discard;
    uint pixel=texelFetch(sourcePixels,at,0).r;
    if(indexedSource)pixel=spritePalette[pixel];
    if(hasKey && (pixel&keyMask)==sourceKey)discard;
    nativePixel=pixel;
})";
}
namespace {
constexpr auto compositeSource=R"(#version 330 core
uniform usampler2D sourcePixels;
uniform bool indexedSource;
uniform uint spritePalette[256];
uniform usampler2D sourceMask;
uniform usampler2D oldPixels;
uniform ivec2 oldOrigin;
uniform ivec2 sourceOrigin;
uniform ivec2 destinationOrigin;
uniform int mode;
uniform uint blendMask;
uniform uvec3 additiveChannels;
uniform int rowOffsets[16];
uniform int rowPeriod;
uniform int destinationStride;
uniform int destinationHeight;
layout(location=0) out uint nativePixel;
void main(){
    ivec2 destination=ivec2(gl_FragCoord.xy);
    if(mode==6){
        uint d=texelFetch(oldPixels,destination-oldOrigin,0).r;
        uvec3 channels=uvec3(d>>11u,(d>>5u)&63u,d&31u);
        channels=min((channels+additiveChannels)&uvec3(65535u),uvec3(31u,63u,31u));
        nativePixel=(channels.x<<11u)|(channels.y<<5u)|channels.z;return;
    }
    ivec2 at=destination-destinationOrigin+sourceOrigin;
    uint coverage=texelFetch(sourceMask,at,0).r;
    if(coverage==0u||(mode==8&&(coverage&2u)==0u))discard;
    uint s=texelFetch(sourcePixels,at,0).r;
    if(indexedSource)s=spritePalette[s];
    uint d=texelFetch(oldPixels,destination-oldOrigin,0).r;
    uint m=blendMask;
    if(mode==8){nativePixel=s;return;}
    if(mode==7){
        uvec3 source=uvec3(s>>11u,(s>>5u)&63u,s&31u);
        uvec3 destination=uvec3(d>>11u,(d>>5u)&63u,d&31u);
        uvec3 sum=min(source+destination,uvec3(31u,63u,31u));
        nativePixel=(sum.x<<11u)|(sum.y<<5u)|sum.z;
    }
    else if(mode==1)nativePixel=((s>>1u)&m)+((d>>1u)&m);
    else if(mode==2){uint halfway=(d>>1u)&m;nativePixel=halfway+((halfway>>1u)&m)+((s>>2u)&(m>>1u)&m);}
    else if(mode==4){uint halfway=(s>>1u)&m;nativePixel=halfway+((halfway>>1u)&m)+((d>>2u)&(m>>1u)&m);}
    else {
        int linearX=destination.x+rowOffsets[destination.y%rowPeriod];
        ivec2 sampleAt=ivec2(linearX%destinationStride,destination.y+linearX/destinationStride);
        // Admission permits this only for the explicit finite-canvas policy.
        // Never fetch undefined texels, including unused transparent padding.
        // Scratch storage keeps its high-water allocation across draws. Its
        // texture extent is not the current canvas's logical readable extent.
        if(sampleAt.y>=destinationHeight)discard;
        nativePixel=texelFetch(oldPixels,sampleAt-oldOrigin,0).r;
    }
})";
constexpr auto displaceBatchFragmentSource=R"(#version 330 core
uniform usampler2D copySource,sourceMask,oldPixels,batchPalettes,copyMask;
uniform isamplerBuffer displaceCommands;
uniform usamplerBuffer tileHeads,tileReferences;
uniform ivec2 oldOrigin,tileOrigin,tileGridSize;
uniform int rowOffsets[16];
uniform int rowPeriod,destinationStride,destinationHeight;
uniform bool copyHasMask,copyHasKey;
uniform uint copySourceKey,copyKeyMask;
layout(location=0) out uint nativePixel;
void main(){
    ivec2 destination=ivec2(gl_FragCoord.xy);
    int cur=destination.y*destinationStride+destination.x;
    int totalPixels=destinationStride*destinationHeight;
    int limit=2147483647;
    bool moved=false;
    for(int hop=0;hop<256;++hop){
        ivec2 pos=ivec2(cur%destinationStride,cur/destinationStride);
        ivec2 tc=pos/32-tileOrigin;
        if(tc.x<0||tc.y<0||tc.x>=tileGridSize.x||tc.y>=tileGridSize.y)break;
        int tile=tc.y*tileGridSize.x+tc.x;
        uvec2 head=texelFetch(tileHeads,tile).rg;
        int hitCmd=-1;
        for(int j=int(head.y)-1;j>=0;--j){
            int cmd=int(texelFetch(tileReferences,int(head.x)+j).r);
            if(cmd>=limit)continue;
            ivec4 r=texelFetch(displaceCommands,cmd*2);
            ivec2 at=pos-r.xy;
            if(any(lessThan(at,ivec2(0)))||any(greaterThanEqual(at,r.zw)))continue;
            ivec4 s=texelFetch(displaceCommands,cmd*2+1);
            if(s.w==0){
                ivec2 srcAt=at+s.xy;
                if(copyHasMask&&texelFetch(copyMask,srcAt,0).r==0u)continue;
                uint px=texelFetch(copySource,srcAt,0).r;
                if(s.z>=0)px=texelFetch(batchPalettes,ivec2(int(px),s.z),0).r;
                if(copyHasKey&&(px&copyKeyMask)==copySourceKey)continue;
                nativePixel=px;
                return;
            }
            if(texelFetch(sourceMask,at+s.xy,0).r==0u)continue;
            hitCmd=cmd;
            break;
        }
        if(hitCmd<0)break;
        limit=hitCmd;
        int next=cur+rowOffsets[pos.y%rowPeriod];
        if(next>=totalPixels)continue;
        cur=next;
        moved=true;
    }
    if(!moved)discard;
    ivec2 samplePos=ivec2(cur%destinationStride,cur/destinationStride);
    nativePixel=texelFetch(oldPixels,samplePos-oldOrigin,0).r;
})";
constexpr auto importSource=R"(#version 330 core
uniform usampler2D rgbaPixels;
layout(location=0) out uint nativePixel;
void main(){
    uvec3 c=texelFetch(rgbaPixels,ivec2(gl_FragCoord.xy),0).rgb;
    nativePixel=((c.r>>3u)<<11u)|((c.g>>2u)<<5u)|(c.b>>3u);
})";
constexpr auto presentationSource=R"(#version 330 core
uniform usampler2D nativePixels;
uniform usampler2D palette;
uniform bool indexed;
uniform bool rgb565;
uniform uvec3 masks;
uniform uvec3 lowBits;
uniform uvec3 maxima;
layout(location=0) out uvec4 color;
void main(){
    uint pixel=texelFetch(nativePixels,ivec2(gl_FragCoord.xy),0).r;
    if(indexed)color=texelFetch(palette,ivec2(int(pixel),0),0);
    else if(rgb565){
        // Constant shifts avoid per-pixel uniform integer division on software GPUs.
        uvec3 channels=uvec3((pixel>>11u)&31u,(pixel>>5u)&63u,pixel&31u);
        color=uvec4((channels<<uvec3(3,2,3))|(channels>>uvec3(2,4,2)),255u);
    } else {
        uvec3 channels=(uvec3(pixel)&masks)/lowBits;
        color=uvec4(channels*255u/maxima,255u);
    }
})";
constexpr auto coordinateSource=R"(#version 330 core
uniform usampler2D sourcePixels,sourceCoordinates;
uniform bool mappedSource,hasKey;
uniform uint sourceKey;
uniform ivec2 sourceOrigin,destinationOrigin;
layout(location=0)out uint coordinate;
void main(){ivec2 at=ivec2(gl_FragCoord.xy)-destinationOrigin+sourceOrigin;
 if(hasKey && texelFetch(sourcePixels,at,0).r==sourceKey)discard;
 coordinate=mappedSource?texelFetch(sourceCoordinates,at,0).r:0xffffffffu;
})";
constexpr auto mappedWorldSource=R"(#version 330 core
uniform usampler2D worldPixels,uiPixels,coordinates;
uniform int worldWidth;
layout(location=0)out uint nativePixel;
void main(){ivec2 at=ivec2(gl_FragCoord.xy);uint index=texelFetch(coordinates,at,0).r;
 if(index==0xffffffffu){nativePixel=texelFetch(uiPixels,at,0).r;return;}
 uvec4 c=texelFetch(worldPixels,ivec2(int(index)%worldWidth,int(index)/worldWidth),0);
 nativePixel=((c.r>>3u)<<11u)|((c.g>>2u)<<5u)|(c.b>>3u);
})";
constexpr auto smallColourVertex=R"(#version 330 core
layout(location=0)in ivec4 pixelSpan;
uniform ivec2 canvasSize;
flat out ivec2 operations;
void main(){
 const ivec2 corners[6]=ivec2[6](ivec2(0,0),ivec2(1,0),ivec2(0,1),ivec2(0,1),ivec2(1,0),ivec2(1,1));
 ivec2 position=pixelSpan.xy+corners[gl_VertexID];
 gl_Position=vec4(vec2(position)*2.0/vec2(canvasSize)-1.0,0.0,1.0);
 operations=pixelSpan.zw;
})";
constexpr auto smallColourFragment=R"(#version 330 core
uniform usampler2D oldPixels;
uniform usamplerBuffer colourOperations;
uniform ivec2 oldOrigin;
uniform uint blendMask;
flat in ivec2 operations;
layout(location=0)out uint nativePixel;
void main(){
 uint d=texelFetch(oldPixels,ivec2(gl_FragCoord.xy)-oldOrigin,0).r,m=blendMask;
 for(int i=0;i<operations.y;++i){
  uint encoded=texelFetch(colourOperations,operations.x+i).r;
  uint s=encoded&65535u,mode=encoded>>16u;
  if(mode==0u)d=s;
  else if(mode==1u)d=((s>>1u)&m)+((d>>1u)&m);
  else if(mode==2u){uint h=(d>>1u)&m;d=h+((h>>1u)&m)+((s>>2u)&(m>>1u)&m);}
  else {uint h=(s>>1u)&m;d=h+((h>>1u)&m)+((d>>2u)&(m>>1u)&m);}
 }
 nativePixel=d;
})";
void validateImage(const Image& i,unsigned bits){
    if(bits!=8 && bits!=16 && bits!=24 && bits!=32)throw std::runtime_error("Unsupported native pixel size");
    if(i.width<1 || i.height<1 || i.width>4096 || i.height>4096 ||
       i.pixels.size()!=std::size_t(i.width)*std::size_t(i.height))throw std::runtime_error("Invalid surface dimensions or pixel count");
    const auto maximum=bits==32?UINT32_MAX:((std::uint32_t{1}<<bits)-1);
    if(bits<32){
        std::uint32_t acc=0;
        for(auto pixel:i.pixels)acc|=pixel;
        if(acc>maximum)throw std::runtime_error("Native pixel exceeds its format");
    }
}
void validateFormat(PixelFormat f){
    if(f.bits!=8 && f.bits!=16 && f.bits!=24 && f.bits!=32)throw std::runtime_error("Unsupported native pixel size");
    if(f.bits==8){if(f.masks!=std::array<std::uint32_t,3>{})throw std::runtime_error("Indexed surfaces have no RGB masks");return;}
    const auto maximum=f.bits==32?UINT32_MAX:((std::uint32_t{1}<<f.bits)-1);
    for(auto mask:f.masks){
        const auto low=mask&(~mask+1),normalized=low?mask/low:0;
        if(!mask || mask>maximum || normalized>255 || (normalized&(normalized+1)))throw std::runtime_error("Unsupported RGB mask");
    }
    if((f.masks[0]&f.masks[1]) || (f.masks[0]&f.masks[2]) || (f.masks[1]&f.masks[2]))throw std::runtime_error("Overlapping RGB masks");
}
std::atomic<SurfaceId> serial{1};
void reserveId(SurfaceId used){auto n=serial.load();while(n<=used && !serial.compare_exchange_weak(n,used+1)){} }
SurfaceId nextId(){
    auto id=serial.load();
    for(;;){if(id==UINT64_MAX)throw std::runtime_error("Surface IDs exhausted");if(serial.compare_exchange_weak(id,id+1))return id;}
}
}
struct GpuFrame::Data {
    QImage raster;
    std::shared_ptr<GlBlitter::Impl> owner;
    GLuint texture=0;
    QSize dimensions;
    PixelFormat format;
    QPointer<QOpenGLContext> consumer;
    bool immutable=false;
    mutable std::mutex mutex;
    GLsync produced=nullptr,consumed=nullptr;
    ~Data();
};
struct GlBlitter::Impl {
    struct Surface {int width=0,height=0;PixelFormat format;GLuint native=0,palette=0,rgba=0;std::weak_ptr<GpuFrame::Data> gpu;ClipperState clipper;KnownPixels validity;std::array<Rgb,256> paletteColors{};std::array<bool,256> paletteKnown{};std::optional<Rect> rgbaDamage,gpuDamage;std::vector<std::uint8_t> coverage;std::uint64_t createdSerial=0;};
    void requireKnown(const Surface& checked,Rect r,const char* operation,unsigned line) const {
        if(checked.validity.known(r))return;
        auto detail=checked.validity.diagnosticRead(r);
        detail["operation"]=operation;detail["file"]="renderer/blit.cpp";detail["line"]=int(line);
        QJsonArray live;
        for(const auto& pair:surfaces){
            const auto& s=pair.second;auto value=s.validity.diagnosticState();
            value["id"]=QString::number(pair.first);value["created_serial"]=QString::number(s.createdSerial);
            value["bits"]=int(s.format.bits);value["masks"]=QJsonArray{double(s.format.masks[0]),double(s.format.masks[1]),double(s.format.masks[2])};
            value["clipper_attached"]=s.clipper.attached;value["clipper_has_list"]=bool(s.clipper.regions);
            QJsonArray regions;if(s.clipper.regions)for(auto v:*s.clipper.regions)regions.append(QJsonArray{v.left,v.top,v.right,v.bottom});
            value["clip_regions"]=regions;live.append(value);
            if(&s==&checked)detail["surface"]=value;
        }
        detail["live_surfaces"]=live;detail["renderer"]=QString::fromStdString(info.renderer);
        detail["revision"]=QString::number(revision);detail["batch_depth"]=int(batchDepth);
        throw renderFailure("Surface pixels are undefined; reload or overwrite required",detail);
    }
    std::unique_ptr<QOffscreenSurface> ownedSurface;
    QOffscreenSurface* surface=nullptr;
    QOpenGLContext context;
    QOpenGLFunctions_3_3_Core gl;
    using CopyImage=void(QOPENGLF_APIENTRYP)(GLuint,GLenum,GLint,GLint,GLint,GLint,GLuint,GLenum,GLint,GLint,GLint,GLint,GLsizei,GLsizei,GLsizei);
    CopyImage copyImage=nullptr;
    using TextureBarrier=void(QOPENGLF_APIENTRYP)();
    TextureBarrier textureBarrier=nullptr;
    using BufferStorage=void(QOPENGLF_APIENTRYP)(GLenum,GLsizeiptr,const void*,GLbitfield);
    BufferStorage bufferStorage=nullptr;
    using TexBufferRange=void(QOPENGLF_APIENTRYP)(GLenum,GLenum,GLuint,GLintptr,GLsizeiptr);
    TexBufferRange texBufferRange=nullptr;
    static constexpr GLbitfield kMapPersistentBit=0x0040u;
    static constexpr GLbitfield kMapCoherentBit=0x0080u;
    static constexpr GLenum kGlTextureBufferOffsetAlignment=0x919Fu;
    static constexpr GLsizeiptr kCopyRingSegmentBytes=512*1024;
    static constexpr unsigned kCopyRingSegments=4;
    static constexpr GLsizeiptr kTboRingSegmentBytes=1024*1024;
    static constexpr unsigned kTboRingSegments=4;
    static constexpr GLsizeiptr kPboRingSegmentBytes=2*1024*1024;
    static constexpr unsigned kPboRingSegments=4;
    const bool copyVboSubDataEnabled=qEnvironmentVariableIntValue("MNM_COPY_VBO_BASELINE")!=1;
    const bool smallSpriteSnapshotBaseline=qEnvironmentVariableIntValue("MNM_WORLD_SPRITE_SNAPSHOT_BASELINE")==1;
    std::unique_ptr<QOpenGLShaderProgram> program,presentation,compositing,copying,importing,coordinateProgram,mappedWorldProgram,smallColour,keyedChain,blending,displaceBatch;
    GLuint vao=0,fbo=0,scratch=0,copyBuffer=0,paletteBank=0,colourBuffer=0,colourOperations=0,tboRingBuffer=0,pboRingBuffer=0;
    std::uint8_t* copyMapped=nullptr;
    std::uint8_t* tboRingMapped=nullptr;
    std::uint8_t* pboRingMapped=nullptr;
    GLsizeiptr copyBufferCapacity=0,copyRingOffset=0,tboRingOffset=0,pboRingOffset=0;
    unsigned copyRingSegment=0,tboRingSegment=0,pboRingSegment=0;
    GLint tboOffsetAlignment=256;
    std::array<GLsync,kCopyRingSegments> copyRingSyncs{};
    std::array<GLsync,kTboRingSegments> tboRingSyncs{};
    std::array<GLsync,kPboRingSegments> pboRingSyncs{};
    std::vector<std::uint8_t> uploadPackScratch;
    bool copyBufferBound=false;
    enum class VertexLayout : std::uint8_t {none,copy,smallColour,tileQuad};
    VertexLayout vertexLayout=VertexLayout::none;
    std::vector<std::array<GLint,4>> tileRectsScratch;
    int scratchWidth=0,scratchHeight=0;
    GLint scratchFormat=0;
    GLuint maskedColour=0,maskedSelection=0;
    int maskedWidth=0,maskedHeight=0;
    GLint maskedFormat=0;
    GLuint attached=0,boundProgram=0;
    std::array<GLuint,16> verifiedFboTextures{};
    unsigned verifiedFboCount=0;
    QSize viewport;
    bool scissor=false;
    unsigned batchDepth=0;
    struct PendingTiming {std::uint64_t sequence;std::array<GLuint,2> queries;};
    std::vector<PendingTiming> gpuTimings;
    bool profiling=false;
    struct CopyUniforms {GLint hasMask,sourceOrigin,destinationOrigin,hasKey,sourceKey,keyMask,indexed,palette;} copyUniforms{},instanceUniforms{};
    struct BlendUniforms {GLint blendMask=-1,tileOrigin=-1,tileColumns=-1,canvasSize=-1;} blendUniforms{};
    struct DisplaceBatchUniforms {GLint oldOrigin=-1,tileOrigin=-1,tileGridSize=-1,rowOffsets=-1,rowPeriod=-1,stride=-1,height=-1,copyHasMask=-1,copyHasKey=-1,copySourceKey=-1,copyKeyMask=-1,canvasSize=-1;} displaceBatchUniforms{};
    struct SmallColourUniforms {GLint oldOrigin=-1,canvasSize=-1,blendMask=-1;} smallColourUniforms{};
    static constexpr std::uint8_t kTileCopy=1u,kTileBlend=2u,kTileDisplace=4u;
    struct TileRange {std::uint16_t lo=0,hi=0;};
    std::vector<std::uint8_t> tileOcc;
    std::vector<TileRange> copyTileRange,blendTileRange;
    Surface* tileOccSurface=nullptr;
    int tileOccCols=0,tileOccRows=0;
    void ensureTileOcc(Surface& dst){
        if(tileOccSurface==&dst)return;
        if(instances.empty()&&blends.empty()&&displaces.empty()){
            const int cols=(dst.width+31)/32,rows=(dst.height+31)/32;
            const std::size_t n=std::size_t(cols)*rows;
            tileOcc.assign(n,0u);
            if(copyTileRange.size()<n)copyTileRange.resize(n);
            if(blendTileRange.size()<n)blendTileRange.resize(n);
            tileOccCols=cols;tileOccRows=rows;tileOccSurface=&dst;
        }
    }
    void markTiles(Surface& dst,Rect r,std::uint8_t bit,std::uint16_t idx=0){
        ensureTileOcc(dst);
        if(tileOccSurface!=&dst)return;
        const int ty0=r.top/32,ty1=(r.bottom-1)/32,tx0=r.left/32,tx1=(r.right-1)/32;
        if(bit==kTileCopy){
            for(int ty=ty0;ty<=ty1;++ty){
                const std::size_t rowOff=std::size_t(ty)*tileOccCols;
                for(int tx=tx0;tx<=tx1;++tx){
                    const std::size_t t=rowOff+tx;
                    if((tileOcc[t]&kTileCopy)==0u){tileOcc[t]|=kTileCopy;copyTileRange[t]={idx,idx};}
                    else copyTileRange[t].hi=idx;
                }
            }
        }else if(bit==kTileBlend){
            for(int ty=ty0;ty<=ty1;++ty){
                const std::size_t rowOff=std::size_t(ty)*tileOccCols;
                for(int tx=tx0;tx<=tx1;++tx){
                    const std::size_t t=rowOff+tx;
                    if((tileOcc[t]&kTileBlend)==0u){tileOcc[t]|=kTileBlend;blendTileRange[t]={idx,idx};}
                    else blendTileRange[t].hi=idx;
                }
            }
        }else{
            for(int ty=ty0;ty<=ty1;++ty){
                std::uint8_t* row=tileOcc.data()+std::size_t(ty)*tileOccCols;
                for(int tx=tx0;tx<=tx1;++tx)row[tx]|=bit;
            }
        }
    }
    void clearTiles(Surface& dst,Rect bounds,std::uint8_t bit){
        if(tileOccSurface!=&dst||bounds.left>=bounds.right||bounds.top>=bounds.bottom)return;
        const int ty0=bounds.top/32,ty1=(bounds.bottom-1)/32,tx0=bounds.left/32,tx1=(bounds.right-1)/32;
        const std::uint8_t keep=std::uint8_t(~bit);
        for(int ty=ty0;ty<=ty1;++ty){
            std::uint8_t* row=tileOcc.data()+std::size_t(ty)*tileOccCols;
            for(int tx=tx0;tx<=tx1;++tx)row[tx]&=keep;
        }
    }
    bool tilesOverlap(Surface& dst,Rect r,std::uint8_t bit) const {
        if(tileOccSurface!=&dst)return true;
        const int ty0=r.top/32,ty1=(r.bottom-1)/32,tx0=r.left/32,tx1=(r.right-1)/32;
        for(int ty=ty0;ty<=ty1;++ty){
            const std::uint8_t* row=tileOcc.data()+std::size_t(ty)*tileOccCols;
            for(int tx=tx0;tx<=tx1;++tx)if(row[tx]&bit)return true;
        }
        return false;
    }
    bool tileScanRange(Surface& dst,Rect r,std::uint8_t bit,const std::vector<TileRange>& ranges,std::size_t count,std::size_t& loOut,std::size_t& hiOut) const {
        if(tileOccSurface!=&dst){loOut=0;hiOut=count-1;return true;}
        const int ty0=r.top/32,ty1=(r.bottom-1)/32,tx0=r.left/32,tx1=(r.right-1)/32;
        std::size_t lo=count,hi=0;
        bool any=false;
        for(int ty=ty0;ty<=ty1;++ty){
            const std::size_t rowOff=std::size_t(ty)*tileOccCols;
            for(int tx=tx0;tx<=tx1;++tx){
                const std::size_t t=rowOff+tx;
                if(tileOcc[t]&bit){
                    any=true;
                    if(ranges[t].lo<lo)lo=ranges[t].lo;
                    if(ranges[t].hi>hi)hi=ranges[t].hi;
                }
            }
        }
        if(!any)return false;
        loOut=lo;hiOut=std::min(hi,count-1);
        return true;
    }
    GLint copyCanvasSize=-1;
    struct CopyInstance {std::array<GLint,4> rectangle;std::array<GLint,2> source;GLint palette=-1;};
    std::vector<CopyInstance> instances;
    struct DisplaceCommand {std::array<GLint,4> rectangle;std::array<GLint,4> source;};
    struct DisplaceEntry {DisplaceCommand cmd;Rect writeRect,readRect;};
    std::vector<DisplaceEntry> displaces;
    std::vector<DisplaceEntry> displacePendingScratch;
    std::vector<DisplaceCommand> displaceCmdScratch;
    std::size_t displaceReferences=0,displaceOnlyCount=0;
    Surface* displaceDestination=nullptr;GLuint displaceMask=0;
    unsigned displaceRowPeriod=0;
    std::array<int,16> displaceRowOffsets{};
    Rect displaceReadArea{},displaceWriteArea{};
    bool displaceHasCopy=false,displaceCopyIndexed=false;
    GLuint displaceCopySource=0,displaceCopyMask=0;
    std::optional<std::uint32_t> displaceCopyKey;
    std::uint32_t displaceCopyKeyMask=UINT32_MAX;
    struct BlendInstance {std::array<GLint,4> rectangle;std::array<GLint,2> source,metadata;};
    std::vector<BlendInstance> blends;
    std::vector<std::array<GLuint,2>> blendHeads;
    std::vector<GLuint> blendRefs,blendCursor;
    std::array<GLuint,3> blendBuffers{},blendTextures{};
    std::size_t blendReferences=0;
    Surface* blendDestination=nullptr;GLuint blendSource=0,blendMaskTexture=0;
    GLuint blendWordMask=0;
    Rect blendBounds{},copyBounds{};
    const bool blendBatchEnabled=qEnvironmentVariableIntValue("MNM_NATIVE_COMPOSITE_BATCH_BASELINE")!=1;
    const bool uploadDependencies=qEnvironmentVariableIntValue("MNM_UPLOAD_FLUSH_BASELINE")!=1;
    const bool opaqueBatchEnabled=qEnvironmentVariableIntValue("MNM_OPAQUE_COPY_BASELINE")!=1;
    Surface* copyDestination=nullptr;GLuint copySource=0,copyMask=0;
    std::optional<std::uint32_t> copyKey;std::uint32_t instanceKeyMask=UINT32_MAX;
    std::vector<std::array<std::uint16_t,256>> instancePalettes;
    bool copyIndexed=false;
    const bool paletteCacheEnabled=qEnvironmentVariableIntValue("MNM_PALETTE_ROW_CACHE_BASELINE")!=1;
    struct PaletteHash {
        std::size_t operator()(const std::array<std::uint16_t,256>& words) const noexcept {
            std::uint64_t h=1469598103934665603ull;
            const auto* bytes=reinterpret_cast<const unsigned char*>(words.data());
            for(std::size_t i=0;i<64;++i){
                std::uint64_t chunk=0;
                std::memcpy(&chunk,bytes+i*8,8);
                h^=chunk;h*=1099511628211ull;
            }
            return std::size_t(h);
        }
    };
    struct PaletteRow {unsigned row;std::uint64_t age;};
    std::unordered_map<std::array<std::uint16_t,256>,PaletteRow,PaletteHash> paletteRows;
    struct PaletteStampSlot {std::uint64_t stamp=0;PaletteRow* entry=nullptr;};
    std::array<PaletteStampSlot,256> paletteStampCache{};
    std::array<std::uint16_t,256> lastPaletteKey{};
    PaletteRow* lastPaletteEntry=nullptr;
    std::uint64_t paletteAge=0;
    unsigned paletteRow(const std::array<std::uint16_t,256>& key,std::uint64_t stamp=0){
        if(paletteAge==std::numeric_limits<std::uint64_t>::max())throw std::overflow_error("Palette cache age exhausted");
        if(stamp){
            auto& slot=paletteStampCache[stamp&255u];
            if(slot.stamp==stamp&&slot.entry){
                slot.entry->age=++paletteAge;++counters.paletteCacheHits;return slot.entry->row;
            }
        }
        if(lastPaletteEntry&&std::memcmp(lastPaletteKey.data(),key.data(),sizeof(key))==0){
            lastPaletteEntry->age=++paletteAge;++counters.paletteCacheHits;
            if(stamp)paletteStampCache[stamp&255u]={stamp,lastPaletteEntry};
            return lastPaletteEntry->row;
        }
        const auto found=paletteRows.find(key);
        if(found!=paletteRows.end()){
            found->second.age=++paletteAge;++counters.paletteCacheHits;
            lastPaletteKey=key;lastPaletteEntry=&found->second;
            if(stamp)paletteStampCache[stamp&255u]={stamp,&found->second};
            return found->second.row;
        }
        unsigned row=unsigned(paletteRows.size());
        if(paletteRows.size()==1024){
            // Queued instances may still sample the row selected for reuse.
            flushCopies();const auto old=std::min_element(paletteRows.begin(),paletteRows.end(),[](const auto& a,const auto& b){return a.second.age<b.second.age;});
            row=old->second.row;
            const auto* evicted=&old->second;
            for(auto& slot:paletteStampCache)if(slot.entry==evicted)slot={};
            lastPaletteEntry=nullptr;paletteRows.erase(old);++counters.paletteCacheEvictions;
        }
        gl.glActiveTexture(GL_TEXTURE2);
        if(!paletteBank)paletteBank=texture(GL_R16UI,GL_RED_INTEGER,GL_UNSIGNED_SHORT,256,1024,nullptr);
        gl.glBindTexture(GL_TEXTURE_2D,paletteBank);
        gl.glTexSubImage2D(GL_TEXTURE_2D,0,0,GLint(row),256,1,GL_RED_INTEGER,GL_UNSIGNED_SHORT,key.data());
        check(true);const auto [inserted,ok]=paletteRows.emplace(key,PaletteRow{row,++paletteAge});(void)ok;
        lastPaletteKey=key;lastPaletteEntry=&inserted->second;
        if(stamp)paletteStampCache[stamp&255u]={stamp,&inserted->second};
        uploadBytes(sizeof(key));++counters.paletteTextureUploadCalls;counters.paletteTextureUploadBytes+=sizeof(key);++counters.paletteUpdates;++counters.paletteCacheMisses;
        return row;
    }
    struct PresentationUniforms {GLint indexed,rgb565,masks,lowBits,maxima;} presentationUniforms{};
    struct CompositeUniforms {GLint sourceOrigin,destinationOrigin,mode,rowOffsets,rowPeriod,indexed,palette,additive,oldOrigin,stride,height,blendMask;} compositeUniforms{};
    std::optional<std::array<std::uint16_t,256>> copyPalette,compositePalette;
    GLint maxTexture=0;
    Driver info;
    bool softwareRasterizer=false;
    RenderStats counters;
    std::unordered_map<SurfaceId,Surface> surfaces;
    struct SurfaceSlot {SurfaceId id=0;Surface* surface=nullptr;};
    std::array<SurfaceSlot,16> surfaceCache{};
    void invalidateSurfaceCache() noexcept {surfaceCache={};}
    std::vector<std::weak_ptr<GpuFrame::Data>> frames;
    struct DeferredFrame {GLuint texture;GLsync produced,consumed;};
    std::vector<DeferredFrame> deferredFrames;
    std::uint64_t revision=0;
    void trackFrame(const std::shared_ptr<GpuFrame::Data>& frame){
        if(frames.size()>64)frames.erase(std::remove_if(frames.begin(),frames.end(),[](const auto& f){return f.expired();}),frames.end());
        frames.push_back(frame);
    }
    explicit Impl(QOpenGLContext* shareContext,QOffscreenSurface* externalSurface){
        if(!qobject_cast<QGuiApplication*>(QCoreApplication::instance()) ||
           (!externalSurface && QThread::currentThread()!=QCoreApplication::instance()->thread()))
            throw std::runtime_error("GlBlitter worker requires a GUI-created offscreen surface");
        QSurfaceFormat format;format.setVersion(3,3);format.setProfile(QSurfaceFormat::CoreProfile);
        context.setFormat(format);
        if(shareContext){
            if(!shareContext->isValid())
                throw std::runtime_error("Invalid sharing context");
            context.setShareContext(shareContext);
        }
        if(!context.create() || context.isOpenGLES())throw std::runtime_error("Desktop OpenGL 3.3 is unavailable");
        if(shareContext && !QOpenGLContext::areSharing(&context,shareContext))
            throw std::runtime_error("OpenGL context sharing failed");
        if(externalSurface)surface=externalSurface;
        else{ownedSurface=std::make_unique<QOffscreenSurface>();surface=ownedSurface.get();surface->setFormat(context.format());surface->create();}
        if(!surface->isValid())throw std::runtime_error("Cannot create an offscreen OpenGL surface");
        Current current(context,surface);
        const auto actual=context.format();
        if(actual.majorVersion()>4||(actual.majorVersion()==4&&actual.minorVersion()>=3)||context.hasExtension(QByteArrayLiteral("GL_ARB_copy_image")))
            copyImage=reinterpret_cast<CopyImage>(context.getProcAddress(QByteArrayLiteral("glCopyImageSubData")));
        if(qEnvironmentVariableIntValue("MNM_NATIVE_FEEDBACK_BASELINE")!=1 &&
           (actual.majorVersion()>4||(actual.majorVersion()==4&&actual.minorVersion()>=5)||context.hasExtension(QByteArrayLiteral("GL_ARB_texture_barrier"))))
            textureBarrier=reinterpret_cast<TextureBarrier>(context.getProcAddress(QByteArrayLiteral("glTextureBarrier")));
        if(copyVboSubDataEnabled &&
           (actual.majorVersion()>4||(actual.majorVersion()==4&&actual.minorVersion()>=4)||context.hasExtension(QByteArrayLiteral("GL_ARB_buffer_storage"))))
            bufferStorage=reinterpret_cast<BufferStorage>(context.getProcAddress(QByteArrayLiteral("glBufferStorage")));
        if(bufferStorage &&
           (actual.majorVersion()>4||(actual.majorVersion()==4&&actual.minorVersion()>=3)||context.hasExtension(QByteArrayLiteral("GL_ARB_texture_buffer_range"))))
            texBufferRange=reinterpret_cast<TexBufferRange>(context.getProcAddress(QByteArrayLiteral("glTexBufferRange")));
        if(!gl.initializeOpenGLFunctions())throw std::runtime_error("OpenGL 3.3 functions are unavailable");
        if(texBufferRange){
            GLint alignment=0;
            gl.glGetIntegerv(kGlTextureBufferOffsetAlignment,&alignment);
            tboOffsetAlignment=alignment>0?alignment:256;
        }
        const auto string=[this](GLenum which){const auto* value=gl.glGetString(which);return value?std::string(reinterpret_cast<const char*>(value)):std::string{};};
        info={string(GL_VENDOR),string(GL_RENDERER),string(GL_VERSION)};
        const auto& name=info.renderer;
        softwareRasterizer=name.find("llvmpipe")!=std::string::npos||name.find("softpipe")!=std::string::npos||
            name.find("Software Rasterizer")!=std::string::npos||name.find("SWR")!=std::string::npos;
        const auto shader=[](const char* fragment,const char* vertex=vertexSource){
            auto result=std::make_unique<QOpenGLShaderProgram>();
            if(!result->addShaderFromSourceCode(QOpenGLShader::Vertex,vertex) ||
               !result->addShaderFromSourceCode(QOpenGLShader::Fragment,fragment) || !result->link())
                throw std::runtime_error(result->log().toStdString());
            return result;
        };
        keyedChain=shader(keyedChainSource);program=shader(fragmentSource);presentation=shader(presentationSource);compositing=shader(compositeSource);importing=shader(importSource);coordinateProgram=shader(coordinateSource);mappedWorldProgram=shader(mappedWorldSource);
        std::string instanceFragment=fragmentSource;
        for(const char* name:{"sourceOrigin","destinationOrigin"}){const auto uniform=std::string("uniform ivec2 ")+name+";";instanceFragment.replace(instanceFragment.find(uniform),uniform.size(),std::string("flat in ivec2 ")+name+";");}
        const std::string paletteUniform="uniform uint spritePalette[256];";
        instanceFragment.replace(instanceFragment.find(paletteUniform),paletteUniform.size(),"uniform usampler2D batchPalettes;\nflat in int paletteIndex;");
        const std::string indexedUniform="uniform bool indexedSource;\n";
        instanceFragment.replace(instanceFragment.find(indexedUniform),indexedUniform.size(),"");
        const std::string paletteLookup="if(indexedSource)pixel=spritePalette[pixel];";
        instanceFragment.replace(instanceFragment.find(paletteLookup),paletteLookup.size(),"if(paletteIndex>=0)pixel=texelFetch(batchPalettes,ivec2(int(pixel),paletteIndex),0).r;");
        copying=shader(instanceFragment.c_str(),copyVertexSource);
        blending=shader(blendFragmentSource,tileQuadVertexSource);
        displaceBatch=shader(displaceBatchFragmentSource,tileQuadVertexSource);
        const auto location=[](QOpenGLShaderProgram& shader,const char* name){
            const auto value=shader.uniformLocation(name);
            if(value<0)throw std::runtime_error(std::string("Missing shader uniform: ")+name);
            return value;
        };
        copyUniforms={location(*program,"hasMask"),location(*program,"sourceOrigin"),location(*program,"destinationOrigin"),
                      location(*program,"hasKey"),location(*program,"sourceKey"),location(*program,"keyMask"),location(*program,"indexedSource"),location(*program,"spritePalette[0]")};
        // Per-instance origins and palette row come from the integer vertex attributes.
        instanceUniforms={location(*copying,"hasMask"),-1,-1,location(*copying,"hasKey"),location(*copying,"sourceKey"),location(*copying,"keyMask"),-1,-1};
        copyCanvasSize=location(*copying,"canvasSize");
        useProgram(copying->programId());gl.glUniform1i(location(*copying,"sourcePixels"),0);gl.glUniform1i(location(*copying,"sourceMask"),1);gl.glUniform1i(location(*copying,"batchPalettes"),2);
        presentationUniforms={location(*presentation,"indexed"),location(*presentation,"rgb565"),location(*presentation,"masks"),
                              location(*presentation,"lowBits"),location(*presentation,"maxima")};
        useProgram(program->programId());
        gl.glUniform1i(location(*program,"sourcePixels"),0);gl.glUniform1i(location(*program,"sourceMask"),1);
        useProgram(presentation->programId());
        gl.glUniform1i(location(*presentation,"nativePixels"),0);gl.glUniform1i(location(*presentation,"palette"),1);
        compositeUniforms={location(*compositing,"sourceOrigin"),location(*compositing,"destinationOrigin"),location(*compositing,"mode"),location(*compositing,"rowOffsets"),location(*compositing,"rowPeriod"),location(*compositing,"indexedSource"),location(*compositing,"spritePalette[0]"),location(*compositing,"additiveChannels"),location(*compositing,"oldOrigin"),location(*compositing,"destinationStride"),location(*compositing,"destinationHeight"),location(*compositing,"blendMask")};
        useProgram(compositing->programId());gl.glUniform1i(location(*compositing,"sourcePixels"),0);gl.glUniform1i(location(*compositing,"sourceMask"),1);gl.glUniform1i(location(*compositing,"oldPixels"),2);
        blendUniforms={location(*blending,"blendMask"),location(*blending,"tileOrigin"),location(*blending,"tileColumns"),location(*blending,"canvasSize")};
        useProgram(blending->programId());
        for(const auto& uniform:{std::pair<const char*,int>{"sourcePixels",0},{"sourceMask",1},{"oldPixels",2},{"batchPalettes",3},{"blendCommands",4},{"tileHeads",5},{"tileReferences",6}})
            gl.glUniform1i(location(*blending,uniform.first),uniform.second);
        displaceBatchUniforms={location(*displaceBatch,"oldOrigin"),location(*displaceBatch,"tileOrigin"),location(*displaceBatch,"tileGridSize"),location(*displaceBatch,"rowOffsets"),location(*displaceBatch,"rowPeriod"),location(*displaceBatch,"destinationStride"),location(*displaceBatch,"destinationHeight"),location(*displaceBatch,"copyHasMask"),location(*displaceBatch,"copyHasKey"),location(*displaceBatch,"copySourceKey"),location(*displaceBatch,"copyKeyMask"),location(*displaceBatch,"canvasSize")};
        useProgram(displaceBatch->programId());
        for(const auto& uniform:{std::pair<const char*,int>{"copySource",0},{"sourceMask",1},{"oldPixels",2},{"batchPalettes",3},{"displaceCommands",4},{"tileHeads",5},{"tileReferences",6},{"copyMask",7}})
            gl.glUniform1i(location(*displaceBatch,uniform.first),uniform.second);
        gl.glGenVertexArrays(1,&vao);gl.glGenFramebuffers(1,&fbo);gl.glGetIntegerv(GL_MAX_TEXTURE_SIZE,&maxTexture);
        // This context is private to the renderer; caller/viewport state lives
        // in a different context and does not invalidate these bindings.
        gl.glBindVertexArray(vao);gl.glBindFramebuffer(GL_FRAMEBUFFER,fbo);
        gl.glDrawBuffer(GL_COLOR_ATTACHMENT0);gl.glReadBuffer(GL_COLOR_ATTACHMENT0);
        gl.glDisable(GL_BLEND);gl.glDisable(GL_DITHER);gl.glDisable(GL_FRAMEBUFFER_SRGB);gl.glDisable(GL_DEPTH_TEST);
        gl.glDisable(GL_STENCIL_TEST);gl.glDisable(GL_CULL_FACE);gl.glDisable(GL_SCISSOR_TEST);
        gl.glPixelStorei(GL_PACK_ALIGNMENT,4);gl.glPixelStorei(GL_UNPACK_ALIGNMENT,4);
        check();
    }
    void check(bool immediate=false){
#ifdef NDEBUG
        if(batchDepth && !immediate)return;
#else
        (void)immediate;
#endif
        if(const auto error=gl.glGetError();error!=GL_NO_ERROR)throw GraphicsFailure("OpenGL error: "+std::to_string(error));
    }
    void useProgram(GLuint id){if(boundProgram!=id){gl.glUseProgram(id);boundProgram=id;++counters.programChanges;}}
    void draw(GLsizei vertices){gl.glDrawArrays(GL_TRIANGLES,0,vertices);++counters.drawCalls;++counters.drawInstances;}
    void uploadBytes(std::uint64_t bytes){++counters.textureUploadCalls;counters.textureUploadBytes+=bytes;}
    void setScissor(bool enabled){if(scissor!=enabled){if(enabled)gl.glEnable(GL_SCISSOR_TEST);else gl.glDisable(GL_SCISSOR_TEST);scissor=enabled;}}
    void deleteTextures(GLsizei count,const GLuint* textures){
        flushCopies();
        for(GLsizei i=0;i<count;++i){
            if(textures[i]==attached)attached=0;
            if(textures[i]){
                for(unsigned k=0;k<verifiedFboCount;++k){
                    if(verifiedFboTextures[k]==textures[i]){
                        verifiedFboTextures[k]=verifiedFboTextures[--verifiedFboCount];
                        break;
                    }
                }
            }
        }
        gl.glDeleteTextures(count,textures);
    }
    void thread() const{if(QThread::currentThread()!=context.thread())throw std::runtime_error("OpenGL renderer used on a different thread");}
    Surface& get(SurfaceId id){
        auto& slot=surfaceCache[id&15u];
        if(slot.id==id&&slot.surface)return *slot.surface;
        auto at=surfaces.find(id);if(at==surfaces.end())throw std::runtime_error("Unknown or destroyed surface");
        slot={id,&at->second};return at->second;
    }
    void release(Surface& s){GLuint textures[3]={s.native,s.palette,s.rgba};deleteTextures(3,textures);if(tileOccSurface==&s){tileOccSurface=nullptr;tileOccCols=0;tileOccRows=0;}}
    static GLint nativeInternalFormat(unsigned bits) noexcept {
        return bits==8?GL_R8UI:bits==16?GL_R16UI:GL_R32UI;
    }
    GLuint texture(GLint format,GLenum layout,GLenum type,int width,int height,const void* pixels){
        GLuint id=0;
        try {
            gl.glGenTextures(1,&id);gl.glBindTexture(GL_TEXTURE_2D,id);
            gl.glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);gl.glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
            gl.glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);gl.glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
            gl.glTexImage2D(GL_TEXTURE_2D,0,format,width,height,0,layout,type,pixels);
            const std::uint64_t componentBytes=type==GL_UNSIGNED_INT?4u:(type==GL_UNSIGNED_SHORT?2u:1u);
            if(pixels)uploadBytes(std::uint64_t(width)*height*(layout==GL_RGBA_INTEGER?4u:1u)*componentBytes);
            check(true);return id;
        }catch(...){deleteTextures(1,&id);throw;}
    }
    void attach(GLuint texture,int width,int height){
        if(attached!=texture){
            attached=0; // A failed attachment must not leave a valid old cache.
            gl.glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,texture,0);
            bool alreadyVerified=false;
            for(unsigned k=0;k<verifiedFboCount;++k){
                if(verifiedFboTextures[k]==texture){alreadyVerified=true;break;}
            }
            if(!alreadyVerified){
                if(gl.glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)throw GraphicsFailure("Integer framebuffer is incomplete");
                if(verifiedFboCount<verifiedFboTextures.size())verifiedFboTextures[verifiedFboCount++]=texture;
            }
            attached=texture;++counters.framebufferAttachments;
        }
        if(viewport!=QSize(width,height)){gl.glViewport(0,0,width,height);viewport={width,height};}
    }
    GLuint snapshot(Surface& dst,Rect r,bool flushAll=true){
        if(flushAll)flushCopies();
        else{
            if(copyConflicts(dst,r))flushCopyInstances();
            if(blendConflicts(dst,r))flushComposites();
        }
        const int width=r.right-r.left,height=r.bottom-r.top;
        const auto format=nativeInternalFormat(dst.format.bits);
        gl.glActiveTexture(GL_TEXTURE2);
        if(width>scratchWidth || height>scratchHeight || format!=scratchFormat){
            const int w=format==scratchFormat?std::max(width,scratchWidth):width;
            const int h=format==scratchFormat?std::max(height,scratchHeight):height;
            const auto replacement=texture(format,GL_RED_INTEGER,GL_UNSIGNED_INT,w,h,nullptr);
            deleteTextures(1,&scratch);scratch=replacement;scratchWidth=w;scratchHeight=h;scratchFormat=format;
            ++counters.scratchAllocations;counters.scratchPixels=std::uint64_t(w)*h;
        }
        if(copyImage)copyImage(dst.native,GL_TEXTURE_2D,0,r.left,r.top,0,scratch,GL_TEXTURE_2D,0,0,0,0,width,height,1);
        else {attach(dst.native,dst.width,dst.height);gl.glBindTexture(GL_TEXTURE_2D,scratch);
            gl.glCopyTexSubImage2D(GL_TEXTURE_2D,0,0,0,r.left,r.top,width,height);}
        attach(dst.native,dst.width,dst.height);
        check();
        counters.snapshotPixels+=std::uint64_t(width)*height;
        return scratch;
    }
    void maskedScratch(int width,int height,GLint format){
        if(width<=maskedWidth && height<=maskedHeight && format==maskedFormat)return;
        int w=format==maskedFormat?std::max(width,maskedWidth):width;
        int h=format==maskedFormat?std::max(height,maskedHeight):height;
        // Opposing aspect ratios must not turn high-water dimensions into
        // storage beyond the existing2Mpixel/16MiB paired transient bound.
        if(std::uint64_t(w)*h>2*1024*1024){w=width;h=height;}
        // Retire scratch before replacement so temporary plus retained storage
        // never doubles the paired16MiB bound. No destination bytes change.
        deleteTextures(1,&maskedColour);deleteTextures(1,&maskedSelection);
        maskedColour=maskedSelection=0;maskedWidth=maskedHeight=0;maskedFormat=0;counters.maskedScratchPixels=0;
        GLuint colour=0,selection=0;
        try{colour=texture(format,GL_RED_INTEGER,GL_UNSIGNED_INT,w,h,nullptr);selection=texture(GL_R8UI,GL_RED_INTEGER,GL_UNSIGNED_BYTE,w,h,nullptr);}
        catch(...){if(colour)deleteTextures(1,&colour);if(selection)deleteTextures(1,&selection);throw;}
        maskedColour=colour;maskedSelection=selection;maskedWidth=w;maskedHeight=h;maskedFormat=format;
        ++counters.maskedScratchAllocations;counters.maskedScratchPixels=std::uint64_t(w)*h*2;
    }
    // Both samplers refer to storage distinct from the attached destination.
    void selectPalette(GLint indexed,GLint location,std::optional<std::array<std::uint16_t,256>>& previous,const std::array<std::uint16_t,256>* palette){
        gl.glUniform1i(indexed,palette!=nullptr);
        if(palette&&(!previous||*previous!=*palette)){
            std::array<GLuint,256> words;std::copy(palette->begin(),palette->end(),words.begin());
            gl.glUniform1uiv(location,256,words.data());previous=*palette;++counters.paletteUpdates;
        }
    }
    static void uploadedCoverage(Surface& s,int x,int y,int width,int height,const std::uint32_t* words,bool prevalidated=false){
        if(s.format.bits!=8)return;
        if(!prevalidated){
            std::uint32_t acc=0;
            const std::size_t total=std::size_t(width)*height;
            for(std::size_t i=0;i<total;++i)acc|=words[i];
            if(acc>255u){s.coverage.clear();return;}
        }
        if(s.coverage.empty()){
            if(x||y||width!=s.width||height!=s.height)return;
            s.coverage.resize(std::size_t(s.width)*s.height);
        }
        for(int row=0;row<height;++row){
            std::uint8_t* dstRow=s.coverage.data()+std::size_t(y+row)*s.width+x;
            const std::uint32_t* srcRow=words+std::size_t(row)*width;
            for(int col=0;col<width;++col)dstRow[col]=std::uint8_t(srcRow[col]!=0u);
        }
    }
    void damage(Surface& s,Rect r,bool nativeWrite=true){
        ++revision;
        if(nativeWrite)s.coverage.clear();
        // CPU diagnostic and shared GPU outputs may resolve at different times.
        // Retain an independent envelope for each until its conversion succeeds.
        for(auto* pending:{&s.rgbaDamage,&s.gpuDamage}){
            if(!*pending)*pending=r;
            else {auto& old=**pending;old={std::min(old.left,r.left),std::min(old.top,r.top),
                                        std::max(old.right,r.right),std::max(old.bottom,r.bottom)};}
        }
    }
    static bool intersects(Rect a,Rect b){return a.left<b.right&&b.left<a.right&&a.top<b.bottom&&b.top<a.bottom;}
    static Rect destinationRect(const std::array<GLint,4>& r){return {r[0],r[1],r[0]+r[2],r[1]+r[3]};}
    bool copyConflicts(Surface& dst,Rect r,GLuint srcTex=0,GLuint maskTex=0) const {
        if(instances.empty())return false;
        if(copyDestination&&((srcTex&&copyDestination->native==srcTex)||(maskTex&&copyDestination->native==maskTex)))return true;
        if(copySource==dst.native||copyMask==dst.native)return true;
        if(copyDestination!=&dst)return false;
        if(!intersects(r,copyBounds))return false;
        std::size_t lo=0,hi=0;
        if(!tileScanRange(dst,r,kTileCopy,copyTileRange,instances.size(),lo,hi))return false;
        for(std::size_t i=lo;i<=hi;++i)
            if(intersects(r,destinationRect(instances[i].rectangle)))return true;
        return false;
    }
    bool blendConflicts(Surface& dst,Rect r,GLuint srcTex=0,GLuint maskTex=0) const {
        if(blends.empty())return false;
        if(blendDestination&&((srcTex&&blendDestination->native==srcTex)||(maskTex&&blendDestination->native==maskTex)))return true;
        if(blendSource==dst.native||blendMaskTexture==dst.native)return true;
        if(blendDestination!=&dst)return false;
        if(!intersects(r,blendBounds))return false;
        std::size_t lo=0,hi=0;
        if(!tileScanRange(dst,r,kTileBlend,blendTileRange,blends.size(),lo,hi))return false;
        for(std::size_t i=lo;i<=hi;++i)
            if(intersects(r,destinationRect(blends[i].rectangle)))return true;
        return false;
    }
    bool displaceConflicts(Surface& dst,Rect r,GLuint srcTex=0,GLuint maskTex=0) const {
        if(displaces.empty())return false;
        if(displaceDestination&&((srcTex&&displaceDestination->native==srcTex)||(maskTex&&displaceDestination->native==maskTex)))return true;
        if(displaceMask==dst.native||displaceCopySource==dst.native||displaceCopyMask==dst.native)return true;
        if(displaceDestination!=&dst)return false;
        if(!intersects(r,displaceReadArea)&&!intersects(r,displaceWriteArea))return false;
        if(!tilesOverlap(dst,r,kTileDisplace))return false;
        return std::any_of(displaces.begin(),displaces.end(),[&](const DisplaceEntry& d){
            return intersects(r,d.writeRect)||(d.cmd.source[3]!=0&&intersects(r,d.readRect));});
    }
    void drawTileQuads(const Surface& dst,int tx0,int ty0,int subCols,int subRows){
        tileRectsScratch.clear();
        for(int ly=0;ly<subRows;++ly){
            const int y0=(ty0+ly)*32,h=std::min(32,dst.height-y0);
            const std::size_t rowOff=std::size_t(ly)*subCols;
            for(int lx=0;lx<subCols;++lx){
                if(blendHeads[rowOff+lx][1]==0u)continue;
                const int x0=(tx0+lx)*32;
                tileRectsScratch.push_back({x0,y0,std::min(32,dst.width-x0),h});
            }
        }
        if(tileRectsScratch.empty())return;
        const GLintptr baseOffset=uploadInstanceBuffer(tileRectsScratch.data(),GLsizeiptr(tileRectsScratch.size()*sizeof(tileRectsScratch[0])));
        if(vertexLayout!=VertexLayout::tileQuad){
            gl.glEnableVertexAttribArray(0);gl.glVertexAttribDivisor(0,1);
            gl.glDisableVertexAttribArray(1);gl.glDisableVertexAttribArray(2);
            vertexLayout=VertexLayout::tileQuad;
        }
        gl.glVertexAttribIPointer(0,4,GL_INT,sizeof(tileRectsScratch[0]),reinterpret_cast<const void*>(baseOffset));
        gl.glDrawArraysInstanced(GL_TRIANGLES,0,6,GLsizei(tileRectsScratch.size()));
        ++counters.drawCalls;++counters.drawInstances;
    }
    void uploadNativeSubImage(Surface& s,int x,int y,int width,int height,const std::uint32_t* words){
        const std::size_t count=std::size_t(width)*height;
        const std::size_t bpp=(s.format.bits==8)?1u:(s.format.bits==16)?2u:4u;
        const GLenum uploadType=(s.format.bits==8)?GL_UNSIGNED_BYTE:(s.format.bits==16)?GL_UNSIGNED_SHORT:GL_UNSIGNED_INT;
        const GLsizeiptr totalBytes=GLsizeiptr(count*bpp);
        const GLsizeiptr alignedBytes=(totalBytes+15)&~GLsizeiptr(15);
        const bool needAlign1=((std::size_t(width)*bpp)&3u)!=0u;
        auto packInto=[&](std::uint8_t* dst){
            if(s.format.bits==8){
                for(std::size_t i=0;i<count;++i)dst[i]=static_cast<std::uint8_t>(words[i]);
            }else if(s.format.bits==16){
                auto* out=reinterpret_cast<std::uint16_t*>(dst);
                for(std::size_t i=0;i<count;++i)out[i]=static_cast<std::uint16_t>(words[i]);
            }else{
                std::memcpy(dst,words,count*sizeof(std::uint32_t));
            }
        };
        gl.glActiveTexture(GL_TEXTURE0);
        gl.glBindTexture(GL_TEXTURE_2D,s.native);
        if(bufferStorage&&!softwareRasterizer&&alignedBytes<=kPboRingSegmentBytes){
            if(!pboRingBuffer){
                gl.glGenBuffers(1,&pboRingBuffer);
                gl.glBindBuffer(GL_PIXEL_UNPACK_BUFFER,pboRingBuffer);
                const GLsizeiptr ringBytes=kPboRingSegmentBytes*GLsizeiptr(kPboRingSegments);
                const GLbitfield flags=GL_MAP_WRITE_BIT|kMapPersistentBit|kMapCoherentBit;
                bufferStorage(GL_PIXEL_UNPACK_BUFFER,ringBytes,nullptr,flags);
                if(void* mapped=gl.glMapBufferRange(GL_PIXEL_UNPACK_BUFFER,0,ringBytes,flags)){
                    pboRingMapped=static_cast<std::uint8_t*>(mapped);
                    pboRingSegment=0;
                    pboRingOffset=0;
                }else{
                    gl.glBindBuffer(GL_PIXEL_UNPACK_BUFFER,0);
                    gl.glDeleteBuffers(1,&pboRingBuffer);
                    pboRingBuffer=0;
                }
            }
            if(pboRingMapped){
                if(pboRingOffset+alignedBytes>kPboRingSegmentBytes){
                    if(pboRingSyncs[pboRingSegment])gl.glDeleteSync(pboRingSyncs[pboRingSegment]);
                    pboRingSyncs[pboRingSegment]=gl.glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);
                    pboRingSegment=(pboRingSegment+1u)%kPboRingSegments;
                    if(GLsync sync=pboRingSyncs[pboRingSegment]){
                        GLenum waitStatus=GL_TIMEOUT_EXPIRED;
                        while(waitStatus==GL_TIMEOUT_EXPIRED)
                            waitStatus=gl.glClientWaitSync(sync,GL_SYNC_FLUSH_COMMANDS_BIT,1000000000ull);
                        gl.glDeleteSync(sync);
                        pboRingSyncs[pboRingSegment]=nullptr;
                        if(waitStatus==GL_WAIT_FAILED)throw GraphicsFailure("Cannot synchronize persistent PBO ring buffer");
                    }
                    pboRingOffset=0;
                }
                const GLintptr base=GLintptr(pboRingSegment)*kPboRingSegmentBytes+pboRingOffset;
                packInto(pboRingMapped+base);
                pboRingOffset+=alignedBytes;
                gl.glBindBuffer(GL_PIXEL_UNPACK_BUFFER,pboRingBuffer);
                if(needAlign1)gl.glPixelStorei(GL_UNPACK_ALIGNMENT,1);
                gl.glTexSubImage2D(GL_TEXTURE_2D,0,x,y,width,height,GL_RED_INTEGER,uploadType,reinterpret_cast<const void*>(base));
                if(needAlign1)gl.glPixelStorei(GL_UNPACK_ALIGNMENT,4);
                gl.glBindBuffer(GL_PIXEL_UNPACK_BUFFER,0);
                return;
            }
        }
        if(s.format.bits==32){
            gl.glTexSubImage2D(GL_TEXTURE_2D,0,x,y,width,height,GL_RED_INTEGER,GL_UNSIGNED_INT,words);
        }else{
            uploadPackScratch.resize(std::size_t(totalBytes));
            packInto(uploadPackScratch.data());
            if(needAlign1)gl.glPixelStorei(GL_UNPACK_ALIGNMENT,1);
            gl.glTexSubImage2D(GL_TEXTURE_2D,0,x,y,width,height,GL_RED_INTEGER,uploadType,uploadPackScratch.data());
            if(needAlign1)gl.glPixelStorei(GL_UNPACK_ALIGNMENT,4);
        }
    }
    void uploadTboTriplet(const void* const data[3],const GLsizeiptr sizes[3],const GLenum formats[3]){
        if(!blendTextures[0])gl.glGenTextures(3,blendTextures.data());
        const GLsizeiptr align=std::max<GLsizeiptr>(16,tboOffsetAlignment);
        GLsizeiptr aligned[3]{};
        GLsizeiptr total=0;
        const bool allNonEmpty=sizes[0]>0&&sizes[1]>0&&sizes[2]>0;
        for(unsigned i=0;i<3;++i){
            aligned[i]=((sizes[i]+align-1)/align)*align;
            total+=aligned[i];
        }
        if(bufferStorage&&texBufferRange&&allNonEmpty&&total<=kTboRingSegmentBytes){
            if(!tboRingBuffer){
                gl.glGenBuffers(1,&tboRingBuffer);
                gl.glBindBuffer(GL_TEXTURE_BUFFER,tboRingBuffer);
                const GLsizeiptr totalBytes=kTboRingSegmentBytes*GLsizeiptr(kTboRingSegments);
                const GLbitfield flags=GL_MAP_WRITE_BIT|kMapPersistentBit|kMapCoherentBit;
                bufferStorage(GL_TEXTURE_BUFFER,totalBytes,nullptr,flags);
                if(void* mapped=gl.glMapBufferRange(GL_TEXTURE_BUFFER,0,totalBytes,flags)){
                    tboRingMapped=static_cast<std::uint8_t*>(mapped);
                    tboRingSegment=0;
                    tboRingOffset=0;
                }else{
                    gl.glDeleteBuffers(1,&tboRingBuffer);
                    tboRingBuffer=0;
                    texBufferRange=nullptr;
                }
            }
            if(tboRingMapped){
                if(tboRingOffset+total>kTboRingSegmentBytes){
                    if(tboRingSyncs[tboRingSegment])gl.glDeleteSync(tboRingSyncs[tboRingSegment]);
                    tboRingSyncs[tboRingSegment]=gl.glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);
                    tboRingSegment=(tboRingSegment+1u)%kTboRingSegments;
                    if(GLsync sync=tboRingSyncs[tboRingSegment]){
                        GLenum waitStatus=GL_TIMEOUT_EXPIRED;
                        while(waitStatus==GL_TIMEOUT_EXPIRED)
                            waitStatus=gl.glClientWaitSync(sync,GL_SYNC_FLUSH_COMMANDS_BIT,1000000000ull);
                        gl.glDeleteSync(sync);
                        tboRingSyncs[tboRingSegment]=nullptr;
                        if(waitStatus==GL_WAIT_FAILED)throw GraphicsFailure("Cannot synchronize persistent TBO ring buffer");
                    }
                    tboRingOffset=0;
                }
                GLintptr base=GLintptr(tboRingSegment)*kTboRingSegmentBytes+tboRingOffset;
                for(unsigned i=0;i<3;++i){
                    std::memcpy(tboRingMapped+base,data[i],std::size_t(sizes[i]));
                    gl.glActiveTexture(GL_TEXTURE4+i);
                    gl.glBindTexture(GL_TEXTURE_BUFFER,blendTextures[i]);
                    texBufferRange(GL_TEXTURE_BUFFER,formats[i],tboRingBuffer,base,sizes[i]);
                    base+=aligned[i];
                }
                tboRingOffset+=total;
                return;
            }
        }
        if(!blendBuffers[0])gl.glGenBuffers(3,blendBuffers.data());
        for(unsigned i=0;i<3;++i){
            gl.glBindBuffer(GL_TEXTURE_BUFFER,blendBuffers[i]);
            gl.glBufferData(GL_TEXTURE_BUFFER,sizes[i],data[i],GL_STREAM_DRAW);
            gl.glActiveTexture(GL_TEXTURE4+i);
            gl.glBindTexture(GL_TEXTURE_BUFFER,blendTextures[i]);
            gl.glTexBuffer(GL_TEXTURE_BUFFER,formats[i],blendBuffers[i]);
        }
    }
    void flushComposites(){
        if(blends.empty())return;
        Current current(context,surface,batchDepth>0);auto& dst=*blendDestination;
        // Fast path for isolated single-item non-paletted blends (e.g. creature projected
        // shadows or lone additive rectangles): avoid building the 32x32 tile grid and
        // allocating 3 texture buffer objects on the GPU.
        if(blends.size()==1u&&(blends[0].metadata[0]==6||(blends[0].metadata[0]!=0&&blends[0].metadata[1]<0))){
            const auto b=blends[0];
            const GLuint srcTex=blendSource,maskTex=blendMaskTexture,wordMask=blendWordMask;
            clearTiles(dst,blendBounds,kTileBlend);
            blends.clear();blendReferences=0;blendDestination=nullptr;blendSource=0;blendMaskTexture=0;blendWordMask=0;blendBounds={};
            attach(dst.native,dst.width,dst.height);setScissor(true);
            gl.glScissor(b.rectangle[0],b.rectangle[1],b.rectangle[2],b.rectangle[3]);
            textureBarrier();
            useProgram(compositing->programId());
            if(b.metadata[0]==6){
                for(unsigned unit=0;unit<3;++unit){gl.glActiveTexture(GL_TEXTURE0+unit);gl.glBindTexture(GL_TEXTURE_2D,dst.native);}
                gl.glUniform1i(compositeUniforms.mode,6);
                gl.glUniform2i(compositeUniforms.oldOrigin,0,0);
                gl.glUniform3ui(compositeUniforms.additive,GLuint(b.source[0]),GLuint(b.source[1]),GLuint(b.metadata[1]));
            }else{
                gl.glActiveTexture(GL_TEXTURE0);gl.glBindTexture(GL_TEXTURE_2D,srcTex);
                gl.glActiveTexture(GL_TEXTURE1);gl.glBindTexture(GL_TEXTURE_2D,maskTex);
                gl.glActiveTexture(GL_TEXTURE2);gl.glBindTexture(GL_TEXTURE_2D,dst.native);
                selectPalette(compositeUniforms.indexed,compositeUniforms.palette,compositePalette,nullptr);
                gl.glUniform2i(compositeUniforms.sourceOrigin,b.source[0],b.source[1]);
                gl.glUniform2i(compositeUniforms.destinationOrigin,b.rectangle[0],b.rectangle[1]);
                gl.glUniform2i(compositeUniforms.oldOrigin,0,0);
                gl.glUniform1i(compositeUniforms.stride,dst.width);
                gl.glUniform1i(compositeUniforms.height,dst.height);
                gl.glUniform1i(compositeUniforms.mode,b.metadata[0]);
                gl.glUniform1ui(compositeUniforms.blendMask,wordMask);
            }
            draw(3);check();
            return;
        }
        const Rect area=blendBounds;
        const int tx0=area.left/32,ty0=area.top/32;
        const int subCols=(area.right-1)/32-tx0+1,subRows=(area.bottom-1)/32-ty0+1;
        blendHeads.assign(std::size_t(subCols)*subRows,{0,0});
        const auto tiles=[&](const auto& instance,const auto& visit){
            const auto r=destinationRect(instance.rectangle);
            for(int y=r.top/32-ty0;y<=(r.bottom-1)/32-ty0;++y)
                for(int x=r.left/32-tx0;x<=(r.right-1)/32-tx0;++x)
                    visit(y*subCols+x);
        };
        for(const auto& instance:blends)tiles(instance,[&](int tile){++blendHeads[tile][1];});
        GLuint offset=0;for(auto& head:blendHeads){head[0]=offset;offset+=head[1];}
        blendRefs.resize(offset);blendCursor.resize(blendHeads.size());
        for(std::size_t i=0;i<blendHeads.size();++i)blendCursor[i]=blendHeads[i][0];
        // Appending by command index preserves original blend order in each
        // tile, including overlapping rectangles and transparent coverage.
        for(std::size_t i=0;i<blends.size();++i)tiles(blends[i],[&](int tile){blendRefs[blendCursor[tile]++]=GLuint(i);});
        const void* data[3]={blends.data(),blendHeads.data(),blendRefs.data()};
        const GLsizeiptr sizes[3]={GLsizeiptr(blends.size()*sizeof(BlendInstance)),GLsizeiptr(blendHeads.size()*sizeof(blendHeads[0])),GLsizeiptr(blendRefs.size()*sizeof(GLuint))};
        const GLenum formats[3]={GL_RGBA32I,GL_RG32UI,GL_R32UI};
        uploadTboTriplet(data,sizes,formats);
        attach(dst.native,dst.width,dst.height);setScissor(false);textureBarrier();
        useProgram(blending->programId());
        const GLuint safeSrc=blendSource?blendSource:dst.native;
        const GLuint safeMask=blendMaskTexture?blendMaskTexture:dst.native;
        for(unsigned unit=0;unit<4;++unit){gl.glActiveTexture(GL_TEXTURE0+unit);
            gl.glBindTexture(GL_TEXTURE_2D,unit==0?safeSrc:unit==1?safeMask:unit==2?dst.native:paletteBank?paletteBank:safeSrc);}
        gl.glUniform1ui(blendUniforms.blendMask,blendWordMask);
        gl.glUniform2i(blendUniforms.tileOrigin,tx0,ty0);
        gl.glUniform1i(blendUniforms.tileColumns,subCols);
        gl.glUniform2i(blendUniforms.canvasSize,dst.width,dst.height);
        clearTiles(dst,blendBounds,kTileBlend);
        blends.clear();blendReferences=0;blendDestination=nullptr;blendSource=0;blendMaskTexture=0;blendWordMask=0;blendBounds={};
        drawTileQuads(dst,tx0,ty0,subCols,subRows);check();
    }
    void queueBlend(Surface& src,Surface& mask,Surface& dst,Rect r,int x,int y,CompositeMode mode,
                    GLuint wordMask,const std::array<std::uint16_t,256>* palette,std::uint64_t paletteStamp=0){
        const Rect destination{x,y,x+r.right-r.left,y+r.bottom-r.top};
        if(displaceConflicts(dst,destination,src.native,mask.native))flushDisplacements();
        if(copyConflicts(dst,destination,src.native,mask.native))flushCopyInstances();
        const auto references=std::size_t((destination.right-1)/32-destination.left/32+1)*((destination.bottom-1)/32-destination.top/32+1);
        if(!blends.empty()&&(blendDestination!=&dst||(blendSource&&blendSource!=src.native)||(blendMaskTexture&&blendMaskTexture!=mask.native)||blendWordMask!=wordMask||blends.size()==512||blendReferences+references>65536)){
            flushComposites();
        }
        GLint row=-1;if(palette)row=GLint(paletteRow(*palette,paletteStamp));
        if(blends.empty()){blendDestination=&dst;blendSource=src.native;blendMaskTexture=mask.native;blendWordMask=wordMask;blendBounds=destination;}
        else{if(!blendSource){blendSource=src.native;blendMaskTexture=mask.native;}
             blendBounds={std::min(blendBounds.left,destination.left),std::min(blendBounds.top,destination.top),
                          std::max(blendBounds.right,destination.right),std::max(blendBounds.bottom,destination.bottom)};}
        damage(dst,destination);markTiles(dst,destination,kTileBlend,std::uint16_t(blends.size()));blendReferences+=references;blends.push_back({{x,y,r.right-r.left,r.bottom-r.top},{r.left,r.top},{GLint(mode),row}});++counters.copies;
    }
    void queueAdditiveRect(Surface& dst,Rect r,const std::array<std::uint16_t,3>& channels){
        if(displaceConflicts(dst,r))flushDisplacements();
        if(copyConflicts(dst,r))flushCopyInstances();
        const auto references=std::size_t((r.right-1)/32-r.left/32+1)*((r.bottom-1)/32-r.top/32+1);
        if(!blends.empty()&&(blendDestination!=&dst||blendWordMask!=0x7befu||blends.size()==512||blendReferences+references>65536))flushComposites();
        if(blends.empty()){blendDestination=&dst;blendSource=0;blendMaskTexture=0;blendWordMask=0x7befu;blendBounds=r;}
        else blendBounds={std::min(blendBounds.left,r.left),std::min(blendBounds.top,r.top),
                          std::max(blendBounds.right,r.right),std::max(blendBounds.bottom,r.bottom)};
        damage(dst,r);markTiles(dst,r,kTileBlend,std::uint16_t(blends.size()));blendReferences+=references;
        blends.push_back({{r.left,r.top,r.right-r.left,r.bottom-r.top},{GLint(channels[0]),GLint(channels[1])},{6,GLint(channels[2])}});
        ++counters.copies;
    }
    void flushForUpload(Surface& target,Rect region){
        if(!uploadDependencies){flushCopies();return;}
        // Every sampler uses integer texelFetch: disjoint source rectangles
        // have no filtering halo. Pending destination writes are checked too.
        const auto affected=[&](Surface* dst,GLuint source,GLuint mask,const Rect& bounds,const auto& list){
            if(list.empty())return false;
            const bool matchDst=(dst==&target);
            const bool matchSrc=(target.native==source||target.native==mask);
            if(!matchDst&&!matchSrc)return false;
            if(matchDst&&!matchSrc&&!intersects(region,bounds))return false;
            return std::any_of(list.begin(),list.end(),[&](const auto& i){
                const auto d=destinationRect(i.rectangle);
                const Rect sampled{i.source[0],i.source[1],i.source[0]+i.rectangle[2],i.source[1]+i.rectangle[3]};
                return (matchDst&&intersects(region,d))||(matchSrc&&intersects(region,sampled));});
        };
        const bool displaceAffected=!displaces.empty()&&
            (displaceDestination==&target||target.native==displaceMask||target.native==displaceCopySource||target.native==displaceCopyMask)&&
            std::any_of(displaces.begin(),displaces.end(),[&](const DisplaceEntry& d){
            const Rect sampled{d.cmd.source[0],d.cmd.source[1],d.cmd.source[0]+d.cmd.rectangle[2],d.cmd.source[1]+d.cmd.rectangle[3]};
            if(d.cmd.source[3]==0){
                return (displaceDestination==&target&&intersects(region,d.writeRect))||
                       ((target.native==displaceCopySource||target.native==displaceCopyMask)&&intersects(region,sampled));
            }
            return (displaceDestination==&target&&(intersects(region,d.writeRect)||intersects(region,d.readRect)))||
                   (target.native==displaceMask&&intersects(region,sampled));});
        if(displaceAffected||affected(copyDestination,copySource,copyMask,copyBounds,instances)||affected(blendDestination,blendSource,blendMaskTexture,blendBounds,blends))flushCopies();
    }
    void flushDisplacements(){
        if(displaces.empty())return;
        Current current(context,surface,batchDepth>0);
        auto& dst=*displaceDestination;
        const GLuint maskTex=displaceMask;
        const unsigned period=displaceRowPeriod;
        const auto offsets=displaceRowOffsets;
        const Rect readArea=displaceReadArea;
        const Rect writeArea=displaceWriteArea;
        const bool hasCopy=displaceHasCopy;
        const GLuint copySrcTex=displaceCopySource;
        const GLuint copyMaskTex=displaceCopyMask;
        const bool copyIdx=displaceCopyIndexed;
        const auto copyK=displaceCopyKey;
        const std::uint32_t copyKM=displaceCopyKeyMask;
        const int tx0=writeArea.left/32,ty0=writeArea.top/32;
        const int subCols=(writeArea.right-1)/32-tx0+1,subRows=(writeArea.bottom-1)/32-ty0+1;
        // Move pending displacement state out and take the frozen snapshot BEFORE
        // populating shared blendHeads/blendRefs: snapshot(dst, readArea, false) may
        // flush overlapping blends via flushComposites(), which also reuses
        // blendHeads/blendRefs/blendCursor.
        displacePendingScratch.clear();
        displacePendingScratch.swap(displaces);
        auto& pendingDisplaces=displacePendingScratch;
        clearTiles(dst,{std::min(writeArea.left,readArea.left),std::min(writeArea.top,readArea.top),
                        std::max(writeArea.right,readArea.right),std::max(writeArea.bottom,readArea.bottom)},kTileDisplace);
        displaceReferences=0;displaceOnlyCount=0;
        displaceDestination=nullptr;displaceMask=0;displaceRowPeriod=0;
        displaceReadArea={};displaceWriteArea={};
        displaceHasCopy=false;displaceCopySource=0;displaceCopyMask=0;
        displaceCopyKey.reset();displaceCopyKeyMask=UINT32_MAX;displaceCopyIndexed=false;
        const auto frozen=snapshot(dst,readArea,false);
        blendHeads.assign(std::size_t(subCols)*subRows,{0,0});
        displaceCmdScratch.clear();displaceCmdScratch.reserve(pendingDisplaces.size());
        for(const auto& d:pendingDisplaces){
            displaceCmdScratch.push_back(d.cmd);
            for(int ty=d.writeRect.top/32-ty0;ty<=(d.writeRect.bottom-1)/32-ty0;++ty)
                for(int tx=d.writeRect.left/32-tx0;tx<=(d.writeRect.right-1)/32-tx0;++tx)
                    ++blendHeads[std::size_t(ty)*subCols+tx][1];
        }
        GLuint total=0;blendCursor.resize(blendHeads.size());
        for(std::size_t i=0;i<blendHeads.size();++i){blendHeads[i][0]=total;blendCursor[i]=total;total+=blendHeads[i][1];}
        blendRefs.resize(total);
        for(GLuint c=0;c<pendingDisplaces.size();++c){
            const auto& wr=pendingDisplaces[c].writeRect;
            for(int ty=wr.top/32-ty0;ty<=(wr.bottom-1)/32-ty0;++ty)
                for(int tx=wr.left/32-tx0;tx<=(wr.right-1)/32-tx0;++tx)
                    blendRefs[blendCursor[std::size_t(ty)*subCols+tx]++]=c;
        }
        const void* data[3]={displaceCmdScratch.data(),blendHeads.data(),blendRefs.data()};
        const GLsizeiptr sizes[3]={GLsizeiptr(displaceCmdScratch.size()*sizeof(DisplaceCommand)),GLsizeiptr(blendHeads.size()*sizeof(blendHeads[0])),GLsizeiptr(blendRefs.size()*sizeof(GLuint))};
        const GLenum formats[3]={GL_RGBA32I,GL_RG32UI,GL_R32UI};
        uploadTboTriplet(data,sizes,formats);
        attach(dst.native,dst.width,dst.height);setScissor(false);
        gl.glActiveTexture(GL_TEXTURE0);gl.glBindTexture(GL_TEXTURE_2D,hasCopy?copySrcTex:maskTex);
        gl.glActiveTexture(GL_TEXTURE1);gl.glBindTexture(GL_TEXTURE_2D,maskTex);
        gl.glActiveTexture(GL_TEXTURE2);gl.glBindTexture(GL_TEXTURE_2D,frozen);
        gl.glActiveTexture(GL_TEXTURE3);gl.glBindTexture(GL_TEXTURE_2D,(hasCopy&&copyIdx&&paletteBank)?paletteBank:(hasCopy?copySrcTex:maskTex));
        gl.glActiveTexture(GL_TEXTURE7);gl.glBindTexture(GL_TEXTURE_2D,(hasCopy&&copyMaskTex)?copyMaskTex:maskTex);
        useProgram(displaceBatch->programId());
        gl.glUniform2i(displaceBatchUniforms.oldOrigin,readArea.left,readArea.top);
        gl.glUniform2i(displaceBatchUniforms.tileOrigin,tx0,ty0);
        gl.glUniform2i(displaceBatchUniforms.tileGridSize,subCols,subRows);
        gl.glUniform1iv(displaceBatchUniforms.rowOffsets,16,offsets.data());
        gl.glUniform1i(displaceBatchUniforms.rowPeriod,int(period));
        gl.glUniform1i(displaceBatchUniforms.stride,dst.width);
        gl.glUniform1i(displaceBatchUniforms.height,dst.height);
        gl.glUniform1i(displaceBatchUniforms.copyHasMask,hasCopy&&copyMaskTex!=0);
        gl.glUniform1i(displaceBatchUniforms.copyHasKey,hasCopy&&copyK.has_value());
        gl.glUniform1ui(displaceBatchUniforms.copySourceKey,copyK.value_or(0));
        gl.glUniform1ui(displaceBatchUniforms.copyKeyMask,copyKM);
        gl.glUniform2i(displaceBatchUniforms.canvasSize,dst.width,dst.height);
        drawTileQuads(dst,tx0,ty0,subCols,subRows);check();
    }
    void queueDisplace(Surface& mask,Surface& dst,Rect r,int x,int y,const SpriteComposite& c,int reach){
        const int w=r.right-r.left,h=r.bottom-r.top;
        const Rect writeRect{x,y,x+w,y+h};
        const int extraRows=(x+w-1+reach)/dst.width;
        const Rect readRect=extraRows?Rect{0,y,dst.width,std::min(dst.height,y+h+extraRows)}:Rect{x,y,x+w+reach,y+h};
        const Rect unionRect{std::min(writeRect.left,readRect.left),std::min(writeRect.top,readRect.top),
                             std::max(writeRect.right,readRect.right),std::max(writeRect.bottom,readRect.bottom)};
        if(blendConflicts(dst,unionRect,0,mask.native))flushComposites();
        if(copyConflicts(dst,unionRect,0,mask.native))flushCopyInstances();
        const auto refs=std::size_t((writeRect.right-1)/32-writeRect.left/32+1)*((writeRect.bottom-1)/32-writeRect.top/32+1);
        if(!displaces.empty()){
            const Rect mergedRead{std::min(displaceReadArea.left,readRect.left),std::min(displaceReadArea.top,readRect.top),
                                  std::max(displaceReadArea.right,readRect.right),std::max(displaceReadArea.bottom,readRect.bottom)};
            const auto prevPx=std::uint64_t(displaceReadArea.right-displaceReadArea.left)*(displaceReadArea.bottom-displaceReadArea.top);
            const auto newPx=std::uint64_t(readRect.right-readRect.left)*(readRect.bottom-readRect.top);
            const auto mergedPx=std::uint64_t(mergedRead.right-mergedRead.left)*(mergedRead.bottom-mergedRead.top);
            const std::uint64_t sparseSlack=softwareRasterizer?16384u:131072u;
            const bool sparseSnapshot=mergedPx>prevPx+newPx+sparseSlack;
            if(displaceDestination!=&dst||displaceMask!=mask.native||displaceRowPeriod!=c.rowPeriod||
               !std::equal(c.rowOffsets.begin(),c.rowOffsets.begin()+c.rowPeriod,displaceRowOffsets.begin())||
               sparseSnapshot||displaceOnlyCount==256||displaces.size()==4096||displaceReferences+refs>65536){
                flushDisplacements();
            }
        }
        if(displaces.empty()){
            displaceDestination=&dst;displaceMask=mask.native;
            displaceRowPeriod=c.rowPeriod;displaceRowOffsets=c.rowOffsets;
            displaceReadArea=readRect;displaceWriteArea=writeRect;
        }else{
            displaceReadArea={std::min(displaceReadArea.left,readRect.left),std::min(displaceReadArea.top,readRect.top),
                              std::max(displaceReadArea.right,readRect.right),std::max(displaceReadArea.bottom,readRect.bottom)};
            displaceWriteArea={std::min(displaceWriteArea.left,writeRect.left),std::min(displaceWriteArea.top,writeRect.top),
                               std::max(displaceWriteArea.right,writeRect.right),std::max(displaceWriteArea.bottom,writeRect.bottom)};
        }
        damage(dst,writeRect);
        markTiles(dst,unionRect,kTileDisplace);
        displaceReferences+=refs;
        ++displaceOnlyCount;
        displaces.push_back({{{x,y,w,h},{r.left,r.top,0,1}},writeRect,readRect});
        ++counters.copies;
    }
    void flushCopies(){flushComposites();flushCopyInstances();flushDisplacements();}
    GLintptr uploadInstanceBuffer(const void* data,GLsizeiptr bytes){
        if(!copyVboSubDataEnabled){
            if(!copyBuffer)gl.glGenBuffers(1,&copyBuffer);
            gl.glBindBuffer(GL_ARRAY_BUFFER,copyBuffer);
            copyBufferBound=true;
            gl.glBufferData(GL_ARRAY_BUFFER,bytes,data,GL_STREAM_DRAW);
            return 0;
        }
        const GLsizeiptr alignedBytes=(bytes+15)&~GLsizeiptr(15);
        if(bufferStorage && alignedBytes<=kCopyRingSegmentBytes){
            if(!copyBuffer){
                gl.glGenBuffers(1,&copyBuffer);
                gl.glBindBuffer(GL_ARRAY_BUFFER,copyBuffer);
                copyBufferBound=true;
                const GLsizeiptr totalBytes=kCopyRingSegmentBytes*GLsizeiptr(kCopyRingSegments);
                const GLbitfield flags=GL_MAP_WRITE_BIT|kMapPersistentBit|kMapCoherentBit;
                bufferStorage(GL_ARRAY_BUFFER,totalBytes,nullptr,flags);
                if(void* mapped=gl.glMapBufferRange(GL_ARRAY_BUFFER,0,totalBytes,flags)){
                    copyMapped=static_cast<std::uint8_t*>(mapped);
                    copyBufferCapacity=totalBytes;
                    copyRingSegment=0;
                    copyRingOffset=0;
                }else{
                    gl.glDeleteBuffers(1,&copyBuffer);
                    copyBuffer=0;
                    copyBufferBound=false;
                    bufferStorage=nullptr;
                }
            }
            if(copyMapped){
                if(!copyBufferBound){gl.glBindBuffer(GL_ARRAY_BUFFER,copyBuffer);copyBufferBound=true;}
                if(copyRingOffset+alignedBytes>kCopyRingSegmentBytes){
                    if(copyRingSyncs[copyRingSegment])gl.glDeleteSync(copyRingSyncs[copyRingSegment]);
                    copyRingSyncs[copyRingSegment]=gl.glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);
                    copyRingSegment=(copyRingSegment+1u)%kCopyRingSegments;
                    if(GLsync sync=copyRingSyncs[copyRingSegment]){
                        GLenum waitStatus=GL_TIMEOUT_EXPIRED;
                        while(waitStatus==GL_TIMEOUT_EXPIRED)
                            waitStatus=gl.glClientWaitSync(sync,GL_SYNC_FLUSH_COMMANDS_BIT,1000000000ull);
                        gl.glDeleteSync(sync);
                        copyRingSyncs[copyRingSegment]=nullptr;
                        if(waitStatus==GL_WAIT_FAILED)throw GraphicsFailure("Cannot synchronize persistent instance ring buffer");
                    }
                    copyRingOffset=0;
                }
                const GLintptr offset=GLintptr(copyRingSegment)*kCopyRingSegmentBytes+copyRingOffset;
                std::memcpy(copyMapped+offset,data,std::size_t(bytes));
                copyRingOffset+=alignedBytes;
                return offset;
            }
        }
        if(copyMapped){
            for(GLsync& sync:copyRingSyncs){if(sync){gl.glDeleteSync(sync);sync=nullptr;}}
            gl.glBindBuffer(GL_ARRAY_BUFFER,copyBuffer);
            gl.glUnmapBuffer(GL_ARRAY_BUFFER);
            copyMapped=nullptr;
            gl.glDeleteBuffers(1,&copyBuffer);
            copyBuffer=0;
            copyBufferBound=false;
            copyBufferCapacity=0;
            copyRingOffset=0;
            bufferStorage=nullptr;
        }
        if(!copyBuffer){
            gl.glGenBuffers(1,&copyBuffer);
            gl.glBindBuffer(GL_ARRAY_BUFFER,copyBuffer);
            copyBufferBound=true;
            copyBufferCapacity=std::max(kCopyRingSegmentBytes,alignedBytes);
            gl.glBufferData(GL_ARRAY_BUFFER,copyBufferCapacity,nullptr,GL_STREAM_DRAW);
            copyRingOffset=0;
        }else if(!copyBufferBound){
            gl.glBindBuffer(GL_ARRAY_BUFFER,copyBuffer);
            copyBufferBound=true;
        }
        if(alignedBytes>copyBufferCapacity){
            copyBufferCapacity=std::max(copyBufferCapacity*2,alignedBytes);
            gl.glBufferData(GL_ARRAY_BUFFER,copyBufferCapacity,nullptr,GL_STREAM_DRAW);
            copyRingOffset=0;
        }else if(copyRingOffset+alignedBytes>copyBufferCapacity){
            gl.glBufferData(GL_ARRAY_BUFFER,copyBufferCapacity,nullptr,GL_STREAM_DRAW);
            copyRingOffset=0;
        }
        const GLintptr offset=copyRingOffset;
        if(void* mapped=gl.glMapBufferRange(GL_ARRAY_BUFFER,offset,bytes,GL_MAP_WRITE_BIT|GL_MAP_UNSYNCHRONIZED_BIT)){
            std::memcpy(mapped,data,std::size_t(bytes));
            gl.glUnmapBuffer(GL_ARRAY_BUFFER);
        }else{
            gl.glBufferSubData(GL_ARRAY_BUFFER,offset,bytes,data);
        }
        copyRingOffset+=alignedBytes;
        return offset;
    }
    void flushCopyInstances(){
        if(instances.empty())return;
        Current current(context,surface,batchDepth>0);auto& dst=*copyDestination;
        attach(dst.native,dst.width,dst.height);setScissor(false);
        gl.glActiveTexture(GL_TEXTURE0);gl.glBindTexture(GL_TEXTURE_2D,copySource);
        gl.glActiveTexture(GL_TEXTURE1);gl.glBindTexture(GL_TEXTURE_2D,copyMask?copyMask:copySource);
        gl.glActiveTexture(GL_TEXTURE2);
        if(copyIndexed){
            if(!paletteCacheEnabled){
                if(!paletteBank)paletteBank=texture(GL_R16UI,GL_RED_INTEGER,GL_UNSIGNED_SHORT,256,64,nullptr);
                gl.glBindTexture(GL_TEXTURE_2D,paletteBank);
                gl.glTexSubImage2D(GL_TEXTURE_2D,0,0,0,256,GLsizei(instancePalettes.size()),GL_RED_INTEGER,GL_UNSIGNED_SHORT,instancePalettes.data());
                const auto paletteBytes=std::uint64_t(256)*instancePalettes.size()*sizeof(std::uint16_t);
                uploadBytes(paletteBytes);++counters.paletteTextureUploadCalls;counters.paletteTextureUploadBytes+=paletteBytes;++counters.paletteUpdates;
            }else gl.glBindTexture(GL_TEXTURE_2D,paletteBank);
        }else gl.glBindTexture(GL_TEXTURE_2D,copySource);
        useProgram(copying->programId());
        gl.glUniform1i(instanceUniforms.hasMask,copyMask!=0);gl.glUniform1i(instanceUniforms.hasKey,copyKey.has_value());
        gl.glUniform1ui(instanceUniforms.sourceKey,copyKey.value_or(0));gl.glUniform1ui(instanceUniforms.keyMask,instanceKeyMask);
        gl.glUniform2i(copyCanvasSize,dst.width,dst.height);
        const GLintptr baseOffset=uploadInstanceBuffer(instances.data(),GLsizeiptr(instances.size()*sizeof(CopyInstance)));
        if(vertexLayout!=VertexLayout::copy){
            gl.glEnableVertexAttribArray(0);gl.glVertexAttribDivisor(0,1);
            gl.glEnableVertexAttribArray(1);gl.glVertexAttribDivisor(1,1);
            gl.glEnableVertexAttribArray(2);gl.glVertexAttribDivisor(2,1);
            vertexLayout=VertexLayout::copy;
        }
        gl.glVertexAttribIPointer(0,4,GL_INT,sizeof(CopyInstance),reinterpret_cast<const void*>(baseOffset));
        gl.glVertexAttribIPointer(1,2,GL_INT,sizeof(CopyInstance),reinterpret_cast<const void*>(baseOffset+GLintptr(sizeof(std::array<GLint,4>))));
        gl.glVertexAttribIPointer(2,1,GL_INT,sizeof(CopyInstance),reinterpret_cast<const void*>(baseOffset+GLintptr(sizeof(std::array<GLint,4>)+sizeof(std::array<GLint,2>))));
        gl.glDrawArraysInstanced(GL_TRIANGLES,0,6,GLsizei(instances.size()));
        ++counters.drawCalls;counters.drawInstances+=instances.size();
        ++counters.copyBatches;counters.maxCopyBatch=std::max(counters.maxCopyBatch,std::uint64_t(instances.size()));
        clearTiles(dst,copyBounds,kTileCopy);
        instances.clear();instancePalettes.clear();copyDestination=nullptr;copySource=0;copyMask=0;copyBounds={};copyIndexed=false;check();
    }
    void copyTexture(GLuint sourceTexture,GLuint maskTexture,Surface& dst,Rect r,int x,int y,
                     std::optional<std::uint32_t> key,std::uint32_t keyMask=UINT32_MAX,const std::array<std::uint16_t,256>* palette=nullptr,
                     std::uint64_t paletteStamp=0){
        const Rect destRect{x,y,x+r.right-r.left,y+r.bottom-r.top};
        const auto area=std::uint64_t(r.right-r.left)*(r.bottom-r.top);
        const bool canBatchCopy=batchDepth && (maskTexture || key || palette || (opaqueBatchEnabled&&area<=4096));
        if(!canBatchCopy){
            flushCopies();
        }else{
            const bool hitBlend=blendConflicts(dst,destRect,sourceTexture,maskTexture);
            const bool hitDisp=displaceConflicts(dst,destRect,sourceTexture,maskTexture);
            std::optional<unsigned> resolvedPaletteRow;
            if(hitBlend && hitDisp){
                flushCopies();
            }else if(hitBlend){
                const auto refs=std::size_t((destRect.right-1)/32-destRect.left/32+1)*((destRect.bottom-1)/32-destRect.top/32+1);
                const bool blendSourceConflict=blendDestination&&(blendDestination->native==sourceTexture||blendDestination->native==maskTexture);
                const bool hasCopyConflict=copyConflicts(dst,destRect,sourceTexture,maskTexture);
                const bool canAbsorbBlend=!key&&maskTexture!=0&&(!palette||paletteCacheEnabled)&&!blendSourceConflict&&
                    (!hasCopyConflict||instances.size()<16)&&
                    blendDestination==&dst&&blends.size()<512&&blendReferences+refs<=65536&&
                    (!blendSource||(blendSource==sourceTexture&&blendMaskTexture==maskTexture));
                if(canAbsorbBlend){
                    if(hasCopyConflict)flushCopyInstances();
                    if(palette)resolvedPaletteRow=paletteRow(*palette,paletteStamp);
                    if(!blends.empty()){
                        if(!blendSource){blendSource=sourceTexture;blendMaskTexture=maskTexture;}
                        blendBounds={std::min(blendBounds.left,destRect.left),std::min(blendBounds.top,destRect.top),
                                     std::max(blendBounds.right,destRect.right),std::max(blendBounds.bottom,destRect.bottom)};
                        damage(dst,destRect);
                        markTiles(dst,destRect,kTileBlend,std::uint16_t(blends.size()));
                        blendReferences+=refs;
                        blends.push_back({{x,y,r.right-r.left,r.bottom-r.top},{r.left,r.top},{0,palette?GLint(*resolvedPaletteRow):-1}});
                        ++counters.copies;return;
                    }
                }else{
                    flushComposites();
                }
            }else if(hitDisp){
                const auto refs=std::size_t((destRect.right-1)/32-destRect.left/32+1)*((destRect.bottom-1)/32-destRect.top/32+1);
                const bool dispSourceConflict=displaceDestination&&(displaceDestination->native==sourceTexture||displaceDestination->native==maskTexture);
                const bool hasCopyConflict=copyConflicts(dst,destRect,sourceTexture,maskTexture);
                const bool canAbsorbDisp=!dispSourceConflict&&displaceDestination==&dst&&
                    (!palette||paletteCacheEnabled)&&
                    (!hasCopyConflict||instances.size()<16)&&
                    displaces.size()<4096&&displaceReferences+refs<=65536&&
                    (!displaceHasCopy||(displaceCopySource==sourceTexture&&displaceCopyMask==maskTexture&&
                                        displaceCopyKey==key&&displaceCopyKeyMask==keyMask));
                if(canAbsorbDisp){
                    if(hasCopyConflict)flushCopyInstances();
                    if(palette)resolvedPaletteRow=paletteRow(*palette,paletteStamp);
                    if(!displaces.empty()){
                        if(!displaceHasCopy){
                            displaceHasCopy=true;displaceCopySource=sourceTexture;displaceCopyMask=maskTexture;
                            displaceCopyKey=key;displaceCopyKeyMask=keyMask;displaceCopyIndexed=palette!=nullptr;
                        }else if(palette){
                            displaceCopyIndexed=true;
                        }
                        displaceWriteArea={std::min(displaceWriteArea.left,destRect.left),std::min(displaceWriteArea.top,destRect.top),
                                           std::max(displaceWriteArea.right,destRect.right),std::max(displaceWriteArea.bottom,destRect.bottom)};
                        damage(dst,destRect);
                        markTiles(dst,destRect,kTileDisplace);
                        displaceReferences+=refs;
                        displaces.push_back({{{x,y,r.right-r.left,r.bottom-r.top},{r.left,r.top,palette?GLint(*resolvedPaletteRow):-1,0}},destRect,destRect});
                        ++counters.copies;return;
                    }
                }else{
                    flushDisplacements();
                }
            }
            damage(dst,destRect);
            if(!instances.empty()&&(copyDestination!=&dst||copySource!=sourceTexture||copyMask!=maskTexture||copyKey!=key||instanceKeyMask!=keyMask||instances.size()==512))flushCopyInstances();
            GLint row=-1;
            if(palette){
                if(paletteCacheEnabled)row=GLint(resolvedPaletteRow?*resolvedPaletteRow:paletteRow(*palette,paletteStamp));
                else {
                    auto found=std::find(instancePalettes.begin(),instancePalettes.end(),*palette);
                    if(found==instancePalettes.end()&&instancePalettes.size()==64){flushCopyInstances();found=instancePalettes.end();}
                    if(found==instancePalettes.end()){row=GLint(instancePalettes.size());instancePalettes.push_back(*palette);}else row=GLint(found-instancePalettes.begin());}
            }
            if(instances.empty()){copyDestination=&dst;copySource=sourceTexture;copyMask=maskTexture;copyKey=key;instanceKeyMask=keyMask;copyIndexed=palette!=nullptr;copyBounds=destRect;}
            else{copyIndexed=copyIndexed||(palette!=nullptr);copyBounds={std::min(copyBounds.left,destRect.left),std::min(copyBounds.top,destRect.top),std::max(copyBounds.right,destRect.right),std::max(copyBounds.bottom,destRect.bottom)};}
            markTiles(dst,destRect,kTileCopy,std::uint16_t(instances.size()));
            instances.push_back({{x,y,r.right-r.left,r.bottom-r.top},{r.left,r.top},row});++counters.copies;return;
        }
        damage(dst,destRect);
        if(!maskTexture && !key && !palette){
            // Identical integer storage: opaque copies need no fragment shader.
            // Sources are distinct here; overlap callers supply a frozen texture.
            if(copyImage){
                copyImage(sourceTexture,GL_TEXTURE_2D,0,r.left,r.top,0,dst.native,GL_TEXTURE_2D,0,x,y,0,r.right-r.left,r.bottom-r.top,1);
            }else{
                attach(sourceTexture,dst.width,dst.height);
                gl.glActiveTexture(GL_TEXTURE0);gl.glBindTexture(GL_TEXTURE_2D,dst.native);
                gl.glCopyTexSubImage2D(GL_TEXTURE_2D,0,x,y,r.left,r.top,r.right-r.left,r.bottom-r.top);
            }
            check();++counters.copies;return;
        }
        attach(dst.native,dst.width,dst.height);
        setScissor(true);gl.glScissor(x,y,r.right-r.left,r.bottom-r.top);
        gl.glActiveTexture(GL_TEXTURE0);gl.glBindTexture(GL_TEXTURE_2D,sourceTexture);
        gl.glActiveTexture(GL_TEXTURE1);gl.glBindTexture(GL_TEXTURE_2D,maskTexture?maskTexture:sourceTexture);
        useProgram(program->programId());
        selectPalette(copyUniforms.indexed,copyUniforms.palette,copyPalette,palette);
        gl.glUniform1i(copyUniforms.hasMask,maskTexture!=0);
        gl.glUniform2i(copyUniforms.sourceOrigin,r.left,r.top);gl.glUniform2i(copyUniforms.destinationOrigin,x,y);
        gl.glUniform1i(copyUniforms.hasKey,key.has_value());gl.glUniform1ui(copyUniforms.sourceKey,key.value_or(0));
        gl.glUniform1ui(copyUniforms.keyMask,keyMask);
        draw(3);
        check();++counters.copies;
    }
    void copyShared(Surface& dst,const SurfaceCopyPiece& piece){
        const auto r=piece.source;const auto width=r.right-r.left,height=r.bottom-r.top;
        GLuint frozen=0;
        try {
            gl.glActiveTexture(GL_TEXTURE0);
            frozen=texture(nativeInternalFormat(dst.format.bits),GL_RED_INTEGER,GL_UNSIGNED_INT,width,height,nullptr);
            attach(dst.native,dst.width,dst.height);
            gl.glBindTexture(GL_TEXTURE_2D,frozen);
            gl.glCopyTexSubImage2D(GL_TEXTURE_2D,0,0,0,r.left,r.top,width,height);check();
            copyTexture(frozen,0,dst,{0,0,width,height},piece.x,piece.y,std::nullopt);
            deleteTextures(1,&frozen);frozen=0;check();
        }catch(...){deleteTextures(1,&frozen);throw;}
    }
    // Each piece sees preceding pieces. Within a piece, only a positive
    // row-major translation can read a preceding write. The first non-key
    // ancestor propagates along that chain; key ancestors leave the next word.
    void copySharedKeyed(Surface& dst,const SurfaceCopyPiece& piece,std::uint32_t key,std::uint32_t keyMask){
        const auto r=piece.source;
        const auto frozen=snapshot(dst,r);
        damage(dst,{piece.x,piece.y,piece.x+r.right-r.left,piece.y+r.bottom-r.top});
        setScissor(true);gl.glScissor(piece.x,piece.y,r.right-r.left,r.bottom-r.top);
        gl.glActiveTexture(GL_TEXTURE0);gl.glBindTexture(GL_TEXTURE_2D,frozen);
        useProgram(keyedChain->programId());
        keyedChain->setUniformValue("pixels",0);
        gl.glUniform2i(keyedChain->uniformLocation("size"),r.right-r.left,r.bottom-r.top);
        gl.glUniform2i(keyedChain->uniformLocation("destinationOrigin"),piece.x,piece.y);
        gl.glUniform2i(keyedChain->uniformLocation("delta"),piece.x-r.left,piece.y-r.top);
        gl.glUniform1ui(keyedChain->uniformLocation("sourceKey"),key);
        gl.glUniform1ui(keyedChain->uniformLocation("keyMask"),keyMask);
        draw(3);check();counters.copies+=std::uint64_t(r.right-r.left)*(r.bottom-r.top);
    }
    // Only same-fragment read/modify/write modes may use ordered feedback.
    // ARB_texture_barrier permits one read/write per texel between barriers.
    GLuint blendInput(Surface& dst,Rect& region,bool local){
        if(local&&textureBarrier){
            flushCopies();attach(dst.native,dst.width,dst.height);textureBarrier();
            region={0,0,dst.width,dst.height};return dst.native;
        }
        return snapshot(dst,region);
    }
    ~Impl(){
        if(context.isValid() && surface->isValid()){
            try {Current current(context,surface);
                for(const auto& frame:deferredFrames){
                    if(frame.produced)gl.glDeleteSync(frame.produced);
                    if(frame.consumed){gl.glWaitSync(frame.consumed,0,GL_TIMEOUT_IGNORED);gl.glDeleteSync(frame.consumed);}
                    gl.glDeleteTextures(1,&frame.texture);
                }
                deferredFrames.clear();
                for(auto& pair:surfaces)release(pair.second);
                for(const auto& timing:gpuTimings)gl.glDeleteQueries(2,timing.queries.data());
                for(GLsync& sync:copyRingSyncs){if(sync){gl.glDeleteSync(sync);sync=nullptr;}}
                if(copyMapped&&copyBuffer){gl.glBindBuffer(GL_ARRAY_BUFFER,copyBuffer);gl.glUnmapBuffer(GL_ARRAY_BUFFER);copyMapped=nullptr;}
                for(GLsync& sync:tboRingSyncs){if(sync){gl.glDeleteSync(sync);sync=nullptr;}}
                if(tboRingMapped&&tboRingBuffer){gl.glBindBuffer(GL_TEXTURE_BUFFER,tboRingBuffer);gl.glUnmapBuffer(GL_TEXTURE_BUFFER);tboRingMapped=nullptr;}
                for(GLsync& sync:pboRingSyncs){if(sync){gl.glDeleteSync(sync);sync=nullptr;}}
                if(pboRingMapped&&pboRingBuffer){gl.glBindBuffer(GL_PIXEL_UNPACK_BUFFER,pboRingBuffer);gl.glUnmapBuffer(GL_PIXEL_UNPACK_BUFFER);gl.glBindBuffer(GL_PIXEL_UNPACK_BUFFER,0);pboRingMapped=nullptr;}
                deleteTextures(1,&scratch);deleteTextures(1,&maskedColour);deleteTextures(1,&maskedSelection);deleteTextures(1,&paletteBank);gl.glDeleteBuffers(1,&copyBuffer);gl.glDeleteBuffers(1,&tboRingBuffer);gl.glDeleteBuffers(1,&pboRingBuffer);gl.glDeleteBuffers(1,&colourBuffer);deleteTextures(1,&colourOperations);gl.glDeleteBuffers(3,blendBuffers.data());deleteTextures(3,blendTextures.data());blending.reset();keyedChain.reset();smallColour.reset();copying.reset();importing.reset();coordinateProgram.reset();mappedWorldProgram.reset();program.reset();presentation.reset();compositing.reset();gl.glDeleteVertexArrays(1,&vao);gl.glDeleteFramebuffers(1,&fbo);}
            catch(const std::exception&){}
        }
    }
};
GpuFrame::Data::~Data(){
    if(!owner)return;
    owner->thread();
    try{Current current(owner->context,owner->surface);
        if(produced){owner->gl.glDeleteSync(produced);produced=nullptr;}
        if(consumed){owner->gl.glWaitSync(consumed,0,GL_TIMEOUT_IGNORED);owner->gl.glDeleteSync(consumed);consumed=nullptr;}
        owner->deleteTextures(1,&texture);
    }catch(const GraphicsFailure&){
        // The shared GL context can outlive a destroyed platform target. Keep
        // exact deletion debts until terminal retirement supplies a target;
        // dropping the names here leaks them into the surviving sharing group.
        owner->deferredFrames.push_back({texture,produced,consumed});
    }catch(const std::exception&){} // Preserve existing terminal semantic-refusal handling.
}
QSize GpuFrame::size() const{return data_?data_->dimensions:QSize{};}
bool GpuFrame::hasRaster() const{return data_ && !data_->owner;}
QImage GpuFrame::raster() const{if(!hasRaster())throw std::runtime_error("Frame has no raster transport");std::lock_guard<std::mutex> lock(data_->mutex);return data_->raster;}
unsigned GpuFrame::textureForCurrentContext() const{
    if(hasRaster())throw std::runtime_error("Isolated frame requires raster presentation");
    if(!data_)throw std::runtime_error("Empty GPU frame");
    auto& p=*data_->owner;if(!data_->immutable)p.thread();
    std::lock_guard<std::mutex> lock(data_->mutex);
    auto* current=QOpenGLContext::currentContext();
    if(!current || !QOpenGLContext::areSharing(current,&p.context))
        throw std::runtime_error("GPU frame requires a sharing current context");
    if(data_->consumer && data_->consumer!=current)
        throw std::runtime_error("GPU frame supports one consumer context");
    data_->consumer=current;
    auto* g=QOpenGLVersionFunctionsFactory::get<QOpenGLFunctions_3_3_Core>(current);
    if(!g)throw std::runtime_error("GPU consumer requires OpenGL 3.3");
    if(data_->produced)g->glWaitSync(data_->produced,0,GL_TIMEOUT_IGNORED);
    return data_->texture;
}
void GpuFrame::samplingComplete() const{
    textureForCurrentContext();std::lock_guard<std::mutex> lock(data_->mutex);
    auto* g=QOpenGLVersionFunctionsFactory::get<QOpenGLFunctions_3_3_Core>(QOpenGLContext::currentContext());
    if(data_->consumed)g->glDeleteSync(data_->consumed);
    data_->consumed=g->glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);
    if(!data_->consumed)throw GraphicsFailure("Cannot fence GPU sampling");
    g->glFlush();
}
bool GpuFrame::compatibleSnapshot(const GpuFrame& other) const{
    if(!data_ || !other.data_)return false;
    if(hasRaster()!=other.hasRaster())return false;
    if(size()!=other.size() || data_->format.bits!=other.data_->format.bits || data_->format.masks!=other.data_->format.masks)return false;
    return hasRaster() || data_->owner==other.data_->owner;
}
GpuFrame GpuFrame::snapshot(GpuFrame reusable) const{
    if(!data_)throw std::runtime_error("Empty GPU snapshot");
    if(hasRaster()){
        if(reusable.valid() && (!reusable.hasRaster() || !reusable.unique() || !reusable.data_->immutable || reusable.size()!=size() || reusable.data_->format.bits!=data_->format.bits || reusable.data_->format.masks!=data_->format.masks))throw std::runtime_error("Raster snapshot buffer is leased or incompatible");
        auto frozen=std::move(reusable.data_);if(!frozen)frozen=std::make_shared<Data>();
        {std::lock_guard<std::mutex> lock(data_->mutex);frozen->raster=data_->raster;frozen->dimensions=data_->dimensions;frozen->format=data_->format;frozen->immutable=true;}
        return GpuFrame(std::move(frozen));
    }
    auto& p=*data_->owner;p.thread();Current current(p.context,p.surface);auto& g=p.gl;
    if(reusable.valid() && (!reusable.unique() || !reusable.data_->immutable || reusable.data_->owner!=data_->owner || reusable.size()!=size() || reusable.data_->format.bits!=data_->format.bits || reusable.data_->format.masks!=data_->format.masks))
        throw std::runtime_error("GPU snapshot buffer is leased or incompatible");
    auto frozen=std::move(reusable.data_);
    if(!frozen){
        frozen=std::make_shared<Data>();frozen->owner=data_->owner;frozen->dimensions=data_->dimensions;frozen->format=data_->format;frozen->immutable=true;
        g.glActiveTexture(GL_TEXTURE0);frozen->texture=p.texture(GL_RGBA8UI,GL_RGBA_INTEGER,GL_UNSIGNED_BYTE,size().width(),size().height(),nullptr);
        p.trackFrame(frozen);
    }
    if(frozen->consumed){g.glWaitSync(frozen->consumed,0,GL_TIMEOUT_IGNORED);g.glDeleteSync(frozen->consumed);frozen->consumed=nullptr;}
    if(frozen->produced){g.glDeleteSync(frozen->produced);frozen->produced=nullptr;}
    frozen->consumer=nullptr;
    // Copy within the producing context, after all native drawing. No readback.
    g.glBindFramebuffer(GL_FRAMEBUFFER,p.fbo);g.glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,data_->texture,0);
    p.attached=data_->texture;g.glBindTexture(GL_TEXTURE_2D,frozen->texture);
    g.glCopyTexSubImage2D(GL_TEXTURE_2D,0,0,0,0,0,size().width(),size().height());
    frozen->produced=g.glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);
    if(!frozen->produced)throw GraphicsFailure("Cannot fence immutable GPU snapshot");
    g.glFlush();p.check();++p.revision;return GpuFrame(std::move(frozen));
}
struct GlBlitter::Recovery {
    struct Surface {SurfaceId id;Impl::Surface state;Image pixels;};
    struct Frame {std::weak_ptr<GpuFrame::Data> lease;std::vector<std::uint8_t> bytes;};
    std::vector<Surface> surfaces;
    std::vector<Frame> frames;
    std::uint64_t revision=0;
};
bool GlBlitter::isolatedRecoveryEnabled(){return IsolatedRenderer::enabled();}
GlBlitter::GlBlitter(QOpenGLContext* shareContext,QOffscreenSurface* externalSurface){
    if(IsolatedRenderer::enabled())isolated_=std::make_unique<IsolatedRenderer>();
    else impl_=std::make_shared<Impl>(shareContext,externalSurface);
}
void GlBlitter::injectGraphicsFault(unsigned mode){if(!isolated_ || mode<1 || mode>3)throw std::runtime_error("Fault injection requires isolated renderer and mode1..3");isolated_->faultNext(mode);}
std::array<bool,2> GlBlitter::losePlatformTargetForTest(){
    if(isolated_)throw std::runtime_error("Platform-target loss requires an ordinary renderer");
    auto& p=*impl_;p.thread();
    if(!p.ownedSurface || p.surface->thread()!=QThread::currentThread() || !p.surface->isValid() || p.batchDepth)
        throw std::runtime_error("Platform-target loss requires a quiescent GUI-owned target");
    p.flushCopies();
    if(QOpenGLContext::currentContext()==&p.context)throw std::runtime_error("Platform-target loss while context is current");
    const bool before=p.surface->isValid();p.surface->destroy();return {before,p.surface->isValid()};
}
bool GlBlitter::restorePlatformTargetForDeletion(){
    if(isolated_)throw std::runtime_error("Platform-target deletion restore requires an ordinary renderer");
    auto& p=*impl_;p.thread();
    if(!p.ownedSurface || p.surface->thread()!=QThread::currentThread() || p.batchDepth)
        throw std::runtime_error("Platform-target deletion restore requires its GUI owner");
    if(!p.surface->isValid())p.surface->create();
    return p.surface->isValid();
}
bool GlBlitter::hasRecoveryCheckpoint() const{if(isolated_)return true;return recovery_ && recovery_->revision==impl_->revision;}
void GlBlitter::checkpointRecovery(){
    if(isolated_){isolated_->checkpoint();return;}
    auto& p=*impl_;p.thread();p.flushCopies();Current current(p.context,p.surface);
    auto saved=std::make_unique<Recovery>();saved->revision=p.revision;
    auto& g=p.gl;g.glActiveTexture(GL_TEXTURE0);std::uint64_t reads=0;
    for(const auto& entry:p.surfaces){
        Recovery::Surface s{entry.first,entry.second,{entry.second.width,entry.second.height,{}}};
        s.pixels.pixels.resize(std::size_t(s.pixels.width)*s.pixels.height);
        g.glBindTexture(GL_TEXTURE_2D,entry.second.native);
        g.glGetTexImage(GL_TEXTURE_2D,0,GL_RED_INTEGER,GL_UNSIGNED_INT,s.pixels.pixels.data());++reads;
        s.state.native=s.state.palette=s.state.rgba=0;saved->surfaces.push_back(std::move(s));
    }
    p.frames.erase(std::remove_if(p.frames.begin(),p.frames.end(),[](const auto& f){return f.expired();}),p.frames.end());
    for(const auto& weak:p.frames)if(auto frame=weak.lock()){
        std::lock_guard<std::mutex> lock(frame->mutex);
        Recovery::Frame f{frame,std::vector<std::uint8_t>(std::size_t(frame->dimensions.width())*frame->dimensions.height()*4)};
        g.glBindTexture(GL_TEXTURE_2D,frame->texture);
        g.glGetTexImage(GL_TEXTURE_2D,0,GL_RGBA_INTEGER,GL_UNSIGNED_BYTE,f.bytes.data());++reads;
        saved->frames.push_back(std::move(f));
    }
    p.check(true);++p.counters.recoveryCheckpoints;p.counters.recoveryReadbacks+=reads;recovery_=std::move(saved);
}
void GlBlitter::recoverContext(QOpenGLContext* shareContext,QOffscreenSurface* externalSurface){
    if(isolated_){isolated_->restart();return;}
    auto old=impl_;old->thread();
    if(!hasRecoveryCheckpoint() || old->batchDepth || !old->instances.empty())
        throw std::runtime_error("Graphics recovery requires a current completed native checkpoint");
    auto next=std::make_shared<Impl>(shareContext,externalSurface);
    Current current(next->context,next->surface);auto& g=next->gl;g.glActiveTexture(GL_TEXTURE0);
    struct Frame {std::shared_ptr<GpuFrame::Data> lease;GLuint texture;};std::vector<Frame> frames;
    try{
        for(const auto& saved:recovery_->surfaces){
            auto s=saved.state;
            try{
                s.native=next->texture(Impl::nativeInternalFormat(s.format.bits),GL_RED_INTEGER,GL_UNSIGNED_INT,s.width,s.height,saved.pixels.pixels.data());
                if(s.format.bits==8){std::array<std::uint8_t,1024> colours{};
                    for(unsigned i=0;i<256;++i){const auto c=s.paletteColors[i];colours[i*4]=c.red;colours[i*4+1]=c.green;colours[i*4+2]=c.blue;colours[i*4+3]=255;}
                    s.palette=next->texture(GL_RGBA8UI,GL_RGBA_INTEGER,GL_UNSIGNED_BYTE,256,1,colours.data());}
                s.rgbaDamage=s.gpuDamage=Rect{0,0,s.width,s.height};next->surfaces.emplace(saved.id,std::move(s));
            }catch(...){next->release(s);throw;}
        }
        for(const auto& saved:recovery_->frames)if(auto lease=saved.lease.lock()){
            const auto texture=next->texture(GL_RGBA8UI,GL_RGBA_INTEGER,GL_UNSIGNED_BYTE,lease->dimensions.width(),lease->dimensions.height(),saved.bytes.data());
            frames.push_back({std::move(lease),texture});
        }
        next->check(true);g.glFinish();
    }catch(...){for(const auto& frame:frames)next->deleteTextures(1,&frame.texture);throw;}
    // Consumers are quiescent. No old context read or source-process restart is
    // needed here; all identity, validity and pixel inputs came from native RAM.
    for(auto& frame:frames){std::lock_guard<std::mutex> lock(frame.lease->mutex);
        try{Current previous(old->context,old->surface);
            if(frame.lease->produced)old->gl.glDeleteSync(frame.lease->produced);
            if(frame.lease->consumed)old->gl.glDeleteSync(frame.lease->consumed);
            old->deleteTextures(1,&frame.lease->texture);
        }catch(const std::exception&){}
        frame.lease->texture=frame.texture;frame.lease->produced=frame.lease->consumed=nullptr;
        frame.lease->consumer=nullptr;frame.lease->owner=next;next->frames.push_back(frame.lease);
    }
    next->counters=old->counters;++next->counters.recoveryRebuilds;next->revision=old->revision;
    impl_=std::move(next);
}
GlBlitter::~GlBlitter(){
    if(isolated_)return;
    serviceFrames_.clear();
    // Frames retain the context, but must not retain unrelated native surfaces.
    try {
        auto& p=*impl_;p.thread();p.flushCopies();Current current(p.context,p.surface);
        for(auto& pair:p.surfaces)p.release(pair.second);
        p.invalidateSurfaceCache();p.surfaces.clear();p.counters.pixels=0;
    }catch(const std::exception&){}
}
Driver GlBlitter::driver() const{if(isolated_)return wire::decode<Driver>(isolated_->call(wire::message(wire::Op::driver)));return impl_->info;}
void GlBlitter::batch(const std::function<void()>& operations){
    if(isolated_){if(!operations)throw std::runtime_error("Missing renderer batch operations");operations();return;}
    auto& p=*impl_;p.thread();
    if(!operations)throw std::runtime_error("Missing renderer batch operations");
    Current current(p.context,p.surface,p.batchDepth>0);++p.batchDepth;
    try {operations();}catch(...){--p.batchDepth;if(!p.batchDepth)p.flushCopies();throw;}
    --p.batchDepth;if(!p.batchDepth)p.flushCopies();p.check();
}
RenderStats GlBlitter::stats() const{if(isolated_){auto s=wire::decode<RenderStats>(isolated_->call(wire::message(wire::Op::stats)));s.recoveryRebuilds+=isolated_->recoveries();return s;}impl_->thread();auto result=impl_->counters;result.surfaces=impl_->surfaces.size();result.paletteCacheRows=impl_->paletteRows.size();for(const auto& entry:impl_->surfaces)result.coverageProofBytes+=entry.second.coverage.capacity();return result;}
bool GlBlitter::profileBatch(std::uint64_t sequence,const std::function<void()>& operations){
    if(isolated_){if(!sequence)throw std::runtime_error("Invalid GPU timing identity");batch(operations);return false;}
    auto& p=*impl_;p.thread();
    if(!sequence || !operations || p.profiling ||
       std::any_of(p.gpuTimings.begin(),p.gpuTimings.end(),[&](const auto& t){return t.sequence==sequence;}))
        throw std::runtime_error("Invalid GPU timing identity or nested profile");
    if(p.gpuTimings.size()==64){
        // Dropping timestamps does not permit nested profiling callbacks.
        p.profiling=true;
        try{batch(operations);}catch(...){p.profiling=false;throw;}
        p.profiling=false;return false;
    }
    bool recorded=false;
    batch([&]{
        p.flushCopies();std::array<GLuint,2> queries{};p.gl.glGenQueries(2,queries.data());
        p.profiling=true;
        try {
            p.gl.glQueryCounter(queries[0],GL_TIMESTAMP);
            operations();p.flushCopies();p.gl.glQueryCounter(queries[1],GL_TIMESTAMP);
            p.gl.glFlush();p.check(true);
            p.gpuTimings.push_back({sequence,queries});recorded=true;p.profiling=false;
        }catch(...){p.profiling=false;p.gl.glDeleteQueries(2,queries.data());throw;}
    });
    return recorded;
}
std::vector<GpuTiming> GlBlitter::pollGpuTimings(){
    if(isolated_)return {};
    auto& p=*impl_;p.thread();Current current(p.context,p.surface);
    std::vector<GpuTiming> result;
    while(!p.gpuTimings.empty()){
        const auto& t=p.gpuTimings.front();GLuint available=0;
        p.gl.glGetQueryObjectuiv(t.queries[1],GL_QUERY_RESULT_AVAILABLE,&available);
        if(!available)break;
        GLuint64 start=0,end=0;
        p.gl.glGetQueryObjectui64v(t.queries[0],GL_QUERY_RESULT,&start);
        p.gl.glGetQueryObjectui64v(t.queries[1],GL_QUERY_RESULT,&end);
        p.gl.glDeleteQueries(2,t.queries.data());
        const auto sequence=t.sequence;p.gpuTimings.erase(p.gpuTimings.begin());
        if(end<start)throw std::runtime_error("GPU timestamps regressed");
        result.push_back({sequence,double(end-start)/1000000.});
    }
    p.check(true);return result;
}
std::size_t GlBlitter::pendingGpuTimings() const{if(isolated_)return 0;impl_->thread();return impl_->gpuTimings.size();}
SurfaceId GlBlitter::create(const Image& image,PixelFormat format){
    DiagnosticCall diagnostic(__func__,{std::uint64_t(image.width),std::uint64_t(image.height),std::uint64_t(format.bits),std::uint64_t(format.masks[0]),std::uint64_t(format.masks[1]),std::uint64_t(format.masks[2])});
    if(isolated_){const auto requested=nextId();isolated_->call(wire::message(wire::Op::create,requested,image,format),true);return requested;}
    validateFormat(format);validateImage(image,format.bits);auto& p=*impl_;p.thread();p.flushCopies();
    if(image.width>p.maxTexture || image.height>p.maxTexture)throw std::runtime_error("Surface exceeds the OpenGL texture limit");
    if(p.surfaces.size()>=64 || image.pixels.size()>maxRendererSurfacePixels-p.counters.pixels)throw std::runtime_error("Renderer surface budget exceeded: handles="+std::to_string(p.surfaces.size())+",pixels="+std::to_string(p.counters.pixels));
    const auto id=nextId();Current current(p.context,p.surface,p.batchDepth>0);Impl::Surface s;s.createdSerial=DiagnosticCall::serial();s.width=image.width;s.height=image.height;s.format=format;s.validity=KnownPixels(s.width,s.height);
    if(format.bits==8){s.coverage.resize(std::size_t(s.width)*s.height);p.uploadedCoverage(s,0,0,s.width,s.height,image.pixels.data(),true);}
    auto& g=p.gl;g.glActiveTexture(GL_TEXTURE0);
    try {
        s.native=p.texture(Impl::nativeInternalFormat(format.bits),GL_RED_INTEGER,GL_UNSIGNED_INT,s.width,s.height,image.pixels.data());
        if(format.bits==8){std::array<std::uint8_t,1024> black{};for(unsigned i=0;i<256;++i)black[i*4+3]=255;
            s.palette=p.texture(GL_RGBA8UI,GL_RGBA_INTEGER,GL_UNSIGNED_BYTE,256,1,black.data());}
        p.check(true);p.surfaces.emplace(id,std::move(s));
    }catch(...){p.release(s);throw;}
    ++p.counters.uploads;p.counters.pixels+=image.pixels.size();++p.revision;return id;
}
SurfaceId GlBlitter::allocate(int width,int height,PixelFormat format){
    DiagnosticCall diagnostic(__func__,{std::uint64_t(width),std::uint64_t(height),std::uint64_t(format.bits),std::uint64_t(format.masks[0]),std::uint64_t(format.masks[1]),std::uint64_t(format.masks[2])});
    if(isolated_){const auto requested=nextId();isolated_->call(wire::message(wire::Op::allocate,requested,width,height,format),true);return requested;}
    validateFormat(format);auto& p=*impl_;p.thread();p.flushCopies();
    if(width<1||height<1||width>4096||height>4096||width>p.maxTexture||height>p.maxTexture)
        throw std::runtime_error("Invalid allocated surface dimensions");
    const auto count=std::size_t(width)*height;
    if(p.surfaces.size()>=64||count>maxRendererSurfacePixels-p.counters.pixels)throw std::runtime_error("Renderer surface budget exceeded: handles="+std::to_string(p.surfaces.size())+",pixels="+std::to_string(p.counters.pixels));
    const auto id=nextId();Current current(p.context,p.surface,p.batchDepth>0);Impl::Surface s;
    s.createdSerial=DiagnosticCall::serial();s.width=width;s.height=height;s.format=format;s.validity=KnownPixels(width,height);s.validity.invalidate();if(format.bits==8)s.coverage.resize(std::size_t(width)*height);
    auto& g=p.gl;g.glActiveTexture(GL_TEXTURE0);
    try{
        s.native=p.texture(Impl::nativeInternalFormat(format.bits),GL_RED_INTEGER,GL_UNSIGNED_INT,width,height,nullptr);
        if(format.bits==8){std::array<std::uint8_t,1024> black{};for(unsigned i=0;i<256;++i)black[i*4+3]=255;
            s.palette=p.texture(GL_RGBA8UI,GL_RGBA_INTEGER,GL_UNSIGNED_BYTE,256,1,black.data());}
        p.check(true);p.surfaces.emplace(id,std::move(s));
    }catch(...){p.release(s);throw;}
    p.counters.pixels+=count;++p.revision;return id;
}
SurfaceId GlBlitter::cloneSurface(SurfaceId source){
    DiagnosticCall diagnostic(__func__,{std::uint64_t(source)});
    if(isolated_){const auto requested=nextId();isolated_->call(wire::message(wire::Op::clone,requested,source),true);return requested;}
    auto& p=*impl_;p.thread();const auto& src=p.get(source);
    const auto width=src.width,height=src.height;const auto format=src.format;
    const auto copy=allocate(width,height,format);
    try{restoreSurface(source,copy);}catch(...){destroy(copy);throw;}
    return copy;
}
void GlBlitter::restoreSurface(SurfaceId source,SurfaceId destination){
    DiagnosticCall diagnostic(__func__,{std::uint64_t(source),std::uint64_t(destination)});
    if(isolated_){isolated_->call(wire::message(wire::Op::restore,source,destination),true);return;}
    auto& p=*impl_;p.thread();p.flushCopies();const auto& src=p.get(source);auto& dst=p.get(destination);
    if(source==destination || src.width!=dst.width || src.height!=dst.height ||
       src.format.bits!=dst.format.bits || src.format.masks!=dst.format.masks)
        throw std::runtime_error("Native snapshot extent/format/identity mismatch");
    // Unknown words remain unknown. A snapshot is not a read or a declaration
    // of new pixel knowledge, unlike an ordinary checked blit.
    auto knowledge=src.validity;auto clipper=src.clipper;auto coverage=src.coverage;
    Current current(p.context,p.surface);auto& g=p.gl;
    const auto copy=[&](GLuint from,GLuint to,int width,int height){
        if(p.copyImage)p.copyImage(from,GL_TEXTURE_2D,0,0,0,0,to,GL_TEXTURE_2D,0,0,0,0,width,height,1);
        else{p.attach(from,width,height);g.glActiveTexture(GL_TEXTURE0);g.glBindTexture(GL_TEXTURE_2D,to);g.glCopyTexSubImage2D(GL_TEXTURE_2D,0,0,0,0,0,width,height);}
    };
    copy(src.native,dst.native,src.width,src.height);
    if(src.palette)copy(src.palette,dst.palette,256,1);
    p.check();dst.validity=std::move(knowledge);dst.clipper=std::move(clipper);
    dst.paletteColors=src.paletteColors;dst.paletteKnown=src.paletteKnown;
    p.damage(dst,{0,0,dst.width,dst.height});dst.coverage=std::move(coverage);++p.counters.nativeSnapshotCopies;
}
void GlBlitter::updateRows(SurfaceId id,const Image& plane,int first,int rows){
    DiagnosticCall diagnostic(__func__,{std::uint64_t(id),std::uint64_t(first),std::uint64_t(rows),std::uint64_t(plane.width),std::uint64_t(plane.height)});
    if(isolated_){isolated_->call(wire::message(wire::Op::rows,id,plane,first,rows),true);return;}
    auto& p=*impl_;p.thread();p.flushCopies();const auto& s=p.get(id);
    if(plane.width!=s.width||plane.height!=s.height)throw std::runtime_error("Invalid upload plane extent");
    updateRegionRows(id,0,0,plane,first,rows);
}
void GlBlitter::updateRegionRows(SurfaceId id,int x,int y,const Image& plane,int first,int rows){
    DiagnosticCall diagnostic(__func__,{std::uint64_t(id),std::uint64_t(x),std::uint64_t(y),std::uint64_t(first),std::uint64_t(rows),std::uint64_t(plane.width),std::uint64_t(plane.height)});
    if(isolated_){isolated_->call(wire::message(wire::Op::regionRows,id,x,y,plane,first,rows),true);return;}
    auto& p=*impl_;p.thread();auto& s=p.get(id);
    if(plane.width<1||plane.height<1||plane.pixels.size()!=std::size_t(plane.width)*plane.height||first<0||rows<1||first>plane.height-rows||
       x<0||y<0||x>s.width-plane.width||y>s.height-plane.height)
        throw std::runtime_error("Invalid upload rows");
    const std::uint32_t* words=plane.pixels.data()+std::size_t(first)*plane.width;
    const std::size_t count=std::size_t(rows)*plane.width;
    if(s.format.bits<32){
        const std::uint32_t maximum=(std::uint32_t{1}<<s.format.bits)-1u;
        std::uint32_t acc=0;
        for(std::size_t i=0;i<count;++i)acc|=words[i];
        if(acc>maximum)throw std::runtime_error("Native upload pixel exceeds format");
    }
    p.flushForUpload(s,{x,y+first,x+plane.width,y+first+rows});
    Current current(p.context,p.surface,p.batchDepth>0);
    p.uploadNativeSubImage(s,x,y+first,plane.width,rows,words);p.uploadBytes(std::uint64_t(plane.width)*rows*4);
    p.check();s.validity.define({x,y+first,x+plane.width,y+first+rows});p.damage(s,{x,y+first,x+plane.width,y+first+rows},false);p.uploadedCoverage(s,x,y+first,plane.width,rows,words,true);++p.counters.uploads;
}
void GlBlitter::destroy(SurfaceId id){
    DiagnosticCall diagnostic(__func__,{std::uint64_t(id)});
    if(isolated_){isolated_->call(wire::message(wire::Op::destroy,id),true);rasterFrames_.erase(id);return;}
    auto& p=*impl_;p.thread();p.flushCopies();auto& s=p.get(id);Current current(p.context,p.surface,p.batchDepth>0);
    p.counters.pixels-=std::size_t(s.width)*s.height;p.release(s);p.invalidateSurfaceCache();p.surfaces.erase(id);++p.revision;p.check();
}
void GlBlitter::update(SurfaceId id,int x,int y,const Image& patch){
    DiagnosticCall diagnostic(__func__,{std::uint64_t(id),std::uint64_t(x),std::uint64_t(y),std::uint64_t(patch.width),std::uint64_t(patch.height)});
    if(isolated_){isolated_->call(wire::message(wire::Op::update,id,x,y,patch),true);return;}
    auto& p=*impl_;p.thread();auto& s=p.get(id);validateImage(patch,s.format.bits);
    if(x<0 || y<0 || x>s.width-patch.width || y>s.height-patch.height)throw std::runtime_error("Update rectangle is out of bounds");
    p.flushForUpload(s,{x,y,x+patch.width,y+patch.height});
    Current current(p.context,p.surface,p.batchDepth>0);
    p.uploadNativeSubImage(s,x,y,patch.width,patch.height,patch.pixels.data());p.uploadBytes(std::uint64_t(patch.width)*patch.height*4);
    p.check();s.validity.define({x,y,x+patch.width,y+patch.height});p.damage(s,{x,y,x+patch.width,y+patch.height},false);p.uploadedCoverage(s,x,y,patch.width,patch.height,patch.pixels.data(),true);++p.counters.uploads;
}
void GlBlitter::updateMasked(SurfaceId id,int x,int y,const Image& patch,const std::vector<std::uint8_t>& coverage){
    DiagnosticCall diagnostic(__func__,{std::uint64_t(id),std::uint64_t(x),std::uint64_t(y),std::uint64_t(patch.width),std::uint64_t(patch.height),std::uint64_t(coverage.size())});
    if(isolated_){isolated_->call(wire::message(wire::Op::masked,id,x,y,patch,coverage),true);return;}
 impl_->thread();const auto& s=impl_->get(id);
 if(s.format.bits!=16 || s.format.masks!=std::array<std::uint32_t,3>{0xf800,0x7e0,31})throw std::invalid_argument("Masked updates require RGB565");
 updateCoveredWords(id,x,y,patch,coverage);
}
void GlBlitter::updateCoveredWords(SurfaceId id,int x,int y,const Image& patch,const std::vector<std::uint8_t>& coverage){
    DiagnosticCall diagnostic(__func__,{std::uint64_t(id),std::uint64_t(x),std::uint64_t(y),std::uint64_t(patch.width),std::uint64_t(patch.height),std::uint64_t(coverage.size())});
    if(isolated_){isolated_->call(wire::message(wire::Op::covered,id,x,y,patch,coverage),true);return;}
    auto& p=*impl_;p.thread();auto& s=p.get(id);validateImage(patch,s.format.bits);
    if(!((s.format.bits==16 && s.format.masks==std::array<std::uint32_t,3>{0xf800,0x7e0,31}) || (s.format.bits==32 && s.format.masks==std::array<std::uint32_t,3>{0xff0000,0xff00,0xff})) ||
       x<0 || y<0 || x>s.width-patch.width || y>s.height-patch.height ||
       coverage.size()!=patch.pixels.size() || patch.pixels.size()>2*1024*1024 ||
       std::any_of(coverage.begin(),coverage.end(),[](auto v){return v>1;}))
        throw std::invalid_argument("Invalid owned masked RGB565 patch");
    if(std::find(coverage.begin(),coverage.end(),1)==coverage.end())return;
    // All pixels were validated above. A complete mask is an ordinary owned
    // upload; it needs neither masked scratch nor a selection-texture copy.
    if(std::find(coverage.begin(),coverage.end(),0)==coverage.end()){
        update(id,x,y,patch);return;
    }
    std::vector<std::uint32_t> pixels(patch.pixels.size());
    for(std::size_t i=0;i<pixels.size();++i)if(coverage[i])pixels[i]=patch.pixels[i];
    p.flushCopies();Current current(p.context,p.surface,p.batchDepth>0);p.gl.glActiveTexture(GL_TEXTURE0);
    p.maskedScratch(patch.width,patch.height,Impl::nativeInternalFormat(s.format.bits));
    p.gl.glBindTexture(GL_TEXTURE_2D,p.maskedColour);
    p.gl.glTexSubImage2D(GL_TEXTURE_2D,0,0,0,patch.width,patch.height,GL_RED_INTEGER,GL_UNSIGNED_INT,pixels.data());p.uploadBytes(std::uint64_t(patch.width)*patch.height*4);
    p.gl.glBindTexture(GL_TEXTURE_2D,p.maskedSelection);
    // The validated selection contains only integer0/1. R8UI preserves those
    // exact shader values without a CPU DWORD expansion. Tight odd rows need
    // byte alignment; restore this owned context's established4-byte state.
    p.gl.glPixelStorei(GL_UNPACK_ALIGNMENT,1);
    p.gl.glTexSubImage2D(GL_TEXTURE_2D,0,0,0,patch.width,patch.height,GL_RED_INTEGER,GL_UNSIGNED_BYTE,coverage.data());
    p.gl.glPixelStorei(GL_UNPACK_ALIGNMENT,4);p.uploadBytes(std::uint64_t(patch.width)*patch.height);
    p.copyTexture(p.maskedColour,p.maskedSelection,s,{0,0,patch.width,patch.height},x,y,std::nullopt,UINT32_MAX);
    // Submission must complete before another patch overwrites shared scratch.
    p.flushCopies();p.check();
    for(int row=0;row<patch.height;++row){
        int col=0;while(col<patch.width){
            while(col<patch.width&&!coverage[std::size_t(row)*patch.width+col])++col;
            const auto first=col;while(col<patch.width&&coverage[std::size_t(row)*patch.width+col])++col;
            if(first<col)s.validity.define({x+first,y+row,x+col,y+row+1});
        }
    }
    ++p.counters.uploads;
}
void GlBlitter::reloadDib(SurfaceId id,const DibInput& dib,const std::optional<std::vector<Rect>>& dcRegions){
    if(isolated_){isolated_->call(wire::message(wire::Op::dib,id,dib,dcRegions),true);return;}
    auto& p=*impl_;p.thread();p.flushCopies();auto& s=p.get(id);
    const bool indexed=s.format.bits==8;
    const bool rgb565=s.format.bits==16 && s.format.masks==std::array<std::uint32_t,3>{0xf800,0x7e0,0x1f};
    if(!indexed && !rgb565 && ((s.format.bits!=24 && s.format.bits!=32) || s.format.masks!=std::array<std::uint32_t,3>{0xff0000,0xff00,0xff}))
        throw std::runtime_error("DIB reload requires indexed8, RGB565 or canonical RGB24/32 target");
    if(indexed && !std::all_of(s.paletteKnown.begin(),s.paletteKnown.end(),[](bool known){return known;}))
        throw std::runtime_error("Indexed DIB reload requires all 256 explicit palette entries");
    if(dcRegions){
        if(dcRegions->size()>maxClipRegions)throw std::runtime_error("DC region budget exceeded");
        for(auto r:*dcRegions)if(r.left<0 || r.top<0 || r.left>=r.right || r.top>=r.bottom || r.right>s.width || r.bottom>s.height)
            throw std::runtime_error("DC region outside destination");
    }
    auto image=decodeDibRgb(dib);
    const int w=std::min(image.width,s.width),h=std::min(image.height,s.height);
    Image converted{w,h,std::vector<std::uint32_t>(std::size_t(w)*h)};
    bool identicalPalette=indexed && dib.header[14]==8;
    if(identicalPalette)for(unsigned i=0;i<256;++i){const auto c=s.paletteColors[i];
        if(dib.palette[i*4]!=c.blue || dib.palette[i*4+1]!=c.green || dib.palette[i*4+2]!=c.red){identicalPalette=false;break;}
    }
    std::unordered_map<std::uint32_t,std::uint32_t> indices;
    for(int y=0;y<h;++y)for(int x=0;x<w;++x){
        auto color=image.pixels[std::size_t(y)*image.width+x];
        if(rgb565)color=((color>>19)&31u)<<11|((color>>10)&63u)<<5|((color>>3)&31u);
        else if(identicalPalette){
            const auto stride=(std::size_t(image.width)+3)&~std::size_t(3);
            color=dib.pixels[std::size_t(image.height-1-y)*stride+x];
        }else if(indexed){
            // Observed true-color input uses a 5-bit-bin center lookup; indexed
            // source palettes retain full channel precision before translation.
            if(dib.header[14]==24)color=(color&0xf8f8f8u)+0x040404u;
            const auto found=indices.find(color);
            if(found!=indices.end())color=found->second;
            else{
                const int red=int((color>>16)&255),green=int((color>>8)&255),blue=int(color&255);
                unsigned best=0,distance=UINT32_MAX;
                for(unsigned i=0;i<256;++i){const auto c=s.paletteColors[i];
                    const int r=red-c.red,g=green-c.green,b=blue-c.blue;
                    const auto d=unsigned(r*r+g*g+b*b);
                    if(d<distance){distance=d;best=i;}
                }
                indices.emplace(color,best);color=best;
            }
        }
        converted.pixels[std::size_t(y)*w+x]=color;
    }
    // DirectDraw's attached Blt clipper is separate from the application GDI
    // region. Overlapping GDI rectangles form a union of identical writes.
    const std::vector<Rect> whole{{0,0,w,h}};
    for(auto r:dcRegions?*dcRegions:whole){
        r.right=std::min(r.right,w);r.bottom=std::min(r.bottom,h);
        if(r.left>=r.right || r.top>=r.bottom)continue;
        Image patch{r.right-r.left,r.bottom-r.top,std::vector<std::uint32_t>(std::size_t(r.right-r.left)*(r.bottom-r.top))};
        for(int y=r.top;y<r.bottom;++y)std::copy_n(converted.pixels.begin()+std::size_t(y)*w+r.left,patch.width,patch.pixels.begin()+std::size_t(y-r.top)*patch.width);
        update(id,r.left,r.top,patch);
    }
}
void GlBlitter::copy(SurfaceId source,SurfaceId destination,Rect r,int x,int y,std::optional<std::uint32_t> key,
                     std::optional<SurfaceId> mask,std::uint32_t keyMask){
    DiagnosticCall diagnostic(__func__,{std::uint64_t(source),std::uint64_t(destination),std::uint64_t(r.left),std::uint64_t(r.top),std::uint64_t(r.right),std::uint64_t(r.bottom),std::uint64_t(x),std::uint64_t(y),std::uint64_t(bool(key)),std::uint64_t(key.value_or(0)),std::uint64_t(mask.value_or(0)),std::uint64_t(keyMask)});
    if(isolated_){isolated_->call(wire::message(wire::Op::copy,source,destination,r,x,y,key,mask,keyMask),true);return;}
    auto& p=*impl_;p.thread();auto& src=p.get(source);auto& dst=p.get(destination);
    if(source==destination)throw std::runtime_error("Self-copy is unsupported");
    if(src.format.bits!=dst.format.bits || src.format.masks!=dst.format.masks)throw std::runtime_error("Copy requires identical native formats");
    if(r.left<0 || r.top<0 || r.right<=r.left || r.bottom<=r.top || r.right>src.width || r.bottom>src.height ||
       x<0 || y<0 || x>dst.width-(r.right-r.left) || y>dst.height-(r.bottom-r.top))throw std::runtime_error("Copy rectangle is out of bounds");
    p.requireKnown(src,r,__func__,__LINE__);
    if(key || mask)p.requireKnown(dst,{x,y,x+r.right-r.left,y+r.bottom-r.top},__func__,__LINE__);
    if(key && src.format.bits<32 && *key>((std::uint32_t{1}<<src.format.bits)-1))throw std::runtime_error("Source key exceeds its format");
    if(mask){
        auto& m=p.get(*mask);
        p.requireKnown(m,r,__func__,__LINE__);
        if(*mask==destination || m.format.bits!=8 || m.width!=src.width || m.height!=src.height)
            throw std::runtime_error("Copy mask must be an indexed source-sized surface distinct from destination");
    }
    Current current(p.context,p.surface,p.batchDepth>0);
    p.copyTexture(src.native,mask?p.get(*mask).native:0,dst,r,x,y,key,keyMask);
    dst.validity.define({x,y,x+r.right-r.left,y+r.bottom-r.top});
}
void GlBlitter::composite(SurfaceId source,SurfaceId destination,Rect r,int x,int y,SurfaceId mask,const SpriteComposite& c,const std::array<std::uint16_t,256>* palette,std::uint64_t paletteStamp){
    const bool fastLocal=c.mode==CompositeMode::half||c.mode==CompositeMode::quarterSource||c.mode==CompositeMode::quarterDestination||c.mode==CompositeMode::additive;
    if(!isolated_ && impl_->batchDepth>0 &&
       (c.mode==CompositeMode::copy || (fastLocal && impl_->textureBarrier && impl_->blendBatchEnabled && (!palette || impl_->paletteCacheEnabled)))){
        auto& p=*impl_;auto& src=p.get(source);auto& dst=p.get(destination);auto& coverage=p.get(mask);
        const bool rgb565=dst.format.bits==16&&dst.format.masks==std::array<std::uint32_t,3>{0xf800,0x7e0,0x1f};
        const bool rgb555=dst.format.bits==16&&dst.format.masks==std::array<std::uint32_t,3>{0x7c00,0x3e0,0x1f};
        const bool rgb555Allowed=rgb555&&!palette&&(c.mode==CompositeMode::copy||c.mode==CompositeMode::half||c.mode==CompositeMode::quarterSource||c.mode==CompositeMode::quarterDestination);
        if(source==destination||mask==destination||(!rgb565&&!rgb555Allowed)||src.format.bits!=dst.format.bits||src.format.masks!=dst.format.masks||coverage.format.bits!=8||coverage.width!=src.width||coverage.height!=src.height){
            DiagnosticCall diagnostic(__func__,{std::uint64_t(source),std::uint64_t(destination),std::uint64_t(r.left),std::uint64_t(r.top),std::uint64_t(r.right),std::uint64_t(r.bottom),std::uint64_t(x),std::uint64_t(y),std::uint64_t(mask),std::uint64_t(int(c.mode)),std::uint64_t(c.rowPeriod),std::uint64_t(c.retainOutsideDisplacement),std::uint64_t(bool(palette))});
            throw std::invalid_argument("Composition requires matching packed colour storage and coverage; RGB555 admits only unpaletted colour blends");
        }
        if(r.left<0||r.top<0||r.right<=r.left||r.bottom<=r.top||r.right>src.width||r.bottom>src.height||x<0||y<0||x>dst.width-(r.right-r.left)||y>dst.height-(r.bottom-r.top)){
            DiagnosticCall diagnostic(__func__,{std::uint64_t(source),std::uint64_t(destination),std::uint64_t(r.left),std::uint64_t(r.top),std::uint64_t(r.right),std::uint64_t(r.bottom),std::uint64_t(x),std::uint64_t(y),std::uint64_t(mask),std::uint64_t(int(c.mode)),std::uint64_t(c.rowPeriod),std::uint64_t(c.retainOutsideDisplacement),std::uint64_t(bool(palette))});
            throw std::invalid_argument("Composition rectangle outside storage");
        }
        if(!src.validity.known(r)||!coverage.validity.known(r)||!dst.validity.known({0,0,dst.width,dst.height})){
            if(c.mode==CompositeMode::copy&&!palette){copy(source,destination,r,x,y,std::nullopt,mask);return;}
            DiagnosticCall diagnostic(__func__,{std::uint64_t(source),std::uint64_t(destination),std::uint64_t(r.left),std::uint64_t(r.top),std::uint64_t(r.right),std::uint64_t(r.bottom),std::uint64_t(x),std::uint64_t(y),std::uint64_t(mask),std::uint64_t(int(c.mode)),std::uint64_t(c.rowPeriod),std::uint64_t(c.retainOutsideDisplacement),std::uint64_t(bool(palette))});
            p.requireKnown(src,r,__func__,__LINE__);p.requireKnown(coverage,r,__func__,__LINE__);p.requireKnown(dst,{0,0,dst.width,dst.height},__func__,__LINE__);
        }
        if(c.mode==CompositeMode::copy)p.copyTexture(src.native,coverage.native,dst,r,x,y,std::nullopt,UINT32_MAX,palette,paletteStamp);
        else p.queueBlend(src,coverage,dst,r,x,y,c.mode,rgb555?0x3defu:0x7befu,palette,paletteStamp);
        return;
    }
    DiagnosticCall diagnostic(__func__,{std::uint64_t(source),std::uint64_t(destination),std::uint64_t(r.left),std::uint64_t(r.top),std::uint64_t(r.right),std::uint64_t(r.bottom),std::uint64_t(x),std::uint64_t(y),std::uint64_t(mask),std::uint64_t(int(c.mode)),std::uint64_t(c.rowPeriod),std::uint64_t(c.retainOutsideDisplacement),std::uint64_t(bool(palette))});
    if(c.mode==CompositeMode::displace)diagnostic.append(c.rowOffsets);
    if(isolated_){isolated_->call(wire::message(wire::Op::composite,source,destination,r,x,y,mask,c,palette?std::optional<std::array<std::uint16_t,256>>(*palette):std::nullopt),true);return;}
    if(c.mode==CompositeMode::copy&&!palette){copy(source,destination,r,x,y,std::nullopt,mask);return;}
    auto& p=*impl_;p.thread();auto& src=p.get(source);auto& dst=p.get(destination);auto& coverage=p.get(mask);
    const bool rgb555=dst.format.bits==16&&dst.format.masks==std::array<std::uint32_t,3>{0x7c00,0x3e0,0x1f};
    const bool rgb565=dst.format.bits==16&&dst.format.masks==std::array<std::uint32_t,3>{0xf800,0x7e0,0x1f};
    if(source==destination||mask==destination||(!rgb565&&!rgb555)||src.format.bits!=dst.format.bits||src.format.masks!=dst.format.masks||coverage.format.bits!=8||coverage.width!=src.width||coverage.height!=src.height||
       (rgb555&&(palette||(c.mode!=CompositeMode::half&&c.mode!=CompositeMode::quarterSource&&c.mode!=CompositeMode::quarterDestination))))
        throw std::invalid_argument("Composition requires matching packed colour storage and coverage; RGB555 admits only unpaletted colour blends");
    if(r.left<0||r.top<0||r.right<=r.left||r.bottom<=r.top||r.right>src.width||r.bottom>src.height||x<0||y<0||x>dst.width-(r.right-r.left)||y>dst.height-(r.bottom-r.top))throw std::invalid_argument("Composition rectangle outside storage");
    if(c.mode!=CompositeMode::copy&&c.mode!=CompositeMode::half&&c.mode!=CompositeMode::quarterSource&&c.mode!=CompositeMode::quarterDestination&&c.mode!=CompositeMode::displace&&c.mode!=CompositeMode::additive&&c.mode!=CompositeMode::runOutline)throw std::invalid_argument("Unsupported sprite composite mode");
    int reach=0;
    if(c.mode==CompositeMode::displace){
        if(!c.rowPeriod||c.rowPeriod>16)throw std::invalid_argument("Displacement row period outside bounds");
        for(unsigned i=0;i<c.rowPeriod;++i){if(c.rowOffsets[i]<0||c.rowOffsets[i]>16)throw std::invalid_argument("Backward or excessive displacement unsupported");reach=std::max(reach,c.rowOffsets[i]);}
        const auto lastSample=std::int64_t(y+r.bottom-r.top-1)*dst.width+x+r.right-r.left-1+reach;
        if(lastSample>=std::int64_t(dst.width)*dst.height&&!c.retainOutsideDisplacement){
            if(coverage.coverage.empty())throw std::invalid_argument("Displacement sample outside destination without owned mask proof");
            for(int row=0;row<r.bottom-r.top;++row)for(int col=0;col<r.right-r.left;++col){
                if(!coverage.coverage[std::size_t(r.top+row)*coverage.width+r.left+col])continue;
                const auto at=std::int64_t(y+row)*dst.width+x+col+c.rowOffsets[unsigned(y+row)%c.rowPeriod];
                if(at>=std::int64_t(dst.width)*dst.height)throw std::invalid_argument("Covered displacement sample outside destination");
            }
        }
    }
    p.requireKnown(src,r,__func__,__LINE__);p.requireKnown(coverage,r,__func__,__LINE__);p.requireKnown(dst,{0,0,dst.width,dst.height},__func__,__LINE__);
    Current current(p.context,p.surface,p.batchDepth>0);
    if(c.mode==CompositeMode::copy){p.copyTexture(src.native,coverage.native,dst,r,x,y,std::nullopt,UINT32_MAX,palette,paletteStamp);return;}
    const bool local=c.mode==CompositeMode::half||c.mode==CompositeMode::quarterSource||c.mode==CompositeMode::quarterDestination||c.mode==CompositeMode::additive;
    if(local&&p.textureBarrier&&p.batchDepth&&p.blendBatchEnabled&&(!palette||p.paletteCacheEnabled)){
        p.queueBlend(src,coverage,dst,r,x,y,c.mode,rgb555?0x3defu:0x7befu,palette,paletteStamp);return;
    }
    if(c.mode==CompositeMode::displace&&p.batchDepth&&!p.softwareRasterizer){
        p.queueDisplace(coverage,dst,r,x,y,c,reach);return;
    }
    p.damage(dst,{x,y,x+r.right-r.left,y+r.bottom-r.top});
    const int extraRows=(x+r.right-r.left-1+reach)/dst.width;
    Rect freeze=extraRows?Rect{0,y,dst.width,std::min(dst.height,y+r.bottom-r.top+extraRows)}:Rect{x,y,x+r.right-r.left+reach,y+r.bottom-r.top};
    auto& g=p.gl;const auto frozen=p.blendInput(dst,freeze,c.mode==CompositeMode::half||c.mode==CompositeMode::quarterSource||c.mode==CompositeMode::quarterDestination||c.mode==CompositeMode::additive);
    p.setScissor(true);g.glScissor(x,y,r.right-r.left,r.bottom-r.top);
    g.glActiveTexture(GL_TEXTURE0);g.glBindTexture(GL_TEXTURE_2D,src.native);g.glActiveTexture(GL_TEXTURE1);g.glBindTexture(GL_TEXTURE_2D,coverage.native);g.glActiveTexture(GL_TEXTURE2);g.glBindTexture(GL_TEXTURE_2D,frozen);
    p.useProgram(p.compositing->programId());p.selectPalette(p.compositeUniforms.indexed,p.compositeUniforms.palette,p.compositePalette,palette);g.glUniform2i(p.compositeUniforms.sourceOrigin,r.left,r.top);g.glUniform2i(p.compositeUniforms.destinationOrigin,x,y);g.glUniform2i(p.compositeUniforms.oldOrigin,freeze.left,freeze.top);g.glUniform1i(p.compositeUniforms.stride,dst.width);g.glUniform1i(p.compositeUniforms.mode,int(c.mode));g.glUniform1iv(p.compositeUniforms.rowOffsets,16,c.rowOffsets.data());g.glUniform1i(p.compositeUniforms.rowPeriod,int(c.rowPeriod));
    g.glUniform1i(p.compositeUniforms.height,dst.height);
    g.glUniform1ui(p.compositeUniforms.blendMask,rgb555?0x3defu:0x7befu);
    p.draw(3);p.check();++p.counters.copies;
}
void GlBlitter::colourRect(SurfaceId destination,const Image& pixels,Rect source,int x,int y,const SpriteComposite& mode){
    DiagnosticCall diagnostic(__func__,{std::uint64_t(destination),std::uint64_t(pixels.width),std::uint64_t(pixels.height),std::uint64_t(source.left),std::uint64_t(source.top),std::uint64_t(source.right),std::uint64_t(source.bottom),std::uint64_t(x),std::uint64_t(y),std::uint64_t(int(mode.mode))});
    if(isolated_){isolated_->call(wire::message(wire::Op::colour,destination,pixels,source,x,y,mode),true);return;}
    if(pixels.width>64||pixels.height>64)throw std::invalid_argument("Colour rectangle exceeds primitive budget");
    SurfaceId colour=0,mask=0;
    auto& p=*impl_;p.thread();const auto format=p.get(destination).format;
    if(format.bits!=16||(format.masks!=std::array<std::uint32_t,3>{0xf800,0x7e0,0x1f}&&format.masks!=std::array<std::uint32_t,3>{0x7c00,0x3e0,0x1f}))
        throw std::invalid_argument("Colour rectangle requires RGB565 or RGB555 storage");
    try{colour=create(pixels,format);mask=create({pixels.width,pixels.height,std::vector<std::uint32_t>(pixels.pixels.size(),1)},{8,{}});
        composite(colour,destination,source,x,y,mask,mode);destroy(mask);destroy(colour);
    }catch(...){if(mask)destroy(mask);if(colour)destroy(colour);throw;}
}
void GlBlitter::smallColourRects(SurfaceId destination,const std::vector<SmallColourDraw>& writes){
    smallColourRectBatch(destination,writes,512,false,__func__);
}
void GlBlitter::smallSpriteRects(SurfaceId destination,const std::vector<SmallColourDraw>& writes){
    if(isolated_)throw std::invalid_argument("Small sprite batches require direct rendering");
    smallColourRectBatch(destination,writes,4096,true,__func__);
}
void GlBlitter::smallColourRectBatch(SurfaceId destination,const std::vector<SmallColourDraw>& writes,std::size_t limit,bool allowFeedback,const char* operation){
    DiagnosticCall diagnostic(operation,{std::uint64_t(destination),std::uint64_t(writes.size())});
    if(writes.size()>limit)throw std::invalid_argument("Small colour write budget exceeded");
    // Validate the complete input before any pixel mutation, including the
    // isolated fallback. Never sample undefined destination words.
    const auto size=dimensions(destination);
    for(const auto& w:writes){const auto r=w.destination;
        if(r.left<0||r.top<0||r.right<=r.left||r.bottom<=r.top||r.right-r.left>2||r.bottom-r.top>2||r.right>size.width()||r.bottom>size.height()||
           (w.mode!=CompositeMode::copy&&w.mode!=CompositeMode::half&&w.mode!=CompositeMode::quarterSource&&w.mode!=CompositeMode::quarterDestination)||
           std::any_of(w.pixels.begin(),w.pixels.end(),[](auto p){return p>65535;}))
            throw std::invalid_argument("Invalid owned small colour write");
    }
    if(writes.empty())return;
    if(isolated_){
        // Keep the existing versioned renderer-service protocol. Its serial
        // colour operation retains recovery and ordered retry semantics.
        for(const auto& w:writes){const auto r=w.destination;Image image{r.right-r.left,r.bottom-r.top,{}};
            for(int y=0;y<image.height;++y)for(int x=0;x<image.width;++x)image.pixels.push_back(w.pixels[std::size_t(y)*2+x]);
            SpriteComposite mode;mode.mode=w.mode;colourRect(destination,image,{0,0,image.width,image.height},r.left,r.top,mode);
        }
        return;
    }
    auto& p=*impl_;p.thread();auto& dst=p.get(destination);
    const auto masks=dst.format.masks;const bool rgb555=masks==std::array<std::uint32_t,3>{0x7c00,0x3e0,0x1f};
    if(dst.format.bits!=16||(!rgb555&&masks!=std::array<std::uint32_t,3>{0xf800,0x7e0,0x1f}))
        throw std::invalid_argument("Small colour writes require RGB565/RGB555 storage");
    p.requireKnown(dst,{0,0,dst.width,dst.height},__func__,__LINE__);
    p.flushCopies();Current current(p.context,p.surface,p.batchDepth>0);auto& g=p.gl;
    if(!p.smallColour){
        auto shader=std::make_unique<QOpenGLShaderProgram>();
        if(!shader->addShaderFromSourceCode(QOpenGLShader::Vertex,smallColourVertex)||
           !shader->addShaderFromSourceCode(QOpenGLShader::Fragment,smallColourFragment)||!shader->link())
            throw GraphicsFailure(shader->log().toStdString());
        p.smallColourUniforms={shader->uniformLocation("oldOrigin"),shader->uniformLocation("canvasSize"),shader->uniformLocation("blendMask")};
        p.useProgram(shader->programId());
        g.glUniform1i(shader->uniformLocation("oldPixels"),2);
        g.glUniform1i(shader->uniformLocation("colourOperations"),3);
        p.smallColour=std::move(shader);
    }
    // These blends read only their own destination pixel. Partition into pixel
    // chains, retaining the exact input order within each chain. Each chain
    // computes its final native word in one fragment, including overlaps.
    // The colour API retains512 writes; sprite expansion permits4096*4
    // pixels. No destination readback or colour folding.
    struct Operation {int pixel;GLuint packed;};
    std::vector<Operation> operations;operations.reserve(writes.size()*4);
    auto area=writes.front().destination;
    for(const auto& w:writes){const auto r=w.destination;
        area={std::min(area.left,r.left),std::min(area.top,r.top),std::max(area.right,r.right),std::max(area.bottom,r.bottom)};
        for(int y=r.top;y<r.bottom;++y)for(int x=r.left;x<r.right;++x)
            operations.push_back({y*dst.width+x,w.pixels[std::size_t(y-r.top)*2+x-r.left]|(GLuint(w.mode)<<16)});
    }
    std::stable_sort(operations.begin(),operations.end(),[](const auto& a,const auto& b){return a.pixel<b.pixel;});
    std::vector<std::array<GLint,4>> instances;instances.reserve(operations.size());
    std::vector<GLuint> words;words.reserve(operations.size());
    for(std::size_t i=0;i<operations.size();){
        const auto first=i;const auto pixel=operations[i].pixel;
        do{words.push_back(operations[i++].packed);}while(i<operations.size()&&operations[i].pixel==pixel);
        instances.push_back({pixel%dst.width,pixel/dst.width,GLint(first),GLint(i-first)});
    }
    auto oldRegion=area;
    // Sprite batches emit one fragment per destination pixel. Its whole chain
    // reads that texel once, which permits ordered feedback on this canvas.
    const bool feedback=allowFeedback&&!p.softwareRasterizer&&!p.smallSpriteSnapshotBaseline;
    const auto frozen=p.blendInput(dst,oldRegion,feedback);
    p.damage(dst,area);p.setScissor(false);p.useProgram(p.smallColour->programId());
    g.glActiveTexture(GL_TEXTURE2);g.glBindTexture(GL_TEXTURE_2D,frozen);
    g.glUniform2i(p.smallColourUniforms.oldOrigin,oldRegion.left,oldRegion.top);
    g.glUniform2i(p.smallColourUniforms.canvasSize,dst.width,dst.height);
    g.glUniform1ui(p.smallColourUniforms.blendMask,rgb555?0x3defu:0x7befu);
    if(!p.colourBuffer)g.glGenBuffers(1,&p.colourBuffer);
    if(!p.colourOperations)g.glGenTextures(1,&p.colourOperations);
    g.glBindBuffer(GL_TEXTURE_BUFFER,p.colourBuffer);
    g.glBufferData(GL_TEXTURE_BUFFER,GLsizeiptr(words.size()*sizeof(GLuint)),words.data(),GL_STREAM_DRAW);
    g.glActiveTexture(GL_TEXTURE3);g.glBindTexture(GL_TEXTURE_BUFFER,p.colourOperations);
    g.glTexBuffer(GL_TEXTURE_BUFFER,GL_R32UI,p.colourBuffer);
    const GLintptr baseOffset=p.uploadInstanceBuffer(instances.data(),GLsizeiptr(instances.size()*sizeof(instances[0])));
    if(p.vertexLayout!=Impl::VertexLayout::smallColour){
        g.glEnableVertexAttribArray(0);g.glVertexAttribDivisor(0,1);
        g.glDisableVertexAttribArray(1);g.glDisableVertexAttribArray(2);
        p.vertexLayout=Impl::VertexLayout::smallColour;
    }
    g.glVertexAttribIPointer(0,4,GL_INT,sizeof(instances[0]),reinterpret_cast<const void*>(baseOffset));
    g.glDrawArraysInstanced(GL_TRIANGLES,0,6,GLsizei(instances.size()));
    ++p.counters.drawCalls;p.counters.drawInstances+=instances.size();p.counters.copies+=writes.size();p.check();
}
bool GlBlitter::canBatchSmallSprites() const {return !isolated_;}
bool GlBlitter::canBatchDestinationSamples() const {
    if(isolated_)return false;
    // Many short spans help the hardware driver but cost more than ordinary
    // sprites in software rasterizers. Preserve their established serial path.
    return !impl_->softwareRasterizer;
}
void GlBlitter::sampleDestination(SurfaceId destination,const std::vector<DestinationSample>& spans){
    DiagnosticCall diagnostic(__func__,{std::uint64_t(destination),std::uint64_t(spans.size())});
    if(isolated_)throw std::invalid_argument("Destination sampling uses direct rendering only");
    auto& p=*impl_;p.thread();auto& dst=p.get(destination);
    if(dst.format.bits!=16||dst.format.masks!=std::array<std::uint32_t,3>{0xf800,0x7e0,0x1f})
        throw std::invalid_argument("Destination sampling requires RGB565");
    if(spans.size()>65536)throw std::invalid_argument("Destination span budget exceeded");
    std::size_t pixels=0;std::int64_t previous=-1;
    Rect source{dst.width,dst.height,0,0},damage=source;
    for(const auto& s:spans){
        if(s.width<1||s.width>dst.width||s.x<0||s.sourceX<0||s.y<0||s.sourceY<0||
           s.x>dst.width-s.width||s.sourceX>dst.width-s.width||s.y>=dst.height||s.sourceY>=dst.height||
           std::int64_t(s.y)*dst.width+s.x<previous||(pixels+=s.width)>65536)
            throw std::invalid_argument("Invalid or overlapping destination samples");
        previous=std::int64_t(s.y)*dst.width+s.x+s.width;
        source={std::min(source.left,s.sourceX),std::min(source.top,s.sourceY),std::max(source.right,s.sourceX+s.width),std::max(source.bottom,s.sourceY+1)};
        damage={std::min(damage.left,s.x),std::min(damage.top,s.y),std::max(damage.right,s.x+s.width),std::max(damage.bottom,s.y+1)};
    }
    if(spans.empty())return;
    p.requireKnown(dst,{0,0,dst.width,dst.height},__func__,__LINE__);
    p.flushCopies();Current current(p.context,p.surface,p.batchDepth>0);
    const auto frozen=p.snapshot(dst,source);p.damage(dst,damage);
    // Use the existing integer copy shader and bounded instance buffer. Every
    // source is frozen and destination spans are disjoint; no texture feedback.
    for(const auto& s:spans){
        if(p.instances.empty()){
            p.copyDestination=&dst;p.copySource=frozen;p.copyMask=0;p.copyKey.reset();p.instanceKeyMask=UINT32_MAX;p.copyIndexed=false;p.copyBounds=damage;
        }
        p.instances.push_back({{s.x,s.y,s.width,1},{s.sourceX-source.left,s.sourceY-source.top},-1});
        if(p.instances.size()==4096)p.flushCopies();
    }
    p.flushCopies();++p.counters.copies;
}
void GlBlitter::additiveRect(SurfaceId destination,Rect r,const std::array<std::uint16_t,3>& channels){
    DiagnosticCall diagnostic(__func__,{std::uint64_t(destination),std::uint64_t(r.left),std::uint64_t(r.top),std::uint64_t(r.right),std::uint64_t(r.bottom),std::uint64_t(channels[0]),std::uint64_t(channels[1]),std::uint64_t(channels[2])});
    if(isolated_){isolated_->call(wire::message(wire::Op::additive,destination,r,channels),true);return;}
    auto& p=*impl_;p.thread();auto& dst=p.get(destination);
    if(dst.format.bits!=16||dst.format.masks!=std::array<std::uint32_t,3>{0xf800,0x7e0,0x1f}||
       r.left<0||r.top<0||r.right<=r.left||r.bottom<=r.top||r.right>dst.width||r.bottom>dst.height)
        throw std::invalid_argument("Additive rectangle requires in-bounds RGB565 storage");
    p.requireKnown(dst,{0,0,dst.width,dst.height},__func__,__LINE__);
    Current current(p.context,p.surface,p.batchDepth>0);
    if(p.textureBarrier&&p.batchDepth&&p.blendBatchEnabled){
        p.queueAdditiveRect(dst,r,channels);return;
    }
    p.damage(dst,r);
    auto& g=p.gl;auto region=r;const auto frozen=p.blendInput(dst,region,true);
    p.setScissor(true);g.glScissor(r.left,r.top,r.right-r.left,r.bottom-r.top);
    // Only oldPixels is sampled in mode6, at this fragment's destination texel.
    for(unsigned unit=0;unit<3;++unit){g.glActiveTexture(GL_TEXTURE0+unit);g.glBindTexture(GL_TEXTURE_2D,frozen);}
    p.useProgram(p.compositing->programId());g.glUniform1i(p.compositeUniforms.mode,6);g.glUniform2i(p.compositeUniforms.oldOrigin,region.left,region.top);
    g.glUniform3ui(p.compositeUniforms.additive,channels[0],channels[1],channels[2]);p.draw(3);
    p.check();++p.counters.copies;
}
void GlBlitter::invalidateContents(SurfaceId id){
    DiagnosticCall diagnostic(__func__,{std::uint64_t(id)});
    if(isolated_){isolated_->call(wire::message(wire::Op::invalidate,id),true);return;}
    auto& p=*impl_;p.thread();p.flushCopies();p.get(id).validity.invalidate();p.get(id).coverage.clear();++p.revision;
}
void GlBlitter::setClipper(SurfaceId id,const ClipperState& clipper){
    DiagnosticCall diagnostic(__func__,{std::uint64_t(id),std::uint64_t(clipper.attached),std::uint64_t(bool(clipper.regions))});
    if(isolated_){isolated_->call(wire::message(wire::Op::clip,id,clipper),true);return;}
    auto& p=*impl_;p.thread();p.flushCopies();auto& s=p.get(id);
    validateClipper(clipper,s.width,s.height);s.clipper=clipper;++p.revision;
}
SurfaceCopyResult GlBlitter::surfaceCopy(SurfaceId source,SurfaceId destination,const SurfaceCopyRequest& request,
                                       std::optional<std::uint32_t> nativeKey){
    DiagnosticCall diagnostic(__func__,{std::uint64_t(source),std::uint64_t(destination),std::uint64_t(int(request.api)),std::uint64_t(request.flags),std::uint64_t(request.source.left),std::uint64_t(request.source.top),std::uint64_t(request.source.right),std::uint64_t(request.source.bottom),std::uint64_t(request.destination.left),std::uint64_t(request.destination.top),std::uint64_t(request.destination.right),std::uint64_t(request.destination.bottom),std::uint64_t(request.sourceBusy),std::uint64_t(request.destinationBusy),std::uint64_t(bool(nativeKey)),std::uint64_t(nativeKey.value_or(0))});
    if(isolated_){return wire::decode<SurfaceCopyResult>(isolated_->call(wire::message(wire::Op::surfaceCopy,source,destination,request,nativeKey),true));}
    auto& p=*impl_;p.thread();if(source==destination)p.flushCopies();const auto& s=p.get(source);auto& d=p.get(destination);
    if(source==destination && request.flags!=0 && request.flags!=(request.api==SurfaceCopyApi::BltFast?0x10u:0x01000000u))
        throw std::runtime_error("Self-copy requires opaque flags");
    if(s.format.bits!=d.format.bits || s.format.masks!=d.format.masks)
        throw std::runtime_error("Surface2 copy requires identical native formats");
    if(nativeKey && s.format.bits<32 && *nativeKey>((std::uint32_t{1}<<s.format.bits)-1))
        throw std::runtime_error("Source key exceeds native storage width");
    const auto keyMask=s.format.bits==8?255u:s.format.masks[0]|s.format.masks[1]|s.format.masks[2];
    const auto plan=planSurfaceCopy(s.width,s.height,d.width,d.height,d.clipper,request);
    if(source==destination){
        if(nativeKey){
            std::size_t pixels=0;
            for(const auto& piece:plan.pieces)
                pixels+=std::size_t(piece.source.right-piece.source.left)*(piece.source.bottom-piece.source.top);
            if(pixels>4096)throw std::runtime_error("Ordered keyed overlap pixel budget exceeded");
        }
        Current current(p.context,p.surface);
        // Each ordered clip piece sees preceding writes, then freezes its own source.
        for(const auto& piece:plan.pieces){
            p.requireKnown(d,piece.source,__func__,__LINE__);
            if(nativeKey){
                p.requireKnown(d,{piece.x,piece.y,piece.x+piece.source.right-piece.source.left,piece.y+piece.source.bottom-piece.source.top},__func__,__LINE__);
                p.copySharedKeyed(d,piece,*nativeKey,keyMask);
            }else p.copyShared(d,piece);
            d.validity.define({piece.x,piece.y,piece.x+piece.source.right-piece.source.left,piece.y+piece.source.bottom-piece.source.top});
        }
    }else for(const auto& piece:plan.pieces)copy(source,destination,piece.source,piece.x,piece.y,nativeKey,std::nullopt,keyMask);
    return {plan.hresult,unsigned(plan.pieces.size())};
}
void GlBlitter::swapContents(SurfaceId first,SurfaceId second){
    DiagnosticCall diagnostic(__func__,{std::uint64_t(first),std::uint64_t(second)});
    if(isolated_){isolated_->call(wire::message(wire::Op::swap,first,second),true);return;}
    auto& p=*impl_;p.thread();p.flushCopies();auto& a=p.get(first);auto& b=p.get(second);
    if(first==second || a.width!=b.width || a.height!=b.height ||
       a.format.bits!=b.format.bits || a.format.masks!=b.format.masks)
        throw std::runtime_error("Aliased or incompatible surface swap");
    std::swap(a.native,b.native);std::swap(a.validity,b.validity);std::swap(a.coverage,b.coverage);
    p.damage(a,{0,0,a.width,a.height},false);p.damage(b,{0,0,b.width,b.height},false);
}
void GlBlitter::setPalette(SurfaceId id,unsigned first,const std::vector<Rgb>& colors){
    if(isolated_){isolated_->call(wire::message(wire::Op::palette,id,first,colors),true);return;}
    auto& p=*impl_;p.thread();p.flushCopies();auto& s=p.get(id);
    if(s.format.bits!=8 || colors.empty() || first>=256 || colors.size()>256-first)throw std::runtime_error("Invalid indexed palette update");
    std::vector<std::uint8_t> bytes;bytes.reserve(colors.size()*4);
    for(auto c:colors){bytes.push_back(c.red);bytes.push_back(c.green);bytes.push_back(c.blue);bytes.push_back(255);}
    Current current(p.context,p.surface);auto& g=p.gl;g.glActiveTexture(GL_TEXTURE1);g.glBindTexture(GL_TEXTURE_2D,s.palette);
    g.glTexSubImage2D(GL_TEXTURE_2D,0,int(first),0,int(colors.size()),1,GL_RGBA_INTEGER,GL_UNSIGNED_BYTE,bytes.data());p.uploadBytes(colors.size()*4);
    p.check();for(unsigned i=0;i<colors.size();++i){s.paletteColors[first+i]=colors[i];s.paletteKnown[first+i]=true;}p.damage(s,{0,0,s.width,s.height},false);++p.counters.paletteUpdates;
}
Image GlBlitter::read(SurfaceId id){
    DiagnosticCall diagnostic(__func__,{std::uint64_t(id)});
    if(isolated_){return wire::decode<Image>(isolated_->call(wire::message(wire::Op::read,id)));}
    auto& p=*impl_;p.thread();p.flushCopies();auto& s=p.get(id);p.requireKnown(s,{0,0,s.width,s.height},__func__,__LINE__);Current current(p.context,p.surface);p.attach(s.native,s.width,s.height);
    Image out{s.width,s.height,std::vector<std::uint32_t>(std::size_t(s.width)*s.height)};
    p.gl.glReadPixels(0,0,s.width,s.height,GL_RED_INTEGER,GL_UNSIGNED_INT,out.pixels.data());
    p.check(true);++p.counters.nativeReadbacks;return out;
}
namespace {
// Kept local to the owning renderer; both output paths use identical conversion.
template<class Owner,class Surface>
void resolvePresentation(Owner& p,Surface& s,GLuint target,const std::optional<Rect>& damage){
    if(!damage)return;
    auto& g=p.gl;
    const auto r=*damage;
    p.attach(target,s.width,s.height);p.setScissor(true);g.glScissor(r.left,r.top,r.right-r.left,r.bottom-r.top);g.glActiveTexture(GL_TEXTURE0);g.glBindTexture(GL_TEXTURE_2D,s.native);
    g.glActiveTexture(GL_TEXTURE1);g.glBindTexture(GL_TEXTURE_2D,s.palette);
    p.useProgram(p.presentation->programId());
    g.glUniform1i(p.presentationUniforms.indexed,s.format.bits==8);
    g.glUniform1i(p.presentationUniforms.rgb565,s.format.bits==16 && s.format.masks==std::array<std::uint32_t,3>{0xf800,0x7e0,0x1f});
    std::array<GLuint,3> low{1,1,1},maximum{1,1,1};
    if(s.format.bits!=8)for(unsigned i=0;i<3;++i){low[i]=s.format.masks[i]&(~s.format.masks[i]+1);maximum[i]=s.format.masks[i]/low[i];}
    g.glUniform3uiv(p.presentationUniforms.masks,1,s.format.masks.data());
    g.glUniform3uiv(p.presentationUniforms.lowBits,1,low.data());g.glUniform3uiv(p.presentationUniforms.maxima,1,maximum.data());
    p.draw(3);
    p.check();
    p.counters.presentationPixels+=std::uint64_t(r.right-r.left)*(r.bottom-r.top);
}
}
QImage GlBlitter::present(SurfaceId id){
    DiagnosticCall diagnostic(__func__,{std::uint64_t(id)});
    if(isolated_){return wire::decode<QImage>(isolated_->call(wire::message(wire::Op::present,id)));}
    auto& p=*impl_;p.thread();p.flushCopies();auto& s=p.get(id);p.requireKnown(s,{0,0,s.width,s.height},__func__,__LINE__);Current current(p.context,p.surface);auto& g=p.gl;
    if(!s.rgba){g.glActiveTexture(GL_TEXTURE0);s.rgba=p.texture(GL_RGBA8UI,GL_RGBA_INTEGER,GL_UNSIGNED_BYTE,s.width,s.height,nullptr);s.rgbaDamage=Rect{0,0,s.width,s.height};}
    resolvePresentation(p,s,s.rgba,s.rgbaDamage);s.rgbaDamage.reset();
    p.attach(s.rgba,s.width,s.height);
    QImage out(s.width,s.height,QImage::Format_RGBA8888);if(out.isNull())throw std::runtime_error("Cannot allocate presentation image");
    g.glReadPixels(0,0,s.width,s.height,GL_RGBA_INTEGER,GL_UNSIGNED_BYTE,out.bits());
    p.check(true);++p.counters.presentations;++p.counters.rgbaReadbacks;return out;
}
QSize GlBlitter::dimensions(SurfaceId id) const{
    if(isolated_){return wire::decode<QSize>(isolated_->call(wire::message(wire::Op::dimensions,id)));}
    auto& p=*impl_;p.thread();const auto& s=p.get(id);return {s.width,s.height};
}
GpuFrame GlBlitter::presentGpu(SurfaceId id){
    DiagnosticCall diagnostic(__func__,{std::uint64_t(id)});
    if(isolated_){
        auto bytes=isolated_->call(wire::message(wire::Op::frame,id));QDataStream in(bytes);in.setVersion(QDataStream::Qt_6_0);
        QImage pixels;PixelFormat format;wire::values(in,pixels,format);wire::check(in);
        auto lease=rasterFrames_[id].lock();if(!lease){lease=std::make_shared<GpuFrame::Data>();rasterFrames_[id]=lease;}
        {std::lock_guard<std::mutex> lock(lease->mutex);lease->raster=std::move(pixels);lease->dimensions=lease->raster.size();lease->format=format;}
        return GpuFrame(std::move(lease));
    }
    auto& p=*impl_;p.thread();
    p.flushCopies();auto& s=p.get(id);p.requireKnown(s,{0,0,s.width,s.height},__func__,__LINE__);Current current(p.context,p.surface,p.batchDepth>0);auto& g=p.gl;
    auto frame=s.gpu.lock();
    if(!frame){
        frame=std::make_shared<GpuFrame::Data>();frame->owner=impl_;frame->dimensions={s.width,s.height};frame->format=s.format;
        g.glActiveTexture(GL_TEXTURE0);
        frame->texture=p.texture(GL_RGBA8UI,GL_RGBA_INTEGER,GL_UNSIGNED_BYTE,s.width,s.height,nullptr);
        s.gpu=frame;p.trackFrame(frame);++p.counters.gpuPresentationAllocations;
        s.gpuDamage=Rect{0,0,s.width,s.height};
    }
    if(frame->consumed){g.glWaitSync(frame->consumed,0,GL_TIMEOUT_IGNORED);g.glDeleteSync(frame->consumed);frame->consumed=nullptr;}
    resolvePresentation(p,s,frame->texture,s.gpuDamage);s.gpuDamage.reset();
    if(frame->produced)g.glDeleteSync(frame->produced);
    frame->produced=g.glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);
    if(!frame->produced)throw GraphicsFailure("Cannot fence GPU presentation");
    g.glFlush();p.check();++p.counters.presentations;++p.counters.gpuPresentations;++p.revision;
    return GpuFrame(std::move(frame));
}
void GlBlitter::importGpu565(SurfaceId id,const GpuFrame& frame){
    DiagnosticCall diagnostic(__func__,{std::uint64_t(id),std::uint64_t(frame.size().width()),std::uint64_t(frame.size().height())});
    if(isolated_){if(!frame.hasRaster())throw std::runtime_error("Isolated import requires owned raster frame");isolated_->call(wire::message(wire::Op::importFrame,id,frame.raster(),frame.data_->format),true);return;}
    auto& p=*impl_;p.thread();auto& s=p.get(id);
    const PixelFormat f{16,{0xf800,0x7e0,31}};
    if(!frame.data_ || s.format.bits!=f.bits || s.format.masks!=f.masks ||
       frame.data_->format.bits!=f.bits || frame.data_->format.masks!=f.masks ||
       frame.size()!=QSize(s.width,s.height))throw std::runtime_error("Resident GPU import format/extent");
    p.flushCopies();Current current(p.context,p.surface);auto& g=p.gl;
    const auto texture=frame.textureForCurrentContext();
    p.attach(s.native,s.width,s.height);p.setScissor(false);p.useProgram(p.importing->programId());
    g.glActiveTexture(GL_TEXTURE0);g.glBindTexture(GL_TEXTURE_2D,texture);
    g.glUniform1i(p.importing->uniformLocation("rgbaPixels"),0);
    g.glBindVertexArray(p.vao);p.draw(3);p.check();
    frame.samplingComplete();s.validity.define({0,0,s.width,s.height});
    p.damage(s,{0,0,s.width,s.height});++p.counters.copies;
}
ClipperState GlBlitter::surfaceClipper(SurfaceId id) const{
    if(isolated_){return wire::decode<ClipperState>(isolated_->call(wire::message(wire::Op::clipper,id)));}impl_->thread();return impl_->get(id).clipper;}
void GlBlitter::copyCoordinates(SurfaceId pixels,std::optional<SurfaceId> source,SurfaceId destination,Rect r,int x,int y,std::optional<std::uint32_t> key){
    DiagnosticCall diagnostic(__func__,{std::uint64_t(pixels),std::uint64_t(source.value_or(0)),std::uint64_t(destination),std::uint64_t(r.left),std::uint64_t(r.top),std::uint64_t(r.right),std::uint64_t(r.bottom),std::uint64_t(x),std::uint64_t(y),std::uint64_t(bool(key)),std::uint64_t(key.value_or(0))});
    if(isolated_){isolated_->call(wire::message(wire::Op::coordinates,pixels,source,destination,r,x,y,key),true);return;}
 auto& p=*impl_;p.thread();p.flushCopies();auto& a=p.get(pixels);auto& d=p.get(destination);
 if(d.format.bits!=32 || r.left<0 || r.top<0 || r.right> a.width || r.bottom>a.height || r.right<=r.left || r.bottom<=r.top || x<0 || y<0 || x>d.width-(r.right-r.left) || y>d.height-(r.bottom-r.top))throw std::invalid_argument("Coordinate copy bounds/format");
 if(source && *source==destination){
  if(key)throw std::invalid_argument("Keyed coordinate self copy requires ordered pixel semantics");
  surfaceCopy(*source,destination,{SurfaceCopyApi::BltFast,r,{x,y,x+r.right-r.left,y+r.bottom-r.top},0});return;
 }
 // The pixel input is a sampler too, even when coordinates come from a
 // separate surface. Only the self-copy route above may reuse the target.
 if(pixels==destination)throw std::invalid_argument("Coordinate pixel input aliases destination");
 p.requireKnown(a,r,__func__,__LINE__);
 GLuint coordinates=0;if(source){auto& c=p.get(*source);if(c.format.bits!=32 || c.width!=a.width || c.height!=a.height)throw std::invalid_argument("Coordinate source extent/format");p.requireKnown(c,r,__func__,__LINE__);coordinates=c.native;}
 Current current(p.context,p.surface);auto& g=p.gl;p.attach(d.native,d.width,d.height);p.setScissor(true);g.glScissor(x,y,r.right-r.left,r.bottom-r.top);p.useProgram(p.coordinateProgram->programId());
 g.glActiveTexture(GL_TEXTURE0);g.glBindTexture(GL_TEXTURE_2D,a.native);g.glActiveTexture(GL_TEXTURE1);g.glBindTexture(GL_TEXTURE_2D,coordinates);
 const auto u=[&](const char* name){return p.coordinateProgram->uniformLocation(name);};g.glUniform1i(u("sourcePixels"),0);g.glUniform1i(u("sourceCoordinates"),1);g.glUniform1i(u("mappedSource"),bool(source));g.glUniform1i(u("hasKey"),bool(key));g.glUniform1ui(u("sourceKey"),key.value_or(0));g.glUniform2i(u("sourceOrigin"),r.left,r.top);g.glUniform2i(u("destinationOrigin"),x,y);p.draw(3);p.check();d.validity.define({x,y,x+r.right-r.left,y+r.bottom-r.top});p.damage(d,{x,y,x+r.right-r.left,y+r.bottom-r.top});++p.counters.copies;
}
void GlBlitter::assembleMappedWorld(SurfaceId destination,SurfaceId ui,SurfaceId coordinates,const GpuFrame& world){
    DiagnosticCall diagnostic(__func__,{std::uint64_t(destination),std::uint64_t(ui),std::uint64_t(coordinates),std::uint64_t(world.size().width()),std::uint64_t(world.size().height())});
    if(isolated_){if(!world.hasRaster())throw std::runtime_error("Isolated import requires owned raster frame");isolated_->call(wire::message(wire::Op::mapped,destination,ui,coordinates,world.raster(),world.data_->format),true);return;}
 auto& p=*impl_;p.thread();p.flushCopies();auto& d=p.get(destination);auto& a=p.get(ui);auto& c=p.get(coordinates);const PixelFormat rgb{16,{0xf800,0x7e0,31}};
 if(!world.data_ || world.data_->format.bits!=16 || world.data_->format.masks!=rgb.masks || a.format.bits!=16 || a.format.masks!=rgb.masks || d.format.bits!=16 || d.format.masks!=rgb.masks || c.format.bits!=32 || a.width!=d.width || a.height!=d.height || c.width!=d.width || c.height!=d.height || destination==ui || destination==coordinates)throw std::invalid_argument("Mapped native frame extent/format");
 p.requireKnown(a,{0,0,a.width,a.height},__func__,__LINE__);p.requireKnown(c,{0,0,c.width,c.height},__func__,__LINE__);Current current(p.context,p.surface);auto& g=p.gl;const auto texture=world.textureForCurrentContext();p.attach(d.native,d.width,d.height);p.setScissor(false);p.useProgram(p.mappedWorldProgram->programId());
 g.glActiveTexture(GL_TEXTURE0);g.glBindTexture(GL_TEXTURE_2D,texture);g.glActiveTexture(GL_TEXTURE1);g.glBindTexture(GL_TEXTURE_2D,a.native);g.glActiveTexture(GL_TEXTURE2);g.glBindTexture(GL_TEXTURE_2D,c.native);
 const auto u=[&](const char* name){return p.mappedWorldProgram->uniformLocation(name);};g.glUniform1i(u("worldPixels"),0);g.glUniform1i(u("uiPixels"),1);g.glUniform1i(u("coordinates"),2);g.glUniform1i(u("worldWidth"),world.size().width());p.draw(3);p.check();world.samplingComplete();d.validity.define({0,0,d.width,d.height});p.damage(d,{0,0,d.width,d.height});++p.counters.copies;
}
Image GlBlitter::draw(const Blit& c){
    validate(c);
    const PixelFormat f{c.bits,c.bits==8?std::array<std::uint32_t,3>{}:c.bits==16?
        std::array<std::uint32_t,3>{0xf800,0x7e0,0x1f}:std::array<std::uint32_t,3>{0xff0000,0xff00,0xff}};
    SurfaceId src=0,dst=0;
    try {src=create(c.source,f);dst=create(c.destination,f);copy(src,dst,c.sourceRect,c.destinationX,c.destinationY,c.sourceKey);
        auto output=read(dst);destroy(dst);dst=0;destroy(src);src=0;return output;
    }catch(...){if(dst)destroy(dst);if(src)destroy(src);throw;}
}
#include "isolated_dispatch.inc"
}
