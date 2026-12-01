#include "live_terrain_cache.hpp"

#include "terrain_map.hpp"
#include "mnm/terrain_handoff_v1.h"
#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace mnm::scene {
namespace {
using assets::Bytes;
using assets::MapAsset;
using assets::MapCell;
using assets::TerrainCatalog;

void require(bool condition, const char* reason) {
    if (!condition) throw std::invalid_argument(reason);
}
std::uint16_t half(const std::uint8_t* bytes) {
    return std::uint16_t(bytes[0]) | std::uint16_t(bytes[1]) << 8;
}
std::uint32_t word(const std::uint8_t* bytes) {
    return half(bytes) | std::uint32_t(half(bytes+2)) << 16;
}
bool same(const MapCell& a, const MapCell& b) {
    return a.definition==b.definition && a.references==b.references &&
           a.flags8==b.flags8 && a.flags10==b.flags10;
}
bool sameTerrain(const MapCell& a, const MapCell& b) {
    return a.definition==b.definition && a.flags8==b.flags8 &&
           ((a.flags10^b.flags10)&0xfffcu)==0;
}
std::size_t terrainDifferences(const MapAsset& a, const MapAsset& b) {
    std::size_t differences=0;
    for (std::size_t i=0; i<a.cells.size(); ++i)
        differences+=!sameTerrain(a.cells[i],b.cells[i]);
    return differences;
}
void decodeCells(MapAsset& map,const std::uint8_t* bytes,std::size_t count,std::size_t definitions) {
    map.cells.resize(count);
    for (auto& cell:map.cells) {
        cell.definition=half(bytes);
        require(cell.definition<definitions,"Live terrain definition outside catalog");
        for (unsigned i=0; i<3; ++i) cell.references[i]=half(bytes+2+i*2);
        cell.flags8=half(bytes+8);
        cell.flags10=half(bytes+10);
        bytes+=MNM_TH_CELL;
    }
}
TerrainCatalog decodeCatalog(const std::uint8_t* bytes,std::size_t count) {
    TerrainCatalog catalog;
    catalog.records.resize(count);
    for (auto& record:catalog.records) {
        std::copy_n(bytes,32,record.begin());
        std::copy_n(bytes+32,16,record.begin()+0x84);
        std::copy_n(bytes+48,32,record.begin()+0xd0);
        std::copy_n(bytes+80,4,record.begin()+0x94);
        record[0xa8]=bytes[84];
        record[0xb0]=bytes[85];
        require(bytes[86]==0 && bytes[87]==0,"Live terrain catalog reserved bytes");
        bytes+=MNM_TH_CATALOG;
    }
    return catalog;
}
}

TerrainHandoffResult LiveTerrainCache::apply(const assets::Bytes& record) {
    return decode(record,false);
}
std::shared_ptr<const LiveTerrain> LiveTerrainCache::readPublished(const assets::Bytes& record,
                                                                    std::uint32_t sequence) {
    LiveTerrainCache reader;
    if (!sequence || record.size()<MNM_TH_HEADER || word(record.data()+MNM_TH_SEQUENCE)!=sequence)
        throw std::invalid_argument("Published terrain sequence");
    reader.decode(record,true);
    return reader.current();
}
TerrainHandoffResult LiveTerrainCache::decode(const assets::Bytes& record,bool published) {
    require(record.size()>=MNM_TH_HEADER+MNM_TH_TRAILER &&
            record.size()<=MNM_TH_MAX_BYTES,"Live terrain record length");
    const auto* data=record.data();
    require(std::memcmp(data,MNM_TH_MAGIC,8)==0 && word(data+8)==MNM_TH_VERSION &&
            word(data+MNM_TH_SIZE)==record.size() && word(data+56)==0 && word(data+60)==0,
            "Live terrain header");
    const auto sequence=word(data+MNM_TH_SEQUENCE), generation=word(data+MNM_TH_GENERATION);
    const auto kind=word(data+MNM_TH_KIND), labelLength=word(data+MNM_TH_LABEL_LENGTH);
    require(sequence && (published || sequence==sequence_+1) && generation &&
            kind>=MNM_TH_DERIVE && kind<=MNM_TH_RELEASED && labelLength<=MNM_TH_LABEL,
            "Live terrain sequence, generation or kind");
    const auto* trailer=data+record.size()-MNM_TH_TRAILER;
    require(word(trailer)==sequence && word(trailer+4)==record.size(),"Live terrain commit trailer");
    if (kind==MNM_TH_RELEASED) {
        require(!published && current_ && generation==current_->generation &&
                record.size()==MNM_TH_HEADER+MNM_TH_TRAILER &&
                std::all_of(data+MNM_TH_WIDTH,data+MNM_TH_TICK,[](auto value){return value==0;}) &&
                word(data+MNM_TH_BEFORE_BYTES)==0,"Live terrain release identity");
        TerrainHandoffResult result{kind,sequence,generation,current_->revision,word(data+MNM_TH_TICK),
                                    0,0,0,current_->mapLabel};
        current_.reset();
        sequence_=sequence;
        return result;
    }
    auto next=std::make_shared<LiveTerrain>();
    next->generation=generation;
    auto& map=next->geometry;
    map.width=word(data+MNM_TH_WIDTH);
    map.height=word(data+MNM_TH_HEIGHT);
    map.layers=word(data+MNM_TH_LAYERS);
    const auto definitions=word(data+MNM_TH_DEFINITIONS);
    require(map.width && map.width<=MNM_TH_MAX_XY && map.height && map.height<=MNM_TH_MAX_XY &&
            map.layers && map.layers<=MNM_TH_MAX_Z && definitions && definitions<=MNM_TH_MAX_DEFINITIONS,
            "Live terrain grid dimensions or catalog extent");
    const auto plane=map.width*map.height;
    const auto count=plane*map.layers;
    const std::size_t cellBytes=count*MNM_TH_CELL;
    const std::size_t beforeBytes=mnm_th_has_before(kind)?cellBytes:0;
    require(word(data+MNM_TH_BEFORE_BYTES)==beforeBytes &&
            record.size()==MNM_TH_HEADER+MNM_TH_LABEL+(map.height+map.layers)*4+
                definitions*MNM_TH_CATALOG+beforeBytes+cellBytes+MNM_TH_TRAILER,
            "Live terrain payload extent");
    const auto* cursor=data+MNM_TH_HEADER;
    require(std::all_of(cursor,cursor+labelLength,[](auto value){return value!=0;}) &&
            std::all_of(cursor+labelLength,cursor+MNM_TH_LABEL,[](auto value){return value==0;}),
            "Live terrain map label");
    next->mapLabel.assign(reinterpret_cast<const char*>(cursor),labelLength);
    cursor+=MNM_TH_LABEL;
    for (std::uint32_t y=0; y<map.height; ++y,cursor+=4) {
        require(word(cursor)==y*map.width,"Live terrain row ordinals");
        next->rows.push_back(y*map.width);
    }
    for (std::uint32_t z=0; z<map.layers; ++z,cursor+=4) {
        require(word(cursor)==z*plane,"Live terrain layer ordinals");
        next->layers.push_back(z*plane);
    }
    next->catalog=decodeCatalog(cursor,definitions);
    cursor+=definitions*MNM_TH_CATALOG;
    decodeCells(map,cursor+beforeBytes,count,definitions);
    MapAsset before;
    if (beforeBytes) {
        before.width=map.width;
        before.height=map.height;
        before.layers=map.layers;
        decodeCells(before,cursor,count,definitions);
    }

    if (published) {
        require(kind!=MNM_TH_DERIVE,"Published terrain requires a completed map");
        next->revision=sequence;
        current_=std::move(next);
        return {};
    }
    TerrainHandoffResult result{kind,sequence,generation,0,word(data+MNM_TH_TICK),
                                count,0,0,next->mapLabel};
    if (kind==MNM_TH_DERIVE) {
        require(generation>lastGeneration_ && generation>pendingGeneration_,
                "Live terrain geometry generation regressed");
        result.changedCells=terrainDifferences(before,map);
        reconstruction::deriveTerrainSurfaces(before,next->catalog);
        require(std::equal(before.cells.begin(),before.cells.end(),map.cells.begin(),same),
                "Native terrain geometry differs from the original pass");
        pendingGeneration_=generation;
    } else if (kind==MNM_TH_INITIALIZED || kind==MNM_TH_RESTORED) {
        require(generation>lastGeneration_ &&
                (kind==MNM_TH_INITIALIZED?generation>=pendingGeneration_:generation>pendingGeneration_),
                "Live terrain load generation regressed");
        next->revision=0;
        current_=std::move(next);
        lastGeneration_=generation;
        pendingGeneration_=0;
    } else {
        require(current_ && !pendingGeneration_ && generation==lastGeneration_ &&
                current_->mapLabel==next->mapLabel && current_->rows==next->rows &&
                current_->layers==next->layers && current_->geometry.width==map.width,
                "Live terrain edit outside the active map");
        result.changedCells=terrainDifferences(before,map);
        require(result.changedCells!=0,"Live terrain edit has no structural changes");
        result.precedingTerrainDrift=terrainDifferences(current_->geometry,before);
        next->revision=current_->revision+1;
        result.revision=next->revision;
        current_=std::move(next);
    }
    sequence_=sequence;
    return result;
}
}
