#include "scene_renderer.hpp"
#include "resource-fixtures.hpp"
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <climits>
#include <iostream>
using namespace mnm;
using namespace resource_test;
static Bytes image(unsigned width,unsigned height,bool indexed){
    const unsigned base=28+(indexed?768:0),header=40+height*8;
    Bytes delta,pixels;std::vector<unsigned> ds,ps;
    for(unsigned y=0;y<height;++y){
        ds.push_back(delta.size());ps.push_back(pixels.size());unsigned x=0;
        const auto opaque=[&](unsigned col){return (col+y*3)%7!=2;};
        while(x<width){unsigned skip=0;while(x<width&&!opaque(x)){++skip;++x;}delta.push_back(skip);if(x==width)break;
            unsigned n=0;while(x<width&&opaque(x)){const unsigned value=(x+y*11)%13==0?0:(x*7919+y*997)&65535;
                pixels.push_back(indexed?std::uint8_t((x+y)%256):std::uint8_t(value));if(!indexed)pixels.push_back(value>>8);++x;++n;}
            delta.push_back(n);
        }
    }
    Bytes bytes(base+header+delta.size()+pixels.size(),0);
    word(bytes,0,0x00525053);word(bytes,4,bytes.size());word(bytes,8,4);word(bytes,12,1);word(bytes,16,indexed?1:0);
    if(indexed)for(unsigned i=0;i<256;++i){bytes[24+i*3]=i;bytes[25+i*3]=i*3;bytes[26+i*3]=255-i;}
    word(bytes,base,bytes.size()-base);word(bytes,base+4,width);word(bytes,base+8,height);word(bytes,base+12,unsigned(-3));word(bytes,base+16,2);
    word(bytes,base+28,indexed?0:0xffffffff);
    for(unsigned y=0;y<height;++y){word(bytes,base+40+y*8,header+ds[y]);word(bytes,base+44+y*8,header+delta.size()+ps[y]);}
    std::copy(delta.begin(),delta.end(),bytes.begin()+base+header);std::copy(pixels.begin(),pixels.end(),bytes.begin()+base+header+delta.size());return bytes;
}
static unsigned blend(unsigned s,unsigned d,render::CompositeMode mode){
    constexpr unsigned m=0x7bef;
    if(mode==render::CompositeMode::copy)return s;
    if(mode==render::CompositeMode::half)return ((s>>1)&m)+((d>>1)&m);
    if(mode==render::CompositeMode::quarterSource){const auto h=(d>>1)&m;return h+((h>>1)&m)+((s>>2)&(m>>1)&m);}
    const auto h=(s>>1)&m;return h+((h>>1)&m)+((d>>2)&(m>>1)&m);
}
static render::Image scalar(render::Image out,const std::vector<render::SceneDraw>& draws,assets::ResourceManager& resources){
    for(const auto& d:draws){if(!d.visible)continue;
        const auto clip=d.clip?d.viewport.value_or(render::Rect{0,0,out.width,out.height}):render::Rect{0,0,out.width,out.height};
        render::PreparedSpriteFrame source;
        if(d.colourRectangle){source.pixels=d.colourRectangle->pixels;source.mask={source.pixels.width,source.pixels.height,std::vector<std::uint32_t>(source.pixels.pixels.size(),1)};}
        else{const auto& sprite=std::get<assets::Sprite>(resources.load(d.resource).image);source=render::prepareSpriteFrame(sprite,d.frame,d.colours?&*d.colours:nullptr);}
        const auto x=std::int64_t(d.anchorX)-source.originX,y=std::int64_t(d.anchorY)-source.originY;
        for(int sy=0;sy<source.pixels.height;++sy)for(int sx=0;sx<source.pixels.width;++sx){
            const auto px=x+sx,py=y+sy;const auto i=std::size_t(sy)*source.pixels.width+sx;
            if(!source.mask.pixels[i]||px<clip.left||py<clip.top||px>=clip.right||py>=clip.bottom)continue;
            auto& pixel=out.pixels[std::size_t(py)*out.width+px];pixel=blend(source.pixels.pixels[i],pixel,d.composite.mode);
        }
    }
    return out;
}
int main(int argc,char** argv)try{
    QGuiApplication app(argc,argv);QTemporaryDir temp;const auto root=std::filesystem::path(temp.path().toStdString());
    write(root,"indexed.spr",image(13,17,true));write(root,"words.spr",image(32,32,false));write(root,"large.spr",image(33,3,true));
    assets::ResourceManager resources(store(root));
    const assets::ResourceId indexed{assets::ResourceKind::ui,"indexed"},words{assets::ResourceKind::ui,"words"},large{assets::ResourceKind::ui,"large"};
    resources.bind(indexed,spr("indexed.spr"));resources.bind(words,spr("words.spr"));resources.bind(large,spr("large.spr"));
    render::GlBlitter renderer;render::Image base{96,80,{}};for(unsigned i=0;i<96*80;++i)base.pixels.push_back((i*1031)&65535);
    unsigned comparisons=0;std::uint64_t saved=0;
    for(bool atlas:{false,true}){
        render::SceneLimits limits;limits.batchSmallSprites=true;limits.cache.indexedAtlas=atlas;auto serial=limits;serial.batchSmallSprites=false;
        render::SceneRenderer fast(renderer,resources,base,limits),old(renderer,resources,base,serial);
        std::vector<render::SceneDraw> draws;
        for(unsigned i=0;i<620;++i){
            render::SceneDraw d{i%5?indexed:words,0,int(i*13%112)-12,int(i*7%99)-10};
            d.composite.mode=std::array<render::CompositeMode,4>{render::CompositeMode::copy,render::CompositeMode::half,render::CompositeMode::quarterSource,render::CompositeMode::quarterDestination}[i%4];
            if(i%3==0){render::SpriteColourTable palette{};for(unsigned p=0;p<256;++p)palette[p]=(p*3571+i*7919)&65535;if(d.resource==indexed)d.colours=palette;}
            if(i%11==0)d.anchorX=d.anchorY=8; // Long, overlapping integer blend chains.
            if(i%17==0)d.viewport=render::Rect{3,5,89,73};
            if(i%29==0&&i%23!=0){d.clip=false;d.anchorX=d.anchorY=20;d.viewport.reset();}
            if(i%23==0)d.visible=false;
            draws.push_back(d);
            if(i%31==0){auto barrier=d;barrier.resource=large;barrier.colours.reset();barrier.visible=true;draws.push_back(barrier);}
            if(i%47==0){auto barrier=d;barrier.colours.reset();barrier.colourRectangle=render::ColourRectangle{{3,2,{0,1,0xffff,0x7bef,0x1234,0x4321}}};barrier.visible=true;draws.push_back(barrier);}
        }
        for(int x:{INT_MIN,INT_MAX}){auto d=draws[1];d.anchorX=x;draws.push_back(d);}
        const auto expected=scalar(base,draws,resources);
        for(auto budget:{std::size_t(1),std::size_t(3),std::size_t(32),std::size_t(12320)}){
            fast.beginFrame(draws);const auto before=renderer.stats();while(!fast.drawNext(budget)){}
            require(renderer.stats().nativeReadbacks==before.nativeReadbacks&&renderer.stats().rgbaReadbacks==before.rgbaReadbacks,"Batch introduced an ordinary readback");
            const auto fastCalls=renderer.stats().drawCalls-before.drawCalls;const auto serialBefore=renderer.stats().drawCalls;old.draw(draws);
            const auto oldCalls=renderer.stats().drawCalls-serialBefore;
            if(budget==12320){
                if(!atlas){require(fastCalls<oldCalls,"Small sprite batches did not reduce draws");saved+=oldCalls-fastCalls;}
                else{require(fastCalls<100&&oldCalls<100,"Atlas-backed small sprite batches did not stay compact");if(oldCalls>fastCalls)saved+=oldCalls-fastCalls;}
            }
            require(fast.read().pixels==expected.pixels&&old.read().pixels==expected.pixels,"Masked small sprites changed ordered native pixels");++comparisons;
        }
        fast.releaseCachedImages();fast.draw(draws);require(fast.read().pixels==expected.pixels,"Cache release changed batched pixels");++comparisons;
    }
    const auto target=renderer.create({2,2,{1,2,3,4}},{16,{0xf800,0x7e0,31}});
    const render::SmallColourDraw write{{0,0,2,2},{0xffff,0x1234,0,0x7bef},render::CompositeMode::half};
    rejected([&]{renderer.smallSpriteRects(target,std::vector<render::SmallColourDraw>(4097,write));});
    auto invalid=write;invalid.destination.right=3;
    rejected([&]{renderer.smallSpriteRects(target,{write,invalid});});
    require(renderer.read(target).pixels==std::vector<std::uint32_t>({1,2,3,4}),"Invalid sprite batch changed earlier pixels");
    renderer.destroy(target);require(renderer.stats().surfaces==0,"Small sprite batch leaked storage");
    std::cout<<QJsonDocument(QJsonObject{{"success",true},{"full_frame_comparisons",int(comparisons)},{"draw_calls_saved",double(saved)},{"driver",QString::fromStdString(renderer.driver().renderer)}}).toJson(QJsonDocument::Compact).constData()<<'\n';return 0;
}catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
