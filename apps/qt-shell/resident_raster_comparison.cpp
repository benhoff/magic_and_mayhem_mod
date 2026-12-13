#include "resident_raster_comparison.hpp"
#include "../scene-session/session.hpp"
#include "../../compat/legacy/canvas_world.hpp"
#include "../../protocols/include/mnm/canvas_producers_v3.h"
#include <QJsonArray>
#include <algorithm>
#include <map>
#include <tuple>

namespace {
using namespace mnm;
using render::CompositeMode;
using render::Image;
using render::Rect;
using render::SpriteColourTable;

struct Draw {
    const assets::SpriteFrame* frame;
    SpriteColourTable colours{};
    Rect clip;
    int x, y, shade;
    CompositeMode mode;
    int backend;
    std::size_t ordinal;
    std::size_t frameNumber=0;
    std::string resource;
};

auto rectangle(Rect r) {return std::tuple{r.left,r.top,r.right,r.bottom};}
QJsonArray rect(Rect r) {return {r.left,r.top,r.right,r.bottom};}

bool visible(const Draw& d) {
    const auto& f=*d.frame;
    const auto left=std::int64_t(d.x)-f.originX;
    const auto top=std::int64_t(d.y)-f.originY;
    const bool shadow=d.mode==CompositeMode::projectedShadow;
    const std::int64_t projectedTop=top+(shadow?f.height/2:0);
    if ((d.backend==0 || d.backend==9) &&
        (left<d.clip.left || left+f.width>=d.clip.right)) return false;
    if (shadow && (left<d.clip.left || left+f.width+f.height/2>d.clip.right)) return false;
    return f.width && f.height && left<d.clip.right && left+f.width>d.clip.left &&
        projectedTop<d.clip.bottom && projectedTop+f.height>d.clip.top;
}

bool sameSource(const Draw& a,const Draw& b) {
    const auto& x=*a.frame;
    const auto& y=*b.frame;
    return x.width==y.width && x.height==y.height && x.originX==y.originX &&
        x.originY==y.originY && x.opaqueMask==y.opaqueMask && x.pixels==y.pixels;
}

bool sameDraw(const Draw& a,const Draw& b) {
    return a.x==b.x && a.y==b.y && a.mode==b.mode && rectangle(a.clip)==rectangle(b.clip) &&
        sameSource(a,b) && (a.mode==CompositeMode::projectedShadow || a.colours==b.colours);
}

void raster(render::CanvasSequence& s,unsigned canvas,const Draw& d) {
    s.raster(canvas,*d.frame,d.x,d.y,d.clip,unsigned(d.mode),d.backend,d.colours);
}

QJsonObject describe(const Draw& d) {
    const auto& f=*d.frame;
    return {{"ordinal",qint64(d.ordinal)},{"frame_number",qint64(d.frameNumber)},
        {"resource",QString::fromStdString(d.resource)},{"source_bytes",qint64(f.encodedSize)},
        {"size",QJsonArray{qint64(f.width),qint64(f.height)}},
        {"origin",QJsonArray{f.originX,f.originY}},{"anchor",QJsonArray{d.x,d.y}},
        {"clip",rect(d.clip)},{"shade",d.shade},{"composite",int(d.mode)},{"backend",d.backend}};
}

std::size_t difference(const Image& a,const Image& b,Rect v,QJsonArray* first=nullptr) {
    std::size_t count=0;
    for (int y=v.top;y<v.bottom;++y) for (int x=v.left;x<v.right;++x) {
        const auto at=std::size_t(y)*a.width+x;
        if (a.pixels[at]==b.pixels[at]) continue;
        if (first && !count)
            *first={x,y,qint64(a.pixels[at]),qint64(b.pixels[at])};
        ++count;
    }
    return count;
}

SpriteColourTable colours(const assets::Sprite& sprite,const assets::SpriteFrame& f,
                          const std::optional<SpriteColourTable>& override) {
    if (override) return *override;
    SpriteColourTable result{};
    if (f.paletteIndex) {
        const auto& palette=sprite.palettes.at(*f.paletteIndex);
        for (std::size_t i=0;i<palette.size();++i)
            result[i]=std::uint16_t((palette[i].red>>3)<<11 | (palette[i].green>>2)<<5 | palette[i].blue>>3);
    }
    return result;
}

void requireOrdinary(CompositeMode mode) {
    if (mode!=CompositeMode::copy && mode!=CompositeMode::half &&
        mode!=CompositeMode::quarterSource && mode!=CompositeMode::quarterDestination &&
        mode!=CompositeMode::projectedShadow)
        throw std::invalid_argument("Raster trace requires ordinary sprite operations");
}
}

QJsonObject compareResidentRaster(const mnm::legacy::CanvasProducerStream& stream,
    const mnm::scene::SceneFramePlan& plan,const mnm::assets::ResourceManager& resources,
    const Image& entry,const Image& reference,const Image& candidate,Rect viewport) {
    using namespace mnm;
    if (entry.width!=candidate.width || entry.height!=candidate.height ||
        entry.width!=reference.width || entry.height!=reference.height)
        throw std::invalid_argument("Raster trace destination extent");
    std::vector<Draw> original,native;
    std::vector<std::shared_ptr<const assets::SpriteFrame>> frames;
    legacy::CanvasFrameCache cache;
    bool active=false;
    for (const auto& operation:stream.operations) {
        const auto& r=operation.fields;
        if (r[2]==MNM_PRODUCER_QUEUE_ENTRY) active=true;
        if (r[2]==MNM_PRODUCER_QUEUE_RETURN) active=false;
        if (!active) continue;
        if (r[2]==MNM_PRODUCER_COLOUR_RECT || r[2]==MNM_PRODUCER_RGB_ADD ||
            r[2]==MNM_PRODUCER_FILL)
            throw std::invalid_argument("Raster trace encountered a non-sprite queue operation");
        if (r[2]!=MNM_PRODUCER_RASTER) continue;
        const auto draw=legacy::producerWorldDraw(operation);
        requireOrdinary(draw.composite.mode);
        const auto frame=cache.frame(operation,draw.frame.indexed);
        Draw record{frame.get(),draw.colours.value_or(SpriteColourTable{}),draw.clip,draw.x,draw.y,
                    std::int32_t(r[16]),draw.composite.mode,int(draw.backend),r[1],0,{}};
        if (visible(record)) {
            original.push_back(std::move(record));
            frames.push_back(frame);
        }
    }
    for (std::size_t i=0;i<plan.queue.size();++i) {
        const auto& row=plan.queue[i];
        if (!row.rasterize || !row.draw.visible) continue;
        row.forEachRaster([&](const auto& draw) {
            requireOrdinary(draw.composite.mode);
            const auto& sprite=std::get<assets::Sprite>(resources.resident(draw.resource).image);
            const auto& frame=sprite.frames.at(draw.frame);
            Draw record{&frame,colours(sprite,frame,draw.colours),draw.viewport.value_or(viewport),
                draw.anchorX,draw.anchorY,row.shade,draw.composite.mode,-1,i,draw.frame,draw.resource.name};
            if (visible(record)) native.push_back(std::move(record));
        });
    }
    render::CanvasSequence replay;
    constexpr unsigned observed=1, planned=2;
    replay.create(observed,entry.width,entry.height);
    replay.create(planned,entry.width,entry.height);
    // Start from an independently defined RGB565 surface to expose source
    // differences before considering history or previous composition.
    const Rect whole{0,0,entry.width,entry.height};
    replay.fill(observed,whole,0x7bef);
    replay.fill(planned,whole,0x7bef);
    QJsonObject result{{"original_rasters",qint64(original.size())},{"native_rasters",qint64(native.size())}};
    const auto shadows=[](const auto& draws) {
        std::vector<const Draw*> result;
        for (const auto& draw:draws)
            if (draw.mode==CompositeMode::projectedShadow) result.push_back(&draw);
        return result;
    };
    const auto referenceShadows=shadows(original), nativeShadows=shadows(native);
    std::size_t matchingShadows=0, matchingClippedShadows=0;
    for (std::size_t i=0;i<std::min(referenceShadows.size(),nativeShadows.size());++i) {
        const auto& a=*referenceShadows[i];
        const auto& b=*nativeShadows[i];
        if (!sameDraw(a,b)) continue;
        ++matchingShadows;
        if (a.clip.bottom<viewport.bottom) {
            ++matchingClippedShadows;
            if (!result.contains("first_clipped_shadow"))
                result["first_clipped_shadow"]=QJsonObject{{"original",describe(a)},{"native",describe(b)}};
        }
    }
    result["projected_shadows"]=QJsonObject{{"original",qint64(referenceShadows.size())},
        {"native",qint64(nativeShadows.size())},{"matching",qint64(matchingShadows)},
        {"matching_with_lower_clip",qint64(matchingClippedShadows)}};
    for (std::size_t i=0;i<std::min(original.size(),native.size());++i) {
        const auto& a=original[i];
        const auto& b=native[i];
        raster(replay,observed,a);
        raster(replay,planned,b);
        if (sameDraw(a,b)) continue;
        QJsonArray first;
        const auto differs=difference(replay.read(observed),replay.read(planned),viewport,&first);
        if (!differs) continue;
        result["first_raster_difference"]=QJsonObject{{"position",qint64(i)},
            {"original",describe(a)},{"native",describe(b)},{"same_frame_pixels",sameSource(a,b)},
            {"same_palette",a.colours==b.colours},{"different_prefix_pixels",qint64(differs)},
            {"first_pixel",first}};
        break;
    }
    std::map<std::tuple<unsigned,unsigned,unsigned>,std::size_t> values;
    for (int y=viewport.top;y<viewport.bottom;++y) for (int x=viewport.left;x<viewport.right;++x) {
        const auto at=std::size_t(y)*entry.width+x;
        if (reference.pixels[at]!=candidate.pixels[at])
            ++values[{entry.pixels[at],reference.pixels[at],candidate.pixels[at]}];
    }
    std::vector<std::pair<std::size_t,std::tuple<unsigned,unsigned,unsigned>>> frequency;
    for (const auto& [pixel,count]:values) frequency.emplace_back(count,pixel);
    std::sort(frequency.rbegin(),frequency.rend());
    QJsonArray differences;
    for (std::size_t i=0;i<std::min<std::size_t>(8,frequency.size());++i) {
        const auto& [count,pixel]=frequency[i];
        const auto [before,after,actual]=pixel;
        differences.append(QJsonArray{qint64(before),qint64(after),qint64(actual),qint64(count)});
    }
    result["top_differing_pixels_entry_reference_candidate_count"]=differences;
    return result;
}
