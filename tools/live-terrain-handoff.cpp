#include "live_terrain_cache.hpp"
#include "mnm/terrain_handoff_v1.h"

#include <chrono>
#include <csignal>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
volatile std::sig_atomic_t stopping=0;
void stop(int) { stopping=1; }
std::uint32_t word(const std::uint8_t* bytes) {
    return bytes[0] | std::uint32_t(bytes[1])<<8 | std::uint32_t(bytes[2])<<16 |
           std::uint32_t(bytes[3])<<24;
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
}
int main(int argc,char** argv) try {
    if (argc!=2 && !(argc==3 && std::string(argv[2])=="--follow"))
        throw std::invalid_argument("Usage: mnm-live-terrain-handoff JOURNAL [--follow]");
    const bool follow=argc==3;
    std::signal(SIGTERM,stop);
    std::signal(SIGINT,stop);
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
