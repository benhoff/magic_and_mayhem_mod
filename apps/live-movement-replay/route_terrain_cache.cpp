#include "route_terrain_cache.hpp"
#include "route_world.hpp"
#include "mnm/terrain_handoff_ring.h"
#include "mnm/terrain_navigation_v1.h"

#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace mnm::movement {
namespace {
using Word = std::uint32_t;
constexpr std::size_t headerSize=MNM_TNV_HEADER_WORDS*4;
constexpr std::size_t cellSize=MNM_TNV_CELL_WORDS*4;
constexpr std::size_t catalogSize=MNM_TNV_CATALOG_WORDS*4;
constexpr std::size_t maximumSize=headerSize+cellSize*MNM_TH_MAX_XY*MNM_TH_MAX_XY*MNM_TH_MAX_Z+
                                   catalogSize*MNM_TH_MAX_DEFINITIONS;

Word word(const std::uint8_t* bytes) {
    return bytes[0] | Word(bytes[1])<<8 | Word(bytes[2])<<16 | Word(bytes[3])<<24;
}

const std::uint8_t* map_file(const std::filesystem::path& path,std::size_t minimum,
                             std::size_t maximum,std::size_t& size) {
    const int fd=open(path.c_str(),O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK);
    if (fd<0) return nullptr;
    struct stat info{};
    void* mapping=MAP_FAILED;
    if (fstat(fd,&info)==0 && S_ISREG(info.st_mode) && info.st_size>=0 &&
        static_cast<std::size_t>(info.st_size)>=minimum &&
        static_cast<std::size_t>(info.st_size)<=maximum) {
        const auto length=static_cast<std::size_t>(info.st_size);
        mapping=mmap(nullptr,length,PROT_READ,MAP_SHARED,fd,0);
        if (mapping!=MAP_FAILED) size=length;
    }
    close(fd);
    return mapping==MAP_FAILED ? nullptr : static_cast<const std::uint8_t*>(mapping);
}
}

RouteTerrainCache::RouteTerrainCache(const char* channel) {
    if (!channel) return;
    const std::filesystem::path path(channel);
    path_=path.parent_path()/MNM_TNV_FILE;
    std::size_t ringSize=0;
    ring_=map_file(path,MNM_THR_BYTES,MNM_THR_BYTES,ringSize);
    if (ring_ && (std::memcmp(ring_,MNM_THR_MAGIC,8)!=0 || word(ring_+8)!=MNM_THR_BYTES ||
                  word(ring_+12)!=MNM_THR_STRIDE)) {
        munmap(const_cast<std::uint8_t*>(ring_),MNM_THR_BYTES);
        ring_=nullptr;
    }
}

RouteTerrainCache::~RouteTerrainCache() {
    if (ring_) munmap(const_cast<std::uint8_t*>(ring_),MNM_THR_BYTES);
    if (snapshot_) munmap(const_cast<std::uint8_t*>(snapshot_),size_);
}

std::uint32_t RouteTerrainCache::committed() const {
    return mnm_thr_committed(ring_);
}

void RouteTerrainCache::bind(std::uint32_t sequence) {
    if (snapshot_) munmap(const_cast<std::uint8_t*>(snapshot_),size_);
    snapshot_=map_file(path_,headerSize,maximumSize,size_);
    sequence_=sequence;
    if (!snapshot_) return;
    const auto entry=[this](unsigned i) { return word(snapshot_+i*4); };
    const auto width=entry(TNV_WIDTH), height=entry(TNV_HEIGHT), depth=entry(TNV_LAYERS);
    const auto definitions=entry(TNV_DEFINITIONS);
    if (entry(TNV_MAGIC)!=MNM_TNV_MAGIC || entry(TNV_SEQUENCE)!=sequence || !entry(TNV_GENERATION) ||
        !width || width>MNM_TH_MAX_XY || !height || height>MNM_TH_MAX_XY || !depth || depth>MNM_TH_MAX_Z ||
        !definitions || definitions>MNM_TH_MAX_DEFINITIONS ||
        size_!=headerSize+cellSize*width*height*depth+catalogSize*definitions) {
        munmap(const_cast<std::uint8_t*>(snapshot_),size_);
        snapshot_=nullptr;
    }
}

std::uint32_t RouteTerrainCache::generation() const { return snapshot_ ? word(snapshot_+TNV_GENERATION*4) : 0; }
std::uint32_t RouteTerrainCache::revision() const { return snapshot_ ? word(snapshot_+TNV_REVISION*4) : 0; }

RouteTerrainInput RouteTerrainCache::use(reconstruction::RouteWorldSnapshot& world, Word required_sequence) {
    const auto sequence=committed();
    if (!sequence || (required_sequence && sequence!=required_sequence) || !world.window.side) return RouteTerrainInput::request;
    if (sequence!=sequence_) bind(sequence);
    if (!snapshot_) return RouteTerrainInput::request;
    const auto entry=[this](unsigned i) { return word(snapshot_+i*4); };
    const auto width=entry(TNV_WIDTH), height=entry(TNV_HEIGHT), depth=entry(TNV_LAYERS);
    const auto definitions=entry(TNV_DEFINITIONS);
    if (width!=static_cast<Word>(world.dimensions.x) || height!=static_cast<Word>(world.dimensions.y) ||
        depth!=static_cast<Word>(world.dimensions.z) || definitions<world.terrain.size()) return RouteTerrainInput::request;
    const auto side=static_cast<Word>(world.window.side);
    if (side>width || side>height || static_cast<Word>(world.window.left)>=width ||
        static_cast<Word>(world.window.top)>=height || world.cells.size()!=side*side*depth) return RouteTerrainInput::request;
    const auto* catalog=snapshot_+headerSize+width*height*depth*cellSize;
    if (required_sequence) {
        const auto* record=mnm_thr_catalog(ring_,sequence,width,height,depth,world.terrain.size());
        if (!record) return RouteTerrainInput::request;
        for (std::size_t i=0; i<world.terrain.size(); ++i,record+=MNM_TH_CATALOG,catalog+=catalogSize) {
            if (word(catalog)!=word(record+MNM_TH_CATALOG_CLASS) ||
                word(catalog+4)!=(record[MNM_TH_CATALOG_SUPPORT]&MNM_TNV_SUPPORT)) return RouteTerrainInput::request;
        }
    } else {
        for (const auto& row:world.terrain) {
            if (word(catalog)!=static_cast<Word>(row.classification_94) ||
                word(catalog+4)!=(row.flags_b0&MNM_TNV_SUPPORT)) return RouteTerrainInput::request;
            catalog+=catalogSize;
        }
    }

    const bool cells_matched=[&] {
        // Keep the current cell window when the game has changed any structural
        // field since publication. A verified catalog reference can still be used.
        auto cell=world.cells.begin();
        for (Word z=0; z<depth; ++z) {
            auto y=static_cast<Word>(world.window.top);
            for (Word localY=0; localY<side; ++localY) {
                auto x=static_cast<Word>(world.window.left);
                const auto* row=snapshot_+headerSize+(z*width*height+y*width)*cellSize;
                for (Word localX=0; localX<side; ++localX,++cell) {
                    std::uint16_t definition, links;
                    std::memcpy(&definition,cell->unknown_00.data(),2);
                    std::memcpy(&links,cell->unknown_06.data()+2,2);
                    const auto flags=cell->flags_0a | (std::to_integer<Word>(cell->unknown_0b)<<8);
                    const auto first=word(row+x*cellSize);
                    const auto second=word(row+x*cellSize+4);
                    if (first!=(definition | (Word(links&MNM_TNV_LINKS)<<16)) ||
                        second!=(flags&MNM_TNV_STRUCTURAL)) return false;
                    // Exact matches can be written immediately. Even a later
                    // disagreement leaves the original input intact for fallback.
                    const std::uint16_t nativeDefinition=first&0xffffu;
                    const std::uint16_t nativeLinks=(links&~MNM_TNV_LINKS)|(first>>16);
                    std::memcpy(cell->unknown_00.data(),&nativeDefinition,2);
                    std::memcpy(cell->unknown_06.data()+2,&nativeLinks,2);
                    cell->flags_0a=(flags&3u)|(second&255u);
                    cell->unknown_0b=std::byte(second>>8);
                    if (++x==width) x=0;
                }
                if (++y==height) y=0;
            }
        }
        return true;
    }();
    if ((!cells_matched && !required_sequence) || committed()!=sequence) return RouteTerrainInput::request;

    catalog=snapshot_+headerSize+width*height*depth*cellSize;
    for (auto& row:world.terrain) {
        const auto value=word(catalog);
        std::memcpy(&row.classification_94,&value,4);
        row.flags_b0=(required_sequence ? 0 : row.flags_b0&~MNM_TNV_SUPPORT)|word(catalog+4);
        catalog+=catalogSize;
    }
    return cells_matched ? RouteTerrainInput::projection : RouteTerrainInput::catalog;
}
}
