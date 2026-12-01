#include "terrain_raster_sources.hpp"
#include "../../reconstruction/rendering/blue_palette_refresh.hpp"
#include "mnm/world_continuous_checksum.h"
#include "mnm/world_terrain_draws_v1.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace mnm::scene {
namespace {
std::uint32_t word(const std::uint8_t* p) {
    return p[0] | std::uint32_t(p[1])<<8 | std::uint32_t(p[2])<<16 |
           std::uint32_t(p[3])<<24;
}
void put(std::uint8_t* p, std::uint32_t value) {
    for (unsigned i=0;i<4;++i) p[i]=static_cast<std::uint8_t>(value>>(8*i));
}
double real(const std::uint8_t* p) {
    const auto bits=std::uint64_t(word(p)) | std::uint64_t(word(p+4))<<32;
    double value;
    std::memcpy(&value,&bits,sizeof value);
    return value;
}
std::uint32_t* atomic(std::uint8_t* p) {
    return reinterpret_cast<std::uint32_t*>(p);
}
}
TerrainRasterSources::TerrainRasterSources(std::uint8_t* shared, assets::Bytes encoded,
                                           const assets::Sprite& sprite)
    :encoded_(std::move(encoded)),sprite_(sprite),shared_(shared) {}

bool TerrainRasterSources::settings() {
    const auto* bytes=shared_+MNM_TS_SETTINGS;
    std::optional<std::array<double,3>> tint;
    if (word(shared_+MNM_TS_BLUE_TAG)==MNM_TS_BLUE_MAGIC) {
        const auto* rg=shared_+MNM_TS_BLUE_RED_GREEN;
        std::array values{real(rg),real(rg+8),real(shared_+MNM_TS_BLUE_BLUE)};
        if (std::all_of(values.begin(),values.end(),[](double value) {
            return std::isfinite(value) && std::abs(value)<=1000.;
        })) tint=values;
    }
    if (std::equal(settings_.begin(),settings_.end(),bytes) && tint==blueTint_) return false;
    blueTint_=tint;
    std::copy_n(bytes,settings_.size(),settings_.begin());
    palettes_.clear();
    handles_.clear();
    return true;
}

std::uint32_t TerrainRasterSources::known(const LiveTerrainBodyRow& body, bool clipped, bool refreshed) const {
    const auto style=body.draw.shade==-127 && !clipped?MNM_TD_BLACK_STYLE:
        ((body.palette+(clipped?0u:2u))<<16)|std::uint16_t(body.draw.shade);
    const auto entry=handles_.find({body.draw.frame,style|(refreshed?MNM_TS_BLUE_STYLE:0u)});
    return entry==handles_.end() || entry->second==~0u?0:entry->second;
}

void TerrainRasterSources::prepare(const LiveTerrainBodyRow& body, bool blackDraws) {
    if (body.draw.shade==-127 && !blackDraws) return;
    prepareVariant(body,false);
    if (body.draw.shade==-127) prepareVariant(body,true);
    else if (body.palette==1 && blueTint_) prepareVariant(body,false,true);
}

std::uint32_t TerrainRasterSources::prepareStyle(std::uint32_t frame, std::uint32_t style) {
    const auto ordinal=(style&~MNM_TS_BLUE_STYLE)>>16;
    const bool refreshed=style&MNM_TS_BLUE_STYLE;
    const auto shade=std::uint16_t(style);
    if ((ordinal!=2 && ordinal!=3) || shade==MNM_TD_BLACK_SHADE ||
        (refreshed && (ordinal!=3 || !blueTint_)))
        return 0;
    LiveTerrainBodyRow row{};
    row.draw.frame=frame;
    row.draw.shade=shade<=0x7fffu?shade:int(shade)-0x10000;
    row.palette=ordinal-2;
    prepareVariant(row,false,refreshed);
    return known(row,false,refreshed);
}

void TerrainRasterSources::prepareVariant(const LiveTerrainBodyRow& body, bool clipped, bool refreshed) {
    const auto frame=body.draw.frame;
    const auto ordinal=body.palette+(clipped?0u:2u);
    const auto shade=body.draw.shade;
    const bool black=shade==-127 && !clipped;
    if ((!black && body.palette>1) || frame>=sprite_.frames.size()) return;
    const auto& art=sprite_.frames[frame];
    if (!art.paletteIndex || *art.paletteIndex>=sprite_.palettes.size() ||
        art.encodedSize<40 || art.encodedSize>MNM_TS_FRAME_MAX ||
        std::uint64_t(art.sourceOffset)+art.encodedSize>encoded_.size()) return;
    const auto refreshFlag=refreshed?MNM_TS_BLUE_STYLE:0u;
    const auto style=black?MNM_TD_BLACK_STYLE:refreshFlag|(ordinal<<16)|std::uint16_t(shade);
    auto& handle=handles_[{frame,style}];
    if (handle) return;
    handle=~0u;
    const auto* source=encoded_.data()+art.sourceOffset;
    const auto [prepared,firstUse]=preparedFrames_.try_emplace(frame);
    auto& runs=prepared->second;
    if (firstUse) {
        const auto width=word(source+4), height=word(source+8);
        if (word(source)==art.encodedSize && height && height<=MNM_TS_MAX_ROWS) {
            runs.resize(height);
            if (!mnm_world_generic_frame(source,art.encodedSize,width,height,3,1,nullptr,runs.data()))
                runs.clear();
        }
    }
    const auto used=__atomic_load_n(atomic(shared_+MNM_TS_USED),__ATOMIC_RELAXED);
    const auto payloadSize=art.encodedSize+MNM_TS_PALETTE;
    const auto entrySize=MNM_TS_ENTRY+((payloadSize+3u)&~3u)+runs.size()*MNM_TS_RUN_BYTES;
    const auto definitions=word(shared_+MNM_TS_DEFINITIONS);
    if (used<MNM_TS_DATA || used>MNM_TS_BYTES || entrySize>MNM_TS_BYTES-used ||
        definitions>=MNM_TS_MAX_DEFINITIONS) return;
    static constexpr reconstruction::PaletteWords blackTable{};
    const reconstruction::PaletteWords* table=&blackTable;
    if (!black) {
        const auto count=word(settings_.data());
        const auto* config=settings_.data()+8+(ordinal&1u)*24;
        if (count<2 || count>256 || (count&1)) return;
        const auto key=std::make_pair(*art.paletteIndex,ordinal|refreshFlag);
        auto found=palettes_.find(key);
        if (found==palettes_.end()) {
            reconstruction::PaletteRgb rgb;
            const auto& palette=sprite_.palettes[key.first];
            for (unsigned i=0;i<rgb.size();++i)
                rgb[i]={palette[i].red,palette[i].green,palette[i].blue};
            const reconstruction::PaletteShadingConfig spec{count,int(word(config)),
                int(word(config+4)),real(config+8),real(config+16)};
            try {
                const bool rgb555=word(settings_.data()+4)!=0;
                if (refreshed) {
                    if (count&(count-1)) return;
                    // The in-place blue refresh reads the normal intensity
                    // exponent and the blue levels and saturation exponent.
                    const auto power=real(settings_.data()+16);
                    if (!std::isfinite(power) || power<0 || power>1000 ||
                        !std::isfinite(spec.saturationPower) || spec.saturationPower<0 || spec.saturationPower>1000 ||
                        spec.intensityLevel<1 || spec.intensityLevel>1000 ||
                        spec.saturationLevel<1 || spec.saturationLevel>1000) return;
                    const auto intensity=double(reconstruction::paletteDarkPower(spec.intensityLevel,power));
                    const auto saturation=double(reconstruction::paletteDarkPower(spec.saturationLevel,spec.saturationPower));
                    if (!std::isfinite(intensity) || !std::isfinite(saturation) ||
                        intensity<=0 || saturation<=0) return;
                    reconstruction::ShadedPalette palette;
                    palette.neutral=(count-1)/2;
                    for (auto n=count;n<256;n*=2) ++palette.shift;
                    palette.tables.resize(palette.neutral+1);
                    reconstruction::writeRefreshedBluePalette(palette.neutral,power,intensity,saturation,
                        *blueTint_,true,rgb555,true,
                        [&](unsigned colour,unsigned channel){return rgb[colour][channel];},
                        [&](unsigned index,unsigned colour,std::uint16_t value){palette.tables[index][colour]=value;});
                    found=palettes_.emplace(key,std::move(palette)).first;
                } else {
                    auto result=reconstruction::buildPaletteEffect(rgb,clipped?ordinal:ordinal+6,spec,{},rgb555);
                    found=palettes_.emplace(key,std::move(result.palette)).first;
                }
            } catch (const std::invalid_argument&) {
                return;
            }
        }
        try {
            table=&found->second.tables[found->second.tableIndex(shade)];
        } catch (const std::out_of_range&) {
            return;
        }
    }
    auto* entry=shared_+used;
    auto* payload=entry+MNM_TS_ENTRY;
    std::copy_n(source,art.encodedSize,payload);
    put(payload+28,0);
    for (unsigned i=0;i<table->size();++i) {
        const auto colour=(*table)[i];
        payload[art.encodedSize+2*i]=static_cast<std::uint8_t>(colour);
        payload[art.encodedSize+2*i+1]=static_cast<std::uint8_t>(colour>>8);
    }
    auto* preparedRun=payload+payloadSize;
    for (const auto& run:runs) {
        put(preparedRun,run.row);
        put(preparedRun+4,run.start | std::uint32_t(run.end)<<16);
        preparedRun+=MNM_TS_RUN_BYTES;
    }
    put(entry,art.encodedSize);
    put(entry+4,mnm_cont_crc32c(payload,payloadSize));
    put(entry+8,frame);
    put(entry+12,style);
    put(entry+MNM_TS_PREPARED_ROWS,static_cast<std::uint32_t>(runs.size()));
    put(shared_+MNM_TS_DEFINITIONS,definitions+1);
    __atomic_store_n(atomic(shared_+MNM_TS_USED),static_cast<std::uint32_t>(used+entrySize),__ATOMIC_RELEASE);
    handle=used;
}
}
