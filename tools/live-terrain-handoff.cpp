#include "live_terrain_cache.hpp"
#include "mnm/terrain_handoff_ring.h"
#include "mnm/terrain_navigation_v1.h"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <filesystem>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <sys/mman.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

namespace {
volatile std::sig_atomic_t stopping=0;
void stop(int) { stopping=1; }
std::uint32_t word(const std::uint8_t* bytes) {
    return bytes[0] | std::uint32_t(bytes[1])<<8 | std::uint32_t(bytes[2])<<16 |
           std::uint32_t(bytes[3])<<24;
}

void write_navigation(const std::filesystem::path& path, std::uint32_t sequence,
                      const std::shared_ptr<const mnm::scene::LiveTerrain>& terrain) {
    if (!terrain) {
        std::filesystem::remove(path);
        return;
    }
    const auto& map=terrain->geometry;
    const auto& catalog=terrain->catalog.records;
    mnm::assets::Bytes data;
    data.reserve(4*(MNM_TNV_HEADER_WORDS+MNM_TNV_CELL_WORDS*map.cells.size()+
                    MNM_TNV_CATALOG_WORDS*catalog.size()));
    const auto append=[&data](std::uint32_t value) {
        for (unsigned i=0; i<4; ++i) data.push_back(static_cast<std::uint8_t>(value>>(8*i)));
    };
    for (auto value : {std::uint32_t(MNM_TNV_MAGIC), sequence, terrain->generation, terrain->revision,
                       map.width, map.height, map.layers, static_cast<std::uint32_t>(catalog.size())})
        append(value);
    for (const auto& cell:map.cells) {
        append(cell.definition | (std::uint32_t(cell.flags8 & MNM_TNV_LINKS)<<16));
        append(cell.flags10 & MNM_TNV_STRUCTURAL);
    }
    for (const auto& definition:catalog) {
        append(word(definition.data()+0x94));
        append(definition[0xb0] & MNM_TNV_SUPPORT);
    }
    auto temporary=path;
    temporary+=".new";
    {
        const int fd=open(temporary.c_str(),O_WRONLY|O_NOFOLLOW|O_CLOEXEC|O_CREAT|O_EXCL,0600);
        if (fd<0) throw std::runtime_error("Cannot stage navigation terrain");
        std::size_t written=0;
        while (written<data.size()) {
            const auto count=write(fd,data.data()+written,data.size()-written);
            if (count<0 && errno==EINTR) continue;
            if (count<=0) break;
            written+=static_cast<std::size_t>(count);
        }
        const auto closed=close(fd);
        if (written!=data.size() || closed)
            throw std::runtime_error("Cannot write navigation terrain");
    }
    std::filesystem::rename(temporary,path);
}

void print(const mnm::scene::TerrainHandoffResult& result) {
    static constexpr char digits[]="0123456789abcdef";
    std::cout<<"{\"kind\":"<<result.kind<<",\"sequence\":"<<result.sequence
             <<",\"generation\":"<<result.generation<<",\"revision\":"<<result.revision
             <<",\"tick\":"<<result.tick<<",\"cells\":"<<result.cells
             <<",\"changed_cells\":"<<result.changedCells
             <<",\"preceding_terrain_drift\":"<<result.precedingTerrainDrift
             <<",\"map_label\":\"";
    for (unsigned char c:result.mapLabel)
        std::cout<<"\\u00"<<digits[c>>4]<<digits[c&15];
    std::cout<<"\"}\n"<<std::flush;
}

class Ring {
public:
    explicit Ring(const char* path) {
        int fd=open(path,O_RDWR|O_NOFOLLOW|O_CLOEXEC);
        if (fd<0) throw std::runtime_error("Terrain ring unavailable");
        struct stat state{};
        void* map=MAP_FAILED;
        if (fstat(fd,&state)==0 && S_ISREG(state.st_mode) && state.st_size==MNM_THR_BYTES)
            map=mmap(nullptr,MNM_THR_BYTES,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
        close(fd);
        if (map==MAP_FAILED) throw std::runtime_error("Terrain ring extent or mapping");
        bytes_=static_cast<std::uint8_t*>(map);
    }
    ~Ring() { munmap(bytes_,MNM_THR_BYTES); }
    Ring(const Ring&)=delete;
    Ring& operator=(const Ring&)=delete;
    std::uint8_t* bytes() const { return bytes_; }
    std::uint32_t load(unsigned offset) const {
        return __atomic_load_n(reinterpret_cast<const std::uint32_t*>(bytes_+offset),__ATOMIC_ACQUIRE);
    }
    void store(unsigned offset,std::uint32_t value) const {
        __atomic_store_n(reinterpret_cast<std::uint32_t*>(bytes_+offset),value,__ATOMIC_RELEASE);
    }
private:
    std::uint8_t* bytes_;
};

int follow_ring(const char* path,const char* capture_path,bool navigation) {
    Ring ring(path);
    auto* bytes=ring.bytes();
    try {
        if (std::memcmp(bytes,MNM_THR_MAGIC,8)!=0 || word(bytes+8)!=MNM_THR_BYTES ||
            word(bytes+12)!=MNM_THR_STRIDE || ring.load(MNM_THR_READ) ||
            ring.load(MNM_THR_CONSUMER)!=0)
            throw std::invalid_argument("Terrain ring header");
        ring.store(MNM_THR_CONSUMER,MNM_THR_ACTIVE);
        std::ofstream capture;
        if (capture_path) {
            capture.open(capture_path,std::ios::binary);
            if (!capture) throw std::runtime_error("Terrain capture unavailable");
        }
        std::size_t captured=0;
        mnm::scene::LiveTerrainCache cache;
        const auto navigation_path=std::filesystem::path(path).parent_path()/MNM_TNV_FILE;
        std::uint32_t read=0;
        for (;;) {
            const auto producer=ring.load(MNM_THR_PRODUCER);
            if (producer>MNM_THR_ACTIVE) throw std::runtime_error(
                producer==MNM_THR_OVERRUN?"Terrain producer overrun":"Terrain producer unavailable");
            const auto written=ring.load(MNM_THR_WRITTEN);
            if (written<read || written-read>MNM_THR_SLOTS)
                throw std::invalid_argument("Terrain ring sequence");
            if (written==read) {
                if (stopping) {
                    if (!producer) throw std::runtime_error("Terrain producer did not open channel");
                    break;
                }
                std::this_thread::sleep_for(std::chrono::microseconds(500));
                continue;
            }
            const auto* record=bytes+MNM_THR_HEADER+(read%MNM_THR_SLOTS)*MNM_THR_STRIDE;
            const auto size=word(record+MNM_TH_SIZE);
            if (size<MNM_TH_HEADER+MNM_TH_TRAILER || size>MNM_THR_STRIDE)
                throw std::invalid_argument("Terrain ring slot extent");
            const auto result=cache.apply(mnm::assets::Bytes(record,record+size));
            if (navigation && result.kind!=MNM_TH_DERIVE) {
                try {
                    write_navigation(navigation_path,result.sequence,cache.current());
                } catch (const std::exception& error) {
                    navigation=false;
                    std::cerr<<"Navigation terrain unavailable: "<<error.what()<<'\n';
                }
            }
            if (capture.is_open() && read<MNM_TH_MAX_FRAMES && size<=MNM_TH_MAX_BYTES-captured) {
                capture.write(reinterpret_cast<const char*>(record),size);
                if (!capture) throw std::runtime_error("Terrain capture write failed");
                captured+=size;
            }
            ring.store(MNM_THR_READ,++read);
            if (read<=512) print(result);
            else if (read==513) std::cout<<"Terrain event log capped; cache continues.\n"<<std::flush;
        }
    } catch (...) {
        ring.store(MNM_THR_CONSUMER,MNM_THR_UNAVAILABLE);
        throw;
    }
    return 0;
}
}
int main(int argc,char** argv) try {
    std::signal(SIGTERM,stop);
    std::signal(SIGINT,stop);
    if (argc>=3 && std::string(argv[1])=="--ring") {
        const bool navigation=std::string(argv[argc-1])=="--navigation";
        argc-=navigation;
        if (argc==3 || argc==4)
            return follow_ring(argv[2],argc==4?argv[3]:nullptr,navigation);
    }
    if (argc!=2 && !(argc==3 && std::string(argv[2])=="--follow"))
        throw std::invalid_argument("Usage: mnm-live-terrain-handoff JOURNAL [--follow] or --ring CHANNEL [CAPTURE] [--navigation]");
    const bool follow=argc==3;
    std::ifstream input;
    while (!input.is_open()) {
        input.open(argv[1],std::ios::binary);
        if (!input.is_open()) {
            if (!follow || stopping) throw std::runtime_error("Live terrain journal unavailable");
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
    mnm::scene::LiveTerrainCache cache;
    std::size_t read=0;
    bool admitted=false;
    for (;;) {
        const auto at=input.tellg();
        mnm::assets::Bytes record(MNM_TH_HEADER);
        input.read(reinterpret_cast<char*>(record.data()),MNM_TH_HEADER);
        if (input.gcount()==MNM_TH_HEADER) {
            const auto size=word(record.data()+MNM_TH_SIZE);
            if (size<MNM_TH_HEADER+MNM_TH_TRAILER || size>MNM_TH_MAX_BYTES-read)
                throw std::invalid_argument("Live terrain stream extent");
            record.resize(size);
            input.read(reinterpret_cast<char*>(record.data()+MNM_TH_HEADER),size-MNM_TH_HEADER);
            if (input.gcount()==size-MNM_TH_HEADER) {
                const auto result=cache.apply(record);
                if (result.sequence>MNM_TH_MAX_FRAMES)
                    throw std::invalid_argument("Live terrain journal record limit");
                admitted |= result.kind==MNM_TH_INITIALIZED || result.kind==MNM_TH_RESTORED;
                print(result);
                read+=size;
                continue;
            }
        }
        if (input.bad()) throw std::runtime_error("Live terrain I/O failure");
        if (!follow || stopping) {
            if (input.gcount()!=0 || record.size()!=MNM_TH_HEADER)
                throw std::invalid_argument("Truncated live terrain record");
            break;
        }
        input.clear();
        input.seekg(at);
        if (!input) throw std::runtime_error("Cannot seek live terrain journal");
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (!follow && !admitted) throw std::runtime_error("No committed map in live terrain journal");
    return 0;
} catch (const std::exception& error) {
    std::cerr<<error.what()<<'\n';
    return 1;
}
